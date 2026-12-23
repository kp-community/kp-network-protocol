# SPDX-License-Identifier: GPL-2.0-or-later
# unit.repl_sweep: a real server and client on the classic level through a life of replication
# (kpnp_test_repl.h), under the allocation sweep, and the allocator's calls on a running level.
kpnp_add_test(NAME unit.repl_sweep SOURCES unit/test_repl_sweep.c support/kpnp_test_repl.c unit/server_harness.c
	unit/client_harness.c support/kpnp_test_dgram.c support/kpnp_test_alloc.c support/kpnp_test_random.c
	support/kpnp_test_sweep.c support/kpnp_test_check.c support/kpnp_test_classic.c LABELS "unit;endpoint;sweep"
	INTERNAL LINK kpnp_test_refmodel)
target_include_directories(t_unit_repl_sweep PRIVATE "${PROJECT_SOURCE_DIR}/tests/unit"
	"${PROJECT_SOURCE_DIR}/tests/api")
# kpnp_test_repl.c's dump helper opens a file with the standard fopen, which the Windows C library marks deprecated
target_compile_definitions(t_unit_repl_sweep PRIVATE _CRT_SECURE_NO_WARNINGS)
