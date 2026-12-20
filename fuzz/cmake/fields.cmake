# SPDX-License-Identifier: GPL-2.0-or-later
# The fuzz target of one field's value (fuzz_fields.c): fuzz_fields (clang-fuzz) and fuzz.fields.smoke (every preset)
# over fuzz/corpus/fields/seeds.txt. tools/check.py gives fuzz_fields the dictionary fuzz/dict/fields.txt.
kpnp_add_fuzz(NAME fields SOURCES fuzz_fields.c CORPUS corpus/fields/seeds.txt LABELS fields)
