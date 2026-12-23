# SPDX-License-Identifier: GPL-2.0-or-later
# The fuzz target of the schema of a level (fuzz_schema.c): fuzz_schema (clang-fuzz) and fuzz.schema.smoke (every
# preset) over fuzz/corpus/schema/seeds.txt. tools/check.py gives fuzz_schema the dictionary fuzz/dict/schema.txt.
kpnp_add_fuzz(NAME schema SOURCES fuzz_schema.c CORPUS corpus/schema/seeds.txt LABELS schema)
