# SPDX-License-Identifier: GPL-2.0-or-later
# kpnp-peer (tests/peer): a KPNP server or client over UDP on 127.0.0.1, for the tests and for an engine's
# interoperability runs. A test program, outside the library's components.
#   The peer's own sources are object libraries given no src/ directory: they include only the public headers
#   of include/kpnp and the headers of tests/support, tests/sim, tests/peer and tests/perf/lab (the clock), and
#   that is the check of the rule. The test support that needs a private header (kpnp_test_files.c reads
#   src/base/kpnp_sha256.h; the library exports no SHA-256) is an object library of its own that has src/. The
#   program links kpnp_internal, so that it resolves every function on a preset that hides symbols of the shared
#   library.
#   peer.usage      the program run with no arguments prints its usage and exits with status 2
#   peer.loop       the sockets and the relay: datagrams through a relay with link profiles on 127.0.0.1, and the
#                   refusal of any other address (slow: it runs on the clock and in a serial slot)
if(WIN32)
	set(kpnp_peer_udp peer/peer_udp_win32.c)
	set(kpnp_peer_random support/kpnp_os_random_win32.c)
	set(kpnp_peer_clock perf/lab/lab_clock_win32.c)
else()
	set(kpnp_peer_udp peer/peer_udp_posix.c)
	set(kpnp_peer_random support/kpnp_os_random_posix.c)
	set(kpnp_peer_clock perf/lab/lab_clock_posix.c)
endif()
set(kpnp_peer_includes
	"${PROJECT_SOURCE_DIR}/include"
	"${PROJECT_SOURCE_DIR}/tests/peer"
	"${PROJECT_SOURCE_DIR}/tests/sim"
	"${PROJECT_SOURCE_DIR}/tests/support"
	"${PROJECT_SOURCE_DIR}/tests/perf/lab")

# the sockets, the relay, the link and the clock: what peer.loop shares with the program
add_library(kpnp_peer_net OBJECT peer/peer_relay.c sim/sim_link.c ${kpnp_peer_clock} ${kpnp_peer_udp})
target_include_directories(kpnp_peer_net PRIVATE ${kpnp_peer_includes})
kpnp_target_flags(kpnp_peer_net)

add_library(kpnp_peer_obj OBJECT
	peer/peer_main.c peer/peer_log.c peer/peer_links.c peer/peer_server.c peer/peer_client.c
	peer/peer_pair.c peer/peer_judge.c peer/peer_classes.c
	support/kpnp_malloc_alloc.c support/kpnp_os_random.c support/kpnp_test_oob.c ${kpnp_peer_random})
target_include_directories(kpnp_peer_obj PRIVATE ${kpnp_peer_includes})
if(WIN32)
	# peer_log.c and the roles open files with fopen
	target_compile_definitions(kpnp_peer_obj PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
kpnp_target_flags(kpnp_peer_obj)
if(WIN32)
	# rand_s needs this before <stdlib.h>
	set_source_files_properties(support/kpnp_os_random_win32.c PROPERTIES COMPILE_DEFINITIONS _CRT_RAND_S)
endif()

add_library(kpnp_peer_files OBJECT support/kpnp_test_files.c)
target_link_libraries(kpnp_peer_files PRIVATE kpnp_internal)
target_include_directories(kpnp_peer_files PRIVATE "${PROJECT_SOURCE_DIR}/tests/support")
kpnp_target_flags(kpnp_peer_files)

add_executable(kpnp-peer $<TARGET_OBJECTS:kpnp_peer_net> $<TARGET_OBJECTS:kpnp_peer_obj>
	$<TARGET_OBJECTS:kpnp_peer_files>)
target_link_libraries(kpnp-peer PRIVATE kpnp_internal)
if(WIN32)
	target_link_libraries(kpnp-peer PRIVATE ws2_32)
endif()
set_target_properties(kpnp-peer PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin")
kpnp_target_flags(kpnp-peer)

kpnp_add_py_test(NAME peer.usage SCRIPT peer/check_usage.py ARGS "$<TARGET_FILE:kpnp-peer>" LABELS peer)

kpnp_add_test(NAME peer.loop SOURCES peer/test_peer_loop.c LABELS "peer;slow")
target_sources(t_peer_loop PRIVATE $<TARGET_OBJECTS:kpnp_peer_net>)
target_include_directories(t_peer_loop PRIVATE ${kpnp_peer_includes})
if(WIN32)
	target_link_libraries(t_peer_loop PRIVATE ws2_32)
endif()
set_tests_properties(peer.loop PROPERTIES RUN_SERIAL TRUE TIMEOUT 120)
