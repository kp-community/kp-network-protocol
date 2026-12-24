# SPDX-License-Identifier: GPL-2.0-or-later
# The tests of the scripts in tools/, registered in one place:
#   tools.model     the model check against planted breaches (tools/tests/test_check_model.py)
#   tools.check     the check command's presets, gates and results (tools/tests/test_check.py)
#   tools.subjects  the subjects check against good and bad fixture fragments, and the real fragments in
#                   tests/subjects against this build tree (tools/tests/test_check_subjects.py)
#   tools.layout    the pad names the layout proof's generator accepts and refuses
#                   (tools/tests/test_gen_layout_asserts.py)
#   tools.api_lock  the lock of API v1 against planted changes: what it refuses and what a revision may add
#                   (tools/tests/test_gen_api_lock.py)
# The label tools is what tools/check.py leaves out of every preset's ctest run (-LE "^tools$"): the tests run
# once per OS as the check's tools and wsl-tools steps (which also run the other tests labelled tools, those that wrap
# no module of tools/tests: DATA_TESTS in check.py), with the build tree unset. A test that needs a build tree
# (KPNP_BUILD_DIR, like the real-fragment case of tools.subjects) skips there; the subjects pass after each preset
# step runs the same command on the tree. A plain ctest still runs all five.
# They make their scratch trees in the system temp folder (KPNP_TEST_TMP overrides it when set in the environment):
# not under the build tree, because a build tree on a Windows drive seen from WSL makes every file operation slow and
# tools.model copies a git fixture tree per case. KPNP_BUILD_DIR names this build tree. tools.subjects reads the junit/<test>.xml files of the acutest programs, so it requires the
# fixture kpnp_junit that each of them sets up (ctest runs them first).
set(kpnp_tools_env "KPNP_BUILD_DIR=${CMAKE_BINARY_DIR}")
kpnp_add_py_test(NAME tools.model SCRIPT "${PROJECT_SOURCE_DIR}/tools/tests/test_check_model.py" LABELS tools)
kpnp_add_py_test(NAME tools.check SCRIPT "${PROJECT_SOURCE_DIR}/tools/tests/test_check.py" LABELS tools)
kpnp_add_py_test(NAME tools.subjects SCRIPT "${PROJECT_SOURCE_DIR}/tools/tests/test_check_subjects.py" LABELS tools)
kpnp_add_py_test(NAME tools.layout SCRIPT "${PROJECT_SOURCE_DIR}/tools/tests/test_gen_layout_asserts.py" LABELS tools)
kpnp_add_py_test(NAME tools.api_lock SCRIPT "${PROJECT_SOURCE_DIR}/tools/tests/test_gen_api_lock.py" LABELS tools)
foreach(test tools.model tools.check tools.subjects)
	if(TEST ${test})
		set_tests_properties(${test} PROPERTIES ENVIRONMENT "${kpnp_tools_env}" TIMEOUT 300)
	endif()
endforeach()
if(TEST tools.subjects)
	set_tests_properties(tools.subjects PROPERTIES FIXTURES_REQUIRED kpnp_junit)
endif()
