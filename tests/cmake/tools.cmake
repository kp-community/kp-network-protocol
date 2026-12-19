# SPDX-License-Identifier: GPL-2.0-or-later
# tools.model: the model check against planted breaches (tools/tests/test_check_model.py).
# tools.check: the check command's presets, gates and results (tools/tests/test_check.py).
# Both make their scratch trees under KPNP_TEST_TMP (the test creates the folder). tools.model copies the fixture
# tree once per case, which is slow on a Windows drive seen from WSL: it gets a longer timeout.
set(kpnp_tools_tmp "${CMAKE_BINARY_DIR}/tools-tests")
kpnp_add_py_test(NAME tools.model SCRIPT "${PROJECT_SOURCE_DIR}/tools/tests/test_check_model.py" LABELS tools)
kpnp_add_py_test(NAME tools.check SCRIPT "${PROJECT_SOURCE_DIR}/tools/tests/test_check.py" LABELS tools)
foreach(test tools.model tools.check)
	if(TEST ${test})
		set_tests_properties(${test} PROPERTIES ENVIRONMENT "KPNP_TEST_TMP=${kpnp_tools_tmp}" TIMEOUT 300)
	endif()
endforeach()
