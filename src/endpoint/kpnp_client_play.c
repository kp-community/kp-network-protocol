/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The client inside a demo player (kpnp_client_play.h). Until the stage that builds the player, these functions
   do nothing: play_hello and play_msg are KPNP_E_NOT_IMPLEMENTED, and the client has no room. */

#include "endpoint/kpnp_client_play.h"

#include "endpoint/kpnp_client_impl.h"

/* 13 */
kpnp_result kpnp_cli_play_hello(kpnp_client *c, kpnp_span client_hello, kpnp_span server_hello)
{
	(void)c;
	(void)client_hello;
	(void)server_hello;
	return KPNP_E_NOT_IMPLEMENTED;
}

/* 13 */
kpnp_result kpnp_cli_play_msg(kpnp_client *c, const kpnp_delivery_msg *m, kpnp_time_us now)
{
	(void)c;
	(void)m;
	(void)now;
	return KPNP_E_NOT_IMPLEMENTED;
}

/* 13 */
void kpnp_cli_play_end(kpnp_client *c, uint32_t diag, kpnp_time_us now)
{
	(void)c;
	(void)diag;
	(void)now;
}

/* 13 */
bool kpnp_cli_play_room(const kpnp_client *c)
{
	(void)c;
	return false;
}
