/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.fresh_field: fresh fields (8.2, 16) through the public calls of a real server and a real client joined in
   memory (kpnp_test_repl.h), on a level of the classic profile whose old_origin.x, .y and .z are declared fresh, the
   rows the test's own. An entity that enters the client's view while it moves gives the client its old origin at
   once; while it stays, the client holds that value though the server's row changes every tick; after it leaves and
   comes back, the value of its new entry. A client that asks for a snapshot with no base, as a recorder does (8.3),
   gets the old origin in it each time. The client shows flag bit 1 in kpnp_client_class_field. Then the server
   played by hand (client_harness.h): a record without head bit 1 that carries a fresh field's value, written with
   the record codec, is applied as any other value, not refused. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_bytes.h"
#include "client_harness.h"
#include "kpnp/codec/payload.h"
#include "kpnp_test_arena.h"
#include "kpnp_test_dgram.h"
#include "kpnp_test_repl.h"
#include "kpnp_test_result.h"

#define ROUNDS 10u
#define EDICTS 64u
#define MOVER 9u          /* the entity the pair's cases follow */
#define DEMO_BYTES 65536u /* room for what a recording has written, taken each round */

/* ---- the pair, on a level whose old origin is fresh ---- */

static krepl g_r;
static kc_profile g_fresh;
static gs_edict g_rows[EDICTS];
static kpnp_class_id g_class_of[EDICTS];
static kpnp_entity g_vis[EDICTS];
static size_t g_vis_count;
static gs_player g_player;
static uint64_t g_tick;
static kpnp_snap_num g_base; /* the base the client's latest KPNP_CEV_SNAPSHOT names */
/* A row the client's read writes: an entity's, in a stride that holds the player's row too (the read holds the
   player's row size to the stride). */
typedef union got_row {
	gs_entity e;
	gs_player p;
} got_row;

static got_row g_got[EDICTS];
static kpnp_entity g_got_e[EDICTS];
static kpnp_class_id g_got_c[EDICTS];
static gs_player g_got_player;
static uint8_t g_demo[DEMO_BYTES];

static void on_client_event(void *ctx, const kpnp_client_event *e, const kpnp_client *c)
{
	(void)ctx;
	(void)c;
	if (e->kind == KPNP_CEV_SNAPSHOT) {
		g_base = e->u.snapshot.base;
	}
}

static const krepl_hooks HOOKS = {NULL, on_client_event, NULL, NULL};

/* The pair entered in the classic level, then in the next level, the profile's with old_origin fresh; the client
   keeping the table values when keep (so that a recording can start). No entity is present. */
static void open_fresh(bool keep)
{
	kc_profile_init_opts(&g_fresh, KC_OPT_FRESH_OLD_ORIGIN);
	TEST_ASSERT((keep ? krepl_open_keep(&g_r, 41u, 0u, 0u, NULL) : krepl_open(&g_r, 41u)) == KPNP_OK);
	g_r.hooks = &HOOKS;
	TEST_ASSERT(kpnp_server_level_begin(g_r.s.s, &g_fresh.level) == KPNP_OK);
	TEST_ASSERT(kpnp_server_tables(g_r.s.s, g_fresh.table, KC_TABLES) == KPNP_OK);
	TEST_ASSERT(kpnp_server_classes(g_r.s.s, g_fresh.cls, KC_CLASSES) == KPNP_OK);
	TEST_ASSERT(krepl_enter(&g_r) == KPNP_OK);
	memset(g_rows, 0, sizeof g_rows);
	memset(g_class_of, 0, sizeof g_class_of);
	memset(&g_player, 0, sizeof g_player);
	g_vis_count = 0u;
	g_tick = 0u;
	g_base = kpnp_snap_num_of(0u);
}

static void close_pair(void)
{
	TEST_CHECK(g_r.cev[KPNP_CEV_CLOSED] == 0u);
	TEST_CHECK(krepl_close(&g_r));
}

/* The mover present at (x, 0, 0) from (px, 0, 0) the tick before, and in the client's view when seen. */
static void mover_at(float x, float px, bool seen)
{
	gs_entity *s = &g_rows[MOVER].s;

	g_class_of[MOVER] = kpnp_class_id_of((uint32_t)(KC_ENTITY + 1));
	s->origin[0] = x;
	s->old_origin[0] = px;
	g_vis[0] = kpnp_entity_of(MOVER);
	g_vis_count = seen ? 1u : 0u;
}

/* The next tick and the client's snapshot of it, made and carried to the client. */
static void tick_carried(void)
{
	kpnp_rows rows;
	kpnp_view v;

	memset(&rows, 0, sizeof rows);
	rows.size = (uint32_t)sizeof rows;
	rows.base = &g_rows[0].s;
	rows.stride = sizeof g_rows[0];
	rows.class_of = g_class_of;
	rows.count = EDICTS;
	memset(&v, 0, sizeof v);
	v.size = (uint32_t)sizeof v;
	v.player_class = kpnp_class_id_of((uint32_t)(KC_PLAYER + 1));
	v.player_row = &g_player;
	v.visible = g_vis;
	v.visible_count = g_vis_count;
	g_tick++;
	CHECK_R(kpnp_server_tick(g_r.s.s, kpnp_tick_of(g_tick), &rows), KPNP_OK);
	CHECK_R(kpnp_server_snapshot(g_r.s.s, g_r.cid, &v), KPNP_OK);
	krepl_pump(&g_r, ROUNDS);
}

/* The mover in the client's latest snapshot, read through the public call: NULL when it does not hold it. */
static const gs_entity *mover_held(void)
{
	kpnp_rows_out out;
	size_t i;

	memset(&out, 0, sizeof out);
	out.size = (uint32_t)sizeof out;
	out.player_row = &g_got_player;
	out.entities = g_got_e;
	out.class_of = g_got_c;
	out.rows = g_got;
	out.row_stride = sizeof g_got[0];
	out.capacity = EDICTS;
	CHECK_R(kpnp_client_snapshot_read(g_r.c.c, g_r.snap, &out), KPNP_OK);
	for (i = 0u; i < out.count; i++) {
		if (g_got_e[i].v == MOVER) {
			return &g_got[i].e;
		}
	}
	return NULL;
}

/* The client's latest snapshot holds the mover at x, from old origin px. */
static bool mover_shows(float x, float px)
{
	const gs_entity *m = mover_held();

	TEST_CHECK_(m != NULL, "snapshot %llu holds the mover", (unsigned long long)g_r.snap.v);
	if (m == NULL) {
		return false;
	}
	TEST_CHECK_(m->origin[0] == x && m->old_origin[0] == px, "snapshot %llu: origin %g from %g, want %g from %g",
	            (unsigned long long)g_r.snap.v, (double)m->origin[0], (double)m->old_origin[0], (double)x,
	            (double)px);
	return m->origin[0] == x && m->old_origin[0] == px;
}

/* 8.2, 16, REQ-RECORD-011: the mover runs 10 units a tick. Out of view for two ticks; entering, the client gets its
   old origin at once (the origin of the tick before); while it stays in view the client holds that value, the
   origin following the server's, though the server's old origin changes every tick; out of view once, and back:
   the value of the new entry. Every snapshot after the first has a base. */
static void entry_while_moving(void)
{
	static const bool seen[9] = {false, false, true, true, true, true, false, true, true};
	float entry = 0.0f;
	size_t k;

	open_fresh(false);
	for (k = 0u; k < 9u; k++) {
		float x = 100.0f + 10.0f * (float)k;

		mover_at(x, x - 10.0f, seen[k]);
		tick_carried();
		TEST_CHECK_(k == 0u || g_base.v != 0u, "snapshot %llu has a base", (unsigned long long)g_r.snap.v);
		if (!seen[k]) {
			TEST_CHECK(mover_held() == NULL);
			continue;
		}
		entry = k == 0u || !seen[k - 1u] ? x - 10.0f : entry;
		TEST_CHECK(mover_shows(x, entry));
	}
	TEST_CHECK(entry == 160.0f);
	close_pair();
}

/* Takes every byte the recording has written. */
static void demo_drain(void)
{
	size_t len = 0u;

	while (kpnp_client_demo_take(g_r.c.c, kpnp_mspan_of(g_demo, sizeof g_demo), &len) == KPNP_OK) {
	}
}

/* 8.3, 8.2: the mover stands at 100 in view while the server's old origin changes every tick. A recording started
   makes the client ask for a snapshot with no base: that snapshot has none and gives the server's old origin of
   its tick; in the snapshots between recordings, which have a base, the client holds it. Three times. */
static void recorder_gets_fresh_values(void)
{
	float held = 0.0f;
	size_t k;

	open_fresh(true);
	mover_at(100.0f, 0.0f, true);
	tick_carried();
	TEST_CHECK(mover_shows(100.0f, 0.0f));
	for (k = 1u; k <= 3u; k++) {
		float px = 10.0f * (float)k;

		CHECK_R(kpnp_client_demo_start(g_r.c.c, 0u, g_r.c.now), KPNP_OK);
		krepl_pump(&g_r, ROUNDS); /* the INPUT that names zero reaches the server */
		mover_at(100.0f, px, true);
		tick_carried();
		demo_drain();
		TEST_CHECK_(g_base.v == 0u, "recording %llu: snapshot %llu has no base", (unsigned long long)k,
		            (unsigned long long)g_r.snap.v);
		TEST_CHECK(mover_shows(100.0f, px));
		held = px;
		CHECK_R(kpnp_client_demo_stop(g_r.c.c), KPNP_OK);
		demo_drain();
		mover_at(100.0f, px + 5.0f, true);
		tick_carried();
		TEST_CHECK(g_base.v != 0u && mover_shows(100.0f, held));
	}
	close_pair();
}

/* 7.2: the client shows flag bit 1 of a received CLASSDEF in kpnp_client_class_field, on old_origin.x of the entity
   class and on no field of the player class. */
static void client_shows_the_flag(void)
{
	kpnp_class_id ent = kpnp_class_id_of((uint32_t)(KC_ENTITY + 1));
	kpnp_class_id pl = kpnp_class_id_of((uint32_t)(KC_PLAYER + 1));
	size_t fresh = 0u;
	size_t i;

	open_fresh(false);
	for (i = 0u; i < g_fresh.cls[KC_ENTITY].field_count; i++) {
		kpnp_field_info f;

		memset(&f, 0, sizeof f);
		f.size = (uint32_t)sizeof f;
		CHECK_R(kpnp_client_class_field(g_r.c.c, ent, i, &f), KPNP_OK);
		fresh += (f.flags & KPNP_FIELD_FRESH) != 0u ? 1u : 0u;
		if (strcmp(g_fresh.desc[KC_ENTITY][i].bind->name, "old_origin.x") == 0) {
			TEST_CHECK(f.flags == KPNP_FIELD_FRESH);
		}
	}
	TEST_CHECK(fresh == 3u);
	for (i = 0u; i < g_fresh.cls[KC_PLAYER].field_count; i++) {
		kpnp_field_info f;

		memset(&f, 0, sizeof f);
		f.size = (uint32_t)sizeof f;
		CHECK_R(kpnp_client_class_field(g_r.c.c, pl, i, &f), KPNP_OK);
		TEST_CHECK((f.flags & KPNP_FIELD_FRESH) == 0u);
	}
	close_pair();
}

/* ---- the server played by hand ---- */

#define SERIAL 1u
#define F_FRAME 0u
#define F_OLD_X 1u

/* The caller's row of the hand-played level's entity class. */
typedef struct hand_row {
	int32_t frame;
	float old_x;
} hand_row;

typedef struct hand_player {
	uint32_t count;
} hand_player;

static ch g_h;
static uint8_t g_cls_mem[16384];
static kpnp_arena g_cls_arena;
static const kpnp_class *g_cls[4]; /* by class number: 1 player, 2 input, 3 "kp.entity" */
static kpnp_fielddef g_ent_fd[2];
static kpnp_fielddef g_pl_fd[1];
static uint8_t g_body[1024];

static kpnp_fielddef field_of(const char *name, uint64_t enc, uint64_t param, uint64_t flags)
{
	kpnp_fielddef f;

	memset(&f, 0, sizeof f);
	f.size = (uint32_t)sizeof f;
	f.enc = enc;
	f.param = param;
	f.flags = flags;
	f.name.len = (uint8_t)strlen(name);
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): a counted text, its length beside it */
	memcpy(f.name.text, name, f.name.len);
	return f;
}

static kpnp_result no_table(void *user, kpnp_table_id id, kpnp_tabledef *out)
{
	(void)user;
	(void)id;
	(void)out;
	return KPNP_EMPTY;
}

/* The classes "kp.player" (1: MYMOD_count), "kp.input" (2) and "kp.entity" (3: frame, and old_origin.x fresh, in
   eighths), compiled here for the writers. */
static void hand_classes(void)
{
	static const struct {
		uint32_t id;
		uint64_t kind;
		const char *name;
	} cl[] = {{1u, KPNP_KIND_PLAYER, "kp.player"}, {2u, KPNP_KIND_INPUT, "kp.input"},
	          {3u, KPNP_KIND_ENTITY, "kp.entity"}};
	kpnp_arena_config a = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_cls_mem, sizeof g_cls_mem), NULL);
	kpnp_table_env env;
	size_t i;

	g_pl_fd[0] = field_of("MYMOD_count", 0u, 0u, 0u);
	g_ent_fd[F_FRAME] = field_of("frame", 1u, 0u, 0u);
	g_ent_fd[F_OLD_X] = field_of("old_origin.x", 2u, 8u, KPNP_FIELD_FRESH);
	memset(&env, 0, sizeof env);
	env.size = (uint32_t)sizeof env;
	env.table_of = no_table;
	kpnp_test_arena_start(&g_cls_arena);
	TEST_ASSERT(kpnp_arena_init(&g_cls_arena, &a) == KPNP_OK);
	for (i = 0u; i < 3u; i++) {
		kpnp_classdef d;

		memset(&d, 0, sizeof d);
		d.size = (uint32_t)sizeof d;
		d.id = kpnp_class_id_of(cl[i].id);
		d.kind = cl[i].kind;
		d.fields = i == 0u ? g_pl_fd : (i == 2u ? g_ent_fd : NULL);
		d.field_count = i == 0u ? 1u : (i == 2u ? 2u : 0u);
		d.name.len = (uint8_t)strlen(cl[i].name);
		/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): a counted text, its length beside it */
		memcpy(d.name.text, cl[i].name, d.name.len);
		CHECK_R(kpnp_class_compile(&d, &env, &g_cls_arena, &g_cls[cl[i].id]), KPNP_OK);
	}
}

/* The caller's bindings of the three classes. */
static void hand_bind(void)
{
	static kpnp_field_bind pm[1];
	static kpnp_field_bind em[2];
	kpnp_class_bind b[3];

	memset(pm, 0, sizeof pm);
	memset(em, 0, sizeof em);
	memset(b, 0, sizeof b);
	pm[0].size = em[0].size = em[1].size = (uint32_t)sizeof pm[0];
	pm[0].ctype = KPNP_CT_U32;
	pm[0].name = "MYMOD_count";
	pm[0].count = 1u;
	em[0].ctype = KPNP_CT_I32;
	em[0].name = "frame";
	em[0].offset = offsetof(hand_row, frame);
	em[0].count = 1u;
	em[1].ctype = KPNP_CT_F32;
	em[1].name = "old_origin.x";
	em[1].offset = offsetof(hand_row, old_x);
	em[1].count = 1u;
	b[0].size = b[1].size = b[2].size = (uint32_t)sizeof b[0];
	b[0].kind = KPNP_KIND_PLAYER;
	b[0].class_name = "kp.player";
	b[0].fields = pm;
	b[0].field_count = 1u;
	b[0].row_size = sizeof(hand_player);
	b[1].kind = KPNP_KIND_INPUT;
	b[2].kind = KPNP_KIND_ENTITY;
	b[2].class_name = "kp.entity";
	b[2].fields = em;
	b[2].field_count = 2u;
	b[2].row_size = sizeof(hand_row);
	CHECK_R(kpnp_client_bind(g_h.c, b, 3u), KPNP_OK);
}

/* A SNAP of level SERIAL in one part, number on the snapshot base_back before it (0: none): the player's record
   from zero, then entity 3's record rec of row against start (NULL: zero); given to the client in the played
   server's next datagram. The client's result. */
static kpnp_result hand_snap(uint64_t number, uint64_t base_back, const kpnp_record *rec, const kpnp_wval *start,
                             const kpnp_wval *row)
{
	static kpnp_dg d;
	kpnp_body_writer bw;
	kpnp_snap_head h;
	kpnp_record pr;
	kpnp_wval prow[1];

	memset(&h, 0, sizeof h);
	h.size = (uint32_t)sizeof h;
	h.level = kpnp_level_serial_of(SERIAL);
	h.number = kpnp_snap_num_of(number);
	h.base_back = kpnp_snap_num_of(base_back);
	h.tick = kpnp_tick_of(40u + number);
	memset(&pr, 0, sizeof pr);
	pr.size = (uint32_t)sizeof pr;
	pr.shape = KPNP_SHAPE_PLAYER;
	pr.class_id = kpnp_class_id_of(1u);
	pr.ref = 2u;
	kpnp_bits_set(&pr.head, 1u);
	memset(prow, 0, sizeof prow);
	memset(&bw, 0, sizeof bw);
	bw.size = (uint32_t)sizeof bw;
	CHECK_R(kpnp_body_writer_init(&bw, kpnp_mspan_of(g_body, sizeof g_body)), KPNP_OK);
	CHECK_R(kpnp_snap_write_head(&bw, &h), KPNP_OK);
	CHECK_R(kpnp_snap_write_player(&bw, &pr, g_cls[1], NULL, prow), KPNP_OK);
	CHECK_R(kpnp_snap_write_vis(&bw, kpnp_span_of(NULL, 0u)), KPNP_OK);
	CHECK_R(kpnp_body_write_record(&bw, rec, g_cls[3], start, row), KPNP_OK);
	CHECK_R(kpnp_snap_mark_last(&bw), KPNP_OK);
	kpnp_dg_start(&d, g_h.cid, g_h.seq++);
	kpnp_dg_msg(&d, KPNP_MSG_SNAP, g_body, bw.len);
	return ch_dgram(&g_h, kpnp_dg_span(&d));
}

/* Entity 3 in the client's snapshot n, read through the bindings. */
static bool hand_read(uint64_t n, hand_row *out)
{
	hand_player player;
	hand_row rows[2];
	kpnp_entity ents[2];
	kpnp_class_id cls[2];
	kpnp_rows_out o;

	memset(&o, 0, sizeof o);
	o.size = (uint32_t)sizeof o;
	o.player_row = &player;
	o.entities = ents;
	o.class_of = cls;
	o.rows = rows;
	o.row_stride = sizeof rows[0];
	o.capacity = 2u;
	if (kpnp_client_snapshot_read(g_h.c, kpnp_snap_num_of(n), &o) != KPNP_OK || o.count != 1u || ents[0].v != 3u) {
		return false;
	}
	*out = rows[0];
	return true;
}

/* 8.2, REQ-RECORD-012: snapshot 1, with no base, gives entity 3 frame 10 from old origin 97 (776 eighths); snapshot
   2, on snapshot 1, carries a record without head bit 1 whose head sets the bits of frame and of the fresh
   old_origin.x, with frame 11 and old origin 100. The client applies both values as any others: it reads frame 11
   from 100, and the connection stays open. */
static void stray_value_applied(void)
{
	kpnp_record rec;
	kpnp_wval start[2];
	kpnp_wval row[2];
	hand_row got;

	hand_classes();
	ch_config(&g_h);
	TEST_ASSERT(ch_create(&g_h) == KPNP_OK);
	hand_bind();
	TEST_ASSERT(ch_connected(&g_h) == KPNP_OK);
	CHECK_R(ch_send_level(&g_h, SERIAL, "main", "m1", "Level"), KPNP_OK);
	CHECK_R(ch_send_class(&g_h, 1u, KPNP_KIND_PLAYER, "kp.player", g_pl_fd, 1u), KPNP_OK);
	CHECK_R(ch_send_class(&g_h, 2u, KPNP_KIND_INPUT, "kp.input", NULL, 0u), KPNP_OK);
	CHECK_R(ch_send_class(&g_h, 3u, KPNP_KIND_ENTITY, "kp.entity", g_ent_fd, 2u), KPNP_OK);
	CHECK_R(ch_send_ready(&g_h, SERIAL), KPNP_OK);
	(void)ch_drain(&g_h, 0u);
	memset(&rec, 0, sizeof rec);
	rec.size = (uint32_t)sizeof rec;
	rec.shape = KPNP_SHAPE_ENTITY;
	rec.entity = kpnp_entity_of(3u);
	rec.class_id = kpnp_class_id_of(3u);
	rec.ref = 6u;
	kpnp_bits_set(&rec.head, 1u);
	kpnp_bits_set(&rec.head, 2u + F_FRAME);
	kpnp_bits_set(&rec.head, 2u + F_OLD_X);
	memset(row, 0, sizeof row);
	row[F_FRAME].v = 10u;
	row[F_OLD_X].v = 776u;
	CHECK_R(hand_snap(1u, 0u, &rec, NULL, row), KPNP_OK);
	TEST_CHECK(hand_read(1u, &got) && got.frame == 10 && got.old_x == 97.0f);
	start[F_FRAME] = row[F_FRAME];
	start[F_OLD_X] = row[F_OLD_X];
	memset(&rec.head, 0, sizeof rec.head); /* from the base: no head bit 1, the fresh field's bit set */
	rec.ref = 0u;
	kpnp_bits_set(&rec.head, 2u + F_FRAME);
	kpnp_bits_set(&rec.head, 2u + F_OLD_X);
	row[F_FRAME].v = 11u;
	row[F_OLD_X].v = 800u;
	CHECK_R(hand_snap(2u, 1u, &rec, start, row), KPNP_OK);
	TEST_CHECK(hand_read(2u, &got) && got.frame == 11 && got.old_x == 100.0f);
	TEST_CHECK(ch_drain(&g_h, KPNP_CEV_CLOSED) == 0u);
	TEST_CHECK(ch_destroy(&g_h));
	kpnp_arena_release(&g_cls_arena);
}

TEST_LIST = {
	{"entry_while_moving", entry_while_moving},
	{"recorder_gets_fresh_values", recorder_gets_fresh_values},
	{"client_shows_the_flag", client_shows_the_flag},
	{"stray_value_applied", stray_value_applied},
	{NULL, NULL}
};
