# SPDX-License-Identifier: GPL-2.0-or-later
# unit.ext_messages: the messages of an extension's block, both ways, on a real server and a real client joined in
# memory and on each with the other side played by hand (public calls only).
kpnp_add_test(NAME unit.ext_messages SOURCES unit/test_ext_messages.c unit/client_harness.c unit/server_harness.c
	unit/exchange_harness.c support/kpnp_test_dgram.c support/kpnp_test_alloc.c support/kpnp_test_random.c
	LABELS "unit;server;client")
target_include_directories(t_unit_ext_messages PRIVATE "${PROJECT_SOURCE_DIR}/tests/unit")
