# SPDX-License-Identifier: GPL-2.0-or-later
# libkpnp: the Kingpin Network Protocol library. Built with the presets of CMakePresets.json.
cmake_minimum_required(VERSION 3.25)

# the version has one source, include/kpnp/version.h
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/include/kpnp/version.h" kpnp_version_lines
	REGEX "^#define KPNP_VERSION_(MAJOR|MINOR|PATCH) [0-9]+u$")
foreach(part MAJOR MINOR PATCH)
	if(NOT kpnp_version_lines MATCHES "KPNP_VERSION_${part} ([0-9]+)u")
		message(FATAL_ERROR "kpnp: KPNP_VERSION_${part} not found in include/kpnp/version.h")
	endif()
	set(kpnp_version_${part} "${CMAKE_MATCH_1}")
endforeach()
project(kpnp VERSION ${kpnp_version_MAJOR}.${kpnp_version_MINOR}.${kpnp_version_PATCH} LANGUAGES C)

option(KPNP_BUILD_TESTS "Build the tests" ${PROJECT_IS_TOP_LEVEL})
option(KPNP_SHARED "Build libkpnp as a shared library" OFF)
option(KPNP_FUZZ "Build the libFuzzer targets" OFF)
option(KPNP_WARNINGS "Build libkpnp with its own warning flags" ${PROJECT_IS_TOP_LEVEL})
set(KPNP_EXPECT_POINTER_SIZE "" CACHE STRING
	"Pointer size in bytes the preset is meant for (4 or 8); configuring fails when the compiler targets another")

if(NOT KPNP_EXPECT_POINTER_SIZE STREQUAL "" AND NOT KPNP_EXPECT_POINTER_SIZE EQUAL CMAKE_SIZEOF_VOID_P)
	message(FATAL_ERROR "kpnp: the preset expects ${KPNP_EXPECT_POINTER_SIZE}-byte pointers but the compiler targets "
		"${CMAKE_SIZEOF_VOID_P}-byte pointers: run it inside the compiler environment for that architecture")
endif()

if(PROJECT_IS_TOP_LEVEL)
	# one static runtime, as the engine's own build does
	set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")
endif()

list(APPEND CMAKE_MODULE_PATH "${PROJECT_SOURCE_DIR}/cmake")
include(kpnp_compiler)
include(kpnp_sources)
if(KPNP_BUILD_TESTS OR KPNP_FUZZ)
	include(kpnp_testing)
endif()

# each component registers its sources in cmake/src/<component>.cmake
set(KPNP_SOURCES "")
file(GLOB KPNP_SOURCE_FRAGMENTS "${PROJECT_SOURCE_DIR}/cmake/src/*.cmake")
list(SORT KPNP_SOURCE_FRAGMENTS)
foreach(fragment IN LISTS KPNP_SOURCE_FRAGMENTS)
	include("${fragment}")
endforeach()

# one set of objects, three libraries
add_library(kpnp_obj OBJECT ${KPNP_SOURCES})
target_include_directories(kpnp_obj PRIVATE
	"${PROJECT_SOURCE_DIR}/include"
	"${PROJECT_SOURCE_DIR}/src")
target_compile_definitions(kpnp_obj PRIVATE KPNP_BUILDING)
if(KPNP_SHARED)
	target_compile_definitions(kpnp_obj PRIVATE KPNP_SHARED)
endif()
set_target_properties(kpnp_obj PROPERTIES
	POSITION_INDEPENDENT_CODE ON
	C_VISIBILITY_PRESET hidden)
kpnp_target_flags(kpnp_obj)

# what engines and black-box tests link
if(KPNP_SHARED)
	add_library(kpnp SHARED $<TARGET_OBJECTS:kpnp_obj>)
	target_compile_definitions(kpnp INTERFACE KPNP_SHARED)
else()
	add_library(kpnp STATIC $<TARGET_OBJECTS:kpnp_obj>)
endif()
add_library(kpnp::kpnp ALIAS kpnp)
target_include_directories(kpnp PUBLIC "${PROJECT_SOURCE_DIR}/include")
set_target_properties(kpnp PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin")

# for white-box tests only: always static, so unexported functions can be linked; never installed
add_library(kpnp_internal STATIC $<TARGET_OBJECTS:kpnp_obj>)
target_include_directories(kpnp_internal PUBLIC
	"${PROJECT_SOURCE_DIR}/include"
	"${PROJECT_SOURCE_DIR}/src")

if(KPNP_BUILD_TESTS)
	enable_testing()
	file(MAKE_DIRECTORY "${PROJECT_BINARY_DIR}/junit")
	add_subdirectory(tests)
endif()
if(KPNP_BUILD_TESTS OR KPNP_FUZZ)
	add_subdirectory(fuzz)
endif()
