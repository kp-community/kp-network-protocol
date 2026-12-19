# SPDX-License-Identifier: GPL-2.0-or-later
kpnp_add_test(NAME unit.version SOURCES unit/test_version.c LABELS "unit;version")
kpnp_add_header_check(HEADER kpnp/export.h)
kpnp_add_header_check(HEADER kpnp/version.h)
