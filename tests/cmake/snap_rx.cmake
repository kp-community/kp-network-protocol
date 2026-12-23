# SPDX-License-Identifier: GPL-2.0-or-later
# unit.session_snap_rx: the snapshots a client's session reads (white-box), through a pair of sessions joined in
# memory, against the reference model; a classic world's snapshots written by the encoder fixture of the tests.
# unit.client_snap: the client's snapshot event, read and acknowledgement through its public calls, the server
# played by hand (client_harness.h).
kpnp_add_test(NAME unit.session_snap_rx SOURCES unit/test_session_snap_rx.c support/kpnp_test_session_pair.c
	support/kpnp_test_snapenc.c support/kpnp_test_classic.c support/kpnp_test_alloc.c support/kpnp_alloc_source.c
	LABELS "unit;session;snapdec" INTERNAL LINK kpnp_test_a2 kpnp_test_refmodel)
target_include_directories(t_unit_session_snap_rx PRIVATE "${PROJECT_SOURCE_DIR}/tests/api"
	"${PROJECT_SOURCE_DIR}/fuzz")
# kpnp_test_snapenc.c's dump helper opens a file with the standard fopen, which the Windows C library marks deprecated
target_compile_definitions(t_unit_session_snap_rx PRIVATE _CRT_SECURE_NO_WARNINGS)
set_tests_properties(unit.session_snap_rx PROPERTIES TIMEOUT 300)
kpnp_add_test(NAME unit.client_snap SOURCES unit/test_client_snap.c unit/client_harness.c unit/server_harness.c
	support/kpnp_test_dgram.c support/kpnp_test_alloc.c support/kpnp_test_random.c support/kpnp_test_sweep.c
	support/kpnp_test_check.c support/kpnp_alloc_source.c LABELS "unit;client;snapdec" INTERNAL)
