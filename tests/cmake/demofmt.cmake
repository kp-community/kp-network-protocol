# SPDX-License-Identifier: GPL-2.0-or-later
# unit.demofmt: the demo container of Section 13, through kpnp/codec/demofmt.h.
kpnp_add_test(NAME unit.demofmt SOURCES unit/test_demofmt.c LABELS "unit;demofmt" INTERNAL LINK kpnp_test_a2)
target_include_directories(t_unit_demofmt PRIVATE "${PROJECT_SOURCE_DIR}/src")
