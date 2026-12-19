/* SPDX-License-Identifier: GPL-2.0-or-later */
/* nc_entity_eq_op: kpnp_entity has no == operator. The breach is on line 9000. */

#include "kpnp/types.h"

void nc_entry(void);

void nc_entry(void)
{
	kpnp_entity a = kpnp_entity_of(1u);
	kpnp_entity b = kpnp_entity_of(1u);
	bool same;
#ifdef KPNP_NC_BREACH
#line 9000
	same = (a == b);
#else
	same = kpnp_entity_eq(a, b);
#endif
	(void)same;
}
