/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The lab mode's memory figures (esim_lab.h): the live bytes of the server's allocator and the clients' sampled
   once a virtual second, the live bytes 60 s after each level start and their slope, the allocation calls in the
   steady window (those of a level begun inside it apart), and the server's memory split (tick store, connections,
   levels). This file and esim_lab_work.c alone read the server's internals: here the split, and for esim_lab.c the
   no-base count of a connection, the server's diagnostic counts and the encoder's direct records. Memory is the same
   on every repeat of one build and differs between builds with the pointer width, so the figures are only ever
   compared at an equal width.

   Allocation calls are read at each server tick, so a call is placed in the steady or the level count, and its
   time in allocs_last_us, to the tick after it. Live bytes are read at a server tick too: a level begun in the last
   60 s of the run gives no reading. The counted work is esim_lab_work.c's. */

#include "esim_lab_priv.h"

#include <string.h>

#include "conn/kpnp_delivery_impl.h"
#include "conn/kpnp_session.h"
#include "conn/kpnp_session_snap_tx.h"
#include "endpoint/kpnp_endpump.h"
#include "endpoint/kpnp_server_impl.h"
#include "esim_repl.h"
#include "kpnp/arena.h"
#include "sm/kpnp_streams.h"

enum { SPLIT_TICK_STORE, SPLIT_CONNS, SPLIT_LEVELS };

bool esim_lab_mem_reserve(struct esim_lab *l, uint64_t seconds)
{
	size_t cap = seconds + 2u > LAB_SERIES_MAX ? LAB_SERIES_MAX : (size_t)seconds + 2u;

	return lab_series_reserve(&l->mem.server_lvl, cap) && lab_series_reserve(&l->mem.client_lvl, cap) &&
		lab_series_reserve(&l->mem.lvl_at, cap);
}

void esim_lab_mem_free(struct esim_lab *l)
{
	lab_series_free(&l->mem.server_lvl);
	lab_series_free(&l->mem.client_lvl);
	lab_series_free(&l->mem.lvl_at);
}

/* The most live (or peak) bytes of any client's allocator. */
static size_t client_most(const esim_world *w, bool peak)
{
	size_t most = 0u;
	uint32_t i;

	for (i = 0u; i < w->sc->npeers; i++) {
		size_t live;
		size_t top;
		size_t v;

		esim_repl_mem(w, i, &live, &top);
		v = peak ? top : live;
		most = v > most ? v : most;
	}
	return most;
}

/* The calls one allocator made since it was last read, into the steady or the level count. */
static void allocs_take(lab_allocs *a, const lab_alloc *from, bool level, uint64_t now)
{
	uint64_t n = from != NULL ? lab_alloc_since_mark(from) : 0u;
	uint64_t d = n - a->seen;

	a->seen = n;
	if (d == 0u) {
		return;
	}
	if (level) {
		a->level += d;
	} else {
		a->steady += d;
		a->last_us = now;
	}
}

static void allocs_read(esim_world *w, struct esim_lab *l)
{
	const esim_repl *r = w->repl;
	uint32_t i;

	if (l->lvl_busy && w->now >= l->lvl_until) {
		l->lvl_busy = false;
	}
	allocs_take(&l->mem.server, r->splain, l->lvl_busy, w->now);
	for (i = 0u; i < w->sc->npeers && i < ESIM_MAX_PEERS; i++) {
		allocs_take(&l->mem.client[i], r->peer[i].plain, l->lvl_busy, w->now);
	}
}

void esim_lab_mem_steady(esim_world *w)
{
	const esim_repl *r = w->repl;
	uint32_t i;

	if (r == NULL || !w->plain_alloc) {
		return;
	}
	lab_alloc_mark(r->splain);
	for (i = 0u; i < w->sc->npeers; i++) {
		if (r->peer[i].plain != NULL) {
			lab_alloc_mark(r->peer[i].plain);
		}
	}
}

/* A connection's block by part, in bytes, read from the first connection that holds one (every connection is made
   from the same configuration): stream 0's send queue, stream 1's, the receive streams (ring, bitmap and message
   buffer), the direct queue, the session (its scratch, hold queue and parameters at their most), the rest of
   delivery (the send streams' segment tables, the acknowledgement window, pacing, counts), the endpoint's own
   (the datagram buffer and the peer's limits), what the block has left, and the block. */
enum { CP_S0, CP_S1, CP_RX, CP_DIRECT, CP_SESSION, CP_DELIVERY, CP_ENDPOINT, CP_FREE, CP_BLOCK, CP_COUNT };

_Static_assert(CP_COUNT == LAB_CONN_PARTS, "the parts of a connection's block the lab keeps");

static void conn_parts_read(const kpnp_server *s, uint64_t out[CP_COUNT])
{
	size_t i;

	for (i = 0u; i < s->n_slots; i++) {
		const kpnp_srv_slot *x = &s->slot[i];
		const kpnp_delivery *d = x->has_mem ? x->conn.d : NULL;
		kpnp_params_config pc;
		uint64_t rx;
		uint64_t named;

		if (d == NULL || x->conn.sess == NULL) {
			continue;
		}
		kpnp_srv_session_config(s, x, &pc);
		rx = (d->rx[0] != NULL ? 1u : 0u) + (d->rx[1] != NULL ? 1u : 0u);
		rx *= kpnp_stream_rx_size(d->cfg.own.window, d->cfg.own.max_message);
		out[CP_S0] = d->cfg.send_queue[0];
		out[CP_S1] = d->tx[1] != NULL ? d->cfg.send_queue[1] : 0u;
		out[CP_RX] = rx;
		out[CP_DIRECT] = d->cfg.direct_queue;
		out[CP_SESSION] = kpnp_session_need(&pc);
		named = out[CP_S0] + out[CP_S1] + out[CP_RX] + out[CP_DIRECT];
		out[CP_DELIVERY] = kpnp_delivery_size(&d->cfg) - named;
		out[CP_ENDPOINT] = kpnp_endpump_conn_extra();
		out[CP_BLOCK] = s->conn_budget;
		named += out[CP_SESSION] + out[CP_DELIVERY] + out[CP_ENDPOINT];
		out[CP_FREE] = out[CP_BLOCK] > named ? out[CP_BLOCK] - named : 0u;
		return;
	}
}

/* The server's memory by owner, in bytes the allocator holds: the tick store's arena (the store, the encoder and
   the parts being made), the connections' fixed blocks, and the level arena with every connection's level blocks. */
static void split_read(const kpnp_server *s, uint64_t out[3])
{
	size_t i;

	out[SPLIT_TICK_STORE] = s->tick_on ? kpnp_arena_held(&s->tick_arena) : 0u;
	out[SPLIT_CONNS] = (uint64_t)s->n_mem * s->conn_budget;
	out[SPLIT_LEVELS] = s->have_level ? kpnp_arena_held(&s->level_arena) : 0u;
	for (i = 0u; i < s->n_slots; i++) {
		unsigned k;

		for (k = 0u; k < 2u; k++) {
			out[SPLIT_LEVELS] += s->slot[i].lvl[k].has_block ? kpnp_arena_held(&s->slot[i].lvl[k].block) : 0u;
		}
	}
}

/* A level begun since the last sample waits for its minute. */
static void note_level(lab_mem *m, const esim_repl *r, uint64_t now)
{
	if (r->gen == m->gen_seen) {
		return;
	}
	m->gen_seen = r->gen;
	if (m->npend < LAB_PENDING) {
		m->pend_at[m->npend++] = now + LAB_LEVEL_AGE_US;
	}
}

/* The level starts whose minute has passed: the live bytes now. */
static void take_levels(esim_world *w, lab_mem *m)
{
	size_t live;
	size_t peak;
	size_t done = 0u;
	size_t k;

	esim_repl_mem(w, ESIM_LAB_SERVER, &live, &peak);
	while (done < m->npend && m->pend_at[done] <= w->now) {
		lab_series_add(&m->server_lvl, live);
		lab_series_add(&m->client_lvl, client_most(w, false));
		lab_series_add(&m->lvl_at, w->now);
		done++;
	}
	m->npend -= done;
	for (k = 0u; k < m->npend; k++) {
		m->pend_at[k] = m->pend_at[k + done];
	}
}

void esim_lab_mem_sample(esim_world *w)
{
	struct esim_lab *l = w == NULL ? NULL : w->lab;
	const esim_repl *r = w == NULL ? NULL : w->repl;
	lab_mem *m;
	size_t live;
	size_t peak;

	if (l == NULL || r == NULL || !w->plain_alloc) {
		return;
	}
	m = &l->mem;
	if (l->steady) {
		allocs_read(w, l);
	}
	if (w->now < m->next_us) {
		return;
	}
	m->next_us = w->now + UINT64_C(1000000);
	note_level(m, r, w->now);
	take_levels(w, m);
	esim_repl_mem(w, ESIM_LAB_SERVER, &live, &peak);
	if (live > m->split_live) {
		m->split_live = live;
		split_read(w->s, m->split);
		conn_parts_read(w->s, m->conn_parts);
	}
}

/* Growth in bytes an hour between the first and the last level's reading; 0 for no growth. Called with two
   readings or more (the member is left out with fewer). */
static uint64_t slope_per_hour(const lab_series *lvl, const lab_series *at)
{
	uint64_t first;
	uint64_t last;
	uint64_t secs;

	first = lvl->v[0];
	last = lvl->v[lvl->n - 1u];
	secs = (at->v[at->n - 1u] - at->v[0]) / UINT64_C(1000000);
	return last > first && secs > 0u ? (last - first) * UINT64_C(3600) / secs : 0u;
}

/* One side's figures of the "memory" member. */
typedef struct side_fig {
	size_t peak, end;
	const lab_series *lvl; /* its live bytes a minute after each level start */
	lab_allocs allocs;     /* its allocation calls in the steady window (a client side: the most of any client) */
} side_fig;

static void side_json(lab_json *j, const char *key, const side_fig *f, const lab_series *at, bool plain)
{
	size_t i;

	lab_json_object(j, key);
	lab_json_u64(j, "peak", f->peak);
	lab_json_u64(j, "end", f->end);
	if (plain) {
		lab_json_array(j, "per_level");
		for (i = 0u; i < f->lvl->n; i++) {
			lab_json_u64(j, NULL, f->lvl->v[i]);
		}
		lab_json_end(j);
		if (f->lvl->n >= 2u && at->n >= 2u) {
			lab_json_u64(j, "slope_per_hour", slope_per_hour(f->lvl, at));
		}
		lab_json_u64(j, "allocs_steady", f->allocs.steady);
		lab_json_u64(j, "allocs_level", f->allocs.level);
		lab_json_u64(j, "allocs_last_us", f->allocs.last_us);
	}
	lab_json_end(j);
}

/* The most of any client: each count is its own largest (they may come from different clients). */
static lab_allocs client_allocs_most(const esim_world *w, const struct esim_lab *l)
{
	lab_allocs most;
	uint32_t i;

	memset(&most, 0, sizeof most);
	for (i = 0u; i < w->sc->npeers && i < ESIM_MAX_PEERS; i++) {
		const lab_allocs *a = &l->mem.client[i];

		most.steady = a->steady > most.steady ? a->steady : most.steady;
		most.level = a->level > most.level ? a->level : most.level;
		most.last_us = a->last_us > most.last_us ? a->last_us : most.last_us;
	}
	return most;
}

/* "conn_parts": one connection's block by part (conn_parts_read), as the split was read. */
static void json_conn_parts(lab_json *j, const uint64_t *p)
{
	lab_json_object(j, "conn_parts");
	lab_json_u64(j, "s0_queue", p[CP_S0]);
	lab_json_u64(j, "s1_queue", p[CP_S1]);
	lab_json_u64(j, "rx_streams", p[CP_RX]);
	lab_json_u64(j, "direct_queue", p[CP_DIRECT]);
	lab_json_u64(j, "session", p[CP_SESSION]);
	lab_json_u64(j, "delivery_other", p[CP_DELIVERY]);
	lab_json_u64(j, "endpoint", p[CP_ENDPOINT]);
	lab_json_u64(j, "free", p[CP_FREE]);
	lab_json_u64(j, "block", p[CP_BLOCK]);
	lab_json_end(j);
}

void esim_lab_mem_json(const esim_world *w, lab_json *j)
{
	const struct esim_lab *l = w->lab;
	side_fig srv;
	side_fig cli;

	if (l == NULL || w->repl == NULL) {
		return;
	}
	srv = (side_fig){0u, 0u, &l->mem.server_lvl, l->mem.server};
	cli = (side_fig){0u, 0u, &l->mem.client_lvl, client_allocs_most(w, l)};
	lab_json_object(j, "memory");
	esim_repl_mem(w, ESIM_LAB_SERVER, &srv.end, &srv.peak);
	cli.peak = client_most(w, true);
	cli.end = client_most(w, false);
	side_json(j, "server", &srv, &l->mem.lvl_at, w->plain_alloc);
	side_json(j, "client_max", &cli, &l->mem.lvl_at, w->plain_alloc);
	if (w->plain_alloc) {
		lab_json_object(j, "server_split");
		lab_json_u64(j, "tick_store", l->mem.split[SPLIT_TICK_STORE]);
		lab_json_u64(j, "conns", l->mem.split[SPLIT_CONNS]);
		lab_json_u64(j, "levels", l->mem.split[SPLIT_LEVELS]);
		lab_json_u64(j, "live", l->mem.split_live);
		json_conn_parts(j, l->mem.conn_parts);
		lab_json_end(j);
	}
	lab_json_end(j);
}

bool esim_lab_mem_nobase(const esim_world *w, uint32_t peer, uint64_t *no_base, uint64_t *enc_bytes)
{
	const esim_peer *p = &w->peer[peer];
	kpnp_srv_slot *x = p->srv_live ? kpnp_srv_lookup(w->s, p->cid) : NULL;
	kpnp_session_snap_counts c;
	kpnp_snapenc_stats st;

	*enc_bytes = 0u;
	if (w->s->enc != NULL) {
		memset(&st, 0, sizeof st);
		kpnp_snapenc_stats_get(w->s->enc, &st);
		*enc_bytes = st.bytes_copied;
	}
	if (x == NULL || x->conn.sess == NULL) {
		return false;
	}
	kpnp_session_snap_tx_counts(x->conn.sess, &c);
	*no_base = c.no_base;
	return true;
}

uint64_t esim_lab_mem_direct(const esim_world *w)
{
	kpnp_snapenc_stats st;

	if (w->s == NULL || w->s->enc == NULL) {
		return 0u;
	}
	memset(&st, 0, sizeof st);
	kpnp_snapenc_stats_get(w->s->enc, &st);
	return st.records_direct;
}

void esim_lab_mem_server_diag(const esim_world *w, uint64_t *sum, size_t codes)
{
	const kpnp_server *s = w->s;
	size_t i;

	for (i = 0u; s != NULL && i < s->n_slots; i++) {
		const kpnp_srv_slot *x = &s->slot[i];
		const uint64_t *counts;
		size_t n = 0u;
		size_t d;

		if (!x->has_mem || x->conn.d == NULL) {
			continue;
		}
		counts = kpnp_delivery_diag_counts(x->conn.d, &n);
		for (d = 1u; counts != NULL && d < n && d < codes; d++) {
			sum[d] += counts[d];
		}
	}
}
