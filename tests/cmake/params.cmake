# SPDX-License-Identifier: GPL-2.0-or-later
# unit.params: the HELLO, PARAM and extension state of a connection (white-box): offered versions, ranges and the
# rate floor, extension intersection and blocks, the hash-fetch base URLs, PARAM and the snapshot interval.
kpnp_add_test(NAME unit.params SOURCES unit/test_params.c LABELS "unit;params" INTERNAL)
