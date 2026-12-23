# SPDX-License-Identifier: GPL-2.0-or-later
# The session vectors of the endpoints (vectors/README.md, "Session vectors" and "The session pipe"):
#   kpnp-etestee       a server or a client of libkpnp behind the session pipe: tests/vectors/kpnp_etestee.c, with the
#                      literal and pipe code of the codec testee. It links kpnp and includes public headers only.
#   vectors.sdriver    tools/tests/test_kpnp_sdriver.py: the session grammar of tools/kpnp_vecfmt.py, the session check of
#                      tools/kpnp_xvec.py, and tools/kpnp_vectors.py xcheck against a fake testee
#   vectors.s          xcheck of vectors/session against kpnp-etestee, every area required; session_known_faults.txt
#                      names the vectors the library is known to fail
#   vectors.etestee_files, vectors.etestee_files_resume
#                      tests/vectors/test_etestee_files.py: a file fetched in-band through two kpnp-etestee
#                      processes joined by the script, from offset 0 and resumed after 100 bytes held
# vectors.sdriver carries the label tools (tools/check.py runs it once per OS); vectors.s carries the label vectors and
# runs for every preset. TV_DRAFT is the draft vectors.cmake reads, which comes before this fragment.
kpnp_add_py_test(NAME vectors.sdriver SCRIPT "${PROJECT_SOURCE_DIR}/tools/tests/test_kpnp_sdriver.py" LABELS tools
	TIMEOUT 120)

add_executable(kpnp-etestee vectors/kpnp_etestee.c vectors/testee_lit.c vectors/testee_pipe.c)
target_link_libraries(kpnp-etestee PRIVATE kpnp)
target_include_directories(kpnp-etestee PRIVATE "${PROJECT_SOURCE_DIR}/tests/vectors")
target_compile_definitions(kpnp-etestee PRIVATE "TV_DRAFT=\"${kpnp_vectors_draft}\"")
set_target_properties(kpnp-etestee PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin")
kpnp_target_flags(kpnp-etestee)

kpnp_add_py_test(NAME vectors.s SCRIPT "${PROJECT_SOURCE_DIR}/tools/kpnp_vectors.py"
	ARGS xcheck --testee "$<TARGET_FILE:kpnp-etestee>" --junit "${PROJECT_BINARY_DIR}/junit/vectors.s.xml"
	--require session --expect-fail "${PROJECT_SOURCE_DIR}/tests/vectors/session_known_faults.txt"
	-- "${PROJECT_SOURCE_DIR}/vectors/session" LABELS vectors TIMEOUT 300)

kpnp_add_py_test(NAME vectors.etestee_files SCRIPT "${PROJECT_SOURCE_DIR}/tests/vectors/test_etestee_files.py"
	ARGS "$<TARGET_FILE:kpnp-etestee>" LABELS vectors TIMEOUT 120)
kpnp_add_py_test(NAME vectors.etestee_files_resume SCRIPT "${PROJECT_SOURCE_DIR}/tests/vectors/test_etestee_files.py"
	ARGS "$<TARGET_FILE:kpnp-etestee>" --resume 100 LABELS vectors TIMEOUT 120)
