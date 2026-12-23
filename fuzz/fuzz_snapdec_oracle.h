/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The oracle of the snapshot decoder's unit test and fuzz target: whether a snapshot the decoder holds
   (sm/kpnp_snapdec.h) is the map the reference model made of the same parts (kpnp_test_refmodel.h), written from
   the RFC alone. Entity by entity and field by field: its class, each value (an angle of encoding 3 modulo 2^bits,
   a value of form 2 by its bytes, a value of form 1 the model holds as a binary32 that is not finite as the zero
   7.4 reads it as in a registered real or angle field that is not exact, which the model leaves to the registry),
   the "event" the snapshot carried (16), and the snapshot's number, tick, input and area bits. Not part of the library. */

#ifndef FUZZ_SNAPDEC_ORACLE_H
#define FUZZ_SNAPDEC_ORACLE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "codec/kpnp_layout.h"
#include "codec/kpnp_rowpack.h"
#include "kpnp_test_refmodel.h"
#include "sm/kpnp_snapdec.h"

static bool sdo_fail(char *why, size_t cap, const char *what, uint32_t e, size_t f)
{
	if (cap > 0u) {
		(void)snprintf(why, cap, "%s: entity %lu, field %lu", what, (unsigned long)e, (unsigned long)f);
	}
	return false;
}

/* 7.4: a form 1 value that is not finite is read as zero in a field the registry types real or angle that is not
   exact; any other field keeps the 32 bits sent. */
static bool sdo_reads_as_zero(const kpnp_lfield *f)
{
	return f->reg != NULL && (f->reg->type == KPNP_FT_REAL || f->reg->type == KPNP_FT_ANGLE) && !f->exact;
}

/* 7.3: one value as the decoder keeps it against the model's wire value. */
static bool sdo_value_eq(const kpnp_lfield *f, const kpnp_wval *w, const kref_map *m, const kref_val *rv)
{
	uint64_t mask = UINT64_MAX;

	if (f->form == 2u) {
		kref_bytes b = kref_map_bytes(m, rv);

		return b.n == w->bytes.n && (b.n == 0u || memcmp(b.p, w->bytes.p, b.n) == 0);
	}
	if (f->form == 1u && ((rv->v >> 23) & 0xFFu) == 0xFFu && sdo_reads_as_zero(f)) {
		return w->v == 0u; /* 7.4: read as zero; the model keeps the bits sent */
	}
	if (f->form == 0u && f->enc == 3u && f->param < 64u) {
		mask = (UINT64_C(1) << f->param) - 1u;
	}
	return (w->v & mask) == (rv->v & mask);
}

/* One entry of the snapshot against entity row->entity of m. */
static bool sdo_row_eq(const kpnp_snapdec_row *row, const kpnp_class *c, const kref_map *m, char *why, size_t cap)
{
	kpnp_wval w[KPNP_CLASS_MAX_FIELDS];
	uint32_t e = row->entity.v;
	size_t i;

	if (c == NULL || kpnp_rowpack_unpack(c, row->packed, w) != KPNP_OK) {
		return sdo_fail(why, cap, "a row that does not unpack", e, 0u);
	}
	if (e >= m->max_entities || !m->held[e] || m->cls[e] != row->cls.v) {
		return sdo_fail(why, cap, "an entity the model does not hold as this class", e, 0u);
	}
	for (i = 0u; i < c->field_count; i++) {
		const kref_val *rv = kref_map_get(m, e, (uint32_t)i);

		if (rv == NULL) {
			return sdo_fail(why, cap, "a field beyond the model's map", e, i);
		}
		if (!kpnp_rowpack_has_slot(c, i)) {
			if (row->event != rv->v) {
				return sdo_fail(why, cap, "the event differs", e, i);
			}
			continue;
		}
		if (!sdo_value_eq(&c->fields[i], &w[i], m, rv)) {
			return sdo_fail(why, cap, "a value differs", e, i);
		}
	}
	return true;
}

/* Whether held snapshot s is the model's map m; on a difference, why says where (when cap is not 0). The classes
   come from ctx. */
static bool sdo_snap_matches(const kpnp_snapdec_snap *s, const kpnp_rec_ctx *ctx, const kref_map *m, char *why,
                             size_t cap)
{
	kref_bytes vis = kref_map_vis(m);
	size_t held = 0u;
	size_t i;

	for (i = 0u; i < m->max_entities; i++) {
		held += m->held[i] ? 1u : 0u;
	}
	if (held != s->count + 1u) {
		return sdo_fail(why, cap, "the count of entities differs", 0u, held);
	}
	if (m->number != s->number.v || m->tick != s->tick.v || m->input != s->input.v) {
		return sdo_fail(why, cap, "the number, tick or input differs", 0u, 0u);
	}
	if (m->vis_all != s->vis_all || vis.n != s->vis.n || (vis.n > 0u && memcmp(vis.p, s->vis.p, vis.n) != 0)) {
		return sdo_fail(why, cap, "the area bits differ", 0u, 0u);
	}
	for (i = 0u; i <= s->count; i++) {
		kpnp_snapdec_row row;

		if (kpnp_snapdec_row_at(s, i, &row) != KPNP_OK) {
			return sdo_fail(why, cap, "an entry that cannot be read", 0u, i);
		}
		if (!sdo_row_eq(&row, ctx->class_of(ctx->user, row.cls), m, why, cap)) {
			return false;
		}
	}
	return true;
}

#endif /* FUZZ_SNAPDEC_ORACLE_H */
