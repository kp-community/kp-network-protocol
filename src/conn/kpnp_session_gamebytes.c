/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The gamebytes area (kpnp_session_gamebytes.h): LEGACY and GAMEDATA, a server's units and a client's bodies. */

#include "conn/kpnp_session_gamebytes.h"

#include <string.h>

#include "base/kpnp_arith.h"
#include "base/kpnp_bytes.h"
#include "base/kpnp_registry.h"
#include "codec/kpnp_stuffed.h"
#include "conn/kpnp_session_events.h"
#include "conn/kpnp_session_impl.h"
#include "kpnp/codec/gamebytes.h"
#include "kpnp/codec/payload.h"

/* 9.2: the protocol 32 message whose text the client reads as commands (9.4). */
#define GB_STUFFED_TEXT 13u

struct kpnp_session_gamebytes {
	bool waiting;             /* client: the event of the latest message waits */
	kpnp_msg_type type;       /* its type, LEGACY or GAMEDATA */
	kpnp_span body;           /* its body after the serial, in the message kpnp_session_recv was given */
};

_Static_assert(sizeof(struct kpnp_session_gamebytes) + _Alignof(struct kpnp_session_gamebytes) - 1u <=
	               KPNP_SESSION_GAMEBYTES_NEED,
	"the gamebytes area within its need");

static struct kpnp_session_gamebytes *gamebytes_of(const kpnp_session *s)
{
	if (s->srv != NULL) {
		return s->srv->gamebytes;
	}
	return s->cli != NULL ? s->cli->gamebytes : NULL;
}

size_t kpnp_session_gamebytes_need(const kpnp_params_config *cfg)
{
	(void)cfg;
	return KPNP_SESSION_GAMEBYTES_NEED;
}

kpnp_result kpnp_session_gamebytes_create(kpnp_session *s)
{
	struct kpnp_session_gamebytes *gb;
	void *p = NULL;
	kpnp_result r = kpnp_arena_alloc(s->conn_arena, sizeof *gb, _Alignof(struct kpnp_session_gamebytes), &p);

	if (r != KPNP_OK) {
		return r;
	}
	gb = p;
	memset(gb, 0, sizeof *gb);
	if (s->srv != NULL) {
		s->srv->gamebytes = gb;
	} else {
		s->cli->gamebytes = gb;
	}
	return KPNP_OK;
}

void kpnp_session_gamebytes_on_level(kpnp_session *s, kpnp_level_serial serial, kpnp_arena *level)
{
	struct kpnp_session_gamebytes *gb = gamebytes_of(s);

	(void)serial;
	(void)level;
	gb->waiting = false; /* a body of the level before is not given (none can wait here: the gate) */
	gb->body = kpnp_span_of(NULL, 0u);
}

/* ---- the client's bodies ---- */

kpnp_result kpnp_session_gamebytes_rx(kpnp_session *s, kpnp_msg_type t, kpnp_span body)
{
	struct kpnp_session_gamebytes *gb = gamebytes_of(s);

	if (body.n == 0u) {
		return KPNP_OK; /* 9.2: a body with no message has no effect */
	}
	gb->waiting = true;
	gb->type = t;
	gb->body = body;
	return KPNP_OK;
}

kpnp_result kpnp_session_gamebytes_next_event(kpnp_session *s, kpnp_session_event *out)
{
	struct kpnp_session_gamebytes *gb = gamebytes_of(s);

	if (gb == NULL || !gb->waiting) {
		return KPNP_E_STATE;
	}
	memset(out, 0, sizeof *out);
	out->kind = KPNP_SESEV_GAME_BYTES;
	out->record = gb->body;
	out->type = gb->type;
	gb->waiting = false;
	return KPNP_OK;
}

bool kpnp_session_gamebytes_waiting(const kpnp_session *s)
{
	const struct kpnp_session_gamebytes *gb = gamebytes_of(s);

	return gb != NULL && gb->waiting;
}

/* ---- the server's units ---- */

/* 9.4, REQ-STUFF-004: a command of a protocol 32 sign-on or level change, which Section 11 replaces: one whose first
   word is "precache", "changing" or "reconnect", or a "cmd" whose first argument is a sign-on or download command
   (16, REQ-REG-015). A "cmd" discarded only for its length (REQ-REG-012) is not one. */
static bool signon_command(const kpnp_stuffed_cmd *c)
{
	if (kpnp_reg_word_is(c->command, "precache") || kpnp_reg_word_is(c->command, "changing") ||
	    kpnp_reg_word_is(c->command, "reconnect")) {
		return true;
	}
	if (!kpnp_reg_word_is(c->command, "cmd")) {
		return false;
	}
	/* a discarded command's arg is the whole command, its first word included, quoted or not: its text is taken again
	   as the splitter took it, with no offset into the arg. A kept one's arg is its text already. */
	if (c->action == KPNP_STUFF_DISCARDED) {
		return kpnp_cmd_is_p32_signon(kpnp_stuffed_cmd_text(c->arg));
	}
	return kpnp_cmd_is_p32_signon(c->arg);
}

/* Whether the text of a stuffed text (up to its zero byte, or its end) holds a sign-on command. */
static bool signon_text(kpnp_span text)
{
	const uint8_t *z = text.n != 0u ? memchr(text.p, 0, text.n) : NULL;
	kpnp_stuffed_iter it;
	kpnp_stuffed_cmd c;

	if (z != NULL) {
		text.n = (size_t)(z - text.p);
	}
	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	if (kpnp_stuffed_begin(&it, text) != KPNP_OK) {
		return false;
	}
	memset(&c, 0, sizeof c);
	c.size = (uint32_t)sizeof c;
	while (kpnp_stuffed_next(&it, &c) == KPNP_OK) {
		if (signon_command(&c)) {
			return true;
		}
	}
	return false;
}

/* 9.4: whether unit, which the test lets through, is a stuffed text of a sign-on. A LEGACY one begins with the byte
   13 and its text; a GAMEDATA one with an item holding 13 (the test has read it) and a string item, its text. */
static bool signon_unit(kpnp_msg_type t, kpnp_span unit)
{
	kpnp_gamedata_item item;
	size_t used = 0u;

	if (t.v == KPNP_MSG_LEGACY) {
		return unit.p[0] == GB_STUFFED_TEXT && signon_text(kpnp_span_of(unit.p + 1u, unit.n - 1u));
	}
	memset(&item, 0, sizeof item);
	item.size = (uint32_t)sizeof item;
	if (kpnp_gamedata_read(unit, &item, &used) != KPNP_OK || ((uint64_t)item.num & 0xFFu) != GB_STUFFED_TEXT) {
		return false;
	}
	memset(&item, 0, sizeof item);
	item.size = (uint32_t)sizeof item;
	if (kpnp_gamedata_read(kpnp_span_of(unit.p + used, unit.n - used), &item, &used) != KPNP_OK ||
	    item.kind != KPNP_GD_STRING) {
		return false;
	}
	return signon_text(item.text);
}

/* 9.2, 9.3: the test of unit (not empty), its verdict in *v: KPNP_OK, or the GAMEDATA reader's refusal of a first
   item of kind 1 to 3, which is no verdict (9.3, REQ-GAMEDATA-008). A GAMEDATA unit is judged by the byte protocol
   32 would have written first, as a LEGACY one by its first byte. */
static kpnp_result unit_test(kpnp_msg_type t, kpnp_span unit, uint32_t *v)
{
	return t.v == KPNP_MSG_GAMEDATA ? kpnp_gamedata_unit_test(unit, v) : kpnp_legacy_unit_test(unit, v);
}

/* 11.1: the unit once tested: held back before ENTER, else joined on the way the call asks for (the events area
   holds the bodies of both, kpnp_session_events_unit). */
static kpnp_result queue_unit(kpnp_session *s, const kpnp_session_unit *u, kpnp_time_us now)
{
	kpnp_signon_phase ph = kpnp_signon_phase_of(s->signon);
	size_t len = kpnp_size_add(kpnp_varint_size(kpnp_signon_serial(s->signon).v), u->bytes.n);

	if (ph != KPNP_PHASE_READY && ph != KPNP_PHASE_PLAYING) {
		return KPNP_E_STATE;
	}
	if (ph == KPNP_PHASE_READY && !u->reliable) {
		s->now = now; /* 11.1, REQ-SIGNON-002: not sent before ENTER */
		(void)kpnp_session_note(s, KPNP_DIAG_NOT_ENTERED, u->type);
		return KPNP_OK;
	}
	if ((uint64_t)len > kpnp_params_peer_limits(s->params)->max_message || len > s->scratch_cap) {
		return KPNP_E_LIMIT;
	}
	return kpnp_session_events_unit(s, u, len, now);
}

/* What the test makes of u (not empty), its verdict in *v: KPNP_EMPTY when it is to be sent, else the call's
   result. 9 and 10 end the connection (the caller closes it), an unlisted number is counted and refused, both
   taking the call's time; a reader's refusal and a sign-on text are refused, counted as nothing. */
static kpnp_result judge(kpnp_session *s, const kpnp_session_unit *u, kpnp_time_us now, uint32_t *v)
{
	if (unit_test(u->type, u->bytes, v) != KPNP_OK) {
		*v = KPNP_UNIT_NEVER;
		return KPNP_E_INVALID; /* 9.3: not sent, and the call reports the reader's fault */
	}
	if (*v == KPNP_UNIT_SEND) {
		if (signon_unit(u->type, u->bytes)) {
			*v = KPNP_UNIT_NEVER;
			return KPNP_E_INVALID; /* 9.4, REQ-STUFF-004 */
		}
		return KPNP_EMPTY;
	}
	s->now = now;
	if (*v == KPNP_UNIT_NEVER) {
		(void)kpnp_session_note(s, KPNP_DIAG_UNIT_REFUSED, u->type); /* REQ-LEGACY-001 */
		return KPNP_E_INVALID;
	}
	return KPNP_OK;
}

kpnp_result kpnp_session_gamebytes_send(kpnp_session *s, const kpnp_session_unit *u, kpnp_time_us now,
	uint32_t *verdict)
{
	uint32_t v = KPNP_UNIT_NEVER;
	kpnp_result r = kpnp_session_gate(s, now);

	if (verdict != NULL) {
		*verdict = KPNP_UNIT_NEVER;
	}
	if (r != KPNP_OK) {
		return r;
	}
	if (u == NULL || s->srv == NULL || (u->type.v != KPNP_MSG_LEGACY && u->type.v != KPNP_MSG_GAMEDATA) ||
	    !kpnp_span_valid(u->bytes)) {
		return KPNP_E_INVALID;
	}
	if (u->bytes.n == 0u) {
		return KPNP_OK; /* 9.2: a send call with no byte makes no unit */
	}
	r = judge(s, u, now, &v);
	if (verdict != NULL) {
		*verdict = v;
	}
	return r == KPNP_EMPTY ? queue_unit(s, u, now) : r;
}
