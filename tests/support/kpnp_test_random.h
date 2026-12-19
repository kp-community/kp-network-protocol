/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The test adapter of port K3: a seeded generator (splitmix64, the generator of kpnp_test_rand.h, shared with the
   unit tests), so a run is reproducible, with a way to fail the Nth call. Each call to fill takes one 64-bit draw
   for each 8 bytes of the span (the last draw partly used) and writes it least significant byte first. Not part
   of the library, and not unpredictable: never an adapter for a real endpoint. Single-threaded: one thread at a
   time uses an adapter object and the random source it hands out. */

#ifndef KPNP_TEST_RANDOM_H
#define KPNP_TEST_RANDOM_H

#include <stddef.h>
#include <stdint.h>

#include "kpnp/ports.h"

typedef struct kpnp_test_random {
	kpnp_random port;   /* hand &r->port to the library */
	uint64_t state;     /* the generator's state: the seed before the first draw */
	size_t calls;       /* calls to fill, failed ones included */
	size_t fail_at;     /* 0: never; N: the Nth call returns KPNP_E_RANDOM (once) and writes nothing */
} kpnp_test_random;

void kpnp_test_random_init(kpnp_test_random *r, uint64_t seed, size_t fail_at);

#endif /* KPNP_TEST_RANDOM_H */
