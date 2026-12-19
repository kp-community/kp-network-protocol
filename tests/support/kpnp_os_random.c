/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "kpnp_os_random.h"

#include <string.h>

#include "kpnp_os_random_system.h"

static kpnp_result os_fill(void *ctx, kpnp_mspan out)
{
	(void)ctx;
	if (out.n == 0u) {
		return KPNP_OK;
	}
	if (out.p == NULL) {
		return KPNP_E_INVALID;
	}
	return kpnp_os_random_system(out.p, out.n) ? KPNP_OK : KPNP_E_RANDOM;
}

void kpnp_os_random_init(kpnp_random *r)
{
	memset(r, 0, sizeof *r);
	r->size = (uint32_t)sizeof *r;
	r->fill = os_fill;
}
