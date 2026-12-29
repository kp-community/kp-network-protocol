/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.entity_return: an entity that returns to one client's view goes whole (8.2, 8.4, 16) through the public calls
   of a real server and a real client joined in memory (kpnp_test_repl.h), on a level of the classic profile whose
   old_origin.x, .y and .z are declared fresh, the rows the test's own. A client's base holds the entity; a snapshot
   made for the client after the base did not, whether it reached the client or not; the entity is in view again: its
   record starts afresh (head bit 1) and the client reads the entity's present fresh values, though the record from
   the base would leave them out. The same when no other field differs from the base (the record is then sent all the
   same), when two snapshots after the absence were lost, and when the entity is marked afresh as well. It does not
   fire for an entity that never left, for one whose removal was held back (the client still holds it), for a base
   made after the absence, nor on a level with no fresh field, whose record bytes stay. An entity whose whole record
   does not fit is not shown (removed, not held as the base has it) until the record is sent whole, whether the
   snapshot that removed it was acknowledged or not. Each of the first two runs by both callers of the rule, with the
   encoder's hold-back memory and without it. Then a level change, a connection that takes the slot afterwards, and
   the server's store: presence for the slots on every level, in the fixed part and the default budget, kept inside a
   budget the caller set, and the store a class declared after the level's first tick finds is the one it has. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "client_harness.h"
#include "entity_harness.h"
#include "endpoint/kpnp_server_impl.h"
#include "base/kpnp_arith.h"
#include "kpnp_test_alloc.h"
#include "kpnp_test_repl.h"
#include "kpnp_test_result.h"
#include "sm/kpnp_snapenc.h"
#include "sm/kpnp_tickstore.h"

#define PART_ALIGN 16u /* the store's fixed part's parts are multiples of this many bytes */
#define FILLERS_LEAST 10u /* the counts of entities that change at every tick that the case without hold-back's */
#define FILLERS_MOST 120u /* memory tries */
#define CONNS 64u      /* the connections of the server whose caller sets a budget */
#define STORE_SMALL ((size_t)300000u) /* a store share that holds the store but not hold-back's memory */

/* The hold-back memory of the encoder is there (the default budget) or not (a budget that holds the store but not
   that): set before the first tick, as the budget the caller gave. */
static void budget_small(void)
{
	kpnp_server *s = g_r.s.s;

	s->tick_budget = STORE_SMALL + 2u * s->max_conn * s->block_budget;
}

/* The mover as the next tick has it, in the client's view or not. */
static void step(float x, float px, bool in_view)
{
	mover_set(x, px);
	g_vis_count = in_view ? 1u : 0u;
	tick_carried();
}

/* The encoder's counts so far. */
static kpnp_snapenc_stats enc_stats(void)
{
	kpnp_snapenc_stats st;

	memset(&st, 0, sizeof st);
	kpnp_snapenc_stats_get(g_r.s.s->enc, &st);
	return st;
}

static uint64_t records_written(void)
{
	return enc_stats().records_written;
}

/* The encoder has hold-back's memory (a work array) or has not: which of the rule's two callers runs. */
static bool hold_back_memory(void)
{
	return kpnp_snapenc_entities(g_r.s.s->enc) != 0u;
}

/* ---- the entity that left a snapshot and came back ---- */

/* 16: the mover is sent whole in the first snapshot, changes at each snapshot (its old origin too, which the records
   from a base leave out) and is acknowledged; the snapshot after those is lost with the mover out of view; the
   snapshot after that has it back, on the base of the third. Its record starts afresh: the client reads the old
   origin of the tick, not the one of its entry. hold is whether the caller with hold-back's memory is the one that
   runs. */
static void reproduction(bool hold)
{
	kpnp_snap_num third;

	open_fresh(0u, 0u);
	if (!hold) {
		budget_small();
	}
	step(100.0f, 10.0f, true);
	TEST_CHECK_(hold_back_memory() == hold, "the encoder %s hold-back's memory", hold ? "has" : "has not");
	step(110.0f, 20.0f, true);
	step(120.0f, 30.0f, true);
	TEST_CHECK(mover_shows(120.0f, 10.0f));
	third = g_r.snap;
	g_lose = true;
	step(130.0f, 40.0f, false);
	g_lose = false;
	step(140.0f, 50.0f, true);
	TEST_CHECK_(g_base.v == third.v, "the base is snapshot %llu, not %llu", (unsigned long long)g_base.v,
	            (unsigned long long)third.v);
	TEST_CHECK(mover_shows(140.0f, 50.0f));
	close_pair();
}

static void reproduction_with_hold_back_memory(void)
{
	reproduction(true);
}

static void reproduction_without_hold_back_memory(void)
{
	reproduction(false);
}

/* 8.2, 8.4: the mover's row of the snapshot after the absence is the row its base holds, the old origin changed in the
   snapshot between them and not sent (the client holds the old origin of its entry): nothing differs from the base,
   and the record is sent all the same, with the mover's row. hold as for reproduction. */
static void equal_row(bool hold)
{
	kpnp_snap_num second;
	uint64_t before;

	open_fresh(0u, 0u);
	if (!hold) {
		budget_small();
	}
	step(100.0f, 10.0f, true);
	TEST_CHECK_(hold_back_memory() == hold, "the encoder %s hold-back's memory", hold ? "has" : "has not");
	before = records_written();
	step(100.0f, 20.0f, true);
	TEST_CHECK_(records_written() == before, "a changed old origin alone is no record");
	TEST_CHECK(mover_shows(100.0f, 10.0f));
	second = g_r.snap;
	g_lose = true;
	step(100.0f, 30.0f, false);
	g_lose = false;
	before = records_written();
	step(100.0f, 20.0f, true);
	TEST_CHECK_(g_base.v == second.v, "the base is snapshot %llu, not %llu", (unsigned long long)g_base.v,
	            (unsigned long long)second.v);
	TEST_CHECK_(records_written() == before + 1u, "the mover has a record: %llu after %llu",
	            (unsigned long long)records_written(), (unsigned long long)before);
	TEST_CHECK(mover_shows(100.0f, 20.0f));
	close_pair();
}

static void equal_row_with_hold_back_memory(void)
{
	equal_row(true);
}

static void equal_row_without_hold_back_memory(void)
{
	equal_row(false);
}

/* The snapshot after the lost absence is itself lost, and the one after that has the mover on the base before both:
   the snapshot just before it held the mover, and the absence is still above the base. */
static void lost_snapshot_after_the_absence(void)
{
	kpnp_snap_num third;

	open_fresh(0u, 0u);
	step(100.0f, 10.0f, true);
	step(110.0f, 20.0f, true);
	step(120.0f, 30.0f, true);
	third = g_r.snap;
	g_lose = true;
	step(130.0f, 40.0f, false);
	step(140.0f, 50.0f, true);
	g_lose = false;
	step(150.0f, 60.0f, true);
	TEST_CHECK_(g_base.v == third.v, "the base is snapshot %llu, not %llu", (unsigned long long)g_base.v,
	            (unsigned long long)third.v);
	TEST_CHECK(mover_shows(150.0f, 60.0f));
	close_pair();
}

/* An entity that never left the client's view: its records start from the base, the old origin as the client holds
   it, and a changed old origin alone is no record. */
static void healthy_client(void)
{
	size_t k;
	uint64_t before;

	open_fresh(0u, 0u);
	step(100.0f, 10.0f, true);
	for (k = 1u; k <= 6u; k++) {
		before = records_written();
		step(100.0f + 10.0f * (float)k, 10.0f + 10.0f * (float)k, true);
		TEST_CHECK_(records_written() == before + 1u, "snapshot %llu: one record", (unsigned long long)g_r.snap.v);
		TEST_CHECK(mover_shows(100.0f + 10.0f * (float)k, 10.0f));
	}
	before = records_written();
	step(160.0f, 99.0f, true);
	TEST_CHECK(records_written() == before);
	TEST_CHECK(mover_shows(160.0f, 10.0f));
	close_pair();
}

/* A base made after the absence: the snapshot with the mover gone was received and acknowledged, the mover came back
   (a record with no base row: afresh) and its later records are from the base again, the old origin as it was. */
static void base_after_the_absence(void)
{
	open_fresh(0u, 0u);
	step(100.0f, 10.0f, true);
	step(110.0f, 20.0f, false);
	step(120.0f, 30.0f, true);
	TEST_CHECK(mover_shows(120.0f, 30.0f));
	step(130.0f, 40.0f, true);
	TEST_CHECK_(g_base.v != 0u, "snapshot %llu has a base", (unsigned long long)g_r.snap.v);
	TEST_CHECK(mover_shows(130.0f, 30.0f));
	step(140.0f, 50.0f, true);
	TEST_CHECK(mover_shows(140.0f, 30.0f));
	close_pair();
}

/* The mover is marked afresh in the snapshot where it returns: one record afresh, as with either alone. */
static void afresh_mark_and_absence_together(void)
{
	open_fresh(0u, 0u);
	step(100.0f, 10.0f, true);
	step(110.0f, 20.0f, true);
	step(120.0f, 30.0f, true);
	g_lose = true;
	step(130.0f, 40.0f, false);
	g_lose = false;
	g_afresh[MOVER] = 1u;
	step(140.0f, 50.0f, true);
	g_afresh[MOVER] = 0u;
	TEST_CHECK(mover_shows(140.0f, 50.0f));
	step(150.0f, 60.0f, true);
	TEST_CHECK(mover_shows(150.0f, 50.0f));
	close_pair();
}

/* A level with no fresh field: the same run as reproduction sends the record from the base, whose old origin is a
   field like any, and its bytes are those of a server with no such rule. */
static void no_fresh_field(void)
{
	kpnp_snapenc_stats before;
	kpnp_snapenc_stats after;

	open_with(0u, 0u, 0u);
	step(100.0f, 10.0f, true);
	step(110.0f, 20.0f, true);
	step(120.0f, 30.0f, true);
	g_lose = true;
	step(130.0f, 40.0f, false);
	g_lose = false;
	before = enc_stats();
	step(140.0f, 50.0f, true);
	after = enc_stats();
	TEST_CHECK(mover_shows(140.0f, 50.0f));
	TEST_CHECK_(after.records_written == before.records_written + 1u, "one record");
	TEST_CHECK_(after.bytes_copied - before.bytes_copied == 8u, "the record is %llu bytes, not 8",
	            (unsigned long long)(after.bytes_copied - before.bytes_copied));
	close_pair();
}

/* ---- a record held back ---- */

/* 8.4: the mover goes out of view and its removal does not fit the snapshot: the client keeps the mover, as the store
   does, and the mover is back in the next tick: the record is an ordinary one from the base, which holds it, and
   the old origin is as the client holds it. */
static void held_removal(void)
{
	size_t all;
	float x = 0.0f;
	float px = 0.0f;
	size_t k;
	bool shown = false;

	crowd_settled();
	all = g_vis_count;
	g_vis_count = all - 1u;
	fillers_move(13u);
	tick_carried();
	TEST_ASSERT_(mover_read(&x, &px), "the removal of the mover is held back: the client keeps it");
	g_vis_count = all;
	mover_set(160.0f, 55.0f);
	for (k = 14u; k < 120u && !shown; k++) {
		fillers_move(k);
		tick_carried();
		TEST_ASSERT(mover_read(&x, &px));
		shown = x == 160.0f;
	}
	TEST_CHECK_(shown, "the mover's record is sent");
	TEST_CHECK_(px == 0.0f, "the record is from the base: old origin %g, want 0", (double)px);
	close_pair();
}

/* 8.2, 8.4: the mover is out of view in a snapshot that is lost and back in the next, whose whole record does not
   fit: that snapshot does not show the mover (it is removed); its record is sent whole when it fits, with the old
   origin it has now. The first snapshots of its return, as many as lost, do not reach the client: its base then
   stays the one that holds the mover at old origin 0, and the record is whole all the same. */
static void held_return(uint64_t lost)
{
	size_t all;
	size_t k;
	float x = 0.0f;
	float px = 0.0f;
	bool shown = false;

	crowd_settled();
	for (k = 0u; k < 60u; k++) {
		tick_carried(); /* the client holds every row as it is now */
	}
	all = g_vis_count;
	g_vis_count = all - 1u;
	g_lose = true;
	tick_carried(); /* the removal fits: nothing else changes */
	g_vis_count = all;
	mover_set(160.0f, 55.0f);
	for (k = 14u; k < 200u && !shown; k++) {
		g_lose = k < 14u + lost;
		fillers_move(k);
		tick_carried();
		if (k == 14u && lost == 0u) {
			TEST_CHECK_(!mover_read(&x, &px), "the record does not fit: the mover is shown at %g from %g", (double)x,
			            (double)px);
		}
		shown = mover_read(&x, &px) && x == 160.0f;
	}
	g_lose = false;
	TEST_CHECK_(shown, "the mover's record is sent");
	TEST_CHECK_(px == 55.0f, "the record is whole: the mover shows old origin %g, want 55", (double)px);
	close_pair();
}

static void held_return_acknowledged(void)
{
	held_return(0u);
}

static void held_return_unacknowledged(void)
{
	held_return(3u);
}

/* ---- levels and connections ---- */

/* The run of reproduction (hold-back's memory) in a level, from the mover's first snapshot. */
static void return_in_this_level(void)
{
	kpnp_snap_num third;

	step(100.0f, 10.0f, true);
	step(110.0f, 20.0f, true);
	step(120.0f, 30.0f, true);
	TEST_CHECK(mover_shows(120.0f, 10.0f));
	third = g_r.snap;
	g_lose = true;
	step(130.0f, 40.0f, false);
	g_lose = false;
	step(140.0f, 50.0f, true);
	TEST_CHECK_(g_base.v == third.v, "the base is snapshot %llu, not %llu", (unsigned long long)g_base.v,
	            (unsigned long long)third.v);
	TEST_CHECK(mover_shows(140.0f, 50.0f));
}

/* A level begins with no presence of the level before: in the next level, the first snapshot is whole, the later
   records are from the base, and the return is whole as in the first. */
static void level_change(void)
{
	open_fresh(0u, 0u);
	return_in_this_level();
	level_with(KC_OPT_FRESH_OLD_ORIGIN);
	return_in_this_level();
	close_pair();
}

/* The slot of the pair's connection. */
static size_t slot_of_connection(void)
{
	size_t i;

	for (i = 0u; i < g_r.s.s->n_slots; i++) {
		if (kpnp_conn_id_eq(g_r.s.s->slot[i].cid, g_r.cid)) {
			return i;
		}
	}
	return g_r.s.s->n_slots;
}

/* A connection that takes the slot after another has the rule at its own numbers: its first snapshot is whole, the
   records after it are from its base, and a return is whole. */
static void new_connection_in_the_slot(void)
{
	size_t old;

	open_fresh(0u, 0u);
	return_in_this_level();
	old = slot_of_connection();
	TEST_ASSERT(kpnp_server_close(g_r.s.s, g_r.cid, kpnp_close_reason_of(KPNP_CLOSE_RESTART), "restart") == KPNP_OK);
	krepl_pump(&g_r, 3u * ROUNDS);
	TEST_ASSERT(g_r.cev[KPNP_CEV_CLOSED] == 1u);
	TEST_ASSERT(krepl_reconnect(&g_r) == KPNP_OK);
	TEST_CHECK_(slot_of_connection() == old, "the new connection has slot %u, the old one's was %u",
	            (unsigned)slot_of_connection(), (unsigned)old);
	g_base = kpnp_snap_num_of(0u);
	return_in_this_level();
	TEST_CHECK(krepl_close(&g_r));
}

/* ---- the server's store ---- */

/* The store of the server now. */
static kpnp_tickstore_stats store_stats(void)
{
	kpnp_tickstore_stats st;

	memset(&st, 0, sizeof st);
	kpnp_tickstore_stats_get(kpnp_srv_ticks(g_r.s.s), &st);
	return st;
}

/* The bytes of presence for the server's slots and the store's entity numbers: two each, to the part's multiple of
   PART_ALIGN. The store's own function says the same (kpnp_tickstore_presence_bytes). */
static size_t presence_part(void)
{
	size_t by_hand = (g_r.s.s->n_slots * g_r.s.s->ts_entities * 2u + PART_ALIGN - 1u) / PART_ALIGN * PART_ALIGN;
	kpnp_tickstore_config cfg;

	memset(&cfg, 0, sizeof cfg);
	cfg.clients = g_r.s.s->n_slots;
	cfg.entities = g_r.s.s->ts_entities;
	TEST_CHECK_(kpnp_tickstore_presence_bytes(&cfg) == by_hand, "presence: %llu bytes, %llu by hand",
	            (unsigned long long)kpnp_tickstore_presence_bytes(&cfg), (unsigned long long)by_hand);
	return by_hand;
}

/* What the store's arena may hold, as the server gave it. */
static size_t arena_budget(void)
{
	return g_r.s.s->tick_arena.rsv_budget;
}

/* A class with a fresh field declared after the level's first tick was stored: presence is kept as it is on every
   level, so the entity's record is answered from it. A record is whole only for an entity that missed a snapshot
   after its base (a snapshot lost with the entity out of view), not whenever the base is older than the newest
   snapshot; and the store is the one of the level's first tick, not made again. */
static void late_fresh_class(void)
{
	kpnp_tickstore_stats st;
	const kpnp_tickstore *first;

	TEST_ASSERT(krepl_open_alloc(&g_r, 41u, 0u, 0u, NULL) == KPNP_OK);
	g_r.hooks = &HOOKS;
	level_without_entity_class(KC_OPT_FRESH_OLD_ORIGIN);
	g_vis_count = 0u;
	tick_carried();
	tick_carried();
	TEST_CHECK(g_r.s.s->ts_fixed);
	st = store_stats();
	first = g_r.s.s->ts;
	declare_entity_class();
	step(100.0f, 10.0f, true);
	step(110.0f, 20.0f, true);
	TEST_CHECK(mover_shows(110.0f, 10.0f));
	g_lose = true;
	step(120.0f, 30.0f, true);
	g_lose = false;
	step(130.0f, 40.0f, true);
	TEST_CHECK_(g_r.s.s->ts_fixed && g_r.s.s->ts == first, "the store is the one of the level's first tick");
	TEST_CHECK(store_stats().fixed_bytes == st.fixed_bytes);
	TEST_CHECK_(mover_shows(130.0f, 10.0f), "the entity never left: its record is from the base, not whole");
	g_lose = true;
	step(140.0f, 50.0f, false);
	g_lose = false;
	step(150.0f, 60.0f, true);
	TEST_CHECK_(mover_shows(150.0f, 60.0f), "the entity missed a snapshot: its record is whole");
	close_pair();
}

/* A store made at a tick that was refused (it names a class the level has not declared), with no tick of the level
   stored yet, is the store the level keeps when the class arrives: it is not made again, whatever the class. */
static void fresh_class_before_the_first_stored_tick(void)
{
	kpnp_tickstore_stats plain;
	const kpnp_tickstore *first;

	TEST_ASSERT(krepl_open_alloc(&g_r, 41u, 0u, 0u, NULL) == KPNP_OK);
	g_r.hooks = &HOOKS;
	level_without_entity_class(KC_OPT_FRESH_OLD_ORIGIN);
	mover_set(100.0f, 10.0f);
	g_tick++;
	TEST_CHECK(tick_only(g_tick) != KPNP_OK);
	TEST_CHECK_(g_r.s.s->ts != NULL && !g_r.s.s->ts_fixed, "a store is made");
	first = g_r.s.s->ts;
	plain = store_stats();
	declare_entity_class();
	g_tick++;
	CHECK_R(tick_only(g_tick), KPNP_OK);
	TEST_CHECK_(g_r.s.s->ts_fixed && g_r.s.s->ts == first, "the store is kept, not made again");
	TEST_CHECK(store_stats().fixed_bytes == plain.fixed_bytes);
	close_pair();
}

/* The store is the same on every level: its fixed part and the arena the server gives it are the same with a fresh
   entity class and with none, the fixed part holds the bytes presence takes for the server's slots and the store's
   entity numbers, and the default budget is the library's default for the connections and the entity numbers with
   those bytes added. */
static void flag_per_level(void)
{
	size_t fixed_fresh;
	size_t budget_fresh;
	size_t fixed_plain;
	size_t budget_plain;
	size_t defaults;
	kpnp_tickstore_config pinned;

	memset(&pinned, 0, sizeof pinned);
	pinned.clients = 32u; /* 16 connections and as many pending */
	pinned.entities = 2048u;
	TEST_CHECK_(kpnp_tickstore_presence_bytes(&pinned) == 131072u, "presence for 32 slots and 2048 entity numbers: %llu",
	            (unsigned long long)kpnp_tickstore_presence_bytes(&pinned));
	open_fresh(0u, 0u);
	step(100.0f, 10.0f, true);
	fixed_fresh = store_stats().fixed_bytes;
	budget_fresh = arena_budget();
	TEST_MSG("fresh: fixed %llu, arena %llu, slots %llu, entities %llu, presence %llu",
	         (unsigned long long)fixed_fresh, (unsigned long long)budget_fresh,
	         (unsigned long long)g_r.s.s->n_slots, (unsigned long long)g_r.s.s->ts_entities,
	         (unsigned long long)presence_part());
	TEST_CHECK_(fixed_fresh > presence_part(), "the fixed part %llu holds presence's %llu",
	            (unsigned long long)fixed_fresh, (unsigned long long)presence_part());
	defaults = kpnp_tickstore_default_budget(g_r.s.s->max_conn, g_r.s.s->ts_entities) + presence_part();
	TEST_CHECK_(budget_fresh == defaults, "arena %llu, the default budget and presence %llu",
	            (unsigned long long)budget_fresh, (unsigned long long)defaults);
	level_with(0u);
	step(100.0f, 10.0f, true);
	fixed_plain = store_stats().fixed_bytes;
	budget_plain = arena_budget();
	TEST_CHECK_(fixed_plain == fixed_fresh, "fixed %llu and %llu", (unsigned long long)fixed_fresh,
	            (unsigned long long)fixed_plain);
	TEST_CHECK_(budget_plain == budget_fresh, "arena %llu and %llu", (unsigned long long)budget_fresh,
	            (unsigned long long)budget_plain);
	close_pair();
}

/* A tick_store_budget the caller set holds presence inside it: the arena is the caller's, the same bytes, with a
   fresh class and with none. */
static void caller_budget_is_not_raised(void)
{
	size_t fresh;

	open_fresh(0u, 0u);
	budget_small();
	step(100.0f, 10.0f, true);
	fresh = arena_budget();
	TEST_CHECK_(fresh == STORE_SMALL, "arena %llu, the caller's %llu", (unsigned long long)fresh,
	            (unsigned long long)STORE_SMALL);
	level_with(0u);
	step(100.0f, 10.0f, true);
	TEST_CHECK(arena_budget() == fresh);
	close_pair();
}

/* What a caller's tick_store_budget gives the store's encoder at the first tick. */
typedef enum budget_effect {
	BUDGET_NOMEM,   /* the tick is refused: the budget holds no store */
	BUDGET_UNRANKED, /* the tick is taken, the encoder has no hold-back memory */
	BUDGET_RANKED   /* the tick is taken, with hold-back's memory */
} budget_effect;

/* The bytes presence takes and the store's fixed part, as the last level of effect_of had them. */
static size_t g_presence_seen;
static size_t g_fixed_seen;

/* What a level of opts on a server of CONNS connections, whose caller set a tick_store_budget with the store a
   share of "share" bytes, has at its first tick. */
static budget_effect effect_of(uint32_t opts, size_t conns, size_t share)
{
	kpnp_server *s;
	budget_effect e = BUDGET_NOMEM;

	memset(&g_r, 0, sizeof g_r);
	g_r.conns = conns;
	TEST_ASSERT(krepl_connect(&g_r, 41u) == KPNP_OK);
	TEST_ASSERT(krepl_enter(&g_r) == KPNP_OK);
	g_r.hooks = &HOOKS;
	level_with(opts);
	s = g_r.s.s;
	s->tick_budget = share + 2u * s->max_conn * s->block_budget;
	if (tick_only(1u) == KPNP_OK) {
		e = hold_back_memory() ? BUDGET_RANKED : BUDGET_UNRANKED;
		g_presence_seen = presence_part();
		g_fixed_seen = store_stats().fixed_bytes;
	}
	close_pair();
	return e;
}

/* The least share, in 256-byte steps, from which a level of opts has at least the effect "least". */
static size_t least_share(uint32_t opts, size_t conns, budget_effect least)
{
	size_t lo = 0u;
	size_t hi = (size_t)8 << 20;

	TEST_ASSERT(effect_of(opts, conns, lo) < least && effect_of(opts, conns, hi) >= least);
	while (hi - lo > 256u) {
		size_t mid = lo + (hi - lo) / 2u;

		if (effect_of(opts, conns, mid) >= least) {
			hi = mid;
		} else {
			lo = mid;
		}
	}
	return hi;
}

/* A tick_store_budget the caller set is not raised for presence: the store, the encoder and the part buffer share it
   as before, and every level holds presence in it. The least share that holds a store, and the least that gives it
   hold-back's memory, are the same with a fresh class and with none, and the store needs at least its fixed part,
   which holds presence's bytes; a budget that held a level only just, before presence was kept on every level, now
   gives the encoder no work array (it ranks nothing), or no store at all (the tick is refused). */
static void caller_budget_may_lose_hold_back(void)
{
	size_t store_plain = least_share(0u, CONNS, BUDGET_UNRANKED);
	size_t fixed;
	size_t store_fresh = least_share(KC_OPT_FRESH_OLD_ORIGIN, CONNS, BUDGET_UNRANKED);
	size_t ranked_plain = least_share(0u, CONNS, BUDGET_RANKED);
	size_t ranked_fresh = least_share(KC_OPT_FRESH_OLD_ORIGIN, CONNS, BUDGET_RANKED);
	size_t presence;

	TEST_ASSERT(effect_of(0u, CONNS, store_plain) == BUDGET_UNRANKED);
	fixed = g_fixed_seen;
	presence = g_presence_seen;
	TEST_MSG("least share for a store: %llu, %llu with a fresh class; for hold-back's memory: %llu, %llu; "
	         "presence %llu, fixed part %llu", (unsigned long long)store_plain, (unsigned long long)store_fresh,
	         (unsigned long long)ranked_plain, (unsigned long long)ranked_fresh, (unsigned long long)presence,
	         (unsigned long long)fixed);
	TEST_CHECK(presence != 0u && fixed > presence);
	TEST_CHECK_(store_plain == store_fresh, "a store: %llu and %llu", (unsigned long long)store_plain,
	            (unsigned long long)store_fresh);
	TEST_CHECK_(ranked_plain == ranked_fresh, "hold-back's memory: %llu and %llu", (unsigned long long)ranked_plain,
	            (unsigned long long)ranked_fresh);
	TEST_CHECK_(store_plain >= fixed, "a store: %llu, its fixed part %llu", (unsigned long long)store_plain,
	            (unsigned long long)fixed);
	TEST_CHECK(effect_of(0u, CONNS, store_plain - 256u) == BUDGET_NOMEM);
	TEST_CHECK(effect_of(0u, CONNS, ranked_plain - 256u) == BUDGET_UNRANKED);
	TEST_CHECK(effect_of(KC_OPT_FRESH_OLD_ORIGIN, CONNS, ranked_fresh) == BUDGET_RANKED);
}

/* How the mover shows after a return: never as the base held it. */
typedef struct unranked_return {
	bool settled;  /* the client held every entity before the return */
	size_t absent; /* snapshots after the return that did not show the mover */
	bool whole;    /* a snapshot showed it whole */
	size_t stale;  /* snapshots after the return that showed the mover as the base holds it */
} unranked_return;

/* 8.2, 8.4: the encoder has no hold-back memory (the rule with no base holds back what does not fit, the highest
   entity numbers first; a budget the caller set that holds the store but not that memory), the mover is the highest
   entity and returns after a lost snapshot that did not show it, with
   "fillers" other entities that change at every tick in a part at the least mtu. The mover is shown whole or not at
   all: removed when its record does not fit and its removal does. The counts of fillers the part has room for the
   removal at the end of are those up to the last that removes it. */
static unranked_return unranked_return_with(size_t fillers, size_t share)
{
	unranked_return out = {false, 0u, false, 0u};
	size_t k;
	float x = 0.0f;
	float px = 0.0f;

	open_fresh(KPNP_MTU_MIN, 1u);
	g_r.s.s->tick_budget = share + 2u * g_r.s.s->max_conn * g_r.s.s->block_budget;
	vis_fillers(fillers);
	mover_set(100.0f, 0.0f);
	fillers_move(0u);
	for (k = 0u; k < 40u && !out.settled; k++) {
		tick_carried();
		out.settled = read_snapshot() == g_vis_count;
	}
	for (k = 1u; k <= 6u && out.settled; k++) {
		fillers_move(k);
		tick_carried();
	}
	if (out.settled) {
		size_t all = g_vis_count;

		g_vis_count = all - 1u;
		g_lose = true;
		fillers_move(7u);
		tick_carried(); /* the snapshot without the mover is lost: the base still holds it */
		g_lose = false;
		g_vis_count = all;
		mover_set(160.0f, 55.0f);
		for (k = 8u; k < 30u; k++) {
			fillers_move(k);
			tick_carried();
			if (mover_read(&x, &px)) {
				out.whole = out.whole || (x == 160.0f && px == 55.0f);
				out.stale += x == 160.0f && px == 55.0f ? 0u : 1u;
			} else {
				out.absent++;
			}
		}
	}
	close_pair();
	return out;
}

static void held_return_without_hold_back_memory(void)
{
	size_t share = least_share(KC_OPT_FRESH_OLD_ORIGIN, 1u, BUDGET_RANKED) - 256u; /* the most share without it */
	size_t stale_at[FILLERS_MOST + 1u];
	size_t last_removed = 0u;
	size_t whole = 0u;
	size_t fillers;

	for (fillers = FILLERS_LEAST; fillers <= FILLERS_MOST; fillers++) {
		unranked_return r = unranked_return_with(fillers, share);

		stale_at[fillers] = r.stale;
		last_removed = r.absent != 0u ? fillers : last_removed;
		whole += r.whole ? 1u : 0u;
	}
	TEST_CHECK_(last_removed != 0u && whole != 0u, "the mover is removed for some counts of fillers, and shown whole");
	for (fillers = FILLERS_LEAST; fillers <= last_removed; fillers++) {
		TEST_CHECK_(stale_at[fillers] == 0u, "%u fillers: the mover shown as the base holds it in %u snapshots, "
		            "though its removal fits for %u fillers", (unsigned)fillers, (unsigned)stale_at[fillers],
		            (unsigned)last_removed);
	}
}

TEST_LIST = {
	{"reproduction_with_hold_back_memory", reproduction_with_hold_back_memory},
	{"reproduction_without_hold_back_memory", reproduction_without_hold_back_memory},
	{"equal_row_with_hold_back_memory", equal_row_with_hold_back_memory},
	{"equal_row_without_hold_back_memory", equal_row_without_hold_back_memory},
	{"lost_snapshot_after_the_absence", lost_snapshot_after_the_absence},
	{"healthy_client", healthy_client},
	{"base_after_the_absence", base_after_the_absence},
	{"afresh_mark_and_absence_together", afresh_mark_and_absence_together},
	{"no_fresh_field", no_fresh_field},
	{"held_removal", held_removal},
	{"held_return", held_return_acknowledged},
	{"held_return_unacknowledged", held_return_unacknowledged},
	{"held_return_without_hold_back_memory", held_return_without_hold_back_memory},
	{"level_change", level_change},
	{"new_connection_in_the_slot", new_connection_in_the_slot},
	{"late_fresh_class", late_fresh_class},
	{"fresh_class_before_the_first_stored_tick", fresh_class_before_the_first_stored_tick},
	{"flag_per_level", flag_per_level},
	{"caller_budget_is_not_raised", caller_budget_is_not_raised},
	{"caller_budget_may_lose_hold_back", caller_budget_may_lose_hold_back},
	{NULL, NULL}
};
