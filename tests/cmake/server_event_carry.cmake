# SPDX-License-Identifier: GPL-2.0-or-later
# unit.server_event_carry: the "event" a server gives a client sent fewer snapshots than ticks (16): a real server and
# real clients joined in memory on the classic level, the server's encoder read white-box for the events lost.
kpnp_add_test(NAME unit.server_event_carry SOURCES unit/test_server_event_carry.c unit/server_harness.c
	unit/client_harness.c support/kpnp_test_dgram.c support/kpnp_test_alloc.c support/kpnp_test_random.c
	support/kpnp_test_check.c support/kpnp_test_classic.c support/kpnp_alloc_source.c LABELS "unit;server" INTERNAL
	LINK kpnp_test_refmodel)
target_include_directories(t_unit_server_event_carry PRIVATE "${PROJECT_SOURCE_DIR}/tests/unit"
	"${PROJECT_SOURCE_DIR}/tests/api")
