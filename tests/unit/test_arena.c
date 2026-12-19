/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.arena: the arena of kpnp/arena.h, through its public interface only. */

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "acutest.h"
#include "kpnp/arena.h"
#include "kpnp_alloc_source.h"
#include "kpnp_test_alloc.h"
#include "kpnp_test_arena.h"
#include "kpnp_test_rand.h"

/* No interior padding in the public structs: each member starts where the one before ends (section 1.2). */
_Static_assert(offsetof(kpnp_chunk_source, pad) == offsetof(kpnp_chunk_source, size) + sizeof(uint32_t),
	"chunk source: pad follows size");
_Static_assert(offsetof(kpnp_chunk_source, ctx) == offsetof(kpnp_chunk_source, pad) + sizeof(uint32_t),
	"chunk source: ctx follows pad");
_Static_assert(offsetof(kpnp_chunk_source, take) == offsetof(kpnp_chunk_source, ctx) + sizeof(void *),
	"chunk source: take follows ctx");
_Static_assert(offsetof(kpnp_chunk_source, give_back) == offsetof(kpnp_chunk_source, take) + sizeof(void *),
	"chunk source: give_back follows take");
_Static_assert(sizeof(kpnp_chunk_source) == offsetof(kpnp_chunk_source, give_back) + sizeof(void *),
	"chunk source: nothing after give_back");

_Static_assert(offsetof(kpnp_arena_config, pad) == offsetof(kpnp_arena_config, size) + sizeof(uint32_t),
	"config: pad follows size");
_Static_assert(offsetof(kpnp_arena_config, budget) == offsetof(kpnp_arena_config, pad) + sizeof(uint32_t),
	"config: budget follows pad");
_Static_assert(offsetof(kpnp_arena_config, chunk_bytes) == offsetof(kpnp_arena_config, budget) + sizeof(size_t),
	"config: chunk_bytes follows budget");
_Static_assert(offsetof(kpnp_arena_config, first) == offsetof(kpnp_arena_config, chunk_bytes) + sizeof(size_t),
	"config: first follows chunk_bytes");
_Static_assert(offsetof(kpnp_arena_config, source) == offsetof(kpnp_arena_config, first) + sizeof(kpnp_mspan),
	"config: source follows first");
_Static_assert(sizeof(kpnp_arena_config) == offsetof(kpnp_arena_config, source) + sizeof(void *),
	"config: nothing after source");

_Static_assert(offsetof(kpnp_arena, ready) == offsetof(kpnp_arena, size) + sizeof(uint32_t),
	"arena: ready follows size");
_Static_assert(offsetof(kpnp_arena, gen) == offsetof(kpnp_arena, ready) + sizeof(uint32_t),
	"arena: gen follows ready");
_Static_assert(offsetof(kpnp_arena, cut_gen) == offsetof(kpnp_arena, gen) + sizeof(uint64_t),
	"arena: cut_gen follows gen");
_Static_assert(offsetof(kpnp_arena, source) == offsetof(kpnp_arena, cut_gen) + KPNP_ARENA_CUTS * sizeof(uint64_t),
	"arena: source follows cut_gen");
_Static_assert(offsetof(kpnp_arena, budget) == offsetof(kpnp_arena, source) + sizeof(kpnp_chunk_source),
	"arena: budget follows source");
_Static_assert(offsetof(kpnp_arena, chunk_bytes) == offsetof(kpnp_arena, budget) + sizeof(size_t),
	"arena: chunk_bytes follows budget");
_Static_assert(offsetof(kpnp_arena, held) == offsetof(kpnp_arena, chunk_bytes) + sizeof(size_t),
	"arena: held follows chunk_bytes");
_Static_assert(offsetof(kpnp_arena, first_base) == offsetof(kpnp_arena, held) + sizeof(size_t),
	"arena: first_base follows held");
_Static_assert(offsetof(kpnp_arena, first_len) == offsetof(kpnp_arena, first_base) + sizeof(void *),
	"arena: first_len follows first_base");
_Static_assert(offsetof(kpnp_arena, cur_base) == offsetof(kpnp_arena, first_len) + sizeof(size_t),
	"arena: cur_base follows first_len");
_Static_assert(offsetof(kpnp_arena, cur_len) == offsetof(kpnp_arena, cur_base) + sizeof(void *),
	"arena: cur_len follows cur_base");
_Static_assert(offsetof(kpnp_arena, cur_off) == offsetof(kpnp_arena, cur_len) + sizeof(size_t),
	"arena: cur_off follows cur_len");
_Static_assert(offsetof(kpnp_arena, used_before) == offsetof(kpnp_arena, cur_off) + sizeof(size_t),
	"arena: used_before follows cur_off");
_Static_assert(offsetof(kpnp_arena, cut_pos) == offsetof(kpnp_arena, used_before) + sizeof(size_t),
	"arena: cut_pos follows used_before");
_Static_assert(offsetof(kpnp_arena, cuts) == offsetof(kpnp_arena, cut_pos) + KPNP_ARENA_CUTS * sizeof(size_t),
	"arena: cuts follows cut_pos");
/* tail padding is allowed: on a 32-bit target the struct is rounded up to the alignment of its 64-bit members */
_Static_assert(sizeof(kpnp_arena) - (offsetof(kpnp_arena, cuts) + sizeof(size_t)) < sizeof(uint64_t),
	"arena: nothing but tail padding after cuts");

_Static_assert(offsetof(kpnp_arena_mark, chunk) == offsetof(kpnp_arena_mark, gen) + sizeof(uint64_t),
	"mark: chunk follows gen");
_Static_assert(offsetof(kpnp_arena_mark, used) == offsetof(kpnp_arena_mark, chunk) + sizeof(void *),
	"mark: used follows chunk");
_Static_assert(sizeof(kpnp_arena_mark) == offsetof(kpnp_arena_mark, used) + sizeof(size_t),
	"mark: nothing after used");

/* The source of the tests: chunks from the counting test allocator, which notices a chunk given back twice, one
   never taken or one of the wrong length. Chunks are handed out one byte off the allocator's alignment, because
   the interface promises nothing about it. The allocator holds a large table: one object, in static storage. */
static kpnp_test_alloc ta;

static void start_source(kpnp_alloc_source *cs)
{
	kpnp_test_alloc_init(&ta, 0u, 0u);
	kpnp_alloc_source_init(cs, &ta.port);
	cs->odd = true;
}

/* Every chunk taken was given back, once and as it was taken. */
static bool all_given_back(const kpnp_alloc_source *cs)
{
	return cs->taken == cs->given && kpnp_test_alloc_clean(&ta);
}

/* The end of a test: the allocator holds nothing (a test that does not release its arena has its chunks freed
   here, and fails). */
static void finish_source(void)
{
	TEST_CHECK(kpnp_test_alloc_drain(&ta) == 0u);
}

static bool alloc_ok(kpnp_arena *a, size_t bytes, size_t align, void **out)
{
	return kpnp_arena_alloc(a, bytes, align, out) == KPNP_OK && *out != NULL;
}

static void fixed_arena(void)
{
	uint64_t storage[16];
	kpnp_arena a;
	kpnp_arena_config c = kpnp_test_arena_config(0, 0, kpnp_mspan_of(storage, sizeof storage), NULL);
	void *p;
	void *q;

	kpnp_test_arena_start(&a);
	TEST_CHECK(kpnp_arena_init(&a, &c) == KPNP_OK);
	TEST_CHECK(kpnp_arena_held(&a) == 128u && kpnp_arena_used(&a) == 0u);
	TEST_CHECK(alloc_ok(&a, 60, 1, &p) && p == (void *)storage);
	TEST_CHECK(alloc_ok(&a, 60, 1, &q) && q == (void *)((uint8_t *)storage + 60));
	TEST_CHECK(kpnp_arena_alloc(&a, 60, 1, &p) == KPNP_E_NOMEM && p == NULL);
	/* NOMEM leaves the arena usable */
	TEST_CHECK(alloc_ok(&a, 8, 1, &p) && kpnp_arena_used(&a) == 128u);
	TEST_CHECK(kpnp_arena_alloc(&a, 1, 1, &p) == KPNP_E_NOMEM);
	TEST_CHECK(kpnp_arena_held(&a) == 128u);
	kpnp_arena_reset(&a);
	TEST_CHECK(kpnp_arena_used(&a) == 0u && alloc_ok(&a, 128, 1, &p));
	kpnp_arena_release(&a);
}

static void fixed_arena_empty(void)
{
	kpnp_arena a;
	kpnp_arena_config c = kpnp_test_arena_config(0, 0, kpnp_mspan_of(NULL, 0), NULL);
	void *p;
	kpnp_arena_mark m;

	kpnp_test_arena_start(&a);
	TEST_CHECK(kpnp_arena_init(&a, &c) == KPNP_OK);
	TEST_CHECK(kpnp_arena_alloc(&a, 1, 1, &p) == KPNP_E_NOMEM && p == NULL);
	m = kpnp_arena_mark_now(&a);
	TEST_CHECK(kpnp_arena_rewind(&a, m) == KPNP_OK);
	kpnp_arena_reset(&a);
	TEST_CHECK(kpnp_arena_rewind(&a, m) == KPNP_OK);
	TEST_CHECK(kpnp_arena_used(&a) == 0u && kpnp_arena_held(&a) == 0u);
	kpnp_arena_release(&a);
}

static void alignment(void)
{
	static const size_t good[] = { 1, 2, 4, 8, 16 };
	uint64_t storage[64];
	kpnp_alloc_source cs;
	kpnp_arena a;
	kpnp_arena_config c;
	void *p;
	size_t i;
	size_t round;

	start_source(&cs);
	c = kpnp_test_arena_config(4096, 256, kpnp_mspan_of((uint8_t *)storage + 1, 200), &cs.source);
	kpnp_test_arena_start(&a);
	TEST_CHECK(kpnp_arena_init(&a, &c) == KPNP_OK);
	/* in the first block (which starts one byte off) and in taken chunks (also one byte off) */
	for (round = 0; round < 30u; round++) {
		for (i = 0; i < sizeof good / sizeof good[0]; i++) {
			TEST_CHECK(alloc_ok(&a, 1, 1, &p));
			TEST_CHECK_(alloc_ok(&a, 7, good[i], &p) && ((uintptr_t)p % good[i]) == 0u, "align %u", (unsigned)good[i]);
		}
	}
	TEST_CHECK(cs.taken > 0u);
	TEST_CHECK(kpnp_arena_alloc(&a, 8, 3, &p) == KPNP_E_INVALID && p == NULL);
	TEST_CHECK(kpnp_arena_alloc(&a, 8, 32, &p) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_arena_alloc(&a, 8, 0, &p) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_arena_alloc(&a, 0, 4, &p) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_arena_alloc(&a, 8, 4, NULL) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_arena_alloc(NULL, 8, 4, &p) == KPNP_E_INVALID);
	kpnp_arena_release(&a);
	TEST_CHECK(all_given_back(&cs));
	finish_source();
}

static void zeroed(void)
{
	uint8_t storage[200];
	kpnp_alloc_source cs;
	kpnp_arena a;
	kpnp_arena_config c;
	uint8_t *p;
	void *v;
	size_t i;
	size_t round;

	start_source(&cs);
	c = kpnp_test_arena_config(1000, 100, kpnp_mspan_of(storage, sizeof storage), &cs.source);
	kpnp_test_arena_start(&a);
	TEST_CHECK(kpnp_arena_init(&a, &c) == KPNP_OK);
	for (round = 0; round < 3u; round++) {
		size_t b;

		memset(storage, 0xAA, sizeof storage);
		for (b = 0; b < 8u; b++) {
			bool all_zero = true;

			TEST_CHECK(alloc_ok(&a, 50, 4, &v));
			p = (uint8_t *)v;
			for (i = 0; i < 50u; i++) {
				all_zero = all_zero && p[i] == 0u;
			}
			TEST_CHECK_(all_zero, "round %u block %u", (unsigned)round, (unsigned)b);
			memset(p, 0xCC, 50);
		}
		/* after a reset the same memory is handed out zeroed again */
		kpnp_arena_reset(&a);
	}
	kpnp_arena_release(&a);
	TEST_CHECK(all_given_back(&cs));
	finish_source();
}

static void budget(void)
{
	uint8_t storage[64];
	kpnp_alloc_source cs;
	kpnp_arena a;
	kpnp_arena_config c;
	void *p;
	size_t n = 0;
	bool stayed = true;

	start_source(&cs);
	c = kpnp_test_arena_config(300, 100, kpnp_mspan_of(storage, sizeof storage), &cs.source);
	kpnp_test_arena_start(&a);
	TEST_CHECK(kpnp_arena_init(&a, &c) == KPNP_OK);
	while (alloc_ok(&a, 40, 1, &p) && n < 100u) {
		n++;
		stayed = stayed && kpnp_arena_held(&a) <= 300u && kpnp_arena_used(&a) <= kpnp_arena_held(&a);
	}
	TEST_CHECK(stayed);
	TEST_CHECK_(n < 100u, "the budget stopped the arena after %u blocks", (unsigned)n);
	TEST_CHECK(kpnp_arena_alloc(&a, 40, 1, &p) == KPNP_E_NOMEM && p == NULL);
	TEST_CHECK(kpnp_arena_held(&a) <= 300u);
	/* the arena is still usable: after a reset the same blocks fit again */
	kpnp_arena_reset(&a);
	TEST_CHECK(alloc_ok(&a, 40, 1, &p));
	/* a source with no chunk to give is NOMEM */
	kpnp_arena_reset(&a);
	kpnp_test_alloc_fail_next(&ta);
	TEST_CHECK(kpnp_arena_alloc(&a, 200, 1, &p) == KPNP_E_NOMEM && ta.failed == 1u);
	kpnp_arena_release(&a);
	TEST_CHECK(all_given_back(&cs));
	finish_source();
}

static void budget_exact_and_oversize(void)
{
	uint8_t storage[64];
	kpnp_alloc_source cs;
	kpnp_arena a;
	kpnp_arena_config c;
	void *p;

	/* a chunk larger than asked counts in full, so one that would pass the budget is given back */
	start_source(&cs);
	cs.extra = 1000;
	c = kpnp_test_arena_config(500, 0, kpnp_mspan_of(storage, sizeof storage), &cs.source);
	kpnp_test_arena_start(&a);
	TEST_CHECK(kpnp_arena_init(&a, &c) == KPNP_OK);
	TEST_CHECK(kpnp_arena_alloc(&a, 100, 1, &p) == KPNP_E_NOMEM);
	TEST_CHECK(cs.taken == 1u && all_given_back(&cs));
	TEST_CHECK(kpnp_arena_held(&a) == sizeof storage);
	kpnp_arena_release(&a);
	finish_source();
	/* a request larger than the budget allows is never made */
	start_source(&cs);
	c = kpnp_test_arena_config(500, 0, kpnp_mspan_of(storage, sizeof storage), &cs.source);
	kpnp_test_arena_start(&a);
	TEST_CHECK(kpnp_arena_init(&a, &c) == KPNP_OK);
	TEST_CHECK(kpnp_arena_alloc(&a, 500, 1, &p) == KPNP_E_NOMEM && cs.taken == 0u);
	kpnp_arena_release(&a);
	finish_source();
}

/* A mark ahead of the present point, in the same chunk, is refused and changes nothing. */
static void stale_marks(kpnp_arena *a, kpnp_arena_mark older)
{
	kpnp_arena_mark ahead = kpnp_arena_mark_now(a);
	size_t used_ahead = kpnp_arena_used(a);
	size_t used_older;
	void *x;

	TEST_CHECK(kpnp_arena_rewind(a, older) == KPNP_OK);
	used_older = kpnp_arena_used(a);
	TEST_CHECK(used_older < used_ahead);
	TEST_CHECK(kpnp_arena_rewind(a, ahead) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_arena_used(a) == used_older);
	TEST_CHECK(alloc_ok(a, 8, 8, &x));
}

static void mark_rewind(void)
{
	uint8_t storage[128];
	kpnp_alloc_source cs;
	kpnp_arena a;
	kpnp_arena_config c;
	kpnp_arena_mark m1;
	kpnp_arena_mark m2;
	void *p1;
	void *p2;
	void *p3;
	void *again;
	size_t used_m2;
	size_t held_m2;

	start_source(&cs);
	c = kpnp_test_arena_config(4000, 1000, kpnp_mspan_of(storage, sizeof storage), &cs.source);
	kpnp_test_arena_start(&a);
	TEST_CHECK(kpnp_arena_init(&a, &c) == KPNP_OK);
	TEST_CHECK(alloc_ok(&a, 16, 8, &p1));
	m1 = kpnp_arena_mark_now(&a);
	TEST_CHECK(alloc_ok(&a, 24, 8, &p2));
	TEST_CHECK(alloc_ok(&a, 300, 8, &p3)); /* a chunk of the usual size */
	TEST_CHECK(cs.taken == 1u);
	m2 = kpnp_arena_mark_now(&a);
	used_m2 = kpnp_arena_used(&a);
	held_m2 = kpnp_arena_held(&a);
	TEST_CHECK(alloc_ok(&a, 100, 8, &again));
	TEST_CHECK(alloc_ok(&a, 800, 8, &p3)); /* a second chunk */
	TEST_CHECK(cs.taken == 2u);
	/* back to m2: the next allocation lands at the same address as the one made after m2 */
	TEST_CHECK(kpnp_arena_rewind(&a, m2) == KPNP_OK);
	TEST_CHECK(cs.given == 1u && kpnp_arena_used(&a) == used_m2 && kpnp_arena_held(&a) == held_m2);
	{
		void *same;

		TEST_CHECK(alloc_ok(&a, 100, 8, &same) && same == again);
	}
	/* back to m1, in the first block: both later chunks are given back, and the next block is p2 again */
	TEST_CHECK(kpnp_arena_rewind(&a, m1) == KPNP_OK);
	TEST_CHECK(cs.given == 2u && all_given_back(&cs));
	TEST_CHECK(kpnp_arena_held(&a) == sizeof storage);
	{
		void *same;

		TEST_CHECK(alloc_ok(&a, 24, 8, &same) && same == p2);
	}
	/* a mark of a chunk that is gone is refused and changes nothing */
	{
		size_t used_now = kpnp_arena_used(&a);

		TEST_CHECK(kpnp_arena_rewind(&a, m2) == KPNP_E_INVALID);
		TEST_CHECK(kpnp_arena_used(&a) == used_now && cs.given == 2u);
	}
	stale_marks(&a, m1);
	kpnp_arena_release(&a);
	TEST_CHECK(all_given_back(&cs));
	finish_source();
}

static void reset_release(void)
{
	uint8_t storage[100];
	kpnp_alloc_source cs;
	kpnp_arena a;
	kpnp_arena_config c;
	void *p;
	unsigned i;

	start_source(&cs);
	c = kpnp_test_arena_config(100000, 500, kpnp_mspan_of(storage, sizeof storage), &cs.source);
	kpnp_test_arena_start(&a);
	TEST_CHECK(kpnp_arena_init(&a, &c) == KPNP_OK);
	for (i = 0; i < 100u; i++) {
		TEST_CHECK(alloc_ok(&a, 77, 4, &p));
	}
	TEST_CHECK(cs.taken > 5u && cs.given == 0u);
	kpnp_arena_reset(&a);
	TEST_CHECK(all_given_back(&cs));
	TEST_CHECK(kpnp_arena_used(&a) == 0u && kpnp_arena_held(&a) == sizeof storage);
	for (i = 0; i < 100u; i++) {
		TEST_CHECK(alloc_ok(&a, 77, 4, &p));
	}
	kpnp_arena_release(&a);
	TEST_CHECK(all_given_back(&cs));
	/* released: only init again */
	TEST_CHECK(kpnp_arena_alloc(&a, 8, 8, &p) == KPNP_E_STATE && p == NULL);
	TEST_CHECK(kpnp_arena_used(&a) == 0u && kpnp_arena_held(&a) == 0u);
	TEST_CHECK(kpnp_arena_rewind(&a, kpnp_arena_mark_now(&a)) == KPNP_E_STATE);
	kpnp_arena_release(&a);
	kpnp_arena_reset(&a);
	TEST_CHECK(ta.misuse == 0u);
	kpnp_test_arena_start(&a);
	TEST_CHECK(kpnp_arena_init(&a, &c) == KPNP_OK && alloc_ok(&a, 8, 8, &p));
	kpnp_arena_release(&a);
	TEST_CHECK(all_given_back(&cs));
	finish_source();
}

static void large_alloc(void)
{
	kpnp_alloc_source cs;
	kpnp_arena a;
	kpnp_arena_config c;
	uint8_t storage[32];
	void *p;

	start_source(&cs);
	c = kpnp_test_arena_config(10000, 100, kpnp_mspan_of(storage, sizeof storage), &cs.source);
	kpnp_test_arena_start(&a);
	TEST_CHECK(kpnp_arena_init(&a, &c) == KPNP_OK);
	TEST_CHECK(alloc_ok(&a, 3000, 16, &p));
	TEST_CHECK(cs.taken == 1u && cs.last_min >= 3000u);
	TEST_CHECK(kpnp_arena_held(&a) >= sizeof storage + 3000u && kpnp_arena_held(&a) <= 10000u);
	TEST_CHECK(kpnp_arena_used(&a) >= 3000u);
	/* a block that fits the usual size takes the usual size */
	kpnp_arena_reset(&a);
	TEST_CHECK(alloc_ok(&a, 40, 1, &p));
	TEST_CHECK(alloc_ok(&a, 20, 1, &p));
	TEST_CHECK(cs.taken == 2u && cs.last_min == 100u);
	kpnp_arena_release(&a);
	TEST_CHECK(all_given_back(&cs));
	finish_source();
}

static void array_overflow(void)
{
	uint64_t storage[16];
	kpnp_arena a;
	kpnp_arena_config c = kpnp_test_arena_config(0, 0, kpnp_mspan_of(storage, sizeof storage), NULL);
	void *p = &a;

	kpnp_test_arena_start(&a);
	TEST_CHECK(kpnp_arena_init(&a, &c) == KPNP_OK);
	TEST_CHECK(kpnp_arena_alloc_array(&a, SIZE_MAX / 2u, 3u, 8, &p) == KPNP_E_NOMEM && p == NULL);
	TEST_CHECK(kpnp_arena_alloc_array(&a, 3u, SIZE_MAX / 2u, 8, &p) == KPNP_E_NOMEM && p == NULL);
	TEST_CHECK(kpnp_arena_alloc_array(&a, SIZE_MAX, SIZE_MAX, 8, &p) == KPNP_E_NOMEM);
	TEST_CHECK(kpnp_arena_alloc_array(&a, 4u, 8u, 8, &p) == KPNP_OK && ((uintptr_t)p % 8u) == 0u);
	/* the first block may start off the 8-byte boundary on some targets, so only a lower bound holds */
	TEST_CHECK(kpnp_arena_used(&a) >= 32u && kpnp_arena_used(&a) < 40u);
	TEST_CHECK(kpnp_arena_alloc_array(&a, 0u, 8u, 8, &p) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_arena_alloc_array(&a, 8u, 0u, 8, &p) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_arena_alloc_array(&a, 2u, 8u, 3, &p) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_arena_alloc_array(NULL, 2u, 8u, 8, &p) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_arena_alloc_array(&a, 2u, 8u, 8, NULL) == KPNP_E_INVALID);
	kpnp_arena_release(&a);
	/* an arena that is not initialised is KPNP_E_STATE, even for a product that overflows */
	TEST_CHECK(kpnp_arena_alloc_array(&a, SIZE_MAX / 2u, 3u, 8, &p) == KPNP_E_STATE && p == NULL);
	TEST_CHECK(kpnp_arena_alloc_array(&a, 4u, 8u, 8, &p) == KPNP_E_STATE);
}

static void bad_size_member(void)
{
	uint64_t storage[16];
	kpnp_alloc_source cs;
	kpnp_arena a;
	kpnp_arena_config c;
	void *p;

	start_source(&cs);
	/* the arena's own size */
	c = kpnp_test_arena_config(0, 0, kpnp_mspan_of(storage, sizeof storage), NULL);
	kpnp_test_arena_start(&a);
	a.size = 0;
	TEST_CHECK(kpnp_arena_init(&a, &c) == KPNP_E_STRUCT_SIZE);
	a.size = (uint32_t)sizeof a + 8u;
	TEST_CHECK(kpnp_arena_init(&a, &c) == KPNP_E_STRUCT_SIZE);
	/* a failed init leaves an arena that is not usable */
	TEST_CHECK(kpnp_arena_alloc(&a, 8, 8, &p) == KPNP_E_STATE);
	/* the configuration's */
	kpnp_test_arena_start(&a);
	c.size = 4;
	TEST_CHECK(kpnp_arena_init(&a, &c) == KPNP_E_STRUCT_SIZE);
	c.size = (uint32_t)sizeof c + 1u;
	TEST_CHECK(kpnp_arena_init(&a, &c) == KPNP_E_STRUCT_SIZE);
	/* the nested source's */
	c = kpnp_test_arena_config(1000, 100, kpnp_mspan_of(storage, sizeof storage), &cs.source);
	cs.source.size = 8;
	TEST_CHECK(kpnp_arena_init(&a, &c) == KPNP_E_STRUCT_SIZE);
	cs.source.size = (uint32_t)sizeof cs.source + 4u;
	TEST_CHECK(kpnp_arena_init(&a, &c) == KPNP_E_STRUCT_SIZE);
	cs.source.size = (uint32_t)sizeof cs.source;
	TEST_CHECK(kpnp_arena_init(&a, &c) == KPNP_OK);
	kpnp_arena_release(&a);
	finish_source();
}

static void init_arguments(void)
{
	uint64_t storage[16];
	kpnp_alloc_source cs;
	kpnp_chunk_source whole;
	kpnp_arena a;
	kpnp_arena_config c;

	start_source(&cs);
	whole = cs.source;
	kpnp_test_arena_start(&a);
	c = kpnp_test_arena_config(0, 0, kpnp_mspan_of(storage, sizeof storage), NULL);
	TEST_CHECK(kpnp_arena_init(NULL, &c) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_arena_init(&a, NULL) == KPNP_E_INVALID);
	/* a length with no pointer */
	c = kpnp_test_arena_config(0, 0, kpnp_mspan_of(NULL, 8), NULL);
	TEST_CHECK(kpnp_arena_init(&a, &c) == KPNP_E_INVALID);
	/* a source without its functions */
	c = kpnp_test_arena_config(1000, 100, kpnp_mspan_of(NULL, 0), &cs.source);
	cs.source.take = NULL;
	TEST_CHECK(kpnp_arena_init(&a, &c) == KPNP_E_INVALID);
	cs.source.take = whole.take;
	cs.source.give_back = NULL;
	TEST_CHECK(kpnp_arena_init(&a, &c) == KPNP_E_INVALID);
	cs.source = whole;
	/* a first block larger than the budget, with a source */
	c = kpnp_test_arena_config(100, 100, kpnp_mspan_of(storage, sizeof storage), &cs.source);
	TEST_CHECK(kpnp_arena_init(&a, &c) == KPNP_E_INVALID);
	/* an arena that is not initialised */
	TEST_CHECK(kpnp_arena_used(NULL) == 0u && kpnp_arena_held(NULL) == 0u);
	kpnp_arena_reset(NULL);
	kpnp_arena_release(NULL);
	TEST_CHECK(kpnp_arena_rewind(NULL, kpnp_arena_mark_now(NULL)) == KPNP_E_INVALID);
	finish_source();
}

/* ---- marks after a rewind or a reset ---- */

static bool all_bytes_are(const uint8_t *p, size_t n, uint8_t v)
{
	size_t i;

	for (i = 0; i < n; i++) {
		if (p[i] != v) {
			return false;
		}
	}
	return true;
}

/* A rewind below a mark, then a block that reaches past the mark's point again: the mark is refused, and the
   block that covers its point stays whole. A reset refuses every mark but one of the start. */
static void mark_after_rewind_past(void)
{
	uint64_t storage[32];
	kpnp_arena a;
	kpnp_arena_config c = kpnp_test_arena_config(0, 0, kpnp_mspan_of(storage, sizeof storage), NULL);
	kpnp_arena_mark start;
	kpnp_arena_mark m1;
	kpnp_arena_mark m2;
	void *p;
	uint8_t *big;

	kpnp_test_arena_start(&a);
	TEST_ASSERT(kpnp_arena_init(&a, &c) == KPNP_OK);
	start = kpnp_arena_mark_now(&a);
	TEST_CHECK(alloc_ok(&a, 16, 1, &p));
	m1 = kpnp_arena_mark_now(&a);
	TEST_CHECK(alloc_ok(&a, 16, 1, &p));
	m2 = kpnp_arena_mark_now(&a);
	TEST_CHECK(alloc_ok(&a, 16, 1, &p));
	TEST_CHECK(kpnp_arena_rewind(&a, m1) == KPNP_OK && kpnp_arena_used(&a) == 16u);
	TEST_ASSERT(alloc_ok(&a, 100, 1, &p));
	big = (uint8_t *)p;
	memset(big, 0x5A, 100);
	/* m2's point now lies inside big */
	TEST_CHECK(kpnp_arena_rewind(&a, m2) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_arena_used(&a) == 116u);
	TEST_CHECK(alloc_ok(&a, 8, 1, &p) && (uint8_t *)p == big + 100);
	TEST_CHECK(all_bytes_are(big, 100, 0x5A));
	/* m1 is still valid, and stays so after a rewind to it */
	TEST_CHECK(kpnp_arena_rewind(&a, m1) == KPNP_OK && kpnp_arena_used(&a) == 16u);
	TEST_CHECK(kpnp_arena_rewind(&a, m1) == KPNP_OK && kpnp_arena_used(&a) == 16u);
	/* a reset goes past m1 */
	kpnp_arena_reset(&a);
	TEST_CHECK(alloc_ok(&a, 40, 1, &p));
	TEST_CHECK(kpnp_arena_rewind(&a, m1) == KPNP_E_INVALID && kpnp_arena_used(&a) == 40u);
	TEST_CHECK(kpnp_arena_rewind(&a, start) == KPNP_OK && kpnp_arena_used(&a) == 0u);
	kpnp_arena_release(&a);
}

/* A source with one buffer: every chunk it hands out is the same memory, as an allocator that reuses a freed
   block would hand it out. */
typedef struct one_buffer_source {
	uint8_t buf[2048];
	bool out;
	unsigned taken;
} one_buffer_source;

static kpnp_mspan one_take(void *ctx, size_t min_bytes)
{
	one_buffer_source *o = (one_buffer_source *)ctx;

	if (o->out || min_bytes > sizeof o->buf - 1u) {
		return kpnp_mspan_of(NULL, 0);
	}
	o->out = true;
	o->taken++;
	return kpnp_mspan_of(o->buf + 1, min_bytes);
}

static void one_give_back(void *ctx, kpnp_mspan chunk)
{
	one_buffer_source *o = (one_buffer_source *)ctx;

	(void)chunk;
	o->out = false;
}

/* A mark in a chunk that was given back, after the source hands the same memory out again as a new chunk: the
   mark is refused, and the block in the new chunk that covers the old mark's offset stays whole. */
static void mark_in_reused_chunk(void)
{
	uint8_t storage[32];
	one_buffer_source one;
	one_buffer_source *o = &one;
	kpnp_chunk_source src;
	kpnp_arena a;
	kpnp_arena_config c;
	kpnp_arena_mark m1;
	kpnp_arena_mark m2;
	void *p;
	uint8_t *block;
	size_t used;

	memset(o, 0, sizeof *o);
	memset(&src, 0, sizeof src);
	src.size = (uint32_t)sizeof src;
	src.ctx = o;
	src.take = one_take;
	src.give_back = one_give_back;
	c = kpnp_test_arena_config(4000, 1000, kpnp_mspan_of(storage, sizeof storage), &src);
	kpnp_test_arena_start(&a);
	TEST_ASSERT(kpnp_arena_init(&a, &c) == KPNP_OK);
	TEST_CHECK(alloc_ok(&a, 16, 1, &p));
	m1 = kpnp_arena_mark_now(&a);
	TEST_CHECK(alloc_ok(&a, 200, 1, &p) && o->taken == 1u);
	m2 = kpnp_arena_mark_now(&a);
	TEST_CHECK(alloc_ok(&a, 50, 1, &p));
	TEST_CHECK(kpnp_arena_rewind(&a, m1) == KPNP_OK && !o->out);
	/* the same memory again, as a new chunk, with a block over the old m2's offset */
	TEST_ASSERT(alloc_ok(&a, 400, 1, &p) && o->taken == 2u);
	block = (uint8_t *)p;
	memset(block, 0x3C, 400);
	used = kpnp_arena_used(&a);
	TEST_CHECK(kpnp_arena_rewind(&a, m2) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_arena_used(&a) == used && o->out);
	TEST_CHECK(all_bytes_are(block, 400, 0x3C));
	TEST_CHECK(kpnp_arena_rewind(&a, m1) == KPNP_OK && !o->out);
	kpnp_arena_release(&a);
}

/* Marks nested inside one another, each rewound to several times before the next level: every level stays
   valid, and the levels are rewound to from the inside out. */
static void nest(kpnp_arena *a, kpnp_arena_mark *marks, size_t *used_at, size_t levels)
{
	size_t level;
	unsigned again;
	void *p;

	for (level = 0; level < levels; level++) {
		TEST_CHECK(alloc_ok(a, 8, 1, &p));
		marks[level] = kpnp_arena_mark_now(a);
		used_at[level] = kpnp_arena_used(a);
		for (again = 0; again < 3u; again++) {
			TEST_CHECK(alloc_ok(a, 16, 1, &p));
			TEST_CHECK(kpnp_arena_rewind(a, marks[level]) == KPNP_OK);
		}
	}
}

static void nested_marks(void)
{
	uint64_t storage[512];
	kpnp_arena a;
	kpnp_arena_config c = kpnp_test_arena_config(0, 0, kpnp_mspan_of(storage, sizeof storage), NULL);
	kpnp_arena_mark marks[KPNP_ARENA_CUTS + 4u];
	size_t used_at[KPNP_ARENA_CUTS + 4u];
	size_t level;

	kpnp_test_arena_start(&a);
	TEST_ASSERT(kpnp_arena_init(&a, &c) == KPNP_OK);
	nest(&a, marks, used_at, KPNP_ARENA_CUTS);
	for (level = KPNP_ARENA_CUTS; level > 0u; level--) {
		TEST_CHECK_(kpnp_arena_rewind(&a, marks[level - 1u]) == KPNP_OK, "level %u", (unsigned)(level - 1u));
		TEST_CHECK(kpnp_arena_used(&a) == used_at[level - 1u]);
	}
	/* deeper than the arena keeps (the reset is a rewind point too): the innermost KPNP_ARENA_CUTS - 1 levels are
	   accepted; a valid mark of an outer level may be refused, and then nothing changes */
	kpnp_arena_reset(&a);
	nest(&a, marks, used_at, KPNP_ARENA_CUTS + 4u);
	for (level = KPNP_ARENA_CUTS + 4u; level > 0u; level--) {
		size_t before = kpnp_arena_used(&a);
		kpnp_result r = kpnp_arena_rewind(&a, marks[level - 1u]);

		/* the outer five: four levels beyond what the arena keeps, and one for the reset */
		TEST_CHECK_(r == KPNP_OK || (r == KPNP_E_INVALID && level <= 5u), "level %u", (unsigned)(level - 1u));
		TEST_CHECK(kpnp_arena_used(&a) == (r == KPNP_OK ? used_at[level - 1u] : before));
	}
	kpnp_arena_release(&a);
}

/* ---- the property: random operations against a model of the live blocks ---- */

/* The property's source: chunks off the allocator's alignment when odd is 1, larger than asked by up to extra_max
   bytes, and refused one time in four when fail_some is set. held counts the bytes of chunks out. */
typedef struct chaos_source {
	kpnp_test_rand *rnd;
	size_t extra_max;
	size_t odd;
	bool fail_some;
	size_t held;
	unsigned live;
} chaos_source;

static kpnp_mspan chaos_take(void *ctx, size_t min_bytes)
{
	chaos_source *cs = (chaos_source *)ctx;
	uint64_t refuse = kpnp_test_rand_next(cs->rnd) % 4u;
	uint64_t extra = kpnp_test_rand_next(cs->rnd) % (cs->extra_max + 1u);
	size_t n = min_bytes + (size_t)extra;
	uint8_t *raw;

	if ((cs->fail_some && refuse == 0u) || min_bytes > 1000000u) {
		return kpnp_mspan_of(NULL, 0);
	}
	raw = (uint8_t *)malloc(n + 1u);
	if (raw == NULL) {
		return kpnp_mspan_of(NULL, 0);
	}
	cs->held += n;
	cs->live++;
	return kpnp_mspan_of(raw + cs->odd, n);
}

static void chaos_give_back(void *ctx, kpnp_mspan chunk)
{
	chaos_source *cs = (chaos_source *)ctx;

	cs->held -= chunk.n;
	cs->live--;
	free(chunk.p - cs->odd);
}

#define LIVE_MAX 400u
#define MARKS_MAX (KPNP_ARENA_CUTS - 1u) /* so that every mark the model holds is within what the arena keeps */
#define STALE_MAX 32u

typedef struct live_block {
	uint8_t *p;
	size_t n;
	uint8_t pattern;
} live_block;

typedef struct model_mark {
	kpnp_arena_mark m;
	size_t live; /* how many blocks were live at the mark */
	size_t used; /* kpnp_arena_used at the mark */
} model_mark;

typedef struct model {
	live_block live[LIVE_MAX];
	size_t count;
	model_mark marks[MARKS_MAX]; /* valid marks, oldest first */
	size_t marks_count;
	model_mark stale[STALE_MAX]; /* marks a rewind or reset went below: every rewind to one is refused */
	size_t stale_count;
} model;

static bool blocks_intact(const model *m)
{
	size_t i;

	for (i = 0; i < m->count; i++) {
		if (!all_bytes_are(m->live[i].p, m->live[i].n, m->live[i].pattern)) {
			return false;
		}
	}
	return true;
}

static bool overlaps(const model *m, const uint8_t *p, size_t n)
{
	size_t i;

	for (i = 0; i < m->count; i++) {
		if (p < m->live[i].p + m->live[i].n && m->live[i].p < p + n) {
			return true;
		}
	}
	return false;
}

/* The block size: mostly small, one time in ten up to 3000 bytes. */
static size_t draw_bytes(kpnp_test_rand *rnd)
{
	uint64_t large = kpnp_test_rand_next(rnd) % 10u;
	uint64_t n = kpnp_test_rand_next(rnd) % (large == 0u ? 3000u : 64u);

	return 1u + (size_t)n;
}

/* One allocation: false when something is wrong. A NOMEM changes nothing; a block is zero, aligned and clear of
   every live block, then filled with a pattern. */
static bool step_alloc(kpnp_arena *a, model *m, kpnp_test_rand *rnd)
{
	size_t bytes = draw_bytes(rnd);
	size_t align = (size_t)1u << (kpnp_test_rand_next(rnd) % 5u);
	uint8_t pattern = (uint8_t)(1u + kpnp_test_rand_next(rnd) % 255u);
	size_t used_before = kpnp_arena_used(a);
	size_t held_before = kpnp_arena_held(a);
	kpnp_result r;
	void *v;

	if (m->count == LIVE_MAX) {
		return true;
	}
	r = kpnp_arena_alloc(a, bytes, align, &v);
	if (r == KPNP_E_NOMEM) {
		return v == NULL && kpnp_arena_used(a) == used_before && kpnp_arena_held(a) == held_before;
	}
	if (r != KPNP_OK || v == NULL || ((uintptr_t)v % align) != 0u) {
		return false;
	}
	if (!all_bytes_are((const uint8_t *)v, bytes, 0u) || overlaps(m, (const uint8_t *)v, bytes)) {
		return false;
	}
	if (kpnp_arena_used(a) < used_before + bytes) {
		return false;
	}
	memset(v, pattern, bytes);
	m->live[m->count].p = (uint8_t *)v;
	m->live[m->count].n = bytes;
	m->live[m->count].pattern = pattern;
	m->count++;
	return true;
}

static void step_mark(kpnp_arena *a, model *m)
{
	if (m->marks_count < MARKS_MAX) {
		m->marks[m->marks_count].m = kpnp_arena_mark_now(a);
		m->marks[m->marks_count].live = m->count;
		m->marks[m->marks_count].used = kpnp_arena_used(a);
		m->marks_count++;
	}
}

/* The valid marks from first on are dropped; those strictly above the point the arena went back to are stale. */
static void drop_marks(model *m, size_t first, size_t used)
{
	size_t i;

	for (i = first; i < m->marks_count; i++) {
		if (m->marks[i].used > used && m->stale_count < STALE_MAX) {
			m->stale[m->stale_count++] = m->marks[i];
		}
	}
	m->marks_count = first;
}

/* Back to a valid mark chosen by the draw: accepted, and the blocks after it are gone. */
static bool step_rewind(kpnp_arena *a, model *m, kpnp_test_rand *rnd)
{
	size_t k;
	bool ok;

	if (m->marks_count == 0u) {
		return true;
	}
	k = (size_t)(kpnp_test_rand_next(rnd) % m->marks_count);
	ok = blocks_intact(m) && kpnp_arena_rewind(a, m->marks[k].m) == KPNP_OK;
	ok = ok && kpnp_arena_used(a) == m->marks[k].used;
	m->count = m->marks[k].live;
	drop_marks(m, k + 1u, m->marks[k].used);
	return ok;
}

/* Back to a stale mark: refused, and nothing changes. */
static bool step_stale(kpnp_arena *a, model *m, kpnp_test_rand *rnd)
{
	size_t used = kpnp_arena_used(a);
	size_t held = kpnp_arena_held(a);
	size_t k;

	if (m->stale_count == 0u) {
		return true;
	}
	k = (size_t)(kpnp_test_rand_next(rnd) % m->stale_count);
	return kpnp_arena_rewind(a, m->stale[k].m) == KPNP_E_INVALID && kpnp_arena_used(a) == used
		&& kpnp_arena_held(a) == held && blocks_intact(m);
}

static bool step_reset(kpnp_arena *a, model *m, const chaos_source *cs)
{
	bool ok = blocks_intact(m);

	kpnp_arena_reset(a);
	m->count = 0u;
	drop_marks(m, 0u, 0u);
	return ok && kpnp_arena_used(a) == 0u && cs->live == 0u;
}

/* One operation chosen by the draw, then the invariants: held within the budget and equal to the chunks out plus
   the first block, used within held. */
static bool step(kpnp_arena *a, model *m, kpnp_test_rand *rnd, const chaos_source *cs, const kpnp_arena_config *c)
{
	uint64_t op = kpnp_test_rand_next(rnd) % 100u;
	bool ok;

	if (op < 65u) {
		ok = step_alloc(a, m, rnd);
	} else if (op < 78u) {
		step_mark(a, m);
		ok = true;
	} else if (op < 91u) {
		ok = step_rewind(a, m, rnd);
	} else if (op < 97u) {
		ok = step_stale(a, m, rnd);
	} else {
		ok = step_reset(a, m, cs);
	}
	return ok && kpnp_arena_held(a) <= c->budget && kpnp_arena_held(a) == cs->held + c->first.n
		&& kpnp_arena_used(a) <= kpnp_arena_held(a);
}

/* One trial: a configuration drawn from the trial number and the generator, then 2000 operations. */
static bool trial(unsigned t, kpnp_test_rand *rnd, model *m)
{
	uint8_t storage[301];
	chaos_source cs;
	kpnp_chunk_source src;
	kpnp_arena a;
	kpnp_arena_config c;
	kpnp_mspan first;
	uint64_t budget = 4000u + kpnp_test_rand_next(rnd) % 20000u;
	uint64_t chunk_bytes = kpnp_test_rand_next(rnd) % 2000u;
	unsigned n;
	bool ok = true;

	memset(&cs, 0, sizeof cs);
	cs.rnd = rnd;
	cs.extra_max = (size_t)(t % 3u) * 200u;
	cs.fail_some = t % 2u == 1u;
	cs.odd = t % 4u >= 2u ? 1u : 0u;
	memset(&src, 0, sizeof src);
	src.size = (uint32_t)sizeof src;
	src.ctx = &cs;
	src.take = chaos_take;
	src.give_back = chaos_give_back;
	first = kpnp_mspan_of(storage + (t & 1u), t % 5u == 0u ? 0u : 300u);
	c = kpnp_test_arena_config((size_t)budget, (size_t)chunk_bytes, first, &src);
	memset(m, 0, sizeof *m);
	kpnp_test_arena_start(&a);
	if (kpnp_arena_init(&a, &c) != KPNP_OK) {
		return false;
	}
	for (n = 0; n < 2000u && ok; n++) {
		ok = step(&a, m, rnd, &cs, &c);
		ok = ok && (n % 64u != 0u || blocks_intact(m));
		if (!ok) {
			TEST_MSG("trial %u, operation %u", t, n);
		}
	}
	ok = ok && blocks_intact(m);
	kpnp_arena_release(&a);
	return ok && cs.live == 0u && cs.held == 0u;
}

static void random_ops(void)
{
	kpnp_test_rand rnd = kpnp_test_rand_seed(UINT64_C(0xA2E4A001));
	model *m = (model *)calloc(1, sizeof *m);
	unsigned t;
	bool ok = true;

	TEST_ASSERT(m != NULL);
	for (t = 0; t < 100u && ok; t++) {
		ok = trial(t, &rnd, m);
	}
	TEST_CHECK(ok);
	free(m);
}

TEST_LIST = {
	{ "fixed_arena", fixed_arena },
	{ "fixed_arena_empty", fixed_arena_empty },
	{ "alignment", alignment },
	{ "zeroed", zeroed },
	{ "budget", budget },
	{ "budget_exact_and_oversize", budget_exact_and_oversize },
	{ "mark_rewind", mark_rewind },
	{ "mark_after_rewind_past", mark_after_rewind_past },
	{ "mark_in_reused_chunk", mark_in_reused_chunk },
	{ "nested_marks", nested_marks },
	{ "reset_release", reset_release },
	{ "large_alloc", large_alloc },
	{ "array_overflow", array_overflow },
	{ "bad_size_member", bad_size_member },
	{ "init_arguments", init_arguments },
	{ "random_ops", random_ops },
	{ NULL, NULL }
};
