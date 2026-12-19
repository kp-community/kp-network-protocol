# SPDX-License-Identifier: GPL-2.0-or-later
kpnp_add_test(NAME unit.types SOURCES unit/test_types.c LABELS "unit;types")
kpnp_add_header_check(HEADER kpnp/types.h)
foreach(nc IN ITEMS snap_as_seq time_as_dur time_plus_time cstr_as_name int_as_tick seq16_to_seq span_as_mspan
		class_as_table entity_eq_op)
	kpnp_add_nocompile(NAME ${nc} SOURCE nocompile/nc_${nc}.c LABELS "nocompile;types")
endforeach()
