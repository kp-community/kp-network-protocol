/* SPDX-License-Identifier: GPL-2.0-or-later */
/* nc_seq16_to_seq: a kpnp_seq16 cannot be assigned to a kpnp_seq. The breach is on line 9000. */

#include "kpnp/types.h"

static void take_seq(kpnp_seq s)
{
	(void)s;
}

void nc_entry(void);

void nc_entry(void)
{
	kpnp_seq s = kpnp_seq_of(0u);
	kpnp_seq16 w = kpnp_seq16_of(1u);
#ifdef KPNP_NC_BREACH
#line 9000
	s = w;
#else
	s = kpnp_seq_of(w.v);
#endif
	take_seq(s);
}
