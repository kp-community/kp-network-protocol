/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <string.h>

#include "base/kpnp_names.h"

kpnp_result kpnp_name_parse(kpnp_span s, kpnp_name *out)
{
	if (s.n == 0 || s.n > 63)
		return KPNP_E_SHORT;
	memcpy(out->text, s.p, s.n);
	out->len = (uint8_t)s.n;
	return KPNP_OK;
}
