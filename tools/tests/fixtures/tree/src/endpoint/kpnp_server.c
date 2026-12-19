/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "kpnp/kpnp.h"
#include "kpnp/ports.h"

kpnp_result kpnp_server_create(const kpnp_server_config *cfg, kpnp_server **out)
{
	(void)cfg;
	*out = NULL;
	return KPNP_OK;
}
