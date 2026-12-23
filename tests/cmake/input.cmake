# SPDX-License-Identifier: GPL-2.0-or-later
# unit.input: movement commands at level 2 (sm/kpnp_input.h) over the classes of RFC Appendix A.2 (white-box); the
# INPUT bodies its writer makes are written to the build tree's xcodec/input folder for the second codec.
# unit.session_input: the input area of a session through a pair of sessions joined in memory (white-box).
# unit.client_input: kpnp_client_command on a real client and server (kpnp_test_repl.h).
set(KPNP_INPUT_DUMP_DIR "${PROJECT_BINARY_DIR}/xcodec/input")
file(MAKE_DIRECTORY "${KPNP_INPUT_DUMP_DIR}")
kpnp_add_test(NAME unit.input SOURCES unit/test_input.c LABELS "unit;input" INTERNAL LINK kpnp_test_a2)
target_compile_definitions(t_unit_input PRIVATE "KPNP_INPUT_DUMP_DIR=\"${KPNP_INPUT_DUMP_DIR}\"")
set_tests_properties(unit.input PROPERTIES FIXTURES_SETUP "kpnp_junit;kpnp_repl_bodies")
if(MSVC OR CMAKE_C_SIMULATE_ID STREQUAL "MSVC")
	# the dump opens a file with the standard fopen, which the Windows C library marks deprecated
	target_compile_definitions(t_unit_input PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
kpnp_add_test(NAME unit.session_input SOURCES unit/test_session_input.c support/kpnp_test_session_pair.c
	LABELS "unit;input;session" INTERNAL LINK kpnp_test_a2)
kpnp_add_test(NAME unit.client_input SOURCES unit/test_client_input.c support/kpnp_test_repl.c unit/server_harness.c
	unit/client_harness.c support/kpnp_test_dgram.c support/kpnp_test_alloc.c support/kpnp_test_random.c
	support/kpnp_test_check.c LABELS "unit;input;endpoint" LINK kpnp_test_classic)
target_include_directories(t_unit_client_input PRIVATE "${PROJECT_SOURCE_DIR}/tests/unit")
# kpnp_test_repl.c's dump helper opens a file with the standard fopen, which the Windows C library marks deprecated
target_compile_definitions(t_unit_client_input PRIVATE _CRT_SECURE_NO_WARNINGS)
