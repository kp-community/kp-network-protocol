# SPDX-License-Identifier: GPL-2.0-or-later
# unit.snapdec: the client's snapshot decoder (sm/kpnp_snapdec.h) against the reference model, on the classes of
# Appendix A.2 and of a classic level (white-box). It shares the oracle of the fuzz target (fuzz/fuzz_snapdec_oracle.h).
kpnp_add_test(NAME unit.snapdec SOURCES unit/test_snapdec.c support/kpnp_test_classic.c support/kpnp_test_alloc.c
	support/kpnp_alloc_source.c LABELS "unit;snapdec" INTERNAL LINK kpnp_test_a2 kpnp_test_refmodel)
target_include_directories(t_unit_snapdec PRIVATE "${PROJECT_SOURCE_DIR}/tests/api" "${PROJECT_SOURCE_DIR}/fuzz")
