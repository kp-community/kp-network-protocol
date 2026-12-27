/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The server's side of the endpoint simulator (esim_world.h): its engine's polls, events and pulls, and the
   datagrams it takes, with the oracles that follow from them (4.2, 5.2, 5.6). */

#include <inttypes.h>
#include <stdbool.h>
#include <string.h>

#include "conn/kpnp_session_snap_tx.h"
#include "endpoint/kpnp_server_impl.h"
#include "esim_lab.h"
#include "esim_repl.h"
#include "esim_world.h"
#include "sim_dg.h"
#include "kpnp_test_wake_oracle.h"
#include "sm/kpnp_tickstore.h"

/* The most connections the server's due list may name: more than a scenario's peers can hold live. */

void esim_server_level(esim_world *w, esim_peer *p)
{
	kpnp_result r;

	ESIM_TIMED(w, ESIM_PH_S_LEVEL, p->index, r = kpnp_server_level(w->s, p->cid, esim_repl_player(w, p)));
	esim_line(w, "s level %s r=%d", p->cfg->name, (int)r);
	p->level_due = r == KPNP_E_BUFFER;
	if (r == KPNP_OK) {
		esim_lab_level(w, p->index);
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

/* The names of the server's event kinds, by their number. */
static const char *const SEV_NAMES[] = {"?", "CONNECTED", "CLOSED", "REPLACED", "ENTER", "INPUT", "COMMAND",
	"USERINFO", "CEVENT", "FILE_NEED", "PARAM", "DIAGNOSTIC"};

#define SEV_KINDS (sizeof SEV_NAMES / sizeof SEV_NAMES[0])

_Static_assert(SEV_KINDS == (size_t)KPNP_SEV_DIAGNOSTIC + 1u, "a name for every server event kind");

/* The snapshot an INPUT's client held (10): none newer than the newest made for the connection, and a tick that is
   one the store made: where the store still keeps the snapshot, the tick it gives, and never unknown. A snapshot
   the store still keeps when the event is taken was kept when it was recorded: snapshots never come back once
   dropped, and their numbers are not given again in a later level. A snapshot the store gave up or dropped since is
   not judged further. */
/* The members' own shape: known is 0 or 1, and none is known or has a tick when acked is 0. */
static void server_input_acked_shape(esim_world *w, const esim_peer *p, const kpnp_server_event *ev)
{
	if (ev->acked_known > 1u || (ev->acked_known == 1u && ev->acked.v == 0u) ||
	    (ev->acked.v == 0u && ev->acked_tick.v != 0u)) {
		esim_breach(w, "%s: an INPUT event with acked %" PRIu64 " known %u tick %" PRIu64, p->cfg->name, ev->acked.v,
			ev->acked_known, ev->acked_tick.v);
	}
}

static void server_input_acked(esim_world *w, const esim_peer *p, const kpnp_server_event *ev)
{
	const kpnp_srv_slot *x = kpnp_srv_find(w->s, ev->conn);
	kpnp_session_snap_counts made;
	kpnp_tickstore_snap k;
	kpnp_tickstore *ts = kpnp_srv_ticks(w->s);
	kpnp_tick newest;
	bool kept;

	server_input_acked_shape(w, p, ev);
	if (x == NULL || x->conn.sess == NULL) {
		return;
	}
	kpnp_session_snap_tx_counts(x->conn.sess, &made);
	if (ev->acked.v > made.made) {
		esim_breach(w, "%s: an INPUT event with acked %" PRIu64 " above the %" PRIu64
			" snapshots made for the connection", p->cfg->name, ev->acked.v, made.made);
	}
	if (ts == NULL || ev->acked.v == 0u) {
		return;
	}
	kept = kpnp_tickstore_get(ts, (size_t)(x - w->s->slot), ev->acked, &k) == KPNP_OK;
	if (kept && ev->acked_known == 0u) {
		esim_breach(w, "%s: an INPUT event with acked %" PRIu64 " unknown, which the store keeps at tick %" PRIu64,
			p->cfg->name, ev->acked.v, k.tick.v);
	}
	if (ev->acked_known != 1u) {
		return;
	}
	if (kpnp_tickstore_newest(ts, &newest) == KPNP_OK && ev->acked_tick.v > newest.v) {
		esim_breach(w, "%s: an INPUT event with acked_tick %" PRIu64 " after the newest tick %" PRIu64, p->cfg->name,
			ev->acked_tick.v, newest.v);
	}
	if (kept && k.tick.v != ev->acked_tick.v) {
		esim_breach(w, "%s: an INPUT event with acked_tick %" PRIu64 " for snapshot %" PRIu64 " made at tick %" PRIu64,
			p->cfg->name, ev->acked_tick.v, ev->acked.v, k.tick.v);
	}
}

static void server_simple(esim_world *w, esim_peer *p, const kpnp_server_event *ev)
{
	uint64_t *count[SEV_KINDS] = {NULL};

	count[KPNP_SEV_CONNECTED] = &p->res.s_connected;
	count[KPNP_SEV_ENTER] = &p->res.s_enter;
	count[KPNP_SEV_COMMAND] = &p->res.s_command;
	count[KPNP_SEV_USERINFO] = &p->res.s_userinfo;
	count[KPNP_SEV_PARAM] = &p->res.s_param;
	count[KPNP_SEV_DIAGNOSTIC] = &p->res.s_diag;
	if (ev->kind < SEV_KINDS && count[ev->kind] != NULL) {
		(*count[ev->kind])++;
	}
	if (ev->kind == KPNP_SEV_INPUT) {
		server_input_acked(w, p, ev);
	}
	if (ev->kind == KPNP_SEV_DIAGNOSTIC) {
		esim_line(w, "s ev DIAGNOSTIC %s diag=%u code=%d", p->cfg->name, ev->u.diagnostic.diag, (int)ev->u.diagnostic.code);
	} else {
		esim_line(w, "s ev %s %s", ev->kind < SEV_KINDS ? SEV_NAMES[ev->kind] : "?", p->cfg->name);
	}
	if (ev->kind == KPNP_SEV_CONNECTED) {
		p->srv_connected = true;
		p->res.s_ext = ev->u.connected.ext_count;
		esim_server_level(w, p);
	}
}

void esim_server_event(esim_world *w, const kpnp_server_event *ev)
{
	esim_peer *p = esim_peer_of_cid(w, ev->kind == KPNP_SEV_REPLACED ? ev->u.replaced.old_conn : ev->conn);

	w->events++;
	esim_lab_server_event(w, p != NULL ? p->index : ESIM_LAB_SERVER, ev);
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
		esim_repl_server_event(w, p, ev);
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
	ESIM_TIMED(w, ESIM_PH_S_POLL, p->index, r = kpnp_server_poll(w->s, p->cid, kpnp_time_of(w->now), &out, &to));
	esim_wake_check(w);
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
	if (p->has_high && !esim_same_addr(&to, &p->send_to)) {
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

bool esim_listed(const kpnp_conn_id *ids, size_t n, kpnp_conn_id c)
{
	size_t i;

	for (i = 0u; i < n; i++) {
		if (ids[i].v == c.v) {
			return true;
		}
	}
	return false;
}

/* The server's datagrams of p's connection when it is live and among the n of ids, polled until it gives none;
   false when it gave none. */
static bool poll_due(esim_world *w, esim_peer *p, const kpnp_conn_id *ids, size_t n)
{
	bool any = false;
	uint32_t k;

	if (!p->srv_live || !esim_listed(ids, n, p->cid)) {
		return false;
	}
	for (k = 0u; k < ESIM_POLLS_MAX && server_poll_one(w, p); k++) {
		any = true;
	}
	w->s_polled++;
	w->s_polled_empty += any ? 0u : 1u;
	esim_lab_poll(w, any);
	return any;
}

void esim_wake_check(esim_world *w)
{
	char why[160];

	if (w->wake_every == 0u || w->s == NULL || ++w->wake_calls % w->wake_every != 0u) {
		return;
	}
	if (!kto_compare(w->s, kpnp_time_of(w->now), why, sizeof why)) {
		esim_breach(w, "the server's kept wake differs from the scan: %s", why);
	}
}

size_t esim_server_due(esim_world *w, kpnp_conn_id *ids, bool timed)
{
	size_t n = 0u;
	kpnp_result r;

	if (timed) {
		ESIM_TIMED(w, ESIM_PH_S_DUE_LIST, ESIM_LAB_SERVER,
			r = kpnp_server_due(w->s, kpnp_time_of(w->now), ids, ESIM_DUE_MAX, &n));
	} else {
		r = kpnp_server_due(w->s, kpnp_time_of(w->now), ids, ESIM_DUE_MAX, &n);
	}
	if (r != KPNP_OK) {
		esim_breach(w, "the server's due list gave %d", (int)r);
		return 0u;
	}
	return n;
}

/* 5.5: only the connections the server's due list names at now are polled, peer by peer; the others have nothing
   for a poll, which the probe of esim_world.c checks. */
bool esim_server_polls(esim_world *w)
{
	kpnp_conn_id ids[ESIM_DUE_MAX];
	size_t n = esim_server_due(w, ids, true);
	bool any = false;
	uint32_t i;

	for (i = 0u; i < w->sc->npeers; i++) {
		any = poll_due(w, &w->peer[i], ids, n) || any;
	}
	return any;
}

bool esim_server_events(esim_world *w)
{
	uint32_t take = w->sc->server.take;
	uint32_t k = 0u;
	kpnp_server_event ev;
	kpnp_result er;

	if (w->now < w->s_take_at) {
		w->s_drained = false;
		return false;
	}
	w->s_take_at = w->now + w->sc->server.frame;
	while (take == 0u || k < take) {
		memset(&ev, 0, sizeof ev);
		ev.size = (uint32_t)sizeof ev;
		ESIM_TIMED(w, ESIM_PH_S_EVENTS, ESIM_LAB_SERVER, er = kpnp_server_next_event(w->s, &ev));
		esim_wake_check(w);
		if (er != KPNP_OK) {
			w->s_drained = true;
			return k != 0u;
		}
		esim_server_event(w, &ev);
		k++;
	}
	w->s_drained = false;
	return true;
}

void esim_server_pulls(esim_world *w)
{
	bool pull = !esim_lab_pulls_idle(w);
	uint32_t i;

	for (i = 0u; i < w->sc->npeers; i++) {
		esim_peer *p = &w->peer[i];
		kpnp_conn_stats st;

		if (pull && p->srv_live) {
			memset(&st, 0, sizeof st);
			st.size = (uint32_t)sizeof st;
			if (kpnp_server_conn_stats(w->s, p->cid, &st) == KPNP_OK) {
				p->s_pull = st;
				p->has_s_pull = true;
			}
		}
		if (p->level_due && p->srv_live) {
			esim_server_level(w, p);
		}
	}
}

/* ---- the datagrams it takes ---- */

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
	p->s_got_close = p->s_got_close || esim_has_close(b, n);
	if (!p->has_high || newer(d.seq, p->high_seq)) {
		p->high_seq = d.seq;
		p->has_high = true;
		p->send_to = *from;
	}
}

void esim_arrive_server(esim_world *w, esim_peer *p, const kpnp_addr *from, const uint8_t *b, size_t n)
{
	kpnp_result r;
	bool kpnp = p->cfg->kind == ESIM_PEER_KPNP;

	ESIM_TIMED(w, ESIM_PH_S_RECV, p->index,
		r = kpnp_server_datagram(w->s, from, kpnp_span_of(b, n), kpnp_time_of(w->now)));
	esim_wake_check(w);
	esim_line(w, "s takes from %s port %u r=%d", p->cfg->name, (unsigned)from->port, (int)r);
	if (r == KPNP_NOT_MINE) {
		if (esim_connless(b, n)) {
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
	if (esim_connless(b, n) || !kpnp) {
		esim_breach(w, "%s: a packet of protocol 32 was claimed (%d)", p->cfg->name, (int)r);
		return;
	}
	p->res.s_ok += r == KPNP_OK ? 1u : 0u;
	p->res.s_discarded += r == KPNP_DISCARDED ? 1u : 0u;
	if (r == KPNP_OK) {
		server_took(w, p, from, b, n);
	}
}

