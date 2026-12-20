/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The datagram header (kpnp/codec/header.h). Until the stage that builds it, every function checks its arguments
   and size members and then returns KPNP_E_NOT_IMPLEMENTED. */

#include "base/kpnp_argcheck.h"
#include "kpnp/codec/header.h"

/* 5.1: what the header's bytes can hold: one byte of flags and an ack delay of one byte. Whether the acknowledgement
   fields are written is KPNP_HEADER_ACK alone, so they are zero when it is clear. A tool may write flags 5.1
   forbids, for a vector a receiver must discard. */
static kpnp_result check_header(const kpnp_header *h)
{
	kpnp_result r = kpnp_check_size(h->size, sizeof *h, sizeof *h);
	bool ack = (h->flags & KPNP_HEADER_ACK) != 0u;

	if (r != KPNP_OK) {
		return r;
	}
	if (h->flags > 0xFFu || h->ack_delay_ms > KPNP_ACK_DELAY_MAX) {
		return KPNP_E_INVALID;
	}
	if (!ack && (h->ack.v != 0u || h->ack_bits != 0u || h->ack_delay_ms != 0u)) {
		return KPNP_E_INVALID;
	}
	return KPNP_OK;
}

/* 5.1 */
kpnp_result kpnp_header_decode(kpnp_span d, bool sealing_active, kpnp_header *h, size_t *header_len)
{
	(void)sealing_active;
	if (h == NULL || header_len == NULL || !kpnp_span_valid(d)) {
		return KPNP_E_INVALID;
	}
	return kpnp_arg_stub(kpnp_check_size(h->size, sizeof *h, sizeof *h));
}

/* 5.1 */
kpnp_result kpnp_header_encode(const kpnp_header *h, kpnp_mspan out, size_t *len)
{
	if (h == NULL || len == NULL || !kpnp_mspan_valid(out)) {
		return KPNP_E_INVALID;
	}
	return kpnp_arg_stub(check_header(h));
}
