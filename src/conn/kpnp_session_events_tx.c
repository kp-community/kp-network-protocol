/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The events area's sends (kpnp_session_events.h): a server's events joined into EVENT bodies and its units into
   LEGACY and GAMEDATA bodies, and flushed; a client's events sent within their rate.

   A server's bodies. Each way holds two: one of event records (an EVENT, the records of one tick) and one of the
   game's units (the units of one type in a row), so that records and units sent in turn are each joined. A body of
   one kind never makes the other kind's go first. Within each kind the order on a way is kept: a record of another
   tick, or one the body cannot take, makes the records body go first, and one that goes alone leaves after it; a
   unit of the other type, or one the body cannot take, makes the units body go first, and one that goes alone
   leaves after it (REQ-LEGACY-003), the records body staying held. kpnp_session_flush queues each way's held bodies
   in the order they were begun. No rule orders event records against units (9.1, 9.2), and a client may see the
   difference: a record, a unit and a record sent in turn on one way between two flushes reach it as one EVENT of
   both records and then the unit, or the unit first when its body was begun before the records body. */

#include <string.h>

#include "base/kpnp_arith.h"
#include "base/kpnp_bytes.h"
#include "conn/kpnp_session_decl.h"
#include "conn/kpnp_session_events.h"
#include "conn/kpnp_session_events_impl.h"
#include "conn/kpnp_session_impl.h"
#include "conn/kpnp_session_input.h"
#include "sm/kpnp_events.h"

/* Where a server writes a record in the scratch: past an EVENT body joined (at most KPNP_MTU_MAX bytes, copied to
   the scratch's start when it goes first) and the head a record going alone takes just before it. */
#define REC_AT ((size_t)KPNP_MTU_MAX + KPNP_EVENTS_HEAD_MAX)

_Static_assert(REC_AT < KPNP_SESSION_BODY_SERVER, "a record has room in the server's scratch");
_Static_assert(KPNP_MSG_LEGACY <= UINT8_MAX && KPNP_MSG_GAMEDATA <= UINT8_MAX, "a units body's type in a byte");

/* ---- a server's events ---- */

/* The body of kind on way. */
static kpnp_events_body *body_of(struct kpnp_session_events *ev, unsigned way, unsigned kind)
{
	return &ev->body[way][kind];
}

/* The type of the body of kind on way. */
static kpnp_msg_type type_of(const struct kpnp_session_events *ev, unsigned way, unsigned kind)
{
	return kpnp_msg_type_of(kind == KPNP_SESSION_KIND_RECORDS ? KPNP_MSG_EVENT : ev->units[way]);
}

/* The bytes the body of kind held on way takes once queued: framed on stream 0, its entry and body direct. */
static uint64_t held_bytes(const struct kpnp_session_events *ev, unsigned way, unsigned kind)
{
	size_t len = ev->body[way][kind].len;

	if (len == 0u) {
		return 0u;
	}
	return way == KPNP_SESSION_WAY_S0 ? (uint64_t)kpnp_framed_size(type_of(ev, way, kind), len)
	                                  : (uint64_t)kpnp_size_add(ev->entry, len);
}

void kpnp_session_flush_held(const kpnp_session *s, kpnp_session_held *out)
{
	const struct kpnp_session_events *ev = kpnp_session_events_of(s);
	unsigned kind;

	memset(out, 0, sizeof *out);
	if (s->srv == NULL || ev == NULL) {
		return;
	}
	for (kind = 0u; kind < KPNP_SESSION_KINDS; kind++) {
		out->s0 += held_bytes(ev, KPNP_SESSION_WAY_S0, kind);
		out->direct += held_bytes(ev, KPNP_SESSION_WAY_DIRECT, kind);
	}
}

/* The message of type t and body queued the way way goes. */
static void queue_way(kpnp_session *s, unsigned way, kpnp_msg_type t, kpnp_span body, kpnp_time_us expires)
{
	kpnp_session_action_kind k = way == KPNP_SESSION_WAY_S0 ? KPNP_SACT_SEND_S0 : KPNP_SACT_SEND_DIRECT;
	kpnp_session_action *a = kpnp_session_act(s, k, t);

	a->body = body;
	a->expires = way == KPNP_SESSION_WAY_S0 ? kpnp_time_never() : expires;
}

/* The body of kind held on way, if any, queued with its type; then none of kind is held there. copy: its buffer is
   written again in this call, so the action points at a copy at the scratch's start instead (one body a call). */
static void queue_held(kpnp_session *s, unsigned way, unsigned kind, bool copy)
{
	struct kpnp_session_events *ev = kpnp_session_events_of(s);
	kpnp_events_body *b = body_of(ev, way, kind);
	const uint8_t *p = b->buf;

	if (b->len == 0u) {
		return;
	}
	if (copy) {
		memcpy(s->scratch, b->buf, b->len); /* NOLINT: b->len is at most KPNP_MTU_MAX, within the scratch */
		p = s->scratch;
	}
	queue_way(s, way, type_of(ev, way, kind), kpnp_span_of(p, b->len), b->expires);
	b->len = 0u;
}

/* The body of kind on way begins, empty (the one of kind held before was queued), to be dropped unsent at
   expires: the other kind's body, if held, was begun first. */
static void begin_body(struct kpnp_session_events *ev, unsigned way, unsigned kind, kpnp_time_us expires)
{
	unsigned other = KPNP_SESSION_KINDS - 1u - kind;

	ev->first[way] = (uint8_t)(body_of(ev, way, other)->len != 0u ? other : kind); /* a kind, 0 or 1 */
	body_of(ev, way, kind)->expires = expires;
}

/* The bodies held on way queued in the order they were begun. */
static void flush_way(kpnp_session *s, unsigned way)
{
	unsigned first = kpnp_session_events_of(s)->first[way];

	queue_held(s, way, first, false);
	queue_held(s, way, KPNP_SESSION_KINDS - 1u - first, false);
}

kpnp_result kpnp_session_flush(kpnp_session *s, kpnp_time_us now)
{
	unsigned way;

	if (s == NULL || kpnp_time_lt(now, s->now)) {
		return KPNP_E_INVALID;
	}
	s->now = now;
	/* the endpoint takes every action after each call, so the ring has room for all four; were it short, they wait */
	if (s->srv == NULL || s->dead || s->act_n + KPNP_SESSION_WAYS * KPNP_SESSION_KINDS > KPNP_SESSION_ACTIONS) {
		return KPNP_OK;
	}
	for (way = 0u; way < KPNP_SESSION_WAYS; way++) {
		flush_way(s, way);
	}
	return KPNP_OK;
}

/* The buffers of the bodies of kind, one a way, taken from the level's block (not NULL) at the level's first need
   of them: KPNP_OK, or KPNP_E_NOMEM. */
static kpnp_result take_pair(const kpnp_session *s, unsigned kind)
{
	struct kpnp_session_events *ev = kpnp_session_events_of(s);
	void *p = NULL;

	if (body_of(ev, KPNP_SESSION_WAY_S0, kind)->buf != NULL) {
		return KPNP_OK;
	}
	if (kpnp_arena_alloc(kpnp_session_decl_block(s), (size_t)KPNP_SESSION_WAYS * KPNP_MTU_MAX, 1u, &p) != KPNP_OK) {
		return KPNP_E_NOMEM;
	}
	body_of(ev, KPNP_SESSION_WAY_S0, kind)->buf = p;
	body_of(ev, KPNP_SESSION_WAY_DIRECT, kind)->buf = (uint8_t *)p + KPNP_MTU_MAX;
	return KPNP_OK;
}

/* 9.1, 10, 11.1: what kpnp_session_events_send refuses before it writes: the class of e in *cls. */
static kpnp_result send_gate(const kpnp_session *s, const kpnp_session_event_out *e, kpnp_time_us now,
	const kpnp_class **cls)
{
	kpnp_signon_phase ph;
	const kpnp_rec_ctx *ctx;
	kpnp_cmd_num given = kpnp_cmd_num_of(0u);
	kpnp_result r = kpnp_session_gate(s, now);

	if (r != KPNP_OK) {
		return r;
	}
	if (e == NULL || s->srv == NULL) {
		return KPNP_E_INVALID;
	}
	ph = kpnp_signon_phase_of(s->signon);
	ctx = kpnp_session_decl_rec_ctx(s);
	if ((ph != KPNP_PHASE_READY && ph != KPNP_PHASE_PLAYING) || ctx == NULL || kpnp_session_decl_block(s) == NULL) {
		return KPNP_E_STATE;
	}
	*cls = kpnp_session_events_kind(ctx, e->cls, KPNP_KIND_EVENT);
	(void)kpnp_session_input_given(s, &given);
	if (*cls == NULL || e->row == NULL || kpnp_cmd_num_lt(given, e->predicted)) {
		return KPNP_E_INVALID; /* 9.1: "cmd" names a command the server has applied */
	}
	if (!kpnp_events_refs_ok(*cls, e->row, kpnp_params_peer_limits(s->params)->max_entities)) {
		return KPNP_E_RANGE;
	}
	return KPNP_OK;
}

/* The most bytes a joined body takes: the largest direct body, the peer's max_message and the buffer. */
static size_t body_cap(const kpnp_session *s, size_t direct_max)
{
	uint64_t mm = kpnp_params_peer_limits(s->params)->max_message;
	size_t cap = direct_max < KPNP_MTU_MAX ? direct_max : KPNP_MTU_MAX;

	return mm < (uint64_t)cap ? (size_t)mm : cap;
}

/* Where a record goes: its way, its place in that way's body, the bytes of its head and of the record. */
typedef struct rec_place {
	unsigned way;
	kpnp_events_place place;
	size_t h;
	size_t rec;
} rec_place;

/* 9.1: where the record of q goes in the records body of its way, as e asks: joined to it, into a new body when an
   empty one takes it with its head, else alone. */
static kpnp_events_place record_place(const kpnp_session *s, const rec_place *q, const kpnp_session_event_out *e)
{
	const kpnp_events_body *b = body_of(kpnp_session_events_of(s), q->way, KPNP_SESSION_KIND_RECORDS);

	return kpnp_events_place_of(b, e->tick, q->h, q->rec, body_cap(s, e->direct_max));
}

/* Whether e's room takes what the record of q adds to body b of its way. */
static bool room_for(const kpnp_events_body *b, const rec_place *q, const kpnp_session_event_out *e)
{
	kpnp_msg_type t = kpnp_msg_type_of(KPNP_MSG_EVENT);
	kpnp_events_place p = q->place;
	size_t len = p == KPNP_EVENTS_JOIN ? b->len + q->rec : q->h + q->rec;

	if (q->way == KPNP_SESSION_WAY_S0 || p == KPNP_EVENTS_ALONE) {
		size_t was = p == KPNP_EVENTS_JOIN ? kpnp_framed_size(t, b->len) : 0u;

		return (uint64_t)(kpnp_framed_size(t, len) - was) <= e->s0;
	}
	return (uint64_t)(p == KPNP_EVENTS_JOIN ? q->rec : kpnp_size_add(e->entry, len)) <= e->direct;
}

/* The record of q->rec bytes at REC_AT in the scratch, its head (q->h bytes at hb), into the records body of its
   way at its place. A body that goes first is copied to the scratch's start when its buffer takes the new one, so
   that no action points at bytes this call writes again. The units body stays held. */
static void place_record(kpnp_session *s, const rec_place *q, const uint8_t *hb, const kpnp_session_event_out *e)
{
	unsigned way = q->way;
	kpnp_events_place p = q->place;
	size_t h = q->h;
	size_t rec = q->rec;
	kpnp_events_body *b = body_of(kpnp_session_events_of(s), way, KPNP_SESSION_KIND_RECORDS);
	uint8_t *r = s->scratch + REC_AT;

	if (p == KPNP_EVENTS_JOIN) {
		memcpy(b->buf + b->len, r, rec);
		b->len += rec;
		b->expires = kpnp_time_lt(e->expires, b->expires) ? e->expires : b->expires;
		return;
	}
	if (p == KPNP_EVENTS_ALONE) {
		queue_held(s, way, KPNP_SESSION_KIND_RECORDS, false); /* its buffer is not written again in this call */
		memcpy(r - h, hb, h);
		queue_way(s, way, kpnp_msg_type_of(KPNP_MSG_EVENT), kpnp_span_of(r - h, h + rec), e->expires);
		return;
	}
	queue_held(s, way, KPNP_SESSION_KIND_RECORDS, true);
	begin_body(kpnp_session_events_of(s), way, KPNP_SESSION_KIND_RECORDS, e->expires);
	memcpy(b->buf, hb, h);
	memcpy(b->buf + h, r, rec);
	b->len = h + rec;
	b->tick = e->tick;
}

kpnp_result kpnp_session_events_send(kpnp_session *s, const kpnp_session_event_out *e, kpnp_time_us now)
{
	const kpnp_class *cls = NULL;
	uint8_t hb[KPNP_EVENTS_HEAD_MAX];
	rec_place q = {KPNP_SESSION_WAY_S0, KPNP_EVENTS_ALONE, 0u, 0u};
	kpnp_events_body *b;
	kpnp_result r = send_gate(s, e, now, &cls);

	if (r != KPNP_OK) {
		return r;
	}
	if (kpnp_signon_phase_of(s->signon) == KPNP_PHASE_READY && !e->reliable) {
		s->now = now; /* 11.1, REQ-SIGNON-002: not sent before ENTER */
		(void)kpnp_session_note(s, KPNP_DIAG_NOT_ENTERED, kpnp_msg_type_of(KPNP_MSG_EVENT));
		return KPNP_OK;
	}
	/* REQ-CLASS-015: a class the client has not acknowledged goes behind its CLASSDEF on stream 0 */
	q.way = e->reliable || !e->acked ? KPNP_SESSION_WAY_S0 : KPNP_SESSION_WAY_DIRECT;
	r = take_pair(s, KPNP_SESSION_KIND_RECORDS);
	if (r == KPNP_OK) {
		r = kpnp_events_record(cls, e->row, e->predicted, kpnp_mspan_of(s->scratch + REC_AT, s->scratch_cap - REC_AT),
			&q.rec);
	}
	if (r == KPNP_OK) {
		r = kpnp_events_head(kpnp_signon_serial(s->signon), e->tick, kpnp_mspan_of(hb, sizeof hb), &q.h);
	}
	if (r != KPNP_OK) {
		return r == KPNP_E_BUFFER ? KPNP_E_LIMIT : r;
	}
	b = body_of(kpnp_session_events_of(s), q.way, KPNP_SESSION_KIND_RECORDS);
	q.place = record_place(s, &q, e);
	if (q.place == KPNP_EVENTS_ALONE && (uint64_t)(q.h + q.rec) > kpnp_params_peer_limits(s->params)->max_message) {
		return KPNP_E_LIMIT;
	}
	if (!room_for(b, &q, e)) {
		return KPNP_E_BUFFER;
	}
	s->now = now;
	kpnp_session_events_of(s)->entry = e->entry;
	place_record(s, &q, hb, e);
	return KPNP_OK;
}

/* ---- a server's units ---- */

/* 9.2, 9.3: where a unit u, its body len bytes with the serial, goes on way: joined to the units body held there
   when that body is of its type and the cap takes it; else into a new body when one takes it (the one held goes
   first); else alone, as no body can hold it (nor any when the level has no memory for the bodies). */
static kpnp_events_place unit_place(const kpnp_session *s, unsigned way, const kpnp_session_unit *u, size_t len)
{
	struct kpnp_session_events *ev = kpnp_session_events_of(s);
	const kpnp_events_body *b = body_of(ev, way, KPNP_SESSION_KIND_UNITS);
	size_t cap = body_cap(s, u->direct_max);

	if (b->buf == NULL) {
		return KPNP_EVENTS_ALONE;
	}
	if (b->len != 0u && ev->units[way] == u->type.v && b->len <= cap && u->bytes.n <= cap - b->len) {
		return KPNP_EVENTS_JOIN;
	}
	return len <= cap ? KPNP_EVENTS_NEW : KPNP_EVENTS_ALONE;
}

/* Whether u's room takes what its body of len bytes adds at place p on way: stream 0's framed bytes, or the
   direct queue's entry and body; one alone above u->direct_max needs stream 0's room (delivery moves it there). */
static bool unit_room(const kpnp_session *s, unsigned way, const kpnp_session_unit *u, kpnp_events_place p,
	size_t len)
{
	const kpnp_events_body *b = body_of(kpnp_session_events_of(s), way, KPNP_SESSION_KIND_UNITS);

	if (p == KPNP_EVENTS_JOIN) {
		size_t was = kpnp_framed_size(u->type, b->len);

		return way == KPNP_SESSION_WAY_S0
		           ? (uint64_t)(kpnp_framed_size(u->type, b->len + u->bytes.n) - was) <= u->s0
		           : (uint64_t)u->bytes.n <= u->direct;
	}
	if (way == KPNP_SESSION_WAY_S0 || len > u->direct_max) {
		return (uint64_t)kpnp_framed_size(u->type, len) <= u->s0;
	}
	return (uint64_t)kpnp_size_add(len, u->entry) <= u->direct;
}

kpnp_result kpnp_session_events_unit(kpnp_session *s, const kpnp_session_unit *u, size_t len, kpnp_time_us now)
{
	struct kpnp_session_events *ev = kpnp_session_events_of(s);
	unsigned way = u->reliable ? KPNP_SESSION_WAY_S0 : KPNP_SESSION_WAY_DIRECT;
	kpnp_level_serial serial = kpnp_signon_serial(s->signon);
	kpnp_events_body *b = body_of(ev, way, KPNP_SESSION_KIND_UNITS);
	kpnp_events_place p;

	/* The records' pair first: a unit never takes the memory the records need, so a record fails for memory only
	   where one pair for both would. Without the units' pair the unit goes alone. No reserve is kept for the
	   block's later takers (the input area at the level's first command): what they need depends on the level's
	   classes, and a block too small for a level's areas closes that connection only, whichever area finds it
	   short (kpnp_srv_level_block); the default block holds both pairs beside them. */
	if (kpnp_session_decl_block(s) != NULL && take_pair(s, KPNP_SESSION_KIND_RECORDS) == KPNP_OK) {
		(void)take_pair(s, KPNP_SESSION_KIND_UNITS);
	}
	p = unit_place(s, way, u, len);
	if (!unit_room(s, way, u, p, len)) {
		return KPNP_E_BUFFER;
	}
	s->now = now;
	ev->entry = u->entry;
	if (p == KPNP_EVENTS_JOIN) {
		memcpy(b->buf + b->len, u->bytes.p, u->bytes.n); /* NOLINT: the body's cap is within its buffer */
		b->len += u->bytes.n;
		b->expires = kpnp_time_lt(u->expires, b->expires) ? u->expires : b->expires;
		return KPNP_OK;
	}
	queue_held(s, way, KPNP_SESSION_KIND_UNITS, p == KPNP_EVENTS_NEW); /* the records body stays held */
	if (p == KPNP_EVENTS_NEW) {
		ev->units[way] = (uint8_t)u->type.v; /* LEGACY or GAMEDATA, each within a byte */
		begin_body(ev, way, KPNP_SESSION_KIND_UNITS, u->expires);
		(void)kpnp_serial_body_write(serial, u->bytes, kpnp_mspan_of(b->buf, KPNP_MTU_MAX), &b->len); /* len <= cap */
		return KPNP_OK;
	}
	(void)kpnp_serial_body_write(serial, u->bytes, kpnp_session_scratch(s), &len); /* the caller checked len */
	queue_way(s, way, u->type, kpnp_span_of(s->scratch, len), u->expires);
	return KPNP_OK;
}

/* ---- a client's events ---- */

/* 9.5: the CEVENT of e written in the scratch, *len its size; its class state in *k. */
static kpnp_result cevent_write(kpnp_session *s, const kpnp_session_cevent_out *e, kpnp_session_ev_class **k,
	size_t *len)
{
	const kpnp_class *cls = kpnp_session_events_kind(kpnp_session_decl_rec_ctx(s), e->cls, KPNP_KIND_CLIENT_EVENT);
	kpnp_mspan out = kpnp_session_scratch(s);
	size_t h = 0u;
	size_t rec = 0u;
	kpnp_result r;

	if (kpnp_level_serial_is_none(kpnp_signon_serial(s->signon)) || cls == NULL) {
		return KPNP_E_STATE;
	}
	r = kpnp_session_events_class(s, kpnp_session_events_of(s), cls, e->cls, k);
	if (r != KPNP_OK) {
		return r;
	}
	if (!kpnp_events_window_allows(&(*k)->window, (*k)->rate, s->now)) {
		return KPNP_E_LIMIT; /* REQ-CEVENT-003 */
	}
	r = kpnp_events_chead(kpnp_signon_serial(s->signon), e->after, out, &h);
	if (r == KPNP_OK) {
		r = kpnp_events_record(cls, e->row, kpnp_cmd_num_of(0u), kpnp_mspan_of(out.p + h, out.n - h), &rec);
	}
	*len = h + rec;
	if (r == KPNP_E_BUFFER || (r == KPNP_OK && (uint64_t)*len > kpnp_params_peer_limits(s->params)->max_message)) {
		return KPNP_E_LIMIT;
	}
	return r;
}

kpnp_result kpnp_session_events_cevent(kpnp_session *s, const kpnp_session_cevent_out *e, kpnp_time_us now)
{
	static const kpnp_dur_us life = {KPNP_SESSION_CEVENT_LIFE_US};
	kpnp_msg_type t = kpnp_msg_type_of(KPNP_MSG_CEVENT);
	kpnp_time_us before;
	kpnp_session_ev_class *k = NULL;
	size_t len = 0u;
	bool s0;
	kpnp_session_action *a;
	kpnp_result r = kpnp_session_gate(s, now);

	if (r != KPNP_OK) {
		return r;
	}
	if (e == NULL || s->cli == NULL || e->row == NULL) {
		return KPNP_E_INVALID;
	}
	before = s->now;
	s->now = now; /* the window counts at now */
	r = cevent_write(s, e, &k, &len);
	s0 = e->reliable || len > e->direct_max; /* delivery moves a direct one above direct_max onto stream 0 */
	if (r == KPNP_OK && !(s0 ? (uint64_t)kpnp_framed_size(t, len) <= e->s0
	                         : (uint64_t)kpnp_size_add(len, e->entry) <= e->direct)) {
		r = KPNP_E_BUFFER;
	}
	if (r != KPNP_OK) {
		s->now = before;
		return r;
	}
	kpnp_events_window_take(&k->window, now);
	a = kpnp_session_act(s, s0 ? KPNP_SACT_SEND_S0 : KPNP_SACT_SEND_DIRECT, t);
	a->body = kpnp_span_of(s->scratch, len);
	if (s0 || !kpnp_time_add(now, life, &a->expires)) {
		a->expires = kpnp_time_never();
	}
	return KPNP_OK;
}
