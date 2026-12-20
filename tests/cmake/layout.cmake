# SPDX-License-Identifier: GPL-2.0-or-later
# kpnp_test_a2: the context of RFC Appendix A.2 (five classes, two tables, a baseline) as fixtures, a static library
# that the tests and the fuzz targets of the codecs link (LINK kpnp_test_a2; target_link_libraries in fuzz/cmake).
# unit.layout: the compiled classes of kpnp/codec/class.h (kpnp_layout.h).
add_library(kpnp_test_a2 STATIC support/kpnp_test_a2.c)
target_link_libraries(kpnp_test_a2 PUBLIC kpnp_internal)
target_include_directories(kpnp_test_a2 PUBLIC "${PROJECT_SOURCE_DIR}/tests/support")
set_target_properties(kpnp_test_a2 PROPERTIES ARCHIVE_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/lib")
kpnp_target_flags(kpnp_test_a2)

kpnp_add_test(NAME unit.layout SOURCES unit/test_layout.c LABELS "unit;layout" INTERNAL LINK kpnp_test_a2)
