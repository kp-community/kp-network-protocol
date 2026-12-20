# SPDX-License-Identifier: GPL-2.0-or-later
# Differential fuzzing of two codecs (tools/kpnp_diff.py):
#   tools.kpnp_diff  the driver's own tests against fake testees written in Python (tools/tests/test_kpnp_diff.py)
#   xcodec.diff      the driver with kpnp-testee (libkpnp) and the independent second codec (tests/xcodec) as the two
#                    testees: seed 1, 3000 cases, the bytes of every vector mutated and decoded by both. The findings
#                    are written to <build>/xcodec/diff-<seed>-<n>.txt as vector skeletons; a disagreement whose signature
#                    tests/xcodec/known_diff.txt does not list fails the test. The cases come from the vectors and the
#                    seed: adding a vector shifts the whole stream, so a run may meet a disagreement that no earlier run
#                    met, and the fix is a decision (a bug, or a line of known_diff.txt), not a different seed.
# tools.kpnp_diff carries the label tools: it wraps a module of tools/tests, which tools/check.py runs once per OS in its
# tools steps, and the presets' ctest runs leave it out. xcodec.diff needs the C testee, so it is
# registered only where KPNP_XCODEC_DIFF is on (the msvc-x64 and clang-asan presets) and carries the label xcodec.

option(KPNP_XCODEC_DIFF "Register the differential fuzzing test xcodec.diff" OFF)

kpnp_add_py_test(NAME tools.kpnp_diff SCRIPT "${PROJECT_SOURCE_DIR}/tools/tests/test_kpnp_diff.py" LABELS tools)
if(TEST tools.kpnp_diff)
	set_tests_properties(tools.kpnp_diff PROPERTIES TIMEOUT 120)
endif()

if(KPNP_XCODEC_DIFF)
	kpnp_add_py_test(NAME xcodec.diff SCRIPT "${PROJECT_SOURCE_DIR}/tools/kpnp_diff.py"
		ARGS --a "$<TARGET_FILE:kpnp-testee>"
		--b "\"${Python3_EXECUTABLE}\" \"${PROJECT_SOURCE_DIR}/tests/xcodec/testee_x09.py\""
		--seed 1 --cases 3000 --out "${PROJECT_BINARY_DIR}/xcodec"
		--known "${PROJECT_SOURCE_DIR}/tests/xcodec/known_diff.txt"
		LABELS xcodec TIMEOUT 300)
endif()
