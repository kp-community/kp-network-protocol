# SPDX-License-Identifier: GPL-2.0-or-later
# Each fuzz target registers itself in fuzz/cmake/<name>.cmake with one call of kpnp_add_fuzz.
# The naming rule: every libFuzzer binary is fuzz_<name>, and its smoke driver t_fuzz_<name>_smoke, both in the
# build's bin/ folder; tools/check.py runs the files named fuzz_* there and nothing else, and writes the corpus of
# each with its smoke driver from fuzz/corpus/<name>/seeds.txt, so a target is never built under another name.

# kpnp_add_fuzz(NAME <name> SOURCES <files> CORPUS <seeds.txt> [LABELS <labels>] [LINK <libraries>])
# LINK names more libraries both programs link (the fixtures of tests/support, for one).
# SOURCES (relative to fuzz/) define LLVMFuzzerTestOneInput; CORPUS is the seed file (relative to fuzz/), one input
# a line in hex (fuzz_smoke_main.c). Both programs link kpnp_internal, so they can reach functions the library does
# not export, and see tests/support, the shared test helpers.
#   KPNP_FUZZ (the clang-fuzz preset): the libFuzzer binary fuzz_<name>.
#   KPNP_BUILD_TESTS: t_fuzz_<name>_smoke (the sources and fuzz_smoke_main.c) and the ctest fuzz.<name>.smoke,
#                     which runs it over the corpus, on every preset; labels fuzz-smoke, fuzz and LABELS.
function(kpnp_add_fuzz)
	cmake_parse_arguments(F "" "NAME;CORPUS" "SOURCES;LABELS;LINK" ${ARGN})
	set(targets "")
	if(KPNP_FUZZ)
		add_executable(fuzz_${F_NAME} ${F_SOURCES})
		target_link_options(fuzz_${F_NAME} PRIVATE -fsanitize=fuzzer)
		list(APPEND targets fuzz_${F_NAME})
	endif()
	if(KPNP_BUILD_TESTS)
		set(smoke t_fuzz_${F_NAME}_smoke)
		add_executable(${smoke} ${F_SOURCES} fuzz_smoke_main.c)
		list(APPEND targets ${smoke})
		cmake_path(ABSOLUTE_PATH F_CORPUS BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" NORMALIZE)
		add_test(NAME fuzz.${F_NAME}.smoke COMMAND ${smoke} "${F_CORPUS}")
		set_tests_properties(fuzz.${F_NAME}.smoke PROPERTIES LABELS "fuzz-smoke;fuzz;${F_LABELS}" TIMEOUT 120)
	endif()
	foreach(tgt IN LISTS targets)
		target_link_libraries(${tgt} PRIVATE kpnp_internal ${F_LINK})
		target_include_directories(${tgt} PRIVATE "${PROJECT_SOURCE_DIR}/tests/support")
		if(MSVC OR CMAKE_C_SIMULATE_ID STREQUAL "MSVC")
			# standard C file I/O in test tools; MSVC's C library deprecates it in favour of the optional Annex K
			target_compile_definitions(${tgt} PRIVATE _CRT_SECURE_NO_WARNINGS)
		endif()
		set_target_properties(${tgt} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin")
		kpnp_target_flags(${tgt})
	endforeach()
endfunction()

file(GLOB KPNP_FUZZ_FRAGMENTS "${CMAKE_CURRENT_SOURCE_DIR}/cmake/*.cmake")
list(SORT KPNP_FUZZ_FRAGMENTS)
foreach(fragment IN LISTS KPNP_FUZZ_FRAGMENTS)
	include("${fragment}")
endforeach()
