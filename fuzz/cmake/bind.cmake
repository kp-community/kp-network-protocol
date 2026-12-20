# SPDX-License-Identifier: GPL-2.0-or-later
# The fuzz target of the bindings (fuzz_bind.c): fuzz_bind (clang-fuzz) and fuzz.bind.smoke (every preset) over
# fuzz/corpus/bind/seeds.txt. tools/check.py gives fuzz_bind the dictionary fuzz/dict/bind.txt. It binds the classes
# of A.2, so it links the fixtures of tests/support (kpnp_test_a2).
kpnp_add_fuzz(NAME bind SOURCES fuzz_bind.c CORPUS corpus/bind/seeds.txt LABELS bind LINK kpnp_test_a2)
