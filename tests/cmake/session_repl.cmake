# SPDX-License-Identifier: GPL-2.0-or-later
# unit.session_repl: the replication half of a session (white-box): its areas' hooks and seams, through a pair of
# sessions joined in memory.
kpnp_add_test(NAME unit.session_repl SOURCES unit/test_session_repl.c support/kpnp_test_session_pair.c
	LABELS "unit;session" INTERNAL)
