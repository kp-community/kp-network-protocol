/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The client's events: the session's turned into the client's, the ring, next_event and wake.

   The ring never overflows, by construction. One entry is held for the CLOSED event, which is pushed once, when
   the attempt moves from KPNP to ENDED (or from NEW or WORD, by a close). A message event is pushed only by a
   session call or drain, which the client makes only when kpnp_endring_room (capacity - 1 - message events
   waiting) is at least one step, and one step gives at most KPNP_ENDPUMP_STEP - 2 events. The connection's
   messages wait in its delivery while there is no room for a step (back-pressure): next_event hands them up as
   the caller takes events, so no message event is lost. A DIAGNOSTIC event is pushed only while the room is at
   least one, so it keeps the same bound. The diagnostic that ends the connection takes no entry: next_event gives
   it from the summary when it reaches the CLOSED event, which it gives at the next call (kpnp_endpump.h). */

#include <string.h>

#include "base/kpnp_arith.h"
#include "endpoint/kpnp_client_impl.h"

/* Every text an event carries fits its entry: the reader of CLOSE and the caller's check bound it. A LEVEL's
   texts fit by the offsets of kpnp_client_impl.h, and its reader bounds each. */
_Static_assert(KPNP_CLI_TEXT > KPNP_CLOSE_TEXT_MAX, "an event's inline text holds the longest CLOSE text");

kpnp_cli_event *kpnp_cli_push(kpnp_client *c, uint32_t kind, bool ending)
{
	kpnp_cli_event *e = &c->ev[kpnp_endring_push(&c->ring, ending)];

	memset(e, 0, sizeof *e);
	e->ev.size = (uint32_t)sizeof e->ev;
	e->ev.kind = kind;
	e->ending = ending;
	return e;
}

/* The summary as the connection ends: frozen from it after the accepting answer; before it there is no connection,
   so zeros, version 0 and opened and closed the latest now (kpnp/kpnp.h, kpnp_client_conn_stats). */
static void freeze(kpnp_client *c, const kpnp_endclose *end)
{
	kpnp_endinfo i;

	i.opened = c->answered;
	i.peer = NULL;
	i.version = c->version;
	if (c->state == KPNP_CLI_KPNP) {
		kpnp_endpump_freeze(&c->conn, &i, end, &c->sum);
		return;
	}
	i.opened = c->now;
	i.version = kpnp_proto_ver_of(0u);
	kpnp_endpump_freeze_none(&i, end, &c->sum); /* a close before the answer ends at the latest now */
}

void kpnp_cli_push_closed(kpnp_client *c, const kpnp_endclose *end)
{
	kpnp_cli_event *e;

	freeze(c, end);
	e = kpnp_cli_push(c, KPNP_CEV_CLOSED, true);
	e->ev.u.closed.reason = end->reason;
	e->ev.u.closed.text = kpnp_endpump_copy(e->text, sizeof e->text, end->text);
	e->ev.u.closed.summary = &c->sum.sum;
	e->ev.u.closed.cause = end->cause;
	e->ev.u.closed.by_peer = end->cause == KPNP_CAUSE_PEER ? 1u : 0u;
	c->state = KPNP_CLI_ENDED;
}

/* 7.1: LEVEL, its texts copied into the entry: the session keeps only the newest level's, and the ring can hold
   the events of two levels. */
static void level_event(kpnp_client *c, const kpnp_session_event *v)
{
	kpnp_cli_event *e = kpnp_cli_push(c, KPNP_CEV_LEVEL, false);
	const kpnp_level *lv = v->level;
	uint8_t *t = e->text;

	e->ev.u.level.serial = v->serial;
	e->ev.u.level.tick_len = kpnp_dur_of(lv->tick_usec);
	e->ev.u.level.flags = lv->flags;
	e->ev.u.level.map = kpnp_endpump_copy(t + KPNP_CLI_MAP_AT, KPNP_MAP_MAX, lv->map);
	e->ev.u.level.title = kpnp_endpump_copy(t + KPNP_CLI_TITLE_AT, KPNP_TITLE_MAX, lv->title);
	e->ev.u.level.move_id = kpnp_endpump_copy(t + KPNP_CLI_MOVE_ID_AT, KPNP_MOVE_ID_MAX, lv->move_id);
	e->ev.u.level.player = lv->player;
	e->ev.u.level.game = lv->game;
	e->ev.u.level.movement = lv->movement;
}

/* 7.2: CLASS, as its CLASSDEF declared it, and whether a binding of the caller holds it. */
static void class_event(kpnp_client *c, const kpnp_session_event *v)
{
	kpnp_cli_event *e = kpnp_cli_push(c, KPNP_CEV_CLASS, false);
	kpnp_classdef d;

	memset(&d, 0, sizeof d);
	d.size = (uint32_t)sizeof d;
	(void)kpnp_class_info(v->cls, &d); /* a class the session compiled */
	e->ev.u.cls.kind = d.kind;
	e->ev.u.cls.field_count = d.field_count;
	e->ev.u.cls.id = d.id;
	e->ev.u.cls.bound = v->bound ? 1u : 0u;
	e->ev.u.cls.name = d.name;
}

void kpnp_cli_sink(void *owner, const kpnp_session_event *v)
{
	kpnp_client *c = owner;
	kpnp_cli_event *e;

	switch (v->kind) {
	case KPNP_SESEV_CONNECTED:
		e = kpnp_cli_push(c, KPNP_CEV_CONNECTED, false);
		kpnp_endpump_hello(&c->conn, &e->ev.u.connected);
		c->connected = true;
		break;
	case KPNP_SESEV_PARAM:
		e = kpnp_cli_push(c, KPNP_CEV_PARAM, false);
		kpnp_endpump_param(&v->param, &e->ev.u.param);
		break;
	case KPNP_SESEV_LEVEL:
		level_event(c, v);
		break;
	case KPNP_SESEV_CLASS:
		class_event(c, v);
		break;
	case KPNP_SESEV_READY:
		e = kpnp_cli_push(c, KPNP_CEV_READY, false);
		e->ev.u.ready.serial = v->serial;
		break;
	default:
		break; /* ENTER, COMMAND and USERINFO are a server's */
	}
}

/* Library interface; no section of the RFC applies. */
kpnp_result kpnp_client_next_event(kpnp_client *c, kpnp_client_event *ev)
{
	const kpnp_cli_event *e;
	uint32_t size;
	kpnp_result r;

	if (c == NULL || ev == NULL) {
		return KPNP_E_INVALID;
	}
	r = kpnp_check_size(ev->size, sizeof *ev, sizeof *ev);
	if (r != KPNP_OK) {
		return r;
	}
	if (c->state == KPNP_CLI_OVER) {
		return KPNP_E_CLOSED;
	}
	if (c->state == KPNP_CLI_KPNP) {
		if (c->conn.backlog) {
			(void)kpnp_cli_feed(c); /* a fault found here is reported by the CLOSED event */
		}
		kpnp_cli_check_end(c); /* and the diagnostics that waited for room */
	}
	if (c->ring.n == 0u) {
		return KPNP_EMPTY;
	}
	e = &c->ev[kpnp_endring_front(&c->ring)];
	size = ev->size;
	memset(ev, 0, size);
	ev->size = size;
	/* kpnp/diag.h: the diagnostic that ends the connection, just before its CLOSED event, which waits */
	if (e->ending && kpnp_endpump_end_diag(&c->sum, &ev->u.diagnostic)) {
		ev->kind = KPNP_CEV_DIAGNOSTIC;
		return KPNP_OK;
	}
	kpnp_endring_pop(&c->ring, e->ending);
	*ev = e->ev;
	ev->size = size;
	if (e->ending) {
		c->state = KPNP_CLI_OVER; /* the attempt is over (kpnp/kpnp.h, Attempts) */
	}
	return KPNP_OK;
}

/* 5.5 */
kpnp_time_us kpnp_client_wake(const kpnp_client *c)
{
	kpnp_time_us wake;

	if (c == NULL || c->state != KPNP_CLI_KPNP) {
		return kpnp_time_never();
	}
	wake = kpnp_endpump_wake(&c->conn);
	if (!c->got_dgram && !kpnp_endpump_closing(&c->conn)) {
		kpnp_time_us due = kpnp_endpump_hold_end(c->answered); /* 4.4: the first datagram's five seconds */

		if (kpnp_time_lt(due, wake)) {
			wake = due;
		}
	}
	return wake;
}
