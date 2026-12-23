/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The fuzz target of the bindings (src/codec/kpnp_bind.h) on whole records: a record is read from the input as
   fuzz_record.c reads it (fuzz_record_input.h gives the input), with the classes of RFC Appendix A.2.

   A record that is read is bound to a row of the game: A.2's classes 1 and 6 to the entity state, 2 to the player
   state, 3 to the sound event and 4 to the movement command (tests/api/game_shapes.h), and class 5 to a row of its
   own. The binding of each class is compiled once, every field bound by its name. Then, for a record that is
   read:
     - the wire row is put into the game's row (kpnp_bind_to_row): it is held (KPNP_OK) exactly when every integer
       member holds its field's value, and otherwise KPNP_E_CANNOT_HOLD; a held row has each member as the member's C
       type reads it (an integer as the number, an angle as its low bits, a float as the number divided by the
       field's divisor to a float's precision, a form 1 value as its bits, a form 2 value as a length and bytes);
     - the row is read back (kpnp_bind_from_row): KPNP_E_RANGE exactly when a form 1 member is not a finite number,
       a float member holds a number the 64 bits of the wire cannot, or a float member holds a value of a field with
       a registered range that, cut toward zero, lies outside it (the judge refuses what no client could be sent),
       else KPNP_OK, and each value is the one the record gave (an angle: modulo its turn, within a unit; a number
       in a float: the same when it is below 2^24 and the divisor is a power of two, else to a float's precision,
       within a unit when the divisor is not);
     - the record written again from the row it gave (its own start, its own head) is accepted (KPNP_OK), and
       written it reads as the same record with the same values.
   The oracles read the members with the C types themselves, not with the library's helpers. The same entry point is
   linked into the libFuzzer binary fuzz_bind_rec (clang-fuzz) and into the smoke test every preset runs
   (fuzz_smoke_main.c). */

#include <stdalign.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define FUZZ_TARGET "fuzz_bind_rec"
#include "../tests/api/game_shapes.h"
#include "base/kpnp_count.h"
#include "codec/kpnp_bind.h"
#include "codec/kpnp_layout.h"
#include "codec/kpnp_record.h"
#include "fuzz_bind_ct.h"
#include "fuzz_check.h"
#include "kpnp/codec/record.h"
#include "kpnp_test_a2.h"
#include "kpnp_test_arena.h"
#include "kpnp_test_row.h"
#include "fuzz_record_input.h"

#define OUT_BYTES 1024u
#define ROW_MAX 1024u
#define FILL 0xA5u
#define BIND_ARENA_BYTES 32768u
#define FLOAT_RELATIVE 0x1p-21 /* what a float keeps of a number, with room for two roundings */
#define ANGLE_TURN 360.0
#define TWO_POW_24 16777216.0
#define TWO_POW_63 9223372036854775808.0
#define TWO_POW_64 18446744073709551616.0
#define FLOAT_EXPONENT_ALL_ONES 0xFFu
#define FLOAT_MANTISSA_BITS 23u

/* ---- the rows of the game ---- */

typedef struct hello_row {
	uint32_t version;
	gs_bytes data;
} hello_row;

/* One member of a game row, by the name of the field it holds: what the lists of game_shapes.h say. */
typedef struct gs_member {
	const char *name;
	uint32_t ctype;
	uint64_t scale;
	size_t offset;
	size_t capacity;
	size_t count;
} gs_member;

#define GS_MEMBER(row, name, ct, T, off, count, stride, cap, sc, form, enc, param, flags) \
	{name, ct, sc, off, cap, count},

static const gs_member entity_members[] = {GS_ENTITY(GS_MEMBER)};
static const gs_member player_members[] = {GS_PLAYER(GS_MEMBER)};
static const gs_member sound_members[] = {GS_SOUND(GS_MEMBER)};
static const gs_member usercmd_members[] = {GS_USERCMD(GS_MEMBER)};
static const gs_member hello_members[] = {
	{"MYMOD_version", KPNP_CT_U32, 0u, offsetof(hello_row, version), 0u, 1u},
	{"MYMOD_data", KPNP_CT_BYTES, 0u, offsetof(hello_row, data), GS_BYTES_CAP, 1u}};

typedef struct row_shape {
	const gs_member *members;
	size_t count;
	size_t row_size;
} row_shape;

#define ROW_SHAPE(m, row) {m, COUNT_OF(m), sizeof(row)}

/* Indexed by the class number; class 0 is unused. */
static const row_shape g_shapes[KPNP_A2_CLASSES + 1u] = {
	{NULL, 0u, 0u},
	ROW_SHAPE(entity_members, gs_entity),
	ROW_SHAPE(player_members, gs_player),
	ROW_SHAPE(sound_members, gs_sound),
	ROW_SHAPE(usercmd_members, gs_usercmd),
	ROW_SHAPE(hello_members, hello_row),
	ROW_SHAPE(entity_members, gs_entity)};

_Static_assert(sizeof(gs_player) <= ROW_MAX && sizeof(gs_entity) <= ROW_MAX, "a game row fits the buffer");
_Static_assert(offsetof(gs_bytes, data) == sizeof(uint32_t), "a BYTES member is a length and then its bytes");

/* ---- the context ---- */

typedef struct state {
	bool ready;
	kpnp_a2 a2;
	kpnp_arena class_arena;
	uint8_t class_block[KPNP_A2_ARENA_BYTES];
	rec_env env;
	kpnp_arena arena;
	uint8_t block[BIND_ARENA_BYTES];
	const kpnp_binding *bind[KPNP_A2_CLASSES + 1u];
} state;

static state g_st;

/* The member of the row of class number n that holds the field called name. */
static const gs_member *member_named(uint32_t n, const kpnp_name *name)
{
	const row_shape *shape = &g_shapes[n];
	size_t j;

	for (j = 0u; j < shape->count; j++) {
		const gs_member *m = &shape->members[j];

		if (m->count == 1u && strlen(m->name) == name->len && memcmp(m->name, name->text, name->len) == 0) {
			return m;
		}
	}
	CHECK(false);
	return NULL;
}

/* The binding of class number n: each field of the class bound to the member of its name. */
static void compile_class(state *st, uint32_t n)
{
	const kpnp_class *cls = st->a2.cls[n];
	kpnp_bind_elem elems[KPNP_A2_MAX_FIELDS];
	kpnp_bind_src src;
	size_t i;

	CHECK(cls->field_count <= KPNP_A2_MAX_FIELDS);
	for (i = 0u; i < cls->field_count; i++) {
		const kpnp_name *name = &kpnp_class_lfield(cls, i)->name;
		const gs_member *m = member_named(n, name);

		memset(&elems[i], 0, sizeof elems[i]);
		elems[i].ctype = m->ctype;
		elems[i].scale = m->scale;
		elems[i].offset = m->offset;
		elems[i].capacity = m->capacity;
		elems[i].name = *name;
	}
	memset(&src, 0, sizeof src);
	src.elems = elems;
	src.count = cls->field_count;
	src.row_size = g_shapes[n].row_size;
	src.max_entities = REC_LARGE_LIMIT;
	src.client = true;
	CHECK(kpnp_bind_compile(cls, &src, &st->arena, &st->bind[n]) == KPNP_OK);
}

static void ready(void)
{
	state *st = &g_st;
	uint32_t n;

	if (st->ready) {
		return;
	}
	CHECK(arena_start(&st->class_arena, st->class_block, sizeof st->class_block) == KPNP_OK);
	kpnp_a2_init(&st->a2);
	CHECK(kpnp_a2_compile(&st->a2, &st->class_arena) == KPNP_OK);
	rec_env_init(&st->env, &st->a2);
	CHECK(arena_start(&st->arena, st->block, sizeof st->block) == KPNP_OK);
	for (n = 1u; n <= KPNP_A2_CLASSES; n++) {
		compile_class(st, n);
	}
	st->ready = true;
}

/* ---- the oracles ---- */

typedef struct field_view {
	const kpnp_lfield *f;
	const gs_member *m;
} field_view;

static bool is_float(uint32_t ct)
{
	return ct == KPNP_CT_F32 || ct == KPNP_CT_F32_DEG;
}

static bool is_angle(const field_view *v)
{
	return v->f->form == 0u && v->f->enc == 3u;
}

static double dabs(double x)
{
	return x < 0.0 ? -x : x;
}

static double wire_real(const field_view *v, uint64_t w)
{
	return wire_is_signed(v->f) ? (double)(int64_t)w : (double)w;
}

static bool divisor_power_of_two(const field_view *v)
{
	uint64_t d = kpnp_lfield_divisor(v->f);

	return (d & (d - 1u)) == 0u;
}

/* A form 0 wire value as the real number a float member holds: in the units of the field, an angle in degrees. */
static double real_of(const field_view *v, uint64_t w)
{
	if (is_angle(v)) {
		return (double)(w & low_bits((unsigned)v->f->param)) * ANGLE_TURN /
		       ((double)low_bits((unsigned)v->f->param) + 1.0);
	}
	return wire_real(v, w) / (double)kpnp_lfield_divisor(v->f);
}

/* Whether the member holds the wire value: an integer member what its C type holds (an angle always), bytes what
   their room holds. */
static bool value_held(const field_view *v, const kpnp_wval *w)
{
	const gs_member *m = v->m;

	if (m->ctype == KPNP_CT_BYTES) {
		return w->bytes.n <= m->capacity;
	}
	if (!ct_is_int(m->ctype) || v->f->form != 0u || is_angle(v)) {
		return true;
	}
	return wire_fits(v->f, m->ctype, w->v);
}

static void check_float_member(const field_view *v, const uint8_t *p, uint64_t w)
{
	float held;
	double want = real_of(v, w);
	double diff;

	memcpy(&held, p, sizeof held);
	diff = dabs((double)held - want);
	if (is_angle(v)) {
		/* the same angle, or a turn away */
		CHECK(diff <= ANGLE_TURN * 0x1p-20 || dabs(diff - ANGLE_TURN) <= ANGLE_TURN * 0x1p-20);
	} else {
		CHECK(diff <= dabs(want) * FLOAT_RELATIVE);
	}
}

static void check_angle_member(const field_view *v, const uint8_t *p, uint64_t w)
{
	unsigned bits = (unsigned)v->m->scale;
	uint64_t low = w & low_bits(bits);

	CHECK(bits == v->f->param);
	if (ct_signed(v->m->ctype) && ((low >> (bits - 1u)) & 1u) != 0u) {
		low |= ~low_bits(bits);
	}
	CHECK(member_read(p, v->m->ctype) == low);
}

/* The member read as its C type, against the wire value w. */
static void check_member(const field_view *v, const uint8_t *row, const kpnp_wval *w)
{
	const uint8_t *p = row + v->m->offset;

	if (v->m->ctype == KPNP_CT_BYTES) {
		uint32_t len;

		memcpy(&len, p, sizeof len);
		CHECK(len == w->bytes.n);
		CHECK(len == 0u || memcmp(p + sizeof len, w->bytes.p, len) == 0);
	} else if (v->f->form == 1u) {
		uint32_t bits;

		memcpy(&bits, p, sizeof bits);
		CHECK(bits == (uint32_t)w->v);
	} else if (is_float(v->m->ctype)) {
		check_float_member(v, p, w->v);
	} else if (is_angle(v)) {
		check_angle_member(v, p, w->v);
	} else {
		CHECK(member_read(p, v->m->ctype) == w->v);
	}
}

/* A number in a float member, read back: the same when it is below 2^24 and the divisor is a power of two (the float
   holds it whole), else to a float's precision, and within a unit when the divisor is not a power of two. */
static void check_float_value(const field_view *v, const kpnp_wval *was, const kpnp_wval *now)
{
	double a = wire_real(v, was->v);
	double b = wire_real(v, now->v);

	if (divisor_power_of_two(v)) {
		CHECK(dabs(a) < TWO_POW_24 ? a == b : dabs(a - b) <= dabs(a) * FLOAT_RELATIVE);
	} else {
		CHECK(dabs(a - b) <= dabs(a) * FLOAT_RELATIVE + 1.0);
	}
}

/* The value read back from the row is the one the record gave (to a float's precision in a float member). */
static void check_value(const field_view *v, const kpnp_wval *was, const kpnp_wval *now)
{
	const kpnp_lfield *f = v->f;

	if (f->form == 2u) {
		CHECK(kpnp_span_eq(was->bytes, now->bytes) && now->v == 0u);
	} else if (f->form == 1u || !is_float(v->m->ctype)) {
		uint64_t mask = is_angle(v) ? low_bits((unsigned)f->param) : UINT64_MAX;

		CHECK((was->v & mask) == (now->v & mask));
	} else if (is_angle(v)) {
		uint64_t mask = low_bits((unsigned)f->param);
		uint64_t d = (now->v - was->v) & mask;

		CHECK(d <= 1u || mask + 1u - d <= 1u);
	} else {
		check_float_value(v, was, now);
	}
}

/* Whether the whole number n (a form 1 value: the number itself) lies outside the field's registered range, min * d
   to max * d. */
static bool outside_range(const field_view *v, double n)
{
	const kpnp_lfield *f = v->f;
	double d = f->form == 0u ? (double)kpnp_lfield_divisor(f) : 1.0;

	if (!kpnp_lfield_ranged(f)) {
		return false;
	}
	return (f->reg->has_min != 0u && n < (double)f->reg->min * d) ||
	       (f->reg->has_max != 0u && n > (double)f->reg->max * d);
}

/* n cut toward zero, for n that the 64 bits of the wire hold. */
static double cut(double n)
{
	return n >= 0.0 ? (double)(uint64_t)n : -(double)(uint64_t)(-n);
}

/* Whether reading the member back is refused: a form 1 value that is not finite (the exponent all ones), a number
   in a float that the signed or unsigned 64 bits of the wire cannot hold, and a value a float member holds that
   lies outside its field's registered range (form 0: the number times the divisor, cut toward zero). */
static bool read_back_refused(const field_view *v, const uint8_t *row)
{
	const uint8_t *p = row + v->m->offset;
	float x;
	uint32_t bits;
	double n;

	if (v->f->form == 1u) {
		memcpy(&bits, p, sizeof bits);
		memcpy(&x, p, sizeof x);
		return ((bits >> FLOAT_MANTISSA_BITS) & FLOAT_EXPONENT_ALL_ONES) == FLOAT_EXPONENT_ALL_ONES ||
		       outside_range(v, (double)x);
	}
	if (v->f->form != 0u || !is_float(v->m->ctype) || is_angle(v)) {
		return false;
	}
	memcpy(&x, p, sizeof x);
	n = (double)x * (double)kpnp_lfield_divisor(v->f);
	if (wire_is_signed(v->f) ? n >= TWO_POW_63 || n < -TWO_POW_63 : n < -0.5 || n >= TWO_POW_64) {
		return true;
	}
	return outside_range(v, cut(n));
}

/* The record written from the row the game's row gave and read again: the same record, and each value the same. */
static void check_rewrite(const shape_pick *p, uint32_t prev, const kpnp_record *rec, const kpnp_class *cls,
                          const kpnp_wval *was, const kpnp_wval *back, const field_view *views)
{
	uint8_t out[OUT_BYTES];
	kpnp_record rec2;
	kpnp_wval row2[KPNP_CLASS_MAX_FIELDS];
	const kpnp_wval *start;
	kpnp_result res;
	size_t len;
	size_t used;
	size_t i;

	CHECK(kpnp_rec_start_row(&g_st.env.ctx, rec, g_st.env.command, &start) == KPNP_OK);
	res = kpnp_record_write(rec, cls, start, back, kpnp_mspan_of(out, sizeof out), &len);
	CHECK(res == KPNP_OK); /* a value outside a registered range was refused when it was read back */
	CHECK(rec_read(&g_st.env, p, prev, kpnp_span_of(out, len), &rec2, row2, &used) == KPNP_OK && used == len);
	CHECK(rec_same(rec, &rec2));
	for (i = 0u; i < cls->field_count; i++) {
		check_value(&views[i], &was[i], &row2[i]);
	}
}

/* A record that was read, through its class's binding. */
static void check_record(const shape_pick *p, uint32_t prev, const kpnp_record *rec, const kpnp_wval *wire)
{
	const uint32_t n = rec->class_id.v;
	const kpnp_class *cls = n >= 1u && n <= KPNP_A2_CLASSES ? g_st.a2.cls[n] : NULL;
	alignas(uint64_t) uint8_t row[ROW_MAX];
	kpnp_wval back[KPNP_CLASS_MAX_FIELDS];
	field_view views[KPNP_A2_MAX_FIELDS];
	kpnp_result res;
	bool held = true;
	bool refused = false;
	size_t i;

	CHECK(cls != NULL);
	for (i = 0u; i < cls->field_count; i++) {
		views[i].f = kpnp_class_lfield(cls, i);
		views[i].m = member_named(n, &views[i].f->name);
		held = held && value_held(&views[i], &wire[i]);
	}
	memset(row, FILL, sizeof row);
	res = kpnp_bind_to_row(g_st.bind[n], wire, row);
	CHECK(res == (held ? KPNP_OK : KPNP_E_CANNOT_HOLD));
	if (res != KPNP_OK) {
		return;
	}
	for (i = 0u; i < cls->field_count; i++) {
		check_member(&views[i], row, &wire[i]);
		refused = refused || read_back_refused(&views[i], row);
	}
	memset(back, 0, sizeof back);
	res = kpnp_bind_from_row(g_st.bind[n], row, back);
	CHECK(res == (refused ? KPNP_E_RANGE : KPNP_OK));
	if (refused) {
		return;
	}
	for (i = 0u; i < cls->field_count; i++) {
		check_value(&views[i], &wire[i], &back[i]);
	}
	check_rewrite(p, prev, rec, cls, wire, back, views);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	shape_pick p;
	kpnp_record rec;
	kpnp_wval row[KPNP_CLASS_MAX_FIELDS];
	kpnp_result res;
	size_t used;
	uint32_t prev;

	if (size < REC_MIN_INPUT || size > REC_MAX_INPUT) {
		return 0;
	}
	ready();
	p = pick_shape(data[0]);
	rec_hold_base(&g_st.a2, p.base_held);
	g_st.env.ctx.max_entities = (data[1] & 0x80u) != 0u ? REC_SMALL_LIMIT : REC_LARGE_LIMIT;
	prev = data[1] & 15u;
	res = rec_read(&g_st.env, &p, prev, kpnp_span_of(data + 2, size - 2u), &rec, row, &used);
	CHECK(res == KPNP_OK || res == KPNP_E_SHORT || res == KPNP_E_MALFORMED || res == KPNP_E_RANGE);
	if (res != KPNP_OK) {
		CHECK(used == 0u);
		return 0;
	}
	if (rec.class_id.v != 0u) {
		check_record(&p, prev, &rec, row);
	}
	return 0;
}
