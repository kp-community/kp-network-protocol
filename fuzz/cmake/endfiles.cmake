# SPDX-License-Identifier: GPL-2.0-or-later
# The fuzz target of the files of the endpoints (fuzz_endfiles.c): a real server and a real client joined in memory,
# a manifest of one to eight files, and the file calls of both sides made in any order with any arguments, judged
# against the results and events kpnp/kpnp.h lists. fuzz_endfiles (clang-fuzz) and fuzz.endfiles.smoke (every
# preset) over fuzz/corpus/endfiles/seeds.txt; tools/check.py gives fuzz_endfiles the dictionary
# fuzz/dict/endfiles.txt.
kpnp_add_fuzz(NAME endfiles SOURCES fuzz_endfiles.c ../tests/unit/server_harness.c ../tests/unit/client_harness.c
	../tests/unit/exchange_harness.c
	../tests/support/kpnp_test_dgram.c ../tests/support/kpnp_test_alloc.c ../tests/support/kpnp_test_random.c
	../tests/support/kpnp_test_files.c ../tests/support/kpnp_test_wake_oracle.c CORPUS corpus/endfiles/seeds.txt
	LABELS "files;endpoint")
foreach(tgt IN ITEMS fuzz_endfiles t_fuzz_endfiles_smoke)
	if(TARGET ${tgt})
		target_include_directories(${tgt} PRIVATE "${PROJECT_SOURCE_DIR}/tests/unit")
	endif()
endforeach()
# fuzz.endfiles.smoke runs 200000 generated inputs besides the seeds (fuzz_smoke_main.c), and each one that passes the
# target's gate sets up a server and a client and runs a level: alone it takes about a minute on the instrumented
# presets, and up to two under a full check's load, past the default of 120 s. Its own limit, so that a slow machine
# does not fail it.
if(TEST fuzz.endfiles.smoke)
	set_tests_properties(fuzz.endfiles.smoke PROPERTIES TIMEOUT 300)
endif()
