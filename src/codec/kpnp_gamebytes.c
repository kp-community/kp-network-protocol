/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The stuffed-text splitter (kpnp/codec/gamebytes.h). The input contract is in the header. Until the parts of 9.4
   that the RFC leaves open are decided, the splitter checks its arguments and returns KPNP_E_NOT_IMPLEMENTED;
   kpnp_stuffed_begin is complete. */

#include "base/kpnp_argcheck.h"
#include "kpnp/codec/gamebytes.h"

/* The walk's own size and pad, as every function checks a struct. */
static kpnp_result check_iter(const kpnp_stuffed_iter *it)
{
	kpnp_result r = kpnp_check_size(it->size, sizeof *it, sizeof *it);

	if (r != KPNP_OK) {
		return r;
	}
	return it->pad != 0u ? KPNP_E_INVALID : KPNP_OK;
}

/* 9.4: the walk starts at the first byte. */
kpnp_result kpnp_stuffed_begin(kpnp_stuffed_iter *it, kpnp_span text)
{
	kpnp_result r;

	if (it == NULL || !kpnp_span_valid(text)) {
		return KPNP_E_INVALID;
	}
	r = check_iter(it);
	if (r == KPNP_OK) {
		it->rest = text;
	}
	return r;
}

/* 9.4 */
kpnp_result kpnp_stuffed_next(kpnp_stuffed_iter *it, kpnp_stuffed_cmd *out)
{
	kpnp_result r;

	if (it == NULL || out == NULL) {
		return KPNP_E_INVALID;
	}
	r = check_iter(it);
	if (r == KPNP_OK) {
		r = kpnp_check_size(out->size, sizeof *out, sizeof *out);
	}
	return kpnp_arg_stub(r);
}
