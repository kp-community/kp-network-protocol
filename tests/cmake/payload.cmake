# SPDX-License-Identifier: GPL-2.0-or-later
# unit.payload: the bodies of SNAP, EVENT, INPUT and CEVENT (kpnp/codec/payload.h), over the classes of Appendix A.2.
kpnp_add_test(NAME unit.payload SOURCES unit/test_payload.c LABELS "unit;payload" INTERNAL LINK kpnp_test_a2)
