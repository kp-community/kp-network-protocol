# SPDX-License-Identifier: GPL-2.0-or-later
# unit.server_wake: when a server's connections have work for a poll, through kpnp_test_repl and clients played by
# hand: an event or a unit held to join makes the wake the latest time given, a dead session's held bytes do not
# (white-box: the session's state); kpnp_server_due's arguments, bound and partial fill, and what makes a
# connection due; and the events_peak of a server's and a client's connection.
kpnp_add_test(NAME unit.server_wake SOURCES unit/test_server_wake.c support/kpnp_test_repl.c unit/server_harness.c
	unit/client_harness.c support/kpnp_test_dgram.c support/kpnp_test_alloc.c support/kpnp_test_random.c
	support/kpnp_test_check.c support/kpnp_test_classic.c support/kpnp_test_files.c LABELS "unit;server" INTERNAL
	LINK kpnp_test_refmodel)
target_include_directories(t_unit_server_wake PRIVATE "${PROJECT_SOURCE_DIR}/tests/unit"
	"${PROJECT_SOURCE_DIR}/tests/api")
# kpnp_test_repl.c's dump helper opens a file with the standard fopen, which the Windows C library marks deprecated
target_compile_definitions(t_unit_server_wake PRIVATE _CRT_SECURE_NO_WARNINGS)

# unit.server_wake_kept: what the server keeps of each connection's wake time between calls gives the answers of a
# scan of every connection (kpnp_test_wake_oracle.h): seeded sequences of calls on a server with clients of the library
# and clients played by hand, compared at a cadence each seed picks, three directed cases, and the count of
# connections worked out again.
kpnp_add_test(NAME unit.server_wake_kept SOURCES unit/test_server_wake_kept.c support/kpnp_test_wake_oracle.c
	support/kpnp_test_repl.c unit/server_harness.c unit/client_harness.c unit/exchange_harness.c
	support/kpnp_test_dgram.c support/kpnp_test_alloc.c support/kpnp_test_random.c support/kpnp_test_check.c
	support/kpnp_test_classic.c support/kpnp_test_files.c LABELS "unit;server" INTERNAL LINK kpnp_test_refmodel)
target_include_directories(t_unit_server_wake_kept PRIVATE "${PROJECT_SOURCE_DIR}/tests/unit"
	"${PROJECT_SOURCE_DIR}/tests/api")
target_compile_definitions(t_unit_server_wake_kept PRIVATE _CRT_SECURE_NO_WARNINGS)
# Eight seeds of 10,000 steps with real clients: about 5 s alone on msvc-x64 and 17 s on msvc-x86, and up to 100 s on
# msvc-x86 beside other tests: above the default 60 s.
set_tests_properties(unit.server_wake_kept PROPERTIES TIMEOUT 300)
