# SPDX-License-Identifier: GPL-2.0-or-later
# unit.sha256: the white-box test (the hash functions are not exported). unit.sha256_long: the messages of 2^32 bits
# and more (1.5 GiB of hashing, so its own program and a longer timeout, and the label slow: tools/check.py's quick
# tier leaves out the tests labelled slow). py.sha256_cross: sha256_cli against hashlib.
kpnp_add_test(NAME unit.sha256 SOURCES unit/test_sha256.c LABELS "unit;sha256" INTERNAL)
kpnp_add_test(NAME unit.sha256_long SOURCES unit/test_sha256_long.c LABELS "unit;sha256;slow" INTERNAL)
set_tests_properties(unit.sha256_long PROPERTIES TIMEOUT 600)

# sha256_cli is not a test on its own; it is built with the default target, so ctest finds it after a build.
add_executable(sha256_cli tools/sha256_cli.c)
target_link_libraries(sha256_cli PRIVATE kpnp_internal)
target_include_directories(sha256_cli PRIVATE "${PROJECT_SOURCE_DIR}/tests/support")
set_target_properties(sha256_cli PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin")
kpnp_target_flags(sha256_cli)

kpnp_add_py_test(NAME py.sha256_cross SCRIPT unit/sha256_cross.py ARGS "$<TARGET_FILE:sha256_cli>"
	LABELS "unit;sha256")
