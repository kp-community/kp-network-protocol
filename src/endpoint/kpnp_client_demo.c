/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The client's recording of its connection (kpnp/kpnp.h, 13). Until the stage that builds it, the calls check
   their arguments and then return KPNP_E_NOT_IMPLEMENTED, and the hooks of kpnp_client_impl.h do nothing. */

#include "endpoint/kpnp_client_impl.h"

/* 13 */
kpnp_result kpnp_client_demo_start(kpnp_client *c, size_t budget, kpnp_time_us now)
{
	(void)budget;
	(void)now;
	return c == NULL ? KPNP_E_INVALID : KPNP_E_NOT_IMPLEMENTED;
}

/* 13 */
kpnp_result kpnp_client_demo_take(kpnp_client *c, kpnp_mspan buf, size_t *len)
{
	if (c == NULL || len == NULL || !kpnp_mspan_valid(buf)) {
		return KPNP_E_INVALID;
	}
	return KPNP_E_NOT_IMPLEMENTED;
}

/* 13 */
kpnp_result kpnp_client_demo_stop(kpnp_client *c)
{
	return c == NULL ? KPNP_E_INVALID : KPNP_E_NOT_IMPLEMENTED;
}

void kpnp_cli_demo_open(kpnp_client *c)
{
	(void)c;
}

void kpnp_cli_demo_tap(void *owner, const kpnp_delivery_msg *m, kpnp_result r, kpnp_time_us now)
{
	(void)owner;
	(void)m;
	(void)r;
	(void)now;
}

void kpnp_cli_demo_closed(kpnp_client *c)
{
	(void)c;
}

void kpnp_cli_demo_free(kpnp_client *c)
{
	(void)c;
}
