# SPDX-License-Identifier: GPL-2.0-or-later
# The fuzz target of the bindings on whole records (fuzz_bind_rec.c): fuzz_bind_rec (clang-fuzz) and
# fuzz.bind_rec.smoke (every preset) over fuzz/corpus/bind_rec/seeds.txt, which has the input format of fuzz_record.
# tools/check.py gives fuzz_bind_rec the dictionary fuzz/dict/bind_rec.txt. It reads the records of A.2's classes and
# binds them to the rows of tests/api/game_shapes.h, so it links the fixtures of tests/support (kpnp_test_a2).
kpnp_add_fuzz(NAME bind_rec SOURCES fuzz_bind_rec.c CORPUS corpus/bind_rec/seeds.txt LABELS bind LINK kpnp_test_a2)
