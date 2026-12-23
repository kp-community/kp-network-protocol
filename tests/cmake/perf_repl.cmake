# SPDX-License-Identifier: GPL-2.0-or-later
# perf.tick_pages: the server's tick store sized by kpnp_server_tick at 64 connections under the default budget, the
# store read white-box (label perf).
# perf.client_pool: a client's snapshot decoder fed the encoder's parts on a long level and at 8192 entity numbers,
# its pool budget derived as a client endpoint derives it (label perf).
# snap_clock: the wall-clock time of the encoder's tick at 64 clients; a tool run by hand, never a test.
set(KPNP_PERF_REPL_FIXTURE support/kpnp_test_snapenc.c support/kpnp_test_classic.c support/kpnp_test_alloc.c
	support/kpnp_alloc_source.c)
kpnp_add_test(NAME perf.tick_pages SOURCES perf/test_tick_pages.c unit/server_harness.c support/kpnp_test_dgram.c
	support/kpnp_test_alloc.c support/kpnp_test_random.c support/kpnp_alloc_source.c support/kpnp_test_classic.c
	LABELS "perf;server;tick" INTERNAL LINK kpnp_test_refmodel)
target_include_directories(t_perf_tick_pages PRIVATE "${PROJECT_SOURCE_DIR}/tests/api"
	"${PROJECT_SOURCE_DIR}/tests/unit")
kpnp_add_test(NAME perf.client_pool SOURCES perf/test_client_pool.c ${KPNP_PERF_REPL_FIXTURE} LABELS "perf;snapdec"
	INTERNAL LINK kpnp_test_refmodel)
target_include_directories(t_perf_client_pool PRIVATE "${PROJECT_SOURCE_DIR}/tests/api")
target_compile_definitions(t_perf_client_pool PRIVATE _CRT_SECURE_NO_WARNINGS)
set_tests_properties(perf.client_pool PROPERTIES TIMEOUT 300)
kpnp_add_test_tool(NAME snap_clock SOURCES perf/snap_clock.c ${KPNP_PERF_REPL_FIXTURE})
target_link_libraries(snap_clock PRIVATE kpnp_test_refmodel)
target_include_directories(snap_clock PRIVATE "${PROJECT_SOURCE_DIR}/tests/api")
target_compile_definitions(snap_clock PRIVATE _CRT_SECURE_NO_WARNINGS)
