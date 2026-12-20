# SPDX-License-Identifier: GPL-2.0-or-later
# unit.fields: one value of one field by form and encoding (codec/kpnp_fields.h).
kpnp_add_test(NAME unit.fields SOURCES unit/test_fields.c LABELS "unit;fields" INTERNAL LINK kpnp_test_a2)
# py.fields_cross: the form 0 arithmetic through fields_cli against Python integers.
kpnp_add_test_tool(NAME fields_cli SOURCES tools/fields_cli.c)
kpnp_add_py_test(NAME py.fields_cross SCRIPT unit/fields_cross.py ARGS "$<TARGET_FILE:fields_cli>" LABELS "unit;fields")
