# SPDX-License-Identifier: GPL-2.0-or-later
# The fuzz target of the server endpoint (fuzz_server.c): a live server fed fuzzed connect requests, datagrams from
# several addresses and calls, judged against a model of its connections. fuzz_server (clang-fuzz) and
# fuzz.server.smoke (every preset) over fuzz/corpus/server/seeds.txt; tools/check.py gives fuzz_server the
# dictionary fuzz/dict/server.txt.
kpnp_add_fuzz(NAME server SOURCES fuzz_server.c ../tests/support/kpnp_test_alloc.c
	../tests/support/kpnp_test_random.c ../tests/support/kpnp_test_dgram.c
	CORPUS corpus/server/seeds.txt LABELS server)
