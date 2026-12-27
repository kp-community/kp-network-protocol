/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The rule of fresh fields that this library keeps (esim_fresh.h). Not part of the library. */

#include "esim_fresh.h"

bool esim_fresh_new(const esim_fresh_entry *e)
{
	return !e->in_base || e->cls != e->base_cls;
}

uint32_t esim_fresh_wrong(const esim_fresh_entry *e)
{
	const uint64_t *want = esim_fresh_new(e) ? e->world : e->base;
	uint32_t i;

	for (i = 0u; i < e->nfresh; i++) {
		if (e->held[i] != want[i]) {
			return i;
		}
	}
	return ESIM_FRESH_NONE;
}
