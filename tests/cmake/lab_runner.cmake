# SPDX-License-Identifier: GPL-2.0-or-later
# The performance lab's runner (tools/kpnp_lab.py):
#   tools.lab_runner  the cross-repeat median with an interrupted tick voted out, the determinism rules, the noise a
#                     change must clear, the pairing of two builds, the refusals of the engine join, the tables, the
#                     validator and the profile summaries, on fixture files and a host that writes what kpnp-esim
#                     would (tools/tests/test_kpnp_lab.py). Nothing is built or run.
#   lab.esim_smoke    the scene template `normal` filled for 8 clients and 10 s, run once by kpnp-esim lab (untimed,
#                     the judge and the trace on, the counting allocator), and the file it wrote validated against
#                     the results schema (kpnp_lab.py smoke; its files go to this folder of the build tree)
kpnp_add_py_test(NAME tools.lab_runner SCRIPT "${PROJECT_SOURCE_DIR}/tools/tests/test_kpnp_lab.py" LABELS tools)
kpnp_add_py_test(NAME lab.esim_smoke SCRIPT "${PROJECT_SOURCE_DIR}/tools/kpnp_lab.py"
	ARGS smoke --esim "$<TARGET_FILE:kpnp-esim>" --out "${CMAKE_CURRENT_BINARY_DIR}/lab_esim_smoke" --scene normal
	--clients 8 --seconds 10 LABELS "perf;lab" TIMEOUT 300)
