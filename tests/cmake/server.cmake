# SPDX-License-Identifier: GPL-2.0-or-later
# unit.server_front, unit.server_conn and unit.server_level: the server endpoint driven through its public calls
# over the counting allocator and a scripted random port, its state read white-box, and the failure sweeps of both
# ports (the sweep's sources here, since a white-box test links the library's objects).
set(KPNP_SERVER_TEST_SUPPORT unit/server_harness.c support/kpnp_test_dgram.c support/kpnp_test_alloc.c
	support/kpnp_test_random.c support/kpnp_test_sweep.c support/kpnp_test_check.c support/kpnp_alloc_source.c)
kpnp_add_test(NAME unit.server_front SOURCES unit/test_server_front.c ${KPNP_SERVER_TEST_SUPPORT}
	LABELS "unit;server" INTERNAL)
kpnp_add_test(NAME unit.server_conn SOURCES unit/test_server_conn.c ${KPNP_SERVER_TEST_SUPPORT}
	LABELS "unit;server" INTERNAL)
kpnp_add_test(NAME unit.server_level SOURCES unit/test_server_level.c ${KPNP_SERVER_TEST_SUPPORT}
	LABELS "unit;server" INTERNAL)
