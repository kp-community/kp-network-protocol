# SPDX-License-Identifier: GPL-2.0-or-later
# unit.oob: the connectionless packets of the connect exchange (tests/support/kpnp_test_oob.h), against the bytes of
# 4.1 to 4.3 written out in the test. Black box: the helper needs only the public header.
kpnp_add_test(NAME unit.oob SOURCES unit/test_oob.c support/kpnp_test_oob.c LABELS "unit;oob")
