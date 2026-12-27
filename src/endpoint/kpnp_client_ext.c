/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The client's messages of an extension's block (4.7, kpnp_client_ext_send): what the call checks of its message
   before it looks at the connection. */

#include "base/kpnp_argcheck.h"
#include "kpnp/kpnp.h"
#include "kpnp/registry.h"

_Static_assert(KPNP_EXT_DIRECT == 1 && KPNP_PLACE_D == 1 && KPNP_EXT_STREAM0 == 2 && KPNP_PLACE_S0 == 2 &&
	KPNP_EXT_STREAM1 == 4 && KPNP_PLACE_S1 == 4, "the places of an extension's message are those of the registry");

/* 4.7: a message of an extension's block: its size, a zero pad, a name, an offset below 32, a body, and a place of
   the two a client has (6.4: no stream 1). */
static kpnp_result check_msg(const kpnp_ext_msg_out *m)
{
	kpnp_result r = kpnp_check_size(m->size, sizeof *m, sizeof *m);

	if (r != KPNP_OK) {
		return r;
	}
	if (!kpnp_arg_pad_zero(&m->pad, sizeof m->pad) || !kpnp_arg_text(m->ext, 1u, KPNP_EXT_NAME_MAX) ||
	    m->offset > 31u || !kpnp_span_valid(m->body) ||
	    (m->place != KPNP_EXT_DIRECT && m->place != KPNP_EXT_STREAM0)) {
		return KPNP_E_INVALID;
	}
	return KPNP_OK;
}

/* 4.7 */
kpnp_result kpnp_client_ext_send(kpnp_client *c, const kpnp_ext_msg_out *m)
{
	kpnp_result r;

	if (c == NULL || m == NULL) {
		return KPNP_E_INVALID;
	}
	r = check_msg(m);
	if (r != KPNP_OK) {
		return r;
	}
	return KPNP_E_INVALID;
}
