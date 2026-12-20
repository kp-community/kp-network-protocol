/* SPDX-License-Identifier: GPL-2.0-or-later */
/* contract.k2: the contract of port K2 (k2_contract.h) on the counting test allocator and on the plain malloc
   adapter, the test allocator's own behaviour (counting, failing the Nth call, the budget, each kind of misuse it
   reports), and that the suite finds allocators that break the contract. */

#include <inttypes.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "kpnp_test_count.h"
#include "k2_contract.h"
#include "kpnp_malloc_alloc.h"
#include "kpnp_test_alloc.h"

/* The adapter holds a table of KPNP_TEST_ALLOC_SLOTS blocks: one object, in static storage. */
static kpnp_test_alloc ta;

static void *take(size_t n, size_t align)
{
	return ta.port.allocate(ta.port.ctx, n, align);
}

static void give(void *p, size_t n)
{
	ta.port.release(ta.port.ctx, p, n);
}

static void ta_fail_next(void *ctx)
{
	kpnp_test_alloc_fail_next((kpnp_test_alloc *)ctx);
}

static const kpnp_k2_fail_hook ta_hook = { &ta, ta_fail_next };

static void check_contract(const kpnp_allocator *a, const kpnp_k2_fail_hook *hook)
{
	kpnp_test_check c;

	kpnp_k2_contract(a, hook, &c);
	TEST_CHECK(c.checks > 100u);
	TEST_CHECK_(c.failed == 0u, "contract failed %" PRIu64 " of %" PRIu64 " checks, the first: %s",
		(uint64_t)c.failed, (uint64_t)c.checks, c.first);
}

static void test_allocator(void)
{
	char text[128];

	kpnp_test_alloc_init(&ta, 0u, 0u);
	check_contract(&ta.port, &ta_hook);
	kpnp_test_alloc_describe(&ta, text, sizeof text);
	TEST_CHECK_(kpnp_test_alloc_clean(&ta), "after the suite: %s", text);
	/* the guard and the hook each failed one call */
	TEST_CHECK(ta.calls > 400u && ta.failed == 2u && ta.peak_bytes > 100000u);
	TEST_CHECK(kpnp_test_alloc_drain(&ta) == 0u);
}

static void test_allocator_budget(void)
{
	kpnp_test_alloc_init(&ta, 0u, (size_t)8u << 20);
	check_contract(&ta.port, &ta_hook);
	TEST_CHECK(kpnp_test_alloc_clean(&ta));
	TEST_CHECK(ta.peak_bytes <= ta.budget);
	TEST_CHECK(kpnp_test_alloc_drain(&ta) == 0u);
}

static void malloc_adapter(void)
{
	kpnp_allocator a;

	kpnp_malloc_alloc_init(&a);
	check_contract(&a, NULL);
}

static void counters(void)
{
	void *p;
	void *q;

	kpnp_test_alloc_init(&ta, 0u, 0u);
	TEST_CHECK(ta.port.size == (uint32_t)sizeof ta.port && ta.port.pad == 0u && ta.port.ctx == &ta);
	p = take(100u, 8u);
	q = take(50u, 16u);
	TEST_CHECK(p != NULL && q != NULL && p != q);
	TEST_CHECK(ta.calls == 2u && ta.live_blocks == 2u && ta.live_bytes == 150u && ta.peak_bytes == 150u);
	TEST_CHECK((uintptr_t)p % 8u == 0u && (uintptr_t)q % 16u == 0u);
	give(p, 100u);
	TEST_CHECK(ta.live_blocks == 1u && ta.live_bytes == 50u && ta.peak_bytes == 150u && ta.releases == 1u);
	TEST_CHECK(!kpnp_test_alloc_clean(&ta));
	give(q, 50u);
	TEST_CHECK(kpnp_test_alloc_clean(&ta) && ta.misuse == 0u && ta.failed == 0u && ta.releases == 2u);
	TEST_CHECK(kpnp_test_alloc_drain(&ta) == 0u);
}

/* New blocks are not zero: a caller that assumes zeroed memory is found. */
static void not_zeroed(void)
{
	uint8_t *p;
	size_t i;
	bool filled = true;

	kpnp_test_alloc_init(&ta, 0u, 0u);
	p = (uint8_t *)take(100u, 8u);
	TEST_ASSERT(p != NULL);
	for (i = 0; i < 100u; i++) {
		filled = filled && p[i] != 0u;
	}
	TEST_CHECK(filled);
	give(p, 100u);
	TEST_CHECK(kpnp_test_alloc_clean(&ta) && kpnp_test_alloc_drain(&ta) == 0u);
}

#define FAIL_NTH_MAX 50u
#define FAIL_NTH_CALLS 60u

static void fail_nth(void)
{
	size_t n;

	for (n = 1u; n <= FAIL_NTH_MAX; n++) {
		void *blocks[FAIL_NTH_CALLS];
		size_t i;

		kpnp_test_alloc_init(&ta, n, 0u);
		for (i = 0; i < FAIL_NTH_CALLS; i++) {
			blocks[i] = take(i + 1u, 1u);
			TEST_CHECK_((blocks[i] == NULL) == (i + 1u == n), "call %" PRIu64 " of fail_at %" PRIu64,
				(uint64_t)(i + 1u), (uint64_t)n);
		}
		TEST_CHECK(ta.calls == FAIL_NTH_CALLS && ta.failed == 1u && ta.live_blocks == FAIL_NTH_CALLS - 1u);
		for (i = 0; i < FAIL_NTH_CALLS; i++) {
			if (blocks[i] != NULL) {
				give(blocks[i], i + 1u);
			}
		}
		TEST_CHECK(kpnp_test_alloc_clean(&ta));
	}
	TEST_CHECK(kpnp_test_alloc_drain(&ta) == 0u);
}

static void fail_next(void)
{
	void *p;

	kpnp_test_alloc_init(&ta, 0u, 0u);
	p = take(8u, 8u);
	kpnp_test_alloc_fail_next(&ta);
	TEST_CHECK(p != NULL && take(8u, 8u) == NULL && ta.failed == 1u);
	give(p, 8u);
	p = take(8u, 8u);
	TEST_CHECK(p != NULL);
	give(p, 8u);
	TEST_CHECK(kpnp_test_alloc_clean(&ta) && kpnp_test_alloc_drain(&ta) == 0u);
}

static void budget(void)
{
	void *a;
	void *b;
	void *c;
	void *d;

	kpnp_test_alloc_init(&ta, 0u, 1000u);
	a = take(600u, 8u);
	b = take(600u, 8u);
	TEST_CHECK(a != NULL && b == NULL && ta.live_bytes == 600u && ta.failed == 1u);
	c = take(400u, 8u);
	TEST_CHECK(c != NULL && ta.live_bytes == 1000u && ta.peak_bytes == 1000u);
	TEST_CHECK(take(1u, 1u) == NULL && ta.failed == 2u);
	give(a, 600u);
	d = take(600u, 8u);
	TEST_CHECK(d != NULL && ta.live_bytes == 1000u);
	TEST_CHECK(take(1001u, 1u) == NULL);
	give(c, 400u);
	give(d, 600u);
	TEST_CHECK(kpnp_test_alloc_clean(&ta) && ta.calls == 6u && ta.failed == 3u);
	TEST_CHECK(kpnp_test_alloc_drain(&ta) == 0u);
}

/* A request above KPNP_ALLOC_MAX fails without being misuse. */
static void too_large(void)
{
	kpnp_test_alloc_init(&ta, 0u, 0u);
	TEST_CHECK(take(KPNP_ALLOC_MAX + 1u, 1u) == NULL && ta.failed == 1u && ta.misuse == 0u);
	TEST_CHECK(kpnp_test_alloc_drain(&ta) == 0u);
}

/* ---- misuse: each kind is reported, and only it ---- */

/* The misuse bits after a block of 16 bytes at align 16 has had one byte at offset written, then been released. */
static uint32_t misuse_of_write(ptrdiff_t offset)
{
	uint8_t *p;
	uint32_t bits;

	kpnp_test_alloc_init(&ta, 0u, 0u);
	p = (uint8_t *)take(16u, 16u);
	if (p == NULL) {
		return 0xFFFFFFFFu;
	}
	p[offset] = 0u;
	give(p, 16u);
	bits = ta.misuse;
	(void)kpnp_test_alloc_drain(&ta);
	return bits;
}

static void misuse_overrun(void)
{
	TEST_CHECK(misuse_of_write(16) == KPNP_TEST_MISUSE_OVERRUN);
	TEST_CHECK(misuse_of_write(23) == KPNP_TEST_MISUSE_OVERRUN);
	TEST_CHECK(misuse_of_write(15) == 0u);
}

static void misuse_underrun(void)
{
	TEST_CHECK(misuse_of_write(-1) == KPNP_TEST_MISUSE_UNDERRUN);
	TEST_CHECK(misuse_of_write(-8) == KPNP_TEST_MISUSE_UNDERRUN);
	TEST_CHECK(misuse_of_write(0) == 0u);
}

static void misuse_size(void)
{
	void *p;

	kpnp_test_alloc_init(&ta, 0u, 0u);
	p = take(16u, 4u);
	give(p, 15u);
	TEST_CHECK(ta.misuse == KPNP_TEST_MISUSE_SIZE && ta.live_blocks == 0u);
	TEST_CHECK(kpnp_test_alloc_drain(&ta) == 0u);
}

static void misuse_twice(void)
{
	void *p;

	kpnp_test_alloc_init(&ta, 0u, 0u);
	p = take(16u, 4u);
	give(p, 16u);
	TEST_CHECK(ta.misuse == 0u);
	give(p, 16u);
	TEST_CHECK(ta.misuse == KPNP_TEST_MISUSE_TWICE && !kpnp_test_alloc_clean(&ta) && ta.live_blocks == 0u);
	TEST_CHECK(kpnp_test_alloc_drain(&ta) == 0u);
}

/* A second release after other blocks were taken in between: the released block's address is not handed out
   again, so the second release is still told from the release of a new block. */
static void misuse_twice_after_reuse(void)
{
	void *a;
	void *b;
	size_t i;

	kpnp_test_alloc_init(&ta, 0u, 0u);
	a = take(16u, 4u);
	give(a, 16u);
	b = take(16u, 4u);
	TEST_CHECK(a != NULL && b != NULL && b != a);
	give(a, 16u);
	TEST_CHECK(ta.misuse == KPNP_TEST_MISUSE_TWICE && ta.live_blocks == 1u);
	give(b, 16u);
	TEST_CHECK(ta.misuse == KPNP_TEST_MISUSE_TWICE && ta.live_blocks == 0u);

	/* and after the table has turned over almost once */
	kpnp_test_alloc_init(&ta, 0u, 0u);
	a = take(16u, 4u);
	give(a, 16u);
	for (i = 0; i + 1u < KPNP_TEST_ALLOC_SLOTS; i++) {
		b = take(16u, 4u);
		TEST_CHECK(b != a);
		give(b, 16u);
	}
	TEST_CHECK(ta.misuse == 0u);
	give(a, 16u);
	TEST_CHECK(ta.misuse == KPNP_TEST_MISUSE_TWICE && ta.live_blocks == 0u);
	TEST_CHECK(kpnp_test_alloc_drain(&ta) == 0u);
}

static void misuse_null(void)
{
	kpnp_test_alloc_init(&ta, 0u, 0u);
	give(NULL, 1u);
	TEST_CHECK(ta.misuse == KPNP_TEST_MISUSE_NULL);
	TEST_CHECK(kpnp_test_alloc_drain(&ta) == 0u);
}

static void misuse_unknown(void)
{
	uint8_t stack_byte = 0u;
	uint8_t *p;

	kpnp_test_alloc_init(&ta, 0u, 0u);
	give(&stack_byte, 1u);
	TEST_CHECK(ta.misuse == KPNP_TEST_MISUSE_UNKNOWN);
	/* a pointer inside a live block is not the block */
	kpnp_test_alloc_init(&ta, 0u, 0u);
	p = (uint8_t *)take(16u, 4u);
	give(p + 1, 15u);
	TEST_CHECK(ta.misuse == KPNP_TEST_MISUSE_UNKNOWN && ta.live_blocks == 1u);
	give(p, 16u);
	TEST_CHECK(ta.live_blocks == 0u && kpnp_test_alloc_drain(&ta) == 0u);
}

static void misuse_request(void)
{
	static const size_t bad[][2] = { { 0u, 1u }, { 8u, 3u }, { 8u, 32u }, { 8u, 0u } };
	size_t i;

	for (i = 0; i < COUNT_OF(bad); i++) {
		kpnp_test_alloc_init(&ta, 0u, 0u);
		TEST_CHECK_(take(bad[i][0], bad[i][1]) == NULL && ta.misuse == KPNP_TEST_MISUSE_REQUEST && ta.calls == 1u,
			"bytes %" PRIu64 ", align %" PRIu64, (uint64_t)bad[i][0], (uint64_t)bad[i][1]);
	}
	TEST_CHECK(kpnp_test_alloc_drain(&ta) == 0u);
}

static void misuse_table_full(void)
{
	static void *many[KPNP_TEST_ALLOC_SLOTS + 1u];
	size_t i;

	kpnp_test_alloc_init(&ta, 0u, 0u);
	for (i = 0; i <= KPNP_TEST_ALLOC_SLOTS; i++) {
		many[i] = take(1u, 1u);
	}
	TEST_CHECK(many[KPNP_TEST_ALLOC_SLOTS] == NULL && ta.misuse == KPNP_TEST_MISUSE_TABLE_FULL);
	for (i = 0; i < KPNP_TEST_ALLOC_SLOTS; i++) {
		give(many[i], 1u);
	}
	TEST_CHECK(ta.live_blocks == 0u && ta.misuse == KPNP_TEST_MISUSE_TABLE_FULL);
	TEST_CHECK(kpnp_test_alloc_drain(&ta) == 0u);
}

static void leak_reported(void)
{
	char text[128];

	kpnp_test_alloc_init(&ta, 0u, 0u);
	(void)take(10u, 1u);
	(void)take(20u, 1u);
	(void)take(30u, 1u);
	TEST_CHECK(!kpnp_test_alloc_clean(&ta) && ta.live_blocks == 3u && ta.live_bytes == 60u);
	kpnp_test_alloc_describe(&ta, text, sizeof text);
	TEST_CHECK(strstr(text, "live 3 blocks / 60 bytes") != NULL);
	TEST_CHECK(kpnp_test_alloc_drain(&ta) == 3u);
	TEST_CHECK(kpnp_test_alloc_clean(&ta));
}

/* A write outside a block that is never released is found when the adapter is drained. */
static void leak_overrun(void)
{
	uint8_t *p;
	uint8_t *q;

	kpnp_test_alloc_init(&ta, 0u, 0u);
	p = (uint8_t *)take(16u, 4u);
	q = (uint8_t *)take(16u, 4u);
	p[16] = 0u;
	q[-1] = 0u;
	TEST_CHECK(ta.misuse == 0u);
	TEST_CHECK(kpnp_test_alloc_drain(&ta) == 2u);
	TEST_CHECK(ta.misuse == (KPNP_TEST_MISUSE_OVERRUN | KPNP_TEST_MISUSE_UNDERRUN));
}

/* ---- allocators that break the contract, and the suite finding them ---- */

static uint8_t one_block[70000];

static void *same_block(void *ctx, size_t bytes, size_t align)
{
	(void)ctx;
	(void)align;
	return bytes <= sizeof one_block ? (void *)one_block : NULL;
}

static void no_release(void *ctx, void *p, size_t bytes)
{
	(void)ctx;
	(void)p;
	(void)bytes;
}

static void *odd_address(void *ctx, size_t bytes, size_t align)
{
	(void)ctx;
	(void)align;
	return bytes <= sizeof one_block - 1u ? (void *)(one_block + 1) : NULL;
}

/* The malloc adapter without its guard: a request above KPNP_ALLOC_MAX gets a block too. */
static kpnp_allocator plain;

static void *unguarded(void *ctx, size_t bytes, size_t align)
{
	(void)ctx;
	return bytes > KPNP_ALLOC_MAX ? (void *)one_block : plain.allocate(plain.ctx, bytes, align);
}

static void unguarded_release(void *ctx, void *p, size_t bytes)
{
	(void)ctx;
	if (p != (void *)one_block) {
		plain.release(plain.ctx, p, bytes);
	}
}

static void hook_does_nothing(void *ctx)
{
	(void)ctx;
}

static kpnp_allocator broken(void *(*allocate)(void *, size_t, size_t))
{
	kpnp_allocator a;

	memset(&a, 0, sizeof a);
	a.size = (uint32_t)sizeof a;
	a.allocate = allocate;
	a.release = no_release;
	return a;
}

static kpnp_test_check run_on(const kpnp_allocator *a, const kpnp_k2_fail_hook *hook)
{
	kpnp_test_check c;

	kpnp_k2_contract(a, hook, &c);
	return c;
}

static void suite_finds_faults(void)
{
	static const kpnp_k2_fail_hook deaf = { NULL, hook_does_nothing };
	kpnp_allocator a = broken(same_block);
	kpnp_test_check c = run_on(&a, NULL);

	TEST_CHECK(c.failed > 0u && c.first[0] != '\0');   /* overlapping blocks, contents overwritten */
	a = broken(odd_address);
	TEST_CHECK(run_on(&a, NULL).failed > 0u);           /* addresses that do not honour the alignment */
	a = broken(same_block);
	a.size = 8u;
	TEST_CHECK(run_on(&a, NULL).failed > 0u);           /* a size member that is not the struct's */
	a = broken(same_block);
	a.pad = 1u;
	TEST_CHECK(run_on(&a, NULL).failed > 0u);           /* a pad that is not 0 */
	/* a block handed out for a request above KPNP_ALLOC_MAX: the guard, and only it, finds it */
	kpnp_malloc_alloc_init(&plain);
	a = broken(unguarded);
	a.release = unguarded_release;
	c = run_on(&a, NULL);
	TEST_CHECK_(c.failed == 1u && strstr(c.first, "none == NULL") != NULL, "%s", c.first);
	/* a hook that does not make the next call fail: found, on an allocator that passes without it */
	kpnp_malloc_alloc_init(&a);
	TEST_CHECK(run_on(&a, NULL).failed == 0u);
	TEST_CHECK(run_on(&a, &deaf).failed > 0u);
}

TEST_LIST = {
	{ "test_allocator", test_allocator },
	{ "test_allocator_budget", test_allocator_budget },
	{ "malloc_adapter", malloc_adapter },
	{ "counters", counters },
	{ "not_zeroed", not_zeroed },
	{ "fail_nth", fail_nth },
	{ "fail_next", fail_next },
	{ "budget", budget },
	{ "too_large", too_large },
	{ "misuse_overrun", misuse_overrun },
	{ "misuse_underrun", misuse_underrun },
	{ "misuse_size", misuse_size },
	{ "misuse_twice", misuse_twice },
	{ "misuse_twice_after_reuse", misuse_twice_after_reuse },
	{ "misuse_null", misuse_null },
	{ "misuse_unknown", misuse_unknown },
	{ "misuse_request", misuse_request },
	{ "misuse_table_full", misuse_table_full },
	{ "leak_reported", leak_reported },
	{ "leak_overrun", leak_overrun },
	{ "suite_finds_faults", suite_finds_faults },
	{ NULL, NULL }
};
