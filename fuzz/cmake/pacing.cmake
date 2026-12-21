# SPDX-License-Identifier: GPL-2.0-or-later
# The fuzz target of size and rate pacing (fuzz_pacing.c): fuzz_pacing (clang-fuzz) and fuzz.pacing.smoke
# (every preset) over fuzz/corpus/pacing/seeds.txt.
kpnp_add_fuzz(NAME pacing SOURCES fuzz_pacing.c CORPUS corpus/pacing/seeds.txt LABELS delivery)
