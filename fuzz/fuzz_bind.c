/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The fuzz target of the bindings (src/codec/kpnp_bind.h) over the classes of RFC Appendix A.2 (tests/support/
   kpnp_test_a2.h). The input is

     class | field 0 ... field n-1

   where class (the first byte) picks one of A.2's six classes, and each field of it takes
     sel, shift, len, 8 value bytes, then the bytes of a form 2 value and of a corrupted row
   from the rest of the input (zero when it is short). For each field of the class a binding of that one field is
   compiled against a member the bytes choose, a wire value is put into the member and the member is read back:
     - what the compile may give is KPNP_OK or KPNP_E_CANNOT_HOLD, a put KPNP_OK or KPNP_E_CANNOT_HOLD (never a
       truncated value), a read back KPNP_OK or KPNP_E_RANGE, and the same again when repeated; a put and a read
       touch no byte of the row outside the member;
     - a member the bytes choose at the scale the field is declared at (a plain integer, an angle of its bits, an
       index, a form 1 value in a float, a form 2 value in room for it) is held, unless the field has a registered
       range the member does not hold (or an entity number the member cannot count to), and then the value is held
       exactly when it fits the member, the member has it as the member's own C type reads it, and the wire value
       read back is the one put in (an angle: modulo 2^bits, a form 1 value only when it is a finite number, a form 2
       value byte for byte), or KPNP_E_RANGE for a value no client could be sent: an index at or beyond its table's
       entries, or a value outside its registered range;
     - a row whose BYTES length is above the field's greatest length is refused when read (KPNP_E_RANGE), and one
       at it is not.
   The oracles read the member with the C types themselves, not with the library's helpers. A broken rule aborts,
   which the fuzzer reports as a crash. The same entry point is linked into the libFuzzer binary fuzz_bind (clang-fuzz)
   and into the smoke test every preset runs (fuzz_smoke_main.c). */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FUZZ_TARGET "fuzz_bind"
#include "base/kpnp_count.h"
#include "base/kpnp_f32.h"
#include "base/kpnp_names.h"
#include "codec/kpnp_bind.h"
#include "codec/kpnp_layout.h"
#include "fuzz_bind_ct.h"
#include "fuzz_check.h"
#include "kpnp_test_a2.h"
#include "kpnp_test_arena.h"

#define MAX_INPUT 4096u
#define ROW_BYTES 256u
#define OFFSET 8u        /* a member needs no alignment */
#define FILL 0xA5u
#define MAX_ENTITIES 1000u
#define BYTES_MAX 120u
#define SHIFT_MASK 63u
#define SCALE_EQUAL_MASK 3u /* a selector whose low bits are 0 picks a member at random */
#define BINDING_ARENA_BYTES 8192u

/* The integer members, in the order a selector picks them. */
static const uint32_t g_ints[] = {KPNP_CT_I8,  KPNP_CT_U8,  KPNP_CT_I16, KPNP_CT_U16,
                                  KPNP_CT_I32, KPNP_CT_U32, KPNP_CT_I64, KPNP_CT_U64};
static const uint64_t g_scales[] = {0u, 1u, 2u, 3u, 8u, 16u, 255u, 256u, UINT64_C(1) << 32, UINT64_MAX};

static bool g_ready;
static kpnp_a2 g_a2;
static uint8_t g_class_block[KPNP_A2_ARENA_BYTES];
static uint8_t g_bind_block[BINDING_ARENA_BYTES];
static kpnp_arena g_class_arena;
static kpnp_arena g_bind_arena;

/* The input, read in order; zero beyond its end. */
typedef struct input {
	const uint8_t *p;
	size_t n;
	size_t at;
} input;

static uint8_t take_u8(input *in)
{
	return in->at < in->n ? in->p[in->at++] : 0u;
}

static uint64_t take_u64(input *in)
{
	uint64_t v = 0u;
	unsigned i;

	for (i = 0u; i < 8u; i++) {
		v |= (uint64_t)take_u8(in) << (8u * i);
	}
	return v;
}

static void ready(void)
{
	if (g_ready) {
		return;
	}
	CHECK(arena_start(&g_class_arena, g_class_block, sizeof g_class_block) == KPNP_OK);
	kpnp_a2_init(&g_a2);
	CHECK(kpnp_a2_compile(&g_a2, &g_class_arena) == KPNP_OK);
	g_ready = true;
}

/* ---- the member a selector picks ---- */

typedef struct member {
	uint32_t ctype;
	uint64_t scale;
	size_t capacity;
	bool faithful; /* the scale the field is declared at: the oracles of the header comment apply */
} member;

static uint64_t angle_bits(const kpnp_lfield *f)
{
	return f->param;
}

/* The member at the scale the field is declared at, of the type the selector picks. */
static member faithful_member(const kpnp_lfield *f, uint8_t sel)
{
	member m;
	uint32_t pick = g_ints[(sel >> 2) % COUNT_OF(g_ints)];

	memset(&m, 0, sizeof m);
	m.faithful = true;
	m.ctype = pick;
	if (f->form == 2u) {
		m.ctype = KPNP_CT_BYTES;
		m.capacity = f->param + (sel >> 2) % 3u > 1u ? (size_t)(f->param + (sel >> 2) % 3u - 1u) : 1u;
	} else if (f->form == 1u) {
		m.ctype = (sel & 4u) != 0u ? KPNP_CT_F32 : KPNP_CT_F32_DEG;
	} else if (f->enc == 3u) {
		m.scale = angle_bits(f);
		m.faithful = m.scale <= ct_bits(pick);
	} else if (f->enc <= 2u) {
		m.scale = kpnp_lfield_divisor(f);
		if (m.scale == 1u && (sel & 0x40u) == 0u) {
			m.scale = 0u;
		}
	}
	return m;
}

/* Any member the field can be bound to without a float conversion: a float only for form 1. */
static member random_member(const kpnp_lfield *f, uint8_t sel)
{
	member m;
	uint32_t ct = 1u + sel % KPNP_CT_BYTES;

	memset(&m, 0, sizeof m);
	if (f->form != 1u && (ct == KPNP_CT_F32 || ct == KPNP_CT_F32_DEG)) {
		ct -= 4u;
	}
	m.ctype = ct;
	if (ct_is_int(ct)) {
		m.scale = g_scales[(sel >> 4) % COUNT_OF(g_scales)];
	}
	if (ct == KPNP_CT_BYTES) {
		m.capacity = 1u + (size_t)(sel >> 3) % (BYTES_MAX / 2u);
	}
	return m;
}

static member pick_member(const kpnp_lfield *f, uint8_t sel)
{
	return (sel & SCALE_EQUAL_MASK) != 0u ? faithful_member(f, sel) : random_member(f, sel);
}

/* ---- the binding of one field ---- */

typedef struct case_ctx {
	const kpnp_class *cls;
	const kpnp_lfield *f;
	size_t index;
	member m;
	const kpnp_binding *b;
	uint8_t row[ROW_BYTES];
	kpnp_wval wire[KPNP_A2_MAX_FIELDS];
} case_ctx;

/* The registered range of the field, at the member's scale, held by the member: min * s and max * s, with no
   product past 64 bits taken for a number the member could hold. */
static bool range_held(const kpnp_lfield *f, const member *m)
{
	uint64_t s = m->scale != 0u ? m->scale : 1u;
	int32_t bounds[2];
	bool has[2];
	size_t i;

	bounds[0] = f->reg->min;
	bounds[1] = f->reg->max;
	has[0] = f->reg->has_min != 0u;
	has[1] = f->reg->has_max != 0u;
	for (i = 0u; i < 2u; i++) {
		uint64_t mag = bounds[i] < 0 ? (uint64_t)0 - (uint64_t)(int64_t)bounds[i] : (uint64_t)bounds[i];

		if (!has[i] || mag == 0u) {
			continue;
		}
		if (mag > UINT64_MAX / s || !member_holds(m->ctype, bounds[i] < 0, mag * s)) {
			return false;
		}
	}
	return true;
}

/* What the compile of a member at the declared scale gives: the verdict the header comment states. */
static kpnp_result expected_verdict(const case_ctx *c)
{
	const kpnp_lfield *f = c->f;

	if (f->form == 2u) {
		return c->m.capacity >= f->param ? KPNP_OK : KPNP_E_CANNOT_HOLD;
	}
	if (f->form == 1u) {
		return KPNP_OK;
	}
	if (f->enc == 5u) {
		return member_holds(c->m.ctype, false, MAX_ENTITIES - 1u) ? KPNP_OK : KPNP_E_CANNOT_HOLD;
	}
	if (f->enc <= 2u && kpnp_lfield_ranged(f) && !range_held(f, &c->m)) {
		return KPNP_E_CANNOT_HOLD;
	}
	return KPNP_OK;
}

static kpnp_result compile_member(case_ctx *c)
{
	kpnp_bind_elem e;
	kpnp_bind_src src;

	memset(&e, 0, sizeof e);
	e.ctype = c->m.ctype;
	e.scale = c->m.scale;
	e.offset = OFFSET;
	e.capacity = c->m.capacity;
	e.name = c->f->name;
	memset(&src, 0, sizeof src);
	src.elems = &e;
	src.count = 1u;
	src.row_size = ROW_BYTES;
	src.max_entities = MAX_ENTITIES;
	src.client = true;
	CHECK(arena_start(&g_bind_arena, g_bind_block, sizeof g_bind_block) == KPNP_OK);
	c->b = NULL;
	return kpnp_bind_compile(c->cls, &src, &g_bind_arena, &c->b);
}

static size_t member_size(const member *m)
{
	if (m->ctype == KPNP_CT_BYTES) {
		return sizeof(uint32_t) + m->capacity;
	}
	return ct_is_int(m->ctype) ? ct_bits(m->ctype) / 8u : sizeof(uint32_t);
}

/* No byte of the row outside the member has been written. */
static void check_row_outside(const case_ctx *c)
{
	size_t i;
	size_t end = OFFSET + member_size(&c->m);

	for (i = 0u; i < ROW_BYTES; i++) {
		if (i < OFFSET || i >= end) {
			CHECK(c->row[i] == FILL);
		}
	}
}

/* ---- the oracles of a member at the declared scale ---- */

/* The member holds a plain integer, an index or an entity number as the wire value says. */
static void check_integer_put(const case_ctx *c, uint64_t v, kpnp_result put)
{
	bool fits = c->f->form == 0u && wire_fits(c->f, c->m.ctype, v);

	CHECK((put == KPNP_OK) == fits);
	if (put == KPNP_OK) {
		CHECK(member_read(c->row + OFFSET, c->m.ctype) == v);
	}
}

/* An angle held at its own bits: the low bits of the value, sign-extended in a signed member. */
static void check_angle_put(const case_ctx *c, uint64_t v)
{
	unsigned bits = (unsigned)c->m.scale;
	uint64_t low = v & low_bits(bits);

	if (ct_signed(c->m.ctype) && ((low >> (bits - 1u)) & 1u) != 0u) {
		low |= ~low_bits(bits);
	}
	CHECK(member_read(c->row + OFFSET, c->m.ctype) == low);
}

/* The wire value read back: the one put in, an angle modulo 2^bits. */
static void check_back(const case_ctx *c, uint64_t v, uint64_t back)
{
	if (c->f->form == 0u && c->f->enc == 3u) {
		CHECK(back == (v & low_bits((unsigned)c->m.scale)));
	} else {
		CHECK(back == v);
	}
}

static void put_wire(case_ctx *c, uint64_t v)
{
	memset(c->wire, 0, sizeof c->wire);
	c->wire[c->index].v = v;
}

/* RFC 7.3, 7.4, written here without the library's range helpers: whether a client could be sent v in the field.
   An index (0 is none) lies below its table's entries. A registered range min to max holds a form 0 value I when
   min * d <= I <= max * d: the ranges the registry states have min 0 and max at least 0, so a negative I (encodings
   1 to 3 read v as two's complement) is outside, and I <= max * d is I / d below max, or equal to it with no
   remainder. A form 1 value lies from min to max as a number (NaN never does). */
static bool carried(const kpnp_lfield *f, uint64_t v)
{
	const kpnp_reg_name *r = f->reg;
	uint64_t d = f->form == 0u && f->enc <= 2u && f->param != 0u ? f->param : 1u;
	bool neg = f->enc >= 1u && f->enc <= 3u && (v >> 63) != 0u;
	float x;
	uint32_t bits = (uint32_t)v;

	if (f->form == 0u && f->enc == 4u && v != 0u && v >= f->table_entries) {
		return false;
	}
	if (r == NULL || (r->has_min == 0u && r->has_max == 0u)) {
		return true;
	}
	CHECK(r->has_min != 0u && r->has_max != 0u && r->min == 0 && r->max >= 0);
	if (f->form != 0u) {
		memcpy(&x, &bits, sizeof x);
		return x >= 0.0f && x <= (float)r->max;
	}
	return !neg && (v / d < (uint64_t)r->max || (v / d == (uint64_t)r->max && v % d == 0u));
}

/* Puts v in the member and reads it back; the rules of every member, and those of the declared scale. */
static void run_integer(case_ctx *c, uint64_t v)
{
	kpnp_result put;
	kpnp_result get;

	put_wire(c, v);
	memset(c->row, FILL, sizeof c->row);
	put = kpnp_bind_to_row(c->b, c->wire, c->row);
	CHECK(put == KPNP_OK || put == KPNP_E_CANNOT_HOLD);
	check_row_outside(c);
	if (c->m.faithful && c->f->enc == 3u) {
		CHECK(put == KPNP_OK);
		check_angle_put(c, v);
	} else if (c->m.faithful) {
		check_integer_put(c, v, put);
	}
	if (put != KPNP_OK) {
		return;
	}
	memset(c->wire, 0, sizeof c->wire);
	get = kpnp_bind_from_row(c->b, c->row, c->wire);
	CHECK(get == KPNP_OK || get == KPNP_E_RANGE);
	check_row_outside(c);
	if (c->m.faithful) {
		CHECK(get == (carried(c->f, v) ? KPNP_OK : KPNP_E_RANGE));
		if (get == KPNP_OK) {
			check_back(c, v, c->wire[c->index].v);
		}
	}
}

/* A form 1 value: the bits as they are in a float member, a finite number only back. */
static void run_form1(case_ctx *c, uint64_t v)
{
	uint32_t bits = (uint32_t)v;
	kpnp_result put;
	kpnp_result get;

	put_wire(c, v);
	memset(c->row, FILL, sizeof c->row);
	put = kpnp_bind_to_row(c->b, c->wire, c->row);
	CHECK(put == KPNP_OK || put == KPNP_E_CANNOT_HOLD);
	check_row_outside(c);
	if (c->m.faithful) {
		uint32_t held;

		CHECK(put == KPNP_OK);
		memcpy(&held, c->row + OFFSET, sizeof held);
		CHECK(held == bits);
	}
	if (put != KPNP_OK) {
		return;
	}
	memset(c->wire, 0, sizeof c->wire);
	get = kpnp_bind_from_row(c->b, c->row, c->wire);
	CHECK(get == KPNP_OK || get == KPNP_E_RANGE);
	if (c->m.faithful) {
		CHECK((get == KPNP_OK) == (kpnp_f32_finite(bits) && carried(c->f, bits)));
		CHECK(get != KPNP_OK || c->wire[c->index].v == bits);
	}
}

/* A form 2 value of len bytes: held byte for byte when it fits the room, else refused; a row whose length is above
   the field's greatest length is refused when it is read, one at it is not. */
static void run_bytes(case_ctx *c, input *in, size_t len)
{
	uint8_t data[BYTES_MAX];
	kpnp_result put;
	kpnp_result get;
	uint32_t greatest = (uint32_t)c->f->param;
	size_t i;

	for (i = 0u; i < len; i++) {
		data[i] = take_u8(in);
	}
	memset(c->wire, 0, sizeof c->wire);
	c->wire[c->index].bytes = kpnp_span_of(data, len);
	memset(c->row, FILL, sizeof c->row);
	put = kpnp_bind_to_row(c->b, c->wire, c->row);
	CHECK((put == KPNP_OK) == (len <= c->m.capacity));
	check_row_outside(c);
	if (put == KPNP_OK) {
		memset(c->wire, 0, sizeof c->wire);
		get = kpnp_bind_from_row(c->b, c->row, c->wire);
		CHECK((get == KPNP_OK) == (len <= c->f->param));
		if (get == KPNP_OK) {
			CHECK(c->wire[c->index].bytes.n == len && c->wire[c->index].v == 0u);
			CHECK(len == 0u || memcmp(c->wire[c->index].bytes.p, data, len) == 0);
		}
	}
	memcpy(c->row + OFFSET, &greatest, sizeof greatest);
	get = kpnp_bind_from_row(c->b, c->row, c->wire);
	CHECK(get == KPNP_OK);
	greatest++;
	memcpy(c->row + OFFSET, &greatest, sizeof greatest);
	get = kpnp_bind_from_row(c->b, c->row, c->wire);
	CHECK(get == KPNP_E_RANGE);
}

/* A row of any bytes in the member reads back as a wire value or is refused as out of range; nothing else. */
static void run_garbage(case_ctx *c, input *in)
{
	uint64_t junk = take_u64(in);
	kpnp_result get;

	memset(c->row, FILL, sizeof c->row);
	memcpy(c->row + OFFSET, &junk, sizeof junk);
	if (c->m.ctype == KPNP_CT_BYTES) {
		return;
	}
	memset(c->wire, 0, sizeof c->wire);
	get = kpnp_bind_from_row(c->b, c->row, c->wire);
	CHECK(get == KPNP_OK || get == KPNP_E_RANGE);
}

static void run_field(case_ctx *c, input *in)
{
	uint8_t sel = take_u8(in);
	uint8_t shift = take_u8(in);
	uint8_t len = take_u8(in);
	uint64_t v = take_u64(in) >> (shift & SHIFT_MASK);
	kpnp_result r;
	kpnp_result again;

	if ((shift & 0x80u) != 0u) {
		v = (uint64_t)0 - v;
	}
	c->m = pick_member(c->f, sel);
	r = compile_member(c);
	CHECK(r == KPNP_OK || r == KPNP_E_CANNOT_HOLD);
	again = compile_member(c);
	CHECK(again == r);
	if (c->m.faithful) {
		CHECK(r == expected_verdict(c));
	}
	if (r != KPNP_OK) {
		return;
	}
	if (c->f->form == 2u) {
		run_bytes(c, in, (size_t)len % (c->f->param + 2u > BYTES_MAX ? BYTES_MAX : c->f->param + 2u));
	} else if (c->f->form == 1u) {
		run_form1(c, v);
	} else {
		run_integer(c, v);
	}
	run_garbage(c, in);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	input in;
	case_ctx c;
	size_t i;

	if (size == 0u || size > MAX_INPUT) {
		return 0;
	}
	ready();
	in.p = data;
	in.n = size;
	in.at = 0u;
	memset(&c, 0, sizeof c);
	c.cls = g_a2.cls[1u + take_u8(&in) % KPNP_A2_CLASSES];
	for (i = 0u; i < c.cls->field_count; i++) {
		c.index = i;
		c.f = kpnp_class_lfield(c.cls, i);
		run_field(&c, &in);
	}
	return 0;
}
