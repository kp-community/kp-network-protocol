/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The messages of an extension's block (kpnp_session_ext.h). */

#include "conn/kpnp_session_ext.h"

#include "base/kpnp_arith.h"
#include "base/kpnp_registry.h"
#include "conn/kpnp_session_hold.h"
#include "conn/kpnp_session_impl.h"

/* 4.7, 6.4: a place a message of an extension's from side may travel in: D, S0, and S1 from a server. */
static bool ext_place(kpnp_reg_place place, kpnp_reg_from side)
{
	return place == KPNP_PLACE_D || place == KPNP_PLACE_S0 || (place == KPNP_PLACE_S1 && side == KPNP_FROM_SERVER);
}

bool kpnp_session_ext_owns(const kpnp_session *s, kpnp_msg_type t, kpnp_reg_place place)
{
	return t.v >= KPNP_EXT_BASE_MIN && ext_place(place, kpnp_reg_peer_of(s->side)) &&
	       kpnp_params_ext_owns(s->params, t.v);
}

void kpnp_session_ext_rx(kpnp_session *s, kpnp_msg_type t, kpnp_reg_place place, kpnp_span body)
{
	kpnp_session_event *e;

	if (place == KPNP_PLACE_S0 && kpnp_session_hold_ext(s, t, body)) {
		return; /* behind the messages of stream 0 the hold queue holds */
	}
	e = kpnp_session_event_push(s, KPNP_SESEV_EXT_MESSAGE);
	e->type = t;
	e->place = place;
	e->record = body;
}

/* The action kind of place, which the caller has judged to be D, S0 or S1. */
static kpnp_session_action_kind kind_of(kpnp_reg_place place)
{
	if (place == KPNP_PLACE_S1) {
		return KPNP_SACT_SEND_S1;
	}
	return place == KPNP_PLACE_S0 ? KPNP_SACT_SEND_S0 : KPNP_SACT_SEND_DIRECT;
}

kpnp_result kpnp_session_ext_send(kpnp_session *s, kpnp_msg_type t, kpnp_reg_place place, kpnp_span body,
	kpnp_time_us now)
{
	kpnp_session_action *a;
	kpnp_result r = kpnp_session_gate_send(s, now);

	if (r != KPNP_OK) {
		return r;
	}
	if (!ext_place(place, s->side) || !kpnp_params_ext_owns(s->params, t.v) || !kpnp_span_valid(body)) {
		return KPNP_E_INVALID;
	}
	s->now = now;
	a = kpnp_session_act(s, kind_of(place), t);
	a->body = body;
	if (place == KPNP_PLACE_D && !kpnp_time_add(now, kpnp_dur_of(KPNP_SESSION_EXT_DIRECT_LIFE_US), &a->expires)) {
		a->expires = kpnp_time_never();
	}
	return KPNP_OK;
}
