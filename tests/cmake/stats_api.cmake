# SPDX-License-Identifier: GPL-2.0-or-later
# api.stats: the statistics and diagnostics of kpnp/diag.h and kpnp/kpnp.h; it fills a struct with the library's own
# helper, which the library does not export, and pulls statistics from real endpoints (the adapters' sources here,
# since the test links the library's objects).
kpnp_add_header_check(HEADER kpnp/diag.h)
kpnp_add_test(NAME api.stats SOURCES api/test_stats_api.c api/api_real.c support/kpnp_malloc_alloc.c
	support/kpnp_test_random.c LABELS "unit;api" INTERNAL)
target_include_directories(t_api_stats PRIVATE "${PROJECT_SOURCE_DIR}/tests/api")
# tools.diag_table: every requirement the diagnostic table names exists and is active.
kpnp_add_py_test(NAME tools.diag_table SCRIPT unit/diag_table.py
	ARGS "${PROJECT_SOURCE_DIR}/src/base/kpnp_diag.c" "${PROJECT_SOURCE_DIR}/include/kpnp/diag.h"
	"${PROJECT_SOURCE_DIR}/tests/data/rfc-requirements.json" LABELS "tools")
