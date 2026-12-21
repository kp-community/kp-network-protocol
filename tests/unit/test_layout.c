/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.layout: classes compiled for the record codecs (kpnp/codec/class.h, kpnp_layout.h): the checks of a CLASSDEF
   that need the registry and the tables (RFC 7.2, 7.3, 7.4), the layout of a compiled field, and the bound on a
   record (9.1, 9.5). */

#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_argcheck.h"
#include "base/kpnp_bytes.h"
#include "base/kpnp_count.h"
#include "base/kpnp_names.h"
#include "codec/kpnp_layout.h"
#include "kpnp_test_a2.h"
#include "kpnp_test_arena.h"
#include "kpnp_test_result.h"

#define ARENA_BYTES 65536u

static uint8_t g_block[ARENA_BYTES];
static kpnp_arena g_arena;
static kpnp_a2 g_a2;
static kpnp_fielddef g_fields[KPNP_CLASS_MAX_FIELDS + 1u];

/* A fresh arena over g_block. */
static void arena_fresh(size_t bytes)
{
	kpnp_arena_config cfg = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_block, bytes), NULL);

	kpnp_test_arena_start(&g_arena);
	TEST_ASSERT(kpnp_arena_init(&g_arena, &cfg) == KPNP_OK);
}

static void setup(void)
{
	kpnp_a2_init(&g_a2);
	arena_fresh(ARENA_BYTES);
	memset(g_fields, 0, sizeof g_fields);
}

static void set_name(kpnp_name *n, const char *text)
{
	TEST_ASSERT(kpnp_name_from_cstr(text, n) == KPNP_OK);
}

/* A field as a test writes it: name, form, encoding, param, flags. */
#define F(...) ((kpnp_a2_field){__VA_ARGS__})

/* Field i of g_fields. */
static void set_field(size_t i, kpnp_a2_field f)
{
	g_fields[i].size = (uint32_t)sizeof g_fields[i];
	g_fields[i].form = f.form;
	g_fields[i].enc = f.enc;
	g_fields[i].param = f.param;
	g_fields[i].flags = f.flags;
	set_name(&g_fields[i].name, f.name);
}

/* The first n fields of g_fields, named f000, f001, ... and all declared as form, enc and param say. */
static void fill_fields(size_t n, uint64_t form, uint64_t enc, uint64_t param)
{
	char name[5];
	size_t i;

	for (i = 0u; i < n; i++) {
		name[0] = 'f';
		name[1] = (char)('0' + (i / 100u));
		name[2] = (char)('0' + ((i / 10u) % 10u));
		name[3] = (char)('0' + (i % 10u));
		name[4] = '\0';
		set_field(i, F(name, form, enc, param, 0u));
	}
}

/* The declaration of class number id over the first n entries of g_fields. */
static kpnp_classdef make_def(uint32_t id, uint64_t kind, const char *name, uint64_t rate, size_t n)
{
	kpnp_classdef d;

	memset(&d, 0, sizeof d);
	d.size = (uint32_t)sizeof d;
	d.id = kpnp_class_id_of(id);
	d.kind = kind;
	d.rate = rate;
	d.fields = g_fields;
	d.field_count = n;
	set_name(&d.name, name);
	return d;
}

/* Compiles into a fresh arena, with the tables of A.2. */
static kpnp_result compile_def(const kpnp_classdef *d, const kpnp_class **out)
{
	arena_fresh(ARENA_BYTES);
	return kpnp_class_compile(d, &g_a2.env, &g_arena, out);
}

/* Class 1 of the given kind and name, with the one field f in g_fields[0]. */
static kpnp_result compile_one(uint64_t kind, const char *class_name, kpnp_a2_field f, const kpnp_class **out)
{
	kpnp_classdef d;

	set_field(0u, f);
	d = make_def(1u, kind, class_name, kind == KPNP_KIND_CLIENT_EVENT ? 1u : 0u, 1u);
	return compile_def(&d, out);
}

static const kpnp_lfield *lf(const kpnp_class *c, size_t i)
{
	const kpnp_lfield *f = kpnp_class_lfield(c, i);

	TEST_ASSERT(f != NULL);
	return f;
}

/* ---- A.2's classes ---- */

/* 7.2, 7.3, 7.4, REQ-FORM-003 to -005, REQ-FNAME-001 to -006: the six classes of A.2 compile, and say what they
   were declared with. */
static void a2_classes(void)
{
	uint32_t id;
	const size_t want_max[KPNP_A2_CLASSES + 1u] = {0u, 186u, 97u, 100u, 77u, 67u, 121u};

	setup();
	TEST_ASSERT(kpnp_a2_compile(&g_a2, &g_arena) == KPNP_OK);
	for (id = 1u; id <= KPNP_A2_CLASSES; id++) {
		kpnp_classdef info;
		size_t i;

		TEST_ASSERT(g_a2.cls[id] != NULL);
		memset(&info, 0, sizeof info);
		info.size = (uint32_t)sizeof info;
		CHECK_R(kpnp_class_info(g_a2.cls[id], &info), KPNP_OK);
		TEST_CHECK(info.id.v == id && info.kind == g_a2.def[id].kind && info.rate == g_a2.def[id].rate);
		TEST_CHECK(info.field_count == g_a2.def[id].field_count && info.fields == NULL);
		TEST_CHECK(kpnp_name_eq(&info.name, &g_a2.def[id].name));
		TEST_CHECK_(kpnp_class_max_record(g_a2.cls[id]) == want_max[id], "class %u: max_record %u", (unsigned)id,
		            (unsigned)kpnp_class_max_record(g_a2.cls[id]));
		for (i = 0u; i < info.field_count; i++) {
			kpnp_fielddef f;

			memset(&f, 0, sizeof f);
			f.size = (uint32_t)sizeof f;
			CHECK_R(kpnp_class_field(g_a2.cls[id], i, &f), KPNP_OK);
			TEST_CHECK(f.form == g_a2.fields[id][i].form);
			TEST_CHECK(f.enc == g_a2.fields[id][i].enc && f.param == g_a2.fields[id][i].param);
			TEST_CHECK(f.flags == g_a2.fields[id][i].flags && kpnp_name_eq(&f.name, &g_a2.fields[id][i].name));
			TEST_CHECK(lf(g_a2.cls[id], i)->known == 1u);
		}
	}
}

static void check_entity_fields(const kpnp_class *c)
{
	size_t i;

	for (i = 0u; i < 8u; i++) {
		TEST_CHECK_(lf(c, i)->reg != NULL && lf(c, i)->exact == 0u && lf(c, i)->has_default == 0u, "entity field %u",
		            (unsigned)i);
	}
	TEST_CHECK(lf(c, 4)->table_entries == 8u && lf(c, 0)->table_entries == 0u);
}

static void check_player_fields(const kpnp_class *c)
{
	size_t i;

	for (i = 0u; i < 5u; i++) {
		TEST_CHECK_(lf(c, i)->exact == (i < 3u), "player field %u exact", (unsigned)i);
	}
}

static void check_sound_fields(const kpnp_class *c)
{
	TEST_CHECK(lf(c, 0)->table_entries == 8u && lf(c, 0)->reg != NULL);
	TEST_CHECK(kpnp_lfield_ranged(lf(c, 2)) && kpnp_lfield_ranged(lf(c, 3)));
	TEST_CHECK(!kpnp_lfield_ranged(lf(c, 4)) && !kpnp_lfield_ranged(lf(c, 1)));
	TEST_CHECK(lf(c, 3)->has_default == 1u && lf(c, 3)->default_add == 255u);
	TEST_CHECK(lf(c, 4)->has_default == 1u && lf(c, 4)->default_add == 64u);
	TEST_CHECK(lf(c, 0)->has_default == 0u && lf(c, 2)->has_default == 0u);
}

static void check_input_fields(const kpnp_class *c)
{
	size_t i;

	for (i = 0u; i < 4u; i++) {
		TEST_CHECK_(lf(c, i)->exact && lf(c, i)->reg != NULL && lf(c, i)->flags == KPNP_FIELD_EXACT, "input field %u",
		            (unsigned)i);
	}
}

/* 7.4: what the compiled fields of A.2 hold: the registry entry, the table's entries, exactness, the defaults. */
static void a2_fields(void)
{
	setup();
	TEST_ASSERT(kpnp_a2_compile(&g_a2, &g_arena) == KPNP_OK);
	check_entity_fields(g_a2.cls[1]);
	check_player_fields(g_a2.cls[2]);
	check_sound_fields(g_a2.cls[3]);
	check_input_fields(g_a2.cls[4]);
	TEST_CHECK(lf(g_a2.cls[5], 0)->reg == NULL && lf(g_a2.cls[5], 1)->reg == NULL);
	TEST_CHECK(lf(g_a2.cls[5], 0)->known == 1u && lf(g_a2.cls[5], 1)->known == 1u);
	TEST_CHECK(kpnp_class_lfield(g_a2.cls[5], 2) == NULL);
	TEST_CHECK(lf(g_a2.cls[6], 6)->known && lf(g_a2.cls[6], 0)->reg != NULL && lf(g_a2.cls[6], 4)->table_entries == 8u);
}

/* A name run of a body, as text. */
static bool run_is_name(kpnp_reader *r, const kpnp_name *n)
{
	kpnp_span run = kpnp_read_run(r);

	return run.n == n->len && memcmp(run.p, n->text, n->len) == 0;
}

/* The bytes of the CLASSDEF body of class id are what its declaration says, member by member. */
static void check_classdef_body(uint32_t id)
{
	const kpnp_classdef *d = &g_a2.def[id];
	kpnp_reader r;
	size_t i;

	kpnp_reader_init(&r, kpnp_a2_classdef_body(id));
	TEST_CHECK_(kpnp_read_varint(&r) == id && kpnp_read_varint(&r) == d->kind, "class %u: number and kind",
	            (unsigned)id);
	TEST_CHECK_(run_is_name(&r, &d->name), "class %u: name", (unsigned)id);
	TEST_CHECK_(kpnp_read_varint(&r) == d->rate && kpnp_read_varint(&r) == d->field_count, "class %u: rate, count",
	            (unsigned)id);
	for (i = 0u; i < d->field_count; i++) {
		const kpnp_fielddef *f = &g_a2.fields[id][i];

		TEST_CHECK_(run_is_name(&r, &f->name), "class %u field %u: name", (unsigned)id, (unsigned)i);
		TEST_CHECK_(kpnp_read_varint(&r) == f->form && kpnp_read_varint(&r) == f->enc, "class %u field %u: form, enc",
		            (unsigned)id, (unsigned)i);
		TEST_CHECK_(kpnp_read_varint(&r) == f->param && kpnp_read_varint(&r) == f->flags,
		            "class %u field %u: param, flags", (unsigned)id, (unsigned)i);
	}
	TEST_CHECK_(kpnp_reader_result(&r) == KPNP_OK && kpnp_reader_at_end(&r), "class %u: the body is all read",
	            (unsigned)id);
}

/* The fixture's bytes of every class and table agree with its declarations, so that a test that has only the
   bytes (the declaration codec's) and one that has only the values hold the same thing. */
static void a2_bytes_match(void)
{
	uint32_t id;

	setup();
	for (id = 1u; id <= KPNP_A2_CLASSES; id++) {
		check_classdef_body(id);
	}
	for (id = 1u; id <= KPNP_A2_TABLES; id++) {
		const kpnp_tabledef *t = &g_a2.table[id];
		kpnp_reader r;

		kpnp_reader_init(&r, kpnp_a2_tabledef_body(id));
		TEST_CHECK(kpnp_read_varint(&r) == id && run_is_name(&r, &t->name));
		TEST_CHECK(kpnp_read_varint(&r) == t->entries && kpnp_read_varint(&r) == t->length);
		TEST_CHECK(kpnp_reader_result(&r) == KPNP_OK && kpnp_reader_at_end(&r));
	}
	TEST_CHECK(kpnp_a2_classdef_body(0u).n == 0u && kpnp_a2_classdef_body(7u).n == 0u);
	TEST_CHECK(kpnp_a2_tabledef_body(0u).n == 0u && kpnp_a2_tabledef_body(3u).n == 0u);
}

/* ---- the declarations a registered type accepts (7.4) ---- */

enum { T_INTEGER, T_REAL, T_ANGLE, T_INDEX, T_ENTITY, T_BYTES, T_COUNT };

typedef struct decl_form {
	uint64_t form;
	uint64_t enc;
	uint64_t param; /* one the type accepts when it accepts the form and encoding at all */
	const char *axis;
} decl_form;

/* The nine form and encoding pairs 7.3 defines; for encoding 4 the param is table 1, "kp.models". */
static const decl_form defined[] = {{0u, 0u, 0u, "enc:0/0"},  {0u, 1u, 0u, "enc:0/1"},  {0u, 2u, 0u, "enc:0/2"},
                                    {0u, 3u, 16u, "enc:0/3"}, {0u, 4u, 1u, "enc:0/4"},  {0u, 5u, 0u, "enc:0/5"},
                                    {1u, 0u, 0u, "enc:1/0"},  {2u, 0u, 64u, "enc:2/0"}, {2u, 1u, 64u, "enc:2/1"}};

/* The field that stands for each registered type, with the kind of class it is registered for, and the declarations
   RFC 7.4 gives the type: "Y" for one a client MUST accept, "." for one it refuses, in the order of `defined`. */
static const struct {
	const char *name;
	uint64_t kind;
	const char *class_name;
	const char *accepts;
} types[T_COUNT] = {{"frame", KPNP_KIND_ENTITY, "kp.entity", "YYY......"},
                    {"origin.x", KPNP_KIND_ENTITY, "kp.entity", "YYY...Y.."},
                    {"angles.y", KPNP_KIND_ENTITY, "kp.entity", "YYYY..Y.."},
                    {"modelindex", KPNP_KIND_ENTITY, "kp.entity", "....Y...."},
                    {"entity", KPNP_KIND_EVENT, "kp.sound", ".....Y..."},
                    {"parts", KPNP_KIND_ENTITY, "kp.entity", ".......YY"}};

/* REQ-FNAME-001 to -007, enc:*: every registered type against every defined form and encoding. */
static void field_acceptance(void)
{
	size_t t;
	size_t k;

	setup();
	for (t = 0u; t < T_COUNT; t++) {
		for (k = 0u; k < COUNT_OF(defined); k++) {
			const kpnp_class *c;
			kpnp_a2_field f = F(types[t].name, defined[k].form, defined[k].enc, defined[k].param, 0u);
			kpnp_result r = compile_one(types[t].kind, types[t].class_name, f, &c);

			TEST_CHECK_(r == (types[t].accepts[k] == 'Y' ? KPNP_OK : KPNP_E_RANGE), "%s as %s: %s", types[t].name,
			            defined[k].axis, kpnp_result_name(r));
		}
	}
}

/* 7.4, REQ-FNAME-002, -003: a real takes any divisor, an angle too. REQ-FNAME-001, REQ-FNAME-027: an integer field is
   declared with divisor 0, and a registered integer field declared with another divisor is refused, whatever its
   encoding. */
static void integer_divisor(void)
{
	const kpnp_class *c;
	const uint64_t divisors[] = {1u, 8u, 255u, UINT64_MAX};
	size_t i;

	setup();
	for (i = 0u; i < COUNT_OF(divisors); i++) {
		CHECK_R(compile_one(KPNP_KIND_ENTITY, "kp.entity", F("frame", 0u, 0u, divisors[i], 0u), &c), KPNP_E_RANGE);
		CHECK_R(compile_one(KPNP_KIND_ENTITY, "kp.entity", F("frame", 0u, 1u, divisors[i], 0u), &c), KPNP_E_RANGE);
		CHECK_R(compile_one(KPNP_KIND_ENTITY, "kp.entity", F("frame", 0u, 2u, divisors[i], 0u), &c), KPNP_E_RANGE);
		CHECK_R(compile_one(KPNP_KIND_ENTITY, "kp.entity", F("origin.x", 0u, 2u, divisors[i], 0u), &c), KPNP_OK);
		CHECK_R(compile_one(KPNP_KIND_ENTITY, "kp.entity", F("angles.y", 0u, 1u, divisors[i], 0u), &c), KPNP_OK);
		/* a name the registry does not hold takes any divisor */
		CHECK_R(compile_one(KPNP_KIND_ENTITY, "kp.entity", F("MYMOD_n", 0u, 0u, divisors[i], 0u), &c), KPNP_OK);
	}
	CHECK_R(compile_one(KPNP_KIND_ENTITY, "kp.entity", F("frame", 0u, 0u, 0u, 0u), &c), KPNP_OK);
}

/* 7.4, REQ-FNAME-003: an angle is accepted as encoding 3 and also as a real (form 0 encodings 0 to 2 with any
   divisor, or form 1): the angle in every form it may be declared in. */
static void angle_as_real(void)
{
	const kpnp_class *c;

	setup();
	CHECK_R(compile_one(KPNP_KIND_ENTITY, "kp.entity", F("angles.y", 0u, 3u, 16u, 0u), &c), KPNP_OK);
	CHECK_R(compile_one(KPNP_KIND_ENTITY, "kp.entity", F("angles.y", 0u, 0u, 0u, 0u), &c), KPNP_OK);
	CHECK_R(compile_one(KPNP_KIND_ENTITY, "kp.entity", F("angles.y", 0u, 2u, 100u, 0u), &c), KPNP_OK);
	CHECK_R(compile_one(KPNP_KIND_ENTITY, "kp.entity", F("angles.y", 1u, 0u, 0u, 0u), &c), KPNP_OK);
	CHECK_R(compile_one(KPNP_KIND_ENTITY, "kp.entity", F("angles.y", 2u, 0u, 4u, 0u), &c), KPNP_E_RANGE);
}

/* REQ-FORM-004: "bits" from 8 to 32, for a registered angle and for any other field of encoding 3. */
static void angle_bits(void)
{
	const kpnp_class *c;
	const uint64_t bad[] = {0u, 1u, 7u, 33u, 64u, UINT64_MAX};
	const uint64_t good[] = {8u, 9u, 16u, 31u, 32u};
	const char *names[] = {"angles.y", "MYMOD_a"};
	size_t n;
	size_t i;

	setup();
	for (n = 0u; n < 2u; n++) {
		for (i = 0u; i < COUNT_OF(bad); i++) {
			CHECK_R(compile_one(KPNP_KIND_ENTITY, "kp.entity", F(names[n], 0u, 3u, bad[i], 0u), &c), KPNP_E_RANGE);
		}
		for (i = 0u; i < COUNT_OF(good); i++) {
			CHECK_R(compile_one(KPNP_KIND_ENTITY, "kp.entity", F(names[n], 0u, 3u, good[i], 0u), &c), KPNP_OK);
		}
	}
}

/* REQ-FORM-003: a form other than 0, 1 or 2, because the rest of a record could not be read. */
static void form_range(void)
{
	const kpnp_class *c;
	const uint64_t forms[] = {3u, 4u, 255u, UINT64_C(1) << 32, UINT64_C(1) << 63, UINT64_MAX};
	size_t i;

	setup();
	for (i = 0u; i < COUNT_OF(forms); i++) {
		CHECK_R(compile_one(KPNP_KIND_ENTITY, "kp.entity", F("frame", forms[i], 0u, 0u, 0u), &c), KPNP_E_RANGE);
		CHECK_R(compile_one(KPNP_KIND_ENTITY, "kp.entity", F("MYMOD_a", forms[i], 7u, 9u, 0u), &c), KPNP_E_RANGE);
		CHECK_R(compile_one(7u, "MYMOD_c", F("MYMOD_a", forms[i], 0u, 0u, 0u), &c), KPNP_E_RANGE);
	}
}

/* 7.3, REQ-FORM-012, REQ-FORM-014, REQ-CLASS-014: an encoding this document does not define makes the field one the
   client does not know, with any param, whatever the name. */
static void unknown_encodings(void)
{
	const kpnp_class *c;
	const uint64_t enc[][2] = {{0u, 9u}, {1u, 1u}, {2u, 7u}, {0u, 6u}, {1u, 2u}, {2u, 2u}, {0u, UINT64_MAX}};
	const char *names[] = {"frame", "origin.x", "parts", "MYMOD_a"};
	size_t i;
	size_t n;

	setup();
	for (i = 0u; i < COUNT_OF(enc); i++) {
		for (n = 0u; n < 4u; n++) {
			CHECK_R(compile_one(KPNP_KIND_ENTITY, "kp.entity", F(names[n], enc[i][0], enc[i][1], UINT64_MAX, 0u), &c),
			        KPNP_OK);
			TEST_CHECK_(lf(c, 0)->known == 0u && lf(c, 0)->reg == NULL && !kpnp_lfield_ranged(lf(c, 0)) &&
			                lf(c, 0)->has_default == 0u,
			            "form %u enc %u of %s", (unsigned)enc[i][0], (unsigned)enc[i][1], names[n]);
			TEST_CHECK(lf(c, 0)->form == enc[i][0] && lf(c, 0)->enc == enc[i][1] && lf(c, 0)->param == UINT64_MAX);
		}
	}
	/* an unknown encoding of a registered volume is not a default: the field is not used */
	CHECK_R(compile_one(KPNP_KIND_EVENT, "kp.sound", F("volume", 1u, 3u, 0u, 0u), &c), KPNP_OK);
	TEST_CHECK(lf(c, 0)->has_default == 0u && lf(c, 0)->reg == NULL);
}

/* 7.4, REQ-FNAME-015 to -018: a registered name has its meaning in every class of its kind, and in a class of
   another kind it is a name the client does not know; a name of a mod is unknown whatever its shape. */
static void field_kind_scope(void)
{
	const kpnp_class *c;
	const kpnp_reg_name *r1;
	const kpnp_reg_name *r3;

	setup();
	CHECK_R(compile_one(KPNP_KIND_ENTITY, "MYMOD_e", F("origin.x", 0u, 2u, 8u, 0u), &c), KPNP_OK);
	r1 = lf(c, 0)->reg;
	CHECK_R(compile_one(KPNP_KIND_EVENT, "MYMOD_e", F("origin.x", 0u, 2u, 8u, 0u), &c), KPNP_OK);
	r3 = lf(c, 0)->reg;
	TEST_CHECK(r1 != NULL && r3 != NULL && r1 != r3 && r1->kind == KPNP_KIND_ENTITY && r3->kind == KPNP_KIND_EVENT);
	CHECK_R(compile_one(KPNP_KIND_PLAYER, "MYMOD_p", F("origin.x", 0u, 2u, 8u, 0u), &c), KPNP_OK);
	TEST_CHECK(lf(c, 0)->reg == NULL);
	CHECK_R(compile_one(7u, "MYMOD_u", F("origin.x", 0u, 2u, 8u, 0u), &c), KPNP_OK);
	TEST_CHECK(lf(c, 0)->reg == NULL);
	CHECK_R(compile_one(KPNP_KIND_NONE, "MYMOD_u", F("origin.x", 0u, 2u, 8u, 0u), &c), KPNP_OK);
	TEST_CHECK(lf(c, 0)->reg == NULL);
	/* registered for entities only: a form the entity type refuses is no error in an event class */
	CHECK_R(compile_one(KPNP_KIND_EVENT, "kp.sound", F("frame", 2u, 0u, 64u, 0u), &c), KPNP_OK);
	TEST_CHECK(lf(c, 0)->reg == NULL);
	CHECK_R(compile_one(KPNP_KIND_ENTITY, "kp.entity", F("pm.origin.x", 2u, 0u, 64u, 0u), &c), KPNP_OK);
	TEST_CHECK(lf(c, 0)->reg == NULL);
	CHECK_R(compile_one(KPNP_KIND_PLAYER, "kp.player", F("pm.origin.x", 2u, 0u, 64u, 0u), &c), KPNP_E_RANGE);
	CHECK_R(compile_one(KPNP_KIND_INPUT, "kp.usercmd", F("buttons", 0u, 0u, 0u, 0u), &c), KPNP_OK);
	TEST_CHECK(lf(c, 0)->reg != NULL);
	/* the name is matched byte for byte, and a mod's name is unknown whatever it looks like */
	CHECK_R(compile_one(KPNP_KIND_ENTITY, "kp.entity", F("Origin.x", 2u, 0u, 64u, 0u), &c), KPNP_OK);
	TEST_CHECK(lf(c, 0)->reg == NULL);
	CHECK_R(compile_one(KPNP_KIND_ENTITY, "kp.entity", F("MYMOD_x", 0u, 0u, 0u, 0u), &c), KPNP_OK);
	TEST_CHECK(lf(c, 0)->reg == NULL && lf(c, 0)->known == 1u);
	CHECK_R(compile_one(KPNP_KIND_ENTITY, "kp.entity", F("mymod_x", 0u, 0u, 0u, 0u), &c), KPNP_OK);
	TEST_CHECK(lf(c, 0)->reg == NULL);
}

/* B.34, REQ-FNAME-018: the sound field names are registered for every class of kind 3, not only "kp.sound". The
   choice is made by one function of kpnp_class.c (reg_field); this table is its test, and a reading that limits the
   names to "kp.sound" changes the rows of the other classes. */
static void sound_names_every_event_class(void)
{
	static const struct {
		const char *name;
		uint64_t form, enc, param;
		uint32_t type;
	} sound[] = {{"index", 0u, 4u, 2u, KPNP_FT_INDEX},    {"entity", 0u, 5u, 0u, KPNP_FT_ENTITY},
	             {"channel", 0u, 0u, 0u, KPNP_FT_INTEGER}, {"flags", 0u, 0u, 0u, KPNP_FT_INTEGER},
	             {"origin.x", 0u, 2u, 8u, KPNP_FT_REAL},   {"volume", 0u, 1u, 255u, KPNP_FT_REAL},
	             {"attenuation", 0u, 1u, 64u, KPNP_FT_REAL}, {"offset", 1u, 0u, 0u, KPNP_FT_REAL}};
	const char *classes[] = {"kp.sound", "MYMOD_blip", "kp.other", "kp.entity"};
	const kpnp_class *other;
	size_t c;
	size_t i;

	setup();
	for (c = 0u; c < 4u; c++) {
		for (i = 0u; i < COUNT_OF(sound); i++) {
			const kpnp_class *k;
			kpnp_a2_field f = F(sound[i].name, sound[i].form, sound[i].enc, sound[i].param, 0u);
			kpnp_result r = compile_one(KPNP_KIND_EVENT, classes[c], f, &k);

			TEST_CHECK_(r == KPNP_OK && lf(k, 0)->reg != NULL && lf(k, 0)->reg->type == sound[i].type,
			            "%s in event class %s", sound[i].name, classes[c]);
		}
		/* a registered type is enforced in every one of them */
		CHECK_R(compile_one(KPNP_KIND_EVENT, classes[c], F("volume", 2u, 0u, 8u, 0u), &other), KPNP_E_RANGE);
	}
	/* in a client event class, kind 5, none of them is registered */
	for (i = 0u; i < COUNT_OF(sound); i++) {
		const kpnp_class *k;

		CHECK_R(compile_one(KPNP_KIND_CLIENT_EVENT, "MYMOD_c", F(sound[i].name, 2u, 0u, 8u, 0u), &k), KPNP_OK);
		TEST_CHECK(lf(k, 0)->reg == NULL);
	}
}

/* 7.4, REQ-FNAME-019, -020, -021, -022, -014, -023: the default of an event field, as the integer of a form 0 field
   (default * d, d the divisor or 1) or the bits of a binary32; only registered fields of a class of kind 3. */
static void volume_default(void)
{
	static const struct {
		const char *name;
		uint64_t form, enc, param, want;
	} rows[] = {
		{"volume", 0u, 1u, 0u, 1u},           {"volume", 0u, 1u, 255u, 255u},      {"volume", 0u, 1u, 64u, 64u},
		{"volume", 0u, 1u, UINT64_C(1) << 32, UINT64_C(1) << 32},                  {"volume", 0u, 0u, 8u, 8u},
		{"volume", 0u, 2u, 255u, 255u},       {"volume", 1u, 0u, 0u, 0x3F800000u}, {"attenuation", 0u, 1u, 255u, 255u},
		{"attenuation", 0u, 1u, 0u, 1u},      {"attenuation", 1u, 0u, 0u, 0x3F800000u}};
	const kpnp_class *c;
	size_t i;

	setup();
	for (i = 0u; i < COUNT_OF(rows); i++) {
		kpnp_a2_field f = F(rows[i].name, rows[i].form, rows[i].enc, rows[i].param, 0u);

		CHECK_R(compile_one(KPNP_KIND_EVENT, "kp.sound", f, &c), KPNP_OK);
		TEST_CHECK_(lf(c, 0)->has_default == 1u && lf(c, 0)->default_add == rows[i].want, "%s form %u div %llu",
		            rows[i].name, (unsigned)rows[i].form, (unsigned long long)rows[i].param);
	}
	/* no default: another registered field, a form 2 value, another kind, a name the registry does not hold */
	CHECK_R(compile_one(KPNP_KIND_EVENT, "kp.sound", F("channel", 0u, 0u, 0u, 0u), &c), KPNP_OK);
	TEST_CHECK(lf(c, 0)->has_default == 0u && lf(c, 0)->default_add == 0u);
	CHECK_R(compile_one(KPNP_KIND_EVENT, "kp.sound", F("offset", 1u, 0u, 0u, 0u), &c), KPNP_OK);
	TEST_CHECK(lf(c, 0)->has_default == 0u);
	CHECK_R(compile_one(KPNP_KIND_EVENT, "MYMOD_e", F("MYMOD_volume", 0u, 1u, 255u, 0u), &c), KPNP_OK);
	TEST_CHECK(lf(c, 0)->has_default == 0u);
	CHECK_R(compile_one(KPNP_KIND_ENTITY, "kp.entity", F("volume", 0u, 1u, 255u, 0u), &c), KPNP_OK);
	TEST_CHECK(lf(c, 0)->has_default == 0u && lf(c, 0)->reg == NULL);
}

/* 7.4, REQ-FNAME-014, REQ-FNAME-021: default * d is formed before it is divided, so a default with a denominator and a
   divisor gives the whole part of the product, whatever the size of d, and wraps modulo 2^64 as 6.1 takes sums. */
static void default_scaled(void)
{
	static const struct {
		int32_t num;
		uint32_t den;
		uint64_t d;
		uint64_t want;
	} rows[] = {
		{1, 1u, UINT64_C(255), UINT64_C(255)},
		{1, 2u, UINT64_C(255), UINT64_C(127)},
		{-1, 2u, UINT64_C(255), UINT64_C(18446744073709551489)},
		{3, 2u, UINT64_C(255), UINT64_C(382)},
		{1, 3u, UINT64_C(1), UINT64_C(0)},
		{1, 1u, UINT64_C(18446744073709551615), UINT64_C(18446744073709551615)},
		{7, 3u, UINT64_C(9223372036854775808), UINT64_C(3074457345618258602)},
		{INT32_MIN, 1u, UINT64_C(18446744073709551615), UINT64_C(2147483648)},
		{0, 1u, UINT64_C(5), UINT64_C(0)},
		{-1, 3u, UINT64_C(2), UINT64_C(0)},
		{2147483647, 7u, UINT64_C(18446744073709551615), UINT64_C(2635249153080295424)},
		{5, 4294967295u, UINT64_C(18446744073709551615), UINT64_C(21474836485)}};
	size_t i;

	for (i = 0u; i < COUNT_OF(rows); i++) {
		uint64_t got = kpnp_default_scaled(rows[i].num, rows[i].den, rows[i].d);

		TEST_CHECK_(got == rows[i].want, "%d / %u * %llu: %llu", (int)rows[i].num, (unsigned)rows[i].den,
		            (unsigned long long)rows[i].d, (unsigned long long)got);
	}
}

/* ---- tables ---- */

typedef struct table_probe {
	int calls;
	kpnp_result answer; /* what table_of answers; KPNP_OK fills a table of entries entries */
	uint64_t entries;
	uint32_t asked;
} table_probe;

static kpnp_result probe_table_of(void *user, kpnp_table_id id, kpnp_tabledef *out)
{
	table_probe *p = (table_probe *)user;

	p->calls++;
	p->asked = id.v;
	if (p->answer == KPNP_OK) {
		out->id = id;
		out->entries = p->entries;
		out->length = 63u;
		set_name(&out->name, "kp.models");
	}
	return p->answer;
}

/* 7.3, REQ-FORM-005, REQ-FNAME-004, REQ-FNAME-007: an index field needs a declared table, and a registered one the
   table with the name the registry gives. */
static void index_tables(void)
{
	const kpnp_class *c;

	setup();
	CHECK_R(compile_one(KPNP_KIND_ENTITY, "kp.entity", F("modelindex", 0u, 4u, 1u, 0u), &c), KPNP_OK);
	TEST_CHECK(lf(c, 0)->table_entries == 8u);
	CHECK_R(compile_one(KPNP_KIND_ENTITY, "kp.entity", F("modelindex", 0u, 4u, 2u, 0u), &c), KPNP_E_RANGE);
	CHECK_R(compile_one(KPNP_KIND_ENTITY, "kp.entity", F("sound", 0u, 4u, 2u, 0u), &c), KPNP_OK);
	CHECK_R(compile_one(KPNP_KIND_ENTITY, "kp.entity", F("sound", 0u, 4u, 1u, 0u), &c), KPNP_E_RANGE);
	CHECK_R(compile_one(KPNP_KIND_EVENT, "kp.sound", F("index", 0u, 4u, 2u, 0u), &c), KPNP_OK);
	CHECK_R(compile_one(KPNP_KIND_EVENT, "MYMOD_e", F("index", 0u, 4u, 1u, 0u), &c), KPNP_E_RANGE);
	CHECK_R(compile_one(KPNP_KIND_PLAYER, "kp.player", F("gunindex", 0u, 4u, 1u, 0u), &c), KPNP_OK);
	CHECK_R(compile_one(KPNP_KIND_PLAYER, "kp.player", F("gunindex", 0u, 4u, 2u, 0u), &c), KPNP_E_RANGE);
	/* a table not declared, or numbered 0 or past 65535: RANGE, and the lookup is not asked for the last two */
	CHECK_R(compile_one(KPNP_KIND_ENTITY, "kp.entity", F("modelindex", 0u, 4u, 3u, 0u), &c), KPNP_E_RANGE);
	CHECK_R(compile_one(KPNP_KIND_ENTITY, "kp.entity", F("modelindex", 0u, 4u, 0u, 0u), &c), KPNP_E_RANGE);
	CHECK_R(compile_one(KPNP_KIND_ENTITY, "kp.entity", F("modelindex", 0u, 4u, 65536u, 0u), &c), KPNP_E_RANGE);
	CHECK_R(compile_one(KPNP_KIND_ENTITY, "kp.entity", F("modelindex", 0u, 4u, UINT64_MAX, 0u), &c), KPNP_E_RANGE);
	/* a field the registry does not hold takes any declared table */
	CHECK_R(compile_one(KPNP_KIND_ENTITY, "kp.entity", F("MYMOD_i", 0u, 4u, 1u, 0u), &c), KPNP_OK);
	CHECK_R(compile_one(KPNP_KIND_ENTITY, "kp.entity", F("MYMOD_i", 0u, 4u, 2u, 0u), &c), KPNP_OK);
	CHECK_R(compile_one(KPNP_KIND_ENTITY, "kp.entity", F("MYMOD_i", 0u, 4u, 3u, 0u), &c), KPNP_E_RANGE);
}

/* 7.3: the lookup is asked for the fields of encoding 4 only, its answer is the entries copied, and an error of the
   caller's own passes through. */
static void table_lookup_calls(void)
{
	table_probe p;
	kpnp_table_env env;
	kpnp_classdef d;
	const kpnp_class *c;

	setup();
	memset(&p, 0, sizeof p);
	memset(&env, 0, sizeof env);
	env.size = (uint32_t)sizeof env;
	env.user = &p;
	env.table_of = probe_table_of;
	set_field(0u, F("frame", 0u, 0u, 0u, 0u));
	set_field(1u, F("MYMOD_i", 0u, 4u, 77u, 0u));
	set_field(2u, F("MYMOD_j", 0u, 5u, 77u, 0u));
	d = make_def(1u, KPNP_KIND_ENTITY, "kp.entity", 0u, 3u);
	p.answer = KPNP_OK;
	p.entries = 0u;
	arena_fresh(ARENA_BYTES);
	CHECK_R(kpnp_class_compile(&d, &env, &g_arena, &c), KPNP_OK);
	TEST_CHECK(p.calls == 1 && p.asked == 77u && lf(c, 1)->table_entries == 0u && lf(c, 2)->table_entries == 0u);
	p.entries = UINT64_MAX;
	arena_fresh(ARENA_BYTES);
	CHECK_R(kpnp_class_compile(&d, &env, &g_arena, &c), KPNP_OK);
	TEST_CHECK(p.calls == 2 && lf(c, 1)->table_entries == UINT64_MAX);
	p.answer = KPNP_EMPTY;
	arena_fresh(ARENA_BYTES);
	CHECK_R(kpnp_class_compile(&d, &env, &g_arena, &c), KPNP_E_RANGE);
	p.answer = KPNP_E_NOMEM;
	arena_fresh(ARENA_BYTES);
	CHECK_R(kpnp_class_compile(&d, &env, &g_arena, &c), KPNP_E_NOMEM);
	p.answer = KPNP_WAIT;
	arena_fresh(ARENA_BYTES);
	CHECK_R(kpnp_class_compile(&d, &env, &g_arena, &c), KPNP_E_INVALID);
	TEST_CHECK(kpnp_arena_used(&g_arena) == 0u);
}

/* ---- the class ---- */

/* 7.2, 7.6, REQ-CLASS-010, REQ-CLASS-020, REQ-CLASS-021: a class number is 1 to 65535 and a class has at most 255
   fields; a number or a count outside is a protocol error (KPNP_E_RANGE). */
static void class_number_range(void)
{
	const kpnp_class *c;
	kpnp_classdef d;
	size_t i;
	const size_t counts[] = {0u, 1u, 254u, 255u};
	const size_t bad_counts[] = {256u, 257u, 1000u, SIZE_MAX};

	setup();
	set_field(0u, F("frame", 0u, 0u, 0u, 0u));
	d = make_def(0u, KPNP_KIND_ENTITY, "kp.entity", 0u, 1u);
	CHECK_R(compile_def(&d, &c), KPNP_E_RANGE);
	d.id = kpnp_class_id_of(1u);
	CHECK_R(compile_def(&d, &c), KPNP_OK);
	d.id = kpnp_class_id_of(65535u);
	CHECK_R(compile_def(&d, &c), KPNP_OK);
	TEST_CHECK(kpnp_class_max_record(c) == 67u);
	d.id = kpnp_class_id_of(65536u);
	CHECK_R(compile_def(&d, &c), KPNP_E_RANGE);
	d.id = kpnp_class_id_of(UINT32_MAX);
	CHECK_R(compile_def(&d, &c), KPNP_E_RANGE);
	/* field counts: 256 fields, each with a name of its own */
	fill_fields(KPNP_CLASS_MAX_FIELDS + 1u, 0u, 0u, 0u);
	for (i = 0u; i < COUNT_OF(counts); i++) {
		d = make_def(1u, KPNP_KIND_ENTITY, "kp.entity", 0u, counts[i]);
		CHECK_R(compile_def(&d, &c), KPNP_OK);
		TEST_CHECK(kpnp_class_max_record(c) == 57u + 10u * counts[i]);
	}
	for (i = 0u; i < COUNT_OF(bad_counts); i++) {
		d = make_def(1u, KPNP_KIND_ENTITY, "kp.entity", 0u, bad_counts[i]);
		CHECK_R(compile_def(&d, &c), KPNP_E_RANGE);
	}
}

/* 7.2, REQ-CLASS-011, REQ-CLASS-001: a "rate" of zero in a class of kind 5 is refused; a class of another kind has
   its rate ignored and kept as declared. */
static void kind_rate(void)
{
	const kpnp_class *c;
	kpnp_classdef d;
	kpnp_classdef info;
	const uint64_t kinds[] = {KPNP_KIND_ENTITY, KPNP_KIND_PLAYER, KPNP_KIND_EVENT, KPNP_KIND_INPUT};
	size_t i;

	setup();
	set_field(0u, F("MYMOD_a", 0u, 0u, 0u, 0u));
	d = make_def(1u, KPNP_KIND_CLIENT_EVENT, "MYMOD_c", 0u, 1u);
	CHECK_R(compile_def(&d, &c), KPNP_E_RANGE);
	d.rate = 1u;
	CHECK_R(compile_def(&d, &c), KPNP_OK);
	d.rate = UINT64_MAX;
	CHECK_R(compile_def(&d, &c), KPNP_OK);
	memset(&info, 0, sizeof info);
	info.size = (uint32_t)sizeof info;
	CHECK_R(kpnp_class_info(c, &info), KPNP_OK);
	TEST_CHECK(info.rate == UINT64_MAX && info.kind == KPNP_KIND_CLIENT_EVENT);
	for (i = 0u; i < COUNT_OF(kinds); i++) {
		d = make_def(1u, kinds[i], "MYMOD_c", 99u, 1u);
		CHECK_R(compile_def(&d, &c), KPNP_OK);
		CHECK_R(kpnp_class_info(c, &info), KPNP_OK);
		TEST_CHECK(info.rate == 99u);
		d.rate = 0u;
		CHECK_R(compile_def(&d, &c), KPNP_OK);
	}
}

/* 7.2, 9.1, REQ-CLASS-019, REQ-EVENT-012: a client stores a class of a kind it does not know, whatever the kind, and
   such a class has no bound on its records. The fields of such a class are still checked as to form and names, and
   none is registered. */
static void unknown_kind(void)
{
	const kpnp_class *c;
	kpnp_classdef d;
	kpnp_classdef info;
	const uint64_t kinds[] = {0u, 6u, 7u, 255u, UINT64_C(1) << 32, UINT64_MAX};
	size_t i;

	setup();
	set_field(0u, F("origin.x", 0u, 2u, 8u, 0u));
	set_field(1u, F("frame", 2u, 0u, 8u, 0u));
	for (i = 0u; i < COUNT_OF(kinds); i++) {
		d = make_def(1u, kinds[i], "MYMOD_k", 0u, 2u);
		CHECK_R(compile_def(&d, &c), KPNP_OK);
		memset(&info, 0, sizeof info);
		info.size = (uint32_t)sizeof info;
		CHECK_R(kpnp_class_info(c, &info), KPNP_OK);
		TEST_CHECK(info.kind == kinds[i] && !kpnp_kind_known(c->kind));
		TEST_CHECK(lf(c, 0)->reg == NULL && lf(c, 1)->reg == NULL && lf(c, 0)->exact == 0u);
		TEST_CHECK(kpnp_class_max_record(c) == SIZE_MAX);
	}
	set_field(1u, F("frame", 3u, 0u, 0u, 0u));
	d = make_def(1u, 7u, "MYMOD_k", 0u, 2u);
	CHECK_R(compile_def(&d, &c), KPNP_E_RANGE);
}

/* 7.2, REQ-CLASS-008: two fields of one class with one name. */
static void duplicate_names(void)
{
	const kpnp_class *c;
	kpnp_classdef d;

	setup();
	set_field(0u, F("MYMOD_a", 0u, 0u, 0u, 0u));
	set_field(1u, F("MYMOD_b", 0u, 0u, 0u, 0u));
	set_field(2u, F("MYMOD_a", 1u, 0u, 0u, 0u));
	d = make_def(1u, KPNP_KIND_ENTITY, "MYMOD_e", 0u, 3u);
	CHECK_R(compile_def(&d, &c), KPNP_E_RANGE);
	d.field_count = 2u;
	CHECK_R(compile_def(&d, &c), KPNP_OK);
	set_field(1u, F("MYMOD_a", 0u, 0u, 0u, 0u));
	CHECK_R(compile_def(&d, &c), KPNP_E_RANGE);
	/* the comparison is byte for byte */
	set_field(1u, F("MYMOD_A", 0u, 0u, 0u, 0u));
	CHECK_R(compile_def(&d, &c), KPNP_OK);
	/* a registered name twice */
	set_field(0u, F("origin.x", 0u, 2u, 8u, 0u));
	set_field(1u, F("origin.x", 0u, 2u, 8u, 0u));
	CHECK_R(compile_def(&d, &c), KPNP_E_RANGE);
}

/* 7.4: every field of an input class is exact; a field of a player class is exact with flags bit 0; bits that are
   not known are ignored and kept. */
static void exactness(void)
{
	const kpnp_class *c;
	kpnp_fielddef f;
	static const struct {
		uint64_t kind;
		uint64_t flags;
		bool exact;
	} rows[] = {{KPNP_KIND_INPUT, 0u, true},   {KPNP_KIND_INPUT, 1u, 1u},   {KPNP_KIND_PLAYER, 1u, 1u},
	            {KPNP_KIND_PLAYER, 0u, 0u},  {KPNP_KIND_PLAYER, 2u, 0u},   {KPNP_KIND_PLAYER, 3u, 1u},
	            {KPNP_KIND_PLAYER, UINT64_MAX, 1u}, {KPNP_KIND_PLAYER, UINT64_MAX - 1u, 0u},
	            {KPNP_KIND_ENTITY, 1u, 0u},  {KPNP_KIND_EVENT, 1u, 0u},   {KPNP_KIND_CLIENT_EVENT, 1u, 0u},
	            {7u, 1u, 0u}};
	size_t i;

	setup();
	for (i = 0u; i < COUNT_OF(rows); i++) {
		CHECK_R(compile_one(rows[i].kind, "MYMOD_c", F("MYMOD_a", 0u, 0u, 0u, rows[i].flags), &c), KPNP_OK);
		TEST_CHECK_(lf(c, 0)->exact == rows[i].exact, "kind %u flags %llx", (unsigned)rows[i].kind,
		            (unsigned long long)rows[i].flags);
		memset(&f, 0, sizeof f);
		f.size = (uint32_t)sizeof f;
		CHECK_R(kpnp_class_field(c, 0u, &f), KPNP_OK);
		TEST_CHECK(f.flags == rows[i].flags);
	}
}

/* 7.4, REQ-FNAME-009: a server MUST set flags bit 0 on the "pm." fields, but a client does not reject a player class
   in which such a field lacks the mark: the declaration is accepted and the field is not exact. */
static void pm_without_exact(void)
{
	const kpnp_class *c;

	setup();
	CHECK_R(compile_one(KPNP_KIND_PLAYER, "kp.player", F("pm.origin.x", 0u, 2u, 8u, 0u), &c), KPNP_OK);
	TEST_CHECK(!lf(c, 0)->exact && lf(c, 0)->reg != NULL);
	CHECK_R(compile_one(KPNP_KIND_PLAYER, "kp.player", F("pm.origin.x", 0u, 2u, 8u, KPNP_FIELD_EXACT), &c), KPNP_OK);
	TEST_CHECK(lf(c, 0)->exact);
}

/* 6.1, REQ-INT-007, REQ-FNAME-017: a name that does not meet the rule is a protocol error, KPNP_E_MALFORMED for a
   grammar error and KPNP_E_RANGE for a length outside 1 to 63; the class name and each field's. */
static void bad_field_name(void)
{
	const kpnp_class *c;
	kpnp_classdef d;
	kpnp_name bad;
	size_t i;
	static const struct {
		const char *text;
		size_t len;
		kpnp_result want;
	} rows[] = {{"", 0u, KPNP_E_RANGE},          {"1abc", 4u, KPNP_E_MALFORMED}, {"_a", 2u, KPNP_E_MALFORMED},
	            {"a b", 3u, KPNP_E_MALFORMED},   {"a-b", 3u, KPNP_E_MALFORMED},  {"a\0b", 3u, KPNP_E_MALFORMED},
	            {".a", 2u, KPNP_E_MALFORMED},    {"a\xC3\xA9", 3u, KPNP_E_MALFORMED}, {"a", 1u, KPNP_OK},
	            {"A_b.c9", 6u, KPNP_OK}};

	setup();
	for (i = 0u; i < COUNT_OF(rows); i++) {
		memset(&bad, 0, sizeof bad);
		memcpy(bad.text, rows[i].text, rows[i].len);
		bad.len = (uint8_t)rows[i].len;
		set_field(0u, F("MYMOD_a", 0u, 0u, 0u, 0u));
		g_fields[0].name = bad;
		d = make_def(1u, KPNP_KIND_ENTITY, "MYMOD_e", 0u, 1u);
		CHECK_R(compile_def(&d, &c), rows[i].want);
		set_field(0u, F("MYMOD_a", 0u, 0u, 0u, 0u));
		d = make_def(1u, KPNP_KIND_ENTITY, "MYMOD_e", 0u, 1u);
		d.name = bad;
		CHECK_R(compile_def(&d, &c), rows[i].want);
	}
	/* 63 bytes pass; a length past the largest is a value built wrong (INVALID), and none of its bytes is read */
	memset(&bad, 'a', sizeof bad);
	bad.len = 63u;
	bad.text[63] = '\0';
	set_field(0u, F("MYMOD_a", 0u, 0u, 0u, 0u));
	g_fields[0].name = bad;
	d = make_def(1u, KPNP_KIND_ENTITY, "MYMOD_e", 0u, 1u);
	CHECK_R(compile_def(&d, &c), KPNP_OK);
	bad.len = 64u;
	g_fields[0].name = bad;
	CHECK_R(compile_def(&d, &c), KPNP_E_INVALID);
	bad.len = 255u;
	g_fields[0].name = bad;
	CHECK_R(compile_def(&d, &c), KPNP_E_INVALID);
	set_field(0u, F("MYMOD_a", 0u, 0u, 0u, 0u));
	d.name = bad;
	CHECK_R(compile_def(&d, &c), KPNP_E_INVALID);
}

/* 7.2, 7.4, REQ-FNAME-018: a field name has its registered meaning and type only in a class of the kind it is
   registered for, so a registered class name declared with another kind is accepted and its fields are judged by
   the declared kind. */
static void class_name_kind(void)
{
	const kpnp_class *c;

	setup();
	CHECK_R(compile_one(KPNP_KIND_PLAYER, "kp.entity", F("origin.x", 0u, 2u, 8u, 0u), &c), KPNP_OK);
	TEST_CHECK(lf(c, 0)->reg == NULL);
	CHECK_R(compile_one(KPNP_KIND_ENTITY, "kp.sound", F("volume", 0u, 1u, 255u, 0u), &c), KPNP_OK);
	TEST_CHECK(lf(c, 0)->reg == NULL && lf(c, 0)->has_default == 0u);
	CHECK_R(compile_one(KPNP_KIND_ENTITY, "kp.usercmd", F("frame", 0u, 0u, 8u, 0u), &c), KPNP_E_RANGE);
	CHECK_R(compile_one(KPNP_KIND_INPUT, "kp.usercmd", F("frame", 0u, 0u, 8u, 0u), &c), KPNP_OK);
}

/* ---- the bound on a record ---- */

/* The longest record of the class that its kind allows, written with the writer (RFC 8.2, 9.1, 9.5, 10): step
   4294967294 and a "ref" of 2^64 - 1 for an entity, a "ref" for a player, a class number of 65535 and a "cmd" of
   2^64 - 1 for an event, the class number for a client event; the head with every field bit; every form 0 field at
   2^64 - 1 (zigzag -2^63 is as long), every form 1 field, every form 2 field at its greatest length. */
static size_t longest_record(const kpnp_class *c)
{
	uint8_t buf[4096];
	uint8_t zeros[128];
	kpnp_writer w;
	kpnp_bits head;
	kpnp_classdef info;
	size_t i;

	memset(zeros, 0, sizeof zeros);
	memset(&head, 0, sizeof head);
	memset(&info, 0, sizeof info);
	info.size = (uint32_t)sizeof info;
	TEST_ASSERT(kpnp_class_info(c, &info) == KPNP_OK);
	kpnp_writer_init(&w, kpnp_mspan_of(buf, sizeof buf));
	for (i = 0u; i < info.field_count; i++) {
		kpnp_bits_set(&head, 2u + i);
	}
	if (info.kind == KPNP_KIND_ENTITY) {
		kpnp_write_varint(&w, 4294967294u);
	}
	if (info.kind == KPNP_KIND_EVENT || info.kind == KPNP_KIND_CLIENT_EVENT) {
		kpnp_write_varint(&w, 65535u);
	}
	if (info.kind == KPNP_KIND_ENTITY || info.kind == KPNP_KIND_PLAYER || info.kind == KPNP_KIND_EVENT) {
		kpnp_bits_set(&head, 1u);
	}
	kpnp_write_bits(&w, &head);
	if (info.kind != KPNP_KIND_INPUT && info.kind != KPNP_KIND_CLIENT_EVENT) {
		kpnp_write_varint(&w, UINT64_MAX); /* ref, or cmd */
	}
	for (i = 0u; i < info.field_count; i++) {
		kpnp_fielddef f;

		memset(&f, 0, sizeof f);
		f.size = (uint32_t)sizeof f;
		TEST_ASSERT(kpnp_class_field(c, i, &f) == KPNP_OK);
		if (f.form == 0u) {
			kpnp_write_varint(&w, UINT64_MAX);
		} else if (f.form == 1u) {
			kpnp_write_u32le(&w, UINT32_MAX);
		} else {
			TEST_ASSERT(f.param <= sizeof zeros);
			kpnp_write_run(&w, kpnp_span_of(zeros, (size_t)f.param));
		}
	}
	TEST_ASSERT_(kpnp_writer_result(&w) == KPNP_OK, "writer: %s", kpnp_result_name(kpnp_writer_result(&w)));
	return kpnp_writer_written(&w).n;
}

/* 7.4, 9.1: the start row of a class is the registered defaults of an event class and zero otherwise; a field's
   greatest size is ten for form 0, four for form 1, and for form 2 its greatest length and the varint of it. */
static void start_row_and_field_size(void)
{
	kpnp_wval row[KPNP_A2_MAX_FIELDS];
	size_t i;

	setup();
	TEST_ASSERT(kpnp_a2_compile(&g_a2, &g_arena) == KPNP_OK);
	for (i = 0u; i < KPNP_A2_MAX_FIELDS; i++) {
		row[i].v = 77u;
		row[i].bytes = kpnp_span_of("x", 1u);
	}
	kpnp_class_start_row(g_a2.cls[3], row);
	TEST_CHECK(row[0].v == 0u && row[1].v == 0u && row[2].v == 0u && row[3].v == 255u && row[4].v == 64u);
	TEST_CHECK(row[3].bytes.n == 0u && row[5].v == 77u && row[5].bytes.n == 1u);
	kpnp_class_start_row(g_a2.cls[1], row);
	for (i = 0u; i < 8u; i++) {
		TEST_CHECK(row[i].v == 0u && row[i].bytes.n == 0u);
	}
	TEST_CHECK(kpnp_lfield_start(lf(g_a2.cls[3], 3)) == 255u && kpnp_lfield_start(lf(g_a2.cls[1], 0)) == 0u);
	TEST_CHECK(kpnp_lfield_max_size(lf(g_a2.cls[1], 0)) == 10u && kpnp_lfield_max_size(lf(g_a2.cls[1], 6)) == 4u);
	TEST_CHECK(kpnp_lfield_max_size(lf(g_a2.cls[1], 7)) == 65u && kpnp_lfield_max_size(lf(g_a2.cls[5], 1)) == 17u);
}

/* 9.1, 9.5, REQ-EVENT-009, REQ-EVENT-010, REQ-CEVENT-010: A.2's classes give 186, 97, 100, 77, 67 and 121, and the
   longest record of each that can be written is no longer. */
static void max_record_bounds(void)
{
	const size_t want[KPNP_A2_CLASSES + 1u] = {0u, 186u, 97u, 100u, 77u, 67u, 121u};
	uint32_t id;

	setup();
	TEST_ASSERT(kpnp_a2_compile(&g_a2, &g_arena) == KPNP_OK);
	for (id = 1u; id <= KPNP_A2_CLASSES; id++) {
		size_t longest = longest_record(g_a2.cls[id]);

		TEST_CHECK_(kpnp_class_max_record(g_a2.cls[id]) == want[id], "class %u bound %u", (unsigned)id,
		            (unsigned)kpnp_class_max_record(g_a2.cls[id]));
		TEST_CHECK_(longest <= kpnp_class_max_record(g_a2.cls[id]), "class %u: record of %u bytes, bound %u",
		            (unsigned)id, (unsigned)longest, (unsigned)kpnp_class_max_record(g_a2.cls[id]));
	}
	/* a class of the most fields: the head is at most 37 bytes, so the longest record is within the bound */
	{
		kpnp_classdef d;
		const kpnp_class *c;

		fill_fields(KPNP_CLASS_MAX_FIELDS, 0u, 0u, 0u);
		d = make_def(1u, KPNP_KIND_INPUT, "MYMOD_i", 0u, KPNP_CLASS_MAX_FIELDS);
		CHECK_R(compile_def(&d, &c), KPNP_OK);
		TEST_CHECK(kpnp_class_max_record(c) == 37u + 255u * 10u && longest_record(c) <= kpnp_class_max_record(c));
	}
	TEST_CHECK(kpnp_class_max_record(NULL) == 0u);
}

/* 9.1, 9.5: no wrap. A kind 7 class, a form 2 field of an encoding that is not defined, and sums past SIZE_MAX all
   give SIZE_MAX. */
static void max_record_saturates(void)
{
	const kpnp_class *c;
	kpnp_classdef d;
	size_t i;
	const uint64_t params[] = {0u, 1u, 127u, 128u, 16383u, UINT32_MAX - 60u, UINT32_MAX - 47u, UINT32_MAX - 1u, UINT32_MAX};
	const uint64_t total = 37u + (uint64_t)KPNP_CLASS_MAX_FIELDS * ((uint64_t)UINT32_MAX + 5u);

	setup();
	CHECK_R(compile_one(7u, "MYMOD_k", F("MYMOD_a", 0u, 0u, 0u, 0u), &c), KPNP_OK);
	TEST_CHECK(kpnp_class_max_record(c) == SIZE_MAX);
	CHECK_R(compile_one(KPNP_KIND_ENTITY, "MYMOD_e", F("MYMOD_a", 2u, 7u, 4u, 0u), &c), KPNP_OK);
	TEST_CHECK(kpnp_class_max_record(c) == SIZE_MAX);
	CHECK_R(compile_one(KPNP_KIND_ENTITY, "MYMOD_e", F("MYMOD_a", 0u, 9u, 4u, 0u), &c), KPNP_OK);
	TEST_CHECK(kpnp_class_max_record(c) == 67u);
	CHECK_R(compile_one(KPNP_KIND_ENTITY, "MYMOD_e", F("MYMOD_a", 1u, 3u, 4u, 0u), &c), KPNP_OK);
	TEST_CHECK(kpnp_class_max_record(c) == 61u);
	for (i = 0u; i < COUNT_OF(params); i++) {
		/* kind 4: 37 + one form 2 field, which is param + its varint, when that does not pass SIZE_MAX */
		size_t varint = kpnp_varint_size(params[i]);
		size_t want = params[i] > (uint64_t)SIZE_MAX - 37u - (uint64_t)varint ? SIZE_MAX
		                                                                       : 37u + varint + (size_t)params[i];

		CHECK_R(compile_one(KPNP_KIND_INPUT, "MYMOD_i", F("MYMOD_a", 2u, 0u, params[i], 0u), &c), KPNP_OK);
		TEST_CHECK_(kpnp_class_max_record(c) == want, "param %llu: %llu", (unsigned long long)params[i],
		            (unsigned long long)kpnp_class_max_record(c));
	}
	/* 255 form 2 fields of the greatest param 7.3 allows (REQ-FORM-017): the sum, or SIZE_MAX where it does not fit */
	fill_fields(KPNP_CLASS_MAX_FIELDS, 2u, 1u, UINT32_MAX);
	d = make_def(1u, KPNP_KIND_INPUT, "MYMOD_i", 0u, KPNP_CLASS_MAX_FIELDS);
	CHECK_R(compile_def(&d, &c), KPNP_OK);
	TEST_CHECK(kpnp_class_max_record(c) == (total > (uint64_t)SIZE_MAX ? SIZE_MAX : (size_t)total));
	/* a greater param is no greatest length of an encoding this document defines, and none of an unknown one */
	CHECK_R(compile_one(KPNP_KIND_INPUT, "MYMOD_i", F("MYMOD_a", 2u, 0u, (uint64_t)UINT32_MAX + 1u, 0u), &c),
	        KPNP_E_RANGE);
	CHECK_R(compile_one(KPNP_KIND_INPUT, "MYMOD_i", F("MYMOD_a", 2u, 7u, UINT64_MAX, 0u), &c), KPNP_OK);
	TEST_CHECK(kpnp_class_max_record(c) == SIZE_MAX);
}

/* 9.1, 9.5, 8.2, 10, REQ-EVENT-011: the greatest size of a record of each kind is the same sum over the fields with
   the parts its records have: ten bytes of "step", 37 of head and ten of "ref" for an entity, 37 of head and ten of
   "ref" for a player, 37 of head for a command, the class number and 37 of head for a client event, the class
   number, 37 of head and ten of "cmd" for an event: one field of each form, per kind. */
static void max_record_kinds(void)
{
	static const struct {
		uint64_t kind;
		size_t frame; /* what the record carries besides its fields */
	} kinds[] = {{KPNP_KIND_ENTITY, 57u}, {KPNP_KIND_PLAYER, 47u}, {KPNP_KIND_EVENT, 50u},
	             {KPNP_KIND_INPUT, 37u},  {KPNP_KIND_CLIENT_EVENT, 40u}};
	const kpnp_class *c;
	kpnp_classdef d;
	size_t i;

	setup();
	set_field(0u, F("MYMOD_a", 0u, 0u, 0u, 0u));
	set_field(1u, F("MYMOD_b", 1u, 0u, 0u, 0u));
	set_field(2u, F("MYMOD_c", 2u, 1u, 5u, 0u));
	for (i = 0u; i < COUNT_OF(kinds); i++) {
		d = make_def(1u, kinds[i].kind, "MYMOD_c", 1u, 1u);
		CHECK_R(compile_def(&d, &c), KPNP_OK);
		TEST_CHECK_(kpnp_class_max_record(c) == kinds[i].frame + 10u, "kind %u, one form 0 field",
		            (unsigned)kinds[i].kind);
		d.field_count = 3u;
		CHECK_R(compile_def(&d, &c), KPNP_OK);
		TEST_CHECK_(kpnp_class_max_record(c) == kinds[i].frame + 10u + 4u + 6u, "kind %u, three fields",
		            (unsigned)kinds[i].kind);
		d.field_count = 0u;
		CHECK_R(compile_def(&d, &c), KPNP_OK);
		TEST_CHECK_(kpnp_class_max_record(c) == kinds[i].frame, "kind %u, no field", (unsigned)kinds[i].kind);
	}
}

/* ---- the arena, and the accessors ---- */

/* 7.1: an arena too small gives NOMEM, takes nothing, and stays usable; the size that is enough is the same on every
   call. */
static void arena_budget(void)
{
	const kpnp_class *c;
	size_t n;
	size_t enough = 0u;
	void *p;

	setup();
	for (n = 0u; n < 8192u && enough == 0u; n++) {
		kpnp_result r;

		arena_fresh(n);
		r = kpnp_class_compile(&g_a2.def[1], &g_a2.env, &g_arena, &c);
		if (r == KPNP_OK) {
			enough = n;
			TEST_CHECK(kpnp_arena_used(&g_arena) <= n);
			continue;
		}
		TEST_ASSERT_(r == KPNP_E_NOMEM, "arena of %u bytes: %s", (unsigned)n, kpnp_result_name(r));
		TEST_CHECK(c == NULL && kpnp_arena_used(&g_arena) == 0u);
		if (n != 0u) {
			TEST_CHECK(kpnp_arena_alloc(&g_arena, 1u, 1u, &p) == KPNP_OK);
		}
	}
	TEST_CHECK(enough > 500u && enough < 4096u);
	/* more than enough: the class is compiled again, and again, into an arena that holds two */
	arena_fresh(3u * enough);
	CHECK_R(kpnp_class_compile(&g_a2.def[1], &g_a2.env, &g_arena, &c), KPNP_OK);
	CHECK_R(kpnp_class_compile(&g_a2.def[1], &g_a2.env, &g_arena, &c), KPNP_OK);
	/* a class that fails to compile gives back what it took */
	set_field(0u, F("MYMOD_a", 3u, 0u, 0u, 0u));
	g_a2.def[1].fields = g_fields;
	g_a2.def[1].field_count = 1u;
	{
		size_t before = kpnp_arena_used(&g_arena);

		CHECK_R(kpnp_class_compile(&g_a2.def[1], &g_a2.env, &g_arena, &c), KPNP_E_RANGE);
		TEST_CHECK(c == NULL && kpnp_arena_used(&g_arena) == before);
	}
}

/* 7.2: kpnp_class_info and kpnp_class_field: sizes, the index, and what the library writes. */
static void info_and_field(void)
{
	const kpnp_class *c;
	kpnp_classdef info;
	kpnp_fielddef f;

	setup();
	TEST_ASSERT(kpnp_a2_compile(&g_a2, &g_arena) == KPNP_OK);
	c = g_a2.cls[3];
	memset(&info, 0xFF, sizeof info);
	info.size = (uint32_t)sizeof info;
	CHECK_R(kpnp_class_info(c, &info), KPNP_OK);
	TEST_CHECK(info.fields == NULL && info.field_count == 5u && info.size == (uint32_t)sizeof info);
	TEST_CHECK(kpnp_arg_pad_zero(info.pad, sizeof info.pad));
	info.size = (uint32_t)sizeof info + 1u;
	CHECK_R(kpnp_class_info(c, &info), KPNP_E_STRUCT_SIZE);
	info.size = 0u;
	CHECK_R(kpnp_class_info(c, &info), KPNP_E_STRUCT_SIZE);
	memset(&f, 0xFF, sizeof f);
	f.size = (uint32_t)sizeof f;
	CHECK_R(kpnp_class_field(c, 4u, &f), KPNP_OK);
	TEST_CHECK(f.form == 0u && f.enc == 1u && f.param == 64u && f.flags == 0u && f.pad == 0u);
	TEST_CHECK(kpnp_arg_pad_zero(f.pad_end, sizeof f.pad_end) && f.name.len == 11u);
	f.size = (uint32_t)sizeof f;
	CHECK_R(kpnp_class_field(c, 5u, &f), KPNP_E_INVALID);
	CHECK_R(kpnp_class_field(c, SIZE_MAX, &f), KPNP_E_INVALID);
	f.size = 3u;
	CHECK_R(kpnp_class_field(c, 0u, &f), KPNP_E_STRUCT_SIZE);
	f.size = (uint32_t)sizeof f;
	CHECK_R(kpnp_class_field(NULL, 0u, &f), KPNP_E_INVALID);
	CHECK_R(kpnp_class_field(c, 0u, NULL), KPNP_E_INVALID);
	CHECK_R(kpnp_class_info(NULL, &info), KPNP_E_INVALID);
	/* a class with no fields has no field 0 */
	set_field(0u, F("MYMOD_a", 0u, 0u, 0u, 0u));
	{
		kpnp_classdef d = make_def(1u, KPNP_KIND_ENTITY, "MYMOD_e", 0u, 0u);

		CHECK_R(compile_def(&d, &c), KPNP_OK);
		CHECK_R(kpnp_class_field(c, 0u, &f), KPNP_E_INVALID);
		TEST_CHECK(kpnp_class_lfield(c, 0u) == NULL && kpnp_class_max_record(c) == 57u);
	}
}

/* The arguments of the compile: the pointers, the sizes and the pads of the declaration, its fields and the lookup. */
static void compile_arguments(void)
{
	const kpnp_class *c = NULL;
	kpnp_classdef d;

	setup();
	set_field(0u, F("frame", 0u, 0u, 0u, 0u));
	d = make_def(1u, KPNP_KIND_ENTITY, "kp.entity", 0u, 1u);
	arena_fresh(ARENA_BYTES);
	CHECK_R(kpnp_class_compile(NULL, &g_a2.env, &g_arena, &c), KPNP_E_INVALID);
	CHECK_R(kpnp_class_compile(&d, NULL, &g_arena, &c), KPNP_E_INVALID);
	CHECK_R(kpnp_class_compile(&d, &g_a2.env, NULL, &c), KPNP_E_INVALID);
	CHECK_R(kpnp_class_compile(&d, &g_a2.env, &g_arena, NULL), KPNP_E_INVALID);
	d.size += 1u;
	CHECK_R(kpnp_class_compile(&d, &g_a2.env, &g_arena, &c), KPNP_E_STRUCT_SIZE);
	d.size -= 1u;
	d.pad[3] = 1u;
	CHECK_R(kpnp_class_compile(&d, &g_a2.env, &g_arena, &c), KPNP_E_INVALID);
	d.pad[3] = 0u;
	g_fields[0].pad = 1u;
	CHECK_R(kpnp_class_compile(&d, &g_a2.env, &g_arena, &c), KPNP_E_INVALID);
	g_fields[0].pad = 0u;
	g_fields[0].pad_end[6] = 1u;
	CHECK_R(kpnp_class_compile(&d, &g_a2.env, &g_arena, &c), KPNP_E_INVALID);
	g_fields[0].pad_end[6] = 0u;
	g_a2.env.table_of = NULL;
	CHECK_R(kpnp_class_compile(&d, &g_a2.env, &g_arena, &c), KPNP_E_INVALID);
	g_a2.env.table_of = kpnp_a2_table_of;
	/* an arena that was never initialised */
	{
		kpnp_arena cold;

		memset(&cold, 0, sizeof cold);
		cold.size = (uint32_t)sizeof cold;
		CHECK_R(kpnp_class_compile(&d, &g_a2.env, &cold, &c), KPNP_E_STATE);
		TEST_CHECK(c == NULL);
	}
	CHECK_R(kpnp_class_compile(&d, &g_a2.env, &g_arena, &c), KPNP_OK);
	TEST_CHECK(c != NULL);
}

TEST_LIST = {
	{"a2_classes", a2_classes},
	{"a2_fields", a2_fields},
	{"a2_bytes_match", a2_bytes_match},
	{"field_acceptance", field_acceptance},
	{"integer_divisor", integer_divisor},
	{"angle_as_real", angle_as_real},
	{"angle_bits", angle_bits},
	{"form_range", form_range},
	{"unknown_encodings", unknown_encodings},
	{"field_kind_scope", field_kind_scope},
	{"sound_names_every_event_class", sound_names_every_event_class},
	{"volume_default", volume_default},
	{"default_scaled", default_scaled},
	{"index_tables", index_tables},
	{"table_lookup_calls", table_lookup_calls},
	{"class_number_range", class_number_range},
	{"kind_rate", kind_rate},
	{"unknown_kind", unknown_kind},
	{"duplicate_names", duplicate_names},
	{"exactness", exactness},
	{"pm_without_exact", pm_without_exact},
	{"bad_field_name", bad_field_name},
	{"class_name_kind", class_name_kind},
	{"start_row_and_field_size", start_row_and_field_size},
	{"max_record_bounds", max_record_bounds},
	{"max_record_saturates", max_record_saturates},
	{"max_record_kinds", max_record_kinds},
	{"arena_budget", arena_budget},
	{"info_and_field", info_and_field},
	{"compile_arguments", compile_arguments},
	{NULL, NULL}
};
