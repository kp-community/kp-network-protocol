/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.bind: bindings over compiled classes (kpnp_bind.h): the judgement of a declared field against the member that
   holds it (kpnp/kpnp.h, kpnp_field_bind: scale, angles, narrow members, exact fields) and the conversion of
   integer, form 1 and bytes members between a wire row and the caller's row; and the wide arithmetic under them
   (kpnp_wide.h). Float members' conversions are those of kpnp_conv.h and are tested with it; here only the
   verdicts on float members, and a form 1 value held as it is. Cases named open_* test a reading the RFC leaves
   open. */

#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_count.h"
#include "base/kpnp_names.h"
#include "codec/kpnp_bind.h"
#include "base/kpnp_ctype.h"
#include "base/kpnp_wide.h"
#include "codec/kpnp_layout.h"
#include "kpnp_test_a2.h"
#include "kpnp_test_arena.h"
#include "kpnp_test_rand.h"
#include "kpnp_test_result.h"

#define ARENA_BYTES 65536u
#define ROW_BYTES 96u
#define OFFSET 3u /* an odd offset: a member needs no alignment */
#define FILL 0xA5u

static uint8_t g_block[ARENA_BYTES];
static kpnp_arena g_arena;
static kpnp_a2 g_a2;
static kpnp_fielddef g_fields[KPNP_CLASS_MAX_FIELDS];
static const kpnp_class *g_cls;
static const kpnp_binding *g_bind;
static uint8_t g_row[ROW_BYTES];
static uint8_t g_tiny[8];
static kpnp_wval g_wire[KPNP_CLASS_MAX_FIELDS];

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
	memset(g_row, FILL, sizeof g_row);
	memset(g_wire, 0, sizeof g_wire);
	g_cls = NULL;
	g_bind = NULL;
}

/* ---- one field, one member ---- */

/* A field as a test declares it: the kind and name of its class, its name, form, encoding, param and flags. */
typedef struct field_spec {
	uint64_t kind;
	const char *cname;
	const char *fname;
	uint64_t form;
	uint64_t enc;
	uint64_t param;
	uint64_t flags;
} field_spec;

/* A member as a test gives it. */
typedef struct member_spec {
	uint32_t ctype;
	uint64_t scale;
	size_t capacity;
} member_spec;

/* Field i of the class under construction, as the spec declares it (its class is the spec's, set by compile_class). */
static void set_field(size_t i, const field_spec *s)
{
	g_fields[i].size = (uint32_t)sizeof g_fields[i];
	g_fields[i].form = s->form;
	g_fields[i].enc = s->enc;
	g_fields[i].param = s->param;
	g_fields[i].flags = s->flags;
	TEST_ASSERT(kpnp_name_from_cstr(s->fname, &g_fields[i].name) == KPNP_OK);
}

/* Compiles the class of the given kind with the first n fields of g_fields. */
static void compile_class(uint64_t kind, const char *cname, size_t n)
{
	kpnp_classdef d;

	memset(&d, 0, sizeof d);
	d.size = (uint32_t)sizeof d;
	d.id = kpnp_class_id_of(1u);
	d.kind = kind;
	d.fields = g_fields;
	d.field_count = n;
	TEST_ASSERT(kpnp_name_from_cstr(cname, &d.name) == KPNP_OK);
	arena_fresh(ARENA_BYTES);
	TEST_ASSERT(kpnp_class_compile(&d, &g_a2.env, &g_arena, &g_cls) == KPNP_OK);
}

static kpnp_bind_elem elem_of(const char *name, member_spec m, size_t offset)
{
	kpnp_bind_elem e;

	memset(&e, 0, sizeof e);
	e.ctype = m.ctype;
	e.scale = m.scale;
	e.offset = offset;
	e.capacity = m.capacity;
	TEST_ASSERT(kpnp_name_from_cstr(name, &e.name) == KPNP_OK);
	return e;
}

static kpnp_result bind_with(const kpnp_bind_elem *elems, size_t n, bool client, uint64_t max_entities)
{
	kpnp_bind_src src;

	memset(&src, 0, sizeof src);
	src.elems = elems;
	src.count = n;
	src.row_size = ROW_BYTES;
	src.max_entities = max_entities;
	src.client = client;
	g_bind = NULL;
	return kpnp_bind_compile(g_cls, &src, &g_arena, &g_bind);
}

/* Class of one field, its member at OFFSET, bound (a client with 1000 entities). */
static kpnp_result bind_one(field_spec fs, member_spec m)
{
	kpnp_bind_elem e;

	set_field(0u, &fs);
	compile_class(fs.kind, fs.cname, 1u);
	e = elem_of(fs.fname, m, OFFSET);
	return bind_with(&e, 1u, true, 1000u);
}

/* A field as a test declares it: in a class of the kind and name, named fname. */
#define FS(kind, cname, fname, form, enc, param, flags) ((field_spec){kind, cname, fname, form, enc, param, flags})
/* A field no registry entry names, in an entity class (not exact). */
#define PLAIN(form, enc, param) FS(KPNP_KIND_ENTITY, "kp.entity", "xval", form, enc, param, 0u)
/* The same in a class of another kind. */
#define IN_KIND(kind, cname, form, enc, param, flags) FS(kind, cname, "xval", form, enc, param, flags)

static member_spec mem(uint32_t ctype, uint64_t scale)
{
	member_spec m = {ctype, scale, 0u};

	return m;
}

static kpnp_result put(uint64_t v)
{
	g_wire[0].v = v;
	g_wire[0].bytes = kpnp_span_of(NULL, 0u);
	return kpnp_bind_to_row(g_bind, g_wire, g_row);
}

static kpnp_sm member_at(uint32_t ctype)
{
	return kpnp_sm_load(g_row + OFFSET, ctype);
}

/* ---- the judgement of the compile ---- */

typedef struct verdict_case {
	field_spec field;
	member_spec member;
	kpnp_result want;
} verdict_case;

#define EXACT_INPUT(form, enc, param) IN_KIND(KPNP_KIND_INPUT, "kp.usercmd", form, enc, param, 0u)

/* kpnp/kpnp.h, "Scale": equal scale held, different and not exact converted, different and exact cannot be held
   (REQ-FNAME-010: an exact field is never converted). A form 1 field in an integer member is always different. */
static void exact_and_scale(void)
{
	const field_spec exact_player = IN_KIND(KPNP_KIND_PLAYER, "kp.player", 0u, 1u, 8u, KPNP_FIELD_EXACT);
	const field_spec unflagged = IN_KIND(KPNP_KIND_PLAYER, "kp.player", 0u, 1u, 8u, 0u);
	const verdict_case cases[] = {
		{EXACT_INPUT(0u, 1u, 8u), mem(KPNP_CT_I16, 8u), KPNP_OK},
		{EXACT_INPUT(0u, 1u, 8u), mem(KPNP_CT_I16, 16u), KPNP_E_CANNOT_HOLD},
		{EXACT_INPUT(0u, 1u, 8u), mem(KPNP_CT_I16, 0u), KPNP_E_CANNOT_HOLD},
		{EXACT_INPUT(0u, 1u, 0u), mem(KPNP_CT_I16, 0u), KPNP_OK},
		{EXACT_INPUT(0u, 1u, 0u), mem(KPNP_CT_I16, 1u), KPNP_OK},
		{EXACT_INPUT(0u, 1u, 1u), mem(KPNP_CT_I16, 0u), KPNP_OK},
		{EXACT_INPUT(0u, 1u, 0u), mem(KPNP_CT_I16, 2u), KPNP_E_CANNOT_HOLD},
		{EXACT_INPUT(0u, 0u, 0u), mem(KPNP_CT_F32, 0u), KPNP_E_CANNOT_HOLD},
		{EXACT_INPUT(0u, 0u, 0u), mem(KPNP_CT_F32_DEG, 0u), KPNP_E_CANNOT_HOLD},
		{EXACT_INPUT(0u, 3u, 16u), mem(KPNP_CT_I16, 16u), KPNP_OK},
		{EXACT_INPUT(0u, 3u, 16u), mem(KPNP_CT_I16, 8u), KPNP_E_CANNOT_HOLD},
		{EXACT_INPUT(0u, 3u, 16u), mem(KPNP_CT_I32, 16u), KPNP_OK},
		{EXACT_INPUT(0u, 3u, 16u), mem(KPNP_CT_F32_DEG, 0u), KPNP_E_CANNOT_HOLD},
		{EXACT_INPUT(1u, 0u, 0u), mem(KPNP_CT_I16, 0u), KPNP_E_CANNOT_HOLD},
		{EXACT_INPUT(1u, 0u, 0u), mem(KPNP_CT_F32, 0u), KPNP_OK},
		{EXACT_INPUT(0u, 0u, 255u), mem(KPNP_CT_U8, 255u), KPNP_OK},
		{exact_player, mem(KPNP_CT_I16, 8u), KPNP_OK},
		{exact_player, mem(KPNP_CT_I16, 2u), KPNP_E_CANNOT_HOLD},
		{unflagged, mem(KPNP_CT_I16, 2u), KPNP_OK},
		{unflagged, mem(KPNP_CT_F32, 0u), KPNP_OK},
		{PLAIN(0u, 1u, 8u), mem(KPNP_CT_I16, 2u), KPNP_OK},
		{PLAIN(0u, 1u, 8u), mem(KPNP_CT_I16, 0u), KPNP_OK},
		{PLAIN(0u, 1u, 8u), mem(KPNP_CT_F32, 0u), KPNP_OK},
		{PLAIN(0u, 1u, 8u), mem(KPNP_CT_BYTES, 0u), KPNP_E_CANNOT_HOLD}, /* capacity set below */
		{PLAIN(1u, 0u, 0u), mem(KPNP_CT_I16, 0u), KPNP_OK},
		{PLAIN(1u, 0u, 0u), mem(KPNP_CT_I16, 100u), KPNP_OK},
		{PLAIN(1u, 0u, 0u), mem(KPNP_CT_F32, 0u), KPNP_OK},
		{PLAIN(1u, 0u, 0u), mem(KPNP_CT_F32_DEG, 0u), KPNP_OK},
	};
	size_t i;

	setup();
	for (i = 0u; i < COUNT_OF(cases); i++) {
		member_spec m = cases[i].member;

		if (m.ctype == KPNP_CT_BYTES) {
			m.capacity = 8u;
		}
		CHECK_R(bind_one(cases[i].field, m), cases[i].want);
		TEST_MSG("case %u", (unsigned)i);
	}
}

/* kpnp/kpnp.h, "Angles in integer members": the member's width is the most bits it holds; none is no scale. A float
   member needs degrees for an angle (KPNP_CT_F32 cannot hold it). */
static void angle_members(void)
{
	const verdict_case cases[] = {
		{PLAIN(0u, 3u, 16u), mem(KPNP_CT_I16, 16u), KPNP_OK},
		{PLAIN(0u, 3u, 16u), mem(KPNP_CT_U16, 16u), KPNP_OK},
		{PLAIN(0u, 3u, 16u), mem(KPNP_CT_I16, 8u), KPNP_OK},
		{PLAIN(0u, 3u, 16u), mem(KPNP_CT_I16, 1u), KPNP_OK},
		{PLAIN(0u, 3u, 16u), mem(KPNP_CT_I16, 17u), KPNP_E_CANNOT_HOLD},
		{PLAIN(0u, 3u, 16u), mem(KPNP_CT_I16, 0u), KPNP_E_CANNOT_HOLD},
		{PLAIN(0u, 3u, 8u), mem(KPNP_CT_I8, 8u), KPNP_OK},
		{PLAIN(0u, 3u, 8u), mem(KPNP_CT_I8, 9u), KPNP_E_CANNOT_HOLD},
		{PLAIN(0u, 3u, 8u), mem(KPNP_CT_U8, 16u), KPNP_E_CANNOT_HOLD},
		{PLAIN(0u, 3u, 8u), mem(KPNP_CT_I32, 16u), KPNP_OK},
		{PLAIN(0u, 3u, 32u), mem(KPNP_CT_U32, 32u), KPNP_OK},
		{PLAIN(0u, 3u, 32u), mem(KPNP_CT_I64, 64u), KPNP_OK},
		{PLAIN(0u, 3u, 32u), mem(KPNP_CT_I64, 65u), KPNP_E_CANNOT_HOLD},
		{PLAIN(0u, 3u, 16u), mem(KPNP_CT_F32_DEG, 0u), KPNP_OK},
		{PLAIN(0u, 3u, 16u), mem(KPNP_CT_F32, 0u), KPNP_E_CANNOT_HOLD},
	};
	size_t i;

	setup();
	for (i = 0u; i < COUNT_OF(cases); i++) {
		CHECK_R(bind_one(cases[i].field, cases[i].member), cases[i].want);
		TEST_MSG("case %u", (unsigned)i);
	}
}

/* An angle's wire value, as a member holds it, for the scales and widths of the header (RFC 7.3, REQ-FORM-007: any
   value is an angle, modulo 2^bits). */
static void angle_values(void)
{
	static const struct {
		uint64_t bits;
		member_spec m;
		uint64_t wire;
		bool neg;
		uint64_t mag;
	} cases[] = {
		{16u, {KPNP_CT_I16, 16u, 0u}, 0xFFFFu, true, 1u},
		{16u, {KPNP_CT_I16, 16u, 0u}, 0x8000u, true, 32768u},
		{16u, {KPNP_CT_I16, 16u, 0u}, 0x7FFFu, false, 32767u},
		{16u, {KPNP_CT_I16, 16u, 0u}, UINT64_MAX, true, 1u},     /* -1: the same turn */
		{16u, {KPNP_CT_I16, 16u, 0u}, 0x10001u, false, 1u},      /* modulo 2^16 */
		{16u, {KPNP_CT_U16, 16u, 0u}, 0xFFFFu, false, 65535u},
		{16u, {KPNP_CT_I16, 8u, 0u}, 0x8000u, true, 128u},       /* fewer bits: sign-extended */
		{16u, {KPNP_CT_I16, 8u, 0u}, 0x7FFFu, false, 127u},      /* low bits dropped, toward zero */
		{16u, {KPNP_CT_U16, 8u, 0u}, 0x8000u, false, 128u},
		{16u, {KPNP_CT_U8, 8u, 0u}, 0xFFFFu, false, 255u},
		{8u, {KPNP_CT_I16, 16u, 0u}, 0x80u, true, 32768u},       /* more bits: low bits zero */
		{8u, {KPNP_CT_I16, 16u, 0u}, 0x01u, false, 256u},
		{8u, {KPNP_CT_U32, 32u, 0u}, 0xFFu, false, UINT64_C(0xFF000000)},
		{8u, {KPNP_CT_I32, 32u, 0u}, 0xFFu, true, UINT64_C(0x01000000)},
		{32u, {KPNP_CT_I32, 32u, 0u}, 0xFFFFFFFFu, true, 1u},
		{32u, {KPNP_CT_I64, 64u, 0u}, 0x80000000u, true, (uint64_t)1 << 63},
	};
	size_t i;

	setup();
	for (i = 0u; i < COUNT_OF(cases); i++) {
		kpnp_sm got;

		CHECK_R(bind_one(PLAIN(0u, 3u, cases[i].bits), cases[i].m), KPNP_OK);
		CHECK_R(put(cases[i].wire), KPNP_OK);
		got = member_at(cases[i].m.ctype);
		TEST_CHECK_(got.neg == cases[i].neg && got.mag == cases[i].mag, "case %u: %s%llx", (unsigned)i,
		            got.neg ? "-" : "", (unsigned long long)got.mag);
	}
}

/* The wire value of an angle from a member: 0 to 2^bits - 1, whatever the member's sign (an open reading: the
   header says "as 0 to 2^bits - 1"). */
static void open_angle_wire_form(void)
{
	kpnp_sm minus_one = {true, 1u};

	setup();
	CHECK_R(bind_one(PLAIN(0u, 3u, 16u), mem(KPNP_CT_I16, 16u)), KPNP_OK);
	kpnp_sm_store(g_row + OFFSET, KPNP_CT_I16, kpnp_sm_pattern(minus_one));
	CHECK_R(kpnp_bind_from_row(g_bind, g_row, g_wire), KPNP_OK);
	TEST_CHECK(g_wire[0].v == 0xFFFFu);
	CHECK_R(bind_one(PLAIN(0u, 3u, 16u), mem(KPNP_CT_I16, 8u)), KPNP_OK);
	kpnp_sm_store(g_row + OFFSET, KPNP_CT_I16, kpnp_sm_pattern(minus_one));
	CHECK_R(kpnp_bind_from_row(g_bind, g_row, g_wire), KPNP_OK);
	TEST_CHECK(g_wire[0].v == 0xFF00u);
	/* an unsigned member of 8 bits in a wider one holds the angle modulo 2^8: the bits above are not read */
	CHECK_R(bind_one(PLAIN(0u, 3u, 8u), mem(KPNP_CT_U16, 8u)), KPNP_OK);
	kpnp_sm_store(g_row + OFFSET, KPNP_CT_U16, 0x1FFu);
	CHECK_R(kpnp_bind_from_row(g_bind, g_row, g_wire), KPNP_OK);
	TEST_CHECK(g_wire[0].v == 0xFFu);
	kpnp_sm_store(g_row + OFFSET, KPNP_CT_U16, 0x301u);
	CHECK_R(kpnp_bind_from_row(g_bind, g_row, g_wire), KPNP_OK);
	TEST_CHECK(g_wire[0].v == 0x01u);
}

/* An index field whose table's entries - 1 does not fit the member, an entity field of a client whose max_entities -
   1 does not, either in a member that is not an integer of scale 0. */
static void index_and_entity(void)
{
	static const struct {
		uint64_t entries;
		member_spec m;
		kpnp_result want;
	} index_cases[] = {
		{256u, {KPNP_CT_U8, 0u, 0u}, KPNP_OK},
		{257u, {KPNP_CT_U8, 0u, 0u}, KPNP_E_CANNOT_HOLD},
		{128u, {KPNP_CT_I8, 0u, 0u}, KPNP_OK},
		{129u, {KPNP_CT_I8, 0u, 0u}, KPNP_E_CANNOT_HOLD},
		{1u, {KPNP_CT_I8, 0u, 0u}, KPNP_OK},
		{0u, {KPNP_CT_U8, 0u, 0u}, KPNP_OK},
		{65536u, {KPNP_CT_U16, 0u, 0u}, KPNP_OK},
		{65537u, {KPNP_CT_U16, 0u, 0u}, KPNP_E_CANNOT_HOLD},
		{UINT64_C(2147483648), {KPNP_CT_I32, 0u, 0u}, KPNP_OK},
		{UINT64_C(2147483649), {KPNP_CT_I32, 0u, 0u}, KPNP_E_CANNOT_HOLD},
		{UINT64_C(4294967295), {KPNP_CT_U32, 0u, 0u}, KPNP_OK},
		{UINT64_C(4294967295), {KPNP_CT_I32, 0u, 0u}, KPNP_E_CANNOT_HOLD},
		{8u, {KPNP_CT_U8, 1u, 0u}, KPNP_E_CANNOT_HOLD},
		{8u, {KPNP_CT_F32, 0u, 0u}, KPNP_E_CANNOT_HOLD},
		{8u, {KPNP_CT_BYTES, 0u, 8u}, KPNP_E_CANNOT_HOLD},
	};
	size_t i;

	for (i = 0u; i < COUNT_OF(index_cases); i++) {
		setup();
		g_a2.table[1].entries = index_cases[i].entries;
		set_field(0u, &FS(0u, "", "modelindex", 0u, 4u, 1u, 0u));
		compile_class(KPNP_KIND_ENTITY, "kp.entity", 1u);
		{
			kpnp_bind_elem e = elem_of("modelindex", index_cases[i].m, OFFSET);

			CHECK_R(bind_with(&e, 1u, true, 1000u), index_cases[i].want);
			TEST_MSG("index case %u", (unsigned)i);
			CHECK_R(bind_with(&e, 1u, false, 0u), index_cases[i].want); /* a server judges the table too */
		}
	}
}

/* 7.3, "in a client": an entity field is judged against max_entities, and by a server not at all. */
static void entity_members(void)
{
	static const struct {
		uint64_t max_entities;
		bool client;
		member_spec m;
		kpnp_result want;
	} cases[] = {
		{256u, true, {KPNP_CT_U8, 0u, 0u}, KPNP_OK},
		{257u, true, {KPNP_CT_U8, 0u, 0u}, KPNP_E_CANNOT_HOLD},
		{257u, false, {KPNP_CT_U8, 0u, 0u}, KPNP_OK},
		{128u, true, {KPNP_CT_I8, 0u, 0u}, KPNP_OK},
		{129u, true, {KPNP_CT_I8, 0u, 0u}, KPNP_E_CANNOT_HOLD},
		{0u, true, {KPNP_CT_U8, 0u, 0u}, KPNP_OK},
		{4294967295u, true, {KPNP_CT_U32, 0u, 0u}, KPNP_OK},
		{4294967295u, true, {KPNP_CT_I32, 0u, 0u}, KPNP_E_CANNOT_HOLD},
		{16u, true, {KPNP_CT_U32, 2u, 0u}, KPNP_E_CANNOT_HOLD},
		{16u, true, {KPNP_CT_F32, 0u, 0u}, KPNP_E_CANNOT_HOLD},
		{16u, false, {KPNP_CT_F32, 0u, 0u}, KPNP_E_CANNOT_HOLD},
	};
	size_t i;

	setup();
	set_field(0u, &FS(0u, "", "entity", 0u, 5u, 0u, 0u));
	compile_class(KPNP_KIND_EVENT, "kp.sound", 1u);
	for (i = 0u; i < COUNT_OF(cases); i++) {
		kpnp_bind_elem e = elem_of("entity", cases[i].m, OFFSET);

		CHECK_R(bind_with(&e, 1u, cases[i].client, cases[i].max_entities), cases[i].want);
		TEST_MSG("case %u", (unsigned)i);
	}
}

/* "Narrow members": a registered range ("channel" 0 to 7, "volume" 0 to 1) is taken at the member's scale. */
static void registered_range(void)
{
	static const struct {
		const char *name;
		uint64_t enc;
		uint64_t param;
		member_spec m;
		kpnp_result want;
	} cases[] = {
		{"channel", 0u, 0u, {KPNP_CT_I8, 0u, 0u}, KPNP_OK},
		{"channel", 0u, 0u, {KPNP_CT_U8, 0u, 0u}, KPNP_OK},
		{"channel", 0u, 0u, {KPNP_CT_U8, 36u, 0u}, KPNP_OK},               /* 7 * 36 = 252 */
		{"channel", 0u, 0u, {KPNP_CT_U8, 37u, 0u}, KPNP_E_CANNOT_HOLD},   /* 259 */
		{"channel", 0u, 0u, {KPNP_CT_I8, 18u, 0u}, KPNP_OK},               /* 126 */
		{"channel", 0u, 0u, {KPNP_CT_I8, 19u, 0u}, KPNP_E_CANNOT_HOLD},   /* 133 */
		{"channel", 0u, 0u, {KPNP_CT_I64, UINT64_MAX, 0u}, KPNP_E_CANNOT_HOLD}, /* past 64 bits too */
		{"channel", 0u, 0u, {KPNP_CT_U64, UINT64_C(2635249153387078802), 0u}, KPNP_OK}, /* 7 * s < 2^64 */
		{"channel", 0u, 0u, {KPNP_CT_U64, UINT64_C(2635249153387078803), 0u}, KPNP_E_CANNOT_HOLD},
		{"volume", 1u, 255u, {KPNP_CT_U8, 255u, 0u}, KPNP_OK},
		{"volume", 1u, 255u, {KPNP_CT_I8, 255u, 0u}, KPNP_E_CANNOT_HOLD},
		{"volume", 1u, 255u, {KPNP_CT_I16, 255u, 0u}, KPNP_OK},
		{"volume", 1u, 255u, {KPNP_CT_I8, 0u, 0u}, KPNP_OK},               /* scale 0 read as 1 */
		{"volume", 1u, 255u, {KPNP_CT_F32, 0u, 0u}, KPNP_OK},              /* a float member holds any */
	};
	size_t i;

	setup();
	for (i = 0u; i < COUNT_OF(cases); i++) {
		kpnp_bind_elem e = elem_of(cases[i].name, cases[i].m, OFFSET);

		set_field(0u, &FS(0u, "", cases[i].name, 0u, cases[i].enc, cases[i].param, 0u));
		compile_class(KPNP_KIND_EVENT, "kp.sound", 1u);
		CHECK_R(bind_with(&e, 1u, true, 1000u), cases[i].want);
		TEST_MSG("case %u", (unsigned)i);
	}
}

/* 7.3: a form 2 field's greatest length is at most the member's room; a form 2 field needs BYTES and no other field
   does; a form 1 field takes any member but BYTES. */
static void bytes_members(void)
{
	const verdict_case cases[] = {
		{PLAIN(2u, 0u, 64u), {KPNP_CT_BYTES, 0u, 64u}, KPNP_OK},
		{PLAIN(2u, 0u, 64u), {KPNP_CT_BYTES, 0u, 63u}, KPNP_E_CANNOT_HOLD},
		{PLAIN(2u, 0u, 64u), {KPNP_CT_BYTES, 0u, 80u}, KPNP_OK},
		{PLAIN(2u, 1u, 16u), {KPNP_CT_BYTES, 0u, 16u}, KPNP_OK},
		{PLAIN(2u, 1u, 16u), {KPNP_CT_BYTES, 0u, 15u}, KPNP_E_CANNOT_HOLD},
		{PLAIN(2u, 0u, 0u), {KPNP_CT_BYTES, 0u, 1u}, KPNP_OK},
		{PLAIN(2u, 0u, 4u), {KPNP_CT_U32, 0u, 0u}, KPNP_E_CANNOT_HOLD},
		{PLAIN(2u, 0u, 4u), {KPNP_CT_F32, 0u, 0u}, KPNP_E_CANNOT_HOLD},
		{PLAIN(1u, 0u, 0u), {KPNP_CT_BYTES, 0u, 8u}, KPNP_E_CANNOT_HOLD},
		{PLAIN(0u, 0u, 0u), {KPNP_CT_BYTES, 0u, 8u}, KPNP_E_CANNOT_HOLD},
		{PLAIN(0u, 4u, 1u), {KPNP_CT_BYTES, 0u, 8u}, KPNP_E_CANNOT_HOLD},
	};
	size_t i;

	setup();
	for (i = 0u; i < COUNT_OF(cases); i++) {
		CHECK_R(bind_one(cases[i].field, cases[i].member), cases[i].want);
		TEST_MSG("case %u", (unsigned)i);
	}
}

/* A form 2 value is copied with its length; a value or a row beyond the room is refused. */
static void bytes_values(void)
{
	const uint8_t data[8] = {1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u};
	member_spec m = {KPNP_CT_BYTES, 0u, 8u};
	uint32_t len = 0u;

	setup();
	CHECK_R(bind_one(PLAIN(2u, 0u, 8u), m), KPNP_OK);
	g_wire[0].bytes = kpnp_span_of(data, 5u);
	CHECK_R(kpnp_bind_to_row(g_bind, g_wire, g_row), KPNP_OK);
	memcpy(&len, g_row + OFFSET, sizeof len);
	TEST_CHECK(len == 5u && memcmp(g_row + OFFSET + 4u, data, 5u) == 0 && g_row[OFFSET + 4u + 5u] == FILL);
	memset(g_wire, 0, sizeof g_wire);
	CHECK_R(kpnp_bind_from_row(g_bind, g_row, g_wire), KPNP_OK);
	TEST_CHECK(g_wire[0].v == 0u && g_wire[0].bytes.n == 5u && memcmp(g_wire[0].bytes.p, data, 5u) == 0);
	g_wire[0].bytes = kpnp_span_of(NULL, 0u);
	CHECK_R(kpnp_bind_to_row(g_bind, g_wire, g_row), KPNP_OK);
	CHECK_R(kpnp_bind_from_row(g_bind, g_row, g_wire), KPNP_OK);
	TEST_CHECK(g_wire[0].bytes.n == 0u);
	g_wire[0].bytes = kpnp_span_of(data, 8u);
	CHECK_R(kpnp_bind_to_row(g_bind, g_wire, g_row), KPNP_OK);
	{
		uint8_t big[9] = {0};

		g_wire[0].bytes = kpnp_span_of(big, 9u);
		CHECK_R(kpnp_bind_to_row(g_bind, g_wire, g_row), KPNP_E_CANNOT_HOLD);
	}
	len = 9u;
	memcpy(g_row + OFFSET, &len, sizeof len);
	CHECK_R(kpnp_bind_from_row(g_bind, g_row, g_wire), KPNP_E_RANGE);
}

/* ---- the values ---- */

typedef struct scaled_case {
	member_spec m;
	uint64_t enc;
	uint64_t param;
	uint64_t wire;
	kpnp_result want;
	bool neg;
	uint64_t mag;
} scaled_case;

#define NEG(v) ((uint64_t)0 - (uint64_t)(v))

/* The scales of kpnp/kpnp.h by value: equal held as it is; different converted, rounded toward zero (also a
   negative one: v * scale / divisor in magnitude), a result that does not fit the member or 64 bits is "cannot
   hold" by value; an unranged value that does not fit the member at equal scale is the same. */
static void scaled_values(void)
{
	static const scaled_case cases[] = {
		{{KPNP_CT_I16, 8u, 0u}, 1u, 8u, NEG(5), KPNP_OK, true, 5u},
		{{KPNP_CT_I16, 0u, 0u}, 1u, 0u, 32767u, KPNP_OK, false, 32767u},
		{{KPNP_CT_I16, 0u, 0u}, 1u, 0u, 32768u, KPNP_E_CANNOT_HOLD, false, 0u},
		{{KPNP_CT_I16, 0u, 0u}, 1u, 0u, NEG(32768), KPNP_OK, true, 32768u},
		{{KPNP_CT_I16, 0u, 0u}, 1u, 0u, NEG(32769), KPNP_E_CANNOT_HOLD, false, 0u},
		{{KPNP_CT_U8, 0u, 0u}, 0u, 0u, 255u, KPNP_OK, false, 255u},
		{{KPNP_CT_U8, 0u, 0u}, 0u, 0u, 256u, KPNP_E_CANNOT_HOLD, false, 0u},
		{{KPNP_CT_I8, 0u, 0u}, 0u, 0u, 127u, KPNP_OK, false, 127u},
		{{KPNP_CT_I8, 0u, 0u}, 0u, 0u, 128u, KPNP_E_CANNOT_HOLD, false, 0u},
		{{KPNP_CT_U8, 0u, 0u}, 1u, 0u, NEG(1), KPNP_E_CANNOT_HOLD, false, 0u},
		{{KPNP_CT_U8, 0u, 0u}, 2u, 0u, NEG(1), KPNP_E_CANNOT_HOLD, false, 0u},
		{{KPNP_CT_U8, 0u, 0u}, 1u, 0u, 0u, KPNP_OK, false, 0u},
		{{KPNP_CT_I64, 0u, 0u}, 0u, 0u, UINT64_MAX, KPNP_E_CANNOT_HOLD, false, 0u},
		{{KPNP_CT_U64, 0u, 0u}, 0u, 0u, UINT64_MAX, KPNP_OK, false, UINT64_MAX},
		{{KPNP_CT_I64, 0u, 0u}, 2u, 0u, UINT64_MAX, KPNP_OK, true, 1u},
		{{KPNP_CT_I16, 8u, 0u}, 1u, 1u, 100u, KPNP_OK, false, 800u},
		{{KPNP_CT_I16, 8u, 0u}, 1u, 1u, 4096u, KPNP_E_CANNOT_HOLD, false, 0u},
		{{KPNP_CT_I16, 8u, 0u}, 1u, 1u, NEG(4096), KPNP_OK, true, 32768u},
		{{KPNP_CT_I16, 8u, 0u}, 1u, 1u, NEG(4097), KPNP_E_CANNOT_HOLD, false, 0u},
		{{KPNP_CT_I16, 0u, 0u}, 1u, 8u, 17u, KPNP_OK, false, 2u},
		{{KPNP_CT_I16, 0u, 0u}, 1u, 8u, NEG(17), KPNP_OK, true, 2u},
		{{KPNP_CT_I16, 0u, 0u}, 1u, 8u, 7u, KPNP_OK, false, 0u},
		{{KPNP_CT_I16, 0u, 0u}, 1u, 8u, NEG(7), KPNP_OK, false, 0u},
		{{KPNP_CT_U8, 255u, 0u}, 0u, 1u, 1u, KPNP_OK, false, 255u},
		{{KPNP_CT_U8, 255u, 0u}, 0u, 1u, 2u, KPNP_E_CANNOT_HOLD, false, 0u},
		{{KPNP_CT_I64, UINT64_C(4294967296), 0u}, 1u, 1u, (uint64_t)INT32_MAX, KPNP_OK, false,
		 UINT64_C(9223372032559808512)},
		{{KPNP_CT_I64, UINT64_C(4294967296), 0u}, 1u, 1u, UINT64_C(2147483648), KPNP_E_CANNOT_HOLD, false, 0u},
		{{KPNP_CT_I64, UINT64_C(4294967296), 0u}, 1u, 1u, NEG(UINT64_C(2147483648)), KPNP_OK, true,
		 (uint64_t)1 << 63},
		{{KPNP_CT_U64, 3u, 0u}, 0u, 2u, 12u, KPNP_OK, false, 18u},
		{{KPNP_CT_U64, 3u, 0u}, 0u, 2u, UINT64_MAX, KPNP_E_CANNOT_HOLD, false, 0u},
		{{KPNP_CT_U64, 2u, 0u}, 0u, 3u, UINT64_MAX, KPNP_OK, false, UINT64_C(0xAAAAAAAAAAAAAAAA)},
		{{KPNP_CT_U32, 1u, 0u}, 0u, 255u, 255u * 1000u, KPNP_OK, false, 1000u},
		{{KPNP_CT_I16, 0u, 0u}, 2u, 0u, NEG(1), KPNP_OK, true, 1u}, /* delta: the two's complement of the wire */
	};
	size_t i;

	setup();
	for (i = 0u; i < COUNT_OF(cases); i++) {
		kpnp_sm got;

		CHECK_R(bind_one(PLAIN(0u, cases[i].enc, cases[i].param), cases[i].m), KPNP_OK);
		CHECK_R(put(cases[i].wire), cases[i].want);
		TEST_MSG("case %u", (unsigned)i);
		if (cases[i].want == KPNP_OK) {
			got = member_at(cases[i].m.ctype);
			TEST_CHECK_(got.neg == cases[i].neg && got.mag == cases[i].mag, "case %u: %s%llu", (unsigned)i,
			            got.neg ? "-" : "", (unsigned long long)got.mag);
		}
	}
}

/* Rows the other way: the integer of the member times the divisor over the scale, the result at 64 bits or RANGE. */
static void scaled_from_row(void)
{
	static const struct {
		member_spec m;
		uint64_t enc;
		uint64_t param;
		bool neg;
		uint64_t mag;
		kpnp_result want;
		uint64_t wire;
	} cases[] = {
		{{KPNP_CT_I16, 8u, 0u}, 1u, 8u, true, 5u, KPNP_OK, NEG(5)},
		{{KPNP_CT_I16, 8u, 0u}, 1u, 1u, false, 800u, KPNP_OK, 100u},
		{{KPNP_CT_I16, 8u, 0u}, 1u, 1u, true, 7u, KPNP_OK, 0u},
		{{KPNP_CT_I16, 1u, 0u}, 1u, 8u, true, 3u, KPNP_OK, NEG(24)},
		{{KPNP_CT_U8, 0u, 0u}, 0u, 0u, false, 200u, KPNP_OK, 200u},
		{{KPNP_CT_I8, 0u, 0u}, 0u, 0u, true, 1u, KPNP_E_RANGE, 0u},   /* a negative number, an unsigned field */
		{{KPNP_CT_U64, 0u, 0u}, 1u, 0u, false, UINT64_MAX, KPNP_E_RANGE, 0u}, /* past int64 for a signed field */
		{{KPNP_CT_U64, 0u, 0u}, 0u, 0u, false, UINT64_MAX, KPNP_OK, UINT64_MAX},
		{{KPNP_CT_I64, 0u, 0u}, 1u, 0u, true, (uint64_t)1 << 63, KPNP_OK, (uint64_t)1 << 63},
		{{KPNP_CT_U64, 1u, 0u}, 0u, 4u, false, UINT64_MAX, KPNP_E_RANGE, 0u}, /* * 4 does not fit 64 bits */
		{{KPNP_CT_U64, 4u, 0u}, 0u, 1u, false, UINT64_MAX, KPNP_OK, UINT64_C(0x3FFFFFFFFFFFFFFF)},
		{{KPNP_CT_U64, 3u, 0u}, 0u, 2u, false, UINT64_MAX, KPNP_OK, UINT64_C(0xAAAAAAAAAAAAAAAA)},
	};
	size_t i;

	setup();
	for (i = 0u; i < COUNT_OF(cases); i++) {
		kpnp_sm v = {cases[i].neg, cases[i].mag};

		CHECK_R(bind_one(PLAIN(0u, cases[i].enc, cases[i].param), cases[i].m), KPNP_OK);
		kpnp_sm_store(g_row + OFFSET, cases[i].m.ctype, kpnp_sm_pattern(v));
		g_wire[0].v = 77u;
		CHECK_R(kpnp_bind_from_row(g_bind, g_row, g_wire), cases[i].want);
		TEST_MSG("case %u", (unsigned)i);
		if (cases[i].want == KPNP_OK) {
			TEST_CHECK_(g_wire[0].v == cases[i].wire, "case %u: %llx", (unsigned)i, (unsigned long long)g_wire[0].v);
		}
	}
}

/* Index and entity values: a value that does not fit is "cannot hold"; a member read as a negative number is RANGE. */
static void plain_values(void)
{
	setup();
	g_a2.table[1].entries = 200u;
	set_field(0u, &FS(0u, "", "modelindex", 0u, 4u, 1u, 0u));
	compile_class(KPNP_KIND_ENTITY, "kp.entity", 1u);
	{
		kpnp_bind_elem e = elem_of("modelindex", mem(KPNP_CT_U8, 0u), OFFSET);

		CHECK_R(bind_with(&e, 1u, true, 1000u), KPNP_OK);
	}
	CHECK_R(put(199u), KPNP_OK);
	TEST_CHECK(member_at(KPNP_CT_U8).mag == 199u);
	CHECK_R(put(256u), KPNP_E_CANNOT_HOLD);
	CHECK_R(kpnp_bind_from_row(g_bind, g_row, g_wire), KPNP_OK);
	TEST_CHECK(g_wire[0].v == 199u);
}

/* A form 1 value is held as it is by a float member; an integer member holds it times its scale (0 read as 1),
   rounded toward zero; the other way the integer over the scale, to the nearest binary32 by binary64. */
static void form1_members(void)
{
	float x;
	uint32_t bits;

	setup();
	CHECK_R(bind_one(PLAIN(1u, 0u, 0u), mem(KPNP_CT_F32, 0u)), KPNP_OK);
	CHECK_R(put(0x40200000u), KPNP_OK);
	memcpy(&x, g_row + OFFSET, sizeof x);
	TEST_CHECK(x == 2.5f);
	CHECK_R(kpnp_bind_from_row(g_bind, g_row, g_wire), KPNP_OK);
	TEST_CHECK(g_wire[0].v == 0x40200000u);
	bits = 0x80000000u; /* -0 is finite and kept */
	memcpy(g_row + OFFSET, &bits, sizeof bits);
	CHECK_R(kpnp_bind_from_row(g_bind, g_row, g_wire), KPNP_OK);
	TEST_CHECK(g_wire[0].v == 0x80000000u);
	bits = 0x7F800000u; /* infinity */
	memcpy(g_row + OFFSET, &bits, sizeof bits);
	CHECK_R(kpnp_bind_from_row(g_bind, g_row, g_wire), KPNP_E_RANGE);
	bits = 0x7FC00001u; /* a NaN */
	memcpy(g_row + OFFSET, &bits, sizeof bits);
	CHECK_R(kpnp_bind_from_row(g_bind, g_row, g_wire), KPNP_E_RANGE);
	CHECK_R(bind_one(PLAIN(1u, 0u, 0u), mem(KPNP_CT_F32_DEG, 0u)), KPNP_OK);
	CHECK_R(put(0x42B40000u), KPNP_OK); /* 90.0 in degrees, held as it is */
	memcpy(&x, g_row + OFFSET, sizeof x);
	TEST_CHECK(x == 90.0f);
	CHECK_R(bind_one(PLAIN(1u, 0u, 0u), mem(KPNP_CT_I16, 4u)), KPNP_OK);
	CHECK_R(put(0x40200000u), KPNP_OK); /* 2.5 * 4 */
	TEST_CHECK(member_at(KPNP_CT_I16).mag == 10u && !member_at(KPNP_CT_I16).neg);
	CHECK_R(put(0xC0200000u), KPNP_OK);
	TEST_CHECK(member_at(KPNP_CT_I16).mag == 10u && member_at(KPNP_CT_I16).neg);
	CHECK_R(put(0x7F800000u), KPNP_OK); /* not finite: zero (7.3) */
	TEST_CHECK(member_at(KPNP_CT_I16).mag == 0u);
	CHECK_R(put(0x47000000u), KPNP_E_CANNOT_HOLD); /* 32768 * 4 does not fit */
	CHECK_R(bind_one(PLAIN(1u, 0u, 0u), mem(KPNP_CT_I16, 0u)), KPNP_OK);
	CHECK_R(put(0x40200000u), KPNP_OK); /* 2.5 toward zero */
	TEST_CHECK(member_at(KPNP_CT_I16).mag == 2u);
	CHECK_R(bind_one(PLAIN(1u, 0u, 0u), mem(KPNP_CT_I16, 4u)), KPNP_OK);
	kpnp_sm_store(g_row + OFFSET, KPNP_CT_I16, 10u);
	CHECK_R(kpnp_bind_from_row(g_bind, g_row, g_wire), KPNP_OK);
	TEST_CHECK(g_wire[0].v == 0x40200000u);
}

/* The wire value that comes back from the member for the value v put in at equal scale: v, an angle's low bits; and
   whether the member holds v at all. */
static bool roundtrip_want(unsigned enc, uint64_t bits, uint32_t ct, uint64_t v, uint64_t *want)
{
	kpnp_sm s;

	if (enc == 3u) {
		*want = v & (bits >= 64u ? UINT64_MAX : (((uint64_t)1 << bits) - 1u));
		return true;
	}
	s = enc == 0u ? (kpnp_sm){false, v} : kpnp_sm_of_pattern(v);
	*want = v;
	return kpnp_sm_fits(s, ct);
}

/* Values over one member and one encoding, held at the scale the field is declared at. */
static void roundtrip_member(uint32_t ct, unsigned enc, kpnp_test_rand *rng)
{
	unsigned width = kpnp_ct_bits(ct);
	uint64_t bits = width > 32u ? 32u : width;
	uint64_t param = enc == 3u ? bits : 1u;
	member_spec m = {ct, param, 0u};
	size_t n;

	CHECK_R(bind_one(PLAIN(0u, enc, param), m), KPNP_OK);
	for (n = 0u; n < 400u; n++) {
		uint64_t v = kpnp_test_rand_next(rng);
		uint64_t want;

		v >>= (unsigned)(kpnp_test_rand_next(rng) % 64u);
		if (!roundtrip_want(enc, bits, ct, v, &want)) {
			continue;
		}
		CHECK_R(put(v), KPNP_OK);
		CHECK_R(kpnp_bind_from_row(g_bind, g_row, g_wire), KPNP_OK);
		TEST_CHECK_(g_wire[0].v == want, "ct %u enc %u: %llx gave %llx", (unsigned)ct, enc, (unsigned long long)v,
		            (unsigned long long)g_wire[0].v);
	}
}

/* Equal scale holds the wire value, so wire to row to wire gives it back: every integer member and encoding, over
   values the member holds (an angle: modulo 2^bits). */
static void roundtrip_equal_scale(void)
{
	static const uint32_t cts[] = {KPNP_CT_I8,  KPNP_CT_U8,  KPNP_CT_I16, KPNP_CT_U16,
	                               KPNP_CT_I32, KPNP_CT_U32, KPNP_CT_I64, KPNP_CT_U64};
	kpnp_test_rand rng = kpnp_test_rand_seed(0x2424u);
	size_t c;
	unsigned enc;

	setup();
	for (c = 0u; c < COUNT_OF(cts); c++) {
		for (enc = 0u; enc <= 3u; enc++) {
			roundtrip_member(cts[c], enc, &rng);
		}
	}
}

/* ---- the class's fields and the members ---- */

/* A field with no member, a member with no field, and a field of an encoding this document does not define are not
   held: their bytes and their wire entries are not touched. */
static void unheld_fields(void)
{
	kpnp_bind_elem elems[2];
	uint8_t before[ROW_BYTES];
	uint8_t at_five = 0u;

	setup();
	set_field(0u, &FS(0u, "", "xa", 0u, 0u, 0u, 0u));
	set_field(1u, &FS(0u, "", "xb", 0u, 0u, 0u, 0u));
	set_field(2u, &FS(0u, "", "xc", 0u, 99u, 0u, 0u)); /* an encoding this document does not define */
	compile_class(KPNP_KIND_ENTITY, "kp.entity", 3u);
	elems[0] = elem_of("xa", mem(KPNP_CT_U8, 0u), 5u);
	elems[1] = elem_of("xc", mem(KPNP_CT_I64, 0u), 8u); /* a member that only the unknown field names */
	CHECK_R(bind_with(elems, 2u, true, 100u), KPNP_OK);
	/* held: the field a member names, of a defined encoding; nothing past the last field, nor in no binding */
	TEST_CHECK(kpnp_binding_holds(g_bind, 0u) && !kpnp_binding_holds(g_bind, 1u) &&
		!kpnp_binding_holds(g_bind, 2u) && !kpnp_binding_holds(g_bind, 3u) && !kpnp_binding_holds(NULL, 0u));
	memset(g_wire, 0, sizeof g_wire);
	g_wire[0].v = 9u;
	g_wire[1].v = 8u;
	g_wire[2].v = 7u;
	memcpy(before, g_row, sizeof before);
	CHECK_R(kpnp_bind_to_row(g_bind, g_wire, g_row), KPNP_OK);
	at_five = g_row[5];
	g_row[5] = before[5];
	TEST_CHECK(at_five == 9u && memcmp(before, g_row, sizeof before) == 0);
	g_wire[1].v = 55u;
	g_wire[2].v = 66u;
	g_row[5] = 31u;
	CHECK_R(kpnp_bind_from_row(g_bind, g_row, g_wire), KPNP_OK);
	TEST_CHECK(g_wire[0].v == 31u && g_wire[1].v == 55u && g_wire[2].v == 66u);
	/* an elem named for no field is not an error either */
	elems[0] = elem_of("nofield", mem(KPNP_CT_U8, 0u), 5u);
	CHECK_R(bind_with(elems, 1u, true, 100u), KPNP_OK);
	/* no members at all: nothing held */
	CHECK_R(bind_with(NULL, 0u, true, 100u), KPNP_OK);
	CHECK_R(kpnp_bind_to_row(g_bind, g_wire, g_row), KPNP_OK);
}

/* A class cannot be held when one of its fields cannot, and nothing is left in the arena. */
static void cannot_hold_leaves_arena(void)
{
	kpnp_bind_elem elems[2];
	size_t used;

	setup();
	set_field(0u, &FS(0u, "", "xa", 0u, 0u, 0u, 0u));
	set_field(1u, &FS(0u, "", "xb", 0u, 3u, 16u, 0u));
	compile_class(KPNP_KIND_ENTITY, "kp.entity", 2u);
	elems[0] = elem_of("xa", mem(KPNP_CT_U8, 0u), 0u);
	elems[1] = elem_of("xb", mem(KPNP_CT_F32, 0u), 4u);
	used = kpnp_arena_used(&g_arena);
	CHECK_R(bind_with(elems, 2u, true, 100u), KPNP_E_CANNOT_HOLD);
	TEST_CHECK(g_bind == NULL && kpnp_arena_used(&g_arena) == used);
	elems[1] = elem_of("xb", mem(KPNP_CT_I16, 16u), 4u);
	CHECK_R(bind_with(elems, 2u, true, 100u), KPNP_OK);
	TEST_CHECK(g_bind != NULL && kpnp_arena_used(&g_arena) > used);
}

/* The arena's budget: NOMEM, and the arena is usable after. */
static void arena_budget(void)
{
	kpnp_bind_elem e;
	kpnp_bind_src src;
	const kpnp_binding *b = NULL;
	size_t used;

	setup();
	set_field(0u, &FS(0u, "", "xa", 0u, 0u, 0u, 0u));
	compile_class(KPNP_KIND_ENTITY, "kp.entity", 1u);
	used = kpnp_arena_used(&g_arena);
	{
		kpnp_arena_config cfg = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_tiny, sizeof g_tiny), NULL);
		kpnp_arena tiny;

		kpnp_test_arena_start(&tiny);
		TEST_ASSERT(kpnp_arena_init(&tiny, &cfg) == KPNP_OK);
		e = elem_of("xa", mem(KPNP_CT_U8, 0u), 0u);
		memset(&src, 0, sizeof src);
		src.elems = &e;
		src.count = 1u;
		src.row_size = ROW_BYTES;
		CHECK_R(kpnp_bind_compile(g_cls, &src, &tiny, &b), KPNP_E_NOMEM);
		TEST_CHECK(b == NULL && kpnp_arena_used(&tiny) == 0u);
	}
	TEST_CHECK(kpnp_arena_used(&g_arena) == used);
	CHECK_R(kpnp_bind_compile(g_cls, &src, &g_arena, &b), KPNP_OK);
}

/* The members themselves: C types, scales, room, extent, names and bytes in common (kpnp/kpnp.h, "Members"). */
static void member_checks(void)
{
	kpnp_bind_elem e[2];
	kpnp_bind_src src;
	const kpnp_binding *b = NULL;

	setup();
	set_field(0u, &FS(0u, "", "xa", 0u, 0u, 0u, 0u));
	set_field(1u, &FS(0u, "", "xb", 0u, 0u, 0u, 0u));
	compile_class(KPNP_KIND_ENTITY, "kp.entity", 2u);
	e[0] = elem_of("xa", mem(KPNP_CT_U32, 0u), 0u);
	e[1] = elem_of("xb", mem(KPNP_CT_U32, 0u), 4u);
	CHECK_R(bind_with(e, 2u, true, 10u), KPNP_OK);
	e[1].offset = 3u; /* shares a byte */
	CHECK_R(bind_with(e, 2u, true, 10u), KPNP_E_INVALID);
	e[1] = elem_of("xa", mem(KPNP_CT_U32, 0u), 4u); /* the name twice */
	CHECK_R(bind_with(e, 2u, true, 10u), KPNP_E_INVALID);
	e[1] = elem_of("xb", mem(KPNP_CT_U32, 0u), ROW_BYTES - 3u); /* past the row */
	CHECK_R(bind_with(e, 2u, true, 10u), KPNP_E_INVALID);
	e[1] = elem_of("xb", mem(KPNP_CT_U32, 0u), ROW_BYTES - 4u); /* ends at the row's end */
	CHECK_R(bind_with(e, 2u, true, 10u), KPNP_OK);
	e[1] = elem_of("xb", mem(KPNP_CT_U32, 0u), SIZE_MAX); /* an offset that wraps */
	CHECK_R(bind_with(e, 2u, true, 10u), KPNP_E_INVALID);
	e[1] = elem_of("xb", mem(0u, 0u), 8u);
	CHECK_R(bind_with(e, 2u, true, 10u), KPNP_E_INVALID);
	e[1] = elem_of("xb", mem(KPNP_CT_BYTES + 1u, 0u), 8u);
	CHECK_R(bind_with(e, 2u, true, 10u), KPNP_E_INVALID);
	e[1] = elem_of("xb", mem(KPNP_CT_F32, 2u), 8u); /* a scale on a float */
	CHECK_R(bind_with(e, 2u, true, 10u), KPNP_E_INVALID);
	e[1] = elem_of("xb", mem(KPNP_CT_BYTES, 0u), 8u); /* BYTES with no room */
	CHECK_R(bind_with(e, 2u, true, 10u), KPNP_E_INVALID);
	e[1] = elem_of("xb", mem(KPNP_CT_U8, 0u), 8u);
	e[1].capacity = 4u; /* room on an integer */
	CHECK_R(bind_with(e, 2u, true, 10u), KPNP_E_INVALID);
	e[1] = elem_of("xb", mem(KPNP_CT_U8, 0u), 8u);
	e[1].name.len = 0u;
	CHECK_R(bind_with(e, 2u, true, 10u), KPNP_E_INVALID);
	memset(&src, 0, sizeof src);
	src.elems = e;
	src.count = KPNP_CLASS_MAX_FIELDS + 1u;
	src.row_size = ROW_BYTES;
	CHECK_R(kpnp_bind_compile(g_cls, &src, &g_arena, &b), KPNP_E_INVALID);
	src.count = 1u;
	CHECK_R(kpnp_bind_compile(NULL, &src, &g_arena, &b), KPNP_E_INVALID);
	CHECK_R(kpnp_bind_compile(g_cls, NULL, &g_arena, &b), KPNP_E_INVALID);
	CHECK_R(kpnp_bind_compile(g_cls, &src, NULL, &b), KPNP_E_INVALID);
	CHECK_R(kpnp_bind_compile(g_cls, &src, &g_arena, NULL), KPNP_E_INVALID);
	src.elems = NULL;
	CHECK_R(kpnp_bind_compile(g_cls, &src, &g_arena, &b), KPNP_E_INVALID);
	TEST_CHECK(b == NULL);
	CHECK_R(kpnp_bind_to_row(NULL, g_wire, g_row), KPNP_E_INVALID);
	CHECK_R(kpnp_bind_from_row(NULL, g_row, g_wire), KPNP_E_INVALID);
}

/* A.2's classes against members shaped as the game's rows are: the player's movement fields, held at 8 and 16, and
   the entity's, converted from the eighths of the wire to the member's own scale. */
static void a2_classes(void)
{
	kpnp_bind_elem e[5];

	setup();
	TEST_ASSERT(kpnp_a2_compile(&g_a2, &g_arena) == KPNP_OK);
	g_cls = g_a2.cls[2];
	e[0] = elem_of("pm.origin.x", mem(KPNP_CT_I16, 8u), 0u);
	e[1] = elem_of("pm.origin.y", mem(KPNP_CT_I16, 8u), 2u);
	e[2] = elem_of("pm.origin.z", mem(KPNP_CT_I16, 8u), 4u);
	e[3] = elem_of("viewangles.y", mem(KPNP_CT_F32_DEG, 0u), 8u);
	e[4] = elem_of("fov", mem(KPNP_CT_F32, 0u), 12u);
	CHECK_R(bind_with(e, 5u, true, 100u), KPNP_OK);
	e[0].scale = 16u; /* an exact field at another scale: the class cannot be held */
	CHECK_R(bind_with(e, 5u, true, 100u), KPNP_E_CANNOT_HOLD);
	e[0].scale = 8u;
	e[3] = elem_of("viewangles.y", mem(KPNP_CT_F32, 0u), 8u); /* an angle in KPNP_CT_F32 */
	CHECK_R(bind_with(e, 5u, true, 100u), KPNP_E_CANNOT_HOLD);
	g_cls = g_a2.cls[4];
	e[0] = elem_of("msec", mem(KPNP_CT_U8, 0u), 0u);
	e[1] = elem_of("buttons", mem(KPNP_CT_U8, 0u), 1u);
	e[2] = elem_of("angles.y", mem(KPNP_CT_I16, 16u), 2u);
	e[3] = elem_of("forwardmove", mem(KPNP_CT_I16, 0u), 4u);
	CHECK_R(bind_with(e, 4u, true, 100u), KPNP_OK);
	e[2].scale = 8u;
	CHECK_R(bind_with(e, 4u, true, 100u), KPNP_E_CANNOT_HOLD);
	g_cls = g_a2.cls[1];
	e[0] = elem_of("origin.x", mem(KPNP_CT_I32, 1u), 0u);
	e[1] = elem_of("frame", mem(KPNP_CT_I16, 0u), 4u);
	e[2] = elem_of("modelindex", mem(KPNP_CT_U8, 0u), 8u);
	e[3] = elem_of("parts", (member_spec){KPNP_CT_BYTES, 0u, 64u}, 12u);
	e[4] = elem_of("scale", mem(KPNP_CT_F32, 0u), 80u);
	CHECK_R(bind_with(e, 5u, true, 100u), KPNP_OK);
	{
		kpnp_wval w[8];

		memset(w, 0, sizeof w);
		w[0].v = 8u * 100u + 4u; /* 100.5 units at eighths: 804, held at scale 1 as 100 */
		w[5].v = 300u;           /* frame */
		w[4].v = 7u;
		CHECK_R(kpnp_bind_to_row(g_bind, w, g_row), KPNP_OK);
		TEST_CHECK(kpnp_sm_load(g_row, KPNP_CT_I32).mag == 100u);
		TEST_CHECK(kpnp_sm_load(g_row + 4u, KPNP_CT_I16).mag == 300u);
		TEST_CHECK(g_row[8] == 7u);
	}
}

/* A class with no fields: the binding holds nothing, whatever members are given, and the arena is asked for no
   array. */
static void no_fields(void)
{
	kpnp_bind_elem e;

	setup();
	compile_class(KPNP_KIND_ENTITY, "kp.entity", 0u);
	CHECK_R(bind_with(NULL, 0u, true, 10u), KPNP_OK);
	CHECK_R(kpnp_bind_to_row(g_bind, g_wire, g_row), KPNP_OK);
	CHECK_R(kpnp_bind_from_row(g_bind, g_row, g_wire), KPNP_OK);
	e = elem_of("nofield", mem(KPNP_CT_U8, 0u), 0u);
	CHECK_R(bind_with(&e, 1u, true, 10u), KPNP_OK);
	TEST_CHECK(g_bind != NULL);
}

/* A row whose length is above the field's greatest length is not a value of the field, though the room holds it. */
static void bytes_beyond_param(void)
{
	member_spec m = {KPNP_CT_BYTES, 0u, 80u};
	uint32_t len = 8u;

	setup();
	CHECK_R(bind_one(PLAIN(2u, 0u, 8u), m), KPNP_OK);
	memcpy(g_row + OFFSET, &len, sizeof len);
	CHECK_R(kpnp_bind_from_row(g_bind, g_row, g_wire), KPNP_OK);
	TEST_CHECK(g_wire[0].bytes.n == 8u);
	len = 9u;
	memcpy(g_row + OFFSET, &len, sizeof len);
	CHECK_R(kpnp_bind_from_row(g_bind, g_row, g_wire), KPNP_E_RANGE);
}

/* ---- the one judge of a value no client could be sent ---- */

/* One value in the member of a one-field class, and what kpnp_bind_from_row makes of it. bits is the member's value:
   the pattern of an integer member, the bits of a float member, the length of a BYTES member. entries is the table
   of an index field. */
typedef struct judge_case {
	field_spec field;
	member_spec member;
	uint64_t entries;
	uint64_t bits;
	kpnp_result want;
	const char *what;
} judge_case;

#define JUDGE_EVENT(name, form, enc, param) FS(KPNP_KIND_EVENT, "kp.sound", name, form, enc, param, 0u)
#define JUDGE_INDEX FS(KPNP_KIND_ENTITY, "kp.entity", "modelindex", 0u, 4u, 1u, 0u)
#define F32_MEM ((member_spec){KPNP_CT_F32, 0u, 0u})
#define BYTES_MEM(cap) ((member_spec){KPNP_CT_BYTES, 0u, (cap)})

/* Puts the case's value into the member at OFFSET: the low bytes of an integer, a float's bits, a BYTES length. */
static void judge_member(const judge_case *c)
{
	uint32_t word = (uint32_t)c->bits;

	if (kpnp_ct_is_int(c->member.ctype)) {
		kpnp_sm_store(g_row + OFFSET, c->member.ctype, c->bits);
	} else {
		memcpy(g_row + OFFSET, &word, sizeof word);
	}
}

/* Every value fault that does not depend on the client is judged by kpnp_bind_from_row: a value that is not finite,
   past 64 bits, a BYTES length past its room or the field's greatest length, an index at or beyond its table's
   entries (0 is none), and a value outside the range the registry states for its field (at the member's scale,
   rounded toward zero first, and for form 1 as a binary32). */
static void from_row_judge(void)
{
	const judge_case cases[] = {
		{PLAIN(1u, 0u, 0u), F32_MEM, 0u, 0x3F800000u, KPNP_OK, "form 1, 1.0"},
		{PLAIN(1u, 0u, 0u), F32_MEM, 0u, 0x7F800000u, KPNP_E_RANGE, "form 1, +inf"},
		{PLAIN(1u, 0u, 0u), F32_MEM, 0u, 0xFF800000u, KPNP_E_RANGE, "form 1, -inf"},
		{PLAIN(1u, 0u, 0u), F32_MEM, 0u, 0x7FC00000u, KPNP_E_RANGE, "form 1, NaN"},
		{PLAIN(0u, 0u, 8u), F32_MEM, 0u, 0x7F800000u, KPNP_E_RANGE, "form 0 real from a float, +inf"},
		{PLAIN(0u, 1u, 8u), F32_MEM, 0u, 0xFFC00000u, KPNP_E_RANGE, "form 0 real from a float, NaN"},
		{PLAIN(0u, 1u, 0u), {KPNP_CT_U64, 0u, 0u}, 0u, UINT64_MAX, KPNP_E_RANGE, "past a signed field's 64 bits"},
		{PLAIN(0u, 0u, 4u), {KPNP_CT_U64, 1u, 0u}, 0u, UINT64_MAX / 4u + 1u, KPNP_E_RANGE, "times 4 past 64 bits"},
		{PLAIN(0u, 0u, 4u), {KPNP_CT_U64, 1u, 0u}, 0u, UINT64_MAX / 4u, KPNP_OK, "times 4 within 64 bits"},
		{PLAIN(2u, 0u, 8u), BYTES_MEM(16u), 0u, 8u, KPNP_OK, "bytes at the greatest length"},
		{PLAIN(2u, 0u, 8u), BYTES_MEM(16u), 0u, 9u, KPNP_E_RANGE, "bytes past the greatest length"},
		{PLAIN(2u, 0u, 16u), BYTES_MEM(16u), 0u, 17u, KPNP_E_RANGE, "bytes past the room"},
		{JUDGE_INDEX, {KPNP_CT_U16, 0u, 0u}, 200u, 0u, KPNP_OK, "index 0, none"},
		{JUDGE_INDEX, {KPNP_CT_U16, 0u, 0u}, 200u, 199u, KPNP_OK, "index at entries - 1"},
		{JUDGE_INDEX, {KPNP_CT_U16, 0u, 0u}, 200u, 200u, KPNP_E_RANGE, "index at entries"},
		{JUDGE_INDEX, {KPNP_CT_U16, 0u, 0u}, 200u, 65535u, KPNP_E_RANGE, "index far past entries"},
		{JUDGE_INDEX, {KPNP_CT_U8, 0u, 0u}, 1u, 1u, KPNP_E_RANGE, "index 1 of a table of one entry"},
		{JUDGE_INDEX, {KPNP_CT_U8, 0u, 0u}, 0u, 1u, KPNP_E_RANGE, "index 1 of a table of no entry"},
		{JUDGE_EVENT("channel", 0u, 1u, 0u), {KPNP_CT_I8, 0u, 0u}, 0u, 0xFFu, KPNP_E_RANGE, "channel -1"},
		{JUDGE_EVENT("channel", 0u, 1u, 0u), {KPNP_CT_I8, 0u, 0u}, 0u, 0u, KPNP_OK, "channel 0, the least"},
		{JUDGE_EVENT("channel", 0u, 1u, 0u), {KPNP_CT_I8, 0u, 0u}, 0u, 7u, KPNP_OK, "channel 7, the greatest"},
		{JUDGE_EVENT("channel", 0u, 1u, 0u), {KPNP_CT_I8, 0u, 0u}, 0u, 8u, KPNP_E_RANGE, "channel 8"},
		{JUDGE_EVENT("volume", 0u, 1u, 255u), {KPNP_CT_I16, 255u, 0u}, 0u, 0xFFFFu, KPNP_E_RANGE, "volume -1/255"},
		{JUDGE_EVENT("volume", 0u, 1u, 255u), {KPNP_CT_I16, 255u, 0u}, 0u, 0u, KPNP_OK, "volume 0"},
		{JUDGE_EVENT("volume", 0u, 1u, 255u), {KPNP_CT_I16, 255u, 0u}, 0u, 255u, KPNP_OK, "volume 1"},
		{JUDGE_EVENT("volume", 0u, 1u, 255u), {KPNP_CT_I16, 255u, 0u}, 0u, 256u, KPNP_E_RANGE, "volume 256/255"},
		{JUDGE_EVENT("volume", 0u, 1u, 255u), {KPNP_CT_I16, 510u, 0u}, 0u, 511u, KPNP_OK, "volume 511/510, cut to 1"},
		{JUDGE_EVENT("volume", 0u, 1u, 255u), {KPNP_CT_I16, 510u, 0u}, 0u, 512u, KPNP_E_RANGE, "volume 512/510"},
		{JUDGE_EVENT("volume", 1u, 0u, 0u), F32_MEM, 0u, 0x00000000u, KPNP_OK, "form 1 volume 0.0"},
		{JUDGE_EVENT("volume", 1u, 0u, 0u), F32_MEM, 0u, 0x80000000u, KPNP_OK, "form 1 volume -0.0"},
		{JUDGE_EVENT("volume", 1u, 0u, 0u), F32_MEM, 0u, 0x3F800000u, KPNP_OK, "form 1 volume 1.0"},
		{JUDGE_EVENT("volume", 1u, 0u, 0u), F32_MEM, 0u, 0x3F800001u, KPNP_E_RANGE, "form 1 volume just above 1"},
		{JUDGE_EVENT("volume", 1u, 0u, 0u), F32_MEM, 0u, 0xBF000000u, KPNP_E_RANGE, "form 1 volume -0.5"},
	};
	size_t i;

	for (i = 0u; i < COUNT_OF(cases); i++) {
		const judge_case *c = &cases[i];

		setup();
		if (c->field.enc == 4u) {
			g_a2.table[1].entries = c->entries;
		}
		CHECK_R(bind_one(c->field, c->member), KPNP_OK);
		TEST_MSG("compile: %s", c->what);
		judge_member(c);
		CHECK_R(kpnp_bind_from_row(g_bind, g_row, g_wire), c->want);
		TEST_MSG("%s", c->what);
	}
}

/* An entity number is judged per client, when its record is written: kpnp_bind_from_row passes any that is not
   negative, whatever the max_entities the binding was compiled with. */
static void from_row_entity_not_judged(void)
{
	setup();
	set_field(0u, &FS(0u, "", "entity", 0u, 5u, 0u, 0u));
	compile_class(KPNP_KIND_EVENT, "kp.sound", 1u);
	{
		kpnp_bind_elem e = elem_of("entity", mem(KPNP_CT_U16, 0u), OFFSET);

		CHECK_R(bind_with(&e, 1u, false, 0u), KPNP_OK);
	}
	kpnp_sm_store(g_row + OFFSET, KPNP_CT_U16, 65535u);
	CHECK_R(kpnp_bind_from_row(g_bind, g_row, g_wire), KPNP_OK);
	TEST_CHECK(g_wire[0].v == 65535u);
}

TEST_LIST = {
	{"no_fields", no_fields},
	{"bytes_beyond_param", bytes_beyond_param},
	{"from_row_judge", from_row_judge},
	{"from_row_entity_not_judged", from_row_entity_not_judged},
	{"exact_and_scale", exact_and_scale},
	{"angle_members", angle_members},
	{"angle_values", angle_values},
	{"open_angle_wire_form", open_angle_wire_form},
	{"index_and_entity", index_and_entity},
	{"entity_members", entity_members},
	{"registered_range", registered_range},
	{"bytes_members", bytes_members},
	{"bytes_values", bytes_values},
	{"scaled_values", scaled_values},
	{"scaled_from_row", scaled_from_row},
	{"plain_values", plain_values},
	{"form1_members", form1_members},
	{"roundtrip_equal_scale", roundtrip_equal_scale},
	{"unheld_fields", unheld_fields},
	{"cannot_hold_leaves_arena", cannot_hold_leaves_arena},
	{"arena_budget", arena_budget},
	{"member_checks", member_checks},
	{"a2_classes", a2_classes},
	{NULL, NULL}};
