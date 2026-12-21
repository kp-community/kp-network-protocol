# SPDX-License-Identifier: GPL-2.0-or-later
# The fuzz target of the reliable byte streams (fuzz_streams.c): fuzz_streams (clang-fuzz) and fuzz.streams.smoke
# (every preset) over fuzz/corpus/streams/seeds.txt.
kpnp_add_fuzz(NAME streams SOURCES fuzz_streams.c CORPUS corpus/streams/seeds.txt LABELS delivery)
