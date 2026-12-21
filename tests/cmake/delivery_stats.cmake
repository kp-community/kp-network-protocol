# SPDX-License-Identifier: GPL-2.0-or-later
# unit.delivery_stats: connection statistics and diagnostic events (white-box).
# vectors.dtestee_stats: kpnp-dtestee stats op (error before open and post-traffic counters).
kpnp_add_test(NAME unit.delivery_stats SOURCES unit/test_delivery_stats.c support/kpnp_test_dgram.c
	LABELS "unit;delivery" INTERNAL)
kpnp_add_py_test(NAME vectors.dtestee_stats SCRIPT "${PROJECT_SOURCE_DIR}/tests/vectors/test_dtestee_stats.py"
	ARGS "$<TARGET_FILE:kpnp-dtestee>" LABELS "vectors;delivery" TIMEOUT 60)
