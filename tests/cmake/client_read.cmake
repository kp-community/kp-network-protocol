# SPDX-License-Identifier: GPL-2.0-or-later
# unit.client_read: the client's snapshot read through its public calls, the server played by hand
# (client_harness.h).
kpnp_add_test(NAME unit.client_read SOURCES unit/test_client_read.c unit/client_harness.c unit/server_harness.c
	support/kpnp_test_dgram.c support/kpnp_test_alloc.c support/kpnp_test_random.c support/kpnp_test_sweep.c
	support/kpnp_test_check.c support/kpnp_alloc_source.c LABELS "unit;client;snapdec" INTERNAL)
