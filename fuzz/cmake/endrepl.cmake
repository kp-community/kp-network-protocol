# SPDX-License-Identifier: GPL-2.0-or-later
# The fuzz target of replication between the endpoints (fuzz_endrepl.c): a real server and a real client joined in
# memory on the classic level (kpnp_test_repl.h), their datagrams lost, given twice, out of order, cut or changed,
# judged against the results and closes kpnp/kpnp.h lists. fuzz_endrepl (clang-fuzz) and fuzz.endrepl.smoke (every
# preset) over fuzz/corpus/endrepl/seeds.txt; tools/check.py gives fuzz_endrepl the dictionary fuzz/dict/endrepl.txt.
kpnp_add_fuzz(NAME endrepl SOURCES fuzz_endrepl.c ../tests/support/kpnp_test_repl.c ../tests/unit/server_harness.c
	../tests/unit/client_harness.c ../tests/support/kpnp_test_dgram.c ../tests/support/kpnp_test_alloc.c
	../tests/support/kpnp_test_random.c ../tests/support/kpnp_test_classic.c CORPUS corpus/endrepl/seeds.txt
	LABELS "repl;endpoint" LINK kpnp_test_refmodel)
foreach(tgt IN ITEMS fuzz_endrepl t_fuzz_endrepl_smoke)
	if(TARGET ${tgt})
		target_include_directories(${tgt} PRIVATE "${PROJECT_SOURCE_DIR}/tests/unit" "${PROJECT_SOURCE_DIR}/tests/api")
	endif()
endforeach()
