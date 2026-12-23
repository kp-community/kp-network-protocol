# SPDX-License-Identifier: GPL-2.0-or-later
# unit.session_gamebytes: the gamebytes area of a session (white-box): the server's test of a unit, units before
# ENTER, room and limits, units joined and their order, and the client's event of a body, through a pair of
# sessions joined in memory.
kpnp_add_test(NAME unit.session_gamebytes SOURCES unit/test_session_gamebytes.c support/kpnp_test_session_pair.c
	LABELS "unit;session" INTERNAL)
# unit.server_bytes: kpnp_server_game_bytes on a real server, with a real client joined in memory (kpnp_test_repl)
# and with a client played by hand.
kpnp_add_test(NAME unit.server_bytes SOURCES unit/test_server_bytes.c support/kpnp_test_repl.c unit/server_harness.c
	unit/client_harness.c support/kpnp_test_dgram.c support/kpnp_test_alloc.c support/kpnp_test_random.c
	support/kpnp_test_check.c LABELS "unit;endpoint" LINK kpnp_test_classic)
target_include_directories(t_unit_server_bytes PRIVATE "${PROJECT_SOURCE_DIR}/tests/unit")
# kpnp_test_repl's dump helper opens a file with the standard fopen, which the Windows C library marks deprecated
target_compile_definitions(t_unit_server_bytes PRIVATE _CRT_SECURE_NO_WARNINGS)
# unit.server_bytes_room: kpnp_server_game_bytes against its connection's delivery (white-box): units held until
# the poll and the room figures, one message a batch on stream 0, the wait of an unreliable unit, one moved onto
# stream 0, and a direct queue full of a snapshot's parts.
kpnp_add_test(NAME unit.server_bytes_room SOURCES unit/test_server_bytes_room.c unit/server_harness.c
	support/kpnp_test_dgram.c support/kpnp_test_alloc.c support/kpnp_test_random.c support/kpnp_test_check.c
	LABELS "unit;endpoint" INTERNAL)
