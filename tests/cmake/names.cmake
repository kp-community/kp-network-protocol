# SPDX-License-Identifier: GPL-2.0-or-later
kpnp_add_test(NAME unit.names SOURCES unit/test_names.c LABELS "unit;names" INTERNAL)
# py.names_cross: the parsers through names_cli against Python regular expressions written from the grammars.
add_executable(names_cli tools/names_cli.c)
target_link_libraries(names_cli PRIVATE kpnp_internal)
target_include_directories(names_cli PRIVATE "${PROJECT_SOURCE_DIR}/tests/support")
set_target_properties(names_cli PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin")
kpnp_target_flags(names_cli)
kpnp_add_py_test(NAME py.names_cross SCRIPT unit/names_cross.py ARGS "$<TARGET_FILE:names_cli>" LABELS "unit;names")
