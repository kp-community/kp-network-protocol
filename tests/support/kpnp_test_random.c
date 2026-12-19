/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "kpnp_test_random.h"

#include <string.h>

#include "kpnp_test_rand.h"

static kpnp_result tr_fill(void *ctx, kpnp_mspan out)
{
	kpnp_test_random *r = (kpnp_test_random *)ctx;
	kpnp_test_rand g;
	size_t done = 0u;

	r->calls++;
	if (r->fail_at != 0u && r->calls == r->fail_at) {
		return KPNP_E_RANDOM;
	}
	if (out.n != 0u && out.p == NULL) {
		return KPNP_E_INVALID;
	}
	g = kpnp_test_rand_seed(r->state);
	while (done < out.n) {
		uint64_t v = kpnp_test_rand_next(&g);
		size_t i;

		for (i = 0; i < 8u && done < out.n; i++) {
			out.p[done++] = (uint8_t)(v & 0xFFu);
			v >>= 8;
		}
	}
	r->state = g.state;
	return KPNP_OK;
}

void kpnp_test_random_init(kpnp_test_random *r, uint64_t seed, size_t fail_at)
{
	memset(r, 0, sizeof *r);
	r->port.size = (uint32_t)sizeof r->port;
	r->port.ctx = r;
	r->port.fill = tr_fill;
	r->state = seed;
	r->fail_at = fail_at;
}
