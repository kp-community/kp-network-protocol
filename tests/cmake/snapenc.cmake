# SPDX-License-Identifier: GPL-2.0-or-later
# unit.snapenc: the snapshot encoder (sm/kpnp_snapenc.h) against the reference model, on a classic level and rows of
# its own; it dumps the bodies of a world's snapshots into <build>/xcodec/repl for xcodec.repl (xcodec_repl.cmake).
# perf.snap_cost: the encoder's counted work a tick at 64 clients (label perf).
set(KPNP_SNAPENC_FIXTURE support/kpnp_test_snapenc.c support/kpnp_test_classic.c support/kpnp_test_alloc.c
	support/kpnp_alloc_source.c)
file(MAKE_DIRECTORY "${PROJECT_BINARY_DIR}/xcodec/repl")
kpnp_add_test(NAME unit.snapenc SOURCES unit/test_snapenc.c ${KPNP_SNAPENC_FIXTURE} LABELS "unit;snapenc" INTERNAL
	LINK kpnp_test_refmodel)
target_include_directories(t_unit_snapenc PRIVATE "${PROJECT_SOURCE_DIR}/tests/api")
target_compile_definitions(t_unit_snapenc PRIVATE KPNP_SNAPENC_DUMP_DIR="${PROJECT_BINARY_DIR}/xcodec/repl"
	_CRT_SECURE_NO_WARNINGS)
set_tests_properties(unit.snapenc PROPERTIES FIXTURES_SETUP "kpnp_junit;kpnp_repl_bodies")
kpnp_add_test(NAME perf.snap_cost SOURCES perf/test_snap_cost.c ${KPNP_SNAPENC_FIXTURE} LABELS "perf;snapenc"
	INTERNAL LINK kpnp_test_refmodel)
target_include_directories(t_perf_snap_cost PRIVATE "${PROJECT_SOURCE_DIR}/tests/api")
target_compile_definitions(t_perf_snap_cost PRIVATE _CRT_SECURE_NO_WARNINGS)
set_tests_properties(perf.snap_cost PROPERTIES TIMEOUT 300)
