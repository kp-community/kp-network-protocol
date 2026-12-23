# SPDX-License-Identifier: GPL-2.0-or-later
# unit.api_files: the manifest and the file calls (12) through the public interface alone, on real objects with no
# level, no connection or no level begun (each scenario states its result).
kpnp_add_test(NAME unit.api_files SOURCES api/test_api_files.c LABELS "unit;api")
