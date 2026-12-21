# SPDX-License-Identifier: GPL-2.0-or-later
# unit.session: the session of one connection (white-box), each side fed bodies built byte by byte, and the
# allocation sweep of its creation (the sweep's sources here, since a white-box test links the library's objects).
# unit.session_pair: a client and a server session joined in memory, through sign-on and a level change.
kpnp_add_test(NAME unit.session SOURCES unit/test_session.c support/kpnp_test_session_pair.c
	support/kpnp_test_sweep.c support/kpnp_test_alloc.c support/kpnp_alloc_source.c support/kpnp_test_check.c
	support/kpnp_test_random.c LABELS "unit;session" INTERNAL)
kpnp_add_test(NAME unit.session_pair SOURCES unit/test_session_pair.c support/kpnp_test_session_pair.c
	LABELS "unit;session" INTERNAL)
