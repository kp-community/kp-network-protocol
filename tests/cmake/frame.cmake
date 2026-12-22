# SPDX-License-Identifier: GPL-2.0-or-later
kpnp_add_test(NAME unit.frame INTERNAL SOURCES unit/test_frame.c LABELS "unit;framing")
target_include_directories(t_unit_frame PRIVATE "${PROJECT_SOURCE_DIR}/src")
