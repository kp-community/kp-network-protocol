# SPDX-License-Identifier: GPL-2.0-or-later
# unit.record: the records of snapshots, events, client events, commands and baselines (kpnp/codec/record.h), over the
# classes of Appendix A.2. unit.record_props: properties of diff, write and read over random schemas.
kpnp_add_test(NAME unit.record SOURCES unit/test_record.c LABELS "unit;record" INTERNAL LINK kpnp_test_a2)
kpnp_add_test(NAME unit.record_props SOURCES unit/test_record_props.c LABELS "unit;record" INTERNAL LINK kpnp_test_a2)
