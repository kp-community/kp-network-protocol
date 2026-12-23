# SPDX-License-Identifier: GPL-2.0-or-later
# unit.api_demo: the demo player's calls (13) through the public interface alone.
kpnp_add_test(NAME unit.api_demo SOURCES api/test_api_demo.c LABELS "unit;api;demo" LINK kpnp_test_support)
