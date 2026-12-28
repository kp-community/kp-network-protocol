/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The classic classes and a tick store over a counting allocator, for the acutest programs that drive the store
   itself (unit.tickstore_presence, perf.presence_cost). Include it after acutest.h; each program has one copy of its
   state. Not part of the library. */

#ifndef KPNP_TEST_TICKFIX_H
#define KPNP_TEST_TICKFIX_H

#include <stddef.h>
#include <stdint.h>

#include "kpnp_alloc_source.h"
#include "kpnp_test_alloc.h"
#include "kpnp_test_arena.h"
#include "kpnp_test_classic.h"
#include "kpnp_test_result.h"
#include "sm/kpnp_tickstore.h"

#define CLASS_ARENA 262144u

static kpnp_test_alloc g_alloc;
static kpnp_alloc_source g_src;
static kpnp_arena g_arena;
static uint8_t g_class_block[CLASS_ARENA];
static kpnp_arena g_class_arena;
static kc_profile g_profile;
static const kpnp_class *g_cls[KC_CLASSES];

/* The classic classes, compiled into an arena of their own. */
static inline void classes_open(void)
{
	kpnp_arena_config cfg = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_class_block, sizeof g_class_block), NULL);
	size_t k;

	kpnp_test_arena_start(&g_class_arena);
	TEST_ASSERT(kpnp_arena_init(&g_class_arena, &cfg) == KPNP_OK);
	kc_profile_init(&g_profile);
	for (k = 0u; k < KC_CLASSES; k++) {
		CHECK_R(kpnp_class_compile(&g_profile.def[k], &g_profile.env, &g_class_arena, &g_cls[k]), KPNP_OK);
	}
}

/* The classes, and a store of cfg over a counting allocator (the arena takes one chunk a block). */
static inline kpnp_tickstore *tickfix_open(const kpnp_tickstore_config *cfg)
{
	kpnp_arena_config ac;
	kpnp_tickstore *ts = NULL;

	classes_open();
	kpnp_test_alloc_init(&g_alloc, 0u, 0u);
	kpnp_alloc_source_init(&g_src, &g_alloc.port);
	ac = kpnp_test_arena_config(cfg->budget, 0u, kpnp_mspan_of(NULL, 0u), &g_src.source);
	kpnp_test_arena_start(&g_arena);
	TEST_ASSERT(kpnp_arena_init(&g_arena, &ac) == KPNP_OK);
	CHECK_R(kpnp_tickstore_create(&g_arena, cfg, &ts), KPNP_OK);
	TEST_ASSERT(ts != NULL);
	return ts;
}

/* The store released: every block the allocator gave is back, and none was misused. */
static inline void tickfix_close(void)
{
	kpnp_arena_release(&g_arena);
	TEST_CHECK_(g_alloc.live_blocks == 0u && g_alloc.misuse == 0u, "live %u, misuse 0x%x",
	            (unsigned)g_alloc.live_blocks, (unsigned)g_alloc.misuse);
	(void)kpnp_test_alloc_drain(&g_alloc);
}

#endif
