# SPDX-License-Identifier: GPL-2.0-or-later
# The fuzz target of the server endpoint (fuzz_server.c): a live server fed fuzzed connect requests, datagrams from
# several addresses and calls, judged against a model of its connections. fuzz_server (clang-fuzz) and
# fuzz.server.smoke (every preset) over fuzz/corpus/server/seeds.txt; tools/check.py gives fuzz_server the
# dictionary fuzz/dict/server.txt.
kpnp_add_fuzz(NAME server SOURCES fuzz_server.c ../tests/support/kpnp_test_alloc.c
	../tests/support/kpnp_test_random.c ../tests/support/kpnp_test_dgram.c ../tests/support/kpnp_test_wake_oracle.c
	CORPUS corpus/server/seeds.txt LABELS server)
# fuzz.server.smoke runs 200000 generated inputs besides the seeds (fuzz_smoke_main.c), and each one that passes the
# target's gate drives a live server through connects and datagrams: alone it takes about a minute on the instrumented
# presets, and up to two under a full check's load, past the default of 120 s. Its own limit, so that a slow machine
# does not fail it.
if(TEST fuzz.server.smoke)
	set_tests_properties(fuzz.server.smoke PROPERTIES TIMEOUT 300)
endif()
