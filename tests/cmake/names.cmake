# SPDX-License-Identifier: GPL-2.0-or-later
kpnp_add_test(NAME unit.names SOURCES unit/test_names.c LABELS "unit;names" INTERNAL)
# py.names_cross: the parsers through names_cli against Python regular expressions written from the grammars.
kpnp_add_test_tool(NAME names_cli SOURCES tools/names_cli.c)
kpnp_add_py_test(NAME py.names_cross SCRIPT unit/names_cross.py ARGS "$<TARGET_FILE:names_cli>" LABELS "unit;names")
