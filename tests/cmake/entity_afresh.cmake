# SPDX-License-Identifier: GPL-2.0-or-later
# unit.entity_afresh: an entity's record afresh (kpnp_rows.afresh) through a real server and clients joined in memory
# (kpnp_test_repl), on a classic level whose old origin is fresh, and the tick store's marks read white-box.
kpnp_add_test(NAME unit.entity_afresh SOURCES unit/test_entity_afresh.c support/kpnp_test_repl.c unit/server_harness.c
	unit/client_harness.c support/kpnp_test_dgram.c support/kpnp_test_alloc.c support/kpnp_test_random.c
	support/kpnp_test_check.c support/kpnp_test_classic.c LABELS "unit;endpoint" INTERNAL LINK kpnp_test_refmodel)
target_include_directories(t_unit_entity_afresh PRIVATE "${PROJECT_SOURCE_DIR}/tests/unit"
	"${PROJECT_SOURCE_DIR}/tests/api")
# kpnp_test_repl.c's dump helper opens a file with the standard fopen, which the Windows C library marks deprecated
target_compile_definitions(t_unit_entity_afresh PRIVATE _CRT_SECURE_NO_WARNINGS)
