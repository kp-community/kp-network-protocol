/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.server_wake: kpnp_server_wake on a real server and a real client joined in memory (kpnp_test_repl.h), on the
   classic world, entered. An event or a unit the server joins with later ones makes no delivery call, yet a poll
   would send it: while one is held the wake is the latest time the server was given, and a poll at that time gives
   the datagram that carries it. A dead session's held bytes never go out, so they are no reason to wake
   (white-box: no call of the interface leaves a server's session dead with bytes held). */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "conn/kpnp_session.h"
#include "conn/kpnp_session_impl.h"
#include "endpoint/kpnp_client_impl.h"
#include "endpoint/kpnp_server_impl.h"
#include "game_shapes.h"
#include "kpnp_test_repl.h"

#define SEED 11u
#define ROUNDS 10u

static krepl g_r;

/* The server polled at the harness time until it has nothing, and its events taken: the time it was given last
   is g_r.s.now, and its wake is later. */
static void settle(void)
{
	(void)sh_poll_all(&g_r.s, g_r.cid);
	(void)sh_drain(&g_r.s, 0u);
	TEST_CHECK(kpnp_time_lt(g_r.s.now, kpnp_server_wake(g_r.s.s)));
}

/* The pair entered and quiet (settle). */
static void open_quiet(void)
{
	TEST_ASSERT(krepl_open(&g_r, SEED) == KPNP_OK);
	krepl_pump(&g_r, ROUNDS);
	settle();
}

/* An unreliable event of the profile's sound class for the client at the world's tick: alone in its body, a
   message of its own outside stream 0. */
static kpnp_result send_sound(void)
{
	gs_sound row;
	kpnp_event_out e;

	memset(&row, 0, sizeof row);
	row.entity = kc_player_entity(0u);
	memset(&e, 0, sizeof e);
	e.size = (uint32_t)sizeof e;
	e.cls = kpnp_class_id_of(KC_SOUND + 1u);
	e.tick = kpnp_tick_of(g_r.world->tick);
	e.row = &row;
	return kpnp_server_send_event(g_r.s.s, g_r.cid, &e);
}

/* An unreliable LEGACY unit. */
static kpnp_result send_unit(void)
{
	static const uint8_t unit[] = {12u, 'a', 0u};
	kpnp_game_bytes g;

	memset(&g, 0, sizeof g);
	g.size = (uint32_t)sizeof g;
	g.kind = KPNP_GB_LEGACY;
	g.unit = kpnp_span_of(unit, sizeof unit);
	return kpnp_server_game_bytes(g_r.s.s, g_r.cid, &g);
}

/* The wake is the latest time while what was given is held, and the poll at that time sends it as a message of
   type; afterwards the wake is later again. */
static void held_until_the_poll(uint64_t type)
{
	sh_out o;

	TEST_CHECK(kpnp_server_wake(g_r.s.s).v == g_r.s.now.v);
	TEST_ASSERT(sh_poll(&g_r.s, g_r.cid, &o) == KPNP_OK);
	TEST_CHECK(sh_count(&o, g_r.cid, type) == 1u);
	settle();
}

/* 5.5, 9.1: an event joined and held, with no poll since, makes the wake the latest time given. */
static void held_event_wakes(void)
{
	open_quiet();
	TEST_ASSERT(send_sound() == KPNP_OK);
	held_until_the_poll(KPNP_MSG_EVENT);
	TEST_CHECK(krepl_close(&g_r));
}

/* 5.5, 9.2: so does a unit. */
static void held_unit_wakes(void)
{
	open_quiet();
	TEST_ASSERT(send_unit() == KPNP_OK);
	held_until_the_poll(KPNP_MSG_LEGACY);
	TEST_CHECK(krepl_close(&g_r));
}

/* 5.5: a dead session's held bytes do not make its connection due; only a server's session that is alive and
   holds bytes is due to flush. */
static void dead_session_not_due(void)
{
	kpnp_srv_slot *x;

	open_quiet();
	x = kpnp_srv_lookup(g_r.s.s, g_r.cid);
	TEST_ASSERT(x != NULL);
	TEST_CHECK(!kpnp_session_flush_due(x->conn.sess));
	TEST_ASSERT(send_sound() == KPNP_OK);
	TEST_CHECK(kpnp_session_flush_due(x->conn.sess));
	x->conn.sess->dead = true;
	TEST_CHECK(!kpnp_session_flush_due(x->conn.sess));
	TEST_CHECK(kpnp_time_lt(g_r.s.now, kpnp_server_wake(g_r.s.s)));
	x->conn.sess->dead = false;
	TEST_CHECK(kpnp_server_wake(g_r.s.s).v == g_r.s.now.v);
	TEST_CHECK(!kpnp_session_flush_due(NULL));
	TEST_CHECK(!kpnp_session_flush_due(g_r.c.c->conn.sess));
	settle();
	TEST_CHECK(krepl_close(&g_r));
}

TEST_LIST = {
	{"held_event_wakes", held_event_wakes},
	{"held_unit_wakes", held_unit_wakes},
	{"dead_session_not_due", dead_session_not_due},
	{NULL, NULL},
};
