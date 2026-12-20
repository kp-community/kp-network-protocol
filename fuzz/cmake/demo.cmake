# SPDX-License-Identifier: GPL-2.0-or-later
# The fuzz target of the demo container (fuzz_demo.c): fuzz_demo (clang-fuzz) and fuzz.demo.smoke (every preset) over
# fuzz/corpus/demo/seeds.txt.
kpnp_add_fuzz(NAME demo SOURCES fuzz_demo.c CORPUS corpus/demo/seeds.txt LABELS demofmt)
