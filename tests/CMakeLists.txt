# SPDX-License-Identifier: GPL-2.0-or-later
# Each component registers its own tests in tests/cmake/<name>.cmake.
file(GLOB KPNP_TEST_FRAGMENTS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/cmake/*.cmake")
list(SORT KPNP_TEST_FRAGMENTS)
foreach(fragment IN LISTS KPNP_TEST_FRAGMENTS)
	include("${fragment}")
endforeach()
