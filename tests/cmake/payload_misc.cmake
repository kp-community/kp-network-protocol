# SPDX-License-Identifier: GPL-2.0-or-later
kpnp_add_test(NAME unit.payload_misc SOURCES unit/test_payload_misc.c LABELS "unit;payload")
target_include_directories(t_unit_payload_misc PRIVATE "${PROJECT_SOURCE_DIR}/src")
