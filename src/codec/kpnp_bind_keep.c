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

/* The held members' bytes of row from field i on into last, which is at their place for field i. */
static void keep_from(const kpnp_binding *b, size_t i, const uint8_t *src, uint8_t *last)
{
	for (; i < b->count; i++) {
		const bind_field *f = &b->fields[i];
		size_t n;

		if (f->mode == MODE_NONE) {
			continue;
		}
		n = kpnp_ct_size(f->ctype, f->capacity);
		memcpy(last, src + f->offset, n); /* NOLINT: n bytes of a member that lies in the row (compile) */
		last += n;
	}
}

/* Compared field by field up to the first that differs; from that field on the bytes are only copied. */
bool kpnp_bind_compare_update(const kpnp_binding *b, const void *row, uint8_t *last)
{
	const uint8_t *src = row;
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
			keep_from(b, i, src, last);
			return false;
		}
		last += n;
	}
	return true;
}
