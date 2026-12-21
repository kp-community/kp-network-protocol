# SPDX-License-Identifier: GPL-2.0-or-later
# unit.delivery_args: the argument rules and sizes of the private delivery headers (white-box).
kpnp_add_test(NAME unit.delivery_args SOURCES unit/test_delivery_args.c LABELS "unit;delivery" INTERNAL)
