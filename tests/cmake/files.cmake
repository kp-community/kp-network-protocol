# SPDX-License-Identifier: GPL-2.0-or-later
# unit.files: the manifest table of a level and the client's answers to its entries (sm/kpnp_files.h), white-box.
# Its cost check is a count (the height of the duplicate tree after 30,000 paths); the TIMEOUT is a backstop only.
# unit.files_xfer: the client's fetch, the server's send, and the two joined.
kpnp_add_test(NAME unit.files SOURCES unit/test_files.c LABELS "unit;files" INTERNAL)
set_tests_properties(unit.files PROPERTIES TIMEOUT 30)
kpnp_add_test(NAME unit.files_xfer SOURCES unit/test_files_xfer.c LABELS "unit;files" INTERNAL)
