/* SPDX-License-Identifier: GPL-2.0-or-later */
/* nc_cstr_as_name: a C string is not a kpnp_name. The breach is on line 9000. */

#include "kpnp/types.h"

static void take_name(kpnp_name s)
{
	(void)s;
}

void nc_entry(void);

void nc_entry(void)
{
	kpnp_name n = { 0, { 0 } };

#ifdef KPNP_NC_BREACH
#line 9000
	take_name("abc");
#else
	take_name(n);
#endif
	(void)n;
}
