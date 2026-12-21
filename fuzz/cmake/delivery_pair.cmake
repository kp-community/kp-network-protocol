# SPDX-License-Identifier: GPL-2.0-or-later
# The fuzz target of a delivery pair over a fuzzed link (fuzz_delivery_pair.c): fuzz_delivery_pair (clang-fuzz)
# and fuzz.delivery_pair.smoke (every preset) over fuzz/corpus/delivery_pair/seeds.txt.
kpnp_add_fuzz(NAME delivery_pair SOURCES fuzz_delivery_pair.c CORPUS corpus/delivery_pair/seeds.txt LABELS delivery)
