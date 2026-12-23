# SPDX-License-Identifier: GPL-2.0-or-later
# unit.tickstore: the server's tick store (sm/kpnp_tickstore.h) on a classic level (white-box).
# perf.tick_memory: the store's memory for 64 clients against its byte formula and the budget (label perf).
kpnp_add_test(NAME unit.tickstore SOURCES unit/test_tickstore.c support/kpnp_test_classic.c
	support/kpnp_test_alloc.c support/kpnp_alloc_source.c LABELS "unit;tickstore" INTERNAL LINK kpnp_test_refmodel)
target_include_directories(t_unit_tickstore PRIVATE "${PROJECT_SOURCE_DIR}/tests/api")
kpnp_add_test(NAME perf.tick_memory SOURCES perf/test_tick_memory.c support/kpnp_test_classic.c
	support/kpnp_test_alloc.c support/kpnp_alloc_source.c LABELS "perf;tickstore" INTERNAL LINK kpnp_test_refmodel)
target_include_directories(t_perf_tick_memory PRIVATE "${PROJECT_SOURCE_DIR}/tests/api")
