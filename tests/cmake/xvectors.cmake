# SPDX-License-Identifier: GPL-2.0-or-later
# The exchange vectors of the delivery layer (vectors/README.md, "Exchange vectors" and "The delivery pipe"):
#   kpnp-dtestee       the delivery layer behind the delivery pipe: tests/vectors/kpnp_dtestee.c, with the literal and pipe
#                      code of the codec testee. It links kpnp_internal: the layer has no public interface yet.
#   vectors.xvec       tools/kpnp_xvec.py, the reader and checker, against A.2's datagrams, every accepted datagram vector
#                      of vectors/core, and every predicate true and false
#   vectors.xdriver    tools/kpnp_vectors.py xcheck against a fake testee: every step and wake polled, the always-on rules,
#                      the 64-poll limit, policy: alike, pending and --require
#   vectors.xpair_driver
#                      tools/kpnp_vectors.py xpair against two fake testees: the shuttle, the loss script, a misdelivery
#   vectors.d          xcheck of vectors/delivery against kpnp-dtestee; an answer "unsupported" is pending, and a failure
#                      only for the areas named by --require, which are the areas whose layer is built
# The three Python tests carry the label tools (tools/check.py runs them once per OS); vectors.d carries the label
# vectors and runs for every preset.
kpnp_add_py_test(NAME vectors.xvec SCRIPT "${PROJECT_SOURCE_DIR}/tools/tests/test_kpnp_xvec.py" LABELS tools)
kpnp_add_py_test(NAME vectors.xdriver SCRIPT "${PROJECT_SOURCE_DIR}/tools/tests/test_kpnp_xdriver.py" LABELS tools)
kpnp_add_py_test(NAME vectors.xpair_driver SCRIPT "${PROJECT_SOURCE_DIR}/tools/tests/test_kpnp_xpair.py" LABELS tools)
set_tests_properties(vectors.xvec vectors.xdriver vectors.xpair_driver PROPERTIES TIMEOUT 120)

kpnp_add_test_tool(NAME kpnp-dtestee SOURCES vectors/kpnp_dtestee.c vectors/testee_lit.c vectors/testee_pipe.c)
target_include_directories(kpnp-dtestee PRIVATE "${PROJECT_SOURCE_DIR}/tests/vectors")
target_compile_definitions(kpnp-dtestee PRIVATE "TV_DRAFT=\"${kpnp_vectors_draft}\"")

# The areas of vectors/delivery that must have no vector pending, as a comma list: an area is added when its layer is
# built. The receive and send paths are built, so every area is required.
set(kpnp_xvectors_required "delivery")
set(kpnp_xvectors_require_args "")
if(NOT kpnp_xvectors_required STREQUAL "")
	set(kpnp_xvectors_require_args --require "${kpnp_xvectors_required}")
endif()
kpnp_add_py_test(NAME vectors.d SCRIPT "${PROJECT_SOURCE_DIR}/tools/kpnp_vectors.py"
	ARGS xcheck --testee "$<TARGET_FILE:kpnp-dtestee>" --junit "${PROJECT_BINARY_DIR}/junit/vectors.d.xml"
	${kpnp_xvectors_require_args} -- "${PROJECT_SOURCE_DIR}/vectors/delivery" LABELS vectors TIMEOUT 300)

# vectors.pair_cc, vectors.pair_cm: the pair scripts of vectors/delivery/pairs, the C testee against itself and against
# the delivery model, each in both roles.
kpnp_add_py_test(NAME vectors.pair_cc SCRIPT "${PROJECT_SOURCE_DIR}/tools/kpnp_vectors.py"
	ARGS xpair "${PROJECT_SOURCE_DIR}/vectors/delivery/pairs" --a "$<TARGET_FILE:kpnp-dtestee>"
	--b "$<TARGET_FILE:kpnp-dtestee>" LABELS vectors TIMEOUT 300)
kpnp_add_py_test(NAME vectors.pair_cm SCRIPT "${PROJECT_SOURCE_DIR}/tools/kpnp_vectors.py"
	ARGS xpair "${PROJECT_SOURCE_DIR}/vectors/delivery/pairs" --a "$<TARGET_FILE:kpnp-dtestee>"
	--b "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tests/xdelivery/testee_xd11.py" LABELS vectors TIMEOUT 300)
