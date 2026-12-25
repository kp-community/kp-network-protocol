/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.api_tick: kpnp_server_tick's checks of its arguments (8.1), which come before it looks at the server, so the
   server is the byte of api_test.h; and its count against a level's entity_capacity, on a real server made here
   over malloc. The tick itself is tested in unit.server_tick. */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "acutest.h"
#include "api_test.h"
#include "kpnp/kpnp.h"

static void arguments_checked_first(void)
{
	uint8_t row[16];
	kpnp_class_id cls[1] = {{1u}};
	kpnp_rows rows;

	memset(row, 0, sizeof row);
	memset(&rows, 0, sizeof rows);
	rows.size = SZ(rows);
	rows.count = 1u;
	rows.base = row;
	rows.stride = sizeof row;
	rows.class_of = cls;
	EXPECT(kpnp_server_tick(NULL, kpnp_tick_of(1u), &rows), KPNP_E_INVALID);
	EXPECT(kpnp_server_tick(api_server(), kpnp_tick_of(1u), NULL), KPNP_E_INVALID);
	rows.size = 0u;
	EXPECT(kpnp_server_tick(api_server(), kpnp_tick_of(1u), &rows), KPNP_E_STRUCT_SIZE);
	rows.size = SZ(rows);
	rows.pad = 1u;
	EXPECT(kpnp_server_tick(api_server(), kpnp_tick_of(1u), &rows), KPNP_E_INVALID);
	rows.pad = 0u;
	rows.base = NULL;
	EXPECT(kpnp_server_tick(api_server(), kpnp_tick_of(1u), &rows), KPNP_E_INVALID);
	rows.base = row;
	rows.class_of = NULL;
	EXPECT(kpnp_server_tick(api_server(), kpnp_tick_of(1u), &rows), KPNP_E_INVALID);
}

static void *heap_allocate(void *ctx, size_t bytes, size_t align)
{
	(void)ctx;
	return align <= 16u && bytes <= KPNP_ALLOC_MAX ? malloc(bytes) : NULL; /* malloc's blocks are aligned to 16 */
}

static void heap_release(void *ctx, void *p, size_t bytes)
{
	(void)ctx;
	(void)bytes;
	free(p);
}

static kpnp_result fill_bytes(void *ctx, kpnp_mspan out)
{
	(void)ctx;
	if (out.n != 0u) {
		memset(out.p, 0x5A, out.n);
	}
	return KPNP_OK;
}

/* A real server of one connection over malloc, with a level that states entity_capacity (cap) begun; NULL on a
   failure. */
static kpnp_server *level_server(size_t cap, kpnp_allocator *alloc, kpnp_random *rnd, kpnp_limits *lim)
{
	kpnp_server_config c;
	kpnp_level_desc d;
	kpnp_server *s = NULL;

	memset(alloc, 0, sizeof *alloc);
	alloc->size = SZ(*alloc);
	alloc->allocate = heap_allocate;
	alloc->release = heap_release;
	memset(rnd, 0, sizeof *rnd);
	rnd->size = SZ(*rnd);
	rnd->fill = fill_bytes;
	memset(lim, 0, sizeof *lim);
	lim->size = SZ(*lim);
	lim->mtu = 1200u;
	lim->rate = kpnp_rate_of(25000u);
	lim->window = 65536u;
	lim->max_message = 65536u;
	lim->max_table_bytes = 65536u;
	lim->max_manifest = 4096u;
	lim->ack_delay = kpnp_dur_of_ms(25u);
	memset(&c, 0, sizeof c);
	c.size = SZ(c);
	c.limits = lim;
	c.alloc = alloc;
	c.random = rnd;
	c.max_connections = 1u;
	memset(&d, 0, sizeof d);
	d.size = SZ(d);
	d.flags = KPNP_LEVEL_OPEN;
	d.tick_len = kpnp_dur_of(100000u);
	d.game = "main";
	d.map = "test";
	d.title = "Test";
	d.movement = "kp.pmove";
	d.entity_capacity = cap;
	if (kpnp_server_create(&c, &s) != KPNP_OK || kpnp_server_level_begin(s, &d) != KPNP_OK) {
		kpnp_server_destroy(s);
		return NULL;
	}
	return s;
}

/* A level that states entity_capacity takes a tick of a count up to it and refuses a greater one, whatever the
   array holds; a count of 0 is a tick with no entities. */
static void count_against_capacity(void)
{
	kpnp_allocator alloc;
	kpnp_random rnd;
	kpnp_limits lim;
	kpnp_server *s = level_server(8u, &alloc, &rnd, &lim);
	uint8_t row[9][16];
	kpnp_class_id cls[9];
	kpnp_rows rows;

	TEST_ASSERT(s != NULL);
	memset(row, 0, sizeof row);
	memset(cls, 0, sizeof cls);
	memset(&rows, 0, sizeof rows);
	rows.size = SZ(rows);
	rows.base = row;
	rows.stride = sizeof row[0]; /* every row of class 0, so none is read */
	rows.class_of = cls;
	rows.count = 9u;
	EXPECT(kpnp_server_tick(s, kpnp_tick_of(1u), &rows), KPNP_E_INVALID);
	rows.count = 8u;
	EXPECT(kpnp_server_tick(s, kpnp_tick_of(1u), &rows), KPNP_OK);
	rows.count = 3u;
	EXPECT(kpnp_server_tick(s, kpnp_tick_of(2u), &rows), KPNP_OK);
	rows.count = 0u;
	EXPECT(kpnp_server_tick(s, kpnp_tick_of(3u), &rows), KPNP_OK);
	rows.count = 9u;
	EXPECT(kpnp_server_tick(s, kpnp_tick_of(4u), &rows), KPNP_E_INVALID);
	kpnp_server_destroy(s);
}

TEST_LIST = {
	{"arguments_checked_first", arguments_checked_first},
	{"count_against_capacity", count_against_capacity},
	{NULL, NULL}
};
