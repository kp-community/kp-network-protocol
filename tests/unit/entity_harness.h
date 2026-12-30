/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The pair of the entity tests (unit.entity_afresh, unit.entity_return, unit.entity_leave): a real server and a real
   client joined in memory (kpnp_test_repl.h) on a level of the classic profile whose old origin is fresh or not, the
   rows, the view and the ticks the test's own, a second client on request, and the reads of the client's snapshots.
   Include it after acutest.h and the harness headers; each test program has one copy of its state. Not part of the
   library. */

#ifndef KPNP_ENTITY_HARNESS_H
#define KPNP_ENTITY_HARNESS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "client_harness.h"
#include "endpoint/kpnp_server_impl.h"
#include "kpnp_test_alloc.h"
#include "kpnp_test_classic.h"
#include "kpnp_test_repl.h"
#include "kpnp_test_result.h"
#include "server_harness.h"
#include "sm/kpnp_snapenc.h"

#define ROUNDS 10u
#define EDICTS 256u
#define MOVER 255u     /* the entity the cases follow, the highest number: the hold-back keeps it for last */
#define FIRST_FILL 10u /* the entities 10 to MOVER - 1 crowd the snapshot in the cases that hold a record back */
#define STEP_US UINT64_C(10000) /* krepl_pump's step */

/* ---- the pair, on a level whose old origin is fresh ---- */

static krepl g_r;
static kc_profile g_fresh;
static gs_edict g_rows[EDICTS];
static kpnp_class_id g_class_of[EDICTS];
static uint8_t g_afresh[EDICTS];
static kpnp_entity g_vis[EDICTS];
static size_t g_vis_count;
static gs_player g_player;
static uint64_t g_tick;
static size_t g_rows_size;   /* the size the rows say they have; 0: the struct's own */
static const uint8_t *g_marks; /* the rows' afresh */
static size_t g_count;         /* the rows' count */
static bool g_lose;          /* the server's datagrams are lost */
static bool g_lose_acks;     /* the client's datagrams are lost */
static kpnp_snap_num g_base; /* the base the client's latest KPNP_CEV_SNAPSHOT names */
typedef union got_row {
	gs_entity e;
	gs_player p;
} got_row;

static got_row g_got[EDICTS];
static kpnp_entity g_got_e[EDICTS];
static kpnp_class_id g_got_c[EDICTS];
static gs_player g_got_player;

static inline void on_client_event(void *ctx, const kpnp_client_event *e, const kpnp_client *c)
{
	(void)ctx;
	(void)c;
	if (e->kind == KPNP_CEV_SNAPSHOT) {
		g_base = e->u.snapshot.base;
	}
}

static inline bool on_dgram(void *ctx, bool to_client, const sh_out *o)
{
	(void)ctx;
	(void)o;
	return !(to_client ? g_lose : g_lose_acks);
}

static const krepl_hooks HOOKS = {NULL, on_client_event, on_dgram, NULL};

/* ---- a second client ---- */

static const char g_request[] = "\xff\xff\xff\xff"
                                "connect 32 1234 5678 \"\\name\\x\" kpnp=1\n";

/* The second client of the server: its harness on an allocator of its own, its address and connection, and what
   its events said. Its datagrams are carried at the end of each round of krepl_pump (b_round), at the server's
   time. */
typedef struct second_client {
	ch h;
	kpnp_test_alloc alloc;
	kpnp_addr from;
	kpnp_conn_id cid;
	bool on;   /* its datagrams are carried */
	bool lose; /* the server's datagrams to it are lost */
	size_t ready;
	kpnp_level_serial level;
	kpnp_snap_num snap; /* its latest KPNP_CEV_SNAPSHOT, and that snapshot's base */
	kpnp_snap_num base;
} second_client;

static second_client g_b;

static inline void b_round(void *ctx)
{
	sh_out o;

	(void)ctx;
	if (!g_b.on) {
		return;
	}
	while (ch_poll(&g_b.h, &o) == KPNP_OK) {
		(void)sh_dgram(&g_r.s, &g_b.from, kpnp_span_of(o.b, o.n));
	}
	while (sh_poll(&g_r.s, g_b.cid, &o) == KPNP_OK) {
		if (!g_b.lose) {
			(void)ch_dgram(&g_b.h, kpnp_span_of(o.b, o.n));
		}
	}
	while (ch_next(&g_b.h) == KPNP_OK) {
		const kpnp_client_event *e = &g_b.h.ev;

		g_b.ready += e->kind == KPNP_CEV_READY ? 1u : 0u;
		g_b.level = e->kind == KPNP_CEV_LEVEL ? e->u.level.serial : g_b.level;
		if (e->kind == KPNP_CEV_SNAPSHOT) {
			g_b.snap = e->u.snapshot.number;
			g_b.base = e->u.snapshot.base;
		}
	}
	ch_at(&g_b.h, STEP_US);
}

static const krepl_hooks HOOKS_TWO = {NULL, on_client_event, on_dgram, b_round};

static inline kpnp_class_id entity_class(void)
{
	return kpnp_class_id_of((uint32_t)(KC_ENTITY + 1));
}

/* The rows and the view as a new level has them: only the mover is in the client's view; no row is present. */
static inline void rows_clear(void)
{
	memset(g_rows, 0, sizeof g_rows);
	memset(g_class_of, 0, sizeof g_class_of);
	memset(g_afresh, 0, sizeof g_afresh);
	memset(&g_player, 0, sizeof g_player);
	g_vis[0] = kpnp_entity_of(MOVER);
	g_vis_count = 1u;
	g_tick = 0u;
	g_rows_size = 0u;
	g_marks = g_afresh;
	g_count = EDICTS;
	g_lose = false;
	g_lose_acks = false;
	g_base = kpnp_snap_num_of(0u);
}

/* The pair entered in the next level, the profile's with the options opts (KC_OPT_FRESH_OLD_ORIGIN or none), which
   declares the classes from class first on: the entity class is declared later when first is past it. */
static inline void level_from(uint32_t opts, size_t first)
{
	kc_profile_init_opts(&g_fresh, opts);
	TEST_ASSERT(kpnp_server_level_begin(g_r.s.s, &g_fresh.level) == KPNP_OK);
	TEST_ASSERT(kpnp_server_tables(g_r.s.s, g_fresh.table, KC_TABLES) == KPNP_OK);
	TEST_ASSERT(kpnp_server_classes(g_r.s.s, &g_fresh.cls[first], KC_CLASSES - first) == KPNP_OK);
	g_lose = false;
	g_lose_acks = false;
	TEST_ASSERT(krepl_enter(&g_r) == KPNP_OK);
	rows_clear();
}

/* The pair entered in the next level, the profile's with the options opts. */
static inline void level_with(uint32_t opts)
{
	level_from(opts, 0u);
}

/* The pair in the level whose old origin is fresh (opts) or not, the client stating mtu and max_parts (0: the
   harness's). */
static inline void open_with(uint32_t opts, uint32_t mtu, uint32_t max_parts)
{
	TEST_ASSERT(krepl_open_alloc(&g_r, 41u, mtu, max_parts, NULL) == KPNP_OK);
	g_r.hooks = &HOOKS;
	level_with(opts);
}

static inline void open_fresh(uint32_t mtu, uint32_t max_parts)
{
	open_with(KC_OPT_FRESH_OLD_ORIGIN, mtu, max_parts);
}

/* The second client connected to the pair's server, sent its current level, ready and entered. */
static inline void b_join(void)
{
	char line[KPNP_ANSWER_TEXT_MAX + 16u];
	kpnp_connect_req q;
	kpnp_connect_ans ans;
	size_t entered = g_r.sev[KPNP_SEV_ENTER];
	size_t k;

	g_b.h.cfg.alloc = &g_b.alloc.port;
	g_b.h.cfg.level_arena_budget = 0u;
	g_b.from.size = (uint32_t)sizeof g_b.from;
	g_b.from.family = KPNP_AF_LOCAL;
	g_b.from.port = 27902u;
	CHECK_R(ch_create(&g_b.h), KPNP_OK);
	CHECK_R(kc_client_bind(&g_fresh, g_b.h.c), KPNP_OK);
	CHECK_R(ch_word(&g_b.h, sizeof g_request - 1u), KPNP_OK);
	memset(&q, 0, sizeof q);
	q.size = (uint32_t)sizeof q;
	q.request = kpnp_span_of(g_request, sizeof g_request - 1u);
	q.from = &g_b.from;
	memset(&ans, 0, sizeof ans);
	ans.size = (uint32_t)sizeof ans;
	CHECK_R(kpnp_server_connect(g_r.s.s, &q, g_r.s.now, &ans), KPNP_OK);
	TEST_ASSERT(ans.kind == KPNP_ANS_ACCEPT);
	g_b.cid = ans.conn;
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): the next copy adds the tokens and the zero */
	memcpy(line, "client_connect", 14u);
	memcpy(line + 14u, ans.text, (size_t)ans.len + 1u);
	CHECK_R(ch_answer(&g_b.h, KPNP_AIN_CLIENT_CONNECT, line), KPNP_OK);
	g_b.on = true;
	krepl_pump(&g_r, ROUNDS);
	CHECK_R(kpnp_server_level(g_r.s.s, g_b.cid, kpnp_entity_of(kc_player_entity(1u))), KPNP_OK);
	for (k = 0u; k < 100u && g_b.ready == 0u; k++) {
		krepl_pump(&g_r, 1u);
	}
	TEST_ASSERT_(g_b.ready != 0u, "the second client is ready");
	CHECK_R(kpnp_client_enter(g_b.h.c, g_b.level), KPNP_OK);
	for (k = 0u; k < 100u && g_r.sev[KPNP_SEV_ENTER] == entered; k++) {
		krepl_pump(&g_r, 1u);
	}
	TEST_ASSERT_(g_r.sev[KPNP_SEV_ENTER] != entered, "the server takes the second client's ENTER");
}

/* The pair and the second client, on a server of two connections, both in the level whose old origin is fresh. */
static inline void open_two(void)
{
	kc_profile_init_opts(&g_fresh, KC_OPT_FRESH_OLD_ORIGIN);
	memset(&g_b, 0, sizeof g_b);
	ch_config(&g_b.h); /* before the pair's client is made: it resets the harness's allocator */
	kpnp_test_alloc_init(&g_b.alloc, 0u, 0u);
	memset(&g_r, 0, sizeof g_r);
	g_r.conns = 2u;
	TEST_ASSERT(krepl_connect(&g_r, 41u) == KPNP_OK);
	TEST_ASSERT(krepl_enter(&g_r) == KPNP_OK);
	g_r.hooks = &HOOKS_TWO;
	level_with(KC_OPT_FRESH_OLD_ORIGIN);
	b_join();
}

static inline void close_pair(void)
{
	TEST_CHECK(g_r.cev[KPNP_CEV_CLOSED] == 0u);
	TEST_CHECK(krepl_close(&g_r));
}

static inline void close_two(void)
{
	kpnp_client_destroy(g_b.h.c);
	g_b.h.c = NULL;
	g_b.on = false;
	TEST_CHECK(kpnp_test_alloc_clean(&g_b.alloc) && kpnp_test_alloc_drain(&g_b.alloc) == 0u);
	close_pair();
}

/* The mover's row at origin x with old origin px. */
static inline void mover_set(float x, float px)
{
	gs_entity *s = &g_rows[MOVER].s;

	g_class_of[MOVER] = entity_class();
	s->origin[0] = x;
	s->old_origin[0] = px;
}

/* The tick t given to the server: kpnp_server_tick's result. The rows carry g_afresh, the size g_rows_size says. */
static inline kpnp_result tick_only(uint64_t t)
{
	kpnp_rows rows;

	memset(&rows, 0, sizeof rows);
	rows.size = g_rows_size != 0u ? (uint32_t)g_rows_size : (uint32_t)sizeof rows;
	rows.base = &g_rows[0].s;
	rows.stride = sizeof g_rows[0];
	rows.class_of = g_class_of;
	rows.count = g_count;
	rows.afresh = g_marks;
	return kpnp_server_tick(g_r.s.s, kpnp_tick_of(t), &rows);
}

/* The next tick and the snapshot of it of the pair's client and, when it is on, the second client, made and carried
   (not carried to the pair's client while g_lose, nor to the second while g_b.lose). */
static inline void tick_carried(void)
{
	kpnp_view v;

	memset(&v, 0, sizeof v);
	v.size = (uint32_t)sizeof v;
	v.player_class = kpnp_class_id_of((uint32_t)(KC_PLAYER + 1));
	v.player_row = &g_player;
	v.visible = g_vis;
	v.visible_count = g_vis_count;
	g_tick++;
	CHECK_R(tick_only(g_tick), KPNP_OK);
	CHECK_R(kpnp_server_snapshot(g_r.s.s, g_r.cid, &v), KPNP_OK);
	if (g_b.on) {
		CHECK_R(kpnp_server_snapshot(g_r.s.s, g_b.cid, &v), KPNP_OK);
	}
	krepl_pump(&g_r, ROUNDS);
}

/* Snapshot n of client c, read through the public call into g_got; how many entities it holds. */
static inline size_t read_snapshot_of(const kpnp_client *c, kpnp_snap_num n)
{
	kpnp_rows_out out;

	memset(&out, 0, sizeof out);
	out.size = (uint32_t)sizeof out;
	out.player_row = &g_got_player;
	out.entities = g_got_e;
	out.class_of = g_got_c;
	out.rows = g_got;
	out.row_stride = sizeof g_got[0];
	out.capacity = EDICTS;
	CHECK_R(kpnp_client_snapshot_read(c, n, &out), KPNP_OK);
	return out.count;
}

/* The pair's client's latest snapshot (read_snapshot_of). */
static inline size_t read_snapshot(void)
{
	return read_snapshot_of(g_r.c.c, g_r.snap);
}

/* The mover in snapshot n of client c: its origin and old origin into *x and *px; false when it holds none. */
static inline bool mover_read_of(const kpnp_client *c, kpnp_snap_num n, float *x, float *px)
{
	size_t k = read_snapshot_of(c, n);
	size_t i;

	for (i = 0u; i < k; i++) {
		if (g_got_e[i].v == MOVER) {
			*x = g_got[i].e.origin[0];
			*px = g_got[i].e.old_origin[0];
			return true;
		}
	}
	return false;
}

/* The mover in the pair's client's latest snapshot (mover_read_of). */
static inline bool mover_read(float *x, float *px)
{
	return mover_read_of(g_r.c.c, g_r.snap, x, px);
}

/* Snapshot n of client c holds the mover at x, from old origin px. */
static inline bool mover_shows_of(const kpnp_client *c, kpnp_snap_num n, float x, float px)
{
	float gx = 0.0f;
	float gpx = 0.0f;
	bool held = mover_read_of(c, n, &gx, &gpx);

	TEST_CHECK_(held, "snapshot %llu holds the mover", (unsigned long long)n.v);
	if (!held) {
		return false;
	}
	TEST_CHECK_(gx == x && gpx == px, "snapshot %llu: origin %g from %g, want %g from %g", (unsigned long long)n.v,
	            (double)gx, (double)gpx, (double)x, (double)px);
	return gx == x && gpx == px;
}

/* The pair's client's latest snapshot holds the mover at x, from old origin px. */
static inline bool mover_shows(float x, float px)
{
	return mover_shows_of(g_r.c.c, g_r.snap, x, px);
}

/* The second client's latest snapshot holds the mover at x, from old origin px. */
static inline bool b_shows(float x, float px)
{
	return mover_shows_of(g_b.h.c, g_b.snap, x, px);
}

/* The visible list: every entity from FIRST_FILL to the mover. */
static inline void vis_all(void)
{
	size_t n = 0u;
	uint32_t e;

	for (e = FIRST_FILL; e <= MOVER; e++) {
		g_vis[n++] = kpnp_entity_of(e);
	}
	g_vis_count = n;
}

/* The entities between FIRST_FILL and the mover at the positions of round k, every one of them changed since round
   k - 1. */
static inline void fillers_move(uint64_t k)
{
	uint32_t e;

	for (e = FIRST_FILL; e < MOVER; e++) {
		float *o = g_rows[e].s.origin;

		g_class_of[e] = entity_class();
		o[0] = (float)((k * 3u + e) % 512u);
		o[1] = (float)((k * 5u + e) % 512u);
		o[2] = (float)((k * 7u + e) % 512u);
	}
}

/* The visible list: the entities FIRST_FILL up to FIRST_FILL + fillers - 1, and the mover. */
static inline void vis_fillers(size_t fillers)
{
	size_t n = 0u;
	uint32_t e;

	for (e = FIRST_FILL; e < FIRST_FILL + fillers; e++) {
		g_vis[n++] = kpnp_entity_of(e);
	}
	g_vis[n++] = kpnp_entity_of(MOVER);
	g_vis_count = n;
}

/* The pair opened (by the caller) with the least mtu and one part: a snapshot holds a few of the 245 entities that
   change at every tick; the mover is the entity that comes last. Every entity reaches the client, those that do not
   fit one snapshot in turn, and the mover at x 100 from old origin 0 is acknowledged and held in steady state by the
   client. */
static inline void crowd_run(void)
{
	size_t k;

	vis_all();
	mover_set(100.0f, 0.0f);
	fillers_move(0u);
	for (k = 0u; k < 200u; k++) {
		tick_carried();
		if (read_snapshot() == g_vis_count) {
			break;
		}
	}
	TEST_ASSERT_(k < 200u, "the client holds every entity");
	for (k = 1u; k <= 12u; k++) {
		fillers_move(k);
		tick_carried();
	}
}

/* The pair on a level of opts (KC_OPT_FRESH_OLD_ORIGIN or none), settled as crowd_run has it. */
static inline void crowd_settled_with(uint32_t opts)
{
	open_with(opts, KPNP_MTU_MIN, 1u);
	crowd_run();
}

/* The pair on the level whose old origin is fresh, settled. */
static inline void crowd_settled(void)
{
	crowd_settled_with(KC_OPT_FRESH_OLD_ORIGIN);
}

/* The classes the level of the pair has but the entity class, declared first and sent to the client: the entity class
   is declared later, with kpnp_server_classes. */
static inline void level_without_entity_class(uint32_t opts)
{
	level_from(opts, KC_PLAYER);
}

/* The entity class declared and sent to the client, which then has it. */
static inline void declare_entity_class(void)
{
	TEST_ASSERT(kpnp_server_classes(g_r.s.s, &g_fresh.cls[KC_ENTITY], 1u) == KPNP_OK);
	krepl_pump(&g_r, 4u * ROUNDS);
}

/* The mover as the next tick has it, in the client's view (the one entity of the view) or not. */
static inline void step_view(float x, float px, bool in_view)
{
	mover_set(x, px);
	g_vis_count = in_view ? 1u : 0u;
	tick_carried();
}

/* The encoder has hold-back's memory (a work array) or has not: which of the rule's two callers runs. */
static inline bool hold_back_memory(void)
{
	return kpnp_snapenc_entities(g_r.s.s->enc) != 0u;
}

/* What a caller's tick_store_budget gives the store's encoder at the first tick. */
typedef enum budget_effect {
	BUDGET_NOMEM,    /* the tick is refused: the budget holds no store */
	BUDGET_UNRANKED, /* the tick is taken, the encoder has no hold-back memory */
	BUDGET_RANKED    /* the tick is taken, with hold-back's memory */
} budget_effect;

/* The statistics of the server's store now. */
static inline kpnp_tickstore_stats store_stats(void)
{
	kpnp_tickstore_stats st;

	memset(&st, 0, sizeof st);
	kpnp_tickstore_stats_get(kpnp_srv_ticks(g_r.s.s), &st);
	return st;
}

/* The bytes of presence for the server's slots and the store's entity numbers. */
static inline size_t presence_part(void)
{
	kpnp_tickstore_config cfg;

	memset(&cfg, 0, sizeof cfg);
	cfg.clients = g_r.s.s->n_slots;
	cfg.entities = g_r.s.s->ts_entities;
	return kpnp_tickstore_presence_bytes(&cfg);
}

/* The bytes presence takes and the store's fixed part at the first tick of the last effect_of that took one. */
static size_t g_presence_seen;
static size_t g_fixed_seen;

#define SHARE_STEP 256u /* the step, in bytes, in which least_share finds a store share */

/* The caller's tick_store_budget that leaves the store share bytes beside the level blocks; set before the first
   tick. */
static inline void set_store_share(size_t share)
{
	kpnp_server *s = g_r.s.s;

	s->tick_budget = share + 2u * s->max_conn * s->block_budget;
}

/* The effect of a tick_store_budget that leaves the store "share" bytes, at the first tick of a level of opts on a
   server of conns connections. */
static inline budget_effect effect_of(uint32_t opts, size_t conns, size_t share)
{
	budget_effect e = BUDGET_NOMEM;

	memset(&g_r, 0, sizeof g_r);
	g_r.conns = conns;
	TEST_ASSERT(krepl_connect(&g_r, 41u) == KPNP_OK);
	TEST_ASSERT(krepl_enter(&g_r) == KPNP_OK);
	g_r.hooks = &HOOKS;
	level_with(opts);
	set_store_share(share);
	if (tick_only(1u) == KPNP_OK) {
		e = hold_back_memory() ? BUDGET_RANKED : BUDGET_UNRANKED;
		g_presence_seen = presence_part();
		g_fixed_seen = store_stats().fixed_bytes;
	}
	close_pair();
	return e;
}

/* The least share, in steps of SHARE_STEP, from which a level of opts has at least the effect "least". */
static inline size_t least_share(uint32_t opts, size_t conns, budget_effect least)
{
	size_t lo = 0u;
	size_t hi = (size_t)8 << 20;

	TEST_ASSERT(effect_of(opts, conns, lo) < least && effect_of(opts, conns, hi) >= least);
	while (hi - lo > SHARE_STEP) {
		size_t mid = lo + (hi - lo) / 2u;

		if (effect_of(opts, conns, mid) >= least) {
			hi = mid;
		} else {
			lo = mid;
		}
	}
	return hi;
}

/* The most share, in steps of SHARE_STEP, that holds the store but gives the encoder no hold-back memory, on a level
   whose old origin is fresh and a server of one connection. */
static inline size_t unranked_share(void)
{
	size_t share = least_share(KC_OPT_FRESH_OLD_ORIGIN, 1u, BUDGET_RANKED) - SHARE_STEP;

	TEST_ASSERT(effect_of(KC_OPT_FRESH_OLD_ORIGIN, 1u, share) == BUDGET_UNRANKED);
	return share;
}

/* The class the pair's client's latest snapshot gives the mover; UINT32_MAX when it holds none. */
static inline uint32_t mover_class_read(void)
{
	size_t k = read_snapshot();
	size_t i;

	for (i = 0u; i < k; i++) {
		if (g_got_e[i].v == MOVER) {
			return g_got_c[i].v;
		}
	}
	return UINT32_MAX;
}

#define SECOND_CLASS 5u /* the number of the second entity class a case declares */

static kpnp_field_desc g_desc2[KC_MAX_FIELDS];
static kpnp_class_desc g_cls2;

/* A second entity class of the level, with the fields of the first (the old origin fresh or not), declared and, when
   pump is set, sent to the client and acknowledged. */
static inline void declare_second_class(bool fresh, bool pump)
{
	size_t i;

	g_cls2 = g_fresh.cls[KC_ENTITY];
	memcpy(g_desc2, g_fresh.desc[KC_ENTITY], sizeof g_desc2);
	for (i = 0u; i < g_cls2.field_count; i++) {
		if (strncmp(g_desc2[i].bind->name, "old_origin", 10u) == 0) {
			g_desc2[i].flags = fresh ? (g_desc2[i].flags | KPNP_FIELD_FRESH)
			                         : (g_desc2[i].flags & ~(uint64_t)KPNP_FIELD_FRESH);
		}
	}
	g_cls2.id = kpnp_class_id_of(SECOND_CLASS);
	g_cls2.name = "kp.entity2";
	g_cls2.fields = g_desc2;
	TEST_ASSERT(kpnp_server_classes(g_r.s.s, &g_cls2, 1u) == KPNP_OK);
	if (pump) {
		krepl_pump(&g_r, 4u * ROUNDS);
	}
}

#endif
