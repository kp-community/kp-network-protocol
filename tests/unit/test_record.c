/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.record: the records of snapshots, events, client events, commands and baselines, through
   kpnp/codec/record.h (RFC 8.2, 8.5, 9.1, 9.5, 10), over the classes of Appendix A.2. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_bytes.h"
#include "base/kpnp_count.h"
#include "base/kpnp_names.h"
#include "codec/kpnp_layout.h"
#include "codec/kpnp_record.h"
#include "kpnp/codec/record.h"
#include "kpnp_test_a2.h"
#include "kpnp_test_row.h"
#include "kpnp_test_arena.h"
#include "kpnp_test_guard.h"
#include "kpnp_test_hex.h"
#include "kpnp_test_result.h"

#define ARENA_BYTES 131072u
#define MAX_ENTITIES 2048u
#define BYTES_MAX 512u
#define BIG_CLASS 8u    /* 255 fields, kind 5 */
#define BLOB_CLASS 7u   /* unknown encodings, kind 3 */
#define EVENT_CLASS 10u /* kind 1: "event" and "frame", both differences */
#define PLAYER_EV_CLASS 11u /* kind 2: a field named "event", which no player class registers */
#define BIG_FIELDS 255u

/* ---- the context: A.2's classes, two extra classes, and the base ---- */

typedef struct tctx {
	kpnp_a2 *a2;
	const kpnp_class *extra[4];   /* BLOB_CLASS, BIG_CLASS, EVENT_CLASS, PLAYER_EV_CLASS */
	const kpnp_wval *ev_baseline; /* the baseline of entity 3 of EVENT_CLASS; NULL: none */
} tctx;

static uint8_t g_block[ARENA_BYTES];
static kpnp_arena g_arena;
static kpnp_a2 g_a2;
static kpnp_fielddef g_defs[BIG_FIELDS];
static tctx g_t;
static kpnp_rec_ctx g_ctx;

static const kpnp_class *t_class_of(void *user, kpnp_class_id id)
{
	tctx *t = (tctx *)user;

	if (id.v == BLOB_CLASS || id.v == BIG_CLASS) {
		return t->extra[id.v - BLOB_CLASS];
	}
	if (id.v == EVENT_CLASS || id.v == PLAYER_EV_CLASS) {
		return t->extra[2u + id.v - EVENT_CLASS];
	}
	return kpnp_a2_class_of(t->a2, id);
}

static kpnp_result t_start_of(void *user, uint32_t start, kpnp_entity e, kpnp_class_id want, kpnp_class_id *cls,
                              const kpnp_wval **row)
{
	tctx *t = (tctx *)user;

	if (start == KPNP_START_BASELINE && t->ev_baseline != NULL && e.v == 3u && want.v == EVENT_CLASS) {
		*cls = want;
		*row = t->ev_baseline;
		return KPNP_OK;
	}
	return kpnp_a2_start_of(t->a2, start, e, want, cls, row);
}

static const kpnp_class *compile(uint32_t id, uint64_t kind, const char *name, const kpnp_a2_field *f, size_t n)
{
	kpnp_classdef d;
	const kpnp_class *c = NULL;
	size_t i;

	TEST_ASSERT(n <= COUNT_OF(g_defs));
	for (i = 0u; i < n; i++) {
		memset(&g_defs[i], 0, sizeof g_defs[i]);
		g_defs[i].size = (uint32_t)sizeof g_defs[i];
		g_defs[i].form = f[i].form;
		g_defs[i].enc = f[i].enc;
		g_defs[i].param = f[i].param;
		TEST_ASSERT(kpnp_name_from_cstr(f[i].name, &g_defs[i].name) == KPNP_OK);
	}
	memset(&d, 0, sizeof d);
	d.size = (uint32_t)sizeof d;
	d.id = kpnp_class_id_of(id);
	d.kind = kind;
	d.rate = kind == KPNP_KIND_CLIENT_EVENT ? 1u : 0u;
	d.fields = g_defs;
	d.field_count = n;
	TEST_ASSERT(kpnp_name_from_cstr(name, &d.name) == KPNP_OK);
	CHECK_R(kpnp_class_compile(&d, &g_a2.env, &g_arena, &c), KPNP_OK);
	return c;
}

/* Class 7: an event class whose fields are all of encodings this document does not define (except the last);
   class 8: a client event class of 255 fields of encoding 0; class 10: an entity class with the fields "event" and
   "frame"; class 11: a player class with a field "event". */
static void compile_extras(void)
{
	static const kpnp_a2_field ev[] = {{"event", 0u, 2u, 0u, 0u}, {"frame", 0u, 2u, 0u, 0u}};
	static const kpnp_a2_field blob[] = {{"MYMOD_a", 0u, 9u, 0u, 0u}, {"MYMOD_b", 1u, 7u, 0u, 0u},
	                                     {"MYMOD_c", 2u, 9u, 3u, 0u}, {"MYMOD_d", 0u, 0u, 0u, 0u}};
	static kpnp_a2_field big[BIG_FIELDS];
	static char names[BIG_FIELDS][16];
	size_t i;

	g_t.extra[0] = compile(BLOB_CLASS, KPNP_KIND_EVENT, "MYMOD_blob", blob, COUNT_OF(blob));
	for (i = 0u; i < BIG_FIELDS; i++) {
		(void)snprintf(names[i], sizeof names[i], "MYMOD_%03u", (unsigned)i);
		big[i].name = names[i];
		big[i].form = 0u;
		big[i].enc = 0u;
		big[i].param = 0u;
		big[i].flags = 0u;
	}
	g_t.extra[1] = compile(BIG_CLASS, KPNP_KIND_CLIENT_EVENT, "MYMOD_big", big, BIG_FIELDS);
	g_t.extra[2] = compile(EVENT_CLASS, KPNP_KIND_ENTITY, "MYMOD_ev", ev, COUNT_OF(ev));
	g_t.extra[3] = compile(PLAYER_EV_CLASS, KPNP_KIND_PLAYER, "MYMOD_pl", ev, 1u);
}

static void setup(void)
{
	kpnp_arena_config cfg = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_block, sizeof g_block), NULL);

	memset(&g_t, 0, sizeof g_t);
	kpnp_a2_init(&g_a2);
	kpnp_test_arena_start(&g_arena);
	TEST_ASSERT(kpnp_arena_init(&g_arena, &cfg) == KPNP_OK);
	TEST_ASSERT(kpnp_a2_compile(&g_a2, &g_arena) == KPNP_OK);
	g_t.a2 = &g_a2;
	compile_extras();
	memset(&g_ctx, 0, sizeof g_ctx);
	g_ctx.size = (uint32_t)sizeof g_ctx;
	g_ctx.max_entities = MAX_ENTITIES;
	g_ctx.user = &g_t;
	g_ctx.class_of = t_class_of;
	g_ctx.start_of = t_start_of;
	g_ctx.input_class = g_a2.cls[4];
}

static void teardown(void)
{
	kpnp_arena_release(&g_arena);
}

/* ---- bytes and heads ---- */

/* The bytes of the hex digits of text; spaces between the bytes are skipped. */
static size_t bytes_of(const char *text, uint8_t *out)
{
	char digits[2u * BYTES_MAX];
	size_t n = 0u;
	size_t bytes = 0u;

	for (; *text != '\0'; text++) {
		if (*text != ' ') {
			TEST_ASSERT(n < sizeof digits);
			digits[n++] = *text;
		}
	}
	TEST_ASSERT(kpnp_test_unhex(digits, n, out, BYTES_MAX, &bytes));
	return bytes;
}

static bool is_bytes(const uint8_t *got, size_t n, const char *want)
{
	uint8_t w[BYTES_MAX];
	size_t wn = bytes_of(want, w);

	return n == wn && memcmp(got, w, n) == 0;
}

/* Whether the head has exactly the bits listed (ascending) and no other. */
static bool head_is(const kpnp_bits *h, const unsigned *set, size_t n)
{
	size_t i;
	size_t k = 0u;

	for (i = 0u; i < KPNP_HEAD_MAX_BITS; i++) {
		bool want = k < n && set[k] == i;

		if (want) {
			k++;
		}
		if (kpnp_bits_test(h, i) != want) {
			return false;
		}
	}
	return true;
}
#define HEAD_IS(h, ...) \
	head_is((h), (const unsigned[]){__VA_ARGS__}, sizeof((const unsigned[]){__VA_ARGS__}) / sizeof(unsigned))
#define HEAD_NONE(h) head_is((h), NULL, 0u)

/* ---- one read ---- */

typedef struct dec {
	uint8_t bytes[BYTES_MAX];
	size_t n;
	kpnp_record rec;
	kpnp_wval row[KPNP_CLASS_MAX_FIELDS];
	size_t used;
	kpnp_result res;
} dec;

static void read_bytes(dec *d, uint32_t shape, uint32_t prev, uint32_t start);

/* Reads hex as a record of `shape`; prev is the entity of the record before (entity records), start is KPNP_START_*
   (commands: the row keeps the command before when it is PREVIOUS). */
static void read_rec(dec *d, uint32_t shape, const char *hexs, uint32_t prev, uint32_t start)
{
	d->n = bytes_of(hexs, d->bytes);
	read_bytes(d, shape, prev, start);
}

/* The same, for the bytes already in d. */
static void read_bytes(dec *d, uint32_t shape, uint32_t prev, uint32_t start)
{
	if (start != KPNP_START_PREVIOUS) {
		memset(d->row, 0, sizeof d->row);
	}
	memset(&d->rec, 0, sizeof d->rec);
	d->rec.size = (uint32_t)sizeof d->rec;
	d->rec.shape = shape;
	d->rec.entity = kpnp_entity_of(prev);
	d->rec.start = start;
	d->used = 12345u;
	d->res = kpnp_record_read(kpnp_span_of(d->bytes, d->n), &g_ctx, &d->rec, d->row, &d->used);
}

static bool row_is(const kpnp_wval *row, size_t n, const uint64_t *want)
{
	size_t i;

	for (i = 0u; i < n; i++) {
		if (row[i].v != want[i] || row[i].bytes.n != 0u) {
			return false;
		}
	}
	return true;
}
#define ROW_IS(row, ...) \
	row_is((row), sizeof((const uint64_t[]){__VA_ARGS__}) / sizeof(uint64_t), (const uint64_t[]){__VA_ARGS__})

/* Writes rec from (start, row) with its class and compares the bytes; checks that a guard byte after the room stays. */
static bool writes(const kpnp_record *rec, const kpnp_class *cls, const kpnp_wval *start, const kpnp_wval *row,
                   const char *want)
{
	uint8_t buf[BYTES_MAX + 1u];
	size_t len = 0u;
	kpnp_result r;

	memset(buf, KPNP_TEST_GUARD, sizeof buf);
	r = kpnp_record_write(rec, cls, start, row, kpnp_mspan_of(buf, BYTES_MAX), &len);
	TEST_CHECK(buf[BYTES_MAX] == KPNP_TEST_GUARD);
	return r == KPNP_OK && is_bytes(buf, len, want);
}

/* The head the record has without its bits 0 and 1 is what kpnp_record_diff finds. */
static bool diff_is_head(const kpnp_record *rec, const kpnp_class *cls, const kpnp_wval *start, const kpnp_wval *row)
{
	kpnp_bits h;
	kpnp_bits want = rec->head;
	size_t i;

	if (kpnp_record_diff(rec, cls, start, row, &h) != KPNP_OK) {
		return false;
	}
	want.w[0] &= ~UINT64_C(3);
	for (i = 0u; i < KPNP_BITS_WORDS; i++) {
		if (h.w[i] != want.w[i]) {
			return false;
		}
	}
	return true;
}

/* ---- Appendix A.2's records ---- */

#define PLAYER_HEX "7E 04 C0 0C 50 C0 01 80 80 02 5A"
#define ENT5_HEX "05 86 01 03 08 1F"
#define ENT9_HEX "04 CE 02 02 80 19 A0 01 02 00 00 C0 3F"
#define LONE_HEX "02 84 02 18 1F"

static void test_a2_entity_records(void)
{
	dec d;
	kpnp_wval sent[KPNP_CLASS_MAX_FIELDS];

	setup();
	/* entity 5 from its baseline: origin.x +4 on 800, frame 31 */
	read_rec(&d, KPNP_SHAPE_ENTITY, ENT5_HEX, 0u, KPNP_START_ZERO);
	CHECK_R(d.res, KPNP_OK);
	TEST_CHECK(d.used == 6u && d.rec.step == 5u && d.rec.entity.v == 5u && d.rec.ref == 3u);
	TEST_CHECK(d.rec.class_id.v == 1u && d.rec.start == KPNP_START_BASELINE && HEAD_IS(&d.rec.head, 1, 2, 7));
	TEST_CHECK(ROW_IS(d.row, 804u, 40u, 96u, 0u, 1u, 31u, 0u));
	TEST_CHECK(writes(&d.rec, g_a2.cls[1], g_a2.baseline, d.row, ENT5_HEX));
	TEST_CHECK(diff_is_head(&d.rec, g_a2.cls[1], g_a2.baseline, d.row));
	CHECK_R(kpnp_record_sent(&d.rec, g_a2.cls[1], g_a2.baseline, d.row, sent), KPNP_OK);
	TEST_CHECK(sent[0].v == 4u && sent[5].v == 31u && sent[1].v == 0u);

	/* entity 9, four after entity 5, from zero: origin.x +1600, origin.y +80, modelindex 2, scale 1.5 */
	read_rec(&d, KPNP_SHAPE_ENTITY, ENT9_HEX, 5u, KPNP_START_ZERO);
	CHECK_R(d.res, KPNP_OK);
	TEST_CHECK(d.used == 13u && d.rec.step == 4u && d.rec.entity.v == 9u && d.rec.ref == 2u);
	TEST_CHECK(d.rec.class_id.v == 1u && d.rec.start == KPNP_START_ZERO && HEAD_IS(&d.rec.head, 1, 2, 3, 6, 8));
	TEST_CHECK(ROW_IS(d.row, 1600u, 80u, 0u, 0u, 2u, 0u, 0x3FC00000u));
	TEST_CHECK(d.row[7].bytes.n == 0u);
	TEST_CHECK(writes(&d.rec, g_a2.cls[1], NULL, d.row, ENT9_HEX));
	TEST_CHECK(diff_is_head(&d.rec, g_a2.cls[1], NULL, d.row));
	CHECK_R(kpnp_record_sent(&d.rec, g_a2.cls[1], NULL, d.row, sent), KPNP_OK);
	TEST_CHECK(sent[0].v == 1600u && sent[1].v == 80u && sent[4].v == 2u && sent[6].v == 0x3FC00000u);
	teardown();
}

static void test_a2_player_record(void)
{
	dec d;
	kpnp_wval sent[KPNP_CLASS_MAX_FIELDS];

	setup();
	/* snapshot 1: from zero, class 2 */
	read_rec(&d, KPNP_SHAPE_PLAYER, PLAYER_HEX, 0u, KPNP_START_ZERO);
	CHECK_R(d.res, KPNP_OK);
	TEST_CHECK(d.used == 11u && d.rec.ref == 4u && d.rec.class_id.v == 2u && d.rec.start == KPNP_START_ZERO);
	TEST_CHECK(d.rec.entity.v == 0u && HEAD_IS(&d.rec.head, 1, 2, 3, 4, 5, 6));
	TEST_CHECK(ROW_IS(d.row, 800u, 40u, 96u, 16384u, 90u));
	TEST_CHECK(writes(&d.rec, g_a2.cls[2], NULL, d.row, PLAYER_HEX));
	TEST_CHECK(diff_is_head(&d.rec, g_a2.cls[2], NULL, d.row));
	CHECK_R(kpnp_record_sent(&d.rec, g_a2.cls[2], NULL, d.row, sent), KPNP_OK);
	TEST_CHECK(sent[0].v == 800u && sent[3].v == 16384u && sent[4].v == 90u);
	teardown();
}

/* 8.2: a player record without head bit 1 starts from the player record of the base and keeps its class; a base
   record of a class that is not a player class, or not declared, is a protocol error. */
static void test_player_record_start(void)
{
	static const uint64_t base[] = {800u, 40u, 96u, 16384u, 90u};
	dec d;

	setup();
	kpnp_a2_hold(&g_a2, 0u, 2u, COUNT_OF(base), base);
	read_rec(&d, KPNP_SHAPE_PLAYER, "0410", 0u, KPNP_START_ZERO);
	CHECK_R(d.res, KPNP_OK);
	TEST_CHECK(d.used == 2u && d.rec.class_id.v == 2u && d.rec.start == KPNP_START_BASE && d.rec.ref == 0u);
	TEST_CHECK(HEAD_IS(&d.rec.head, 2) && ROW_IS(d.row, 808u, 40u, 96u, 16384u, 90u));
	TEST_CHECK(writes(&d.rec, g_a2.cls[2], kpnp_a2_base_row(&g_a2, 0u), d.row, "0410"));
	read_rec(&d, KPNP_SHAPE_PLAYER, "00", 0u, KPNP_START_ZERO);
	CHECK_R(d.res, KPNP_OK);
	TEST_CHECK(d.used == 1u && HEAD_NONE(&d.rec.head) && ROW_IS(d.row, 800u, 40u, 96u, 16384u, 90u));
	/* a base player record of a class that is not a player class, or not declared, is a protocol error */
	kpnp_a2_hold(&g_a2, 0u, 1u, COUNT_OF(base), base);
	read_rec(&d, KPNP_SHAPE_PLAYER, "00", 0u, KPNP_START_ZERO);
	CHECK_R(d.res, KPNP_E_RANGE);
	kpnp_a2_hold(&g_a2, 0u, 99u, COUNT_OF(base), base);
	read_rec(&d, KPNP_SHAPE_PLAYER, "00", 0u, KPNP_START_ZERO);
	CHECK_R(d.res, KPNP_E_RANGE);
	teardown();
}

/* 8.2, REQ-RECORD-010: head bit 0 in a player record is a protocol error, alone or with another bit. */
static void test_player_head_bit_zero(void)
{
	static const uint64_t base[] = {800u};
	dec d;

	setup();
	kpnp_a2_hold(&g_a2, 0u, 2u, COUNT_OF(base), base);
	read_rec(&d, KPNP_SHAPE_PLAYER, "01", 0u, KPNP_START_ZERO);
	CHECK_R(d.res, KPNP_E_RANGE);
	read_rec(&d, KPNP_SHAPE_PLAYER, "03 04", 0u, KPNP_START_ZERO);
	CHECK_R(d.res, KPNP_E_RANGE);
	teardown();
}

static void test_a2_lone_record(void)
{
	dec d;
	kpnp_wval sent[KPNP_CLASS_MAX_FIELDS];

	setup();
	kpnp_a2_hold(&g_a2, 7u, 6u, 0u, NULL);
	/* entity 7, two after entity 5, starts from the base's record of class 6: origin.x +1.5, frame 31 */
	read_rec(&d, KPNP_SHAPE_ENTITY, LONE_HEX, 5u, KPNP_START_ZERO);
	CHECK_R(d.res, KPNP_OK);
	TEST_CHECK(d.used == 5u && d.rec.step == 2u && d.rec.entity.v == 7u && d.rec.ref == 0u);
	TEST_CHECK(d.rec.class_id.v == 6u && d.rec.start == KPNP_START_BASE && HEAD_IS(&d.rec.head, 2, 8));
	TEST_CHECK(ROW_IS(d.row, 12u, 0u, 0u, 0u, 0u, 0u, 31u));
	TEST_CHECK(writes(&d.rec, g_a2.cls[6], kpnp_a2_base_row(&g_a2, 7u), d.row, LONE_HEX));
	TEST_CHECK(diff_is_head(&d.rec, g_a2.cls[6], kpnp_a2_base_row(&g_a2, 7u), d.row));
	CHECK_R(kpnp_record_sent(&d.rec, g_a2.cls[6], kpnp_a2_base_row(&g_a2, 7u), d.row, sent), KPNP_OK);
	TEST_CHECK(sent[0].v == 12u && sent[6].v == 31u);
	teardown();
}

static void test_a2_removal(void)
{
	dec d;

	setup();
	kpnp_a2_hold(&g_a2, 5u, 1u, 0u, NULL);
	read_rec(&d, KPNP_SHAPE_ENTITY, "0501", 0u, KPNP_START_ZERO);
	CHECK_R(d.res, KPNP_OK);
	TEST_CHECK(d.used == 2u && d.rec.entity.v == 5u && d.rec.step == 5u && HEAD_IS(&d.rec.head, 0));
	TEST_CHECK(d.rec.class_id.v == 0u && d.rec.start == KPNP_START_BASE && d.rec.ref == 0u);
	TEST_CHECK(writes(&d.rec, g_a2.cls[1], NULL, d.row, "0501"));
	teardown();
}

/* 8.2, REQ-RECORD-001: head bit 1 set on an entity the base holds, of the class it holds, is a record that replaces
   what the base holds: it starts from zero (an even "ref"), where the same values without the bit are added to the
   base's row. */
static void test_ref_replaces_the_base(void)
{
	static const uint64_t base[] = {800u, 40u, 96u};
	dec d;

	setup();
	kpnp_a2_hold(&g_a2, 5u, 1u, COUNT_OF(base), base);
	read_rec(&d, KPNP_SHAPE_ENTITY, "05 84 01 08 1F", 0u, KPNP_START_ZERO); /* no ref: from the base */
	CHECK_R(d.res, KPNP_OK);
	TEST_CHECK(d.rec.class_id.v == 1u && d.rec.start == KPNP_START_BASE);
	TEST_CHECK(ROW_IS(d.row, 804u, 40u, 96u, 0u, 0u, 31u, 0u));
	read_rec(&d, KPNP_SHAPE_ENTITY, "05 86 01 02 08 1F", 0u, KPNP_START_ZERO); /* ref 2: class 1, from zero */
	CHECK_R(d.res, KPNP_OK);
	TEST_CHECK(d.rec.class_id.v == 1u && d.rec.start == KPNP_START_ZERO && d.rec.ref == 2u);
	TEST_CHECK(ROW_IS(d.row, 4u, 0u, 0u, 0u, 0u, 31u, 0u));
	teardown();
}

/* Snapshot 2's entity 12: step 7 after entity 5, from zero. */
static void test_a2_created_entity(void)
{
	dec d;

	setup();
	read_rec(&d, KPNP_SHAPE_ENTITY, "07C60102 30 03 01", 5u, KPNP_START_ZERO);
	CHECK_R(d.res, KPNP_OK);
	TEST_CHECK(d.rec.entity.v == 12u && d.rec.class_id.v == 1u && HEAD_IS(&d.rec.head, 1, 2, 6, 7));
	TEST_CHECK(ROW_IS(d.row, 24u, 0u, 0u, 0u, 3u, 1u, 0u));
	teardown();
}

/* The row a record read as it was starts from: the base's, the baseline's, the command before, or none (zero or an
   event's default row). */
static void test_start_row(void)
{
	static const uint64_t base_values[] = {800u};
	dec d;
	kpnp_wval before[KPNP_CLASS_MAX_FIELDS];
	const kpnp_wval *row = &before[0];

	setup();
	kpnp_a2_hold(&g_a2, 5u, 1u, 1u, base_values);
	kpnp_a2_hold(&g_a2, 0u, 2u, 1u, base_values);
	read_rec(&d, KPNP_SHAPE_ENTITY, "05 04 10", 0u, KPNP_START_ZERO);
	CHECK_R(d.res, KPNP_OK);
	CHECK_R(kpnp_record_start_row(&g_ctx, &d.rec, NULL, &row), KPNP_OK);
	TEST_CHECK(row != NULL && row[0].v == 800u);
	read_rec(&d, KPNP_SHAPE_PLAYER, "04 10", 0u, KPNP_START_ZERO);
	CHECK_R(d.res, KPNP_OK);
	CHECK_R(kpnp_record_start_row(&g_ctx, &d.rec, NULL, &row), KPNP_OK);
	TEST_CHECK(row != NULL && row[0].v == 800u);
	read_rec(&d, KPNP_SHAPE_ENTITY, "05 86 01 03 08 1F", 0u, KPNP_START_ZERO);
	CHECK_R(d.res, KPNP_OK);
	CHECK_R(kpnp_record_start_row(&g_ctx, &d.rec, NULL, &row), KPNP_OK);
	TEST_CHECK(d.rec.start == KPNP_START_BASELINE && row != NULL && row[0].v == 800u);
	read_rec(&d, KPNP_SHAPE_CEVENT, "05 0C 03 02 6F 6B", 0u, KPNP_START_ZERO);
	CHECK_R(d.res, KPNP_OK);
	CHECK_R(kpnp_record_start_row(&g_ctx, &d.rec, NULL, &row), KPNP_OK);
	TEST_CHECK(row == NULL);
	read_rec(&d, KPNP_SHAPE_EVENT, "03 1C 01 05 02", 0u, KPNP_START_ZERO);
	CHECK_R(d.res, KPNP_OK);
	CHECK_R(kpnp_record_start_row(&g_ctx, &d.rec, NULL, &row), KPNP_OK);
	TEST_CHECK(d.rec.start == KPNP_START_DEFAULT && row == NULL);
	d.rec.start = KPNP_START_PREVIOUS;
	CHECK_R(kpnp_record_start_row(&g_ctx, &d.rec, before, &row), KPNP_OK);
	TEST_CHECK(row == before);
	d.rec.start = KPNP_START_BASE;
	d.rec.entity = kpnp_entity_of(9u);
	CHECK_R(kpnp_record_start_row(&g_ctx, &d.rec, NULL, &row), KPNP_E_RANGE);
	TEST_CHECK(row == NULL);
	teardown();
}

/* 16: the field "event" is not state: its start is zero in every record, whatever the base holds. */
static void test_event_field_starts_at_zero(void)
{
	static const uint64_t base_values[] = {5u, 5u};
	dec d;
	kpnp_wval sent[KPNP_CLASS_MAX_FIELDS];
	const kpnp_wval *held;
	kpnp_bits head;

	setup();
	kpnp_a2_hold(&g_a2, 3u, EVENT_CLASS, COUNT_OF(base_values), base_values);
	held = kpnp_a2_base_row(&g_a2, 3u);
	/* entity 3 from the base, both fields sent as +1: the event is 0 + 1, the frame 5 + 1 */
	read_rec(&d, KPNP_SHAPE_ENTITY, "03 0C 02 02", 0u, KPNP_START_ZERO);
	CHECK_R(d.res, KPNP_OK);
	TEST_CHECK(d.rec.start == KPNP_START_BASE && d.rec.class_id.v == EVENT_CLASS);
	TEST_CHECK(ROW_IS(d.row, 1u, 6u));
	TEST_CHECK(writes(&d.rec, g_t.extra[2], held, d.row, "03 0C 02 02"));
	CHECK_R(kpnp_record_sent(&d.rec, g_t.extra[2], held, d.row, sent), KPNP_OK);
	TEST_CHECK(sent[0].v == 1u && sent[1].v == 1u);
	/* nothing sent: the event is 0 although the base holds 5, the frame stays 5 */
	read_rec(&d, KPNP_SHAPE_ENTITY, "03 00", 0u, KPNP_START_ZERO);
	CHECK_R(d.res, KPNP_OK);
	TEST_CHECK(ROW_IS(d.row, 0u, 5u));
	TEST_CHECK(writes(&d.rec, g_t.extra[2], held, d.row, "03 00"));
	CHECK_R(kpnp_record_diff(&d.rec, g_t.extra[2], held, d.row, &head), KPNP_OK);
	TEST_CHECK(HEAD_NONE(&head));
	teardown();
}

/* 8.5, 16: a baseline keeps the "event" it declares, and a record that starts from it starts "event" from zero. */
static void test_event_field_from_baseline(void)
{
	dec d;
	kpnp_wval baseline[KPNP_CLASS_MAX_FIELDS];
	kpnp_wval sent[KPNP_CLASS_MAX_FIELDS];
	kpnp_bits head;

	setup();
	/* the baseline of entity 3, class 10: event +5 and frame +5 from zero */
	read_rec(&d, KPNP_SHAPE_BASELINE, "03 0A 0C 0A 0A", 0u, KPNP_START_ZERO);
	CHECK_R(d.res, KPNP_OK);
	TEST_CHECK(ROW_IS(d.row, 5u, 5u));
	memcpy(baseline, d.row, sizeof baseline);
	g_t.ev_baseline = baseline;
	/* an odd "ref" (class 10 from the baseline) and nothing sent: the event is 0, the frame the baseline's 5 */
	read_rec(&d, KPNP_SHAPE_ENTITY, "03 02 15", 0u, KPNP_START_ZERO);
	CHECK_R(d.res, KPNP_OK);
	TEST_CHECK(d.rec.start == KPNP_START_BASELINE && ROW_IS(d.row, 0u, 5u));
	TEST_CHECK(writes(&d.rec, g_t.extra[2], baseline, d.row, "03 02 15"));
	CHECK_R(kpnp_record_diff(&d.rec, g_t.extra[2], baseline, d.row, &head), KPNP_OK);
	TEST_CHECK(HEAD_NONE(&head));
	/* both fields sent as +1: the event is 0 + 1, the frame 5 + 1 */
	read_rec(&d, KPNP_SHAPE_ENTITY, "03 0E 15 02 02", 0u, KPNP_START_ZERO);
	CHECK_R(d.res, KPNP_OK);
	TEST_CHECK(ROW_IS(d.row, 1u, 6u));
	TEST_CHECK(writes(&d.rec, g_t.extra[2], baseline, d.row, "03 0E 15 02 02"));
	CHECK_R(kpnp_record_sent(&d.rec, g_t.extra[2], baseline, d.row, sent), KPNP_OK);
	TEST_CHECK(sent[0].v == 1u && sent[1].v == 1u);
	teardown();
}

/* 16: only an entity class's "event" restarts: a field of that name in a player class is state like any other. */
static void test_event_field_of_player_class(void)
{
	static const uint64_t base_values[] = {5u};
	dec d;
	const kpnp_wval *held;
	kpnp_bits head;

	setup();
	kpnp_a2_hold(&g_a2, 0u, PLAYER_EV_CLASS, COUNT_OF(base_values), base_values);
	held = kpnp_a2_base_row(&g_a2, 0u);
	read_rec(&d, KPNP_SHAPE_PLAYER, "00", 0u, KPNP_START_ZERO);
	CHECK_R(d.res, KPNP_OK);
	TEST_CHECK(d.rec.class_id.v == PLAYER_EV_CLASS && ROW_IS(d.row, 5u));
	CHECK_R(kpnp_record_diff(&d.rec, g_t.extra[3], held, d.row, &head), KPNP_OK);
	TEST_CHECK(HEAD_NONE(&head));
	read_rec(&d, KPNP_SHAPE_PLAYER, "04 02", 0u, KPNP_START_ZERO);
	CHECK_R(d.res, KPNP_OK);
	TEST_CHECK(ROW_IS(d.row, 6u));
	TEST_CHECK(writes(&d.rec, g_t.extra[3], held, d.row, "04 02"));
	teardown();
}

static void test_a2_event_records(void)
{
	dec d;
	kpnp_wval sent[KPNP_CLASS_MAX_FIELDS];
	kpnp_record rec;

	setup();
	/* index 1, entity 5, channel 2; volume and attenuation hold their defaults, 255 and 64 */
	read_rec(&d, KPNP_SHAPE_EVENT, "031C010502", 0u, KPNP_START_ZERO);
	CHECK_R(d.res, KPNP_OK);
	TEST_CHECK(d.used == 5u && d.rec.class_id.v == 3u && d.rec.ref == 0u && d.rec.start == KPNP_START_DEFAULT);
	TEST_CHECK(HEAD_IS(&d.rec.head, 2, 3, 4) && ROW_IS(d.row, 1u, 5u, 2u, 255u, 64u));
	TEST_CHECK(writes(&d.rec, g_a2.cls[3], NULL, d.row, "031C010502"));
	TEST_CHECK(diff_is_head(&d.rec, g_a2.cls[3], NULL, d.row));
	CHECK_R(kpnp_record_sent(&d.rec, g_a2.cls[3], NULL, d.row, sent), KPNP_OK);
	TEST_CHECK(sent[0].v == 1u && sent[1].v == 5u && sent[2].v == 2u && sent[3].v == 0u && sent[4].v == 0u);

	/* cmd 12; index 2, entity 1, channel 1, volume -102 on the default 255, which is 153 */
	read_rec(&d, KPNP_SHAPE_EVENT, "033E0C020101CB01", 0u, KPNP_START_ZERO);
	CHECK_R(d.res, KPNP_OK);
	TEST_CHECK(d.used == 8u && d.rec.ref == 12u && HEAD_IS(&d.rec.head, 1, 2, 3, 4, 5));
	TEST_CHECK(ROW_IS(d.row, 2u, 1u, 1u, 153u, 64u));
	TEST_CHECK(writes(&d.rec, g_a2.cls[3], NULL, d.row, "033E0C020101CB01"));
	CHECK_R(kpnp_record_sent(&d.rec, g_a2.cls[3], NULL, d.row, sent), KPNP_OK);
	TEST_CHECK(sent[3].v == (uint64_t)-102 && sent[4].v == 0u);
	/* diff then write: the head of the fields that differ from the default row, with "cmd" added */
	rec = d.rec;
	CHECK_R(kpnp_record_diff(&rec, g_a2.cls[3], NULL, d.row, &rec.head), KPNP_OK);
	TEST_CHECK(HEAD_IS(&rec.head, 2, 3, 4, 5));
	kpnp_bits_set(&rec.head, 1u);
	TEST_CHECK(writes(&rec, g_a2.cls[3], NULL, d.row, "033E0C020101CB01"));
	teardown();
}

static void test_a2_client_event_record(void)
{
	dec d;

	setup();
	read_rec(&d, KPNP_SHAPE_CEVENT, "050C03026F6B", 0u, KPNP_START_ZERO);
	CHECK_R(d.res, KPNP_OK);
	TEST_CHECK(d.used == 6u && d.rec.class_id.v == 5u && d.rec.start == KPNP_START_ZERO && HEAD_IS(&d.rec.head, 2, 3));
	TEST_CHECK(d.row[0].v == 3u && d.row[1].bytes.n == 2u && memcmp(d.row[1].bytes.p, "ok", 2) == 0);
	TEST_CHECK(writes(&d.rec, g_a2.cls[5], NULL, d.row, "050C03026F6B"));
	TEST_CHECK(diff_is_head(&d.rec, g_a2.cls[5], NULL, d.row));
	teardown();
}

static void test_a2_commands(void)
{
	static const char *const cmds[3] = {"2C3201C801", "108001", "18008001"};
	static const uint64_t rows[3][4] = {{50u, 1u, 0u, 100u}, {50u, 1u, 64u, 100u}, {50u, 0u, 128u, 100u}};
	dec d;
	kpnp_wval prev[KPNP_CLASS_MAX_FIELDS];
	size_t i;

	setup();
	memset(prev, 0, sizeof prev);
	memset(d.row, 0, sizeof d.row);
	for (i = 0u; i < 3u; i++) {
		read_rec(&d, KPNP_SHAPE_COMMAND, cmds[i], 0u, i == 0u ? KPNP_START_ZERO : KPNP_START_PREVIOUS);
		CHECK_R(d.res, KPNP_OK);
		TEST_CHECK(d.used == d.n && d.rec.class_id.v == 4u && d.rec.ref == 0u);
		TEST_CHECK(d.row[0].v == rows[i][0] && d.row[1].v == rows[i][1] && d.row[2].v == rows[i][2] &&
		           d.row[3].v == rows[i][3]);
		TEST_CHECK(writes(&d.rec, g_a2.cls[4], i == 0u ? NULL : prev, d.row, cmds[i]));
		TEST_CHECK(diff_is_head(&d.rec, g_a2.cls[4], i == 0u ? NULL : prev, d.row));
		memcpy(prev, d.row, sizeof prev);
	}
	teardown();
}

/* BASELINE (8.5): entity, class, head, values, from zero. */
static void test_baseline_record(void)
{
	dec d;

	setup();
	read_rec(&d, KPNP_SHAPE_BASELINE, "05015CC00C50C00101", 0u, KPNP_START_ZERO);
	CHECK_R(d.res, KPNP_OK);
	TEST_CHECK(d.used == 9u && d.rec.entity.v == 5u && d.rec.class_id.v == 1u && d.rec.start == KPNP_START_ZERO);
	TEST_CHECK(HEAD_IS(&d.rec.head, 2, 3, 4, 6) && ROW_IS(d.row, 800u, 40u, 96u, 0u, 1u, 0u, 0u));
	TEST_CHECK(memcmp(d.row, g_a2.baseline, 5u * sizeof d.row[0]) == 0);
	TEST_CHECK(writes(&d.rec, g_a2.cls[1], NULL, d.row, "05015CC00C50C00101"));
	teardown();
}

/* ---- the checks of the record list (3.3) ---- */

typedef struct reject {
	const char *what;
	uint32_t shape;
	const char *hexs;
	uint32_t prev;
	uint32_t start;
	kpnp_result want;
} reject;

static const reject rejects[] = {
	/* head bit 0 with another bit (REQ-RECORD-002) */
	{"removal with ref", KPNP_SHAPE_ENTITY, "0503 02", 0u, KPNP_START_ZERO, KPNP_E_RANGE},
	{"removal with a field", KPNP_SHAPE_ENTITY, "0505", 0u, KPNP_START_ZERO, KPNP_E_RANGE},
	/* a head bit beyond the fields (REQ-RECORD-003, REQ-EVENT-006, REQ-CEVENT-007) */
	{"entity, no ref", KPNP_SHAPE_ENTITY, "07 8004", 0u, KPNP_START_ZERO, KPNP_E_RANGE},
	{"entity, ref", KPNP_SHAPE_ENTITY, "01 8208 02", 0u, KPNP_START_ZERO, KPNP_E_RANGE},
	{"player", KPNP_SHAPE_PLAYER, "8201 04", 0u, KPNP_START_ZERO, KPNP_E_RANGE},
	{"event", KPNP_SHAPE_EVENT, "03 8001", 0u, KPNP_START_ZERO, KPNP_E_RANGE},
	{"client event", KPNP_SHAPE_CEVENT, "05 10", 0u, KPNP_START_ZERO, KPNP_E_RANGE},
	{"command", KPNP_SHAPE_COMMAND, "40", 0u, KPNP_START_ZERO, KPNP_E_RANGE},
	{"baseline", KPNP_SHAPE_BASELINE, "05 01 8008", 0u, KPNP_START_ZERO, KPNP_E_RANGE},
	/* a class not declared or of the wrong kind (REQ-RECORD-004, REQ-EVENT-004, REQ-CEVENT-005) */
	{"entity ref, class 99", KPNP_SHAPE_ENTITY, "01 02 C601", 0u, KPNP_START_ZERO, KPNP_E_RANGE},
	{"entity ref, a player class", KPNP_SHAPE_ENTITY, "01 02 04", 0u, KPNP_START_ZERO, KPNP_E_RANGE},
	{"entity ref, class 0", KPNP_SHAPE_ENTITY, "01 02 00", 0u, KPNP_START_ZERO, KPNP_E_RANGE},
	{"entity ref, class 65536", KPNP_SHAPE_ENTITY, "01 02 808008", 0u, KPNP_START_ZERO, KPNP_E_RANGE},
	{"entity ref, class 2^62", KPNP_SHAPE_ENTITY, "01 02 FFFFFFFFFFFFFFFF01", 0u, KPNP_START_ZERO, KPNP_E_RANGE},
	{"player ref, an entity class", KPNP_SHAPE_PLAYER, "02 02", 0u, KPNP_START_ZERO, KPNP_E_RANGE},
	{"event, class 9", KPNP_SHAPE_EVENT, "09 00", 0u, KPNP_START_ZERO, KPNP_E_RANGE},
	{"event, class 0", KPNP_SHAPE_EVENT, "00 00", 0u, KPNP_START_ZERO, KPNP_E_RANGE},
	{"event, an entity class", KPNP_SHAPE_EVENT, "01 00", 0u, KPNP_START_ZERO, KPNP_E_RANGE},
	{"event, class 65536", KPNP_SHAPE_EVENT, "808004 00", 0u, KPNP_START_ZERO, KPNP_E_RANGE},
	{"client event, class 9", KPNP_SHAPE_CEVENT, "09 00", 0u, KPNP_START_ZERO, KPNP_E_RANGE},
	{"client event, an event class", KPNP_SHAPE_CEVENT, "03 00", 0u, KPNP_START_ZERO, KPNP_E_RANGE},
	{"baseline, class 9", KPNP_SHAPE_BASELINE, "05 09 00", 0u, KPNP_START_ZERO, KPNP_E_RANGE},
	{"baseline, a player class", KPNP_SHAPE_BASELINE, "05 02 00", 0u, KPNP_START_ZERO, KPNP_E_RANGE},
	/* "ref" (REQ-RECORD-005, -006), step (-007), the base (-008, -009) */
	{"odd ref, no baseline for the entity", KPNP_SHAPE_ENTITY, "09 02 03", 0u, KPNP_START_ZERO, KPNP_E_RANGE},
	{"odd ref, a baseline of another class", KPNP_SHAPE_ENTITY, "05 02 0D", 0u, KPNP_START_ZERO, KPNP_E_RANGE},
	{"player, odd ref", KPNP_SHAPE_PLAYER, "02 05", 0u, KPNP_START_ZERO, KPNP_E_RANGE},
	{"step of zero", KPNP_SHAPE_ENTITY, "00 02 02", 0u, KPNP_START_ZERO, KPNP_E_RANGE},
	{"step of zero after a record", KPNP_SHAPE_ENTITY, "00 02 02", 5u, KPNP_START_ZERO, KPNP_E_RANGE},
	{"no ref, entity not in the base", KPNP_SHAPE_ENTITY, "0A 00", 0u, KPNP_START_ZERO, KPNP_E_RANGE},
	{"removal, entity not in the base", KPNP_SHAPE_ENTITY, "0A 01", 0u, KPNP_START_ZERO, KPNP_E_RANGE},
	{"player, no ref, no base", KPNP_SHAPE_PLAYER, "00", 0u, KPNP_START_ZERO, KPNP_E_RANGE},
	/* the head bits of events, client events and commands (REQ-EVENT-005, REQ-CEVENT-006, REQ-INPUT-011) */
	{"event, bit 0", KPNP_SHAPE_EVENT, "03 01", 0u, KPNP_START_ZERO, KPNP_E_RANGE},
	{"client event, bit 0", KPNP_SHAPE_CEVENT, "05 01", 0u, KPNP_START_ZERO, KPNP_E_RANGE},
	{"client event, bit 1", KPNP_SHAPE_CEVENT, "05 02 01", 0u, KPNP_START_ZERO, KPNP_E_RANGE},
	{"command, bit 0", KPNP_SHAPE_COMMAND, "01", 0u, KPNP_START_ZERO, KPNP_E_RANGE},
	{"command, bit 1", KPNP_SHAPE_COMMAND, "02", 0u, KPNP_START_PREVIOUS, KPNP_E_RANGE},
	{"baseline, bit 0", KPNP_SHAPE_BASELINE, "05 01 01", 0u, KPNP_START_ZERO, KPNP_E_RANGE},
	{"baseline, bit 1", KPNP_SHAPE_BASELINE, "05 01 02 02", 0u, KPNP_START_ZERO, KPNP_E_RANGE},
	/* entity numbers (REQ-LIMIT-007) */
	{"entity at max_entities", KPNP_SHAPE_ENTITY, "8010 02 02", 0u, KPNP_START_ZERO, KPNP_E_RANGE},
	{"entity past max_entities by a step", KPNP_SHAPE_ENTITY, "02 02 02", 2047u, KPNP_START_ZERO, KPNP_E_RANGE},
	{"entity past 2^32 - 1", KPNP_SHAPE_ENTITY, "8080808010 02 02", 0u, KPNP_START_ZERO, KPNP_E_RANGE},
	{"baseline of entity 0", KPNP_SHAPE_BASELINE, "00 01 00", 0u, KPNP_START_ZERO, KPNP_E_RANGE},
	{"baseline at max_entities", KPNP_SHAPE_BASELINE, "8010 01 00", 0u, KPNP_START_ZERO, KPNP_E_RANGE},
	/* a value out of its field's range comes through */
	{"volume above its range", KPNP_SHAPE_EVENT, "03 20 FE03", 0u, KPNP_START_ZERO, KPNP_E_RANGE},
	{"entity field at max_entities", KPNP_SHAPE_EVENT, "03 08 8010", 0u, KPNP_START_ZERO, KPNP_E_RANGE},
	{"modelindex at the table's end", KPNP_SHAPE_ENTITY, "01 42 02 08", 0u, KPNP_START_ZERO, KPNP_E_RANGE},
	/* what the reader finds */
	{"a record that is only a step", KPNP_SHAPE_ENTITY, "05", 0u, KPNP_START_ZERO, KPNP_E_SHORT},
	{"an empty input", KPNP_SHAPE_EVENT, "", 0u, KPNP_START_ZERO, KPNP_E_SHORT},
	{"a head cut", KPNP_SHAPE_CEVENT, "05 80", 0u, KPNP_START_ZERO, KPNP_E_SHORT},
	{"a head that ends in a zero byte", KPNP_SHAPE_ENTITY, "01 8000", 0u, KPNP_START_ZERO, KPNP_E_MALFORMED},
	{"a varint of eleven bytes", KPNP_SHAPE_EVENT, "FFFFFFFFFFFFFFFFFFFF01", 0u, KPNP_START_ZERO, KPNP_E_MALFORMED},
};

static void test_rejects(void)
{
	static const uint64_t base[] = {0u};
	size_t i;

	setup();
	kpnp_a2_hold(&g_a2, 5u, 1u, COUNT_OF(base), base);
	kpnp_a2_hold(&g_a2, 7u, 6u, 0u, NULL);
	for (i = 0u; i < COUNT_OF(rejects); i++) {
		const reject *c = &rejects[i];
		dec d;

		read_rec(&d, c->shape, c->hexs, c->prev, c->start);
		TEST_CHECK_(d.res == c->want, "%s: %s, not %s", c->what, kpnp_result_name(d.res),
		            kpnp_result_name(c->want));
		TEST_CHECK_(d.used == 0u, "%s: used %u", c->what, (unsigned)d.used);
	}
	teardown();
}

/* No input class is a protocol error in a command, and an input class of another kind is misuse. */
static void test_command_without_input_class(void)
{
	dec d;

	setup();
	g_ctx.input_class = NULL;
	read_rec(&d, KPNP_SHAPE_COMMAND, "00", 0u, KPNP_START_ZERO);
	CHECK_R(d.res, KPNP_E_RANGE);
	/* an input class that is of another kind is misuse of the context */
	g_ctx.input_class = g_a2.cls[3];
	read_rec(&d, KPNP_SHAPE_COMMAND, "00", 0u, KPNP_START_ZERO);
	CHECK_R(d.res, KPNP_E_INVALID);
	teardown();
}

/* Every proper prefix of each record of A.2 is SHORT, and the whole record is read. */
static void test_cut_at_every_byte(void)
{
	static const struct {
		uint32_t shape;
		const char *hexs;
		uint32_t prev;
	} recs[] = {
		{KPNP_SHAPE_PLAYER, PLAYER_HEX, 0u}, {KPNP_SHAPE_ENTITY, ENT5_HEX, 0u},
		{KPNP_SHAPE_ENTITY, ENT9_HEX, 5u}, {KPNP_SHAPE_EVENT, "033E0C020101CB01", 0u},
		{KPNP_SHAPE_CEVENT, "050C03026F6B", 0u}, {KPNP_SHAPE_BASELINE, "05015CC00C50C00101", 0u}};
	size_t i;

	setup();
	for (i = 0u; i < COUNT_OF(recs); i++) {
		dec d;
		size_t k;

		read_rec(&d, recs[i].shape, recs[i].hexs, recs[i].prev, KPNP_START_ZERO);
		CHECK_R(d.res, KPNP_OK);
		for (k = 0u; k < d.n; k++) {
			kpnp_record rec = d.rec;
			kpnp_wval row[KPNP_CLASS_MAX_FIELDS];
			size_t used = 1u;

			memset(&rec, 0, sizeof rec);
			rec.size = (uint32_t)sizeof rec;
			rec.shape = recs[i].shape;
			rec.entity = kpnp_entity_of(recs[i].prev);
			rec.start = KPNP_START_ZERO;
			TEST_CHECK_(kpnp_record_read(kpnp_span_of(d.bytes, k), &g_ctx, &rec, row, &used) == KPNP_E_SHORT &&
			                used == 0u,
			            "record %u cut at %u", (unsigned)i, (unsigned)k);
		}
	}
	teardown();
}

/* The entries of a row past the class's fields are never touched, on a read or on a failed read. */
static void test_row_beyond_fields_untouched(void)
{
	static const char *const hexs[] = {"05 0C 03 02 6F 6B", "05 0C 03 05 6F", "63 0C 03"};
	size_t k;

	setup();
	for (k = 0u; k < COUNT_OF(hexs); k++) {
		dec d;
		size_t i;

		memset(d.row, 0xA5, sizeof d.row);
		d.n = bytes_of(hexs[k], d.bytes);
		memset(&d.rec, 0, sizeof d.rec);
		d.rec.size = (uint32_t)sizeof d.rec;
		d.rec.shape = KPNP_SHAPE_CEVENT;
		d.res = kpnp_record_read(kpnp_span_of(d.bytes, d.n), &g_ctx, &d.rec, d.row, &d.used);
		TEST_CHECK_((k == 0u) == (d.res == KPNP_OK), "read %u: %s", (unsigned)k, kpnp_result_name(d.res));
		for (i = 2u; i < KPNP_CLASS_MAX_FIELDS; i++) {
			TEST_CHECK(d.row[i].v == UINT64_C(0xA5A5A5A5A5A5A5A5) && d.row[i].bytes.n != 0u);
		}
	}
	teardown();
}

/* A record of a class whose names and encodings the client does not know is stepped over field by field. */
static void test_unknown_class_stepped_over(void)
{
	dec d;

	setup();
	read_rec(&d, KPNP_SHAPE_EVENT, "07 3C AC02 0000803F 03000102 05", 0u, KPNP_START_ZERO);
	CHECK_R(d.res, KPNP_OK);
	TEST_CHECK(d.used == d.n && HEAD_IS(&d.rec.head, 2, 3, 4, 5));
	/* Section 15: the three unknown fields (forms 0, 1 and 2) are read and not stored; the known one is */
	TEST_CHECK(d.row[0].v == 0u && d.row[1].v == 0u && d.row[3].v == 5u);
	TEST_CHECK(d.row[2].bytes.n == 0u && d.row[2].v == 0u);
	/* a field that is not sent keeps the start: nothing is checked, nothing is dropped */
	read_rec(&d, KPNP_SHAPE_EVENT, "07 20 05", 0u, KPNP_START_ZERO);
	CHECK_R(d.res, KPNP_OK);
	TEST_CHECK(d.row[0].v == 0u && d.row[3].v == 5u);
	teardown();
}

/* A head of 257 bits (a 255-field class, all present) takes 37 bytes. */
static void test_head_of_255_fields(void)
{
	dec d;
	size_t i;
	uint8_t want[BYTES_MAX];
	uint8_t out[BYTES_MAX];
	size_t len = 0u;

	setup();
	/* class 8, then the head: bits 2 to 256 set, seven to a byte, then the values 0, 3, 6 ... mod 100 */
	want[0] = 8u;
	for (i = 0u; i < 37u; i++) {
		unsigned bits = i == 0u ? 0x7Cu : (i == 36u ? 0x1Fu : 0x7Fu);

		want[1u + i] = (uint8_t)(bits | (i < 36u ? 0x80u : 0u));
	}
	for (i = 0u; i < BIG_FIELDS; i++) {
		want[38u + i] = (uint8_t)(i * 3u % 100u);
	}
	memcpy(d.bytes, want, 38u + BIG_FIELDS);
	d.n = 38u + BIG_FIELDS;
	read_bytes(&d, KPNP_SHAPE_CEVENT, 0u, KPNP_START_ZERO);
	CHECK_R(d.res, KPNP_OK);
	TEST_CHECK(d.used == 38u + BIG_FIELDS && kpnp_bits_highest(&d.rec.head) == 257u);
	for (i = 0u; i < BIG_FIELDS; i++) {
		TEST_CHECK_(d.row[i].v == i * 3u % 100u, "field %u", (unsigned)i);
	}
	CHECK_R(kpnp_record_write(&d.rec, g_t.extra[1], NULL, d.row, kpnp_mspan_of(out, sizeof out), &len), KPNP_OK);
	TEST_CHECK(len == d.n && memcmp(out, want, len) == 0);
	teardown();
}

/* ---- the last field's bit, at the boundary ---- */

static void test_head_boundaries(void)
{
	dec d;

	setup();
	/* class 1 has 8 fields: bit 9 is the last, and "parts" (form 2, greatest length 64) is that field */
	read_rec(&d, KPNP_SHAPE_ENTITY, "01 8204 02 03 616263", 0u, KPNP_START_ZERO);
	CHECK_R(d.res, KPNP_OK);
	TEST_CHECK(HEAD_IS(&d.rec.head, 1, 9) && d.row[7].bytes.n == 3u && memcmp(d.row[7].bytes.p, "abc", 3u) == 0);
	/* a length of 64 waits for its bytes; one of 65 is a value out of range, found before they are awaited */
	read_rec(&d, KPNP_SHAPE_ENTITY, "01 8204 02 40", 0u, KPNP_START_ZERO);
	CHECK_R(d.res, KPNP_E_SHORT);
	read_rec(&d, KPNP_SHAPE_ENTITY, "01 8204 02 41", 0u, KPNP_START_ZERO);
	CHECK_R(d.res, KPNP_E_RANGE);
	/* an event with nothing present holds its default row */
	read_rec(&d, KPNP_SHAPE_EVENT, "03 00", 0u, KPNP_START_ZERO);
	CHECK_R(d.res, KPNP_OK);
	TEST_CHECK(ROW_IS(d.row, 0u, 0u, 0u, 255u, 64u) && d.used == 2u);
	teardown();
}

/* ---- what the writer refuses ---- */

typedef struct bad_write {
	const char *what;
	uint32_t shape;
	uint32_t cls;                /* A.2 class number */
	unsigned bits[6];
	size_t n_bits;
	uint64_t step;
	uint64_t ref;
	uint32_t entity;
	uint32_t start;              /* KPNP_START_*; 0: zero */
} bad_write;

static const bad_write bad_writes[] = {
	{"entity: removal with a field", KPNP_SHAPE_ENTITY, 1u, {0, 2}, 2u, 1u, 0u, 0u, 0u},
	{"entity: removal with ref", KPNP_SHAPE_ENTITY, 1u, {0, 1}, 2u, 1u, 2u, 0u, 0u},
	{"entity: a bit beyond the fields", KPNP_SHAPE_ENTITY, 1u, {1, 10}, 2u, 1u, 2u, 0u, 0u},
	{"entity: step zero", KPNP_SHAPE_ENTITY, 1u, {1}, 1u, 0u, 2u, 0u, 0u},
	{"entity: ref names another class", KPNP_SHAPE_ENTITY, 1u, {1}, 1u, 1u, 4u, 0u, 0u},
	{"entity: a class of kind 2", KPNP_SHAPE_ENTITY, 2u, {1, 2}, 2u, 1u, 4u, 0u, 0u},
	{"entity: no ref, and no start", KPNP_SHAPE_ENTITY, 1u, {2}, 1u, 1u, 0u, 0u, KPNP_START_BASE},
	{"entity: odd ref, and no start", KPNP_SHAPE_ENTITY, 1u, {1, 2}, 2u, 1u, 3u, 0u, KPNP_START_BASELINE},
	{"player: bit 0", KPNP_SHAPE_PLAYER, 2u, {0}, 1u, 0u, 0u, 0u, 0u},
	{"player: odd ref", KPNP_SHAPE_PLAYER, 2u, {1}, 1u, 0u, 5u, 0u, 0u},
	{"player: a bit beyond the fields", KPNP_SHAPE_PLAYER, 2u, {1, 7}, 2u, 0u, 4u, 0u, 0u},
	{"player: no ref, and no start", KPNP_SHAPE_PLAYER, 2u, {2}, 1u, 0u, 0u, 0u, KPNP_START_BASE},
	{"event: bit 0", KPNP_SHAPE_EVENT, 3u, {0}, 1u, 0u, 0u, 0u, 0u},
	{"event: a bit beyond the fields", KPNP_SHAPE_EVENT, 3u, {7}, 1u, 0u, 0u, 0u, 0u},
	{"event: a class of kind 5", KPNP_SHAPE_EVENT, 5u, {2}, 1u, 0u, 0u, 0u, 0u},
	{"client event: bit 1", KPNP_SHAPE_CEVENT, 5u, {1}, 1u, 0u, 3u, 0u, 0u},
	{"client event: bit 0", KPNP_SHAPE_CEVENT, 5u, {0}, 1u, 0u, 0u, 0u, 0u},
	{"command: bit 1", KPNP_SHAPE_COMMAND, 4u, {1}, 1u, 0u, 0u, 0u, 0u},
	{"command: a bit beyond the fields", KPNP_SHAPE_COMMAND, 4u, {6}, 1u, 0u, 0u, 0u, 0u},
	{"command: after one, and no start", KPNP_SHAPE_COMMAND, 4u, {2}, 1u, 0u, 0u, 0u, KPNP_START_PREVIOUS},
	{"baseline: entity 0", KPNP_SHAPE_BASELINE, 1u, {2}, 1u, 0u, 0u, 0u, 0u},
	{"baseline: bit 0", KPNP_SHAPE_BASELINE, 1u, {0}, 1u, 0u, 0u, 5u, 0u},
	{"baseline: bit 1", KPNP_SHAPE_BASELINE, 1u, {1}, 1u, 0u, 2u, 5u, 0u},
};

static void test_writer_refusals(void)
{
	size_t i;

	setup();
	for (i = 0u; i < COUNT_OF(bad_writes); i++) {
		const bad_write *c = &bad_writes[i];
		kpnp_record rec;
		kpnp_wval row[KPNP_CLASS_MAX_FIELDS];
		uint8_t buf[BYTES_MAX];
		size_t len = 7u;
		size_t k;

		memset(row, 0, sizeof row);
		memset(buf, KPNP_TEST_GUARD, sizeof buf);
		memset(&rec, 0, sizeof rec);
		rec.size = (uint32_t)sizeof rec;
		rec.shape = c->shape;
		rec.start = c->start != 0u ? c->start : KPNP_START_ZERO;
		rec.step = c->step;
		rec.ref = c->ref;
		rec.entity = kpnp_entity_of(c->entity);
		for (k = 0u; k < c->n_bits; k++) {
			kpnp_bits_set(&rec.head, c->bits[k]);
		}
		TEST_CHECK_(kpnp_record_write(&rec, g_a2.cls[c->cls], NULL, row, kpnp_mspan_of(buf, sizeof buf), &len) ==
		                KPNP_E_INVALID,
		            "%s", c->what);
		TEST_CHECK_(len == 0u && buf[0] == KPNP_TEST_GUARD, "%s: wrote something", c->what);
		if (c->start != 0u) {
			kpnp_bits h;

			TEST_CHECK_(kpnp_record_diff(&rec, g_a2.cls[c->cls], NULL, row, &h) == KPNP_E_INVALID, "%s: diff", c->what);
			TEST_CHECK_(kpnp_record_sent(&rec, g_a2.cls[c->cls], NULL, row, row) == KPNP_E_INVALID, "%s: sent",
			            c->what);
		}
	}
	teardown();
}

/* A value its field cannot send: a "parts" of 65 bytes (the greatest length is 64). A removal writes no value. */
static void test_writer_refuses_values(void)
{
	static uint8_t blob[65];
	kpnp_record rec;
	kpnp_wval row[KPNP_CLASS_MAX_FIELDS];
	uint8_t buf[BYTES_MAX];
	size_t len;

	setup();
	memset(row, 0, sizeof row);
	memset(&rec, 0, sizeof rec);
	rec.size = (uint32_t)sizeof rec;
	rec.shape = KPNP_SHAPE_ENTITY;
	rec.step = 1u;
	rec.ref = 2u;
	kpnp_bits_set(&rec.head, 1u);
	kpnp_bits_set(&rec.head, 9u);
	row[7].bytes = kpnp_span_of(blob, 65u);
	CHECK_R(kpnp_record_write(&rec, g_a2.cls[1], NULL, row, kpnp_mspan_of(buf, sizeof buf), &len), KPNP_E_INVALID);
	row[7].bytes = kpnp_span_of(blob, 64u);
	CHECK_R(kpnp_record_write(&rec, g_a2.cls[1], NULL, row, kpnp_mspan_of(buf, sizeof buf), &len), KPNP_OK);
	TEST_CHECK(len == 1u + 2u + 1u + 1u + 64u);
	/* a head of bit 0 alone is a removal: nothing follows it, whatever the row holds */
	memset(&rec.head, 0, sizeof rec.head);
	kpnp_bits_set(&rec.head, 0u);
	CHECK_R(kpnp_record_write(&rec, g_a2.cls[1], NULL, row, kpnp_mspan_of(buf, sizeof buf), &len), KPNP_OK);
	TEST_CHECK(len == 2u && buf[0] == 1u && buf[1] == 1u);
	teardown();
}

/* A removal needs no class; any other record does. */
static void test_removal_without_class(void)
{
	kpnp_record rec;
	kpnp_wval row[KPNP_CLASS_MAX_FIELDS];
	uint8_t buf[BYTES_MAX];
	size_t len = 0u;

	memset(row, 0, sizeof row);
	memset(&rec, 0, sizeof rec);
	rec.size = (uint32_t)sizeof rec;
	rec.shape = KPNP_SHAPE_ENTITY;
	rec.start = KPNP_START_BASE;
	rec.step = 5u;
	kpnp_bits_set(&rec.head, 0u);
	CHECK_R(kpnp_record_write(&rec, NULL, NULL, row, kpnp_mspan_of(buf, sizeof buf), &len), KPNP_OK);
	TEST_CHECK(len == 2u && buf[0] == 5u && buf[1] == 1u);
	kpnp_bits_set(&rec.head, 2u);
	CHECK_R(kpnp_record_write(&rec, NULL, NULL, row, kpnp_mspan_of(buf, sizeof buf), &len), KPNP_E_INVALID);
}

/* A record the writer refuses, for its value after the head was written or for its room, leaves the writer as it
   was: the bytes before it and the position are the same, and a mark taken before it takes the error away. */
static void test_writer_unchanged_on_refusal(void)
{
	static uint8_t blob[65];
	kpnp_record rec;
	kpnp_wval row[KPNP_CLASS_MAX_FIELDS];
	uint8_t buf[BYTES_MAX];
	kpnp_writer w;
	kpnp_writer_mark mark;

	setup();
	memset(row, 0, sizeof row);
	memset(&rec, 0, sizeof rec);
	rec.size = (uint32_t)sizeof rec;
	rec.shape = KPNP_SHAPE_ENTITY;
	rec.step = 1u;
	rec.ref = 2u;
	kpnp_bits_set(&rec.head, 1u);
	kpnp_writer_init(&w, kpnp_mspan_of(buf, 10u));
	kpnp_rec_write(&w, &rec, g_a2.cls[1], NULL, row);
	CHECK_R(kpnp_writer_result(&w), KPNP_OK);
	TEST_CHECK(kpnp_writer_written(&w).n == 3u);
	mark = kpnp_writer_save(&w);
	/* a value its field cannot send, found after the head and the ref are written */
	kpnp_bits_set(&rec.head, 9u);
	row[7].bytes = kpnp_span_of(blob, 65u);
	kpnp_rec_write(&w, &rec, g_a2.cls[1], NULL, row);
	CHECK_R(kpnp_writer_result(&w), KPNP_E_INVALID);
	TEST_CHECK(kpnp_writer_written(&w).n == 3u && memcmp(buf, "\x01\x02\x02", 3u) == 0);
	/* a record that does not fit leaves the position, and a mark taken before it takes the error away */
	kpnp_writer_init(&w, kpnp_mspan_of(buf, 10u));
	memset(&rec.head, 0, sizeof rec.head);
	kpnp_bits_set(&rec.head, 1u);
	kpnp_rec_write(&w, &rec, g_a2.cls[1], NULL, row);
	mark = kpnp_writer_save(&w);
	row[7].bytes = kpnp_span_of(blob, 64u);
	kpnp_bits_set(&rec.head, 9u);
	kpnp_rec_write(&w, &rec, g_a2.cls[1], NULL, row);
	CHECK_R(kpnp_writer_result(&w), KPNP_E_BUFFER);
	TEST_CHECK(kpnp_writer_written(&w).n == 3u);
	kpnp_writer_rewind(&w, mark);
	memset(&rec.head, 0, sizeof rec.head);
	kpnp_bits_set(&rec.head, 1u);
	kpnp_rec_write(&w, &rec, g_a2.cls[1], NULL, row);
	CHECK_R(kpnp_writer_result(&w), KPNP_OK);
	TEST_CHECK(kpnp_writer_written(&w).n == 6u);
	teardown();
}

/* A record that does not fit is KPNP_E_BUFFER at every room under its length, and fits at its length. */
static void test_buffer_every_length(void)
{
	dec d;
	uint8_t buf[BYTES_MAX];
	size_t len;
	size_t room;

	setup();
	read_rec(&d, KPNP_SHAPE_ENTITY, ENT9_HEX, 5u, KPNP_START_ZERO);
	CHECK_R(d.res, KPNP_OK);
	for (room = 0u; room < d.n; room++) {
		len = 99u;
		memset(buf, KPNP_TEST_GUARD, sizeof buf);
		TEST_CHECK_(kpnp_record_write(&d.rec, g_a2.cls[1], NULL, d.row, kpnp_mspan_of(buf, room), &len) ==
		                KPNP_E_BUFFER &&
		                len == 0u && buf[room] == KPNP_TEST_GUARD,
		            "room %u", (unsigned)room);
	}
	CHECK_R(kpnp_record_write(&d.rec, g_a2.cls[1], NULL, d.row, kpnp_mspan_of(buf, d.n), &len), KPNP_OK);
	TEST_CHECK(len == d.n);
	teardown();
}

/* ---- diff and sent ---- */

static void test_diff_by_form(void)
{
	kpnp_record rec;
	kpnp_wval start[KPNP_CLASS_MAX_FIELDS];
	kpnp_wval row[KPNP_CLASS_MAX_FIELDS];
	kpnp_bits h;
	static const uint8_t ab[] = {'a', 'b'};
	static const uint8_t ab2[] = {'a', 'b'};

	setup();
	memset(&rec, 0, sizeof rec);
	rec.size = (uint32_t)sizeof rec;
	rec.shape = KPNP_SHAPE_ENTITY;
	memset(start, 0, sizeof start);
	memset(row, 0, sizeof row);
	CHECK_R(kpnp_record_diff(&rec, g_a2.cls[1], start, row, &h), KPNP_OK);
	TEST_CHECK(HEAD_NONE(&h));
	/* an angle that differs by whole turns is the same angle; -0 and +0 are two values of a binary32; two byte runs
	   are the same when their bytes are */
	start[3].v = 5u;
	row[3].v = 5u + 65536u;
	start[6].v = 0u;
	row[6].v = 0x80000000u;
	start[7].bytes = kpnp_span_of(ab, 2u);
	row[7].bytes = kpnp_span_of(ab2, 2u);
	CHECK_R(kpnp_record_diff(&rec, g_a2.cls[1], start, row, &h), KPNP_OK);
	TEST_CHECK(HEAD_IS(&h, 8));
	row[3].v = 6u;
	row[7].bytes = kpnp_span_of(ab2, 1u);
	CHECK_R(kpnp_record_diff(&rec, g_a2.cls[1], start, row, &h), KPNP_OK);
	TEST_CHECK(HEAD_IS(&h, 5, 8, 9));
	/* the head given is replaced, not added to */
	kpnp_bits_set(&h, 200u);
	CHECK_R(kpnp_record_diff(&rec, g_a2.cls[1], start, row, &h), KPNP_OK);
	TEST_CHECK(HEAD_IS(&h, 5, 8, 9));
	/* a class of another kind than the shape's is misuse */
	CHECK_R(kpnp_record_diff(&rec, g_a2.cls[2], start, row, &h), KPNP_E_INVALID);
	CHECK_R(kpnp_record_sent(&rec, g_a2.cls[2], start, row, row), KPNP_E_INVALID);
	teardown();
}

/* The fields past a class's count are neither looked at by diff nor written by sent. */
static void test_diff_and_sent_touch_only_the_class(void)
{
	kpnp_record rec;
	kpnp_wval start[KPNP_CLASS_MAX_FIELDS];
	kpnp_wval row[KPNP_CLASS_MAX_FIELDS];
	kpnp_wval sent[KPNP_CLASS_MAX_FIELDS];
	kpnp_bits h;
	size_t i;

	setup();
	memset(&rec, 0, sizeof rec);
	rec.size = (uint32_t)sizeof rec;
	rec.shape = KPNP_SHAPE_CEVENT;
	memset(start, 0, sizeof start);
	memset(row, 0, sizeof row);
	memset(sent, 0xA5, sizeof sent);
	row[0].v = 9u;
	row[5].v = 77u; /* past class 5's two fields: not a difference of this class */
	CHECK_R(kpnp_record_diff(&rec, g_a2.cls[5], start, row, &h), KPNP_OK);
	TEST_CHECK(HEAD_IS(&h, 2));
	CHECK_R(kpnp_record_sent(&rec, g_a2.cls[5], NULL, row, sent), KPNP_OK);
	TEST_CHECK(sent[0].v == 9u);
	for (i = 2u; i < KPNP_CLASS_MAX_FIELDS; i++) {
		TEST_CHECK(sent[i].v == UINT64_C(0xA5A5A5A5A5A5A5A5));
	}
	teardown();
}

/* An entity number is 32 bits: with no limit in the way, the step that passes 2^32 - 1 is refused by that rule. */
static void test_entity_past_32_bits(void)
{
	dec d;

	setup();
	g_ctx.max_entities = UINT64_MAX;
	read_rec(&d, KPNP_SHAPE_ENTITY, "FFFFFFFF0F 02 02", 0u, KPNP_START_ZERO);
	CHECK_R(d.res, KPNP_OK);
	TEST_CHECK(d.rec.entity.v == UINT32_MAX && d.rec.step == UINT32_MAX);
	read_rec(&d, KPNP_SHAPE_ENTITY, "01 02 02", UINT32_MAX, KPNP_START_ZERO);
	CHECK_R(d.res, KPNP_E_RANGE);
	read_rec(&d, KPNP_SHAPE_ENTITY, "FFFFFFFF0F 02 02", 1u, KPNP_START_ZERO);
	CHECK_R(d.res, KPNP_E_RANGE);
	read_rec(&d, KPNP_SHAPE_ENTITY, "8080808010 02 02", 0u, KPNP_START_ZERO);
	CHECK_R(d.res, KPNP_E_RANGE);
	teardown();
}

/* Only an entity record has a "step": a record of another shape reads with a step of zero, whatever rec held. */
static void test_step_only_for_entity_records(void)
{
	static const uint8_t event[] = {0x03, 0x1C, 0x01, 0x05, 0x02};
	kpnp_record rec;
	kpnp_wval row[KPNP_CLASS_MAX_FIELDS];
	size_t used = 0u;

	setup();
	memset(&rec, 0, sizeof rec);
	memset(row, 0, sizeof row);
	rec.size = (uint32_t)sizeof rec;
	rec.shape = KPNP_SHAPE_EVENT;
	rec.step = 7u;
	CHECK_R(kpnp_record_read(kpnp_span_of(event, sizeof event), &g_ctx, &rec, row, &used), KPNP_OK);
	TEST_CHECK(rec.step == 0u && used == sizeof event);
	teardown();
}

TEST_LIST = {
	{"a2_entity_records", test_a2_entity_records},
	{"a2_player_record", test_a2_player_record},
	{"player_record_start", test_player_record_start},
	{"player_head_bit_zero", test_player_head_bit_zero},
	{"a2_lone_record", test_a2_lone_record},
	{"a2_removal", test_a2_removal},
	{"ref_replaces_the_base", test_ref_replaces_the_base},
	{"a2_created_entity", test_a2_created_entity},
	{"start_row", test_start_row},
	{"event_field_starts_at_zero", test_event_field_starts_at_zero},
	{"event_field_from_baseline", test_event_field_from_baseline},
	{"event_field_of_player_class", test_event_field_of_player_class},
	{"a2_event_records", test_a2_event_records},
	{"a2_client_event_record", test_a2_client_event_record},
	{"a2_commands", test_a2_commands},
	{"baseline_record", test_baseline_record},
	{"rejects", test_rejects},
	{"command_without_input_class", test_command_without_input_class},
	{"cut_at_every_byte", test_cut_at_every_byte},
	{"row_beyond_fields_untouched", test_row_beyond_fields_untouched},
	{"unknown_class_stepped_over", test_unknown_class_stepped_over},
	{"head_of_255_fields", test_head_of_255_fields},
	{"head_boundaries", test_head_boundaries},
	{"writer_refusals", test_writer_refusals},
	{"writer_refuses_values", test_writer_refuses_values},
	{"removal_without_class", test_removal_without_class},
	{"writer_unchanged_on_refusal", test_writer_unchanged_on_refusal},
	{"buffer_every_length", test_buffer_every_length},
	{"diff_by_form", test_diff_by_form},
	{"diff_and_sent_touch_only_the_class", test_diff_and_sent_touch_only_the_class},
	{"entity_past_32_bits", test_entity_past_32_bits},
	{"step_only_for_entity_records", test_step_only_for_entity_records},
	{NULL, NULL}};
