# SPDX-License-Identifier: GPL-2.0-or-later
# contract.files: the contract of the files adapter (contract/files_contract.h): what 12.2, 12.4 and 12.5 leave to the
# engine, shown on the memory adapter (support/kpnp_test_fileport.h) with a connector and a file system that are
# fakes in memory, and on the same adapter broken one rule at a time, which the suite must find. No socket. A real
# client and server (the harnesses of unit/) run one case, so the library's checks and the adapter's work together;
# the hash is the library's own, so the test is INTERNAL.
kpnp_add_test(NAME contract.files SOURCES contract/test_files_contract.c contract/files_contract.c
	support/kpnp_test_fileport.c support/kpnp_test_files.c unit/client_harness.c unit/server_harness.c
	unit/exchange_harness.c
	support/kpnp_test_dgram.c support/kpnp_test_alloc.c support/kpnp_test_random.c support/kpnp_test_check.c
	support/kpnp_malloc_alloc.c LABELS "contract;files" INTERNAL)
target_include_directories(t_contract_files PRIVATE "${PROJECT_SOURCE_DIR}/tests/unit"
	"${PROJECT_SOURCE_DIR}/tests/contract")
