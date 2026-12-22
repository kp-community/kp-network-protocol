/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Per-connection session state above delivery (4.5, 4.6, 5.6, 11.1): creation, start, the action and event rings,
   the tick, the sends of PARAM and ENTER, close reasons and accessors. */

#include "conn/kpnp_session_impl.h"

#include <string.h>

#include "base/kpnp_arith.h"
#include "kpnp/codec/payload.h"

/* ---- the rings ---- */

/* The most one call queues: an action for a protocol error or a diagnostic, or the peer's limits and the server's
   HELLO answer, or a send; and events for every held message released plus one more. */
_Static_assert(KPNP_SESSION_ACTIONS >= 2u, "the most actions one call queues");
_Static_assert(KPNP_SESSION_EVENTS >= KPNP_SESSION_HOLD + 1u, "the most events one call queues");

/* The slot for the next entry of a ring of cap entries holding *n from head, or cap when the ring is full. */
static uint32_t ring_slot(uint32_t head, uint32_t *n, uint32_t cap)
{
	if (*n == cap) {
		return cap;
	}
	(*n)++;
	return (head + *n - 1u) % cap;
}

/* A full ring, which the draining rule and the asserts above rule out: nothing queued is overwritten; the entry
   goes to a slot no one reads, and the session is dead (KPNP_E_CLOSED from then on). */
static void ring_overflow(kpnp_session *s)
{
	s->dead = true;
}

bool kpnp_session_waiting(const kpnp_session *s)
{
	return s->act_n > 0u || s->ev_n > 0u || s->batch.on;
}

kpnp_result kpnp_session_gate(const kpnp_session *s, kpnp_time_us now)
{
	if (s == NULL || kpnp_time_lt(now, s->now)) {
		return KPNP_E_INVALID;
	}
	if (s->dead) {
		return KPNP_E_CLOSED;
	}
	if (!s->started || kpnp_session_waiting(s)) {
		return KPNP_E_STATE;
	}
	return KPNP_OK;
}

kpnp_session_action *kpnp_session_act(kpnp_session *s, kpnp_session_action_kind kind, kpnp_msg_type t)
{
	uint32_t i = ring_slot(s->act_head, &s->act_n, KPNP_SESSION_ACTIONS);
	kpnp_session_action *a = i < KPNP_SESSION_ACTIONS ? &s->act[i] : &s->act_lost;

	if (a == &s->act_lost) {
		ring_overflow(s);
	}
	memset(a, 0, sizeof *a);
	a->kind = kind;
	a->msg_type = t;
	a->has_msg_type = true;
	a->expires = kpnp_time_never();
	return a;
}

kpnp_session_event *kpnp_session_event_push(kpnp_session *s, kpnp_session_ev_kind kind)
{
	uint32_t i = ring_slot(s->ev_head, &s->ev_n, KPNP_SESSION_EVENTS);
	kpnp_session_event *e = i < KPNP_SESSION_EVENTS ? &s->ev[i] : &s->ev_lost;

	if (e == &s->ev_lost) {
		ring_overflow(s);
	}
	memset(e, 0, sizeof *e);
	e->kind = kind;
	return e;
}

kpnp_result kpnp_session_fail(kpnp_session *s, uint32_t diag, kpnp_msg_type t)
{
	kpnp_session_action *a = kpnp_session_act(s, KPNP_SACT_PROTO_ERROR, t);
	const kpnp_diag_info *info = kpnp_diag_info_of(diag);

	a->diag = diag;
	a->code = KPNP_E_PROTOCOL;
	a->body = info != NULL ? info->text : kpnp_span_of(NULL, 0u);
	s->dead = true;
	return KPNP_E_PROTOCOL;
}

kpnp_session_action *kpnp_session_note(kpnp_session *s, uint32_t diag, kpnp_msg_type t)
{
	kpnp_session_action *a = kpnp_session_act(s, KPNP_SACT_DIAG, t);
	const kpnp_diag_info *info = kpnp_diag_info_of(diag);

	a->diag = diag;
	a->code = info != NULL ? info->code : KPNP_OK;
	return a;
}

void kpnp_session_send_scratch(kpnp_session *s, kpnp_msg_type t, size_t len)
{
	kpnp_session_action *a = kpnp_session_act(s, KPNP_SACT_SEND_S0, t);

	a->body = kpnp_span_of(s->scratch, len);
}

kpnp_mspan kpnp_session_scratch(const kpnp_session *s)
{
	return kpnp_mspan_of(s->scratch, s->scratch_cap);
}

kpnp_result kpnp_session_next_action(kpnp_session *s, kpnp_session_action *out)
{
	if (s == NULL || out == NULL) {
		return KPNP_E_INVALID;
	}
	if (s->act_n == 0u) {
		return kpnp_session_batch_next(s, out);
	}
	*out = s->act[s->act_head];
	s->act_head = (s->act_head + 1u) % KPNP_SESSION_ACTIONS;
	s->act_n--;
	return KPNP_OK;
}

kpnp_result kpnp_session_next_event(kpnp_session *s, kpnp_session_event *out)
{
	if (s == NULL || out == NULL) {
		return KPNP_E_INVALID;
	}
	if (s->ev_n == 0u) {
		return KPNP_E_STATE;
	}
	*out = s->ev[s->ev_head];
	s->ev_head = (s->ev_head + 1u) % KPNP_SESSION_EVENTS;
	s->ev_n--;
	return KPNP_OK;
}

/* ---- creation ---- */

/* What create takes, in its order: the session, params (with the peer's HELLO), signon, the scratch and on a
   server the hold queue, each with its worst padding. */
size_t kpnp_session_need(const kpnp_params_config *cfg)
{
	size_t n;

	if (cfg == NULL) {
		return SIZE_MAX;
	}
	n = kpnp_size_add(sizeof(kpnp_session) + _Alignof(kpnp_session) - 1u, kpnp_params_need(cfg));
	n = kpnp_size_add(n, kpnp_signon_need());
	if (cfg->side != KPNP_FROM_SERVER) {
		return kpnp_size_add(n, KPNP_SESSION_BODY_CLIENT);
	}
	n = kpnp_size_add(n, KPNP_SESSION_BODY_SERVER);
	return kpnp_size_add(n, KPNP_SESSION_HOLD_SLOTS * sizeof(kpnp_session_hold) + _Alignof(kpnp_session_hold) - 1u);
}

/* The parts in conn_arena after the session itself. */
static kpnp_result session_parts(kpnp_session *s, const kpnp_params_config *cfg)
{
	void *p = NULL;
	kpnp_result r = kpnp_params_create(s->conn_arena, cfg, &s->params);

	if (r == KPNP_OK) {
		r = kpnp_signon_create(s->conn_arena, cfg->side, &s->signon);
	}
	if (r == KPNP_OK) {
		s->scratch_cap = cfg->side == KPNP_FROM_SERVER ? KPNP_SESSION_BODY_SERVER : KPNP_SESSION_BODY_CLIENT;
		r = kpnp_arena_alloc(s->conn_arena, s->scratch_cap, 1u, &p);
		s->scratch = p;
	}
	if (r == KPNP_OK && cfg->side == KPNP_FROM_SERVER) {
		r = kpnp_session_hold_create(s);
	}
	return r;
}

kpnp_result kpnp_session_create(kpnp_arena *conn_arena, kpnp_arena *level_arena, const kpnp_params_config *cfg,
	kpnp_time_us now, kpnp_session **out)
{
	kpnp_arena_mark mark;
	kpnp_session *s;
	void *p = NULL;
	kpnp_result r;

	if (out == NULL) {
		return KPNP_E_INVALID;
	}
	*out = NULL;
	if (conn_arena == NULL || level_arena == NULL || cfg == NULL) {
		return KPNP_E_INVALID;
	}
	mark = kpnp_arena_mark_now(conn_arena);
	r = kpnp_arena_alloc(conn_arena, sizeof *s, _Alignof(kpnp_session), &p);
	if (r != KPNP_OK) {
		return r;
	}
	s = p;
	s->conn_arena = conn_arena;
	s->level_arena = level_arena;
	s->side = cfg->side;
	s->own = cfg->own;
	s->opened = now;
	s->now = now;
	s->level.size = (uint32_t)sizeof s->level;
	r = session_parts(s, cfg);
	if (r != KPNP_OK) {
		(void)kpnp_arena_rewind(conn_arena, mark);
		return r;
	}
	*out = s;
	return KPNP_OK;
}

kpnp_result kpnp_session_start(kpnp_session *s, kpnp_time_us now)
{
	size_t len = 0u;
	kpnp_result r;

	if (s == NULL || kpnp_time_lt(now, s->now)) {
		return KPNP_E_INVALID;
	}
	if (s->started) {
		return KPNP_E_STATE;
	}
	if (s->side == KPNP_FROM_CLIENT) {
		r = kpnp_params_write_hello(s->params, kpnp_session_scratch(s), &len);
		if (r != KPNP_OK) {
			return r;
		}
		(void)kpnp_signon_on_own_hello(s->signon);
		kpnp_session_send_scratch(s, kpnp_msg_type_of(KPNP_MSG_HELLO), len);
	}
	s->now = now;
	s->started = true;
	return KPNP_OK;
}

/* ---- the tick ---- */

kpnp_result kpnp_session_tick(kpnp_session *s, kpnp_time_us now)
{
	kpnp_result r = kpnp_session_gate(s, now);

	if (r != KPNP_OK) {
		return r;
	}
	s->now = now;
	kpnp_session_hold_release(s);
	return KPNP_OK;
}

/* ---- PARAM and ENTER ---- */

kpnp_result kpnp_session_send_param(kpnp_session *s, const kpnp_param_update *p, kpnp_time_us now)
{
	size_t len = 0u;
	kpnp_result r = kpnp_session_gate(s, now);

	if (r != KPNP_OK) {
		return r;
	}
	if (p == NULL) {
		return KPNP_E_INVALID;
	}
	if (!kpnp_signon_own_hello_sent(s->signon)) {
		return KPNP_E_STATE;
	}
	r = kpnp_params_write_param(s->params, p, kpnp_session_scratch(s), &len);
	if (r != KPNP_OK) {
		return r;
	}
	s->now = now;
	kpnp_session_send_scratch(s, kpnp_msg_type_of(KPNP_MSG_PARAM), len);
	return KPNP_OK;
}

/* The body is written first, which changes nothing; the sign-on state then takes the ENTER. Its refusal (a serial
   not that of a level whose READY was read, or an ENTER sent before) is the call's KPNP_E_STATE, and so is a serial
   the writer refuses, which no level has. */
kpnp_result kpnp_session_send_enter(kpnp_session *s, kpnp_level_serial serial, kpnp_time_us now)
{
	uint32_t diag = 0u;
	size_t len = 0u;
	kpnp_result r = kpnp_session_gate(s, now);

	if (r != KPNP_OK) {
		return r;
	}
	if (s->side != KPNP_FROM_CLIENT) {
		return KPNP_E_INVALID;
	}
	if (kpnp_serial_body_write(serial, kpnp_span_of(NULL, 0u), kpnp_session_scratch(s), &len) != KPNP_OK ||
	    kpnp_signon_on_enter(s->signon, serial, &diag) != KPNP_OK) {
		return KPNP_E_STATE;
	}
	s->now = now;
	kpnp_session_send_scratch(s, kpnp_msg_type_of(KPNP_MSG_ENTER), len);
	return KPNP_OK;
}

/* ---- close reasons, counters, accessors ---- */

bool kpnp_session_close_reason_allowed(const kpnp_session *s, kpnp_close_reason r)
{
	if (s == NULL) {
		return false;
	}
	if (r.v <= KPNP_CLOSE_CANNOT_HOLD) {
		return true;
	}
	return r.v >= KPNP_EXT_BASE_MIN && kpnp_params_ext_owns(s->params, r.v);
}

kpnp_close_reason kpnp_session_map_peer_close(const kpnp_session *s, kpnp_close_reason r)
{
	if (s == NULL || s->side != KPNP_FROM_CLIENT || kpnp_session_close_reason_allowed(s, r)) {
		return r;
	}
	return kpnp_close_reason_of(KPNP_CLOSE_PROTOCOL);
}

void kpnp_session_fill_stats(const kpnp_session *s, kpnp_conn_stats *st)
{
	if (s == NULL || st == NULL) {
		return;
	}
	st->levels = kpnp_signon_levels_count(s->signon);
	st->level = kpnp_signon_serial(s->signon);
}

const kpnp_params *kpnp_session_params(const kpnp_session *s)
{
	return s != NULL ? s->params : NULL;
}

const kpnp_signon *kpnp_session_signon(const kpnp_session *s)
{
	return s != NULL ? s->signon : NULL;
}
