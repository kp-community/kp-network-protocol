/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Helpers for the tests that set up an arena (kpnp/arena.h): the arena test and the sweep. Not part of the
   library. */

#ifndef KPNP_TEST_ARENA_H
#define KPNP_TEST_ARENA_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "kpnp/arena.h"

/* A configuration with its size set; source NULL makes a fixed arena over first. */
static inline kpnp_arena_config kpnp_test_arena_config(size_t budget, size_t chunk_bytes, kpnp_mspan first,
	const kpnp_chunk_source *source)
{
	kpnp_arena_config c;

	memset(&c, 0, sizeof c);
	c.size = (uint32_t)sizeof c;
	c.budget = budget;
	c.chunk_bytes = chunk_bytes;
	c.first = first;
	c.source = source;
	return c;
}

/* An arena ready for kpnp_arena_init: zeroed, with its size set. */
static inline void kpnp_test_arena_start(kpnp_arena *a)
{
	memset(a, 0, sizeof *a);
	a->size = (uint32_t)sizeof *a;
}

#endif /* KPNP_TEST_ARENA_H */
