/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.api_input: kpnp_client_command refuses a NULL client and a NULL number before it looks at the client (10).
   What it does with a client is tested on a real one (unit.client_input). */

#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "api_test.h"
#include "kpnp/kpnp.h"

static void null_arguments_invalid(void)
{
	uint8_t row[16];
	kpnp_cmd_num num;

	memset(row, 0, sizeof row);
	EXPECT(kpnp_client_command(NULL, row, kpnp_time_of(0u), &num), KPNP_E_INVALID);
	EXPECT(kpnp_client_command(api_client(), row, kpnp_time_of(0u), NULL), KPNP_E_INVALID);
	EXPECT(kpnp_client_command(NULL, NULL, kpnp_time_of(0u), NULL), KPNP_E_INVALID);
}

TEST_LIST = {
	{"null_arguments_invalid", null_arguments_invalid},
	{NULL, NULL}
};
