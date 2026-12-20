# SPDX-License-Identifier: GPL-2.0-or-later
# The fuzz target of the framing of a stream run (fuzz_stream.c): fuzz_stream (clang-fuzz) and fuzz.stream.smoke
# (every preset) over fuzz/corpus/stream/seeds.txt.
kpnp_add_fuzz(NAME stream SOURCES fuzz_stream.c CORPUS corpus/stream/seeds.txt LABELS framing)
