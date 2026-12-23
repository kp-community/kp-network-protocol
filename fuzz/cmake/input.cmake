# SPDX-License-Identifier: GPL-2.0-or-later
# The fuzz target of movement commands (fuzz_input.c): an INPUT body after its serial, over A.2's "kp.usercmd",
# against a model of Section 10. fuzz_input (clang-fuzz) and fuzz.input.smoke (every preset) over
# fuzz/corpus/input/seeds.txt. tools/check.py gives fuzz_input the dictionary fuzz/dict/input.txt.
kpnp_add_fuzz(NAME input SOURCES fuzz_input.c ../tests/support/kpnp_test_a2.c CORPUS corpus/input/seeds.txt
	LABELS input)
