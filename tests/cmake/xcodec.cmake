# SPDX-License-Identifier: GPL-2.0-or-later
# xcodec.unit: the tests of the second codec, an independent implementation of the RFC in Python (tests/xcodec).
kpnp_add_py_test(NAME xcodec.unit SCRIPT "${PROJECT_SOURCE_DIR}/tests/xcodec/test_x09.py" LABELS tools)
# vectors.x09: every vector against the second codec; known_disagreements.txt names the ones it may fail.
kpnp_add_py_test(NAME vectors.x09 SCRIPT "${PROJECT_SOURCE_DIR}/tools/kpnp_vectors.py"
	ARGS check --require all --expect-fail "${PROJECT_SOURCE_DIR}/tests/xcodec/known_disagreements.txt"
	--testee "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tests/xcodec/testee_x09.py"
	--junit "${PROJECT_BINARY_DIR}/junit/vectors.x09.xml" -- "${PROJECT_SOURCE_DIR}/vectors" LABELS tools TIMEOUT 300)
