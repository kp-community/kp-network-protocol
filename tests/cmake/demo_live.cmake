# SPDX-License-Identifier: GPL-2.0-or-later
# unit.demo_live: playback equals live (13). A real server and a real client joined in memory (support/kpnp_test_live.h)
# record their connection from its start and from the middle of a level, with datagrams lost and swapped, across level
# changes and with units of tens of thousands of bytes; the file is played into a demo player in pieces of every size,
# and its events, their bytes and the rows of every snapshot are the live client's, CONNECTED and the start set as the
# client held them, events_dropped the same, demo_time the client's time since the start. Every cut of a recording
# plays to its last whole record and ends in a cut, and a CLOSE in a record of kind 4 ends play as the peer's close.
# Public interface and test support only.
kpnp_add_test(NAME unit.demo_live SOURCES unit/test_demo_live.c support/kpnp_test_live.c support/kpnp_test_repl.c
	unit/server_harness.c unit/client_harness.c support/kpnp_test_dgram.c support/kpnp_test_alloc.c
	support/kpnp_test_random.c support/kpnp_test_check.c support/kpnp_test_classic.c LABELS "unit;demo;endpoint"
	LINK kpnp_test_demo kpnp_test_refmodel)
target_include_directories(t_unit_demo_live PRIVATE "${PROJECT_SOURCE_DIR}/tests/unit" "${PROJECT_SOURCE_DIR}/tests/api")
# the dump helper of kpnp_test_repl opens a file with the standard fopen, which the Windows C library marks deprecated
target_compile_definitions(t_unit_demo_live PRIVATE _CRT_SECURE_NO_WARNINGS)
