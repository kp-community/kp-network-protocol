/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "kpnp_malloc_alloc.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* the pointer malloc gave, kept before the block, and room to move the block up to its alignment */
#define OVERHEAD (sizeof(uint8_t *) + KPNP_ALIGN_MAX)

_Static_assert(SIZE_MAX - KPNP_ALLOC_MAX >= OVERHEAD, "a request the port allows, with the overhead, fits");

static bool request_ok(size_t bytes, size_t align)
{
	return bytes >= 1u && bytes <= KPNP_ALLOC_MAX && align >= 1u && align <= KPNP_ALIGN_MAX
		&& (align & (align - 1u)) == 0u;
}

/* The block starts after room for the pointer malloc gave, moved up to the alignment; that pointer sits just
   before the block, where release finds it. */
static void *ma_allocate(void *ctx, size_t bytes, size_t align)
{
	uint8_t *raw;
	uint8_t *p;

	(void)ctx;
	if (!request_ok(bytes, align)) {
		return NULL;
	}
	raw = (uint8_t *)malloc(bytes + OVERHEAD);
	if (raw == NULL) {
		return NULL;
	}
	p = raw + sizeof raw;
	p += (align - (size_t)((uintptr_t)p % align)) % align;
	memcpy(p - sizeof raw, &raw, sizeof raw);
	return p;
}

static void ma_release(void *ctx, void *p, size_t bytes)
{
	uint8_t *raw;

	(void)ctx;
	(void)bytes;
	memcpy(&raw, (uint8_t *)p - sizeof raw, sizeof raw);
	free(raw);
}

void kpnp_malloc_alloc_init(kpnp_allocator *a)
{
	memset(a, 0, sizeof *a);
	a->size = (uint32_t)sizeof *a;
	a->allocate = ma_allocate;
	a->release = ma_release;
}
