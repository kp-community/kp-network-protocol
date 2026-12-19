/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The primitives of the wire format (kpnp/codec/prim.h). Until the stage that builds them, every function checks
   its arguments and then returns KPNP_E_NOT_IMPLEMENTED. */

#include "kpnp/codec/prim.h"

/* 6.1 */
kpnp_result kpnp_varint_decode(kpnp_span in, uint64_t *v, size_t *used)
{
	if (v == NULL || used == NULL || !kpnp_span_valid(in)) {
		return KPNP_E_INVALID;
	}
	return KPNP_E_NOT_IMPLEMENTED;
}

/* 6.1 */
kpnp_result kpnp_varint_encode(uint64_t v, kpnp_mspan out, size_t *len)
{
	(void)v;
	if (len == NULL || !kpnp_mspan_valid(out)) {
		return KPNP_E_INVALID;
	}
	return KPNP_E_NOT_IMPLEMENTED;
}

/* 6.1 */
kpnp_result kpnp_zigzag_decode(kpnp_span in, int64_t *v, size_t *used)
{
	if (v == NULL || used == NULL || !kpnp_span_valid(in)) {
		return KPNP_E_INVALID;
	}
	return KPNP_E_NOT_IMPLEMENTED;
}

/* 6.1 */
kpnp_result kpnp_zigzag_encode(int64_t v, kpnp_mspan out, size_t *len)
{
	(void)v;
	if (len == NULL || !kpnp_mspan_valid(out)) {
		return KPNP_E_INVALID;
	}
	return KPNP_E_NOT_IMPLEMENTED;
}
