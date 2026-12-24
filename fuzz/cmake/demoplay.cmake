# SPDX-License-Identifier: GPL-2.0-or-later
# The fuzz target of the demo player (fuzz_demoplay.c): a demo file fed in fuzzed pieces, its events taken, its end
# compared with the container walk of kpnp/codec/demofmt.h. fuzz_demoplay (clang-fuzz) and fuzz.demoplay.smoke
# (every preset) over fuzz/corpus/demoplay/seeds.txt; tools/check.py gives fuzz_demoplay the dictionary
# fuzz/dict/demoplay.txt.
kpnp_add_fuzz(NAME demoplay SOURCES fuzz_demoplay.c ../tests/support/kpnp_test_alloc.c
	CORPUS corpus/demoplay/seeds.txt LABELS "demofmt;demo")
# fuzz.demoplay.smoke runs 200000 generated inputs besides the seeds (fuzz_smoke_main.c), and each one creates a
# player of some 570 KB, which the instrumented presets make slow: alone about 45 s under the address sanitizer, and
# past the limit of 120 s under a full check's load. So the smoke program takes one input in 4 (KPNP_FUZZ_SPARSE)
# and every seed.
if(TARGET t_fuzz_demoplay_smoke)
	target_compile_definitions(t_fuzz_demoplay_smoke PRIVATE KPNP_FUZZ_SPARSE)
endif()
