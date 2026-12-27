/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The world of the endpoint simulator (esim_world.h): the shared helpers, the links, setting up, the run's loop and
   its end. The server's side is in esim_server.c, a client's in esim_client.c and the scenario's steps in
   esim_step.c. */

#include "esim_world.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esim_lab.h"
#include "esim_repl.h"
#include "sim_dg.h"

#define HASHFETCH "KP_DRAFT_HASHFETCH_1"
#define LOOP_MAX UINT64_C(20000000)
#define TEXT_SHOWN 40u
#define MSG_SHOWN 64u   /* the most one message adds to a datagram's line */
#define BREACHES_MAX 100u
/* The most connections the server's due list may name (as esim_server.c's). */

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
	if (!w->trace_off) {
		sim_trace_line(&w->trace, "t=%" PRIu64 " BREACH %s", w->now, text);
	}
}

void esim_line(esim_world *w, const char *fmt, ...)
{
	char text[ESIM_REPORT_BYTES * 2u];
	va_list ap;

	if (w->trace_off) {
		return;
	}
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

bool esim_same_addr(const kpnp_addr *a, const kpnp_addr *b)
{
	return a->family == b->family && a->port == b->port && memcmp(a->ip, b->ip, sizeof a->ip) == 0;
}

esim_peer *esim_peer_at(esim_world *w, const kpnp_addr *a)
{
	uint32_t i;

	for (i = 0u; i < w->sc->npeers; i++) {
		if (!w->peer[i].crashed && esim_same_addr(&w->peer[i].addr, a)) {
			return &w->peer[i];
		}
	}
	return NULL;
}

esim_peer *esim_peer_of_cid(esim_world *w, kpnp_conn_id c)
{
	esim_peer *found = NULL;
	uint32_t i;

	for (i = 0u; i < w->sc->npeers; i++) {
		esim_peer *p = &w->peer[i];

		if (!p->has_cid || p->cid.v != c.v) {
			continue;
		}
		if (p->srv_live) {
			return p;
		}
		if (found == NULL || p->res.s_answer_at > found->res.s_answer_at) {
			found = p;
		}
	}
	return found;
}

bool esim_connless(const uint8_t *b, size_t n)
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

	if (esim_connless(b, n)) {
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

bool esim_has_close(const uint8_t *b, size_t n)
{
	sim_dg d;
	sim_msg m;

	if (esim_connless(b, n) || !sim_dg_open(&d, b, n)) {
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
	bool cl = esim_connless(b, n);
	uint64_t ix = cl ? (dir == 0u ? p->n_connect++ : p->n_answer++) : p->n_dg[dir]++;
	uint64_t cx = !cl && esim_has_close(b, n) ? p->n_close[dir]++ : UINT64_MAX;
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
	bool close = esim_has_close(b, n);

	if (esim_connless(b, n) || p->cfg->kind != ESIM_PEER_KPNP) {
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
		return; /* before the lab's count: a lab scene loses datagrams on its links, never by a drop rule */
	}
	sim_link_send(&p->link[dir], w->now, n, &o);
	esim_lab_sent(w, p->index, dir, b, n, &o);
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
	kpnp_result r;

	memset(c, 0, sizeof c);
	c[0].size = c[1].size = (uint32_t)sizeof c[0];
	c[0].id = kpnp_class_id_of(1u);
	c[0].kind = KPNP_KIND_PLAYER;
	c[0].name = "kp.player";
	c[1].id = kpnp_class_id_of(2u);
	c[1].kind = KPNP_KIND_INPUT;
	c[1].name = "kp.input";
	ESIM_TIMED(w, ESIM_PH_S_LEVEL, ESIM_LAB_SERVER, r = kpnp_server_classes(w->s, c, 2u));
	return r;
}

/* Begins the server's next level (map m1, m2, ...) and declares its classes. */
kpnp_result esim_begin_level(esim_world *w)
{
	static const char *const MAPS[] = {"m1", "m2", "m3", "m4", "m5", "m6", "m7", "m8"};
	kpnp_result r;

	if (w->repl != NULL) {
		return esim_repl_begin_level(w);
	}
	w->level.map = MAPS[w->levels_begun % 8u];
	w->levels_begun++;
	ESIM_TIMED(w, ESIM_PH_S_LEVEL, ESIM_LAB_SERVER, r = kpnp_server_level_begin(w->s, &w->level));
	return r == KPNP_OK ? declare_classes(w) : r;
}

static bool create_server(esim_world *w)
{
	kpnp_server_config cfg;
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
	cfg.level_arena_budget = 0u; /* the default: a harness has no use for a ceiling below it */
	cfg.software = "esim server 1";
	esim_repl_server_config(w, &cfg);
	memset(&w->level, 0, sizeof w->level);
	w->level.size = (uint32_t)sizeof w->level;
	w->level.flags = sc->open != 0u ? KPNP_LEVEL_OPEN : 0u;
	w->level.tick_len = kpnp_dur_of(100000u);
	w->level.game = "main";
	w->level.title = "Level";
	w->level.movement = "kp.pmove";
	return kpnp_server_create(&cfg, &w->s) == KPNP_OK && esim_begin_level(w) == KPNP_OK;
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
	cfg.level_arena_budget = 0u; /* the default: a harness has no use for a ceiling below it */
	cfg.software = "esim client 1";
	cfg.versions = VERSIONS;
	cfg.version_count = 1u;
	esim_repl_client_config(w, p, &cfg);
	if (kpnp_client_create(&cfg, &p->c) != KPNP_OK) {
		return false;
	}
	if (w->repl != NULL) {
		return esim_repl_client_bind(w, p) == KPNP_OK;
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
	if (!esim_repl_create(w) || !create_server(w)) {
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

/* A copy of the packet is read: a send while it is handled can grow (move) the array of packets. */
static void arrive(esim_world *w, uint32_t ix)
{
	esim_packet k = w->packets[ix];
	esim_peer *p = &w->peer[k.peer];

	esim_lab_arrived(w, k.peer, k.dir, k.p, k.n);
	if (k.dir == 0u) {
		esim_arrive_server(w, p, &k.from, k.p, k.n);
	} else if (p->crashed) {
		esim_line(w, "%s is gone", p->cfg->name);
	} else if (p->cfg->kind == ESIM_PEER_P32) {
		esim_p32_receive(w, p, k.p, k.n);
	} else if (esim_connless(k.p, k.n)) {
		esim_client_answer(w, p, k.p, k.n);
	} else {
		esim_client_datagram(w, p, k.p, k.n);
	}
	free(k.p);
	w->packets[ix].p = NULL;
}

/* ---- the loop ---- */

/* The event an endpoint's poll gives before its wake time, when its events were all taken: KPNP_EMPTY, with no call,
   when they were not. The call is the lab's "events" phase. */
static kpnp_result probe_server_event(esim_world *w, kpnp_server_event *sev)
{
	kpnp_result er = KPNP_EMPTY;

	if (w->s_drained) {
		memset(sev, 0, sizeof *sev);
		sev->size = (uint32_t)sizeof *sev;
		ESIM_TIMED(w, ESIM_PH_S_EVENTS, ESIM_LAB_SERVER, er = kpnp_server_next_event(w->s, sev));
	}
	return er;
}

static kpnp_result probe_client_event(esim_world *w, esim_peer *p, kpnp_client_event *cev)
{
	kpnp_result er = KPNP_EMPTY;

	if (p->drained && !p->over) {
		memset(cev, 0, sizeof *cev);
		cev->size = (uint32_t)sizeof *cev;
		ESIM_TIMED(w, ESIM_PH_C_EVENTS, p->index, er = kpnp_client_next_event(p->c, cev));
	}
	return er;
}

/* Whether a poll of p's connection gives a datagram; one it gives is dropped (the run has failed). Not timed: the
   lab's server polls are the ones the due list asks for. */
static bool server_sends(esim_world *w, const esim_peer *p)
{
	kpnp_outgoing out;
	kpnp_addr to;
	kpnp_result r;

	memset(&out, 0, sizeof out);
	out.size = (uint32_t)sizeof out;
	out.buf = kpnp_mspan_of(w->dg, sizeof w->dg);
	memset(&to, 0, sizeof to);
	to.size = (uint32_t)sizeof to;
	r = kpnp_server_poll(w->s, p->cid, kpnp_time_of(w->now), &out, &to);
	return r == KPNP_OK;
}

/* 5.5: a poll of each live connection the server's due list leaves out at now has nothing to send and queues no
   event, the server's events having all been taken. before_wake: the caller found now before the server's wake
   time, so nothing may be due at all. */
static void probe_left_out(esim_world *w, bool before_wake)
{
	kpnp_conn_id ids[ESIM_DUE_MAX];
	kpnp_server_event sev;
	uint32_t i;
	size_t n = esim_server_due(w, ids, false);

	if (before_wake && n != 0u) {
		esim_breach(w, "the server's due list named %u connections before its wake time", (unsigned)n);
	}
	for (i = 0u; i < w->sc->npeers; i++) {
		const esim_peer *p = &w->peer[i];

		if (p->srv_live && !esim_listed(ids, n, p->cid) && server_sends(w, p)) {
			esim_breach(w, "%s: the server had a datagram its due list left out", p->cfg->name);
		}
	}
	if (probe_server_event(w, &sev) == KPNP_OK) {
		esim_breach(w, "the server queued an event (of whichever connection) at the polls its due list left out");
		esim_server_event(w, &sev);
	}
}

/* A poll before an endpoint's wake time: nothing to send, and no event when its events were all taken. With frames
   (a bit a client, see frames_alone) only those clients are probed: theirs is the only turn. */
static void probe(esim_world *w, uint64_t frames)
{
	uint32_t i;
	kpnp_client_event cev;

	if (frames == 0u && !w->due_only && kpnp_server_wake(w->s).v > w->now) {
		probe_left_out(w, true);
	}
	for (i = 0u; i < w->sc->npeers; i++) {
		esim_peer *p = &w->peer[i];

		if (p->c == NULL || !p->asked || p->over || kpnp_client_wake(p->c).v <= w->now ||
			(frames != 0u && ((frames >> i) & 1u) == 0u)) {
			continue;
		}
		if (esim_client_polls(w, p, false)) {
			esim_breach(w, "%s: the client had a datagram before its wake time", p->cfg->name);
		}
		if (probe_client_event(w, p, &cev) == KPNP_OK) {
			esim_breach(w, "%s: the client queued an event before its wake time", p->cfg->name);
			esim_client_event(w, p, &cev);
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

/* The statistics of the clients in frames (a bit each), kept for the summary oracle; a timed run has no oracle. */
static void pull_clients(esim_world *w, uint64_t frames)
{
	uint32_t i;

	if (esim_lab_pulls_idle(w)) {
		return;
	}
	for (i = 0u; i < w->sc->npeers; i++) {
		if (((frames >> i) & 1u) != 0u) {
			esim_client_pull(&w->peer[i]);
		}
	}
}

/* The rounds of a whole turn: the server's polls and events, then each client's, until none has anything (at most
   eight). */
static void turn_rounds(esim_world *w)
{
	uint32_t round;
	uint32_t i;

	for (round = 0u; round < 8u; round++) {
		bool any = esim_server_polls(w);

		any = esim_server_events(w) || any;
		for (i = 0u; i < w->sc->npeers; i++) {
			esim_peer *p = &w->peer[i];

			any = esim_client_polls(w, p, true) || any;
			if (p->c != NULL && p->asked && !p->over) {
				any = esim_client_events(w, p) || any;
			}
		}
		if (!any) {
			break;
		}
	}
}

static void turn(esim_world *w)
{
	retries(w);
	turn_rounds(w);
	if (!esim_lab_pulls_idle(w) && !w->due_only) {
		probe_left_out(w, false); /* the connections the turn did not poll; a timed repeat runs no oracle */
	}
	esim_server_pulls(w);
	pull_clients(w, ~UINT64_C(0));
	after_turn(w);
}

/* After the frames of some client engines and nothing else: the turn of those clients alone. A frame's command
   leaves at the client's poll and the server takes it at its own turn (the datagram's arrival, its wake time, a
   tick), as an engine's server does; a whole turn after every frame would poll the server and every client at each
   client's frame. frames holds a bit for each client. */
static void turn_clients(esim_world *w, uint64_t frames)
{
	uint32_t round;
	uint32_t i;

	retries(w);
	for (round = 0u; round < 8u; round++) {
		bool any = false;

		for (i = 0u; i < w->sc->npeers; i++) {
			esim_peer *p = &w->peer[i];

			if (((frames >> i) & 1u) == 0u) {
				continue;
			}
			any = esim_client_polls(w, p, true) || any;
			if (p->c != NULL && p->asked && !p->over) {
				any = esim_client_events(w, p) || any;
			}
		}
		if (!any) {
			break;
		}
	}
	pull_clients(w, frames);
	after_turn(w);
}

/* Whether an endpoint other than the clients in frames is due now: the server's wake time, another client's, a
   request to repeat or a protocol 32 packet. Then the turn is a whole one. */
static bool others_due(const esim_world *w, uint64_t frames)
{
	uint32_t i;

	if (kpnp_server_wake(w->s).v <= w->now) {
		return true;
	}
	for (i = 0u; i < w->sc->npeers; i++) {
		const esim_peer *p = &w->peer[i];
		bool mine = ((frames >> i) & 1u) != 0u;

		if (!mine && p->c != NULL && p->asked && !p->over && kpnp_client_wake(p->c).v <= w->now) {
			return true;
		}
		if ((p->asked && !p->answered && !p->crashed && p->cfg->retry != 0u && p->retry_at <= w->now) ||
			esim_p32_wake(p) <= w->now) {
			return true;
		}
	}
	return false;
}

/* The clients (a bit each) whose frames are all the clock holds for now, when nothing else is due now either; else 0,
   and the turn is a whole one. The clock's queue is read in place: it is a heap, so every event of now is looked
   at. */
static uint64_t frames_alone(const esim_world *w)
{
	uint64_t frames = 0u;
	size_t k;

	_Static_assert(ESIM_MAX_PEERS <= 64u, "a bit for each client");
	for (k = 0u; k < w->clock.count; k++) {
		const sim_event *e = &w->clock.heap[k];

		if (e->at > w->now) {
			continue;
		}
		if (e->kind != SIM_EV_APP || e->side == 0u) {
			return 0u;
		}
		frames |= UINT64_C(1) << (e->side - 1u);
	}
	return frames != 0u && !others_due(w, frames) ? frames : 0u;
}

/* The events of the clock queued at now. */
static void take_clock(esim_world *w)
{
	uint64_t at;
	sim_event e;

	while (sim_clock_peek(&w->clock, &at) && at <= w->now && sim_clock_pop(&w->clock, &e)) {
		if (e.kind == SIM_EV_ARRIVE) {
			arrive(w, e.arg);
		} else if (e.kind == SIM_EV_SCRIPT) {
			esim_run_step(w, &w->sc->step[e.arg]);
		} else if (e.kind == SIM_EV_APP) {
			esim_repl_app(w, e.side);
		}
	}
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
		uint64_t frames;

		if (t > w->sc->run_until) {
			break;
		}
		if (++loops > LOOP_MAX || w->breaches > BREACHES_MAX) {
			esim_breach(w, "the run stops: %s", loops > LOOP_MAX ? "it does not end" : "too many breaches");
			break;
		}
		w->now = t;
		frames = frames_alone(w);
		probe(w, frames);
		take_clock(w);
		if (frames != 0u) {
			turn_clients(w, frames);
		} else {
			turn(w);
		}
	}
	w->now = w->sc->run_until;
}

/* ---- the end ---- */

static void trace_results(esim_world *w)
{
	uint32_t i;

	for (i = 0u; i < w->sc->npeers; i++) {
		const esim_peer *p = &w->peer[i];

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
	esim_repl_destroy(w);
	esim_lab_destroy(w);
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


/* The lab mode's switches, before anything is set up. */
static void lab_switches(esim_world *w, const esim_lab_cfg *lab)
{
	w->trace_off = !lab->trace;
	w->judge_off = !lab->judge;
	w->plain_alloc = lab->plain_alloc;
}

static void execute(const esim_scenario *sc, const esim_lab_cfg *lab, bool due_only, uint32_t wake_oracle,
	esim_report *rep)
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
	w->due_only = due_only;
	w->wake_every = wake_oracle;
	kpnp_test_alloc_init(a, 0u, 0u);
	sim_clock_init(&w->clock);
	sim_trace_init(&w->trace);
	if (lab != NULL) {
		lab_switches(w, lab);
	}
	if (!w->trace_off) {
		sim_trace_line(&w->trace, "scenario %s seed %" PRIu64, sc->name, sc->seed);
	}
	if ((lab == NULL || esim_lab_create(w, lab)) && setup(w)) {
		run(w);
		trace_results(w);
		printf("measure %s: server polls %" PRIu64 ", %" PRIu64 " of them sent nothing; client polls %" PRIu64
		       ", %" PRIu64 " of them sent nothing\n",
		       sc->name, w->s_polled, w->s_polled_empty, w->c_polled, w->c_polled_empty);
		esim_repl_end(w);
		esim_check_clients(w);
		esim_check_accounts(w);
		esim_check_expects(w);
		if (!esim_lab_finish(w)) {
			esim_breach(w, "the lab's files could not be written");
		}
	} else {
		esim_breach(w, "the endpoints could not be set up");
	}
	teardown(w);
	if (w->trace.failed) {
		esim_breach(w, "out of memory for the trace");
	}
	if (!w->trace_off) {
		sim_trace_hash(&w->trace, rep->hash);
	}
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

void esim_execute(const esim_scenario *sc, bool due_only, uint32_t wake_oracle, esim_report *rep)
{
	execute(sc, NULL, due_only, wake_oracle, rep);
}

void esim_execute_lab(const esim_scenario *sc, const esim_lab_cfg *lab, esim_report *rep)
{
	execute(sc, lab, false, 0u, rep);
}
