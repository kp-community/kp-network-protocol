/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.session_snap_rx: the snap_rx area of a client's session (conn/kpnp_session_snap_rx.h), white-box, through a
   pair of sessions joined in memory (kpnp_test_session_pair.h) whose client reads the declarations of RFC Appendix
   A.2: the snapshots of A.2 given as events, each judged by the reference model (written from the RFC alone); two
   entities started from their baselines in one part; the protocol error of a bad SNAP; a level serial of two
   bytes, and a SNAP of the serial alone; the SNAPs discarded and
   given up, counted only; what each SNAP did, and the want of a snapshot with no base while one is built and across
   a LEVEL; a LEVEL dropping every snapshot; a snapshot with no base that the budget cannot hold,
   KPNP_E_NOMEM; the budget the pool is given; and a seeded classic world written by the snapshot encoder of the
   tests (kpnp_test_snapenc.h), read whole through the session and judged by the model, with the memory the
   client's snapshots took at history 32. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_bytes.h"
#include "codec/kpnp_rowpack.h"
#include "conn/kpnp_session_decl.h"
#include "conn/kpnp_session_snap_rx.h"
#include "fuzz_snapdec_oracle.h"
#include "kpnp/codec/decl.h"
#include "kpnp/codec/payload.h"
#include "kpnp/diag.h"
#include "kpnp_test_a2.h"
#include "kpnp_test_arena.h"
#include "kpnp_test_body.h"
#include "kpnp_test_refmodel.h"
#include "kpnp_test_result.h"
#include "kpnp_test_session_pair.h"
#include "kpnp_test_snapenc.h"
#include "sm/kpnp_schema.h"

#define T0 UINT64_C(1000000)
#define MAPS 8u
#define WHY 160u
#define MAX_ENTITIES 1024u
#define SPAN(a) kpnp_span_of((a), sizeof(a))

static kpnp_test_session_pair g_pair;
static body g_body;
static uint8_t g_a2_mem[KPNP_A2_ARENA_BYTES];
static kpnp_arena g_a2_arena;
static kpnp_a2 g_a2;
static kref_model *g_model;
static kref_map *g_maps[MAPS];
static uint8_t g_out[4096];
static uint64_t g_serial = 1u; /* the level open_a2 signs on to and write_snap writes */

/* Appendix A.2's SNAP bodies: snapshot 1 with no base, 2 on 1, and 3 on 2 in two parts. */
static const uint8_t snap1[] = {0x01, 0x01, 0x00, 0x64, 0x01, 0x00, 0x7E, 0x04, 0xC0, 0x0C, 0x50, 0xC0, 0x01,
                                0x80, 0x80, 0x02, 0x5A, 0x02, 0x03, 0x00, 0x05, 0x86, 0x01, 0x03, 0x08, 0x1F,
                                0x04, 0xCE, 0x02, 0x02, 0x80, 0x19, 0xA0, 0x01, 0x02, 0x00, 0x00, 0xC0, 0x3F};
static const uint8_t snap2[] = {0x01, 0x02, 0x01, 0x69, 0x01, 0x01, 0x04, 0x10, 0x00,
                                0x05, 0x01, 0x07, 0xC6, 0x01, 0x02, 0x30, 0x03, 0x01};
static const uint8_t snap3a[] = {0x01, 0x03, 0x01, 0x6E, 0x00, 0x02, 0x00, 0x00, 0x09, 0x20, 0x80, 0x01};
static const uint8_t snap3b[] = {0x01, 0x03, 0x01, 0x6E, 0x03, 0x14, 0x46, 0x02, 0x10, 0x01};

static kpnp_test_pair_side *cli(void)
{
	return &g_pair.client;
}

static kpnp_result to_client(kpnp_reg_place place, uint64_t type, kpnp_span b)
{
	return kpnp_test_session_pair_recv(&g_pair, cli(), place, kpnp_msg_type_of(type), b);
}

static kpnp_result snap_in(kpnp_span b)
{
	return to_client(KPNP_PLACE_D, KPNP_MSG_SNAP, b);
}

/* 7.1: LEVEL serial, flags 0, tick 100 ms, player 1, game "main", map "m1", title "Level", movement "kp.pmove". */
static kpnp_span level_body(uint64_t serial)
{
	memset(&g_body, 0, sizeof g_body);
	put_varint(&g_body, serial);
	put_varint(&g_body, 0u);
	put_varint(&g_body, 100000u);
	put_varint(&g_body, 1u);
	put_text(&g_body, "main");
	put_text(&g_body, "m1");
	put_text(&g_body, "Level");
	put_text(&g_body, "kp.pmove");
	put_varint(&g_body, 0u);
	return kpnp_span_of(g_body.b, g_body.n);
}

/* The pair connected, the client's own max_entities as given. */
static void connect_pair(uint32_t max_entities)
{
	kpnp_params_config c = kpnp_test_pair_config(KPNP_FROM_CLIENT);
	kpnp_params_config s = kpnp_test_pair_config(KPNP_FROM_SERVER);

	c.own.max_entities = max_entities;
	TEST_ASSERT(kpnp_test_session_pair_connect(&g_pair, &c, &s, kpnp_time_of(T0)) == KPNP_OK);
}

/* The model with A.2's declarations, and its maps. */
static void model_open(void)
{
	kref_bytes kb;
	kpnp_span b;
	uint32_t i;

	g_model = kref_model_create(MAX_ENTITIES, KPNP_A2_MAX_FIELDS);
	TEST_ASSERT(g_model != NULL);
	kref_level(g_model, 1u);
	for (i = 1u; i <= KPNP_A2_TABLES; i++) {
		b = kpnp_a2_tabledef_body(i);
		kb.p = b.p;
		kb.n = b.n;
		TEST_ASSERT(kref_tabledef(g_model, kb) == KREF_OK);
	}
	for (i = 1u; i <= KPNP_A2_CLASSES; i++) {
		b = kpnp_a2_classdef_body(i);
		kb.p = b.p;
		kb.n = b.n;
		TEST_ASSERT(kref_classdef(g_model, kb) == KREF_OK);
	}
	b = kpnp_a2_baseline_body();
	kb.p = b.p;
	kb.n = b.n;
	TEST_ASSERT(kref_baseline(g_model, kb) == KREF_OK);
	for (i = 0u; i < MAPS; i++) {
		g_maps[i] = kref_map_create(MAX_ENTITIES, KPNP_A2_MAX_FIELDS, 4096u);
		TEST_ASSERT(g_maps[i] != NULL);
	}
}

static void model_close(void)
{
	size_t i;

	for (i = 0u; i < MAPS; i++) {
		kref_map_destroy(g_maps[i]);
		g_maps[i] = NULL;
	}
	kref_model_destroy(g_model);
	g_model = NULL;
}

/* The pair connected (the client's max_entities as given); the client reads LEVEL g_serial (and every level before
   it) and A.2's tables, classes and baseline; A.2's classes compiled here for the writers; the model opened. */
static void open_a2_with(uint32_t max_entities)
{
	kpnp_arena_config a = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_a2_mem, sizeof g_a2_mem), NULL);
	uint32_t i;

	connect_pair(max_entities);
	for (i = 1u; i < g_serial; i++) {
		CHECK_R(to_client(KPNP_PLACE_S0, KPNP_MSG_LEVEL, level_body(i)), KPNP_OK); /* the levels before */
	}
	kpnp_test_arena_start(&g_a2_arena);
	TEST_ASSERT(kpnp_arena_init(&g_a2_arena, &a) == KPNP_OK);
	kpnp_a2_init(&g_a2);
	TEST_ASSERT(kpnp_a2_compile(&g_a2, &g_a2_arena) == KPNP_OK);
	CHECK_R(to_client(KPNP_PLACE_S0, KPNP_MSG_LEVEL, level_body(g_serial)), KPNP_OK);
	for (i = 1u; i <= KPNP_A2_TABLES; i++) {
		CHECK_R(to_client(KPNP_PLACE_S0, KPNP_MSG_TABLEDEF, kpnp_a2_tabledef_body(i)), KPNP_OK);
	}
	for (i = 1u; i <= KPNP_A2_CLASSES; i++) {
		CHECK_R(to_client(KPNP_PLACE_S0, KPNP_MSG_CLASSDEF, kpnp_a2_classdef_body(i)), KPNP_OK);
	}
	CHECK_R(to_client(KPNP_PLACE_S0, KPNP_MSG_BASELINE, kpnp_a2_baseline_body()), KPNP_OK);
	TEST_ASSERT(cli()->rx_result == KPNP_OK);
	kpnp_test_session_pair_clear(&g_pair);
	model_open();
}

static void open_a2(void)
{
	open_a2_with(MAX_ENTITIES);
}

static void close_a2(void)
{
	model_close();
	kpnp_arena_release(&g_a2_arena);
}

/* The model's reading of the parts over its map of snapshot base (0: none), into its map of snapshot number. */
static void model_apply(uint64_t base, const kpnp_span *parts, size_t n, uint64_t number)
{
	kref_bytes kb[4];
	size_t i;

	TEST_ASSERT(n <= 4u);
	for (i = 0u; i < n; i++) {
		kb[i].p = parts[i].p;
		kb[i].n = parts[i].n;
	}
	TEST_ASSERT(kref_snap_apply(g_model, base != 0u ? g_maps[base % MAPS] : NULL, kb, n, g_maps[number % MAPS]) ==
	            KREF_OK);
}

/* The session's snapshot number against the model's map of it. */
static void check_held(uint64_t number)
{
	kpnp_snapdec_snap s;
	char why[WHY] = "";

	CHECK_R(kpnp_session_snap_rx_get(cli()->s, kpnp_snap_num_of(number), &s), KPNP_OK);
	TEST_CHECK_(sdo_snap_matches(&s, kpnp_session_decl_rec_ctx(cli()->s), g_maps[number % MAPS], why, sizeof why),
	            "snapshot %u: %s", (unsigned)number, why);
}

/* The latest SNAPSHOT event is of snapshot number: its entities and its record (the "vis") the snapshot's, and the
   area's info its tick, input and player class (A.2's player class is 2). */
static void check_event(uint64_t number)
{
	const kpnp_session_event *e = kpnp_test_pair_last_event(cli(), KPNP_SESEV_SNAPSHOT);
	kpnp_session_snap_info info;
	kpnp_snapdec_snap s;

	TEST_ASSERT(e != NULL);
	CHECK_R(kpnp_session_snap_rx_get(cli()->s, kpnp_snap_num_of(number), &s), KPNP_OK);
	TEST_CHECK(e->snap.v == number && e->entities == (uint32_t)s.count);
	TEST_CHECK(e->record.n == s.vis.n && (s.vis.n == 0u || memcmp(e->record.p, s.vis.p, s.vis.n) == 0));
	memset(&info, 0, sizeof info);
	TEST_CHECK(kpnp_session_snap_rx_info(cli()->s, &info));
	TEST_CHECK(info.tick.v == s.tick.v && info.input.v == s.input.v && info.player_class.v == 2u);
}

static uint64_t newest(void)
{
	kpnp_snap_num n = kpnp_snap_num_of(0u);

	return kpnp_session_snap_rx_newest(cli()->s, &n) ? n.v : 0u;
}

static bool has_info(void)
{
	kpnp_session_snap_info info;

	memset(&info, 0, sizeof info);
	return kpnp_session_snap_rx_info(cli()->s, &info);
}

static kpnp_conn_stats stats(void)
{
	kpnp_conn_stats st;

	memset(&st, 0, sizeof st);
	st.size = (uint32_t)sizeof st;
	kpnp_session_snap_rx_stats(cli()->s, &st);
	return st;
}

/* ---- A.2 ---- */

/* 8.1 to 8.4, A.2: snapshots 1, 2 (on 1) and 3 (on 2, two parts): one event each, given when the snapshot is
   complete and not before, each snapshot the model's reading of the same bytes; the newest held for INPUT. */
static void a2_snapshots_give_events(void)
{
	kpnp_span p1 = SPAN(snap1);
	kpnp_span p2 = SPAN(snap2);
	kpnp_span p3[2] = {SPAN(snap3a), SPAN(snap3b)};

	open_a2();
	TEST_CHECK(newest() == 0u && !has_info());
	CHECK_R(snap_in(p1), KPNP_OK);
	model_apply(0u, &p1, 1u, 1u);
	check_held(1u);
	check_event(1u);
	TEST_CHECK(newest() == 1u);
	CHECK_R(snap_in(p2), KPNP_OK);
	model_apply(1u, &p2, 1u, 2u);
	check_held(2u);
	check_event(2u);
	CHECK_R(snap_in(p3[0]), KPNP_OK);
	TEST_CHECK(kpnp_test_pair_events(cli(), KPNP_SESEV_SNAPSHOT) == 2u && newest() == 2u);
	TEST_CHECK(!has_info()); /* no event of this SNAP */
	CHECK_R(snap_in(p3[1]), KPNP_OK);
	model_apply(2u, p3, 2u, 3u);
	check_held(3u);
	check_event(3u);
	TEST_CHECK(kpnp_test_pair_events(cli(), KPNP_SESEV_SNAPSHOT) == 3u && newest() == 3u);
	TEST_CHECK(stats().snaps_received == 3u && stats().snaps_incomplete == 0u);
	TEST_CHECK(cli()->rx_result == KPNP_OK && kpnp_test_pair_proto_error(cli()) == 0u);
	close_a2();
}

/* ---- bodies written here ---- */

/* One record of a SNAP: entity (0: the player record) of class cls_id, its row, started from zero or from the
   entity's baseline. */
typedef struct rec_in {
	uint32_t entity;
	uint32_t cls_id;
	bool baseline;
	kpnp_wval row[KPNP_A2_MAX_FIELDS];
} rec_in;

static void rec_of(const rec_in *r, kpnp_record *rec)
{
	const kpnp_wval *start = r->baseline ? g_a2.baseline : NULL;
	kpnp_bits head;

	memset(rec, 0, sizeof *rec);
	rec->size = (uint32_t)sizeof *rec;
	rec->shape = r->entity == 0u ? KPNP_SHAPE_PLAYER : KPNP_SHAPE_ENTITY;
	rec->entity = kpnp_entity_of(r->entity);
	rec->class_id = kpnp_class_id_of(r->cls_id);
	rec->ref = 2u * r->cls_id + (r->baseline ? 1u : 0u);
	kpnp_bits_set(&rec->head, 1u);
	memset(&head, 0, sizeof head);
	CHECK_R(kpnp_record_diff(rec, g_a2.cls[r->cls_id], start, r->row, &head), KPNP_OK);
	kpnp_bits_set(&head, 1u);
	rec->head = head;
}

/* A SNAP of level g_serial in one part, numbered number with no base, at tick: the n records of r in rising order,
   the player's first, and no area bits; into g_out. */
static kpnp_span write_snap(uint64_t number, uint64_t tick, const rec_in *r, size_t n)
{
	kpnp_body_writer bw;
	kpnp_snap_head h;
	size_t i;

	memset(&h, 0, sizeof h);
	h.size = (uint32_t)sizeof h;
	h.level = kpnp_level_serial_of(g_serial);
	h.number = kpnp_snap_num_of(number);
	h.tick = kpnp_tick_of(tick);
	memset(&bw, 0, sizeof bw);
	bw.size = (uint32_t)sizeof bw;
	CHECK_R(kpnp_body_writer_init(&bw, kpnp_mspan_of(g_out, sizeof g_out)), KPNP_OK);
	CHECK_R(kpnp_snap_write_head(&bw, &h), KPNP_OK);
	for (i = 0u; i < n; i++) {
		kpnp_record rec;
		const kpnp_wval *start = r[i].baseline ? g_a2.baseline : NULL;

		rec_of(&r[i], &rec);
		if (i == 0u) {
			CHECK_R(kpnp_snap_write_player(&bw, &rec, g_a2.cls[r[i].cls_id], start, r[i].row), KPNP_OK);
			CHECK_R(kpnp_snap_write_vis(&bw, kpnp_span_of(NULL, 0u)), KPNP_OK);
		} else {
			CHECK_R(kpnp_body_write_record(&bw, &rec, g_a2.cls[r[i].cls_id], start, r[i].row), KPNP_OK);
		}
	}
	CHECK_R(kpnp_snap_mark_last(&bw), KPNP_OK);
	return kpnp_span_of(g_out, bw.len);
}

/* A snapshot with no base that holds the player record alone (A.2's player class, every value zero). */
static kpnp_span bare_snap(uint64_t number)
{
	static rec_in player;

	memset(&player, 0, sizeof player);
	player.cls_id = 2u;
	return write_snap(number, 100u + number, &player, 1u);
}

/* Part `part` of snapshot number with no base, at level g_serial: part 0 holds the player record alone (A.2's player
   class, every value zero), a later part no record; the last when last. */
static kpnp_span bare_part(uint64_t number, uint64_t part, bool last)
{
	static rec_in player;
	kpnp_body_writer bw;
	kpnp_snap_head h;
	kpnp_record rec;

	memset(&h, 0, sizeof h);
	h.size = (uint32_t)sizeof h;
	h.level = kpnp_level_serial_of(g_serial);
	h.number = kpnp_snap_num_of(number);
	h.tick = kpnp_tick_of(100u + number);
	h.pf = part << 1;
	memset(&bw, 0, sizeof bw);
	bw.size = (uint32_t)sizeof bw;
	CHECK_R(kpnp_body_writer_init(&bw, kpnp_mspan_of(g_out, sizeof g_out)), KPNP_OK);
	CHECK_R(kpnp_snap_write_head(&bw, &h), KPNP_OK);
	if (part == 0u) {
		memset(&player, 0, sizeof player);
		player.cls_id = 2u;
		rec_of(&player, &rec);
		CHECK_R(kpnp_snap_write_player(&bw, &rec, g_a2.cls[2], NULL, player.row), KPNP_OK);
		CHECK_R(kpnp_snap_write_vis(&bw, kpnp_span_of(NULL, 0u)), KPNP_OK);
	}
	if (last) {
		CHECK_R(kpnp_snap_mark_last(&bw), KPNP_OK);
	}
	return kpnp_span_of(g_out, bw.len);
}

/* 8.5: entity e's BASELINE, of A.2's class 1 with the values of A.2's baseline of entity 5. */
static kpnp_span baseline_body(uint32_t e)
{
	kpnp_record rec;
	size_t len = 0u;

	memset(&rec, 0, sizeof rec);
	rec.size = (uint32_t)sizeof rec;
	rec.shape = KPNP_SHAPE_BASELINE;
	rec.entity = kpnp_entity_of(e);
	rec.class_id = kpnp_class_id_of(1u);
	CHECK_R(kpnp_record_diff(&rec, g_a2.cls[1], NULL, g_a2.baseline, &rec.head), KPNP_OK); /* the fields it sends */
	CHECK_R(kpnp_baseline_write(&rec, g_a2.cls[1], g_a2.baseline, kpnp_mspan_of(g_out, sizeof g_out), &len),
	        KPNP_OK);
	return kpnp_span_of(g_out, len);
}

/* 8.2, 8.5: two entities whose records start from their baselines in one part: the baseline answer (the decl area's,
   through the schema) is asked for twice while the part is read, and each row is its record over its own baseline. */
static void baseline_read_twice_in_one_part(void)
{
	static rec_in r[3];
	kpnp_snapdec_snap s;
	kpnp_classdef d;
	size_t i;

	open_a2();
	CHECK_R(to_client(KPNP_PLACE_S0, KPNP_MSG_BASELINE, baseline_body(6u)), KPNP_OK);
	memset(r, 0, sizeof r);
	r[0].cls_id = 2u;
	for (i = 1u; i < 3u; i++) {
		r[i].entity = (uint32_t)(4u + i); /* 5 and 6 */
		r[i].cls_id = 1u;
		r[i].baseline = true;
		memcpy(r[i].row, g_a2.baseline, sizeof r[i].row);
		r[i].row[0].v += 8u * i; /* origin x moved, each by its own step */
	}
	CHECK_R(snap_in(write_snap(1u, 50u, r, 3u)), KPNP_OK);
	TEST_CHECK(cli()->rx_result == KPNP_OK && kpnp_test_pair_events(cli(), KPNP_SESEV_SNAPSHOT) == 1u);
	CHECK_R(kpnp_session_snap_rx_get(cli()->s, kpnp_snap_num_of(1u), &s), KPNP_OK);
	TEST_ASSERT(s.count == 2u);
	memset(&d, 0, sizeof d);
	d.size = (uint32_t)sizeof d;
	CHECK_R(kpnp_class_info(g_a2.cls[1], &d), KPNP_OK);
	for (i = 1u; i < 3u; i++) {
		kpnp_wval w[KPNP_CLASS_MAX_FIELDS];
		kpnp_snapdec_row row;
		size_t f;

		CHECK_R(kpnp_snapdec_row_at(&s, i, &row), KPNP_OK);
		CHECK_R(kpnp_rowpack_unpack(g_a2.cls[1], row.packed, w), KPNP_OK);
		TEST_CHECK(row.entity.v == r[i].entity && row.cls.v == 1u);
		for (f = 0u; f < d.field_count && f < KPNP_A2_MAX_FIELDS; f++) {
			TEST_CHECK_(w[f].v == r[i].row[f].v, "entity %u field %u: %llu, not %llu", (unsigned)r[i].entity,
			            (unsigned)f, (unsigned long long)w[f].v, (unsigned long long)r[i].row[f].v);
		}
	}
	close_a2();
}

/* ---- a snapshot with no base wanted (8.3, 13) ---- */

/* 8.3, 13: from want_nobase until a snapshot with no base is complete, no snapshot is acknowledged: ack is false and
   gives 0 though snapshots are held; a snapshot with a base completing does not end the want, one with no base does,
   and the newest snapshot is acknowledged again. */
static void want_nobase_until_a_snapshot_with_no_base(void)
{
	kpnp_span p1 = SPAN(snap1);
	kpnp_span p2 = SPAN(snap2);
	kpnp_span p3[2] = {SPAN(snap3a), SPAN(snap3b)};
	kpnp_snap_num out = kpnp_snap_num_of(9u);

	open_a2();
	TEST_CHECK(!kpnp_session_snap_rx_nobase_wanted(cli()->s));
	CHECK_R(snap_in(p1), KPNP_OK);
	TEST_CHECK(kpnp_session_snap_rx_ack(cli()->s, &out) && out.v == 1u);
	kpnp_session_snap_rx_want_nobase(cli()->s);
	TEST_CHECK(kpnp_session_snap_rx_nobase_wanted(cli()->s));
	out = kpnp_snap_num_of(9u);
	TEST_CHECK(!kpnp_session_snap_rx_ack(cli()->s, &out) && out.v == 0u);
	TEST_CHECK(newest() == 1u); /* the snapshot is held all the same */
	CHECK_R(snap_in(p2), KPNP_OK); /* on snapshot 1 */
	CHECK_R(snap_in(p3[0]), KPNP_OK);
	CHECK_R(snap_in(p3[1]), KPNP_OK); /* on snapshot 2 */
	TEST_CHECK(newest() == 3u && kpnp_session_snap_rx_nobase_wanted(cli()->s));
	out = kpnp_snap_num_of(9u);
	TEST_CHECK(!kpnp_session_snap_rx_ack(cli()->s, &out) && out.v == 0u);
	CHECK_R(snap_in(bare_snap(4u)), KPNP_OK); /* no base */
	TEST_CHECK(!kpnp_session_snap_rx_nobase_wanted(cli()->s));
	TEST_CHECK(kpnp_session_snap_rx_ack(cli()->s, &out) && out.v == 4u);
	TEST_CHECK(cli()->rx_result == KPNP_OK && kpnp_test_pair_proto_error(cli()) == 0u);
	close_a2();
}

static kpnp_session_snap_did did(void)
{
	return kpnp_session_snap_rx_did(cli()->s);
}

static bool recordable(uint64_t number, uint64_t base)
{
	return kpnp_session_snap_rx_recordable(cli()->s, kpnp_snap_num_of(number), kpnp_snap_num_of(base));
}

/* 8.3, 13: a snapshot with no base being built when the want begins: complete, it neither ends the want nor is one of
   a recording; a newer one with no base is, and ends it. While none is wanted every SNAP is one of a recording. */
static void want_nobase_while_one_is_built(void)
{
	open_a2();
	CHECK_R(snap_in(bare_part(1u, 0u, false)), KPNP_OK);
	TEST_CHECK(did() == KPNP_SESSION_SNAP_TAKEN && recordable(1u, 0u) && recordable(1u, 1u));
	kpnp_session_snap_rx_want_nobase(cli()->s);
	TEST_CHECK(kpnp_session_snap_rx_nobase_wanted(cli()->s));
	CHECK_R(snap_in(bare_part(1u, 1u, true)), KPNP_OK);
	TEST_CHECK(did() == KPNP_SESSION_SNAP_COMPLETE && newest() == 1u);
	TEST_CHECK(kpnp_session_snap_rx_nobase_wanted(cli()->s) && !recordable(1u, 0u));
	CHECK_R(snap_in(bare_part(2u, 0u, false)), KPNP_OK);
	TEST_CHECK(did() == KPNP_SESSION_SNAP_TAKEN && recordable(2u, 0u) && !recordable(2u, 1u));
	CHECK_R(snap_in(bare_part(2u, 1u, true)), KPNP_OK);
	TEST_CHECK(did() == KPNP_SESSION_SNAP_COMPLETE && !kpnp_session_snap_rx_nobase_wanted(cli()->s));
	TEST_CHECK(recordable(2u, 0u) && recordable(3u, 2u));
	TEST_CHECK(cli()->rx_result == KPNP_OK && kpnp_test_pair_proto_error(cli()) == 0u);
	close_a2();
}

/* 8.3, 13: the want outlives a LEVEL; the new level's first snapshot, which has no base, ends it. */
static void want_nobase_across_a_level(void)
{
	uint32_t i;

	open_a2();
	CHECK_R(snap_in(SPAN(snap1)), KPNP_OK);
	CHECK_R(snap_in(bare_part(2u, 0u, false)), KPNP_OK);
	kpnp_session_snap_rx_want_nobase(cli()->s);
	CHECK_R(to_client(KPNP_PLACE_S0, KPNP_MSG_LEVEL, level_body(2u)), KPNP_OK);
	TEST_CHECK(kpnp_session_snap_rx_nobase_wanted(cli()->s) && did() == KPNP_SESSION_SNAP_NONE);
	for (i = 1u; i <= KPNP_A2_TABLES; i++) {
		CHECK_R(to_client(KPNP_PLACE_S0, KPNP_MSG_TABLEDEF, kpnp_a2_tabledef_body(i)), KPNP_OK);
	}
	for (i = 1u; i <= KPNP_A2_CLASSES; i++) {
		CHECK_R(to_client(KPNP_PLACE_S0, KPNP_MSG_CLASSDEF, kpnp_a2_classdef_body(i)), KPNP_OK);
	}
	g_serial = 2u;
	CHECK_R(snap_in(bare_part(1u, 0u, true)), KPNP_OK); /* numbered below the level before's */
	g_serial = 1u;
	TEST_CHECK(did() == KPNP_SESSION_SNAP_COMPLETE && !kpnp_session_snap_rx_nobase_wanted(cli()->s));
	close_a2();
}

/* 8.3, 8.4: what each SNAP did: a part taken, one that completes its snapshot, and the discards (a base not held, a
   part of an older snapshot, a part of a snapshot given up); none after a LEVEL. */
static void did_of_each_snap(void)
{
	open_a2();
	TEST_CHECK(did() == KPNP_SESSION_SNAP_NONE);
	CHECK_R(snap_in(SPAN(snap2)), KPNP_OK); /* its base, 1, is not held */
	TEST_CHECK(did() == KPNP_SESSION_SNAP_DISCARDED);
	CHECK_R(snap_in(SPAN(snap1)), KPNP_OK);
	TEST_CHECK(did() == KPNP_SESSION_SNAP_COMPLETE && has_info());
	CHECK_R(snap_in(SPAN(snap2)), KPNP_OK);
	CHECK_R(snap_in(SPAN(snap3a)), KPNP_OK);
	TEST_CHECK(did() == KPNP_SESSION_SNAP_TAKEN && !has_info());
	CHECK_R(snap_in(SPAN(snap1)), KPNP_OK); /* older */
	TEST_CHECK(did() == KPNP_SESSION_SNAP_DISCARDED);
	CHECK_R(snap_in(bare_snap(5u)), KPNP_OK); /* gives up snapshot 3 */
	TEST_CHECK(did() == KPNP_SESSION_SNAP_COMPLETE);
	CHECK_R(snap_in(SPAN(snap3b)), KPNP_OK);
	TEST_CHECK(did() == KPNP_SESSION_SNAP_DISCARDED);
	CHECK_R(to_client(KPNP_PLACE_S0, KPNP_MSG_LEVEL, level_body(2u)), KPNP_OK);
	TEST_CHECK(did() == KPNP_SESSION_SNAP_NONE);
	close_a2();
}

/* ---- refusals and discards ---- */

/* 8.1, 8.2: a SNAP whose number is 0 is malformed: a protocol error with the decoder's diagnostic, and no event. */
static void bad_snap_is_a_protocol_error(void)
{
	static const uint8_t zero_number[] = {0x01, 0x00, 0x00, 0x64, 0x01, 0x00};

	open_a2();
	CHECK_R(snap_in(SPAN(zero_number)), KPNP_E_PROTOCOL);
	TEST_CHECK(kpnp_test_pair_proto_error(cli()) == KPNP_DIAG_SNAP_BAD);
	TEST_CHECK(kpnp_test_pair_events(cli(), KPNP_SESEV_SNAPSHOT) == 0u);
	close_a2();
}

/* 6.1, 8.2: the body is rebuilt from what follows the serial: at a level serial of two bytes (128) a SNAP completes
   its snapshot; a SNAP of the serial alone is malformed, a protocol error (KPNP_DIAG_SNAP_BAD) with no event. */
static void serial_of_two_bytes_and_serial_alone(void)
{
	static const uint8_t serial_alone[] = {0x01};

	g_serial = 128u;
	open_a2();
	CHECK_R(snap_in(bare_snap(1u)), KPNP_OK);
	TEST_CHECK(kpnp_test_pair_events(cli(), KPNP_SESEV_SNAPSHOT) == 1u && newest() == 1u);
	close_a2();
	g_serial = 1u;
	open_a2();
	CHECK_R(snap_in(SPAN(serial_alone)), KPNP_E_PROTOCOL);
	TEST_CHECK(kpnp_test_pair_proto_error(cli()) == KPNP_DIAG_SNAP_BAD);
	TEST_CHECK(kpnp_test_pair_events(cli(), KPNP_SESEV_SNAPSHOT) == 0u);
	close_a2();
}

/* Each on top of snapshot 1 with a client's max_entities of 32; the prefix 01 02 01 69 01 01 00 00 is snapshot 2
   against 1, one part, input 1, the player as the base has it and the area bits of the base. */
typedef struct bad_case {
	const char *name;
	uint8_t bytes[24];
	size_t n;
} bad_case;

static const bad_case record_cases[] = {
	{"removal with another bit", {1, 2, 1, 0x69, 1, 1, 0, 0, 5, 3}, 10u},
	{"player head bit 0", {1, 2, 1, 0x69, 1, 1, 1, 0}, 8u},
	{"a head bit beyond the class", {1, 2, 1, 0x69, 1, 1, 0, 0, 9, 0x80, 0x08, 0}, 12u},
	{"a class not declared", {1, 2, 1, 0x69, 1, 1, 0, 0, 12, 2, 0x12}, 11u},
	{"a class of the wrong kind", {1, 2, 1, 0x69, 1, 1, 0, 0, 12, 2, 4}, 11u},
	{"a baseline not held", {1, 2, 1, 0x69, 1, 1, 0, 0, 12, 2, 3}, 11u},
	{"a player ref to a baseline", {1, 2, 1, 0x69, 1, 1, 2, 5, 0}, 9u},
	{"a step of zero", {1, 2, 1, 0x69, 1, 1, 0, 0, 0, 2, 2}, 11u},
	{"from a base that does not hold it", {1, 2, 1, 0x69, 1, 1, 0, 0, 12, 4, 8}, 11u},
	{"a removal the base does not hold", {1, 2, 1, 0x69, 1, 1, 0, 0, 12, 1}, 10u},
	{"a player without ref and no base", {1, 2, 0, 0x69, 1, 0, 0, 0}, 8u},
	{"an entity at max_entities", {1, 2, 1, 0x69, 1, 1, 0, 0, 32, 2, 2}, 11u},
	{"a record cut short", {1, 2, 1, 0x69, 1, 1, 0, 0, 9}, 9u},
	{"a head with no player record", {1, 2, 1, 0x69, 1}, 5u},
};

/* 8.2 (REQ-RECORD-002 to -010): each record error in a SNAP is the session's protocol error, with the decoder's
   diagnostic, and gives no event. */
static void record_errors_are_protocol_errors(void)
{
	size_t i;

	for (i = 0u; i < sizeof record_cases / sizeof record_cases[0]; i++) {
		const bad_case *c = &record_cases[i];

		open_a2_with(32u);
		CHECK_R(snap_in(SPAN(snap1)), KPNP_OK);
		kpnp_test_session_pair_clear(&g_pair);
		TEST_CHECK_(snap_in(kpnp_span_of(c->bytes, c->n)) == KPNP_E_PROTOCOL, "%s", c->name);
		TEST_CHECK_(kpnp_test_pair_proto_error(cli()) == KPNP_DIAG_SNAP_BAD, "%s", c->name);
		TEST_CHECK_(kpnp_test_pair_events(cli(), KPNP_SESEV_SNAPSHOT) == 0u && newest() == 1u, "%s", c->name);
		close_a2();
	}
}

/* 8.3, 8.4: a SNAP whose base is not held and a part of an older snapshot are discarded without error: counted, no
   event, nothing held changed. */
static void discards_counted_only(void)
{
	kpnp_span p1 = SPAN(snap1);

	open_a2();
	CHECK_R(snap_in(SPAN(snap2)), KPNP_OK); /* its base, 1, is not held */
	TEST_CHECK(kpnp_test_pair_diags(cli(), KPNP_DIAG_SNAP_NO_BASE) == 1u && newest() == 0u);
	CHECK_R(snap_in(p1), KPNP_OK);
	CHECK_R(snap_in(bare_snap(4u)), KPNP_OK);
	CHECK_R(snap_in(p1), KPNP_OK); /* older than 4 */
	TEST_CHECK(kpnp_test_pair_diags(cli(), KPNP_DIAG_SNAP_DROPPED) == 1u);
	TEST_CHECK(kpnp_test_pair_events(cli(), KPNP_SESEV_SNAPSHOT) == 2u && newest() == 4u);
	TEST_CHECK(cli()->rx_result == KPNP_OK && stats().snaps_received == 2u && stats().snaps_incomplete == 0u);
	close_a2();
}

/* 8.4: a part of a newer snapshot gives up the incomplete one: counted in snaps_incomplete. */
static void given_up_counted_incomplete(void)
{
	open_a2();
	CHECK_R(snap_in(SPAN(snap1)), KPNP_OK);
	CHECK_R(snap_in(SPAN(snap2)), KPNP_OK);
	CHECK_R(snap_in(SPAN(snap3a)), KPNP_OK);
	CHECK_R(snap_in(bare_snap(5u)), KPNP_OK);
	TEST_CHECK(stats().snaps_incomplete == 1u && stats().snaps_received == 3u && newest() == 5u);
	CHECK_R(snap_in(SPAN(snap3b)), KPNP_OK); /* of the snapshot given up */
	TEST_CHECK(kpnp_test_pair_events(cli(), KPNP_SESEV_SNAPSHOT) == 3u && cli()->rx_result == KPNP_OK);
	close_a2();
}

/* REQ-LEVEL-006: a LEVEL drops every snapshot of the level before; its first SNAP makes a new decoder. */
static void level_drops_the_snapshots(void)
{
	kpnp_snapdec_snap s;

	open_a2();
	CHECK_R(snap_in(SPAN(snap1)), KPNP_OK);
	TEST_CHECK(newest() == 1u);
	CHECK_R(to_client(KPNP_PLACE_S0, KPNP_MSG_LEVEL, level_body(2u)), KPNP_OK);
	TEST_CHECK(newest() == 0u && !has_info());
	CHECK_R(kpnp_session_snap_rx_get(cli()->s, kpnp_snap_num_of(1u), &s), KPNP_EMPTY);
	CHECK_R(snap_in(SPAN(snap1)), KPNP_OK); /* of level 1: discarded before the area */
	TEST_CHECK(newest() == 0u);
	TEST_CHECK(stats().snaps_received == 1u); /* the counters are the connection's */
	close_a2();
}

/* kpnp/kpnp.h, the client's configuration: a snapshot with no base that the pool cannot hold when nothing is held is
   this side's fault, KPNP_E_NOMEM (reason 1 at the endpoint); the decoder refuses every later part. */
static void no_base_snapshot_beyond_the_budget_is_nomem(void)
{
	open_a2();
	kpnp_session_snap_rx_set_budget(cli()->s, 1u); /* nothing left beside the reserve: a pool budget of 1 */
	CHECK_R(snap_in(SPAN(snap1)), KPNP_E_NOMEM);
	TEST_CHECK(newest() == 0u && kpnp_test_pair_events(cli(), KPNP_SESEV_SNAPSHOT) == 0u);
	TEST_CHECK(kpnp_test_pair_proto_error(cli()) == 0u && stats().snaps_incomplete == 1u);
	CHECK_R(snap_in(bare_snap(2u)), KPNP_E_STATE);
	close_a2();
}

/* The pool budget: none given, what is left less a quarter, at least the staging, saturating. */
static void budget_table(void)
{
	static const struct {
		size_t level_budget;
		size_t held;
		size_t want;
	} rows[] = {
		{0u, 0u, 0u},
		{0u, 12345u, 0u},
		{4000000u, 0u, 3000000u},
		{4000000u, 1000000u, 2250000u},
		{4u * KPNP_SCHEMA_STAGE, 0u, 3u * KPNP_SCHEMA_STAGE},
		{2u * KPNP_SCHEMA_STAGE, 0u, KPNP_SCHEMA_STAGE},
		{KPNP_SCHEMA_STAGE + 1u, 0u, 1u},
		{KPNP_SCHEMA_STAGE, 0u, 1u},
		{1u, 0u, 1u},
		{1000u, 5000u, 1u},
		{SIZE_MAX, 0u, SIZE_MAX - SIZE_MAX / 4u},
		{SIZE_MAX, SIZE_MAX, 1u},
	};
	size_t i;

	for (i = 0u; i < sizeof rows / sizeof rows[0]; i++) {
		size_t got = kpnp_session_snap_rx_budget(rows[i].level_budget, rows[i].held);

		TEST_CHECK_(got == rows[i].want, "row %u: %llu", (unsigned)i, (unsigned long long)got);
	}
}

/* ---- a classic world ---- */

#define W_EDICTS 256u
#define W_SNAPS 40u
#define W_MAPS 3u

static uint8_t g_level_mem[(size_t)4 << 20];
static uint8_t g_decl[2048];

/* The client's level arena over g_level_mem, then LEVEL KTS_SERIAL and the classic tables and classes. */
static void classic_level(const kts *t)
{
	kpnp_arena_config a = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_level_mem, sizeof g_level_mem), NULL);
	size_t len = 0u;
	size_t i;

	kpnp_arena_release(&cli()->level);
	kpnp_test_arena_start(&cli()->level);
	TEST_ASSERT(kpnp_arena_init(&cli()->level, &a) == KPNP_OK);
	for (i = 1u; i <= KTS_SERIAL; i++) { /* the serials rise one by one (7.1) */
		CHECK_R(to_client(KPNP_PLACE_S0, KPNP_MSG_LEVEL, level_body(i)), KPNP_OK);
	}
	for (i = 0u; i < KC_TABLES; i++) {
		CHECK_R(kpnp_tabledef_write(&t->profile.tdef[i], kpnp_mspan_of(g_decl, sizeof g_decl), &len), KPNP_OK);
		CHECK_R(to_client(KPNP_PLACE_S0, KPNP_MSG_TABLEDEF, kpnp_span_of(g_decl, len)), KPNP_OK);
	}
	for (i = 0u; i < KC_CLASSES; i++) {
		CHECK_R(kpnp_classdef_write(&t->profile.def[i], kpnp_mspan_of(g_decl, sizeof g_decl), &len), KPNP_OK);
		CHECK_R(to_client(KPNP_PLACE_S0, KPNP_MSG_CLASSDEF, kpnp_span_of(g_decl, len)), KPNP_OK);
	}
	TEST_ASSERT(cli()->rx_result == KPNP_OK);
}

/* Snapshot n of the world made by the encoder (on the newest the client holds), handed to the client part by part
   and applied by the model; out is what the encoder made. */
static void world_snap(kts *t, const kc_world *w, uint64_t n, kref_map **maps, kpnp_snapenc_out *out)
{
	kpnp_snapenc_in in = kts_in(t, 0u, n, newest());
	size_t at = 0u;
	size_t p;

	kts_world_view(t, w, 0u, &in);
	in.history = 32u;
	in.max_parts = 32u;
	in.has_last = n > 1u;
	in.last_tick = kpnp_tick_of(w->tick);
	CHECK_R(kpnp_snapenc_make(t->enc, t->ts, &in, out), KPNP_OK);
	TEST_ASSERT(kts_apply(t, out, out->base.v != 0u ? maps[out->base.v % W_MAPS] : NULL, maps[n % W_MAPS]) ==
	            KREF_OK);
	for (p = 0u; p < out->parts; p++) {
		CHECK_R(snap_in(kpnp_span_of(t->out + at, out->part_end[p] - at)), KPNP_OK);
		at = out->part_end[p];
	}
}

/* A seeded classic world, its snapshots made by the encoder against the newest the client holds, each read whole by
   the client's session: every one is the model's reading of the same parts. The level memory the snapshots took at
   history 32 is printed. */
static void classic_world_against_the_reference(void)
{
	kts_config kc = {(size_t)32 << 20, 1u, W_EDICTS, MAX_ENTITIES, 8192u, (size_t)1 << 20};
	kc_world_config wc = {0x5EED0505u, 1u, 90u, 60u, W_EDICTS, {0}};
	kref_map *maps[W_MAPS];
	kpnp_snapenc_out out;
	kc_world *w = kc_world_create(&wc);
	kts *t = NULL;
	size_t before;
	size_t parts = 0u;
	uint64_t n;
	size_t i;

	TEST_ASSERT(w != NULL);
	TEST_ASSERT(kts_open(&t, &kc));
	for (i = 0u; i < W_MAPS; i++) {
		maps[i] = kref_map_create(MAX_ENTITIES, KC_MAX_FIELDS, (size_t)W_EDICTS * 2u * GS_BYTES_CAP + 4096u);
		TEST_ASSERT(maps[i] != NULL);
	}
	connect_pair(MAX_ENTITIES);
	classic_level(t);
	before = kpnp_arena_used(&cli()->level);
	for (n = 1u; n <= W_SNAPS; n++) {
		char why[WHY] = "";
		kpnp_snapdec_snap s;

		kc_world_step(w);
		kts_world_tick(t, w);
		world_snap(t, w, n, maps, &out);
		parts += out.parts;
		TEST_ASSERT_(kpnp_test_pair_events(cli(), KPNP_SESEV_SNAPSHOT) == 1u && newest() == n,
		             "snapshot %u: %u events, newest %u, %u parts, result %s, diag %u", (unsigned)n,
		             (unsigned)kpnp_test_pair_events(cli(), KPNP_SESEV_SNAPSHOT), (unsigned)newest(),
		             (unsigned)out.parts, kpnp_result_name(cli()->rx_result), (unsigned)kpnp_test_pair_proto_error(cli()));
		CHECK_R(kpnp_session_snap_rx_get(cli()->s, kpnp_snap_num_of(n), &s), KPNP_OK);
		TEST_CHECK_(sdo_snap_matches(&s, kpnp_session_decl_rec_ctx(cli()->s), maps[n % W_MAPS], why, sizeof why),
		            "snapshot %u: %s", (unsigned)n, why);
		kpnp_test_session_pair_clear(&g_pair);
	}
	TEST_CHECK(cli()->rx_result == KPNP_OK && stats().snaps_received == W_SNAPS);
	printf("client snapshots, history 32, %u edicts, %u visible: %llu bytes of the level arena after %u snapshots "
	       "(%llu parts)\n",
	       (unsigned)W_EDICTS, (unsigned)wc.visible, (unsigned long long)(kpnp_arena_used(&cli()->level) - before),
	       (unsigned)W_SNAPS, (unsigned long long)parts);
	for (i = 0u; i < W_MAPS; i++) {
		kref_map_destroy(maps[i]);
	}
	kc_world_destroy(w);
	TEST_CHECK(kts_close());
}

TEST_LIST = {
	{"a2_snapshots_give_events", a2_snapshots_give_events},
	{"baseline_read_twice_in_one_part", baseline_read_twice_in_one_part},
	{"want_nobase_until_a_snapshot_with_no_base", want_nobase_until_a_snapshot_with_no_base},
	{"want_nobase_while_one_is_built", want_nobase_while_one_is_built},
	{"want_nobase_across_a_level", want_nobase_across_a_level},
	{"did_of_each_snap", did_of_each_snap},
	{"bad_snap_is_a_protocol_error", bad_snap_is_a_protocol_error},
	{"record_errors_are_protocol_errors", record_errors_are_protocol_errors},
	{"discards_counted_only", discards_counted_only},
	{"given_up_counted_incomplete", given_up_counted_incomplete},
	{"level_drops_the_snapshots", level_drops_the_snapshots},
	{"serial_of_two_bytes_and_serial_alone", serial_of_two_bytes_and_serial_alone},
	{"no_base_snapshot_beyond_the_budget_is_nomem", no_base_snapshot_beyond_the_budget_is_nomem},
	{"budget_table", budget_table},
	{"classic_world_against_the_reference", classic_world_against_the_reference},
	{NULL, NULL}
};
