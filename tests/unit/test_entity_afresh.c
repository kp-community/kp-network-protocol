/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.entity_afresh: an entity's record afresh (8.2, 16) through the public calls of a real server and a real client
   joined in memory (kpnp_test_repl.h), on a level of the classic profile whose old_origin.x, .y and .z are declared
   fresh, the rows the test's own, and the tick store's marks read white-box (INTERNAL). A caller that marks the row of
   an entity (kpnp_rows.afresh) gives every client whose base holds an older row of it the record afresh, head bit 1,
   so the client holds the fresh fields of the row: every snapshot while the mark is made each tick; for the client
   whose snapshots were lost, the next it receives; and for the client whose snapshot held the record back, the record
   it is then sent. A client whose base holds the row of the mark's tick, or a later one, gets an ordinary record, whose
   fresh fields stay as the client holds them, though the mark is of the tick before and the row has not changed
   since. Unmarked, the client keeps the value of its entry. Then the walk's rules: the byte of an absent row is not
   read, a byte above 1 refuses the tick whole and keeps no mark, a caller of the first size of kpnp_rows marks
   nothing, and a level begins with no mark. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "client_harness.h"
#include "endpoint/kpnp_server_impl.h"
#include "kpnp_test_repl.h"
#include "kpnp_test_result.h"
#include "sm/kpnp_tickstore.h"

#define ROUNDS 10u
#define EDICTS 256u
#define MOVER 255u     /* the entity the cases follow, the highest number: the hold-back keeps it for last */
#define FIRST_FILL 10u /* the entities 10 to MOVER - 1 crowd the snapshot in the case that holds a record back */
#define OTHER 10u      /* an entity beside the mover that the cases of the walk mark */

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

static kpnp_class_id entity_class(void)
{
	return kpnp_class_id_of((uint32_t)(KC_ENTITY + 1));
}

/* The pair entered in the classic level, then in the next level, the profile's with old_origin fresh; the client
   stating mtu and max_parts (0: the harness's). Only the mover is in the client's view; no row is present. */
static void open_fresh(uint32_t mtu, uint32_t max_parts)
{
	kc_profile_init_opts(&g_fresh, KC_OPT_FRESH_OLD_ORIGIN);
	TEST_ASSERT(krepl_open_alloc(&g_r, 41u, mtu, max_parts, NULL) == KPNP_OK);
	g_r.hooks = &HOOKS;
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
	g_lose = false;
	g_base = kpnp_snap_num_of(0u);
}

static void close_pair(void)
{
	TEST_CHECK(g_r.cev[KPNP_CEV_CLOSED] == 0u);
	TEST_CHECK(krepl_close(&g_r));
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
	rows.count = EDICTS;
	rows.afresh = g_afresh;
	return kpnp_server_tick(g_r.s.s, kpnp_tick_of(t), &rows);
}

/* The next tick and the client's snapshot of it, made and carried to the client (not carried while g_lose). */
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
	krepl_pump(&g_r, ROUNDS);
}

/* The mover as the next tick has it, its row marked afresh or not. */
static void step(float x, float px, bool mark)
{
	mover_set(x, px);
	g_afresh[MOVER] = mark ? 1u : 0u;
	tick_carried();
}

/* The client's latest snapshot, read through the public call into g_got; how many entities it holds. */
static size_t read_snapshot(void)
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
	CHECK_R(kpnp_client_snapshot_read(g_r.c.c, g_r.snap, &out), KPNP_OK);
	return out.count;
}

/* The mover in the client's latest snapshot: its origin and old origin into *x and *px; false when it holds none. */
static bool mover_read(float *x, float *px)
{
	size_t n = read_snapshot();
	size_t i;

	for (i = 0u; i < n; i++) {
		if (g_got_e[i].v == MOVER) {
			*x = g_got[i].e.origin[0];
			*px = g_got[i].e.old_origin[0];
			return true;
		}
	}
	return false;
}

/* The client's latest snapshot holds the mover at x, from old origin px. */
static bool mover_shows(float x, float px)
{
	float gx = 0.0f;
	float gpx = 0.0f;
	bool held = mover_read(&gx, &gpx);

	TEST_CHECK_(held, "snapshot %llu holds the mover", (unsigned long long)g_r.snap.v);
	if (!held) {
		return false;
	}
	TEST_CHECK_(gx == x && gpx == px, "snapshot %llu: origin %g from %g, want %g from %g",
	            (unsigned long long)g_r.snap.v, (double)gx, (double)gpx, (double)x, (double)px);
	return gx == x && gpx == px;
}

/* Whether the store holds a mark of entity e at a tick after row_tick. */
static bool marked_after(uint32_t e, uint64_t row_tick)
{
	const kpnp_tickstore *ts = kpnp_srv_ticks(g_r.s.s);

	TEST_ASSERT(ts != NULL);
	return kpnp_tickstore_afresh_after(ts, kpnp_entity_of(e), kpnp_tick_of(row_tick));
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

/* The same rows, none marked (the way before the flag): the client holds the old origin of its entry. */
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

/* 8.3: the client holds the first two snapshots; the mark is made at the third tick, and its snapshot and the next
   are lost, so that the client acknowledges nothing for two snapshots. Its next snapshot has the second as its base,
   which holds the mover's row of the tick before the mark: the record is afresh. The snapshot after it, whose base
   holds the row of a tick after the mark, is ordinary: the old origin the server changes is not sent. */
static void lost_snapshots(void)
{
	kpnp_snap_num second;

	open_fresh(0u, 0u);
	step(100.0f, 0.0f, false);
	TEST_CHECK(mover_shows(100.0f, 0.0f));
	step(110.0f, 0.0f, false);
	TEST_CHECK(mover_shows(110.0f, 0.0f));
	second = g_r.snap;
	g_lose = true;
	step(120.0f, 50.0f, true);
	step(130.0f, 50.0f, false);
	g_lose = false;
	step(140.0f, 50.0f, false);
	TEST_CHECK_(g_base.v == second.v, "the base is snapshot %llu, not %llu", (unsigned long long)g_base.v,
	            (unsigned long long)second.v);
	TEST_CHECK(mover_shows(140.0f, 50.0f));
	step(150.0f, 60.0f, false);
	TEST_CHECK(mover_shows(150.0f, 50.0f));
	close_pair();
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

/* The row is marked at a tick where it has not changed, sent and acknowledged: the records after it are ordinary
   (the mark does not resend the record at every snapshot after it). */
static void unchanged_row_sent_once(void)
{
	open_fresh(0u, 0u);
	step(100.0f, 0.0f, false);
	step(110.0f, 0.0f, true);
	TEST_CHECK(mover_shows(110.0f, 0.0f));
	step(120.0f, 40.0f, false);
	TEST_CHECK_(g_base.v != 0u, "snapshot %llu has a base", (unsigned long long)g_r.snap.v);
	TEST_CHECK(mover_shows(120.0f, 0.0f));
	step(130.0f, 40.0f, false);
	TEST_CHECK(mover_shows(130.0f, 0.0f));
	close_pair();
}

/* 8.2: a mark with a row that has not changed since the tick before is a mark: the record is afresh. The client
   held the old origin of its entry, as the row changed at the tick before without a mark. */
static void mark_with_an_unchanged_row(void)
{
	open_fresh(0u, 0u);
	step(100.0f, 0.0f, false);
	step(110.0f, 30.0f, false);
	TEST_CHECK(mover_shows(110.0f, 0.0f));
	step(120.0f, 30.0f, true);
	TEST_CHECK(mover_shows(120.0f, 30.0f));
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
   it is sent: its old origin is the new one, not the old one with the new origin. */
static void held_back_at_the_mark(void)
{
	float x = 0.0f;
	float px = 0.0f;
	size_t k;
	bool shown = false;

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
	g_afresh[MOVER] = 0u;
	for (k = 14u; k < 120u && !shown; k++) {
		fillers_move(k);
		tick_carried();
		TEST_ASSERT(mover_read(&x, &px));
		shown = x == 160.0f;
	}
	TEST_CHECK_(shown, "the mover's record is sent");
	TEST_CHECK_(px == 55.0f, "the record has the old origin %g, want 55", (double)px);
	TEST_CHECK_(g_base.v != 0u, "snapshot %llu has a base", (unsigned long long)g_r.snap.v);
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
	{"first_size_marks_nothing", first_size_marks_nothing},
	{"level_change_drops_marks", level_change_drops_marks},
	{NULL, NULL}
};
