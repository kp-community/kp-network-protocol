# SPDX-License-Identifier: GPL-2.0-or-later
# The fuzz target of the session (fuzz_session.c): a client and a server session joined in memory, both driven
# through fuzzed messages and calls. fuzz_session (clang-fuzz) and fuzz.session.smoke (every preset) over
# fuzz/corpus/session/seeds.txt; tools/check.py gives fuzz_session the dictionary fuzz/dict/session.txt.
kpnp_add_fuzz(NAME session SOURCES fuzz_session.c ../tests/support/kpnp_test_session_pair.c
	CORPUS corpus/session/seeds.txt LABELS session)
