# SPDX-License-Identifier: GPL-2.0-or-later
# unit.demo_play: the demo player (13) over demos written by hand (support/kpnp_test_demo.h), through the public
# interface alone, on the counting allocator.
kpnp_add_test(NAME unit.demo_play SOURCES unit/test_demo_play.c support/kpnp_test_alloc.c LABELS "unit;demo"
	LINK kpnp_test_demo)
