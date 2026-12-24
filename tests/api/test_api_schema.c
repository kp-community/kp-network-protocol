/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.api_schema: the server's tables, entries and baselines (7.5, 8.5) through the public calls on a real server
   over the C library's allocator: before any level each is KPNP_E_STATE; in a level they take what they are given,
   a baseline of a class whose row size is 0 with no row. */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "acutest.h"
#include "api_test.h"
#include "kpnp/kpnp.h"

static const kpnp_level_desc g_level = {sizeof(kpnp_level_desc), 0u, 0u, {100000u}, "main", "m1", "Level", "kp.pmove",
	{NULL, 0u}, 0u, 0u};

/* An allocator over malloc: each block aligned within a larger one, the larger one's address kept before it. */
static void *mem_allocate(void *ctx, size_t bytes, size_t align)
{
	uint8_t *raw = malloc(bytes + align + sizeof(void *));
	uintptr_t at;

	(void)ctx;
	if (raw == NULL) {
		return NULL;
	}
	at = ((uintptr_t)(raw + sizeof(void *)) + (align - 1u)) & ~(uintptr_t)(align - 1u);
	memcpy((uint8_t *)at - sizeof(void *), &raw, sizeof raw);
	return (void *)at;
}

static void mem_release(void *ctx, void *p, size_t bytes)
{
	void *raw;

	(void)ctx;
	(void)bytes;
	memcpy(&raw, (uint8_t *)p - sizeof(void *), sizeof raw);
	free(raw);
}

/* Random bytes that only need to be unpredictable to nobody here: a counter. */
static kpnp_result fill(void *ctx, kpnp_mspan out)
{
	uint8_t *n = ctx;
	size_t i;

	for (i = 0u; i < out.n; i++) {
		out.p[i] = (*n)++;
	}
	return KPNP_OK;
}

static kpnp_server *real_server(void)
{
	static kpnp_allocator alloc;
	static kpnp_random random;
	static kpnp_limits lim;
	static uint8_t counter;
	kpnp_server_config c;
	kpnp_server *s = NULL;

	memset(&alloc, 0, sizeof alloc);
	alloc.size = SZ(alloc);
	alloc.allocate = mem_allocate;
	alloc.release = mem_release;
	memset(&random, 0, sizeof random);
	random.size = SZ(random);
	random.ctx = &counter;
	random.fill = fill;
	memset(&lim, 0, sizeof lim);
	lim.size = SZ(lim);
	lim.mtu = 1200u;
	lim.rate = kpnp_rate_of(25000u);
	lim.window = 65536u;
	lim.max_message = 65536u;
	lim.max_table_bytes = 65536u;
	lim.max_manifest = 4096u;
	lim.ack_delay = kpnp_dur_of_ms(25u);
	memset(&c, 0, sizeof c);
	c.size = SZ(c);
	c.limits = &lim;
	c.alloc = &alloc;
	c.random = &random;
	c.max_connections = 1u;
	c.level_arena_budget = 0u; /* the default: the floor counts the table values (kpnp/kpnp.h) */
	TEST_ASSERT(kpnp_server_create(&c, &s) == KPNP_OK);
	return s;
}

static void declare_calls(void)
{
	kpnp_server *s = real_server();
	kpnp_table_desc t[2];
	kpnp_class_desc c;
	uint8_t row[16];
	uint8_t value[2] = {1u, 2u};
	size_t i;

	memset(t, 0, sizeof t);
	memset(row, 0, sizeof row);
	for (i = 0u; i < 2u; i++) {
		t[i].size = SZ(t[i]);
		t[i].id = kpnp_table_id_of((uint32_t)(i + 1u));
		t[i].entries = 4u;
		t[i].length = 8u;
		t[i].name = i == 0u ? "kp.models" : "kp.sounds";
	}
	memset(&c, 0, sizeof c);
	c.size = SZ(c);
	c.id = kpnp_class_id_of(1u);
	c.kind = KPNP_KIND_ENTITY;
	c.name = "kp.entity";
	EXPECT(kpnp_server_tables(s, t, 2u), KPNP_E_STATE);
	EXPECT(kpnp_server_table_set(s, t[0].id, kpnp_table_ix_of(0u), kpnp_span_of(value, 2u)), KPNP_E_STATE);
	EXPECT(kpnp_server_baseline(s, kpnp_entity_of(1u), c.id, row), KPNP_E_STATE);
	EXPECT(kpnp_server_level_begin(s, &g_level), KPNP_OK);
	EXPECT(kpnp_server_tables(s, t, 2u), KPNP_OK);
	EXPECT(kpnp_server_table_set(s, t[0].id, kpnp_table_ix_of(0u), kpnp_span_of(value, 2u)), KPNP_OK);
	EXPECT(kpnp_server_classes(s, &c, 1u), KPNP_OK);
	EXPECT(kpnp_server_baseline(s, kpnp_entity_of(1u), c.id, row), KPNP_OK);
	EXPECT(kpnp_server_baseline(s, kpnp_entity_of(2u), c.id, NULL), KPNP_OK); /* row size 0 */
	kpnp_server_destroy(s);
}

TEST_LIST = {
	{"declare_calls", declare_calls},
	{NULL, NULL}
};
