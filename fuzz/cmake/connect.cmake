# SPDX-License-Identifier: GPL-2.0-or-later
# The fuzz target of the negotiation text (fuzz_connect.c): fuzz_connect (clang-fuzz) and fuzz.connect.smoke (every
# preset) over fuzz/corpus/connect/seeds.txt. tools/check.py gives fuzz_connect the dictionary fuzz/dict/connect.txt.
kpnp_add_fuzz(NAME connect SOURCES fuzz_connect.c CORPUS corpus/connect/seeds.txt LABELS negotiate)
