# SPDX-License-Identifier: GPL-2.0-or-later
# The fuzz target of a single delivery object (fuzz_delivery.c): fuzz_delivery (clang-fuzz) and
# fuzz.delivery.smoke (every preset) over fuzz/corpus/delivery/seeds.txt.
kpnp_add_fuzz(NAME delivery SOURCES fuzz_delivery.c CORPUS corpus/delivery/seeds.txt LABELS delivery)
