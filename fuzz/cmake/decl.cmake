# SPDX-License-Identifier: GPL-2.0-or-later
# The fuzz target of the declaration bodies (fuzz_decl.c): fuzz_decl (clang-fuzz) and fuzz.decl.smoke (every preset)
# over fuzz/corpus/decl/seeds.txt. tools/check.py gives fuzz_decl the dictionary fuzz/dict/decl.txt.
kpnp_add_fuzz(NAME decl SOURCES fuzz_decl.c ../tests/support/kpnp_test_a2.c CORPUS corpus/decl/seeds.txt LABELS decl)
