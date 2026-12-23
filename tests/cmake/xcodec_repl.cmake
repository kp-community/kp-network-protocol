# SPDX-License-Identifier: GPL-2.0-or-later
# xcodec.repl: the second codec (tests/xcodec) decodes every replication body the unit tests dump into
# <build>/xcodec/repl (SNAP of unit.snapenc, EVENT and CEVENT of unit.session_events) and <build>/xcodec/input
# (INPUT of unit.input), and must reach the states and values the tests gave them (tests/xcodec/xcodec_repl.py).
# ctest runs the tests that dump first.
kpnp_add_py_test(NAME xcodec.repl SCRIPT "${PROJECT_SOURCE_DIR}/tests/xcodec/xcodec_repl.py"
	ARGS "${PROJECT_BINARY_DIR}/xcodec/repl" "${PROJECT_BINARY_DIR}/xcodec/input" LABELS xcodec)
if(TEST xcodec.repl AND (TARGET t_unit_snapenc OR TARGET t_unit_session_events OR TARGET t_unit_input))
	set_tests_properties(xcodec.repl PROPERTIES FIXTURES_REQUIRED kpnp_repl_bodies)
endif()
