/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The least round-trip sample of a recent window, declared in sm/kpnp_rttmin.h. The window is not applied yet: the
   least of every sample is kept, whatever the time. */

#include "sm/kpnp_rttmin.h"

void kpnp_rttmin_add(kpnp_rttmin *m, kpnp_dur_us sample, kpnp_time_us now)
{
	(void)now;
	if (!m->has_cur || kpnp_dur_lt(sample, m->cur)) {
		m->cur = sample;
		m->has_cur = true;
	}
}

bool kpnp_rttmin_least(const kpnp_rttmin *m, kpnp_dur_us *least)
{
	if (!m->has_cur) {
		return false;
	}
	*least = m->cur;
	return true;
}
