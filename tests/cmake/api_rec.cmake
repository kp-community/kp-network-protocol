# SPDX-License-Identifier: GPL-2.0-or-later
# unit.api_rec: the recorder's calls (13) through the public interface alone, on a real client.
kpnp_add_test(NAME unit.api_rec SOURCES api/test_api_rec.c api/api_real.c LABELS "unit;api;demo" LINK kpnp_test_support)
