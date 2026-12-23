# SPDX-License-Identifier: GPL-2.0-or-later
# unit.rowpack: the packed row (codec/kpnp_rowpack.h) on the classes of a classic level (white-box).
kpnp_add_test(NAME unit.rowpack SOURCES unit/test_rowpack.c support/kpnp_test_classic.c LABELS "unit;rowpack"
	INTERNAL LINK kpnp_test_refmodel)
target_include_directories(t_unit_rowpack PRIVATE "${PROJECT_SOURCE_DIR}/tests/api")
