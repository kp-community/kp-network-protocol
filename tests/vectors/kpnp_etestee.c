/* SPDX-License-Identifier: GPL-2.0-or-later */
/* kpnp-etestee: a server or a client of libkpnp behind the session pipe of vectors/README.md ("Session vectors"). It
   links kpnp only and includes public headers only: the vectors reach the endpoints as an engine does, through
   kpnp/kpnp.h. It is an adapter and no more: one handler for each op, which maps the request to calls of the public
   interface and the events those calls give to the pipe's words, and no rule of its own. Event kinds the pipe does not
   name are passed over, and the causes of an end are written by name. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kpnp/kpnp.h"
#include "testee.h"
#include "testee_io.h"

#ifndef TV_DRAFT
#error "TV_DRAFT is the draft the vectors name in their README: tests/cmake/vectors_session.cmake defines it"
#endif

/* The wake of a testee with nothing scheduled: an hour after the poll (vectors/README.md, "The delivery pipe"). */
#define IDLE_WAKE_US UINT64_C(3600000000)
#define POLL_BUFFER 2048u
#define EVENTS_MAX 256u
#define TEXT_MAX 256u

/* The engine's side of the connect exchange: the address the server's connect request comes from (a value only; no
   socket is opened), the request with the connect word, and the request size a client gives for its word. */
static const char connect_line[] = "connect 32 27901 12345 \"\\name\\vector\" kpnp=1\n";
#define CLIENT_REQUEST_LEN 100u

enum side { SIDE_NONE, SIDE_CLIENT, SIDE_SERVER };

/* The kinds of event the pipe names, and their words. */
typedef enum tv_kind {
	EV_HELLO,
	EV_LEVEL,
	EV_CLASS,
	EV_READY,
	EV_ENTER,
	EV_PARAM,
	EV_SNAPSHOT,
	EV_INPUT,
	EV_EVENT
} tv_kind;

static const char *const KIND_WORDS[] = {"hello", "level", "class", "ready", "enter", "param", "snapshot", "input",
                                         "event"};

_Static_assert(sizeof KIND_WORDS / sizeof KIND_WORDS[0] == (size_t)EV_EVENT + 1u, "a word for every event kind");

/* One event as the pipe writes it: its kind and the values it names. */
typedef struct tv_event {
	tv_kind kind;
	uint64_t serial;
	uint64_t flags;
	uint64_t tick_usec;
	uint64_t player;
	uint64_t cls;
	uint64_t cls_kind;
	uint64_t rate;
	uint64_t snap_usec;
	uint64_t number; /* a snapshot's number, or the number of a command */
	uint64_t tick;
	uint64_t entities;
	uint64_t predicted;
	bool has_rate;
	bool has_snap;
	char game[KPNP_GAMEDIR_MAX + 1u];
	char map[TEXT_MAX];
	size_t map_n;
} tv_event;

/* How the connection stands for `ended`. */
typedef struct tv_end {
	bool ended;
	bool from_event; /* the cause is the closed event's */
	bool has_reason;
	const char *cause;
	uint64_t reason;
	char text[TEXT_MAX];
	size_t text_n;
} tv_end;

struct tv_ctx {
	enum side side;
	kpnp_server *srv;
	kpnp_client *cli;
	kpnp_conn_id conn;
	kpnp_addr from;
	uint32_t want_conn;
	bool level_sent; /* the server's current level has been sent to the connection */
	kpnp_limits lim;
	kpnp_allocator alloc;
	kpnp_random random;
	kpnp_cmd_num applied; /* the newest command the server's game has applied: its input events taken */
	tv_event events[EVENTS_MAX];
	size_t n_events;
	bool events_lost; /* more than EVENTS_MAX since the last `events`: that op answers an error */
	tv_end end;
};

/* The literal and answer code of the codec testee asks the context for a level serial; the pipe has none. */
uint64_t tv_level(const tv_ctx *c)
{
	(void)c;
	return 0u;
}

/* ---- the ports ---- */

/* The allocator: malloc, with the block's start kept before the aligned address. */
static void *port_allocate(void *ctx, size_t bytes, size_t align)
{
	uint8_t *raw;
	uint8_t *at;

	(void)ctx;
	if (bytes > KPNP_ALLOC_MAX - align - sizeof(void *)) {
		return NULL;
	}
	raw = malloc(bytes + align + sizeof(void *));
	if (raw == NULL) {
		return NULL;
	}
	at = raw + sizeof(void *);
	at += (align - ((uintptr_t)at & (align - 1u))) & (align - 1u);
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): the bytes of a pointer, not a text */
	memcpy(at - sizeof(void *), &raw, sizeof raw);
	return at;
}

static void port_release(void *ctx, void *p, size_t bytes)
{
	void *raw;

	(void)ctx;
	(void)bytes;
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): the bytes of a pointer, not a text */
	memcpy(&raw, (uint8_t *)p - sizeof(void *), sizeof raw);
	free(raw);
}

/* The random port gives the identifier of the vector's setup, least significant byte first, in every four bytes, so
   that a server that draws its identifier from four random bytes gives the connection that identifier. */
static kpnp_result port_fill(void *ctx, kpnp_mspan out)
{
	const tv_ctx *c = ctx;
	size_t i;

	for (i = 0u; i < out.n; i++) {
		out.p[i] = (uint8_t)(c->want_conn >> (8u * (i % 4u)));
	}
	return KPNP_OK;
}

/* ---- the events ---- */

static tv_event *event_add(tv_ctx *c, tv_kind kind)
{
	tv_event *e;

	if (c->n_events == EVENTS_MAX) {
		c->events_lost = true;
		return NULL;
	}
	e = &c->events[c->n_events++];
	memset(e, 0, sizeof *e);
	e->kind = kind;
	return e;
}

static const char *cause_word(uint32_t cause)
{
	switch (cause) {
	case KPNP_CAUSE_PEER:
		return "peer";
	case KPNP_CAUSE_CALLER:
		return "closed";
	case KPNP_CAUSE_PROTOCOL:
		return "error";
	case KPNP_CAUSE_TIMEOUT:
		return "timeout";
	case KPNP_CAUSE_CANNOT_HOLD:
		return "cannot-hold";
	case KPNP_CAUSE_FILE:
		return "file";
	case KPNP_CAUSE_FAULT:
		return "fault";
	default:
		return "unknown";
	}
}

static void end_set(tv_end *end, const char *cause, bool has_reason, uint64_t reason, kpnp_span text)
{
	size_t n = text.n < TEXT_MAX ? text.n : TEXT_MAX;

	end->ended = true;
	end->cause = cause;
	end->has_reason = has_reason;
	end->reason = reason;
	end->text_n = text.p != NULL ? n : 0u;
	if (n != 0u && text.p != NULL) {
		/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): a counted text, its length kept beside it */
		memcpy(end->text, text.p, n);
	}
}

/* The closed event: how the connection ended, which `ended` gives from now on. */
static void on_closed(tv_ctx *c, const kpnp_ev_closed *e)
{
	end_set(&c->end, cause_word(e->cause), e->cause != KPNP_CAUSE_TIMEOUT, e->reason.v, e->text);
	c->end.from_event = true;
}

static void on_param(tv_ctx *c, const kpnp_ev_param *p)
{
	tv_event *e = event_add(c, EV_PARAM);

	if (e != NULL) {
		e->has_rate = p->has_rate != 0u;
		e->rate = p->rate.v;
		e->has_snap = p->has_snap_interval != 0u;
		e->snap_usec = p->snap_interval.v;
	}
}

/* A command the server took: the game applies it as it takes its event (kpnp.h, the order of events), and it goes into
   the "input" of the snapshots made after it. */
static void ev_input(tv_ctx *c, kpnp_cmd_num cmd)
{
	tv_event *e = event_add(c, EV_INPUT);

	if (e != NULL) {
		e->number = cmd.v;
	}
	if (cmd.v > c->applied.v) {
		c->applied = cmd;
	}
}

static void on_server_event(tv_ctx *c, const kpnp_server_event *ev)
{
	tv_event *e;

	switch (ev->kind) {
	case KPNP_SEV_CONNECTED:
		(void)event_add(c, EV_HELLO);
		break;
	case KPNP_SEV_ENTER:
		e = event_add(c, EV_ENTER);
		if (e != NULL) {
			e->serial = ev->u.enter.serial.v;
		}
		break;
	case KPNP_SEV_INPUT:
		ev_input(c, ev->u.input.cmd);
		break;
	case KPNP_SEV_PARAM:
		on_param(c, &ev->u.param);
		break;
	case KPNP_SEV_CLOSED:
		on_closed(c, &ev->u.closed);
		break;
	default:
		break; /* a kind the pipe does not name */
	}
}

static void on_level(tv_ctx *c, const kpnp_client_event *ev)
{
	tv_event *e = event_add(c, EV_LEVEL);
	size_t n;

	if (e == NULL) {
		return;
	}
	e->serial = ev->u.level.serial.v;
	e->flags = ev->u.level.flags;
	e->tick_usec = ev->u.level.tick_len.v;
	e->player = ev->u.level.player.v;
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): a counted text; the array is zeroed, so it ends in zero */
	memcpy(e->game, ev->u.level.game.text, ev->u.level.game.len);
	n = ev->u.level.map.n < TEXT_MAX ? ev->u.level.map.n : TEXT_MAX;
	if (n != 0u) {
		/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): a counted text, its length kept beside it */
		memcpy(e->map, ev->u.level.map.p, n);
	}
	e->map_n = n;
}

/* A snapshot complete and held, and an event: the values the pipe names. The testee reads no rows: it binds no field
   (client_bind). */
static void ev_snapshot(tv_ctx *c, const kpnp_client_event *ev)
{
	tv_event *e = event_add(c, EV_SNAPSHOT);

	if (e != NULL) {
		e->number = ev->u.snapshot.number.v;
		e->tick = ev->u.snapshot.tick.v;
		e->entities = ev->u.snapshot.entities;
	}
}

static void ev_event(tv_ctx *c, const kpnp_client_event *ev)
{
	tv_event *e = event_add(c, EV_EVENT);

	if (e != NULL) {
		e->cls = ev->u.event.cls.v;
		e->tick = ev->u.event.tick.v;
		e->predicted = ev->u.event.predicted.v;
	}
}

static void on_client_event(tv_ctx *c, const kpnp_client_event *ev)
{
	tv_event *e;

	switch (ev->kind) {
	case KPNP_CEV_CONNECTED:
		(void)event_add(c, EV_HELLO);
		break;
	case KPNP_CEV_LEVEL:
		on_level(c, ev);
		break;
	case KPNP_CEV_CLASS:
		e = event_add(c, EV_CLASS);
		if (e != NULL) {
			e->cls = ev->u.cls.id.v;
			e->cls_kind = ev->u.cls.kind;
		}
		break;
	case KPNP_CEV_READY:
		e = event_add(c, EV_READY);
		if (e != NULL) {
			e->serial = ev->u.ready.serial.v;
		}
		break;
	case KPNP_CEV_SNAPSHOT:
		ev_snapshot(c, ev);
		break;
	case KPNP_CEV_EVENT:
		ev_event(c, ev);
		break;
	case KPNP_CEV_PARAM:
		on_param(c, &ev->u.param);
		break;
	case KPNP_CEV_CLOSED:
		on_closed(c, &ev->u.closed);
		break;
	default:
		break; /* a kind the pipe does not name */
	}
}

/* Takes every event the endpoint has queued. */
static void drain(tv_ctx *c)
{
	if (c->side == SIDE_SERVER) {
		kpnp_server_event ev;

		memset(&ev, 0, sizeof ev);
		ev.size = (uint32_t)sizeof ev;
		while (kpnp_server_next_event(c->srv, &ev) == KPNP_OK) {
			on_server_event(c, &ev);
			ev.size = (uint32_t)sizeof ev;
		}
	} else if (c->side == SIDE_CLIENT) {
		kpnp_client_event ev;

		memset(&ev, 0, sizeof ev);
		ev.size = (uint32_t)sizeof ev;
		while (kpnp_client_next_event(c->cli, &ev) == KPNP_OK) {
			on_client_event(c, &ev);
			ev.size = (uint32_t)sizeof ev;
		}
	}
}

/* ---- open ---- */

static void destroy(tv_ctx *c)
{
	kpnp_server_destroy(c->srv);
	kpnp_client_destroy(c->cli);
	c->srv = NULL;
	c->cli = NULL;
	c->side = SIDE_NONE;
}

/* The setup's HELLO value own/<name>, or def when the setup has none. */
static uint64_t own_u64(const tv_req *r, const char *name, uint64_t def)
{
	uint64_t v;

	return tv_get_uf(r, &v, "own/%s", name) ? v : def;
}

/* As own_u64: false when the value is above max. */
static bool own_value(const tv_req *r, const char *name, uint64_t def, uint64_t max, uint64_t *out)
{
	*out = own_u64(r, name, def);
	return *out <= max;
}

/* The limits of the side: the HELLO values of the setup, the defaults of 4.5 for the others it sends, and what a
   level may hold kept small. False when a value of the setup does not fit its limit. */
static bool limits_of(tv_ctx *c, const tv_req *r, bool client)
{
	kpnp_limits *l = &c->lim;
	uint64_t mtu;
	uint64_t rate;
	uint64_t ack_ms;

	memset(l, 0, sizeof *l);
	l->size = (uint32_t)sizeof *l;
	rate = own_u64(r, "rate", 25000u);
	l->window = own_u64(r, "window", 65536u);
	l->max_message = own_u64(r, "max_message", 65536u);
	if (!own_value(r, "mtu", 1200u, UINT32_MAX, &mtu) || !own_value(r, "ack_delay", 25u, UINT64_MAX / 1000u, &ack_ms)) {
		return false;
	}
	l->mtu = (uint32_t)mtu;
	l->rate = kpnp_rate_of(rate);
	l->ack_delay = kpnp_dur_of(ack_ms * 1000u);
	l->max_table_bytes = 65536u;
	l->max_manifest = 4096u;
	if (client) {
		uint64_t entities;

		if (!own_value(r, "max_entities", 2048u, UINT32_MAX, &entities)) {
			return false;
		}
		l->max_entities = (uint32_t)entities;
		l->max_classes = 256u;
		l->max_tables = 64u;
		l->max_table_entries = 65536u;
		l->history = 32u;
		l->max_parts = 32u;
	}
	return true;
}

static kpnp_level_desc level_desc(void)
{
	kpnp_level_desc d;

	memset(&d, 0, sizeof d);
	d.size = (uint32_t)sizeof d;
	d.flags = KPNP_LEVEL_OPEN;
	d.tick_len = kpnp_dur_of(100000u);
	d.game = "main";
	d.map = "m1";
	d.title = "Level";
	d.movement = "kp.pmove";
	return d;
}

/* A level of the server: begun, with one class of kind 2 and one of kind 4 (7.2, 11.1). */
static kpnp_result server_level_begin(tv_ctx *c)
{
	kpnp_level_desc d = level_desc();
	kpnp_class_desc k[2];
	kpnp_result res = kpnp_server_level_begin(c->srv, &d);

	memset(k, 0, sizeof k);
	k[0].size = k[1].size = (uint32_t)sizeof k[0];
	k[0].id = kpnp_class_id_of(1u);
	k[0].kind = KPNP_KIND_PLAYER;
	k[0].name = "kp.player";
	k[1].id = kpnp_class_id_of(2u);
	k[1].kind = KPNP_KIND_INPUT;
	k[1].name = "kp.input";
	if (res == KPNP_OK) {
		res = kpnp_server_classes(c->srv, k, 2u);
	}
	c->level_sent = false;
	return res;
}

/* The server's side of the connect exchange: a request with the word kpnp=1, answered with the setup's identifier. */
static kpnp_result server_open(tv_ctx *c, uint64_t now, const char **why)
{
	static uint8_t req[sizeof connect_line + 3u];
	kpnp_server_config cfg;
	kpnp_connect_req q;
	kpnp_connect_ans ans;
	kpnp_result res;

	memset(&cfg, 0, sizeof cfg);
	cfg.size = (uint32_t)sizeof cfg;
	cfg.limits = &c->lim;
	cfg.alloc = &c->alloc;
	cfg.random = &c->random;
	cfg.max_connections = 4u;
	cfg.level_arena_budget = 65536u + 4096u;
	cfg.software = "kpnp-etestee";
	res = kpnp_server_create(&cfg, &c->srv);
	if (res == KPNP_OK) {
		res = server_level_begin(c);
	}
	if (res != KPNP_OK) {
		*why = "the server and its level";
		return res;
	}
	memset(req, 0xFF, 4u);
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): the request is counted bytes, its zero not among them */
	memcpy(req + 4u, connect_line, sizeof connect_line - 1u);
	memset(&q, 0, sizeof q);
	q.size = (uint32_t)sizeof q;
	q.request = kpnp_span_of(req, sizeof connect_line - 1u + 4u);
	q.from = &c->from;
	memset(&ans, 0, sizeof ans);
	ans.size = (uint32_t)sizeof ans;
	res = kpnp_server_connect(c->srv, &q, kpnp_time_of(now), &ans);
	*why = "the connect request";
	if (res == KPNP_OK && (ans.kind != KPNP_ANS_ACCEPT || ans.conn.v != c->want_conn)) {
		*why = "the answer is not an acceptance with the setup's identifier";
		return KPNP_E_STATE;
	}
	c->conn = ans.conn;
	return res;
}

/* The client's bindings: every class of kinds 1 to 4 held, with no field bound. A class with no binding gives no
   event of its rows and cannot carry a command (kpnp_client_command), so the testee holds them all; it binds no field
   because the pipe names no value of a row. */
static kpnp_result client_bind(kpnp_client *cli)
{
	kpnp_class_bind b[4];
	size_t i;

	memset(b, 0, sizeof b);
	for (i = 0u; i < TV_COUNT(b); i++) {
		b[i].size = (uint32_t)sizeof b[i];
		b[i].kind = (uint64_t)KPNP_KIND_ENTITY + i;
	}
	return kpnp_client_bind(cli, b, TV_COUNT(b));
}

/* The client's side: the word for a request, then the accept-line of version 1 and the setup's identifier. */
static kpnp_result client_open(tv_ctx *c, uint64_t now, const char **why)
{
	static const kpnp_proto_ver versions[1] = {{1u}};
	char line[64];
	kpnp_client_config cfg;
	kpnp_word word;
	kpnp_answer_in in;
	kpnp_answer_out out;
	kpnp_result res;

	memset(&cfg, 0, sizeof cfg);
	cfg.size = (uint32_t)sizeof cfg;
	cfg.limits = &c->lim;
	cfg.alloc = &c->alloc;
	cfg.random = &c->random;
	cfg.level_arena_budget = 65536u + 4096u;
	cfg.software = "kpnp-etestee";
	cfg.versions = versions;
	cfg.version_count = 1u;
	memset(&word, 0, sizeof word);
	word.size = (uint32_t)sizeof word;
	res = kpnp_client_create(&cfg, &c->cli);
	if (res == KPNP_OK) {
		res = client_bind(c->cli);
	}
	if (res == KPNP_OK) {
		res = kpnp_client_connect_word(c->cli, CLIENT_REQUEST_LEN, &word);
	}
	(void)snprintf(line, sizeof line, "client_connect kpnp=1 cid=%08x", (unsigned)c->want_conn);
	memset(&in, 0, sizeof in);
	in.size = (uint32_t)sizeof in;
	in.kind = KPNP_AIN_CLIENT_CONNECT;
	in.line = line;
	memset(&out, 0, sizeof out);
	out.size = (uint32_t)sizeof out;
	if (res == KPNP_OK) {
		res = kpnp_client_answer(c->cli, &in, kpnp_time_of(now), &out);
	}
	*why = "the client, its word and the accept-line";
	if (res == KPNP_OK && out.kind != KPNP_AOUT_KPNP) {
		*why = "the accept-line did not open the connection";
		return KPNP_E_STATE;
	}
	return res;
}

static bool side_of(const tv_req *r, enum side *side)
{
	const tv_param *p = tv_find(r, "side");

	if (p == NULL || p->lit.form != TV_SYM || p->lit.n != 6u) {
		return false;
	}
	if (memcmp(p->lit.bytes, "client", 6u) == 0) {
		*side = SIDE_CLIENT;
	} else if (memcmp(p->lit.bytes, "server", 6u) == 0) {
		*side = SIDE_SERVER;
	}
	return *side != SIDE_NONE;
}

/* open: a new endpoint of the side, its connection opened at now with the setup's identifier. */
static int op_open(tv_ctx *c, const tv_req *r, tv_out *o, const char **outcome)
{
	enum side side = SIDE_NONE;
	uint64_t conn = 0u;
	uint64_t now = 0u;
	const char *why = "";
	kpnp_result res;

	(void)o;
	destroy(c);
	if (!side_of(r, &side) || !tv_get_u(r, "conn", &conn) || !tv_get_u(r, "now", &now) || conn > UINT32_MAX) {
		return tv_errf(outcome, "open: side, conn and now");
	}
	memset(&c->end, 0, sizeof c->end);
	c->n_events = 0u;
	c->events_lost = false;
	c->applied = kpnp_cmd_num_of(0u);
	c->want_conn = (uint32_t)conn;
	c->conn = kpnp_conn_id_of((uint32_t)conn);
	if (!limits_of(c, r, side == SIDE_CLIENT)) {
		return tv_errf(outcome, "open: an own/<name> value does not fit its limit");
	}
	c->side = side;
	res = side == SIDE_SERVER ? server_open(c, now, &why) : client_open(c, now, &why);
	if (res != KPNP_OK) {
		destroy(c);
		return tv_errf(outcome, "open: %s: %s", why, kpnp_result_name(res));
	}
	drain(c);
	return TV_OK;
}

/* ---- recv ---- */

/* The `recv` outcome of a datagram once the endpoint has taken it: `close 1` when the connection was open before it
   and has ended as a protocol error of this side's finding, whether its closed event was queued at the fault or comes
   later; else `ok`. */
static int recv_outcome(const tv_ctx *c, bool was_open, const char **outcome)
{
	if (was_open && c->end.ended && strcmp(c->end.cause, "error") == 0) {
		*outcome = "close 1";
		return TV_LINE;
	}
	return TV_OK;
}

/* An end learned before its closed event is taken: a protocol error of this side's finding. The closed event, when
   it is taken, gives the cause, reason and text in its place. */
static void end_found(tv_ctx *c)
{
	if (!c->end.ended) {
		end_set(&c->end, "error", true, KPNP_CLOSE_PROTOCOL, kpnp_span_of(NULL, 0u));
		c->end.from_event = false;
	}
}

/* The server's datagram. The server does not say in its result that a datagram broke the protocol on one
   connection. The closed event says so once it is taken; until then the testee asks: once the connection has received
   a datagram, kpnp_server_cancel refuses with KPNP_E_STATE while it is open and with KPNP_E_CLOSED once it has ended,
   and changes nothing either way. An end found that way with no closed event yet is taken as a protocol error. */
static int server_recv(tv_ctx *c, kpnp_span dg, uint64_t now, const char **outcome)
{
	bool was_open = !c->end.ended;
	kpnp_result res = kpnp_server_datagram(c->srv, &c->from, dg, kpnp_time_of(now));

	if (res == KPNP_DISCARDED || res == KPNP_NOT_MINE) {
		*outcome = "discard";
		return TV_LINE;
	}
	if (res != KPNP_OK) {
		return tv_errf(outcome, "recv: %s", kpnp_result_name(res));
	}
	drain(c);
	if (was_open && !c->end.ended && kpnp_server_cancel(c->srv, c->conn) == KPNP_E_CLOSED) {
		end_found(c);
	}
	return recv_outcome(c, was_open, outcome);
}

static int client_recv(tv_ctx *c, kpnp_span dg, uint64_t now, const char **outcome)
{
	bool was_open = !c->end.ended;
	kpnp_result res = kpnp_client_datagram(c->cli, dg, kpnp_time_of(now));

	drain(c);
	if (res == KPNP_DISCARDED || res == KPNP_NOT_MINE || res == KPNP_E_CLOSED) {
		*outcome = "discard";
		return TV_LINE;
	}
	if (res == KPNP_E_PROTOCOL) {
		end_found(c);
	} else if (res != KPNP_OK) {
		return tv_errf(outcome, "recv: %s", kpnp_result_name(res));
	}
	return recv_outcome(c, was_open, outcome);
}

/* recv: a datagram arrived from the peer: `ok`, `discard`, or `close 1` for this side's close for a protocol
   error. */
static int op_recv(tv_ctx *c, const tv_req *r, tv_out *o, const char **outcome)
{
	uint64_t now = 0u;
	kpnp_span dg;

	(void)o;
	if (c->side == SIDE_NONE || !tv_get_u(r, "now", &now) || !tv_get_bytes(r, "bytes", &dg)) {
		return tv_errf(outcome, "recv: an open endpoint, now and bytes");
	}
	return c->side == SIDE_SERVER ? server_recv(c, dg, now, outcome) : client_recv(c, dg, now, outcome);
}

/* ---- level, enter, close ---- */

/* level: the server's game sends its level to the connection, beginning the next level when the current one has
   been sent already. */
static int op_level(tv_ctx *c, const tv_req *r, tv_out *o, const char **outcome)
{
	kpnp_result res = KPNP_OK;

	(void)r;
	(void)o;
	if (c->side != SIDE_SERVER) {
		return tv_errf(outcome, "level: a server");
	}
	if (c->level_sent) {
		res = server_level_begin(c);
	}
	if (res == KPNP_OK) {
		res = kpnp_server_level(c->srv, c->conn, kpnp_entity_of(0u));
	}
	drain(c);
	if (res != KPNP_OK) {
		return tv_errf(outcome, "level: %s", kpnp_result_name(res));
	}
	c->level_sent = true;
	return TV_OK;
}

/* enter: the client's game has loaded the level of the serial; a refusal is `error`. */
static int op_enter(tv_ctx *c, const tv_req *r, tv_out *o, const char **outcome)
{
	uint64_t serial = 0u;
	kpnp_result res;

	(void)o;
	if (c->side != SIDE_CLIENT || !tv_get_u(r, "serial", &serial)) {
		return tv_errf(outcome, "enter: a client and serial");
	}
	res = kpnp_client_enter(c->cli, kpnp_level_serial_of(serial));
	drain(c);
	return res == KPNP_OK ? TV_OK : tv_errf(outcome, "enter: %s", kpnp_result_name(res));
}

/* ---- tick, snapshot, command ---- */

/* tick: the server's game stores a tick of that number with no entity (the player is the view's, op_snapshot). */
static int op_tick(tv_ctx *c, const tv_req *r, tv_out *o, const char **outcome)
{
	uint64_t t = 0u;
	kpnp_rows world;
	kpnp_result res;

	(void)o;
	if (c->side != SIDE_SERVER || !tv_get_u(r, "tick", &t)) {
		return tv_errf(outcome, "tick: a server and tick");
	}
	memset(&world, 0, sizeof world);
	world.size = (uint32_t)sizeof world;
	res = kpnp_server_tick(c->srv, kpnp_tick_of(t), &world);
	drain(c);
	return res == KPNP_OK ? TV_OK : tv_errf(outcome, "tick: %s", kpnp_result_name(res));
}

/* snapshot: the server's game asks a snapshot of the newest tick for the connection: the player of the level's class
   of kind 2, which has no field, no area bits and no entity, with the newest command the game has applied. A
   refusal is `error`. */
static int op_snapshot(tv_ctx *c, const tv_req *r, tv_out *o, const char **outcome)
{
	kpnp_view v;
	kpnp_result res;

	(void)r;
	(void)o;
	if (c->side != SIDE_SERVER) {
		return tv_errf(outcome, "snapshot: a server");
	}
	memset(&v, 0, sizeof v);
	v.size = (uint32_t)sizeof v;
	v.player_class = kpnp_class_id_of(1u);
	v.input_applied = c->applied;
	v.vis = kpnp_span_of(NULL, 0u);
	res = kpnp_server_snapshot(c->srv, c->conn, &v);
	drain(c);
	return res == KPNP_OK ? TV_OK : tv_errf(outcome, "snapshot: %s", kpnp_result_name(res));
}

/* command: the client's game gives one movement command, a row of the input class, which has no field. A refusal is
   `error`. */
static int op_command(tv_ctx *c, const tv_req *r, tv_out *o, const char **outcome)
{
	uint64_t now = 0u;
	kpnp_cmd_num num = kpnp_cmd_num_of(0u);
	kpnp_result res;

	(void)o;
	if (c->side != SIDE_CLIENT || !tv_get_u(r, "now", &now)) {
		return tv_errf(outcome, "command: a client and now");
	}
	res = kpnp_client_command(c->cli, NULL, kpnp_time_of(now), &num);
	drain(c);
	return res == KPNP_OK ? TV_OK : tv_errf(outcome, "command: %s", kpnp_result_name(res));
}

/* The text of a close step as the C string the close functions take: false when it is longer than 5.6 allows or
   holds a zero byte, which such a string cannot carry. An absent text is empty. */
static bool close_text(const tv_req *r, char text[KPNP_CLOSE_TEXT_MAX + 1u], kpnp_span *t)
{
	*t = kpnp_span_of(NULL, 0u);
	if (tv_find(r, "text") != NULL && !tv_get_bytes(r, "text", t)) {
		return false;
	}
	if (t->n > KPNP_CLOSE_TEXT_MAX || (t->n != 0u && (t->p == NULL || memchr(t->p, 0, t->n) != NULL))) {
		return false;
	}
	if (t->n != 0u) {
		/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): the zero is written after the counted bytes */
		memcpy(text, t->p, t->n);
	}
	text[t->n] = '\0';
	return true;
}

/* close: the game closes the connection with a reason and a text. */
static int op_close(tv_ctx *c, const tv_req *r, tv_out *o, const char **outcome)
{
	char text[KPNP_CLOSE_TEXT_MAX + 1u];
	uint64_t reason = 0u;
	kpnp_span t;
	kpnp_result res;

	(void)o;
	if (c->side == SIDE_NONE || !tv_get_u(r, "reason", &reason) || !close_text(r, text, &t)) {
		return tv_errf(outcome, "close: an open endpoint, reason and a text of at most 255 bytes with no zero byte");
	}
	res = c->side == SIDE_SERVER ? kpnp_server_close(c->srv, c->conn, kpnp_close_reason_of(reason), text)
	                             : kpnp_client_close(c->cli, kpnp_close_reason_of(reason), text);
	if (res == KPNP_OK && !c->end.ended) {
		end_set(&c->end, "closed", true, reason, t);
	}
	drain(c);
	return res == KPNP_OK ? TV_OK : tv_errf(outcome, "close: %s", kpnp_result_name(res));
}

/* ---- poll, events, ended ---- */

/* poll: the next datagram, if any, and the time of the next wake. A connection whose end has been taken has nothing
   more to send. */
static int op_poll(tv_ctx *c, const tv_req *r, tv_out *o, const char **outcome)
{
	static uint8_t buf[POLL_BUFFER];
	uint64_t now = 0u;
	uint64_t wake;
	kpnp_outgoing out;
	kpnp_addr to;
	kpnp_result res;

	if (c->side == SIDE_NONE || !tv_get_u(r, "now", &now)) {
		return tv_errf(outcome, "poll: an open endpoint and now");
	}
	memset(&out, 0, sizeof out);
	out.size = (uint32_t)sizeof out;
	out.buf = kpnp_mspan_of(buf, sizeof buf);
	memset(&to, 0, sizeof to);
	to.size = (uint32_t)sizeof to;
	res = c->side == SIDE_SERVER ? kpnp_server_poll(c->srv, c->conn, kpnp_time_of(now), &out, &to)
	                             : kpnp_client_poll(c->cli, kpnp_time_of(now), &out);
	drain(c);
	if (res != KPNP_OK && res != KPNP_EMPTY && res != KPNP_E_CLOSED) {
		return tv_errf(outcome, "poll: %s", kpnp_result_name(res));
	}
	if (res == KPNP_OK) {
		tv_put_hex(o, "bytes", kpnp_span_of(buf, out.len));
	} else {
		tv_put_none(o, "bytes");
	}
	wake = c->side == SIDE_SERVER ? kpnp_server_wake(c->srv).v : kpnp_client_wake(c->cli).v;
	tv_put_uint(o, "wake", wake == KPNP_TIME_NEVER || wake > now + IDLE_WAKE_US ? now + IDLE_WAKE_US : wake);
	return TV_OK;
}

/* The values of the events of snapshots, commands and events. */
static void put_repl(tv_out *o, unsigned i, const tv_event *e)
{
	if (e->kind == EV_SNAPSHOT) {
		tv_put_uintf(o, e->number, "event/%u/number", i);
		tv_put_uintf(o, e->tick, "event/%u/tick", i);
		tv_put_uintf(o, e->entities, "event/%u/entities", i);
	} else if (e->kind == EV_INPUT) {
		tv_put_uintf(o, e->number, "event/%u/command", i);
	} else {
		tv_put_uintf(o, e->cls, "event/%u/class", i);
		tv_put_uintf(o, e->tick, "event/%u/tick", i);
		tv_put_uintf(o, e->predicted, "event/%u/predicted", i);
	}
}

static void put_event(tv_out *o, unsigned i, const tv_event *e)
{
	const char *word = KIND_WORDS[e->kind];

	tv_put_strf(o, kpnp_span_of(word, strlen(word)), "event/%u/kind", i);
	switch (e->kind) {
	case EV_LEVEL:
		tv_put_uintf(o, e->serial, "event/%u/serial", i);
		tv_put_uintf(o, e->flags, "event/%u/flags", i);
		tv_put_uintf(o, e->tick_usec, "event/%u/tick_usec", i);
		tv_put_uintf(o, e->player, "event/%u/player", i);
		tv_put_strf(o, kpnp_span_of(e->game, strlen(e->game)), "event/%u/game", i);
		tv_put_strf(o, kpnp_span_of(e->map, e->map_n), "event/%u/map", i);
		break;
	case EV_CLASS:
		tv_put_uintf(o, e->cls, "event/%u/class", i);
		tv_put_uintf(o, e->cls_kind, "event/%u/class_kind", i);
		break;
	case EV_READY:
	case EV_ENTER:
		tv_put_uintf(o, e->serial, "event/%u/serial", i);
		break;
	case EV_PARAM:
		if (e->has_rate) {
			tv_put_uintf(o, e->rate, "event/%u/rate", i);
		}
		if (e->has_snap) {
			tv_put_uintf(o, e->snap_usec, "event/%u/snap_usec", i);
		}
		break;
	case EV_SNAPSHOT:
	case EV_INPUT:
	case EV_EVENT:
		put_repl(o, i, e);
		break;
	case EV_HELLO:
		break;
	}
}

/* events: the events the endpoint has given since the last `events`, in order; an error when more were given than
   the testee keeps, so that none is lost unseen. */
static int op_events(tv_ctx *c, const tv_req *r, tv_out *o, const char **outcome)
{
	size_t i;

	(void)r;
	if (c->side == SIDE_NONE) {
		return tv_errf(outcome, "events: an open endpoint");
	}
	drain(c);
	if (c->events_lost) {
		c->events_lost = false;
		c->n_events = 0u;
		return tv_errf(outcome, "events: more than %u events since the last events", EVENTS_MAX);
	}
	for (i = 0u; i < c->n_events; i++) {
		put_event(o, (unsigned)i, &c->events[i]);
	}
	c->n_events = 0u;
	return TV_OK;
}

/* ended: `open` while the connection is open, else how it ended. */
static int op_ended(tv_ctx *c, const tv_req *r, tv_out *o, const char **outcome)
{
	(void)r;
	if (c->side == SIDE_NONE) {
		return tv_errf(outcome, "ended: an open endpoint");
	}
	if (!c->end.ended) {
		*outcome = "open";
		return TV_LINE;
	}
	tv_put_str(o, "cause", kpnp_span_of(c->end.cause, strlen(c->end.cause)));
	if (c->end.has_reason) {
		tv_put_uint(o, "reason", c->end.reason);
	} else {
		tv_put_none(o, "reason");
	}
	tv_put_str(o, "text", kpnp_span_of(c->end.text, c->end.text_n));
	return TV_OK;
}

static int op_hello(tv_ctx *c, const tv_req *r, tv_out *o, const char **outcome)
{
	static const uint8_t name[] = "kpnp-etestee";
	static const uint8_t draft[] = TV_DRAFT;

	(void)c;
	(void)r;
	(void)outcome;
	tv_put_str(o, "testee", kpnp_span_of(name, sizeof name - 1u));
	tv_put_str(o, "draft", kpnp_span_of(draft, sizeof draft - 1u));
	return TV_OK;
}

/* One handler for each op of the session pipe. */
static const struct {
	const char *op;
	tv_run_fn handler;
} ops[] = {
	{"hello", op_hello},
	{"open", op_open},
	{"recv", op_recv},
	{"level", op_level},
	{"enter", op_enter},
	{"close", op_close},
	{"tick", op_tick},
	{"snapshot", op_snapshot},
	{"command", op_command},
	{"poll", op_poll},
	{"events", op_events},
	{"ended", op_ended},
};

static int run(tv_ctx *c, const tv_req *r, tv_out *o, const char **outcome)
{
	size_t i;

	for (i = 0; i < TV_COUNT(ops); i++) {
		if (strcmp(ops[i].op, r->op) == 0) {
			return ops[i].handler(c, r, o, outcome);
		}
	}
	return tv_errf(outcome, "unknown op %s", r->op);
}

int main(void)
{
	static tv_ctx ctx;
	int status;

	ctx.alloc.size = (uint32_t)sizeof ctx.alloc;
	ctx.alloc.allocate = port_allocate;
	ctx.alloc.release = port_release;
	ctx.random.size = (uint32_t)sizeof ctx.random;
	ctx.random.ctx = &ctx;
	ctx.random.fill = port_fill;
	ctx.from.size = (uint32_t)sizeof ctx.from;
	ctx.from.family = KPNP_AF_IPV4;
	ctx.from.ip[0] = 127u;
	ctx.from.ip[3] = 1u;
	ctx.from.port = 27901u;
	status = tv_pipe_serve(&ctx, run);
	destroy(&ctx);
	return status;
}
