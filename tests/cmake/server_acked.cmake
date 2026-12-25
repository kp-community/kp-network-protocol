# SPDX-License-Identifier: GPL-2.0-or-later
# unit.server_acked: the snapshot a client had acknowledged when it sent a command (10, 8.3), as the server's
# KPNP_SEV_INPUT event gives it, on a real server with a client played by hand (white-box: the tick store).
kpnp_add_test(NAME unit.server_acked SOURCES unit/test_server_acked.c unit/server_harness.c support/kpnp_test_dgram.c
	support/kpnp_test_alloc.c support/kpnp_test_random.c support/kpnp_test_check.c LABELS "unit;server;input" INTERNAL)
target_include_directories(t_unit_server_acked PRIVATE "${PROJECT_SOURCE_DIR}/tests/unit")
