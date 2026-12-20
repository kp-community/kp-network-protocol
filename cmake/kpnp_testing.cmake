# SPDX-License-Identifier: GPL-2.0-or-later
# Test registration: kpnp_add_test, kpnp_add_nocompile, kpnp_add_header_check, kpnp_add_py_test. Included only when
# tests or fuzz targets are built, so a parent build that leaves them off gets no C++ language and no Python lookup.
# Tests that run `cmake --build` build in the top-level tree (CMAKE_BINARY_DIR) and share the RESOURCE_LOCK
# build_tree, so that two such builds never run in one tree at once.

# kpnp_prebuild: every object the header and must-not-compile tests build, one `cmake --build` each, in one target.
# tools/check.py builds it after the default target with ninja's -k 0 (keep going), so that those tests find their
# objects built and only check that the build has nothing to do; an object that does not compile fails its own test,
# with its message, as it always did. The target is not part of the default build.
add_custom_target(kpnp_prebuild)

# kpnp_add_test(NAME <ctest-name> SOURCES <files> LABELS <labels> [INTERNAL] [LINK <targets>])
# Builds t_<name with . as _> from the sources and links kpnp, or kpnp_internal with INTERNAL (white-box tests of
# functions the library does not export), and the LINK targets (test support libraries). Sources are relative to
# the calling directory. Every test can include the shared test helpers of tests/support.
function(kpnp_add_test)
	cmake_parse_arguments(T "INTERNAL" "NAME" "SOURCES;LABELS;LINK" ${ARGN})
	string(REPLACE "." "_" exe "t_${T_NAME}")
	add_executable(${exe} ${T_SOURCES})
	if(T_INTERNAL)
		target_link_libraries(${exe} PRIVATE kpnp_internal)
	else()
		target_link_libraries(${exe} PRIVATE kpnp)
	endif()
	if(T_LINK)
		target_link_libraries(${exe} PRIVATE ${T_LINK})
	endif()
	target_include_directories(${exe} PRIVATE "${PROJECT_SOURCE_DIR}/tests/support")
	target_include_directories(${exe} SYSTEM PRIVATE "${PROJECT_SOURCE_DIR}/tests/acutest")
	set_target_properties(${exe} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin")
	kpnp_target_flags(${exe})
	add_test(NAME ${T_NAME} COMMAND ${exe} "--xml-output=${PROJECT_BINARY_DIR}/junit/${T_NAME}.xml")
	# The fixture kpnp_junit: tools.subjects reads the junit file each of these writes, so ctest runs them first.
	set_tests_properties(${T_NAME} PROPERTIES LABELS "${T_LABELS}" TIMEOUT 60 FIXTURES_SETUP kpnp_junit)
endfunction()

# kpnp_add_nocompile(NAME <n> SOURCE <file> LABELS <labels>)
# A must-not-compile test: <file> (tests/nocompile/nc_<n>.c, relative to the calling directory) compiles as it is
# (nc_<n>_control) and fails, at line 9000 and nowhere else, with KPNP_NC_BREACH defined (nc_<n>). The file declares
# 'void nc_entry(void);' before it defines it (-Wmissing-prototypes) and passes the wrong type BY VALUE to a
# test-local function at line 9000.
function(kpnp_add_nocompile)
	cmake_parse_arguments(T "" "NAME;SOURCE" "LABELS" ${ARGN})
	get_filename_component(file "${T_SOURCE}" NAME)
	if(NOT file STREQUAL "nc_${T_NAME}.c")
		message(FATAL_ERROR "kpnp_add_nocompile: the SOURCE of ${T_NAME} must be named nc_${T_NAME}.c, not ${file}")
	endif()
	set(ctl nc_${T_NAME}_control)
	set(breach nc_${T_NAME})
	add_library(${ctl} STATIC ${T_SOURCE})
	add_library(${breach} STATIC EXCLUDE_FROM_ALL ${T_SOURCE})
	target_compile_definitions(${breach} PRIVATE KPNP_NC_BREACH)
	# the breach is meant not to compile, so it stays out of compile_commands.json and the analysers that read it
	set_target_properties(${breach} PROPERTIES EXPORT_COMPILE_COMMANDS OFF)
	add_dependencies(kpnp_prebuild ${ctl})
	foreach(tgt ${ctl} ${breach})
		target_link_libraries(${tgt} PRIVATE kpnp)
		set_target_properties(${tgt} PROPERTIES
			COMPILE_WARNING_AS_ERROR ON
			ARCHIVE_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/nocompile")
		kpnp_target_flags(${tgt})
	endforeach()
	add_test(NAME nocompile.${T_NAME}.control
		COMMAND "${CMAKE_COMMAND}" --build "${CMAKE_BINARY_DIR}" --target ${ctl})
	add_test(NAME nocompile.${T_NAME}
		COMMAND "${CMAKE_COMMAND}" --build "${CMAKE_BINARY_DIR}" --target ${breach})
	set_tests_properties(nocompile.${T_NAME}.control PROPERTIES
		LABELS "${T_LABELS}" TIMEOUT 120 RESOURCE_LOCK build_tree)
	string(REPLACE "." "\\." file_regex "${file}")
	set_tests_properties(nocompile.${T_NAME} PROPERTIES
		LABELS "${T_LABELS}" TIMEOUT 120 RESOURCE_LOCK build_tree
		PASS_REGULAR_EXPRESSION "${file_regex}[(:]9000")
endfunction()

# kpnp_add_header_check(HEADER <path under include/> [LABELS <labels>])
# ctest header.<name>: a generated translation unit that includes the header twice and nothing else, compiled as C
# with the library's flags; and, when a C++ compiler is found, header_cxx.<name>: the same unit as C++ (warnings are
# errors). Both carry the label api and any LABELS given (the component's label, so -L <component> runs them). Public headers are C and C++ at once: no compound literals, no designated initialisers, and _Static_assert
# only under #ifndef __cplusplus (or in tests). <name> is the path under kpnp/ with / as _ and without .h.
# KPNP_NO_CXX_HEADER_CHECK (set by the clang toolchain file when there is no clang++ beside clang) turns the C++
# half off rather than let CMake pick some other C++ compiler.
if(KPNP_NO_CXX_HEADER_CHECK)
	set(kpnp_header_check_cxx OFF)
else()
	include(CheckLanguage)
	check_language(CXX)
	if(CMAKE_CXX_COMPILER)
		enable_language(CXX)
		set(kpnp_header_check_cxx ON)
	else()
		message(STATUS "kpnp: no C++ compiler found: the header_cxx.* checks are skipped")
		set(kpnp_header_check_cxx OFF)
	endif()
endif()

function(kpnp_add_header_check)
	cmake_parse_arguments(T "" "HEADER" "LABELS" ${ARGN})
	string(REGEX REPLACE "\\.h$" "" name "${T_HEADER}")
	string(REGEX REPLACE "^kpnp/" "" name "${name}")
	string(REPLACE "/" "_" name "${name}")
	set(dir "${PROJECT_BINARY_DIR}/header_checks")
	# the typedef keeps the unit from being empty when the header declares nothing (export.h)
	set(body "#include \"${T_HEADER}\"\n#include \"${T_HEADER}\"\ntypedef int kpnp_header_check_unit;\n")
	set(langs C)
	if(kpnp_header_check_cxx)
		list(APPEND langs CXX)
	endif()
	foreach(lang IN LISTS langs)
		if(lang STREQUAL "C")
			set(ext c)
			set(tgt hdr_${name}_c)
			set(test header.${name})
		else()
			set(ext cpp)
			set(tgt hdr_${name}_cxx)
			set(test header_cxx.${name})
		endif()
		# written only when the content changes, so a re-configure does not rebuild the unit
		file(CONFIGURE OUTPUT "${dir}/${name}.${ext}" CONTENT "${body}" @ONLY)
		add_library(${tgt} OBJECT EXCLUDE_FROM_ALL "${dir}/${name}.${ext}")
		target_link_libraries(${tgt} PRIVATE kpnp)
		kpnp_target_flags(${tgt})
		# a generated unit of two includes: nothing in it for the analysers that read compile_commands.json
		set_target_properties(${tgt} PROPERTIES COMPILE_WARNING_AS_ERROR ON EXPORT_COMPILE_COMMANDS OFF)
		add_dependencies(kpnp_prebuild ${tgt})
		add_test(NAME ${test} COMMAND "${CMAKE_COMMAND}" --build "${CMAKE_BINARY_DIR}" --target ${tgt})
		set_tests_properties(${test} PROPERTIES LABELS "api;${T_LABELS}" TIMEOUT 120 RESOURCE_LOCK build_tree)
	endforeach()
endfunction()

# kpnp_add_test_tool(NAME <n> SOURCES <files>)
# A program that a Python test runs (a command line tool over the library's private functions): built with the
# default target into bin/, linked with kpnp_internal, with the test helpers of tests/support on its include path.
function(kpnp_add_test_tool)
	cmake_parse_arguments(T "" "NAME" "SOURCES" ${ARGN})
	add_executable(${T_NAME} ${T_SOURCES})
	target_link_libraries(${T_NAME} PRIVATE kpnp_internal)
	target_include_directories(${T_NAME} PRIVATE "${PROJECT_SOURCE_DIR}/tests/support")
	set_target_properties(${T_NAME} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin")
	kpnp_target_flags(${T_NAME})
endfunction()

# kpnp_add_py_test(NAME <n> SCRIPT <py> ARGS ... LABELS ... [TIMEOUT <seconds>])
# A Python script as a test; skipped, with a message, when there is no interpreter. SCRIPT is relative to the
# calling directory (or absolute); ctest runs the test in the build tree.
find_package(Python3 COMPONENTS Interpreter QUIET)
function(kpnp_add_py_test)
	cmake_parse_arguments(T "" "NAME;SCRIPT;TIMEOUT" "ARGS;LABELS" ${ARGN})
	if(NOT Python3_Interpreter_FOUND)
		message(STATUS "kpnp: test ${T_NAME} skipped: no Python 3 interpreter")
		return()
	endif()
	cmake_path(ABSOLUTE_PATH T_SCRIPT BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" NORMALIZE)
	add_test(NAME ${T_NAME} COMMAND "${Python3_EXECUTABLE}" "${T_SCRIPT}" ${T_ARGS})
	if(NOT T_TIMEOUT)
		set(T_TIMEOUT 60)
	endif()
	set_tests_properties(${T_NAME} PROPERTIES LABELS "${T_LABELS}" TIMEOUT ${T_TIMEOUT})
endfunction()
