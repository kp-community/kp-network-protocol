/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.client_snap: a client's snapshots (8.1, 8.3, 16) through its public calls, the server played by hand
   (client_harness.h) and its SNAP bodies written with the codec's writers: the KPNP_CEV_SNAPSHOT event and
   kpnp_client_snapshot_read through the caller's bindings, the "event" a snapshot carried, the read's refusals,
   a value its member cannot hold and an entity of a class with no binding, the window a snapshot can be read in,
   a read with no player row or a player of no binding, two snapshots completed in one datagram, the INPUT a poll
   sends to acknowledge a snapshot no INPUT has named and one the direct queue had no room for, that INPUT queued
   within 25 ms of the snapshot (commanding or not, at every phase, for a caller whose first poll is late, with the
   credit spent), the room of that hold at each round trip and the whole hold from a round trip of two snapshot
   intervals on, a link with delay run on the client's own clock (the acknowledgement riding the commands at a long
   round trip, the INPUTs sent alone as the recent least rises and at a short round trip), a table declared during
   play at the floor budget once the snapshots fill their room, a snapshot with no base the level arena cannot hold
   (the connection closed for this side's own fault) and the budget the session is given, and the allocation sweep of
   a level's first SNAP. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_arith.h"
#include "base/kpnp_bytes.h"
#include "client_harness.h"
#include "conn/kpnp_session_input.h"
#include "endpoint/kpnp_client_impl.h"
#include "kpnp/codec/control.h"
#include "kpnp/codec/payload.h"
#include "kpnp/diag.h"
#include "kpnp_test_arena.h"
#include "kpnp_test_dgram.h"
#include "kpnp_test_result.h"
#include "conn/kpnp_session_snap_rx.h"
#include "sm/kpnp_snapdec.h"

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
/* the part write_snap writes (0: the player and the input; a later part has entities only) and whether it is not the last */
static uint64_t g_part;
static bool g_more;
static kpnp_span g_vis; /* the area bits write_snap writes */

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

/* The sign-on of level serial: LEVEL, the four classes, READY; its events taken. */
static void signon(uint64_t serial)
{
	CHECK_R(ch_send_level(&g, serial, "main", "m1", "Level"), KPNP_OK);
	CHECK_R(ch_send_class(&g, 1u, KPNP_KIND_PLAYER, "kp.player", g_fd, 1u), KPNP_OK);
	CHECK_R(ch_send_class(&g, 2u, KPNP_KIND_INPUT, "kp.input", NULL, 0u), KPNP_OK);
	CHECK_R(ch_send_class(&g, 3u, KPNP_KIND_ENTITY, "kp.entity", g_fd, FIELDS), KPNP_OK);
	CHECK_R(ch_send_class(&g, 4u, KPNP_KIND_ENTITY, "kp.other", g_fd, FIELDS), KPNP_OK);
	CHECK_R(ch_send_ready(&g, serial), KPNP_OK);
	(void)ch_drain(&g, 0u);
}

/* A client of the harness's configuration (the caller may have changed it), connected, bound and signed on to level
   SERIAL. */
static void open_client(void)
{
	classes_compile();
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	bind_all(); /* before the connect word */
	TEST_ASSERT(ch_connected(&g) == KPNP_OK);
	signon(SERIAL);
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

/* A SNAP of level SERIAL in one part: number on the snapshot base_back before it (0: none), tick 40 + number,
   input 2 + number, the area bits g_vis, the n records of r (the player's first, then rising entities); its length
   in g_body. */
static size_t write_snap(uint64_t number, uint64_t base_back, const rec_in *r, size_t n)
{
	kpnp_body_writer bw;
	kpnp_snap_head h;
	size_t i;

	memset(&h, 0, sizeof h);
	h.size = (uint32_t)sizeof h;
	h.level = kpnp_level_serial_of(SERIAL);
	h.number = kpnp_snap_num_of(number);
	h.base_back = kpnp_snap_num_of(base_back);
	h.tick = kpnp_tick_of(40u + number);
	h.input = kpnp_cmd_num_of(g_part == 0u ? 2u + number : 0u);
	h.pf = g_part << 1;
	memset(&bw, 0, sizeof bw);
	bw.size = (uint32_t)sizeof bw;
	CHECK_R(kpnp_body_writer_init(&bw, kpnp_mspan_of(g_body, sizeof g_body)), KPNP_OK);
	CHECK_R(kpnp_snap_write_head(&bw, &h), KPNP_OK);
	for (i = 0u; i < n; i++) {
		kpnp_record rec;
		kpnp_wval row[FIELDS];
		kpnp_wval start[FIELDS];

		rec_of(&r[i], &rec, row, start);
		if (i == 0u && g_part == 0u) {
			CHECK_R(kpnp_snap_write_player(&bw, &rec, g_cls[r[i].cls], r[i].base ? start : NULL, row), KPNP_OK);
			CHECK_R(kpnp_snap_write_vis(&bw, g_vis), KPNP_OK);
		} else {
			CHECK_R(kpnp_body_write_record(&bw, &rec, g_cls[r[i].cls], NULL, row), KPNP_OK);
		}
	}
	if (!g_more) {
		CHECK_R(kpnp_snap_mark_last(&bw), KPNP_OK);
	}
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

/* Snapshot number with no base: the player's Count 7, entity 3 ("kp.entity", Count 10, event 5) and entity 8
   (Count 20, no event). */
static kpnp_result send_snap1(uint64_t number)
{
	const rec_in r[3] = {rec(0u, 1u, 7u, 0), rec(3u, 3u, 10u, 5), rec(8u, 3u, 20u, 0)};

	return send_snap(number, 0u, r, 3u);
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

/* The next event is of kind (diagnostics stepped over). */
static bool next_is(uint32_t kind)
{
	return ch_next(&g) == KPNP_OK && g.ev.kind == kind;
}

/* ---- the event and the read ---- */

/* Snapshot 1's event (send_snap1) is the next, and its rows read as they were sent. */
static void check_snap1(void)
{
	read_out o;

	TEST_ASSERT(next_is(KPNP_CEV_SNAPSHOT));
	TEST_CHECK(g.ev.u.snapshot.number.v == 1u && g.ev.u.snapshot.tick.v == 41u);
	TEST_CHECK(g.ev.u.snapshot.input_applied.v == 3u && g.ev.u.snapshot.entities == 2u);
	TEST_CHECK(g.ev.u.snapshot.player_class.v == 1u && g.ev.u.snapshot.vis.n == 0u);
	TEST_CHECK(g.ev.u.snapshot.base.v == 0u); /* snapshot 1 has no base */
	CHECK_R(read_snap(1u, &o), KPNP_OK);
	TEST_CHECK(o.out.count == 2u && o.out.player_class.v == 1u && o.player.count == 7u);
	TEST_CHECK(o.ents[0].v == 3u && o.cls[0].v == 3u && o.rows[0].count == 10u && o.rows[0].event == 5);
	TEST_CHECK(o.ents[1].v == 8u && o.cls[1].v == 3u && o.rows[1].count == 20u && o.rows[1].event == 0);
}

/* 8.1, 16: the SNAPSHOT event gives the snapshot's number, tick, input, entities and player class; the read gives
   the rows through the bindings, an entity's "event" as the snapshot carried it; a snapshot on a base shares the
   rows it does not change, with "event" 0 for an entity it has no record of. The datagram that completed it brings
   a poll at once (the INPUT that acknowledges it). */
static void snapshot_event_and_read(void)
{
	rec_in r2[1];
	kpnp_conn_stats st;
	read_out o;

	r2[0] = rec(0u, 1u, 9u, 0);
	r2[0].base = true;
	r2[0].base_count = 7u;
	open_default();
	CHECK_R(send_snap1(1u), KPNP_OK);
	TEST_CHECK(!kpnp_time_lt(g.now, kpnp_client_wake(g.c)));
	check_snap1();
	CHECK_R(send_snap(2u, 1u, r2, 1u), KPNP_OK);
	TEST_ASSERT(next_is(KPNP_CEV_SNAPSHOT));
	TEST_CHECK(g.ev.u.snapshot.number.v == 2u && g.ev.u.snapshot.entities == 2u);
	TEST_CHECK(g.ev.u.snapshot.base.v == 1u); /* built on snapshot 1 */
	CHECK_R(read_snap(2u, &o), KPNP_OK);
	TEST_CHECK(o.out.count == 2u && o.player.count == 9u);
	TEST_CHECK(o.ents[0].v == 3u && o.rows[0].count == 10u && o.rows[0].event == 0); /* no record of it in 2 */
	CHECK_R(read_snap(1u, &o), KPNP_OK); /* still held: within the history */
	TEST_CHECK(o.rows[0].event == 5);
	memset(&st, 0, sizeof st);
	st.size = (uint32_t)sizeof st;
	CHECK_R(kpnp_client_conn_stats(g.c, &st), KPNP_OK);
	TEST_CHECK(st.snaps_received == 2u && st.snaps_incomplete == 0u);
	close_client();
}

/* 8.1, kpnp/kpnp.h: the read's refusals: more entities than the capacity (KPNP_E_BUFFER with the count needed, no
   row written), a binding's row larger than the stride (KPNP_E_INVALID, nothing written), a snapshot not held
   (KPNP_E_STATE), and the arguments. */
static void read_refusals(void)
{
	read_out o;

	open_default();
	CHECK_R(send_snap1(1u), KPNP_OK);
	read_init(&o, 1u, sizeof(ent_row));
	CHECK_R(kpnp_client_snapshot_read(g.c, kpnp_snap_num_of(1u), &o.out), KPNP_E_BUFFER);
	TEST_CHECK(o.out.count == 2u && o.rows[0].count == 0xABu && o.player.count == 0u);
	read_init(&o, ROWS, sizeof(ent_row) - 1u);
	CHECK_R(kpnp_client_snapshot_read(g.c, kpnp_snap_num_of(1u), &o.out), KPNP_E_INVALID);
	TEST_CHECK(o.rows[0].count == 0xABu && o.player.count == 0u && o.ents[0].v == 0u);
	CHECK_R(read_snap(7u, &o), KPNP_E_STATE);
	read_init(&o, ROWS, sizeof(ent_row));
	CHECK_R(kpnp_client_snapshot_read(g.c, kpnp_snap_num_of(0u), &o.out), KPNP_E_INVALID);
	CHECK_R(kpnp_client_snapshot_read(NULL, kpnp_snap_num_of(1u), &o.out), KPNP_E_INVALID);
	CHECK_R(kpnp_client_snapshot_read(g.c, kpnp_snap_num_of(1u), NULL), KPNP_E_INVALID);
	close_client();
}

/* kpnp/kpnp.h, Cannot hold on a client: a value its member cannot hold makes the read KPNP_E_CANNOT_HOLD; an entity
   of a class no binding holds is reported with its class and a zeroed row. */
static void read_cannot_hold_and_unbound(void)
{
	const rec_in wide[2] = {rec(0u, 1u, 1u, 0), rec(3u, 3u, 300u, 0)};
	const rec_in other[3] = {rec(0u, 1u, 1u, 0), rec(5u, 4u, 11u, 2), rec(6u, 3u, 12u, 0)};
	read_out o;

	open_default();
	CHECK_R(send_snap(1u, 0u, wide, 2u), KPNP_OK);
	CHECK_R(read_snap(1u, &o), KPNP_E_CANNOT_HOLD);
	CHECK_R(send_snap(2u, 0u, other, 3u), KPNP_OK);
	CHECK_R(read_snap(2u, &o), KPNP_OK);
	TEST_CHECK(o.out.count == 2u && o.ents[0].v == 5u && o.cls[0].v == 4u);
	TEST_CHECK(o.rows[0].count == 0u && o.rows[0].event == 0 && o.rows[0].pad[0] == 0u);
	TEST_CHECK(o.ents[1].v == 6u && o.cls[1].v == 3u && o.rows[1].count == 12u);
	close_client();
}

/* 8.3, kpnp/kpnp.h: a snapshot can be read until a SNAP numbered more than history above it, and until the next
   LEVEL. */
static void read_window(void)
{
	read_out o;
	uint64_t n;

	ch_config(&g);
	g.lim.history = KPNP_HISTORY_MIN;
	open_client();
	for (n = 1u; n <= KPNP_HISTORY_MIN + 2u; n++) {
		CHECK_R(send_snap1(n), KPNP_OK);
	}
	CHECK_R(read_snap(1u, &o), KPNP_E_STATE); /* 18 > 1 + 16 */
	CHECK_R(read_snap(2u, &o), KPNP_OK);
	CHECK_R(read_snap(KPNP_HISTORY_MIN + 2u, &o), KPNP_OK);
	signon(SERIAL + 1u);
	CHECK_R(read_snap(KPNP_HISTORY_MIN + 2u, &o), KPNP_E_STATE);
	close_client();
}

/* 7.3, 7.4 (REQ-FORM-002, REQ-CLASS-014): a field no binding names ("Owner") is read and stepped over; an entity
   field at max_entities - 1 is taken, and one at max_entities is the server's protocol error, which closes the
   connection. */
static void entity_field_at_max_entities(void)
{
	rec_in r[2];
	read_out o;

	r[0] = rec(0u, 1u, 1u, 0);
	r[1] = rec(3u, 3u, 4u, 0);
	r[1].owner = 63u;
	ch_config(&g);
	g.lim.max_entities = 64u;
	open_client();
	CHECK_R(send_snap(1u, 0u, r, 2u), KPNP_OK);
	CHECK_R(read_snap(1u, &o), KPNP_OK);
	TEST_CHECK(o.out.count == 1u && o.rows[0].count == 4u && o.rows[0].event == 0);
	r[1].owner = 64u;
	CHECK_R(send_snap(2u, 0u, r, 2u), KPNP_E_PROTOCOL);
	TEST_CHECK(kpnp_endpump_closing(&g.c->conn));
	(void)ch_poll_all(&g);
	ch_at(&g, CH_S5);
	(void)ch_poll_all(&g);
	while (ch_next(&g) == KPNP_OK && g.ev.kind != KPNP_CEV_CLOSED) {
		/* the events before the CLOSED one */
	}
	TEST_CHECK(g.ev.kind == KPNP_CEV_CLOSED && g.ev.u.closed.cause == KPNP_CAUSE_PROTOCOL);
	TEST_CHECK(g.ev.u.closed.summary != NULL && g.ev.u.closed.summary->close_diag == KPNP_DIAG_SNAP_BAD);
	close_client();
}

/* 8.1, kpnp/kpnp.h: a read with no player row writes the entities' rows and no player row, whatever the player's
   binding; a client that binds no player class reads the snapshot with its player row left as it was. */
static void read_without_player_row(void)
{
	read_out o;

	open_default();
	CHECK_R(send_snap1(1u), KPNP_OK);
	read_init(&o, ROWS, sizeof(ent_row));
	o.out.player_row = NULL;
	CHECK_R(kpnp_client_snapshot_read(g.c, kpnp_snap_num_of(1u), &o.out), KPNP_OK);
	TEST_CHECK(o.out.count == 2u && o.out.player_class.v == 1u && o.player.count == 0u);
	TEST_CHECK(o.ents[0].v == 3u && o.rows[0].count == 10u && o.rows[1].count == 20u);
	close_client();
}

/* The caller's bindings without the player's: kind 4 of any name and "kp.entity" as bind_all gives them. */
static void bind_no_player(void)
{
	static kpnp_field_bind em[1];
	kpnp_class_bind b[2];

	memset(em, 0, sizeof em);
	memset(b, 0, sizeof b);
	em[0].size = (uint32_t)sizeof em[0];
	em[0].ctype = KPNP_CT_U8;
	em[0].name = "Count";
	em[0].count = 1u;
	b[0].size = b[1].size = (uint32_t)sizeof b[0];
	b[0].kind = KPNP_KIND_INPUT;
	b[1].kind = KPNP_KIND_ENTITY;
	b[1].class_name = "kp.entity";
	b[1].fields = em;
	b[1].field_count = 1u;
	b[1].row_size = sizeof(ent_row);
	CHECK_R(kpnp_client_bind(g.c, b, 2u), KPNP_OK);
}

/* kpnp/kpnp.h: the player of a class no binding holds: its row is not written, its class is reported. */
static void read_player_of_an_unbound_class(void)
{
	read_out o;

	ch_config(&g);
	classes_compile();
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	bind_no_player();
	TEST_ASSERT(ch_connected(&g) == KPNP_OK);
	signon(SERIAL);
	CHECK_R(send_snap1(1u), KPNP_OK);
	read_init(&o, ROWS, sizeof(ent_row));
	o.player.count = 0xBEEFu;
	CHECK_R(kpnp_client_snapshot_read(g.c, kpnp_snap_num_of(1u), &o.out), KPNP_OK);
	TEST_CHECK(o.out.count == 2u && o.out.player_class.v == 1u && o.player.count == 0xBEEFu);
	TEST_CHECK(o.rows[0].count == 10u);
	close_client();
}

/* 8.1: two SNAPs that each complete a snapshot in one datagram give two events, each with its own number, tick
   and input, and the player's class; the area bits a snapshot carries are its event's. */
static void two_snapshots_in_one_datagram(void)
{
	static const uint8_t vis[3] = {0x81, 0x00, 0x7E};
	static uint8_t first[2048];
	const rec_in r[1] = {rec(0u, 1u, 7u, 0)};
	static kpnp_dg d;
	size_t n1;
	size_t n2;

	open_default();
	g_vis = kpnp_span_of(vis, sizeof vis);
	n1 = write_snap(1u, 0u, r, 1u);
	memcpy(first, g_body, n1);
	g_vis = kpnp_span_of(NULL, 0u);
	n2 = write_snap(2u, 0u, r, 1u);
	kpnp_dg_start(&d, g.cid, g.seq++);
	kpnp_dg_msg(&d, KPNP_MSG_SNAP, first, n1);
	kpnp_dg_msg(&d, KPNP_MSG_SNAP, g_body, n2);
	CHECK_R(ch_dgram(&g, kpnp_dg_span(&d)), KPNP_OK);
	TEST_ASSERT(next_is(KPNP_CEV_SNAPSHOT));
	TEST_CHECK(g.ev.u.snapshot.number.v == 1u && g.ev.u.snapshot.tick.v == 41u);
	TEST_CHECK(g.ev.u.snapshot.input_applied.v == 3u && g.ev.u.snapshot.player_class.v == 1u);
	TEST_CHECK(g.ev.u.snapshot.vis.n == sizeof vis && memcmp(g.ev.u.snapshot.vis.p, vis, sizeof vis) == 0);
	TEST_ASSERT(next_is(KPNP_CEV_SNAPSHOT));
	TEST_CHECK(g.ev.u.snapshot.number.v == 2u && g.ev.u.snapshot.tick.v == 42u);
	TEST_CHECK(g.ev.u.snapshot.input_applied.v == 4u && g.ev.u.snapshot.player_class.v == 1u);
	TEST_CHECK(g.ev.u.snapshot.vis.n == 0u);
	close_client();
}

/* ---- acknowledging ---- */

/* Polls until the client has nothing to send; the INPUT messages its datagrams carried. */
static size_t inputs_sent(void)
{
	sh_out o;
	size_t n = 0u;
	size_t k = 0u;

	ch_at(&g, 50000u);
	while (k++ < 16u && ch_poll(&g, &o) == KPNP_OK) {
		n += sh_count(&o, CID, KPNP_MSG_INPUT);
	}
	return n;
}

/* 8.3, kpnp/kpnp.h Polling: a poll sends one INPUT that acknowledges a newer snapshot held when no INPUT has named
   it, and no more; a command sent after the snapshot names it, so no INPUT is added. */
static void acknowledging_input_once(void)
{
	kpnp_cmd_num num = kpnp_cmd_num_of(0u);

	open_default();
	TEST_CHECK(inputs_sent() == 0u); /* nothing held */
	CHECK_R(send_snap1(1u), KPNP_OK);
	TEST_CHECK(inputs_sent() == 1u);
	TEST_CHECK(inputs_sent() == 0u);
	CHECK_R(send_snap1(2u), KPNP_OK);
	CHECK_R(kpnp_client_command(g.c, NULL, g.now, &num), KPNP_OK);
	TEST_CHECK(inputs_sent() == 1u); /* the command's */
	close_client();
}

/* The INPUT messages the polls at the current time send (the clock stays). */
static size_t inputs_polled(void)
{
	sh_out o;
	size_t n = 0u;
	size_t k = 0u;

	while (k++ < 16u && ch_poll(&g, &o) == KPNP_OK) {
		n += sh_count(&o, CID, KPNP_MSG_INPUT);
	}
	return n;
}

/* The newest snapshot the newest INPUT queued named; 0 for none. */
static uint64_t told_now(void)
{
	kpnp_snap_num told = kpnp_snap_num_of(0u);

	return kpnp_session_input_snap_told(g.c->conn.sess, &told) ? told.v : 0u;
}

/* Snapshot n on snapshot n - 1, as the snapshots after snapshot 1 are: the player's Count follows 7 by one each,
   taken modulo 100 so that a long run of snapshots stays within the field's width. */
static kpnp_result send_based(uint64_t n)
{
	rec_in r[1];

	r[0] = rec(0u, 1u, 6u + n % 100u, 0);
	r[0].base = true;
	r[0].base_count = 6u + (n - 1u) % 100u;
	return send_snap(n, 1u, r, 1u);
}

/* A client signed on, given snapshot 1 (acknowledged at once: it has no base and no command has gone), then two
   commands gap us apart; the clock stands at the second. */
static void commanding_client(uint64_t gap)
{
	kpnp_cmd_num num = kpnp_cmd_num_of(0u);

	open_default();
	CHECK_R(send_snap1(1u), KPNP_OK);
	TEST_CHECK(inputs_polled() == 1u);
	CHECK_R(kpnp_client_command(g.c, NULL, g.now, &num), KPNP_OK);
	TEST_CHECK(inputs_polled() == 1u);
	ch_at(&g, gap);
	CHECK_R(kpnp_client_command(g.c, NULL, g.now, &num), KPNP_OK);
	TEST_CHECK(inputs_polled() == 1u);
}

/* 8.3, 10: while a command INPUT goes at every frame, a new snapshot's acknowledgement waits for the next one and
   is sent with it: one INPUT a frame, none that only acknowledges, and every snapshot named by the INPUT after it. */
static void acknowledgement_rides_the_command(void)
{
	kpnp_cmd_num num = kpnp_cmd_num_of(0u);
	uint64_t snap = 1u;
	unsigned frame;

	commanding_client(16667u);
	for (frame = 1u; frame <= 30u; frame++) {
		ch_at(&g, 16667u);
		if (frame % 6u == 0u) {
			CHECK_R(send_based(++snap), KPNP_OK);
			TEST_CHECK(inputs_polled() == 0u); /* held for the command of this frame */
			TEST_CHECK(told_now() + 1u == snap);
		}
		CHECK_R(kpnp_client_command(g.c, NULL, g.now, &num), KPNP_OK);
		TEST_CHECK(inputs_polled() == 1u); /* the command's, naming the snapshot */
		TEST_CHECK(told_now() == snap);
	}
	TEST_CHECK(snap == 6u);
	close_client();
}

/* Whether the acknowledgement of a snapshot that arrives since us after the second of two commands gap us apart is
   held for a command (nothing sent at the poll). */
static bool snapshot_held(uint64_t gap, uint64_t since)
{
	bool held;

	commanding_client(gap);
	ch_at(&g, since);
	CHECK_R(send_based(2u), KPNP_OK);
	held = inputs_polled() == 0u;
	close_client();
	return held;
}

/* 8.3: the next command is soon when it is due within KPNP_CLI_ACK_HOLD_US and the newest is less than one and a
   half gaps old: at the edges, and for commands at one time (gap 0), which count as none. */
static void acknowledgement_hold_edges(void)
{
	TEST_CHECK(snapshot_held(20000u, 29999u));
	TEST_CHECK(!snapshot_held(20000u, 30000u));
	TEST_CHECK(snapshot_held(100000u, 100000u - KPNP_CLI_ACK_HOLD_US));
	TEST_CHECK(!snapshot_held(100000u, 100000u - KPNP_CLI_ACK_HOLD_US - 1u));
	TEST_CHECK(!snapshot_held(0u, 0u));
}

/* 8.3: a held acknowledgement is sent alone once KPNP_CLI_ACK_HOLD_US passes with no command (and kpnp_client_wake
   says when), and at once when the connection has not begun to command, has stopped, or commands at a gap that puts
   the next command beyond the hold. A second snapshot in the hold does not move its end. */
static void acknowledgement_alone_when_no_command(void)
{
	kpnp_cmd_num num = kpnp_cmd_num_of(0u);
	kpnp_time_us end;

	commanding_client(16667u);
	ch_at(&g, 10000u);
	CHECK_R(send_based(2u), KPNP_OK);
	TEST_CHECK(inputs_polled() == 0u); /* commands are flowing: held */
	end = kpnp_time_of(g.now.v + 15000u); /* the command was due at 16.667 ms and is half a gap late at 25 ms */
	TEST_CHECK(kpnp_client_wake(g.c).v == end.v);
	ch_at(&g, 4000u);
	CHECK_R(send_based(3u), KPNP_OK);
	TEST_CHECK(inputs_polled() == 0u && kpnp_client_wake(g.c).v == end.v); /* the end stands */
	ch_at(&g, 10999u);
	TEST_CHECK(inputs_polled() == 0u);
	ch_at(&g, 1u);
	TEST_CHECK(inputs_polled() == 1u); /* the hold is over */
	TEST_CHECK(told_now() == 3u);
	ch_at(&g, 100000u); /* the player stopped commanding */
	CHECK_R(send_based(4u), KPNP_OK);
	TEST_CHECK(inputs_polled() == 1u);
	TEST_CHECK(told_now() == 4u);
	CHECK_R(kpnp_client_command(g.c, NULL, g.now, &num), KPNP_OK);
	ch_at(&g, 100000u); /* commands 100 ms apart: the next is 70 ms away at the snapshot */
	CHECK_R(kpnp_client_command(g.c, NULL, g.now, &num), KPNP_OK);
	TEST_CHECK(inputs_polled() == 2u);
	ch_at(&g, 30000u);
	CHECK_R(send_based(5u), KPNP_OK);
	TEST_CHECK(inputs_polled() == 1u);
	TEST_CHECK(told_now() == 5u);
	close_client();
}

/* A hold ends when the command it waits for is half a gap late, not a hold's length from the snapshot: a command
   due in 1.7 ms that does not come lets the acknowledgement go at 10 ms, not 25 ms, and one already late by a third of
   a gap at 3 ms. */
static void acknowledgement_hold_ends_at_expected_command(void)
{
	kpnp_time_us end;

	commanding_client(16667u);
	ch_at(&g, 15000u);
	CHECK_R(send_based(2u), KPNP_OK);
	TEST_CHECK(inputs_polled() == 0u);
	end = kpnp_time_of(g.now.v + 10000u);
	TEST_CHECK(kpnp_client_wake(g.c).v == end.v);
	ch_at(&g, 9999u);
	TEST_CHECK(inputs_polled() == 0u);
	ch_at(&g, 1u);
	TEST_CHECK(inputs_polled() == 1u && told_now() == 2u);
	ch_at(&g, 100000u);
	close_client();
	commanding_client(16667u);
	ch_at(&g, 22000u); /* the command is 5.3 ms late: it may be up to 8.3 ms late */
	CHECK_R(send_based(2u), KPNP_OK);
	TEST_CHECK(inputs_polled() == 0u);
	TEST_CHECK(kpnp_client_wake(g.c).v == g.now.v + 3000u);
	close_client();
}

/* kpnp_cli_hold_room at its edges. The margin is the part of the round trip above the least one, at least an eighth of
   the interval; the round trip is read modulo the interval. */
static void acknowledgement_hold_room_values(void)
{
	kpnp_dur_us i100 = kpnp_dur_of(100000u);

	/* a round trip that does not vary: the margin is 12.5 ms */
	TEST_CHECK(kpnp_cli_hold_room(i100, kpnp_dur_of(0u), kpnp_dur_of(0u)).v == KPNP_CLI_ACK_HOLD_US);
	TEST_CHECK(kpnp_cli_hold_room(i100, kpnp_dur_of(40000u), kpnp_dur_of(40000u)).v == KPNP_CLI_ACK_HOLD_US);
	TEST_CHECK(kpnp_cli_hold_room(i100, kpnp_dur_of(62500u), kpnp_dur_of(62500u)).v == KPNP_CLI_ACK_HOLD_US);
	TEST_CHECK(kpnp_cli_hold_room(i100, kpnp_dur_of(63500u), kpnp_dur_of(63500u)).v == 24000u);
	TEST_CHECK(kpnp_cli_hold_room(i100, kpnp_dur_of(87499u), kpnp_dur_of(87499u)).v == 1u);
	TEST_CHECK(kpnp_cli_hold_room(i100, kpnp_dur_of(87500u), kpnp_dur_of(87500u)).v == 0u);
	TEST_CHECK(kpnp_cli_hold_room(i100, kpnp_dur_of(95000u), kpnp_dur_of(95000u)).v == 0u);
	/* a round trip that varies by 40 ms: the margin is 40 ms */
	TEST_CHECK(kpnp_cli_hold_room(i100, kpnp_dur_of(95000u), kpnp_dur_of(55000u)).v == 0u);
	TEST_CHECK(kpnp_cli_hold_room(i100, kpnp_dur_of(40000u), kpnp_dur_of(0u)).v == 20000u);
	TEST_CHECK(kpnp_cli_hold_room(i100, kpnp_dur_of(40000u), kpnp_dur_of(30000u)).v == KPNP_CLI_ACK_HOLD_US);
	/* from one interval to two: the phase read modulo the interval, and a phase under an eighth is sent at once */
	TEST_CHECK(kpnp_cli_hold_room(i100, kpnp_dur_of(140000u), kpnp_dur_of(140000u)).v == KPNP_CLI_ACK_HOLD_US);
	TEST_CHECK(kpnp_cli_hold_room(i100, kpnp_dur_of(190000u), kpnp_dur_of(190000u)).v == 0u);
	/* two intervals or more: the whole hold, whatever the phase, so 205 ms (phase 5 ms) and 290 ms (phase 90 ms) hold */
	TEST_CHECK(kpnp_cli_hold_room(i100, kpnp_dur_of(205000u), kpnp_dur_of(205000u)).v == KPNP_CLI_ACK_HOLD_US);
	TEST_CHECK(kpnp_cli_hold_room(i100, kpnp_dur_of(212500u), kpnp_dur_of(212500u)).v == KPNP_CLI_ACK_HOLD_US);
	TEST_CHECK(kpnp_cli_hold_room(i100, kpnp_dur_of(240000u), kpnp_dur_of(240000u)).v == KPNP_CLI_ACK_HOLD_US);
	TEST_CHECK(kpnp_cli_hold_room(i100, kpnp_dur_of(290000u), kpnp_dur_of(290000u)).v == KPNP_CLI_ACK_HOLD_US);
	/* the interval: none, below the hold, and the largest "snap_usec" with a round trip above it */
	TEST_CHECK(kpnp_cli_hold_room(kpnp_dur_of(0u), kpnp_dur_of(50000u), kpnp_dur_of(0u)).v == KPNP_CLI_ACK_HOLD_US);
	TEST_CHECK(kpnp_cli_hold_room(kpnp_dur_of(16667u), kpnp_dur_of(0u), kpnp_dur_of(0u)).v == 16667u - 2083u);
	TEST_CHECK(kpnp_cli_hold_room(kpnp_dur_of(16667u), kpnp_dur_of(16000u), kpnp_dur_of(16000u)).v == 0u);
	TEST_CHECK(kpnp_cli_hold_room(kpnp_dur_of(4294967295u), kpnp_dur_of(250000u), kpnp_dur_of(250000u)).v ==
	           KPNP_CLI_ACK_HOLD_US);
	TEST_CHECK(kpnp_cli_hold_room(i100, kpnp_dur_of(UINT64_MAX), kpnp_dur_of(0u)).v == KPNP_CLI_ACK_HOLD_US);
}

/* The sequence number of the client's datagram whose bytes are b. */
static uint16_t dg_seq(const uint8_t *b)
{
	return (uint16_t)(b[5] | (b[6] << 8));
}

/* The server's PARAM that gives its snapshot interval, "snap_usec". */
static void send_snap_usec(uint64_t interval)
{
	uint8_t body[32];
	size_t len = 0u;
	kpnp_param m;

	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	m.present = kpnp_pid_bit(KPNP_PID_SNAP_USEC);
	m.snap_usec = interval;
	TEST_CHECK(kpnp_param_write(&m, KPNP_FROM_SERVER, kpnp_mspan_of(body, sizeof body), &len) == KPNP_OK);
	TEST_CHECK(ch_send(&g, KPNP_MSG_PARAM, body, len) == KPNP_OK);
}

/* A client signed on to a server whose "snap_usec" is interval (none sent when it is 0), commanding at 60 frames a
   second, that has been given one round trip sample of rtt us (the first command acknowledged that long after it
   was sent), and then completes a based snapshot between two commands; whether its acknowledgement is held. */
static bool held_after_round_trip(uint64_t rtt, uint64_t interval)
{
	kpnp_cmd_num num = kpnp_cmd_num_of(0u);
	kpnp_dg d;
	sh_out o;
	uint8_t first[64];
	uint64_t sent = 0u;
	size_t n;
	bool held;

	open_default();
	if (interval != 0u) {
		send_snap_usec(interval);
	}
	CHECK_R(send_snap1(1u), KPNP_OK);
	(void)inputs_polled();
	CHECK_R(kpnp_client_command(g.c, NULL, g.now, &num), KPNP_OK);
	memset(first, 0, sizeof first);
	while (ch_poll(&g, &o) == KPNP_OK) {
		if (sh_count(&o, CID, KPNP_MSG_INPUT) != 0u && sent == 0u) {
			memcpy(first, o.b, o.n < sizeof first ? o.n : sizeof first);
			sent = 1u;
		}
	}
	TEST_ASSERT(sent == 1u);
	for (sent = 16667u; sent <= rtt; sent += 16667u) {
		ch_at(&g, 16667u);
		CHECK_R(kpnp_client_command(g.c, NULL, g.now, &num), KPNP_OK);
		(void)inputs_polled();
	}
	ch_at(&g, rtt - (sent - 16667u)); /* the clock stands rtt after the first command */
	kpnp_dg_start(&d, g.cid, g.seq++);
	kpnp_dg_acking(&d, dg_seq(first), 0u, 0u);
	TEST_CHECK(ch_dgram(&g, kpnp_dg_span(&d)) == KPNP_OK);
	CHECK_R(send_based(2u), KPNP_OK);
	n = inputs_polled();
	held = n == 0u;
	close_client();
	return held;
}

/* 8.3: the hold is cut where the server's next snapshot leaves no room, through the client: with "snap_usec" 100 ms
   and a round trip of 95 ms (or 190 ms) the acknowledgement goes at once, with 40 ms it waits for the command, and
   with no "snap_usec" it waits at any round trip. */
static void acknowledgement_hold_cut_by_round_trip(void)
{
	TEST_CHECK(held_after_round_trip(40000u, 100000u));
	TEST_CHECK(!held_after_round_trip(95000u, 100000u));
	TEST_CHECK(held_after_round_trip(95000u, 0u));
	TEST_CHECK(!held_after_round_trip(190000u, 100000u));
	TEST_CHECK(held_after_round_trip(190000u, 0u));
	TEST_CHECK(held_after_round_trip(140000u, 100000u)); /* 40 ms past a build: room to wait */
}

/* kpnp_cli_hold_room at an interval of 25 ms, the table of the whole hold at a long round trip: the rule of a round
   trip under two intervals, and the whole hold from two intervals on, whatever the least round trip and the phase.
   The expected hold is KPNP_CLI_ACK_HOLD_US, not the interval, which is also 25 ms here; the rows at 16,667 us tell
   the two apart and show the boundary where two intervals is odd. */
static void acknowledgement_hold_room_at_long_round_trip(void)
{
	static const struct {
		uint64_t rtt;
		uint64_t least;
		uint64_t hold;
	} rows[] = {
		{1000u, 1000u, 20875u},
		{40000u, 40000u, 6875u},                 /* 1.6 intervals: the rule of a short round trip */
		{40000u, 1000u, 0u},                     /* and a margin of 39 ms below two intervals: none */
		{49999u, 49999u, 0u},                    /* just under two intervals: phase 24,999 leaves 1 us */
		{50000u, 50000u, KPNP_CLI_ACK_HOLD_US},  /* two intervals: the whole hold at phase 0 */
		{110000u, 1000u, KPNP_CLI_ACK_HOLD_US},  /* the whole hold whatever the margin */
		{110000u, 110000u, KPNP_CLI_ACK_HOLD_US},
		{212000u, 212000u, KPNP_CLI_ACK_HOLD_US},
		{225000u, 225000u, KPNP_CLI_ACK_HOLD_US},
		{235000u, 235000u, KPNP_CLI_ACK_HOLD_US},
		{UINT64_MAX, 0u, KPNP_CLI_ACK_HOLD_US},
	};
	kpnp_dur_us interval = kpnp_dur_of(25000u);
	kpnp_dur_us odd = kpnp_dur_of(16667u);
	size_t i;

	for (i = 0u; i < sizeof rows / sizeof rows[0]; i++) {
		TEST_CHECK(kpnp_cli_hold_room(interval, kpnp_dur_of(rows[i].rtt), kpnp_dur_of(rows[i].least)).v ==
		           rows[i].hold);
		TEST_MSG("round trip %llu, least %llu", (unsigned long long)rows[i].rtt, (unsigned long long)rows[i].least);
	}
	/* 33,333 us is under two intervals of 16,667 (phase 16,666 leaves 1 us); 33,334 is two */
	TEST_CHECK(kpnp_cli_hold_room(odd, kpnp_dur_of(33333u), kpnp_dur_of(33333u)).v == 0u);
	TEST_CHECK(kpnp_cli_hold_room(odd, kpnp_dur_of(33334u), kpnp_dur_of(33334u)).v == KPNP_CLI_ACK_HOLD_US);
}

/* ---- a link with delay, run on the client's own clock ---- */

#define LINK_ACKS 256u  /* the client datagrams whose acknowledgement is on its way */
#define LINK_LONE 4096u /* the INPUTs sent alone that a run keeps */
#define LINK_POLLS 16u  /* the datagrams one round of polls may give */

/* A link of a played server: every datagram the client sends is acknowledged a round trip later (the first
   rtt_first, the rest rtt), with no ack delay, so that each sample is the round trip (5.3: the time since the
   datagram was sent less the ack delay field). What the run saw is kept for the cases to check. */
typedef struct link_run {
	uint64_t rtt_first;
	uint64_t rtt;
	uint64_t due[LINK_ACKS];  /* when the acknowledgement of each reaches the client */
	uint16_t seq[LINK_ACKS];  /* the sequence it acknowledges */
	size_t acks;              /* how many are waiting; the first is the oldest */
	size_t sent;              /* the datagrams sent so far */
	uint64_t lone[LINK_LONE]; /* when each INPUT with no command was sent, from the start of the run */
	size_t lones;
	uint64_t commands;    /* given */
	uint64_t cmd_inputs;  /* INPUTs sent in the polls that follow a command */
	uint64_t snaps;       /* snapshots sent, snapshot 1 included */
	uint64_t snap_events; /* KPNP_CEV_SNAPSHOT events taken */
	uint64_t told;        /* at the end: the newest snapshot the newest INPUT named */
	kpnp_dur_us smoothed; /* at the end: the smoothed round trip */
	kpnp_dur_us least;    /* at the end: the least of the recent window */
	kpnp_dur_us rtt_min;  /* at the end: the connection's least (kpnp_conn_stats) */
} link_run;

static link_run g_link;

/* Polls the client until it has nothing to send. An INPUT of a poll that follows a command carries that command
   (the command's INPUT names the snapshots held, 8.3), and such a round of polls sends one INPUT; one of any other
   poll has a count of zero. Every datagram is to be acknowledged. */
static void link_poll(uint64_t start, bool after_command)
{
	link_run *l = &g_link;
	sh_out o;
	size_t k = 0u;
	size_t inputs = 0u;

	while (ch_poll(&g, &o) == KPNP_OK) {
		size_t n = sh_count(&o, CID, KPNP_MSG_INPUT);

		TEST_ASSERT(++k <= LINK_POLLS);
		inputs += n;
		if (!after_command && n != 0u) {
			TEST_ASSERT(l->lones < LINK_LONE);
			l->lone[l->lones++] = g.now.v - start;
		}
		TEST_ASSERT(l->acks < LINK_ACKS && o.n >= 7u);
		l->due[l->acks] = g.now.v + (l->sent == 0u ? l->rtt_first : l->rtt);
		l->seq[l->acks] = dg_seq(o.b);
		l->acks++;
		l->sent++;
	}
	if (after_command) {
		TEST_ASSERT_(inputs <= 1u, "%u INPUTs after one command", (unsigned)inputs);
		l->cmd_inputs += inputs;
	}
}

/* The oldest acknowledgement that has reached the client by now is given to it. */
static void link_deliver_acks(void)
{
	link_run *l = &g_link;
	kpnp_dg d;

	while (l->acks != 0u && l->due[0] <= g.now.v) {
		kpnp_dg_start(&d, g.cid, g.seq++);
		kpnp_dg_acking(&d, l->seq[0], 0u, 0u);
		TEST_CHECK(ch_dgram(&g, kpnp_dg_span(&d)) == KPNP_OK);
		l->acks--;
		memmove(l->due, l->due + 1, l->acks * sizeof l->due[0]);
		memmove(l->seq, l->seq + 1, l->acks * sizeof l->seq[0]);
	}
}

/* The least of the times a, b: the clock's next stop. */
static uint64_t soonest(uint64_t a, uint64_t b)
{
	return a < b ? a : b;
}

/* What the client holds at the end of a run, before it is closed. */
static void link_read_end(void)
{
	link_run *l = &g_link;
	kpnp_conn_stats st;

	l->told = told_now();
	TEST_CHECK(kpnp_delivery_rtt(g.c->conn.d, &l->smoothed, &l->least));
	memset(&st, 0, sizeof st);
	st.size = (uint32_t)sizeof st;
	CHECK_R(kpnp_client_conn_stats(g.c, &st), KPNP_OK);
	l->rtt_min = st.rtt_min;
}

/* A client signed on to a server of "snap_usec" snap_gap, whose first command is acknowledged rtt_first after it was
   sent and the rest rtt after, commanding every cmd_gap with a snapshot completed every snap_gap, for the first
   seconds seconds. The client is polled at each command and at its own wake time; the stops of the clock are the
   command, the snapshot, an acknowledgement's arrival and the wake. The first snapshot after snapshot 1 comes 1 ms
   past a whole interval, so at a command gap of 20 ms and an interval of 25 ms the snapshots complete 1, 6, 11 and
   16 ms after a command, never with one: an acknowledgement waits 19, 14, 9 or 4 ms for the next command. */
static void link_run_for(uint64_t rtt_first, uint64_t rtt, uint64_t cmd_gap, uint64_t snap_gap, unsigned seconds)
{
	link_run *l = &g_link;
	kpnp_cmd_num num = kpnp_cmd_num_of(0u);
	uint64_t start;
	uint64_t end;
	uint64_t next_cmd;
	uint64_t next_snap;

	memset(l, 0, sizeof *l);
	l->rtt_first = rtt_first;
	l->rtt = rtt;
	ch_config(&g);
	/* Two more chunks of the snapshot pool than the harness's budget, which holds the one the floor promises, with
	   room for the arena's record of each. The pool takes a chunk again only when every block in it has gone, and the
	   rows of snapshot 1 that every later snapshot shares keep the first chunk for the level: a long run of based
	   snapshots settles at three chunks, the first held and two used in turn. Nothing is lost; with less room a
	   snapshot is dropped for room and the run checks below fail. */
	g.cfg.level_arena_budget += 2u * (KPNP_SNAPDEC_CHUNK + 64u);
	open_client();
	send_snap_usec(snap_gap);
	CHECK_R(send_snap1(1u), KPNP_OK);
	l->snaps = 1u;
	start = g.now.v;
	end = start + (uint64_t)seconds * 1000000u;
	next_cmd = start;
	next_snap = start + snap_gap + 1000u;
	link_poll(start, false);
	while (g.now.v < end) {
		uint64_t wake = kpnp_client_wake(g.c).v;
		uint64_t next = soonest(soonest(next_cmd, next_snap), l->acks != 0u ? l->due[0] : UINT64_MAX);
		bool commanded = false;

		next = soonest(next, wake > g.now.v ? wake : UINT64_MAX);
		g.now = kpnp_time_of(next);
		/* the snapshots' events: datagrams wait while events wait */
		l->snap_events += ch_drain(&g, KPNP_CEV_SNAPSHOT);
		link_deliver_acks();
		if (g.now.v == next_snap) {
			CHECK_R(send_based(++l->snaps), KPNP_OK);
			l->snap_events += ch_drain(&g, KPNP_CEV_SNAPSHOT);
			next_snap += snap_gap;
		}
		if (g.now.v == next_cmd) {
			CHECK_R(kpnp_client_command(g.c, NULL, g.now, &num), KPNP_OK);
			l->commands++;
			next_cmd += cmd_gap;
			commanded = true;
		}
		link_poll(start, commanded);
	}
	l->snap_events += ch_drain(&g, KPNP_CEV_SNAPSHOT);
	link_read_end();
	close_client();
	/* every snapshot sent was completed, and every command went in one INPUT of its own poll */
	TEST_CHECK_(l->snap_events == l->snaps, "%llu snapshots, %llu completed", (unsigned long long)l->snaps,
	            (unsigned long long)l->snap_events);
	TEST_CHECK_(l->cmd_inputs == l->commands, "%llu commands, %llu INPUTs", (unsigned long long)l->commands,
	            (unsigned long long)l->cmd_inputs);
}

/* The INPUTs sent with no command from from us to until us after the start of the last run. */
static size_t lone_between(uint64_t from, uint64_t until)
{
	size_t i;
	size_t n = 0u;

	for (i = 0u; i < g_link.lones; i++) {
		n += g_link.lone[i] >= from && g_link.lone[i] < until ? 1u : 0u;
	}
	return n;
}

/* 8.3, the long round trip of a link with delay: a command every 20 ms, a snapshot every 25 ms, one round trip sample
   of 1 ms (the sign-on, before the route settled) and then every sample 100 ms, four snapshot intervals. At two
   intervals or more the whole hold stands whatever the least: from 5 s to 15 s every acknowledgement rides the
   command that follows, and no INPUT is sent only to acknowledge. The samples are made by acknowledging each datagram
   the client sends a round trip later (the elapsed time less the ack delay field, 5.3). At the end the run shows what
   it rests on: every snapshot completed and the newest INPUT naming the newest or the one before (held for the next
   command); the smoothed round trip about 100 ms, the recent least 100 ms and the connection's least still 1 ms. */
static void acknowledgement_rides_commands_at_long_round_trip(void)
{
	link_run_for(1000u, 100000u, 20000u, 25000u, 15u);
	TEST_CHECK(g_link.commands >= 750u); /* 15 s of commands at 50 a second */
	TEST_CHECK(lone_between(5000000u, 15000000u) == 0u);
	TEST_CHECK_(g_link.told == g_link.snaps || g_link.told + 1u == g_link.snaps, "told %llu of %llu",
	            (unsigned long long)g_link.told, (unsigned long long)g_link.snaps);
	TEST_CHECK_(g_link.smoothed.v >= 99000u && g_link.smoothed.v <= 101000u, "smoothed %llu",
	            (unsigned long long)g_link.smoothed.v);
	TEST_CHECK_(g_link.least.v == 100000u, "recent least %llu", (unsigned long long)g_link.least.v);
	TEST_CHECK_(g_link.rtt_min.v == 1000u, "least %llu", (unsigned long long)g_link.rtt_min.v);
}

/* The recent least alone, at a round trip under two intervals (the rule of a short one): one sample of 1 ms and then
   40 ms (1.6 intervals) for 8 s. While the 1 ms sample counts the margin takes the hold from every acknowledgement
   that has a phase; after a few seconds it is gone and the rate of INPUTs sent alone falls. */
static void acknowledgement_alone_less_as_the_least_rises(void)
{
	size_t early;
	size_t late;

	link_run_for(1000u, 40000u, 20000u, 25000u, 8u);
	early = lone_between(500000u, 2000000u); /* a second and a half */
	late = lone_between(5000000u, 8000000u); /* three seconds */
	TEST_CHECK(early >= 55u); /* 40 a second: every acknowledgement, the margin of 39 ms taking each hold */
	TEST_CHECK(late * 1500u < early * 3000u); /* the rate: per second, late is below early (30 against 40) */
	TEST_MSG("alone: %llu in 1.5 s early, %llu in 3 s late", (unsigned long long)early, (unsigned long long)late);
}

/* The whole hold does not reach a round trip under two intervals: every sample 30 ms (1.2 intervals) keeps the rule
   of a short round trip, a hold of 16.875 ms at a phase of 5 ms. Of the waits for the next command (19, 14, 9 and
   4 ms, link_run_for) only the 19 ms one, a snapshot 1 ms after a command, is longer than the hold, so one
   acknowledgement in four is still sent alone, at a steady rate; with the snapshots on the commands' rhythm (waits of
   15 ms and less) none would be. */
static void acknowledgement_alone_at_a_short_round_trip(void)
{
	size_t first;
	size_t second;

	link_run_for(30000u, 30000u, 20000u, 25000u, 10u);
	first = lone_between(2000000u, 6000000u);
	second = lone_between(6000000u, 10000000u);
	TEST_CHECK(first >= 36u && first <= 44u); /* 10 a second */
	TEST_CHECK(second >= 36u && second <= 44u);
	TEST_MSG("alone: %llu then %llu in 4 s each", (unsigned long long)first, (unsigned long long)second);
}

/* 8.3: a close during a hold drops it: the client's wake is no longer the hold's end. */
static void acknowledgement_hold_dropped_by_close(void)
{
	commanding_client(16667u);
	CHECK_R(send_based(2u), KPNP_OK);
	TEST_CHECK(inputs_polled() == 0u);
	TEST_CHECK(kpnp_cli_snap_wake(g.c).v != kpnp_time_never().v);
	CHECK_R(kpnp_client_close(g.c, kpnp_close_reason_of(KPNP_CLOSE_FINISHED), "bye"), KPNP_OK);
	(void)inputs_polled();
	TEST_CHECK(kpnp_cli_snap_wake(g.c).v == kpnp_time_never().v);
	close_client();
}

/* 8.3: a snapshot with no base is acknowledged at once, commands flowing. */
static void acknowledgement_of_no_base_snapshot_at_once(void)
{
	commanding_client(16667u);
	ch_at(&g, 5000u);
	CHECK_R(send_snap1(2u), KPNP_OK);
	TEST_CHECK(inputs_polled() == 1u);
	TEST_CHECK(told_now() == 2u);
	close_client();
}

/* 8.3, 13: a snapshot with no base wanted ends a hold: the INPUT that names none goes at once, commands flowing, and
   the no-base snapshot that completes is acknowledged at once. */
static void acknowledgement_held_ends_at_no_base_want(void)
{
	commanding_client(16667u);
	ch_at(&g, 5000u);
	CHECK_R(send_based(2u), KPNP_OK);
	TEST_CHECK(inputs_polled() == 0u && told_now() == 1u); /* held */
	kpnp_session_snap_rx_want_nobase(g.c->conn.sess);
	TEST_CHECK(inputs_polled() == 1u); /* names none */
	TEST_CHECK(told_now() == 0u);
	TEST_CHECK(kpnp_cli_snap_wake(g.c).v == kpnp_time_never().v);
	ch_at(&g, 5000u);
	CHECK_R(send_snap1(3u), KPNP_OK);
	TEST_CHECK(inputs_polled() == 1u);
	TEST_CHECK(told_now() == 3u);
	close_client();
}

/* kpnp_client_wake: a hold over and its INPUT refused (the direct queue full) leaves no wake time in the past; a
   later poll, once the queue has room, sends it. */
static void held_acknowledgement_refused_leaves_no_past_wake(void)
{
	static const uint8_t filler[512] = {0};
	static const size_t sizes[] = {512u, 64u, 8u, 1u};
	size_t i;
	size_t k;
	size_t n;

	commanding_client(16667u);
	ch_at(&g, 5000u);
	CHECK_R(send_based(2u), KPNP_OK);
	TEST_CHECK(inputs_polled() == 0u);
	for (i = 0u; i < sizeof sizes / sizeof sizes[0]; i++) { /* the direct queue filled to its last bytes */
		for (k = 0u; k < 4096u; k++) {
			if (kpnp_delivery_direct(g.c->conn.d, kpnp_msg_type_of(KPNP_MSG_CEVENT), kpnp_span_of(filler, sizes[i]),
			                         kpnp_time_of(g.now.v + 2u * KPNP_CLI_ACK_HOLD_US)) != KPNP_OK) {
				break;
			}
		}
	}
	ch_at(&g, KPNP_CLI_ACK_HOLD_US);
	g.c->now = g.now;
	kpnp_cli_snap_poll(g.c, g.now); /* the hold is over: refused */
	TEST_CHECK(told_now() == 1u);
	TEST_CHECK(kpnp_cli_snap_wake(g.c).v == kpnp_time_never().v);
	for (k = 0u, n = 0u; k < 64u && n == 0u; k++) {
		n = inputs_sent();
	}
	TEST_CHECK_(n == 1u, "%u INPUTs after %u polls", (unsigned)n, (unsigned)k);
	TEST_CHECK(told_now() == 2u);
	close_client();
}

/* 8.3: an acknowledging INPUT that the direct queue has no room for is not sent and not counted as told: a later
   poll, once the queue has room (what filled it expired), sends it. */
static void acknowledging_input_after_buffer(void)
{
	static const uint8_t filler[512] = {0};
	static const size_t sizes[] = {512u, 64u, 8u, 1u};
	kpnp_snap_num told = kpnp_snap_num_of(0u);
	size_t i;
	size_t k;
	size_t n;

	open_default();
	CHECK_R(send_snap1(1u), KPNP_OK);
	for (i = 0u; i < sizeof sizes / sizeof sizes[0]; i++) { /* the direct queue filled to its last bytes */
		for (k = 0u; k < 4096u; k++) {
			if (kpnp_delivery_direct(g.c->conn.d, kpnp_msg_type_of(KPNP_MSG_CEVENT), kpnp_span_of(filler, sizes[i]),
			                         kpnp_time_of(g.now.v + 1000u)) != KPNP_OK) {
				break;
			}
		}
	}
	kpnp_cli_snap_poll(g.c, g.now);
	TEST_CHECK(!kpnp_session_input_snap_told(g.c->conn.sess, &told) || told.v == 0u);
	for (k = 0u, n = 0u; k < 64u && n == 0u; k++) {
		n = inputs_sent(); /* the queue drains at the client's rate */
	}
	TEST_CHECK_(n == 1u, "%u INPUTs after %u polls", (unsigned)n, (unsigned)k);
	TEST_CHECK(inputs_sent() == 0u);
	TEST_CHECK(kpnp_session_input_snap_told(g.c->conn.sess, &told) && told.v == 1u);
	close_client();
}

/* ---- the 25 milliseconds of 8.3 ---- */

#define ACK_LIMIT 25000u    /* 8.3: an INPUT naming a newly complete snapshot is queued within 25 ms */
#define QUEUED_NEVER UINT64_MAX
#define PHASES 12u

/* How long after now, when snapshot n became complete, an INPUT that names n or a newer one is queued (told_now), for
   a caller that first polls late us after the datagram and then polls when kpnp_client_wake asks, and gives a
   command at each of the ncmd times cmds (us from now, ascending; a command before the first poll is given without
   one): QUEUED_NEVER when none is within 200 ms. A wake in the past that a poll leaves standing is polled again, a
   few times at the most. */
static uint64_t queued_after(uint64_t n, const uint64_t *cmds, size_t ncmd, uint64_t late)
{
	kpnp_cmd_num num = kpnp_cmd_num_of(0u);
	uint64_t t0 = g.now.v;
	size_t k = 0u;
	unsigned steps;

	for (; k < ncmd && cmds[k] <= late; k++) {
		ch_at(&g, t0 + cmds[k] - g.now.v);
		CHECK_R(kpnp_client_command(g.c, NULL, g.now, &num), KPNP_OK);
	}
	ch_at(&g, t0 + late - g.now.v);
	for (steps = 0u; steps < 64u; steps++) {
		uint64_t next;

		(void)ch_drain(&g, 0u); /* the caller takes its events before it asks when to poll */
		next = kpnp_client_wake(g.c).v;
		if (told_now() >= n) {
			return g.now.v - t0;
		}
		if (k < ncmd && t0 + cmds[k] < next) {
			next = t0 + cmds[k];
		}
		if (next > t0 + 200000u) {
			return QUEUED_NEVER;
		}
		if (next > g.now.v) {
			ch_at(&g, next - g.now.v);
		}
		while (k < ncmd && t0 + cmds[k] <= g.now.v) {
			CHECK_R(kpnp_client_command(g.c, NULL, g.now, &num), KPNP_OK);
			k++;
		}
		(void)inputs_polled();
	}
	return told_now() >= n ? g.now.v - t0 : QUEUED_NEVER;
}

/* The latest an INPUT may be queued for a caller whose first poll is late us after the datagram: 25 ms, or that
   poll itself when it comes later (the library acts only when called). */
static uint64_t limit_for(uint64_t late)
{
	return late > ACK_LIMIT ? late : ACK_LIMIT;
}

/* The commands of a client that goes on commanding gap us apart, the last given since us before now: ncmd times. */
static size_t commands_on(uint64_t gap, uint64_t since, uint64_t *cmds, size_t ncmd)
{
	size_t i;

	for (i = 0u; i < ncmd; i++) {
		cmds[i] = gap * (i + 1u) - since % gap;
	}
	return ncmd;
}

/* queued_after within limit_for(late) for PHASES snapshots completing at even steps across a command gap, for a
   client commanding gap us apart (commanding_client) that goes on commanding (keep) or stops, whose caller first
   polls late us after the datagram. */
static void within_over_phases(uint64_t gap, bool keep, uint64_t late)
{
	uint64_t cmds[16] = {0};
	size_t ncmd;
	unsigned p;

	for (p = 0u; p < PHASES; p++) {
		uint64_t since = gap * p / PHASES + 1u;
		uint64_t q;

		commanding_client(gap);
		ch_at(&g, since);
		CHECK_R(send_based(2u), KPNP_OK);
		ncmd = keep ? commands_on(gap, since, cmds, 16u) : 0u;
		q = queued_after(2u, cmds, ncmd, late);
		TEST_CHECK_(q <= limit_for(late),
		            "gap %u us, snapshot %u us after a command, %s, first poll %u us late: queued after %llu us",
		            (unsigned)gap, (unsigned)since, keep ? "commanding" : "stopped", (unsigned)late,
		            (unsigned long long)q);
		close_client();
	}
}

/* 8.3, REQ-BASE-007: a snapshot that becomes complete is named by an INPUT queued within 25 ms of the datagram that
   completed it, for a caller that polls when kpnp_client_wake asks: with no command; with commands at 60 and 40
   frames a second and at intervals longer than the hold, the client going on commanding or stopping, at every phase
   of the snapshot against the commands; and for a client that states an "ack_delay" of 100 ms. A caller whose first
   poll is 5 or 20 ms late still has it queued by 25 ms (a hold for a command ends then), and one 30 ms late has it
   queued at that poll. */
static void acknowledgement_queued_within_25_ms(void)
{
	static const uint64_t lates[] = {0u, 5000u, 20000u, 30000u};
	static const uint64_t gaps[] = {16667u, 25000u, 40000u};
	uint64_t q;
	size_t i;
	size_t k;

	for (i = 0u; i < sizeof lates / sizeof lates[0]; i++) {
		open_default();
		CHECK_R(send_snap1(1u), KPNP_OK);
		TEST_CHECK(inputs_polled() == 1u);
		ch_at(&g, 30000u);
		CHECK_R(send_based(2u), KPNP_OK);
		q = queued_after(2u, NULL, 0u, lates[i]);
		TEST_CHECK_(q <= limit_for(lates[i]), "no command, first poll %u us late: queued after %llu us",
		            (unsigned)lates[i], (unsigned long long)q);
		close_client();
		for (k = 0u; k < sizeof gaps / sizeof gaps[0]; k++) {
			within_over_phases(gaps[k], true, lates[i]);
			within_over_phases(gaps[k], false, lates[i]);
		}
	}
	ch_config(&g);
	g.lim.ack_delay = kpnp_dur_of_ms(100u);
	open_client();
	CHECK_R(send_snap1(1u), KPNP_OK);
	q = queued_after(1u, NULL, 0u, 0u);
	TEST_CHECK_(q <= ACK_LIMIT, "ack_delay 100 ms: queued after %llu us", (unsigned long long)q);
	ch_at(&g, 30000u);
	CHECK_R(send_based(2u), KPNP_OK);
	q = queued_after(2u, NULL, 0u, 0u);
	TEST_CHECK_(q <= ACK_LIMIT, "ack_delay 100 ms: queued after %llu us", (unsigned long long)q);
	close_client();
}

/* 8.3, 5.5, REQ-BASE-007: the rate delays the datagram, not the queueing: a client whose credit the server's "rate"
   of 2500 bytes a second has used up, with direct messages waiting, queues the INPUT that names a newly complete
   snapshot within 25 ms, commanding or not, though no datagram can carry it yet. */
static void acknowledgement_queued_when_credit_is_spent(void)
{
	static const uint8_t filler[400] = {0};
	kpnp_param m;
	uint8_t body[32];
	size_t len = 0u;
	unsigned pass;
	uint64_t cmds[16] = {0};
	size_t ncmd;
	uint64_t q;
	size_t k;

	for (pass = 0u; pass < 2u; pass++) {
		if (pass == 0u) {
			open_default();
			CHECK_R(send_snap1(1u), KPNP_OK);
			(void)inputs_polled();
		} else {
			commanding_client(16667u);
		}
		memset(&m, 0, sizeof m);
		m.size = (uint32_t)sizeof m;
		m.present = kpnp_pid_bit(KPNP_PID_RATE);
		m.rate = kpnp_rate_of(2500u);
		TEST_ASSERT(kpnp_param_write(&m, KPNP_FROM_SERVER, kpnp_mspan_of(body, sizeof body), &len) == KPNP_OK);
		CHECK_R(ch_send(&g, KPNP_MSG_PARAM, body, len), KPNP_OK);
		(void)ch_drain(&g, 0u);
		for (k = 0u; k < 8u; k++) {
			CHECK_R(kpnp_delivery_direct(g.c->conn.d, kpnp_msg_type_of(KPNP_MSG_CEVENT),
			                             kpnp_span_of(filler, sizeof filler), kpnp_time_of(g.now.v + 10000000u)),
			        KPNP_OK);
		}
		(void)inputs_polled();
		TEST_ASSERT_(kpnp_delivery_credit(g.c->conn.d, g.now) < 1200u, "credit %u", /* less than a datagram */
		             (unsigned)kpnp_delivery_credit(g.c->conn.d, g.now));
		ch_at(&g, 5000u);
		CHECK_R(send_based(2u), KPNP_OK);
		ncmd = pass == 0u ? 0u : commands_on(16667u, 5000u, cmds, 16u);
		q = queued_after(2u, cmds, ncmd, 0u);
		TEST_CHECK_(q <= ACK_LIMIT, "credit spent, %s: queued after %llu us", pass == 0u ? "no command" : "commanding",
		            (unsigned long long)q);
		close_client();
	}
}

/* ---- memory ---- */

/* Whether the connection ended for this side's own fault: its CLOSE given, the CLOSED event reason 1, cause
   KPNP_CAUSE_FAULT, close_diag KPNP_DIAG_OWN_FAULT. */
static bool closed_own_fault(void)
{
	(void)ch_poll_all(&g);
	ch_at(&g, CH_S5);
	(void)ch_poll_all(&g);
	while (ch_next(&g) == KPNP_OK) {
		if (g.ev.kind == KPNP_CEV_CLOSED) {
			return g.ev.u.closed.cause == KPNP_CAUSE_FAULT && g.ev.u.closed.reason.v == KPNP_CLOSE_PROTOCOL &&
			       g.ev.u.closed.summary != NULL && g.ev.u.closed.summary->close_diag == KPNP_DIAG_OWN_FAULT;
		}
	}
	return false;
}

/* A client whose level arena takes at most budget bytes (0: the default), signed on, given snapshot 1. */
static kpnp_result first_snap_with(size_t budget)
{
	ch_config(&g);
	g.lim.max_table_bytes = 4096u;
	g.lim.max_manifest = 4096u;
	g.cfg.level_arena_budget = budget;
	open_client();
	return send_snap1(1u);
}

/* The floor of a client with max_table_bytes and max_manifest of 4096 (kpnp/kpnp.h): the tables, the manifest and the
   snapshot pool's room. The level's classes (about 3 KiB with their bindings) take from the first two. */
static size_t floor_of_small(void)
{
	ch_config(&g);
	g.lim.max_table_bytes = 4096u;
	g.lim.max_manifest = 4096u;
	return 8192u + kpnp_endpump_arena_room(&g.lim, KPNP_ROOM_CLIENT);
}

/* kpnp/kpnp.h, the client's configuration: a budget at the floor holds a snapshot pool of one chunk: a first snapshot
   of a level whose classes have fields (the player's row and two entities of a class of three fields), that fits in
   a chunk, is held whole and read back as sent, when the level's declarations take no more than the first two terms
   of the floor (max_table_bytes + max_manifest: here 8192 bytes, the classes about 3 KiB); a byte below the floor is
   KPNP_E_INVALID. The pool the floor leaves holds one chunk at the edge, whatever the history. */
static void floor_holds_a_snapshot(void)
{
	size_t floor = floor_of_small();
	uint32_t history[] = {KPNP_HISTORY_MIN, 32u, KPNP_HISTORY_MAX};
	size_t i;

	CHECK_R(first_snap_with(floor), KPNP_OK);
	check_snap1();
	close_client();
	(void)floor_of_small();
	g.cfg.level_arena_budget = floor - 1u;
	TEST_CHECK(ch_create(&g) == KPNP_E_INVALID);
	for (i = 0u; i < sizeof history / sizeof history[0]; i++) { /* the reserve rule of the pool's budget, at the edge */
		kpnp_limits l = g.lim;
		size_t at_floor = (size_t)(l.max_table_bytes + l.max_manifest);

		l.history = history[i];
		at_floor += kpnp_endpump_arena_room(&l, KPNP_ROOM_CLIENT);
		TEST_CHECK_(kpnp_session_snap_rx_budget(at_floor, (size_t)(l.max_table_bytes + l.max_manifest) +
		                                                      kpnp_snapdec_fixed_need(l.history)) >= KPNP_SNAPDEC_CHUNK,
		            "history %u", (unsigned)l.history);
	}
}

/* kpnp/kpnp.h, the client's configuration: a first snapshot that needs more than the pool's one chunk at the floor
   (here 400 entities in four parts) cannot be held: the connection closes for this side's own fault (reason 1, KPNP_CAUSE_FAULT,
   KPNP_DIAG_OWN_FAULT) and kpnp_client_datagram returns KPNP_E_NOMEM. */
static void floor_cannot_hold_a_second_chunk(void)
{
	static rec_in r[401];
	kpnp_result res = KPNP_OK;
	size_t i;

	r[0] = rec(0u, 1u, 7u, 0);
	for (i = 1u; i < sizeof r / sizeof r[0]; i++) {
		r[i] = rec((uint32_t)i, 3u, i, 0);
	}
	g.cfg.level_arena_budget = floor_of_small();
	open_client();
	for (g_part = 0u; g_part < 4u && res == KPNP_OK; g_part++) { /* 100 entities in each of four parts */
		g_more = g_part < 3u;
		res = g_part == 0u ? send_snap(1u, 0u, r, 101u) : send_snap(1u, 0u, r + 1u + 100u * g_part, 100u);
	}
	g_part = 0u;
	g_more = false;
	CHECK_R(res, KPNP_E_NOMEM);
	TEST_CHECK(kpnp_endpump_closing(&g.c->conn));
	TEST_CHECK(closed_own_fault());
	close_client();
}

#define LATE_ENTITIES 100u /* entities of each snapshot that fills the pool */
#define LATE_ENTRIES 12000u /* the entries of the late table: 48,000 bytes of lengths */

/* Snapshot number with no base, LATE_ENTITIES entities in one part, each Count its own for the snapshot so that no
   row is shared with another snapshot; whether the client gave its snapshot event. */
static bool fill_snapshot(uint64_t number)
{
	static rec_in r[LATE_ENTITIES + 1u];
	size_t i;

	r[0] = rec(0u, 1u, 7u, 0);
	for (i = 1u; i <= LATE_ENTITIES; i++) {
		r[i] = rec((uint32_t)i, 3u, (number * 7u + i) % 250u, 0);
	}
	CHECK_R(send_snap(number, 0u, r, LATE_ENTITIES + 1u), KPNP_OK);
	return ch_drain(&g, KPNP_CEV_SNAPSHOT) == 1u;
}

/* kpnp/kpnp.h, kpnp_server_tables and the client's configuration: at the floor budget (max_table_bytes 65536,
   max_manifest 4096), once the snapshot pool is full (a snapshot is dropped for want of room), a table declared
   during play whose 4 bytes an entry fit in what max_table_bytes + max_manifest leaves beside the level's
   declarations is held: the client gives its event and stays connected. */
static void late_table_at_the_floor(void)
{
	kpnp_tabledef t;
	uint8_t body[64];
	size_t len = 0u;
	uint64_t n;
	size_t dropped = 0u;
	bool table = false;

	ch_config(&g);
	g.cfg.level_arena_budget =
	    (size_t)(g.lim.max_table_bytes + g.lim.max_manifest) + kpnp_endpump_arena_room(&g.lim, KPNP_ROOM_CLIENT);
	open_client();
	for (n = 1u; n <= 40u && dropped < 2u; n++) {
		dropped += fill_snapshot(n) ? 0u : 1u;
	}
	TEST_ASSERT_(dropped == 2u, "no snapshot dropped after %u", (unsigned)(n - 1u));
	TEST_ASSERT(!kpnp_endpump_closing(&g.c->conn));
	memset(&t, 0, sizeof t);
	t.size = (uint32_t)sizeof t;
	t.id = kpnp_table_id_of(7u);
	t.entries = LATE_ENTRIES;
	t.length = 8u;
	t.name.len = 8u;
	memcpy(t.name.text, "TST_late", 8u);
	TEST_ASSERT(kpnp_tabledef_write(&t, kpnp_mspan_of(body, sizeof body), &len) == KPNP_OK);
	CHECK_R(ch_send(&g, KPNP_MSG_TABLEDEF, body, len), KPNP_OK);
	while (ch_next(&g) == KPNP_OK) {
		table = table || (g.ev.kind == KPNP_CEV_TABLE && g.ev.u.table.id.v == 7u);
		TEST_CHECK_(g.ev.kind != KPNP_CEV_CLOSED, "closed: cause %u", (unsigned)g.ev.u.closed.cause);
	}
	TEST_CHECK(table);
	TEST_CHECK(!kpnp_endpump_closing(&g.c->conn));
	close_client();
}

/* Every allocation a level's first SNAP makes fails in turn: the snapshot is held, or the connection closes for this
   side's fault with KPNP_E_NOMEM; nothing leaks and nothing is misused. */
static void first_snap_allocation_sweep(void)
{
	size_t k;

	for (k = 1u; k < 64u; k++) {
		kpnp_result r;
		size_t calls;

		ch_config(&g);
		open_client();
		calls = ch_alloc()->calls;
		ch_alloc()->fail_at = calls + k;
		r = send_snap1(1u);
		if (ch_alloc()->calls < calls + k) {
			ch_alloc()->fail_at = 0u;
			CHECK_R(r, KPNP_OK); /* no allocation left to fail */
			TEST_CHECK(next_is(KPNP_CEV_SNAPSHOT));
			close_client();
			break;
		}
		TEST_CHECK_(r == KPNP_OK || r == KPNP_E_NOMEM, "fail at %u: %s", (unsigned)k, kpnp_result_name(r));
		TEST_CHECK(r == KPNP_OK || closed_own_fault());
		close_client();
	}
}

TEST_LIST = {
	{"snapshot_event_and_read", snapshot_event_and_read},
	{"read_refusals", read_refusals},
	{"read_cannot_hold_and_unbound", read_cannot_hold_and_unbound},
	{"read_window", read_window},
	{"entity_field_at_max_entities", entity_field_at_max_entities},
	{"read_without_player_row", read_without_player_row},
	{"read_player_of_an_unbound_class", read_player_of_an_unbound_class},
	{"two_snapshots_in_one_datagram", two_snapshots_in_one_datagram},
	{"acknowledging_input_once", acknowledging_input_once},
	{"acknowledging_input_after_buffer", acknowledging_input_after_buffer},
	{"floor_holds_a_snapshot", floor_holds_a_snapshot},
	{"floor_cannot_hold_a_second_chunk", floor_cannot_hold_a_second_chunk},
	{"acknowledgement_rides_the_command", acknowledgement_rides_the_command},
	{"acknowledgement_alone_when_no_command", acknowledgement_alone_when_no_command},
	{"acknowledgement_hold_edges", acknowledgement_hold_edges},
	{"acknowledgement_hold_ends_at_expected_command", acknowledgement_hold_ends_at_expected_command},
	{"acknowledgement_hold_room_values", acknowledgement_hold_room_values},
	{"acknowledgement_hold_cut_by_round_trip", acknowledgement_hold_cut_by_round_trip},
	{"acknowledgement_hold_room_at_long_round_trip", acknowledgement_hold_room_at_long_round_trip},
	{"acknowledgement_rides_commands_at_long_round_trip", acknowledgement_rides_commands_at_long_round_trip},
	{"acknowledgement_alone_less_as_the_least_rises", acknowledgement_alone_less_as_the_least_rises},
	{"acknowledgement_alone_at_a_short_round_trip", acknowledgement_alone_at_a_short_round_trip},
	{"acknowledgement_hold_dropped_by_close", acknowledgement_hold_dropped_by_close},
	{"acknowledgement_of_no_base_snapshot_at_once", acknowledgement_of_no_base_snapshot_at_once},
	{"acknowledgement_held_ends_at_no_base_want", acknowledgement_held_ends_at_no_base_want},
	{"held_acknowledgement_refused_leaves_no_past_wake", held_acknowledgement_refused_leaves_no_past_wake},
	{"acknowledgement_queued_within_25_ms", acknowledgement_queued_within_25_ms},
	{"acknowledgement_queued_when_credit_is_spent", acknowledgement_queued_when_credit_is_spent},
	{"first_snap_allocation_sweep", first_snap_allocation_sweep},
	{"late_table_at_the_floor", late_table_at_the_floor},
	{NULL, NULL}
};
