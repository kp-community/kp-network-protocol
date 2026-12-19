/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "k2_contract.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "kpnp_test_rand.h"

typedef struct block {
	uint8_t *p;
	size_t n;
	size_t align;
	uint8_t tag;
} block;

static const size_t sizes[] = {
	1, 2, 3, 5, 7, 8, 9, 15, 16, 17, 24, 31, 32, 33, 63, 64, 65, 100, 127, 128,
	255, 256, 257, 1000, 1024, 4095, 4096, 4097, 65535, 65536
};
static const size_t aligns[] = { 1, 2, 4, 8, 16 };

#define N_SIZES (sizeof sizes / sizeof sizes[0])
#define N_ALIGNS (sizeof aligns / sizeof aligns[0])
#define MAX_LIVE (N_SIZES * N_ALIGNS)
/* churn leaves out the two largest sizes (it takes hundreds of blocks; up to 4097 bytes is enough there) */
#define N_CHURN_SIZES (N_SIZES - 2u)
#define CHURN_ROUNDS 300u
#define CHURN_KEEP 8u
#define CHURN_KEEP_EVERY 40u

static bool block_intact(const block *b)
{
	size_t i;

	for (i = 0; i < b->n; i++) {
		if (b->p[i] != b->tag) {
			return false;
		}
	}
	return true;
}

static bool disjoint(const block *a, const block *b)
{
	return (uintptr_t)a->p + a->n <= (uintptr_t)b->p || (uintptr_t)b->p + b->n <= (uintptr_t)a->p;
}

/* Takes the block b describes (n, align and tag set) and writes its tag over it; false when the allocator
   returned NULL. */
static bool take(const kpnp_allocator *a, kpnp_test_check *c, block *b)
{
	b->p = (uint8_t *)a->allocate(a->ctx, b->n, b->align);
	KPNP_TEST_CHECK(c, b->p != NULL);
	if (b->p == NULL) {
		return false;
	}
	KPNP_TEST_CHECK(c, ((uintptr_t)b->p % b->align) == 0u);
	memset(b->p, b->tag, b->n);
	return true;
}

static size_t take_all(const kpnp_allocator *a, kpnp_test_check *c, block *live)
{
	size_t count = 0u;
	size_t si;
	size_t ai;

	for (ai = 0; ai < N_ALIGNS; ai++) {
		for (si = 0; si < N_SIZES; si++) {
			block *b = &live[count];

			b->n = sizes[si];
			b->align = aligns[ai];
			b->tag = (uint8_t)(count * 37u + 1u);
			if (take(a, c, b)) {
				count++;
			}
		}
	}
	return count;
}

static void check_all_live(kpnp_test_check *c, const block *live, size_t count)
{
	bool intact = true;
	bool apart = true;
	size_t i;
	size_t j;

	for (i = 0; i < count; i++) {
		intact = intact && block_intact(&live[i]);
		for (j = i + 1u; j < count; j++) {
			apart = apart && disjoint(&live[i], &live[j]);
		}
	}
	KPNP_TEST_CHECK(c, intact);
	KPNP_TEST_CHECK(c, apart);
}

static void release_one(const kpnp_allocator *a, block *b)
{
	a->release(a->ctx, b->p, b->n);
	b->p = NULL;
}

typedef enum release_order {
	AS_TAKEN,
	REVERSE,
	SHUFFLED,
	N_ORDERS
} release_order;

static void release_all(const kpnp_allocator *a, block *live, size_t count, release_order order)
{
	kpnp_test_rand g = kpnp_test_rand_seed(UINT64_C(0x4B32));
	size_t i;

	if (order == SHUFFLED) {
		for (i = count; i > 1u; i--) {
			size_t j = (size_t)(kpnp_test_rand_next(&g) % i);
			block t = live[i - 1u];

			live[i - 1u] = live[j];
			live[j] = t;
		}
	}
	for (i = 0; i < count; i++) {
		release_one(a, &live[order == REVERSE ? count - 1u - i : i]);
	}
}

static void many_live(const kpnp_allocator *a, kpnp_test_check *c)
{
	block live[MAX_LIVE];
	int order;

	for (order = AS_TAKEN; order < N_ORDERS; order++) {
		size_t count = take_all(a, c, live);

		KPNP_TEST_CHECK(c, count == MAX_LIVE);
		check_all_live(c, live, count);
		release_all(a, live, count, (release_order)order);
	}
}

/* One block at a time, many times, with a few kept: the memory is taken again after it was released. */
static void churn(const kpnp_allocator *a, kpnp_test_check *c)
{
	kpnp_test_rand g = kpnp_test_rand_seed(UINT64_C(0x2B));
	block keep[CHURN_KEEP];
	size_t kept = 0u;
	size_t round;

	for (round = 0; round < CHURN_ROUNDS; round++) {
		block b;

		b.n = sizes[(size_t)(kpnp_test_rand_next(&g) % N_CHURN_SIZES)];
		b.align = aligns[(size_t)(kpnp_test_rand_next(&g) % N_ALIGNS)];
		b.tag = (uint8_t)(round + 1u);
		if (!take(a, c, &b)) {
			break;
		}
		if (kept < CHURN_KEEP && round % CHURN_KEEP_EVERY == 0u) {
			keep[kept++] = b;
			continue;
		}
		KPNP_TEST_CHECK(c, block_intact(&b));
		release_one(a, &b);
	}
	check_all_live(c, keep, kept);
	release_all(a, keep, kept, REVERSE);
}

/* A request above KPNP_ALLOC_MAX is refused; a block given for it anyway is released again. */
static void too_large(const kpnp_allocator *a, kpnp_test_check *c)
{
	void *none = a->allocate(a->ctx, KPNP_ALLOC_MAX + 1u, 1u);

	KPNP_TEST_CHECK(c, none == NULL);
	if (none != NULL) {
		a->release(a->ctx, none, KPNP_ALLOC_MAX + 1u);
	}
}

/* An allocation the hook makes fail: NULL, with no other effect. */
static void hooked_failure(const kpnp_allocator *a, const kpnp_k2_fail_hook *hook, kpnp_test_check *c)
{
	block b;
	block after;
	void *none;

	b.n = 100u;
	b.align = 8u;
	b.tag = 0x6Du;
	if (!take(a, c, &b)) {
		return;
	}
	hook->fail_next(hook->ctx);
	none = a->allocate(a->ctx, 64u, 16u);
	KPNP_TEST_CHECK(c, none == NULL);
	if (none != NULL) {
		a->release(a->ctx, none, 64u);
	}
	KPNP_TEST_CHECK(c, block_intact(&b));
	after.n = 64u;
	after.align = 16u;
	after.tag = 0x2Eu;
	if (take(a, c, &after)) {
		KPNP_TEST_CHECK(c, disjoint(&b, &after) && block_intact(&b));
		release_one(a, &after);
	}
	release_one(a, &b);
}

static bool struct_ok(const kpnp_allocator *a, kpnp_test_check *c)
{
	KPNP_TEST_CHECK(c, a->size == (uint32_t)sizeof *a);
	KPNP_TEST_CHECK(c, a->pad == 0u);
	KPNP_TEST_CHECK(c, a->allocate != NULL && a->release != NULL);
	return a->size == (uint32_t)sizeof *a && a->allocate != NULL && a->release != NULL;
}

void kpnp_k2_contract(const kpnp_allocator *a, const kpnp_k2_fail_hook *hook, kpnp_test_check *out)
{
	kpnp_test_check_init(out);
	KPNP_TEST_CHECK(out, a != NULL);
	if (a == NULL || !struct_ok(a, out)) {
		return;
	}
	many_live(a, out);
	churn(a, out);
	too_large(a, out);
	if (hook != NULL) {
		KPNP_TEST_CHECK(out, hook->fail_next != NULL);
		if (hook->fail_next != NULL) {
			hooked_failure(a, hook, out);
		}
	}
}
