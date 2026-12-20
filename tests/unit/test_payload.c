/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.payload: the bodies of SNAP, EVENT, INPUT and CEVENT through kpnp/codec/payload.h (RFC 8.1, 8.4, 9.1, 9.5,
   10), over the classes of Appendix A.2. Each A.2 body is read with the walkers, written again with the body writer
   from what was read, and must come out as the same bytes. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_count.h"
#include "kpnp/codec/payload.h"
#include "kpnp_test_a2.h"
#include "kpnp_test_row.h"
#include "kpnp_test_arena.h"
#include "kpnp_test_result.h"

#define ARENA_BYTES 65536u
#define MAX_ENTITIES 2048u
#define ROW_FIELDS KPNP_A2_MAX_FIELDS
#define MAX_RECORDS 8u
#define BODY_MAX 256u

/* ---- the context: A.2's classes, and the base that a test holds in the fixture ---- */

static uint8_t g_block[ARENA_BYTES];
static kpnp_arena g_arena;
static kpnp_a2 g_a2;
static kpnp_rec_ctx g_ctx;
static uint64_t g_max_parts = 32u; /* the client's "max_parts" that read_snap gives kpnp_snap_begin */

static void setup(void)
{
	kpnp_arena_config cfg = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_block, sizeof g_block), NULL);

	kpnp_a2_init(&g_a2);
	kpnp_test_arena_start(&g_arena);
	TEST_ASSERT(kpnp_arena_init(&g_arena, &cfg) == KPNP_OK);
	TEST_ASSERT(kpnp_a2_compile(&g_a2, &g_arena) == KPNP_OK);
	g_max_parts = 32u;
	memset(&g_ctx, 0, sizeof g_ctx);
	g_ctx.size = (uint32_t)sizeof g_ctx;
	g_ctx.max_entities = MAX_ENTITIES;
	g_ctx.user = &g_a2;
	g_ctx.class_of = kpnp_a2_class_of;
	g_ctx.start_of = kpnp_a2_start_of;
	g_ctx.input_class = g_a2.cls[4];
}

static void teardown(void)
{
	kpnp_arena_release(&g_arena);
}

/* ---- A.2's bodies (the bytes of the test vectors) ---- */

static const uint8_t snap1[] = {0x01, 0x01, 0x00, 0x64, 0x01, 0x00, 0x7E, 0x04, 0xC0, 0x0C, 0x50, 0xC0, 0x01,
                                0x80, 0x80, 0x02, 0x5A, 0x02, 0x03, 0x00, 0x05, 0x86, 0x01, 0x03, 0x08, 0x1F,
                                0x04, 0xCE, 0x02, 0x02, 0x80, 0x19, 0xA0, 0x01, 0x02, 0x00, 0x00, 0xC0, 0x3F};
static const uint8_t snap2[] = {0x01, 0x02, 0x01, 0x69, 0x01, 0x01, 0x04, 0x10, 0x00,
                                0x05, 0x01, 0x07, 0xC6, 0x01, 0x02, 0x30, 0x03, 0x01};
static const uint8_t snap3_p0[] = {0x01, 0x03, 0x01, 0x6E, 0x00, 0x02, 0x00, 0x00, 0x09, 0x20, 0x80, 0x01};
static const uint8_t snap3_p1[] = {0x01, 0x03, 0x01, 0x6E, 0x03, 0x14, 0x46, 0x02, 0x10, 0x01};
static const uint8_t event2[] = {0x01, 0x6E, 0x03, 0x1C, 0x01, 0x05, 0x02, 0x03, 0x3E, 0x0C, 0x02, 0x01, 0x01, 0xCB, 0x01};
static const uint8_t input3[] = {0x01, 0x03, 0x0C, 0x03, 0x2C, 0x32, 0x01, 0xC8, 0x01, 0x10, 0x80, 0x01, 0x18, 0x00, 0x80, 0x01};
static const uint8_t input_ack[] = {0x01, 0x03, 0x0C, 0x00};
static const uint8_t cevent1[] = {0x01, 0x00, 0x05, 0x0C, 0x03, 0x02, 0x6F, 0x6B};

#define SPAN(a) kpnp_span_of((a), sizeof(a))

/* ---- what a body holds, read and written ---- */

typedef struct drec {
	kpnp_record rec;
	kpnp_wval row[ROW_FIELDS];
} drec;

typedef struct dbody {
	kpnp_snap_head snap;
	kpnp_event_head event;
	kpnp_input_head input;
	kpnp_cevent_head cevent;
	drec player;
	size_t n;
	drec rec[MAX_RECORDS];
} dbody;

/* One record read by next into d->rec[d->n] (full width scratch row, first fields kept); the previous command's row
   is the scratch row as the walker left it. */
typedef kpnp_result (*next_fn)(kpnp_body_iter *, const kpnp_rec_ctx *, kpnp_record *, kpnp_wval *);

static kpnp_result read_records(kpnp_body_iter *it, next_fn next, dbody *d)
{
	static kpnp_wval scratch[KPNP_CLASS_MAX_FIELDS];
	kpnp_result res;

	memset(scratch, 0, sizeof scratch);
	for (d->n = 0u; d->n < MAX_RECORDS; d->n++) {
		drec *r = &d->rec[d->n];

		memset(r, 0, sizeof *r);
		r->rec.size = (uint32_t)sizeof r->rec;
		res = next(it, &g_ctx, &r->rec, scratch);
		if (res != KPNP_OK) {
			return res == KPNP_EMPTY ? KPNP_OK : res;
		}
		memcpy(r->row, scratch, sizeof r->row);
	}
	return KPNP_E_LIMIT;
}

static kpnp_result read_snap(kpnp_span body, dbody *d)
{
	static kpnp_wval scratch[KPNP_CLASS_MAX_FIELDS];
	kpnp_body_iter it;
	kpnp_result res;

	memset(d, 0, sizeof *d);
	d->snap.size = (uint32_t)sizeof d->snap;
	it.size = (uint32_t)sizeof it;
	it.pad = 0u;
	res = kpnp_snap_begin(&it, &d->snap, body, g_max_parts);
	if (res == KPNP_OK && (d->snap.pf >> 1) == 0u) {
		d->player.rec.size = (uint32_t)sizeof d->player.rec;
		res = kpnp_snap_player(&it, &g_ctx, &d->snap, &d->player.rec, scratch);
		memcpy(d->player.row, scratch, sizeof d->player.row);
	}
	return res == KPNP_OK ? read_records(&it, kpnp_snap_next, d) : res;
}

/* The row a record starts from, as the context holds it. */
static const kpnp_wval *start_of(const drec *r, const kpnp_wval *previous)
{
	const kpnp_wval *row = NULL;

	TEST_ASSERT(kpnp_record_start_row(&g_ctx, &r->rec, previous, &row) == KPNP_OK);
	return row;
}

static const kpnp_class *class_of_rec(const drec *r)
{
	return r->rec.class_id.v == 0u ? NULL : kpnp_a2_class_of(&g_a2, r->rec.class_id);
}

/* Writes the snapshot that d holds, as a server does: the head with the last-part bit left for kpnp_snap_mark_last. */
static kpnp_result write_snap(const dbody *d, uint8_t *out, size_t *len)
{
	kpnp_body_writer w;
	kpnp_snap_head h = d->snap;
	size_t i;
	kpnp_result res;

	w.size = (uint32_t)sizeof w;
	CHECK_R(kpnp_body_writer_init(&w, kpnp_mspan_of(out, BODY_MAX)), KPNP_OK);
	h.pf &= ~UINT64_C(1);
	res = kpnp_snap_write_head(&w, &h);
	if (res == KPNP_OK && (h.pf >> 1) == 0u) {
		res = kpnp_snap_write_player(&w, &d->player.rec, class_of_rec(&d->player), start_of(&d->player, NULL),
		                             d->player.row);
		if (res == KPNP_OK) {
			res = kpnp_snap_write_vis(&w, d->snap.vis);
		}
	}
	for (i = 0u; res == KPNP_OK && i < d->n; i++) {
		res = kpnp_body_write_record(&w, &d->rec[i].rec, class_of_rec(&d->rec[i]), start_of(&d->rec[i], NULL),
		                             d->rec[i].row);
	}
	if (res == KPNP_OK && (d->snap.pf & 1u) != 0u) {
		res = kpnp_snap_mark_last(&w);
	}
	*len = w.len;
	return res;
}

/* The base after the snapshot d: the player record and every entity record applied (a removal deletes). */
static void hold_record(const drec *r, uint32_t entity)
{
	uint64_t values[ROW_FIELDS];
	size_t i;

	for (i = 0u; i < ROW_FIELDS; i++) {
		values[i] = r->row[i].v;
	}
	kpnp_a2_hold(&g_a2, entity, r->rec.class_id.v, ROW_FIELDS, values);
}

static void apply(const dbody *d)
{
	size_t i;

	if ((d->snap.pf >> 1) == 0u) {
		hold_record(&d->player, 0u);
	}
	for (i = 0u; i < d->n; i++) {
		if ((d->rec[i].rec.head.w[0] & 1u) != 0u) {
			kpnp_a2_drop(&g_a2, d->rec[i].rec.entity.v);
		} else {
			hold_record(&d->rec[i], d->rec[i].rec.entity.v);
		}
	}
}

/* A snapshot is read, checked by the caller, written again and compared with its bytes. */
static void same_bytes_snap(const dbody *d, const uint8_t *want, size_t n)
{
	uint8_t out[BODY_MAX];
	size_t len = 0u;

	CHECK_R(write_snap(d, out, &len), KPNP_OK);
	TEST_CHECK(len == n && memcmp(out, want, n) == 0);
}

/* ---- SNAP ---- */

/* A snapshot is read, written again as the same bytes, and (when it is the last part) taken as the base. */
static void take(const uint8_t *body, size_t n, dbody *d)
{
	CHECK_R(read_snap(kpnp_span_of(body, n), d), KPNP_OK);
	same_bytes_snap(d, body, n);
	if ((d->snap.pf & 1u) != 0u) {
		apply(d);
	}
}

static void check_head(const dbody *d, uint64_t number, uint64_t base, uint64_t tick, uint64_t pf, uint64_t input)
{
	TEST_CHECK(d->snap.level.v == 1u && d->snap.number.v == number && d->snap.base_back.v == base);
	TEST_CHECK(d->snap.tick.v == tick && d->snap.pf == pf && d->snap.input.v == input);
}

/* The row of a record holds these values in its first fields. */
static bool row_is(const drec *r, size_t n, const uint64_t *want)
{
	size_t i;

	for (i = 0u; i < n; i++) {
		if (r->row[i].v != want[i]) {
			return false;
		}
	}
	return true;
}

/* snapshot 1: no base; the player record from zero, entity 5 from its baseline, entity 9 from zero */
static void test_a2_snap1(void)
{
	static const uint64_t player[] = {800u, 40u, 96u, 16384u, 90u};
	static const uint64_t ent5[] = {804u, 40u, 96u, 0u, 1u, 31u};
	static const uint64_t ent9[] = {1600u, 80u, 0u, 0u, 2u, 0u, 0x3FC00000u};
	dbody d;

	setup();
	take(snap1, sizeof snap1, &d);
	check_head(&d, 1u, 0u, 100u, 1u, 0u);
	TEST_CHECK(d.snap.vis.n == 2u && d.snap.vis.p[0] == 0x03u && d.snap.vis.p[1] == 0x00u);
	TEST_CHECK(d.player.rec.class_id.v == 2u && d.player.rec.ref == 4u && d.player.rec.start == KPNP_START_ZERO);
	TEST_CHECK(row_is(&d.player, COUNT_OF(player), player));
	TEST_CHECK(d.n == 2u);
	TEST_CHECK(d.rec[0].rec.step == 5u && d.rec[0].rec.entity.v == 5u && d.rec[0].rec.start == KPNP_START_BASELINE);
	TEST_CHECK(row_is(&d.rec[0], COUNT_OF(ent5), ent5));
	TEST_CHECK(d.rec[1].rec.step == 4u && d.rec[1].rec.entity.v == 9u && d.rec[1].rec.start == KPNP_START_ZERO);
	TEST_CHECK(row_is(&d.rec[1], COUNT_OF(ent9), ent9));
	teardown();
}

/* snapshot 2 on snapshot 1 (base 1): the player's origin.x, no vis, entity 5 removed, entity 12 created */
static void test_a2_snap2(void)
{
	static const uint64_t ent12[] = {24u, 0u, 0u, 0u, 3u, 1u};
	dbody d;

	setup();
	take(snap1, sizeof snap1, &d);
	take(snap2, sizeof snap2, &d);
	check_head(&d, 2u, 1u, 105u, 1u, 1u);
	TEST_CHECK(d.snap.vis.n == 0u);
	TEST_CHECK(d.player.rec.start == KPNP_START_BASE && d.player.row[0].v == 808u && d.player.row[1].v == 40u);
	TEST_CHECK(d.n == 2u && d.rec[0].rec.entity.v == 5u && d.rec[0].rec.head.w[0] == 1u);
	TEST_CHECK(d.rec[1].rec.step == 7u && d.rec[1].rec.entity.v == 12u && row_is(&d.rec[1], COUNT_OF(ent12), ent12));
	TEST_CHECK(kpnp_a2_base_row(&g_a2, 5u) == NULL && kpnp_a2_base_row(&g_a2, 9u) != NULL &&
	            kpnp_a2_base_row(&g_a2, 12u) != NULL);
	teardown();
}

/* snapshot 3 on snapshot 2, in two parts: part 0 has the input, the player and vis; part 1 only entities */
static void test_a2_snap3(void)
{
	dbody d;

	setup();
	take(snap1, sizeof snap1, &d);
	take(snap2, sizeof snap2, &d);
	take(snap3_p0, sizeof snap3_p0, &d);
	check_head(&d, 3u, 1u, 110u, 0u, 2u);
	TEST_CHECK(d.snap.vis.n == 0u && d.player.rec.head.w[0] == 0u && d.player.row[0].v == 808u);
	TEST_CHECK(d.n == 1u && d.rec[0].rec.entity.v == 9u && d.rec[0].row[3].v == 64u && d.rec[0].row[0].v == 1600u);
	take(snap3_p1, sizeof snap3_p1, &d);
	check_head(&d, 3u, 1u, 110u, 3u, 0u);
	TEST_CHECK(d.snap.vis.n == 0u && d.n == 1u && d.rec[0].rec.step == 20u && d.rec[0].rec.entity.v == 20u);
	TEST_CHECK(d.rec[0].row[0].v == 8u && d.rec[0].row[4].v == 1u);
	teardown();
}

/* 8.1, REQ-SNAP-001: a SNAP numbered 0 is a protocol error. */
static void test_snap_zero(void)
{
	static const uint8_t zero[] = {0x01, 0x00, 0x00, 0x64, 0x01};
	kpnp_body_iter it;
	kpnp_snap_head h;

	setup();
	it.size = (uint32_t)sizeof it;
	it.pad = 0u;
	h.size = (uint32_t)sizeof h;
	CHECK_R(kpnp_snap_begin(&it, &h, SPAN(zero), g_max_parts), KPNP_E_RANGE);
	teardown();
}

/* 6.2, 8.3: the number and the base are read first, whatever follows them. */
static void test_snap_base_read_first(void)
{
	static const uint8_t cut[] = {0x01, 0x01, 0x01};
	static const uint8_t zero[] = {0x01, 0x00, 0x00};
	static const uint8_t short_body[] = {0x01, 0x02};
	kpnp_snap_num number;
	kpnp_snap_num base_back;

	CHECK_R(kpnp_snap_base(SPAN(cut), &number, &base_back), KPNP_OK);
	TEST_CHECK(number.v == 1u && base_back.v == 1u);
	CHECK_R(kpnp_snap_base(SPAN(zero), &number, &base_back), KPNP_E_RANGE);
	CHECK_R(kpnp_snap_base(SPAN(short_body), &number, &base_back), KPNP_E_SHORT);
	CHECK_R(kpnp_snap_base(SPAN(cut), NULL, &base_back), KPNP_E_INVALID);
	CHECK_R(kpnp_snap_base(SPAN(cut), &number, NULL), KPNP_E_INVALID);
}

/* 7.6, 8.4 ("A client MUST treat a server that passes a stated limit as a protocol error", "The server MUST NOT
   send more parts than the client's max_parts"): the parts run from 0 to max_parts - 1. */
static void test_snap_part_limit(void)
{
	static const uint8_t part31[] = {0x01, 0x03, 0x00, 0x6E, 0x3F, 0x14, 0x46, 0x02, 0x10, 0x01};
	static const uint8_t part32[] = {0x01, 0x03, 0x00, 0x6E, 0x41, 0x14, 0x46, 0x02, 0x10, 0x01};
	static const uint8_t part32_empty[] = {0x01, 0x03, 0x00, 0x6E, 0x41};
	dbody d;

	setup();
	CHECK_R(read_snap(SPAN(part31), &d), KPNP_OK);
	TEST_CHECK(d.n == 1u && d.rec[0].rec.entity.v == 20u);
	CHECK_R(read_snap(SPAN(part32), &d), KPNP_E_RANGE);
	CHECK_R(read_snap(SPAN(part32_empty), &d), KPNP_E_RANGE);
	g_max_parts = 33u;
	CHECK_R(read_snap(SPAN(part32), &d), KPNP_OK);
	g_max_parts = 2u;
	CHECK_R(read_snap(SPAN(snap3_p1), &d), KPNP_OK);
	CHECK_R(read_snap(SPAN(part31), &d), KPNP_E_RANGE);
	g_max_parts = 1u;
	CHECK_R(read_snap(SPAN(snap3_p1), &d), KPNP_E_RANGE);
	g_max_parts = 0u;
	CHECK_R(read_snap(SPAN(part31), &d), KPNP_E_INVALID);
	g_max_parts = KPNP_MAX_PARTS_MAX + 1u;
	CHECK_R(read_snap(SPAN(part31), &d), KPNP_E_INVALID);
	teardown();
}

/* 8.2: "a player record without head bit 1 in a snapshot with no base" is a protocol error; the same bytes against a
   base are read (the context's start_of holds a player record for the base). */
static void test_snap_player_without_ref_needs_a_base(void)
{
	static const uint8_t no_base[] = {0x01, 0x02, 0x00, 0x69, 0x01, 0x01, 0x04, 0x10, 0x00};
	static const uint8_t with_base[] = {0x01, 0x02, 0x01, 0x69, 0x01, 0x01, 0x04, 0x10, 0x00};
	dbody d;

	setup();
	take(snap1, sizeof snap1, &d);
	CHECK_R(read_snap(SPAN(with_base), &d), KPNP_OK);
	CHECK_R(read_snap(SPAN(no_base), &d), KPNP_E_RANGE);
	teardown();
}

/* 8.2, REQ-FRAME-008: a body cut at every byte is a whole body or cut short; never another body. */
static void test_snap_cut_at_every_byte(void)
{
	/* the lengths at which snapshot 1 ends between two records */
	static const size_t whole[] = {20u, 26u, 39u};
	size_t n;
	dbody d;

	setup();
	for (n = 0u; n <= sizeof snap1; n++) {
		kpnp_result res = read_snap(kpnp_span_of(snap1, n), &d);
		bool boundary = false;
		size_t k;

		for (k = 0u; k < COUNT_OF(whole); k++) {
			boundary = boundary || n == whole[k];
		}
		TEST_CHECK_(res == (boundary ? KPNP_OK : KPNP_E_SHORT), "a cut at %u gave %s", (unsigned)n,
		            kpnp_result_name(res));
	}
	teardown();
}

/* 8.2: what the reader refuses in a record of a later part: a removal of an entity the base lacks, a step of zero,
   a class that is not declared, an entity at the client's limit. */
static void test_snap_refusals(void)
{
	static const uint8_t no_base_removal[] = {0x01, 0x02, 0x01, 0x69, 0x03, 0x05, 0x01};
	static const uint8_t step_zero[] = {0x01, 0x01, 0x00, 0x64, 0x03, 0x00, 0x02, 0x02};
	static const uint8_t no_class[] = {0x01, 0x01, 0x00, 0x64, 0x03, 0x05, 0x02, 0x7E};
	static const uint8_t too_high[] = {0x01, 0x01, 0x00, 0x64, 0x03, 0x80, 0x10, 0x02, 0x02};
	dbody d;

	setup();
	CHECK_R(read_snap(SPAN(no_base_removal), &d), KPNP_E_RANGE); /* the base holds no entity 5 */
	CHECK_R(read_snap(SPAN(step_zero), &d), KPNP_E_RANGE);
	CHECK_R(read_snap(SPAN(no_class), &d), KPNP_E_RANGE);
	CHECK_R(read_snap(SPAN(too_high), &d), KPNP_E_RANGE); /* entity 2048 */
	teardown();
}

/* The serial of each body is read first (6.5): the rest is the body after it. */
static void test_serial_of_each(void)
{
	static const struct {
		const uint8_t *p;
		size_t n;
	} bodies[] = {{snap1, sizeof snap1},   {snap2, sizeof snap2},   {snap3_p0, sizeof snap3_p0},
	              {snap3_p1, sizeof snap3_p1}, {event2, sizeof event2}, {input3, sizeof input3},
	              {input_ack, sizeof input_ack}, {cevent1, sizeof cevent1}};
	size_t i;

	for (i = 0u; i < COUNT_OF(bodies); i++) {
		kpnp_level_serial level;
		kpnp_span rest;

		CHECK_R(kpnp_serial_body_read(kpnp_span_of(bodies[i].p, bodies[i].n), &level, &rest), KPNP_OK);
		TEST_CHECK(level.v == 1u && rest.n == bodies[i].n - 1u && rest.p == bodies[i].p + 1);
	}
}

/* ---- EVENT ---- */

static void test_a2_event(void)
{
	kpnp_body_iter it;
	kpnp_event_head h;
	dbody d;
	kpnp_body_writer w;
	uint8_t out[BODY_MAX];

	setup();
	it.size = (uint32_t)sizeof it;
	it.pad = 0u;
	h.size = (uint32_t)sizeof h;
	CHECK_R(kpnp_event_begin(&it, &h, SPAN(event2)), KPNP_OK);
	TEST_CHECK(h.level.v == 1u && h.tick.v == 110u);
	CHECK_R(read_records(&it, kpnp_event_next, &d), KPNP_OK);
	TEST_CHECK(d.n == 2u);
	/* the first record: index 1, entity 5, channel 2, and the defaults of volume (255) and attenuation (64) */
	TEST_CHECK(d.rec[0].rec.class_id.v == 3u && d.rec[0].rec.start == KPNP_START_DEFAULT);
	TEST_CHECK(d.rec[0].row[0].v == 1u && d.rec[0].row[1].v == 5u && d.rec[0].row[2].v == 2u);
	TEST_CHECK(d.rec[0].row[3].v == 255u && d.rec[0].row[4].v == 64u);
	/* the second: "cmd" 12 and a volume of 153 */
	TEST_CHECK((d.rec[1].rec.head.w[0] & 2u) != 0u && d.rec[1].rec.ref == 12u);
	TEST_CHECK(d.rec[1].row[0].v == 2u && d.rec[1].row[3].v == 153u);
	w.size = (uint32_t)sizeof w;
	CHECK_R(kpnp_body_writer_init(&w, kpnp_mspan_of(out, sizeof out)), KPNP_OK);
	CHECK_R(kpnp_event_write_head(&w, &h), KPNP_OK);
	CHECK_R(kpnp_body_write_record(&w, &d.rec[0].rec, g_a2.cls[3], NULL, d.rec[0].row), KPNP_OK);
	CHECK_R(kpnp_body_write_record(&w, &d.rec[1].rec, g_a2.cls[3], NULL, d.rec[1].row), KPNP_OK);
	TEST_CHECK(w.len == sizeof event2 && memcmp(out, event2, w.len) == 0);
	teardown();
}

/* REQ-EVENT-007: a body with no record is valid. */
static void test_event_no_record(void)
{
	static const uint8_t none[] = {0x01, 0x6E};
	kpnp_body_iter it;
	kpnp_event_head h;
	dbody d;
	kpnp_body_writer w;
	uint8_t out[BODY_MAX];

	setup();
	it.size = (uint32_t)sizeof it;
	it.pad = 0u;
	h.size = (uint32_t)sizeof h;
	CHECK_R(kpnp_event_begin(&it, &h, SPAN(none)), KPNP_OK);
	CHECK_R(read_records(&it, kpnp_event_next, &d), KPNP_OK);
	TEST_CHECK(d.n == 0u);
	w.size = (uint32_t)sizeof w;
	CHECK_R(kpnp_body_writer_init(&w, kpnp_mspan_of(out, sizeof out)), KPNP_OK);
	CHECK_R(kpnp_event_write_head(&w, &h), KPNP_OK);
	TEST_CHECK(w.len == sizeof none && memcmp(out, none, w.len) == 0);
	CHECK_R(kpnp_event_begin(&it, &h, kpnp_span_of(none, 1u)), KPNP_E_SHORT);
	teardown();
}

/* 9.5, REQ-CEVENT-011: a CEVENT body with no record is valid and has no effect; it reads as an empty list, as an EVENT
   does (9.1). */
static void test_cevent_no_record(void)
{
	static const uint8_t none[] = {0x01, 0x05};
	kpnp_body_iter it;
	kpnp_cevent_head h;
	dbody d;

	setup();
	it.size = (uint32_t)sizeof it;
	it.pad = 0u;
	h.size = (uint32_t)sizeof h;
	CHECK_R(kpnp_cevent_begin(&it, &h, SPAN(none)), KPNP_OK);
	CHECK_R(read_records(&it, kpnp_cevent_next, &d), KPNP_OK);
	TEST_CHECK(d.n == 0u && h.after.v == 5u);
	teardown();
}

/* ---- INPUT ---- */

static void begin_input(kpnp_body_iter *it, kpnp_input_head *h, kpnp_span body, kpnp_result want)
{
	it->size = (uint32_t)sizeof *it;
	it->pad = 0u;
	h->size = (uint32_t)sizeof *h;
	CHECK_R(kpnp_input_begin(it, h, body), want);
}

static void test_a2_input(void)
{
	kpnp_body_iter it;
	kpnp_input_head h;
	dbody d;
	kpnp_body_writer w;
	uint8_t out[BODY_MAX];
	size_t i;

	setup();
	begin_input(&it, &h, SPAN(input3), KPNP_OK);
	TEST_CHECK(h.level.v == 1u && h.snap.v == 3u && h.newest.v == 12u && h.count == 3u);
	CHECK_R(read_records(&it, kpnp_input_next, &d), KPNP_OK);
	TEST_CHECK(d.n == 3u);
	TEST_CHECK(d.rec[0].rec.start == KPNP_START_ZERO && d.rec[1].rec.start == KPNP_START_PREVIOUS);
	TEST_CHECK(d.rec[0].row[0].v == 50u && d.rec[0].row[1].v == 1u && d.rec[0].row[3].v == 100u);
	/* the second command is the first with angles.y turned by 64, the third turns it again and releases the button */
	TEST_CHECK(d.rec[1].row[0].v == 50u && d.rec[1].row[2].v == 64u && d.rec[1].row[3].v == 100u);
	TEST_CHECK(d.rec[2].row[1].v == 0u && d.rec[2].row[2].v == 128u && d.rec[2].row[0].v == 50u);
	w.size = (uint32_t)sizeof w;
	CHECK_R(kpnp_body_writer_init(&w, kpnp_mspan_of(out, sizeof out)), KPNP_OK);
	CHECK_R(kpnp_input_write_head(&w, &h), KPNP_OK);
	for (i = 0u; i < d.n; i++) {
		CHECK_R(kpnp_body_write_record(&w, &d.rec[i].rec, g_a2.cls[4], i == 0u ? NULL : d.rec[i - 1u].row,
		                               d.rec[i].row),
		        KPNP_OK);
	}
	TEST_CHECK(w.len == sizeof input3 && memcmp(out, input3, w.len) == 0);
	teardown();
}

/* 7.3 encoding 3 "accepts any value": angles.y sent as +70000 (16 bits) reads as the angle 4464, and the wire's own
   value, which a reader that is given room for it reports, is the +70000. */
static void test_input_wire_value(void)
{
	static const uint8_t body[] = {0x01, 0x03, 0x0C, 0x01, 0x10, 0xE0, 0xC5, 0x08};
	kpnp_body_iter it;
	kpnp_input_head h;
	kpnp_record rec;
	kpnp_wval wire[KPNP_CLASS_MAX_FIELDS];
	kpnp_wval row[KPNP_CLASS_MAX_FIELDS];

	setup();
	begin_input(&it, &h, SPAN(body), KPNP_OK);
	memset(wire, 0, sizeof wire);
	memset(row, 0, sizeof row);
	memset(&rec, 0, sizeof rec);
	rec.size = (uint32_t)sizeof rec;
	rec.wire = wire;
	rec.wire_len = 1u;
	CHECK_R(kpnp_input_next(&it, &g_ctx, &rec, row), KPNP_E_INVALID);
	begin_input(&it, &h, SPAN(body), KPNP_OK);
	rec.wire_len = COUNT_OF(wire);
	CHECK_R(kpnp_input_next(&it, &g_ctx, &rec, row), KPNP_OK);
	TEST_CHECK(row[2].v == 4464u && wire[2].v == 70000u);
	CHECK_R(kpnp_input_next(&it, &g_ctx, &rec, row), KPNP_EMPTY);
	teardown();
}

static void test_input_acknowledge_only(void)
{
	kpnp_body_iter it;
	kpnp_input_head h;
	dbody d;

	setup();
	begin_input(&it, &h, SPAN(input_ack), KPNP_OK);
	TEST_CHECK(h.count == 0u);
	CHECK_R(read_records(&it, kpnp_input_next, &d), KPNP_OK);
	TEST_CHECK(d.n == 0u);
	teardown();
}

/* REQ-INPUT-009, -010, -012: a count over 32 or over newest, and bytes after the last command. */
static void test_input_refusals(void)
{
	static const uint8_t count33[] = {0x01, 0x00, 0x28, 0x21, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	                                  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	                                  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
	static const uint8_t count32[] = {0x01, 0x00, 0x28, 0x20};
	static const uint8_t over_newest[] = {0x01, 0x00, 0x01, 0x02, 0x04, 0x01, 0x04, 0x02};
	static const uint8_t trailing[] = {0x01, 0x00, 0x01, 0x01, 0x04, 0x03, 0x7F};
	static const uint8_t ack_trailing[] = {0x01, 0x00, 0x01, 0x00, 0x7F};
	static const uint8_t missing[] = {0x01, 0x00, 0x02, 0x02, 0x04, 0x03};
	kpnp_body_iter it;
	kpnp_input_head h;
	dbody d;

	setup();
	begin_input(&it, &h, SPAN(count33), KPNP_E_RANGE);
	begin_input(&it, &h, SPAN(over_newest), KPNP_E_RANGE);
	/* 32 is the most */
	begin_input(&it, &h, SPAN(count32), KPNP_OK);
	CHECK_R(read_records(&it, kpnp_input_next, &d), KPNP_E_SHORT);
	/* a byte after the last command */
	begin_input(&it, &h, SPAN(trailing), KPNP_OK);
	CHECK_R(read_records(&it, kpnp_input_next, &d), KPNP_E_TRAILING);
	TEST_CHECK(d.n == 1u);
	begin_input(&it, &h, SPAN(ack_trailing), KPNP_OK);
	CHECK_R(read_records(&it, kpnp_input_next, &d), KPNP_E_TRAILING);
	/* fewer commands than the count says */
	begin_input(&it, &h, SPAN(missing), KPNP_OK);
	CHECK_R(read_records(&it, kpnp_input_next, &d), KPNP_E_SHORT);
	/* the head is cut */
	begin_input(&it, &h, kpnp_span_of(input3, 3u), KPNP_E_SHORT);
	teardown();
}

/* 10: with no input class declared a command cannot be read. A server ignores the commands of an INPUT that arrives
   before ENTER, but still reads and checks them, so the read is refused here and the caller drops the INPUT. */
static void test_input_without_class(void)
{
	kpnp_body_iter it;
	kpnp_input_head h;
	dbody d;

	setup();
	g_ctx.input_class = NULL;
	begin_input(&it, &h, SPAN(input3), KPNP_OK);
	CHECK_R(read_records(&it, kpnp_input_next, &d), KPNP_E_RANGE);
	teardown();
}

/* ---- CEVENT ---- */

static void test_a2_cevent(void)
{
	kpnp_body_iter it;
	kpnp_cevent_head h;
	dbody d;
	kpnp_body_writer w;
	uint8_t out[BODY_MAX];

	setup();
	it.size = (uint32_t)sizeof it;
	it.pad = 0u;
	h.size = (uint32_t)sizeof h;
	CHECK_R(kpnp_cevent_begin(&it, &h, SPAN(cevent1)), KPNP_OK);
	TEST_CHECK(h.level.v == 1u && h.after.v == 0u);
	CHECK_R(read_records(&it, kpnp_cevent_next, &d), KPNP_OK);
	TEST_CHECK(d.n == 1u && d.rec[0].rec.class_id.v == 5u && d.rec[0].rec.start == KPNP_START_ZERO);
	TEST_CHECK(d.rec[0].row[0].v == 3u && d.rec[0].row[1].bytes.n == 2u && d.rec[0].row[1].bytes.p[0] == 0x6Fu);
	w.size = (uint32_t)sizeof w;
	CHECK_R(kpnp_body_writer_init(&w, kpnp_mspan_of(out, sizeof out)), KPNP_OK);
	CHECK_R(kpnp_cevent_write_head(&w, &h), KPNP_OK);
	CHECK_R(kpnp_body_write_record(&w, &d.rec[0].rec, g_a2.cls[5], NULL, d.rec[0].row), KPNP_OK);
	TEST_CHECK(w.len == sizeof cevent1 && memcmp(out, cevent1, w.len) == 0);
	teardown();
}

/* ---- the writer ---- */

/* 8.4: kpnp_snap_mark_last sets the low bit of "pf" and keeps its length. */
static void test_mark_last(void)
{
	static const uint64_t pfs[] = {0u, 2u, 126u, 128u, 300u};
	uint8_t out[BODY_MAX];
	kpnp_body_writer w;
	kpnp_snap_head h;
	size_t i;

	memset(&h, 0, sizeof h);
	h.size = (uint32_t)sizeof h;
	h.number = kpnp_snap_num_of(1u);
	w.size = (uint32_t)sizeof w;
	CHECK_R(kpnp_body_writer_init(&w, kpnp_mspan_of(out, sizeof out)), KPNP_OK);
	CHECK_R(kpnp_snap_mark_last(&w), KPNP_E_INVALID); /* no head yet */
	for (i = 0u; i < COUNT_OF(pfs); i++) {
		size_t before;

		CHECK_R(kpnp_body_writer_init(&w, kpnp_mspan_of(out, sizeof out)), KPNP_OK);
		h.pf = pfs[i];
		CHECK_R(kpnp_snap_write_head(&w, &h), KPNP_OK);
		before = w.len;
		CHECK_R(kpnp_snap_mark_last(&w), KPNP_OK);
		TEST_CHECK(w.len == before);
		/* the bytes read back as the same part with the last-part bit set */
		{
			kpnp_body_iter it;
			kpnp_snap_head back;

			it.size = (uint32_t)sizeof it;
			it.pad = 0u;
			back.size = (uint32_t)sizeof back;
			CHECK_R(kpnp_snap_begin(&it, &back, kpnp_span_of(out, w.len), KPNP_MAX_PARTS_MAX), KPNP_OK);
			TEST_CHECK(back.pf == (pfs[i] | 1u));
		}
	}
}

/* ---- writers: a refusal leaves the body writer as it was ---- */

/* The records the writers are given: a player record from zero (class 2), an entity record 5 from zero (class 1), an
   event (class 3), a client event (class 5) and a command (class 4), each with head bit 1 or no field. */
typedef struct wrec {
	kpnp_record rec;
	const kpnp_class *cls;
} wrec;

static wrec make_rec(uint32_t shape, uint64_t head0, uint64_t ref, uint32_t entity, uint32_t cls)
{
	wrec r;

	memset(&r, 0, sizeof r);
	r.rec.size = (uint32_t)sizeof r.rec;
	r.rec.shape = shape;
	r.rec.head.w[0] = head0;
	r.rec.ref = ref;
	r.rec.entity = kpnp_entity_of(entity);
	r.rec.start = shape == KPNP_SHAPE_COMMAND ? KPNP_START_ZERO : 0u;
	r.cls = g_a2.cls[cls];
	return r;
}

static kpnp_wval g_zero_row[KPNP_CLASS_MAX_FIELDS];

static void start_body(kpnp_body_writer *w, uint8_t *out)
{
	w->size = (uint32_t)sizeof *w;
	CHECK_R(kpnp_body_writer_init(w, kpnp_mspan_of(out, BODY_MAX)), KPNP_OK);
}

static void put_snap_head(kpnp_body_writer *w, uint64_t pf)
{
	kpnp_snap_head h;

	memset(&h, 0, sizeof h);
	h.size = (uint32_t)sizeof h;
	h.number = kpnp_snap_num_of(1u);
	h.pf = pf;
	CHECK_R(kpnp_snap_write_head(w, &h), KPNP_OK);
}

static void put_input_head(kpnp_body_writer *w, uint64_t newest, uint64_t count, kpnp_result want)
{
	kpnp_input_head h;

	memset(&h, 0, sizeof h);
	h.size = (uint32_t)sizeof h;
	h.newest = kpnp_cmd_num_of(newest);
	h.count = count;
	CHECK_R(kpnp_input_write_head(w, &h), want);
}

/* What each writer is asked to do, after what it needs before it (a head). */
typedef void (*prepare_fn)(kpnp_body_writer *w);
typedef kpnp_result (*op_fn)(kpnp_body_writer *w);

static void prep_none(kpnp_body_writer *w)
{
	(void)w;
}

static void prep_snap0(kpnp_body_writer *w)
{
	put_snap_head(w, 0u);
}

static void prep_snap1(kpnp_body_writer *w)
{
	put_snap_head(w, 1u);
}

static void prep_snap_part1(kpnp_body_writer *w)
{
	put_snap_head(w, 3u);
}

static void prep_input1(kpnp_body_writer *w)
{
	put_input_head(w, 1u, 1u, KPNP_OK);
}

static void prep_event(kpnp_body_writer *w)
{
	kpnp_event_head h;

	memset(&h, 0, sizeof h);
	h.size = (uint32_t)sizeof h;
	CHECK_R(kpnp_event_write_head(w, &h), KPNP_OK);
}

static void prep_cevent(kpnp_body_writer *w)
{
	kpnp_cevent_head h;

	memset(&h, 0, sizeof h);
	h.size = (uint32_t)sizeof h;
	CHECK_R(kpnp_cevent_write_head(w, &h), KPNP_OK);
}

static kpnp_result op_snap_head(kpnp_body_writer *w)
{
	kpnp_snap_head h;

	memset(&h, 0, sizeof h);
	h.size = (uint32_t)sizeof h;
	h.number = kpnp_snap_num_of(300u);
	h.pf = 0u;
	return kpnp_snap_write_head(w, &h);
}

static kpnp_result op_event_head(kpnp_body_writer *w)
{
	kpnp_event_head h;

	memset(&h, 0, sizeof h);
	h.size = (uint32_t)sizeof h;
	h.tick = kpnp_tick_of(300u);
	return kpnp_event_write_head(w, &h);
}

static kpnp_result op_input_head(kpnp_body_writer *w)
{
	kpnp_input_head h;

	memset(&h, 0, sizeof h);
	h.size = (uint32_t)sizeof h;
	h.newest = kpnp_cmd_num_of(300u);
	h.count = 2u;
	return kpnp_input_write_head(w, &h);
}

static kpnp_result op_cevent_head(kpnp_body_writer *w)
{
	kpnp_cevent_head h;

	memset(&h, 0, sizeof h);
	h.size = (uint32_t)sizeof h;
	h.after = kpnp_cmd_num_of(300u);
	return kpnp_cevent_write_head(w, &h);
}

static kpnp_result op_vis(kpnp_body_writer *w)
{
	static const uint8_t bits[] = {0x03, 0x00};

	return kpnp_snap_write_vis(w, SPAN(bits));
}

static kpnp_result op_player(kpnp_body_writer *w)
{
	wrec r = make_rec(KPNP_SHAPE_PLAYER, 2u, 4u, 0u, 2u);

	return kpnp_snap_write_player(w, &r.rec, r.cls, NULL, g_zero_row);
}

static kpnp_result op_entity(kpnp_body_writer *w)
{
	wrec r = make_rec(KPNP_SHAPE_ENTITY, 2u, 2u, 5u, 1u);

	return kpnp_body_write_record(w, &r.rec, r.cls, NULL, g_zero_row);
}

static kpnp_result op_event(kpnp_body_writer *w)
{
	wrec r = make_rec(KPNP_SHAPE_EVENT, 0u, 0u, 0u, 3u);

	return kpnp_body_write_record(w, &r.rec, r.cls, NULL, g_zero_row);
}

static kpnp_result op_cevent(kpnp_body_writer *w)
{
	wrec r = make_rec(KPNP_SHAPE_CEVENT, 0u, 0u, 0u, 5u);

	return kpnp_body_write_record(w, &r.rec, r.cls, NULL, g_zero_row);
}

static kpnp_result op_command(kpnp_body_writer *w)
{
	wrec r = make_rec(KPNP_SHAPE_COMMAND, 0u, 0u, 0u, 4u);

	return kpnp_body_write_record(w, &r.rec, r.cls, NULL, g_zero_row);
}

/* The operation fits the room it needs and, with each room one byte or more short of it, is KPNP_E_BUFFER and leaves
   every member of the writer as it was. */
static void check_short_room(prepare_fn prepare, op_fn op)
{
	uint8_t out[BODY_MAX];
	kpnp_body_writer w;
	kpnp_body_writer keep;
	size_t before;
	size_t need;
	size_t room;

	start_body(&w, out);
	prepare(&w);
	before = w.len;
	CHECK_R(op(&w), KPNP_OK);
	need = w.len - before;
	TEST_CHECK(need >= 1u);
	for (room = 0u; room < need; room++) {
		start_body(&w, out);
		prepare(&w);
		w.buf.n = before + room;
		keep = w;
		CHECK_R(op(&w), KPNP_E_BUFFER);
		TEST_CHECK_(memcmp(&w, &keep, sizeof w) == 0, "a room of %u bytes left the writer changed", (unsigned)room);
	}
}

static void test_writer_unchanged_on_refusal(void)
{
	setup();
	check_short_room(prep_none, op_snap_head);
	check_short_room(prep_none, op_event_head);
	check_short_room(prep_none, op_input_head);
	check_short_room(prep_none, op_cevent_head);
	check_short_room(prep_snap0, op_vis);
	check_short_room(prep_snap0, op_player);
	check_short_room(prep_snap1, op_entity);
	check_short_room(prep_event, op_event);
	check_short_room(prep_cevent, op_cevent);
	check_short_room(prep_input1, op_command);
	teardown();
}

/* A writer that refuses for another reason than room is as it was too. */
static void check_invalid(prepare_fn prepare, op_fn op)
{
	uint8_t out[BODY_MAX];
	kpnp_body_writer w;
	kpnp_body_writer keep;

	start_body(&w, out);
	prepare(&w);
	keep = w;
	CHECK_R(op(&w), KPNP_E_INVALID);
	TEST_CHECK(memcmp(&w, &keep, sizeof w) == 0);
}

/* The body takes what its head says: no record before a head, one shape only, and as many commands as counted;
   a head cannot say what the RFC forbids. */
static void test_writer_refusals(void)
{
	uint8_t out[BODY_MAX];
	kpnp_body_writer w;
	kpnp_body_writer keep;
	kpnp_snap_head h;

	setup();
	check_invalid(prep_none, op_entity);
	check_invalid(prep_none, op_event);
	check_invalid(prep_none, op_command);
	check_invalid(prep_none, op_vis);
	check_invalid(prep_none, op_player);
	check_invalid(prep_event, op_entity);
	check_invalid(prep_event, op_cevent);
	check_invalid(prep_event, op_command);
	check_invalid(prep_cevent, op_event);
	check_invalid(prep_snap1, op_command);
	check_invalid(prep_snap1, op_event);
	check_invalid(prep_input1, op_entity);
	check_invalid(prep_input1, op_event);
	/* the player record and "vis" belong to part 0 */
	check_invalid(prep_snap_part1, op_vis);
	check_invalid(prep_snap_part1, op_player);
	/* a player record is not an entity record, and no snapshot takes a baseline */
	{
		wrec r = make_rec(KPNP_SHAPE_PLAYER, 2u, 2u, 0u, 2u);

		start_body(&w, out);
		prep_snap1(&w);
		CHECK_R(kpnp_body_write_record(&w, &r.rec, r.cls, NULL, g_zero_row), KPNP_E_INVALID);
		r.rec.shape = KPNP_SHAPE_BASELINE;
		CHECK_R(kpnp_body_write_record(&w, &r.rec, r.cls, NULL, g_zero_row), KPNP_E_INVALID);
	}
	/* "newest 2, count 3" cannot be said, and neither can 33 commands */
	start_body(&w, out);
	keep = w;
	put_input_head(&w, 2u, 3u, KPNP_E_INVALID);
	put_input_head(&w, 40u, 33u, KPNP_E_INVALID);
	TEST_CHECK(memcmp(&w, &keep, sizeof w) == 0);
	/* "input" belongs to part 0 */
	start_body(&w, out);
	keep = w;
	memset(&h, 0, sizeof h);
	h.size = (uint32_t)sizeof h;
	h.number = kpnp_snap_num_of(1u);
	h.pf = 2u;
	h.input = kpnp_cmd_num_of(1u);
	CHECK_R(kpnp_snap_write_head(&w, &h), KPNP_E_INVALID);
	TEST_CHECK(memcmp(&w, &keep, sizeof w) == 0);
	/* the second command of a head that counts one */
	start_body(&w, out);
	prep_input1(&w);
	CHECK_R(op_command(&w), KPNP_OK);
	keep = w;
	CHECK_R(op_command(&w), KPNP_E_INVALID);
	TEST_CHECK(memcmp(&w, &keep, sizeof w) == 0);
	/* entities in rising order only: entity 5 again, and entity 3 after it */
	start_body(&w, out);
	prep_snap1(&w);
	CHECK_R(op_entity(&w), KPNP_OK);
	keep = w;
	CHECK_R(op_entity(&w), KPNP_E_INVALID);
	TEST_CHECK(memcmp(&w, &keep, sizeof w) == 0);
	{
		wrec r = make_rec(KPNP_SHAPE_ENTITY, 2u, 2u, 3u, 1u);

		CHECK_R(kpnp_body_write_record(&w, &r.rec, r.cls, NULL, g_zero_row), KPNP_E_INVALID);
	}
	teardown();
}

/* A removal needs no class; its step comes from the writer's last entity. */
static void test_writer_removal(void)
{
	uint8_t out[BODY_MAX];
	kpnp_body_writer w;
	wrec r;

	setup();
	r = make_rec(KPNP_SHAPE_ENTITY, 1u, 0u, 5u, 1u);
	start_body(&w, out);
	put_snap_head(&w, 1u);
	CHECK_R(kpnp_body_write_record(&w, &r.rec, NULL, NULL, g_zero_row), KPNP_OK);
	TEST_CHECK(w.len > 2u && out[w.len - 2u] == 0x05u && out[w.len - 1u] == 0x01u && w.prev.v == 5u);
	/* a record that is not a removal needs its class */
	r = make_rec(KPNP_SHAPE_ENTITY, 2u, 2u, 6u, 1u);
	CHECK_R(kpnp_body_write_record(&w, &r.rec, NULL, NULL, g_zero_row), KPNP_E_INVALID);
	teardown();
}

TEST_LIST = {
	{"a2_snap1", test_a2_snap1},
	{"a2_snap2", test_a2_snap2},
	{"a2_snap3", test_a2_snap3},
	{"snap_zero", test_snap_zero},
	{"snap_part_limit", test_snap_part_limit},
	{"snap_base_read_first", test_snap_base_read_first},
	{"snap_player_without_ref_needs_a_base", test_snap_player_without_ref_needs_a_base},
	{"snap_cut_at_every_byte", test_snap_cut_at_every_byte},
	{"snap_refusals", test_snap_refusals},
	{"serial_of_each", test_serial_of_each},
	{"a2_event", test_a2_event},
	{"event_no_record", test_event_no_record},
	{"cevent_no_record", test_cevent_no_record},
	{"a2_input", test_a2_input},
	{"input_wire_value", test_input_wire_value},
	{"input_acknowledge_only", test_input_acknowledge_only},
	{"input_refusals", test_input_refusals},
	{"input_without_class", test_input_without_class},
	{"a2_cevent", test_a2_cevent},
	{"mark_last", test_mark_last},
	{"writer_unchanged_on_refusal", test_writer_unchanged_on_refusal},
	{"writer_refusals", test_writer_refusals},
	{"writer_removal", test_writer_removal},
	{NULL, NULL}};
