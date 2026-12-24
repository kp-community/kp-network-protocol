/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.client_read: kpnp_client_snapshot_read (8.1, 16) through the client's public calls, the server played by hand
   (client_harness.h): rows of several classes in runs and interleaved, a class with no binding, a read with no
   player row, a snapshot of the player alone, a class larger than the stride refused before any row, the capacity,
   a value a member cannot hold, the "event" of an entity the snapshot has no record of, and a level whose class
   numbers name the other classes. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_bytes.h"
#include "client_harness.h"
#include "kpnp/codec/control.h"
#include "kpnp/codec/payload.h"
#include "kpnp_test_arena.h"
#include "kpnp_test_dgram.h"
#include "kpnp_test_result.h"

#define FIELDS 3u
#define ROWS 4u
#define SERIAL 1u
#define CID kpnp_conn_id_of(CH_CID)

/* The caller's rows: the player's, and an entity's of "kp.entity". */
typedef struct player_row {
	uint32_t count;
} player_row;

typedef struct ent_row {
	uint8_t count;
	uint8_t pad[3];
	int32_t event;
} ent_row;

static ch g;
static uint8_t g_cls_mem[16384];
static kpnp_arena g_cls_arena;
static const kpnp_class *g_cls[5]; /* by class number: 1 player, 2 input, 3 "kp.entity", 4 "kp.other" */
static kpnp_fielddef g_fd[FIELDS];
static uint8_t g_body[2048];
static uint64_t g_level; /* the level serial write_snap names: SERIAL, or the level a case changed to */

/* ---- the level and its classes ---- */

static kpnp_fielddef field(const char *name, uint64_t enc)
{
	kpnp_fielddef f;

	memset(&f, 0, sizeof f);
	f.size = (uint32_t)sizeof f;
	f.enc = enc;
	f.name.len = (uint8_t)strlen(name);
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): a counted text, its length beside it, no zero needed */
	memcpy(f.name.text, name, f.name.len);
	return f;
}

static kpnp_classdef classdef(uint32_t id, uint64_t kind, const char *name, size_t n)
{
	kpnp_classdef d;

	memset(&d, 0, sizeof d);
	d.size = (uint32_t)sizeof d;
	d.id = kpnp_class_id_of(id);
	d.kind = kind;
	d.fields = n != 0u ? g_fd : NULL;
	d.field_count = n;
	d.name.len = (uint8_t)strlen(name);
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): a counted text, its length beside it, no zero needed */
	memcpy(d.name.text, name, d.name.len);
	return d;
}

static kpnp_result no_table(void *user, kpnp_table_id id, kpnp_tabledef *out)
{
	(void)user;
	(void)id;
	(void)out;
	return KPNP_EMPTY;
}

/* The classes of the level: "kp.player" (1: "Count"), "kp.input" (2), "kp.entity" (3: "Count", "event", "Owner")
   and "kp.other" (4: the same fields), compiled here for the writers. "Owner" is an entity number (encoding 5) that
   no binding names. */
static void classes_compile(void)
{
	static const struct {
		uint32_t id;
		uint64_t kind;
		const char *name;
		size_t fields;
	} cl[] = {{1u, KPNP_KIND_PLAYER, "kp.player", 1u}, {2u, KPNP_KIND_INPUT, "kp.input", 0u},
	          {3u, KPNP_KIND_ENTITY, "kp.entity", FIELDS}, {4u, KPNP_KIND_ENTITY, "kp.other", FIELDS}};
	kpnp_arena_config a = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_cls_mem, sizeof g_cls_mem), NULL);
	kpnp_table_env env;
	size_t i;

	g_fd[0] = field("Count", 0u);
	g_fd[1] = field("event", 1u);
	g_fd[2] = field("Owner", 5u);
	memset(&env, 0, sizeof env);
	env.size = (uint32_t)sizeof env;
	env.table_of = no_table;
	kpnp_test_arena_start(&g_cls_arena);
	TEST_ASSERT(kpnp_arena_init(&g_cls_arena, &a) == KPNP_OK);
	for (i = 0u; i < 4u; i++) {
		kpnp_classdef d = classdef(cl[i].id, cl[i].kind, cl[i].name, cl[i].fields);

		CHECK_R(kpnp_class_compile(&d, &env, &g_cls_arena, &g_cls[cl[i].id]), KPNP_OK);
	}
}

/* The caller's bindings: "kp.player" (Count as U32), kind 4 of any name (no member), "kp.entity" (Count as U8 at 0,
   event as I32 at 4); none for "kp.other". */
static void bind_all(void)
{
	static kpnp_field_bind pm[1];
	static kpnp_field_bind em[2];
	kpnp_class_bind b[3];

	memset(pm, 0, sizeof pm);
	memset(em, 0, sizeof em);
	memset(b, 0, sizeof b);
	pm[0].size = em[0].size = em[1].size = (uint32_t)sizeof pm[0];
	pm[0].ctype = KPNP_CT_U32;
	pm[0].name = "Count";
	pm[0].count = 1u;
	em[0].ctype = KPNP_CT_U8;
	em[0].name = "Count";
	em[0].count = 1u;
	em[1].ctype = KPNP_CT_I32;
	em[1].name = "event";
	em[1].offset = offsetof(ent_row, event);
	em[1].count = 1u;
	b[0].size = b[1].size = b[2].size = (uint32_t)sizeof b[0];
	b[0].kind = KPNP_KIND_PLAYER;
	b[0].class_name = "kp.player";
	b[0].fields = pm;
	b[0].field_count = 1u;
	b[0].row_size = sizeof(player_row);
	b[1].kind = KPNP_KIND_INPUT;
	b[2].kind = KPNP_KIND_ENTITY;
	b[2].class_name = "kp.entity";
	b[2].fields = em;
	b[2].field_count = 2u;
	b[2].row_size = sizeof(ent_row);
	CHECK_R(kpnp_client_bind(g.c, b, 3u), KPNP_OK);
}

/* The sign-on of level serial: LEVEL, the four classes, READY; its events taken. swapped: classes 3 and 4 are
   "kp.other" and "kp.entity" (the same fields, so the writers' compiled classes serve both). */
static void signon(uint64_t serial, bool swapped)
{
	CHECK_R(ch_send_level(&g, serial, "main", "m1", "Level"), KPNP_OK);
	CHECK_R(ch_send_class(&g, 1u, KPNP_KIND_PLAYER, "kp.player", g_fd, 1u), KPNP_OK);
	CHECK_R(ch_send_class(&g, 2u, KPNP_KIND_INPUT, "kp.input", NULL, 0u), KPNP_OK);
	CHECK_R(ch_send_class(&g, 3u, KPNP_KIND_ENTITY, swapped ? "kp.other" : "kp.entity", g_fd, FIELDS), KPNP_OK);
	CHECK_R(ch_send_class(&g, 4u, KPNP_KIND_ENTITY, swapped ? "kp.entity" : "kp.other", g_fd, FIELDS), KPNP_OK);
	CHECK_R(ch_send_ready(&g, serial), KPNP_OK);
	(void)ch_drain(&g, 0u);
	g_level = serial;
}

/* A client of the harness's configuration (the caller may have changed it), connected, bound and signed on to level
   SERIAL. */
static void open_client(void)
{
	classes_compile();
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	bind_all(); /* before the connect word */
	TEST_ASSERT(ch_connected(&g) == KPNP_OK);
	signon(SERIAL, false);
}

static void open_default(void)
{
	ch_config(&g);
	open_client();
}

static void close_client(void)
{
	TEST_CHECK(ch_destroy(&g));
	kpnp_arena_release(&g_cls_arena);
}

/* ---- SNAP bodies ---- */

/* A record of a snapshot: entity (0: the player) of class cls with Count, event and Owner (a player has Count
   alone), from zero, or from the base when base is set (the player's only, whose Count was base_count). */
typedef struct rec_in {
	uint32_t entity;
	uint32_t cls;
	uint64_t count;
	int64_t event;
	uint64_t owner;
	bool base;
	uint64_t base_count;
} rec_in;

static rec_in rec(uint32_t entity, uint32_t cls, uint64_t count, int64_t event)
{
	rec_in r;

	memset(&r, 0, sizeof r);
	r.entity = entity;
	r.cls = cls;
	r.count = count;
	r.event = event;
	return r;
}

static void rec_of(const rec_in *r, kpnp_record *rec, kpnp_wval *row, kpnp_wval *start)
{
	kpnp_bits head;

	memset(row, 0, FIELDS * sizeof row[0]);
	memset(start, 0, FIELDS * sizeof start[0]);
	row[0].v = r->count;
	row[1].v = (uint64_t)r->event;
	row[2].v = r->owner;
	start[0].v = r->base_count;
	memset(rec, 0, sizeof *rec);
	rec->size = (uint32_t)sizeof *rec;
	rec->shape = r->entity == 0u ? KPNP_SHAPE_PLAYER : KPNP_SHAPE_ENTITY;
	rec->entity = kpnp_entity_of(r->entity);
	rec->class_id = kpnp_class_id_of(r->cls);
	if (!r->base) {
		rec->ref = 2u * r->cls;
		kpnp_bits_set(&rec->head, 1u);
	}
	memset(&head, 0, sizeof head);
	CHECK_R(kpnp_record_diff(rec, g_cls[r->cls], r->base ? start : NULL, row, &head), KPNP_OK);
	if (!r->base) {
		kpnp_bits_set(&head, 1u);
	}
	rec->head = head;
}

/* A SNAP of level g_level in one part: number on the snapshot base_back before it (0: none), tick 40 + number,
   input 2 + number, no area bits, the n records of r (the player's first, then rising entities); its length in
   g_body. */
static size_t write_snap(uint64_t number, uint64_t base_back, const rec_in *r, size_t n)
{
	const kpnp_span no_vis = {NULL, 0u};
	kpnp_body_writer bw;
	kpnp_snap_head h;
	size_t i;

	memset(&h, 0, sizeof h);
	h.size = (uint32_t)sizeof h;
	h.level = kpnp_level_serial_of(g_level);
	h.number = kpnp_snap_num_of(number);
	h.base_back = kpnp_snap_num_of(base_back);
	h.tick = kpnp_tick_of(40u + number);
	h.input = kpnp_cmd_num_of(2u + number);
	memset(&bw, 0, sizeof bw);
	bw.size = (uint32_t)sizeof bw;
	CHECK_R(kpnp_body_writer_init(&bw, kpnp_mspan_of(g_body, sizeof g_body)), KPNP_OK);
	CHECK_R(kpnp_snap_write_head(&bw, &h), KPNP_OK);
	for (i = 0u; i < n; i++) {
		kpnp_record rec;
		kpnp_wval row[FIELDS];
		kpnp_wval start[FIELDS];

		rec_of(&r[i], &rec, row, start);
		if (i == 0u) {
			CHECK_R(kpnp_snap_write_player(&bw, &rec, g_cls[r[i].cls], r[i].base ? start : NULL, row), KPNP_OK);
			CHECK_R(kpnp_snap_write_vis(&bw, no_vis), KPNP_OK);
		} else {
			CHECK_R(kpnp_body_write_record(&bw, &rec, g_cls[r[i].cls], NULL, row), KPNP_OK);
		}
	}
	CHECK_R(kpnp_snap_mark_last(&bw), KPNP_OK);
	return bw.len;
}

/* The SNAP in the played server's next datagram, a direct message; the client's result. */
static kpnp_result send_snap(uint64_t number, uint64_t base_back, const rec_in *r, size_t n)
{
	static kpnp_dg d;
	size_t len = write_snap(number, base_back, r, n);

	kpnp_dg_start(&d, g.cid, g.seq++);
	kpnp_dg_msg(&d, KPNP_MSG_SNAP, g_body, len);
	return ch_dgram(&g, kpnp_dg_span(&d));
}

/* The rows of snapshot n read into the arrays: the read's result. */
typedef struct read_out {
	player_row player;
	ent_row rows[ROWS];
	kpnp_entity ents[ROWS];
	kpnp_class_id cls[ROWS];
	kpnp_rows_out out;
} read_out;

static void read_init(read_out *o, size_t capacity, size_t stride)
{
	memset(o, 0, sizeof *o);
	memset(o->rows, 0xAB, sizeof o->rows);
	o->out.size = (uint32_t)sizeof o->out;
	o->out.player_row = &o->player;
	o->out.entities = o->ents;
	o->out.class_of = o->cls;
	o->out.rows = o->rows;
	o->out.row_stride = stride;
	o->out.capacity = capacity;
}

static kpnp_result read_snap(uint64_t n, read_out *o)
{
	read_init(o, ROWS, sizeof(ent_row));
	return kpnp_client_snapshot_read(g.c, kpnp_snap_num_of(n), &o->out);
}

/* A snapshot of n entities after the player's: entity i + 1 of class cls[i], Count 10 + i, event i. */
static kpnp_result send_classes(uint64_t number, const uint32_t *cls, size_t n)
{
	rec_in r[ROWS + 1u];
	size_t i;

	r[0] = rec(0u, 1u, 7u, 0);
	for (i = 0u; i < n; i++) {
		r[i + 1u] = rec((uint32_t)i + 1u, cls[i], 10u + i, (int64_t)i);
	}
	return send_snap(number, 0u, r, n + 1u);
}

/* Rows of "kp.entity" in a run, then interleaved with "kp.other" (no binding): each entity's number and class
   reported, the bound ones read, the unbound ones zeroed. */
static void classes_in_runs_and_interleaved(void)
{
	static const uint32_t run[4] = {3u, 3u, 3u, 3u};
	static const uint32_t mix[4] = {3u, 4u, 3u, 4u};
	static const uint32_t pairs[4] = {4u, 4u, 3u, 3u};
	read_out o;
	size_t i;

	open_default();
	CHECK_R(send_classes(1u, run, 4u), KPNP_OK);
	CHECK_R(read_snap(1u, &o), KPNP_OK);
	TEST_CHECK(o.out.count == 4u && o.player.count == 7u);
	for (i = 0u; i < 4u; i++) {
		TEST_CHECK(o.ents[i].v == i + 1u && o.cls[i].v == 3u);
		TEST_CHECK(o.rows[i].count == 10u + i && o.rows[i].event == (int32_t)i);
	}
	CHECK_R(send_classes(2u, mix, 4u), KPNP_OK);
	CHECK_R(read_snap(2u, &o), KPNP_OK);
	for (i = 0u; i < 4u; i++) {
		TEST_CHECK(o.ents[i].v == i + 1u && o.cls[i].v == mix[i]);
		TEST_CHECK(o.rows[i].count == (mix[i] == 3u ? 10u + i : 0u));
		TEST_CHECK(o.rows[i].event == (mix[i] == 3u ? (int32_t)i : 0));
	}
	CHECK_R(send_classes(3u, pairs, 4u), KPNP_OK);
	CHECK_R(read_snap(3u, &o), KPNP_OK);
	for (i = 0u; i < 4u; i++) {
		TEST_CHECK(o.cls[i].v == pairs[i] && o.rows[i].count == (pairs[i] == 3u ? 10u + i : 0u));
	}
	close_client();
}

/* A class of no binding before a bound one: its row's bytes all zero, the bound row read. */
static void unbound_class_zeroes_the_row(void)
{
	static const uint32_t cls[2] = {4u, 3u};
	read_out o;

	open_default();
	CHECK_R(send_classes(1u, cls, 2u), KPNP_OK);
	CHECK_R(read_snap(1u, &o), KPNP_OK);
	TEST_CHECK(o.out.count == 2u && o.cls[0].v == 4u && o.cls[1].v == 3u);
	TEST_CHECK(o.rows[0].count == 0u && o.rows[0].pad[0] == 0u && o.rows[0].pad[2] == 0u && o.rows[0].event == 0);
	TEST_CHECK(o.rows[1].count == 11u && o.rows[1].event == 1);
	close_client();
}

/* The player's row absent: entity rows read, the player's not written; present: written. */
static void player_row_absent_and_present(void)
{
	static const uint32_t cls[2] = {3u, 3u};
	read_out o;

	open_default();
	CHECK_R(send_classes(1u, cls, 2u), KPNP_OK);
	read_init(&o, ROWS, sizeof(ent_row));
	o.out.player_row = NULL;
	o.player.count = 0xBEEFu;
	CHECK_R(kpnp_client_snapshot_read(g.c, kpnp_snap_num_of(1u), &o.out), KPNP_OK);
	TEST_CHECK(o.player.count == 0xBEEFu && o.rows[0].count == 10u && o.rows[1].count == 11u);
	CHECK_R(read_snap(1u, &o), KPNP_OK);
	TEST_CHECK(o.player.count == 7u && o.out.player_class.v == 1u);
	close_client();
}

/* A class larger than the stride is refused before any row: no entity, class or row written, even when it comes
   after rows of a class with no binding. */
static void large_class_refused_before_any_row(void)
{
	static const uint32_t cls[3] = {4u, 4u, 3u};
	read_out o;

	open_default();
	CHECK_R(send_classes(1u, cls, 3u), KPNP_OK);
	read_init(&o, ROWS, sizeof(ent_row) - 1u);
	CHECK_R(kpnp_client_snapshot_read(g.c, kpnp_snap_num_of(1u), &o.out), KPNP_E_INVALID);
	TEST_CHECK(o.ents[0].v == 0u && o.ents[1].v == 0u && o.ents[2].v == 0u);
	TEST_CHECK(o.cls[0].v == 0u && o.cls[1].v == 0u && o.cls[2].v == 0u);
	TEST_CHECK(o.rows[0].count == 0xABu && o.rows[1].count == 0xABu && o.rows[2].count == 0xABu);
	TEST_CHECK(o.player.count == 0u);
	close_client();
}

/* The capacity: KPNP_E_BUFFER with the count, nothing written; a capacity of the count reads. */
static void capacity_is_checked_first(void)
{
	static const uint32_t cls[3] = {3u, 3u, 3u};
	read_out o;

	open_default();
	CHECK_R(send_classes(1u, cls, 3u), KPNP_OK);
	read_init(&o, 2u, sizeof(ent_row));
	CHECK_R(kpnp_client_snapshot_read(g.c, kpnp_snap_num_of(1u), &o.out), KPNP_E_BUFFER);
	TEST_CHECK(o.out.count == 3u && o.ents[0].v == 0u && o.rows[0].count == 0xABu);
	read_init(&o, 3u, sizeof(ent_row));
	CHECK_R(kpnp_client_snapshot_read(g.c, kpnp_snap_num_of(1u), &o.out), KPNP_OK);
	TEST_CHECK(o.out.count == 3u && o.rows[2].count == 12u);
	close_client();
}

/* A value a member cannot hold (Count 300 in a U8) in a later row of the class: KPNP_E_CANNOT_HOLD (the rows
   already written are then unspecified). */
static void value_member_cannot_hold(void)
{
	rec_in r[4];
	read_out o;

	r[0] = rec(0u, 1u, 7u, 0);
	r[1] = rec(1u, 3u, 5u, 1);
	r[2] = rec(2u, 3u, 6u, 2);
	r[3] = rec(3u, 3u, 300u, 3);
	open_default();
	CHECK_R(send_snap(1u, 0u, r, 4u), KPNP_OK);
	CHECK_R(read_snap(1u, &o), KPNP_E_CANNOT_HOLD);
	close_client();
}

/* An entity of a snapshot on a base that has no record of it reads with "event" 0 and its other members kept. */
static void entity_without_record_has_zero_event(void)
{
	static const uint32_t cls[2] = {3u, 3u};
	rec_in r2[1];
	read_out o;

	r2[0] = rec(0u, 1u, 9u, 0);
	r2[0].base = true;
	r2[0].base_count = 7u;
	open_default();
	CHECK_R(send_classes(1u, cls, 2u), KPNP_OK);
	CHECK_R(send_snap(2u, 1u, r2, 1u), KPNP_OK);
	CHECK_R(read_snap(2u, &o), KPNP_OK);
	TEST_CHECK(o.out.count == 2u && o.player.count == 9u);
	TEST_CHECK(o.rows[0].count == 10u && o.rows[0].event == 0 && o.rows[1].count == 11u && o.rows[1].event == 0);
	CHECK_R(read_snap(1u, &o), KPNP_OK);
	TEST_CHECK(o.rows[1].event == 1);
	close_client();
}

/* A snapshot of the player alone: KPNP_OK, no entity, the player's row read. */
static void player_alone(void)
{
	read_out o;

	open_default();
	CHECK_R(send_classes(1u, NULL, 0u), KPNP_OK);
	CHECK_R(read_snap(1u, &o), KPNP_OK);
	TEST_CHECK(o.out.count == 0u && o.player.count == 7u && o.out.player_class.v == 1u);
	TEST_CHECK(o.rows[0].count == 0xABu);
	close_client();
}

/* A level whose class 3 is "kp.other" and class 4 "kp.entity", after a level where they were the other way round
   and were read: class 4 is read through the binding of "kp.entity", class 3 is zeroed. */
static void level_with_the_classes_swapped(void)
{
	static const uint32_t cls[4] = {3u, 4u, 3u, 4u};
	read_out o;
	size_t i;

	open_default();
	CHECK_R(send_classes(1u, cls, 4u), KPNP_OK);
	CHECK_R(read_snap(1u, &o), KPNP_OK);
	TEST_CHECK(o.rows[0].count == 10u && o.rows[1].count == 0u);
	signon(SERIAL + 1u, true);
	CHECK_R(send_classes(1u, cls, 4u), KPNP_OK);
	CHECK_R(read_snap(1u, &o), KPNP_OK);
	TEST_CHECK(o.out.count == 4u && o.player.count == 7u);
	for (i = 0u; i < 4u; i++) {
		TEST_CHECK(o.cls[i].v == cls[i]);
		TEST_CHECK_(o.rows[i].count == (cls[i] == 4u ? 10u + i : 0u), "row %llu: Count %u", (unsigned long long)i,
		            (unsigned)o.rows[i].count);
		TEST_CHECK(o.rows[i].event == (cls[i] == 4u ? (int32_t)i : 0));
	}
	close_client();
}

TEST_LIST = {
	{"classes_in_runs_and_interleaved", classes_in_runs_and_interleaved},
	{"unbound_class_zeroes_the_row", unbound_class_zeroes_the_row},
	{"player_row_absent_and_present", player_row_absent_and_present},
	{"large_class_refused_before_any_row", large_class_refused_before_any_row},
	{"capacity_is_checked_first", capacity_is_checked_first},
	{"value_member_cannot_hold", value_member_cannot_hold},
	{"entity_without_record_has_zero_event", entity_without_record_has_zero_event},
	{"player_alone", player_alone},
	{"level_with_the_classes_swapped", level_with_the_classes_swapped},
	{NULL, NULL}
};
