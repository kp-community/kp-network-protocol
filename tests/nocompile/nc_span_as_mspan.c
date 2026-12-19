/* SPDX-License-Identifier: GPL-2.0-or-later */
/* nc_span_as_mspan: a kpnp_span is not a kpnp_mspan. The breach is on line 9000. */

#include "kpnp/types.h"

static void take_mspan(kpnp_mspan s)
{
	(void)s;
}

void nc_entry(void);

void nc_entry(void)
{
	uint8_t buf[4] = { 0 };
	kpnp_mspan m = kpnp_mspan_of(buf, sizeof buf);
	kpnp_span sp = kpnp_mspan_const(m);
#ifdef KPNP_NC_BREACH
#line 9000
	take_mspan(sp);
#else
	take_mspan(m);
#endif
	(void)sp;
}
