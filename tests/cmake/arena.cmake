# SPDX-License-Identifier: GPL-2.0-or-later
kpnp_add_test(NAME unit.arena SOURCES unit/test_arena.c LABELS "unit;arena" LINK kpnp_test_support)
kpnp_add_header_check(HEADER kpnp/arena.h)
