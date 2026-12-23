# SPDX-License-Identifier: GPL-2.0-or-later
# The fuzz target of the client's snapshot decoder (fuzz_snapdec.c) over the classes of Appendix A.2, judged by the
# reference model: fuzz_snapdec (clang-fuzz) and fuzz.snapdec.smoke (every preset) over
# fuzz/corpus/snapdec/seeds.txt. tools/check.py gives fuzz_snapdec the dictionary fuzz/dict/snapdec.txt.
kpnp_add_fuzz(NAME snapdec SOURCES fuzz_snapdec.c CORPUS corpus/snapdec/seeds.txt LABELS snapdec
	LINK kpnp_test_a2 kpnp_test_refmodel)
