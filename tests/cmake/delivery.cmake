# SPDX-License-Identifier: GPL-2.0-or-later
# unit.delivery: the receive path of one connection's datagrams, Sections 5.1, 5.3, 5.6 and 6.2 to 6.5 (white-box).
kpnp_add_test(NAME unit.delivery SOURCES unit/test_delivery.c support/kpnp_test_dgram.c LABELS "unit;delivery" INTERNAL)
