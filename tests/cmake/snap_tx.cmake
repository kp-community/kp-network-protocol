# SPDX-License-Identifier: GPL-2.0-or-later
# unit.session_snap_tx: the snap_tx area of a server's session (white-box), through a pair of sessions joined in
# memory and the encoder fixture's store, encoder and classes (kpnp_test_snapenc.h).
# unit.server_snap: kpnp_server_snapshot and kpnp_server_snapshot_due on a real server with a client played by hand,
# against the reference model; it dumps a chain of snapshots into <build>/xcodec/repl for xcodec.repl.
kpnp_add_test(NAME unit.session_snap_tx SOURCES unit/test_session_snap_tx.c support/kpnp_test_session_pair.c
	support/kpnp_test_snapenc.c support/kpnp_test_classic.c support/kpnp_test_alloc.c support/kpnp_alloc_source.c
	LABELS "unit;session" INTERNAL LINK kpnp_test_refmodel)
target_include_directories(t_unit_session_snap_tx PRIVATE "${PROJECT_SOURCE_DIR}/tests/api")
target_compile_definitions(t_unit_session_snap_tx PRIVATE _CRT_SECURE_NO_WARNINGS)
file(MAKE_DIRECTORY "${PROJECT_BINARY_DIR}/xcodec/repl")
kpnp_add_test(NAME unit.server_snap SOURCES unit/test_server_snap.c unit/server_harness.c support/kpnp_test_dgram.c
	support/kpnp_test_alloc.c support/kpnp_test_random.c support/kpnp_test_check.c LABELS "unit;server;snap"
	INTERNAL LINK kpnp_test_refmodel)
# the dump opens its file with the standard fopen, which the Windows C library marks deprecated
target_compile_definitions(t_unit_server_snap PRIVATE KPNP_SNAP_TX_DUMP_DIR="${PROJECT_BINARY_DIR}/xcodec/repl"
	_CRT_SECURE_NO_WARNINGS)
set_tests_properties(unit.server_snap PROPERTIES FIXTURES_SETUP "kpnp_junit;kpnp_repl_bodies")
