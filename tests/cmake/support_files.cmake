# SPDX-License-Identifier: GPL-2.0-or-later
# unit.support_files: the file helpers the tests of the files area share (support/kpnp_test_files.h): the bytes of a
# file by seed, entry and offset, its hash, the entries made for it and the MANIFEST body that lists entries.
kpnp_add_test(NAME unit.support_files SOURCES unit/test_support_files.c support/kpnp_test_files.c LABELS "unit;files"
	INTERNAL)
