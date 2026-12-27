# SPDX-License-Identifier: GPL-2.0-or-later
# The endpoint simulator (tests/sim/endpoint, kpnp-esim): a real server, real clients and protocol 32 peers over the
# virtual links and clock the delivery simulator also uses (kpnp_simbase), with its trace and hash; with "world:" a
# scenario replicates a seeded classic world (tests/support/kpnp_test_classic.h) and judges every snapshot.
#   kpnp-esim       the command line: kpnp-esim run <scenario> [--trace <file>] [--update-hash]
#   esim.<name>     one test per scenario file of tests/sim/endpoint/scenarios (found by glob), labelled esim
#                   and run on every preset: a hash the same everywhere shows that the server visits its slots in a
#                   fixed order, never in address order. A scenario that says "long: yes" is labelled esim;slow and
#                   registered only where KPNP_SIM_LONG is ON (sim.cmake). The scenarios repl-* write client 0's
#                   chain into <build>/xcodec/repl for xcodec.repl (xcodec_repl.cmake).
#   esim.<name>.due_only  a few of those scenarios (losses, a server's close, level changes) run with --due-only:
#                   only the connections the server's due list names are polled, with no probe of the others, and
#                   the hash must be the scenario's, which shows the list names every connection with work (5.5); they write
#                   no chain for xcodec.repl
#   esim.rqueue     the queue of snapshot events a frame client waits to read: its room, its order across the end
#                   of the ring, a room above the ring, an empty queue (test_esim_rqueue.c)
#   esim.fresh      the judge's rule of fresh fields, without the encoder: an entity that stays has its base's value,
#                   a new one the world's, a class change makes one new (test_esim_fresh.c)
kpnp_add_test_tool(NAME kpnp-esim SOURCES
	sim/endpoint/kpnp_esim.c sim/endpoint/esim_client.c sim/endpoint/esim_oracle.c sim/endpoint/esim_p32.c
	sim/endpoint/esim_repl.c sim/endpoint/esim_repl_dump.c sim/endpoint/esim_repl_end.c sim/endpoint/esim_rqueue.c
	sim/endpoint/esim_repl_judge.c sim/endpoint/esim_fresh.c sim/endpoint/esim_scenario.c
	sim/endpoint/esim_scenario_repl.c
	sim/endpoint/esim_server.c sim/endpoint/esim_step.c sim/endpoint/esim_world.c
	sim/endpoint/esim_lab.c sim/endpoint/esim_lab_mem.c sim/endpoint/esim_lab_work.c sim/endpoint/esim_lab_wire.c
	support/kpnp_test_alloc.c support/kpnp_test_classic.c support/kpnp_test_random.c
	support/kpnp_test_wake_oracle.c)
target_link_libraries(kpnp-esim PRIVATE kpnp_simbase kpnp_test_refmodel kpnp_lab)
target_include_directories(kpnp-esim PRIVATE "${PROJECT_SOURCE_DIR}/tests/sim/endpoint" "${PROJECT_SOURCE_DIR}/tests/api")
file(MAKE_DIRECTORY "${PROJECT_BINARY_DIR}/xcodec/repl")
# the dump opens its file with the standard fopen, which the Windows C library marks deprecated
target_compile_definitions(kpnp-esim PRIVATE KPNP_ESIM_DUMP_DIR="${PROJECT_BINARY_DIR}/xcodec/repl"
	_CRT_SECURE_NO_WARNINGS)

kpnp_add_test(NAME esim.rqueue SOURCES sim/endpoint/test_esim_rqueue.c sim/endpoint/esim_rqueue.c LABELS "esim")
kpnp_add_test(NAME esim.fresh SOURCES sim/endpoint/test_esim_fresh.c sim/endpoint/esim_fresh.c LABELS "esim")

# KPNP_ESIM_WAKE_ORACLE=<n> configures every esim.* test to compare the server's wake time and due list with a scan
# every n calls of the server (kpnp-esim run --wake-oracle <n>); 0, the default, leaves the comparison off. The hashes are
# the same either way.
set(KPNP_ESIM_WAKE_ORACLE 0 CACHE STRING "kpnp-esim run --wake-oracle <n> for the esim tests (0: off)")
set(kpnp_esim_oracle "")
if(NOT KPNP_ESIM_WAKE_ORACLE STREQUAL "0")
	set(kpnp_esim_oracle --wake-oracle ${KPNP_ESIM_WAKE_ORACLE})
endif()

file(GLOB kpnp_esim_scenarios CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/tests/sim/endpoint/scenarios/*.txt")
foreach(scenario IN LISTS kpnp_esim_scenarios)
	get_filename_component(stem "${scenario}" NAME_WE)
	file(STRINGS "${scenario}" long_line REGEX "^long:[ \t]*yes")
	if(long_line AND NOT KPNP_SIM_LONG)
		continue()
	endif()
	string(REPLACE "-" "_" test_id "${stem}")
	add_test(NAME esim.${test_id} COMMAND kpnp-esim run "${scenario}" ${kpnp_esim_oracle})
	if(long_line)
		set_tests_properties(esim.${test_id} PROPERTIES LABELS "esim;slow" TIMEOUT 900)
	else()
		set_tests_properties(esim.${test_id} PROPERTIES LABELS "esim" TIMEOUT 120)
	endif()
	# a scenario whose hash is pending fails by design: it does not hold up the tests that wait for the chains (read
	# at configure time, so a change of the scenario configures again)
	file(STRINGS "${scenario}" pending_line REGEX "^hash:[ \t]*pending")
	set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${scenario}")
	if(stem MATCHES "^repl-" AND NOT pending_line)
		set_tests_properties(esim.${test_id} PROPERTIES FIXTURES_SETUP kpnp_repl_bodies)
	endif()
endforeach()

foreach(stem IN ITEMS connect-loss-20 connect-server-close level-burst-8 repl-8-level repl-8-loss-50 repl-8-outage)
	string(REPLACE "-" "_" test_id "${stem}")
	add_test(NAME esim.${test_id}.due_only
		COMMAND kpnp-esim run "${PROJECT_SOURCE_DIR}/tests/sim/endpoint/scenarios/${stem}.txt" --due-only
			${kpnp_esim_oracle})
	set_tests_properties(esim.${test_id}.due_only PROPERTIES LABELS "esim" TIMEOUT 120)
endforeach()
