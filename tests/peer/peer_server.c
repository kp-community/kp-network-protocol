/* SPDX-License-Identifier: GPL-2.0-or-later */
/* kpnp-peer's server role (peer.h, peer_roles.h): the engine of a server over the library's public interface. It
   answers the connectionless packets of the connect exchange (getchallenge and connect, 4.1 to 4.3), gives each
   connection the level of its class profile (--classes) and the world of its seed, sends a snapshot of every tick
   when one is due, each client's view cut to the entities below the max_entities its HELLO stated (as kpnp_view
   asks of an engine), and supplies the files of the level in-band. It can close its connections with reason 6 and
   begin a second level halfway through a run. Time is the caller's: peer_srv_step is given a clock. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kpnp_malloc_alloc.h"
#include "kpnp_os_random.h"
#include "kpnp_test_files.h"
#include "kpnp_test_oob.h"
#include "kpnp/diag.h"
#include "peer_roles.h"

#define CHALLENGES 32u
#define POLLS_MAX 64u
#define DATAGRAMS_MAX 64u
#define PROTOCOL_32 32u
#define DG_BYTES 2048u
#define OOB_OUT_BYTES (KPNP_OOB_PREFIX_BYTES + 32u + KPNP_ANSWER_TEXT_MAX)
#define STATE_CAP 8u

typedef struct srv_conn {
	bool used;
	bool closing;
	bool level_due;
	kpnp_conn_id cid;
	uint32_t max_entities; /* the client's stated limit (4.5) */
} srv_conn;

struct peer_srv {
	const peer_opts *o;
	peer_log *l;
	peer_udp *udp;
	kpnp_allocator alloc;
	kpnp_random rnd;
	kpnp_limits lim;
	kpnp_server *s;
	const peer_classes *pc;
	kc_world *world;
	peer_stage stage;
	srv_conn conn[PEER_SLOTS];
	uint16_t chal_port[CHALLENGES];
	int32_t chal_value[CHALLENGES];
	size_t chal_next;
	uint64_t t0;
	uint64_t next_tick;
	uint64_t now;
	bool started;
	bool mid_done;
	uint32_t entered;
	uint32_t bad;
	uint64_t view_cut; /* entities left out of the views for the clients' max_entities, over the snapshots */
	char why[160];
	kpnp_entity cut[KC_MAX_EDICTS]; /* a view with the starved entity left out */
	uint32_t starved[PEER_SLOTS];   /* --starve: each slot's entity that is never sent, 0 for none yet */
	uint8_t dg[DG_BYTES];
	uint8_t file[PEER_FILE_CHUNK];
	uint8_t oob[OOB_OUT_BYTES];
};

static void note(peer_srv *s, uint32_t conn, const char *what, const char *detail)
{
	peer_log_event(s->l, s->started ? s->now - s->t0 : 0u, "server", conn, what, detail);
}

/* A fault: counted, the first one kept for the verdict, every one logged. */
static void fault(peer_srv *s, uint32_t conn, const char *what, int64_t code)
{
	char detail[96];

	(void)snprintf(detail, sizeof detail, "%s (%lld)", what, (long long)code);
	if (s->bad++ == 0u) {
		(void)snprintf(s->why, sizeof s->why, "%s", detail);
	}
	note(s, conn, "fault", detail);
}

/* ---- the level ---- */

static kpnp_result manifest(peer_srv *s)
{
	kpnp_manifest_entry e[PEER_FILES_MAX];
	char path[PEER_FILES_MAX][KPNP_PATH_MAX + 1u];
	uint32_t n = s->o->files;
	uint32_t i;

	for (i = 0u; i < n; i++) {
		kpnp_test_file f;
		kpnp_result r;

		memset(&f, 0, sizeof f);
		f.seed = peer_file_seed(s->o->seed);
		f.entry = i;
		f.size = peer_file_size(i);
		f.flags = KPNP_MANIFEST_IN_BAND;
		r = kpnp_test_file_entry(&f, path[i], &e[i]);
		if (r != KPNP_OK) {
			return r;
		}
	}
	return n != 0u ? kpnp_server_manifest(s->s, e, n) : KPNP_OK;
}

/* The profile's level as an engine starts it: the level, the tables, the classes, then the manifest. The level is
   not open: this server serves KPNP clients only (4.3). */
static kpnp_result level_begin(peer_srv *s)
{
	const peer_classes *p = s->pc;
	kpnp_level_desc d = *p->level;
	kpnp_result r;

	d.tick_len = kpnp_dur_of(PEER_TICK_US);
	d.flags &= ~(uint64_t)KPNP_LEVEL_OPEN;
	r = kpnp_server_level_begin(s->s, &d);
	if (r == KPNP_OK) {
		r = kpnp_server_tables(s->s, p->table, p->table_count);
	}
	if (r == KPNP_OK) {
		r = kpnp_server_classes(s->s, p->cls, p->class_count);
	}
	return r == KPNP_OK ? manifest(s) : r;
}

static void levels_due(peer_srv *s)
{
	uint32_t i;

	for (i = 0u; i < PEER_SLOTS; i++) {
		srv_conn *c = &s->conn[i];
		kpnp_result r;

		if (!c->used || c->closing || !c->level_due) {
			continue;
		}
		r = kpnp_server_level(s->s, c->cid, kpnp_entity_of(kc_player_entity(i)));
		if (r == KPNP_OK) {
			c->level_due = false;
			note(s, c->cid.v, "level", "sent");
		} else if (r != KPNP_E_BUFFER && r != KPNP_E_CLOSED) {
			fault(s, c->cid.v, "kpnp_server_level", (int64_t)r);
			c->level_due = false;
		}
	}
}

/* ---- connections ---- */

static srv_conn *conn_of(peer_srv *s, kpnp_conn_id id)
{
	uint32_t i;

	for (i = 0u; i < PEER_SLOTS; i++) {
		if (s->conn[i].used && s->conn[i].cid.v == id.v) {
			return &s->conn[i];
		}
	}
	return NULL;
}

static void conn_connected(peer_srv *s, kpnp_conn_id id, const kpnp_limits *peer)
{
	uint32_t i;

	for (i = 0u; i < PEER_SLOTS; i++) {
		if (!s->conn[i].used) {
			memset(&s->conn[i], 0, sizeof s->conn[i]);
			s->conn[i].used = true;
			s->conn[i].level_due = true;
			s->conn[i].cid = id;
			s->conn[i].max_entities = peer != NULL ? peer->max_entities : 0u;
			note(s, id.v, "connected", "");
			return;
		}
	}
	fault(s, id.v, "no slot for a connection", 0);
}

/* How a connection ended: only the ends that are a fault count. */
static void conn_closed(peer_srv *s, srv_conn *c, const kpnp_ev_closed *e, uint32_t conn)
{
	char detail[96];
	bool bad = e->cause == KPNP_CAUSE_PROTOCOL || e->cause == KPNP_CAUSE_CANNOT_HOLD ||
		e->cause == KPNP_CAUSE_FILE || e->cause == KPNP_CAUSE_FAULT;

	(void)snprintf(detail, sizeof detail, "cause %u reason %llu by_peer %u", e->cause,
		(unsigned long long)e->reason.v, e->by_peer);
	note(s, conn, "closed", detail);
	if (bad) {
		fault(s, conn, "a connection ended in a fault", (int64_t)e->cause);
	}
	if (c != NULL) {
		c->closing = true;
	}
}

static void server_diag(peer_srv *s, const kpnp_server_event *ev)
{
	const kpnp_diag_info *d = kpnp_diag_info_of(ev->u.diagnostic.diag);

	note(s, ev->conn.v, "diag", d != NULL ? "diagnostic" : "unknown diagnostic");
	if (d != NULL && (d->kind == KPNP_DIAGK_PROTOCOL || d->kind == KPNP_DIAGK_ENDED)) {
		fault(s, ev->conn.v, "a diagnostic that ends a connection", (int64_t)d->diag);
	}
}

/* 12.3: the bytes the client asked for, as many as it allows and one FILEDATA holds. */
static void file_need(peer_srv *s, const kpnp_server_event *ev)
{
	const uint32_t entry = ev->u.file_need.entry.v;
	const uint64_t size = peer_file_size(entry);
	const uint64_t off = ev->u.file_need.offset.v;
	uint64_t left = off < size ? size - off : 0u;
	size_t n = ev->u.file_need.max_bytes;
	kpnp_file_chunk ch;
	kpnp_result r;

	n = n < PEER_FILE_CHUNK ? n : PEER_FILE_CHUNK;
	n = left < n ? (size_t)left : n;
	if (n == 0u) {
		return;
	}
	kpnp_test_file_bytes(peer_file_seed(s->o->seed), entry, off, s->file, n);
	memset(&ch, 0, sizeof ch);
	ch.size = (uint32_t)sizeof ch;
	ch.entry = ev->u.file_need.entry;
	ch.serial = ev->u.file_need.serial;
	ch.offset = ev->u.file_need.offset;
	ch.data = kpnp_span_of(s->file, n);
	r = kpnp_server_file_bytes(s->s, ev->conn, &ch);
	if (r != KPNP_OK && r != KPNP_E_STATE && r != KPNP_E_CLOSED) {
		fault(s, ev->conn.v, "kpnp_server_file_bytes", (int64_t)r);
	}
}

static void server_event(peer_srv *s, const kpnp_server_event *ev)
{
	switch (ev->kind) {
	case KPNP_SEV_CONNECTED:
		conn_connected(s, ev->conn, ev->u.connected.limits);
		break;
	case KPNP_SEV_ENTER:
		s->entered++;
		note(s, ev->conn.v, "enter", "");
		break;
	case KPNP_SEV_CLOSED:
		conn_closed(s, conn_of(s, ev->conn), &ev->u.closed, ev->conn.v);
		break;
	case KPNP_SEV_REPLACED: {
		srv_conn *c = conn_of(s, ev->u.replaced.old_conn);

		if (c != NULL) {
			c->closing = true;
		}
		break;
	}
	case KPNP_SEV_FILE_NEED:
		file_need(s, ev);
		break;
	case KPNP_SEV_DIAGNOSTIC:
		server_diag(s, ev);
		break;
	default:
		break;
	}
}

static void events(peer_srv *s)
{
	kpnp_server_event ev;

	for (;;) {
		memset(&ev, 0, sizeof ev);
		ev.size = (uint32_t)sizeof ev;
		if (kpnp_server_next_event(s->s, &ev) != KPNP_OK) {
			return;
		}
		server_event(s, &ev);
	}
}

/* ---- the connect exchange (4.1 to 4.3), in the packets of kpnp_test_oob ---- */

static void oob_send(peer_srv *s, const kpnp_addr *to, size_t n)
{
	if (n != 0u) {
		(void)peer_udp_send(s->udp, to, kpnp_span_of(s->oob, n));
	}
}

/* A challenge protocol 32 can carry: a signed integer, here above zero so that any client returns it unchanged. */
static void answer_challenge(peer_srv *s, const kpnp_addr *from)
{
	uint32_t v = 0u;
	int k;

	for (k = 0; k < 4 && v == 0u; k++) {
		if (s->rnd.fill(s->rnd.ctx, kpnp_mspan_of(&v, sizeof v)) != KPNP_OK) {
			return;
		}
		v &= UINT32_C(0x7FFFFFFF);
	}
	if (v == 0u) {
		return;
	}
	s->chal_port[s->chal_next] = from->port;
	s->chal_value[s->chal_next] = (int32_t)v;
	s->chal_next = (s->chal_next + 1u) % CHALLENGES;
	oob_send(s, from, kpnp_oob_challenge(s->oob, sizeof s->oob, (int32_t)v));
}

/* "connect 32 <qport> <challenge> ...": protocol 32 and a challenge this server gave that address. */
static bool challenge_ok(const peer_srv *s, kpnp_span d, const kpnp_addr *from)
{
	uint32_t proto = 0u;
	uint32_t qport = 0u;
	int32_t ch = 0;
	size_t i;

	if (!kpnp_oob_parse_connect(d, &proto, &qport, &ch) || proto != PROTOCOL_32 || ch == 0) {
		return false;
	}
	for (i = 0u; i < CHALLENGES; i++) {
		if (s->chal_port[i] == from->port && s->chal_value[i] == ch) {
			return true;
		}
	}
	return false;
}

/* The answer the library chose, or a full server's as protocol 32 gives it (4.2). The level is not open
   (level_begin), so the library refuses a client without the word itself, with its text and length rule (4.3). */
static void answer_connect(peer_srv *s, const kpnp_addr *from, kpnp_span d)
{
	static const char full[] = "Server is full.\n";
	kpnp_connect_req q;
	kpnp_connect_ans a;
	kpnp_result r;

	memset(&q, 0, sizeof q);
	q.size = (uint32_t)sizeof q;
	q.request = d;
	q.from = from;
	q.refusal_text = "This server cannot take you.";
	memset(&a, 0, sizeof a);
	a.size = (uint32_t)sizeof a;
	r = kpnp_server_connect(s->s, &q, kpnp_time_of(s->now), &a);
	if (r == KPNP_E_LIMIT) {
		a.kind = KPNP_ANS_REFUSE;
		a.len = (uint32_t)(sizeof full - 1u);
		memcpy(a.text, full, sizeof full - 1u);
	} else if (r != KPNP_OK) {
		fault(s, 0u, "kpnp_server_connect", (int64_t)r);
		return;
	}
	oob_send(s, from, kpnp_oob_answer(s->oob, sizeof s->oob, &a));
}

/* A connectionless packet. */
static void oob(peer_srv *s, const kpnp_addr *from, kpnp_span d)
{
	if (kpnp_oob_is_getchallenge(d)) {
		answer_challenge(s, from);
	} else if (kpnp_oob_is_connect(d) && challenge_ok(s, d, from)) {
		answer_connect(s, from, d);
	}
}

static void receive(peer_srv *s, uint64_t wait_us)
{
	kpnp_addr from;
	size_t n = 0u;
	uint32_t k;

	for (k = 0u; k < DATAGRAMS_MAX; k++) {
		memset(&from, 0, sizeof from);
		from.size = (uint32_t)sizeof from;
		if (peer_udp_recv(s->udp, &from, kpnp_mspan_of(s->dg, sizeof s->dg), &n, k == 0u ? wait_us : 0u) != 1) {
			return;
		}
		if (kpnp_server_datagram(s->s, &from, kpnp_span_of(s->dg, n), kpnp_time_of(s->now)) == KPNP_NOT_MINE) {
			oob(s, &from, kpnp_span_of(s->dg, n));
		}
	}
}

/* ---- the world ---- */

/* --starve: the first entity that is not a player's in a client's view is left out of that client's views for good, so
   that no snapshot shows it (a run that must fail: the judge finds it held back past its turn). */
static void starve_view(peer_srv *s, uint32_t slot, kpnp_view *v)
{
	size_t k;
	size_t n = 0u;

	if (!s->o->starve) {
		return;
	}
	for (k = 0u; s->starved[slot] == 0u && k < v->visible_count; k++) {
		s->starved[slot] = v->visible[k].v > PEER_SLOTS ? v->visible[k].v : 0u;
	}
	for (k = 0u; k < v->visible_count; k++) {
		if (v->visible[k].v != s->starved[slot]) {
			s->cut[n++] = v->visible[k];
		}
	}
	v->visible = s->cut;
	v->visible_count = n;
}

/* The view cut to the entities below the client's max_entities (visible is in rising order); the entities left
   out. */
static size_t cut_view(const srv_conn *c, kpnp_view *v)
{
	size_t n = v->visible_count;

	while (v->visible_count > 0u && v->visible[v->visible_count - 1u].v >= c->max_entities) {
		v->visible_count--;
	}
	return n - v->visible_count;
}

static void snapshots(peer_srv *s)
{
	uint32_t i;

	for (i = 0u; i < PEER_SLOTS; i++) {
		const srv_conn *c = &s->conn[i];
		kpnp_view v;
		kpnp_result r;
		bool due = false;

		if (!c->used || c->closing || kpnp_server_snapshot_due(s->s, c->cid, &due) != KPNP_OK ||
			!due) {
			continue;
		}
		peer_stage_view(&s->stage, s->pc, s->world, i, &v);
		starve_view(s, i, &v);
		s->view_cut += cut_view(c, &v);
		r = kpnp_server_snapshot(s->s, c->cid, &v);
		if (r != KPNP_OK && r != KPNP_E_BUFFER && r != KPNP_E_CLOSED) {
			fault(s, c->cid.v, "kpnp_server_snapshot", (int64_t)r);
		}
	}
}

static void tick(peer_srv *s)
{
	kpnp_rows rows;
	kpnp_result r;

	if (s->now < s->next_tick) {
		return;
	}
	s->next_tick += PEER_TICK_US;
	if (s->next_tick + 5u * PEER_TICK_US < s->now) {
		s->next_tick = s->now + PEER_TICK_US;
	}
	kc_world_step(s->world);
	peer_stage_rows(&s->stage, s->pc, s->world, &rows);
	r = kpnp_server_tick(s->s, kpnp_tick_of(s->world->tick), &rows);
	if (r != KPNP_OK) {
		fault(s, 0u, "kpnp_server_tick", (int64_t)r);
		return;
	}
	snapshots(s);
}

/* ---- halfway: a second level, and the restart (11.3) ---- */

static void restart(peer_srv *s)
{
	uint32_t i;

	for (i = 0u; i < PEER_SLOTS; i++) {
		srv_conn *c = &s->conn[i];
		kpnp_result r;

		if (!c->used || c->closing) {
			continue;
		}
		r = kpnp_server_close(s->s, c->cid, kpnp_close_reason_of(KPNP_CLOSE_RESTART), "restart");
		if (r != KPNP_OK && r != KPNP_E_CLOSED) {
			fault(s, c->cid.v, "kpnp_server_close", (int64_t)r);
		}
	}
	note(s, 0u, "restart", "reason 6");
}

static void next_level(peer_srv *s)
{
	kpnp_result r = level_begin(s);
	uint32_t i;

	if (r != KPNP_OK) {
		fault(s, 0u, "the second level", (int64_t)r);
		return;
	}
	for (i = 0u; i < PEER_SLOTS; i++) {
		s->conn[i].level_due = s->conn[i].used && !s->conn[i].closing;
	}
	note(s, 0u, "level_change", "second level begun");
}

static void halfway(peer_srv *s)
{
	uint64_t seconds = s->o->seconds;

	if (s->mid_done || s->now - s->t0 < seconds * UINT64_C(500000)) {
		return;
	}
	s->mid_done = true;
	if (s->o->level_change) {
		next_level(s);
	}
	if (s->o->restart) {
		restart(s);
	}
}

/* ---- the datagrams ---- */

static void send_out(peer_srv *s, const kpnp_addr *to, size_t n)
{
	if (!peer_udp_send(s->udp, to, kpnp_span_of(s->dg, n))) {
		fault(s, 0u, "a datagram could not be sent", 0);
	}
}

static void poll_conn(peer_srv *s, srv_conn *c)
{
	uint32_t k;

	for (k = 0u; k < POLLS_MAX; k++) {
		kpnp_outgoing out;
		kpnp_addr to;

		memset(&out, 0, sizeof out);
		out.size = (uint32_t)sizeof out;
		out.buf = kpnp_mspan_of(s->dg, sizeof s->dg);
		memset(&to, 0, sizeof to);
		to.size = (uint32_t)sizeof to;
		if (kpnp_server_poll(s->s, c->cid, kpnp_time_of(s->now), &out, &to) != KPNP_OK) {
			return;
		}
		send_out(s, &to, out.len);
	}
}

/* The datagrams of every connection, a closed one's last included; then its slot is free. */
static void poll_all(peer_srv *s)
{
	uint32_t i;

	for (i = 0u; i < PEER_SLOTS; i++) {
		if (s->conn[i].used) {
			poll_conn(s, &s->conn[i]);
		}
	}
	for (i = 0u; i < PEER_SLOTS; i++) {
		if (s->conn[i].closing) {
			s->conn[i].used = false;
			s->conn[i].closing = false;
		}
	}
}

/* ---- the object ---- */

static void limits_init(kpnp_limits *l)
{
	memset(l, 0, sizeof *l);
	l->size = (uint32_t)sizeof *l;
	l->mtu = 1200u;
	l->rate = kpnp_rate_of(1000000u);
	l->window = 65536u;
	l->max_message = 65536u;
	l->max_table_bytes = 65536u;
	l->max_manifest = 4096u;
	l->ack_delay = kpnp_dur_of_ms(25u);
}

static bool server_create(peer_srv *s)
{
	kpnp_server_config c;
	kc_world_config wc;

	kpnp_malloc_alloc_init(&s->alloc);
	kpnp_os_random_init(&s->rnd);
	limits_init(&s->lim);
	memset(&c, 0, sizeof c);
	c.size = (uint32_t)sizeof c;
	c.limits = &s->lim;
	c.alloc = &s->alloc;
	c.random = &s->rnd;
	c.max_connections = PEER_SLOTS;
	c.level_arena_budget = 0u; /* the default: a harness has no use for a ceiling below it */
	c.software = "kpnp-peer";
	s->pc = peer_classes_of(s->o->classes);
	memset(&wc, 0, sizeof wc);
	peer_world_config(s->o->seed, &wc);
	s->world = kc_world_create(&wc);
	return s->world != NULL && kpnp_server_create(&c, &s->s) == KPNP_OK && level_begin(s) == KPNP_OK;
}

peer_srv *peer_srv_open(const peer_opts *o, peer_log *l, uint16_t port)
{
	peer_srv *s = calloc(1u, sizeof *s);

	if (s == NULL) {
		return NULL;
	}
	s->o = o;
	s->l = l;
	if (!peer_udp_open(&s->udp, port) || !server_create(s)) {
		peer_srv_close(s);
		return NULL;
	}
	return s;
}

uint16_t peer_srv_port(const peer_srv *s)
{
	return peer_udp_port(s->udp);
}

void peer_srv_step(peer_srv *s, uint64_t now_us, uint64_t wait_us)
{
	s->now = now_us;
	if (!s->started) {
		s->started = true;
		s->t0 = now_us;
		s->next_tick = now_us;
	}
	receive(s, wait_us);
	events(s);
	levels_due(s);
	halfway(s);
	tick(s);
	events(s);
	poll_all(s);
	events(s);
}

bool peer_srv_ok(const peer_srv *s, bool need_client, const char **why)
{
	if (s->bad != 0u) {
		*why = s->why;
		return false;
	}
	if (need_client && s->entered == 0u) {
		*why = "no client entered the level";
		return false;
	}
	*why = "";
	return true;
}

void peer_srv_close(peer_srv *s)
{
	char detail[64];

	if (s == NULL) {
		return;
	}
	if (peer_udp_cut(s->udp) != 0u) {
		(void)snprintf(detail, sizeof detail, "%llu datagrams longer than the buffer dropped",
			(unsigned long long)peer_udp_cut(s->udp));
		note(s, 0u, "cut", detail);
	}
	if (s->view_cut != 0u) {
		(void)snprintf(detail, sizeof detail, "%llu entities at or above max_entities left out",
			(unsigned long long)s->view_cut);
		note(s, 0u, "view_cut", detail);
	}
	kpnp_server_destroy(s->s);
	kc_world_destroy(s->world);
	peer_udp_close(s->udp);
	free(s);
}

/* ---- the command ---- */

int peer_serve(const peer_opts *o, peer_log *l)
{
	peer_srv *s = peer_srv_open(o, l, o->port);
	const char *why = "";
	uint64_t start = peer_clock_us();
	char detail[64];
	bool ok;

	if (s == NULL) {
		return 3;
	}
	(void)snprintf(detail, sizeof detail, "port %u", (unsigned)peer_srv_port(s));
	peer_log_event(l, 0u, "server", 0u, "listening", detail);
	while (peer_clock_us() - start < (uint64_t)o->seconds * UINT64_C(1000000)) {
		peer_srv_step(s, peer_clock_us(), 1000u);
	}
	ok = peer_srv_ok(s, true, &why);
	peer_log_event(l, peer_clock_us() - start, "server", 0u, ok ? "pass" : "fail", why);
	peer_srv_close(s);
	return ok ? 0 : 1;
}
