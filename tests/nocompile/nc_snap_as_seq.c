/* SPDX-License-Identifier: GPL-2.0-or-later */
/* nc_snap_as_seq: a kpnp_snap_num is not a kpnp_seq. The breach is on line 9000. */

#include "kpnp/types.h"

static void take_seq(kpnp_seq s)
{
	(void)s;
}

void nc_entry(void);

void nc_entry(void)
{
	kpnp_snap_num n = kpnp_snap_num_of(1u);
#ifdef KPNP_NC_BREACH
#line 9000
	take_seq(n);
#else
	take_seq(kpnp_seq_of(n.v));
#endif
}
