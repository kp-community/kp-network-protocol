# SPDX-License-Identifier: GPL-2.0-or-later
# unit.session_files: the files area of a session (white-box): a client's table, offers, fetches (in-band, over HTTP,
# resumed) and ends, and a server's judgement of a FILEREQ, its asks and its FILEDATA, through a pair of sessions
# joined in memory.
kpnp_add_test(NAME unit.session_files SOURCES unit/test_session_files.c support/kpnp_test_session_pair.c
	support/kpnp_test_files.c LABELS "unit;session;files" INTERNAL)
