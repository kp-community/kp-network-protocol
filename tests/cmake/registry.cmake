# SPDX-License-Identifier: GPL-2.0-or-later
kpnp_add_test(NAME unit.registry SOURCES unit/test_registry.c LABELS "unit;registry")
kpnp_add_header_check(HEADER kpnp/registry.h LABELS registry)

# py.registry_generated: tools/gen_registry.py, run into a temporary folder, writes what
# src/base/kpnp_registry_tables.h holds.
kpnp_add_py_test(NAME py.registry_generated SCRIPT unit/registry_generated.py
	ARGS "${PROJECT_SOURCE_DIR}" LABELS "registry")
# py.registry_rfc: the tables file agrees with the tables read from the specification's own text.
kpnp_add_py_test(NAME py.registry_rfc SCRIPT unit/registry_rfc.py
	ARGS "${PROJECT_SOURCE_DIR}/rfcs/kp-rfc-0003-kingpin-network-protocol.txt"
	"${PROJECT_SOURCE_DIR}/tests/data/rfc-tables.json" LABELS "registry")
# py.registry_rfc_bounds: the parser of py.registry_rfc reads each form of a parameter's bounds.
kpnp_add_py_test(NAME py.registry_rfc_bounds SCRIPT unit/registry_rfc.py ARGS "--self-test" LABELS "registry")
target_include_directories(t_unit_registry PRIVATE "${PROJECT_SOURCE_DIR}/src")
