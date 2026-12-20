# SPDX-License-Identifier: GPL-2.0-or-later
# unit.conv: a field's wire value to and from a float member (codec/kpnp_conv.h).
kpnp_add_test(NAME unit.conv SOURCES unit/test_conv.c LABELS "unit;conv" INTERNAL)
# py.conv_cross: the same conversions through conv_cli against exact rational arithmetic.
kpnp_add_test_tool(NAME conv_cli SOURCES tools/conv_cli.c)
kpnp_add_py_test(NAME py.conv_cross SCRIPT unit/conv_cross.py ARGS "$<TARGET_FILE:conv_cli>" LABELS "unit;conv")
