# SPDX-License-Identifier: GPL-2.0-or-later
# perf.presence_cost: the presence entries the tick store writes for a snapshot kept, against the snapshot's entries and
# the entity numbers of the store (label perf).
kpnp_add_test(NAME perf.presence_cost SOURCES perf/test_presence_cost.c support/kpnp_test_classic.c
	support/kpnp_test_alloc.c support/kpnp_alloc_source.c LABELS "perf;tickstore" INTERNAL LINK kpnp_test_refmodel)
target_include_directories(t_perf_presence_cost PRIVATE "${PROJECT_SOURCE_DIR}/tests/api")
