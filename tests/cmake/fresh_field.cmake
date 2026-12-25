# SPDX-License-Identifier: GPL-2.0-or-later
# unit.fresh_field: fresh fields through a real server and client joined in memory (kpnp_test_repl), on a classic
# level whose old origin is fresh, and a stray fresh value given to a client by a server played by hand.
kpnp_add_test(NAME unit.fresh_field SOURCES unit/test_fresh_field.c support/kpnp_test_repl.c unit/server_harness.c
	unit/client_harness.c support/kpnp_test_dgram.c support/kpnp_test_alloc.c support/kpnp_test_random.c
	support/kpnp_test_check.c support/kpnp_test_classic.c LABELS "unit;endpoint" INTERNAL LINK kpnp_test_refmodel)
target_include_directories(t_unit_fresh_field PRIVATE "${PROJECT_SOURCE_DIR}/tests/unit"
	"${PROJECT_SOURCE_DIR}/tests/api")
# kpnp_test_repl.c's dump helper opens a file with the standard fopen, which the Windows C library marks deprecated
target_compile_definitions(t_unit_fresh_field PRIVATE _CRT_SECURE_NO_WARNINGS)
