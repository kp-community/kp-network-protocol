# SPDX-License-Identifier: GPL-2.0-or-later
# unit.tickstore_presence: the tick store's record of which snapshots held an entity (kpnp_tickstore_absent_after, 8.2)
# against a model (white-box).
kpnp_add_test(NAME unit.tickstore_presence SOURCES unit/test_tickstore_presence.c support/kpnp_test_classic.c
	support/kpnp_test_alloc.c support/kpnp_alloc_source.c LABELS "unit;tickstore" INTERNAL LINK kpnp_test_refmodel)
target_include_directories(t_unit_tickstore_presence PRIVATE "${PROJECT_SOURCE_DIR}/tests/api")
