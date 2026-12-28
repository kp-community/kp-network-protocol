# SPDX-License-Identifier: GPL-2.0-or-later
# unit.server_held: an event that holds stored bytes which are not a record, as the server's event ring gives it
# (white-box: kpnp_srv_bytes_in, the event store), on a real server with a client played by hand.
kpnp_add_test(NAME unit.server_held SOURCES unit/test_server_held.c unit/server_harness.c support/kpnp_test_dgram.c
	support/kpnp_test_alloc.c support/kpnp_test_random.c support/kpnp_test_check.c LABELS "unit;server" INTERNAL)
target_include_directories(t_unit_server_held PRIVATE "${PROJECT_SOURCE_DIR}/tests/unit")
