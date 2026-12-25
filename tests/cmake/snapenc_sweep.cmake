# SPDX-License-Identifier: GPL-2.0-or-later
# unit.snapenc_sweep: the snapshot encoder (sm/kpnp_snapenc.h) over seeded worlds and budgets, one pinned hash a
# configuration of everything each snapshot sends and leaves.
set(KPNP_SNAPENC_SWEEP_SOURCES unit/test_snapenc_sweep.c support/kpnp_test_snapenc.c support/kpnp_test_classic.c
	support/kpnp_test_alloc.c support/kpnp_alloc_source.c)
kpnp_add_test(NAME unit.snapenc_sweep SOURCES ${KPNP_SNAPENC_SWEEP_SOURCES} LABELS "unit;snapenc" INTERNAL
	LINK kpnp_test_refmodel)
target_include_directories(t_unit_snapenc_sweep PRIVATE "${PROJECT_SOURCE_DIR}/tests/api")
target_compile_definitions(t_unit_snapenc_sweep PRIVATE _CRT_SECURE_NO_WARNINGS)
