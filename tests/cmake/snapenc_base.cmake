# SPDX-License-Identifier: GPL-2.0-or-later
# unit.snapenc_base: records that start from a baseline (8.5) on the snapshot encoder's fixture, against the
# reference model; it dumps its snapshots into <build>/xcodec/repl for xcodec.repl (xcodec_repl.cmake).
# unit.snap_midlevel: a class and a baseline declared after READY, through a real server and client
# (kpnp_test_repl), white-box on both sides.
set(KPNP_SNAPENC_BASE_FIXTURE support/kpnp_test_snapenc.c support/kpnp_test_classic.c support/kpnp_test_alloc.c
	support/kpnp_alloc_source.c)
file(MAKE_DIRECTORY "${PROJECT_BINARY_DIR}/xcodec/repl")
kpnp_add_test(NAME unit.snapenc_base SOURCES unit/test_snapenc_base.c ${KPNP_SNAPENC_BASE_FIXTURE}
	LABELS "unit;snapenc" INTERNAL LINK kpnp_test_refmodel)
target_include_directories(t_unit_snapenc_base PRIVATE "${PROJECT_SOURCE_DIR}/tests/api")
# the dump opens its files with the standard fopen, which the Windows C library marks deprecated
target_compile_definitions(t_unit_snapenc_base PRIVATE KPNP_SNAPENC_DUMP_DIR="${PROJECT_BINARY_DIR}/xcodec/repl"
	_CRT_SECURE_NO_WARNINGS)
set_tests_properties(unit.snapenc_base PROPERTIES FIXTURES_SETUP "kpnp_junit;kpnp_repl_bodies")
kpnp_add_test(NAME unit.snap_midlevel SOURCES unit/test_snap_midlevel.c support/kpnp_test_repl.c
	unit/server_harness.c unit/client_harness.c support/kpnp_test_dgram.c support/kpnp_test_alloc.c
	support/kpnp_test_random.c support/kpnp_test_check.c support/kpnp_test_classic.c LABELS "unit;endpoint" INTERNAL
	LINK kpnp_test_refmodel)
target_include_directories(t_unit_snap_midlevel PRIVATE "${PROJECT_SOURCE_DIR}/tests/unit"
	"${PROJECT_SOURCE_DIR}/tests/api" "${PROJECT_SOURCE_DIR}/fuzz")
target_compile_definitions(t_unit_snap_midlevel PRIVATE _CRT_SECURE_NO_WARNINGS)
