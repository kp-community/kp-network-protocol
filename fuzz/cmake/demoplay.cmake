# SPDX-License-Identifier: GPL-2.0-or-later
# The fuzz target of the demo player (fuzz_demoplay.c): a demo file fed in fuzzed pieces, its events taken, its end
# compared with the container walk of kpnp/codec/demofmt.h. fuzz_demoplay (clang-fuzz) and fuzz.demoplay.smoke
# (every preset) over fuzz/corpus/demoplay/seeds.txt; tools/check.py gives fuzz_demoplay the dictionary
# fuzz/dict/demoplay.txt.
kpnp_add_fuzz(NAME demoplay SOURCES fuzz_demoplay.c ../tests/support/kpnp_test_alloc.c
	CORPUS corpus/demoplay/seeds.txt LABELS "demofmt;demo")
