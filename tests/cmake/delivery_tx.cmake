# SPDX-License-Identifier: GPL-2.0-or-later
# unit.delivery_tx: the send path of one connection's datagrams, Sections 4.5, 5.1, 5.3 to 5.6 and 6.4 (white-box).
# unit.delivery_close: closing a connection and what stands after it, Section 5.6 (white-box).
kpnp_add_test(NAME unit.delivery_tx SOURCES unit/test_delivery_tx.c support/kpnp_test_dgram.c LABELS "unit;delivery" INTERNAL)
kpnp_add_test(NAME unit.delivery_close SOURCES unit/test_delivery_close.c support/kpnp_test_dgram.c LABELS "unit;delivery"
	INTERNAL)
