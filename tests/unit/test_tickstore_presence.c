/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.tickstore_presence: the tick store's record of which snapshots kept for a client slot held an entity
   (kpnp_tickstore_absent_after, 8.2) against a model in the test, the set of entities of every snapshot kept: no
   snapshot above the base; the entity absent from the newest snapshot or from one between; present throughout; the
   run of consecutive numbers a lost acknowledgement makes (an entity absent, then present in two snapshots, the base
   before the absence); a run of 300 (saturation at 255); the entity absent for exactly 256 snapshots and then back,
   from every base; a base 255 and 256 below the newest; numbers that skip; a store without presence; an entity
   number past the configured count; the resets of a slot and of the level; eviction under a tight budget; a
   snapshot not kept; the fixed part with and without presence; and a seeded sweep. The answer is never false where
   the model finds the entity missing from a snapshot above the base, for any numbers; it equals the model's when the
   numbers from the base to the newest rise by one and the base is at most 255 below the newest. A base that does not
   hold the entity is outside the contract and is not asked, but for one case that shows a reset zeroed a slot. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "codec/kpnp_bind.h"
#include "codec/kpnp_rowpack.h"
#include "kpnp_test_tickfix.h"
#include "kpnp_test_rand.h"
#include "sm/kpnp_tickstore.h"

#define ENTITIES 64u /* the store's entity numbers */
#define USED 63u     /* the entity numbers the tick holds and a snapshot may hold: 1 to USED, the store's highest among them */
#define SLOTS 3u
#define NUMS 1100u   /* the snapshot numbers the model follows */
#define BIG_BUDGET ((size_t)8 << 20)
#define E 7u /* the entity the cases follow */
#define PART_ALIGN 16u /* the fixed part's parts are multiples of this many bytes */

static kpnp_tickstore *g_ts;
static kpnp_tickstore_config g_cfg;
static kpnp_wval g_player[KC_MAX_FIELDS];

/* The model: for each slot, which numbers were kept, the entities each held, and the newest. */
static bool g_in[SLOTS][NUMS][ENTITIES];
static bool g_kept[SLOTS][NUMS];
static uint64_t g_last[SLOTS];

static kpnp_tickstore_config config(size_t budget, size_t clients, size_t entities, bool presence)
{
	kpnp_tickstore_config c;

	memset(&c, 0, sizeof c);
	c.budget = budget;
	c.clients = clients;
	c.entities = entities;
	c.presence = presence;
	return c;
}

/* Tick t with entities 1 to USED. */
static void tick_put(uint64_t t)
{
	kpnp_wval row[KC_MAX_FIELDS];
	size_t e;

	CHECK_R(kpnp_tickstore_tick_begin(g_ts, kpnp_tick_of(t)), KPNP_OK);
	for (e = 1u; e <= USED; e++) {
		memset(row, 0, sizeof row);
		row[0].v = t * 100u + e;
		CHECK_R(kpnp_tickstore_tick_row(g_ts, kpnp_entity_of((uint32_t)e), g_cls[KC_ENTITY], row), KPNP_OK);
	}
	CHECK_R(kpnp_tickstore_tick_end(g_ts, true), KPNP_OK);
}

/* A store over a counting allocator, its slots begun (history 32), a tick kept; the model empty. */
static void store_open(const kpnp_tickstore_config *cfg)
{
	size_t k;

	g_ts = tickfix_open(cfg);
	g_cfg = *cfg;
	memset(g_in, 0, sizeof g_in);
	memset(g_kept, 0, sizeof g_kept);
	memset(g_last, 0, sizeof g_last);
	for (k = 0u; k < cfg->clients && k < SLOTS; k++) {
		CHECK_R(kpnp_tickstore_client_reset(g_ts, k, 32u), KPNP_OK);
	}
	tick_put(1u);
}

static void store_close(void)
{
	tickfix_close();
	g_ts = NULL;
}

/* The slot's model forgotten, as a reset of the slot does. */
static void model_forget(size_t k)
{
	memset(g_in[k], 0, sizeof g_in[k]);
	memset(g_kept[k], 0, sizeof g_kept[k]);
	g_last[k] = 0u;
}

/* Slot k's snapshot n, holding the entities e with set[e] (one flag a number, 0 to ENTITIES - 1); kept or dropped
   whole. A kept snapshot joins the model. */
static kpnp_result snap_put(size_t k, uint64_t n, const bool *set, bool keep)
{
	kpnp_tickstore_wire player = {g_cls[KC_PLAYER], g_player};
	size_t count = 0u;
	size_t e;
	kpnp_result r;

	for (e = 1u; e <= USED; e++) {
		count += set[e] ? 1u : 0u;
	}
	r = kpnp_tickstore_snap_begin(g_ts, k, kpnp_snap_num_of(n), player, count);
	if (r != KPNP_OK) {
		return r;
	}
	for (e = 1u; e <= USED; e++) {
		kpnp_tickstore_ref ref;

		if (set[e]) {
			CHECK_R(kpnp_tickstore_row_of(g_ts, kpnp_entity_of((uint32_t)e), &ref), KPNP_OK);
			CHECK_R(kpnp_tickstore_snap_add(g_ts, kpnp_entity_of((uint32_t)e), ref), KPNP_OK);
		}
	}
	CHECK_R(kpnp_tickstore_snap_end(g_ts, keep), KPNP_OK);
	if (keep && n < NUMS) {
		memcpy(g_in[k][n], set, ENTITIES);
		g_kept[k][n] = true;
		g_last[k] = n;
	}
	return KPNP_OK;
}

/* The set of entities with only E (has) or none. */
static void set_e(bool *set, bool has)
{
	memset(set, 0, ENTITIES);
	set[E] = has;
}

static void keep_e(size_t k, uint64_t n, bool has)
{
	bool set[ENTITIES];

	set_e(set, has);
	CHECK_R(snap_put(k, n, set, true), KPNP_OK);
}

/* The numbers n1 to n2 inclusive, each holding E or not. */
static void keep_run(size_t k, uint64_t n1, uint64_t n2, bool has)
{
	uint64_t n;

	for (n = n1; n <= n2; n++) {
		keep_e(k, n, has);
	}
}

/* Whether the model finds e missing from a snapshot of slot k kept above base. */
static bool model_missing(size_t k, uint32_t e, uint64_t base)
{
	uint64_t n;

	for (n = base + 1u; n <= g_last[k]; n++) {
		if (g_kept[k][n] && !g_in[k][n][e]) {
			return true;
		}
	}
	return false;
}

/* Whether every number from base to the slot's newest was kept. */
static bool model_dense(size_t k, uint64_t base)
{
	uint64_t n;

	for (n = base; n <= g_last[k]; n++) {
		if (!g_kept[k][n]) {
			return false;
		}
	}
	return true;
}

static bool absent(size_t k, uint32_t e, uint64_t base)
{
	return kpnp_tickstore_absent_after(g_ts, k, kpnp_entity_of(e), kpnp_snap_num_of(base));
}

/* The answer got for entity e and a base that holds it, against the model: never false where the model finds e
   missing; equal to the model's when the numbers rise by one up to the newest and the base is at most 255 below it. */
static void check_answer(size_t k, uint32_t e, uint64_t base, bool got)
{
	bool want = model_missing(k, e, base);

	TEST_CHECK_(!want || got, "slot %u entity %u base %llu: false, but the model finds it missing from a snapshot "
	            "above (newest %llu)", (unsigned)k, (unsigned)e, (unsigned long long)base,
	            (unsigned long long)g_last[k]);
	if (g_cfg.presence && base < g_last[k] && g_last[k] - base <= 255u && model_dense(k, base)) {
		TEST_CHECK_(got == want, "slot %u entity %u base %llu: %d, the model says %d (newest %llu)", (unsigned)k,
		            (unsigned)e, (unsigned long long)base, (int)got, (int)want, (unsigned long long)g_last[k]);
	}
}

/* The query for entity e and a base that holds it, against the model. */
static void check_one(size_t k, uint32_t e, uint64_t base)
{
	check_answer(k, e, base, absent(k, e, base));
}

/* The query and the walk's answer (one absence for the slot and base, asked about every entity, as the encoder does)
   against the model, for every kept base of slot k that the store still has and every entity that base holds. */
static void check_slot(size_t k)
{
	uint64_t n;

	for (n = 1u; n <= g_last[k] && n < NUMS; n++) {
		kpnp_tickstore_snap s;
		kpnp_tickstore_absence walk;
		uint32_t e;

		if (!g_kept[k][n] || kpnp_tickstore_get(g_ts, k, kpnp_snap_num_of(n), &s) != KPNP_OK) {
			continue;
		}
		walk = kpnp_tickstore_absence_of(g_ts, k, kpnp_snap_num_of(n));
		for (e = 1u; e <= USED; e++) {
			if (g_in[k][n][e]) {
				check_one(k, e, n);
				check_answer(k, e, n, kpnp_tickstore_absence_missed(&walk, kpnp_entity_of(e)));
			}
		}
	}
}

/* check_slot on every 30th call. */
static void check_slot_every(size_t k)
{
	static size_t calls;

	if (++calls % 30u == 0u) {
		check_slot(k);
	}
}

/* 8.2: with no snapshot kept above the base the answer is false, whatever the history; a slot that does not exist,
   or has not begun, is answered true. */
static void no_snapshot_above_the_base(void)
{
	kpnp_tickstore_config c = config(BIG_BUDGET, SLOTS + 1u, ENTITIES, true);

	store_open(&c);
	TEST_CHECK(!absent(0u, E, 1u)); /* begun, nothing kept: the base is at or above the newest */
	keep_run(0u, 1u, 5u, true);
	TEST_CHECK(!absent(0u, E, 5u) && !absent(0u, E, 6u) && !absent(0u, E, 900u));
	TEST_CHECK(!absent(0u, E, 4u));
	TEST_CHECK(absent(99u, E, 1u)); /* no such slot */
	TEST_CHECK(absent(SLOTS, E, 5u)); /* a slot never begun */
	store_close();
}

/* The entity is missing from the newest snapshot, or from one between the base and the newest. */
static void absent_from_the_newest_or_the_middle(void)
{
	kpnp_tickstore_config c = config(BIG_BUDGET, SLOTS, ENTITIES, true);

	store_open(&c);
	keep_e(0u, 1u, true);
	keep_e(0u, 2u, true);
	keep_e(0u, 3u, false);
	TEST_CHECK(absent(0u, E, 2u) && absent(0u, E, 1u));
	keep_e(1u, 1u, true);
	keep_e(1u, 2u, false);
	keep_e(1u, 3u, true);
	TEST_CHECK(absent(1u, E, 1u));
	TEST_CHECK(!absent(1u, E, 3u));
	check_slot(0u);
	check_slot(1u);
	store_close();
}

/* Present in every snapshot from every base. */
static void present_throughout(void)
{
	kpnp_tickstore_config c = config(BIG_BUDGET, SLOTS, ENTITIES, true);
	uint64_t b;

	store_open(&c);
	keep_run(0u, 1u, 30u, true);
	for (b = 1u; b <= 30u; b++) {
		TEST_CHECK_(!absent(0u, E, b), "base %llu", (unsigned long long)b);
	}
	check_slot(0u);
	store_close();
}

/* The sequence a lost acknowledgement makes: the entity is in snapshot 1, missing from 2, in 3 and 4. Snapshot 3 is
   lost, so the next base is 1: absent. The base 3, which holds it, and 4 are not. */
static void lost_snapshot_after_an_absence(void)
{
	kpnp_tickstore_config c = config(BIG_BUDGET, SLOTS, ENTITIES, true);

	store_open(&c);
	keep_e(0u, 1u, true);
	keep_e(0u, 2u, false);
	keep_e(0u, 3u, true);
	keep_e(0u, 4u, true);
	TEST_CHECK(absent(0u, E, 1u));
	TEST_CHECK(!absent(0u, E, 3u) && !absent(0u, E, 4u));
	check_slot(0u);
	store_close();
}

/* A run of 300 snapshots holding the entity: a base 255 below the newest is not absent, one 256 below is (the run
   counts to 255, which stands for 255 or more). */
static void run_of_300(void)
{
	kpnp_tickstore_config c = config(BIG_BUDGET, SLOTS, ENTITIES, true);
	uint64_t b;

	store_open(&c);
	keep_run(0u, 1u, 300u, true);
	TEST_CHECK(!absent(0u, E, 45u)); /* 255 below 300 */
	TEST_CHECK(absent(0u, E, 44u));  /* 256 below */
	TEST_CHECK(absent(0u, E, 1u));
	for (b = 45u; b < 300u; b++) {
		TEST_CHECK_(!absent(0u, E, b), "base %llu", (unsigned long long)b);
	}
	for (b = 1u; b < 45u; b++) {
		TEST_CHECK_(absent(0u, E, b), "base %llu", (unsigned long long)b);
	}
	check_slot(0u);
	store_close();
}

/* The entity absent for exactly 256 snapshots, then back: the low byte of the number that last held it is the low
   byte of the one before its return, and a base from before the absence is still absent, from every base. */
static void absent_exactly_256_then_back(void)
{
	kpnp_tickstore_config c = config(BIG_BUDGET, SLOTS, ENTITIES, true);
	uint64_t b;

	store_open(&c);
	keep_e(0u, 1u, true);
	keep_run(0u, 2u, 257u, false); /* 256 snapshots */
	keep_run(0u, 258u, 262u, true);
	TEST_CHECK(absent(0u, E, 1u));
	for (b = 258u; b < 262u; b++) {
		TEST_CHECK_(!absent(0u, E, b), "base %llu", (unsigned long long)b);
	}
	check_slot(0u);
	/* the same, once more in the same slot: back to absent for 256 and 255 and 257 */
	keep_run(0u, 263u, 518u, false);
	keep_run(0u, 519u, 521u, true);
	TEST_CHECK(absent(0u, E, 262u) && absent(0u, E, 258u) && absent(0u, E, 1u));
	TEST_CHECK(!absent(0u, E, 519u) && !absent(0u, E, 520u));
	check_slot(0u);
	store_close();
}

/* Absent for 255 and for 257, then back. */
static void absent_255_and_257_then_back(void)
{
	kpnp_tickstore_config c = config(BIG_BUDGET, SLOTS, ENTITIES, true);

	store_open(&c);
	keep_e(0u, 1u, true);
	keep_run(0u, 2u, 256u, false);
	keep_run(0u, 257u, 259u, true);
	TEST_CHECK(absent(0u, E, 1u) && !absent(0u, E, 257u));
	check_slot(0u);
	keep_e(1u, 1u, true);
	keep_run(1u, 2u, 258u, false);
	keep_run(1u, 259u, 261u, true);
	TEST_CHECK(absent(1u, E, 1u) && !absent(1u, E, 259u));
	check_slot(1u);
	store_close();
}

/* Numbers that skip: the answer is never false where the model finds the entity missing, and a gap before the newest
   snapshot makes it true (it cannot tell the numbers between held it). */
static void skipped_numbers(void)
{
	kpnp_tickstore_config c = config(BIG_BUDGET, SLOTS, ENTITIES, true);

	store_open(&c);
	keep_e(0u, 1u, true);
	keep_e(0u, 2u, true);
	keep_e(0u, 5u, true);
	keep_e(0u, 6u, true);
	TEST_CHECK(absent(0u, E, 1u) && absent(0u, E, 2u)); /* 3 and 4 are not known to have held it */
	TEST_CHECK(!absent(0u, E, 5u));
	check_slot(0u);
	keep_e(1u, 1u, true);
	keep_e(1u, 3u, false);
	keep_e(1u, 4u, true);
	TEST_CHECK(absent(1u, E, 1u));
	check_slot(1u);
	/* a gap of exactly 256 numbers between two snapshots that hold the entity */
	keep_e(2u, 1u, true);
	keep_e(2u, 257u, true);
	keep_e(2u, 258u, true);
	TEST_CHECK(absent(2u, E, 1u));
	check_slot(2u);
	store_close();
}

/* Without presence the answer is true whenever a snapshot was kept above the base, and false at or above the
   newest. */
static void presence_off(void)
{
	kpnp_tickstore_config c = config(BIG_BUDGET, SLOTS, ENTITIES, false);

	store_open(&c);
	keep_run(0u, 1u, 4u, true);
	TEST_CHECK(absent(0u, E, 1u) && absent(0u, E, 3u));
	TEST_CHECK(!absent(0u, E, 4u) && !absent(0u, E, 5u));
	TEST_CHECK(!absent(2u, E, 1u)); /* a slot begun with nothing kept */
	check_slot(0u);
	store_close();
}

/* An entity number at or past the configured count has no presence: true when a snapshot was kept above the base. */
static void entity_past_the_count(void)
{
	kpnp_tickstore_config c = config(BIG_BUDGET, SLOTS, ENTITIES, true);

	store_open(&c);
	keep_run(0u, 1u, 4u, true);
	TEST_CHECK(kpnp_tickstore_absent_after(g_ts, 0u, kpnp_entity_of(ENTITIES), kpnp_snap_num_of(1u)));
	TEST_CHECK(kpnp_tickstore_absent_after(g_ts, 0u, kpnp_entity_of(100000u), kpnp_snap_num_of(3u)));
	TEST_CHECK(!kpnp_tickstore_absent_after(g_ts, 0u, kpnp_entity_of(ENTITIES), kpnp_snap_num_of(4u)));
	TEST_CHECK(kpnp_tickstore_absent_after(g_ts, 0u, kpnp_entity_of(0u), kpnp_snap_num_of(1u)));
	store_close();
}

static uint64_t written(void)
{
	kpnp_tickstore_stats st;

	memset(&st, 0, sizeof st);
	kpnp_tickstore_stats_get(g_ts, &st);
	return st.presence_written;
}

/* The store's highest entity number, ENTITIES - 1, is a number like any other: held by a run of snapshots, then
   missing from one, then back. Another entity's reference added under a number at or past the count writes no
   presence, and the entity numbers below it are as they were. The count of presence entries written is the entries
   of the snapshots kept, and a reset of a slot or of the level adds none. */
static void top_entity_and_past_the_count(void)
{
	kpnp_tickstore_config c = config(BIG_BUDGET, SLOTS, ENTITIES, true);
	kpnp_tickstore_wire player = {NULL, g_player};
	kpnp_tickstore_ref ref;
	bool set[ENTITIES];
	uint64_t before;

	store_open(&c);
	memset(set, 0, sizeof set);
	set[USED] = true;
	set[E] = true;
	CHECK_R(snap_put(0u, 1u, set, true), KPNP_OK);
	CHECK_R(snap_put(0u, 2u, set, true), KPNP_OK);
	set[USED] = false;
	CHECK_R(snap_put(0u, 3u, set, true), KPNP_OK);
	set[USED] = true;
	CHECK_R(snap_put(0u, 4u, set, true), KPNP_OK);
	TEST_CHECK(absent(0u, USED, 1u) && absent(0u, USED, 2u) && !absent(0u, USED, 3u));
	TEST_CHECK(!absent(0u, E, 1u));
	check_slot(0u);
	/* snapshot 5: E, then the entity numbers ENTITIES and 100000 under E's reference */
	player.cls = g_cls[KC_PLAYER];
	before = written();
	CHECK_R(kpnp_tickstore_snap_begin(g_ts, 0u, kpnp_snap_num_of(5u), player, 3u), KPNP_OK);
	CHECK_R(kpnp_tickstore_row_of(g_ts, kpnp_entity_of(E), &ref), KPNP_OK);
	CHECK_R(kpnp_tickstore_snap_add(g_ts, kpnp_entity_of(E), ref), KPNP_OK);
	CHECK_R(kpnp_tickstore_snap_add(g_ts, kpnp_entity_of(ENTITIES), ref), KPNP_OK);
	CHECK_R(kpnp_tickstore_snap_add(g_ts, kpnp_entity_of(100000u), ref), KPNP_OK);
	CHECK_R(kpnp_tickstore_snap_end(g_ts, true), KPNP_OK);
	TEST_CHECK_(written() - before == 1u, "written %u", (unsigned)(written() - before));
	TEST_CHECK(absent(0u, USED, 4u)); /* missing from snapshot 5 */
	TEST_CHECK(!absent(0u, E, 4u));
	TEST_CHECK(absent(0u, ENTITIES, 4u) && absent(0u, 100000u, 4u)); /* no presence for such a number */
	before = written();
	CHECK_R(kpnp_tickstore_client_reset(g_ts, 0u, 32u), KPNP_OK);
	kpnp_tickstore_reset(g_ts);
	TEST_CHECK_(written() == before, "a reset wrote %u", (unsigned)(written() - before));
	store_close();
}

/* A reset of the slot forgets its snapshots and its presence: the numbers begin again, and a base from the new
   numbers is read as the new run says. A reset of the level makes every slot not begun. */
static void resets(void)
{
	kpnp_tickstore_config c = config(BIG_BUDGET, SLOTS, ENTITIES, true);

	store_open(&c);
	keep_run(0u, 1u, 3u, true);
	keep_run(1u, 1u, 3u, true);
	CHECK_R(kpnp_tickstore_client_reset(g_ts, 0u, 32u), KPNP_OK);
	model_forget(0u);
	TEST_CHECK(!absent(0u, E, 1u)); /* nothing kept: at or above the newest */
	/* a base that does not hold the entity is outside the contract; it shows the row was zeroed: with the old run of 3
	   at number 3 left, the base 1 would read as present, with none it is absent */
	keep_run(0u, 1u, 3u, false);
	TEST_CHECK(absent(0u, E, 1u));
	TEST_CHECK(!absent(1u, E, 1u)); /* the other slot is as it was */
	keep_run(0u, 4u, 6u, true);
	TEST_CHECK(!absent(0u, E, 4u));
	check_slot(0u);
	check_slot(1u);
	kpnp_tickstore_reset(g_ts);
	TEST_CHECK(absent(1u, E, 1u)); /* not begun since the level's reset */
	TEST_CHECK(absent(0u, E, 3u));
	tick_put(1u);
	CHECK_R(kpnp_tickstore_client_reset(g_ts, 1u, 32u), KPNP_OK);
	model_forget(0u);
	model_forget(1u);
	keep_run(1u, 1u, 3u, false);
	TEST_CHECK(absent(1u, E, 1u)); /* the level's reset zeroed the row of slot 1 too */
	store_close();
}

/* Eviction at a tight budget drops snapshots, not presence: every snapshot still kept answers as the model says. */
static void eviction_under_a_tight_budget(void)
{
	kpnp_tickstore_config c = config(0u, SLOTS, ENTITIES, true);
	kpnp_test_rand rnd = kpnp_test_rand_seed(77u);
	kpnp_tickstore_stats st;
	uint64_t t;
	size_t k;

	c.budget = kpnp_tickstore_fixed_bytes(&c) + 1024u + 8u * (KPNP_TICKSTORE_PAGE_MIN + 256u);
	store_open(&c);
	for (t = 2u; t <= 80u; t++) {
		tick_put(t);
		for (k = 0u; k < SLOTS; k++) {
			bool set[ENTITIES];
			size_t e;

			memset(set, 0, sizeof set);
			for (e = 1u; e <= USED; e++) {
				set[e] = (kpnp_test_rand_next(&rnd) & 7u) != 0u;
			}
			CHECK_R(snap_put(k, t, set, true), KPNP_OK);
		}
		CHECK_R(kpnp_tickstore_drop_below(g_ts, 2u, kpnp_snap_num_of(t)), KPNP_OK);
	}
	memset(&st, 0, sizeof st);
	kpnp_tickstore_stats_get(g_ts, &st);
	TEST_CHECK_(st.evictions > 0u, "the budget evicts: %u", (unsigned)st.evictions);
	for (k = 0u; k < SLOTS; k++) {
		check_slot(k);
	}
	store_close();
}

/* A snapshot not kept leaves presence as it was: it is not a snapshot the client could have been sent. */
static void snapshot_not_kept(void)
{
	kpnp_tickstore_config c = config(BIG_BUDGET, SLOTS, ENTITIES, true);
	bool none[ENTITIES];

	store_open(&c);
	keep_e(0u, 1u, true);
	set_e(none, false);
	CHECK_R(snap_put(0u, 2u, none, false), KPNP_OK); /* made and dropped: E missing from it */
	keep_e(0u, 2u, true);
	TEST_CHECK(!absent(0u, E, 1u));
	check_slot(0u);
	store_close();
}

/* The fixed part grows by clients x entities x 2 bytes, to a multiple of 16, with presence, and not otherwise; the
   store reports it. */
static void fixed_bytes(void)
{
	static const size_t shape[3][2] = {{3u, ENTITIES}, {5u, 2049u}, {128u, 8192u}};
	size_t i;

	for (i = 0u; i < 3u; i++) {
		kpnp_tickstore_config off = config(BIG_BUDGET, shape[i][0], shape[i][1], false);
		kpnp_tickstore_config on = config(BIG_BUDGET, shape[i][0], shape[i][1], true);
		size_t part = (shape[i][0] * shape[i][1] * 2u + PART_ALIGN - 1u) / PART_ALIGN * PART_ALIGN;

		TEST_CHECK_(kpnp_tickstore_fixed_bytes(&off) != 0u, "shape %u", (unsigned)i);
		TEST_CHECK_(kpnp_tickstore_fixed_bytes(&on) == kpnp_tickstore_fixed_bytes(&off) + part,
		            "shape %u: %u with, %u without, part %u", (unsigned)i, (unsigned)kpnp_tickstore_fixed_bytes(&on),
		            (unsigned)kpnp_tickstore_fixed_bytes(&off), (unsigned)part);
	}
	{
		kpnp_tickstore_config on = config(BIG_BUDGET, SLOTS, ENTITIES, true);
		kpnp_tickstore_stats st;

		store_open(&on);
		memset(&st, 0, sizeof st);
		kpnp_tickstore_stats_get(g_ts, &st);
		TEST_CHECK(st.fixed_bytes == kpnp_tickstore_fixed_bytes(&on));
		store_close();
	}
}

/* One step of the sweep, drawn from r: a set, kept a few or many times in one slot after a skip of none, a few or 250
   and more numbers; an entity mostly keeps its place, so that its runs are long. Whether the step ran: not when the
   numbers would pass the model's. */
static bool sweep_step(kpnp_test_rand *rnd, size_t round)
{
	uint64_t r = kpnp_test_rand_next(rnd);
	size_t k = (size_t)((r >> 4) % SLOTS);
	size_t reps = (r & 0x100u) != 0u && round >= 2u ? 20u + (size_t)((r >> 20) % 40u) : 1u + (size_t)((r >> 8) % 4u);
	uint64_t skip = 0u;
	uint64_t n;
	bool set[ENTITIES];
	size_t e;

	if ((r & 31u) == 0u) {
		skip = 250u + (r >> 16) % 16u;
	} else if ((r & 7u) == 0u) {
		skip = (r >> 16) % 4u;
	}
	if (g_last[k] + skip + reps >= NUMS - 1u) {
		return false;
	}
	memset(set, 0, sizeof set);
	for (e = 1u; e <= USED; e++) {
		set[e] = (kpnp_test_rand_next(rnd) % 16u) < (e % 3u == 0u ? 15u : 8u);
	}
	n = g_last[k] + skip;
	while (reps-- > 0u) {
		CHECK_R(snap_put(k, ++n, set, true), KPNP_OK);
	}
	check_slot_every(k);
	return true;
}

/* Seeded sets and skips against the model. */
static void seeded_sweep(void)
{
	kpnp_tickstore_config c = config(BIG_BUDGET, SLOTS, ENTITIES, true);
	kpnp_test_rand rnd = kpnp_test_rand_seed(2026u);
	size_t round;

	for (round = 0u; round < 4u; round++) {
		size_t step;
		size_t k;

		store_open(&c);
		for (step = 0u; step < 120u; step++) {
			(void)sweep_step(&rnd, round);
		}
		for (k = 0u; k < SLOTS; k++) {
			check_slot(k);
		}
		store_close();
	}
}

TEST_LIST = {
	{"no_snapshot_above_the_base", no_snapshot_above_the_base},
	{"absent_from_the_newest_or_the_middle", absent_from_the_newest_or_the_middle},
	{"present_throughout", present_throughout},
	{"lost_snapshot_after_an_absence", lost_snapshot_after_an_absence},
	{"run_of_300", run_of_300},
	{"absent_exactly_256_then_back", absent_exactly_256_then_back},
	{"absent_255_and_257_then_back", absent_255_and_257_then_back},
	{"skipped_numbers", skipped_numbers},
	{"presence_off", presence_off},
	{"entity_past_the_count", entity_past_the_count},
	{"top_entity_and_past_the_count", top_entity_and_past_the_count},
	{"resets", resets},
	{"eviction_under_a_tight_budget", eviction_under_a_tight_budget},
	{"snapshot_not_kept", snapshot_not_kept},
	{"fixed_bytes", fixed_bytes},
	{"seeded_sweep", seeded_sweep},
	{NULL, NULL}
};
