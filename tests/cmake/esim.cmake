# SPDX-License-Identifier: GPL-2.0-or-later
# The endpoint simulator (tests/sim/endpoint, kpnp-esim): a real server, real clients and protocol 32 peers over the
# virtual links and clock the delivery simulator also uses (kpnp_simbase), with its trace and hash.
#   kpnp-esim       the command line: kpnp-esim run <scenario> [--trace <file>] [--update-hash]
#   esim.<name>     one test per scenario file of tests/sim/endpoint/scenarios (found by glob), labelled esim
#                   and run on every preset: a hash the same everywhere shows that the server visits its slots in a
#                   fixed order, never in address order
kpnp_add_test_tool(NAME kpnp-esim SOURCES
	sim/endpoint/kpnp_esim.c sim/endpoint/esim_client.c sim/endpoint/esim_oracle.c sim/endpoint/esim_p32.c
	sim/endpoint/esim_scenario.c sim/endpoint/esim_server.c sim/endpoint/esim_step.c sim/endpoint/esim_world.c
	support/kpnp_test_alloc.c support/kpnp_test_random.c)
target_link_libraries(kpnp-esim PRIVATE kpnp_simbase)
target_include_directories(kpnp-esim PRIVATE "${PROJECT_SOURCE_DIR}/tests/sim/endpoint")

file(GLOB kpnp_esim_scenarios CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/tests/sim/endpoint/scenarios/*.txt")
foreach(scenario IN LISTS kpnp_esim_scenarios)
	get_filename_component(stem "${scenario}" NAME_WE)
	string(REPLACE "-" "_" test_id "${stem}")
	add_test(NAME esim.${test_id} COMMAND kpnp-esim run "${scenario}")
	set_tests_properties(esim.${test_id} PROPERTIES LABELS "esim" TIMEOUT 120)
endforeach()
