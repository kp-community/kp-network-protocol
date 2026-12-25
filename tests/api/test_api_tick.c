/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.api_tick: kpnp_server_tick's checks of its arguments (8.1), which come before it looks at the server, so the
   server is the byte of api_test.h; and its count against a level's entity_capacity, on the real server of
   api_test.h. The tick itself is tested in unit.server_tick. */

#include <stdint.h>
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

/* The real server of api_test.h with a level that states entity_capacity (cap) begun; NULL on a failure. */
static kpnp_server *level_server(size_t cap)
{
	kpnp_server *s = api_real_server();
	kpnp_level_desc d;

	memset(&d, 0, sizeof d);
	d.size = SZ(d);
	d.flags = KPNP_LEVEL_OPEN;
	d.tick_len = kpnp_dur_of(100000u);
	d.game = "main";
	d.map = "test";
	d.title = "Test";
	d.movement = "kp.pmove";
	d.entity_capacity = cap;
	return s != NULL && kpnp_server_level_begin(s, &d) == KPNP_OK ? s : NULL;
}

/* A level that states entity_capacity takes a tick of a count up to it and refuses a greater one, whatever the
   array holds; a count of 0 is a tick with no entities. */
static void count_against_capacity(void)
{
	kpnp_server *s = level_server(8u);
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
	api_real_server_end();
}

TEST_LIST = {
	{"arguments_checked_first", arguments_checked_first},
	{"count_against_capacity", count_against_capacity},
	{NULL, NULL}
};
