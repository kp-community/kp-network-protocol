# SPDX-License-Identifier: GPL-2.0-or-later
# unit.delivery_bridge: delivery bridge helpers and kpnp_cmd_is_p32_signon (white-box).
# unit.bind_expand: public field/class binding expander and kpnp_bind_compile integration (white-box).
kpnp_add_test(NAME unit.delivery_bridge SOURCES unit/test_delivery_bridge.c support/kpnp_test_dgram.c
	LABELS "unit;delivery" INTERNAL)
kpnp_add_test(NAME unit.bind_expand SOURCES unit/test_bind_expand.c
	LABELS "unit;endpoint" INTERNAL)
