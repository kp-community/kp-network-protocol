/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.api_snapenc: the checks of the server's snapshot calls on their arguments (8.1, 4.6), which come before they
   look at the server, so the server is the byte of api_test.h: a view whose visible entities are not in strictly
   rising order is KPNP_E_INVALID. The calls themselves are tested on a real server in unit.server_snap. */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "api_test.h"
#include "kpnp/kpnp.h"

static const kpnp_conn_id C0 = {0u};
static const kpnp_conn_id C1 = {1u};

static kpnp_view view_of(const kpnp_entity *visible, size_t n, const uint8_t *row)
{
	kpnp_view v;

	memset(&v, 0, sizeof v);
	v.size = SZ(v);
	v.player_class = kpnp_class_id_of(1u);
	v.player_row = row;
	v.visible = visible;
	v.visible_count = n;
	return v;
}

static void arguments_checked_first(void)
{
	uint8_t row[16];
	kpnp_entity visible[3] = {{1u}, {4u}, {9u}};
	kpnp_view v;
	bool due = true;

	memset(row, 0, sizeof row);
	v = view_of(visible, 3u, row);
	EXPECT(kpnp_server_snapshot(NULL, C1, &v), KPNP_E_INVALID);
	EXPECT(kpnp_server_snapshot(api_server(), C0, &v), KPNP_E_INVALID);
	EXPECT(kpnp_server_snapshot(api_server(), C1, NULL), KPNP_E_INVALID);
	v.size = 0u;
	EXPECT(kpnp_server_snapshot(api_server(), C1, &v), KPNP_E_STRUCT_SIZE);
	v = view_of(visible, 3u, row);
	v.pad = 1u;
	EXPECT(kpnp_server_snapshot(api_server(), C1, &v), KPNP_E_INVALID);
	v = view_of(NULL, 3u, row);
	EXPECT(kpnp_server_snapshot(api_server(), C1, &v), KPNP_E_INVALID);
	v = view_of(visible, 3u, row);
	v.player_class = kpnp_class_id_of(0u);
	EXPECT(kpnp_server_snapshot(api_server(), C1, &v), KPNP_E_INVALID);
	EXPECT(kpnp_server_snapshot_due(NULL, C1, kpnp_time_of(0u), &due), KPNP_E_INVALID);
	EXPECT(kpnp_server_snapshot_due(api_server(), C0, kpnp_time_of(0u), &due), KPNP_E_INVALID);
	EXPECT(kpnp_server_snapshot_due(api_server(), C1, kpnp_time_of(0u), NULL), KPNP_E_INVALID);
}

/* kpnp/kpnp.h, kpnp_view: visible in strictly rising order of entity number, else KPNP_E_INVALID; a number twice
   is not rising. */
static void visible_out_of_order_invalid(void)
{
	uint8_t row[16];
	kpnp_entity falls[2] = {{5u}, {3u}};
	kpnp_entity twice[3] = {{1u}, {2u}, {2u}};
	kpnp_view v;

	memset(row, 0, sizeof row);
	v = view_of(falls, 2u, row);
	EXPECT(kpnp_server_snapshot(api_server(), C1, &v), KPNP_E_INVALID);
	v = view_of(twice, 3u, row);
	EXPECT(kpnp_server_snapshot(api_server(), C1, &v), KPNP_E_INVALID);
}

TEST_LIST = {
	{"arguments_checked_first", arguments_checked_first},
	{"visible_out_of_order_invalid", visible_out_of_order_invalid},
	{NULL, NULL}
};
