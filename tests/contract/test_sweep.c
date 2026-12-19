/* SPDX-License-Identifier: GPL-2.0-or-later */
/* contract.sweep: the failure sweeps (kpnp_test_sweep.h), the allocation sweep shown on the arena with a chunk
   source backed by the counting allocator, the random sweep on a scenario that draws random bytes, and both shown
   to find scenarios that leak or answer wrongly. */

#include <inttypes.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "kpnp/arena.h"
#include "kpnp_alloc_source.h"
#include "kpnp_test_arena.h"
#include "kpnp_test_sweep.h"

/* The sweep's allocator holds a table of KPNP_TEST_ALLOC_SLOTS blocks: one object, in static storage. */
static kpnp_test_alloc scratch;

#define SEED UINT64_C(0x5EED)

typedef struct arena_run {
	bool retry;   /* try an arena call again once when it said KPNP_E_NOMEM */
} arena_run;

static kpnp_result arena_alloc_use(kpnp_arena *a, size_t bytes, bool retry)
{
	void *p = NULL;
	kpnp_result r = kpnp_arena_alloc(a, bytes, 8u, &p);

	if (r == KPNP_E_NOMEM && retry) {
		r = kpnp_arena_alloc(a, bytes, 8u, &p);
	}
	if (r == KPNP_OK) {
		if (p == NULL) {
			return KPNP_E_INVALID;
		}
		memset(p, 0x3C, bytes);   /* the block is ours to write, to its last byte */
	}
	return r;
}

static kpnp_result arena_blocks(kpnp_arena *a, size_t count, size_t bytes, bool retry)
{
	size_t i;

	for (i = 0; i < count; i++) {
		kpnp_result r = arena_alloc_use(a, bytes, retry);

		if (r != KPNP_OK) {
			return r;
		}
	}
	return KPNP_OK;
}

static kpnp_result arena_steps(kpnp_arena *a, bool retry)
{
	kpnp_arena_mark m;
	kpnp_result r;

	r = arena_blocks(a, 12u, 100u, retry);
	if (r != KPNP_OK) {
		return r;
	}
	m = kpnp_arena_mark_now(a);
	r = arena_blocks(a, 12u, 200u, retry);
	if (r == KPNP_OK) {
		r = kpnp_arena_rewind(a, m);   /* gives back the chunks taken since the mark */
	}
	if (r == KPNP_OK) {
		r = arena_blocks(a, 8u, 300u, retry);
	}
	if (r == KPNP_OK) {
		kpnp_arena_reset(a);
		r = arena_blocks(a, 5u, 700u, retry);   /* larger than a usual chunk */
	}
	return r;
}

/* The scenario: an arena over chunks from the allocator under test, used, rewound, reset and released. */
static kpnp_result arena_scenario(void *ctx, const kpnp_allocator *al, const kpnp_random *rnd)
{
	const arena_run *run = (const arena_run *)ctx;
	kpnp_alloc_source src;
	kpnp_arena_config cfg;
	kpnp_arena a;
	kpnp_result r;

	(void)rnd;
	kpnp_alloc_source_init(&src, al);
	cfg = kpnp_test_arena_config(16384u, 512u, kpnp_mspan_of(NULL, 0u), &src.source);
	kpnp_test_arena_start(&a);
	r = kpnp_arena_init(&a, &cfg);
	if (r == KPNP_E_NOMEM && run->retry) {
		kpnp_test_arena_start(&a);
		r = kpnp_arena_init(&a, &cfg);
	}
	if (r != KPNP_OK) {
		return r;
	}
	r = arena_steps(&a, run->retry);
	kpnp_arena_release(&a);
	return r;
}

/* Expect functions: what a run may return. */
static bool gives_up(void *ctx, size_t failed_call, kpnp_result r)
{
	(void)ctx;
	return r == (failed_call == 0u ? KPNP_OK : KPNP_E_NOMEM);
}

static bool always_ok(void *ctx, size_t failed_call, kpnp_result r)
{
	(void)ctx;
	(void)failed_call;
	return r == KPNP_OK;
}

static bool gives_up_random(void *ctx, size_t failed_call, kpnp_result r)
{
	(void)ctx;
	return r == (failed_call == 0u ? KPNP_OK : KPNP_E_RANDOM);
}

static kpnp_test_sweep_case sweep_of(kpnp_test_sweep_run run, kpnp_test_sweep_expect expect, void *ctx,
	size_t limit)
{
	kpnp_test_sweep_case sweep;

	sweep.run = run;
	sweep.expect = expect;
	sweep.ctx = ctx;
	sweep.seed = SEED;
	sweep.limit = limit;
	return sweep;
}

static void check_sweep(const kpnp_test_sweep_result *s)
{
	TEST_CHECK_(s->check.failed == 0u, "%" PRIu64 " of %" PRIu64 " checks failed, the first: %s",
		(uint64_t)s->check.failed, (uint64_t)s->check.checks, s->check.first);
}

static void arena_fails_cleanly(void)
{
	arena_run run;
	kpnp_test_sweep_case sweep;
	kpnp_test_sweep_result s;

	run.retry = false;
	sweep = sweep_of(arena_scenario, gives_up, &run, 200u);
	kpnp_test_sweep_alloc(&scratch, &sweep, &s);
	check_sweep(&s);
	/* every allocation of the scenario was failed in its turn, and the last run failed none */
	TEST_CHECK(s.calls_to_finish >= 10u);
	TEST_CHECK(s.runs == s.calls_to_finish + 1u && s.injected == s.calls_to_finish);
}

static void arena_recovers(void)
{
	arena_run run;
	kpnp_test_sweep_case sweep;
	kpnp_test_sweep_result s;

	run.retry = true;
	sweep = sweep_of(arena_scenario, always_ok, &run, 200u);
	kpnp_test_sweep_alloc(&scratch, &sweep, &s);
	check_sweep(&s);
	TEST_CHECK(s.calls_to_finish >= 10u && s.injected == s.calls_to_finish);
}

/* The random scenario: a block from the allocator, filled by several draws, then released. On a failure it gives
   up with the port's error, having released what it took. leak set: it does not release the block when a draw
   fails. */
#define DRAWS 3u
#define DRAW_BYTES 16u

typedef struct draw_run {
	bool leak;
} draw_run;

static kpnp_result draw_scenario(void *ctx, const kpnp_allocator *al, const kpnp_random *rnd)
{
	const draw_run *run = (const draw_run *)ctx;
	uint8_t *block = (uint8_t *)al->allocate(al->ctx, DRAWS * DRAW_BYTES, 8u);
	size_t i;

	if (block == NULL) {
		return KPNP_E_NOMEM;
	}
	for (i = 0; i < DRAWS; i++) {
		kpnp_result r = rnd->fill(rnd->ctx, kpnp_mspan_of(block + i * DRAW_BYTES, DRAW_BYTES));

		if (r != KPNP_OK) {
			if (!run->leak) {
				al->release(al->ctx, block, DRAWS * DRAW_BYTES);
			}
			return r;
		}
	}
	al->release(al->ctx, block, DRAWS * DRAW_BYTES);
	return KPNP_OK;
}

static void random_fails_cleanly(void)
{
	draw_run run;
	kpnp_test_sweep_case sweep;
	kpnp_test_sweep_result s;

	run.leak = false;
	sweep = sweep_of(draw_scenario, gives_up_random, &run, 20u);
	kpnp_test_sweep_random(&scratch, &sweep, &s);
	check_sweep(&s);
	TEST_CHECK(s.calls_to_finish == DRAWS && s.runs == DRAWS + 1u && s.injected == DRAWS);
	/* the same scenario under the allocation sweep: one allocation */
	sweep.expect = gives_up;
	kpnp_test_sweep_alloc(&scratch, &sweep, &s);
	check_sweep(&s);
	TEST_CHECK(s.calls_to_finish == 1u && s.runs == 2u);
}

/* A scenario that fails at its start but carries on: it reports the failure (here, by its result) on a later
   call. The expect function, not the sweep, says what is right for it. */
static kpnp_result reports_later(void *ctx, const kpnp_allocator *al, const kpnp_random *rnd)
{
	void *first = al->allocate(al->ctx, 8u, 8u);
	void *second = al->allocate(al->ctx, 8u, 8u);
	kpnp_result r = first == NULL || second == NULL ? KPNP_E_NOMEM : KPNP_OK;

	(void)ctx;
	(void)rnd;
	if (first != NULL) {
		al->release(al->ctx, first, 8u);
	}
	if (second != NULL) {
		al->release(al->ctx, second, 8u);
	}
	return r;
}

static void carries_on(void)
{
	kpnp_test_sweep_case sweep = sweep_of(reports_later, gives_up, NULL, 20u);
	kpnp_test_sweep_result s;

	kpnp_test_sweep_alloc(&scratch, &sweep, &s);
	check_sweep(&s);
	TEST_CHECK(s.runs == 3u && s.calls_to_finish == 2u);
}

/* Scenarios that are wrong, and the sweep finding them. */
static kpnp_result leaks_on_failure(void *ctx, const kpnp_allocator *al, const kpnp_random *rnd)
{
	void *a = al->allocate(al->ctx, 10u, 1u);
	void *b;

	(void)ctx;
	(void)rnd;
	if (a == NULL) {
		return KPNP_E_NOMEM;
	}
	b = al->allocate(al->ctx, 20u, 1u);
	if (b == NULL) {
		return KPNP_E_NOMEM;   /* a is never released */
	}
	al->release(al->ctx, b, 20u);
	al->release(al->ctx, a, 10u);
	return KPNP_OK;
}

static kpnp_result wrong_result(void *ctx, const kpnp_allocator *al, const kpnp_random *rnd)
{
	void *a = al->allocate(al->ctx, 10u, 1u);

	(void)ctx;
	(void)rnd;
	if (a == NULL) {
		return KPNP_E_INVALID;
	}
	al->release(al->ctx, a, 10u);
	return KPNP_OK;
}

static kpnp_result releases_wrong_size(void *ctx, const kpnp_allocator *al, const kpnp_random *rnd)
{
	void *a = al->allocate(al->ctx, 10u, 1u);

	(void)ctx;
	(void)rnd;
	if (a == NULL) {
		return KPNP_E_NOMEM;
	}
	al->release(al->ctx, a, 11u);
	return KPNP_OK;
}

#define NEVER_BLOCKS 30u

/* Takes NEVER_BLOCKS blocks, so that no run of a shorter limit completes. */
static kpnp_result never_completes(void *ctx, const kpnp_allocator *al, const kpnp_random *rnd)
{
	void *blocks[NEVER_BLOCKS];
	size_t i;
	size_t j;
	kpnp_result r = KPNP_OK;

	(void)ctx;
	(void)rnd;
	for (i = 0; i < NEVER_BLOCKS && r == KPNP_OK; i++) {
		blocks[i] = al->allocate(al->ctx, 8u, 8u);
		if (blocks[i] == NULL) {
			r = KPNP_E_NOMEM;
		}
	}
	for (j = 0; j < i; j++) {
		if (blocks[j] != NULL) {
			al->release(al->ctx, blocks[j], 8u);
		}
	}
	return r;
}

static void finds_faults(void)
{
	kpnp_test_sweep_case sweep = sweep_of(leaks_on_failure, gives_up, NULL, 20u);
	kpnp_test_sweep_result s;
	draw_run leak;

	kpnp_test_sweep_alloc(&scratch, &sweep, &s);
	TEST_CHECK(s.check.failed == 1u && strstr(s.check.first, "not clean") != NULL);   /* only when the 2nd fails */
	sweep = sweep_of(wrong_result, gives_up, NULL, 20u);
	kpnp_test_sweep_alloc(&scratch, &sweep, &s);
	TEST_CHECK(s.check.failed == 1u && strstr(s.check.first, "KPNP_E_INVALID") != NULL);
	sweep = sweep_of(releases_wrong_size, gives_up, NULL, 20u);
	kpnp_test_sweep_alloc(&scratch, &sweep, &s);
	TEST_CHECK(s.check.failed > 0u);
	sweep = sweep_of(never_completes, gives_up, NULL, 5u);
	kpnp_test_sweep_alloc(&scratch, &sweep, &s);
	TEST_CHECK(s.check.failed > 0u && s.runs == 5u && s.calls_to_finish == 0u);
	/* a scenario that gives up where it was expected to carry on */
	sweep = sweep_of(reports_later, always_ok, NULL, 20u);
	kpnp_test_sweep_alloc(&scratch, &sweep, &s);
	TEST_CHECK(s.check.failed == 2u);
	/* the random sweep: a block left live when a draw fails, once for each draw */
	leak.leak = true;
	sweep = sweep_of(draw_scenario, gives_up_random, &leak, 20u);
	kpnp_test_sweep_random(&scratch, &sweep, &s);
	TEST_CHECK(s.check.failed == DRAWS && strstr(s.check.first, "not clean") != NULL);
}

TEST_LIST = {
	{ "arena_fails_cleanly", arena_fails_cleanly },
	{ "arena_recovers", arena_recovers },
	{ "random_fails_cleanly", random_fails_cleanly },
	{ "carries_on", carries_on },
	{ "finds_faults", finds_faults },
	{ NULL, NULL }
};
