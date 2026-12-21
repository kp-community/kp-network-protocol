# SPDX-License-Identifier: GPL-2.0-or-later
# The fuzz target of the acknowledgement window (fuzz_ackwin.c): fuzz_ackwin (clang-fuzz) and fuzz.ackwin.smoke
# (every preset) over fuzz/corpus/ackwin/seeds.txt.
kpnp_add_fuzz(NAME ackwin SOURCES fuzz_ackwin.c CORPUS corpus/ackwin/seeds.txt LABELS delivery)
