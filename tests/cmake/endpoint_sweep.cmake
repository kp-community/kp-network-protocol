# SPDX-License-Identifier: GPL-2.0-or-later
# unit.endpoint_sweep: a real server and client joined in memory through their whole life, under the failure sweeps
# of the allocator and the random port, and the allocator's calls counted by phase (the sweep's sources here, since
# a white-box test links the library's objects).
kpnp_add_test(NAME unit.endpoint_sweep SOURCES unit/test_endpoint_sweep.c unit/client_harness.c unit/server_harness.c
	unit/exchange_harness.c
	support/kpnp_test_dgram.c support/kpnp_test_alloc.c support/kpnp_test_random.c support/kpnp_test_sweep.c
	support/kpnp_test_check.c support/kpnp_alloc_source.c LABELS "unit;server;client;sweep" INTERNAL)
