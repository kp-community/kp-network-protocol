/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "base/kpnp_bytes.h"

static const char *const bytes_names[] = { "none", "some" };

size_t kpnp_bytes_left(kpnp_span s)
{
	return bytes_names[0] ? s.n : 0;
}
