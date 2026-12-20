# SPDX-License-Identifier: GPL-2.0-or-later
# The fuzz target of the datagram header and framing (fuzz_datagram.c): fuzz_datagram (clang-fuzz) and
# fuzz.datagram.smoke (every preset) over fuzz/corpus/datagram/seeds.txt.
kpnp_add_fuzz(NAME datagram SOURCES fuzz_datagram.c CORPUS corpus/datagram/seeds.txt LABELS framing)
