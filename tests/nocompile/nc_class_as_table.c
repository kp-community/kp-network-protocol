/* SPDX-License-Identifier: GPL-2.0-or-later */
/* nc_class_as_table: a kpnp_class_id is not a kpnp_table_id. The breach is on line 9000. */

#include "kpnp/types.h"

static void take_table(kpnp_table_id s)
{
	(void)s;
}

void nc_entry(void);

void nc_entry(void)
{
	kpnp_class_id c = kpnp_class_id_of(1u);
#ifdef KPNP_NC_BREACH
#line 9000
	take_table(c);
#else
	take_table(kpnp_table_id_of(c.v));
#endif
}
