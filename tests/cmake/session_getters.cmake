# SPDX-License-Identifier: GPL-2.0-or-later
# unit.session_getters: what a client's session gives of its current level, its schema and its manifest, and of the
# server's PARAM values, on a pair joined in memory (white-box).
kpnp_add_test(NAME unit.session_getters SOURCES unit/test_session_getters.c support/kpnp_test_session_pair.c
	LABELS "unit;session" INTERNAL)
