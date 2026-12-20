/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.bind_float: float and degree members bound through kpnp_bind_compile (kpnp_bind.h), rows to wire and back
   (kpnp/kpnp.h, "Float members"; the conversions themselves are tested with kpnp_conv.h). A field is in degrees when
   it is an angle, not because its member is KPNP_CT_F32_DEG. Cases named open_* test a rule the RFC leaves open. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_count.h"
#include "base/kpnp_f32.h"
#include "base/kpnp_names.h"
#include "codec/kpnp_bind.h"
#include "kpnp_test_a2.h"
#include "kpnp_test_result.h"

#define ARENA_BYTES 65536u
#define ROW_BYTES 64u
#define FILL 0xA5u
#define FIELDS 6u

static uint8_t g_block[ARENA_BYTES];
static kpnp_arena g_arena;
static kpnp_a2 g_a2;
static kpnp_fielddef g_fields[FIELDS];
static const kpnp_class *g_cls;
static const kpnp_binding *g_bind;
static uint8_t g_row[ROW_BYTES];
static kpnp_wval g_wire[FIELDS];

/* The fields of the class, in order, and the offsets of their members in the row. */
enum { F_ORIGIN, F_VELOCITY, F_ANGLE16, F_ANGLE8, F_FORM1, F_OFFSET };
static const char *const g_names[FIELDS] = {"xo", "xv", "xa", "xb", "xf", "xz"};
static const size_t g_offset[FIELDS] = {1u, 5u, 9u, 13u, 17u, 21u};

static void field_def(size_t i, uint64_t form, uint64_t enc, uint64_t param)
{
	g_fields[i].size = (uint32_t)sizeof g_fields[i];
	g_fields[i].form = form;
	g_fields[i].enc = enc;
	g_fields[i].param = param;
	g_fields[i].flags = 0u;
	TEST_ASSERT(kpnp_name_from_cstr(g_names[i], &g_fields[i].name) == KPNP_OK);
}

/* Compiles the class and binds each field to a float member of ctype[i]. */
static kpnp_result bind_class(const uint32_t ctype[FIELDS], bool client, uint64_t kind, const char *cname, size_t n)
{
	kpnp_arena_config cfg;
	kpnp_classdef d;
	kpnp_bind_elem e[FIELDS];
	kpnp_bind_src src;
	size_t i;

	memset(&g_arena, 0, sizeof g_arena);
	g_arena.size = (uint32_t)sizeof g_arena;
	memset(&cfg, 0, sizeof cfg);
	cfg.size = (uint32_t)sizeof cfg;
	cfg.first = kpnp_mspan_of(g_block, sizeof g_block);
	TEST_ASSERT(kpnp_arena_init(&g_arena, &cfg) == KPNP_OK);
	memset(&d, 0, sizeof d);
	d.size = (uint32_t)sizeof d;
	d.id = kpnp_class_id_of(1u);
	d.kind = kind;
	d.fields = g_fields;
	d.field_count = n;
	TEST_ASSERT(kpnp_name_from_cstr(cname, &d.name) == KPNP_OK);
	TEST_ASSERT(kpnp_class_compile(&d, &g_a2.env, &g_arena, &g_cls) == KPNP_OK);
	memset(e, 0, sizeof e);
	for (i = 0u; i < n; i++) {
		e[i].ctype = ctype[i];
		e[i].offset = g_offset[i];
		TEST_ASSERT(kpnp_name_from_cstr(g_names[i], &e[i].name) == KPNP_OK);
	}
	memset(&src, 0, sizeof src);
	src.elems = e;
	src.count = n;
	src.row_size = ROW_BYTES;
	src.max_entities = 1000u;
	src.client = client;
	g_bind = NULL;
	return kpnp_bind_compile(g_cls, &src, &g_arena, &g_bind);
}

static kpnp_result bind_all(const uint32_t ctype[FIELDS], bool client)
{
	return bind_class(ctype, client, KPNP_KIND_ENTITY, "kp.entity", FIELDS);
}

/* Origin divisor 8, velocity enc 1 divisor 4, angles of 16 and 8 bits, a form 1 value, and one more real field
   (enc 2, divisor 2) that stands for a degree member of a real field. */
static void setup(const uint32_t ctype[FIELDS], bool client)
{
	kpnp_a2_init(&g_a2);
	memset(g_fields, 0, sizeof g_fields);
	memset(g_row, FILL, sizeof g_row);
	memset(g_wire, 0, sizeof g_wire);
	field_def(F_ORIGIN, 0u, 0u, 8u);
	field_def(F_VELOCITY, 0u, 1u, 4u);
	field_def(F_ANGLE16, 0u, 3u, 16u);
	field_def(F_ANGLE8, 0u, 3u, 8u);
	field_def(F_FORM1, 1u, 0u, 0u);
	field_def(F_OFFSET, 0u, 2u, 2u);
	TEST_ASSERT(bind_all(ctype, client) == KPNP_OK);
}

static float member(size_t i)
{
	float x;

	memcpy(&x, g_row + g_offset[i], sizeof x);
	return x;
}

static void set_member(size_t i, float x)
{
	memcpy(g_row + g_offset[i], &x, sizeof x);
}

static void set_members(float a, float b, float c, float d, float e, float f)
{
	set_member(F_ORIGIN, a);
	set_member(F_VELOCITY, b);
	set_member(F_ANGLE16, c);
	set_member(F_ANGLE8, d);
	set_member(F_FORM1, e);
	set_member(F_OFFSET, f);
}

static const uint32_t k_plain[FIELDS] = {KPNP_CT_F32, KPNP_CT_F32, KPNP_CT_F32_DEG,
                                         KPNP_CT_F32_DEG, KPNP_CT_F32, KPNP_CT_F32};
/* The real fields in degree members: held as they are, as in float members. */
static const uint32_t k_deg[FIELDS] = {KPNP_CT_F32_DEG, KPNP_CT_F32_DEG, KPNP_CT_F32_DEG,
                                       KPNP_CT_F32_DEG, KPNP_CT_F32_DEG, KPNP_CT_F32_DEG};

static void check_members(float a, float b, float c, float d, float e, float f)
{
	TEST_CHECK(kpnp_f32_bits(member(F_ORIGIN)) == kpnp_f32_bits(a));
	TEST_CHECK(kpnp_f32_bits(member(F_VELOCITY)) == kpnp_f32_bits(b));
	TEST_CHECK(kpnp_f32_bits(member(F_ANGLE16)) == kpnp_f32_bits(c));
	TEST_CHECK(kpnp_f32_bits(member(F_ANGLE8)) == kpnp_f32_bits(d));
	TEST_CHECK(kpnp_f32_bits(member(F_FORM1)) == kpnp_f32_bits(e));
	TEST_CHECK(kpnp_f32_bits(member(F_OFFSET)) == kpnp_f32_bits(f));
}

static void set_wire(uint64_t o, uint64_t v, uint64_t a16, uint64_t a8, uint64_t f1, uint64_t z)
{
	const uint64_t values[FIELDS] = {o, v, a16, a8, f1, z};
	size_t i;

	for (i = 0u; i < FIELDS; i++) {
		g_wire[i].v = values[i];
		g_wire[i].bytes = kpnp_span_of(NULL, 0u);
	}
}

/* A client: wire values to float and degree members. */
static void wire_to_row(void)
{
	setup(k_plain, true);
	set_wire(12u, (uint64_t)-21, 16384u, 192u, 0x40490FDBu, (uint64_t)-3);
	TEST_ASSERT(kpnp_bind_to_row(g_bind, g_wire, g_row) == KPNP_OK);
	check_members(1.5f, -5.25f, 90.0f, 270.0f, kpnp_f32_from_bits(0x40490FDBu), -1.5f);
	TEST_CHECK(g_row[0] == FILL && g_row[ROW_BYTES - 1u] == FILL);
	set_wire(0u, 0u, 0u, 0u, 0x80000000u, 0u);
	TEST_ASSERT(kpnp_bind_to_row(g_bind, g_wire, g_row) == KPNP_OK);
	check_members(0.0f, 0.0f, 0.0f, 0.0f, -0.0f, 0.0f);
}

/* A degree member holds a real field as it is, with no 360 / 2^bits scaling. */
static void real_field_in_degree_member(void)
{
	setup(k_deg, true);
	set_wire(12u, (uint64_t)-21, 16384u, 192u, 0x3F800000u, 10u);
	TEST_ASSERT(kpnp_bind_to_row(g_bind, g_wire, g_row) == KPNP_OK);
	check_members(1.5f, -5.25f, 90.0f, 270.0f, 1.0f, 5.0f);
	set_members(1.5f, -5.25f, 90.0f, 270.0f, 1.0f, 5.0f);
	TEST_ASSERT(kpnp_bind_from_row(g_bind, g_row, g_wire) == KPNP_OK);
	TEST_CHECK(g_wire[F_ORIGIN].v == 12u && g_wire[F_VELOCITY].v == (uint64_t)-21 && g_wire[F_ANGLE16].v == 16384u &&
	           g_wire[F_ANGLE8].v == 192u && g_wire[F_FORM1].v == 0x3F800000u && g_wire[F_OFFSET].v == 10u);
}

/* A server: float and degree members to wire values. */
static void row_to_wire(void)
{
	setup(k_plain, false);
	set_members(1.5f, -5.25f, 90.0f, -90.0f, 1.0f, -1.5f);
	TEST_ASSERT(kpnp_bind_from_row(g_bind, g_row, g_wire) == KPNP_OK);
	TEST_CHECK(g_wire[F_ORIGIN].v == 12u);
	TEST_CHECK(g_wire[F_VELOCITY].v == (uint64_t)-21);
	TEST_CHECK(g_wire[F_ANGLE16].v == 16384u);
	TEST_CHECK(g_wire[F_ANGLE8].v == 192u);
	TEST_CHECK(g_wire[F_FORM1].v == 0x3F800000u);
	TEST_CHECK(g_wire[F_OFFSET].v == (uint64_t)-3);
}

/* The rounding from float to fixed point is cut toward zero: the library's rule, which the RFC does not state. */
static void open_float_member_truncates(void)
{
	setup(k_plain, false);
	set_members(0.99f, -0.99f, 359.0f, -0.5f, 0.0f, -1.99f);
	TEST_ASSERT(kpnp_bind_from_row(g_bind, g_row, g_wire) == KPNP_OK);
	TEST_CHECK(g_wire[F_ORIGIN].v == 7u);
	TEST_CHECK(g_wire[F_VELOCITY].v == (uint64_t)-3);
	TEST_CHECK(g_wire[F_ANGLE16].v == 65353u);
	TEST_CHECK(g_wire[F_ANGLE8].v == 0u);
	TEST_CHECK(g_wire[F_OFFSET].v == (uint64_t)-3);
}

/* A value a member gives that is not finite, or that its field cannot hold, is KPNP_E_RANGE. */
static void from_row_refusals(void)
{
	const float bad[] = {kpnp_f32_from_bits(0x7FC00000u), kpnp_f32_from_bits(0x7F800000u),
	                     kpnp_f32_from_bits(0xFF800000u)};
	size_t i;
	size_t f;

	setup(k_plain, false);
	for (i = 0u; i < COUNT_OF(bad); i++) {
		for (f = 0u; f < FIELDS; f++) {
			set_members(0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
			set_member(f, bad[i]);
			TEST_CHECK(kpnp_bind_from_row(g_bind, g_row, g_wire) == KPNP_E_RANGE);
			TEST_MSG("field %u, value %u", (unsigned)f, (unsigned)i);
		}
	}
	set_members(-1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f); /* encoding 0 holds no negative number */
	TEST_CHECK(kpnp_bind_from_row(g_bind, g_row, g_wire) == KPNP_E_RANGE);
	set_members(0x1p62f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f); /* times 8: 2^65 */
	TEST_CHECK(kpnp_bind_from_row(g_bind, g_row, g_wire) == KPNP_E_RANGE);
	set_members(0.0f, 0x1p61f, 0.0f, 0.0f, 0.0f, 0.0f); /* times 4: 2^63 */
	TEST_CHECK(kpnp_bind_from_row(g_bind, g_row, g_wire) == KPNP_E_RANGE);
	set_members(-0.05f, -0.0f, -0.0f, -0.0f, -0.0f, -0.0f);
	TEST_CHECK(kpnp_bind_from_row(g_bind, g_row, g_wire) == KPNP_OK);
	TEST_CHECK(g_wire[F_ORIGIN].v == 0u && g_wire[F_FORM1].v == 0x80000000u);
}

/* Values on the steps of the fields go to a float member and back unchanged. */
static void round_trip(void)
{
	const uint64_t origin[] = {0u, 1u, 7u, 8u, 1000u, 16777216u};
	const uint64_t angle[] = {0u, 1u, 100u, 16384u, 4095u};
	kpnp_wval back[FIELDS];
	size_t i;
	size_t f;

	setup(k_plain, true);
	for (i = 0u; i < COUNT_OF(origin); i++) {
		set_wire(origin[i], (uint64_t)0 - origin[i], angle[i % COUNT_OF(angle)], angle[i % COUNT_OF(angle)] & 0xFFu, 0x3F000000u + (uint32_t)i,
		         (uint64_t)0 - origin[i]);
		TEST_ASSERT(kpnp_bind_to_row(g_bind, g_wire, g_row) == KPNP_OK);
		memset(back, 0, sizeof back);
		TEST_ASSERT(kpnp_bind_from_row(g_bind, g_row, back) == KPNP_OK);
		for (f = 0u; f < FIELDS; f++) {
			TEST_CHECK(back[f].v == g_wire[f].v);
			TEST_MSG("case %u field %u: %llu, wire %llu", (unsigned)i, (unsigned)f, (unsigned long long)back[f].v,
			         (unsigned long long)g_wire[f].v);
		}
	}
}

/* The judgement of float members: an angle needs a degree member; an exact field holds no float. */
static void verdicts(void)
{
	uint32_t ct[FIELDS];

	memcpy(ct, k_plain, sizeof ct);
	ct[F_ANGLE16] = KPNP_CT_F32;
	setup(k_plain, true);
	TEST_CHECK(bind_all(ct, true) == KPNP_E_CANNOT_HOLD);
	ct[F_ANGLE16] = KPNP_CT_F32_DEG;
	TEST_CHECK(bind_all(ct, true) == KPNP_OK);
	/* a field of an input class is exact: the movement code reads it unchanged, so no float member holds it */
	field_def(0u, 0u, 1u, 8u);
	TEST_CHECK(bind_class(k_plain, true, KPNP_KIND_INPUT, "kp.usercmd", 1u) == KPNP_E_CANNOT_HOLD);
	TEST_CHECK(bind_class(k_deg, true, KPNP_KIND_INPUT, "kp.usercmd", 1u) == KPNP_E_CANNOT_HOLD);
}

TEST_LIST = {
	{"wire_to_row", wire_to_row},
	{"real_field_in_degree_member", real_field_in_degree_member},
	{"row_to_wire", row_to_wire},
	{"open_float_member_truncates", open_float_member_truncates},
	{"from_row_refusals", from_row_refusals},
	{"round_trip", round_trip},
	{"verdicts", verdicts},
	{NULL, NULL}
};
