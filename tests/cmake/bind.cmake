# SPDX-License-Identifier: GPL-2.0-or-later
# unit.bind: bindings over compiled classes (src/codec/kpnp_bind.h) and the wide arithmetic under them.
kpnp_add_test(NAME unit.bind SOURCES unit/test_bind.c LABELS "unit;bind" INTERNAL LINK kpnp_test_a2)
# unit.wide: the arithmetic under the bindings.
kpnp_add_test(NAME unit.wide SOURCES unit/test_wide.c LABELS "unit;bind" INTERNAL)
# unit.bind_args: the server's declaration of a class gives kpnp_bind_compile's verdict over the shapes of the game
# (tests/api/game_shapes.h).
kpnp_add_test(NAME unit.bind_args SOURCES unit/test_bind_args.c support/kpnp_malloc_alloc.c
	support/kpnp_test_random.c LABELS "unit;bind" INTERNAL LINK kpnp_test_a2)
target_include_directories(t_unit_bind_args PRIVATE "${PROJECT_SOURCE_DIR}/tests/api")
# py.bind_cross: the integer bindings through bind_cli against Python integers written from kpnp/kpnp.h's rules.
kpnp_add_test_tool(NAME bind_cli SOURCES tools/bind_cli.c)
kpnp_add_py_test(NAME py.bind_cross SCRIPT unit/bind_cross.py ARGS "$<TARGET_FILE:bind_cli>" LABELS "unit;bind")
# unit.bind_float: float and degree members through kpnp_bind_compile, rows to wire and back.
kpnp_add_test(NAME unit.bind_float SOURCES unit/test_bind_float.c LABELS "unit;bind;conv" INTERNAL LINK kpnp_test_a2)
