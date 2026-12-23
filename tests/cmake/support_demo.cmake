# SPDX-License-Identifier: GPL-2.0-or-later
# kpnp_test_demo: a demo file written by hand and read back (support/kpnp_test_demo.h), for the tests of the recorder
# and the player (LINK kpnp_test_demo); unit.support_demo is its own test.
add_library(kpnp_test_demo STATIC support/kpnp_test_demo.c)
target_link_libraries(kpnp_test_demo PUBLIC kpnp)
target_include_directories(kpnp_test_demo PUBLIC "${PROJECT_SOURCE_DIR}/tests/support")
set_target_properties(kpnp_test_demo PROPERTIES ARCHIVE_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/lib")
kpnp_target_flags(kpnp_test_demo)
kpnp_add_test(NAME unit.support_demo SOURCES unit/test_support_demo.c LABELS "unit;demo" LINK kpnp_test_demo)
