/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The bytes of the caller's row that a binding reads (kpnp_bind.h): how many they are, and whether a row still
   holds what a copy kept of an earlier row. The value a row gives (kpnp_bind_from_row) depends on these bytes and
   on the binding alone, so a row whose held bytes equal the copy's gives the wire row it gave before. */

#include <string.h>

#include "base/kpnp_ctype.h"
#include "codec/kpnp_bind.h"
#include "codec/kpnp_bind_impl.h"

size_t kpnp_bind_member_bytes(const kpnp_binding *b)
{
	return b != NULL ? b->held : 0u;
}

bool kpnp_bind_compare_update(const kpnp_binding *b, const void *row, uint8_t *last)
{
	const uint8_t *src = row;
	bool same = true;
	size_t i;

	if (b == NULL || row == NULL || last == NULL) {
		return false;
	}
	for (i = 0u; i < b->count; i++) {
		const bind_field *f = &b->fields[i];
		size_t n;

		if (f->mode == MODE_NONE) {
			continue;
		}
		n = kpnp_ct_size(f->ctype, f->capacity);
		if (memcmp(last, src + f->offset, n) != 0) {
			memcpy(last, src + f->offset, n); /* NOLINT: n bytes of a member that lies in the row (compile) */
			same = false;
		}
		last += n;
	}
	return same;
}
