# SPDX-License-Identifier: GPL-2.0-or-later
# xdelivery.unit: the tests of the delivery model, an independent implementation of Sections 5 and 6 in Python
# (tests/xdelivery).
kpnp_add_py_test(NAME xdelivery.unit SCRIPT "${PROJECT_SOURCE_DIR}/tests/xdelivery/test_xd11.py" LABELS tools)
# vectors.xd11: the exchange vectors against the delivery model; known_disagreements.txt names the ones it may fail.
kpnp_add_py_test(NAME vectors.xd11 SCRIPT "${PROJECT_SOURCE_DIR}/tools/kpnp_vectors.py"
	ARGS xcheck --require delivery --expect-fail "${PROJECT_SOURCE_DIR}/tests/xdelivery/known_disagreements.txt"
	--testee "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tests/xdelivery/testee_xd11.py"
	--junit "${PROJECT_BINARY_DIR}/junit/vectors.xd11.xml" -- "${PROJECT_SOURCE_DIR}/vectors/delivery" LABELS tools TIMEOUT 300)
