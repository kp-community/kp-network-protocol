/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.session_pair: a client session and a server session joined in memory with no delivery (4.8,
   kpnp_test_session_pair.h), through a whole sign-on, the control messages and a level change. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_names.h"
#include "kpnp/diag.h"
#include "kpnp/registry.h"
#include "kpnp_test_body.h"
#include "kpnp_test_session_pair.h"

#define T0 UINT64_C(1000000)

static kpnp_test_session_pair g_pair;
static kpnp_test_pair_level g_level;

static kpnp_time_us at(uint64_t us)
{
	return kpnp_time_of(T0 + us);
}

/* The time of the next calls: the pump's too. */
static kpnp_time_us step(uint64_t us)
{
	g_pair.now = at(us);
	return g_pair.now;
}

static kpnp_msg_type ty(uint64_t v)
{
	return kpnp_msg_type_of(v);
}

static bool sent_is(const kpnp_test_pair_side *x, const uint64_t *types, size_t n)
{
	size_t i;

	if (x->sent_n != n) {
		return false;
	}
	for (i = 0u; i < n; i++) {
		if (x->sent[i].v != types[i]) {
			return false;
		}
	}
	return true;
}

static void connect_pair_with(const kpnp_params_config *c, const kpnp_params_config *s)
{
	TEST_ASSERT(kpnp_test_session_pair_connect(&g_pair, c, s, at(0u)) == KPNP_OK);
}

static void connect_pair(void)
{
	kpnp_params_config c = kpnp_test_pair_config(KPNP_FROM_CLIENT);
	kpnp_params_config s = kpnp_test_pair_config(KPNP_FROM_SERVER);

	connect_pair_with(&c, &s);
}

/* A level-prefixed body: the serial and one more byte. */
static kpnp_span prefixed(body *o, uint64_t serial)
{
	memset(o, 0, sizeof *o);
	put_varint(o, serial);
	put_byte(o, 0u);
	return kpnp_span_of(o->b, o->n);
}

/* The client reads stale messages of the server's kinds, the server of the client's. */
static void stale_level_one(void)
{
	static const uint64_t from_server[] = {KPNP_MSG_SNAP, KPNP_MSG_EVENT, KPNP_MSG_LEGACY, KPNP_MSG_GAMEDATA};
	static const uint64_t from_client[] = {KPNP_MSG_INPUT, KPNP_MSG_CEVENT};
	body o;
	size_t i;

	kpnp_test_session_pair_clear(&g_pair);
	for (i = 0u; i < 4u; i++) {
		TEST_CHECK(kpnp_test_session_pair_recv(&g_pair, &g_pair.client, KPNP_PLACE_D, ty(from_server[i]),
			prefixed(&o, 1u)) == KPNP_OK);
	}
	for (i = 0u; i < 2u; i++) {
		TEST_CHECK(kpnp_test_session_pair_recv(&g_pair, &g_pair.server, KPNP_PLACE_D, ty(from_client[i]),
			prefixed(&o, 1u)) == KPNP_OK);
	}
	TEST_CHECK(kpnp_test_pair_diags(&g_pair.client, KPNP_DIAG_STALE_LEVEL) == 4u);
	TEST_CHECK(kpnp_test_pair_diags(&g_pair.server, KPNP_DIAG_STALE_LEVEL) == 2u);
	TEST_CHECK(g_pair.client.ev_n == 0u && g_pair.server.ev_n == 0u);
	/* of the current level: not discarded */
	TEST_CHECK(kpnp_test_session_pair_recv(&g_pair, &g_pair.server, KPNP_PLACE_D, ty(KPNP_MSG_INPUT),
		prefixed(&o, 2u)) == KPNP_OK);
	TEST_CHECK(kpnp_test_pair_diags(&g_pair.server, KPNP_DIAG_STALE_LEVEL) == 2u);
}

/* Level 1 with the map listed: LEVEL, MANIFEST first, the classes, READY; then ENTER. */
static void sign_on_level_one(void)
{
	static const uint64_t server_sent[] = {KPNP_MSG_LEVEL, KPNP_MSG_MANIFEST, KPNP_MSG_CLASSDEF,
		KPNP_MSG_CLASSDEF, KPNP_MSG_READY};
	const kpnp_signon *server = kpnp_session_signon(g_pair.server.s);
	const kpnp_session_event *ev;
	const kpnp_level *lv;

	TEST_ASSERT(kpnp_test_pair_level_min(&g_level, 1u, "main") == KPNP_OK);
	TEST_ASSERT(kpnp_test_pair_level_file(&g_level, "maps/m1.bsp") == KPNP_OK);
	TEST_CHECK(kpnp_session_send_level(g_pair.server.s, &g_level.set, UINT64_MAX, step(10u), NULL) == KPNP_OK);
	kpnp_test_session_pair_pump(&g_pair);
	TEST_CHECK(sent_is(&g_pair.server, server_sent, 5u));
	TEST_CHECK(kpnp_test_pair_events(&g_pair.client, KPNP_SESEV_LEVEL) == 1u);
	TEST_CHECK(kpnp_test_pair_events(&g_pair.client, KPNP_SESEV_CLASS) == 2u);
	ev = kpnp_test_pair_last_event(&g_pair.client, KPNP_SESEV_READY);
	TEST_ASSERT(ev != NULL);
	TEST_CHECK(ev->serial.v == 1u);
	ev = kpnp_test_pair_last_event(&g_pair.client, KPNP_SESEV_LEVEL);
	TEST_ASSERT(ev != NULL);
	lv = ev->level;
	TEST_CHECK(lv != NULL && lv->map.n == 2u && memcmp(lv->map.p, "m1", 2u) == 0);
	/* REQ-SIGNON-002: nothing level-prefixed may go directly before ENTER */
	TEST_CHECK(!kpnp_signon_may_send_level_dgram(server));
	TEST_CHECK(kpnp_session_send_enter(g_pair.client.s, kpnp_level_serial_of(1u), step(20u)) == KPNP_OK);
	kpnp_test_session_pair_pump(&g_pair);
	ev = kpnp_test_pair_last_event(&g_pair.server, KPNP_SESEV_ENTER);
	TEST_ASSERT(ev != NULL);
	TEST_CHECK(ev->serial.v == 1u && kpnp_signon_may_send_level_dgram(server));
}

static void control_both_ways(void)
{
	kpnp_param_update u;
	const kpnp_session_event *ev;

	memset(&u, 0, sizeof u);
	u.has_rate = true;
	u.rate = kpnp_rate_of(30000u);
	TEST_CHECK(kpnp_session_send_param(g_pair.client.s, &u, step(30u)) == KPNP_OK);
	kpnp_test_session_pair_pump(&g_pair);
	TEST_CHECK(kpnp_session_send_param(g_pair.server.s, &u, step(31u)) == KPNP_OK);
	kpnp_test_session_pair_pump(&g_pair);
	TEST_CHECK(kpnp_test_pair_events(&g_pair.client, KPNP_SESEV_PARAM) == 1u);
	TEST_CHECK(kpnp_test_pair_events(&g_pair.server, KPNP_SESEV_PARAM) == 1u);
	TEST_CHECK(kpnp_session_send_command(g_pair.client.s, kpnp_cmd_num_of(0u), kpnp_span_of("say hi", 6u),
		step(32u)) == KPNP_OK);
	kpnp_test_session_pair_pump(&g_pair);
	TEST_CHECK(kpnp_session_send_userinfo(g_pair.client.s, kpnp_span_of("\\name\\a", 7u), step(33u)) == KPNP_OK);
	kpnp_test_session_pair_pump(&g_pair);
	ev = kpnp_test_pair_last_event(&g_pair.server, KPNP_SESEV_COMMAND);
	TEST_ASSERT(ev != NULL);
	TEST_CHECK(ev->text.n == 6u && memcmp(ev->text.p, "say hi", 6u) == 0);
	ev = kpnp_test_pair_last_event(&g_pair.server, KPNP_SESEV_USERINFO);
	TEST_ASSERT(ev != NULL);
	TEST_CHECK(ev->text.n == 7u && memcmp(ev->text.p, "\\name\\a", 7u) == 0);
}

/* 4.8, 11.1, 11.2: a whole sign-on, the control messages, and a level change after which the datagrams of the
   level before are discarded by their serial. */
static void pair_full_signon(void)
{
	kpnp_conn_stats st;

	connect_pair();
	sign_on_level_one();
	control_both_ways();
	TEST_CHECK(g_pair.client.rx_result == KPNP_OK && g_pair.server.rx_result == KPNP_OK);
	/* level 2: no manifest, the same game directory */
	TEST_ASSERT(kpnp_test_pair_level_min(&g_level, 2u, "main") == KPNP_OK);
	TEST_CHECK(kpnp_session_send_level(g_pair.server.s, &g_level.set, UINT64_MAX, step(40u), NULL) == KPNP_OK);
	kpnp_test_session_pair_pump(&g_pair);
	TEST_CHECK(kpnp_test_pair_events(&g_pair.client, KPNP_SESEV_LEVEL) == 2u);
	stale_level_one();
	memset(&st, 0, sizeof st);
	kpnp_session_fill_stats(g_pair.client.s, &st);
	TEST_CHECK(st.levels == 2u && st.level.v == 2u);
	memset(&st, 0, sizeof st);
	kpnp_session_fill_stats(g_pair.server.s, &st);
	TEST_CHECK(st.levels == 2u && st.level.v == 2u);
	TEST_CHECK(!g_pair.client.overflow && !g_pair.server.overflow);
}

static bool core_types_only(const kpnp_test_pair_side *x)
{
	size_t i;

	for (i = 0u; i < x->sent_n; i++) {
		if (kpnp_reg_msg_find(x->sent[i]) == NULL) {
			return false;
		}
	}
	return true;
}

/* 6.3, REQ-UNKNOWN-003: the sessions send core types only, so no type with the lowest bit set that is not
   defined. */
static void pair_actions_core_types_only(void)
{
	kpnp_params_config c = kpnp_test_pair_config(KPNP_FROM_CLIENT);
	kpnp_params_config s = kpnp_test_pair_config(KPNP_FROM_SERVER);

	TEST_ASSERT(kpnp_test_session_pair_create(&g_pair, &c, &s, at(0u)) == KPNP_OK);
	TEST_CHECK(kpnp_session_start(g_pair.client.s, step(0u)) == KPNP_OK);
	TEST_CHECK(kpnp_session_start(g_pair.server.s, step(0u)) == KPNP_OK);
	kpnp_test_session_pair_pump(&g_pair);
	TEST_CHECK(g_pair.client.sent_n == 1u && g_pair.server.sent_n == 1u);
	TEST_CHECK(core_types_only(&g_pair.client) && core_types_only(&g_pair.server));
	kpnp_test_session_pair_clear(&g_pair);
	sign_on_level_one();
	control_both_ways();
	TEST_CHECK(g_pair.client.sent_n == 4u && g_pair.server.sent_n == 6u);
	TEST_CHECK(core_types_only(&g_pair.client) && core_types_only(&g_pair.server));
}

/* 4.5, REQ-HELLO-016: a server sends nothing before the client's HELLO, and its HELLO is its first message; a
   client's first message is its HELLO, and it sends nothing on stream 0 before. */
static void server_hello_waits_for_client(void)
{
	kpnp_params_config c = kpnp_test_pair_config(KPNP_FROM_CLIENT);
	kpnp_params_config s = kpnp_test_pair_config(KPNP_FROM_SERVER);
	kpnp_param_update u;

	memset(&u, 0, sizeof u);
	u.has_rate = true;
	u.rate = kpnp_rate_of(30000u);
	TEST_ASSERT(kpnp_test_session_pair_create(&g_pair, &c, &s, at(0u)) == KPNP_OK);
	TEST_CHECK(kpnp_session_send_param(g_pair.client.s, &u, step(0u)) == KPNP_E_STATE);
	TEST_CHECK(kpnp_session_start(g_pair.server.s, step(0u)) == KPNP_OK);
	kpnp_test_session_pair_drain(&g_pair.server);
	TEST_CHECK(g_pair.server.sent_n == 0u);
	TEST_CHECK(kpnp_session_send_param(g_pair.server.s, &u, step(1u)) == KPNP_E_STATE);
	TEST_CHECK(kpnp_session_start(g_pair.client.s, step(2u)) == KPNP_OK);
	kpnp_test_session_pair_drain(&g_pair.client);
	TEST_CHECK(g_pair.client.sent_n == 1u && g_pair.client.sent[0].v == KPNP_MSG_HELLO);
	(void)step(3u);
	kpnp_test_session_pair_pump(&g_pair);
	TEST_CHECK(g_pair.server.sent_n == 1u && g_pair.server.sent[0].v == KPNP_MSG_HELLO);
	TEST_CHECK(kpnp_session_send_param(g_pair.server.s, &u, step(4u)) == KPNP_OK);
}

static kpnp_param_ext g_ext[2];
static body g_urls;
static const char g_soft[] = "0123456789012345678901234567890123456789012345678901234567890123";

static kpnp_param_ext hashfetch(kpnp_span bytes)
{
	kpnp_param_ext e;

	memset(&e, 0, sizeof e);
	TEST_ASSERT(kpnp_ext_name_parse(kpnp_span_of("KP_DRAFT_HASHFETCH_1", 20u), &e.name) == KPNP_OK);
	e.bytes = bytes;
	return e;
}

/* kpnp_session_need: each side's connection arena holds that many bytes and no more (the pair makes it so), with
   64-byte software texts and an extension whose bytes the client copies from the server's HELLO; a whole sign-on
   never runs out of it. */
static void pair_conn_arena_need(void)
{
	kpnp_params_config c = kpnp_test_pair_config(KPNP_FROM_CLIENT);
	kpnp_params_config s = kpnp_test_pair_config(KPNP_FROM_SERVER);

	memset(&g_urls, 0, sizeof g_urls);
	put_varint(&g_urls, 1u);
	put_text(&g_urls, "https://cdn.example/kp/");
	g_ext[0] = hashfetch(kpnp_span_of(NULL, 0u));
	g_ext[1] = hashfetch(kpnp_span_of(g_urls.b, g_urls.n));
	c.software = kpnp_span_of(g_soft, 64u);
	s.software = kpnp_span_of(g_soft, 64u);
	c.ext = &g_ext[0];
	c.ext_count = 1u;
	s.ext = &g_ext[1];
	s.ext_count = 1u;
	TEST_CHECK(kpnp_session_need(NULL) == SIZE_MAX);
	TEST_CHECK(kpnp_session_need(&s) > kpnp_session_need(&c));
	connect_pair_with(&c, &s);
	sign_on_level_one();
	control_both_ways();
	TEST_CHECK(g_pair.client.rx_result == KPNP_OK && g_pair.server.rx_result == KPNP_OK);
	TEST_CHECK(kpnp_arena_used(&g_pair.client.conn) <= kpnp_session_need(&c));
	TEST_CHECK(kpnp_arena_used(&g_pair.server.conn) <= kpnp_session_need(&s));
	TEST_CHECK(kpnp_params_http_url_count(kpnp_session_params(g_pair.client.s)) == 1u);
}

/* 4.5: on the client's HELLO the server queues the peer's limits for delivery before its own HELLO. */
static void server_peer_hello_first(void)
{
	kpnp_params_config c = kpnp_test_pair_config(KPNP_FROM_CLIENT);
	kpnp_params_config s = kpnp_test_pair_config(KPNP_FROM_SERVER);
	const kpnp_test_pair_msg *m;
	kpnp_session_action a;

	TEST_ASSERT(kpnp_test_session_pair_create(&g_pair, &c, &s, at(0u)) == KPNP_OK);
	TEST_ASSERT(kpnp_session_start(g_pair.client.s, at(0u)) == KPNP_OK);
	TEST_ASSERT(kpnp_session_start(g_pair.server.s, at(0u)) == KPNP_OK);
	kpnp_test_session_pair_drain(&g_pair.client);
	TEST_ASSERT(g_pair.client.out_n == 1u);
	m = &g_pair.client.out[0];
	TEST_CHECK(kpnp_session_recv(g_pair.server.s, m->place, m->type,
		kpnp_span_of(&g_pair.client.out_bytes[m->off], m->len), at(1u)) == KPNP_OK);
	TEST_CHECK(kpnp_session_next_action(g_pair.server.s, &a) == KPNP_OK && a.kind == KPNP_SACT_PEER_HELLO);
	TEST_CHECK(kpnp_session_next_action(g_pair.server.s, &a) == KPNP_OK && a.kind == KPNP_SACT_SEND_S0 &&
		a.msg_type.v == KPNP_MSG_HELLO);
	TEST_CHECK(kpnp_session_next_action(g_pair.server.s, &a) == KPNP_E_STATE);
}

TEST_LIST = {
	{"pair_full_signon", pair_full_signon},
	{"pair_actions_core_types_only", pair_actions_core_types_only},
	{"server_hello_waits_for_client", server_hello_waits_for_client},
	{"pair_conn_arena_need", pair_conn_arena_need},
	{"server_peer_hello_first", server_peer_hello_first},
	{NULL, NULL}
};
