# SPDX-License-Identifier: GPL-2.0-or-later
# unit.api_ext: the calls that send an extension's messages and the events that bring them, through the public
# interface alone, on a real server and a real client joined in memory.
kpnp_add_test(NAME unit.api_ext SOURCES api/test_api_ext.c unit/client_harness.c unit/server_harness.c
	unit/exchange_harness.c support/kpnp_test_dgram.c support/kpnp_test_alloc.c support/kpnp_test_random.c
	LABELS "unit;api")
target_include_directories(t_unit_api_ext PRIVATE "${PROJECT_SOURCE_DIR}/tests/unit")
