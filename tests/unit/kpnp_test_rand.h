/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The seeded generator every unit test uses (splitmix64): the same seed gives the same values on every compiler.
   Draw once per statement: the order in which one expression evaluates two draws is unspecified. */

#ifndef KPNP_TEST_RAND_H
#define KPNP_TEST_RAND_H

#include <stdint.h>

typedef struct kpnp_test_rand {
	uint64_t state;
} kpnp_test_rand;

static inline kpnp_test_rand kpnp_test_rand_seed(uint64_t seed)
{
	kpnp_test_rand r;

	r.state = seed;
	return r;
}

/* The next 64-bit value. */
static inline uint64_t kpnp_test_rand_next(kpnp_test_rand *r)
{
	uint64_t z;

	r->state += UINT64_C(0x9E3779B97F4A7C15);
	z = r->state;
	z = (z ^ (z >> 30)) * UINT64_C(0xBF58476D1CE4E5B9);
	z = (z ^ (z >> 27)) * UINT64_C(0x94D049BB133111EB);
	return z ^ (z >> 31);
}

#endif /* KPNP_TEST_RAND_H */
