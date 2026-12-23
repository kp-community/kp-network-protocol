/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.snapenc_base: the snapshot encoder's records that start from a baseline (8.5), on the encoder's fixture
   (kpnp_test_snapenc.h). A record refers to an entity's baseline only once the client has acknowledged its
   BASELINE (the declaration number at most decl_acked; with no numbers, never), the baseline is of the entity's
   class, and the record is shorter that way (a tie starts from zero), computed again when the record from zero
   overwrote it and neither was remembered. An entity without a baseline, one past the numbers given, and one at or
   above the client's max_entities (which closes the snapshot first) start from zero. Every snapshot is applied by
   the reference model, which holds the baselines, and the maps are those of the same snapshot made with no
   baseline acknowledged. The baseline rows fetched do not grow with the clients that share a record, and baselines
   save bytes on the classic world. The snapshots are dumped for the second codec (xcodec.repl,
   snapenc-base-*.txt). */

#include <stdio.h>
#include <string.h>

#include "acutest.h"
#include "codec/kpnp_rowpack.h"
#include "kpnp_test_result.h"
#include "kpnp_test_snapenc.h"
#include "sm/kpnp_snapenc_impl.h"

#define BUDGET ((size_t)32 << 20)
#define MAX_ENTITIES 1024u
#define POOL ((size_t)1 << 20)
#define SALT 100u    /* entity e's frame in kts_tick: SALT + e */
#define ENTITIES 8u  /* entities 1 to 8 of the tick */
#define CLIENTS 64u
#define SHARED 16u   /* entities with a baseline, shared by the clients */
#define WHY 256u

static kts *g;
static kpnp_snapenc_out g_out;
static kpnp_entity g_vis[MAX_ENTITIES];
static kpnp_wval g_row[KC_MAX_FIELDS];
static uint8_t g_first[KTS_OUT_BYTES];

/* The fixture for clients, with pool bytes to remember records in. */
static bool open_pool(size_t clients, size_t pool)
{
	kts_config c;
	bool ok;

	memset(&c, 0, sizeof c);
	c.budget = BUDGET;
	c.clients = clients;
	c.entities = MAX_ENTITIES;
	c.max_entities = MAX_ENTITIES;
	c.slots = 8192u;
	c.pool_bytes = pool;
	ok = kts_open(&g, &c);
	TEST_CHECK_(ok, "the fixture opens");
	return ok;
}

static bool open_clients(size_t clients)
{
	return open_pool(clients, POOL);
}

static kref_map *map_new(void)
{
	return kref_map_create(MAX_ENTITIES, KC_MAX_FIELDS, (size_t)MAX_ENTITIES * 2u * GS_BYTES_CAP + 4096u);
}

static kpnp_snapenc_stats stats(void)
{
	kpnp_snapenc_stats st;

	memset(&st, 0, sizeof st);
	kpnp_snapenc_stats_get(g->enc, &st);
	return st;
}

/* The entity class's row of frame; every other field zero. */
static const kpnp_wval *frame_row(uint64_t frame)
{
	memset(g_row, 0, sizeof g_row);
	g_row[0].v = frame;
	return g_row;
}

static bool baseline(uint32_t e, uint32_t cls, uint64_t frame, uint32_t decl)
{
	return kts_baseline(g, kpnp_entity_of(e), kpnp_class_id_of(cls), frame_row(frame), decl);
}

/* The input of client's snapshot number with no base, entities 1 to n visible, decl_acked acked. */
static kpnp_snapenc_in in_of(size_t client, uint64_t number, uint32_t acked, size_t n)
{
	kpnp_snapenc_in in = kts_in(g, client, number, 0u);
	size_t e;

	for (e = 1u; e <= n; e++) {
		g_vis[e - 1u] = kpnp_entity_of((uint32_t)e);
	}
	in.visible = g_vis;
	in.visible_count = n;
	in.decl_acked = acked;
	return in;
}

static size_t snap_bytes(const kpnp_snapenc_out *o)
{
	return o->parts != 0u ? o->part_end[o->parts - 1u] : 0u;
}

/* Snapshot in made, applied by the reference model into m and dumped; its bytes, 0 when it was not made. */
static size_t make_apply(const kpnp_snapenc_in *in, kref_map *m, FILE *dump)
{
	kpnp_result r = kpnp_snapenc_make(g->enc, g->ts, in, &g_out);

	TEST_CHECK_(r == KPNP_OK, "snapshot %llu: %s", (unsigned long long)in->number.v, kpnp_result_name(r));
	if (r != KPNP_OK) {
		return 0u;
	}
	TEST_CHECK_(kts_apply(g, &g_out, NULL, m) == KREF_OK, "snapshot %llu applied", (unsigned long long)in->number.v);
	kts_dump_snap(g, dump, in, &g_out, m);
	return snap_bytes(&g_out);
}

/* Both maps hold the same entities and values. */
static void same_maps(const kref_map *a, const kref_map *b)
{
	char why[WHY] = "";

	TEST_CHECK_(kref_map_equal(g->model, a, b, why, sizeof why), "%.200s", why);
}

/* The case closed: the fixture's allocator holds nothing and no call failed. */
static void close_case(kref_map *a, kref_map *b, FILE *dump)
{
	if (dump != NULL) {
		fclose(dump);
	}
	kref_map_destroy(a);
	kref_map_destroy(b);
	TEST_CHECK(kts_close());
}

/* REQ-BASELINE-003: entity 5's baseline, number 3, unused while decl_acked is 2 (no row fetched), used once it is
   3, and the snapshot is shorter and holds the same. */
static void used_once_acknowledged(void)
{
	kref_map *m[2] = {map_new(), map_new()};
	FILE *dump;
	kpnp_snapenc_in in;
	size_t without;
	size_t with;

	TEST_ASSERT(m[0] != NULL && m[1] != NULL);
	if (!open_clients(2u)) {
		close_case(m[0], m[1], NULL);
		return;
	}
	TEST_CHECK(baseline(5u, KC_ENTITY + 1u, SALT + 5u, 3u));
	dump = kts_dump_open(g, "base-acked");
	kts_tick(g, 1u, g->cls[KC_ENTITY + 1u], ENTITIES, SALT);
	in = in_of(0u, 1u, 2u, ENTITIES);
	without = make_apply(&in, m[0], dump);
	TEST_CHECK(stats().from_baseline == 0u && stats().baseline_rows == 0u);
	in = in_of(1u, 2u, 3u, ENTITIES);
	with = make_apply(&in, m[1], dump);
	TEST_CHECK_(stats().from_baseline == 1u && stats().baseline_rows == 1u, "from_baseline %llu, rows %llu",
	            (unsigned long long)stats().from_baseline, (unsigned long long)stats().baseline_rows);
	TEST_CHECK_(with < without, "%llu bytes with the baseline, %llu without", (unsigned long long)with,
	            (unsigned long long)without);
	same_maps(m[0], m[1]);
	close_case(m[0], m[1], dump);
}

/* With no numbers (baseline_decl NULL) there is no baseline to refer to: every fresh record starts from zero with
   no row fetched, whatever is acknowledged, and the snapshot at decl_acked 1 is the one at 0, byte for byte. */
static void no_numbers_no_baseline(void)
{
	kref_map *m[2] = {map_new(), map_new()};
	FILE *dump;
	kpnp_snapenc_in in;
	size_t without;

	TEST_ASSERT(m[0] != NULL && m[1] != NULL);
	if (!open_clients(2u)) {
		close_case(m[0], m[1], NULL);
		return;
	}
	TEST_CHECK(baseline(5u, KC_ENTITY + 1u, SALT + 5u, 1u));
	dump = kts_dump_open(g, "base-none");
	kts_tick(g, 1u, g->cls[KC_ENTITY + 1u], ENTITIES, SALT);
	in = in_of(0u, 1u, 0u, ENTITIES);
	in.baseline_decl = NULL;
	in.baseline_count = 0u;
	without = make_apply(&in, m[0], dump);
	memcpy(g_first, g->out, without); /* NOLINT: without is at most the out buffer the snapshot was written to */
	TEST_CHECK(stats().from_baseline == 0u && stats().baseline_rows == 0u);
	in = in_of(1u, 1u, 1u, ENTITIES);
	in.baseline_decl = NULL;
	in.baseline_count = 0u;
	TEST_CHECK(make_apply(&in, m[1], dump) == without && memcmp(g_first, g->out, without) == 0);
	TEST_CHECK_(stats().from_baseline == 0u && stats().baseline_rows == 0u, "from_baseline %llu, rows %llu",
	            (unsigned long long)stats().from_baseline, (unsigned long long)stats().baseline_rows);
	same_maps(m[0], m[1]);
	close_case(m[0], m[1], dump);
}

/* With no room to remember a record (pool_bytes 0), entity 5's record from its acknowledged baseline, the shorter,
   is overwritten in the scratch by the record from zero and computed again: its baseline row is fetched twice, it
   is used, and the snapshot holds the same as the one with nothing acknowledged. */
static void scratch_overwritten_not_remembered(void)
{
	kref_map *m[2] = {map_new(), map_new()};
	FILE *dump;
	kpnp_snapenc_in in;
	size_t without;
	size_t with;

	TEST_ASSERT(m[0] != NULL && m[1] != NULL);
	if (!open_pool(2u, 0u)) {
		close_case(m[0], m[1], NULL);
		return;
	}
	TEST_CHECK(baseline(5u, KC_ENTITY + 1u, SALT + 5u, 3u));
	dump = kts_dump_open(g, "base-scratch");
	kts_tick(g, 1u, g->cls[KC_ENTITY + 1u], ENTITIES, SALT);
	in = in_of(0u, 1u, 2u, ENTITIES);
	without = make_apply(&in, m[0], dump);
	TEST_CHECK(stats().from_baseline == 0u && stats().baseline_rows == 0u);
	in = in_of(1u, 2u, 3u, ENTITIES);
	with = make_apply(&in, m[1], dump);
	TEST_CHECK_(stats().from_baseline == 1u && stats().baseline_rows == 2u && stats().not_remembered > 0u,
	            "from_baseline %llu, rows %llu, not remembered %llu", (unsigned long long)stats().from_baseline,
	            (unsigned long long)stats().baseline_rows, (unsigned long long)stats().not_remembered);
	TEST_CHECK_(with < without, "%llu bytes with the baseline, %llu without", (unsigned long long)with,
	            (unsigned long long)without);
	same_maps(m[0], m[1]);
	close_case(m[0], m[1], dump);
}

/* A baseline of another class than the entity's, and a number with no baseline behind it (start_of KPNP_EMPTY):
   each fetched once, neither used; the snapshot is the one with nothing acknowledged, byte for byte. */
static void other_class_and_none(void)
{
	kref_map *m[2] = {map_new(), map_new()};
	size_t without;
	kpnp_snapenc_in in;

	TEST_ASSERT(m[0] != NULL && m[1] != NULL);
	if (!open_clients(2u)) {
		close_case(m[0], m[1], NULL);
		return;
	}
	TEST_CHECK(baseline(5u, KTS_CLASS_ENTITY2, SALT + 5u, 2u));
	g->baseline_decl[6] = 2u; /* a number, and no baseline start_of knows */
	kts_tick(g, 1u, g->cls[KC_ENTITY + 1u], ENTITIES, SALT);
	in = in_of(0u, 1u, 0u, ENTITIES);
	without = make_apply(&in, m[0], NULL);
	memcpy(g_first, g->out, without); /* NOLINT: without is at most the out buffer the snapshot was written to */
	in = in_of(1u, 1u, 2u, ENTITIES);
	TEST_CHECK(make_apply(&in, m[1], NULL) == without && memcmp(g_first, g->out, without) == 0);
	TEST_CHECK_(stats().from_baseline == 0u && stats().baseline_rows == 2u, "from_baseline %llu, rows %llu",
	            (unsigned long long)stats().from_baseline, (unsigned long long)stats().baseline_rows);
	same_maps(m[0], m[1]);
	close_case(m[0], m[1], NULL);
}

/* baseline_decl is read below baseline_count only: entity 5, past it, starts from zero with no row fetched; entity
   4, below it, from its baseline. */
static void past_the_numbers_given(void)
{
	kref_map *m[2] = {map_new(), map_new()};
	FILE *dump;
	kpnp_snapenc_in in;

	TEST_ASSERT(m[0] != NULL && m[1] != NULL);
	if (!open_clients(2u)) {
		close_case(m[0], m[1], NULL);
		return;
	}
	TEST_CHECK(baseline(4u, KC_ENTITY + 1u, SALT + 4u, 2u));
	TEST_CHECK(baseline(5u, KC_ENTITY + 1u, SALT + 5u, 3u));
	dump = kts_dump_open(g, "base-count");
	kts_tick(g, 1u, g->cls[KC_ENTITY + 1u], ENTITIES, SALT);
	in = in_of(0u, 1u, 0u, ENTITIES);
	(void)make_apply(&in, m[0], dump);
	in = in_of(1u, 2u, 3u, ENTITIES);
	in.baseline_count = 5u; /* entities 0 to 4 */
	(void)make_apply(&in, m[1], dump);
	TEST_CHECK_(stats().from_baseline == 1u && stats().baseline_rows == 1u, "from_baseline %llu, rows %llu",
	            (unsigned long long)stats().from_baseline, (unsigned long long)stats().baseline_rows);
	same_maps(m[0], m[1]);
	close_case(m[0], m[1], dump);
}

/* A baseline whose record is longer than the one from zero (it would clear four fields), and one whose record is
   as long (a frame of its own, sent either way): both fetched, neither used. The tie cannot be told from a longer
   record by the bytes alone; its twin, a baseline whose frame is the tick's, is used (used_once_acknowledged). */
static void longer_and_tie_start_from_zero(void)
{
	kref_map *m[2] = {map_new(), map_new()};
	const kpnp_class *c;
	size_t without;
	size_t set = 0u;
	size_t i;
	FILE *dump;
	kpnp_snapenc_in in;

	TEST_ASSERT(m[0] != NULL && m[1] != NULL);
	if (!open_clients(2u)) {
		close_case(m[0], m[1], NULL);
		return;
	}
	c = g->cls[KC_ENTITY + 1u];
	(void)frame_row(SALT + 5u);
	for (i = 1u; i < c->field_count && set < 4u; i++) {
		if (c->fields[i].form == 0u && c->fields[i].enc <= 1u && i != kpnp_rowpack_kept_out(c)) {
			g_row[i].v = 1u;
			set++;
		}
	}
	TEST_ASSERT(set == 4u);
	TEST_CHECK(kts_baseline(g, kpnp_entity_of(5u), c->id, g_row, 2u));
	TEST_CHECK(baseline(6u, KC_ENTITY + 1u, 3u, 2u)); /* frame 3 where the tick has 106 */
	dump = kts_dump_open(g, "base-longer");
	kts_tick(g, 1u, c, ENTITIES, SALT);
	in = in_of(0u, 1u, 0u, ENTITIES);
	without = make_apply(&in, m[0], dump);
	in = in_of(1u, 2u, 2u, ENTITIES);
	TEST_CHECK(make_apply(&in, m[1], dump) == without);
	TEST_CHECK_(stats().from_baseline == 0u && stats().baseline_rows == 2u, "from_baseline %llu, rows %llu",
	            (unsigned long long)stats().from_baseline, (unsigned long long)stats().baseline_rows);
	same_maps(m[0], m[1]);
	close_case(m[0], m[1], dump);
}

/* 64 clients of one tick, each with SHARED entities' baselines acknowledged: each record is computed once, from
   zero and from its baseline, and each baseline row fetched once, whatever the clients (the memo has room). */
static void rows_flat_over_clients(void)
{
	kref_map *m[2] = {map_new(), map_new()};
	kpnp_snapenc_stats first;
	kpnp_snapenc_stats st;
	size_t client;
	uint32_t e;

	TEST_ASSERT(m[0] != NULL && m[1] != NULL);
	if (!open_clients(CLIENTS)) {
		close_case(m[0], m[1], NULL);
		return;
	}
	for (e = 1u; e <= SHARED; e++) {
		TEST_CHECK(baseline(e, KC_ENTITY + 1u, SALT + e, e));
	}
	kts_tick(g, 1u, g->cls[KC_ENTITY + 1u], SHARED, SALT);
	memset(&first, 0, sizeof first);
	for (client = 0u; client < CLIENTS; client++) {
		kpnp_snapenc_in in = in_of(client, 1u, SHARED, SHARED);

		(void)make_apply(&in, m[client & 1u], NULL);
		if (client == 0u) {
			first = stats();
		}
	}
	st = stats();
	TEST_CHECK_(first.baseline_rows == SHARED && st.baseline_rows == SHARED, "rows %llu after one client, %llu after %u",
	            (unsigned long long)first.baseline_rows, (unsigned long long)st.baseline_rows, (unsigned)CLIENTS);
	TEST_CHECK(first.records_encoded == 2u * SHARED && st.records_encoded == first.records_encoded);
	TEST_CHECK(st.not_remembered == 0u && st.from_baseline == (uint64_t)CLIENTS * SHARED);
	same_maps(m[0], m[1]);
	close_case(m[0], m[1], NULL);
}

/* An entity at or above the client's max_entities, its baseline acknowledged: the client was not sent the
   baseline, and no record refers to it, because the entity's number closes the snapshot before any record. */
static void past_max_entities_closes_first(void)
{
	kpnp_snapenc_in in;

	if (!open_clients(1u)) {
		TEST_CHECK(kts_close());
		return;
	}
	TEST_CHECK(baseline(9u, KC_ENTITY + 1u, SALT + 9u, 2u));
	g->ctx.max_entities = 9u; /* entities 0 to 8 */
	kts_tick(g, 1u, g->cls[KC_ENTITY + 1u], 9u, SALT);
	in = in_of(0u, 1u, 2u, 9u);
	CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_E_LIMIT);
	TEST_CHECK(g_out.fault.what == KPNP_SNAPENC_FAULT_ENTITY && g_out.fault.entity.v == 9u &&
	           g_out.fault.limit == 9u);
	TEST_CHECK(stats().baseline_rows == 0u && stats().from_baseline == 0u && stats().snapshots == 0u &&
	           stats().records_encoded == 0u);
	TEST_CHECK(kts_close());
}

/* ---- the classic world ---- */

typedef struct world_run {
	kc_world *w;
	kref_map *want;
	kref_map *have[2][2]; /* by client, by step */
	size_t bytes[2];      /* by client */
	FILE *dump;
} world_run;

/* A baseline for every entity the world has at its first tick, of its row then; numbers 2 and on. */
static void world_baselines(const kc_world *w)
{
	kpnp_rows rows;
	uint32_t decl = 2u;
	size_t e;

	kc_world_rows(w, &rows);
	for (e = 1u; e < rows.count && e < KC_MAX_EDICTS; e++) {
		kpnp_wval row[KC_MAX_FIELDS];

		if (rows.class_of[e].v == 0u) {
			continue;
		}
		memset(row, 0, sizeof row);
		CHECK_R(kpnp_bind_from_row(g->bind[KC_ENTITY], (const uint8_t *)rows.base + e * rows.stride, row), KPNP_OK);
		TEST_CHECK(kts_baseline(g, kpnp_entity_of((uint32_t)e), g->cls[KC_ENTITY + 1u]->id, row, decl++));
	}
}

/* One step's snapshot of client 0's view for client c (0: nothing acknowledged, 1: every baseline), against the
   model. */
static void world_snapshot(world_run *x, size_t c, unsigned step)
{
	kref_map *now = x->have[c][step & 1u];
	kref_map *before = x->have[c][(step + 1u) & 1u];
	uint64_t acked = step % 5u == 0u ? 0u : step - 1u;
	kpnp_snapenc_in in = kts_in(g, c, step, acked);
	char why[WHY] = "";

	kts_world_view(g, x->w, 0u, &in);
	in.decl_acked = c == 0u ? 0u : UINT32_MAX;
	in.has_last = step > 1u;
	in.last_tick = kpnp_tick_of(x->w->tick);
	CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
	TEST_ASSERT(kts_apply(g, &g_out, g_out.base.v != 0u ? before : NULL, now) == KREF_OK);
	TEST_CHECK_(kref_map_equal(g->model, x->want, now, why, sizeof why), "client %u snapshot %u: %.200s",
	            (unsigned)c, step, why);
	x->bytes[c] += snap_bytes(&g_out);
	if (c == 1u) {
		kts_dump_snap(g, x->dump, &in, &g_out, now);
	}
}

/* The classic world's snapshots for two clients of one view, one with every baseline acknowledged: the same maps,
   and fewer bytes with baselines. */
static void world_bytes_saved(void)
{
	kc_world_config wc = {0x5EED0402u, 4u, 160u, 60u, 512u, {0}};
	world_run x;
	unsigned step;
	size_t i;

	memset(&x, 0, sizeof x);
	if (!open_clients(2u)) {
		TEST_CHECK(kts_close());
		return;
	}
	x.w = kc_world_create(&wc);
	x.want = map_new();
	for (i = 0u; i < 4u; i++) {
		x.have[i / 2u][i % 2u] = map_new();
	}
	TEST_ASSERT(x.w != NULL && x.want != NULL && x.have[0][0] != NULL && x.have[0][1] != NULL &&
	            x.have[1][0] != NULL && x.have[1][1] != NULL);
	kc_world_step(x.w);
	world_baselines(x.w);
	x.dump = kts_dump_open(g, "base-world");
	for (step = 1u; step <= 20u; step++) {
		if (step > 1u) {
			kc_world_step(x.w);
		}
		kts_world_tick(g, x.w);
		TEST_ASSERT(kc_client_wire(x.w, &g->profile, 0u, x.want) == KREF_OK);
		world_snapshot(&x, 0u, step);
		world_snapshot(&x, 1u, step);
	}
	TEST_CHECK_(x.bytes[1] < x.bytes[0] && stats().from_baseline != 0u,
	            "%llu bytes with baselines (%llu records from one), %llu without", (unsigned long long)x.bytes[1],
	            (unsigned long long)stats().from_baseline, (unsigned long long)x.bytes[0]);
	if (x.dump != NULL) {
		fclose(x.dump);
	}
	for (i = 0u; i < 4u; i++) {
		kref_map_destroy(x.have[i / 2u][i % 2u]);
	}
	kref_map_destroy(x.want);
	kc_world_destroy(x.w);
	TEST_CHECK(kts_close());
}

/* 7.6: a baseline whose greatest entity field value is at or above the client's max_entities was left out for it,
   though its number is acknowledged: the record starts from zero. Value 7 (max_entities - 1) is sent; 8 and 9 are
   not; a figure past baseline_most_count is none. */
static void left_out_by_field_value(void)
{
	static const uint32_t decl[4] = {0u, 1u, 1u, 1u};
	static const uint32_t most[4] = {0u, 7u, 8u, 9u};
	kpnp_rec_ctx ctx;
	kpnp_snapenc_in in;

	memset(&ctx, 0, sizeof ctx);
	ctx.max_entities = 8u;
	memset(&in, 0, sizeof in);
	in.ctx = &ctx;
	in.baseline_decl = decl;
	in.baseline_count = 4u;
	in.decl_acked = 1u;
	in.baseline_most = most;
	in.baseline_most_count = 4u;
	TEST_CHECK(kpnp_snapenc_fresh_start(&in, kpnp_entity_of(1u)) == KPNP_START_BASELINE);
	TEST_CHECK(kpnp_snapenc_fresh_start(&in, kpnp_entity_of(2u)) == KPNP_START_ZERO);
	TEST_CHECK(kpnp_snapenc_fresh_start(&in, kpnp_entity_of(3u)) == KPNP_START_ZERO);
	in.baseline_most_count = 2u;
	TEST_CHECK(kpnp_snapenc_fresh_start(&in, kpnp_entity_of(3u)) == KPNP_START_BASELINE);
	in.baseline_most = NULL;
	in.baseline_most_count = 0u;
	TEST_CHECK(kpnp_snapenc_fresh_start(&in, kpnp_entity_of(2u)) == KPNP_START_BASELINE);
}

TEST_LIST = {
	{"used_once_acknowledged", used_once_acknowledged},
	{"no_numbers_no_baseline", no_numbers_no_baseline},
	{"scratch_overwritten_not_remembered", scratch_overwritten_not_remembered},
	{"other_class_and_none", other_class_and_none},
	{"past_the_numbers_given", past_the_numbers_given},
	{"longer_and_tie_start_from_zero", longer_and_tie_start_from_zero},
	{"rows_flat_over_clients", rows_flat_over_clients},
	{"past_max_entities_closes_first", past_max_entities_closes_first},
	{"world_bytes_saved", world_bytes_saved},
	{"left_out_by_field_value", left_out_by_field_value},
	{NULL, NULL}
};
