/* SPDX-License-Identifier: GPL-2.0-or-later */
/* nc_time_as_dur: a kpnp_time_us is not a kpnp_dur_us. The breach is on line 9000. */

#include "kpnp/types.h"

static void take_dur(kpnp_dur_us s)
{
	(void)s;
}

void nc_entry(void);

void nc_entry(void)
{
	kpnp_time_us t = kpnp_time_of(1u);
#ifdef KPNP_NC_BREACH
#line 9000
	take_dur(t);
#else
	take_dur(kpnp_dur_of(t.v));
#endif
}
