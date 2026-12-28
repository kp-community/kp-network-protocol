/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.entity_afresh: an entity's record afresh (8.2, 16) through the public calls of a real server and a real client
   joined in memory (kpnp_test_repl.h), on a level of the classic profile whose old_origin.x, .y and .z are declared
   fresh, the rows the test's own, and the tick store's marks read white-box (INTERNAL). A caller that marks the row of
   an entity (kpnp_rows.afresh) gives every client whose base holds an older row of it the record afresh, head bit 1,
   so the client holds the fresh fields of the row: every snapshot while the mark is made each tick; for the client
   whose snapshots were lost, the next it receives, while a second client of the same ticks that received them gets
   ordinary records; for a row equal to the tick before's, which the store copies; and for the client whose snapshot
   held the record back, the record it is then sent. A client whose base holds the row of the mark's tick, or a later
   one, gets an ordinary record, whose fresh fields stay as the client holds them, though the mark is of the tick
   before and the row has not changed since. Unmarked, the client keeps the value of its entry. Then the walk's
   rules: the byte of an absent row is not read, nor a byte past the rows' count, the first entity number is marked as
   any, a byte above 1 refuses the tick whole and keeps no mark, afresh NULL and a caller of the first size of
   kpnp_rows mark nothing, and a level begins with no mark. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "acutest.h"
#include "client_harness.h"
#include "endpoint/kpnp_server_impl.h"
#include "kpnp_test_alloc.h"
#include "kpnp_test_repl.h"
#include "kpnp_test_result.h"
#include "sm/kpnp_tickstore.h"

#define ROUNDS 10u
#define EDICTS 256u
#define MOVER 255u     /* the entity the cases follow, the highest number: the hold-back keeps it for last */
#define FIRST_FILL 10u /* the entities 10 to MOVER - 1 crowd the snapshot in the case that holds a record back */
#define OTHER 10u      /* an entity beside the mover that the cases of the walk mark */
#define SHORT_COUNT 20u /* a count of rows below the level's capacity */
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
static kpnp_snap_num g_base; /* the base the client's latest KPNP_CEV_SNAPSHOT names */
typedef union got_row {
	gs_entity e;
	gs_player p;
} got_row;

static got_row g_got[EDICTS];
static kpnp_entity g_got_e[EDICTS];
static kpnp_class_id g_got_c[EDICTS];
static gs_player g_got_player;

static void on_client_event(void *ctx, const kpnp_client_event *e, const kpnp_client *c)
{
	(void)ctx;
	(void)c;
	if (e->kind == KPNP_CEV_SNAPSHOT) {
		g_base = e->u.snapshot.base;
	}
}

static bool on_dgram(void *ctx, bool to_client, const sh_out *o)
{
	(void)ctx;
	(void)o;
	return !(to_client && g_lose);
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

static void b_round(void *ctx)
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

static kpnp_class_id entity_class(void)
{
	return kpnp_class_id_of((uint32_t)(KC_ENTITY + 1));
}

/* The pair, entered in the classic level, entered in the next level, the profile's with old_origin fresh. Only the
   mover is in the client's view; no row is present. */
static void fresh_level(void)
{
	TEST_ASSERT(kpnp_server_level_begin(g_r.s.s, &g_fresh.level) == KPNP_OK);
	TEST_ASSERT(kpnp_server_tables(g_r.s.s, g_fresh.table, KC_TABLES) == KPNP_OK);
	TEST_ASSERT(kpnp_server_classes(g_r.s.s, g_fresh.cls, KC_CLASSES) == KPNP_OK);
	TEST_ASSERT(krepl_enter(&g_r) == KPNP_OK);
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
	g_base = kpnp_snap_num_of(0u);
}

/* The pair in the level whose old origin is fresh (fresh_level); the client stating mtu and max_parts (0: the
   harness's). */
static void open_fresh(uint32_t mtu, uint32_t max_parts)
{
	kc_profile_init_opts(&g_fresh, KC_OPT_FRESH_OLD_ORIGIN);
	TEST_ASSERT(krepl_open_alloc(&g_r, 41u, mtu, max_parts, NULL) == KPNP_OK);
	g_r.hooks = &HOOKS;
	fresh_level();
}

/* The second client connected to the pair's server, sent its current level, ready and entered. */
static void b_join(void)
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
static void open_two(void)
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
	fresh_level();
	b_join();
}

static void close_pair(void)
{
	TEST_CHECK(g_r.cev[KPNP_CEV_CLOSED] == 0u);
	TEST_CHECK(krepl_close(&g_r));
}

static void close_two(void)
{
	kpnp_client_destroy(g_b.h.c);
	g_b.h.c = NULL;
	g_b.on = false;
	TEST_CHECK(kpnp_test_alloc_clean(&g_b.alloc) && kpnp_test_alloc_drain(&g_b.alloc) == 0u);
	close_pair();
}

/* The mover's row at origin x with old origin px. */
static void mover_set(float x, float px)
{
	gs_entity *s = &g_rows[MOVER].s;

	g_class_of[MOVER] = entity_class();
	s->origin[0] = x;
	s->old_origin[0] = px;
}

/* The tick t given to the server: kpnp_server_tick's result. The rows carry g_afresh, the size g_rows_size says. */
static kpnp_result tick_only(uint64_t t)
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
static void tick_carried(void)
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

/* The mover as the next tick has it, its row marked afresh or not. */
static void step(float x, float px, bool mark)
{
	mover_set(x, px);
	g_afresh[MOVER] = mark ? 1u : 0u;
	tick_carried();
}

/* Snapshot n of client c, read through the public call into g_got; how many entities it holds. */
static size_t read_snapshot_of(const kpnp_client *c, kpnp_snap_num n)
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
static size_t read_snapshot(void)
{
	return read_snapshot_of(g_r.c.c, g_r.snap);
}

/* The mover in snapshot n of client c: its origin and old origin into *x and *px; false when it holds none. */
static bool mover_read_of(const kpnp_client *c, kpnp_snap_num n, float *x, float *px)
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
static bool mover_read(float *x, float *px)
{
	return mover_read_of(g_r.c.c, g_r.snap, x, px);
}

/* Snapshot n of client c holds the mover at x, from old origin px. */
static bool mover_shows_of(const kpnp_client *c, kpnp_snap_num n, float x, float px)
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
static bool mover_shows(float x, float px)
{
	return mover_shows_of(g_r.c.c, g_r.snap, x, px);
}

/* The second client's latest snapshot holds the mover at x, from old origin px. */
static bool b_shows(float x, float px)
{
	return mover_shows_of(g_b.h.c, g_b.snap, x, px);
}

/* Whether the store holds a mark of entity e at a tick after row_tick. */
static bool marked_after(uint32_t e, uint64_t row_tick)
{
	const kpnp_tickstore *ts = kpnp_srv_ticks(g_r.s.s);

	TEST_ASSERT(ts != NULL);
	return kpnp_tickstore_afresh_after(ts, kpnp_entity_of(e), kpnp_tick_of(row_tick));
}

/* The rows the server's store has copied from the tick before (kpnp_tickstore_tick_same) so far. */
static uint64_t rows_copied(void)
{
	kpnp_tickstore_stats st;

	memset(&st, 0, sizeof st);
	kpnp_tickstore_stats_get(kpnp_srv_ticks(g_r.s.s), &st);
	return st.rows_copied;
}

/* ---- what the client holds ---- */

/* 8.2, 16: the mover runs 10 units a tick and its old origin changes by 10 as well, the row marked afresh at every
   tick: each snapshot has a base and gives the client the mover's origin and its old origin of that tick. */
static void marked_every_tick(void)
{
	size_t k;

	open_fresh(0u, 0u);
	for (k = 0u; k < 8u; k++) {
		float x = 100.0f + 10.0f * (float)k;
		float px = 10.0f * (float)k;

		step(x, px, true);
		TEST_CHECK_(k == 0u || g_base.v != 0u, "snapshot %llu has a base", (unsigned long long)g_r.snap.v);
		TEST_CHECK(mover_shows(x, px));
	}
	close_pair();
}

/* The same rows, none marked: the client holds the old origin of its entry. */
static void unmarked_keeps_the_first_value(void)
{
	size_t k;

	open_fresh(0u, 0u);
	for (k = 0u; k < 8u; k++) {
		float x = 100.0f + 10.0f * (float)k;

		step(x, 10.0f * (float)k, false);
		TEST_CHECK_(k == 0u || g_base.v != 0u, "snapshot %llu has a base", (unsigned long long)g_r.snap.v);
		TEST_CHECK(mover_shows(x, 0.0f));
	}
	close_pair();
}

/* 8.3, two clients given the same ticks: both hold the first two snapshots; the mark is made at the third tick.
   The second client receives every snapshot: the one of the mark's tick has its record afresh, and those after it,
   whose base holds the row of the mark's tick or later, are ordinary. The first client's snapshots of the mark's
   tick and the next are lost, so that it acknowledges nothing for two snapshots; its next snapshot has the second as
   its base, which holds the mover's row of the tick before the mark, so its record is afresh in the same tick in
   which the second client's is ordinary: the old origin changed then, unmarked, reaches the first client only. After
   it both get ordinary records. */
static void lost_snapshots(void)
{
	kpnp_snap_num second;

	open_two();
	step(100.0f, 0.0f, false);
	TEST_CHECK(mover_shows(100.0f, 0.0f) && b_shows(100.0f, 0.0f));
	step(110.0f, 0.0f, false);
	TEST_CHECK(mover_shows(110.0f, 0.0f) && b_shows(110.0f, 0.0f));
	second = g_r.snap;
	g_lose = true;
	step(120.0f, 50.0f, true);
	TEST_CHECK_(g_b.base.v != 0u, "the second client's snapshot %llu has a base", (unsigned long long)g_b.snap.v);
	TEST_CHECK(b_shows(120.0f, 50.0f));
	step(130.0f, 50.0f, false);
	TEST_CHECK(b_shows(130.0f, 50.0f));
	g_lose = false;
	step(140.0f, 70.0f, false);
	TEST_CHECK_(g_base.v == second.v, "the base is snapshot %llu, not %llu", (unsigned long long)g_base.v,
	            (unsigned long long)second.v);
	TEST_CHECK(mover_shows(140.0f, 70.0f));
	TEST_CHECK_(g_b.base.v != 0u, "the second client's snapshot %llu has a base", (unsigned long long)g_b.snap.v);
	TEST_CHECK(b_shows(140.0f, 50.0f));
	step(150.0f, 80.0f, false);
	TEST_CHECK(mover_shows(150.0f, 70.0f) && b_shows(150.0f, 50.0f));
	close_two();
}

/* 8.2: the mark is made at the tick of the row the base holds, which the client acknowledged: the next record is
   ordinary, though the old origin changes then. */
static void mark_at_the_rows_own_tick(void)
{
	open_fresh(0u, 0u);
	step(100.0f, 0.0f, false);
	TEST_CHECK(mover_shows(100.0f, 0.0f));
	step(110.0f, 50.0f, true);
	TEST_CHECK(mover_shows(110.0f, 50.0f));
	step(120.0f, 60.0f, false);
	TEST_CHECK_(g_base.v != 0u, "snapshot %llu has a base", (unsigned long long)g_r.snap.v);
	TEST_CHECK(mover_shows(120.0f, 50.0f));
	step(130.0f, 70.0f, false);
	TEST_CHECK(mover_shows(130.0f, 50.0f));
	close_pair();
}

/* A row marked at a tick where it equals the row of the tick before, which the store copies (kpnp_tickstore_tick_same)
   under the head of its own tick. Once the client acknowledged the snapshot that carried the record afresh, its base
   holds a row of the mark's tick or a later one, so the records after it are ordinary: the mark does not resend the
   record at every snapshot. Two more equal rows are copied, then the old origin changes, unmarked: not sent. */
static void unchanged_row_sent_once(void)
{
	uint64_t copied;

	open_fresh(0u, 0u);
	step(100.0f, 0.0f, false);
	step(100.0f, 30.0f, false);
	step(100.0f, 30.0f, true);
	TEST_CHECK(mover_shows(100.0f, 30.0f));
	copied = rows_copied();
	step(100.0f, 30.0f, false);
	step(100.0f, 30.0f, false);
	TEST_CHECK_(rows_copied() >= copied + 2u, "the equal rows are copied: %llu after %llu",
	            (unsigned long long)rows_copied(), (unsigned long long)copied);
	step(100.0f, 60.0f, false);
	TEST_CHECK_(g_base.v != 0u, "snapshot %llu has a base", (unsigned long long)g_r.snap.v);
	TEST_CHECK(mover_shows(100.0f, 30.0f));
	close_pair();
}

/* 8.2: a mark on a row equal to the row of the tick before, which the store copies rather than packs, is a mark:
   the record is afresh. The client held the old origin of its entry, as the row changed at the tick before without a
   mark. */
static void mark_with_an_unchanged_row(void)
{
	uint64_t copied;

	open_fresh(0u, 0u);
	step(100.0f, 0.0f, false);
	step(100.0f, 30.0f, false);
	TEST_CHECK(mover_shows(100.0f, 0.0f));
	copied = rows_copied();
	step(100.0f, 30.0f, true);
	TEST_CHECK_(rows_copied() > copied, "the marked row is copied");
	TEST_CHECK_(g_base.v != 0u, "snapshot %llu has a base", (unsigned long long)g_r.snap.v);
	TEST_CHECK(mover_shows(100.0f, 30.0f));
	close_pair();
}

/* ---- a record held back ---- */

/* The visible list: every entity from FIRST_FILL to the mover. */
static void vis_all(void)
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
static void fillers_move(uint64_t k)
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

/* 8.4: the client states the least mtu and one part, a snapshot holds a few of the 245 entities that change at every
   tick, and the mover, whose row changes (and is marked) at the tick of one of them, is the entity that comes last.
   That snapshot, acknowledged, shows the mover's row of the tick before. The records that follow have it afresh when
   it is sent: its old origin is the new one, not the old one with the new origin. Their base is the snapshot of the
   mark's tick or a later one, which holds the row of the tick before (not an older base, as when snapshots are
   lost). */
static void held_back_at_the_mark(void)
{
	float x = 0.0f;
	float px = 0.0f;
	size_t k;
	bool shown = false;
	kpnp_snap_num at_mark;

	open_fresh(KPNP_MTU_MIN, 1u);
	vis_all();
	mover_set(100.0f, 0.0f);
	fillers_move(0u);
	for (k = 0u; k < 200u; k++) {
		tick_carried(); /* every entity reaches the client, those that do not fit one snapshot in turn */
		if (read_snapshot() == g_vis_count) {
			break;
		}
	}
	TEST_ASSERT_(k < 200u, "the client holds every entity");
	for (k = 1u; k <= 12u; k++) {
		fillers_move(k);
		tick_carried();
	}
	fillers_move(13u);
	mover_set(160.0f, 55.0f);
	g_afresh[MOVER] = 1u;
	tick_carried();
	TEST_ASSERT(mover_read(&x, &px));
	TEST_ASSERT_(x == 100.0f && px == 0.0f, "the snapshot of the mark's tick holds the mover back: %g from %g",
	             (double)x, (double)px);
	at_mark = g_r.snap;
	g_afresh[MOVER] = 0u;
	for (k = 14u; k < 120u && !shown; k++) {
		fillers_move(k);
		tick_carried();
		TEST_ASSERT(mover_read(&x, &px));
		shown = x == 160.0f;
	}
	TEST_CHECK_(shown, "the mover's record is sent");
	TEST_CHECK_(px == 55.0f, "the record has the old origin %g, want 55", (double)px);
	TEST_CHECK_(g_base.v >= at_mark.v, "snapshot %llu has base %llu, the snapshot of the mark's tick %llu or later",
	            (unsigned long long)g_r.snap.v, (unsigned long long)g_base.v, (unsigned long long)at_mark.v);
	close_pair();
}

/* ---- the walk ---- */

/* 8.1: the byte of a row that is not present is not read, a value above 1 included; the marks of present rows are
   kept at their tick. */
static void absent_row_not_read(void)
{
	open_fresh(0u, 0u);
	mover_set(100.0f, 0.0f);
	g_afresh[OTHER] = 7u;
	g_afresh[MOVER] = 1u;
	CHECK_R(tick_only(1u), KPNP_OK);
	TEST_CHECK(!marked_after(OTHER, 0u));
	TEST_CHECK(marked_after(MOVER, 0u) && !marked_after(MOVER, 1u));
	g_afresh[MOVER] = 0u;
	CHECK_R(tick_only(2u), KPNP_OK);
	TEST_CHECK(marked_after(MOVER, 0u) && !marked_after(MOVER, 1u)); /* the newest mark stays */
	close_pair();
}

/* 8.1: a byte above 1 of a present row is KPNP_E_INVALID; the tick before stays the newest, and no mark of the
   refused tick is kept, the one of the row before the bad one included. The tick given again, right, is kept. */
static void byte_of_two_refuses_the_tick(void)
{
	kpnp_tick newest;

	open_fresh(0u, 0u);
	mover_set(100.0f, 0.0f);
	g_class_of[OTHER] = entity_class();
	CHECK_R(tick_only(1u), KPNP_OK);
	g_afresh[OTHER] = 1u;
	g_afresh[MOVER] = 2u;
	CHECK_R(tick_only(2u), KPNP_E_INVALID);
	CHECK_R(kpnp_tickstore_newest(kpnp_srv_ticks(g_r.s.s), &newest), KPNP_OK);
	TEST_CHECK(newest.v == 1u);
	g_afresh[MOVER] = 0u;
	g_afresh[OTHER] = 0u;
	CHECK_R(tick_only(2u), KPNP_OK);
	TEST_CHECK(!marked_after(OTHER, 0u) && !marked_after(MOVER, 0u));
	CHECK_R(kpnp_tickstore_newest(kpnp_srv_ticks(g_r.s.s), &newest), KPNP_OK);
	TEST_CHECK(newest.v == 2u);
	close_pair();
}

/* 8.1: the first entity number's row is marked as any other. With a count below the level's capacity (set by the
   first tick), the afresh the caller gives holds count bytes (allocated at that size, so that a read past it is
   caught), and a byte past the count is not read (a present row past it, its byte 1, is not marked). A byte of 255
   is KPNP_E_INVALID; afresh NULL at the struct's size marks nothing. */
static void walk_edges(void)
{
	uint8_t *marks = malloc(SHORT_COUNT);

	TEST_ASSERT(marks != NULL);
	memset(marks, 0, SHORT_COUNT);
	open_fresh(0u, 0u);
	g_class_of[1] = entity_class();
	g_class_of[OTHER] = entity_class();
	g_class_of[SHORT_COUNT] = entity_class();
	CHECK_R(tick_only(1u), KPNP_OK);
	marks[1] = 1u;
	g_marks = marks;
	g_count = SHORT_COUNT;
	CHECK_R(tick_only(2u), KPNP_OK);
	TEST_CHECK(marked_after(1u, 1u) && !marked_after(1u, 2u) && !marked_after(OTHER, 0u));
	g_afresh[SHORT_COUNT] = 1u;
	g_marks = g_afresh;
	CHECK_R(tick_only(3u), KPNP_OK);
	TEST_CHECK(!marked_after(SHORT_COUNT, 0u));
	marks[OTHER] = 255u;
	g_marks = marks;
	CHECK_R(tick_only(4u), KPNP_E_INVALID);
	g_marks = NULL;
	g_count = EDICTS;
	CHECK_R(tick_only(4u), KPNP_OK);
	TEST_CHECK(marked_after(1u, 1u) && !marked_after(1u, 2u) && !marked_after(OTHER, 0u));
	TEST_CHECK(!marked_after(SHORT_COUNT, 0u) && !marked_after(MOVER, 0u));
	free(marks);
	close_pair();
}

/* A caller of the first size of kpnp_rows, which ends before afresh, is accepted and marks nothing; the same rows at
   the size of the struct are refused for the byte of 9. */
static void first_size_marks_nothing(void)
{
	open_fresh(0u, 0u);
	mover_set(100.0f, 0.0f);
	g_class_of[OTHER] = entity_class();
	g_rows_size = offsetof(kpnp_rows, afresh);
	g_afresh[MOVER] = 1u;
	g_afresh[OTHER] = 9u;
	CHECK_R(tick_only(1u), KPNP_OK);
	CHECK_R(tick_only(2u), KPNP_OK);
	TEST_CHECK(!marked_after(MOVER, 0u) && !marked_after(OTHER, 0u));
	g_rows_size = 0u;
	CHECK_R(tick_only(3u), KPNP_E_INVALID);
	close_pair();
}

/* A new level begins with no mark: the store of the level before is not read for it. */
static void level_change_drops_marks(void)
{
	open_fresh(0u, 0u);
	mover_set(100.0f, 0.0f);
	CHECK_R(tick_only(1u), KPNP_OK);
	g_afresh[MOVER] = 1u;
	CHECK_R(tick_only(2u), KPNP_OK);
	TEST_CHECK(marked_after(MOVER, 1u));
	CHECK_R(krepl_level(&g_r, 0u), KPNP_OK);
	g_afresh[MOVER] = 0u;
	CHECK_R(tick_only(3u), KPNP_OK);
	TEST_CHECK(!marked_after(MOVER, 0u));
	close_pair();
}

TEST_LIST = {
	{"marked_every_tick", marked_every_tick},
	{"unmarked_keeps_the_first_value", unmarked_keeps_the_first_value},
	{"lost_snapshots", lost_snapshots},
	{"mark_at_the_rows_own_tick", mark_at_the_rows_own_tick},
	{"unchanged_row_sent_once", unchanged_row_sent_once},
	{"mark_with_an_unchanged_row", mark_with_an_unchanged_row},
	{"held_back_at_the_mark", held_back_at_the_mark},
	{"absent_row_not_read", absent_row_not_read},
	{"byte_of_two_refuses_the_tick", byte_of_two_refuses_the_tick},
	{"walk_edges", walk_edges},
	{"first_size_marks_nothing", first_size_marks_nothing},
	{"level_change_drops_marks", level_change_drops_marks},
	{NULL, NULL}
};
