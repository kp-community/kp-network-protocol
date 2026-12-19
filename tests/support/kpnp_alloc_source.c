/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "kpnp_alloc_source.h"

#include <stdint.h>
#include <string.h>

/* Bytes allocated before the chunk: 1 when the source hands chunks out off the allocator's alignment. */
static size_t lead(const kpnp_alloc_source *s)
{
	return s->odd ? 1u : 0u;
}

static kpnp_mspan as_take(void *ctx, size_t min_bytes)
{
	kpnp_alloc_source *s = (kpnp_alloc_source *)ctx;
	size_t n = min_bytes + s->extra;
	uint8_t *p;

	s->last_min = min_bytes;
	if (min_bytes == 0u || n < min_bytes || n > KPNP_ALLOC_MAX - lead(s)) {
		return kpnp_mspan_of(NULL, 0u);
	}
	p = (uint8_t *)s->alloc->allocate(s->alloc->ctx, n + lead(s), KPNP_ALIGN_MAX);
	if (p == NULL) {
		return kpnp_mspan_of(NULL, 0u);
	}
	s->taken++;
	return kpnp_mspan_of(p + lead(s), n);
}

static void as_give_back(void *ctx, kpnp_mspan chunk)
{
	kpnp_alloc_source *s = (kpnp_alloc_source *)ctx;

	s->given++;
	s->alloc->release(s->alloc->ctx, chunk.p - lead(s), chunk.n + lead(s));
}

void kpnp_alloc_source_init(kpnp_alloc_source *s, const kpnp_allocator *alloc)
{
	memset(s, 0, sizeof *s);
	s->source.size = (uint32_t)sizeof s->source;
	s->source.ctx = s;
	s->source.take = as_take;
	s->source.give_back = as_give_back;
	s->alloc = alloc;
}
