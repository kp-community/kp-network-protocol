# SPDX-License-Identifier: GPL-2.0-or-later
# unit.streams, unit.streams_props: the two reliable streams (white-box).
kpnp_add_test(NAME unit.streams SOURCES unit/test_streams.c LABELS "unit;streams" INTERNAL)
kpnp_add_test(NAME unit.streams_props SOURCES unit/test_streams_props.c LABELS "unit;streams" INTERNAL)
