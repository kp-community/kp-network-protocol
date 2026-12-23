# SPDX-License-Identifier: GPL-2.0-or-later
# The fuzz target of the events area of a session (fuzz_events.c): a client's EVENT and a server's CEVENT after
# their serial, over a mod's event and client event classes, against a model of 9.1 and 9.5 and the server's
# allowance. fuzz_events (clang-fuzz) and fuzz.events.smoke (every preset) over fuzz/corpus/events/seeds.txt.
# tools/check.py gives fuzz_events the dictionary fuzz/dict/events.txt.
kpnp_add_fuzz(NAME events SOURCES fuzz_events.c ../tests/support/kpnp_test_session_pair.c
	../tests/support/kpnp_test_a2.c CORPUS corpus/events/seeds.txt LABELS events)
