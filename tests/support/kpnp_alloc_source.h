/* SPDX-License-Identifier: GPL-2.0-or-later */
/* An arena chunk source (kpnp_chunk_source) over an allocator of port K2: take allocates the chunk, give_back
   releases it. The shape an endpoint gives its arenas, here for the tests of the arena and of the sweep. Two
   options try what the chunk source interface leaves open: a chunk larger than asked, and a chunk off the
   allocator's alignment. Not part of the library. */

#ifndef KPNP_ALLOC_SOURCE_H
#define KPNP_ALLOC_SOURCE_H

#include <stdbool.h>
#include <stddef.h>

#include "kpnp/arena.h"
#include "kpnp/ports.h"

typedef struct kpnp_alloc_source {
	kpnp_chunk_source source;   /* hand &s->source to kpnp_arena_config */
	const kpnp_allocator *alloc;
	size_t extra;               /* bytes handed out beyond what take was asked for (0 by default) */
	bool odd;                   /* each chunk starts one byte past an address of KPNP_ALIGN_MAX (false by default) */
	size_t taken;               /* chunks handed out */
	size_t given;               /* chunks given back */
	size_t last_min;            /* min_bytes of the last call to take */
} kpnp_alloc_source;

/* alloc must outlive the source and every arena that uses it. */
void kpnp_alloc_source_init(kpnp_alloc_source *s, const kpnp_allocator *alloc);

#endif /* KPNP_ALLOC_SOURCE_H */
