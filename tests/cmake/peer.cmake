# SPDX-License-Identifier: GPL-2.0-or-later
# kpnp-peer (tests/peer): a KPNP server or client over UDP on 127.0.0.1, for the tests and for an engine's
# interoperability runs. A test program, outside the library's components.
#   The peer's own sources are an object library given no src/ directory: they include only the public headers
#   of include/kpnp and the headers of tests/support, tests/sim and tests/peer, and that is the check of the rule.
#   The test support that needs a private header (kpnp_test_files.c reads src/base/kpnp_sha256.h; the library
#   exports no SHA-256) is an object library of its own that has src/. The program links kpnp_internal, so that
#   it resolves every function on a preset that hides symbols of the shared library.
#   peer.usage      the program run with no arguments prints its usage and exits with status 2
if(WIN32)
	set(kpnp_peer_udp peer/peer_udp_win32.c support/kpnp_os_random_win32.c)
else()
	set(kpnp_peer_udp peer/peer_udp_posix.c support/kpnp_os_random_posix.c)
endif()
add_library(kpnp_peer_obj OBJECT
	peer/peer_main.c peer/peer_log.c peer/peer_relay.c peer/peer_links.c peer/peer_server.c peer/peer_client.c
	peer/peer_pair.c peer/peer_judge.c ${kpnp_peer_udp}
	sim/sim_link.c support/kpnp_malloc_alloc.c support/kpnp_os_random.c)
target_include_directories(kpnp_peer_obj PRIVATE
	"${PROJECT_SOURCE_DIR}/include"
	"${PROJECT_SOURCE_DIR}/tests/peer"
	"${PROJECT_SOURCE_DIR}/tests/sim"
	"${PROJECT_SOURCE_DIR}/tests/support")
kpnp_target_flags(kpnp_peer_obj)
if(WIN32)
	# rand_s needs this before <stdlib.h>
	set_source_files_properties(support/kpnp_os_random_win32.c PROPERTIES COMPILE_DEFINITIONS _CRT_RAND_S)
endif()

add_library(kpnp_peer_files OBJECT support/kpnp_test_files.c)
target_link_libraries(kpnp_peer_files PRIVATE kpnp_internal)
target_include_directories(kpnp_peer_files PRIVATE "${PROJECT_SOURCE_DIR}/tests/support")
kpnp_target_flags(kpnp_peer_files)

add_executable(kpnp-peer $<TARGET_OBJECTS:kpnp_peer_obj> $<TARGET_OBJECTS:kpnp_peer_files>)
target_link_libraries(kpnp-peer PRIVATE kpnp_internal)
if(WIN32)
	target_link_libraries(kpnp-peer PRIVATE ws2_32)
endif()
set_target_properties(kpnp-peer PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin")
kpnp_target_flags(kpnp-peer)

kpnp_add_py_test(NAME peer.usage SCRIPT peer/check_usage.py ARGS "$<TARGET_FILE:kpnp-peer>" LABELS peer)
