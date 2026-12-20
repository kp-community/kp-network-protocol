# SPDX-License-Identifier: GPL-2.0-or-later
# The value generators of tools/kpnp_gen.py, which feed differential testing of the two codecs:
#   tools.kpnp_gen    the generators against the rules of the RFC, written out again in the test: every kind of the
#                     vector format, determinism per seed, every range, name grammar, limit and declaration order
#                     (tools/tests/test_kpnp_gen.py)
#   xcodec.gen_self   the driver's --gen run: 500 generated values, each encoded by the C testee and the second codec,
#                     the bytes equal, each decoded by both, and each answer what the value says. A disagreement whose
#                     signature tests/xcodec/known_diff.txt does not list fails the test. Registered where
#                     KPNP_XCODEC_DIFF is on, like xcodec.diff, because it runs the C testee.
kpnp_add_py_test(NAME tools.kpnp_gen SCRIPT "${PROJECT_SOURCE_DIR}/tools/tests/test_kpnp_gen.py" LABELS tools)

if(KPNP_XCODEC_DIFF)
	kpnp_add_py_test(NAME xcodec.gen_self SCRIPT "${PROJECT_SOURCE_DIR}/tools/kpnp_diff.py"
		ARGS --a "$<TARGET_FILE:kpnp-testee>"
		--b "\"${Python3_EXECUTABLE}\" \"${PROJECT_SOURCE_DIR}/tests/xcodec/testee_x09.py\""
		--seed 1 --cases 500 --gen --out "${PROJECT_BINARY_DIR}/xcodec-gen"
		--known "${PROJECT_SOURCE_DIR}/tests/xcodec/known_diff.txt"
		LABELS "xcodec;slow" TIMEOUT 600)
endif()
