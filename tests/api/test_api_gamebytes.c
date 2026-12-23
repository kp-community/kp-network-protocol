/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.api_gamebytes: kpnp_server_game_bytes through the public interface alone (9.2, 9.3): the arguments it
   refuses before it looks at the server, and on a real server an id that names no connection. What the call does
   with a connection is unit.server_bytes's. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "api_test.h"
#include "kpnp/kpnp.h"
#include "kpnp/ports.h"

#define POOL_BYTES ((size_t)1u << 23)

static const kpnp_conn_id C1 = {1u};

/* A pool the real server takes its memory from, never given back before the program ends. */
static uint8_t g_pool[POOL_BYTES];
static size_t g_used;
static uint8_t g_draw;

static void *pool_take(void *ctx, size_t bytes, size_t align)
{
	uintptr_t base = (uintptr_t)g_pool;
	uintptr_t at = (base + g_used + (uintptr_t)align - 1u) & ~((uintptr_t)align - 1u);

	(void)ctx;
	if (bytes > POOL_BYTES || at - base > POOL_BYTES - bytes) {
		return NULL;
	}
	g_used = (size_t)(at - base) + bytes;
	return g_pool + (at - base);
}

static void pool_give(void *ctx, void *p, size_t bytes)
{
	(void)ctx;
	(void)p;
	(void)bytes;
}

static kpnp_result draw(void *ctx, kpnp_mspan out)
{
	size_t i;

	(void)ctx;
	for (i = 0u; i < out.n; i++) {
		out.p[i] = ++g_draw;
	}
	return KPNP_OK;
}

static kpnp_game_bytes legacy_unit(const uint8_t *b, size_t n)
{
	kpnp_game_bytes g;

	memset(&g, 0, sizeof g);
	g.size = SZ(g);
	g.kind = KPNP_GB_LEGACY;
	g.unit = kpnp_span_of(b, n);
	return g;
}

/* kpnp/kpnp.h, Failure: an argument the call refuses is KPNP_E_INVALID or KPNP_E_STRUCT_SIZE before the server is
   read, so a server that is no object serves. */
static void arguments_refused_first(void)
{
	static const uint8_t unit[2] = {12u, 0u};
	kpnp_game_bytes g = legacy_unit(unit, sizeof unit);

	EXPECT(kpnp_server_game_bytes(NULL, C1, &g), KPNP_E_INVALID);
	EXPECT(kpnp_server_game_bytes(api_server(), C1, NULL), KPNP_E_INVALID);
	EXPECT(kpnp_server_game_bytes(api_server(), kpnp_conn_id_of(0u), &g), KPNP_E_INVALID);
	g.kind = KPNP_GB_GAMEDATA + 1u;
	EXPECT(kpnp_server_game_bytes(api_server(), C1, &g), KPNP_E_INVALID);
	g = legacy_unit(unit, sizeof unit);
	g.reliable = 2u;
	EXPECT(kpnp_server_game_bytes(api_server(), C1, &g), KPNP_E_INVALID);
	g = legacy_unit(NULL, 2u);
	EXPECT(kpnp_server_game_bytes(api_server(), C1, &g), KPNP_E_INVALID);
	g = legacy_unit(unit, sizeof unit);
	g.pad = 1u;
	EXPECT(kpnp_server_game_bytes(api_server(), C1, &g), KPNP_E_INVALID);
	g = legacy_unit(unit, sizeof unit);
	g.size = 0u;
	EXPECT(kpnp_server_game_bytes(api_server(), C1, &g), KPNP_E_STRUCT_SIZE);
}

/* kpnp/kpnp.h, Connections: an id that names no connection is KPNP_E_CLOSED, whatever the unit. */
static void no_connection_closed(void)
{
	static const uint8_t unit[2] = {12u, 0u};
	static const uint8_t refused[2] = {8u, 0u};
	kpnp_allocator a;
	kpnp_random r;
	kpnp_limits l;
	kpnp_server_config c;
	kpnp_server *s = NULL;
	kpnp_game_bytes g = legacy_unit(unit, sizeof unit);

	memset(&a, 0, sizeof a);
	a.size = SZ(a);
	a.allocate = pool_take;
	a.release = pool_give;
	memset(&r, 0, sizeof r);
	r.size = SZ(r);
	r.fill = draw;
	memset(&l, 0, sizeof l);
	l.size = SZ(l);
	l.mtu = 1200u;
	l.rate = kpnp_rate_of(25000u);
	l.window = 65536u;
	l.max_message = 65536u;
	l.max_table_bytes = 65536u;
	l.max_manifest = 4096u;
	l.ack_delay = kpnp_dur_of_ms(25u);
	memset(&c, 0, sizeof c);
	c.size = SZ(c);
	c.limits = &l;
	c.alloc = &a;
	c.random = &r;
	c.max_connections = 1u;
	c.level_arena_budget = 0u; /* the default: the floor counts the table values (kpnp/kpnp.h) */
	TEST_ASSERT(kpnp_server_create(&c, &s) == KPNP_OK);
	TEST_CHECK(s != NULL);
	if (s == NULL) {
		return;
	}
	EXPECT(kpnp_server_game_bytes(s, C1, &g), KPNP_E_CLOSED);
	g = legacy_unit(refused, sizeof refused);
	EXPECT(kpnp_server_game_bytes(s, C1, &g), KPNP_E_CLOSED);
	kpnp_server_destroy(s);
}

TEST_LIST = {
	{"arguments_refused_first", arguments_refused_first},
	{"no_connection_closed", no_connection_closed},
	{NULL, NULL}
};
