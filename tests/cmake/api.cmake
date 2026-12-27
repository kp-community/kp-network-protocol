# SPDX-License-Identifier: GPL-2.0-or-later
kpnp_add_test(NAME unit.api SOURCES api/test_api.c api/api_real.c LABELS "unit;api" LINK kpnp_test_support)
# unit.api_<area>: the public calls of one replication area, from their stubs on (each area's own file)
foreach(area IN ITEMS input schema snapenc snapdec events gamebytes)
	kpnp_add_test(NAME unit.api_${area} SOURCES api/test_api_${area}.c LABELS "unit;api")
endforeach()
# unit.api_tick also begins a level on the real server, for the count against a stated capacity
kpnp_add_test(NAME unit.api_tick SOURCES api/test_api_tick.c api/api_real.c LABELS "unit;api" LINK kpnp_test_support)
foreach(header IN ITEMS kpnp.h ports.h codec.h codec/prim.h codec/header.h codec/frame.h codec/gamebytes.h
		codec/negotiate.h codec/control.h codec/class.h codec/record.h codec/decl.h codec/payload.h codec/demofmt.h)
	kpnp_add_header_check(HEADER kpnp/${header})
endforeach()
# the layout proof that unit.api compiles is what tools/gen_layout_asserts.py writes from the headers of today
kpnp_add_py_test(NAME api.layout_current SCRIPT "${PROJECT_SOURCE_DIR}/tools/gen_layout_asserts.py"
	ARGS --check "${PROJECT_SOURCE_DIR}" LABELS api)
# API v1 is frozen: tests/api/api_v1.lock.txt holds every function, typedef, member and constant of the headers engine
# code includes, and the headers still declare each as locked, members first and in order, with every addition
# recorded under the revision KPNP_API_REVISION names (tools/gen_api_lock.py)
kpnp_add_py_test(NAME api.frozen SCRIPT "${PROJECT_SOURCE_DIR}/tools/gen_api_lock.py"
	ARGS --check "${PROJECT_SOURCE_DIR}" LABELS api)
# a shared library exports every function the public headers declare with KPNP_API, and nothing else: dumpbin
# reads the DLL (it is on PATH inside the MSVC environment the workflow runs in), nm the ELF library
if(KPNP_SHARED AND (MSVC OR NOT WIN32))
	kpnp_add_py_test(NAME api.exports SCRIPT api/count_exports.py
		ARGS "${PROJECT_SOURCE_DIR}/include" "$<TARGET_FILE:kpnp>" LABELS api)
	if(NOT WIN32 AND TEST api.exports AND CMAKE_NM)
		set_tests_properties(api.exports PROPERTIES ENVIRONMENT "NM=${CMAKE_NM}")
	endif()
endif()
# the end assert the layout proof writes for every struct fails on a struct with padding after its last member
kpnp_add_nocompile(NAME tail_padding SOURCE nocompile/nc_tail_padding.c LABELS "nocompile;api")
foreach(tgt nc_tail_padding nc_tail_padding_control)
	target_include_directories(${tgt} PRIVATE "${PROJECT_SOURCE_DIR}/tests/api")
endforeach()
