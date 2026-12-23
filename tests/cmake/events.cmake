# SPDX-License-Identifier: GPL-2.0-or-later
# unit.events: events and client events at level 2 (sm/kpnp_events.h) over the classes of RFC Appendix A.2
# (white-box): joining, records, the client's window and the server's allowance.
# unit.session_events: the events area of a session and the CEVENT in the hold queue, through a pair of sessions
# joined in memory (white-box); it dumps the EVENT and CEVENT bodies it makes into <build>/xcodec/repl for
# xcodec.repl (xcodec_repl.cmake).
# unit.server_send: kpnp_server_send_event and kpnp_client_cevent on a real server and client joined in memory.
set(KPNP_EVENTS_DUMP_DIR "${PROJECT_BINARY_DIR}/xcodec/repl")
file(MAKE_DIRECTORY "${KPNP_EVENTS_DUMP_DIR}")
kpnp_add_test(NAME unit.events SOURCES unit/test_events.c LABELS "unit;events" INTERNAL LINK kpnp_test_a2)
kpnp_add_test(NAME unit.session_events SOURCES unit/test_session_events.c support/kpnp_test_session_pair.c
	LABELS "unit;events;session" INTERNAL LINK kpnp_test_a2)
# the dump opens a file with the standard fopen, which the Windows C library marks deprecated
target_compile_definitions(t_unit_session_events PRIVATE "KPNP_EVENTS_DUMP_DIR=\"${KPNP_EVENTS_DUMP_DIR}\""
	_CRT_SECURE_NO_WARNINGS)
set_tests_properties(unit.session_events PROPERTIES FIXTURES_SETUP "kpnp_junit;kpnp_repl_bodies")
kpnp_add_test(NAME unit.server_send SOURCES unit/test_server_send.c unit/server_harness.c unit/client_harness.c
	support/kpnp_test_dgram.c support/kpnp_test_alloc.c support/kpnp_test_random.c support/kpnp_test_check.c
	LABELS "unit;events;endpoint" INTERNAL)
target_include_directories(t_unit_server_send PRIVATE "${PROJECT_SOURCE_DIR}/tests/unit")
