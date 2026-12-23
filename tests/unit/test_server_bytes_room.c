/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.server_bytes_room: kpnp_server_game_bytes against its connection's delivery (white-box, over the server
   harness with a client played by hand, entered). The units a call joins are held by the session until the next
   poll flushes them (9.2): what is held leaves every room figure the endpoint gives, what is held always fits at
   the flush, and stream 0 carries one message for the units of one type in a row. Delivery's own rules stand: an
   unreliable unit still goes at the end of its wait and is dropped after it (5.5); one too large for a datagram
   goes alone on stream 0, where the session counts it; and a direct queue full of a snapshot's parts refuses an
   unreliable unit with KPNP_E_BUFFER rather than closing. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_bytes.h"
#include "conn/kpnp_session_events.h"
#include "conn/kpnp_session_impl.h"
#include "endpoint/kpnp_endpump.h"
#include "endpoint/kpnp_server_impl.h"
#include "server_harness.h"

#define BIG 2000u
#define FILL 1000u

static sh g;
static sh_s0 g_s0;
static uint8_t g_big[BIG];

/* A server with one connection that has entered the level of sh_classes_min; its slot. Stream 0 as the server
   sent it so far is in g_s0. */
static kpnp_srv_slot *entered(sh_client *c)
{
	memset(c, 0, sizeof *c);
	memset(&g_s0, 0, sizeof g_s0);
	sh_config(&g, 1u);
	if (sh_create(&g, KPNP_LEVEL_OPEN) != KPNP_OK || sh_classes_min(&g) != KPNP_OK ||
	    sh_connected(&g, c, 1u, 1000u) != KPNP_OK || kpnp_server_level(g.s, c->cid, kpnp_entity_of(1u)) != KPNP_OK) {
		return NULL;
	}
	sh_s0_collect(&g, c->cid, &g_s0);
	if (sh_send(&g, c, KPNP_MSG_ENTER, "\x01", 1u) != KPNP_OK) {
		return NULL;
	}
	(void)sh_drain(&g, 0u);
	sh_s0_collect(&g, c->cid, &g_s0); /* the server's time is the harness's */
	return kpnp_srv_lookup(g.s, c->cid);
}

static kpnp_game_bytes unit_of(uint32_t kind, const uint8_t *b, size_t n, bool reliable)
{
	kpnp_game_bytes u;

	memset(&u, 0, sizeof u);
	u.size = (uint32_t)sizeof u;
	u.kind = kind;
	u.unit = kpnp_span_of(b, n);
	u.reliable = reliable ? 1u : 0u;
	return u;
}

static kpnp_game_bytes unreliable(const uint8_t *b, size_t n)
{
	return unit_of(KPNP_GB_LEGACY, b, n, false);
}

/* The LEGACY messages sent directly in the datagrams the server gives c now. */
static size_t direct_legacy(kpnp_conn_id c)
{
	sh_out o;
	size_t n = 0u;
	size_t k;

	for (k = 0u; k < 64u && sh_poll(&g, c, &o) == KPNP_OK; k++) {
		n += sh_count(&o, c, KPNP_MSG_LEGACY);
	}
	return n;
}

static kpnp_conn_stats stats_of(kpnp_conn_id c)
{
	kpnp_conn_stats st;

	memset(&st, 0, sizeof st);
	st.size = (uint32_t)sizeof st;
	TEST_CHECK(kpnp_server_conn_stats(g.s, c, &st) == KPNP_OK);
	return st;
}

static kpnp_session_held held_of(const kpnp_srv_slot *x)
{
	kpnp_session_held h;

	kpnp_session_flush_held(x->conn.sess, &h);
	return h;
}

/* The bytes of the level's serial in a body. */
static size_t serial_bytes(const kpnp_srv_slot *x)
{
	return kpnp_varint_size(kpnp_signon_serial(kpnp_session_signon(x->conn.sess)).v);
}

/* 5.5: an unreliable unit waits one snapshot interval (the client states none: one tick of the level, 100 ms here);
   held until the poll, it still goes at the end of that wait, and one not sent by then is dropped and counted. */
static void unreliable_dropped_after_its_wait(void)
{
	static const uint8_t u[] = {12u, 'a', 0u};
	const kpnp_game_bytes gb = unreliable(u, sizeof u);
	sh_client c;
	kpnp_srv_slot *x = entered(&c);
	const uint64_t wait = g.level.tick_len.v;

	TEST_ASSERT(x != NULL);
	TEST_CHECK(wait == 100000u);
	TEST_CHECK(kpnp_server_game_bytes(g.s, c.cid, &gb) == KPNP_OK);
	sh_at(&g, wait);
	TEST_CHECK(direct_legacy(c.cid) == 1u);
	TEST_CHECK(kpnp_server_game_bytes(g.s, c.cid, &gb) == KPNP_OK);
	sh_at(&g, wait + 1u);
	TEST_CHECK(direct_legacy(c.cid) == 0u);
	TEST_CHECK(stats_of(c.cid).direct_dropped == 1u);
	TEST_CHECK(sh_destroy(&g));
}

/* 5.5, 6.5: an unreliable unit too large for a datagram goes alone on stream 0 at its call, counted by delivery, and
   its framed bytes count at the end of the session's stream 0, so that declarations after it are acknowledged only
   with it. */
static void oversize_unreliable_on_stream_0(void)
{
	const kpnp_game_bytes gb = unreliable(g_big, BIG);
	sh_client c;
	kpnp_srv_slot *x;
	kpnp_stream_off before;

	memset(g_big, 'b', sizeof g_big);
	g_big[0] = 12u;
	g_big[BIG - 1u] = 0u;
	x = entered(&c);
	TEST_ASSERT(x != NULL);
	if (x == NULL) {
		return;
	}
	TEST_CHECK(BIG + 1u > kpnp_delivery_direct_max(x->conn.d));
	before = x->conn.sess->s0_end;
	TEST_CHECK(kpnp_server_game_bytes(g.s, c.cid, &gb) == KPNP_OK);
	TEST_CHECK(stats_of(c.cid).direct_to_stream == 1u);
	TEST_CHECK(x->conn.sess->s0_end.v ==
		before.v + kpnp_framed_size(kpnp_msg_type_of(KPNP_MSG_LEGACY), BIG + 1u)); /* the serial: one byte */
	TEST_CHECK(direct_legacy(c.cid) == 0u);
	TEST_CHECK(sh_destroy(&g));
}

/* 8.4: the parts of a snapshot give way to a newer snapshot only: a direct queue full of them leaves an unreliable
   unit no room, and the call is KPNP_E_BUFFER with nothing queued or held; the connection stays open, the parts
   waiting. */
static void queue_of_parts_refuses_a_unit(void)
{
	static const uint8_t u[] = {12u, 'c', 0u};
	const kpnp_game_bytes gb = unreliable(u, sizeof u);
	sh_client c;
	kpnp_srv_slot *x = entered(&c);
	size_t parts = 0u;
	size_t room;

	TEST_ASSERT(x != NULL);
	if (x == NULL) {
		return;
	}
	memset(g_big, 0, sizeof g_big);
	while (parts < 1000u && kpnp_delivery_direct_part(x->conn.d, kpnp_msg_type_of(KPNP_MSG_SNAP),
		kpnp_span_of(g_big, 100u), kpnp_time_of(UINT64_MAX), kpnp_snap_num_of(1u)) == KPNP_OK) {
		parts++;
	}
	while (parts < 2000u && kpnp_delivery_direct_part(x->conn.d, kpnp_msg_type_of(KPNP_MSG_SNAP),
		kpnp_span_of(g_big, 1u), kpnp_time_of(UINT64_MAX), kpnp_snap_num_of(1u)) == KPNP_OK) {
		parts++; /* the last bytes, in the smallest parts */
	}
	room = kpnp_delivery_direct_room_for(x->conn.d, kpnp_snap_num_of(0u));
	TEST_CHECK(parts > 0u && room < sizeof u + 1u + KPNP_DELIVERY_DIRECT_ENTRY);
	TEST_CHECK(kpnp_delivery_direct_room(x->conn.d) > room); /* a newer snapshot would have room */
	TEST_CHECK(kpnp_server_game_bytes(g.s, c.cid, &gb) == KPNP_E_BUFFER);
	TEST_CHECK(!kpnp_srv_ending(x));
	TEST_CHECK(held_of(x).direct == 0u);
	TEST_CHECK(kpnp_delivery_direct_room_for(x->conn.d, kpnp_snap_num_of(0u)) == room);
	TEST_CHECK(sh_destroy(&g));
}

/* 9.2: the units a call joins are held until the poll, and every room figure of the endpoint leaves them out:
   stream 0's by the framed bytes of the body held, the direct queue's (of no group, and the areas' send room) by
   its entry and body; delivery itself has queued nothing yet. The poll's flush queues them, and the figures are
   delivery's again. */
static void held_units_leave_the_room_figures(void)
{
	static const uint8_t u[] = {12u, 'h', 'e', 'l', 'd', 0u};
	const kpnp_msg_type legacy = kpnp_msg_type_of(KPNP_MSG_LEGACY);
	const kpnp_game_bytes rel = unit_of(KPNP_GB_LEGACY, u, sizeof u, true);
	const kpnp_game_bytes unrel = unreliable(u, sizeof u);
	sh_client c;
	kpnp_srv_slot *x = entered(&c);
	kpnp_session_send_room room;
	uint64_t s0;
	uint64_t direct;
	uint64_t send_room;
	size_t k;

	TEST_ASSERT(x != NULL);
	if (x == NULL) {
		return;
	}
	k = serial_bytes(x);
	s0 = kpnp_endpump_s0_room(&x->conn);
	direct = kpnp_endpump_ungrouped_room(&x->conn);
	kpnp_endpump_send_room(&x->conn, g.s->now, &room);
	send_room = room.room;
	TEST_CHECK(kpnp_server_game_bytes(g.s, c.cid, &rel) == KPNP_OK);
	TEST_CHECK(kpnp_server_game_bytes(g.s, c.cid, &rel) == KPNP_OK);
	TEST_CHECK(kpnp_server_game_bytes(g.s, c.cid, &unrel) == KPNP_OK);
	TEST_CHECK(held_of(x).s0 == kpnp_framed_size(legacy, k + 2u * sizeof u));
	TEST_CHECK(kpnp_endpump_s0_room(&x->conn) == s0 - kpnp_framed_size(legacy, k + 2u * sizeof u));
	TEST_CHECK((uint64_t)kpnp_delivery_stream_room(x->conn.d, kpnp_stream_id_of(0u)) == s0);
	TEST_CHECK(held_of(x).direct == KPNP_DELIVERY_DIRECT_ENTRY + k + sizeof u);
	TEST_CHECK(kpnp_endpump_ungrouped_room(&x->conn) == direct - (KPNP_DELIVERY_DIRECT_ENTRY + k + sizeof u));
	kpnp_endpump_send_room(&x->conn, g.s->now, &room);
	TEST_CHECK(room.room == send_room - (KPNP_DELIVERY_DIRECT_ENTRY + k + sizeof u));
	TEST_CHECK(direct_legacy(c.cid) == 1u);
	TEST_CHECK(held_of(x).s0 == 0u && held_of(x).direct == 0u);
	TEST_CHECK(kpnp_endpump_s0_room(&x->conn) ==
		(uint64_t)kpnp_delivery_stream_room(x->conn.d, kpnp_stream_id_of(0u)));
	TEST_CHECK(sh_destroy(&g));
}

/* REQ-LEGACY-002, REQ-LEGACY-003, REQ-GAMEDATA-003: five reliable units, L1, L2, L3, G1, L4, between two polls are
   three messages on stream 0 after what came before: LEGACY, GAMEDATA, LEGACY, in the order of the calls. */
static void one_message_a_stream_0_batch(void)
{
	static const uint8_t l[] = {12u, 'l', 0u};
	static const uint8_t gd[] = {1u, 10u};
	const kpnp_game_bytes lu = unit_of(KPNP_GB_LEGACY, l, sizeof l, true);
	const kpnp_game_bytes gu = unit_of(KPNP_GB_GAMEDATA, gd, sizeof gd, true);
	uint64_t types[64];
	uint64_t serial = 0u;
	sh_client c;
	kpnp_srv_slot *x = entered(&c);
	size_t before;
	size_t n;

	TEST_ASSERT(x != NULL);
	before = sh_s0_messages(&g_s0, types, 64u, &serial);
	TEST_CHECK(kpnp_server_game_bytes(g.s, c.cid, &lu) == KPNP_OK);
	TEST_CHECK(kpnp_server_game_bytes(g.s, c.cid, &lu) == KPNP_OK);
	TEST_CHECK(kpnp_server_game_bytes(g.s, c.cid, &lu) == KPNP_OK);
	TEST_CHECK(kpnp_server_game_bytes(g.s, c.cid, &gu) == KPNP_OK);
	TEST_CHECK(kpnp_server_game_bytes(g.s, c.cid, &lu) == KPNP_OK);
	sh_s0_collect(&g, c.cid, &g_s0);
	n = sh_s0_messages(&g_s0, types, 64u, &serial);
	TEST_CHECK(before >= 1u && n == before + 3u && n <= 64u);
	if (n == before + 3u && n <= 64u) {
		TEST_CHECK(types[before] == KPNP_MSG_LEGACY && types[before + 1u] == KPNP_MSG_GAMEDATA &&
			types[before + 2u] == KPNP_MSG_LEGACY);
	}
	TEST_CHECK(sh_destroy(&g));
}

/* What is held always fits at the flush: reliable units are taken while stream 0's room, less what is held, has
   their place, and then refused with KPNP_E_BUFFER, nothing queued; the poll's flush queues every unit held
   without a fault, and the connection stays open. */
static void held_units_always_fit(void)
{
	const kpnp_game_bytes gb = unit_of(KPNP_GB_LEGACY, g_big, FILL, true);
	sh_client c;
	kpnp_srv_slot *x;
	size_t taken = 0u;
	kpnp_result r = KPNP_OK;

	memset(g_big, 'f', sizeof g_big);
	g_big[0] = 12u;
	g_big[FILL - 1u] = 0u;
	x = entered(&c);
	TEST_ASSERT(x != NULL);
	if (x == NULL) {
		return;
	}
	while (taken < 1000u && (r = kpnp_server_game_bytes(g.s, c.cid, &gb)) == KPNP_OK) {
		taken++;
	}
	TEST_CHECK(r == KPNP_E_BUFFER && taken > 1u);
	TEST_CHECK(held_of(x).s0 != 0u && !kpnp_srv_ending(x));
	TEST_CHECK(kpnp_endpump_s0_room(&x->conn) <
		kpnp_framed_size(kpnp_msg_type_of(KPNP_MSG_LEGACY), serial_bytes(x) + FILL));
	sh_s0_collect(&g, c.cid, &g_s0);
	TEST_CHECK(held_of(x).s0 == 0u && !kpnp_srv_ending(x));
	TEST_CHECK(sh_destroy(&g));
}

TEST_LIST = {
	{"unreliable_dropped_after_its_wait", unreliable_dropped_after_its_wait},
	{"oversize_unreliable_on_stream_0", oversize_unreliable_on_stream_0},
	{"queue_of_parts_refuses_a_unit", queue_of_parts_refuses_a_unit},
	{"held_units_leave_the_room_figures", held_units_leave_the_room_figures},
	{"one_message_a_stream_0_batch", one_message_a_stream_0_batch},
	{"held_units_always_fit", held_units_always_fit},
	{NULL, NULL}
};
