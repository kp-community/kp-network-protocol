# SPDX-License-Identifier: GPL-2.0-or-later
# Each fuzz target registers itself in fuzz/cmake/<name>.cmake with kpnp_add_fuzz(NAME <name> SOURCES <files>).
# The naming rule: every libFuzzer binary is fuzz_<name>, in the build's bin/ folder; tools/check.py runs the files
# named fuzz_* there and nothing else, so a target is never built under another name.

# kpnp_add_fuzz(NAME <name> SOURCES <files>)
# With KPNP_FUZZ on (the clang-fuzz preset): the libFuzzer binary fuzz_<name> from the sources (relative to fuzz/),
# linked with kpnp_internal so it can reach functions the library does not export. Without KPNP_FUZZ: nothing.
function(kpnp_add_fuzz)
	cmake_parse_arguments(F "" "NAME" "SOURCES" ${ARGN})
	if(NOT KPNP_FUZZ)
		return()
	endif()
	set(exe fuzz_${F_NAME})
	add_executable(${exe} ${F_SOURCES})
	target_link_libraries(${exe} PRIVATE kpnp_internal)
	target_link_options(${exe} PRIVATE -fsanitize=fuzzer)
	set_target_properties(${exe} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin")
	kpnp_target_flags(${exe})
endfunction()

file(GLOB KPNP_FUZZ_FRAGMENTS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/cmake/*.cmake")
list(SORT KPNP_FUZZ_FRAGMENTS)
foreach(fragment IN LISTS KPNP_FUZZ_FRAGMENTS)
	include("${fragment}")
endforeach()
