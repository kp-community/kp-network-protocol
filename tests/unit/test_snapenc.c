/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.snapenc: the snapshot encoder (sm/kpnp_snapenc.h) on a classic level (RFC 14.3) and on rows of the tests' own.
   Every snapshot is applied by the reference model (written from the RFC alone) over the map of its base and
   compared with what the client is to be shown; snapshots without a base are read back with the library's reader
   too. Records for created, changed, class-changed and removed entities; "event" carried when due and not after
   (16); a base beyond the history or not kept unused (8.3); a snapshot of a world at max_parts 255 with little
   room cut from the highest entity numbers, without a fault (8.4); the faults that close the connection, each
   naming what and how many bytes (7.6, 8.4); visible out of order refused with nothing kept; a class not
   acknowledged left out; an unchanged entity costing no field decode. Hold-back with a base ranked: the highest
   numbers wait when every candidate is of age 0, and they age (unit.snapenc_parts tests the rest). The memory of
   hold-back with a base: the ages' bytes, the work array and the staging buffer counted and taken. The fixture's
   baselines answered through start_of and dumped. Fresh fields (8.2): left out of a record from the base, with the
   bytes of one, carried from zero, from a baseline and after a class change, the two starts of one row pair
   remembered apart, a player class's, one whose change alone is held after a ranked snapshot's cut, one back in
   view before its removal is acknowledged, and the world's chain with old_origin fresh. The counts of baselines and
   lost events are 0 in every case here but the fresh field's baseline. The bodies of the world's snapshots are
   dumped for the second codec (xcodec.repl). */

#include <stdio.h>
#include <string.h>

#include "acutest.h"
#include "codec/kpnp_rowpack.h"
#include "kpnp/codec/payload.h"
#include "kpnp_test_arena.h"
#include "kpnp_test_result.h"
#include "kpnp_test_snapenc.h"
#include "sm/kpnp_snapenc_impl.h"

#define BUDGET ((size_t)32 << 20)
#define MAX_ENTITIES 1024u
#define POOL ((size_t)1 << 20)

static kts *g;
static kpnp_snapenc_out g_out;
static kpnp_entity g_vis[MAX_ENTITIES];

/* The fixture with the classic classes declared with the options opts (KC_OPT_*). */
static bool open_with_opts(size_t clients, size_t slots, size_t pool, uint32_t opts)
{
	kts_config c = {BUDGET, clients, MAX_ENTITIES, MAX_ENTITIES, slots, pool};
	bool ok = kts_open_opts(&g, &c, 0u, opts);

	TEST_CHECK_(ok, "the fixture opens");
	return ok;
}

static bool open_with(size_t clients, size_t slots, size_t pool)
{
	return open_with_opts(clients, slots, pool, 0u);
}

/* The fixture with a work entry for each entity number: a snapshot with a base ranks what it holds back. */
static bool open_ranked(void)
{
	kts_config c = {BUDGET, 1u, MAX_ENTITIES, MAX_ENTITIES, 8192u, POOL};
	bool ok = kts_open_work(&g, &c, MAX_ENTITIES);

	TEST_CHECK_(ok, "the fixture opens");
	return ok;
}

/* The fixture closed, once the counts no case here moves are seen to be 0: no record started from a baseline, no
   baseline fetched, no event lost. Without a work array (open_with) every snapshot with a base is made by the rule
   with no base and counted in unranked; unit.snapenc_parts tests the ranked ones beyond the cases here. */
static bool close_fixture(void)
{
	kpnp_snapenc_stats st;

	memset(&st, 0, sizeof st);
	if (g != NULL && g->enc != NULL) {
		kpnp_snapenc_stats_get(g->enc, &st);
	}
	TEST_CHECK_(st.from_baseline == 0u && st.baseline_rows == 0u && st.events_lost == 0u,
	            "from_baseline %llu, baseline_rows %llu, events_lost %llu", (unsigned long long)st.from_baseline,
	            (unsigned long long)st.baseline_rows, (unsigned long long)st.events_lost);
	return kts_close();
}

static bool open_fixture(size_t clients)
{
	return open_with(clients, 8192u, POOL);
}

static kref_map *map_new(void)
{
	return kref_map_create(MAX_ENTITIES, KC_MAX_FIELDS, (size_t)MAX_ENTITIES * 2u * GS_BYTES_CAP + 4096u);
}

/* Entities 1 to n as visible. */
static size_t visible_to(size_t n)
{
	size_t e;

	for (e = 1u; e <= n; e++) {
		g_vis[e - 1u] = kpnp_entity_of((uint32_t)e);
	}
	return n;
}

static void visible_set(kpnp_snapenc_in *in, size_t n)
{
	in->visible = g_vis;
	in->visible_count = visible_to(n);
}

/* The frame (field 0) the map holds for e, or UINT64_MAX when it does not hold e. */
static uint64_t frame_in(const kref_map *m, uint32_t e)
{
	const kref_val *v = kref_map_get(m, e, 0u);

	return v != NULL ? v->v : UINT64_MAX;
}

/* The records of a snapshot with no base, read with the library's reader: every part, the player once. */
static size_t read_back(const kpnp_snapenc_out *o)
{
	size_t at = 0u;
	size_t records = 0u;
	size_t i;

	for (i = 0u; i < o->parts; i++) {
		kpnp_body_iter it;
		kpnp_snap_head h;
		kpnp_record rec;
		kpnp_wval row[KC_MAX_FIELDS];
		kpnp_result r;

		memset(&it, 0, sizeof it);
		it.size = (uint32_t)sizeof it;
		memset(&h, 0, sizeof h);
		h.size = (uint32_t)sizeof h;
		memset(&rec, 0, sizeof rec);
		rec.size = (uint32_t)sizeof rec;
		CHECK_R(kpnp_snap_begin(&it, &h, kpnp_span_of(g->out + at, o->part_end[i] - at), KPNP_MAX_PARTS_MAX),
		        KPNP_OK);
		TEST_CHECK(h.pf >> 1 == i && (h.pf & 1u) == (i + 1u == o->parts ? 1u : 0u) && h.base_back.v == 0u);
		if (i == 0u) {
			CHECK_R(kpnp_snap_player(&it, &g->ctx, &h, &rec, row), KPNP_OK);
		}
		while ((r = kpnp_snap_next(&it, &g->ctx, &rec, row)) == KPNP_OK) {
			records++;
		}
		CHECK_R(r, KPNP_EMPTY);
		at = o->part_end[i];
	}
	return records;
}

static void create_refusals(void)
{
	kpnp_snapenc_config c;
	kpnp_snapenc *enc = NULL;

	memset(&c, 0, sizeof c);
	c.slots = 16u;
	TEST_CHECK(kpnp_snapenc_bytes(&c) != 0u);
	c.slots = 24u;
	TEST_CHECK(kpnp_snapenc_bytes(&c) == 0u);
	c.slots = 8u;
	TEST_CHECK(kpnp_snapenc_bytes(&c) == 0u);
	CHECK_R(kpnp_snapenc_create(NULL, &c, &enc), KPNP_E_INVALID);
	TEST_CHECK(kpnp_snapenc_bytes(NULL) == 0u);
	if (!open_fixture(1u)) {
		TEST_CHECK(close_fixture());
		return;
	}
	CHECK_R(kpnp_snapenc_make(g->enc, g->ts, NULL, &g_out), KPNP_E_INVALID);
	{
		kpnp_snapenc_in in = kts_in(g, 0u, 1u, 0u);

		CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_E_STATE); /* no tick yet */
		in.number = kpnp_snap_num_of(0u);
		CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_E_INVALID);
	}
	TEST_CHECK(close_fixture());
}

/* What client 0 is to be shown of the world (kc_client_wire), with the fresh fields of a snapshot on base_num (0:
   none), whose map is base, as kts_fresh_want gives them; KREF_ROOM when want has no room for them. */
static kref_result client_wants(const kc_world *w, uint64_t base_num, const kref_map *base, kref_map *want)
{
	kref_result r = kc_client_wire(w, &g->profile, 0u, want);

	if (r == KREF_OK && !kts_fresh_want(g, base_num != 0u ? base : NULL, want)) {
		return KREF_ROOM;
	}
	return r;
}

/* A world's snapshots for client 0 over 30 ticks, each against the one before (acknowledged at once) or, every
   seventh, with no base; each applied by the reference model and compared with what the client is shown (with the
   options opts, a fresh field as kts_fresh_want gives it). */
static void world_chain_opts(const char *name, size_t slots, size_t pool, uint32_t opts)
{
	kc_world_config wc = {0x5EED0402u, 4u, 160u, 60u, 512u, {0}};
	kc_world *w = NULL;
	kref_map *want = NULL;
	kref_map *have[2] = {NULL, NULL};
	FILE *dump = NULL;
	unsigned step;

	if (!open_with_opts(4u, slots, pool, opts)) {
		TEST_CHECK(close_fixture());
		return;
	}
	w = kc_world_create(&wc);
	want = map_new();
	have[0] = map_new();
	have[1] = map_new();
	TEST_ASSERT(w != NULL && want != NULL && have[0] != NULL && have[1] != NULL);
	dump = name != NULL ? kts_dump_open(g, name) : NULL;
	for (step = 1u; step <= 30u; step++) {
		kref_map *now = have[step & 1u];
		kref_map *before = have[(step + 1u) & 1u];
		kpnp_snapenc_in in = kts_in(g, 0u, step, step % 7u == 0u ? 0u : step - 1u);
		char why[256];

		kc_world_step(w);
		kts_world_tick(g, w);
		kts_world_view(g, w, 0u, &in);
		in.has_last = step > 1u;
		in.last_tick = kpnp_tick_of(w->tick);
		CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
		TEST_CHECK(g_out.base.v == (step == 1u || step % 7u == 0u ? 0u : step - 1u));
		TEST_ASSERT(kts_apply(g, &g_out, g_out.base.v != 0u ? before : NULL, now) == KREF_OK);
		TEST_ASSERT(client_wants(w, g_out.base.v, before, want) == KREF_OK);
		TEST_CHECK_(kref_map_equal(g->model, want, now, why, sizeof why), "snapshot %u: %s", step, why);
		TEST_CHECK(g_out.held == 0u && g_out.parts >= 1u);
		if (g_out.base.v == 0u) {
			TEST_CHECK(read_back(&g_out) == g_out.records);
		}
		kts_dump_snap(g, dump, &in, &g_out, now);
	}
	TEST_CHECK_(w->counts.events != 0u && w->counts.removals != 0u && w->counts.births != 0u,
	            "the world created, removed and gave events");
	{
		kpnp_snapenc_stats st;

		kpnp_snapenc_stats_get(g->enc, &st);
		TEST_CHECK_(slots > KPNP_SNAPENC_SLOTS_MIN || st.not_remembered != 0u, "the memo was full");
	}
	if (dump != NULL) {
		fclose(dump);
	}
	kref_map_destroy(have[0]);
	kref_map_destroy(have[1]);
	kref_map_destroy(want);
	kc_world_destroy(w);
	TEST_CHECK(close_fixture());
}

static void world_chain_matches_the_reference(void)
{
	world_chain_opts("world-chain", 8192u, POOL, 0u);
}

/* The same with a memo of 16 slots and 64 bytes: records are computed again, and the maps are the same. */
static void world_chain_with_a_full_memo(void)
{
	world_chain_opts(NULL, KPNP_SNAPENC_SLOTS_MIN, 64u, 0u);
}

/* Created, changed, unchanged, class-changed and removed entities against a base, applied by the reference model. */
static void record_cases_against_the_base(void)
{
	kref_map *m[2] = {map_new(), map_new()};
	kpnp_snapenc_in in;

	TEST_ASSERT(m[0] != NULL && m[1] != NULL);
	if (!open_fixture(1u)) {
		TEST_CHECK(close_fixture());
		return;
	}
	kts_tick(g, 1u, g->cls[KC_ENTITY + 1u], 6u, 100u);
	in = kts_in(g, 0u, 1u, 0u);
	visible_set(&in, 5u); /* 1 to 5 */
	CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
	TEST_CHECK(g_out.records == 5u && g_out.base.v == 0u);
	TEST_ASSERT(kts_apply(g, &g_out, NULL, m[0]) == KREF_OK);
	/* tick 2: 1 to 3 as entity2 (class changed) with new frames, 4 and 5 unchanged frames as kp.entity, 6 shown */
	CHECK_R(kpnp_tickstore_tick_begin(g->ts, kpnp_tick_of(2u)), KPNP_OK);
	{
		uint32_t e;

		for (e = 1u; e <= 6u; e++) {
			const kpnp_class *c = g->cls[e <= 2u ? KTS_CLASS_ENTITY2 : KC_ENTITY + 1u];

			g->row[0].v = e == 3u ? 900u : 100u + e;
			CHECK_R(kpnp_tickstore_tick_row(g->ts, kpnp_entity_of(e), c, g->row), KPNP_OK);
		}
	}
	CHECK_R(kpnp_tickstore_tick_end(g->ts, true), KPNP_OK);
	in = kts_in(g, 0u, 2u, 1u);
	g_vis[0] = kpnp_entity_of(1u);
	g_vis[1] = kpnp_entity_of(2u);
	g_vis[2] = kpnp_entity_of(3u);
	g_vis[3] = kpnp_entity_of(5u);
	g_vis[4] = kpnp_entity_of(6u);
	in.visible = g_vis;
	in.visible_count = 5u; /* 4 is no longer seen: removed */
	CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
	TEST_CHECK(g_out.base.v == 1u);
	TEST_CHECK_(g_out.records == 5u, "records %llu: 1, 2 (class), 3 (changed), 4 (removed), 6 (new)",
	            (unsigned long long)g_out.records);
	TEST_ASSERT(kts_apply(g, &g_out, m[0], m[1]) == KREF_OK);
	TEST_CHECK(m[1]->cls[1] == KTS_CLASS_ENTITY2 && m[1]->cls[2] == KTS_CLASS_ENTITY2 && m[1]->cls[3] == 1u);
	TEST_CHECK(frame_in(m[1], 3u) == 900u && frame_in(m[1], 5u) == 105u && frame_in(m[1], 6u) == 106u);
	TEST_CHECK(!m[1]->held[4] && frame_in(m[1], 1u) == 101u);
	kref_map_destroy(m[0]);
	kref_map_destroy(m[1]);
	TEST_CHECK(close_fixture());
}

/* 16: an event given after the client's snapshot before is carried, the newest of them, once; one given at or
   before it is not; an unchanged entity gets a record for it alone. */
static void event_due_and_not(void)
{
	kref_map *m[2] = {map_new(), map_new()};
	size_t ev_ix;
	kpnp_snapenc_in in;

	TEST_ASSERT(m[0] != NULL && m[1] != NULL);
	if (!open_fixture(1u)) {
		TEST_CHECK(close_fixture());
		return;
	}
	ev_ix = kpnp_rowpack_kept_out(g->cls[KC_ENTITY + 1u]);
	TEST_ASSERT(ev_ix != KPNP_ROWPACK_NONE);
	kts_tick_ev(g, 1u, 4u, 0u, 2u, 7u); /* entity 2: event 7 at tick 1 */
	in = kts_in(g, 0u, 1u, 0u);
	visible_set(&in, 4u);
	CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
	TEST_CHECK(g_out.events == 1u);
	TEST_ASSERT(kts_apply(g, &g_out, NULL, m[0]) == KREF_OK);
	TEST_CHECK(kref_map_get(m[0], 2u, (uint32_t)ev_ix)->v == 7u);
	kts_tick_ev(g, 2u, 4u, 0u, 3u, 5u); /* entity 3: event 5 at tick 2 */
	kts_tick_ev(g, 3u, 4u, 0u, 3u, 6u); /* entity 3: event 6 at tick 3, the newest */
	in = kts_in(g, 0u, 2u, 1u);
	visible_set(&in, 4u);
	in.has_last = true;
	in.last_tick = kpnp_tick_of(1u);
	CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
	TEST_CHECK_(g_out.records == 1u && g_out.events == 1u, "one record: entity 3's event");
	TEST_ASSERT(kts_apply(g, &g_out, m[0], m[1]) == KREF_OK);
	TEST_CHECK(kref_map_get(m[1], 3u, (uint32_t)ev_ix)->v == 6u);
	TEST_CHECK(kref_map_get(m[1], 2u, (uint32_t)ev_ix)->v == 0u); /* not state: zero without a record */
	in = kts_in(g, 0u, 3u, 2u);
	visible_set(&in, 4u);
	in.has_last = true;
	in.last_tick = kpnp_tick_of(3u);
	CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
	TEST_CHECK_(g_out.records == 0u && g_out.events == 0u, "nothing is due after tick 3");
	kref_map_destroy(m[0]);
	kref_map_destroy(m[1]);
	TEST_CHECK(close_fixture());
}

/* An unchanged entity: a reference compared, or a pair of rows compared once a tick for every client, never a
   field decoded; a record computed once a tick for every client with the same base row. */
static void unchanged_costs_no_decode(void)
{
	kpnp_snapenc_stats s0;
	kpnp_snapenc_stats s1;
	kpnp_tickstore_stats t0;
	kpnp_tickstore_stats t1;
	kpnp_snapenc_in in;
	size_t player = 0u;
	size_t c;

	if (!open_fixture(3u)) {
		TEST_CHECK(close_fixture());
		return;
	}
	kts_tick(g, 1u, g->cls[KC_ENTITY + 1u], 20u, 0u);
	for (c = 0u; c < 3u; c++) {
		in = kts_in(g, c, 1u, 0u);
		visible_set(&in, 20u);
		CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
	}
	/* a second snapshot of the same tick: the base holds the newest rows themselves */
	kpnp_tickstore_stats_get(g->ts, &t0);
	kpnp_snapenc_stats_get(g->enc, &s0);
	in = kts_in(g, 0u, 2u, 1u);
	visible_set(&in, 20u);
	CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
	kpnp_tickstore_stats_get(g->ts, &t1);
	kpnp_snapenc_stats_get(g->enc, &s1);
	CHECK_R(kpnp_rowpack_size(g->cls[KC_PLAYER + 1u], g->player, &player), KPNP_OK);
	TEST_CHECK_(g_out.records == 0u && t1.bytes_compared - t0.bytes_compared == player &&
	            s1.rows_unpacked == s0.rows_unpacked, "the player's row alone is compared");
	/* tick 2 with the same values in new rows, and entity 5 changed: three clients against the same base tick */
	kts_tick(g, 2u, g->cls[KC_ENTITY + 1u], 20u, 0u);
	CHECK_R(kpnp_tickstore_tick_begin(g->ts, kpnp_tick_of(3u)), KPNP_OK);
	{
		uint32_t e;

		for (e = 1u; e <= 20u; e++) {
			g->row[0].v = e == 5u ? 555u : e;
			CHECK_R(kpnp_tickstore_tick_row(g->ts, kpnp_entity_of(e), g->cls[KC_ENTITY + 1u], g->row), KPNP_OK);
		}
	}
	CHECK_R(kpnp_tickstore_tick_end(g->ts, true), KPNP_OK);
	kpnp_tickstore_stats_get(g->ts, &t0);
	kpnp_snapenc_stats_get(g->enc, &s0);
	for (c = 1u; c < 3u; c++) {
		in = kts_in(g, c, 2u, 1u);
		visible_set(&in, 20u);
		CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
		TEST_CHECK(g_out.records == 1u && g_out.base.v == 1u);
		if (c == 1u) {
			kpnp_tickstore_stats_get(g->ts, &t1);
			kpnp_snapenc_stats_get(g->enc, &s1);
		}
	}
	TEST_CHECK_(s1.rows_unpacked - s0.rows_unpacked == 2u, "one changed entity, its two rows");
	kpnp_snapenc_stats_get(g->enc, &s0);
	TEST_CHECK_(s0.rows_unpacked == s1.rows_unpacked && s0.records_encoded == s1.records_encoded,
	            "the second client decodes nothing");
	kpnp_tickstore_stats_get(g->ts, &t0);
	TEST_CHECK_(t0.bytes_compared - t1.bytes_compared == player, "and compares no bytes but its player's");
	TEST_CHECK(close_fixture());
}

/* 8.3: an acknowledged snapshot more than "history" below, or one the store does not keep, is no base. */
static void base_beyond_history_unused(void)
{
	kpnp_snapenc_in in;
	uint64_t n;

	if (!open_fixture(1u)) {
		TEST_CHECK(close_fixture());
		return;
	}
	for (n = 1u; n <= 4u; n++) {
		kts_tick(g, n, g->cls[KC_ENTITY + 1u], 3u, n);
		in = kts_in(g, 0u, n, 0u);
		visible_set(&in, 3u);
		CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
	}
	in = kts_in(g, 0u, 5u, 2u);
	visible_set(&in, 3u);
	in.history = 2u;
	CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
	TEST_CHECK_(g_out.base.v == 0u && g_out.records == 3u, "5 - 2 is above history 2");
	in = kts_in(g, 0u, 6u, 4u);
	visible_set(&in, 3u);
	in.history = 2u;
	CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
	TEST_CHECK(g_out.base.v == 4u);
	CHECK_R(kpnp_tickstore_drop_below(g->ts, 0u, kpnp_snap_num_of(6u)), KPNP_OK);
	in = kts_in(g, 0u, 7u, 4u);
	visible_set(&in, 3u);
	CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
	TEST_CHECK_(g_out.base.v == 0u, "snapshot 4 is no longer kept");
	TEST_CHECK(close_fixture());
}

/* 8.4: a snapshot with no base of a world of 600 entities, at max_parts 255 and room for two parts: fewer
   parts, the highest numbers left out, no fault, and the same entities each time. */
static void no_base_max_parts_little_room(void)
{
	kpnp_snapenc_in in;
	kref_map *m = map_new();
	kref_map *m3 = map_new();
	size_t first_held = 0u;
	unsigned pass;

	TEST_ASSERT(m != NULL);
	if (!open_fixture(1u)) {
		TEST_CHECK(close_fixture());
		return;
	}
	for (pass = 1u; pass <= 2u; pass++) {
		uint32_t e;
		size_t shown = 0u;

		kts_tick(g, pass, g->cls[KC_ENTITY + 1u], 600u, pass * 1000u);
		in = kts_in(g, 0u, pass, 0u);
		visible_set(&in, 600u);
		in.send.room = 2u * (1200u + 32u);
		CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
		TEST_CHECK_(g_out.parts >= 1u && g_out.parts <= 2u && g_out.held != 0u && g_out.fault.what == 0u,
		            "parts %llu, held %llu", (unsigned long long)g_out.parts, (unsigned long long)g_out.held);
		TEST_CHECK(g_out.records + g_out.held == 600u);
		TEST_ASSERT(kts_apply(g, &g_out, NULL, m) == KREF_OK);
		for (e = 1u; e <= 600u; e++) {
			shown += m->held[e] ? 1u : 0u;
			TEST_CHECK_(m->held[e] == (e <= g_out.records), "entity %u", (unsigned)e);
		}
		TEST_CHECK(shown == g_out.records && read_back(&g_out) == g_out.records);
		TEST_CHECK(pass == 1u || first_held == g_out.held);
		first_held = g_out.held;
	}
	/* the next snapshot, on the truncated one as its base and with room, creates the entities left out */
	in = kts_in(g, 0u, 3u, 2u);
	visible_set(&in, 600u);
	CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
	TEST_CHECK(g_out.base.v == 2u && g_out.records == first_held && g_out.held == 0u);
	TEST_ASSERT(m3 != NULL && kts_apply(g, &g_out, m, m3) == KREF_OK);
	{
		uint32_t e;
		size_t shown = 0u;

		for (e = 1u; e <= 600u; e++) {
			shown += m3->held[e] && frame_in(m3, e) == 2000u + e ? 1u : 0u;
		}
		TEST_CHECK(shown == 600u);
	}
	kref_map_destroy(m3);
	kref_map_destroy(m);
	TEST_CHECK(close_fixture());
}

/* The ref the snapshot holds for e, or none. */
static kpnp_tickstore_ref ref_in(uint64_t n, uint32_t e)
{
	kpnp_tickstore_snap s;
	size_t i;

	if (kpnp_tickstore_get(g->ts, 0u, kpnp_snap_num_of(n), &s) == KPNP_OK) {
		for (i = 0u; i < s.count; i++) {
			if (s.entries[i].e.v == e) {
				return s.entries[i].ref;
			}
		}
	}
	return (kpnp_tickstore_ref){0u};
}

/* 1 to 37, 39 and 40 as visible: 38 is no longer seen. */
static void visible_without_38(kpnp_snapenc_in *in)
{
	visible_set(in, 40u);
	g_vis[37] = kpnp_entity_of(39u);
	g_vis[38] = kpnp_entity_of(40u);
	in->visible_count = 39u;
}

/* Tick 2: 1 to 30 and 39 changed, 37 of another class, the rest as tick 1 (frame 100 + e). */
static void hold_back_tick(void)
{
	uint32_t e;

	CHECK_R(kpnp_tickstore_tick_begin(g->ts, kpnp_tick_of(2u)), KPNP_OK);
	for (e = 1u; e <= 40u; e++) {
		const kpnp_class *c = g->cls[e == 37u ? KTS_CLASS_ENTITY2 : KC_ENTITY + 1u];

		g->row[0].v = e <= 30u ? 500u + e : (e == 39u ? 900u : 100u + e);
		CHECK_R(kpnp_tickstore_tick_row(g->ts, kpnp_entity_of(e), c, g->row), KPNP_OK);
	}
	CHECK_R(kpnp_tickstore_tick_end(g->ts, true), KPNP_OK);
}

/* The age the client's block holds for e (hold-back with a base). */
static unsigned age_of(uint32_t e)
{
	const uint16_t *ages = (const uint16_t *)kpnp_tickstore_client_block(g->ts, 0u);

	return ages != NULL ? ages[e] : 0xFFFFFFFFu;
}

/* 37 to 40, held back once, have waited 1; 1, sent, is in a run of 1. */
static bool held_aged(void)
{
	uint32_t e;

	for (e = 37u; e <= 40u; e++) {
		if (age_of(e) != 1u) {
			return false;
		}
	}
	return age_of(1u) == 0x8001u;
}

/* 8.4: a snapshot with a base limited by room (or by credit), ranked, holds back a changed, a removed, a created and
   a class-changed entity (every candidate of age 0: the highest numbers wait): the client keeps what the base holds,
   and so does the store, and they age; the next snapshot sends them. */
static void hold_back_case(bool by_credit)
{
	kref_map *m[3] = {map_new(), map_new(), map_new()};
	kpnp_snapenc_in in;

	TEST_CHECK(m[0] != NULL && m[1] != NULL && m[2] != NULL);
	if (m[0] == NULL || m[1] == NULL || m[2] == NULL) {
		kref_map_destroy(m[0]);
		kref_map_destroy(m[1]);
		kref_map_destroy(m[2]);
		return;
	}
	if (!open_ranked()) {
		TEST_CHECK(close_fixture());
		return;
	}
	kts_tick(g, 1u, g->cls[KC_ENTITY + 1u], 40u, 100u);
	in = kts_in(g, 0u, 1u, 0u);
	visible_set(&in, 39u); /* 40 is not seen yet */
	CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
	TEST_ASSERT(kts_apply(g, &g_out, NULL, m[0]) == KREF_OK);
	hold_back_tick();
	in = kts_in(g, 0u, 2u, 1u);
	visible_without_38(&in);
	if (by_credit) {
		in.send.credit = 14u + 2u + 50u;
	} else {
		in.send.room = 32u + 50u;
	}
	CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
	TEST_CHECK_(g_out.base.v == 1u && g_out.parts == 1u && g_out.records != 0u && g_out.records < 30u &&
	                    g_out.held != 0u,
	            "records %llu, held %llu", (unsigned long long)g_out.records, (unsigned long long)g_out.held);
	TEST_ASSERT(kts_apply(g, &g_out, m[0], m[1]) == KREF_OK);
	TEST_CHECK(m[1]->cls[37] == 1u && frame_in(m[1], 37u) == 137u); /* the class change held */
	TEST_CHECK(frame_in(m[1], 38u) == 138u);                          /* the removal held */
	TEST_CHECK(frame_in(m[1], 39u) == 139u);                          /* the change held */
	TEST_CHECK(!m[1]->held[40]);                                       /* the creation held */
	TEST_CHECK(frame_in(m[1], 1u) == 501u && frame_in(m[1], 30u) == 130u);
	TEST_CHECK(kpnp_tickstore_ref_eq(ref_in(2u, 37u), ref_in(1u, 37u)) && ref_in(2u, 37u).h != 0u);
	TEST_CHECK(kpnp_tickstore_ref_eq(ref_in(2u, 38u), ref_in(1u, 38u)) && ref_in(2u, 40u).h == 0u);
	TEST_CHECK_(held_aged(), "the held entities aged, those sent not");
	in = kts_in(g, 0u, 3u, 2u);
	visible_without_38(&in);
	CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
	TEST_CHECK(g_out.base.v == 2u && g_out.held == 0u);
	TEST_CHECK_(age_of(37u) + age_of(40u) == 2u * 0x8001u, "a run begins once sent");
	TEST_ASSERT(kts_apply(g, &g_out, m[1], m[2]) == KREF_OK);
	TEST_CHECK(m[2]->cls[37] == KTS_CLASS_ENTITY2 && !m[2]->held[38] && frame_in(m[2], 39u) == 900u);
	TEST_CHECK(frame_in(m[2], 40u) == 140u && frame_in(m[2], 30u) == 530u);
	kref_map_destroy(m[0]);
	kref_map_destroy(m[1]);
	kref_map_destroy(m[2]);
	TEST_CHECK(close_fixture());
}

/* A changed entity whose record is not remembered: its two rows are compared once, by the note, and not again when
   the record is computed. */
static void changed_rows_are_compared_once(void)
{
	enum { COUNT = 30 };
	kref_map *m[2] = {map_new(), map_new()};
	kpnp_snapenc_stats s0;
	kpnp_snapenc_stats s1;
	kpnp_tickstore_stats t0;
	kpnp_tickstore_stats t1;
	kpnp_tickstore_row base_row;
	kpnp_tickstore_row new_row;
	kpnp_tickstore_ref nref;
	kpnp_snapenc_in in;
	size_t player = 0u;
	uint32_t e;

	TEST_ASSERT(m[0] != NULL && m[1] != NULL);
	if (!open_ranked()) {
		kref_map_destroy(m[0]);
		kref_map_destroy(m[1]);
		TEST_CHECK(close_fixture());
		return;
	}
	kts_tick(g, 1u, g->cls[KC_ENTITY + 1u], COUNT, 1000u);
	in = kts_in(g, 0u, 1u, 0u);
	visible_set(&in, COUNT);
	CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
	TEST_ASSERT(kts_apply(g, &g_out, NULL, m[0]) == KREF_OK);
	kts_tick(g, 2u, g->cls[KC_ENTITY + 1u], COUNT, 2000u); /* every row changes, to as many bytes */
	CHECK_R(kpnp_tickstore_row_get(g->ts, ref_in(1u, COUNT), &base_row), KPNP_OK);
	CHECK_R(kpnp_tickstore_row_of(g->ts, kpnp_entity_of(COUNT), &nref), KPNP_OK);
	CHECK_R(kpnp_tickstore_row_get(g->ts, nref, &new_row), KPNP_OK);
	CHECK_R(kpnp_rowpack_size(g->cls[KC_PLAYER + 1u], g->player, &player), KPNP_OK);
	kpnp_tickstore_stats_get(g->ts, &t0);
	kpnp_snapenc_stats_get(g->enc, &s0);
	in = kts_in(g, 0u, 2u, 1u);
	visible_set(&in, COUNT);
	CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
	kpnp_tickstore_stats_get(g->ts, &t1);
	kpnp_snapenc_stats_get(g->enc, &s1);
	TEST_CHECK(g_out.records == COUNT && g_out.held == 0u && g_out.base.v == 1u);
	TEST_CHECK_(s1.records_encoded - s0.records_encoded == COUNT, "every record is computed");
	TEST_CHECK_(base_row.packed.n == new_row.packed.n, "the rows keep their size");
	TEST_CHECK_(t1.bytes_compared - t0.bytes_compared == player + (uint64_t)COUNT * base_row.packed.n,
	            "compared %llu bytes", (unsigned long long)(t1.bytes_compared - t0.bytes_compared));
	TEST_ASSERT(kts_apply(g, &g_out, m[0], m[1]) == KREF_OK);
	for (e = 1u; e <= COUNT; e++) {
		TEST_CHECK(frame_in(m[1], e) == 2000u + e);
	}
	kref_map_destroy(m[0]);
	kref_map_destroy(m[1]);
	TEST_CHECK(close_fixture());
}

static void hold_back_with_a_base(void)
{
	hold_back_case(false);
	hold_back_case(true);
}

/* 8.4: with a base at most KPNP_SNAPENC_BASE_PARTS parts, and no more than max_parts; ranked. */
static void base_parts_capped(void)
{
	kpnp_snapenc_in in;

	if (!open_ranked()) {
		TEST_CHECK(close_fixture());
		return;
	}
	kts_tick(g, 1u, g->cls[KC_ENTITY + 1u], 100u, 0u);
	in = kts_in(g, 0u, 1u, 0u);
	visible_set(&in, 100u);
	CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
	kts_tick(g, 2u, g->cls[KC_ENTITY + 1u], 100u, 1000u);
	in = kts_in(g, 0u, 2u, 1u);
	visible_set(&in, 100u);
	in.send.direct_max = 40u;
	CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
	TEST_CHECK(g_out.base.v == 1u && g_out.parts == KPNP_SNAPENC_BASE_PARTS && g_out.held != 0u);
	TEST_CHECK(age_of(100u) == 1u && age_of(1u) == 0x8001u);
	in = kts_in(g, 0u, 3u, 1u);
	visible_set(&in, 100u);
	in.send.direct_max = 40u;
	in.max_parts = 2u;
	CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
	TEST_CHECK(g_out.base.v == 1u && g_out.parts == 2u && g_out.held != 0u);
	TEST_CHECK(close_fixture());
}

/* 8.4: part 0 goes whatever the credit says; no record does. */
static void part_0_over_credit_still_written(void)
{
	kref_map *m = map_new();
	kpnp_snapenc_in in;

	TEST_ASSERT(m != NULL);
	if (!open_fixture(1u)) {
		TEST_CHECK(close_fixture());
		return;
	}
	kts_tick(g, 1u, g->cls[KC_ENTITY + 1u], 5u, 0u);
	in = kts_in(g, 0u, 1u, 0u);
	visible_set(&in, 5u);
	in.send.credit = 1u;
	CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
	TEST_CHECK(g_out.parts == 1u && g_out.records == 0u && g_out.held == 5u);
	TEST_ASSERT(kts_apply(g, &g_out, NULL, m) == KREF_OK);
	TEST_CHECK(m->held[0] && !m->held[1]);
	kref_map_destroy(m);
	TEST_CHECK(close_fixture());
}

/* Entity e's row in a snapshot with no base, read with the library's reader; false when it has no record. */
static bool read_entity(const kpnp_snapenc_out *o, uint32_t e, kpnp_wval *out)
{
	size_t at = 0u;
	size_t i;

	for (i = 0u; i < o->parts; i++) {
		kpnp_body_iter it;
		kpnp_snap_head h;
		kpnp_record rec;
		kpnp_wval row[KC_MAX_FIELDS];

		memset(&it, 0, sizeof it);
		it.size = (uint32_t)sizeof it;
		memset(&h, 0, sizeof h);
		h.size = (uint32_t)sizeof h;
		memset(&rec, 0, sizeof rec);
		rec.size = (uint32_t)sizeof rec;
		if (kpnp_snap_begin(&it, &h, kpnp_span_of(g->out + at, o->part_end[i] - at), KPNP_MAX_PARTS_MAX) != KPNP_OK ||
		    (i == 0u && kpnp_snap_player(&it, &g->ctx, &h, &rec, row) != KPNP_OK)) {
			return false;
		}
		while (kpnp_snap_next(&it, &g->ctx, &rec, row) == KPNP_OK) {
			if (rec.entity.v == e) {
				memcpy(out, row, sizeof row);
				return true;
			}
		}
		at = o->part_end[i];
	}
	return false;
}

/* A new level (another serial) whose tick has the number of the one before: the encoder was not told, and still
   uses nothing of the level before. */
static void level_change_forgets_the_memo(void)
{
	kpnp_wval row[KC_MAX_FIELDS];
	kpnp_snapenc_in in;

	if (!open_fixture(1u)) {
		TEST_CHECK(close_fixture());
		return;
	}
	kts_tick(g, 5u, g->cls[KC_ENTITY + 1u], 1u, 9u);
	in = kts_in(g, 0u, 1u, 0u);
	visible_set(&in, 1u);
	CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
	TEST_CHECK(read_entity(&g_out, 1u, row) && row[0].v == 10u);
	kpnp_tickstore_reset(g->ts);
	CHECK_R(kpnp_tickstore_client_reset(g->ts, 0u, KPNP_TICKSTORE_HISTORY_MAX), KPNP_OK);
	kts_tick(g, 5u, g->cls[KC_ENTITY + 1u], 1u, 19u);
	in = kts_in(g, 0u, 2u, 0u);
	in.level = kpnp_level_serial_of(KTS_SERIAL + 1u);
	visible_set(&in, 1u);
	CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
	TEST_CHECK_(read_entity(&g_out, 1u, row) && row[0].v == 20u, "the new level's frame");
	TEST_CHECK(close_fixture());
}

static uint8_t g_swap_block[65536];

/* Entity 1 of class c alone in tick 1, with row[0] = v0 and row[1] = v1. */
static void swap_tick(const kpnp_class *c, uint64_t v0, uint64_t v1)
{
	memset(g->row, 0, sizeof g->row);
	g->row[0].v = v0;
	g->row[1].v = v1;
	CHECK_R(kpnp_tickstore_tick_begin(g->ts, kpnp_tick_of(1u)), KPNP_OK);
	CHECK_R(kpnp_tickstore_tick_row(g->ts, kpnp_entity_of(1u), c, g->row), KPNP_OK);
	CHECK_R(kpnp_tickstore_tick_end(g->ts, true), KPNP_OK);
}

static kpnp_name text_name(const char *s)
{
	kpnp_name n;

	memset(&n, 0, sizeof n);
	n.len = (uint8_t)strlen(s);
	memcpy(n.text, s, n.len);
	return n;
}

/* After kpnp_snapenc_level, a class compiled where one of the level before was, with "event" at another index,
   carries its "event" at its own index. */
static void level_call_forgets_the_event_index(void)
{
	kpnp_arena_config ac = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_swap_block, sizeof g_swap_block), NULL);
	kpnp_fielddef f[2];
	kpnp_classdef a;
	kpnp_classdef b;
	kpnp_arena arena;
	kpnp_arena_mark mark;
	const kpnp_class *ca = NULL;
	const kpnp_class *cb = NULL;
	kpnp_wval row[KC_MAX_FIELDS];
	kpnp_snapenc_in in;

	if (!open_fixture(1u)) {
		TEST_CHECK(close_fixture());
		return;
	}
	kpnp_test_arena_start(&arena);
	TEST_ASSERT(kpnp_arena_init(&arena, &ac) == KPNP_OK);
	mark = kpnp_arena_mark_now(&arena);
	a = g->profile.def[KC_ENTITY];
	a.id = kpnp_class_id_of(KTS_CLASS_SWAP);
	a.name = text_name("test.swap");
	CHECK_R(kpnp_class_compile(&a, &g->profile.env, &arena, &ca), KPNP_OK);
	TEST_ASSERT(ca != NULL && kpnp_rowpack_kept_out(ca) > 1u);
	g->cls[KTS_CLASS_SWAP] = ca;
	memset(g->row, 0, sizeof g->row);
	g->row[kpnp_rowpack_kept_out(ca)].v = 5u;
	CHECK_R(kpnp_tickstore_tick_begin(g->ts, kpnp_tick_of(1u)), KPNP_OK);
	CHECK_R(kpnp_tickstore_tick_row(g->ts, kpnp_entity_of(1u), ca, g->row), KPNP_OK);
	CHECK_R(kpnp_tickstore_tick_end(g->ts, true), KPNP_OK);
	in = kts_in(g, 0u, 1u, 0u);
	visible_set(&in, 1u);
	CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
	TEST_CHECK(g_out.events == 1u);
	/* the next level: the store and the encoder told, the class arena rewound, class 7 now "event" first */
	kpnp_tickstore_reset(g->ts);
	CHECK_R(kpnp_tickstore_client_reset(g->ts, 0u, KPNP_TICKSTORE_HISTORY_MAX), KPNP_OK);
	kpnp_snapenc_level(g->enc);
	CHECK_R(kpnp_arena_rewind(&arena, mark), KPNP_OK);
	memset(f, 0, sizeof f);
	f[0].size = (uint32_t)sizeof f[0];
	f[0].enc = 1u;
	f[0].name = text_name("event");
	f[1] = f[0];
	f[1].name = text_name("frame");
	b = a;
	b.fields = f;
	b.field_count = 2u;
	CHECK_R(kpnp_class_compile(&b, &g->profile.env, &arena, &cb), KPNP_OK);
	TEST_ASSERT(cb != NULL && kpnp_rowpack_kept_out(cb) == 0u);
	TEST_CHECK_(cb == ca, "the new class lies where the old one did");
	g->cls[KTS_CLASS_SWAP] = cb;
	swap_tick(cb, 9u, 4u);
	in = kts_in(g, 0u, 2u, 0u);
	visible_set(&in, 1u);
	CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
	TEST_CHECK_(g_out.events == 1u && read_entity(&g_out, 1u, row) && row[0].v == 9u && row[1].v == 4u,
	            "event 9 at index 0");
	g->cls[KTS_CLASS_SWAP] = NULL;
	kpnp_arena_release(&arena);
	TEST_CHECK(close_fixture());
}

/* The faults: each names what, and nothing is kept. */
static void faults_name_class_and_bytes(void)
{
	kpnp_tickstore_snap s;
	kpnp_snapenc_in in;

	if (!open_fixture(1u)) {
		TEST_CHECK(close_fixture());
		return;
	}
	g->row[1].v = 2000u; /* "test.owner" of every entity */
	kts_tick(g, 1u, g->cls[KTS_CLASS_OWNER], 3u, 0u);
	in = kts_in(g, 0u, 1u, 0u);
	g_vis[0] = kpnp_entity_of(2u);
	g_vis[1] = kpnp_entity_of(MAX_ENTITIES);
	in.visible = g_vis;
	in.visible_count = 2u;
	CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_E_LIMIT);
	TEST_CHECK(g_out.fault.what == KPNP_SNAPENC_FAULT_ENTITY && g_out.fault.entity.v == MAX_ENTITIES);
	visible_set(&in, 3u);
	CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_E_LIMIT);
	TEST_CHECK(g_out.fault.what == KPNP_SNAPENC_FAULT_FIELD && g_out.fault.entity.v == 1u &&
	           g_out.fault.cls.v == KTS_CLASS_OWNER && g_out.fault.value == 2000u);
	CHECK_R(kpnp_tickstore_get(g->ts, 0u, kpnp_snap_num_of(1u), &s), KPNP_EMPTY);
	g->ctx.max_entities = 4096u;
	in.send.direct_max = 10u; /* part 0 holds the head, a player of zeros and vis; no entity record fits a part */
	CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_E_LIMIT);
	TEST_CHECK(g_out.fault.what == KPNP_SNAPENC_FAULT_RECORD && g_out.fault.entity.v == 1u &&
	           g_out.fault.cls.v == KTS_CLASS_OWNER && g_out.fault.bytes > 10u && g_out.fault.limit == 10u);
	in.send.direct_max = 4u;
	CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_E_LIMIT);
	TEST_CHECK(g_out.fault.what == KPNP_SNAPENC_FAULT_RECORD && g_out.fault.entity.v == 0u &&
	           g_out.fault.cls.v == KC_PLAYER + 1u && g_out.fault.bytes > 4u);
	CHECK_R(kpnp_tickstore_get(g->ts, 0u, kpnp_snap_num_of(1u), &s), KPNP_EMPTY);
	in.send.direct_max = 1200u;
	CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
	TEST_CHECK(close_fixture());
}

/* visible out of order is the caller's error: refused, nothing kept. */
static void unsorted_visible_refused(void)
{
	kpnp_tickstore_snap s;
	kpnp_snapenc_in in;

	if (!open_fixture(1u)) {
		TEST_CHECK(close_fixture());
		return;
	}
	kts_tick(g, 1u, g->cls[KC_ENTITY + 1u], 4u, 0u);
	in = kts_in(g, 0u, 1u, 0u);
	g_vis[0] = kpnp_entity_of(3u);
	g_vis[1] = kpnp_entity_of(2u);
	in.visible = g_vis;
	in.visible_count = 2u;
	CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_E_INVALID);
	g_vis[1] = kpnp_entity_of(3u);
	CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_E_INVALID);
	CHECK_R(kpnp_tickstore_get(g->ts, 0u, kpnp_snap_num_of(1u), &s), KPNP_EMPTY);
	TEST_CHECK(close_fixture());
}

/* A class whose declaration is not acknowledged is left out; the player's class must be. */
static void class_not_acknowledged_left_out(void)
{
	uint32_t decl[KTS_CLASSES] = {0u, 7u, 2u, 3u, 4u, 5u, 6u};
	kpnp_snapenc_in in;

	if (!open_fixture(1u)) {
		TEST_CHECK(close_fixture());
		return;
	}
	kts_tick(g, 1u, g->cls[KC_ENTITY + 1u], 4u, 0u);
	in = kts_in(g, 0u, 1u, 0u);
	visible_set(&in, 4u);
	in.decl_of = decl;
	in.decl_count = KTS_CLASSES;
	in.decl_acked = 6u;
	CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
	TEST_CHECK(g_out.records == 0u && g_out.held == 4u);
	in = kts_in(g, 0u, 2u, 0u);
	visible_set(&in, 4u);
	in.decl_of = decl;
	in.decl_count = KTS_CLASSES;
	in.decl_acked = 7u;
	CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
	TEST_CHECK(g_out.records == 4u && g_out.held == 0u);
	in = kts_in(g, 0u, 3u, 0u);
	in.decl_of = decl;
	in.decl_count = KTS_CLASSES;
	in.decl_acked = 1u;
	CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_E_STATE);
	TEST_CHECK(close_fixture());
}

/* ---- the memory of hold-back with a base ---- */

static size_t bytes_of(size_t slots, size_t pool, size_t entities)
{
	kpnp_snapenc_config c;

	memset(&c, 0, sizeof c);
	c.slots = slots;
	c.pool_bytes = pool;
	c.entities = entities;
	return kpnp_snapenc_bytes(&c);
}

/* The ages take two bytes an entity number, 0 for none or past a size_t; the encoder's bytes add a work entry an
   entity number and the staging buffer once, up to the store's most entity numbers, and are 0 past a size_t. */
static void ages_and_work_bytes(void)
{
	static const size_t counts[4] = {1u, 2048u, 8192u, KPNP_TICKSTORE_ENTITIES_MAX};
	size_t none = bytes_of(16u, 512u, 0u);
	size_t i;

	TEST_CHECK(kpnp_snapenc_ages_bytes(0u) == 0u && kpnp_snapenc_ages_bytes(1u) == 2u);
	TEST_CHECK(kpnp_snapenc_ages_bytes(2048u) == 4096u && kpnp_snapenc_ages_bytes(8192u) == 16384u);
	TEST_CHECK(kpnp_snapenc_ages_bytes(KPNP_TICKSTORE_ENTITIES_MAX) == KPNP_TICKSTORE_ENTITIES_MAX * 2u);
	TEST_CHECK(kpnp_snapenc_ages_bytes(SIZE_MAX / 2u + 1u) == 0u && kpnp_snapenc_ages_bytes(SIZE_MAX) == 0u);
	TEST_CHECK(KPNP_SNAPENC_STAGE_BYTES == 2u * KPNP_SNAPENC_BASE_PARTS * KPNP_MTU_MAX);
	TEST_CHECK(none != 0u);
	for (i = 0u; i < 4u; i++) {
		size_t want = none + counts[i] * KPNP_SNAPENC_WORK_ENTRY + KPNP_SNAPENC_STAGE_BYTES;

		TEST_CHECK_(bytes_of(16u, 512u, counts[i]) == want, "entities %llu: %llu, want %llu",
		            (unsigned long long)counts[i], (unsigned long long)bytes_of(16u, 512u, counts[i]),
		            (unsigned long long)want);
	}
	TEST_CHECK(bytes_of(16u, 512u, KPNP_TICKSTORE_ENTITIES_MAX + 1u) == 0u);
	/* the most slots and pool: past a 32-bit size_t, 0; a 64-bit one holds them */
#if SIZE_MAX <= UINT32_MAX
	TEST_CHECK(bytes_of((size_t)1u << 31, (size_t)1u << 31, 8192u) == 0u);
#else
	TEST_CHECK(bytes_of((size_t)1u << 31, (size_t)1u << 31, 8192u) != 0u);
#endif
}

static uint64_t g_arena_block[(size_t)1 << 17]; /* 1 MiB, aligned for every allocation */

/* The bytes an encoder of entities entity numbers takes from an arena over g_arena_block of room bytes; 0 when it
   cannot be made, the arena then holding nothing. */
static size_t taken(size_t entities, size_t room)
{
	kpnp_arena_config ac = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of((uint8_t *)g_arena_block, room), NULL);
	kpnp_snapenc_config c;
	kpnp_snapenc *enc = NULL;
	kpnp_arena a;
	kpnp_result r;
	size_t used;

	memset(&c, 0, sizeof c);
	c.slots = 16u;
	c.pool_bytes = 512u;
	c.entities = entities;
	kpnp_test_arena_start(&a);
	TEST_ASSERT(kpnp_arena_init(&a, &ac) == KPNP_OK);
	r = kpnp_snapenc_create(&a, &c, &enc);
	used = kpnp_arena_used(&a);
	TEST_CHECK(r == KPNP_OK ? enc != NULL && kpnp_snapenc_entities(enc) == entities : used == 0u);
	TEST_CHECK(r == KPNP_OK || r == KPNP_E_NOMEM);
	TEST_CHECK(used <= bytes_of(16u, 512u, entities));
	kpnp_arena_release(&a);
	return r == KPNP_OK ? used : 0u;
}

/* kpnp_snapenc_create takes the work array and the staging buffer when entities is above 0, and nothing of them for
   0; an arena that cannot hold them refuses the whole encoder and keeps nothing. */
static void work_and_staging_taken(void)
{
	size_t none = taken(0u, sizeof g_arena_block);
	size_t some = taken(2048u, sizeof g_arena_block);
	size_t most = taken(8192u, sizeof g_arena_block);

	TEST_CHECK(none != 0u && kpnp_snapenc_entities(NULL) == 0u);
	TEST_CHECK(some == none + 2048u * KPNP_SNAPENC_WORK_ENTRY + KPNP_SNAPENC_STAGE_BYTES);
	TEST_CHECK(most == none + 8192u * KPNP_SNAPENC_WORK_ENTRY + KPNP_SNAPENC_STAGE_BYTES);
	TEST_MSG("taken: %llu, %llu, %llu", (unsigned long long)none, (unsigned long long)some, (unsigned long long)most);
	TEST_CHECK(taken(2048u, some - 1u) == 0u);
	TEST_CHECK(taken(2048u, some) == some);
}

/* The fixture with a work entry for each of 8192 entity numbers: the encoder's arena holds them and the staging
   buffer, the store's client block the ages, and a snapshot is made as before. */
static void fixture_with_work(void)
{
	kts_config c = {BUDGET, 2u, 8192u, MAX_ENTITIES, 8192u, POOL};
	bool ok = kts_open_work(&g, &c, 8192u);

	TEST_CHECK_(ok, "the fixture opens");
	if (ok) {
		kpnp_snapenc_in in = kts_in(g, 1u, 1u, 0u);

		TEST_CHECK(kpnp_snapenc_entities(g->enc) == 8192u);
		TEST_CHECK(kpnp_tickstore_client_block_bytes(g->ts) == kpnp_snapenc_ages_bytes(8192u));
		TEST_CHECK(kpnp_tickstore_client_block(g->ts, 1u) != NULL);
		kts_tick(g, 1u, g->cls[KC_ENTITY + 1u], 8u, 100u);
		visible_set(&in, 8u);
		CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
		TEST_CHECK(g_out.records == 8u && g_out.held == 0u);
	}
	TEST_CHECK(close_fixture());
}

/* The entity class's row of frame, "event" ev, and every BYTES value the bytes of b. */
static void baseline_row(kpnp_wval *row, uint64_t frame, uint64_t ev, kpnp_span b)
{
	const kpnp_class *c = g->cls[KC_ENTITY + 1u];
	size_t i;

	memset(row, 0, KC_MAX_FIELDS * sizeof row[0]);
	row[0].v = frame;
	row[kpnp_rowpack_kept_out(c)].v = ev;
	for (i = 0u; i < c->field_count; i++) {
		if (c->fields[i].form == 2u) {
			row[i].bytes = b;
		}
	}
}

/* kts_baseline keeps a baseline for start_of (its class whatever is asked, "event" 0, BYTES values copied), sets
   its number for kts_in, gives its body to the reference model and to the dump, which the second codec reads; it
   refuses entity 0, an entity past the fixture's, a second baseline and a class not of kind 1. The baseline policy
   answers zero, so a snapshot over it is as before: no baseline fetched or used. */
static void fixture_baselines(void)
{
	kpnp_wval row[KC_MAX_FIELDS];
	uint8_t bytes[3] = {7u, 8u, 9u};
	kpnp_class_id ent = kpnp_class_id_of(KC_ENTITY + 1u);
	const kpnp_wval *got = NULL;
	kpnp_class_id cls = kpnp_class_id_of(0u);
	kref_map *now = map_new();
	FILE *dump;

	TEST_ASSERT(now != NULL);
	if (!open_fixture(1u)) {
		kref_map_destroy(now);
		TEST_CHECK(close_fixture());
		return;
	}
	baseline_row(row, 42u, 7u, kpnp_span_of(bytes, sizeof bytes));
	TEST_CHECK(kts_baseline(g, kpnp_entity_of(5u), ent, row, 3u));
	bytes[0] = 0u; /* the fixture keeps its own copy */
	TEST_CHECK(!kts_baseline(g, kpnp_entity_of(5u), ent, row, 4u));
	TEST_CHECK(!kts_baseline(g, kpnp_entity_of(0u), ent, row, 4u));
	TEST_CHECK(!kts_baseline(g, kpnp_entity_of(KC_MAX_EDICTS), ent, row, 4u));
	TEST_CHECK(!kts_baseline(g, kpnp_entity_of(6u), kpnp_class_id_of(KC_PLAYER + 1u), row, 4u));
	TEST_CHECK(!kts_baseline(g, kpnp_entity_of(6u), kpnp_class_id_of(KTS_CLASSES), row, 4u));
	TEST_CHECK(g->baselines == 1u && g->baseline_decl[5] == 3u && g->baseline_decl[6] == 0u);
	CHECK_R(g->ctx.start_of(g->ctx.user, KPNP_START_BASELINE, kpnp_entity_of(5u), kpnp_class_id_of(KTS_CLASS_OWNER),
	                        &cls, &got),
	        KPNP_OK);
	TEST_CHECK(got != NULL && cls.v == ent.v);
	if (got != NULL) {
		size_t f;

		TEST_CHECK(got[0].v == 42u && got[kpnp_rowpack_kept_out(g->cls[ent.v])].v == 0u);
		for (f = 0u; f < g->cls[ent.v]->field_count; f++) {
			if (g->cls[ent.v]->fields[f].form == 2u) {
				TEST_CHECK(got[f].bytes.n == 3u && got[f].bytes.p != NULL && got[f].bytes.p[0] == 7u);
			}
		}
	}
	CHECK_R(g->ctx.start_of(g->ctx.user, KPNP_START_BASELINE, kpnp_entity_of(6u), ent, &cls, &got), KPNP_EMPTY);
	CHECK_R(g->ctx.start_of(g->ctx.user, KPNP_START_BASE, kpnp_entity_of(5u), ent, &cls, &got), KPNP_EMPTY);
	dump = kts_dump_open(g, "baseline-line");
	kts_tick(g, 1u, g->cls[ent.v], 8u, 100u);
	{
		kpnp_snapenc_in in = kts_in(g, 0u, 1u, 0u);

		TEST_CHECK(in.baseline_decl == g->baseline_decl && in.baseline_count == KC_MAX_EDICTS && in.decl_acked == 0u);
		visible_set(&in, 8u);
		CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
		TEST_CHECK(g_out.records == 8u);
		TEST_ASSERT(kts_apply(g, &g_out, NULL, now) == KREF_OK);
		TEST_CHECK(frame_in(now, 5u) == 105u);
		kts_dump_snap(g, dump, &in, &g_out, now);
	}
	if (dump != NULL) {
		fclose(dump);
	}
	kref_map_destroy(now);
	TEST_CHECK(close_fixture());
}

/* ---- fresh fields (8.2) ---- */

/* The index of the field named name in class c; c->field_count when it has none. */
static size_t field_at(const kpnp_class *c, const char *name)
{
	size_t n = strlen(name);
	size_t i;

	for (i = 0u; i < c->field_count; i++) {
		if (c->fields[i].name.len == n && memcmp(c->fields[i].name.text, name, n) == 0) {
			return i;
		}
	}
	return c->field_count;
}

/* One entity of a tick of the fresh cases: its number, its class, its frame, its origin (x, y) and its old origin
   (px, py), as wire values; every other field 0. */
typedef struct fr_ent {
	uint32_t e;
	uint32_t cls;
	uint64_t frame;
	uint64_t x;
	uint64_t y;
	uint64_t px;
	uint64_t py;
} fr_ent;

/* Field name of class c in g->row set to v. */
static void fr_set(const kpnp_class *c, const char *name, uint64_t v)
{
	size_t f = field_at(c, name);

	TEST_ASSERT(f < c->field_count);
	g->row[f].v = v;
}

/* The tick of the n entities of v. */
static void fr_tick(uint64_t tick, const fr_ent *v, size_t n)
{
	size_t i;

	CHECK_R(kpnp_tickstore_tick_begin(g->ts, kpnp_tick_of(tick)), KPNP_OK);
	for (i = 0u; i < n; i++) {
		const kpnp_class *c = g->cls[v[i].cls];

		memset(g->row, 0, sizeof g->row);
		fr_set(c, "frame", v[i].frame);
		fr_set(c, "origin.x", v[i].x);
		fr_set(c, "origin.y", v[i].y);
		fr_set(c, "old_origin.x", v[i].px);
		fr_set(c, "old_origin.y", v[i].py);
		CHECK_R(kpnp_tickstore_tick_row(g->ts, kpnp_entity_of(v[i].e), c, g->row), KPNP_OK);
	}
	CHECK_R(kpnp_tickstore_tick_end(g->ts, true), KPNP_OK);
}

/* The wire value of field name of entity e in map m, by the class m holds e in; UINT64_MAX when m does not hold e
   or its class has no such field. */
static uint64_t fr_value(const kref_map *m, uint32_t e, const char *name)
{
	const kpnp_class *c = m != NULL && m->held[e] && m->cls[e] < KTS_CLASSES ? g->cls[m->cls[e]] : NULL;
	const kref_val *v = c != NULL ? kref_map_get(m, e, (uint32_t)field_at(c, name)) : NULL;

	return v != NULL ? v->v : UINT64_MAX;
}

/* The fixture with clients, work entries (0: none) and the classic options opts. */
static bool open_fresh(size_t clients, size_t work, uint32_t opts)
{
	kts_config c = {BUDGET, clients, MAX_ENTITIES, MAX_ENTITIES, 8192u, POOL};
	bool ok = kts_open_opts(&g, &c, work, opts);

	TEST_CHECK_(ok, "the fixture opens");
	return ok;
}

/* Client 0's snapshot number of entities 1 to visible over acked (0: none), made, and applied over base into into. */
static void fr_snap(uint64_t number, uint64_t acked, size_t visible, const kref_map *base, kref_map *into)
{
	kpnp_snapenc_in in = kts_in(g, 0u, number, acked);

	visible_set(&in, visible);
	CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
	TEST_CHECK(g_out.base.v == acked);
	TEST_ASSERT(kts_apply(g, &g_out, acked != 0u ? base : NULL, into) == KREF_OK);
}

static void maps_free(kref_map **m, size_t n)
{
	size_t i;

	for (i = 0u; i < n; i++) {
		kref_map_destroy(m[i]);
	}
}

/* 8.2, REQ-RECORD-011: an entity that moves by (+3, +5) a tick, its old origin where it was the tick before. With
   old_origin fresh, the record from the base carries the origin alone: step 1, a head of one byte (bits 4 and 5:
   origin.y, then origin.x) and the two differences, zigzag 10 and 6. Without the flag the same record carries the
   old origin's differences too (+3 and +2, zigzag 6 and 4), and its head takes a second byte for bits 9 and 10. The
   client holds the old origin of the snapshot with no base, which carried it. A tick in which only the old origin
   changes (the entity has stopped) gives no record with the flag, and the snapshot holds the newest row. */
static void fresh_moving_entity(void)
{
	static const uint8_t without[] = {0x01u, 0xB0u, 0x0Cu, 0x0Au, 0x06u, 0x06u, 0x04u};
	static const uint8_t with[] = {0x01u, 0x30u, 0x0Au, 0x06u};
	static const uint8_t *const tail[2] = {without, with};
	static const size_t tail_n[2] = {sizeof without, sizeof with};
	static const uint32_t opts[2] = {0u, KC_OPT_FRESH_OLD_ORIGIN};
	static const uint64_t old_x2[2] = {100u, 97u}; /* the old origin the client holds after snapshot 2 */
	static const uint64_t old_y2[2] = {200u, 198u};
	static const uint64_t old_x3[2] = {103u, 97u}; /* and after snapshot 3 */
	static const uint64_t records3[2] = {1u, 0u};
	static const fr_ent t[3] = {{1u, KC_ENTITY + 1u, 10u, 100u, 200u, 97u, 198u},
	                            {1u, KC_ENTITY + 1u, 10u, 103u, 205u, 100u, 200u},
	                            {1u, KC_ENTITY + 1u, 10u, 103u, 205u, 103u, 205u}};
	size_t k;

	for (k = 0u; k < 2u; k++) {
		kref_map *m[3] = {map_new(), map_new(), map_new()};
		kpnp_tickstore_ref newest = {0u};

		TEST_ASSERT(m[0] != NULL && m[1] != NULL && m[2] != NULL);
		if (!open_fresh(1u, 0u, opts[k])) {
			maps_free(m, 3u);
			TEST_CHECK(close_fixture());
			return;
		}
		fr_tick(1u, &t[0], 1u);
		fr_snap(1u, 0u, 1u, NULL, m[0]);
		TEST_CHECK(fr_value(m[0], 1u, "old_origin.x") == 97u && fr_value(m[0], 1u, "old_origin.y") == 198u);
		fr_tick(2u, &t[1], 1u);
		fr_snap(2u, 1u, 1u, m[0], m[1]);
		TEST_CHECK(g_out.records == 1u && g_out.parts == 1u && g_out.part_end[0] >= tail_n[k]);
		TEST_CHECK_(memcmp(g->out + g_out.part_end[0] - tail_n[k], tail[k], tail_n[k]) == 0,
		            "fresh %llu: the record's %llu bytes", (unsigned long long)k, (unsigned long long)tail_n[k]);
		TEST_CHECK(fr_value(m[1], 1u, "origin.x") == 103u && fr_value(m[1], 1u, "origin.y") == 205u);
		TEST_CHECK(fr_value(m[1], 1u, "old_origin.x") == old_x2[k] && fr_value(m[1], 1u, "old_origin.y") == old_y2[k]);
		fr_tick(3u, &t[2], 1u);
		fr_snap(3u, 2u, 1u, m[1], m[2]);
		TEST_CHECK_(g_out.records == records3[k], "fresh %llu: records %llu", (unsigned long long)k,
		            (unsigned long long)g_out.records);
		CHECK_R(kpnp_tickstore_row_of(g->ts, kpnp_entity_of(1u), &newest), KPNP_OK);
		TEST_CHECK(kpnp_tickstore_ref_eq(ref_in(3u, 1u), newest));
		TEST_CHECK(fr_value(m[2], 1u, "old_origin.x") == old_x3[k]);
		maps_free(m, 3u);
		TEST_CHECK(close_fixture());
	}
}

/* 8.2, 8.5: a record that does not start from the base carries a fresh field: entity 1 from its baseline (old
   origin 50 and 60 there), entity 2 from zero, both with the world's old origin (97 and 198) in a snapshot with no
   base. The baseline's record is the shorter: only the old origin differs from it. */
static void fresh_from_zero_and_a_baseline(void)
{
	static const fr_ent t[2] = {{1u, KC_ENTITY + 1u, 10u, 100u, 200u, 97u, 198u},
	                            {2u, KC_ENTITY + 1u, 10u, 100u, 200u, 97u, 198u}};
	kref_map *m = map_new();
	kpnp_snapenc_stats st;
	const kpnp_class *c;

	TEST_ASSERT(m != NULL);
	if (!open_fresh(1u, 0u, KC_OPT_FRESH_OLD_ORIGIN)) {
		kref_map_destroy(m);
		TEST_CHECK(kts_close());
		return;
	}
	c = g->cls[KC_ENTITY + 1u];
	memset(g->row, 0, sizeof g->row);
	fr_set(c, "frame", 10u);
	fr_set(c, "origin.x", 100u);
	fr_set(c, "origin.y", 200u);
	fr_set(c, "old_origin.x", 50u);
	fr_set(c, "old_origin.y", 60u);
	TEST_ASSERT(kts_baseline(g, kpnp_entity_of(1u), c->id, g->row, 1u));
	g->decl_acked = 1u;
	fr_tick(1u, t, 2u);
	fr_snap(1u, 0u, 2u, NULL, m);
	TEST_CHECK(g_out.records == 2u);
	TEST_CHECK(fr_value(m, 1u, "old_origin.x") == 97u && fr_value(m, 1u, "old_origin.y") == 198u);
	TEST_CHECK(fr_value(m, 2u, "old_origin.x") == 97u && fr_value(m, 2u, "old_origin.y") == 198u);
	memset(&st, 0, sizeof st);
	kpnp_snapenc_stats_get(g->enc, &st);
	TEST_CHECK_(st.from_baseline == 1u, "from_baseline %llu", (unsigned long long)st.from_baseline);
	kref_map_destroy(m);
	TEST_CHECK(kts_close());
}

/* A class at KTS_CLASS_SWAP, for the library and the reference model: the classic class k with name, the flags of
   every field cleared of KPNP_FIELD_FRESH but fresh_field's (none for NULL), which has it. */
static kpnp_fielddef g_swap_fd[KC_MAX_FIELDS];
static kref_class g_swap_ref;

static const kpnp_class *swap_class(kpnp_arena *arena, size_t k, const char *name, const char *fresh_field)
{
	kpnp_classdef d = g->profile.def[k];
	const kpnp_class *c = NULL;
	size_t i;

	TEST_ASSERT(d.field_count <= KC_MAX_FIELDS);
	g_swap_ref = g->profile.ref[k];
	g_swap_ref.number = KTS_CLASS_SWAP;
	(void)snprintf(g_swap_ref.name, sizeof g_swap_ref.name, "%s", name);
	for (i = 0u; i < d.field_count; i++) {
		bool fresh = fresh_field != NULL && strcmp(g_swap_ref.field[i].name, fresh_field) == 0;
		uint64_t flags = g->profile.fdef[k][i].flags & ~(uint64_t)KPNP_FIELD_FRESH;

		g_swap_fd[i] = g->profile.fdef[k][i];
		g_swap_fd[i].flags = flags | (fresh ? (uint64_t)KPNP_FIELD_FRESH : 0u);
		g_swap_ref.field[i].flags = g_swap_fd[i].flags;
	}
	d.id = kpnp_class_id_of(KTS_CLASS_SWAP);
	d.name = text_name(name);
	d.fields = g_swap_fd;
	CHECK_R(kpnp_class_compile(&d, &g->profile.env, arena, &c), KPNP_OK);
	TEST_ASSERT(c != NULL && kref_class_add(g->model, &g_swap_ref) == KREF_OK);
	g->cls[KTS_CLASS_SWAP] = c;
	return c;
}

/* 8.2, 16: an entity of kp.entity (old origin fresh) that becomes a beam, of a class whose old origin is not fresh:
   the class change starts the record afresh (head bit 1), with the old origin; as a beam, a change of the old origin
   alone is sent from the base; back to kp.entity, afresh again with its old origin, and then no more of it. */
static void fresh_class_change_to_a_beam(void)
{
	static const fr_ent t[5] = {{1u, KC_ENTITY + 1u, 10u, 100u, 200u, 97u, 198u},
	                            {1u, KTS_CLASS_SWAP, 10u, 103u, 205u, 100u, 200u},
	                            {1u, KTS_CLASS_SWAP, 10u, 103u, 205u, 103u, 205u},
	                            {1u, KC_ENTITY + 1u, 10u, 103u, 205u, 110u, 220u},
	                            {1u, KC_ENTITY + 1u, 10u, 103u, 205u, 120u, 230u}};
	static const uint64_t records[5] = {1u, 1u, 1u, 1u, 0u};
	static const uint64_t old_x[5] = {97u, 100u, 103u, 110u, 110u};
	kpnp_arena_config ac = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_swap_block, sizeof g_swap_block), NULL);
	kref_map *m[2] = {map_new(), map_new()};
	kpnp_arena arena;
	uint64_t n;

	TEST_ASSERT(m[0] != NULL && m[1] != NULL);
	if (!open_fresh(1u, 0u, KC_OPT_FRESH_OLD_ORIGIN)) {
		maps_free(m, 2u);
		TEST_CHECK(close_fixture());
		return;
	}
	kpnp_test_arena_start(&arena);
	TEST_ASSERT(kpnp_arena_init(&arena, &ac) == KPNP_OK);
	TEST_CHECK(!swap_class(&arena, KC_ENTITY, "kp.beam", NULL)->has_fresh);
	for (n = 1u; n <= 5u; n++) {
		kref_map *now = m[n & 1u];

		fr_tick(n, &t[n - 1u], 1u);
		fr_snap(n, n - 1u, 1u, m[(n + 1u) & 1u], now);
		TEST_CHECK_(g_out.records == records[n - 1u] && now != NULL && now->cls[1] == t[n - 1u].cls &&
		                    fr_value(now, 1u, "old_origin.x") == old_x[n - 1u],
		            "snapshot %llu: records %llu, old_origin.x %llu", (unsigned long long)n,
		            (unsigned long long)g_out.records, (unsigned long long)fr_value(now, 1u, "old_origin.x"));
	}
	g->cls[KTS_CLASS_SWAP] = NULL;
	kpnp_arena_release(&arena);
	maps_free(m, 2u);
	TEST_CHECK(close_fixture());
}

/* 8.2: one row pair, two starts in one tick: client 0 from its base (no old origin), client 1 with no base (the
   world's old origin), client 2 from the same base as client 0, which takes client 0's remembered record. Two
   records are computed; the one from zero is never given for a start from the base, nor the other way. */
static void fresh_two_starts_one_tick(void)
{
	static const fr_ent t[2] = {{1u, KC_ENTITY + 1u, 10u, 100u, 200u, 97u, 198u},
	                            {1u, KC_ENTITY + 1u, 10u, 103u, 205u, 100u, 200u}};
	static const uint64_t number[3] = {2u, 1u, 2u};
	static const uint64_t want[3] = {97u, 100u, 97u};
	kref_map *m[6] = {map_new(), map_new(), map_new(), map_new(), map_new(), map_new()};
	kpnp_snapenc_stats s0;
	kpnp_snapenc_stats s1;
	size_t i;

	for (i = 0u; i < 6u; i++) {
		TEST_ASSERT(m[i] != NULL);
	}
	if (!open_fresh(3u, 0u, KC_OPT_FRESH_OLD_ORIGIN)) {
		maps_free(m, 6u);
		TEST_CHECK(close_fixture());
		return;
	}
	fr_tick(1u, &t[0], 1u);
	for (i = 0u; i < 3u; i += 2u) { /* clients 0 and 2: snapshot 1, no base */
		kpnp_snapenc_in in = kts_in(g, i, 1u, 0u);

		visible_set(&in, 1u);
		CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
		TEST_ASSERT(kts_apply(g, &g_out, NULL, m[i]) == KREF_OK);
	}
	fr_tick(2u, &t[1], 1u);
	memset(&s0, 0, sizeof s0);
	kpnp_snapenc_stats_get(g->enc, &s0);
	for (i = 0u; i < 3u; i++) {
		kpnp_snapenc_in in = kts_in(g, i, number[i], number[i] - 1u);

		visible_set(&in, 1u);
		CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
		TEST_CHECK(g_out.records == 1u && g_out.base.v == number[i] - 1u);
		TEST_ASSERT(kts_apply(g, &g_out, g_out.base.v != 0u ? m[i] : NULL, m[3u + i]) == KREF_OK);
		TEST_CHECK_(fr_value(m[3u + i], 1u, "old_origin.x") == want[i] && fr_value(m[3u + i], 1u, "origin.x") == 103u,
		            "client %llu: old_origin.x %llu", (unsigned long long)i,
		            (unsigned long long)fr_value(m[3u + i], 1u, "old_origin.x"));
	}
	memset(&s1, 0, sizeof s1);
	kpnp_snapenc_stats_get(g->enc, &s1);
	TEST_CHECK_(s1.records_encoded - s0.records_encoded == 2u && s1.records_remembered - s0.records_remembered == 1u,
	            "encoded %llu, remembered %llu", (unsigned long long)(s1.records_encoded - s0.records_encoded),
	            (unsigned long long)(s1.records_remembered - s0.records_remembered));
	maps_free(m, 6u);
	TEST_CHECK(close_fixture());
}

/* 8.2: a player class whose gunframe is fresh. The snapshot with no base carries it; from the base a change of it is
   left out (with another field's change, and alone: the player record then has an empty head), and the client holds
   the value of the first; a later snapshot with no base carries the newest. */
static void fresh_player_field(void)
{
	static const uint64_t gun[4] = {5u, 6u, 7u, 8u};
	static const uint64_t offset[4] = {3u, 9u, 9u, 9u};
	static const uint64_t acked[4] = {0u, 1u, 2u, 0u};
	static const uint64_t shown[4] = {5u, 5u, 5u, 8u};
	kpnp_arena_config ac = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_swap_block, sizeof g_swap_block), NULL);
	kref_map *m[2] = {map_new(), map_new()};
	const kpnp_class *pc;
	kpnp_arena arena;
	size_t gf;
	size_t vo;
	uint64_t n;

	TEST_ASSERT(m[0] != NULL && m[1] != NULL);
	if (!open_fresh(1u, 0u, 0u)) {
		maps_free(m, 2u);
		TEST_CHECK(close_fixture());
		return;
	}
	kpnp_test_arena_start(&arena);
	TEST_ASSERT(kpnp_arena_init(&arena, &ac) == KPNP_OK);
	pc = swap_class(&arena, KC_PLAYER, "test.player", "gunframe");
	gf = field_at(pc, "gunframe");
	vo = field_at(pc, "viewoffset.z");
	TEST_ASSERT(pc->has_fresh && gf < pc->field_count && pc->fields[gf].fresh && vo < pc->field_count);
	for (n = 1u; n <= 4u; n++) {
		kref_map *now = m[n & 1u];
		kpnp_snapenc_in in;
		const kref_val *v;
		const kref_val *w;

		kts_tick(g, n, g->cls[KC_ENTITY + 1u], 0u, 0u);
		in = kts_in(g, 0u, n, acked[n - 1u]);
		in.player.cls = pc;
		memset(g->player, 0, sizeof g->player);
		g->player[gf].v = gun[n - 1u];
		g->player[vo].v = offset[n - 1u];
		CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
		TEST_ASSERT(kts_apply(g, &g_out, acked[n - 1u] != 0u ? m[(n + 1u) & 1u] : NULL, now) == KREF_OK);
		v = kref_map_get(now, 0u, (uint32_t)gf);
		w = kref_map_get(now, 0u, (uint32_t)vo);
		TEST_CHECK_(v != NULL && v->v == shown[n - 1u] && w != NULL && w->v == offset[n - 1u],
		            "snapshot %llu: gunframe %llu", (unsigned long long)n,
		            (unsigned long long)(v != NULL ? v->v : UINT64_MAX));
	}
	g->cls[KTS_CLASS_SWAP] = NULL;
	kpnp_arena_release(&arena);
	maps_free(m, 2u);
	TEST_CHECK(close_fixture());
}

/* 8.4, 8.2: a ranked snapshot in which entity 35's only change is its old origin, fresh, and the ranking stops before
   it (every candidate of age 0: the highest numbers wait). It is a candidate never computed: held, the snapshot
   holding its base's row, counted in held, its wait 1. The next snapshot, with room for all, reaches it: its record
   is computed and has nothing to send, so it gets none, and the snapshot holds its newest row; its state is then a
   wait that goes on (2), as for any entity whose base holds its newest row, until it changes again. */
static void fresh_change_alone_after_the_cut(void)
{
	fr_ent v[40];
	kpnp_tickstore_ref newest = {0u};
	kpnp_snapenc_in in;
	uint64_t held;
	uint32_t e;

	if (!open_fresh(1u, MAX_ENTITIES, KC_OPT_FRESH_OLD_ORIGIN)) {
		TEST_CHECK(close_fixture());
		return;
	}
	for (e = 1u; e <= 40u; e++) {
		fr_ent x = {e, KC_ENTITY + 1u, 100u + e, 8u * e, 16u * e, 8u * e, 16u * e};

		v[e - 1u] = x;
	}
	fr_tick(1u, v, 40u);
	in = kts_in(g, 0u, 1u, 0u);
	visible_set(&in, 40u);
	CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
	TEST_CHECK(g_out.records == 40u);
	for (e = 1u; e <= 30u; e++) {
		v[e - 1u].frame = 500u + e;
	}
	v[34].px += 3u;
	fr_tick(2u, v, 40u);
	in = kts_in(g, 0u, 2u, 1u);
	visible_set(&in, 40u);
	in.send.room = 32u + 50u;
	CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
	held = g_out.held;
	TEST_CHECK_(g_out.base.v == 1u && g_out.records != 0u && g_out.records < 30u && held == 30u - g_out.records + 1u,
	            "records %llu, held %llu", (unsigned long long)g_out.records, (unsigned long long)held);
	TEST_CHECK(kpnp_tickstore_ref_eq(ref_in(2u, 35u), ref_in(1u, 35u)) && ref_in(2u, 35u).h != 0u);
	TEST_CHECK_(age_of(35u) == 1u, "state %x", age_of(35u));
	in = kts_in(g, 0u, 3u, 2u);
	visible_set(&in, 40u);
	CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
	TEST_CHECK_(g_out.base.v == 2u && g_out.held == 0u && g_out.records == held - 1u, "records %llu",
	            (unsigned long long)g_out.records);
	CHECK_R(kpnp_tickstore_row_of(g->ts, kpnp_entity_of(35u), &newest), KPNP_OK);
	TEST_CHECK(kpnp_tickstore_ref_eq(ref_in(3u, 35u), newest));
	TEST_CHECK_(age_of(35u) == 2u, "state %x", age_of(35u));
	TEST_CHECK(close_fixture());
}

/* 8.2, Appendix B: an entity that leaves the client's view and comes back while the acknowledgement of the
   snapshot that removed it is on its way. Snapshot 1 (no base) gives it with old origin 97; snapshot 2 removes it;
   snapshot 3, on base 1, which holds it in the same class, starts its record from the base: no head bit 1, so no
   old origin. The client shows the new origin from the old origin its base holds (97, not 103), as protocol 32
   does. */
static void fresh_back_before_the_removal_is_acknowledged(void)
{
	static const fr_ent t[2] = {{1u, KC_ENTITY + 1u, 10u, 100u, 200u, 97u, 198u},
	                            {1u, KC_ENTITY + 1u, 10u, 110u, 210u, 103u, 205u}};
	kref_map *m[3] = {map_new(), map_new(), map_new()};

	TEST_ASSERT(m[0] != NULL && m[1] != NULL && m[2] != NULL);
	if (!open_fresh(1u, 0u, KC_OPT_FRESH_OLD_ORIGIN)) {
		maps_free(m, 3u);
		TEST_CHECK(close_fixture());
		return;
	}
	fr_tick(1u, &t[0], 1u);
	fr_snap(1u, 0u, 1u, NULL, m[0]);
	TEST_CHECK(fr_value(m[0], 1u, "old_origin.x") == 97u);
	fr_tick(2u, &t[0], 1u);
	fr_snap(2u, 1u, 0u, m[0], m[1]);
	TEST_CHECK(!m[1]->held[1]);
	fr_tick(3u, &t[1], 1u);
	fr_snap(3u, 1u, 1u, m[0], m[2]);
	TEST_CHECK_(g_out.records == 1u, "records %llu", (unsigned long long)g_out.records);
	TEST_CHECK(fr_value(m[2], 1u, "origin.x") == 110u && fr_value(m[2], 1u, "origin.y") == 210u);
	TEST_CHECK_(fr_value(m[2], 1u, "old_origin.x") == 97u && fr_value(m[2], 1u, "old_origin.y") == 198u,
	            "old origin %llu, %llu", (unsigned long long)fr_value(m[2], 1u, "old_origin.x"),
	            (unsigned long long)fr_value(m[2], 1u, "old_origin.y"));
	maps_free(m, 3u);
	TEST_CHECK(close_fixture());
}

/* The world's chain with old_origin fresh, each snapshot compared with what the client is to be shown: the world's
   values, but the fresh ones of an entity whose record starts from the base as the base held them
   (kts_fresh_want). */
static void world_chain_fresh(void)
{
	world_chain_opts(NULL, 8192u, POOL, KC_OPT_FRESH_OLD_ORIGIN);
}

TEST_LIST = {
	{"create_refusals", create_refusals},
	{"ages_and_work_bytes", ages_and_work_bytes},
	{"work_and_staging_taken", work_and_staging_taken},
	{"fixture_baselines", fixture_baselines},
	{"fixture_with_work", fixture_with_work},
	{"world_chain_matches_the_reference", world_chain_matches_the_reference},
	{"world_chain_with_a_full_memo", world_chain_with_a_full_memo},
	{"hold_back_with_a_base", hold_back_with_a_base},
	{"base_parts_capped", base_parts_capped},
	{"part_0_over_credit_still_written", part_0_over_credit_still_written},
	{"level_change_forgets_the_memo", level_change_forgets_the_memo},
	{"level_call_forgets_the_event_index", level_call_forgets_the_event_index},
	{"record_cases_against_the_base", record_cases_against_the_base},
	{"event_due_and_not", event_due_and_not},
	{"unchanged_costs_no_decode", unchanged_costs_no_decode},
	{"changed_rows_are_compared_once", changed_rows_are_compared_once},
	{"base_beyond_history_unused", base_beyond_history_unused},
	{"no_base_max_parts_little_room", no_base_max_parts_little_room},
	{"faults_name_class_and_bytes", faults_name_class_and_bytes},
	{"unsorted_visible_refused", unsorted_visible_refused},
	{"class_not_acknowledged_left_out", class_not_acknowledged_left_out},
	{"fresh_moving_entity", fresh_moving_entity},
	{"fresh_from_zero_and_a_baseline", fresh_from_zero_and_a_baseline},
	{"fresh_class_change_to_a_beam", fresh_class_change_to_a_beam},
	{"fresh_two_starts_one_tick", fresh_two_starts_one_tick},
	{"fresh_player_field", fresh_player_field},
	{"fresh_change_alone_after_the_cut", fresh_change_alone_after_the_cut},
	{"fresh_back_before_the_removal_is_acknowledged", fresh_back_before_the_removal_is_acknowledged},
	{"world_chain_fresh", world_chain_fresh},
	{NULL, NULL}
};
