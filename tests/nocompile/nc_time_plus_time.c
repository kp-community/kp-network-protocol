/* SPDX-License-Identifier: GPL-2.0-or-later */
/* nc_time_plus_time: two points in time cannot be added. The breach is on line 9000. */

#include "kpnp/types.h"

static void take_time(kpnp_time_us s)
{
	(void)s;
}

void nc_entry(void);

void nc_entry(void)
{
	kpnp_time_us t1 = kpnp_time_of(1u);
#ifdef KPNP_NC_BREACH
	kpnp_time_us t2 = kpnp_time_of(2u);
#line 9000
	take_time(t1 + t2);
#else
	kpnp_dur_us d = kpnp_dur_of(3u);
	kpnp_time_us out = t1;

	if (kpnp_time_add(t1, d, &out)) {
		take_time(out);
	}
#endif
}
