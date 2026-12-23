# SPDX-License-Identifier: GPL-2.0-or-later
# The performance lab's shared helpers (tests/perf/lab):
#   kpnp_lab        a static library: the monotonic clock and processor pinning (one file for Windows, one for
#                   POSIX: the C library has no monotonic clock), the series and its summary, the JSON writer and
#                   the counting allocator, and what every writer of a results file shares (lab_run: the file's
#                   opening, timed phases and their repeats, option parsing). Linked by kpnp-esim (esim.cmake) and
#                   the micro benches (perf_repl.cmake, which adds them to kpnp_lab_tools).
#   lab.support     the helpers' own test (label perf)
#   lab_load        a tool: the load of two processors and of the machine over a time (lab_cpu_load)
#   kpnp_lab_tools  an aggregate target the perf presets build: the lab's executables. A file that adds one lists it
#                   with add_dependencies(kpnp_lab_tools <target>).
if(WIN32)
	set(kpnp_lab_clock perf/lab/lab_clock_win32.c)
else()
	set(kpnp_lab_clock perf/lab/lab_clock_posix.c)
endif()
add_library(kpnp_lab STATIC perf/lab/lab_alloc.c perf/lab/lab_json.c perf/lab/lab_run.c perf/lab/lab_stats.c
	${kpnp_lab_clock} support/kpnp_malloc_alloc.c)
target_link_libraries(kpnp_lab PUBLIC kpnp_internal)
target_include_directories(kpnp_lab PUBLIC "${PROJECT_SOURCE_DIR}/tests/perf/lab" "${PROJECT_SOURCE_DIR}/tests/support")
kpnp_target_flags(kpnp_lab)
if(MSVC OR CMAKE_C_SIMULATE_ID STREQUAL "MSVC")
	# the lab's files open their own files with the standard fopen, which the Windows C library marks deprecated
	target_compile_definitions(kpnp_lab PUBLIC _CRT_SECURE_NO_WARNINGS)
endif()

kpnp_add_test(NAME lab.support SOURCES perf/lab/test_lab_support.c LABELS "perf;lab" INTERNAL LINK kpnp_lab)

kpnp_add_test_tool(NAME lab_load SOURCES perf/lab/lab_load.c)
target_link_libraries(lab_load PRIVATE kpnp_lab)

add_custom_target(kpnp_lab_tools)
add_dependencies(kpnp_lab_tools kpnp-esim lab_load)
