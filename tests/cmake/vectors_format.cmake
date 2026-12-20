# SPDX-License-Identifier: GPL-2.0-or-later
# The test vector format (vectors/README.md) and the vectors themselves, as the reference parser reads them:
#   vectors.format  tools/kpnp_vecfmt.py against good and bad fixtures: every rule of the grammar and the checks
#                   after it, the tagged JSON, and the mirror check on a copy of the good fixture
#   vectors.json    tools/kpnp_vecfmt.py --check vectors: every source file under vectors/core parses and passes the
#                   rules, and every mirror under vectors/json/core is what its source gives, byte for byte
# Both carry the label tools: tools/check.py leaves them out of every preset's ctest run and runs them once per OS.
kpnp_add_py_test(NAME vectors.format SCRIPT "${PROJECT_SOURCE_DIR}/tools/tests/test_kpnp_vecfmt.py" LABELS tools)
kpnp_add_py_test(NAME vectors.json SCRIPT "${PROJECT_SOURCE_DIR}/tools/kpnp_vecfmt.py"
	ARGS --check "${PROJECT_SOURCE_DIR}/vectors" LABELS tools)
