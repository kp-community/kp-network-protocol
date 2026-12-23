# SPDX-License-Identifier: GPL-2.0-or-later
# unit.server_decl: the server's tables, entries and baselines, its declarations after READY and their numbers,
# driven through its public calls with clients played by hand (server_harness.h), its state read white-box, and an
# allocation sweep of every declare call. KPNP_SERVER_TEST_SUPPORT is server.cmake's.
kpnp_add_test(NAME unit.server_decl SOURCES unit/test_server_decl.c ${KPNP_SERVER_TEST_SUPPORT} support/kpnp_malloc_alloc.c
	LABELS "unit;server" INTERNAL)
