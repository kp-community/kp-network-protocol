/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Message framing (kpnp/codec/frame.h). Until the stage that builds it, every function checks its arguments and
   size members and then returns KPNP_E_NOT_IMPLEMENTED; kpnp_frame_begin is complete. */

#include "base/kpnp_argcheck.h"
#include "kpnp/codec/frame.h"

/* The walk's own size and pad, as every function checks a struct. */
static kpnp_result check_iter(const kpnp_frame_iter *it)
{
	kpnp_result r = kpnp_check_size(it->size, sizeof *it, sizeof *it);

	if (r != KPNP_OK) {
		return r;
	}
	return it->pad != 0u ? KPNP_E_INVALID : KPNP_OK;
}

/* 6.2 */
kpnp_result kpnp_frame_check(kpnp_span messages, size_t *count)
{
	if (count == NULL || !kpnp_span_valid(messages)) {
		return KPNP_E_INVALID;
	}
	return KPNP_E_NOT_IMPLEMENTED;
}

/* 6.2: the walk starts at the first message. */
kpnp_result kpnp_frame_begin(kpnp_frame_iter *it, kpnp_span messages)
{
	kpnp_result r;

	if (it == NULL || !kpnp_span_valid(messages)) {
		return KPNP_E_INVALID;
	}
	r = check_iter(it);
	if (r == KPNP_OK) {
		it->rest = messages;
	}
	return r;
}

/* 6.2 */
kpnp_result kpnp_frame_next(kpnp_frame_iter *it, kpnp_msg_view *m)
{
	kpnp_result r;

	if (it == NULL || m == NULL) {
		return KPNP_E_INVALID;
	}
	r = check_iter(it);
	if (r == KPNP_OK) {
		r = kpnp_check_size(m->size, sizeof *m, sizeof *m);
	}
	return kpnp_arg_stub(r);
}

/* 6.2: every 64-bit type is a varint the framing can write, so the type has no range to check here; which types
   a connection may send is the sender's business (6.3), not the codec's. */
kpnp_result kpnp_frame_write(kpnp_msg_type t, kpnp_span body, kpnp_mspan out, size_t *len)
{
	(void)t;
	if (len == NULL || !kpnp_span_valid(body) || !kpnp_mspan_valid(out)) {
		return KPNP_E_INVALID;
	}
	return KPNP_E_NOT_IMPLEMENTED;
}
