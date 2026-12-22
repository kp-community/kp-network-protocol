# SPDX-License-Identifier: GPL-2.0-or-later
# The delivery simulator (tests/sim, kpnp-sim):
#   kpnp_simbase    what the delivery and endpoint simulators share: the clock, the links, the datagram reader, the
#                   trace and its hash, the files, the words of a scenario file, the hash line, the statistics by name
#   kpnp_simcore    the delivery simulator without its command line: the oracles, the scenario reader, the expect
#                   lines and the world that joins two delivery objects
#   kpnp-sim        the command line: kpnp-sim run <scenario> [--trace <file>] [--update-hash]
#   unit.simlink    the simulator's own parts: the link, the clock, the trace, and each oracle on a planted breach
#   sim.<name>      one test per scenario file of tests/sim/scenarios (found by glob), labelled sim; a scenario that
#                   says "long: yes" is labelled sim;slow and registered only where KPNP_SIM_LONG is ON. A scenario
#                   that finds the delivery object not built yet exits 77, which ctest reports as skipped.
option(KPNP_SIM_LONG "Register the long simulator scenarios" OFF)

add_library(kpnp_simbase STATIC
	sim/sim_clock.c sim/sim_dg.c sim/sim_file.c sim/sim_hashline.c sim/sim_link.c sim/sim_stat.c sim/sim_text.c
	sim/sim_trace.c)
target_link_libraries(kpnp_simbase PUBLIC kpnp_internal)
target_include_directories(kpnp_simbase PUBLIC "${PROJECT_SOURCE_DIR}/tests/sim" "${PROJECT_SOURCE_DIR}/tests/support")
kpnp_target_flags(kpnp_simbase)
if(MSVC OR CMAKE_C_SIMULATE_ID STREQUAL "MSVC")
	# standard C file I/O in sim_file.c; MSVC's C library deprecates it in favour of the optional Annex K
	target_compile_definitions(kpnp_simbase PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()

add_library(kpnp_simcore STATIC sim/sim_expect.c sim/sim_oracle.c sim/sim_scenario.c sim/sim_world.c)
target_link_libraries(kpnp_simcore PUBLIC kpnp_simbase)
kpnp_target_flags(kpnp_simcore)

kpnp_add_test(NAME unit.simlink SOURCES unit/test_simlink.c LABELS "unit;sim" INTERNAL LINK kpnp_simcore)

kpnp_add_test_tool(NAME kpnp-sim SOURCES sim/kpnp_sim.c)
target_link_libraries(kpnp-sim PRIVATE kpnp_simcore)

file(GLOB kpnp_sim_scenarios CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/tests/sim/scenarios/*.txt")
foreach(scenario IN LISTS kpnp_sim_scenarios)
	get_filename_component(stem "${scenario}" NAME_WE)
	file(STRINGS "${scenario}" long_line REGEX "^long:[ \t]*yes")
	if(long_line AND NOT KPNP_SIM_LONG)
		continue()
	endif()
	string(REPLACE "-" "_" test_id "${stem}")
	add_test(NAME sim.${test_id} COMMAND kpnp-sim run "${scenario}")
	if(long_line)
		set_tests_properties(sim.${test_id} PROPERTIES LABELS "sim;slow" TIMEOUT 900 SKIP_RETURN_CODE 77)
	else()
		set_tests_properties(sim.${test_id} PROPERTIES LABELS "sim" TIMEOUT 120 SKIP_RETURN_CODE 77)
	endif()
endforeach()
