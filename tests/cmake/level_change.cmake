# SPDX-License-Identifier: GPL-2.0-or-later
# unit.level_change: a level change and a restart through kpnp_test_repl: what the server drops at a connection's
# LEVEL, the snapshots, commands and PARAM across levels, the client's side of a LEVEL, and a reconnect (white-box:
# the server's slots, tick store and encoder, and the sessions).
kpnp_add_test(NAME unit.level_change SOURCES unit/test_level_change.c support/kpnp_test_repl.c unit/server_harness.c
	unit/client_harness.c support/kpnp_test_dgram.c support/kpnp_test_alloc.c support/kpnp_test_random.c
	support/kpnp_test_check.c support/kpnp_test_classic.c LABELS "unit;endpoint" INTERNAL LINK kpnp_test_refmodel)
target_include_directories(t_unit_level_change PRIVATE "${PROJECT_SOURCE_DIR}/tests/unit"
	"${PROJECT_SOURCE_DIR}/tests/api")
# kpnp_test_repl.c's dump helper opens a file with the standard fopen, which the Windows C library marks deprecated
target_compile_definitions(t_unit_level_change PRIVATE _CRT_SECURE_NO_WARNINGS)
