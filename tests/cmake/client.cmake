# SPDX-License-Identifier: GPL-2.0-or-later
# unit.client_front, unit.client_conn, unit.client_level and unit.client_pair: the client endpoint driven through its
# public calls over the counting allocator and the seeded random port, its state read white-box, a server played by
# hand, a real server beside it in memory, and the failure sweeps of both ports (the sweep's sources here, since a
# white-box test links the library's objects).
set(KPNP_CLIENT_TEST_SUPPORT unit/client_harness.c unit/server_harness.c support/kpnp_test_dgram.c
	support/kpnp_test_alloc.c support/kpnp_test_random.c support/kpnp_test_sweep.c support/kpnp_test_check.c
	support/kpnp_alloc_source.c)
kpnp_add_test(NAME unit.client_front SOURCES unit/test_client_front.c ${KPNP_CLIENT_TEST_SUPPORT}
	LABELS "unit;client" INTERNAL)
kpnp_add_test(NAME unit.client_conn SOURCES unit/test_client_conn.c ${KPNP_CLIENT_TEST_SUPPORT}
	LABELS "unit;client" INTERNAL)
kpnp_add_test(NAME unit.client_level SOURCES unit/test_client_level.c ${KPNP_CLIENT_TEST_SUPPORT}
	LABELS "unit;client" INTERNAL)
kpnp_add_test(NAME unit.client_pair SOURCES unit/test_client_pair.c ${KPNP_CLIENT_TEST_SUPPORT}
	LABELS "unit;client" INTERNAL)
