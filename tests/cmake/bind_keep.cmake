# SPDX-License-Identifier: GPL-2.0-or-later
# unit.bind_keep: the bytes a binding reads of the caller's row, and whether a row still holds a copy of them
# (src/codec/kpnp_bind.h).
kpnp_add_test(NAME unit.bind_keep SOURCES unit/test_bind_keep.c LABELS "unit;bind" INTERNAL LINK kpnp_test_a2)
