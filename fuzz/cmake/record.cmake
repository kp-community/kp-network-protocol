# SPDX-License-Identifier: GPL-2.0-or-later
# The fuzz target of the records (fuzz_record.c): an entity, player, event, client event, command or baseline record
# over the classes of Appendix A.2. fuzz_record (clang-fuzz) and fuzz.record.smoke (every preset) over
# fuzz/corpus/record/seeds.txt. tools/check.py gives fuzz_record the dictionary fuzz/dict/record.txt.
kpnp_add_fuzz(NAME record SOURCES fuzz_record.c ../tests/support/kpnp_test_a2.c CORPUS corpus/record/seeds.txt
	LABELS record)
