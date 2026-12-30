/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The rule of fresh fields that this library keeps (esim_fresh.h). Not part of the library. */

#include "esim_fresh.h"

bool esim_fresh_new(const esim_fresh_entry *e)
{
	return !e->in_base || e->cls != e->base_cls;
}

/* The first field of the snapshot's values that differs from want, or ESIM_FRESH_NONE. */
static uint32_t first_other(const esim_fresh_entry *e, const uint64_t *want)
{
	uint32_t i;

	for (i = 0u; i < e->nfresh; i++) {
		if (e->held[i] != want[i]) {
			return i;
		}
	}
	return ESIM_FRESH_NONE;
}

/* A record of an entity that stays starts afresh: its row is marked, or it returned. */
bool esim_fresh_afresh(const esim_fresh_entry *e)
{
	return e->marked || e->returned;
}

uint32_t esim_fresh_wrong(const esim_fresh_entry *e)
{
	uint32_t to_world;

	if (esim_fresh_new(e) || !esim_fresh_afresh(e)) {
		return first_other(e, esim_fresh_new(e) ? e->world : e->base);
	}
	to_world = first_other(e, e->world);
	if (to_world == ESIM_FRESH_NONE) {
		return e->as_base && !e->as_tick ? first_other(e, e->base) : ESIM_FRESH_NONE; /* the base's row */
	}
	return e->as_base && first_other(e, e->base) == ESIM_FRESH_NONE ? ESIM_FRESH_NONE : to_world;
}

bool esim_fresh_taken(const esim_fresh_entry *e)
{
	return esim_fresh_afresh(e) && !esim_fresh_new(e) && first_other(e, e->world) == ESIM_FRESH_NONE &&
		first_other(e, e->base) != ESIM_FRESH_NONE;
}

bool esim_fresh_deferred(const esim_fresh_entry *e)
{
	return esim_fresh_afresh(e) && !esim_fresh_new(e) && e->as_base && first_other(e, e->base) == ESIM_FRESH_NONE &&
		first_other(e, e->world) != ESIM_FRESH_NONE;
}

bool esim_fresh_current(const esim_fresh_entry *e)
{
	return first_other(e, e->world) == ESIM_FRESH_NONE;
}

bool esim_fresh_stale(const esim_fresh_entry *e)
{
	uint32_t i;

	for (i = 0u; i < e->nfresh; i++) {
		if (e->base[i] != e->world[i]) {
			return true;
		}
	}
	return false;
}
