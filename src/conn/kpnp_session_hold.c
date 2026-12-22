/* SPDX-License-Identifier: GPL-2.0-or-later */
/* COMMAND and USERINFO (10): a client's sends, and a server's queue of the messages it may not act on at once. The
   server acts on stream 0 in its order, so a COMMAND whose "after" command is not applied yet holds back every
   COMMAND and USERINFO behind it, for at most one second (REQ-INPUT-008). A server limits the COMMAND messages it
   takes in a second (REQ-INPUT-007) and ignores the sign-on and download commands of protocol 32
   (REQ-INPUT-016). */

#include "conn/kpnp_session_impl.h"

#include <string.h>

#include "base/kpnp_arith.h"
#include "codec/kpnp_stuffed.h"
#include "kpnp/codec/control.h"

/* 10: the longest a server waits for the command a message comes after. */
static const kpnp_dur_us hold_wait = {1000000u};
/* 10, REQ-INPUT-007: the window KPNP_SESSION_CMD_PER_SEC counts in. */
static const kpnp_dur_us rate_window = {1000000u};

kpnp_result kpnp_session_hold_create(kpnp_session *s)
{
	void *p = NULL;
	kpnp_result r = kpnp_arena_alloc_array(s->conn_arena, KPNP_SESSION_HOLD_SLOTS, sizeof *s->hold,
		_Alignof(kpnp_session_hold), &p);

	s->hold = p;
	return r;
}

/* ---- the queue ---- */

static kpnp_time_us deadline_of(const kpnp_session_hold *h)
{
	kpnp_time_us end;

	return kpnp_time_add(h->arrival, hold_wait, &end) ? end : kpnp_time_never();
}

/* REQ-INPUT-008: the head may be acted on once its command is applied or its wait is over. */
static bool head_due(const kpnp_session *s, const kpnp_session_hold *h)
{
	return !kpnp_cmd_num_lt(s->applied, h->after) || !kpnp_time_lt(s->now, deadline_of(h));
}

/* The head leaves the queue as an event; its text stays in its slot, which only a later call reuses. */
static void release_head(kpnp_session *s)
{
	kpnp_session_hold *h = &s->hold[s->hold_head];
	kpnp_session_event *e = kpnp_session_event_push(s, h->kind);

	e->after = h->after;
	e->text = kpnp_span_of(h->text, h->len);
	s->hold_head = (s->hold_head + 1u) % KPNP_SESSION_HOLD_SLOTS;
	s->hold_n--;
}

void kpnp_session_hold_release(kpnp_session *s)
{
	if (s->hold == NULL || s->dead) {
		return;
	}
	while (s->hold_n > 0u && head_due(s, &s->hold[s->hold_head])) {
		release_head(s);
	}
}

kpnp_time_us kpnp_session_wake(const kpnp_session *s)
{
	if (s == NULL || s->hold == NULL || s->dead || s->hold_n == 0u) {
		return kpnp_time_never();
	}
	return deadline_of(&s->hold[s->hold_head]);
}

/* 10: a message joins the end of the queue. A full queue lets its head go early (a wait shorter than one second),
   so nothing is dropped. The new slot is never the one a release of this call freed (KPNP_SESSION_HOLD_SLOTS). */
static void hold_admit(kpnp_session *s, kpnp_session_ev_kind kind, kpnp_cmd_num after, kpnp_span text)
{
	kpnp_session_hold *h;

	if (s->hold_n == KPNP_SESSION_HOLD) {
		release_head(s);
	}
	h = &s->hold[(s->hold_head + s->hold_n) % KPNP_SESSION_HOLD_SLOTS];
	s->hold_n++;
	h->kind = kind;
	h->after = after;
	h->arrival = s->now;
	h->len = text.n;
	if (text.n > 0u) {
		memcpy(h->text, text.p, text.n);
	}
}

/* REQ-INPUT-007: whether a COMMAND may be taken now, with at most KPNP_SESSION_CMD_PER_SEC in any one second: the
   oldest of the latest that many must be at least a second old, and it is then replaced. A time past the end of
   the clock keeps the cap on. */
static bool rate_take(kpnp_session *s)
{
	kpnp_time_us end;

	if (s->rate_n < KPNP_SESSION_CMD_PER_SEC) {
		s->rate_at[(s->rate_head + s->rate_n) % KPNP_SESSION_CMD_PER_SEC] = s->now;
		s->rate_n++;
		return true;
	}
	if (!kpnp_time_add(s->rate_at[s->rate_head], rate_window, &end) || kpnp_time_lt(s->now, end)) {
		return false;
	}
	s->rate_at[s->rate_head] = s->now;
	s->rate_head = (s->rate_head + 1u) % KPNP_SESSION_CMD_PER_SEC;
	return true;
}

/* ---- a server's receive ---- */

kpnp_result kpnp_session_rx_command(kpnp_session *s, kpnp_msg_type t, kpnp_span body)
{
	kpnp_command m;

	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	if (kpnp_command_read(body, &m) != KPNP_OK) {
		return kpnp_session_fail(s, KPNP_DIAG_CONTROL_BAD, t);
	}
	if (kpnp_cmd_is_p32_signon(m.text)) {
		kpnp_session_note(s, KPNP_DIAG_FORBIDDEN_CMD, t);
		return KPNP_OK;
	}
	if (!rate_take(s)) {
		kpnp_session_note(s, KPNP_DIAG_COMMAND_RATE, t);
		return KPNP_OK;
	}
	hold_admit(s, KPNP_SESEV_COMMAND, m.after, m.text);
	return KPNP_OK;
}

kpnp_result kpnp_session_rx_userinfo(kpnp_session *s, kpnp_msg_type t, kpnp_span body)
{
	kpnp_span text = kpnp_span_of(NULL, 0u);

	if (kpnp_userinfo_read(body, &text) != KPNP_OK) {
		return kpnp_session_fail(s, KPNP_DIAG_CONTROL_BAD, t);
	}
	hold_admit(s, KPNP_SESEV_USERINFO, kpnp_cmd_num_of(0u), text);
	return KPNP_OK;
}

kpnp_result kpnp_session_note_applied(kpnp_session *s, kpnp_cmd_num applied, kpnp_time_us now)
{
	kpnp_result r = kpnp_session_gate(s, now);

	if (r != KPNP_OK) {
		return r;
	}
	if (s->side != KPNP_FROM_SERVER) {
		return KPNP_E_INVALID;
	}
	s->now = now;
	if (kpnp_cmd_num_lt(s->applied, applied)) {
		s->applied = applied;
	}
	kpnp_session_hold_release(s);
	return KPNP_OK;
}

/* ---- a client's sends ---- */

/* 4.5, REQ-HELLO-016: a client's COMMAND or USERINFO goes after its HELLO. */
static kpnp_result client_gate(kpnp_session *s, kpnp_time_us now)
{
	kpnp_result r = kpnp_session_gate(s, now);

	if (r != KPNP_OK) {
		return r;
	}
	if (s->side != KPNP_FROM_CLIENT) {
		return KPNP_E_INVALID;
	}
	return kpnp_signon_own_hello_sent(s->signon) ? KPNP_OK : KPNP_E_STATE;
}

kpnp_result kpnp_session_send_command(kpnp_session *s, kpnp_cmd_num after, kpnp_span text, kpnp_time_us now)
{
	kpnp_command m;
	size_t len = 0u;
	kpnp_result r = client_gate(s, now);

	if (r != KPNP_OK) {
		return r;
	}
	if (kpnp_cmd_is_p32_signon(text)) {
		return KPNP_E_INVALID;
	}
	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	m.after = after;
	m.text = text;
	r = kpnp_command_write(&m, kpnp_session_scratch(s), &len);
	if (r != KPNP_OK) {
		return r;
	}
	s->now = now;
	kpnp_session_send_scratch(s, kpnp_msg_type_of(KPNP_MSG_COMMAND), len);
	return KPNP_OK;
}

kpnp_result kpnp_session_send_userinfo(kpnp_session *s, kpnp_span text, kpnp_time_us now)
{
	size_t len = 0u;
	kpnp_result r = client_gate(s, now);

	if (r != KPNP_OK) {
		return r;
	}
	r = kpnp_userinfo_write(text, kpnp_session_scratch(s), &len);
	if (r != KPNP_OK) {
		return r;
	}
	s->now = now;
	kpnp_session_send_scratch(s, kpnp_msg_type_of(KPNP_MSG_USERINFO), len);
	return KPNP_OK;
}
