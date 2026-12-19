/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "base/kpnp_bytes.h"
#include "base/kpnp_names.h"
#include "kpnp/types.h"

size_t kpnp_header_room(kpnp_span s)
{
	return kpnp_bytes_left(s);
}
