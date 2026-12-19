/* SPDX-License-Identifier: GPL-2.0-or-later */
/* nc_int_as_tick: a bare integer is not a kpnp_tick. The breach is on line 9000. */

#include "kpnp/types.h"

static void take_tick(kpnp_tick s)
{
	(void)s;
}

void nc_entry(void);

void nc_entry(void)
{
	uint64_t x = 7u;
#ifdef KPNP_NC_BREACH
#line 9000
	take_tick(x);
#else
	take_tick(kpnp_tick_of(x));
#endif
}
