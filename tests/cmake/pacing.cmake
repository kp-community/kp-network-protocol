# SPDX-License-Identifier: GPL-2.0-or-later
# unit.pacing: size and rate (white-box): the bucket, the limits before the HELLO, the credit of empty datagrams,
# the keep-alive, idle and CLOSE times, and the counts.
kpnp_add_test(NAME unit.pacing SOURCES unit/test_pacing.c LABELS "unit;pacing" INTERNAL)
