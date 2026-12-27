/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The messages of an extension's block (kpnp_session_ext.h). */

#include "conn/kpnp_session_ext.h"

#include <string.h>

#include "base/kpnp_arith.h"
#include "conn/kpnp_session_impl.h"

bool kpnp_session_ext_owns(const kpnp_session *s, kpnp_reg_place place, kpnp_msg_type t)
{
	bool in = place == KPNP_PLACE_D || place == KPNP_PLACE_S0 || (place == KPNP_PLACE_S1 && s->side == KPNP_FROM_CLIENT);

	return in && kpnp_params_ext_owns(s->params, t.v);
}

kpnp_result kpnp_session_ext_rx(kpnp_session *s, kpnp_msg_type t, kpnp_reg_place place, kpnp_span body)
{
	kpnp_session_event *e = kpnp_session_event_push(s, KPNP_SESEV_EXT_MESSAGE);

	e->type = t;
	e->place = place;
	e->record = body;
	return KPNP_OK;
}

const kpnp_ext_name *kpnp_session_ext_name(const kpnp_session *s, kpnp_msg_type t, uint32_t *offset)
{
	size_t i;

	for (i = 0u; i < kpnp_params_active_ext_count(s->params); i++) {
		const kpnp_param_ext *e = kpnp_params_active_ext_at(s->params, i);

		if (e->base != 0u && t.v >= e->base && t.v - e->base < KPNP_EXT_BLOCK) {
			*offset = (uint32_t)(t.v - e->base); /* below KPNP_EXT_BLOCK */
			return &e->name;
		}
	}
	return NULL;
}

bool kpnp_session_ext_type(const kpnp_session *s, const char *name, size_t offset, kpnp_msg_type *t)
{
	kpnp_span want = kpnp_span_of(name, strlen(name));
	size_t i;

	for (i = 0u; i < kpnp_params_active_ext_count(s->params) && offset < KPNP_EXT_BLOCK; i++) {
		const kpnp_param_ext *e = kpnp_params_active_ext_at(s->params, i);

		if (e->base != 0u && kpnp_span_eq(kpnp_ext_name_span(&e->name), want)) {
			*t = kpnp_msg_type_of(e->base + offset);
			return true;
		}
	}
	return false;
}

size_t kpnp_session_ext_bases(const kpnp_session *s, uint64_t *out, size_t cap)
{
	size_t n = 0u;
	size_t i;

	for (i = 0u; i < kpnp_params_active_ext_count(s->params); i++) {
		uint64_t base = kpnp_params_active_ext_at(s->params, i)->base;

		if (base != 0u) {
			if (n < cap) {
				out[n] = base;
			}
			n++;
		}
	}
	return n;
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
	bool sendable;

	if (r != KPNP_OK) {
		return r;
	}
	sendable = (place == KPNP_PLACE_D || place == KPNP_PLACE_S0 || (place == KPNP_PLACE_S1 && s->side == KPNP_FROM_SERVER)) &&
		kpnp_params_ext_owns(s->params, t.v) && kpnp_span_valid(body);
	if (!sendable) {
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
