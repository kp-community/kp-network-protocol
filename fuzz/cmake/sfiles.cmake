# SPDX-License-Identifier: GPL-2.0-or-later
# The fuzz target of the session's files area (fuzz_sfiles.c): a client and a server session joined in memory, the
# server given a table, both driven through fuzzed answers, steps, bytes and FILEREQ and FILEDATA messages.
# fuzz_sfiles (clang-fuzz) and fuzz.sfiles.smoke (every preset) over fuzz/corpus/sfiles/seeds.txt; tools/check.py
# gives fuzz_sfiles the dictionary fuzz/dict/sfiles.txt.
kpnp_add_fuzz(NAME sfiles SOURCES fuzz_sfiles.c ../tests/support/kpnp_test_session_pair.c
	../tests/support/kpnp_test_files.c CORPUS corpus/sfiles/seeds.txt LABELS sfiles)
