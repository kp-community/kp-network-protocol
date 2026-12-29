/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.snapenc_parts: hold-back with a base (8.4) in the snapshot encoder (sm/kpnp_snapenc.h), on the encoder
   fixture with a work entry for each entity number. Every snapshot is applied by the reference model (written from
   the RFC alone) over the map of its base, and what a based snapshot holds back is asserted entity by entity: ties
   to the lower number, the oldest first, an entity whose "event" is due first of all and one in a run the base does
   not yet carry (protected) before an older one; a due "event" held back is lost (16); removals ranked as changes;
   the player never held back; mtu 576 and 1200; max_parts 1, 4 and 255. Over 100 ticks of every entity changing,
   with the acknowledgement 0, 2 and 4 snapshots late, with a snapshot lost, and with room that shrinks after ten
   ticks, every entity reaches the client within the bound, none starves, and none steps back more than g - 1 ticks
   (g the snapshots from the base); an event displacing a protected entity leaves no alternation after it. An
   entity that stops changing while the others fill the room (released at the end of its run, waiting, dropped
   while protected by an "event", by the room shrinking or by many "events"), the acknowledgement 1, 2 and 4 late,
   is taken within ceil(C / U') x g + g - 1 snapshots of beginning to wait and shows its last row in every snapshot
   from that turn; with most entities pausing, those that change every tick are not starved. The
   paths: all fit (no rank, the bytes of the rule without a base), the states (reset, kept on a fault, runs kept
   across an eviction), the fallback cases counted in unranked, 8192 entity numbers, a record no part holds closing
   the connection only when its rank reaches it, and a class not yet acknowledged held as its base has it. The
   direct path: its records counted, and its two endings after records were written into the parts (the budget, an
   entity past the work array), each giving the bytes of a snapshot built to need no ending. The selection itself
   is tested on notes of its own, the per-part limit against what a part affords for every length, and the head of a
   later part against the codec's. The bodies are dumped for the second codec (xcodec.repl). */

#include <stdio.h>
#include <string.h>

#include "acutest.h"
#include "codec/kpnp_rowpack.h"
#include "kpnp_test_result.h"
#include "kpnp_test_snapenc.h"
#include "sm/kpnp_snapenc_impl.h"

#define BUDGET ((size_t)32 << 20)
#define MAX_ENTITIES 1024u
#define REMOVED_COUNT 21u /* the entities of the case that leave: 2 to this number */
#define POOL ((size_t)1 << 20)
#define MAPS 16u
#define MAP_POOL ((size_t)1 << 16)
#define ENTRY 32u
#define HEADER 14u

static kts *g;
static kpnp_snapenc_out g_out;
static kpnp_entity g_vis[8192];
static kref_map *g_map[MAPS];
static size_t g_room;   /* the body bytes of part 0 a based snapshot of make_one may take: room = ENTRY + g_room */
static bool g_all_tight; /* and a snapshot with no base too */

static bool open_work(size_t entities, size_t work)
{
	kts_config c = {BUDGET, 2u, entities, entities, 8192u, POOL};
	bool ok = kts_open_work(&g, &c, work);
	size_t i;

	TEST_CHECK_(ok, "the fixture opens");
	for (i = 0u; ok && i < MAPS; i++) {
		g_map[i] = kref_map_create(entities, KC_MAX_FIELDS, MAP_POOL);
		ok = g_map[i] != NULL;
	}
	return ok;
}

static bool close_work(void)
{
	size_t i;

	for (i = 0u; i < MAPS; i++) {
		kref_map_destroy(g_map[i]);
		g_map[i] = NULL;
	}
	return kts_close();
}

static kpnp_snapenc_stats stats(void)
{
	kpnp_snapenc_stats st;

	memset(&st, 0, sizeof st);
	kpnp_snapenc_stats_get(g->enc, &st);
	return st;
}

static size_t visible_to(size_t n)
{
	size_t e;

	for (e = 1u; e <= n; e++) {
		g_vis[e - 1u] = kpnp_entity_of((uint32_t)e);
	}
	return n;
}

static kref_map *map_of(uint64_t n)
{
	return g_map[n % MAPS];
}

static uint64_t frame_in(const kref_map *m, uint32_t e)
{
	const kref_val *v = m->held[e] ? kref_map_get(m, e, 0u) : NULL;

	return v != NULL ? v->v : UINT64_MAX;
}

static uint16_t age_of(uint32_t e)
{
	const uint16_t *ages = (const uint16_t *)kpnp_tickstore_client_block(g->ts, 0u);

	return ages != NULL ? ages[e] : UINT16_MAX;
}

/* Client 0's snapshot n of the newest tick (tick n), entities 1 to vis visible, acknowledged up to acked; with a
   base, max_parts 1 and part 0 of g_room body bytes; applied by the reference model over its base into map n. */
static kpnp_snapenc_in in_for(uint64_t n, uint64_t acked, size_t vis)
{
	kpnp_snapenc_in in = kts_in(g, 0u, n, acked);

	in.visible = g_vis;
	in.visible_count = visible_to(vis);
	in.has_last = n > 1u;
	in.last_tick = kpnp_tick_of(n - 1u);
	if (acked != 0u || g_all_tight) {
		in.max_parts = 1u;
		in.send.room = ENTRY + g_room;
	}
	return in;
}

static kpnp_result make_in(const kpnp_snapenc_in *in)
{
	kpnp_result r = kpnp_snapenc_make(g->enc, g->ts, in, &g_out);

	if (r == KPNP_OK) {
		kref_result k = kts_apply(g, &g_out, g_out.base.v != 0u ? map_of(g_out.base.v) : NULL, map_of(in->number.v));

		TEST_CHECK_(k == KREF_OK, "snapshot %llu applied", (unsigned long long)in->number.v);
	}
	return r;
}

static kpnp_result make_one(uint64_t n, uint64_t acked, size_t vis)
{
	kpnp_snapenc_in in = in_for(n, acked, vis);

	return make_in(&in);
}

/* Whether snapshot n shows entity e at tick t's frame (salt t x 1000). */
static bool sent_at(uint64_t n, uint32_t e, uint64_t t)
{
	return frame_in(map_of(n), e) == t * 1000u + e;
}

/* The entities of 1 to count that snapshot n shows at tick t's frame, as a bit set. */
static uint64_t sent_set(uint64_t n, uint32_t count, uint64_t t)
{
	uint64_t s = 0u;
	uint32_t e;

	for (e = 1u; e <= count && e < 64u; e++) {
		s |= sent_at(n, e, t) ? UINT64_C(1) << e : 0u;
	}
	return s;
}

static void tick(uint64_t t, size_t count)
{
	kts_tick(g, t, g->cls[KC_ENTITY + 1u], count, t * 1000u);
}

/* Snapshot 1 with no base shows entities 1 to count at tick 1; tick 2 changes them all. */
static void first_two_ticks(size_t count)
{
	tick(1u, count);
	CHECK_R(make_one(1u, 0u, count), KPNP_OK);
	TEST_CHECK(g_out.records == count);
	tick(2u, count);
}

/* ---- ranking and selection ---- */

/* Ties go to the lower number: every candidate of age 0, the first ones fit; the rest age by one. */
static void ties_by_number(void)
{
	uint32_t e;
	uint64_t taken;

	g_room = 40u;
	if (!open_work(MAX_ENTITIES, MAX_ENTITIES)) {
		TEST_CHECK(close_work());
		return;
	}
	first_two_ticks(20u);
	CHECK_R(make_one(2u, 1u, 20u), KPNP_OK);
	taken = sent_set(2u, 20u, 2u);
	TEST_CHECK_(g_out.held != 0u && g_out.records != 0u && taken == ((UINT64_C(1) << (g_out.records + 1u)) - 2u),
	            "records %llu, held %llu, set %llx", (unsigned long long)g_out.records,
	            (unsigned long long)g_out.held, (unsigned long long)taken);
	for (e = 1u; e <= 20u; e++) {
		TEST_CHECK_(age_of(e) == (e <= g_out.records ? 0x8001u : 1u), "entity %u state %x", (unsigned)e,
		            (unsigned)age_of(e));
		TEST_CHECK(sent_at(2u, e, 2u) || sent_at(2u, e, 1u)); /* held: as the base has it */
	}
	TEST_CHECK(stats().unranked == 0u);
	TEST_CHECK(close_work());
}

/* The set of entities from..to (inclusive) as bits. */
static uint64_t span_set(uint32_t from, uint32_t to)
{
	uint64_t m = 0u;
	uint32_t e;

	for (e = from; e <= to && e < 64u; e++) {
		m |= UINT64_C(1) << e;
	}
	return m;
}

/* The oldest first: the entities held back once go before those just sent, whose run the base (acknowledged at
   once, g 1) already carries; then those by number. */
static void oldest_first(void)
{
	uint32_t first;
	uint32_t took;
	uint64_t want;
	uint32_t e;

	g_room = 40u;
	if (!open_work(MAX_ENTITIES, MAX_ENTITIES)) {
		TEST_CHECK(close_work());
		return;
	}
	first_two_ticks(20u);
	CHECK_R(make_one(2u, 1u, 20u), KPNP_OK);
	first = (uint32_t)g_out.records;
	tick(3u, 20u);
	CHECK_R(make_one(3u, 2u, 20u), KPNP_OK);
	took = (uint32_t)g_out.records;
	want = span_set(first + 1u, first + took) | (first + took > 20u ? span_set(1u, first + took - 20u) : 0u);
	TEST_CHECK_(first != 0u && took != 0u && sent_set(3u, 20u, 3u) == want, "first %u, took %u: set %llx, want %llx",
	            (unsigned)first, (unsigned)took, (unsigned long long)sent_set(3u, 20u, 3u),
	            (unsigned long long)want);
	for (e = 1u; e <= first && first + took <= 20u; e++) {
		TEST_CHECK_(sent_at(3u, e, 2u) && age_of(e) == 1u, "entity %u sent before, now waits", (unsigned)e);
	}
	TEST_CHECK(close_work());
}

/* An entity whose "event" is due ranks before an older one; one in a run the base does not yet carry (the
   acknowledgement late: protected) before an older one too. */
static void event_and_protected_before_older(void)
{
	uint32_t e;
	uint32_t first;

	g_room = 40u;
	if (!open_work(MAX_ENTITIES, MAX_ENTITIES)) {
		TEST_CHECK(close_work());
		return;
	}
	first_two_ticks(20u);
	CHECK_R(make_one(2u, 1u, 20u), KPNP_OK);
	first = (uint32_t)g_out.records;
	TEST_CHECK(first < 10u && age_of(20u) == 1u);
	kts_tick_ev(g, 3u, 20u, 3000u, 20u, 9u); /* entity 20, the highest, has an event at tick 3 */
	CHECK_R(make_one(3u, 2u, 20u), KPNP_OK);
	TEST_CHECK_(sent_at(3u, 20u, 3u) && g_out.events == 1u, "the event first");
	TEST_CHECK_(!sent_at(3u, 1u, 3u) && sent_at(3u, first + 1u, 3u) == (g_out.records > 1u), "then the oldest");
	/* snapshot 4 on base 2 (snapshot 3 not yet acknowledged, g 2): what 3 began goes again, before older ones */
	tick(4u, 20u);
	{
		uint64_t sent3 = sent_set(3u, 20u, 3u);

		CHECK_R(make_one(4u, 2u, 20u), KPNP_OK);
		for (e = 1u; e <= 20u; e++) {
			if ((sent3 >> e & 1u) != 0u) {
				TEST_CHECK_(sent_at(4u, e, 4u) && age_of(e) == 0x8002u, "entity %u protected, sent again",
				            (unsigned)e);
			}
		}
	}
	TEST_CHECK(close_work());
}

/* A due "event" that does not fit is lost: counted, and the client holds "event" 0 for the entity (16). */
static void due_event_not_taken_lost(void)
{
	size_t ev_ix;

	g_room = 40u;
	if (!open_work(MAX_ENTITIES, MAX_ENTITIES)) {
		TEST_CHECK(close_work());
		return;
	}
	ev_ix = kpnp_rowpack_kept_out(g->cls[KC_ENTITY + 1u]);
	first_two_ticks(5u);
	kts_tick_ev(g, 3u, 5u, 3000u, 4u, 7u);
	{
		kpnp_snapenc_in in = in_for(3u, 1u, 5u);

		in.send.room = ENTRY + 1u; /* part 0 alone: no record fits */
		CHECK_R(make_in(&in), KPNP_OK);
	}
	TEST_CHECK(g_out.records == 0u && g_out.held == 5u && g_out.events == 0u);
	TEST_CHECK_(stats().events_lost == 1u, "events_lost %llu", (unsigned long long)stats().events_lost);
	TEST_CHECK(map_of(3u)->held[4] && kref_map_get(map_of(3u), 4u, (uint32_t)ev_ix)->v == 0u);
	TEST_CHECK(map_of(3u)->held[0]); /* the player record is never held back */
	TEST_CHECK(age_of(4u) == 1u);
	TEST_CHECK(close_work());
}

/* Removals rank as changes: those held back once go before the changes of age 0 of lower numbers. */
static void removals_ranked(void)
{
	uint32_t e;
	uint32_t first = 0u;

	g_room = 12u;
	if (!open_work(MAX_ENTITIES, MAX_ENTITIES)) {
		TEST_CHECK(close_work());
		return;
	}
	tick(1u, 20u);
	CHECK_R(make_one(1u, 0u, 20u), KPNP_OK);
	kts_tick(g, 2u, g->cls[KC_ENTITY + 1u], 20u, 1000u); /* the frames of tick 1 */
	CHECK_R(make_one(2u, 1u, 10u), KPNP_OK);           /* 11 to 20 no longer seen: removals alone */
	TEST_CHECK_(g_out.records != 0u && g_out.held != 0u && g_out.records + g_out.held == 10u,
	            "records %llu, held %llu", (unsigned long long)g_out.records, (unsigned long long)g_out.held);
	for (e = 11u; e <= 20u; e++) {
		TEST_CHECK_(map_of(2u)->held[e] == (e > 10u + g_out.records), "entity %u", (unsigned)e);
		TEST_CHECK(age_of(e) == (e > 10u + g_out.records ? 1u : 0x8001u));
		first = first == 0u && map_of(2u)->held[e] ? e : first;
	}
	tick(3u, 20u); /* 1 to 10 change */
	CHECK_R(make_one(3u, 2u, 10u), KPNP_OK);
	TEST_CHECK(first != 0u && g_out.records != 0u && g_out.records < 21u - first);
	for (e = first; e <= 20u && first != 0u; e++) {
		TEST_CHECK_(map_of(3u)->held[e] == (e >= first + g_out.records), "removal %u, held back before, first",
		            (unsigned)e);
	}
	for (e = 1u; e <= 10u; e++) {
		TEST_CHECK_(!sent_at(3u, e, 3u) && map_of(3u)->held[e] && age_of(e) == 1u, "change %u waits", (unsigned)e);
	}
	TEST_CHECK(close_work());
}

/* mtu 576 and 1200, max_parts 1, 4 and 255: with a base at most 4 parts and max_parts, each within direct_max;
   every entity as the newest tick or the base has it. */
static void mtu_and_max_parts(void)
{
	static const size_t direct[2] = {576u - 48u, 1200u - 48u};
	static const uint64_t parts[3] = {1u, 4u, 255u};
	uint64_t n = 1u;
	size_t i;

	if (!open_work(MAX_ENTITIES, MAX_ENTITIES)) {
		TEST_CHECK(close_work());
		return;
	}
	tick(n, 600u);
	CHECK_R(make_one(n, 0u, 600u), KPNP_OK);
	for (i = 0u; i < 6u; i++) {
		kpnp_snapenc_in in;
		size_t at = 0u;
		size_t p;
		uint32_t e;

		tick(++n, 600u);
		in = in_for(n, n - 1u, 600u);
		in.max_parts = parts[i % 3u];
		in.send.room = UINT64_C(1) << 30;
		in.send.direct_max = direct[i / 3u];
		CHECK_R(make_in(&in), KPNP_OK);
		TEST_CHECK_(g_out.parts >= 1u && g_out.parts <= (in.max_parts < 4u ? in.max_parts : 4u) &&
		                    (in.max_parts != 1u || g_out.held != 0u),
		            "max_parts %llu: parts %llu", (unsigned long long)in.max_parts, (unsigned long long)g_out.parts);
		for (p = 0u; p < g_out.parts; p++) {
			TEST_CHECK(g_out.part_end[p] - at <= in.send.direct_max);
			at = g_out.part_end[p];
		}
		for (e = 1u; e <= 600u; e++) {
			uint64_t f = frame_in(map_of(n), e);

			TEST_CHECK_(f != UINT64_MAX && f % 1000u == e % 1000u, "entity %u", (unsigned)e);
		}
	}
	TEST_CHECK(close_work());
}

/* ---- the bound, and the step back ---- */

typedef struct sim {
	uint64_t late;     /* snapshots the acknowledgement is late */
	uint64_t lost;     /* a snapshot the client never gets (0: none) */
	uint64_t wide;     /* the snapshots up to this one have room for every record (the onset) */
	uint64_t gmax;     /* the most snapshots from a base to the snapshot on it */
	uint64_t back;     /* the most ticks an entity stepped back from the newest value it had shown */
	uint64_t stale;    /* the most ticks an entity's value lagged while every entity changed */
	uint64_t starved;  /* entities that showed no value of the second half of the busy ticks */
	uint64_t per;      /* the fewest records a ranked snapshot took while busy */
} sim;

#define SIM_ENTITIES 40u
#define SIM_BUSY 100u
#define SIM_TICKS 140u
#define SIM_FRAME(t, e) (100000u + (t) * 100u + (e)) /* three bytes as a varint throughout: records of one size */
#define SIM_TICK(f) (((f) - 100000u) / 100u)

/* What the client shows after snapshot n it got, against the newest it showed before. */
static void sim_shown(sim *s, uint64_t n, uint64_t *shown)
{
	uint32_t e;

	for (e = 1u; e <= SIM_ENTITIES; e++) {
		uint64_t f = frame_in(map_of(n), e);

		if (f == UINT64_MAX) {
			s->stale = n <= SIM_BUSY && n > s->gmax + 2u && n > s->stale ? n : s->stale; /* never shown */
			continue;
		}
		if (f < shown[e] && SIM_TICK(shown[e]) - SIM_TICK(f) > s->back) {
			s->back = SIM_TICK(shown[e]) - SIM_TICK(f);
		}
		shown[e] = f > shown[e] ? f : shown[e];
		if (n <= SIM_BUSY && n > s->wide + s->gmax + 2u && n - SIM_TICK(f) > s->stale) {
			s->stale = n - SIM_TICK(f);
		}
	}
}

/* The acknowledgement snapshot n goes on: s->late late, never s->lost; the store drops what it no longer needs
   (*got: the acknowledgement before), and the most snapshots from a base are counted. */
static uint64_t sim_acked(sim *s, uint64_t n, uint64_t *got)
{
	uint64_t acked = n > s->late + 1u ? n - 1u - s->late : 0u;

	acked = acked == s->lost && acked != 0u ? acked - 1u : acked;
	if (acked > *got) {
		CHECK_R(kpnp_tickstore_drop_below(g->ts, 0u, kpnp_snap_num_of(acked)), KPNP_OK);
		*got = acked;
	}
	s->gmax = acked != 0u && n - acked > s->gmax ? n - acked : s->gmax;
	return acked;
}

/* Every entity changes every tick for SIM_BUSY ticks, then none does; a snapshot a tick, acknowledged s->late
   snapshots late, s->lost never got (nor acknowledged). max_parts 1 and the room of g_room body bytes, but up to
   snapshot s->wide room for all. */
static void sim_run(sim *s)
{
	static uint64_t shown[SIM_ENTITIES + 1u];
	uint64_t got = 0u;
	uint64_t n;
	uint32_t e;

	memset(shown, 0, sizeof shown);
	s->per = SIM_ENTITIES;
	for (n = 1u; n <= SIM_TICKS; n++) {
		uint64_t t = n <= SIM_BUSY ? n : SIM_BUSY;
		uint64_t acked = sim_acked(s, n, &got);
		kpnp_snapenc_in in;

		kts_tick(g, n, g->cls[KC_ENTITY + 1u], SIM_ENTITIES, SIM_FRAME(t, 0u));
		in = in_for(n, acked, SIM_ENTITIES);
		in.send.room = n <= s->wide ? UINT64_C(1) << 30 : in.send.room;
		CHECK_R(make_in(&in), KPNP_OK);
		if (acked != 0u && n > s->wide && n <= SIM_BUSY && g_out.records < s->per) {
			s->per = g_out.records;
		}
		if (n != s->lost) {
			sim_shown(s, n, shown);
		}
		for (e = 1u; e <= SIM_ENTITIES && n == SIM_BUSY; e++) {
			s->starved += shown[e] <= SIM_FRAME(SIM_BUSY / 2u, e) ? 1u : 0u;
		}
	}
	for (e = 1u; e <= SIM_ENTITIES; e++) {
		TEST_CHECK_(shown[e] == SIM_FRAME(SIM_BUSY, e), "entity %u reached the client", (unsigned)e);
	}
}

static void bound_case(uint64_t late, uint64_t lost, uint64_t wide)
{
	sim s;
	uint64_t bound;

	memset(&s, 0, sizeof s);
	s.late = late;
	s.lost = lost;
	s.wide = wide;
	g_room = 60u;
	g_all_tight = true;
	if (!open_work(MAX_ENTITIES, MAX_ENTITIES)) {
		TEST_CHECK(close_work());
		return;
	}
	sim_run(&s);
	g_all_tight = false;
	bound = (SIM_ENTITIES + s.per - 1u) / (s.per != 0u ? s.per : 1u) * s.gmax;
	printf("late %llu lost %llu wide %llu: g %llu, per %llu, bound %llu, stale %llu, back %llu, starved %llu\n",
	       (unsigned long long)late, (unsigned long long)lost, (unsigned long long)wide,
	       (unsigned long long)s.gmax, (unsigned long long)s.per, (unsigned long long)bound,
	       (unsigned long long)s.stale, (unsigned long long)s.back, (unsigned long long)s.starved);
	TEST_CHECK_(s.per != 0u && s.per < SIM_ENTITIES, "per %llu", (unsigned long long)s.per);
	TEST_CHECK_(s.stale <= bound, "late %llu, lost %llu: stale %llu, bound %llu", (unsigned long long)late,
	            (unsigned long long)lost, (unsigned long long)s.stale, (unsigned long long)bound);
	TEST_CHECK_(s.starved == 0u, "starved %llu", (unsigned long long)s.starved);
	TEST_CHECK_(s.back + 1u <= s.gmax, "late %llu, lost %llu: a step back of %llu ticks, g %llu",
	            (unsigned long long)late, (unsigned long long)lost, (unsigned long long)s.back,
	            (unsigned long long)s.gmax);
	TEST_CHECK(close_work());
}

static void bound_and_step_back(void)
{
	bound_case(0u, 0u, 0u);
	bound_case(2u, 0u, 0u);
	bound_case(4u, 0u, 0u);
	bound_case(0u, 30u, 0u);
	bound_case(2u, 30u, 0u);
}

/* The onset: ten snapshots with room for every record, then the room shrinks: the bound and the step limit hold
   from there. */
static void onset_room_shrinks(void)
{
	bound_case(0u, 0u, 10u);
	bound_case(2u, 0u, 10u);
	bound_case(4u, 0u, 10u);
}

/* Entities 1 to 4 change every tick and fill the room, 5 to 10 do not; the acknowledgement 2 late. An "event" of
   entity 9 displaces one of them once; after it the four go in every snapshot again, none displacing another. */
static void event_displaces_without_alternation(void)
{
	uint64_t n;
	uint64_t displaced_at = 0u;

	g_room = 30u; /* the four records, and not a fifth */
	if (!open_work(MAX_ENTITIES, MAX_ENTITIES)) {
		TEST_CHECK(close_work());
		return;
	}
	for (n = 1u; n <= 30u; n++) {
		uint64_t acked = n > 3u ? n - 3u : 0u;
		uint32_t e;

		CHECK_R(kpnp_tickstore_tick_begin(g->ts, kpnp_tick_of(n)), KPNP_OK);
		for (e = 1u; e <= 10u; e++) {
			memset(g->row, 0, sizeof g->row);
			g->row[0].v = e <= 4u ? SIM_FRAME(n, e) : SIM_FRAME(1u, e);
			g->row[kpnp_rowpack_kept_out(g->cls[KC_ENTITY + 1u])].v = e == 9u && n == 15u ? 5u : 0u;
			CHECK_R(kpnp_tickstore_tick_row(g->ts, kpnp_entity_of(e), g->cls[KC_ENTITY + 1u], g->row), KPNP_OK);
		}
		CHECK_R(kpnp_tickstore_tick_end(g->ts, true), KPNP_OK);
		CHECK_R(make_one(n, acked, 10u), KPNP_OK);
		if (n == 15u) {
			displaced_at = g_out.held == 1u && g_out.events == 1u ? n : 0u;
		} else if (n > 6u) {
			TEST_CHECK_(g_out.held == 0u && g_out.records == 4u, "snapshot %llu: records %llu, held %llu",
			            (unsigned long long)n, (unsigned long long)g_out.records, (unsigned long long)g_out.held);
		}
	}
	TEST_CHECK_(displaced_at == 15u, "the event displaced one entity at snapshot 15");
	TEST_CHECK(close_work());
}

/* ---- an entity that stops changing while the others fill the room ---- */

enum { STOP_RELEASED, STOP_WAITING, STOP_DROPPED, STOP_SHRINK, STOP_MANY };

#define STOP_X 40u      /* the entity that stops: the highest, so that it ranks last among its equals */
#define STOP_FROM 30u   /* the first snapshot it may stop after: well into the ranking */
#define STOP_TICKS 140u
#define STOP_ROOM 50u   /* room for 8 records of the simulation's size */
#define STOP_RECORD 5u  /* the bytes of one */

/* Tick n of entities 1 to SIM_ENTITIES, each at tick n's frame, but STOP_X at tick stop's from stop on (stop 0: it
   has not stopped); with ev 1, entity 1 (waiting) has its "event" due, which displaces the last record taken; with
   ev 2, every entity but STOP_X has. */
static void stop_tick(uint64_t n, uint64_t stop, unsigned ev)
{
	const kpnp_class *c = g->cls[KC_ENTITY + 1u];
	size_t ev_ix = kpnp_rowpack_kept_out(c);
	uint32_t e;

	CHECK_R(kpnp_tickstore_tick_begin(g->ts, kpnp_tick_of(n)), KPNP_OK);
	for (e = 1u; e <= SIM_ENTITIES; e++) {
		memset(g->row, 0, sizeof g->row);
		g->row[0].v = e == STOP_X && stop != 0u ? SIM_FRAME(stop, e) : SIM_FRAME(n, e);
		g->row[ev_ix].v = (ev == 1u && e == 1u) || (ev == 2u && e != STOP_X) ? 5u : 0u;
		CHECK_R(kpnp_tickstore_tick_row(g->ts, kpnp_entity_of(e), c, g->row), KPNP_OK);
	}
	CHECK_R(kpnp_tickstore_tick_end(g->ts, true), KPNP_OK);
}

/* Whether state s, after a snapshot that took or held STOP_X's newest row, is the one the case stops it in: a run
   of g or more (released), a wait, the first snapshot of a run (the room shrinks after it), or a run shorter than g
   (protected, to be displaced by "events"). */
static bool stop_state(int kind, uint16_t s, uint64_t gap)
{
	uint16_t r = (uint16_t)(s & KPNP_SNAPENC_STATE_MAX);
	bool run = (s & KPNP_SNAPENC_RUN) != 0u;

	switch (kind) {
	case STOP_RELEASED:
		return run && r >= gap;
	case STOP_WAITING:
		return !run && r != 0u;
	case STOP_SHRINK:
		return run && r == 1u;
	default:
		return run && r < gap;
	}
}

typedef struct stop_run {
	int kind;
	uint64_t gap;    /* g */
	uint64_t stop;   /* the snapshot of STOP_X's last change */
	uint64_t turn;   /* the first one after it that placed its row */
	uint64_t held;   /* the first that held it back after the last that placed a record of it (0: none) */
	uint64_t begin;  /* the one its wait before the turn began at (0: it did not wait) */
	uint64_t miss;   /* the first one from the turn on that did not show the row (0: none) */
	uint64_t last;   /* the last one that did not show it (0: none) */
	uint64_t per;    /* the fewest records a snapshot without an "event" took after the stop */
	bool dropped;    /* held back at stop + 1 although protected */
} stop_run;

/* The "events" of tick n: at stop + 1, the case's. */
static unsigned stop_events(const stop_run *s, uint64_t n)
{
	if (s->stop == 0u || n != s->stop + 1u) {
		return 0u;
	}
	return s->kind == STOP_DROPPED ? 1u : s->kind == STOP_MANY ? 2u : 0u;
}

/* Snapshot n's part of the case: where STOP_X stops, whether it was dropped, its turn and the snapshot its wait
   before the turn began at (counted on snapshot numbers, not on the encoder's state), and what the client shows of
   it after n. */
static void stop_note(stop_run *s, uint64_t n)
{
	uint64_t f = frame_in(map_of(n), STOP_X);
	uint64_t final = SIM_FRAME(s->stop, STOP_X);
	uint64_t newest = SIM_FRAME(s->stop != 0u ? s->stop : n, STOP_X);

	if (f != newest) {
		s->held = s->held == 0u ? n : s->held;
	} else if (frame_in(map_of(g_out.base.v), STOP_X) != newest && s->turn == 0u) {
		s->begin = s->held; /* a record placed: the wait before it, if any, ends here */
		s->held = 0u;
	}
	if (s->stop == 0u) {
		s->stop = n >= STOP_FROM && stop_state(s->kind, age_of(STOP_X), s->gap) ? n : 0u;
		return;
	}
	s->dropped = n == s->stop + 1u ? (age_of(STOP_X) & KPNP_SNAPENC_RUN) == 0u : s->dropped;
	s->per = g_out.events == 0u && g_out.records < s->per ? g_out.records : s->per;
	if (s->turn == 0u && f == final && frame_in(map_of(g_out.base.v), STOP_X) != final) {
		s->turn = n;
	}
	s->last = f != final ? n : s->last;
	s->miss = s->turn != 0u && s->miss == 0u && f != final ? n : s->miss;
}

/* Entity STOP_X stops changing in the kind's state, the acknowledgement late snapshots late, every other entity
   changing every tick and the room too small for them all: its turn comes within ceil(C / U') x g + g - 1
   snapshots of beginning to wait (C / U' at most the entities over the fewest records a snapshot took), and from
   the turn on the client shows its last row in every snapshot. */
static void stop_case(uint64_t late, int kind)
{
	static const char *const kinds[5] = {"released", "waiting", "dropped", "room shrinks", "many events"};
	uint64_t got = 0u;
	uint64_t bound;
	uint64_t n;
	stop_run s;
	sim sm;

	memset(&s, 0, sizeof s);
	memset(&sm, 0, sizeof sm);
	s.kind = kind;
	s.gap = late + 1u;
	s.per = SIM_ENTITIES;
	sm.late = late;
	if (!open_work(MAX_ENTITIES, MAX_ENTITIES)) {
		TEST_CHECK(close_work());
		return;
	}
	for (n = 1u; n <= STOP_TICKS; n++) {
		uint64_t acked = sim_acked(&sm, n, &got);
		g_room = kind == STOP_SHRINK && s.stop != 0u ? STOP_ROOM - STOP_RECORD : STOP_ROOM;
		stop_tick(n, s.stop, stop_events(&s, n));
		CHECK_R(make_one(n, acked, SIM_ENTITIES), KPNP_OK);
		TEST_CHECK_(acked == 0u || g_out.held != 0u, "snapshot %llu ranked", (unsigned long long)n);
		stop_note(&s, n);
	}
	bound = (SIM_ENTITIES + s.per - 1u) / (s.per != 0u ? s.per : 1u) * s.gap + s.gap - 1u;
	printf("late %llu, %s: stop %llu, per %llu, turn %llu after a wait from %llu (bound %llu), last stale %llu\n",
	       (unsigned long long)late, kinds[kind], (unsigned long long)s.stop, (unsigned long long)s.per,
	       (unsigned long long)s.turn, (unsigned long long)s.begin, (unsigned long long)bound,
	       (unsigned long long)s.last);
	TEST_CHECK_(sm.gmax == s.gap && s.stop != 0u, "g %llu, stop %llu", (unsigned long long)sm.gmax,
	            (unsigned long long)s.stop);
	TEST_CHECK_(kind < STOP_DROPPED || s.dropped, "dropped at %llu", (unsigned long long)s.stop + 1u);
	TEST_CHECK_(s.turn != 0u && (s.begin == 0u || s.turn - s.begin <= bound) && s.turn + 2u * s.gap <= STOP_TICKS,
	            "late %llu, %s: turn %llu after a wait from %llu", (unsigned long long)late, kinds[kind],
	            (unsigned long long)s.turn, (unsigned long long)s.begin);
	TEST_CHECK_(s.miss == 0u, "late %llu, %s: snapshot %llu shows a stale row", (unsigned long long)late,
	            kinds[kind], (unsigned long long)s.miss);
	TEST_CHECK(close_work());
}

static void stop_cases(int kind)
{
	stop_case(1u, kind);
	stop_case(2u, kind);
	stop_case(4u, kind);
}

/* Stopped at the end of a run (the base does not yet carry its last row everywhere). */
static void stops_while_released(void)
{
	stop_cases(STOP_RELEASED);
}

/* Stopped while it waits with a newer row to send. */
static void stops_while_waiting(void)
{
	stop_cases(STOP_WAITING);
}

/* Stopped in a protected run, then displaced by a due "event". */
static void dropped_while_protected_stops(void)
{
	stop_cases(STOP_DROPPED);
}

/* Stopped at the first snapshot of its run, the room one record smaller from the next: displaced, while the other
   runs go on in step and fill the room. */
static void dropped_as_room_shrinks_stops(void)
{
	stop_cases(STOP_SHRINK);
}

/* Stopped in a protected run, then every other entity's "event" due at once: every run is displaced. */
static void stops_before_many_events(void)
{
	stop_cases(STOP_MANY);
}

/* ---- pauses ---- */

#define PAUSE_TICKS 300u
#define PAUSE_FROM 40u

/* Whether entity e changes at tick n: 1 to 10 every tick, the others 2 ticks in 5. */
static bool pause_moves(uint32_t e, uint64_t n)
{
	return e <= 10u || (n + e) % 5u < 2u;
}

/* Tick n: each entity at the frame of the last tick it changed at (tick 1 at the least). */
static void pause_tick(uint64_t n)
{
	const kpnp_class *c = g->cls[KC_ENTITY + 1u];
	uint32_t e;

	CHECK_R(kpnp_tickstore_tick_begin(g->ts, kpnp_tick_of(n)), KPNP_OK);
	for (e = 1u; e <= SIM_ENTITIES; e++) {
		uint64_t t = n;

		while (t > 1u && !pause_moves(e, t)) {
			t--;
		}
		memset(g->row, 0, sizeof g->row);
		g->row[0].v = SIM_FRAME(t, e);
		CHECK_R(kpnp_tickstore_tick_row(g->ts, kpnp_entity_of(e), c, g->row), KPNP_OK);
	}
	CHECK_R(kpnp_tickstore_tick_end(g->ts, true), KPNP_OK);
}

/* 30 of 40 entities change 2 ticks in 5, so that their rows often return to what a base holds; the 10 that change
   every tick are each taken within ceil(C / U') x g snapshots of the last time, as when every entity changes. */
static void pause_case(uint64_t late)
{
	uint64_t taken[11];
	uint64_t got = 0u;
	uint64_t most = 0u;
	uint64_t per = SIM_ENTITIES;
	uint64_t bound;
	uint64_t n;
	uint32_t e;
	sim sm;

	memset(&sm, 0, sizeof sm);
	memset(taken, 0, sizeof taken);
	sm.late = late;
	g_room = STOP_ROOM;
	if (!open_work(MAX_ENTITIES, MAX_ENTITIES)) {
		TEST_CHECK(close_work());
		return;
	}
	for (n = 1u; n <= PAUSE_TICKS; n++) {
		uint64_t acked = sim_acked(&sm, n, &got);

		pause_tick(n);
		CHECK_R(make_one(n, acked, SIM_ENTITIES), KPNP_OK);
		per = n > PAUSE_FROM && g_out.held != 0u && g_out.records < per ? g_out.records : per;
		for (e = 1u; e <= 10u; e++) {
			taken[e] = frame_in(map_of(n), e) == SIM_FRAME(n, e) || n <= PAUSE_FROM ? n : taken[e];
			most = n - taken[e] > most ? n - taken[e] : most;
		}
	}
	bound = (SIM_ENTITIES + per - 1u) / per * sm.gmax;
	printf("late %llu: per %llu, the longest an entity changing every tick went untaken %llu (bound %llu)\n",
	       (unsigned long long)late, (unsigned long long)per, (unsigned long long)most, (unsigned long long)bound);
	TEST_CHECK_(most <= bound, "late %llu: %llu snapshots untaken, bound %llu", (unsigned long long)late,
	            (unsigned long long)most, (unsigned long long)bound);
	TEST_CHECK(close_work());
}

static void pauses_do_not_starve(void)
{
	pause_case(1u);
	pause_case(2u);
	pause_case(4u);
}

/* ---- paths ---- */

/* Snapshots 1 (no base) to 6 (each on the one before) of 30 entities, every one changing, into out[] (each body
   and its length); room for all of them, so a based snapshot is not ranked. */
static void six_snapshots(uint8_t out[6][2048], size_t len[6])
{
	uint64_t n;

	for (n = 1u; n <= 6u; n++) {
		kpnp_snapenc_in in;

		tick(n, 30u);
		in = in_for(n, n - 1u, 30u);
		in.send.room = UINT64_C(1) << 30;
		CHECK_R(make_in(&in), KPNP_OK);
		len[n - 1u] = g_out.part_end[g_out.parts - 1u];
		TEST_CHECK(len[n - 1u] <= sizeof out[0] && g_out.held == 0u);
		memcpy(out[n - 1u], g->out, len[n - 1u] <= sizeof out[0] ? len[n - 1u] : 0u);
	}
}

/* When every candidate fits there is no rank: the bytes are those of the rule without a base, each record written
   straight into its part, none staged; a snapshot with no base is the same with the work array or without. */
static void all_fit_bytes_as_without(void)
{
	static uint8_t with[6][2048];
	static uint8_t without[6][2048];
	size_t lw[6];
	size_t lo[6];
	kpnp_snapenc_stats st;
	size_t i;

	if (!open_work(MAX_ENTITIES, 0u)) {
		TEST_CHECK(close_work());
		return;
	}
	six_snapshots(without, lo);
	TEST_CHECK(stats().unranked == 5u && stats().records_staged == 0u);
	TEST_CHECK(close_work());
	if (!open_work(MAX_ENTITIES, MAX_ENTITIES)) {
		TEST_CHECK(close_work());
		return;
	}
	six_snapshots(with, lw);
	st = stats();
	TEST_CHECK_(st.unranked == 0u && st.records_staged == 0u && st.records_direct == 5u * 30u &&
	                st.records_encoded == 6u * 30u,
	            "unranked %llu, staged %llu, direct %llu, encoded %llu", (unsigned long long)st.unranked,
	            (unsigned long long)st.records_staged, (unsigned long long)st.records_direct,
	            (unsigned long long)st.records_encoded);
	for (i = 0u; i < 6u; i++) {
		TEST_CHECK_(lw[i] == lo[i] && memcmp(with[i], without[i], lw[i]) == 0, "snapshot %u", (unsigned)(i + 1u));
	}
	TEST_CHECK(close_work());
}

/* Each case of the one fallback: the rule without a base, counted in unranked, the ages untouched. */
static void fallback_case(size_t entities, size_t work, size_t visible, const char *what)
{
	kts_config c = {BUDGET, 1u, entities, MAX_ENTITIES, 8192u, POOL};
	bool ok = kts_open_work(&g, &c, work);
	kpnp_snapenc_in in;

	TEST_CHECK_(ok, "%s: the fixture opens", what);
	if (ok) {
		kts_tick(g, 1u, g->cls[KC_ENTITY + 1u], entities - 1u, 1000u);
		in = kts_in(g, 0u, 1u, 0u);
		in.visible = g_vis;
		in.visible_count = visible_to(visible);
		g_vis[visible - 1u] = kpnp_entity_of((uint32_t)(entities - 1u)); /* the highest the store holds */
		CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
		kts_tick(g, 2u, g->cls[KC_ENTITY + 1u], entities - 1u, 2000u);
		in = kts_in(g, 0u, 2u, 1u);
		in.visible = g_vis;
		in.visible_count = visible;
		CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
		TEST_CHECK_(stats().unranked == 1u && stats().records_staged == 0u && g_out.base.v == 1u, "%s: unranked",
		            what);
		TEST_CHECK(kpnp_tickstore_client_block(g->ts, 0u) == NULL || age_of(1u) == 0u);
	}
	TEST_CHECK(kts_close());
}

static void fallbacks_counted(void)
{
	fallback_case(64u, 0u, 8u, "no work array");
	fallback_case(64u, 4u, 8u, "more entities met than work entries");
	fallback_case(64u, 16u, 2u, "an entity number past the work array");
	fallback_case(64u, 128u, 8u, "a client block too small for the ages");
}

/* The ages: begun again by a client reset, and unchanged by a snapshot that faults. */
static void ages_reset_and_fault(void)
{
	kpnp_snapenc_in in;

	g_room = 40u;
	if (!open_work(MAX_ENTITIES, MAX_ENTITIES)) {
		TEST_CHECK(close_work());
		return;
	}
	first_two_ticks(20u);
	CHECK_R(make_one(2u, 1u, 20u), KPNP_OK);
	TEST_CHECK(age_of(20u) == 1u);
	g->row[1].v = 5000u; /* "test.owner" past max_entities */
	kts_tick(g, 3u, g->cls[KTS_CLASS_OWNER], 20u, 3000u);
	in = in_for(3u, 2u, 20u);
	CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_E_LIMIT);
	TEST_CHECK(g_out.fault.what == KPNP_SNAPENC_FAULT_FIELD && age_of(20u) == 1u);
	CHECK_R(kpnp_tickstore_client_reset(g->ts, 0u, KPNP_TICKSTORE_HISTORY_MAX), KPNP_OK);
	TEST_CHECK(age_of(20u) == 0u);
	TEST_CHECK(close_work());
}

/* 8192 entity numbers, 8000 present, every one changing: ranked within four parts, no fallback. */
static void entities_8192(void)
{
	kts_config c = {BUDGET * 2u, 1u, 8192u, 8192u, 16384u, (size_t)4 << 20};
	bool ok = kts_open_work(&g, &c, 8192u);
	kpnp_snapenc_in in;
	uint64_t n;

	TEST_CHECK_(ok, "the fixture opens");
	for (n = 1u; ok && n <= 3u; n++) {
		kts_tick(g, n, g->cls[KC_ENTITY + 1u], 8000u, n * 100000u);
		in = kts_in(g, 0u, n, n - 1u);
		in.visible = g_vis;
		in.visible_count = visible_to(8000u);
		CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
		TEST_CHECK(n == 1u ? g_out.records == 8000u : g_out.parts == 4u && g_out.held + g_out.records == 8000u);
	}
	TEST_CHECK(ok && stats().unranked == 0u && stats().records_staged >= stats().records_written - 8000u);
	TEST_MSG("ages %u %u %u", (unsigned)age_of(1u), (unsigned)age_of(4000u), (unsigned)age_of(7999u));
	TEST_CHECK(ok && age_of(7999u) == 2u && age_of(1u) == 1u);
	TEST_CHECK(kts_close());
}

/* Tick t of entities 1 to 40 of kp.entity, frame t x 1000 + e; entity big carries a BYTES value of len bytes, and
   entity ev_e "event" 3. */
static void tick_big(uint64_t t, uint32_t big, size_t len, uint32_t ev_e)
{
	static uint8_t bytes[GS_BYTES_CAP];
	const kpnp_class *c = g->cls[KC_ENTITY + 1u];
	size_t ev = kpnp_rowpack_kept_out(c);
	size_t f;
	uint32_t e;

	memset(bytes, 0x5Au, sizeof bytes);
	CHECK_R(kpnp_tickstore_tick_begin(g->ts, kpnp_tick_of(t)), KPNP_OK);
	for (e = 1u; e <= 40u; e++) {
		memset(g->row, 0, sizeof g->row);
		g->row[0].v = t * 1000u + e;
		g->row[ev].v = e == ev_e ? 3u : 0u;
		for (f = 0u; f < c->field_count && e == big; f++) {
			if (c->fields[f].form == 2u) {
				g->row[f].bytes = kpnp_span_of(bytes, len < GS_BYTES_CAP ? len : GS_BYTES_CAP);
			}
		}
		CHECK_R(kpnp_tickstore_tick_row(g->ts, kpnp_entity_of(e), c, g->row), KPNP_OK);
	}
	CHECK_R(kpnp_tickstore_tick_end(g->ts, true), KPNP_OK);
}

/* A record no part holds (larger than direct_max) closes the connection when its rank reaches it, and not while
   the rank does not. */
static void oversized_closes_when_reached(void)
{
	kpnp_snapenc_in in;

	if (!open_work(MAX_ENTITIES, MAX_ENTITIES)) {
		TEST_CHECK(close_work());
		return;
	}
	tick_big(1u, 0u, 0u, 0u);
	CHECK_R(make_one(1u, 0u, 40u), KPNP_OK);
	tick_big(2u, 30u, GS_BYTES_CAP, 0u);
	in = in_for(2u, 1u, 40u);
	in.send.direct_max = 100u;
	in.send.room = ENTRY + 60u; /* the first candidates fill the part long before 30 */
	CHECK_R(make_in(&in), KPNP_OK);
	TEST_CHECK(g_out.fault.what == 0u && g_out.held != 0u && map_of(2u)->held[30] && sent_at(2u, 30u, 1u));
	tick_big(3u, 30u, GS_BYTES_CAP, 30u); /* now with a due event: first in rank */
	in = in_for(3u, 2u, 40u);
	in.send.direct_max = 100u;
	in.send.room = ENTRY + 60u;
	CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_E_LIMIT);
	TEST_CHECK(g_out.fault.what == KPNP_SNAPENC_FAULT_RECORD && g_out.fault.entity.v == 30u &&
	           g_out.fault.bytes > 100u && g_out.fault.limit == 100u);
	TEST_CHECK(close_work());
}

/* A class declared after READY whose CLASSDEF the client has not acknowledged (7.2): an entity the base holds as
   another class is held back as the base has it (8.4), its age kept; one the base does not hold is not shown; once
   the declaration is acknowledged both are sent. */
static void late_class_held_as_the_base(void)
{
	static uint32_t decl[KTS_CLASSES] = {0u, 1u, 2u, 3u, 4u, 5u, 9u, 7u};
	kpnp_snapenc_in in;
	uint32_t e;

	g_room = 400u;
	if (!open_work(MAX_ENTITIES, MAX_ENTITIES)) {
		TEST_CHECK(close_work());
		return;
	}
	tick(1u, 10u);
	CHECK_R(make_one(1u, 0u, 10u), KPNP_OK);
	CHECK_R(kpnp_tickstore_tick_begin(g->ts, kpnp_tick_of(2u)), KPNP_OK);
	for (e = 1u; e <= 12u; e++) {
		bool late = e == 5u || e == 12u;

		memset(g->row, 0, sizeof g->row);
		g->row[0].v = 2000u + e;
		CHECK_R(kpnp_tickstore_tick_row(g->ts, kpnp_entity_of(e), g->cls[late ? KTS_CLASS_OWNER : KC_ENTITY + 1u],
		                                g->row),
		        KPNP_OK);
	}
	CHECK_R(kpnp_tickstore_tick_end(g->ts, true), KPNP_OK);
	in = in_for(2u, 1u, 12u);
	in.decl_of = decl;
	in.decl_count = KTS_CLASSES;
	in.decl_acked = 8u; /* class 6, declared as 9, not yet acknowledged */
	CHECK_R(make_in(&in), KPNP_OK);
	TEST_CHECK_(g_out.held == 2u && g_out.records == 10u, "held %llu, records %llu", (unsigned long long)g_out.held,
	            (unsigned long long)g_out.records);
	TEST_CHECK(map_of(2u)->held[5] && map_of(2u)->cls[5] == KC_ENTITY + 1u && sent_at(2u, 5u, 1u));
	TEST_CHECK(!map_of(2u)->held[12] && sent_at(2u, 11u, 2u));
	TEST_CHECK(age_of(5u) == 0u && age_of(12u) == 0u);
	in = in_for(3u, 2u, 12u);
	in.decl_of = decl;
	in.decl_count = KTS_CLASSES;
	in.decl_acked = 9u;
	CHECK_R(make_in(&in), KPNP_OK);
	TEST_CHECK(map_of(3u)->cls[5] == KTS_CLASS_OWNER && map_of(3u)->cls[12] == KTS_CLASS_OWNER);
	TEST_CHECK(close_work());
}

/* Snapshots 1 to 3 of 400 entities in a store of budget bytes: 1 with no base, 2 on 1 with room for all, 3 on 1
   (2 not yet acknowledged) holding most back on tick 1's rows; then 2 acknowledged and tick 4 kept. True when tick
   4 evicted snapshot 3 and kept 2; *sent3 is then the records 3 sent. */
static bool evict_third(size_t budget, size_t *sent3)
{
	kts_config c = {budget, 1u, MAX_ENTITIES, MAX_ENTITIES, 8192u, POOL};
	kpnp_tickstore_snap got;
	kpnp_tickstore_stats st;
	kpnp_snapenc_in in;
	size_t i;
	bool ok = kts_open_work(&g, &c, MAX_ENTITIES);

	for (i = 0u; ok && i < MAPS; i++) {
		g_map[i] = kref_map_create(MAX_ENTITIES, KC_MAX_FIELDS, MAP_POOL);
		ok = g_map[i] != NULL;
	}
	if (!ok) {
		return false;
	}
	tick(1u, 400u);
	ok = make_one(1u, 0u, 400u) == KPNP_OK;
	tick(2u, 400u);
	in = in_for(2u, 1u, 400u);
	in.max_parts = 4u;
	in.send.room = UINT64_C(1) << 30;
	in.send.direct_max = 1200u;
	ok = ok && make_in(&in) == KPNP_OK && g_out.held == 0u;
	tick(3u, 400u);
	ok = ok && make_one(3u, 1u, 400u) == KPNP_OK && g_out.held != 0u;
	*sent3 = g_out.records;
	ok = ok && kpnp_tickstore_drop_below(g->ts, 0u, kpnp_snap_num_of(2u)) == KPNP_OK;
	tick(4u, 400u);
	kpnp_tickstore_stats_get(g->ts, &st);
	return ok && g->faults == 0u && st.evictions != 0u &&
	       kpnp_tickstore_get(g->ts, 0u, kpnp_snap_num_of(3u), &got) == KPNP_EMPTY &&
	       kpnp_tickstore_get(g->ts, 0u, kpnp_snap_num_of(2u), &got) == KPNP_OK;
}

/* The runs live in the client's block, not in the snapshots: when eviction drops the snapshot that extended them,
   they stay, and a run the base still does not carry stays protected. Snapshot 5 on base 2 (g 3): the entities 3
   sent (runs of 2) go first, then those that waited. */
static void runs_survive_eviction(void)
{
	size_t pages;
	size_t sent3 = 0u;
	bool found = false;
	uint32_t e;

	g_room = 40u;
	for (pages = 4u; pages <= 24u && !found; pages++) {
		kpnp_tickstore_config sc;

		memset(&sc, 0, sizeof sc);
		sc.budget = BUDGET;
		sc.clients = 1u;
		sc.entities = MAX_ENTITIES;
		sc.client_block = kpnp_snapenc_ages_bytes(MAX_ENTITIES);
		found = evict_third(kpnp_tickstore_fixed_bytes(&sc) + pages * (kpnp_tickstore_page_bytes(&sc) + 64u),
		                    &sent3);
		if (!found) {
			(void)close_work();
		}
	}
	TEST_CHECK_(found, "a budget at which tick 4 evicts snapshot 3 alone");
	if (!found) {
		return;
	}
	TEST_CHECK(sent3 != 0u && age_of(1u) == 0x8002u && age_of(400u) == 1u);
	CHECK_R(make_one(5u, 2u, 400u), KPNP_OK);
	TEST_CHECK(g_out.base.v == 2u && g_out.records >= sent3);
	for (e = 1u; e <= g_out.records && e <= 400u; e++) {
		TEST_CHECK_(sent_at(5u, e, 4u), "entity %u", (unsigned)e); /* the runs, then the waits by number */
	}
	TEST_CHECK(stats().unranked == 0u);
	TEST_CHECK(close_work());
}

/* ---- the selection on notes of its own ---- */

static size_t g_stage_len[8];
static unsigned g_stage_calls;

/* A record of g_stage_len[e] bytes; 0 bytes: nothing to send; 99: a fault. */
static kpnp_result stub_stage(void *user, kpnp_snapenc_note *t, kpnp_mspan room, size_t *len)
{
	size_t n = g_stage_len[t->e.v];

	(void)user;
	g_stage_calls++;
	if (n == 99u) {
		return KPNP_E_LIMIT;
	}
	if (n == 0u) {
		t->what = KPNP_SNAPENC_NOTE_SAME;
		return KPNP_OK;
	}
	if (n > room.n) {
		return KPNP_E_BUFFER;
	}
	memset(room.p, (int)t->e.v, n);
	*len = n;
	return KPNP_OK;
}

static kpnp_snapenc_note g_notes[8];
static uint8_t g_stage[64];

/* Notes of entities 1 to 7, candidates with the given ages, a sel of budget and cap. */
static kpnp_snapenc_sel sel_of(const uint16_t *age, uint64_t budget, size_t cap)
{
	kpnp_snapenc_sel s;
	uint32_t e;

	memset(&s, 0, sizeof s);
	memset(g_notes, 0, sizeof g_notes);
	for (e = 1u; e <= 7u; e++) {
		kpnp_snapenc_note *t = &g_notes[e - 1u];

		t->e = kpnp_entity_of(e);
		t->what = KPNP_SNAPENC_NOTE_CAND;
		t->key = kpnp_snapenc_key(false, age[e - 1u], 1u, t->e);
	}
	s.notes = g_notes;
	s.count = 7u;
	s.stage = kpnp_mspan_of(g_stage, sizeof g_stage);
	s.budget = budget;
	s.cap = cap;
	s.stage_fn = stub_stage;
	g_stage_calls = 0u;
	return s;
}

static unsigned taken_mask(void)
{
	unsigned m = 0u;
	unsigned i;

	for (i = 0u; i < 7u; i++) {
		m |= g_notes[i].what == KPNP_SNAPENC_NOTE_TAKEN ? 1u << (i + 1u) : 0u;
	}
	return m;
}

/* All fit: no rank, each staged once; one past the budget: the rest by rank (event, protected, age, number), each
   staged
   once, the first that does not fit ending it; the part ends' loss counted; a fault and no staging room. */
static void selection(void)
{
	static const uint16_t flat[7] = {0u, 0u, 0u, 0u, 0u, 0u, 0u};
	static const uint16_t aged[7] = {0u, 0u, 3u, 0u, 1u, 0u, 2u};
	kpnp_snapenc_sel s;
	size_t e;

	for (e = 1u; e <= 7u; e++) {
		g_stage_len[e] = 3u; /* bound 4 */
	}
	s = sel_of(flat, 28u, 1u);
	CHECK_R(kpnp_snapenc_select(&s), KPNP_OK);
	TEST_CHECK(!s.ranked && taken_mask() == 0xFEu && s.staged == 7u && g_stage_calls == 7u && s.used == 21u);
	s = sel_of(aged, 16u, 1u);
	CHECK_R(kpnp_snapenc_select(&s), KPNP_OK);
	TEST_CHECK_(s.ranked && taken_mask() == ((1u << 3) | (1u << 7) | (1u << 5) | (1u << 1)), "taken %x",
	            taken_mask());
	TEST_CHECK_(s.staged == 6u && g_stage_calls == 6u, "staged %llu, calls %u", (unsigned long long)s.staged,
	            g_stage_calls); /* 1 to 5 in rising order, then 7 */
	s = sel_of(aged, 8u, 1u);
	g_notes[5].key = kpnp_snapenc_key(false, 0x8001u, 2u, g_notes[5].e); /* a run of 1, g 2: protected */
	g_notes[1].key = kpnp_snapenc_key(true, 0u, 2u, g_notes[1].e);
	g_notes[2].key = kpnp_snapenc_key(false, 0x8002u, 2u, g_notes[2].e); /* a run of 2, g 2: not protected */
	CHECK_R(kpnp_snapenc_select(&s), KPNP_OK);
	TEST_CHECK_(taken_mask() == ((1u << 2) | (1u << 6)), "event, then protected: taken %x", taken_mask());
	s = sel_of(flat, 16u, 2u); /* with two parts, 3 bytes of the part end: three records */
	CHECK_R(kpnp_snapenc_select(&s), KPNP_OK);
	TEST_CHECK_(taken_mask() == 0x0Eu, "taken %x", taken_mask());
	g_stage_len[2] = 0u; /* nothing to send after all: skipped */
	g_stage_len[4] = 99u;
	s = sel_of(flat, 64u, 1u);
	CHECK_R(kpnp_snapenc_select(&s), KPNP_E_LIMIT);
	TEST_CHECK(g_notes[1].what == KPNP_SNAPENC_NOTE_SAME);
	g_stage_len[2] = 3u;
	g_stage_len[4] = 3u;
	g_stage_len[1] = 62u; /* the staging buffer holds it and no more: the next one is not taken */
	s = sel_of(flat, 1000u, 1u);
	CHECK_R(kpnp_snapenc_select(&s), KPNP_OK);
	TEST_CHECK_(taken_mask() == 0x02u && s.ranked, "taken %x", taken_mask());
	g_stage_len[1] = 3u;
}

/* A flagged removal (no_hold: the entity may have been removed at the client since the base): its bound is in the
   reserve, so that the records taken leave room for it; it is taken at no cost when its turn comes, as its bound is the
   reserve's; and a reserve above the budget takes nothing, with no error. */
static void selection_with_removals_owed(void)
{
	static const uint16_t flat[7] = {0u, 0u, 0u, 0u, 0u, 0u, 0u};
	kpnp_snapenc_sel s;
	size_t e;

	for (e = 1u; e <= 7u; e++) {
		g_stage_len[e] = 3u; /* bound 4 */
	}
	g_stage_len[7] = 1u; /* the removal: bound 2 */
	s = sel_of(flat, 18u, 1u);
	g_notes[6].no_hold = true;
	s.reserve.sum = 2u;
	s.reserve.most = 2u;
	CHECK_R(kpnp_snapenc_select(&s), KPNP_OK);
	TEST_CHECK_(s.ranked && taken_mask() == 0x1Eu, "records of 18 less the reserve of 2: taken %x", taken_mask());
	s = sel_of(flat, 18u, 1u);
	g_notes[6].no_hold = true;
	g_notes[6].key = kpnp_snapenc_key(true, 0u, 1u, g_notes[6].e); /* its turn comes first */
	s.reserve.sum = 2u;
	s.reserve.most = 2u;
	CHECK_R(kpnp_snapenc_select(&s), KPNP_OK);
	TEST_CHECK_(taken_mask() == 0x9Eu, "the removal at no cost: taken %x", taken_mask());
	s = sel_of(flat, 18u, 1u);
	g_notes[6].no_hold = true;
	s.reserve.sum = 100u;
	s.reserve.most = 2u;
	CHECK_R(kpnp_snapenc_select(&s), KPNP_OK);
	TEST_CHECK_(s.ranked && taken_mask() == 0u, "a reserve above the budget: taken %x", taken_mask());
	g_stage_len[7] = 3u;
}

/* A flagged candidate that staging finds nothing to send for (its record turns out to be none) owes no removal: its
   bound leaves the reserve, in the rising pass (the flagged entity has the lowest number) and in the ranked pass (its
   "event" ranks it first), so that the records that fit the budget are taken whether or not it was flagged. */
static void selection_releases_owed(void)
{
	static const uint16_t flat[7] = {0u, 0u, 0u, 0u, 0u, 0u, 0u};
	kpnp_snapenc_sel s;
	size_t e;

	for (e = 1u; e <= 7u; e++) {
		g_stage_len[e] = 3u; /* bound 4 */
	}
	g_stage_len[7] = 0u;
	s = sel_of(flat, 16u, 1u);
	g_notes[6].no_hold = true;
	g_notes[6].key = kpnp_snapenc_key(true, 0u, 1u, g_notes[6].e); /* ranked first */
	s.reserve.sum = 2u;
	s.reserve.most = 2u;
	CHECK_R(kpnp_snapenc_select(&s), KPNP_OK);
	TEST_CHECK_(s.ranked && g_notes[6].what == KPNP_SNAPENC_NOTE_SAME && !g_notes[6].no_hold && taken_mask() == 0x1Eu,
	            "ranked pass: the flagged entity turned none, taken %x", taken_mask());
	g_stage_len[7] = 3u;
	g_stage_len[1] = 0u;
	s = sel_of(flat, 16u, 1u);
	g_notes[0].no_hold = true;
	s.reserve.sum = 2u;
	s.reserve.most = 2u;
	CHECK_R(kpnp_snapenc_select(&s), KPNP_OK);
	TEST_CHECK_(s.ranked && g_notes[0].what == KPNP_SNAPENC_NOTE_SAME && s.reserve.sum == 0u && taken_mask() == 0x3Cu,
	            "rising pass: the flagged entity turned none, taken %x, reserve %llu", taken_mask(),
	            (unsigned long long)s.reserve.sum);
	g_stage_len[1] = 3u;
}

/* The entity that is not changed by any tick of the reserve's cases: it keeps the frame of its first row. */
#define STILL 21u

/* A tick of entities 1 to STILL: all change but STILL, whose row is the same at every tick. */
static void tick_still(uint64_t t)
{
	const kpnp_class *cls = g->cls[KC_ENTITY + 1u];
	size_t ev_ix = kpnp_rowpack_kept_out(cls);
	size_t e;

	CHECK_R(kpnp_tickstore_tick_begin(g->ts, kpnp_tick_of(t)), KPNP_OK);
	for (e = 1u; e <= STILL; e++) {
		g->row[0].v = e == STILL ? 7000u : t * 1000u + e;
		if (ev_ix != KPNP_ROWPACK_NONE) {
			g->row[ev_ix].v = 0u;
		}
		CHECK_R(kpnp_tickstore_tick_row(g->ts, kpnp_entity_of((uint32_t)e), cls, g->row), KPNP_OK);
	}
	CHECK_R(kpnp_tickstore_tick_end(g->ts, true), KPNP_OK);
}

/* The records snapshot 4 takes in a room of room body bytes, when the still entity is visible throughout (leaves
   false) or is out of the view in snapshot 3, a kept snapshot, and back in 4, on the base that holds it: nothing to
   send for it, and no part of the room taken for a removal it will not need. */
static uint64_t records_with_return(bool leaves, size_t room)
{
	uint64_t records = 0u;

	g_room = 40u;
	if (!open_work(MAX_ENTITIES, MAX_ENTITIES)) {
		TEST_CHECK(close_work());
		return 0u;
	}
	tick_still(1u);
	CHECK_R(make_one(1u, 0u, STILL), KPNP_OK);
	tick_still(2u);
	g_room = 4000u;
	CHECK_R(make_one(2u, 1u, STILL), KPNP_OK);
	tick_still(3u);
	CHECK_R(make_one(3u, 2u, leaves ? STILL - 1u : STILL), KPNP_OK);
	tick_still(4u);
	g_room = room;
	CHECK_R(make_one(4u, 2u, STILL), KPNP_OK);
	records = g_out.records;
	TEST_CHECK(close_work());
	return records;
}

/* 8.4: the reserve for the removals owed holds only what a record not taken is replaced by. An entity that returned
   to the view with nothing to send (its row is the base's) owes no removal and takes nothing from the room: the
   records a snapshot takes are the same whether it returned or never left, at every room. */
static void reserve_net_zero(void)
{
	size_t room;

	for (room = 20u; room <= 160u; room++) {
		uint64_t away = records_with_return(true, room);
		uint64_t home = records_with_return(false, room);

		TEST_CHECK_(away == home, "room %u: %llu records after the return, %llu without it", (unsigned)room,
		            (unsigned long long)away, (unsigned long long)home);
	}
}

/* Entities that snapshot 3 of the case below shows as its base (snapshot 1) holds them, at tick 1's frame, among 2 to
   count. */
static size_t shown_as_base(size_t count)
{
	size_t e;
	size_t n = 0u;

	for (e = 2u; e <= count; e++) {
		n += map_of(3u)->held[e] && sent_at(3u, (uint32_t)e, 1u) ? 1u : 0u;
	}
	return n;
}

/* Snapshot 1 shows entities 1 to REMOVED_COUNT; snapshot 2, kept but not acknowledged, shows entity 1 alone, so that
   it lacks the rest; snapshot 3 is made on base 1 in a part of `room` body bytes and shows `vis` entities, with the
   encoder's work array of `work` entries (hold-back ranks) or none (0: the rule with no base). Returns whether the
   case ran; in *held, how many of the entities snapshot 2 left out snapshot 3 shows as its base holds them, and in
   *bytes the body of its part. */
static bool leave_case(size_t work, size_t vis, size_t room, size_t *held, size_t *bytes)
{
	if (!open_work(MAX_ENTITIES, work)) {
		TEST_CHECK(close_work());
		return false;
	}
	g_room = 40u;
	tick(1u, REMOVED_COUNT);
	CHECK_R(make_one(1u, 0u, REMOVED_COUNT), KPNP_OK);
	tick(2u, REMOVED_COUNT);
	g_room = 4000u;
	CHECK_R(make_one(2u, 1u, 1u), KPNP_OK);
	tick(3u, REMOVED_COUNT);
	g_room = room;
	CHECK_R(make_one(3u, 1u, vis), KPNP_OK);
	*held = shown_as_base(REMOVED_COUNT);
	*bytes = g_out.part_end[0];
	TEST_CHECK(close_work());
	return true;
}

/* The rooms of a configuration that hold an entity as its base has it, and those that hold none. */
typedef struct held_rooms {
	size_t with;
	size_t without;
} held_rooms;

/* One room of the case: an entity is held only where the part has fewer than two bytes free (a removal takes two at
   the least). False when the case could not run. */
static bool check_room(size_t work, size_t view, size_t room, held_rooms *count)
{
	size_t held = 0u;
	size_t bytes = 0u;

	if (!leave_case(work, view, room, &held, &bytes)) {
		return false;
	}
	TEST_CHECK_(held == 0u || bytes + 2u > room, "work %u view %u room %u: %u held, the part has %u of %u bytes",
	            (unsigned)work, (unsigned)view, (unsigned)room, (unsigned)held, (unsigned)bytes, (unsigned)room);
	count->with += held != 0u ? 1u : 0u;
	count->without += held == 0u ? 1u : 0u;
	return true;
}

/* 8.4: an entity that snapshot 2, kept for the client, left out is held as the base has it only where not even its
   removal fits the part: in a part of every size from 20 bytes, with the entities not shown (removals alone) and
   shown with a record that may not fit (a removal in its place), ranked and unranked. Some sizes hold an entity and
   some hold none. */
static void held_only_where_removal_fails(void)
{
	static const size_t works[2] = {MAX_ENTITIES, 0u};
	static const size_t views[2] = {1u, REMOVED_COUNT};
	held_rooms count = {0u, 0u};
	size_t w;
	size_t room;

	for (w = 0u; w < 4u; w++) {
		for (room = 20u; room <= 160u; room++) {
			if (!check_room(works[w / 2u], views[w % 2u], room, &count)) {
				return;
			}
		}
	}
	printf("held_only_where_removal_fails: %u rooms hold an entity, %u hold none\n", (unsigned)count.with,
	       (unsigned)count.without);
	TEST_CHECK_(count.with != 0u && count.without != 0u, "%u rooms hold an entity, %u hold none",
	            (unsigned)count.with, (unsigned)count.without);
}

/* Notes of entities 1 to count of ent states before[] (keys of g 2), what[] each, into ages[]. */
static void ages_of(uint16_t *ages, size_t entities, const uint16_t *before, const uint8_t *what, size_t count)
{
	kpnp_snapenc_note n[16];
	size_t i;

	memset(n, 0, sizeof n);
	for (i = 0u; i < entities; i++) {
		ages[i] = before[i];
	}
	for (i = 0u; i < count && i < 16u; i++) {
		n[i].e = kpnp_entity_of((uint32_t)i + 1u);
		n[i].what = what[i];
		n[i].key = kpnp_snapenc_key(false, before[i + 1u], 2u, n[i].e);
	}
	kpnp_snapenc_ages_write(ages, entities, n, count);
}

/* The states written (g 2): a run goes on or begins, a wait goes on or begins, each to 16383; a base that holds
   the row keeps a run or a wait going (0 stays 0), and marks a wait whose key ranks above the lowest record taken
   by age (2, a wait of 3) as owed its turn; the mark kept on a wait held back or kept going, cleared when taken; a
   class not acknowledged kept; every other number 0. Without a record taken by age, no wait is marked. The key
   ranks a due "event", then a turn owed, then protected, then the wait. */
static void ages_written(void)
{
	enum {
		S = KPNP_SNAPENC_NOTE_SAME,
		T = KPNP_SNAPENC_NOTE_TAKEN,
		C = KPNP_SNAPENC_NOTE_CAND,
		H = KPNP_SNAPENC_NOTE_HELD
	};
	/* entity:                     0   1        2   3        4        5        6        7        8        9 */
	static const uint16_t before[17] = {9u, 0x8005u, 3u, 0x4009u, 0xFFFFu, 0x4002u, 0x4007u, 0x3FFFu, 0x8001u,
	                                    0x7FFFu, 9u, 2u, 3u, 0u, 9u, 0x8002u, 9u};
	static const uint8_t what[15] = {S, T, C, H, S, T, C, T, C, S, S, S, S, C, C};
	static const uint16_t want[17] = {0u, 0x8006u, 0x8001u, 0x400Au, 0xFFFFu, 0x4003u, 0x8001u, 0x3FFFu, 0x8002u,
	                                  0x7FFFu, 0x400Au, 3u, 4u, 0u, 10u, 1u, 0u};
	static const uint16_t before2[5] = {0u, 0x8001u, 9u, 0xBFFFu, 0x4009u};
	static const uint8_t what2[4] = {T, S, S, S};
	static const uint16_t before3[4] = {0u, 3u, 3u, 3u};
	static const uint8_t what3[3] = {S, T, S};
	uint16_t ages[17];
	size_t e;

	ages_of(ages, 17u, before, what, 15u);
	for (e = 0u; e < 17u; e++) {
		TEST_CHECK_(ages[e] == want[e], "entity %u: %x, not %x", (unsigned)e, ages[e], want[e]);
	}
	ages_of(ages, 5u, before2, what2, 4u); /* the take protected: none by age; a run saturates; a mark kept */
	TEST_CHECK_(ages[1] == 0x8002u && ages[2] == 10u && ages[3] == 0xBFFFu && ages[4] == 0x400Au, "%x %x %x %x",
	            ages[1], ages[2], ages[3], ages[4]);
	ages_of(ages, 4u, before3, what3, 3u); /* waits of 3 tie with the take by age: the lower number ranks above */
	TEST_CHECK_(ages[1] == 0x4004u && ages[2] == 0x8001u && ages[3] == 4u, "%x %x %x", ages[1], ages[2], ages[3]);
	TEST_CHECK(kpnp_snapenc_key(true, 0u, 2u, kpnp_entity_of(9u)) > kpnp_snapenc_key(false, 0x4001u, 2u,
	                                                                                    kpnp_entity_of(1u)));
	TEST_CHECK(kpnp_snapenc_key(false, 0x4001u, 2u, kpnp_entity_of(9u)) > kpnp_snapenc_key(false, 0x8001u, 2u,
	                                                                                     kpnp_entity_of(1u)));
	TEST_CHECK(kpnp_snapenc_key(false, 0x8001u, 2u, kpnp_entity_of(9u)) > kpnp_snapenc_key(false, 0x3FFFu, 2u,
	                                                                                     kpnp_entity_of(1u)));
	TEST_CHECK(kpnp_snapenc_key(false, 0x7FFFu, 2u, kpnp_entity_of(1u)) < KPNP_SNAPENC_KEY_EVENT);
}

/* The budget: part 0's room left, then each part to the cap less its head and costs; a credit that part 0 takes
   leaves none. */
static void budget_of_parts(void)
{
	kpnp_snapenc_parts p;
	size_t end[4];
	size_t need = 0u;
	uint8_t out[8192];
	uint64_t one;
	uint64_t four;

	memset(&p, 0, sizeof p);
	p.head.size = (uint32_t)sizeof p.head;
	p.head.level = kpnp_level_serial_of(3u);
	p.head.number = kpnp_snap_num_of(2u);
	p.head.base_back = kpnp_snap_num_of(1u);
	p.head.tick = kpnp_tick_of(2u);
	p.send.credit = UINT64_C(1) << 30;
	p.send.room = UINT64_C(1) << 30;
	p.send.direct_max = 1000u;
	p.send.header = HEADER;
	p.send.entry = ENTRY;
	p.out = kpnp_mspan_of(out, sizeof out);
	p.cap = 1u;
	p.part_end = end;
	CHECK_R(kpnp_snapenc_parts_open(&p, kpnp_span_of(NULL, 0u), kpnp_span_of(NULL, 0u), &need), KPNP_OK);
	one = kpnp_snapenc_parts_budget(&p);
	TEST_CHECK(one == 1000u - p.w.len);
	p.cap = 4u;
	four = kpnp_snapenc_parts_budget(&p);
	TEST_CHECK_(four > 3u * 990u + one && four < 4u * 1000u, "four parts: %llu", (unsigned long long)four);
	p.send.room = ENTRY + 500u + ENTRY + 300u;
	TEST_CHECK(kpnp_snapenc_parts_budget(&p) <= 500u + 300u + ENTRY - p.w.len);
	p.send.credit = 1u;
	TEST_CHECK(kpnp_snapenc_parts_budget(&p) == 0u);
}

/* ---- the direct path ---- */

#define UNDO_ENTITIES 40u

static bool g_undo_event; /* tick_some gives entity 1 "event" 5 at tick 2 */

/* Tick t of entities 1 to UNDO_ENTITIES of kp.entity: 1 to changed at frame t x 1000 + e, the rest as at tick 1;
   entity big (0: none) changed too, carrying every BYTES field at its most (a record of over a hundred bytes). */
static void tick_some(uint64_t t, uint32_t changed, uint32_t big)
{
	static uint8_t bytes[GS_BYTES_CAP];
	const kpnp_class *c = g->cls[KC_ENTITY + 1u];
	size_t f;
	uint32_t e;

	memset(bytes, 0x5Au, sizeof bytes);
	CHECK_R(kpnp_tickstore_tick_begin(g->ts, kpnp_tick_of(t)), KPNP_OK);
	for (e = 1u; e <= UNDO_ENTITIES; e++) {
		memset(g->row, 0, sizeof g->row);
		g->row[0].v = (e <= changed || e == big ? t : 1u) * 1000u + e;
		g->row[kpnp_rowpack_kept_out(c)].v = g_undo_event && t == 2u && e == 1u ? 5u : 0u;
		for (f = 0u; f < c->field_count && e == big; f++) {
			g->row[f].bytes = c->fields[f].form == 2u ? kpnp_span_of(bytes, sizeof bytes) : g->row[f].bytes;
		}
		CHECK_R(kpnp_tickstore_tick_row(g->ts, kpnp_entity_of(e), c, g->row), KPNP_OK);
	}
	CHECK_R(kpnp_tickstore_tick_end(g->ts, true), KPNP_OK);
}

/* What one snapshot of an undo case gave: its body (one part), its out struct and the encoder's counts it added. */
typedef struct undo_seen {
	uint8_t body[2048];
	size_t len;
	kpnp_snapenc_out out;
	kpnp_snapenc_stats d;
} undo_seen;

static kpnp_snapenc_stats stats_less(const kpnp_snapenc_stats *b, const kpnp_snapenc_stats *a)
{
	kpnp_snapenc_stats d;

	memset(&d, 0, sizeof d);
	d.records_encoded = b->records_encoded - a->records_encoded;
	d.records_remembered = b->records_remembered - a->records_remembered;
	d.records_written = b->records_written - a->records_written;
	d.bytes_copied = b->bytes_copied - a->bytes_copied;
	d.held = b->held - a->held;
	d.events = b->events - a->events;
	d.events_lost = b->events_lost - a->events_lost;
	d.from_baseline = b->from_baseline - a->from_baseline;
	d.unranked = b->unranked - a->unranked;
	d.records_staged = b->records_staged - a->records_staged;
	d.records_direct = b->records_direct - a->records_direct;
	return d;
}

/* The body of the snapshot just made and what it added to the counts since a. */
static void seen_of(undo_seen *u, const kpnp_snapenc_stats *a)
{
	kpnp_snapenc_stats b = stats();

	u->out = g_out;
	u->len = g_out.parts != 0u ? g_out.part_end[g_out.parts - 1u] : 0u;
	TEST_CHECK(u->len <= sizeof u->body);
	memcpy(u->body, g->out, u->len <= sizeof u->body ? u->len : 0u);
	u->d = stats_less(&b, a);
}

/* Snapshot 2 on snapshot 1 (every entity at tick 1) with 1 to 3 changed and, when big, entity 4 changed with a record
   that does not fit part 0 of 60 body bytes (max_parts 1). */
static bool undo_budget_run(bool big, undo_seen *u)
{
	kpnp_snapenc_stats a;

	g_room = 60u;
	if (!open_work(MAX_ENTITIES, MAX_ENTITIES)) {
		return false;
	}
	tick_some(1u, 0u, 0u);
	CHECK_R(make_one(1u, 0u, UNDO_ENTITIES), KPNP_OK);
	tick_some(2u, 3u, big ? 4u : 0u);
	a = stats();
	CHECK_R(make_one(2u, 1u, UNDO_ENTITIES), KPNP_OK);
	seen_of(u, &a);
	return true;
}

/* The counts of direct_undo_at_budget's snapshot that ranks, against the one where every candidate fits. */
static void undo_budget_counts(const undo_seen *undo, const undo_seen *fit)
{
	TEST_CHECK_(undo->d.records_written == 3u && undo->d.held == 1u && undo->d.bytes_copied == fit->d.bytes_copied &&
	                undo->d.records_direct == 0u && undo->d.records_staged == 4u && undo->d.events_lost == 0u &&
	                undo->d.from_baseline == 0u && undo->d.unranked == 0u,
	            "written %llu, held %llu, copied %llu against %llu, direct %llu, staged %llu",
	            (unsigned long long)undo->d.records_written, (unsigned long long)undo->d.held,
	            (unsigned long long)undo->d.bytes_copied, (unsigned long long)fit->d.bytes_copied,
	            (unsigned long long)undo->d.records_direct, (unsigned long long)undo->d.records_staged);
	TEST_CHECK_(undo->d.records_encoded == 4u && undo->d.records_remembered == 4u, "encoded %llu, remembered %llu",
	            (unsigned long long)undo->d.records_encoded, (unsigned long long)undo->d.records_remembered);
}

/* The direct path ends at the first candidate that does not fit the budget, after it wrote 1 to 3 into part 0: the
   parts and the tally go back to part 0 alone and the selection ranks, taking 1 to 3 (ties to the lower number) and
   holding 4. The bytes are by construction those of the snapshot where 1 to 3 are the only candidates, all of
   which fit; the out struct and the counts are those of three records placed and one held, none written straight
   into a part; the rising pass found in the memo the four records the direct path had computed. */
static void direct_undo_at_budget(void)
{
	static undo_seen fit;
	static undo_seen undo;

	TEST_CHECK(undo_budget_run(false, &fit) && close_work());
	TEST_CHECK(fit.out.records == 3u && fit.out.held == 0u && fit.d.records_direct == 3u &&
	           fit.d.records_staged == 0u && fit.d.records_encoded == 3u);
	TEST_CHECK(undo_budget_run(true, &undo) && close_work());
	TEST_CHECK_(undo.len == fit.len && memcmp(undo.body, fit.body, fit.len) == 0, "bytes: %llu against %llu",
	            (unsigned long long)undo.len, (unsigned long long)fit.len);
	TEST_CHECK(undo.out.parts == 1u && undo.out.part_end[0] == fit.len && undo.out.part_end[1] == 0u);
	TEST_CHECK(undo.out.records == 3u && undo.out.held == 1u && undo.out.events == 0u && undo.out.base.v == 1u);
	undo_budget_counts(&undo, &fit);
}

/* The same with entity 1's "event" due at tick 2: the direct path counts it before the undo, which takes the count
   back, and the rank counts it once again; the bytes are those of the snapshot where 1 to 3 are the only
   candidates. */
static void direct_undo_with_an_event(void)
{
	static undo_seen fit;
	static undo_seen undo;

	g_undo_event = true;
	TEST_CHECK(undo_budget_run(false, &fit) && close_work());
	TEST_CHECK(fit.out.events == 1u && fit.d.events == 1u && fit.d.records_direct == 3u);
	TEST_CHECK(undo_budget_run(true, &undo) && close_work());
	g_undo_event = false;
	TEST_CHECK_(undo.len == fit.len && memcmp(undo.body, fit.body, fit.len) == 0, "bytes: %llu against %llu",
	            (unsigned long long)undo.len, (unsigned long long)fit.len);
	TEST_CHECK_(undo.out.events == 1u && undo.d.events == 1u && undo.d.events_lost == 0u, "events %llu, %llu",
	            (unsigned long long)undo.out.events, (unsigned long long)undo.d.events);
	TEST_CHECK(undo.out.records == 3u && undo.out.held == 1u && undo.d.records_direct == 0u);
}

#define PAST_STORE 128u
#define PAST_WORK 64u
#define PAST_HIGH 100u

/* Ticks 1 and 2 of entities 1 to 10 and PAST_HIGH; tick 2 changes 1 to 10. */
static void past_tick(uint64_t t)
{
	uint32_t e;

	CHECK_R(kpnp_tickstore_tick_begin(g->ts, kpnp_tick_of(t)), KPNP_OK);
	for (e = 1u; e <= PAST_HIGH; e += e < 10u ? 1u : PAST_HIGH - 10u) {
		memset(g->row, 0, sizeof g->row);
		g->row[0].v = (e <= 10u ? t : 1u) * 1000u + e;
		CHECK_R(kpnp_tickstore_tick_row(g->ts, kpnp_entity_of(e), g->cls[KC_ENTITY + 1u], g->row), KPNP_OK);
	}
	CHECK_R(kpnp_tickstore_tick_end(g->ts, true), KPNP_OK);
}

/* Snapshot 2 on snapshot 1 of entities 1 to 10, with 1 to 10 changed and entity PAST_HIGH seen from snapshot 2, by
   an encoder of work entries for work entity numbers (0: none). */
static bool undo_past_run(size_t work, undo_seen *u)
{
	kts_config c = {BUDGET, 1u, PAST_STORE, MAX_ENTITIES, 8192u, POOL};
	bool ok = kts_open_work(&g, &c, work);
	kpnp_snapenc_stats a;
	kpnp_snapenc_in in;
	uint64_t t;

	TEST_CHECK_(ok, "the fixture opens");
	memset(&a, 0, sizeof a);
	for (t = 1u; ok && t <= 2u; t++) {
		past_tick(t);
		in = kts_in(g, 0u, t, t - 1u);
		in.visible = g_vis;
		in.visible_count = visible_to(10u) + (t == 2u ? 1u : 0u);
		g_vis[10] = kpnp_entity_of(PAST_HIGH);
		a = stats();
		CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
	}
	if (ok) {
		seen_of(u, &a);
	}
	return ok;
}

/* Whether two out structs hold the same members, member by member (their padding is not compared). */
static bool same_out(const kpnp_snapenc_out *a, const kpnp_snapenc_out *b)
{
	size_t i;

	for (i = 0u; i < KPNP_MAX_PARTS_MAX; i++) {
		if (a->part_end[i] != b->part_end[i]) {
			return false;
		}
	}
	return a->parts == b->parts && a->base.v == b->base.v && a->tick.v == b->tick.v && a->records == b->records &&
	       a->held == b->held && a->events == b->events && a->fault.what == b->fault.what &&
	       a->fault.entity.v == b->fault.entity.v && a->fault.cls.v == b->fault.cls.v &&
	       a->fault.value == b->fault.value && a->fault.bytes == b->fault.bytes && a->fault.limit == b->fault.limit;
}

/* The walk meets an entity number past the work array after the direct path wrote entities 1 to 10: the parts and
   the tally go back to part 0 alone and the snapshot is made by the rule with no base. The bytes and the out struct
   are by construction those of the encoder with no work array, which takes that rule from the start; the counts
   are of eleven records placed, none written straight into a part or staged, one snapshot unranked; the walk of the
   rule with no base found in the memo the ten records the direct path had computed. */
static void direct_undo_past_work_array(void)
{
	static undo_seen none;
	static undo_seen past;

	TEST_CHECK(undo_past_run(0u, &none) && kts_close());
	TEST_CHECK(undo_past_run(PAST_WORK, &past) && kts_close());
	TEST_CHECK_(past.len == none.len && memcmp(past.body, none.body, none.len) == 0, "bytes: %llu against %llu",
	            (unsigned long long)past.len, (unsigned long long)none.len);
	TEST_CHECK(same_out(&past.out, &none.out));
	TEST_CHECK(past.out.records == 11u && past.out.held == 0u && past.out.base.v == 1u);
	TEST_CHECK_(past.d.records_written == 11u && past.d.bytes_copied == none.d.bytes_copied &&
	                past.d.records_direct == 0u && past.d.records_staged == 0u && past.d.unranked == 1u &&
	                none.d.unranked == 1u,
	            "written %llu, copied %llu against %llu, direct %llu, staged %llu, unranked %llu",
	            (unsigned long long)past.d.records_written, (unsigned long long)past.d.bytes_copied,
	            (unsigned long long)none.d.bytes_copied, (unsigned long long)past.d.records_direct,
	            (unsigned long long)past.d.records_staged, (unsigned long long)past.d.unranked);
	TEST_CHECK_(past.d.records_remembered == 10u && none.d.records_remembered == 0u &&
	                past.d.records_encoded == none.d.records_encoded,
	            "remembered %llu and %llu, encoded %llu and %llu", (unsigned long long)past.d.records_remembered,
	            (unsigned long long)none.d.records_remembered, (unsigned long long)past.d.records_encoded,
	            (unsigned long long)none.d.records_encoded);
}

/* records_direct: every record of a snapshot where every candidate fits, and none of one that ranks. */
static void records_direct_counted(void)
{
	kpnp_snapenc_stats a;

	g_room = 4000u;
	if (!open_work(MAX_ENTITIES, MAX_ENTITIES)) {
		TEST_CHECK(close_work());
		return;
	}
	first_two_ticks(20u);
	a = stats();
	CHECK_R(make_one(2u, 1u, 20u), KPNP_OK);
	TEST_CHECK_(g_out.records == 20u && g_out.held == 0u && stats().records_direct - a.records_direct == 20u &&
	                stats().records_staged == a.records_staged,
	            "records %llu, direct %llu", (unsigned long long)g_out.records,
	            (unsigned long long)(stats().records_direct - a.records_direct));
	tick(3u, 20u);
	g_room = 40u;
	a = stats();
	CHECK_R(make_one(3u, 2u, 20u), KPNP_OK);
	TEST_CHECK_(g_out.records != 0u && g_out.held != 0u && stats().records_direct == a.records_direct &&
	                stats().records_staged > a.records_staged,
	            "records %llu, held %llu", (unsigned long long)g_out.records, (unsigned long long)g_out.held);
	TEST_CHECK(close_work());
}

/* A parts struct for the limit's grid: the send figures, out, the current part at at with used credit and room
   behind it. */
static void limit_parts(kpnp_snapenc_parts *p, const kpnp_snapenc_room *send, kpnp_mspan out, size_t at,
                        uint64_t used)
{
	memset(p, 0, sizeof *p);
	p->send = *send;
	p->out = out;
	p->at = at;
	p->credit_used = used;
	p->room_used = used;
}

/* The lengths below kpnp_snapenc_parts_limit against those kpnp_snapenc_parts_affordable accepts, 0 to
   direct_max + 2: the count of lengths where they differ. */
static size_t limit_misses(const kpnp_snapenc_parts *p)
{
	size_t lim = kpnp_snapenc_parts_limit(p);
	size_t miss = 0u;
	size_t len;

	for (len = 0u; len <= p->send.direct_max + 2u; len++) {
		miss += (len < lim) != kpnp_snapenc_parts_affordable(p, len) ? 1u : 0u;
	}
	return miss;
}

/* The grid of limit_misses: every credit and room, out at each of outs, the part at 0 or 10, 0 or 150 used before
   it, direct_max 1, 130 and 1200. */
static size_t limit_grid(void)
{
	static const uint64_t credits[] = {0u, 13u, 14u, 15u, 16u, 17u, 100u, 142u, 143u, 144u, 145u, 146u, 1000u,
	                                   UINT64_C(1) << 40};
	static const uint64_t rooms[] = {0u, 31u, 32u, 33u, 100u, 160u, 161u, 2000u, UINT64_MAX};
	static const size_t outs[] = {0u, 1u, 50u, 127u, 128u, 129u, 300u, 20000u};
	static const size_t maxes[] = {1u, 130u, 1200u};
	static uint8_t out[20000];
	kpnp_snapenc_room send = {0u, 0u, 0u, HEADER, ENTRY};
	kpnp_snapenc_parts p;
	size_t miss = 0u;
	size_t c;
	size_t r;
	size_t k;

	for (c = 0u; c < sizeof credits / sizeof credits[0]; c++) {
		for (r = 0u; r < sizeof rooms / sizeof rooms[0]; r++) {
			for (k = 0u; k < sizeof outs / sizeof outs[0] * 4u * 3u; k++) {
				size_t o = outs[k / 12u];

				send.credit = credits[c];
				send.room = rooms[r];
				send.direct_max = maxes[k % 3u];
				limit_parts(&p, &send, kpnp_mspan_of(out, o), (k / 3u) % 2u != 0u && o >= 10u ? 10u : 0u,
				            (k / 6u) % 2u != 0u ? 150u : 0u);
				miss += limit_misses(&p);
			}
		}
	}
	return miss;
}

/* The per-part limit against kpnp_snapenc_parts_affordable, for every length: the grid of credit, room and out
   (each at the edges of the header, the entry and the framed length's varint), direct_max, where the part begins
   and what the parts before it used; the framed length's third varint byte; and the limit part 0 is given. */
static void part_limit_as_affordable(void)
{
	static uint8_t out[20000];
	kpnp_snapenc_room send = {0u, UINT64_MAX, 16390u, HEADER, ENTRY};
	kpnp_snapenc_parts p;
	size_t miss = limit_grid();
	size_t end[1];
	size_t need = 0u;
	uint64_t k;

	TEST_CHECK_(miss == 0u, "%llu lengths where the limit and affordable differ", (unsigned long long)miss);
	for (k = 0u; k <= 12u; k++) {
		send.credit = HEADER + 1u + 16378u + k; /* a length of 16383 or 16384 takes 2 or 3 varint bytes */
		limit_parts(&p, &send, kpnp_mspan_of(out, sizeof out), 0u, 0u);
		miss += limit_misses(&p);
	}
	TEST_CHECK_(miss == 0u, "%llu lengths at the third varint byte", (unsigned long long)miss);
	send.credit = 300u;
	send.direct_max = 1200u;
	limit_parts(&p, &send, kpnp_mspan_of(out, sizeof out), 0u, 0u);
	p.head.size = (uint32_t)sizeof p.head;
	p.head.level = kpnp_level_serial_of(3u);
	p.head.number = kpnp_snap_num_of(2u);
	p.head.base_back = kpnp_snap_num_of(1u);
	p.head.tick = kpnp_tick_of(2u);
	p.cap = 1u;
	p.part_end = end;
	CHECK_R(kpnp_snapenc_parts_open(&p, kpnp_span_of(NULL, 0u), kpnp_span_of(NULL, 0u), &need), KPNP_OK);
	TEST_CHECK_(p.lim == kpnp_snapenc_parts_limit(&p) && p.lim == 300u - HEADER - 3u + 1u, "part 0's limit %llu",
	            (unsigned long long)p.lim);
}

/* The head of a later part, kept once a snapshot when part 0 opens, is the head the codec writes for part 1 (pf 2,
   no "input"), over heads whose numbers take one to five varint bytes; kpnp_snapenc_parts_alone adds the entity's
   varint and the record to it. */
static void alone_head_of_a_later_part(void)
{
	static const uint64_t v[] = {1u, 127u, 128u, 16384u, UINT64_C(1) << 28};
	uint8_t out[512];
	uint8_t head[64];
	size_t end[4];
	size_t i;

	for (i = 0u; i < sizeof v / sizeof v[0]; i++) {
		kpnp_snapenc_parts p;
		kpnp_body_writer w;
		size_t need = 0u;

		memset(&p, 0, sizeof p);
		p.head.size = (uint32_t)sizeof p.head;
		p.head.level = kpnp_level_serial_of(v[i]);
		p.head.number = kpnp_snap_num_of(v[i] + 1u);
		p.head.base_back = kpnp_snap_num_of(v[sizeof v / sizeof v[0] - 1u - i]);
		p.head.tick = kpnp_tick_of(v[i] * 3u);
		p.head.input = kpnp_cmd_num_of(v[i]);
		p.send.credit = UINT64_MAX;
		p.send.room = UINT64_MAX;
		p.send.direct_max = sizeof out;
		p.out = kpnp_mspan_of(out, sizeof out);
		p.cap = 4u;
		p.part_end = end;
		CHECK_R(kpnp_snapenc_parts_open(&p, kpnp_span_of(NULL, 0u), kpnp_span_of(NULL, 0u), &need), KPNP_OK);
		memset(&w, 0, sizeof w);
		w.size = (uint32_t)sizeof w;
		CHECK_R(kpnp_body_writer_init(&w, kpnp_mspan_of(head, sizeof head)), KPNP_OK);
		p.head.pf = 2u;
		p.head.input = kpnp_cmd_num_of(0u);
		CHECK_R(kpnp_snap_write_head(&w, &p.head), KPNP_OK);
		TEST_CHECK_(p.alone_head == w.len, "head %llu: kept %llu, written %llu", (unsigned long long)v[i],
		            (unsigned long long)p.alone_head, (unsigned long long)w.len);
		TEST_CHECK(kpnp_snapenc_parts_alone(&p, kpnp_entity_of(200u), 7u) == w.len + 2u + 7u);
	}
}

/* Bodies of a ranked chain for the second codec. */
static void dump_ranked_chain(void)
{
	FILE *dump;
	uint64_t n;

	g_room = 40u;
	if (!open_work(MAX_ENTITIES, MAX_ENTITIES)) {
		TEST_CHECK(close_work());
		return;
	}
	dump = kts_dump_open(g, "parts-ranked");
	for (n = 1u; n <= 12u; n++) {
		kpnp_snapenc_in in;

		kts_tick_ev(g, n, 20u, n * 1000u, (uint32_t)(n % 20u + 1u), n);
		in = in_for(n, n > 3u ? n - 3u : 0u, n % 5u == 0u ? 15u : 20u);
		CHECK_R(make_in(&in), KPNP_OK);
		kts_dump_snap(g, dump, &in, &g_out, map_of(n));
	}
	TEST_CHECK(stats().unranked == 0u && stats().held != 0u);
	if (dump != NULL) {
		fclose(dump);
	}
	TEST_CHECK(close_work());
}

TEST_LIST = {
	{"ties_by_number", ties_by_number},
	{"oldest_first", oldest_first},
	{"event_and_protected_before_older", event_and_protected_before_older},
	{"due_event_not_taken_lost", due_event_not_taken_lost},
	{"removals_ranked", removals_ranked},
	{"mtu_and_max_parts", mtu_and_max_parts},
	{"bound_and_step_back", bound_and_step_back},
	{"onset_room_shrinks", onset_room_shrinks},
	{"event_displaces_without_alternation", event_displaces_without_alternation},
	{"stops_while_released", stops_while_released},
	{"stops_while_waiting", stops_while_waiting},
	{"dropped_while_protected_stops", dropped_while_protected_stops},
	{"dropped_as_room_shrinks_stops", dropped_as_room_shrinks_stops},
	{"stops_before_many_events", stops_before_many_events},
	{"pauses_do_not_starve", pauses_do_not_starve},
	{"all_fit_bytes_as_without", all_fit_bytes_as_without},
	{"fallbacks_counted", fallbacks_counted},
	{"ages_reset_and_fault", ages_reset_and_fault},
	{"entities_8192", entities_8192},
	{"oversized_closes_when_reached", oversized_closes_when_reached},
	{"late_class_held_as_the_base", late_class_held_as_the_base},
	{"runs_survive_eviction", runs_survive_eviction},
	{"selection", selection},
	{"selection_with_removals_owed", selection_with_removals_owed},
	{"selection_releases_owed", selection_releases_owed},
	{"held_only_where_removal_fails", held_only_where_removal_fails},
	{"reserve_net_zero", reserve_net_zero},
	{"ages_written", ages_written},
	{"budget_of_parts", budget_of_parts},
	{"direct_undo_at_budget", direct_undo_at_budget},
	{"direct_undo_with_an_event", direct_undo_with_an_event},
	{"direct_undo_past_work_array", direct_undo_past_work_array},
	{"records_direct_counted", records_direct_counted},
	{"part_limit_as_affordable", part_limit_as_affordable},
	{"alone_head_of_a_later_part", alone_head_of_a_later_part},
	{"dump_ranked_chain", dump_ranked_chain},
	{NULL, NULL}
};
