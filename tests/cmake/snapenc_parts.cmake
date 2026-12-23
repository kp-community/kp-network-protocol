# SPDX-License-Identifier: GPL-2.0-or-later
# unit.snapenc_parts: hold-back with a base in the snapshot encoder (sm/kpnp_snapenc.h) against the reference model;
# it dumps its bodies into <build>/xcodec/repl for xcodec.repl (xcodec_repl.cmake).
set(KPNP_SNAPENC_PARTS_SOURCES unit/test_snapenc_parts.c support/kpnp_test_snapenc.c support/kpnp_test_classic.c
	support/kpnp_test_alloc.c support/kpnp_alloc_source.c)
file(MAKE_DIRECTORY "${PROJECT_BINARY_DIR}/xcodec/repl")
kpnp_add_test(NAME unit.snapenc_parts SOURCES ${KPNP_SNAPENC_PARTS_SOURCES} LABELS "unit;snapenc" INTERNAL
	LINK kpnp_test_refmodel)
target_include_directories(t_unit_snapenc_parts PRIVATE "${PROJECT_SOURCE_DIR}/tests/api")
target_compile_definitions(t_unit_snapenc_parts PRIVATE KPNP_SNAPENC_DUMP_DIR="${PROJECT_BINARY_DIR}/xcodec/repl"
	_CRT_SECURE_NO_WARNINGS)
set_tests_properties(unit.snapenc_parts PROPERTIES FIXTURES_SETUP "kpnp_junit;kpnp_repl_bodies" TIMEOUT 300)
