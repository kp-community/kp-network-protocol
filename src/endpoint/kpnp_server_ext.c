/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The server's messages of an extension's block (4.7, kpnp_server_ext_send): the message is judged
   (kpnp_args_ext_msg) before the connection is looked at. */

#include "endpoint/kpnp_endargs.h"
#include "endpoint/kpnp_server_impl.h"

/* 4.7 */
kpnp_result kpnp_server_ext_send(kpnp_server *s, kpnp_conn_id c, const kpnp_ext_msg_out *m)
{
	kpnp_result r;

	if (s == NULL || !kpnp_conn_id_valid(c) || m == NULL) {
		return KPNP_E_INVALID;
	}
	r = kpnp_args_ext_msg(m, KPNP_EXT_DIRECT | KPNP_EXT_STREAM0 | KPNP_EXT_STREAM1);
	return r != KPNP_OK ? r : KPNP_E_CLOSED; /* no connection is looked at yet: none is open */
}
