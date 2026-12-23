# SPDX-License-Identifier: GPL-2.0-or-later
# unit.server_tick: the server's tick on a real server, its tick store read white-box, with the allocator's
# failure sweep.
kpnp_add_test(NAME unit.server_tick SOURCES unit/test_server_tick.c unit/server_harness.c support/kpnp_test_dgram.c
	support/kpnp_test_alloc.c support/kpnp_test_random.c support/kpnp_test_sweep.c support/kpnp_test_check.c
	support/kpnp_alloc_source.c LABELS "unit;server;tick" INTERNAL)
