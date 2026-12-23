# SPDX-License-Identifier: GPL-2.0-or-later
# unit.endevents: an endpoint's event bytes, the events of a record on a server and the seams the pump feeds
# (white-box), over the server and client harnesses.
kpnp_add_test(NAME unit.endevents SOURCES unit/test_endevents.c unit/server_harness.c unit/client_harness.c
	support/kpnp_test_dgram.c support/kpnp_test_alloc.c support/kpnp_test_random.c support/kpnp_test_check.c
	LABELS "unit;endpoint" INTERNAL)
# unit.repl_join: tick, snapshot, datagrams and read on the classic world through kpnp_test_repl, the client's
# snapshots against the reference model (white-box), and a class declared after READY held back until acknowledged.
kpnp_add_test(NAME unit.repl_join SOURCES unit/test_repl_join.c support/kpnp_test_repl.c unit/server_harness.c
	unit/client_harness.c support/kpnp_test_dgram.c support/kpnp_test_alloc.c support/kpnp_test_random.c
	support/kpnp_test_check.c support/kpnp_test_classic.c LABELS "unit;endpoint" INTERNAL LINK kpnp_test_refmodel)
target_include_directories(t_unit_repl_join PRIVATE "${PROJECT_SOURCE_DIR}/tests/unit" "${PROJECT_SOURCE_DIR}/tests/api"
	"${PROJECT_SOURCE_DIR}/fuzz")
# the dump helper opens a file with the standard fopen, which the Windows C library marks deprecated
target_compile_definitions(t_unit_repl_join PRIVATE _CRT_SECURE_NO_WARNINGS)
