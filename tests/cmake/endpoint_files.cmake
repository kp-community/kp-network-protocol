# SPDX-License-Identifier: GPL-2.0-or-later
# unit.endpoint_files: the endpoints' files (12) on a real server and a real client joined in memory: the manifest
# the game gives, the client's answers and fetches (in-band, over HTTP, resumed), the game's bytes, the close for a
# lost entry, a level change and the arena a level's manifest takes (white-box: the sources here, since the test
# links the library's objects).
kpnp_add_test(NAME unit.endpoint_files SOURCES unit/test_endpoint_files.c unit/client_harness.c unit/server_harness.c
	unit/exchange_harness.c
	support/kpnp_test_dgram.c support/kpnp_test_alloc.c support/kpnp_test_random.c support/kpnp_test_check.c
	support/kpnp_test_files.c support/kpnp_malloc_alloc.c LABELS "unit;server;client;files" INTERNAL)
