/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The least round-trip sample of a recent window, declared in sm/kpnp_rttmin.h. */

#include "sm/kpnp_rttmin.h"

static kpnp_dur_us lesser(kpnp_dur_us a, kpnp_dur_us b)
{
	return kpnp_dur_lt(b, a) ? b : a;
}

/* Whether now is at least d past t; a sum that passes the end of time is never reached. */
static bool reached(kpnp_time_us now, kpnp_time_us t, uint64_t d)
{
	kpnp_time_us at;

	return kpnp_time_add(t, kpnp_dur_of(d), &at) && !kpnp_time_lt(now, at);
}

void kpnp_rttmin_add(kpnp_rttmin *m, kpnp_dur_us sample, kpnp_time_us now)
{
	if (!m->has_cur || reached(now, m->start, 2u * KPNP_RTTMIN_WINDOW_US)) {
		m->start = now;
		m->cur = sample;
		m->has_cur = true;
		m->has_prev = false;
	} else if (reached(now, m->start, KPNP_RTTMIN_WINDOW_US)) {
		m->prev = m->cur;
		m->has_prev = true;
		(void)kpnp_time_add(m->start, kpnp_dur_of(KPNP_RTTMIN_WINDOW_US), &m->start); /* fits: reached */
		m->cur = sample;
	} else {
		m->cur = lesser(m->cur, sample);
	}
}

bool kpnp_rttmin_least(const kpnp_rttmin *m, kpnp_dur_us *least)
{
	if (!m->has_cur) {
		return false;
	}
	*least = m->has_prev ? lesser(m->cur, m->prev) : m->cur;
	return true;
}
