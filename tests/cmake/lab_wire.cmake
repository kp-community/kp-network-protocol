# SPDX-License-Identifier: GPL-2.0-or-later
# The performance lab's wire accountant (tools/kpnp_lab_wire.py):
#   tools.lab_wire  the accountant on captures built by hand from the bytes of vectors/core: the breakdown of every
#                   message, field and header, the findings of a capture that is not right, and every what-if
#                   (tools/tests/test_kpnp_lab_wire.py). Nothing is built or run.
#   lab.wire_live   kpnp-esim lab on a scenario with every client captured, then the accountant on the capture: the
#                   C side's counters and the accountant's agree, both ways (tools/tests/test_kpnp_lab_wire_live.py;
#                   its files go to this folder of the build tree)
kpnp_add_py_test(NAME tools.lab_wire SCRIPT "${PROJECT_SOURCE_DIR}/tools/tests/test_kpnp_lab_wire.py" LABELS tools)
kpnp_add_py_test(NAME lab.wire_live SCRIPT "${PROJECT_SOURCE_DIR}/tools/tests/test_kpnp_lab_wire_live.py"
	ARGS "$<TARGET_FILE:kpnp-esim>" "${PROJECT_SOURCE_DIR}/tests/sim/endpoint/scenarios/repl-8-level.txt"
	"${CMAKE_CURRENT_BINARY_DIR}/lab_wire_live" LABELS "perf;lab" TIMEOUT 300)
