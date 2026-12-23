# SPDX-License-Identifier: GPL-2.0-or-later
# The fuzz target of playback equal to live (fuzz_demolive.c): a real server and a real client joined in memory
# (kpnp_test_live.h) with the client recording its connection, the file played into a demo player in fuzzed pieces and
# cut at a fuzzed byte, judged against the events the live client gave. fuzz_demolive (clang-fuzz) and
# fuzz.demolive.smoke (every preset) over fuzz/corpus/demolive/seeds.txt.
kpnp_add_fuzz(NAME demolive SOURCES fuzz_demolive.c ../tests/support/kpnp_test_live.c ../tests/support/kpnp_test_repl.c
	../tests/unit/server_harness.c ../tests/unit/client_harness.c ../tests/support/kpnp_test_dgram.c
	../tests/support/kpnp_test_alloc.c ../tests/support/kpnp_test_random.c ../tests/support/kpnp_test_classic.c
	CORPUS corpus/demolive/seeds.txt LABELS "demo;endpoint" LINK kpnp_test_refmodel)
foreach(tgt IN ITEMS fuzz_demolive t_fuzz_demolive_smoke)
	if(TARGET ${tgt})
		target_include_directories(${tgt} PRIVATE "${PROJECT_SOURCE_DIR}/tests/unit" "${PROJECT_SOURCE_DIR}/tests/api")
	endif()
endforeach()
# fuzz.demolive.smoke runs 200000 generated inputs besides the seeds (fuzz_smoke_main.c); each one that passes the
# target's gate runs a server and a client, records, and plays the file into a player, so the smoke program takes one
# input in 64 (KPNP_FUZZ_SPARSE) and every seed.
if(TARGET t_fuzz_demolive_smoke)
	target_compile_definitions(t_fuzz_demolive_smoke PRIVATE KPNP_FUZZ_SPARSE)
endif()
