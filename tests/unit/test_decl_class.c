/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.decl_class: the CLASSDEF (7.2), TABLEDEF and TABLESET (7.5) and BASELINE (8.5) bodies through
   kpnp/codec/decl.h. Bodies are built here byte by byte, apart from the library's writers; A.2's come from the shared
   fixtures. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_count.h"
#include "codec/kpnp_layout.h"
#include "kpnp/codec/decl.h"
#include "kpnp_test_a2.h"
#include "kpnp_test_arena.h"
#include "kpnp_test_body.h"
#include "kpnp_test_result.h"

#define BODY_MAX 4096u
#define MAX_ENTITIES 2048u

/* ---- a body being built (kpnp_test_body.h) ---- */

static kpnp_span span_of(const body *x)
{
	return kpnp_span_of(x->b, x->n);
}

/* The head of a CLASSDEF: number, kind, name, rate and the count of fields. */
static void class_head(body *x, uint64_t id, uint64_t kind, const char *name, uint64_t rate, uint64_t count)
{
	x->n = 0u;
	put_varint(x, id);
	put_varint(x, kind);
	put_text(x, name);
	put_varint(x, rate);
	put_varint(x, count);
}

static void field(body *x, const char *name, uint64_t form, uint64_t enc, uint64_t param, uint64_t flags)
{
	put_text(x, name);
	put_varint(x, form);
	put_varint(x, enc);
	put_varint(x, param);
	put_varint(x, flags);
}

/* ---- the fixture: A.2's classes and tables, an arena, a record context ---- */

typedef struct fixture {
	kpnp_a2 a2;
	uint8_t block[KPNP_A2_ARENA_BYTES * 8u];
	kpnp_arena arena;
	kpnp_rec_ctx ctx;
} fixture;

static fixture fx;

static void setup(void)
{
	kpnp_arena_config cfg = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(fx.block, sizeof fx.block), NULL);

	memset(&fx, 0, sizeof fx);
	cfg.first = kpnp_mspan_of(fx.block, sizeof fx.block);
	kpnp_a2_init(&fx.a2);
	kpnp_test_arena_start(&fx.arena);
	TEST_ASSERT(kpnp_arena_init(&fx.arena, &cfg) == KPNP_OK);
	TEST_ASSERT(kpnp_a2_compile(&fx.a2, &fx.arena) == KPNP_OK);
	fx.ctx.size = (uint32_t)sizeof fx.ctx;
	fx.ctx.max_entities = MAX_ENTITIES;
	fx.ctx.user = &fx.a2;
	fx.ctx.class_of = kpnp_a2_class_of;
	fx.ctx.start_of = kpnp_a2_start_of;
}

/* Reads a CLASSDEF body into the fixture's arena. */
static kpnp_result read_class(kpnp_span in, const kpnp_class **out)
{
	return kpnp_classdef_read(in, &fx.a2.env, &fx.arena, out);
}

/* A body the reader refuses leaves the arena where it was and gives no class. */
static void class_refused(const body *x, kpnp_result want)
{
	size_t used = kpnp_arena_used(&fx.arena);
	const kpnp_class *c = (const kpnp_class *)&fx;

	CHECK_R(read_class(span_of(x), &c), want);
	TEST_CHECK(c == NULL);
	TEST_CHECK(kpnp_arena_used(&fx.arena) == used);
}

/* Whether field i of a class is the declaration w. */
static bool field_is(const kpnp_class *c, size_t i, const kpnp_fielddef *w)
{
	kpnp_fielddef f;

	memset(&f, 0, sizeof f);
	f.size = (uint32_t)sizeof f;
	return kpnp_class_field(c, i, &f) == KPNP_OK && f.form == w->form && f.enc == w->enc && f.param == w->param &&
	       f.flags == w->flags && f.name.len == w->name.len && memcmp(f.name.text, w->name.text, w->name.len) == 0;
}

/* Whether a class is the declaration d (its head and every field). */
static bool class_is(const kpnp_class *c, const kpnp_classdef *d)
{
	kpnp_classdef got;
	size_t i;

	memset(&got, 0, sizeof got);
	got.size = (uint32_t)sizeof got;
	if (kpnp_class_info(c, &got) != KPNP_OK || got.id.v != d->id.v || got.kind != d->kind || got.rate != d->rate ||
	    got.field_count != d->field_count || got.name.len != d->name.len ||
	    memcmp(got.name.text, d->name.text, d->name.len) != 0) {
		return false;
	}
	for (i = 0u; i < d->field_count; i++) {
		if (!field_is(c, i, (const kpnp_fielddef *)kpnp_strided_at(d->fields, i))) {
			return false;
		}
	}
	return true;
}

/* ---- A.2 both ways ---- */

/* A.2's six classes: each body reads to the declaration the fixture holds, and the declaration writes the body back. */
static void a2_classdefs_both_ways(void)
{
	uint32_t n;

	setup();
	for (n = 1u; n <= KPNP_A2_CLASSES; n++) {
		kpnp_span bytes = kpnp_a2_classdef_body(n);
		const kpnp_class *c = NULL;
		uint8_t out[BODY_MAX];
		size_t len = 0u;

		TEST_CASE_("class %u", (unsigned)n);
		CHECK_R(read_class(bytes, &c), KPNP_OK);
		TEST_CHECK(c != NULL && class_is(c, &fx.a2.def[n]));
		CHECK_R(kpnp_classdef_write(&fx.a2.def[n], kpnp_mspan_of(out, sizeof out), &len), KPNP_OK);
		TEST_CHECK(len == bytes.n && memcmp(out, bytes.p, len) == 0);
	}
}

static void a2_tabledefs_both_ways(void)
{
	uint32_t n;

	setup();
	for (n = 1u; n <= KPNP_A2_TABLES; n++) {
		kpnp_span bytes = kpnp_a2_tabledef_body(n);
		kpnp_tabledef t;
		uint8_t out[BODY_MAX];
		size_t len = 0u;

		TEST_CASE_("table %u", (unsigned)n);
		memset(&t, 0, sizeof t);
		t.size = (uint32_t)sizeof t;
		CHECK_R(kpnp_tabledef_read(bytes, KPNP_CLIENT_LIMIT_MAX, &t), KPNP_OK);
		TEST_CHECK(t.id.v == n && t.entries == fx.a2.table[n].entries && t.length == fx.a2.table[n].length);
		TEST_CHECK(t.name.len == fx.a2.table[n].name.len && strcmp(t.name.text, fx.a2.table[n].name.text) == 0);
		CHECK_R(kpnp_tabledef_write(&fx.a2.table[n], kpnp_mspan_of(out, sizeof out), &len), KPNP_OK);
		TEST_CHECK(len == bytes.n && memcmp(out, bytes.p, len) == 0);
	}
}

/* A.2's TABLESET: index 1 of table 1 set to "models/ak.md3", the rest of the body. */
static void a2_tableset_both_ways(void)
{
	kpnp_span bytes = kpnp_a2_tableset_body();
	kpnp_tableset m;
	kpnp_tableset w;
	uint8_t out[BODY_MAX];
	size_t len = 0u;

	setup();
	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	CHECK_R(kpnp_tableset_read(bytes, &fx.a2.env, &m), KPNP_OK);
	TEST_CHECK(m.table.v == 1u && m.index == 1u && m.value.n == 13u && m.value.p == bytes.p + 2u);
	w = m;
	CHECK_R(kpnp_tableset_write(&w, kpnp_mspan_of(out, sizeof out), &len), KPNP_OK);
	TEST_CHECK(len == bytes.n && memcmp(out, bytes.p, len) == 0);
}

/* A.2's BASELINE: entity 5, class 1, origin 800, 40, 96 and modelindex 1. */
static void a2_baseline_both_ways(void)
{
	kpnp_span bytes = kpnp_a2_baseline_body();
	kpnp_record rec;
	kpnp_wval row[KPNP_CLASS_MAX_FIELDS];
	uint8_t out[BODY_MAX];
	size_t len = 0u;
	size_t i;

	setup();
	memset(&rec, 0, sizeof rec);
	rec.size = (uint32_t)sizeof rec;
	CHECK_R(kpnp_baseline_read(bytes, &fx.ctx, &rec, row), KPNP_OK);
	TEST_CHECK(rec.shape == KPNP_SHAPE_BASELINE && rec.entity.v == 5u && rec.class_id.v == 1u);
	TEST_CHECK(rec.start == KPNP_START_ZERO);
	for (i = 0u; i < fx.a2.def[1].field_count; i++) {
		TEST_CHECK_(row[i].v == fx.a2.baseline[i].v, "field %u", (unsigned)i);
	}
	CHECK_R(kpnp_baseline_write(&rec, fx.a2.cls[1], row, kpnp_mspan_of(out, sizeof out), &len), KPNP_OK);
	TEST_CHECK(len == bytes.n && memcmp(out, bytes.p, len) == 0);
	CHECK_R(kpnp_baseline_write(&rec, fx.a2.cls[1], row, kpnp_mspan_of(out, bytes.n - 1u), &len), KPNP_E_BUFFER);
	TEST_CHECK(len == 0u);
}

/* ---- CLASSDEF ---- */

/* 7.2: a count that the rest of the body cannot hold is KPNP_E_SHORT before the arena is touched, 255
   included; a count of 256 is KPNP_E_RANGE, before the body is looked at further. */
static void count_before_arena(void)
{
	static const uint8_t eleven[11] = {0x01, 'a', 0, 0, 0, 0, 0x01, 'b', 0, 0, 0};
	body x;

	setup();
	class_head(&x, 7u, 1u, "MYMOD_big", 0u, 255u);
	class_refused(&x, KPNP_E_SHORT);
	put_byte(&x, 0u);
	class_refused(&x, KPNP_E_SHORT);
	class_head(&x, 7u, 1u, "MYMOD_big", 0u, 2u);
	field(&x, "MYMOD_a", 0u, 0u, 0u, 0u);
	class_refused(&x, KPNP_E_SHORT);
	class_head(&x, 7u, 1u, "MYMOD_big", 0u, 2u); /* a field is at least 6 bytes: 2 do not fit in 11 */
	put_bytes(&x, eleven, sizeof eleven);
	class_refused(&x, KPNP_E_SHORT);
	class_head(&x, 7u, 1u, "MYMOD_big", 0u, 256u);
	class_refused(&x, KPNP_E_RANGE);
	class_head(&x, 7u, 1u, "MYMOD_big", 0u, UINT64_MAX);
	class_refused(&x, KPNP_E_RANGE);
}

/* 7.2 (the schema's rules, not the codec's): a class number declared twice and a second class of kind 4 are read
   without complaint against a context that holds the first. */
static void cross_message_accepted(void)
{
	body x;
	const kpnp_class *c = NULL;

	setup();
	class_head(&x, 1u, 1u, "MYMOD_dup", 0u, 0u); /* A.2 declares class 1 */
	CHECK_R(read_class(span_of(&x), &c), KPNP_OK);
	TEST_CHECK(c != NULL);
	class_head(&x, 20u, 4u, "MYMOD_input2", 0u, 0u); /* A.2 declares class 4, of kind 4 */
	CHECK_R(read_class(span_of(&x), &c), KPNP_OK);
	class_head(&x, 21u, 1u, "kp.entity", 0u, 0u); /* the name of class 1 */
	CHECK_R(read_class(span_of(&x), &c), KPNP_OK);
}

/* 7.2: 255 fields are a class. */
static void count_255(void)
{
	body x;
	const kpnp_class *c = NULL;
	char name[16];
	unsigned i;

	setup();
	class_head(&x, 7u, 1u, "MYMOD_big", 0u, 255u);
	for (i = 0u; i < 255u; i++) {
		(void)memcpy(name, "MYMOD_f", 7u);
		name[7] = (char)('a' + i / 26u % 26u);
		name[8] = (char)('a' + i % 26u);
		name[9] = (char)('a' + i / 676u);
		name[10] = '\0';
		field(&x, name, 0u, 0u, 0u, 0u);
	}
	CHECK_R(read_class(span_of(&x), &c), KPNP_OK);
	TEST_CHECK(c != NULL && kpnp_class_max_record(c) > 0u);
	class_head(&x, 8u, 1u, "MYMOD_none", 0u, 0u);
	CHECK_R(read_class(span_of(&x), &c), KPNP_OK);
}

/* Every prefix of a class body that holds fewer bytes than it needs is KPNP_E_SHORT, with the arena untouched. */
static void cut_at_every_byte(void)
{
	kpnp_span bytes;
	size_t cut;
	uint32_t n;

	setup();
	for (n = 1u; n <= KPNP_A2_CLASSES; n++) {
		bytes = kpnp_a2_classdef_body(n);
		for (cut = 0u; cut < bytes.n; cut++) {
			size_t used = kpnp_arena_used(&fx.arena);
			const kpnp_class *c = NULL;

			CHECK_R(read_class(kpnp_span_of(bytes.p, cut), &c), KPNP_E_SHORT);
			TEST_CHECK(c == NULL && kpnp_arena_used(&fx.arena) == used);
		}
	}
}

/* 7.2 to 7.4: what kpnp_class_compile refuses reaches the reader, and the arena is back where it was. */
static void compile_errors_reach_the_reader(void)
{
	body x;

	setup();
	class_head(&x, 7u, 1u, "MYMOD_e", 0u, 2u);
	field(&x, "MYMOD_a", 0u, 0u, 0u, 0u);
	field(&x, "MYMOD_a", 0u, 0u, 0u, 0u);
	class_refused(&x, KPNP_E_RANGE); /* two fields with one name */
	class_head(&x, 7u, 1u, "MYMOD_e", 0u, 2u);
	field(&x, "MYMOD_a", 0u, 0u, 0u, 0u);
	field(&x, "MYMOD_b", 3u, 0u, 0u, 0u);
	class_refused(&x, KPNP_E_RANGE); /* form 3 */
	class_head(&x, 7u, 1u, "MYMOD_e", 0u, 1u);
	field(&x, "MYMOD_a", 0u, 3u, 7u, 0u);
	class_refused(&x, KPNP_E_RANGE); /* angle of 7 bits */
	class_head(&x, 7u, 1u, "MYMOD_e", 0u, 1u);
	field(&x, "MYMOD_a", 0u, 4u, 9u, 0u);
	class_refused(&x, KPNP_E_RANGE); /* a table that is not declared */
	class_head(&x, 7u, 5u, "MYMOD_c", 0u, 0u);
	class_refused(&x, KPNP_E_RANGE); /* kind 5 with rate 0 */
	class_head(&x, 7u, 1u, "MYMOD_e", 0u, 1u);
	field(&x, "modelindex", 0u, 0u, 0u, 0u);
	class_refused(&x, KPNP_E_RANGE); /* a registered index field in another encoding */
}

/* 7.2, REQ-CLASS-010, REQ-CLASS-020: a class number of 0 or over 65535 is KPNP_E_RANGE, however wide the number; 65535
   is accepted. */
static void class_number_range(void)
{
	static const uint64_t bad[] = {0u, 65536u, UINT64_C(0xFFFFFFFF), UINT64_C(0x100000000), UINT64_MAX};
	body x;
	const kpnp_class *c = NULL;
	size_t i;

	setup();
	for (i = 0u; i < COUNT_OF(bad); i++) {
		class_head(&x, bad[i], 1u, "MYMOD_e", 0u, 0u);
		class_refused(&x, KPNP_E_RANGE);
	}
	class_head(&x, 65535u, 1u, "MYMOD_e", 0u, 0u);
	CHECK_R(read_class(span_of(&x), &c), KPNP_OK);
}

/* 7.2, REQ-CLASS-001: flag bits that are not known and the rate of a class that is not of kind 5 are ignored (kept as
   declared); any kind is stored. */
static void unknown_bits_and_rate_ignored(void)
{
	body x;
	const kpnp_class *c = NULL;
	kpnp_classdef d;
	kpnp_fielddef f;

	setup();
	class_head(&x, 7u, 1u, "MYMOD_e", 9u, 1u);
	field(&x, "MYMOD_a", 0u, 0u, 0u, 0xFEu);
	CHECK_R(read_class(span_of(&x), &c), KPNP_OK);
	memset(&d, 0, sizeof d);
	d.size = (uint32_t)sizeof d;
	CHECK_R(kpnp_class_info(c, &d), KPNP_OK);
	TEST_CHECK(d.rate == 9u && d.kind == 1u);
	memset(&f, 0, sizeof f);
	f.size = (uint32_t)sizeof f;
	CHECK_R(kpnp_class_field(c, 0u, &f), KPNP_OK);
	TEST_CHECK(f.flags == 0xFEu);
	class_head(&x, 8u, 77u, "MYMOD_odd", 0u, 0u); /* a kind this document does not define */
	CHECK_R(read_class(span_of(&x), &c), KPNP_OK);
}

/* The fields of the classes of fresh_by_kind, as a CLASSDEF declares them: bit 1 alone, no flag, bits 0 and 1, and
   the registered "event" of an entity class (form 0, encoding 1) with bit 1. */
static const struct {
	const char *name;
	uint64_t enc;
	uint64_t flags;
} FRESH_FIELDS[] = {{"MYMOD_a", 0u, 2u}, {"MYMOD_b", 0u, 0u}, {"MYMOD_c", 0u, 3u}, {"event", 1u, 2u}};

/* The class of kind with the fields of FRESH_FIELDS, the client's way (a CLASSDEF body read) when client, else the
   server's (a kpnp_classdef compiled). */
static const kpnp_class *fresh_class(uint64_t kind, bool client)
{
	kpnp_fielddef fd[COUNT_OF(FRESH_FIELDS)];
	kpnp_classdef d;
	const kpnp_class *c = NULL;
	uint64_t rate = kind == KPNP_KIND_CLIENT_EVENT ? 10u : 0u;
	body x;
	size_t i;

	class_head(&x, 9u + kind, kind, "MYMOD_fresh", rate, COUNT_OF(FRESH_FIELDS));
	memset(fd, 0, sizeof fd);
	for (i = 0u; i < COUNT_OF(FRESH_FIELDS); i++) {
		field(&x, FRESH_FIELDS[i].name, 0u, FRESH_FIELDS[i].enc, 0u, FRESH_FIELDS[i].flags);
		fd[i].size = (uint32_t)sizeof fd[i];
		fd[i].enc = FRESH_FIELDS[i].enc;
		fd[i].flags = FRESH_FIELDS[i].flags;
		fd[i].name.len = (uint8_t)strlen(FRESH_FIELDS[i].name);
		/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): a counted text, its length beside it */
		memcpy(fd[i].name.text, FRESH_FIELDS[i].name, fd[i].name.len);
	}
	if (client) {
		CHECK_R(read_class(span_of(&x), &c), KPNP_OK);
		return c;
	}
	memset(&d, 0, sizeof d);
	d.size = (uint32_t)sizeof d;
	d.id = kpnp_class_id_of((uint32_t)(9u + kind));
	d.kind = kind;
	d.rate = rate;
	d.fields = fd;
	d.field_count = COUNT_OF(fd);
	d.name.len = 11u;
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): a counted text, its length beside it */
	memcpy(d.name.text, "MYMOD_fresh", 11u);
	CHECK_R(kpnp_class_compile(&d, &fx.a2.env, &fx.arena, &c), KPNP_OK);
	return c;
}

/* 7.2, 8.2, REQ-RECORD-013: flag bit 1 makes a field fresh in a class of kind 1 or 2, with or without bit 0, and
   never in kinds 3, 4 and 5, nor on the field "event" of an entity class (16), nor without the bit; a class with a
   fresh field says so. A player class's field of that name is not the registered one, and bit 1 holds there. A
   client reading a CLASSDEF compiles the bit as a server compiling its declaration does, and keeps it in the field's
   flags. */
static void fresh_by_kind(void)
{
	uint64_t kind;
	int way;

	setup();
	for (way = 0; way < 2; way++) {
		for (kind = KPNP_KIND_ENTITY; kind <= KPNP_KIND_CLIENT_EVENT; kind++) {
			const kpnp_class *c = fresh_class(kind, way == 0);
			bool held = kind == KPNP_KIND_ENTITY || kind == KPNP_KIND_PLAYER;
			kpnp_fielddef f;

			TEST_ASSERT(c != NULL);
			TEST_CHECK_(c->has_fresh == held, "kind %llu, way %d", (unsigned long long)kind, way);
			TEST_CHECK(c->fields[0].fresh == held && c->fields[2].fresh == held);
			TEST_CHECK(!c->fields[1].fresh);
			TEST_CHECK(c->fields[3].fresh == (kind == KPNP_KIND_PLAYER)); /* "event" is registered for kind 1 only */
			memset(&f, 0, sizeof f);
			f.size = (uint32_t)sizeof f;
			CHECK_R(kpnp_class_field(c, 0u, &f), KPNP_OK);
			TEST_CHECK(f.flags == KPNP_FIELD_FRESH);
		}
	}
	TEST_CHECK(fresh_class(KPNP_KIND_ENTITY, true)->fields[3].stateless);
	TEST_CHECK(!fresh_class(KPNP_KIND_PLAYER, true)->fields[3].stateless);
}

/* 7.2: bytes after the last field are ignored. */
static void trailing_bytes_ignored(void)
{
	body x;
	const kpnp_class *c = NULL;
	kpnp_span bytes = kpnp_a2_classdef_body(5u);

	setup();
	memcpy(x.b, bytes.p, bytes.n);
	x.n = bytes.n;
	put_byte(&x, 0xAAu);
	put_byte(&x, 0xBBu);
	CHECK_R(read_class(span_of(&x), &c), KPNP_OK);
	TEST_CHECK(c != NULL && class_is(c, &fx.a2.def[5]));
}

/* 6.1, 7.2, REQ-INT-007: a class name or a field name that breaks the name rule is a protocol error (the reader gives
   KPNP_E_MALFORMED for a grammar error and KPNP_E_RANGE for a length outside 1 to 63). */
static void bad_field_name(void)
{
	body x;
	const kpnp_class *c = NULL;

	setup();
	class_head(&x, 7u, 1u, "1bad", 0u, 0u);
	CHECK_R(read_class(span_of(&x), &c), KPNP_E_MALFORMED);
	class_head(&x, 7u, 1u, "", 0u, 0u);
	CHECK_R(read_class(span_of(&x), &c), KPNP_E_RANGE);
	class_head(&x, 7u, 1u, "MYMOD_e", 0u, 1u);
	field(&x, "bad name", 0u, 0u, 0u, 0u);
	CHECK_R(read_class(span_of(&x), &c), KPNP_E_MALFORMED);
	TEST_CHECK(c == NULL);
}

/* An arena that cannot hold the fields gives KPNP_E_NOMEM and is as it was. */
static void arena_full(void)
{
	static uint8_t tiny[256];
	kpnp_arena tiny_arena;
	kpnp_arena_config cfg = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(tiny, sizeof tiny), NULL);
	const kpnp_class *c = NULL;
	body x;

	setup();
	kpnp_test_arena_start(&tiny_arena);
	TEST_ASSERT(kpnp_arena_init(&tiny_arena, &cfg) == KPNP_OK);
	class_head(&x, 7u, 1u, "MYMOD_e", 0u, 8u);
	field(&x, "MYMOD_a", 0u, 0u, 0u, 0u);
	field(&x, "MYMOD_b", 0u, 0u, 0u, 0u);
	field(&x, "MYMOD_c", 0u, 0u, 0u, 0u);
	field(&x, "MYMOD_d", 0u, 0u, 0u, 0u);
	field(&x, "MYMOD_e", 0u, 0u, 0u, 0u);
	field(&x, "MYMOD_f", 0u, 0u, 0u, 0u);
	field(&x, "MYMOD_g", 0u, 0u, 0u, 0u);
	field(&x, "MYMOD_h", 0u, 0u, 0u, 0u);
	CHECK_R(kpnp_classdef_read(span_of(&x), &fx.a2.env, &tiny_arena, &c), KPNP_E_NOMEM);
	TEST_CHECK(c == NULL && kpnp_arena_used(&tiny_arena) == 0u);
}

/* 7.2: the writer's refusals: a class number of 0 or over 65535, a name that breaks 6.1. */
static void classdef_writer(void)
{
	kpnp_classdef d;
	uint8_t out[BODY_MAX];
	size_t len = 7u;

	setup();
	d = fx.a2.def[5];
	d.id = kpnp_class_id_of(0u);
	CHECK_R(kpnp_classdef_write(&d, kpnp_mspan_of(out, sizeof out), &len), KPNP_E_INVALID);
	TEST_CHECK(len == 0u);
	d.id = kpnp_class_id_of(65536u);
	CHECK_R(kpnp_classdef_write(&d, kpnp_mspan_of(out, sizeof out), &len), KPNP_E_INVALID);
	d = fx.a2.def[5];
	d.name.len = 0u;
	CHECK_R(kpnp_classdef_write(&d, kpnp_mspan_of(out, sizeof out), &len), KPNP_E_INVALID);
	d = fx.a2.def[5];
	CHECK_R(kpnp_classdef_write(&d, kpnp_mspan_of(out, 3u), &len), KPNP_E_BUFFER);
	TEST_CHECK(len == 0u);
}

/* 7.3, REQ-FORM-017: a greatest length above 4294967295 in a field of form 2 and encoding 0 or 1 is a protocol error
   (KPNP_E_RANGE from the reader, KPNP_E_INVALID from the writer); 4294967295 is accepted, and so is any param of a
   form 2 field of an encoding this document does not define, which gives the param no meaning. */
static void form2_length_bound(void)
{
	static const struct {
		uint64_t enc, param;
		kpnp_result want;
	} rows[] = {
		{0u, 0u, KPNP_OK},
		{0u, UINT64_C(4294967295), KPNP_OK},
		{0u, UINT64_C(4294967296), KPNP_E_RANGE},
		{0u, UINT64_MAX, KPNP_E_RANGE},
		{1u, UINT64_C(4294967295), KPNP_OK},
		{1u, UINT64_C(4294967296), KPNP_E_RANGE},
		{7u, UINT64_C(1) << 40, KPNP_OK},
	};
	kpnp_fielddef fd;
	kpnp_classdef d;
	uint8_t out[BODY_MAX];
	size_t len = 0u;
	size_t i;
	body x;

	setup();
	for (i = 0u; i < COUNT_OF(rows); i++) {
		const kpnp_class *c = NULL;

		class_head(&x, 7u, 3u, "MYMOD_ev", 0u, 1u);
		field(&x, "MYMOD_a", 2u, rows[i].enc, rows[i].param, 0u);
		if (rows[i].want == KPNP_OK) {
			CHECK_R(read_class(span_of(&x), &c), KPNP_OK);
			TEST_CHECK(c != NULL);
			setup();
		} else {
			class_refused(&x, rows[i].want);
		}
		memset(&fd, 0, sizeof fd);
		fd.size = (uint32_t)sizeof fd;
		fd.name.len = 7u;
		memcpy(fd.name.text, "MYMOD_a", 7u);
		fd.form = 2u;
		fd.enc = rows[i].enc;
		fd.param = rows[i].param;
		d = fx.a2.def[5];
		d.fields = &fd;
		d.field_count = 1u;
		CHECK_R(kpnp_classdef_write(&d, kpnp_mspan_of(out, sizeof out), &len),
		        rows[i].want == KPNP_OK ? KPNP_OK : KPNP_E_INVALID);
		TEST_CHECK((len == 0u) == (rows[i].want != KPNP_OK));
	}
}

/* ---- TABLEDEF ---- */

static kpnp_result read_table(const body *x, kpnp_tabledef *t)
{
	memset(t, 0, sizeof *t);
	t->size = (uint32_t)sizeof *t;
	return kpnp_tabledef_read(span_of(x), KPNP_CLIENT_LIMIT_MAX, t);
}

static void table_head(body *x, uint64_t id, const char *name, uint64_t entries, uint64_t length)
{
	x->n = 0u;
	put_varint(x, id);
	put_text(x, name);
	put_varint(x, entries);
	put_varint(x, length);
}

/* REQ-TABLE-009: a table number is 1 to 65535. */
static void tabledef_number(void)
{
	body x;
	kpnp_tabledef t;

	table_head(&x, 0u, "t.a", 1u, 1u);
	CHECK_R(read_table(&x, &t), KPNP_E_RANGE);
	table_head(&x, 65536u, "t.a", 1u, 1u);
	CHECK_R(read_table(&x, &t), KPNP_E_RANGE);
	table_head(&x, UINT64_MAX, "t.a", 1u, 1u);
	CHECK_R(read_table(&x, &t), KPNP_E_RANGE);
	table_head(&x, 65535u, "t.a", 1u, 1u);
	CHECK_R(read_table(&x, &t), KPNP_OK);
	TEST_CHECK(t.id.v == 65535u);
	table_head(&x, 1u, "t.a", 1u, 1u);
	CHECK_R(read_table(&x, &t), KPNP_OK);
}

/* REQ-LIMIT-003: a table of more entries than the client's max_table_entries is KPNP_E_RANGE; the limit itself is
   1 to KPNP_CLIENT_LIMIT_MAX. */
static void tabledef_entries_limit(void)
{
	body x;
	kpnp_tabledef t;

	table_head(&x, 1u, "kp.sounds", 131072u, 0u);
	memset(&t, 0, sizeof t);
	t.size = (uint32_t)sizeof t;
	CHECK_R(kpnp_tabledef_read(span_of(&x), 65536u, &t), KPNP_E_RANGE);
	CHECK_R(kpnp_tabledef_read(span_of(&x), 131071u, &t), KPNP_E_RANGE);
	CHECK_R(kpnp_tabledef_read(span_of(&x), 131072u, &t), KPNP_OK);
	TEST_CHECK(t.entries == 131072u);
	table_head(&x, 1u, "kp.sounds", 65536u, 0u);
	CHECK_R(kpnp_tabledef_read(span_of(&x), 65536u, &t), KPNP_OK);
	CHECK_R(kpnp_tabledef_read(span_of(&x), 0u, &t), KPNP_E_INVALID);
	CHECK_R(kpnp_tabledef_read(span_of(&x), (uint64_t)KPNP_CLIENT_LIMIT_MAX + 1u, &t), KPNP_E_INVALID);
	table_head(&x, 0u, "kp.sounds", 131072u, 0u);
	CHECK_R(kpnp_tabledef_read(span_of(&x), 65536u, &t), KPNP_E_RANGE);
}

/* 7.5, 7.3 (encoding 4), REQ-FRAME-009: a table of 0 entries is valid; entries and length are any value up to the
   limit; bytes after the last field are ignored. */
static void empty_table(void)
{
	body x;
	kpnp_tabledef t;

	table_head(&x, 3u, "t.empty", 0u, 0u);
	CHECK_R(read_table(&x, &t), KPNP_OK);
	TEST_CHECK(t.entries == 0u && t.length == 0u);
	table_head(&x, 3u, "t.big", KPNP_CLIENT_LIMIT_MAX, UINT64_MAX);
	put_byte(&x, 0x55u);
	CHECK_R(read_table(&x, &t), KPNP_OK);
	TEST_CHECK(t.entries == KPNP_CLIENT_LIMIT_MAX && t.length == UINT64_MAX);
}

/* 7.5: two tables with one name are not an error (only a table number declared twice is, and a reader takes a body
   alone); both bodies are read. */
static void table_names(void)
{
	body x;
	kpnp_tabledef t;

	table_head(&x, 1u, "t.same", 1u, 1u);
	CHECK_R(read_table(&x, &t), KPNP_OK);
	table_head(&x, 2u, "t.same", 1u, 1u);
	CHECK_R(read_table(&x, &t), KPNP_OK);
}

/* 6.1, 7.5: the name follows the field name rule; a cut body is KPNP_E_SHORT, and the struct is untouched on any
   error. */
static void tabledef_name_and_cuts(void)
{
	body x;
	kpnp_tabledef t;
	kpnp_tabledef before;
	size_t cut;

	table_head(&x, 2u, "1ab", 1u, 1u);
	CHECK_R(read_table(&x, &t), KPNP_E_MALFORMED);
	table_head(&x, 2u, "t.ok", 300u, 300u);
	for (cut = 0u; cut < x.n; cut++) {
		memset(&t, 0x5A, sizeof t);
		t.size = (uint32_t)sizeof t;
		before = t;
		CHECK_R(kpnp_tabledef_read(kpnp_span_of(x.b, cut), KPNP_CLIENT_LIMIT_MAX, &t), KPNP_E_SHORT);
		TEST_CHECK(memcmp(&t, &before, sizeof t) == 0);
	}
}

static void tabledef_writer(void)
{
	kpnp_tabledef t;
	uint8_t out[64];
	size_t len = 3u;

	memset(&t, 0, sizeof t);
	t.size = (uint32_t)sizeof t;
	t.id = kpnp_table_id_of(1u);
	t.name.len = 3u;
	memcpy(t.name.text, "t.a", 3u);
	t.entries = 2u;
	t.length = 5u;
	CHECK_R(kpnp_tabledef_write(&t, kpnp_mspan_of(out, sizeof out), &len), KPNP_OK);
	TEST_CHECK(len == 7u && memcmp(out, "\x01\x03t.a\x02\x05", 7u) == 0);
	CHECK_R(kpnp_tabledef_write(&t, kpnp_mspan_of(out, 6u), &len), KPNP_E_BUFFER);
	TEST_CHECK(len == 0u);
	t.name.text[0] = '1';
	CHECK_R(kpnp_tabledef_write(&t, kpnp_mspan_of(out, sizeof out), &len), KPNP_E_INVALID);
}

/* ---- TABLESET ---- */

static kpnp_result read_set(const uint8_t *p, size_t n, kpnp_tableset *m)
{
	memset(m, 0, sizeof *m);
	m->size = (uint32_t)sizeof *m;
	return kpnp_tableset_read(kpnp_span_of(p, n), &fx.a2.env, m);
}

/* REQ-TABLE-003 to REQ-TABLE-006 (table 1 of A.2: 8 entries, values of at most 63 bytes). */
static void tableset_rules(void)
{
	static const uint8_t ok[] = {0x01, 0x07, 'a', 'b'};
	static const uint8_t undeclared[] = {0x09, 0x00, 'a'};
	static const uint8_t zero_table[] = {0x00, 0x00, 'a'};
	static const uint8_t huge_table[] = {0xFF, 0xFF, 0x7F, 0x00, 'a'};
	static const uint8_t index_at_entries[] = {0x01, 0x08, 'a'};
	static const uint8_t zero_byte[] = {0x01, 0x01, 'a', 0x00, 'b'};
	static const uint8_t empty[] = {0x01, 0x00};
	static const uint8_t cut_index[] = {0x01};
	uint8_t longest[2u + 64u];
	kpnp_tableset m;

	setup();
	CHECK_R(read_set(ok, sizeof ok, &m), KPNP_OK);
	TEST_CHECK(m.table.v == 1u && m.index == 7u && m.value.n == 2u && m.value.p == ok + 2u);
	CHECK_R(read_set(undeclared, sizeof undeclared, &m), KPNP_E_RANGE);
	CHECK_R(read_set(zero_table, sizeof zero_table, &m), KPNP_E_RANGE);
	CHECK_R(read_set(huge_table, sizeof huge_table, &m), KPNP_E_RANGE);
	CHECK_R(read_set(index_at_entries, sizeof index_at_entries, &m), KPNP_E_RANGE);
	CHECK_R(read_set(zero_byte, sizeof zero_byte, &m), KPNP_E_MALFORMED);
	CHECK_R(read_set(empty, sizeof empty, &m), KPNP_OK); /* an empty value clears the entry */
	TEST_CHECK(m.value.n == 0u);
	CHECK_R(read_set(cut_index, sizeof cut_index, &m), KPNP_E_SHORT);
	CHECK_R(read_set(NULL, 0u, &m), KPNP_E_SHORT);
	longest[0] = 0x01u;
	longest[1] = 0x00u;
	memset(longest + 2u, 'z', 63u);
	CHECK_R(read_set(longest, 2u + 63u, &m), KPNP_OK); /* the table's length */
	longest[2u + 63u] = 'z';
	CHECK_R(read_set(longest, 2u + 64u, &m), KPNP_E_RANGE);
}

/* The range rules come before the zero byte, and a table whose lookup fails with an error gives that error. */
static kpnp_result table_fails(void *user, kpnp_table_id id, kpnp_tabledef *out)
{
	(void)user;
	(void)id;
	(void)out;
	return KPNP_E_NOMEM;
}

static void tableset_order_and_lookup(void)
{
	static const uint8_t both[] = {0x01, 0x09, 'a', 0x00};
	static const uint8_t ok[] = {0x01, 0x01, 'a'};
	kpnp_tableset m;
	kpnp_table_env env;

	setup();
	CHECK_R(read_set(both, sizeof both, &m), KPNP_E_RANGE);
	env = fx.a2.env;
	env.table_of = table_fails;
	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	CHECK_R(kpnp_tableset_read(kpnp_span_of(ok, sizeof ok), &env, &m), KPNP_E_NOMEM);
}

static void tableset_writer(void)
{
	static const uint8_t bytes[] = {0x02, 0x03, 'x', 'y'};
	kpnp_tableset m;
	uint8_t out[16];
	size_t len = 3u;

	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	m.table = kpnp_table_id_of(2u);
	m.index = 3u;
	m.value = kpnp_span_of((const uint8_t *)"xy", 2u);
	CHECK_R(kpnp_tableset_write(&m, kpnp_mspan_of(out, sizeof out), &len), KPNP_OK);
	TEST_CHECK(len == sizeof bytes && memcmp(out, bytes, len) == 0);
	CHECK_R(kpnp_tableset_write(&m, kpnp_mspan_of(out, 3u), &len), KPNP_E_BUFFER);
	TEST_CHECK(len == 0u);
	m.value = kpnp_span_of((const uint8_t *)"x\0", 2u);
	CHECK_R(kpnp_tableset_write(&m, kpnp_mspan_of(out, sizeof out), &len), KPNP_E_INVALID);
	m.value = kpnp_span_of(NULL, 0u);
	CHECK_R(kpnp_tableset_write(&m, kpnp_mspan_of(out, sizeof out), &len), KPNP_OK);
	TEST_CHECK(len == 2u);
}

/* ---- BASELINE ---- */

static kpnp_result read_baseline(const uint8_t *p, size_t n, kpnp_record *rec)
{
	kpnp_wval row[KPNP_CLASS_MAX_FIELDS];

	memset(rec, 0, sizeof *rec);
	rec->size = (uint32_t)sizeof *rec;
	return kpnp_baseline_read(kpnp_span_of(p, n), &fx.ctx, rec, row);
}

/* REQ-BASELINE-005 to REQ-BASELINE-007, 8.5: entity 0, an entity at or above max_entities, a class that is not of
   kind 1, a class that is not declared, and head bits 0 and 1 are KPNP_E_RANGE. */
static void baseline_rules(void)
{
	static const uint8_t entity_zero[] = {0x00, 0x01, 0x04, 0x06};
	static const uint8_t entity_last[] = {0xFF, 0x0F, 0x01, 0x04, 0x06}; /* 2047 */
	static const uint8_t entity_max[] = {0x80, 0x10, 0x01, 0x04, 0x06}; /* 2048 */
	static const uint8_t entity_huge[] = {0x80, 0x80, 0x80, 0x80, 0x10, 0x01, 0x04, 0x06};
	static const uint8_t player_class[] = {0x05, 0x02, 0x04, 0x06};
	static const uint8_t event_class[] = {0x05, 0x03, 0x04, 0x06};
	static const uint8_t no_class[] = {0x05, 0x09, 0x04, 0x06};
	static const uint8_t class_zero[] = {0x05, 0x00, 0x04, 0x06};
	static const uint8_t head_bit0[] = {0x05, 0x01, 0x01};
	static const uint8_t head_bit1[] = {0x05, 0x01, 0x02, 0x00};
	kpnp_record rec;

	setup();
	CHECK_R(read_baseline(entity_zero, sizeof entity_zero, &rec), KPNP_E_RANGE);
	CHECK_R(read_baseline(entity_last, sizeof entity_last, &rec), KPNP_OK);
	TEST_CHECK(rec.entity.v == 2047u);
	CHECK_R(read_baseline(entity_max, sizeof entity_max, &rec), KPNP_E_RANGE);
	CHECK_R(read_baseline(entity_huge, sizeof entity_huge, &rec), KPNP_E_RANGE);
	CHECK_R(read_baseline(player_class, sizeof player_class, &rec), KPNP_E_RANGE);
	CHECK_R(read_baseline(event_class, sizeof event_class, &rec), KPNP_E_RANGE);
	CHECK_R(read_baseline(no_class, sizeof no_class, &rec), KPNP_E_RANGE);
	CHECK_R(read_baseline(class_zero, sizeof class_zero, &rec), KPNP_E_RANGE);
	CHECK_R(read_baseline(head_bit0, sizeof head_bit0, &rec), KPNP_E_RANGE);
	CHECK_R(read_baseline(head_bit1, sizeof head_bit1, &rec), KPNP_E_RANGE);
}

/* 8.5: the values start from zero, so a field that is not sent is zero; an empty head is a baseline of nothing. */
static void baseline_values_from_zero(void)
{
	static const uint8_t bytes[] = {0x05, 0x01, 0x04, 0x06}; /* origin.x: zigzag 6, +3 units of 1/8: 3 */
	static const uint8_t bare[] = {0x05, 0x01, 0x00};
	kpnp_record rec;
	kpnp_wval row[KPNP_CLASS_MAX_FIELDS];
	size_t i;

	setup();
	memset(row, 0x7F, sizeof row);
	memset(&rec, 0, sizeof rec);
	rec.size = (uint32_t)sizeof rec;
	CHECK_R(kpnp_baseline_read(kpnp_span_of(bytes, sizeof bytes), &fx.ctx, &rec, row), KPNP_OK);
	TEST_CHECK(row[0].v == 3u);
	for (i = 1u; i < 8u; i++) {
		TEST_CHECK(row[i].v == 0u && row[i].bytes.n == 0u);
	}
	memset(row, 0x7F, sizeof row);
	CHECK_R(kpnp_baseline_read(kpnp_span_of(bare, sizeof bare), &fx.ctx, &rec, row), KPNP_OK);
	for (i = 0u; i < 8u; i++) {
		TEST_CHECK(row[i].v == 0u);
	}
}

/* 8.5: bytes after the values are KPNP_E_TRAILING; every shorter prefix is KPNP_E_SHORT. */
static void baseline_trailing_and_cuts(void)
{
	static const uint8_t bytes[] = {0x05, 0x01, 0x5C, 0xC0, 0x0C, 0x50, 0xC0, 0x01, 0x01, 0x00};
	kpnp_record rec;
	size_t cut;

	setup();
	CHECK_R(read_baseline(bytes, sizeof bytes - 1u, &rec), KPNP_OK);
	CHECK_R(read_baseline(bytes, sizeof bytes, &rec), KPNP_E_TRAILING);
	for (cut = 0u; cut < sizeof bytes - 1u; cut++) {
		CHECK_R(read_baseline(bytes, cut, &rec), KPNP_E_SHORT);
	}
}

/* The caller's record is untouched by a refused body, and the shape and start are set by the reader whatever the
   caller put there. */
static void baseline_record_members(void)
{
	static const uint8_t bad[] = {0x00, 0x01, 0x04, 0x06};
	static const uint8_t good[] = {0x05, 0x01, 0x04, 0x06};
	kpnp_record rec;
	kpnp_record before;
	kpnp_wval row[KPNP_CLASS_MAX_FIELDS];

	setup();
	memset(&rec, 0, sizeof rec);
	rec.size = (uint32_t)sizeof rec;
	rec.shape = KPNP_SHAPE_PLAYER;
	rec.start = KPNP_START_BASE;
	rec.entity = kpnp_entity_of(77u);
	before = rec;
	CHECK_R(kpnp_baseline_read(kpnp_span_of(bad, sizeof bad), &fx.ctx, &rec, row), KPNP_E_RANGE);
	TEST_CHECK(memcmp(&rec, &before, sizeof rec) == 0);
	CHECK_R(kpnp_baseline_read(kpnp_span_of(good, sizeof good), &fx.ctx, &rec, row), KPNP_OK);
	TEST_CHECK(rec.shape == KPNP_SHAPE_BASELINE && rec.start == KPNP_START_ZERO && rec.entity.v == 5u);
	TEST_CHECK(rec.ref == 0u && rec.step == 0u && rec.class_id.v == 1u);
}

/* 8.5: the writer's refusals: entity 0, a class that is not of kind 1, a head bit beyond the fields. */
static void baseline_writer(void)
{
	kpnp_record rec;
	kpnp_wval row[KPNP_CLASS_MAX_FIELDS];
	uint8_t out[64];
	size_t len = 5u;

	setup();
	memset(row, 0, sizeof row);
	memset(&rec, 0, sizeof rec);
	rec.size = (uint32_t)sizeof rec;
	rec.entity = kpnp_entity_of(0u);
	CHECK_R(kpnp_baseline_write(&rec, fx.a2.cls[1], row, kpnp_mspan_of(out, sizeof out), &len), KPNP_E_INVALID);
	rec.entity = kpnp_entity_of(4u);
	CHECK_R(kpnp_baseline_write(&rec, fx.a2.cls[3], row, kpnp_mspan_of(out, sizeof out), &len), KPNP_E_INVALID);
	rec.head.w[0] = 1u << 20; /* field 18 of an 8-field class */
	CHECK_R(kpnp_baseline_write(&rec, fx.a2.cls[1], row, kpnp_mspan_of(out, sizeof out), &len), KPNP_E_INVALID);
	rec.head.w[0] = 0u;
	CHECK_R(kpnp_baseline_write(&rec, fx.a2.cls[1], row, kpnp_mspan_of(out, sizeof out), &len), KPNP_OK);
	TEST_CHECK(len == 3u && out[0] == 4u && out[1] == 1u && out[2] == 0u);
}

TEST_LIST = {
	{"a2_classdefs_both_ways", a2_classdefs_both_ways},
	{"a2_tabledefs_both_ways", a2_tabledefs_both_ways},
	{"a2_tableset_both_ways", a2_tableset_both_ways},
	{"a2_baseline_both_ways", a2_baseline_both_ways},
	{"count_before_arena", count_before_arena},
	{"cross_message_accepted", cross_message_accepted},
	{"count_255", count_255},
	{"cut_at_every_byte", cut_at_every_byte},
	{"compile_errors_reach_the_reader", compile_errors_reach_the_reader},
	{"class_number_range", class_number_range},
	{"unknown_bits_and_rate_ignored", unknown_bits_and_rate_ignored},
	{"fresh_by_kind", fresh_by_kind},
	{"trailing_bytes_ignored", trailing_bytes_ignored},
	{"bad_field_name", bad_field_name},
	{"arena_full", arena_full},
	{"classdef_writer", classdef_writer},
	{"form2_length_bound", form2_length_bound},
	{"tabledef_number", tabledef_number},
	{"tabledef_entries_limit", tabledef_entries_limit},
	{"empty_table", empty_table},
	{"table_names", table_names},
	{"tabledef_name_and_cuts", tabledef_name_and_cuts},
	{"tabledef_writer", tabledef_writer},
	{"tableset_rules", tableset_rules},
	{"tableset_order_and_lookup", tableset_order_and_lookup},
	{"tableset_writer", tableset_writer},
	{"baseline_rules", baseline_rules},
	{"baseline_values_from_zero", baseline_values_from_zero},
	{"baseline_trailing_and_cuts", baseline_trailing_and_cuts},
	{"baseline_record_members", baseline_record_members},
	{"baseline_writer", baseline_writer},
	{NULL, NULL},
};
