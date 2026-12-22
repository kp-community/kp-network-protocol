# SPDX-License-Identifier: GPL-2.0-or-later
# unit.conn_summary: what both endpoints give of a connection besides its messages (statistics, summaries and
# diagnostic events), a real server and a real client each driven with the other side played by hand, their state
# read white-box.
kpnp_add_test(NAME unit.conn_summary SOURCES unit/test_conn_summary.c unit/client_harness.c unit/server_harness.c
	support/kpnp_test_dgram.c support/kpnp_test_alloc.c support/kpnp_test_random.c LABELS "unit;server;client"
	INTERNAL)
