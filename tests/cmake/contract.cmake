# SPDX-License-Identifier: GPL-2.0-or-later
# The test adapters of ports K2 (allocator) and K3 (random), the contract suites any adapter must pass, and the
# failure sweeps. The adapters and suites are test code, not part of the library: they form the static library
# kpnp_test_support, which the contract tests link and other tests may link too (LINK kpnp_test_support).
add_library(kpnp_test_support STATIC
	support/kpnp_test_check.c
	support/kpnp_test_alloc.c
	support/kpnp_test_random.c
	support/kpnp_malloc_alloc.c
	support/kpnp_os_random.c
	support/kpnp_alloc_source.c
	support/kpnp_test_sweep.c
	contract/k2_contract.c
	contract/k3_contract.c)
target_link_libraries(kpnp_test_support PUBLIC kpnp)
target_include_directories(kpnp_test_support PUBLIC
	"${CMAKE_CURRENT_SOURCE_DIR}/support"
	"${CMAKE_CURRENT_SOURCE_DIR}/contract")
# the system half of the OS random adapter
if(WIN32)
	target_sources(kpnp_test_support PRIVATE support/kpnp_os_random_win32.c)
	# rand_s needs this before <stdlib.h>
	set_source_files_properties(support/kpnp_os_random_win32.c PROPERTIES COMPILE_DEFINITIONS _CRT_RAND_S)
else()
	target_sources(kpnp_test_support PRIVATE support/kpnp_os_random_posix.c)
endif()
set_target_properties(kpnp_test_support PROPERTIES ARCHIVE_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/lib")
kpnp_target_flags(kpnp_test_support)

kpnp_add_test(NAME contract.k2 SOURCES contract/test_k2.c LABELS "contract;k2" LINK kpnp_test_support)
kpnp_add_test(NAME contract.k3 SOURCES contract/test_k3.c LABELS "contract;k3" LINK kpnp_test_support)
kpnp_add_test(NAME contract.sweep SOURCES contract/test_sweep.c LABELS "contract;sweep" LINK kpnp_test_support)
