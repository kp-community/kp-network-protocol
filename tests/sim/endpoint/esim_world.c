/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The world of the endpoint simulator (esim_world.h): setting up, the run's loop, the links, the steps, and each
   endpoint's turn. */

#include "esim_world.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "conn/kpnp_delivery_impl.h"
#include "endpoint/kpnp_client_impl.h"
#include "sim_oracle.h"

#define HASHFETCH "KP_DRAFT_HASHFETCH_1"
#define POLLS_MAX 4096u
#define LOOP_MAX UINT64_C(20000000)
#define TEXT_SHOWN 40u
#define MSG_SHOWN 64u   /* the most one message adds to a datagram's line */
#define FORGE_SEQ 0x1234u
#define BREACHES_MAX 100u

/* 12.4: one base URL, as the "ext" parameter carries it after the name: the count, then the URL as a run. */
static const uint8_t HASHFETCH_URLS[] = {1u, 23u, 'h', 't', 't', 'p', 's', ':', '/', '/', 'c', 'd', 'n', '.', 'e', 'x',
	'a', 'm', 'p', 'l', 'e', '/', 'k', 'p', '/'};

/* ---- shared helpers ---- */

void esim_breach(esim_world *w, const char *fmt, ...)
{
	char text[ESIM_REPORT_BYTES];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(text, sizeof text, fmt, ap);
	va_end(ap);
	if (w->breaches == 0u) {
		snprintf(w->first, sizeof w->first, "t=%" PRIu64 " %.200s", w->now, text);
	}
	w->breaches++;
	sim_trace_line(&w->trace, "t=%" PRIu64 " BREACH %s", w->now, text);
}

void esim_line(esim_world *w, const char *fmt, ...)
{
	char text[ESIM_REPORT_BYTES * 2u];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(text, sizeof text, fmt, ap);
	va_end(ap);
	sim_trace_line(&w->trace, "t=%" PRIu64 " %s", w->now, text);
}

kpnp_addr esim_addr(uint32_t host, uint32_t port)
{
	kpnp_addr a;

	memset(&a, 0, sizeof a);
	a.size = (uint32_t)sizeof a;
	a.family = KPNP_AF_IPV4;
	a.ip[0] = 10u;
	a.ip[3] = (uint8_t)host;
	a.port = (uint16_t)port;
	return a;
}

static bool same_addr(const kpnp_addr *a, const kpnp_addr *b)
{
	return a->family == b->family && a->port == b->port && memcmp(a->ip, b->ip, sizeof a->ip) == 0;
}

esim_peer *esim_peer_at(esim_world *w, const kpnp_addr *a)
{
	uint32_t i;

	for (i = 0u; i < w->sc->npeers; i++) {
		if (!w->peer[i].crashed && same_addr(&w->peer[i].addr, a)) {
			return &w->peer[i];
		}
	}
	return NULL;
}

esim_peer *esim_peer_of_cid(esim_world *w, kpnp_conn_id c)
{
	uint32_t i;

	for (i = 0u; i < w->sc->npeers; i++) {
		if (w->peer[i].has_cid && w->peer[i].cid.v == c.v) {
			return &w->peer[i];
		}
	}
	return NULL;
}

static bool connless(const uint8_t *b, size_t n)
{
	return n >= 4u && b[0] == 0xFFu && b[1] == 0xFFu && b[2] == 0xFFu && b[3] == 0xFFu;
}

/* What the trace shows of a datagram. */
static void describe(const esim_peer *p, const uint8_t *b, size_t n, char *out, size_t size)
{
	sim_dg d;
	sim_msg m;
	size_t used;
	int r;

	if (connless(b, n)) {
		size_t i;
		size_t k = 0u;

		k += (size_t)snprintf(out, size, "cl \"");
		for (i = 4u; i < n && i < 4u + TEXT_SHOWN && k + 3u < size; i++) {
			out[k++] = (char)(b[i] >= 0x20u && b[i] < 0x7Fu && b[i] != '"' ? b[i] : '.');
		}
		snprintf(out + k, size - k, "\"");
		return;
	}
	if (p->cfg->kind == ESIM_PEER_P32 || !sim_dg_open(&d, b, n)) {
		snprintf(out, size, "seqd");
		return;
	}
	used = (size_t)snprintf(out, size, "cid=%08" PRIx32 " seq=%u", d.conn, (unsigned)d.seq);
	if (d.has_ack) {
		used += (size_t)snprintf(out + used, size - used, " ack=%u", (unsigned)d.ack);
	}
	while ((r = sim_dg_next(&d, &m)) == 1 && used + MSG_SHOWN < size) {
		uint64_t stream;
		uint64_t off;
		const uint8_t *data;
		size_t len;

		if (m.type == KPNP_MSG_STREAM && sim_stream_body(&m, &stream, &off, &data, &len)) {
			used += (size_t)snprintf(out + used, size - used, " S%" PRIu64 "@%" PRIu64 "+%zu", stream, off, len);
		} else {
			used += (size_t)snprintf(out + used, size - used, " T%" PRIu64 "/%zu", m.type, m.len);
		}
	}
	if (r < 0 && used + MSG_SHOWN < size) {
		snprintf(out + used, size - used, " MALFORMED");
	}
}

static bool has_close(const uint8_t *b, size_t n)
{
	sim_dg d;
	sim_msg m;

	if (connless(b, n) || !sim_dg_open(&d, b, n)) {
		return false;
	}
	while (sim_dg_next(&d, &m) == 1) {
		if (m.type == KPNP_MSG_CLOSE) {
			return true;
		}
	}
	return false;
}

/* ---- links ---- */

/* Whether a drop rule takes the datagram; the counts of the rules move on either way. */
static bool dropped(esim_world *w, esim_peer *p, uint32_t dir, const uint8_t *b, size_t n)
{
	bool cl = connless(b, n);
	uint64_t ix = cl ? (dir == 0u ? p->n_connect++ : p->n_answer++) : p->n_dg[dir]++;
	uint64_t cx = !cl && has_close(b, n) ? p->n_close[dir]++ : UINT64_MAX;
	uint32_t i;

	for (i = 0u; i < w->sc->ndrops; i++) {
		const esim_drop *d = &w->sc->drop[i];
		bool take = false;

		if (d->peer != p->index || d->dir != dir) {
			continue;
		}
		switch (d->kind) {
		case ESIM_DROP_SEQ:
			take = !cl && ix == d->n;
			break;
		case ESIM_DROP_ALL:
			take = !cl;
			break;
		case ESIM_DROP_CLOSE:
			take = cx < d->n;
			break;
		case ESIM_DROP_CONNECT:
		case ESIM_DROP_ANSWER:
			take = cl && ix == d->n;
			break;
		}
		if (take) {
			return true;
		}
	}
	return false;
}

static bool store(esim_world *w, esim_peer *p, uint32_t dir, const uint8_t *b, size_t n, uint64_t at)
{
	esim_packet *grown;
	esim_packet *k;

	if (w->npackets >= UINT32_MAX) {
		return false;
	}
	if (w->npackets == w->cap_packets) {
		size_t cap = w->cap_packets == 0u ? 256u : w->cap_packets * 2u;

		grown = realloc(w->packets, cap * sizeof *grown);
		if (grown == NULL) {
			return false;
		}
		w->packets = grown;
		w->cap_packets = cap;
	}
	k = &w->packets[w->npackets];
	memset(k, 0, sizeof *k);
	k->p = malloc(n == 0u ? 1u : n);
	if (k->p == NULL) {
		return false;
	}
	memcpy(k->p, b, n);
	k->n = n;
	k->peer = p->index;
	k->dir = dir;
	k->from = p->addr;
	if (!sim_clock_push(&w->clock, at, SIM_EV_ARRIVE, dir, (uint32_t)w->npackets)) {
		free(k->p);
		return false;
	}
	w->npackets++;
	return true;
}

static size_t messages(const uint8_t *b, size_t n)
{
	sim_dg d;
	sim_msg m;
	size_t k = 0u;

	if (!sim_dg_open(&d, b, n)) {
		return 0u;
	}
	while (sim_dg_next(&d, &m) == 1) {
		k++;
	}
	return k;
}

/* 5.6: after its first CLOSE a side sends only that CLOSE again, alone, for five seconds at most. */
static void check_after_close(esim_world *w, esim_peer *p, uint32_t dir, const uint8_t *b, size_t n)
{
	bool close = has_close(b, n);

	if (connless(b, n) || p->cfg->kind != ESIM_PEER_KPNP) {
		return;
	}
	if (p->close_sent[dir]) {
		if (!close || messages(b, n) != 1u || w->now > p->close_at[dir] + ESIM_HOLD_US) {
			esim_breach(w, "%s: %s sent more than its CLOSE after its first CLOSE", p->cfg->name,
				dir == 0u ? "the client" : "the server");
		}
	} else if (close) {
		p->close_sent[dir] = true;
		p->close_at[dir] = w->now;
	}
}

void esim_send(esim_world *w, esim_peer *p, uint32_t dir, const uint8_t *b, size_t n)
{
	static const char *const FATES[] = {"", " lost", " queue-drop", " mtu-drop"};
	char text[ESIM_REPORT_BYTES];
	sim_link_out o;
	size_t i;

	w->datagrams++;
	check_after_close(w, p, dir, b, n);
	describe(p, b, n, text, sizeof text);
	if (dropped(w, p, dir, b, n)) {
		esim_line(w, "%s>%s len=%zu %s dropped", dir == 0u ? p->cfg->name : "s", dir == 0u ? "s" : p->cfg->name, n,
			text);
		return;
	}
	sim_link_send(&p->link[dir], w->now, n, &o);
	esim_line(w, "%s>%s len=%zu %s%s", dir == 0u ? p->cfg->name : "s", dir == 0u ? "s" : p->cfg->name, n, text,
		FATES[o.fate]);
	for (i = 0u; o.fate == SIM_FATE_ARRIVES && i < o.copies; i++) {
		if (!store(w, p, dir, b, n, o.at[i])) {
			esim_breach(w, "out of memory for a packet");
		}
	}
}

/* ---- the endpoints' ports and configuration ---- */

static kpnp_result random_fill(void *ctx, kpnp_mspan out)
{
	esim_random *r = ctx;
	size_t i;

	r->calls++;
	if (r->at < r->nscript) {
		uint32_t v = r->script[r->at++];

		for (i = 0u; i < out.n; i++) {
			out.p[i] = (uint8_t)(i < 4u ? v >> (8u * i) : 0u);
		}
		return KPNP_OK;
	}
	return r->inner.port.fill(r->inner.port.ctx, out);
}

static void random_init(esim_random *r, uint64_t seed, const uint32_t *script, uint32_t n)
{
	memset(r, 0, sizeof *r);
	kpnp_test_random_init(&r->inner, seed, 0u);
	r->port.size = (uint32_t)sizeof r->port;
	r->port.ctx = r;
	r->port.fill = random_fill;
	r->script = script;
	r->nscript = n;
}

static void limits(kpnp_limits *l, bool client)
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
	if (client) {
		l->max_entities = 2048u;
		l->max_classes = 256u;
		l->max_tables = 64u;
		l->max_table_entries = 65536u;
		l->history = 32u;
		l->max_parts = 32u;
	}
}

/* Extension offers of a list, into out: a name other than KP_DRAFT_HASHFETCH_1 needs a block; the server gives
   the hash fetch one base URL. */
static void offers(const esim_ext_list *l, bool server, kpnp_ext_offer *out)
{
	uint32_t i;

	for (i = 0u; i < l->n; i++) {
		bool hf = strcmp(l->name[i], HASHFETCH) == 0;

		memset(&out[i], 0, sizeof out[i]);
		out[i].size = (uint32_t)sizeof out[i];
		out[i].name = l->name[i];
		out[i].needs_block = hf ? 0u : 1u;
		out[i].bytes = hf && server ? kpnp_span_of(HASHFETCH_URLS, sizeof HASHFETCH_URLS) : kpnp_span_of(NULL, 0u);
	}
}

static kpnp_result declare_classes(esim_world *w)
{
	kpnp_class_desc c[2];

	memset(c, 0, sizeof c);
	c[0].size = c[1].size = (uint32_t)sizeof c[0];
	c[0].id = kpnp_class_id_of(1u);
	c[0].kind = KPNP_KIND_PLAYER;
	c[0].name = "kp.player";
	c[1].id = kpnp_class_id_of(2u);
	c[1].kind = KPNP_KIND_INPUT;
	c[1].name = "kp.input";
	return kpnp_server_classes(w->s, c, 2u);
}

/* Begins the server's next level (map m1, m2, ...) and declares its classes. */
static kpnp_result begin_level(esim_world *w)
{
	static const char *const MAPS[] = {"m1", "m2", "m3", "m4", "m5", "m6", "m7", "m8"};
	kpnp_result r;

	w->level.map = MAPS[w->levels_begun % 8u];
	w->levels_begun++;
	r = kpnp_server_level_begin(w->s, &w->level);
	return r == KPNP_OK ? declare_classes(w) : r;
}

static bool create_server(esim_world *w)
{
	static kpnp_server_config cfg;
	const esim_server_cfg *sc = &w->sc->server;

	limits(&w->slim, false);
	offers(&sc->ext, true, w->sext);
	random_init(&w->srnd, w->sc->seed, sc->cid, sc->ncid);
	memset(&cfg, 0, sizeof cfg);
	cfg.size = (uint32_t)sizeof cfg;
	cfg.limits = &w->slim;
	cfg.alloc = &w->alloc->port;
	cfg.random = &w->srnd.port;
	cfg.ext = sc->ext.n != 0u ? w->sext : NULL;
	cfg.ext_count = sc->ext.n;
	cfg.max_connections = sc->conns;
	cfg.max_pending = sc->pending;
	cfg.level_arena_budget = 65536u + 4096u;
	cfg.software = "esim server 1";
	memset(&w->level, 0, sizeof w->level);
	w->level.size = (uint32_t)sizeof w->level;
	w->level.flags = sc->open != 0u ? KPNP_LEVEL_OPEN : 0u;
	w->level.tick_len = kpnp_dur_of(100000u);
	w->level.game = "main";
	w->level.title = "Level";
	w->level.movement = "kp.pmove";
	return kpnp_server_create(&cfg, &w->s) == KPNP_OK && begin_level(w) == KPNP_OK;
}

static bool create_client(esim_world *w, esim_peer *p)
{
	static const kpnp_proto_ver VERSIONS[1] = {{1u}};
	kpnp_ext_offer ext[ESIM_MAX_EXT];
	kpnp_client_config cfg;
	kpnp_class_bind b[2];

	offers(&p->cfg->ext, false, ext);
	random_init(&p->rnd, w->sc->seed + 100u + p->index, NULL, 0u);
	memset(&cfg, 0, sizeof cfg);
	cfg.size = (uint32_t)sizeof cfg;
	cfg.limits = &w->clim;
	cfg.alloc = &w->alloc->port;
	cfg.random = &p->rnd.port;
	cfg.ext = p->cfg->ext.n != 0u ? ext : NULL;
	cfg.ext_count = p->cfg->ext.n;
	cfg.level_arena_budget = 65536u + 4096u;
	cfg.software = "esim client 1";
	cfg.versions = VERSIONS;
	cfg.version_count = 1u;
	if (kpnp_client_create(&cfg, &p->c) != KPNP_OK) {
		return false;
	}
	memset(b, 0, sizeof b);
	b[0].size = b[1].size = (uint32_t)sizeof b[0];
	b[0].kind = KPNP_KIND_PLAYER;
	b[0].class_name = "kp.player";
	b[1].kind = KPNP_KIND_INPUT;
	return kpnp_client_bind(p->c, b, 2u) == KPNP_OK;
}

static bool setup(esim_world *w)
{
	uint32_t i;

	limits(&w->clim, true);
	if (!create_server(w)) {
		return false;
	}
	for (i = 0u; i < w->sc->npeers; i++) {
		esim_peer *p = &w->peer[i];

		p->cfg = &w->sc->peer[i];
		p->index = i;
		p->addr = esim_addr(p->cfg->host, p->cfg->port);
		p->drained = true;
		p->ended_at = UINT64_MAX;
		sim_link_init(&p->link[0], &p->cfg->link[0], w->sc->seed * 1000u + 2u * i);
		sim_link_init(&p->link[1], &p->cfg->link[1], w->sc->seed * 1000u + 2u * i + 1u);
		if (p->cfg->kind == ESIM_PEER_KPNP && !create_client(w, p)) {
			return false;
		}
	}
	for (i = 0u; i < w->sc->nsteps; i++) {
		if (!sim_clock_push(&w->clock, w->sc->step[i].at, SIM_EV_SCRIPT, 0u, i)) {
			return false;
		}
	}
	w->s_drained = true;
	return true;
}

/* ---- the server's side ---- */

static void server_level(esim_world *w, esim_peer *p)
{
	kpnp_result r = kpnp_server_level(w->s, p->cid, kpnp_entity_of(1u));

	esim_line(w, "s level %s r=%d", p->cfg->name, (int)r);
	p->level_due = r == KPNP_E_BUFFER;
	if (r == KPNP_OK) {
		p->sent.levels++;
		p->sent.last = w->now;
	}
}

/* The end of a connection the server's event gives (CLOSED or REPLACED of the peer's identifier). */
static void server_end(esim_world *w, esim_peer *p, const kpnp_conn_summary *s)
{
	esim_check_summary(w, 's', p, s, p->has_s_pull ? &p->s_pull : NULL);
	if (s != NULL && s->stats != NULL) {
		p->res.s_sum = *s->stats;
		p->res.s_version = s->version.v;
		p->res.s_sum_ext = s->ext_count;
		p->srv_end_at = s->closed.v;
	}
	p->res.s_end_at = w->now;
	if (++p->srv_endings > 1u) {
		esim_breach(w, "%s: a second ending event for %08" PRIx32, p->cfg->name, p->cid.v);
	}
	p->srv_live = false;
	p->has_s_pull = false;
	if (w->now < p->ended_at) {
		p->ended_at = w->now;
	}
	esim_note_ended_cid(w, p->cid);
}

static void server_closed(esim_world *w, esim_peer *p, const kpnp_server_event *ev)
{
	const kpnp_ev_closed *c = &ev->u.closed;
	uint32_t diag = c->summary != NULL ? c->summary->close_diag : 0u;

	p->res.s_closed++;
	p->res.s_cause = c->cause;
	p->res.s_reason = c->reason.v;
	p->res.s_close_diag = diag;
	p->res.s_reason_off = c->reason.v >= p->res.c_ext_base ? c->reason.v - p->res.c_ext_base : 0u;
	if (diag != 0u && (w->s_last_kind != KPNP_SEV_DIAGNOSTIC || w->s_last_diag != diag ||
		w->s_last_conn.v != ev->conn.v)) {
		esim_breach(w, "%s: close_diag %u without its DIAGNOSTIC event just before CLOSED", p->cfg->name, diag);
	}
	esim_line(w, "s ev CLOSED %s cause=%u reason=%" PRIu64 " by_peer=%u close_diag=%u", p->cfg->name, c->cause,
		c->reason.v, c->by_peer, diag);
	server_end(w, p, c->summary);
}

static void server_simple(esim_world *w, esim_peer *p, const kpnp_server_event *ev)
{
	static const char *const NAMES[] = {"?", "CONNECTED", "CLOSED", "REPLACED", "ENTER", "INPUT", "COMMAND",
		"USERINFO", "CEVENT", "FILE_NEED", "PARAM", "DIAGNOSTIC"};
	uint64_t *count[12] = {NULL};

	count[KPNP_SEV_CONNECTED] = &p->res.s_connected;
	count[KPNP_SEV_ENTER] = &p->res.s_enter;
	count[KPNP_SEV_COMMAND] = &p->res.s_command;
	count[KPNP_SEV_USERINFO] = &p->res.s_userinfo;
	count[KPNP_SEV_PARAM] = &p->res.s_param;
	count[KPNP_SEV_DIAGNOSTIC] = &p->res.s_diag;
	if (ev->kind < 12u && count[ev->kind] != NULL) {
		(*count[ev->kind])++;
	}
	if (ev->kind == KPNP_SEV_DIAGNOSTIC) {
		esim_line(w, "s ev DIAGNOSTIC %s diag=%u code=%d", p->cfg->name, ev->u.diagnostic.diag, (int)ev->u.diagnostic.code);
	} else {
		esim_line(w, "s ev %s %s", ev->kind < 12u ? NAMES[ev->kind] : "?", p->cfg->name);
	}
	if (ev->kind == KPNP_SEV_CONNECTED) {
		p->srv_connected = true;
		p->res.s_ext = ev->u.connected.ext_count;
		server_level(w, p);
	}
}

static void server_event(esim_world *w, const kpnp_server_event *ev)
{
	esim_peer *p = esim_peer_of_cid(w, ev->kind == KPNP_SEV_REPLACED ? ev->u.replaced.old_conn : ev->conn);

	w->events++;
	if (p == NULL) {
		esim_breach(w, "a server event of kind %u for an unknown identifier", ev->kind);
	} else if (ev->kind == KPNP_SEV_CLOSED) {
		server_closed(w, p, ev);
	} else if (ev->kind == KPNP_SEV_REPLACED) {
		p->res.s_replaced++;
		esim_line(w, "s ev REPLACED %s new=%08" PRIx32, p->cfg->name, ev->conn.v);
		server_end(w, p, ev->u.replaced.summary);
	} else {
		server_simple(w, p, ev);
	}
	w->s_last_kind = ev->kind;
	w->s_last_diag = ev->kind == KPNP_SEV_DIAGNOSTIC ? ev->u.diagnostic.diag : 0u;
	w->s_last_conn = ev->conn;
}

/* Gives the server's datagrams of the peer's connection to its address; false when poll gave none. */
static bool server_poll_one(esim_world *w, esim_peer *p)
{
	kpnp_outgoing out;
	kpnp_addr to;
	esim_peer *dst;
	kpnp_result r;

	memset(&out, 0, sizeof out);
	out.size = (uint32_t)sizeof out;
	out.buf = kpnp_mspan_of(w->dg, sizeof w->dg);
	memset(&to, 0, sizeof to);
	to.size = (uint32_t)sizeof to;
	r = kpnp_server_poll(w->s, p->cid, kpnp_time_of(w->now), &out, &to);
	if (r != KPNP_OK) {
		if (r != KPNP_EMPTY && r != KPNP_E_CLOSED) {
			esim_breach(w, "%s: server poll gave %d", p->cfg->name, (int)r);
		}
		return false;
	}
	if (!p->srv_got) {
		esim_breach(w, "%s: the server sent on a connection that has received nothing", p->cfg->name);
	}
	if (p->s_got_close) {
		esim_breach(w, "%s: the server sent after it received the peer's CLOSE", p->cfg->name);
	}
	if (p->has_high && !same_addr(&to, &p->send_to)) {
		esim_breach(w, "%s: the server sends to port %u, not to %u of the newest datagram", p->cfg->name,
			(unsigned)to.port, (unsigned)p->send_to.port);
	}
	dst = esim_peer_at(w, &to);
	if (dst == NULL) {
		esim_line(w, "s>? port %u len=%zu unrouted", (unsigned)to.port, out.len);
		return true;
	}
	esim_send(w, dst, 1u, w->dg, out.len);
	return true;
}

static bool server_polls(esim_world *w)
{
	bool any = false;
	uint32_t i;

	for (i = 0u; i < w->sc->npeers; i++) {
		esim_peer *p = &w->peer[i];
		uint32_t k;

		for (k = 0u; p->srv_live && k < POLLS_MAX && server_poll_one(w, p); k++) {
			any = true;
		}
	}
	return any;
}

static bool server_events(esim_world *w)
{
	uint32_t take = w->sc->server.take;
	uint32_t k = 0u;
	kpnp_server_event ev;

	if (w->now < w->s_take_at) {
		w->s_drained = false;
		return false;
	}
	w->s_take_at = w->now + w->sc->server.frame;
	while (take == 0u || k < take) {
		memset(&ev, 0, sizeof ev);
		ev.size = (uint32_t)sizeof ev;
		if (kpnp_server_next_event(w->s, &ev) != KPNP_OK) {
			w->s_drained = true;
			return k != 0u;
		}
		server_event(w, &ev);
		k++;
	}
	w->s_drained = false;
	return true;
}

static void server_pulls(esim_world *w)
{
	uint32_t i;

	for (i = 0u; i < w->sc->npeers; i++) {
		esim_peer *p = &w->peer[i];
		kpnp_conn_stats st;

		if (p->srv_live) {
			memset(&st, 0, sizeof st);
			st.size = (uint32_t)sizeof st;
			if (kpnp_server_conn_stats(w->s, p->cid, &st) == KPNP_OK) {
				p->s_pull = st;
				p->has_s_pull = true;
			}
		}
		if (p->level_due && p->srv_live) {
			server_level(w, p);
		}
	}
}

/* ---- a client's side ---- */

static void client_ext_base(esim_peer *p, const kpnp_ev_hello *h)
{
	size_t i;

	p->res.c_ext = h->ext_count;
	for (i = 0u; i < h->ext_count; i++) {
		const kpnp_ext_info *e = kpnp_strided_at(h->ext, i);

		if (e->base != 0u) {
			p->res.c_ext_block++;
			if (p->res.c_ext_base == 0u) {
				p->res.c_ext_base = e->base;
			}
		}
	}
}

static void client_closed(esim_world *w, esim_peer *p, const kpnp_client_event *ev)
{
	const kpnp_ev_closed *c = &ev->u.closed;

	p->res.c_closed++;
	p->res.c_cause = c->cause;
	p->res.c_reason = c->reason.v;
	p->res.c_close_diag = c->summary != NULL ? c->summary->close_diag : 0u;
	p->res.c_end_at = w->now;
	if (p->res.c_close_diag != 0u &&
		(p->c_last_kind != KPNP_CEV_DIAGNOSTIC || p->c_last_diag != p->res.c_close_diag)) {
		esim_breach(w, "%s: close_diag %" PRIu64 " without its DIAGNOSTIC event just before CLOSED", p->cfg->name,
			p->res.c_close_diag);
	}
	esim_line(w, "%s ev CLOSED cause=%u reason=%" PRIu64 " close_diag=%" PRIu64, p->cfg->name, c->cause, c->reason.v,
		p->res.c_close_diag);
	esim_check_summary(w, 'c', p, c->summary, p->has_c_pull ? &p->c_pull : NULL);
	if (c->summary != NULL && c->summary->stats != NULL) {
		p->res.c_sum = *c->summary->stats;
	}
	p->over = true;
	p->live = false;
	if (w->now < p->ended_at) {
		p->ended_at = w->now;
	}
}

static void client_event_kind(esim_world *w, esim_peer *p, const kpnp_client_event *ev)
{
	switch (ev->kind) {
	case KPNP_CEV_CONNECTED:
		p->res.c_connected++;
		client_ext_base(p, &ev->u.connected);
		esim_check_client_ext(w, p, &ev->u.connected);
		esim_line(w, "%s ev CONNECTED ext=%zu", p->cfg->name, ev->u.connected.ext_count);
		return;
	case KPNP_CEV_CLOSED:
		client_closed(w, p, ev);
		return;
	case KPNP_CEV_LEVEL:
		p->res.c_level++;
		esim_line(w, "%s ev LEVEL serial=%" PRIu64, p->cfg->name, ev->u.level.serial.v);
		return;
	case KPNP_CEV_CLASS:
		p->res.c_class++;
		p->res.c_bound += ev->u.cls.bound;
		esim_line(w, "%s ev CLASS %u bound=%u", p->cfg->name, ev->u.cls.id.v, ev->u.cls.bound);
		return;
	case KPNP_CEV_READY:
		p->res.c_ready++;
		esim_line(w, "%s ev READY serial=%" PRIu64, p->cfg->name, ev->u.ready.serial.v);
		if (kpnp_client_enter(p->c, ev->u.ready.serial) == KPNP_OK) {
			p->sent.enter++;
			p->sent.last = w->now;
		}
		return;
	default:
		p->res.c_param += ev->kind == KPNP_CEV_PARAM ? 1u : 0u;
		p->res.c_diag += ev->kind == KPNP_CEV_DIAGNOSTIC ? 1u : 0u;
		esim_line(w, "%s ev %u", p->cfg->name, ev->kind);
		return;
	}
}

static void client_event(esim_world *w, esim_peer *p, const kpnp_client_event *ev)
{
	w->events++;
	client_event_kind(w, p, ev);
	p->c_last_kind = ev->kind;
	p->c_last_diag = ev->kind == KPNP_CEV_DIAGNOSTIC ? ev->u.diagnostic.diag : 0u;
}

static bool client_events(esim_world *w, esim_peer *p)
{
	uint32_t k = 0u;
	kpnp_client_event ev;

	if (w->now < p->take_at) {
		p->drained = false;
		return false;
	}
	p->take_at = w->now + p->cfg->frame;
	while (!p->over && (p->cfg->take == 0u || k < p->cfg->take)) {
		memset(&ev, 0, sizeof ev);
		ev.size = (uint32_t)sizeof ev;
		if (kpnp_client_next_event(p->c, &ev) != KPNP_OK) {
			p->drained = true;
			return k != 0u;
		}
		client_event(w, p, &ev);
		k++;
	}
	p->drained = p->over;
	return true;
}

static bool client_poll_one(esim_world *w, esim_peer *p)
{
	kpnp_outgoing out;
	kpnp_result r;

	memset(&out, 0, sizeof out);
	out.size = (uint32_t)sizeof out;
	out.buf = kpnp_mspan_of(w->dg, sizeof w->dg);
	r = kpnp_client_poll(p->c, kpnp_time_of(w->now), &out);
	if (r != KPNP_OK) {
		if (r != KPNP_EMPTY) {
			esim_breach(w, "%s: client poll gave %d", p->cfg->name, (int)r);
		}
		return false;
	}
	if (!p->live) {
		esim_breach(w, "%s: the client sent a datagram before its answer", p->cfg->name);
	}
	if (p->c_got_close) {
		esim_breach(w, "%s: the client sent after it received the server's CLOSE", p->cfg->name);
	}
	esim_send(w, p, 0u, w->dg, out.len);
	return true;
}

static bool client_polls(esim_world *w, esim_peer *p)
{
	bool any = false;
	uint32_t k;

	for (k = 0u; p->c != NULL && p->asked && !p->over && !p->crashed && k < POLLS_MAX && client_poll_one(w, p); k++) {
		any = true;
	}
	return any;
}

static void client_pull(esim_peer *p)
{
	kpnp_conn_stats st;

	memset(&st, 0, sizeof st);
	st.size = (uint32_t)sizeof st;
	if (p->live && !p->over && kpnp_client_conn_stats(p->c, &st) == KPNP_OK) {
		p->c_pull = st;
		p->has_c_pull = true;
	}
}

/* A connectionless packet the client's engine received: the server's answer. */
static void client_answer(esim_world *w, esim_peer *p, const uint8_t *b, size_t n)
{
	char text[ESIM_REQ_BYTES];
	kpnp_answer_in in;
	kpnp_answer_out out;
	kpnp_result r;
	size_t len = n - 4u < sizeof text ? n - 4u : sizeof text - 1u;
	bool print;

	if (p->over || p->crashed) {
		return;
	}
	memcpy(text, b + 4, len);
	text[len] = '\0';
	print = len >= 6u && memcmp(text, "print\n", 6u) == 0;
	memset(&in, 0, sizeof in);
	in.size = (uint32_t)sizeof in;
	in.kind = print ? KPNP_AIN_PRINT : KPNP_AIN_CLIENT_CONNECT;
	in.line = print ? text + 6 : text;
	memset(&out, 0, sizeof out);
	out.size = (uint32_t)sizeof out;
	r = kpnp_client_answer(p->c, &in, kpnp_time_of(w->now), &out);
	esim_line(w, "%s answer r=%d aout=%u", p->cfg->name, (int)r, out.kind);
	if (r != KPNP_OK || out.kind == KPNP_AOUT_IGNORED) {
		return;
	}
	p->res.c_aout = out.kind;
	p->answered = true;
	if (out.kind == KPNP_AOUT_KPNP) {
		p->live = true;
		p->res.c_answer_at = w->now;
		if (p->c->conn.d == NULL) {
			esim_breach(w, "%s: no delivery after the accepting answer", p->cfg->name);
		} else if (p->c->conn.d->cfg.pacing.ignore_rate != 0u) {
			esim_breach(w, "%s: the client's delivery ignores the server's rate", p->cfg->name);
		}
	} else {
		p->over = true;
		p->ended_at = w->now;
	}
}

static void client_datagram(esim_world *w, esim_peer *p, const uint8_t *b, size_t n)
{
	kpnp_result r;

	if (!p->live || p->over) {
		esim_line(w, "%s drops len=%zu", p->cfg->name, n);
		return;
	}
	r = kpnp_client_datagram(p->c, kpnp_span_of(b, n), kpnp_time_of(w->now));
	p->res.c_datagrams += r == KPNP_OK ? 1u : 0u;
	p->c_got_close = p->c_got_close || (r == KPNP_OK && has_close(b, n));
	esim_line(w, "%s takes r=%d", p->cfg->name, (int)r);
}

/* The connect request: the line of protocol 32 padded to the configured size, then the word before its line
   feed. */
static void client_request(esim_world *w, esim_peer *p)
{
	char base[ESIM_REQ_BYTES];
	int head = snprintf(base, sizeof base, "\xff\xff\xff\xff" "connect 32 %u 5678 \"\\name\\%s", p->cfg->qport,
		p->cfg->name);
	size_t n = head > 0 ? (size_t)head : 0u;
	kpnp_result r;

	while (n + 2u < p->cfg->request && n + 2u < sizeof base) {
		base[n++] = 'x';
	}
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): packet bytes, the closing quote and line feed */
	memcpy(base + n, "\"\n", 2u);
	n += 2u;
	p->word.size = (uint32_t)sizeof p->word;
	r = kpnp_client_connect_word(p->c, n, &p->word);
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): the request's bytes, not a string */
	memcpy(p->req, base, n);
	if (r == KPNP_OK && p->word.len != 0u && n + p->word.len + 1u <= sizeof p->req) {
		p->req[n - 1u] = ' ';
		/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): the word's bytes; the line feed follows */
		memcpy(p->req + n, p->word.text, p->word.len);
		n += p->word.len;
		p->req[n++] = '\n';
	}
	p->req_n = n;
	esim_line(w, "%s word r=%d len=%u request=%zu", p->cfg->name, (int)r, p->word.len, n);
}

/* ---- arrivals ---- */

static bool newer(uint16_t s, uint16_t h)
{
	uint16_t d = (uint16_t)(s - h);

	return d >= 1u && d <= 32767u;
}

/* A KPNP datagram the server took from p: the rules of 4.2 and 5.2 that follow from it. */
static void server_took(esim_world *w, esim_peer *p, const kpnp_addr *from, const uint8_t *b, size_t n)
{
	sim_dg d;

	if (!sim_dg_open(&d, b, n) || !p->has_cid || d.conn != p->cid.v) {
		return;
	}
	p->srv_got = true;
	p->res.s_rx_at = w->now;
	p->s_got_close = p->s_got_close || has_close(b, n);
	if (!p->has_high || newer(d.seq, p->high_seq)) {
		p->high_seq = d.seq;
		p->has_high = true;
		p->send_to = *from;
	}
}

static void arrive_server(esim_world *w, esim_peer *p, const kpnp_addr *from, const uint8_t *b, size_t n)
{
	kpnp_result r = kpnp_server_datagram(w->s, from, kpnp_span_of(b, n), kpnp_time_of(w->now));
	bool kpnp = p->cfg->kind == ESIM_PEER_KPNP;

	esim_line(w, "s takes from %s port %u r=%d", p->cfg->name, (unsigned)from->port, (int)r);
	if (r == KPNP_NOT_MINE) {
		if (connless(b, n)) {
			esim_engine_connless(w, p, from, b, n);
			return;
		}
		p->res.s_not_mine += kpnp ? 1u : 0u;
		p->res.p_not_mine += kpnp ? 0u : 1u;
		if (kpnp && p->has_cid && (p->srv_live || w->now < p->srv_end_at + ESIM_HOLD_US)) {
			esim_breach(w, "%s: a datagram of a live connection went to protocol 32", p->cfg->name);
		}
		esim_engine_p32(w, p, from, b, n);
		return;
	}
	if (connless(b, n) || !kpnp) {
		esim_breach(w, "%s: a packet of protocol 32 was claimed (%d)", p->cfg->name, (int)r);
		return;
	}
	p->res.s_ok += r == KPNP_OK ? 1u : 0u;
	p->res.s_discarded += r == KPNP_DISCARDED ? 1u : 0u;
	if (r == KPNP_OK) {
		server_took(w, p, from, b, n);
	}
}

static void arrive(esim_world *w, uint32_t ix)
{
	esim_packet *k = &w->packets[ix];
	esim_peer *p = &w->peer[k->peer];

	if (k->dir == 0u) {
		arrive_server(w, p, &k->from, k->p, k->n);
	} else if (p->crashed) {
		esim_line(w, "%s is gone", p->cfg->name);
	} else if (p->cfg->kind == ESIM_PEER_P32) {
		esim_p32_receive(w, p, k->p, k->n);
	} else if (connless(k->p, k->n)) {
		client_answer(w, p, k->p, k->n);
	} else {
		client_datagram(w, p, k->p, k->n);
	}
	free(k->p);
	k->p = NULL;
}

/* ---- steps ---- */

static void step_connect(esim_world *w, esim_peer *p)
{
	if (p->cfg->kind == ESIM_PEER_P32) {
		esim_p32_connect(w, p);
		return;
	}
	if (p->crashed || p->over) {
		return;
	}
	client_request(w, p);
	p->asked = true;
	p->retry_at = p->cfg->retry != 0u ? w->now + p->cfg->retry : UINT64_MAX;
	esim_send(w, p, 0u, p->req, p->req_n);
}

static void step_forge(esim_world *w, esim_peer *p, const esim_step *s)
{
	static const kpnp_result WANT[] = {KPNP_DISCARDED, KPNP_NOT_MINE};
	uint32_t cid = s->has_cid != 0u ? s->cid : p->cid.v;
	uint8_t b[9];
	kpnp_addr from = esim_addr(s->host != 0u ? s->host : p->cfg->host, s->port != 0u ? s->port : p->addr.port);
	kpnp_result r;

	b[0] = 0x40u;
	b[1] = (uint8_t)cid;
	b[2] = (uint8_t)(cid >> 8);
	b[3] = (uint8_t)(cid >> 16);
	b[4] = (uint8_t)(cid >> 24);
	b[5] = (uint8_t)(FORGE_SEQ & 0xFFu);
	b[6] = (uint8_t)(FORGE_SEQ >> 8);
	b[7] = 0u; /* a PAD message: type 0, length 0 */
	b[8] = 0u;
	r = kpnp_server_datagram(w->s, &from, kpnp_span_of(b, sizeof b), kpnp_time_of(w->now));
	esim_line(w, "forge %s cid=%08" PRIx32 " host %u port %u r=%d", p->cfg->name, cid, (unsigned)from.ip[3],
		(unsigned)from.port, (int)r);
	if (r != WANT[s->want]) {
		esim_breach(w, "forge %s: kpnp_server_datagram gave %d, the rule wants %d", p->cfg->name, (int)r,
			(int)WANT[s->want]);
	}
	if (r == KPNP_NOT_MINE) {
		esim_engine_p32(w, p, &from, b, sizeof b);
	}
}

static void step_newlevel(esim_world *w)
{
	kpnp_result r = begin_level(w);
	uint32_t i;

	esim_line(w, "s newlevel r=%d", (int)r);
	for (i = 0u; r == KPNP_OK && i < w->sc->npeers; i++) {
		if (w->peer[i].srv_live && w->peer[i].srv_connected) {
			server_level(w, &w->peer[i]);
		}
	}
}

static kpnp_result step_param(esim_world *w, esim_peer *p, const esim_step *s)
{
	kpnp_param_change pc;
	kpnp_result r;

	memset(&pc, 0, sizeof pc);
	pc.size = (uint32_t)sizeof pc;
	pc.has_rate = 1u;
	pc.rate = kpnp_rate_of(s->arg);
	if (s->kind == ESIM_ST_PARAM) {
		r = kpnp_client_param(p->c, &pc);
		p->sent.param += r == KPNP_OK ? 1u : 0u;
	} else {
		r = kpnp_server_param(w->s, p->cid, &pc);
		p->sent.sparam += r == KPNP_OK ? 1u : 0u;
	}
	return r;
}

static kpnp_result step_client_call(esim_world *w, esim_peer *p, const esim_step *s)
{
	kpnp_result r = KPNP_E_STATE;

	if (p->c == NULL) {
		return KPNP_E_CLOSED;
	}
	if (s->kind == ESIM_ST_CONSOLE) {
		r = kpnp_client_console(p->c, s->text);
		p->sent.console += r == KPNP_OK ? 1u : 0u;
	} else if (s->kind == ESIM_ST_USERINFO) {
		r = kpnp_client_userinfo(p->c, s->text);
		p->sent.userinfo += r == KPNP_OK ? 1u : 0u;
	} else if (s->kind == ESIM_ST_CLOSE) {
		uint64_t reason = s->ext_rel != 0u ? p->res.c_ext_base + s->arg : s->arg;

		r = kpnp_client_close(p->c, kpnp_close_reason_of(reason), "bye");
		if (r == KPNP_OK && w->now < p->ended_at) {
			p->ended_at = w->now;
		}
		return r;
	}
	return r;
}

static kpnp_result step_server_call(esim_world *w, esim_peer *p, const esim_step *s)
{
	kpnp_result r;

	if (s->kind == ESIM_ST_SCLOSE) {
		r = kpnp_server_close(w->s, p->cid, kpnp_close_reason_of(s->arg), "bye");
		if (r == KPNP_OK && w->now < p->ended_at) {
			p->ended_at = w->now;
		}
		return r;
	}
	r = kpnp_server_cancel(w->s, p->cid);
	if (r == KPNP_OK) {
		p->srv_live = false;
		p->srv_end_at = w->now;
		esim_note_ended_cid(w, p->cid);
	}
	return r;
}

static void step(esim_world *w, const esim_step *s)
{
	esim_peer *p = &w->peer[s->peer];
	kpnp_result r = KPNP_OK;
	bool sent = true;

	switch (s->kind) {
	case ESIM_ST_CONNECT:
		step_connect(w, p);
		return;
	case ESIM_ST_NEWLEVEL:
		step_newlevel(w);
		return;
	case ESIM_ST_FORGE:
		step_forge(w, p, s);
		return;
	case ESIM_ST_MOVE:
		p->addr.port = (uint16_t)s->arg;
		esim_line(w, "%s moves to port %" PRIu64, p->cfg->name, s->arg);
		return;
	case ESIM_ST_CRASH:
		kpnp_client_destroy(p->c);
		p->c = NULL;
		p->crashed = p->over = true;
		p->live = false;
		esim_line(w, "%s crashes", p->cfg->name);
		return;
	case ESIM_ST_PARAM:
	case ESIM_ST_SPARAM:
		r = step_param(w, p, s);
		break;
	case ESIM_ST_SCLOSE:
	case ESIM_ST_CANCEL:
		r = step_server_call(w, p, s);
		sent = false;
		break;
	default:
		r = step_client_call(w, p, s);
		sent = s->kind != ESIM_ST_CLOSE; /* a close sends no message the events oracle counts */
		break;
	}
	if (sent && r == KPNP_OK) {
		p->sent.last = w->now;
	}
	esim_line(w, "step %u %s r=%d", (unsigned)s->kind, p->cfg->name, (int)r);
}

/* ---- the loop ---- */

/* A poll before an endpoint's wake time: nothing to send, and no event when its events were all taken. */
static void probe(esim_world *w)
{
	uint32_t i;
	kpnp_server_event sev;
	kpnp_client_event cev;

	if (kpnp_server_wake(w->s).v > w->now) {
		if (server_polls(w)) {
			esim_breach(w, "the server had a datagram before its wake time");
		}
		memset(&sev, 0, sizeof sev);
		sev.size = (uint32_t)sizeof sev;
		if (w->s_drained && kpnp_server_next_event(w->s, &sev) == KPNP_OK) {
			esim_breach(w, "the server queued an event before its wake time");
			server_event(w, &sev);
		}
	}
	for (i = 0u; i < w->sc->npeers; i++) {
		esim_peer *p = &w->peer[i];

		if (p->c == NULL || !p->asked || p->over || kpnp_client_wake(p->c).v <= w->now) {
			continue;
		}
		if (client_polls(w, p)) {
			esim_breach(w, "%s: the client had a datagram before its wake time", p->cfg->name);
		}
		memset(&cev, 0, sizeof cev);
		cev.size = (uint32_t)sizeof cev;
		if (p->drained && !p->over && kpnp_client_next_event(p->c, &cev) == KPNP_OK) {
			esim_breach(w, "%s: the client queued an event before its wake time", p->cfg->name);
			client_event(w, p, &cev);
		}
	}
}

static void retries(esim_world *w)
{
	uint32_t i;

	for (i = 0u; i < w->sc->npeers; i++) {
		esim_peer *p = &w->peer[i];

		if (p->asked && !p->answered && !p->crashed && p->cfg->retry != 0u && w->now >= p->retry_at) {
			p->retry_at = w->now + p->cfg->retry;
			esim_line(w, "%s asks again", p->cfg->name);
			esim_send(w, p, 0u, p->req, p->req_n);
		}
		if (p->cfg->kind == ESIM_PEER_P32) {
			esim_p32_turn(w, p);
		}
	}
}

static uint64_t min64(uint64_t a, uint64_t b)
{
	return a < b ? a : b;
}

/* When a host that left events untaken comes back. */
static uint64_t come_back(const esim_world *w, bool drained, uint64_t take_at)
{
	if (drained) {
		return UINT64_MAX;
	}
	return take_at > w->now ? take_at : w->now + ESIM_FRAME_US;
}

/* After a turn: the wake time of every endpoint is later than now; a host that left events comes back. */
static void after_turn(esim_world *w)
{
	uint32_t i;
	uint64_t back = come_back(w, w->s_drained, w->s_take_at);

	if (kpnp_server_wake(w->s).v <= w->now) {
		esim_breach(w, "the server's wake time %" PRIu64 " is not after a turn", kpnp_server_wake(w->s).v);
	}
	for (i = 0u; i < w->sc->npeers; i++) {
		esim_peer *p = &w->peer[i];

		if (p->c == NULL || !p->asked || p->over) {
			continue;
		}
		if (kpnp_client_wake(p->c).v <= w->now) {
			esim_breach(w, "%s: the client's wake time is not after a turn", p->cfg->name);
		}
		back = min64(back, come_back(w, p->drained, p->take_at));
	}
	if (back != UINT64_MAX && (w->frame_at <= w->now || back < w->frame_at)) {
		w->frame_at = back;
		if (!sim_clock_push(&w->clock, back, SIM_EV_POLL, 0u, 0u)) {
			esim_breach(w, "out of memory for the clock");
		}
	}
}

static void turn(esim_world *w)
{
	uint32_t round;
	uint32_t i;

	retries(w);
	for (round = 0u; round < 8u; round++) {
		bool any = server_polls(w);

		any = server_events(w) || any;
		for (i = 0u; i < w->sc->npeers; i++) {
			esim_peer *p = &w->peer[i];

			any = client_polls(w, p) || any;
			if (p->c != NULL && p->asked && !p->over) {
				any = client_events(w, p) || any;
			}
		}
		if (!any) {
			break;
		}
	}
	server_pulls(w);
	for (i = 0u; i < w->sc->npeers; i++) {
		client_pull(&w->peer[i]);
	}
	after_turn(w);
}

/* The next time anything happens: now only for an event of the clock queued at now. */
static uint64_t next_time(const esim_world *w)
{
	uint64_t t = UINT64_MAX;
	uint64_t at;
	uint32_t i;

	if (sim_clock_peek(&w->clock, &at) && at <= w->now) {
		return w->now;
	}
	t = min64(t, kpnp_server_wake(w->s).v);
	for (i = 0u; i < w->sc->npeers; i++) {
		const esim_peer *p = &w->peer[i];

		if (p->c != NULL && p->asked && !p->over) {
			t = min64(t, kpnp_client_wake(p->c).v);
		}
		if (p->asked && !p->answered && !p->crashed && p->cfg->retry != 0u) {
			t = min64(t, p->retry_at);
		}
		t = min64(t, esim_p32_wake(p));
	}
	if (sim_clock_peek(&w->clock, &at)) {
		t = min64(t, at);
	}
	return t <= w->now ? w->now + 1u : t;
}

static void run(esim_world *w)
{
	uint64_t loops = 0u;

	turn(w);
	for (;;) {
		uint64_t t = next_time(w);
		uint64_t at;
		sim_event e;

		if (t > w->sc->run_until) {
			break;
		}
		if (++loops > LOOP_MAX || w->breaches > BREACHES_MAX) {
			esim_breach(w, "the run stops: %s", loops > LOOP_MAX ? "it does not end" : "too many breaches");
			break;
		}
		w->now = t;
		probe(w);
		while (sim_clock_peek(&w->clock, &at) && at <= w->now && sim_clock_pop(&w->clock, &e)) {
			if (e.kind == SIM_EV_ARRIVE) {
				arrive(w, e.arg);
			} else if (e.kind == SIM_EV_SCRIPT) {
				step(w, &w->sc->step[e.arg]);
			}
		}
		turn(w);
	}
	w->now = w->sc->run_until;
}

/* ---- the end ---- */

static void trace_results(esim_world *w)
{
	uint32_t i;

	for (i = 0u; i < w->sc->npeers; i++) {
		const esim_peer *p = &w->peer[i];

		if (p->cfg->kind == ESIM_PEER_KPNP && p->rnd.calls != 0u) {
			esim_breach(w, "%s: the client drew %" PRIu64 " random numbers", p->cfg->name, p->rnd.calls);
		}
		esim_line(w, "end %s s: conn %" PRIu64 " closed %" PRIu64 " replaced %" PRIu64 " cause %" PRIu64 " reason %" PRIu64
			" diag %" PRIu64 " ok %" PRIu64 " discarded %" PRIu64 " not_mine %" PRIu64, p->cfg->name,
			p->res.s_connected, p->res.s_closed, p->res.s_replaced, p->res.s_cause, p->res.s_reason,
			p->res.s_close_diag, p->res.s_ok, p->res.s_discarded, p->res.s_not_mine);
		esim_line(w, "end %s c: aout %" PRIu64 " conn %" PRIu64 " level %" PRIu64 " ready %" PRIu64 " closed %" PRIu64
			" cause %" PRIu64 " reason %" PRIu64 " diag %" PRIu64, p->cfg->name, p->res.c_aout, p->res.c_connected,
			p->res.c_level, p->res.c_ready, p->res.c_closed, p->res.c_cause, p->res.c_reason, p->res.c_close_diag);
	}
	esim_line(w, "end server random calls %" PRIu64, w->srnd.calls);
}

static void teardown(esim_world *w)
{
	uint32_t i;
	size_t k;

	for (i = 0u; i < w->sc->npeers; i++) {
		kpnp_client_destroy(w->peer[i].c);
		w->peer[i].c = NULL;
	}
	kpnp_server_destroy(w->s);
	w->s = NULL;
	if (!kpnp_test_alloc_clean(w->alloc)) {
		char text[128];

		kpnp_test_alloc_describe(w->alloc, text, sizeof text);
		esim_breach(w, "memory left at the end: %s", text);
	}
	(void)kpnp_test_alloc_drain(w->alloc);
	for (k = 0u; k < w->npackets; k++) {
		free(w->packets[k].p);
	}
	free(w->packets);
	free(w->ended);
}

void esim_execute(const esim_scenario *sc, esim_report *rep)
{
	esim_world *w = calloc(1u, sizeof *w);
	kpnp_test_alloc *a = calloc(1u, sizeof *a);

	memset(rep, 0, sizeof *rep);
	rep->status = ESIM_FAILED;
	if (w == NULL || a == NULL) {
		snprintf(rep->text, sizeof rep->text, "out of memory");
		free(w);
		free(a);
		return;
	}
	w->sc = sc;
	w->alloc = a;
	kpnp_test_alloc_init(a, 0u, 0u);
	sim_clock_init(&w->clock);
	sim_trace_init(&w->trace);
	sim_trace_line(&w->trace, "scenario %s seed %" PRIu64, sc->name, sc->seed);
	if (setup(w)) {
		run(w);
		trace_results(w);
		esim_check_accounts(w);
		esim_check_expects(w);
	} else {
		esim_breach(w, "the endpoints could not be set up");
	}
	teardown(w);
	if (w->trace.failed) {
		esim_breach(w, "out of memory for the trace");
	}
	sim_trace_hash(&w->trace, rep->hash);
	rep->trace = w->trace.buf;
	rep->trace_len = w->trace.len;
	rep->events = w->events;
	rep->datagrams = w->datagrams;
	rep->status = w->breaches == 0u ? ESIM_OK : ESIM_FAILED;
	snprintf(rep->text, sizeof rep->text, "%.200s (%" PRIu64 " breaches)", w->first, w->breaches);
	sim_clock_free(&w->clock);
	free(w);
	free(a);
}
