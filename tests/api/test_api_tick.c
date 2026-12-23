/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.api_tick: kpnp_server_tick's checks of its arguments (8.1), which come before it looks at the server, so the
   server is the byte of api_test.h. The tick itself is tested on a real server in unit.server_tick. */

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

TEST_LIST = {
	{"arguments_checked_first", arguments_checked_first},
	{NULL, NULL}
};
