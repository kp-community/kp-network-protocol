# SPDX-License-Identifier: GPL-2.0-or-later
# The fuzz seeds that the test vectors give (tools/kpnp_fuzzseeds.py):
#   fuzz.seeds.tool     the tool against small trees: the mapping of each kind of vector to its target and first
#                       bytes, the generated block, and the drift check; and the committed seeds and dictionaries
#   fuzz.seeds.vectors  kpnp_fuzzseeds.py --check: the generated block of every fuzz/corpus/<target>/seeds.txt is
#                       what the vectors under vectors/core give, so a vector changed or added without the seeds
#                       being written again fails here
# Both carry the label tools: tools/check.py leaves them out of every preset's ctest run and runs them once per OS.
kpnp_add_py_test(NAME fuzz.seeds.tool SCRIPT "${PROJECT_SOURCE_DIR}/tools/tests/test_kpnp_fuzzseeds.py" LABELS tools)
kpnp_add_py_test(NAME fuzz.seeds.vectors SCRIPT "${PROJECT_SOURCE_DIR}/tools/kpnp_fuzzseeds.py"
	ARGS --check --root "${PROJECT_SOURCE_DIR}" LABELS tools)
