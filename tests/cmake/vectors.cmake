# SPDX-License-Identifier: GPL-2.0-or-later
# The vector driver and the C testee (vectors/README.md, the pipe protocol):
#   kpnp-testee     libkpnp behind the pipe protocol: tests/vectors/kpnp_testee.c (the ops and the tables of routes),
#                   testee_pipe.c (the loop that reads requests and writes answers, which kpnp-dtestee shares),
#                   testee_lit.c (literals and answers) and one file for each vector area, testee_<area>.c. It links
#                   kpnp_internal and includes public headers only, but for the schema of a level (sm/kpnp_schema.h),
#                   which judges the rules across messages of decl-class. testee_rec_ctx.c holds the record half's
#                   context (classes, tables, baselines, start rows).
#   vectors.driver  tools/kpnp_vectors.py against a fake testee written in Python: the path check, every status of the
#                   protocol, a testee that does not flush, CRLF, the replay of a setup, the assembly of a base, the
#                   junit file and the other commands (tools/tests/test_kpnp_vectors.py)
#   vectors.c       every vector of vectors/ against kpnp-testee: python tools/kpnp_vectors.py check --testee ...
#                   --junit junit/vectors.c.xml; an answer "unsupported" is pending and a failure only for the areas
#                   named by --require, which are the areas whose codecs are built
# vectors.driver carries the label tools (tools/check.py runs it once per OS); vectors.c carries the label vectors and
# runs for every preset.

# The draft the vectors are written for: the one the first lines of vectors/README.md name, which the driver reads too.
file(STRINGS "${PROJECT_SOURCE_DIR}/vectors/README.md" kpnp_vectors_draft_line REGEX "Draft -[0-9]+" LIMIT_COUNT 1)
if(NOT kpnp_vectors_draft_line MATCHES "Draft (-[0-9]+)")
	message(FATAL_ERROR "kpnp: vectors/README.md names no draft")
endif()
set(kpnp_vectors_draft "${CMAKE_MATCH_1}")

set(kpnp_testee_sources
	vectors/kpnp_testee.c
	vectors/testee_lit.c
	vectors/testee_pipe.c
	vectors/testee_prim.c
	vectors/testee_header.c
	vectors/testee_frame.c
	vectors/testee_connect.c
	vectors/testee_stuffed.c
	vectors/testee_gamebytes.c
	vectors/testee_demo.c
	vectors/testee_control.c
	vectors/testee_decl_level.c
	vectors/testee_payload_misc.c
	vectors/testee_rec_ctx.c
	vectors/testee_record.c
	vectors/testee_decl_class.c
	vectors/testee_payload.c)
add_executable(kpnp-testee ${kpnp_testee_sources})
target_link_libraries(kpnp-testee PRIVATE kpnp_internal)
target_include_directories(kpnp-testee PRIVATE "${PROJECT_SOURCE_DIR}/tests/vectors")
target_compile_definitions(kpnp-testee PRIVATE "TV_DRAFT=\"${kpnp_vectors_draft}\"")
set_target_properties(kpnp-testee PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin")
kpnp_target_flags(kpnp-testee)

kpnp_add_py_test(NAME vectors.driver SCRIPT "${PROJECT_SOURCE_DIR}/tools/tests/test_kpnp_vectors.py" LABELS tools)
set_tests_properties(vectors.driver PROPERTIES TIMEOUT 120)

# The areas of vectors/core that must have no vector pending, one to a line in the order of the files: a change that
# builds a codec removes the "#" of its area's line (an area with a "#" has a codec that is not built yet).
set(kpnp_vectors_required
	connect
	control
	decl-class
	decl-level
	demo
	frame
	header
	payload
	payload-misc
	prim
	record
	stuffed)
list(JOIN kpnp_vectors_required "," kpnp_vectors_required_list)
kpnp_add_py_test(NAME vectors.c SCRIPT "${PROJECT_SOURCE_DIR}/tools/kpnp_vectors.py"
	ARGS check --testee "$<TARGET_FILE:kpnp-testee>" --junit "${PROJECT_BINARY_DIR}/junit/vectors.c.xml"
	--require "${kpnp_vectors_required_list}" -- "${PROJECT_SOURCE_DIR}/vectors" LABELS vectors)
