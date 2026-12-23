# SPDX-License-Identifier: GPL-2.0-or-later
# kpnp_test_refmodel: a reference model of the specification written from its text alone, a static library that
# links nothing and sees no header of the library, so that it shares no code with it (LINK kpnp_test_refmodel).
add_library(kpnp_test_refmodel STATIC support/kpnp_test_refmodel.c)
target_include_directories(kpnp_test_refmodel PUBLIC "${PROJECT_SOURCE_DIR}/tests/support")
set_target_properties(kpnp_test_refmodel PROPERTIES ARCHIVE_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/lib")
kpnp_target_flags(kpnp_test_refmodel)

# kpnp_test_classic: a level run by a classic module (RFC 14.3) as test data, and a seeded world of it in rows
# shaped as a game keeps them (tests/api/game_shapes.h), for the tests and fuzz targets of replication
# (LINK kpnp_test_classic).
add_library(kpnp_test_classic STATIC support/kpnp_test_classic.c)
target_link_libraries(kpnp_test_classic PUBLIC kpnp kpnp_test_refmodel)
target_include_directories(kpnp_test_classic PUBLIC
	"${PROJECT_SOURCE_DIR}/tests/support"
	"${PROJECT_SOURCE_DIR}/tests/api")
set_target_properties(kpnp_test_classic PROPERTIES ARCHIVE_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/lib")
kpnp_target_flags(kpnp_test_classic)

# unit.classic: the profile against the registry, the codec and a real server and client; the world's shape and
# its hash over 100 ticks.
kpnp_add_test(NAME unit.classic SOURCES unit/test_classic.c api/api_real.c LABELS "unit;classic"
	LINK kpnp_test_classic kpnp_test_support)
# unit.refmodel: the reference model on the examples of RFC Appendix A.2 and on the rules it implements.
kpnp_add_test(NAME unit.refmodel SOURCES unit/test_refmodel.c LABELS "unit;refmodel" LINK kpnp_test_refmodel)
