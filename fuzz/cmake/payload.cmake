# SPDX-License-Identifier: GPL-2.0-or-later
# The fuzz target of the bodies of SNAP, EVENT, INPUT and CEVENT (fuzz_payload.c) over the classes of Appendix A.2:
# fuzz_payload (clang-fuzz) and fuzz.payload.smoke (every preset) over fuzz/corpus/payload/seeds.txt.
# tools/check.py gives fuzz_payload the dictionary fuzz/dict/payload.txt.
kpnp_add_fuzz(NAME payload SOURCES fuzz_payload.c ../tests/support/kpnp_test_a2.c CORPUS corpus/payload/seeds.txt
	LABELS payload)
