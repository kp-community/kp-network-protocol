/* SPDX-License-Identifier: GPL-2.0-or-later */
/* One connection's pump (kpnp_endpump.h): its objects, the session's actions carried out by delivery, delivery's
   messages handed to the session while the endpoint's ring has room, its end, and the ring's counters. */

#include <string.h>

#include "base/kpnp_arith.h"
#include "base/kpnp_count.h"
#include "endpoint/kpnp_endmem.h"
#include "endpoint/kpnp_endpump.h"

/* 5.6: the text of a CLOSE for a fault of this side's own. */
#define FAULT_SERVER "server fault"
#define FAULT_CLIENT "client fault"

/* ---- the connection's objects ---- */

/* What a connection's arena holds besides delivery and the session, in the order it is taken: one list, which
   both the sizing and the taking read. */
typedef struct conn_part {
	size_t count;
	size_t elem;
	size_t align;
} conn_part;

enum { PART_RX, PART_PEER, PART_PEER_EXT, PART_COUNTS, PART_COUNT };

static const conn_part parts[PART_COUNT] = {
	{KPNP_ENDPUMP_DGRAM_MAX, 1u, 1u},                                      /* rx */
	{1u, sizeof(kpnp_limits), _Alignof(kpnp_limits)},                      /* peer */
	{KPNP_PARAMS_MAX_EXT, sizeof(kpnp_ext_info), _Alignof(kpnp_ext_info)}, /* peer_ext */
	{KPNP_DIAG_LAST + 1u, sizeof(uint64_t), _Alignof(uint64_t)},           /* diag_counts */
};

size_t kpnp_endpump_conn_extra(void)
{
	kpnp_endmem_layout l = {0u};
	size_t i;

	for (i = 0u; i < COUNT_OF(parts); i++) {
		(void)kpnp_endmem_place(&l, parts[i].count, parts[i].elem, parts[i].align);
	}
	return l.total;
}

static kpnp_result conn_parts(kpnp_endconn *c, kpnp_arena *conn)
{
	void *got[PART_COUNT] = {NULL, NULL, NULL, NULL};
	kpnp_result r = KPNP_OK;
	size_t i;

	for (i = 0u; i < COUNT_OF(parts) && r == KPNP_OK; i++) {
		r = kpnp_arena_alloc_array(conn, parts[i].count, parts[i].elem, parts[i].align, &got[i]);
	}
	c->rx = got[PART_RX];
	c->peer = got[PART_PEER];
	c->peer_ext = got[PART_PEER_EXT];
	c->diag_counts = got[PART_COUNTS];
	return r;
}

kpnp_result kpnp_endpump_open(kpnp_endconn *c, kpnp_arena *conn, kpnp_arena *level, const kpnp_delivery_config *d,
	const kpnp_params_config *p, kpnp_time_us now)
{
	kpnp_result r = conn_parts(c, conn);

	c->fault_text = p->side == KPNP_FROM_SERVER ? kpnp_span_of(FAULT_SERVER, sizeof FAULT_SERVER - 1u)
	                                            : kpnp_span_of(FAULT_CLIENT, sizeof FAULT_CLIENT - 1u);
	if (r == KPNP_OK) {
		r = kpnp_delivery_create(conn, d, now, &c->d);
	}
	if (r == KPNP_OK) {
		r = kpnp_session_create(conn, level, p, now, &c->sess);
	}
	if (r == KPNP_OK) {
		r = kpnp_session_start(c->sess, now);
	}
	return r;
}

kpnp_result kpnp_endpump_receive(kpnp_endconn *c, kpnp_span dg, kpnp_time_us now)
{
	if (dg.n != 0u) {
		memcpy(c->rx, dg.p, dg.n);
	}
	return kpnp_delivery_datagram(c->d, kpnp_span_of(c->rx, dg.n), now);
}

/* ---- the session's actions ---- */

static const kpnp_msg_type *type_of(const kpnp_session_action *a)
{
	return a->has_msg_type ? &a->msg_type : NULL;
}

/* SEND_S0 and SEND_S1: the stream the kind names. */
static kpnp_result act_stream(kpnp_endconn *c, const kpnp_session_action *a, kpnp_time_us now)
{
	(void)now;
	return kpnp_delivery_stream(c->d, kpnp_stream_id_of(a->kind == KPNP_SACT_SEND_S1 ? 1u : 0u), a->msg_type,
		a->body);
}

static kpnp_result act_direct(kpnp_endconn *c, const kpnp_session_action *a, kpnp_time_us now)
{
	(void)now;
	return kpnp_delivery_direct(c->d, a->msg_type, a->body, a->expires);
}

static kpnp_result act_hello(kpnp_endconn *c, const kpnp_session_action *a, kpnp_time_us now)
{
	kpnp_delivery_limits peer;

	memset(&peer, 0, sizeof peer);
	peer.mtu = a->peer_limits.mtu;
	peer.rate = a->peer_limits.rate;
	peer.window = a->peer_limits.window;
	peer.max_message = a->peer_limits.max_message;
	peer.ack_delay = a->peer_limits.ack_delay;
	return kpnp_delivery_peer_hello(c->d, &peer, now);
}

static kpnp_result act_rate(kpnp_endconn *c, const kpnp_session_action *a, kpnp_time_us now)
{
	return kpnp_delivery_peer_rate(c->d, a->peer_rate, now);
}

static kpnp_result act_proto(kpnp_endconn *c, const kpnp_session_action *a, kpnp_time_us now)
{
	return kpnp_delivery_protocol_error(c->d, a->diag, type_of(a), a->body, now);
}

static kpnp_result act_diag(kpnp_endconn *c, const kpnp_session_action *a, kpnp_time_us now)
{
	return kpnp_delivery_note_survived(c->d, a->diag, a->code, type_of(a), now);
}

/* delivery's causes are the public ones, passed on as they are */
_Static_assert(KPNP_DCAUSE_PEER == 1 && KPNP_DCAUSE_CALLER == 2 && KPNP_DCAUSE_PROTOCOL == 3 &&
	KPNP_DCAUSE_TIMEOUT == 4, "delivery's causes");
_Static_assert(KPNP_CAUSE_PEER == 1 && KPNP_CAUSE_CALLER == 2 && KPNP_CAUSE_PROTOCOL == 3 && KPNP_CAUSE_TIMEOUT == 4,
	"kpnp.h's causes, the same numbers");

typedef kpnp_result (*act_fn)(kpnp_endconn *c, const kpnp_session_action *a, kpnp_time_us now);

/* Indexed by kpnp_session_action_kind. */
static const act_fn acts[] = {
	NULL, act_stream, act_stream, act_direct, act_hello, act_rate, act_proto, act_diag,
};
_Static_assert(COUNT_OF(acts) == (size_t)KPNP_SACT_DIAG + 1u, "one entry for every action kind");

void kpnp_endpump_fault(kpnp_endconn *c, kpnp_result code, kpnp_time_us now)
{
	/* only a close that took effect is this fault's: one already under way keeps its own cause and code */
	if (kpnp_delivery_close(c->d, kpnp_close_reason_of(KPNP_CLOSE_PROTOCOL), c->fault_text, now) == KPNP_OK) {
		c->faulted = true;
		c->fault_code = code;
	}
}

static void act(kpnp_endconn *c, const kpnp_session_action *a, kpnp_time_us now)
{
	kpnp_result r = KPNP_E_INVALID;

	if ((size_t)a->kind < COUNT_OF(acts) && acts[a->kind] != NULL) {
		r = acts[a->kind](c, a, now);
	}
	if (r != KPNP_OK && r != KPNP_E_CLOSED) {
		kpnp_endpump_fault(c, r, now);
	}
}

/* ---- the pumps ---- */

/* The drain; a session found dead is a fault named by dead (KPNP_E_CLOSED, or what the call before it could not
   get past). */
static void drain_as(kpnp_endconn *c, kpnp_time_us now, const kpnp_endsink *k, kpnp_result dead)
{
	kpnp_session_action a;
	kpnp_session_event v;
	kpnp_result r = kpnp_session_next_action(c->sess, &a);

	while (r == KPNP_OK) {
		act(c, &a, now);
		r = kpnp_session_next_action(c->sess, &a);
	}
	while (kpnp_session_next_event(c->sess, &v) == KPNP_OK) {
		k->f(k->owner, &v);
	}
	if (r == KPNP_E_CLOSED) {
		kpnp_endpump_fault(c, dead, now); /* the peer can no longer have the whole level */
	}
}

void kpnp_endpump_drain(kpnp_endconn *c, kpnp_time_us now, const kpnp_endsink *k)
{
	drain_as(c, now, k, KPNP_E_CLOSED);
}

kpnp_result kpnp_endpump_feed(kpnp_endconn *c, kpnp_time_us now, const kpnp_endring *ring, const kpnp_endsink *k)
{
	kpnp_result out = KPNP_OK;
	kpnp_delivery_msg m;

	for (;;) {
		kpnp_result r;
		bool own;

		if (!kpnp_delivery_has_untaken(c->d)) {
			c->backlog = false;
			return out;
		}
		if (kpnp_endring_room(ring) < KPNP_ENDPUMP_STEP) {
			c->backlog = true; /* the rest waits for next_event */
			return out;
		}
		if (kpnp_delivery_next(c->d, &m) != KPNP_OK) {
			c->backlog = false;
			return out;
		}
		r = kpnp_session_recv(c->sess, m.place, m.type, m.body, now);
		/* KPNP_E_PROTOCOL and KPNP_E_CLOSED: the session is dead, the connection closing, and the rest is taken and
		   dropped; any other refusal cannot come from the peer: a fault named by r, the session found dead by the
		   drain too */
		own = r != KPNP_OK && r != KPNP_E_PROTOCOL && r != KPNP_E_CLOSED;
		drain_as(c, now, k, own ? r : KPNP_E_CLOSED);
		if (own) {
			kpnp_endpump_fault(c, r, now);
		}
		if (out == KPNP_OK && (r == KPNP_E_PROTOCOL || r == KPNP_E_NOMEM)) {
			out = r;
		}
	}
}

kpnp_result kpnp_endpump_poll(kpnp_endconn *c, kpnp_time_us now, bool tick, kpnp_outgoing *out,
	const kpnp_endsink *k)
{
	size_t len = 0u;
	kpnp_result r;

	if (out->buf.n < kpnp_delivery_out_need(c->d)) {
		out->len = kpnp_delivery_out_need(c->d);
		return KPNP_E_BUFFER;
	}
	if (tick && kpnp_session_tick(c->sess, now) == KPNP_OK) {
		kpnp_endpump_drain(c, now, k);
	}
	r = kpnp_delivery_poll(c->d, now, out->buf, &len);
	out->len = r == KPNP_OK ? len : 0u;
	return r;
}

/* ---- what the events carry ---- */

void kpnp_endpump_hello(const kpnp_endconn *c, kpnp_ev_hello *h)
{
	const kpnp_params *p = kpnp_session_params(c->sess);
	const kpnp_param_limits *l = kpnp_params_peer_limits(p);
	size_t n = kpnp_params_active_ext_count(p);
	size_t i;

	if (n > KPNP_PARAMS_MAX_EXT) {
		n = KPNP_PARAMS_MAX_EXT; /* the room of peer_ext; the parameter state keeps no more */
	}
	if (l != NULL) {
		kpnp_endpump_peer_limits(l, c->peer);
	} else {
		memset(c->peer, 0, sizeof *c->peer);
		c->peer->size = (uint32_t)sizeof *c->peer;
	}
	for (i = 0u; i < n; i++) {
		const kpnp_param_ext *e = kpnp_params_active_ext_at(p, i);
		kpnp_ext_info *o = &c->peer_ext[i];

		memset(o, 0, sizeof *o);
		o->size = (uint32_t)sizeof *o;
		o->base = e->base;
		o->bytes = e->bytes;
		o->name = e->name;
	}
	h->limits = c->peer;
	h->software = kpnp_params_peer_software(p);
	h->ext = c->peer_ext;
	h->ext_count = n;
}

void kpnp_endpump_param(const kpnp_param_update *u, kpnp_ev_param *out)
{
	out->rate = u->rate;
	out->snap_interval = u->snap_interval;
	out->has_rate = u->has_rate ? 1u : 0u;
	out->has_snap_interval = u->has_snap_interval ? 1u : 0u;
}

kpnp_span kpnp_endpump_copy(uint8_t *dst, size_t cap, kpnp_span t)
{
	size_t n = t.n < cap ? t.n : cap; /* the caller's bound; never cut */

	if (n != 0u) {
		memcpy(dst, t.p, n);
	}
	return kpnp_span_of(dst, n);
}

/* ---- the end ---- */

bool kpnp_endpump_closing(const kpnp_endconn *c)
{
	kpnp_delivery_end_info e;

	return kpnp_delivery_end(c->d, &e) == KPNP_OK;
}

kpnp_time_us kpnp_endpump_hold_end(kpnp_time_us t)
{
	kpnp_time_us out = kpnp_time_never();

	(void)kpnp_time_add(t, kpnp_dur_of(KPNP_ENDPUMP_HOLD_US), &out);
	return out;
}

kpnp_time_us kpnp_endpump_end_due(const kpnp_endconn *c)
{
	kpnp_delivery_end_info e;

	if (kpnp_delivery_end(c->d, &e) != KPNP_OK || (e.cause != KPNP_DCAUSE_CALLER && e.cause != KPNP_DCAUSE_PROTOCOL)) {
		return kpnp_time_never();
	}
	return kpnp_endpump_hold_end(e.when);
}

bool kpnp_endpump_end_ready(const kpnp_endconn *c, kpnp_time_us now, kpnp_delivery_end_info *e)
{
	/* 5.6: the messages before a CLOSE are acted on first, so not while they wait for room */
	if (c->backlog || kpnp_delivery_end(c->d, e) != KPNP_OK) {
		return false;
	}
	/* 5.6: this side's CLOSE datagrams go first, for at most five seconds */
	return kpnp_delivery_finished(c->d) || !kpnp_time_lt(now, kpnp_endpump_hold_end(e->when));
}

static void earlier(kpnp_time_us *wake, kpnp_time_us t)
{
	if (kpnp_time_lt(t, *wake)) {
		*wake = t;
	}
}

kpnp_time_us kpnp_endpump_wake(const kpnp_endconn *c)
{
	kpnp_time_us wake = kpnp_delivery_wake(c->d);

	earlier(&wake, kpnp_session_wake(c->sess));
	if (!c->backlog) {
		earlier(&wake, kpnp_endpump_end_due(c)); /* while backlogged, the end waits for next_event, not for time */
	}
	return wake;
}

/* ---- the ring's counters ---- */

size_t kpnp_endring_room(const kpnp_endring *r)
{
	size_t used = r->reserve + r->msgs;

	return used < r->cap ? r->cap - used : 0u;
}

size_t kpnp_endring_push(kpnp_endring *r, bool ending)
{
	size_t at = (r->head + r->n) % r->cap;

	r->n++;
	r->msgs += ending ? 0u : 1u;
	return at;
}

size_t kpnp_endring_front(const kpnp_endring *r)
{
	return r->head;
}

void kpnp_endring_pop(kpnp_endring *r, bool ending)
{
	r->head = (r->head + 1u) % r->cap;
	r->n--;
	r->msgs -= ending ? 0u : 1u;
}
