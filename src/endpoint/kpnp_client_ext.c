/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The client's messages of an extension's block (4.7, kpnp_client_ext_send): the message is judged
   (kpnp_args_ext_msg) before the connection's state. */

#include "endpoint/kpnp_endargs.h"
#include "kpnp/kpnp.h"

/* 4.7 */
kpnp_result kpnp_client_ext_send(kpnp_client *c, const kpnp_ext_msg_out *m)
{
	kpnp_result r;

	if (c == NULL || m == NULL) {
		return KPNP_E_INVALID;
	}
	r = kpnp_args_ext_msg(m, KPNP_EXT_DIRECT | KPNP_EXT_STREAM0);
	return r != KPNP_OK ? r : KPNP_E_STATE; /* the connection's state is not looked at yet: not connected */
}
