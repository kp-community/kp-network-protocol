# SPDX-License-Identifier: GPL-2.0-or-later
# unit.demo_rec: the client's recording of its connection (13; endpoint/kpnp_client_demo.c), white-box: a hand-played
# server for the records of known datagrams, the pump's tap, take and the ends, and a real server and client joined in
# memory (kpnp_test_repl) for the SNAP parts and the file played into a second client. It compiles the demo writer
# (support/kpnp_test_demo.c) itself rather than linking kpnp_test_demo, which links the public library: on a shared
# preset that is the DLL, whose import library defines again what kpnp_internal does.
# unit.schema_decl: a schema's declarations as the set a writer reads (sm/kpnp_schema.h), white-box.
kpnp_add_test(NAME unit.demo_rec SOURCES unit/test_demo_rec.c support/kpnp_test_repl.c unit/server_harness.c
	unit/client_harness.c support/kpnp_test_dgram.c support/kpnp_test_alloc.c support/kpnp_test_random.c
	support/kpnp_test_check.c support/kpnp_test_classic.c support/kpnp_test_demo.c LABELS "unit;demo;endpoint"
	INTERNAL LINK kpnp_test_refmodel)
target_include_directories(t_unit_demo_rec PRIVATE "${PROJECT_SOURCE_DIR}/tests/unit" "${PROJECT_SOURCE_DIR}/tests/api"
	"${PROJECT_SOURCE_DIR}/fuzz")
# the dump helper of kpnp_test_repl opens a file with the standard fopen, which the Windows C library marks deprecated
target_compile_definitions(t_unit_demo_rec PRIVATE _CRT_SECURE_NO_WARNINGS)
kpnp_add_test(NAME unit.schema_decl SOURCES unit/test_schema_decl.c LABELS "unit;schema" INTERNAL)
