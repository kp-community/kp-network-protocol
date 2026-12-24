/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.session_getters: what a client's session gives of the level it holds (conn/kpnp_session.h,
   kpnp_session_decl.h, kpnp_session_files.h) and of the server's PARAM values (sm/kpnp_params.h), on a pair joined
   in memory (kpnp_test_session_pair.h): the current level, its schema and the number of its manifest's entries, and
   the same from a server, which has none; the "snap_usec" and the "rate" a client read as the server sent them, a
   "rate" below the floor included. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "conn/kpnp_session.h"
#include "conn/kpnp_session_decl.h"
#include "conn/kpnp_session_files.h"
#include "kpnp_test_session_pair.h"
#include "sm/kpnp_params.h"
#include "sm/kpnp_schema.h"

#define T0 UINT64_C(1000000)

static kpnp_test_session_pair g_pair;
static kpnp_test_pair_level g_level;

static void connect_pair(void)
{
	kpnp_params_config c = kpnp_test_pair_config(KPNP_FROM_CLIENT);
	kpnp_params_config s = kpnp_test_pair_config(KPNP_FROM_SERVER);

	TEST_ASSERT(kpnp_test_session_pair_connect(&g_pair, &c, &s, kpnp_time_of(T0)) == KPNP_OK);
}

/* 7.1: the server sends level 1 with two classes and one file, and the pair is pumped to READY. */
static void send_level(void)
{
	TEST_ASSERT(kpnp_test_pair_level_min(&g_level, 1u, "main") == KPNP_OK);
	TEST_ASSERT(kpnp_test_pair_level_file(&g_level, "maps/test.bsp") == KPNP_OK);
	TEST_ASSERT(kpnp_session_send_level(g_pair.server.s, &g_level.set, UINT64_MAX, g_pair.now, NULL) == KPNP_OK);
	kpnp_test_session_pair_pump(&g_pair);
}

/* Before the first LEVEL a client has no level, no schema and no manifest entry; a server never has any. */
static void nothing_before_a_level(void)
{
	connect_pair();
	TEST_CHECK(kpnp_session_level_current(g_pair.client.s) == NULL);
	TEST_CHECK(kpnp_session_decl_schema(g_pair.client.s) == NULL);
	TEST_CHECK(kpnp_session_files_count(g_pair.client.s) == 0u);
	TEST_CHECK(kpnp_session_level_current(g_pair.server.s) == NULL);
	TEST_CHECK(kpnp_session_decl_schema(g_pair.server.s) == NULL);
	TEST_CHECK(kpnp_session_files_count(g_pair.server.s) == 0u);
	TEST_CHECK(kpnp_session_level_current(NULL) == NULL);
	TEST_CHECK(kpnp_session_decl_schema(NULL) == NULL);
	TEST_CHECK(kpnp_session_files_count(NULL) == 0u);
}

/* After a LEVEL, its classes and its MANIFEST: the client gives the level as sent, its schema with the classes
   declared, and the entries taken; the server still gives none. */
static void level_as_sent(void)
{
	const kpnp_level *lv;
	const kpnp_schema *sc;

	connect_pair();
	send_level();
	lv = kpnp_session_level_current(g_pair.client.s);
	TEST_ASSERT(lv != NULL);
	TEST_CHECK(lv->serial.v == 1u && lv->tick_usec == KPNP_TEST_PAIR_TICK && lv->map.n == 2u && lv->title.n == 5u);
	sc = kpnp_session_decl_schema(g_pair.client.s);
	TEST_ASSERT(sc != NULL);
	TEST_CHECK(kpnp_schema_class_count(sc) == 2u);
	TEST_CHECK(kpnp_session_files_count(g_pair.client.s) == 1u);
	TEST_CHECK(kpnp_session_level_current(g_pair.server.s) == NULL);
	TEST_CHECK(kpnp_session_decl_schema(g_pair.server.s) == NULL);
	TEST_CHECK(kpnp_session_files_count(g_pair.server.s) == 0u);
}

/* 13: only a client's session reads a demo. */
static void demo_reader_is_a_client_call(void)
{
	connect_pair();
	TEST_CHECK(kpnp_session_set_demo_reader(NULL) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_session_set_demo_reader(g_pair.server.s) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_session_set_demo_reader(g_pair.client.s) == KPNP_OK);
}

/* 4.6: a client reads the server's "rate" and "snap_usec" as sent, before it is rounded to the ticks of its level; none is
   known before the server sends a PARAM with one, and a server knows none. */
static void snap_usec_as_sent(void)
{
	kpnp_param_update u;
	kpnp_dur_us v = kpnp_dur_of(0u);
	kpnp_rate rate;
	const uint64_t sent = 3u * KPNP_TEST_PAIR_TICK;

	connect_pair();
	send_level();
	TEST_CHECK(!kpnp_params_peer_snap_sent(kpnp_session_params(g_pair.client.s), &v));
	TEST_CHECK(!kpnp_params_peer_rate_sent(kpnp_session_params(g_pair.client.s), &rate));
	memset(&u, 0, sizeof u);
	u.has_snap_interval = true;
	u.snap_interval = kpnp_dur_of(sent);
	TEST_ASSERT(kpnp_session_send_param(g_pair.server.s, &u, g_pair.now) == KPNP_OK);
	kpnp_test_session_pair_pump(&g_pair);
	TEST_ASSERT(kpnp_params_peer_snap_sent(kpnp_session_params(g_pair.client.s), &v));
	TEST_CHECK(v.v == sent);
	TEST_CHECK(!kpnp_params_peer_rate_sent(kpnp_session_params(g_pair.client.s), &rate)); /* no rate in it */
	memset(&u, 0, sizeof u);
	u.has_rate = true;
	u.rate = kpnp_rate_of(30000u);
	TEST_ASSERT(kpnp_session_send_param(g_pair.server.s, &u, g_pair.now) == KPNP_OK);
	kpnp_test_session_pair_pump(&g_pair);
	TEST_ASSERT(kpnp_params_peer_rate_sent(kpnp_session_params(g_pair.client.s), &rate));
	TEST_CHECK(rate.v == 30000u);
	TEST_CHECK(!kpnp_params_peer_rate_sent(kpnp_session_params(g_pair.server.s), &rate));
	TEST_CHECK(!kpnp_params_peer_snap_sent(kpnp_session_params(g_pair.server.s), &v));
	TEST_CHECK(!kpnp_params_peer_snap_sent(NULL, &v));
	TEST_CHECK(!kpnp_params_peer_snap_sent(kpnp_session_params(g_pair.client.s), NULL));
}

/* 4.5, 4.6, 13: a "rate" below the floor of 2500 is read as 2500, but the client keeps it as the server sent it, so
   that a PARAM a recorder writes itself holds the value sent. */
static void rate_as_sent_below_the_floor(void)
{
	kpnp_param_update u;
	kpnp_rate rate;

	connect_pair();
	send_level();
	memset(&u, 0, sizeof u);
	u.has_rate = true;
	u.rate = kpnp_rate_of(1000u);
	TEST_ASSERT(kpnp_session_send_param(g_pair.server.s, &u, g_pair.now) == KPNP_OK);
	kpnp_test_session_pair_pump(&g_pair);
	TEST_ASSERT(kpnp_params_peer_rate_sent(kpnp_session_params(g_pair.client.s), &rate));
	TEST_CHECK_(rate.v == 1000u, "rate %u, not 1000 as sent", (unsigned)rate.v);
	TEST_CHECK(kpnp_params_peer_limits(kpnp_session_params(g_pair.client.s))->rate.v == 2500u);
}

TEST_LIST = {
	{"nothing_before_a_level", nothing_before_a_level},
	{"level_as_sent", level_as_sent},
	{"demo_reader_is_a_client_call", demo_reader_is_a_client_call},
	{"snap_usec_as_sent", snap_usec_as_sent},
	{"rate_as_sent_below_the_floor", rate_as_sent_below_the_floor},
	{NULL, NULL}
};
