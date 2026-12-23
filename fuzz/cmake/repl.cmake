# SPDX-License-Identifier: GPL-2.0-or-later
# The fuzz target of replication between two sessions (fuzz_repl.c): a server and a client session joined in memory
# on the classic level, the server's snapshots made by the encoder fixture of the tests, the client's judged by the
# reference model. fuzz_repl (clang-fuzz) and fuzz.repl.smoke (every preset) over fuzz/corpus/repl/seeds.txt;
# tools/check.py gives fuzz_repl the dictionary fuzz/dict/repl.txt.
kpnp_add_fuzz(NAME repl SOURCES fuzz_repl.c ../tests/support/kpnp_test_session_pair.c
	../tests/support/kpnp_test_snapenc.c ../tests/support/kpnp_test_classic.c ../tests/support/kpnp_test_alloc.c
	../tests/support/kpnp_alloc_source.c CORPUS corpus/repl/seeds.txt LABELS "repl;session" LINK kpnp_test_refmodel)
foreach(tgt IN ITEMS fuzz_repl t_fuzz_repl_smoke)
	if(TARGET ${tgt})
		target_include_directories(${tgt} PRIVATE "${PROJECT_SOURCE_DIR}/tests/api")
	endif()
endforeach()
# fuzz.repl.smoke runs 200000 generated inputs besides the seeds (fuzz_smoke_main.c), and each one that passes the
# target's gate joins two sessions on the classic level: alone it takes about a minute on the instrumented presets, and
# up to two under a full check's load, past the default of 120 s. Its own limit, so that a slow machine does not fail
# it.
if(TEST fuzz.repl.smoke)
	set_tests_properties(fuzz.repl.smoke PROPERTIES TIMEOUT 300)
endif()
