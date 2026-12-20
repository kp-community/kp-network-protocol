/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.fields: one value of one field by form and encoding (codec/kpnp_fields.h; RFC 7.3, 7.4). */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_bytes.h"
#include "base/kpnp_count.h"
#include "base/kpnp_names.h"
#include "codec/kpnp_fields.h"
#include "kpnp/registry.h"
#include "kpnp_test_a2.h"
#include "kpnp_test_arena.h"
#include "kpnp_test_row.h"
#include "kpnp_test_guard.h"
#include "kpnp_test_rand.h"
#include "kpnp_test_result.h"

#define ARENA_BYTES 65536u
#define PUT_BYTES 32u
#define ROOM (PUT_BYTES - 1u)  /* the writer's room: one guard byte stays after it */
#define SIGN64 (UINT64_C(1) << 63)
#define BITS_ONE 0x3F800000u
#define BITS_NAN 0x7FC00000u
#define BITS_INF 0x7F800000u
#define BITS_NEG_INF 0xFF800000u
#define BITS_NEG_ZERO 0x80000000u

static uint8_t g_block[ARENA_BYTES];
static kpnp_arena g_arena;
static kpnp_a2 g_a2;
static kpnp_fielddef g_fields[4];

static void setup(void)
{
	kpnp_arena_config cfg = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_block, sizeof g_block), NULL);

	kpnp_a2_init(&g_a2);
	kpnp_test_arena_start(&g_arena);
	TEST_ASSERT(kpnp_arena_init(&g_arena, &cfg) == KPNP_OK);
}

/* ---- fields and values ---- */

/* A field of the form and encoding with no registry entry: what a class gives a name it does not know. known is
   whether this document defines the encoding (7.3). */
static kpnp_lfield plain(uint64_t form, uint64_t enc, uint64_t param)
{
	kpnp_lfield f;

	memset(&f, 0, sizeof f);
	f.form = form;
	f.enc = enc;
	f.param = param;
	f.known = kpnp_reg_encoding_find(form, enc) != NULL;
	return f;
}

static kpnp_wval blob(const void *p, size_t n)
{
	kpnp_wval w;

	w.v = 0u;
	w.bytes = kpnp_span_of(p, n);
	return w;
}

static void put_u32(uint8_t *b, uint32_t v)
{
	b[0] = (uint8_t)v;
	b[1] = (uint8_t)(v >> 8);
	b[2] = (uint8_t)(v >> 16);
	b[3] = (uint8_t)(v >> 24);
}

/* One read of n bytes against start: the result, the value, and the reader after it. */
typedef struct got {
	kpnp_result res;
	kpnp_wval val;
	size_t pos;
	bool at_end;
	kpnp_result state;  /* the reader's own result after the read */
} got;

static got read_one(const kpnp_lfield *f, uint64_t max_entities, kpnp_wval start, const uint8_t *b, size_t n)
{
	kpnp_reader r;
	got g;

	kpnp_reader_init(&r, kpnp_span_of(b, n));
	g.val = start;
	g.res = kpnp_field_read(&r, f, max_entities, &g.val, NULL);
	g.pos = kpnp_reader_pos(&r);
	g.at_end = kpnp_reader_at_end(&r);
	g.state = kpnp_reader_result(&r);
	return g;
}

/* What kpnp_field_write puts down: the writer's result and the bytes. A guard byte after the room shows that nothing
   is written past it. */
typedef struct put {
	kpnp_result res;
	uint8_t b[PUT_BYTES];
	size_t n;
} put;

static put write_one(const kpnp_lfield *f, kpnp_wval start, kpnp_wval val, size_t room)
{
	put p;
	kpnp_writer w;

	TEST_ASSERT(room <= ROOM);
	memset(p.b, KPNP_TEST_GUARD, sizeof p.b);
	kpnp_writer_init(&w, kpnp_mspan_of(p.b, room));
	kpnp_field_write(&w, f, &start, &val);
	p.res = kpnp_writer_result(&w);
	p.n = kpnp_writer_written(&w).n;
	TEST_CHECK(p.b[room] == KPNP_TEST_GUARD);
	return p;
}

static bool bytes_are(const put *p, const uint8_t *want, size_t n)
{
	return p->res == KPNP_OK && p->n == n && memcmp(p->b, want, n) == 0;
}

/* A row of a table: from start, value is sent as bytes[0..n). */
typedef struct vec {
	uint64_t start;
	uint64_t value;
	uint8_t bytes[12];
	size_t n;
} vec;
#define V(s, v, ...) {(s), (v), {__VA_ARGS__}, sizeof((uint8_t[]){__VA_ARGS__})}

/* Writes each row's value, reads the bytes back, and makes the writer's room one byte short. */
static void run_vecs(const kpnp_lfield *f, uint64_t max_entities, const vec *rows, size_t count)
{
	size_t i;

	for (i = 0u; i < count; i++) {
		const vec *v = &rows[i];
		put p = write_one(f, kpnp_test_num(v->start), kpnp_test_num(v->value), ROOM);
		got g = read_one(f, max_entities, kpnp_test_num(v->start), v->bytes, v->n);
		put tight = write_one(f, kpnp_test_num(v->start), kpnp_test_num(v->value), v->n - 1u);

		TEST_CHECK_(bytes_are(&p, v->bytes, v->n), "row %u: written bytes", (unsigned)i);
		TEST_CHECK_(g.res == KPNP_OK && g.val.v == v->value && g.at_end, "row %u: read %s %llu", (unsigned)i,
		            kpnp_result_name(g.res), (unsigned long long)g.val.v);
		TEST_CHECK_(tight.res == KPNP_E_BUFFER && tight.n == 0u, "row %u: one byte short", (unsigned)i);
	}
}

/* A class of kind `kind` holding the fields given, compiled into the fixture's arena (setup first). */
static const kpnp_class *compile_class(uint64_t kind, const char *class_name, size_t n, const kpnp_a2_field *fields)
{
	kpnp_classdef d;
	const kpnp_class *c;
	size_t i;

	TEST_ASSERT(n <= COUNT_OF(g_fields));
	for (i = 0u; i < n; i++) {
		memset(&g_fields[i], 0, sizeof g_fields[i]);
		g_fields[i].size = (uint32_t)sizeof g_fields[i];
		g_fields[i].form = fields[i].form;
		g_fields[i].enc = fields[i].enc;
		g_fields[i].param = fields[i].param;
		g_fields[i].flags = fields[i].flags;
		TEST_ASSERT(kpnp_name_from_cstr(fields[i].name, &g_fields[i].name) == KPNP_OK);
	}
	memset(&d, 0, sizeof d);
	d.size = (uint32_t)sizeof d;
	d.id = kpnp_class_id_of(1u);
	d.kind = kind;
	d.rate = kind == KPNP_KIND_CLIENT_EVENT ? 1u : 0u;
	d.fields = g_fields;
	d.field_count = n;
	TEST_ASSERT(kpnp_name_from_cstr(class_name, &d.name) == KPNP_OK);
	CHECK_R(kpnp_class_compile(&d, &g_a2.env, &g_arena, &c), KPNP_OK);
	return c;
}

/* The one field of a class of kind `kind`: a form 1 field of that name. */
static const kpnp_lfield *compile_real(uint64_t kind, const char *class_name, const char *name, uint64_t flags)
{
	const kpnp_a2_field field = {name, 1u, 0u, 0u, flags};

	setup();
	return kpnp_class_lfield(compile_class(kind, class_name, 1u, &field), 0u);
}

/* ---- the encodings of form 0 ---- */

/* 7.3 encoding 0: an unsigned integer, and the start is replaced. */
static void enc0_table(void)
{
	static const vec rows[] = {
		V(0, 0, 0x00),
		V(0, 127, 0x7F),
		V(0, 128, 0x80, 0x01),
		V(99, 128, 0x80, 0x01),
		V(0, UINT64_MAX, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01),
	};
	kpnp_lfield f = plain(0u, 0u, 0u);

	run_vecs(&f, 0u, rows, COUNT_OF(rows));
}

/* 7.3 encoding 1: a signed integer, zigzag; the start is replaced. */
static void enc1_table(void)
{
	static const vec rows[] = {
		V(0, SIGN64, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01),
		V(0, UINT64_MAX, 0x01),
		V(7, UINT64_MAX, 0x01),
		V(0, 0, 0x00),
		V(0, 1, 0x02),
		V(0, SIGN64 - 1u, 0xFE, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01),
	};
	kpnp_lfield f = plain(0u, 1u, 0u);

	run_vecs(&f, 0u, rows, COUNT_OF(rows));
}

/* 7.3 encoding 2: the zigzag difference from the start, the sum modulo 2^64. */
static void enc2_table(void)
{
	static const vec rows[] = {
		V(0, 0, 0x00),
		V(10, 7, 0x05),
		V(7, 10, 0x06),
		V(0, SIGN64, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01),
		V(SIGN64, 0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01),
		V(UINT64_MAX, 0, 0x02),
		V(0, UINT64_MAX, 0x01),
		V(UINT64_MAX, UINT64_MAX, 0x00),
		V(1000, 1128, 0x80, 0x02),
	};
	kpnp_lfield f = plain(0u, 2u, 8u);

	run_vecs(&f, 0u, rows, COUNT_OF(rows));
}

/* 7.3 encoding 3, REQ-FORM-007: the difference reduced to the half turn either side, the half turn sent as -M/2; the
   receiver takes (start + value) modulo M and accepts any value. */
static void enc3_table(void)
{
	static const vec rows8[] = {
		V(0, 0, 0x00),
		V(0, 128, 0xFF, 0x01),
		V(0, 127, 0xFE, 0x01),
		V(0, 255, 0x01),
		V(200, 10, 0x84, 0x01),
		V(255, 0, 0x02),
		V(128, 0, 0xFF, 0x01),
	};
	static const vec rows16[] = {
		V(0, 32768, 0xFF, 0xFF, 0x03),
		V(0, 32767, 0xFE, 0xFF, 0x03),
		V(65535, 1, 0x04),
		V(100, 100, 0x00),
	};
	static const vec rows32[] = {
		V(0, UINT64_C(2147483648), 0xFF, 0xFF, 0xFF, 0xFF, 0x0F),
		V(0, UINT64_C(4294967295), 0x01),
		V(UINT64_C(4294967295), 1, 0x04),
	};
	static const uint8_t sent_1000[] = {0xD0, 0x0F};
	static const uint8_t sent_min[] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01};
	kpnp_lfield f8 = plain(0u, 3u, 8u);
	kpnp_lfield f16 = plain(0u, 3u, 16u);
	kpnp_lfield f32 = plain(0u, 3u, 32u);
	got g;

	run_vecs(&f8, 0u, rows8, COUNT_OF(rows8));
	run_vecs(&f16, 0u, rows16, COUNT_OF(rows16));
	run_vecs(&f32, 0u, rows32, COUNT_OF(rows32));
	/* any value is accepted, however far it turns */
	g = read_one(&f8, 0u, kpnp_test_num(5u), sent_1000, sizeof sent_1000);
	TEST_CHECK(g.res == KPNP_OK && g.val.v == ((5u + 1000u) & 255u) && g.at_end);
	g = read_one(&f8, 0u, kpnp_test_num(3u), sent_min, sizeof sent_min);
	TEST_CHECK(g.res == KPNP_OK && g.val.v == 3u);
	g = read_one(&f32, 0u, kpnp_test_num(UINT64_C(0xFFFFFFFF)), sent_1000, sizeof sent_1000);
	TEST_CHECK(g.res == KPNP_OK && g.val.v == 999u);
}

/* 7.3 encoding 4, REQ-FORM-001: an index below the table's entries, or 0 for none. */
static void enc4_table(void)
{
	static const uint8_t b0[] = {0x00}, b1[] = {0x01}, b7[] = {0x07}, b8[] = {0x08}, b200[] = {0xC8, 0x01};
	kpnp_lfield f = plain(0u, 4u, 1u);
	got g;
	put p;

	f.table_entries = 8u;
	g = read_one(&f, 0u, kpnp_test_num(5u), b7, 1u);
	TEST_CHECK(g.res == KPNP_OK && g.val.v == 7u && g.at_end);
	g = read_one(&f, 0u, kpnp_test_num(5u), b0, 1u);
	TEST_CHECK(g.res == KPNP_OK && g.val.v == 0u);
	g = read_one(&f, 0u, kpnp_test_num(5u), b8, 1u);
	TEST_CHECK_(g.res == KPNP_E_RANGE && g.val.v == 5u, "entries: %s", kpnp_result_name(g.res));
	g = read_one(&f, 0u, kpnp_test_num(5u), b200, 2u);
	TEST_CHECK(g.res == KPNP_E_RANGE);
	/* the writer does not check the limit: that is the server's */
	p = write_one(&f, kpnp_test_num(0u), kpnp_test_num(8u), 4u);
	TEST_CHECK(bytes_are(&p, b8, 1u));
	f.table_entries = 1u;
	g = read_one(&f, 0u, kpnp_test_num(0u), b1, 1u);
	TEST_CHECK(g.res == KPNP_E_RANGE);
	f.table_entries = 2u;
	g = read_one(&f, 0u, kpnp_test_num(0u), b1, 1u);
	TEST_CHECK(g.res == KPNP_OK && g.val.v == 1u);
}

/* 7.3 encoding 4, REQ-FORM-001: zero means none even in a table of no entries, which holds no index. */
static void none_in_empty_table(void)
{
	static const uint8_t b0[] = {0x00}, b1[] = {0x01};
	kpnp_lfield f = plain(0u, 4u, 1u);
	got g;

	f.table_entries = 0u;
	g = read_one(&f, 0u, kpnp_test_num(9u), b0, 1u);
	TEST_CHECK(g.res == KPNP_OK && g.val.v == 0u);
	g = read_one(&f, 0u, kpnp_test_num(9u), b1, 1u);
	TEST_CHECK(g.res == KPNP_E_RANGE);
}

/* 7.3 encoding 5, REQ-FORM-002, REQ-FORM-008: an entity number below max_entities, or 0 for none; the param is
   ignored. */
static void enc5_table(void)
{
	static const uint8_t b0[] = {0x00}, b99[] = {0x63}, b100[] = {0x64}, b1[] = {0x01};
	kpnp_lfield f = plain(0u, 5u, 0u);
	kpnp_lfield odd = plain(0u, 5u, 77u);
	got g;

	g = read_one(&f, 100u, kpnp_test_num(4u), b99, 1u);
	TEST_CHECK(g.res == KPNP_OK && g.val.v == 99u && g.at_end);
	g = read_one(&f, 100u, kpnp_test_num(4u), b100, 1u);
	TEST_CHECK(g.res == KPNP_E_RANGE);
	g = read_one(&f, 100u, kpnp_test_num(4u), b0, 1u);
	TEST_CHECK(g.res == KPNP_OK && g.val.v == 0u);
	g = read_one(&f, 0u, kpnp_test_num(4u), b0, 1u);
	TEST_CHECK(g.res == KPNP_OK && g.val.v == 0u);
	g = read_one(&f, 0u, kpnp_test_num(4u), b1, 1u);
	TEST_CHECK(g.res == KPNP_E_RANGE);
	g = read_one(&odd, 100u, kpnp_test_num(4u), b99, 1u);
	TEST_CHECK(g.res == KPNP_OK && g.val.v == 99u);
}

/* ---- form 1 ---- */

/* 7.3 form 1: four bytes, little-endian, any 32 bits in a field with no registry entry. */
static void form1_table(void)
{
	static const struct {
		uint32_t bits;
		uint8_t b[4];
	} rows[] = {
		{BITS_ONE, {0x00, 0x00, 0x80, 0x3F}},      {BITS_NAN, {0x00, 0x00, 0xC0, 0x7F}},
		{BITS_INF, {0x00, 0x00, 0x80, 0x7F}},      {BITS_NEG_INF, {0x00, 0x00, 0x80, 0xFF}},
		{BITS_NEG_ZERO, {0x00, 0x00, 0x00, 0x80}}, {0x7F800001u, {0x01, 0x00, 0x80, 0x7F}},
		{0u, {0x00, 0x00, 0x00, 0x00}}};
	kpnp_lfield f = plain(1u, 0u, 0u);
	size_t i;
	got g;

	for (i = 0u; i < COUNT_OF(rows); i++) {
		put p = write_one(&f, kpnp_test_num(0u), kpnp_test_num(rows[i].bits), 4u);

		g = read_one(&f, 0u, kpnp_test_num(0x12345u), rows[i].b, 4u);
		TEST_CHECK_(g.res == KPNP_OK && g.val.v == rows[i].bits && g.at_end, "row %u: %llx", (unsigned)i,
		            (unsigned long long)g.val.v);
		TEST_CHECK_(bytes_are(&p, rows[i].b, 4u), "row %u: written", (unsigned)i);
	}
	g = read_one(&f, 0u, kpnp_test_num(0u), rows[0].b, 3u);
	TEST_CHECK(g.res == KPNP_E_SHORT && g.pos == 0u);
}

/* 7.3 form 1, REQ-FORM-009: the same four bytes through fields the registry types, by what the field is. */
static void nonfinite_by_type(void)
{
	static const uint32_t cases[] = {BITS_NAN, BITS_INF, BITS_NEG_INF, 0x7F800001u, 0xFFC00000u};
	static const struct {
		uint64_t kind;
		const char *cls;
		const char *name;
		uint64_t flags;
		bool zeroed;
	} fields[] = {
		{KPNP_KIND_ENTITY, "kp.entity", "scale", 0u, true},
		{KPNP_KIND_ENTITY, "kp.entity", "angles.y", 0u, true},
		{KPNP_KIND_PLAYER, "kp.player", "fov", 0u, true},
		{KPNP_KIND_PLAYER, "kp.player", "pm.origin.x", KPNP_FIELD_EXACT, false},
		{KPNP_KIND_INPUT, "kp.usercmd", "angles.y", 0u, false},
		{KPNP_KIND_ENTITY, "kp.entity", "MYMOD_x", 0u, false}};
	size_t i, j;

	for (i = 0u; i < COUNT_OF(fields); i++) {
		const kpnp_lfield *f = compile_real(fields[i].kind, fields[i].cls, fields[i].name, fields[i].flags);

		TEST_ASSERT(f != NULL);
		for (j = 0u; j < COUNT_OF(cases); j++) {
			uint8_t b[4];
			got g;

			put_u32(b, cases[j]);
			g = read_one(f, 0u, kpnp_test_num(0u), b, 4u);
			TEST_CHECK_(g.res == KPNP_OK && g.val.v == (fields[i].zeroed ? 0u : cases[j]), "%s case %u: %llx",
			            fields[i].name, (unsigned)j, (unsigned long long)g.val.v);
		}
	}
}

/* 7.3: -0 and every finite value are kept in a real field. */
static void finite_kept(void)
{
	static const uint32_t kept[] = {BITS_NEG_ZERO, 1u, BITS_ONE, 0x7F7FFFFFu, 0xFF7FFFFFu};
	const kpnp_lfield *f = compile_real(KPNP_KIND_ENTITY, "kp.entity", "scale", 0u);
	size_t i;

	for (i = 0u; i < COUNT_OF(kept); i++) {
		uint8_t b[4];
		got g;

		put_u32(b, kept[i]);
		g = read_one(f, 0u, kpnp_test_num(0u), b, 4u);
		TEST_CHECK_(g.res == KPNP_OK && g.val.v == kept[i], "case %u", (unsigned)i);
	}
}

/* 7.3, 7.4, REQ-FORM-009, REQ-FNAME-029: a server reads the values of a client event as a client reads a form 1
   value, as zero when it is not a finite number only in a field the registry types real or angle. No class of kind 5
   is registered (16), so a form 1 field of a client event class has no registry entry, takes the value sent bit for
   bit, and the NaN is kept. */
static void cevent_unregistered_real_kept(void)
{
	static const uint8_t nan_bytes[] = {0x00, 0x00, 0xC0, 0x7F};
	const kpnp_lfield *f = compile_real(KPNP_KIND_CLIENT_EVENT, "MYMOD_hello", "origin.x", 0u);
	got g;

	TEST_ASSERT(f != NULL);
	TEST_CHECK(f->reg == NULL && f->known);
	g = read_one(f, 0u, kpnp_test_num(0u), nan_bytes, 4u);
	TEST_CHECK(g.res == KPNP_OK && g.val.v == BITS_NAN);
}

/* ---- form 2 ---- */

/* 7.3 form 2, REQ-FORM-006: bytes no longer than the param; the length is looked at before the bytes are awaited. */
static void form2_table(void)
{
	static const uint8_t empty[] = {0x00};
	static const uint8_t four[] = {0x04, 0x61, 0x00, 0x62, 0xFF};
	static const uint8_t five[] = {0x05, 0x61, 0x62, 0x63, 0x64, 0x65};
	static const uint8_t cut[] = {0x05, 0x61};
	kpnp_lfield bytes = plain(2u, 0u, 4u);
	kpnp_lfield zero = plain(2u, 0u, 0u);
	got g;
	put p;

	g = read_one(&bytes, 0u, blob("xy", 2u), empty, 1u);
	TEST_CHECK(g.res == KPNP_OK && g.val.bytes.n == 0u && g.val.v == 0u && g.at_end);
	g = read_one(&bytes, 0u, kpnp_test_num(0u), four, sizeof four);
	TEST_CHECK(g.res == KPNP_OK && g.val.bytes.n == 4u && g.val.bytes.p == four + 1 && g.at_end);
	g = read_one(&bytes, 0u, kpnp_test_num(0u), five, sizeof five);
	TEST_CHECK_(g.res == KPNP_E_RANGE && g.pos == 0u && g.state == KPNP_OK, "five: %s at %u",
	            kpnp_result_name(g.res), (unsigned)g.pos);
	g = read_one(&bytes, 0u, kpnp_test_num(0u), cut, sizeof cut);
	TEST_CHECK_(g.res == KPNP_E_RANGE && g.pos == 0u && g.state == KPNP_OK,
	            "a length over the param is refused before its bytes are awaited, leaving the reader as it was");
	g = read_one(&zero, 0u, kpnp_test_num(0u), empty, 1u);
	TEST_CHECK(g.res == KPNP_OK && g.val.bytes.n == 0u);
	g = read_one(&zero, 0u, kpnp_test_num(0u), four, 2u);
	TEST_CHECK(g.res == KPNP_E_RANGE && g.pos == 0u && g.state == KPNP_OK);
	g = read_one(&bytes, 0u, kpnp_test_num(0u), four, 3u);
	TEST_CHECK(g.res == KPNP_E_SHORT && g.pos == 0u && g.state == KPNP_E_SHORT);
	/* the writer */
	p = write_one(&bytes, blob(NULL, 0u), blob(four + 1, 4u), 5u);
	TEST_CHECK(bytes_are(&p, four, sizeof four));
	p = write_one(&bytes, blob(NULL, 0u), blob(five + 1, 5u), 12u);
	TEST_CHECK(p.res == KPNP_E_INVALID && p.n == 0u && p.b[0] == KPNP_TEST_GUARD);
	p = write_one(&bytes, blob(NULL, 0u), blob(NULL, 0u), 1u);
	TEST_CHECK(bytes_are(&p, empty, 1u));
	p = write_one(&zero, blob(NULL, 0u), blob(four + 1, 1u), 4u);
	TEST_CHECK(p.res == KPNP_E_INVALID);
}

/* 7.3 form 2 encoding 1, REQ-FORM-015: text, with no zero byte (6.1); the same bound. */
static void text_zero_byte(void)
{
	static const uint8_t ok[] = {0x02, 0x68, 0x69};
	static const uint8_t bad[] = {0x03, 0x68, 0x00, 0x69};
	static const uint8_t over[] = {0x09, 0x61, 0x62, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69};
	kpnp_lfield f = plain(2u, 1u, 8u);
	got g;
	put p;

	g = read_one(&f, 0u, kpnp_test_num(0u), ok, sizeof ok);
	TEST_CHECK(g.res == KPNP_OK && g.val.bytes.n == 2u && g.at_end);
	g = read_one(&f, 0u, kpnp_test_num(0u), bad, sizeof bad);
	TEST_CHECK_(g.res == KPNP_E_MALFORMED && g.pos == 0u && g.state == KPNP_E_MALFORMED, "zero byte: %s at %u",
	            kpnp_result_name(g.res), (unsigned)g.pos);
	g = read_one(&f, 0u, kpnp_test_num(0u), over, sizeof over);
	TEST_CHECK(g.res == KPNP_E_RANGE && g.pos == 0u && g.state == KPNP_OK);
	p = write_one(&f, blob(NULL, 0u), blob(bad + 1, 3u), 8u);
	TEST_CHECK(p.res == KPNP_E_INVALID && p.n == 0u && p.b[0] == KPNP_TEST_GUARD);
	p = write_one(&f, blob(NULL, 0u), blob(ok + 1, 2u), 8u);
	TEST_CHECK(bytes_are(&p, ok, sizeof ok));
}

/* 7.3, REQ-FORM-012, REQ-FORM-014: an encoding this document does not define is stepped over by its form, nothing is
   checked, and the param has no meaning. */
static void unknown_encodings(void)
{
	static const uint8_t long_run[] = {0x0A, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
	static const uint8_t zero_run[] = {0x03, 0x61, 0x00, 0x62};
	static const uint8_t big[] = {0xAC, 0x02};
	static const uint8_t nan_bytes[] = {0x00, 0x00, 0xC0, 0x7F};
	kpnp_lfield f2 = plain(2u, 7u, 2u);
	kpnp_lfield f0 = plain(0u, 9u, 3u);
	kpnp_lfield f0_hi = plain(0u, 6u, 0u);
	kpnp_lfield f1 = plain(1u, 4u, 0u);
	kpnp_lfield f3 = plain(3u, 0u, 0u);
	got g;
	put p;

	TEST_CHECK(!f2.known && !f0.known && !f0_hi.known && !f1.known);
	/* Section 15: every form is stepped over to the end of its value and the entry keeps the start */
	g = read_one(&f2, 0u, kpnp_test_num(0u), long_run, sizeof long_run);
	TEST_CHECK(g.res == KPNP_OK && g.val.bytes.n == 0u && g.val.v == 0u && g.at_end);
	g = read_one(&f2, 0u, blob(zero_run, 1u), zero_run, sizeof zero_run);
	TEST_CHECK(g.res == KPNP_OK && g.val.bytes.n == 1u && g.val.bytes.p == zero_run && g.at_end);
	g = read_one(&f0, 0u, kpnp_test_num(77u), big, sizeof big);
	TEST_CHECK(g.res == KPNP_OK && g.val.v == 77u && g.at_end);
	g = read_one(&f0_hi, 5u, kpnp_test_num(77u), big, sizeof big);
	TEST_CHECK(g.res == KPNP_OK && g.val.v == 77u && g.at_end);
	g = read_one(&f1, 0u, kpnp_test_num(77u), nan_bytes, 4u);
	TEST_CHECK(g.res == KPNP_OK && g.val.v == 77u && g.at_end);
	p = write_one(&f2, blob(NULL, 0u), blob(long_run + 1, 10u), 12u);
	TEST_CHECK(bytes_are(&p, long_run, sizeof long_run));
	p = write_one(&f0, kpnp_test_num(55u), kpnp_test_num(300u), 4u);
	TEST_CHECK(bytes_are(&p, big, sizeof big));
	/* a form over 2 cannot be stepped over */
	g = read_one(&f3, 0u, kpnp_test_num(0u), big, sizeof big);
	TEST_CHECK(g.res == KPNP_E_INVALID);
	p = write_one(&f3, kpnp_test_num(0u), kpnp_test_num(1u), 4u);
	TEST_CHECK(p.res == KPNP_E_INVALID);
}

/* 6.1: the reader's own errors reach the caller, and a failed read leaves the value as it was. */
static void reader_errors(void)
{
	static const uint8_t cont[] = {0x80};
	static const uint8_t overlong[] = {0x80, 0x00};
	static const uint8_t over[] = {0x09, 0x61};
	kpnp_lfield f0 = plain(0u, 0u, 0u);
	kpnp_lfield f1 = plain(0u, 1u, 0u);
	kpnp_lfield f2 = plain(2u, 0u, 4u);
	got g;

	g = read_one(&f0, 0u, kpnp_test_num(7u), cont, 1u);
	TEST_CHECK(g.res == KPNP_E_SHORT && g.val.v == 7u && g.pos == 0u && g.state == KPNP_E_SHORT);
	g = read_one(&f1, 0u, kpnp_test_num(7u), overlong, 2u);
	TEST_CHECK(g.res == KPNP_E_MALFORMED && g.val.v == 7u && g.state == KPNP_E_MALFORMED);
	g = read_one(&f0, 0u, kpnp_test_num(7u), cont, 0u);
	TEST_CHECK(g.res == KPNP_E_SHORT && g.state == KPNP_E_SHORT);
	g = read_one(&f2, 0u, kpnp_test_num(11u), over, sizeof over);
	TEST_CHECK(g.res == KPNP_E_RANGE && g.val.v == 11u && g.pos == 0u && g.state == KPNP_OK);
}

/* ---- Appendix A.2 ---- */

static const kpnp_lfield *sound_field(size_t i)
{
	const kpnp_lfield *f;

	TEST_ASSERT(g_a2.cls[3] != NULL);
	f = kpnp_class_lfield(g_a2.cls[3], i);
	TEST_ASSERT(f != NULL);
	return f;
}

static void a2_compile(void)
{
	setup();
	TEST_ASSERT(kpnp_a2_compile(&g_a2, &g_arena) == KPNP_OK);
}

/* Reads fields 0 to n - 1 of class 3 in order from bytes, against row. */
static void read_sound_fields(kpnp_wval *row, size_t n, const uint8_t *bytes, size_t len)
{
	kpnp_reader r;
	size_t i;

	kpnp_reader_init(&r, kpnp_span_of(bytes, len));
	for (i = 0u; i < n; i++) {
		CHECK_R(kpnp_field_read(&r, sound_field(i), 16u, &row[i], NULL), KPNP_OK);
	}
	TEST_CHECK(kpnp_reader_at_end(&r));
}

/* A.2: the second EVENT record's volume, 0.6 sent as -102 at divisor 255, with the default 255 added, is 153; the
   first record's absent volume and attenuation hold their defaults. */
static void a2_event_values(void)
{
	static const uint8_t volume[] = {0xCB, 0x01};
	static const uint8_t record2[] = {0x02, 0x01, 0x01, 0xCB, 0x01};
	static const uint8_t record1[] = {0x01, 0x05, 0x02};
	kpnp_wval row[5];
	got g;
	put p;

	a2_compile();
	kpnp_class_start_row(g_a2.cls[3], row);
	TEST_CHECK(row[3].v == 255u && row[4].v == 64u && row[0].v == 0u);
	g = read_one(sound_field(3u), 16u, row[3], volume, 2u);
	TEST_CHECK(g.res == KPNP_OK && g.val.v == 153u && g.at_end);
	p = write_one(sound_field(3u), row[3], kpnp_test_num(153u), 4u);
	TEST_CHECK(bytes_are(&p, volume, 2u));
	/* with no start given, the field's own start is its default */
	{
		uint8_t out[4];
		kpnp_writer w;
		kpnp_wval v = kpnp_test_num(153u);

		kpnp_writer_init(&w, kpnp_mspan_of(out, sizeof out));
		kpnp_field_write(&w, sound_field(3u), NULL, &v);
		TEST_CHECK(kpnp_writer_written(&w).n == 2u && memcmp(out, volume, 2u) == 0);
		TEST_CHECK(kpnp_field_sent(sound_field(3u), NULL, &v).v == (uint64_t)-102);
	}

	/* record 1: head 1C, fields 0, 1 and 2 present; 3 and 4 keep the default */
	read_sound_fields(row, 3u, record1, sizeof record1);
	TEST_CHECK(row[0].v == 1u && row[1].v == 5u && row[2].v == 2u && row[3].v == 255u && row[4].v == 64u);
	TEST_CHECK(kpnp_field_equal(sound_field(3u), &row[3], &(kpnp_wval){.v = 255u}));
	TEST_CHECK(kpnp_field_sent(sound_field(3u), &row[3], &row[3]).v == 0u);

	/* record 2: fields 0 to 3 in order, from the default row */
	kpnp_class_start_row(g_a2.cls[3], row);
	read_sound_fields(row, 4u, record2, sizeof record2);
	TEST_CHECK(row[0].v == 2u && row[1].v == 1u && row[2].v == 1u && row[3].v == 153u && row[4].v == 64u);
	TEST_CHECK(kpnp_field_sent(sound_field(3u), &(kpnp_wval){.v = 255u}, &row[3]).v == (uint64_t)-102);
}

/* The range flag, B.37: what a value outside a registered range is. A reversal makes `ranged` false in the layout's
   compile and flips this one function, and with it the table of range_flag_table. */
static kpnp_result range_result(bool in_range)
{
	return in_range ? KPNP_OK : KPNP_E_RANGE;
}

/* 7.4, REQ-FNAME-024 to -026, B.37: the ends are in the range, one past either end is not; the range is compared as
   min * d <= I <= max * d with the default added. The writer refuses what the reader would. */
static void range_flag_table(void)
{
	static const struct {
		size_t field;    /* a field of class 3: 2 is channel (0 to 7), 3 is volume (0 to 1, divisor 255) */
		uint64_t start;  /* the default, or 0 */
		int64_t sent;    /* the integer sent */
		bool in_range;
	} rows[] = {
		{2u, 0u, 0, true},    {2u, 0u, 7, true},      {2u, 0u, 8, false},    {2u, 0u, 255, false},
		{3u, 255u, 0, true},  {3u, 255u, -255, true}, {3u, 255u, 1, false},  {3u, 255u, -256, false},
		{3u, 255u, -102, true}};
	size_t i;

	a2_compile();
	for (i = 0u; i < COUNT_OF(rows); i++) {
		const kpnp_lfield *f = sound_field(rows[i].field);
		uint64_t value = rows[i].start + (uint64_t)rows[i].sent;
		uint8_t b[12];
		kpnp_writer w;
		put p;
		got g;

		TEST_ASSERT(kpnp_lfield_ranged(f));
		kpnp_writer_init(&w, kpnp_mspan_of(b, sizeof b));
		if (f->enc == 1u) {
			kpnp_write_zigzag(&w, rows[i].sent);
		} else {
			kpnp_write_varint(&w, (uint64_t)rows[i].sent);
		}
		g = read_one(f, 16u, kpnp_test_num(rows[i].start), b, kpnp_writer_written(&w).n);
		TEST_CHECK_(g.res == range_result(rows[i].in_range), "row %u: %s", (unsigned)i, kpnp_result_name(g.res));
		TEST_CHECK(g.val.v == (g.res == KPNP_OK ? value : rows[i].start));
		p = write_one(f, kpnp_test_num(rows[i].start), kpnp_test_num(value), 12u);
		TEST_CHECK_(p.res == (rows[i].in_range ? KPNP_OK : KPNP_E_INVALID), "row %u written: %s", (unsigned)i,
		            kpnp_result_name(p.res));
		TEST_CHECK(rows[i].in_range || p.n == 0u);
	}
}

/* 7.4, REQ-FNAME-023, REQ-FNAME-026, REQ-FNAME-030: a form 1 default is added in binary32 after a value that is not a
   finite number has been read as zero, and the range is checked on the sum: a volume that is NaN is 0 and then 1, which is in range. */
static void form1_volume(void)
{
	static const kpnp_a2_field field = {"volume", 1u, 0u, 0u, 0u};
	static const uint8_t half_less[] = {0x00, 0x00, 0x00, 0xBF};
	static const struct {
		uint32_t sent;
		uint32_t want;
		bool in_range;
	} rows[] = {
		{BITS_NAN, BITS_ONE, true},
		{BITS_INF, BITS_ONE, true},
		{BITS_NEG_INF, BITS_ONE, true},
		{0u, BITS_ONE, true},
		{0xBF800000u, 0u, true},           /* -1: the lower end */
		{0xBF000000u, 0x3F000000u, true},  /* -0.5 */
		{0x3F000000u, 0u, false},          /* +0.5 gives 1.5 */
		{0xBFC00000u, 0u, false},          /* -1.5 gives -0.5 */
		{BITS_NEG_ZERO, BITS_ONE, true},
	};
	const kpnp_lfield *vol;
	size_t i;
	put p;

	setup();
	vol = kpnp_class_lfield(compile_class(KPNP_KIND_EVENT, "kp.sound", 1u, &field), 0u);
	TEST_ASSERT(vol->has_default && vol->default_add == BITS_ONE && kpnp_lfield_ranged(vol));
	for (i = 0u; i < COUNT_OF(rows); i++) {
		uint8_t b[4];
		got g;

		put_u32(b, rows[i].sent);
		g = read_one(vol, 0u, kpnp_test_num(BITS_ONE), b, 4u);
		TEST_CHECK_(g.res == range_result(rows[i].in_range), "row %u: %s", (unsigned)i, kpnp_result_name(g.res));
		TEST_CHECK_(g.val.v == (rows[i].in_range ? rows[i].want : BITS_ONE), "row %u: %llx", (unsigned)i,
		            (unsigned long long)g.val.v);
	}
	/* the writer sends the difference from the default, and refuses a value it cannot send */
	p = write_one(vol, kpnp_test_num(BITS_ONE), kpnp_test_num(0x3F000000u), 4u);
	TEST_CHECK(bytes_are(&p, half_less, 4u));
	p = write_one(vol, kpnp_test_num(BITS_ONE), kpnp_test_num(BITS_NAN), 4u);
	TEST_CHECK(p.res == KPNP_E_INVALID && p.n == 0u);
	p = write_one(vol, kpnp_test_num(BITS_ONE), kpnp_test_num(BITS_INF), 4u);
	TEST_CHECK(p.res == KPNP_E_INVALID);
	p = write_one(vol, kpnp_test_num(BITS_ONE), kpnp_test_num(0x3FC00000u), 4u);
	TEST_CHECK(p.res == (range_result(false) == KPNP_OK ? KPNP_OK : KPNP_E_INVALID));
}

/* 7.4, REQ-FNAME-023: the default is added in binary32, rounding to nearest, ties to even (a field with no range). */
static void attenuation_ties(void)
{
	static const kpnp_a2_field field = {"attenuation", 1u, 0u, 0u, 0u};
	static const struct {
		uint32_t sent;
		uint32_t want;
	} rows[] = {
		{0x33800000u, 0x3F800000u},  /* 2^-24: half way from 1 to 1 + 2^-23, the even one is 1 */
		{0x34400000u, 0x3F800002u},  /* 3 * 2^-24: half way, the even one is 1 + 2^-22 */
		{0xB3000000u, 0x3F800000u},  /* -2^-25: half way from 1 - 2^-24 to 1, the even one is 1 */
		{0x34000000u, 0x3F800001u},  /* 2^-23: exact */
		{0x33800001u, 0x3F800001u},  /* a little over the half: up */
		{0x7F7FFFFFu, 0x7F7FFFFFu},  /* the largest value: 1 added changes nothing */
		{BITS_NAN, BITS_ONE},        /* read as zero first */
		{0x00000001u, 0x3F800000u},  /* the smallest subnormal: far below half an ulp of 1 */
	};
	const kpnp_lfield *f;
	uint8_t b[4];
	size_t i;
	got g;

	setup();
	f = kpnp_class_lfield(compile_class(KPNP_KIND_EVENT, "kp.sound", 1u, &field), 0u);
	TEST_ASSERT(f->has_default && f->default_add == BITS_ONE && !kpnp_lfield_ranged(f));
	for (i = 0u; i < COUNT_OF(rows); i++) {
		put_u32(b, rows[i].sent);
		g = read_one(f, 0u, kpnp_test_num(BITS_ONE), b, 4u);
		TEST_CHECK_(g.res == KPNP_OK && g.val.v == rows[i].want, "row %u: %llx", (unsigned)i,
		            (unsigned long long)g.val.v);
	}
	/* the start is the base of the sum, whatever the default is */
	put_u32(b, 0x3F800000u);
	g = read_one(f, 0u, kpnp_test_num(0x40000000u), b, 4u);
	TEST_CHECK(g.res == KPNP_OK && g.val.v == 0x40400000u);
	/* subnormals are kept, not flushed: the sum of two of them is the next one */
	put_u32(b, 1u);
	g = read_one(f, 0u, kpnp_test_num(1u), b, 4u);
	TEST_CHECK(g.res == KPNP_OK && g.val.v == 2u);
}

/* 7.4: a value that no binary32 sent against the default reads as is refused by the writer, rather than sent as a
   number that reads as another: -0 (1 plus -1 is +0), a value far below the ulp of the default (1e-30 comes back as
   0 if sent as the difference), a NaN (read as zero, then 1). */
static void form1_default_lossy(void)
{
	static const kpnp_a2_field field = {"attenuation", 1u, 0u, 0u, 0u};
	const kpnp_lfield *f;
	static const uint32_t refused[] = {BITS_NEG_ZERO, 0x0DA24260u /* 1e-30 */, BITS_NAN, BITS_INF, 0x00000001u};
	static const uint32_t sent[] = {0x3F800000u, 0x3F7FFFFFu, 0x33800000u, 0x40000000u};
	size_t i;

	setup();
	f = kpnp_class_lfield(compile_class(KPNP_KIND_EVENT, "kp.sound", 1u, &field), 0u);
	for (i = 0u; i < COUNT_OF(refused); i++) {
		put p = write_one(f, kpnp_test_num(BITS_ONE), kpnp_test_num(refused[i]), 4u);

		TEST_CHECK_(p.res == KPNP_E_INVALID && p.n == 0u, "refused row %u: %s", (unsigned)i, kpnp_result_name(p.res));
	}
	/* values that are sent, by the difference or by a neighbour of it, read back as themselves */
	for (i = 0u; i < COUNT_OF(sent); i++) {
		put p = write_one(f, kpnp_test_num(BITS_ONE), kpnp_test_num(sent[i]), 4u);
		got g;

		TEST_CHECK_(p.res == KPNP_OK, "row %u: %s", (unsigned)i, kpnp_result_name(p.res));
		g = read_one(f, 0u, kpnp_test_num(BITS_ONE), p.b, p.n);
		TEST_CHECK_(g.res == KPNP_OK && g.val.v == sent[i], "row %u: %llx", (unsigned)i, (unsigned long long)g.val.v);
	}
}

/* 7.4, REQ-FNAME-029: a form 1 field with no default sends its value as it is, bit for bit, and a registered real
   field that is not exact refuses what it would read as zero. */
static void form1_plain_lossy(void)
{
	const kpnp_lfield *real = compile_real(KPNP_KIND_ENTITY, "kp.entity", "scale", 0u);
	put p;

	p = write_one(real, kpnp_test_num(0u), kpnp_test_num(BITS_NEG_ZERO), 4u);
	TEST_CHECK(p.res == KPNP_OK && p.n == 4u);
	p = write_one(real, kpnp_test_num(0u), kpnp_test_num(BITS_NAN), 4u);
	TEST_CHECK(p.res == KPNP_E_INVALID && p.n == 0u);
	p = write_one(real, kpnp_test_num(0u), kpnp_test_num(BITS_NEG_INF), 4u);
	TEST_CHECK(p.res == KPNP_E_INVALID);
}

/* 7.4, REQ-FNAME-014, REQ-FORM-016: a form 0 default is added as an integer, modulo 2^64, then read as the encoding
   reads it. */
static void form0_default(void)
{
	static const kpnp_a2_field field = {"attenuation", 0u, 0u, 64u, 0u};
	static const uint8_t zero[] = {0x00};
	static const uint8_t plus127[] = {0x7F};
	static const uint8_t max[] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01};
	const kpnp_lfield *f;
	got g;

	setup();
	f = kpnp_class_lfield(compile_class(KPNP_KIND_EVENT, "kp.sound", 1u, &field), 0u);
	TEST_ASSERT(f->has_default && f->default_add == 64u);
	g = read_one(f, 0u, kpnp_test_num(64u), zero, sizeof zero);
	TEST_CHECK(g.res == KPNP_OK && g.val.v == 64u);
	g = read_one(f, 0u, kpnp_test_num(64u), plus127, sizeof plus127);
	TEST_CHECK(g.res == KPNP_OK && g.val.v == 191u);
	g = read_one(f, 0u, kpnp_test_num(64u), max, sizeof max);
	TEST_CHECK(g.res == KPNP_OK && g.val.v == 63u);
}

/* ---- properties ---- */

/* A random field of the shape, with a start and a value it can hold; the bytes of a form 2 value are text. */
typedef struct sample {
	kpnp_lfield f;
	kpnp_wval start;
	kpnp_wval value;
	uint8_t text[8];
} sample;

static void sample_draw(sample *x, kpnp_test_rand *rng, uint64_t max_entities)
{
	uint64_t pick = kpnp_test_rand_next(rng);
	uint64_t a = kpnp_test_rand_next(rng);
	uint64_t b = kpnp_test_rand_next(rng);
	unsigned shape = (unsigned)(pick % 8u);
	uint64_t turn;
	size_t n, k;

	x->start = kpnp_test_num(a);
	x->value = kpnp_test_num(b);
	switch (shape) {
	case 0:
	case 1:
	case 2:
		x->f = plain(0u, shape, (pick >> 8) % 300u);
		break;
	case 3:
		x->f = plain(0u, 3u, 8u + (pick >> 8) % 25u);
		turn = (UINT64_C(1) << x->f.param) - 1u;
		x->start.v = a & turn;
		x->value.v = b & turn;
		break;
	case 4:
		x->f = plain(0u, 4u, 1u);
		x->f.table_entries = 1u + (pick >> 8) % 1000u;
		x->value.v = b % x->f.table_entries;
		break;
	case 5:
		x->f = plain(0u, 5u, 0u);
		x->value.v = b % max_entities;
		break;
	case 6:
		x->f = plain(1u, 0u, 0u);
		x->start.v &= UINT32_MAX;
		x->value.v &= UINT32_MAX;
		break;
	default:
		n = (size_t)((pick >> 8) % (sizeof x->text + 1u));
		x->f = plain(2u, (pick >> 20) % 2u, sizeof x->text);
		for (k = 0u; k < n; k++) {
			x->text[k] = (uint8_t)(1u + (kpnp_test_rand_next(rng) % 255u));
		}
		x->value = blob(x->text, n);
		x->start = blob(NULL, 0u);
		break;
	}
}

/* 7.3: for a field of any form and encoding, writing a value against a start and reading what was written against
   the same start gives the value; the start plus what kpnp_field_sent says gives it too. */
static void property_round_trip(void)
{
	kpnp_test_rand rng = kpnp_test_rand_seed(UINT64_C(0x46494C44));
	const uint64_t max_entities = 1000u;
	size_t i;

	for (i = 0u; i < 20000u; i++) {
		sample x;
		put p;
		got g;

		sample_draw(&x, &rng, max_entities);
		p = write_one(&x.f, x.start, x.value, ROOM);
		TEST_ASSERT(p.res == KPNP_OK);
		g = read_one(&x.f, max_entities, x.start, p.b, p.n);
		TEST_CHECK_(g.res == KPNP_OK && g.at_end && kpnp_field_equal(&x.f, &g.val, &x.value), "case %u",
		            (unsigned)i);
		if (x.f.form == 0u && (x.f.enc == 2u || x.f.enc == 3u)) {
			uint64_t back = x.start.v + kpnp_field_sent(&x.f, &x.start, &x.value).v;

			if (x.f.enc == 3u) {
				back &= (UINT64_C(1) << x.f.param) - 1u;
			}
			TEST_CHECK_(back == x.value.v, "case %u: start + sent", (unsigned)i);
		}
	}
}

/* 7.4, REQ-FNAME-028: a field with a default, whatever its form and encoding: the start is the default, and the value
   is a whole number apart from it, so that the binary32 sum is exact and the difference sent gives the value back. */
static void property_with_default(void)
{
	kpnp_test_rand rng = kpnp_test_rand_seed(UINT64_C(0x44464C54));
	size_t i;

	for (i = 0u; i < 5000u; i++) {
		uint64_t pick = kpnp_test_rand_next(&rng);
		int32_t k = (int32_t)(kpnp_test_rand_next(&rng) % 2001u) - 1000;
		int32_t j = (int32_t)(kpnp_test_rand_next(&rng) % 2001u) - 1000;
		kpnp_lfield f = (pick & 1u) != 0u ? plain(1u, 0u, 0u) : plain(0u, (pick >> 1) % 2u, 0u);
		kpnp_wval start = kpnp_test_num((uint64_t)(int64_t)k);
		kpnp_wval value = kpnp_test_num((uint64_t)(int64_t)j);
		float fk = (float)k;
		float fj = (float)j;
		put p;
		got g;

		f.has_default = true;
		if (f.form == 1u) {
			uint32_t bk, bj;

			memcpy(&bk, &fk, sizeof bk);
			memcpy(&bj, &fj, sizeof bj);
			start = kpnp_test_num(bk);
			value = kpnp_test_num(bj);
		} else if (f.enc == 0u) {
			start = kpnp_test_num((uint64_t)((int64_t)k + 1000));
			value = kpnp_test_num((uint64_t)((int64_t)j + 1000));
		}
		p = write_one(&f, start, value, ROOM);
		TEST_ASSERT(p.res == KPNP_OK);
		g = read_one(&f, 0u, start, p.b, p.n);
		TEST_CHECK_(g.res == KPNP_OK && g.val.v == value.v, "case %u: form %u enc %u", (unsigned)i,
		            (unsigned)f.form, (unsigned)f.enc);
	}
}

/* 7.4: a form 1 field with a default: for any pair of numbers near the default, a write that is accepted reads back
   as the value, bit for bit, and most are accepted. */
static void property_form1_bits(void)
{
	static const kpnp_a2_field field = {"attenuation", 1u, 0u, 0u, 0u};
	kpnp_test_rand rng = kpnp_test_rand_seed(UINT64_C(0x46333242));
	const kpnp_lfield *f;
	size_t i, accepted = 0u;

	setup();
	f = kpnp_class_lfield(compile_class(KPNP_KIND_EVENT, "kp.sound", 1u, &field), 0u);
	for (i = 0u; i < 20000u; i++) {
		uint64_t r = kpnp_test_rand_next(&rng);
		/* exponents from 2^-4 to 2^3, any mantissa, either sign */
		uint32_t bits = (uint32_t)(r & 0x807FFFFFu) | ((UINT32_C(123) + (uint32_t)((r >> 32) % 8u)) << 23);
		put p = write_one(f, kpnp_test_num(BITS_ONE), kpnp_test_num(bits), 4u);
		got g;

		if (p.res != KPNP_OK) {
			TEST_CHECK_(p.res == KPNP_E_INVALID && p.n == 0u, "case %u", (unsigned)i);
			continue;
		}
		accepted++;
		g = read_one(f, 0u, kpnp_test_num(BITS_ONE), p.b, p.n);
		TEST_CHECK_(g.res == KPNP_OK && g.val.v == bits, "case %u: %x came back as %llx", (unsigned)i, (unsigned)bits,
		            (unsigned long long)g.val.v);
	}
	TEST_CHECK_(accepted > 10000u, "accepted %u", (unsigned)accepted);
}

/* kpnp_field_equal by form. */
static void field_equal_by_form(void)
{
	kpnp_lfield f0 = plain(0u, 0u, 0u);
	kpnp_lfield f3 = plain(0u, 3u, 8u);
	kpnp_lfield f1 = plain(1u, 0u, 0u);
	kpnp_lfield f2 = plain(2u, 0u, 4u);

	TEST_CHECK(kpnp_field_equal(&f0, &(kpnp_wval){.v = 5u}, &(kpnp_wval){.v = 5u}));
	TEST_CHECK(!kpnp_field_equal(&f0, &(kpnp_wval){.v = 5u}, &(kpnp_wval){.v = 6u}));
	TEST_CHECK(kpnp_field_equal(&f3, &(kpnp_wval){.v = 5u}, &(kpnp_wval){.v = 5u + 256u}));
	TEST_CHECK(!kpnp_field_equal(&f3, &(kpnp_wval){.v = 5u}, &(kpnp_wval){.v = 6u}));
	TEST_CHECK(kpnp_field_equal(&f1, &(kpnp_wval){.v = BITS_NAN}, &(kpnp_wval){.v = BITS_NAN}));
	TEST_CHECK(!kpnp_field_equal(&f1, &(kpnp_wval){.v = 0u}, &(kpnp_wval){.v = BITS_NEG_ZERO}));
	TEST_CHECK(kpnp_field_equal(&f2, &(kpnp_wval){.bytes = kpnp_span_of("ab", 2u)},
	                            &(kpnp_wval){.bytes = kpnp_span_of("ab", 2u)}));
	TEST_CHECK(!kpnp_field_equal(&f2, &(kpnp_wval){.bytes = kpnp_span_of("ab", 2u)},
	                             &(kpnp_wval){.bytes = kpnp_span_of("ac", 2u)}));
	TEST_CHECK(!kpnp_field_equal(&f2, &(kpnp_wval){.bytes = kpnp_span_of("ab", 2u)},
	                             &(kpnp_wval){.bytes = kpnp_span_of("a", 1u)}));
}

TEST_LIST = {
	{"enc0_table", enc0_table},
	{"enc1_table", enc1_table},
	{"enc2_table", enc2_table},
	{"enc3_table", enc3_table},
	{"enc4_table", enc4_table},
	{"none_in_empty_table", none_in_empty_table},
	{"enc5_table", enc5_table},
	{"form1_table", form1_table},
	{"nonfinite_by_type", nonfinite_by_type},
	{"finite_kept", finite_kept},
	{"cevent_unregistered_real_kept", cevent_unregistered_real_kept},
	{"form2_table", form2_table},
	{"text_zero_byte", text_zero_byte},
	{"unknown_encodings", unknown_encodings},
	{"reader_errors", reader_errors},
	{"a2_event_values", a2_event_values},
	{"range_flag_table", range_flag_table},
	{"form1_volume", form1_volume},
	{"attenuation_ties", attenuation_ties},
	{"form1_default_lossy", form1_default_lossy},
	{"form1_plain_lossy", form1_plain_lossy},
	{"property_form1_bits", property_form1_bits},
	{"form0_default", form0_default},
	{"property_round_trip", property_round_trip},
	{"property_with_default", property_with_default},
	{"field_equal_by_form", field_equal_by_form},
	{NULL, NULL}
};
