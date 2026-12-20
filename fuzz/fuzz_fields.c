/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The fuzz target of one field's value (src/codec/kpnp_fields.h; RFC 7.3, 7.4). The input is:

     b0  form (low 2 bits; 3 is no form)
     b1  encoding (low nibble, so 6 to 15 are encodings this document does not define)
     b2  the registered name of the field (low nibble, g_names; one past the list is none) and, in bit 4, exact
     b3  the param (low nibble, g_params)
     b4  max_entities (low nibble, g_limits) and the table's entries (high nibble, g_limits)
     b5..b12  the start, little-endian
     b13...   the bytes of the value

   One value is read from the bytes and compared with a model of 7.3 and 7.4 worked out in this file from the
   integers and the bytes alone (its own varint, its own binary32 tests; the registry's entry is data):
     - the result is the model's, and one of SHORT, MALFORMED, RANGE or INVALID when it is not KPNP_OK;
     - on success the value and the bytes used are the model's (a field of an encoding this document does not
       define keeps the start, 15); on failure the value is the start and, for a failed
       varint or form 2 read, the position has not moved;
     - a prefix of the bytes used is KPNP_E_SHORT at position 0, never a value;
     - the value written back from (start, value) is accepted, and read again from the same start it gives the
       value; where nothing was normalised (no non-finite value zeroed, no default added to a binary32, no angle
       turned more than a half turn) the bytes written are the bytes used.
   The same entry point is linked into the libFuzzer binary fuzz_fields (clang-fuzz) and into the smoke test every
   preset runs (fuzz_smoke_main.c). */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define FUZZ_TARGET "fuzz_fields"
#include "base/kpnp_bytes.h"
#include "base/kpnp_count.h"
#include "codec/kpnp_fields.h"
#include "fuzz_check.h"
#include "kpnp/registry.h"
#include "kpnp_test_row.h"

#define MIN_INPUT 13u
#define MAX_INPUT 1024u
#define START_AT 5u
#define BYTES_AT 13u
#define U32_EXP 0x7F800000u

typedef struct reg_pick {
	kpnp_class_kind kind;
	const char *name;
} reg_pick;

/* The registered names a field can take: none, then a real, an angle, two fields with a default, a ranged integer, a
   real of an event, and an integer with no range. */
static const reg_pick g_names[] = {
	{KPNP_KIND_NONE, NULL},        {KPNP_KIND_ENTITY, "scale"},   {KPNP_KIND_ENTITY, "angles.y"},
	{KPNP_KIND_EVENT, "volume"},   {KPNP_KIND_EVENT, "attenuation"}, {KPNP_KIND_EVENT, "channel"},
	{KPNP_KIND_EVENT, "origin.x"}, {KPNP_KIND_ENTITY, "frame"}};

static const uint64_t g_params[16] = {0u, 1u, 2u, 3u, 4u, 8u, 9u, 16u, 31u, 32u, 64u, 255u, 256u, 1000u,
                                      UINT64_C(1) << 32, UINT64_MAX};
static const uint64_t g_limits[16] = {0u, 1u, 2u, 3u, 7u, 8u, 9u, 100u, 127u, 128u, 255u, 256u, 1000u, 65535u,
                                      UINT64_C(1) << 32, UINT64_MAX};

typedef struct model {
	kpnp_result res;
	uint64_t v;          /* form 0 and 1 */
	kpnp_span bytes;     /* form 2 */
	size_t used;
	bool normalised;     /* the value is not what a writer would send for the bytes used */
} model;

static uint64_t rd64(const uint8_t *p)
{
	uint64_t v = 0u;
	size_t i;

	for (i = 8u; i-- > 0u;) {
		v = (v << 8) | p[i];
	}
	return v;
}

/* 6.1: a varint, worked out here. KPNP_OK, SHORT or MALFORMED. */
static kpnp_result model_varint(const uint8_t *p, size_t n, uint64_t *v, size_t *used)
{
	uint64_t x = 0u;
	size_t i;

	for (i = 0u; i < 10u; i++) {
		if (i >= n) {
			return KPNP_E_SHORT;
		}
		if (i == 9u && p[i] > 1u) {
			return KPNP_E_MALFORMED;
		}
		x |= (uint64_t)(p[i] & 0x7Fu) << (7u * i);
		if ((p[i] & 0x80u) == 0u) {
			if (i > 0u && p[i] == 0u) {
				return KPNP_E_MALFORMED;
			}
			*v = x;
			*used = i + 1u;
			return KPNP_OK;
		}
	}
	return KPNP_E_MALFORMED;
}

static bool is_finite_bits(uint32_t b)
{
	return (b & U32_EXP) != U32_EXP;
}

static float f32_from(uint32_t b)
{
	float v;

	memcpy(&v, &b, sizeof v);
	return v;
}

static uint32_t bits_from(float v)
{
	uint32_t b;

	memcpy(&b, &v, sizeof b);
	return b;
}

/* 7.4, B.37: a value outside the range the registry states is refused (the ranges are protocol errors). min * d <=
   I <= max * d for the registry entry, d at most 2^32 and the ends at most 2^31, so the products fit 64 bits. */
static bool model_in_range_int(const kpnp_lfield *f, uint64_t v)
{
	uint64_t d = f->enc <= 2u && f->param != 0u ? f->param : 1u;
	bool is_signed = f->enc >= 1u && f->enc <= 3u;
	int64_t lo = (int64_t)f->reg->min * (int64_t)d;
	int64_t hi = (int64_t)f->reg->max * (int64_t)d;

	if (is_signed) {
		int64_t n = (int64_t)v;

		return (!f->reg->has_min || n >= lo) && (!f->reg->has_max || n <= hi);
	}
	return (!f->reg->has_min || lo <= 0 || v >= (uint64_t)lo) && (!f->reg->has_max || (hi >= 0 && v <= (uint64_t)hi));
}

static bool known_encoding(const kpnp_lfield *f)
{
	return (f->form == 0u && f->enc <= 5u) || (f->form == 1u && f->enc == 0u) || (f->form == 2u && f->enc <= 1u);
}

/* The case: the field, the limit the reader is given and the start. */
typedef struct fcase {
	kpnp_lfield f;
	uint64_t max_entities;
	kpnp_wval start;
} fcase;

static uint64_t model_unzigzag(uint64_t raw)
{
	return (raw & 1u) == 0u ? raw >> 1 : ~(raw >> 1);
}

/* 7.3: whether encoding 4 or 5 names a value at or past its limit ("none" is never past it). */
static bool model_past_limit(const fcase *c, uint64_t sent)
{
	if (sent == 0u) {
		return false;
	}
	return (c->f.enc == 4u && sent >= c->f.table_entries) || (c->f.enc == 5u && sent >= c->max_entities);
}

/* 7.3: the value of the integer sent, against the start. */
static uint64_t model_value0(const fcase *c, uint64_t sent)
{
	const kpnp_lfield *f = &c->f;
	bool adds = f->enc == 2u || f->enc == 3u || (f->has_default && f->enc <= 1u);
	uint64_t v = adds ? c->start.v + sent : sent;

	return f->enc == 3u ? v & ((UINT64_C(1) << f->param) - 1u) : v;
}

/* 7.3 encoding 3: a difference outside -M/2 .. M/2 - 1 is written back as another one. */
static bool model_beyond_half_turn(const kpnp_lfield *f, uint64_t sent)
{
	uint64_t half = UINT64_C(1) << (f->param - 1u);

	return (int64_t)sent < -(int64_t)half || (int64_t)sent >= (int64_t)half;
}

static model model_form0(const fcase *c, const uint8_t *p, size_t n)
{
	const kpnp_lfield *f = &c->f;
	bool known = known_encoding(f);
	bool is_signed = known && f->enc >= 1u && f->enc <= 3u;
	model m;
	uint64_t raw = 0u;
	uint64_t sent;
	uint64_t v;

	memset(&m, 0, sizeof m);
	m.res = model_varint(p, n, &raw, &m.used);
	if (m.res != KPNP_OK) {
		return m;
	}
	sent = is_signed ? model_unzigzag(raw) : raw;
	if (known && model_past_limit(c, sent)) {
		m.res = KPNP_E_RANGE;
		return m;
	}
	v = known ? model_value0(c, sent) : sent;
	m.normalised = known && f->enc == 3u && model_beyond_half_turn(f, sent);
	if (f->reg != NULL && (f->reg->has_min || f->reg->has_max) && !model_in_range_int(f, v)) {
		m.res = KPNP_E_RANGE;
		return m;
	}
	m.v = v;
	return m;
}

/* 7.4: the value of a binary32 field from the bits sent: a number that is not finite is zero in a registered real
   or angle that is not exact, and a default is added in binary32 (binary64 holds the sum of two binary32 values,
   and the one rounding to binary32 that follows is the one the sum takes). */
static uint32_t model_value1(const fcase *c, uint32_t bits, bool *normalised)
{
	const kpnp_lfield *f = &c->f;
	bool real_like = f->reg != NULL && (f->reg->type == (uint32_t)KPNP_FT_REAL || f->reg->type == (uint32_t)KPNP_FT_ANGLE);

	if (real_like && !f->exact && !is_finite_bits(bits)) {
		bits = 0u;
		*normalised = true;
	}
	if (f->has_default) {
		bits = bits_from((float)((double)f32_from((uint32_t)c->start.v) + (double)f32_from(bits)));
		*normalised = true;
	}
	return bits;
}

/* 7.4, B.37: from min to max, and a NaN is in no range. */
static bool model_in_range_real(const kpnp_reg_name *reg, uint32_t bits)
{
	double x = (double)f32_from(bits);

	return x == x && (!reg->has_min || x >= (double)reg->min) && (!reg->has_max || x <= (double)reg->max);
}

static model model_form1(const fcase *c, const uint8_t *p, size_t n)
{
	const kpnp_lfield *f = &c->f;
	model m;
	uint32_t bits;

	memset(&m, 0, sizeof m);
	if (n < 4u) {
		m.res = KPNP_E_SHORT;
		return m;
	}
	m.used = 4u;
	bits = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
	bits = model_value1(c, bits, &m.normalised);
	if (f->reg != NULL && (f->reg->has_min || f->reg->has_max) && !model_in_range_real(f->reg, bits)) {
		m.res = KPNP_E_RANGE;
		return m;
	}
	m.v = bits;
	return m;
}

static model model_form2(const kpnp_lfield *f, const uint8_t *p, size_t n)
{
	model m;
	uint64_t len = 0u;
	size_t used = 0u;
	bool known = known_encoding(f);

	memset(&m, 0, sizeof m);
	m.res = model_varint(p, n, &len, &used);
	if (m.res != KPNP_OK) {
		return m;
	}
	if (known && f->enc <= 1u && len > f->param) {
		m.res = KPNP_E_RANGE;
		return m;
	}
	if (len > n - used) {
		m.res = KPNP_E_SHORT;
		return m;
	}
	if (known && f->enc == 1u && memchr(p + used, 0, (size_t)len) != NULL) {
		m.res = KPNP_E_MALFORMED;
		return m;
	}
	m.bytes = kpnp_span_of(p + used, (size_t)len);
	m.used = used + (size_t)len;
	return m;
}

static model model_of(const fcase *c, const uint8_t *p, size_t n)
{
	model m;

	if (c->f.form == 0u) {
		return model_form0(c, p, n);
	}
	if (c->f.form == 1u) {
		return model_form1(c, p, n);
	}
	if (c->f.form == 2u) {
		return model_form2(&c->f, p, n);
	}
	memset(&m, 0, sizeof m);
	m.res = KPNP_E_INVALID;
	return m;
}

/* 7.4: the default of an event field as it starts the field: a binary32 of num / den, or num * d / den truncated
   toward zero with d the divisor, modulo 2^64 (d is at most 2^32 and num at most 2^31, so the product fits). */
static uint64_t model_default_start(const kpnp_lfield *f)
{
	int32_t num = f->reg->default_num;
	uint64_t den = f->reg->default_den != 0u ? f->reg->default_den : 1u;
	uint64_t d = f->enc <= 2u && f->param != 0u ? f->param : 1u;
	uint64_t mag = num < 0 ? (uint64_t)0 - (uint64_t)(int64_t)num : (uint64_t)num;

	if (f->form == 1u) {
		return bits_from((float)((double)num / (double)den));
	}
	mag = mag * d / den;
	return num < 0 ? (uint64_t)0 - mag : mag;
}

/* The registry's entry of the name picked, when a class would bind it to a field of this form, encoding and param. */
static const kpnp_reg_name *bound_entry(const kpnp_lfield *f, size_t pick)
{
	const kpnp_reg_name *reg;

	if (!f->known || pick >= COUNT_OF(g_names) || g_names[pick].name == NULL) {
		return NULL;
	}
	reg = kpnp_reg_name_find(KPNP_NAME_FIELD, g_names[pick].kind, NULL, g_names[pick].name);
	if (reg == NULL || !kpnp_reg_type_accepts((kpnp_field_type)reg->type, f->form, f->enc, f->param)) {
		return NULL;
	}
	return reg;
}

/* The field the first bytes describe, as a class would compile it. */
static kpnp_lfield make_field(const uint8_t *in)
{
	kpnp_lfield f;

	memset(&f, 0, sizeof f);
	f.form = in[0] & 3u;
	f.enc = in[1] & 15u;
	f.param = g_params[in[3] & 15u];
	f.table_entries = g_limits[in[4] >> 4];
	f.known = known_encoding(&f);
	if (f.known && f.form == 0u && f.enc == 3u) {
		f.param = 8u + f.param % 25u;
	}
	if (f.known && f.form == 0u && f.enc <= 2u && f.param > (UINT64_C(1) << 32)) {
		f.param >>= 32;
	}
	f.exact = (in[2] & 16u) != 0u;
	f.reg = bound_entry(&f, in[2] & 15u);
	f.has_default = f.reg != NULL && f.reg->kind == KPNP_KIND_EVENT && f.reg->has_default && f.form <= 1u;
	if (f.has_default) {
		f.default_add = model_default_start(&f);
	}
	return f;
}

static void check_prefixes(const fcase *c, const uint8_t *p, size_t used)
{
	size_t k;

	for (k = 0u; k < used; k++) {
		kpnp_reader r;
		kpnp_wval v = c->start;

		kpnp_reader_init(&r, kpnp_span_of(p, k));
		CHECK(kpnp_field_read(&r, &c->f, c->max_entities, &v, NULL) == KPNP_E_SHORT);
		CHECK(kpnp_reader_pos(&r) == 0u);
	}
}

/* A value read is written back, and read again, to the same value. */
static void check_write_back(const fcase *c, const kpnp_wval *val, const model *m, const uint8_t *p)
{
	uint8_t out[MAX_INPUT + 16u];
	kpnp_writer w;
	kpnp_reader r;
	kpnp_wval again = c->start;
	size_t n;

	kpnp_writer_init(&w, kpnp_mspan_of(out, sizeof out));
	kpnp_field_write(&w, &c->f, &c->start, val);
	if (c->f.form == 1u && c->f.has_default && kpnp_writer_result(&w) == KPNP_E_INVALID) {
		return; /* no binary32 sent against the default reads as the value */
	}
	CHECK(kpnp_writer_result(&w) == KPNP_OK);
	n = kpnp_writer_written(&w).n;
	if (!m->normalised) {
		CHECK(n == m->used && memcmp(out, p, n) == 0);
	}
	kpnp_reader_init(&r, kpnp_span_of(out, n));
	CHECK(kpnp_field_read(&r, &c->f, c->max_entities, &again, NULL) == KPNP_OK);
	CHECK(kpnp_reader_at_end(&r));
	CHECK(kpnp_field_equal(&c->f, &again, val));
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	fcase c;
	kpnp_wval val;
	kpnp_reader r;
	model m;
	kpnp_result res;

	if (size < MIN_INPUT || size > MAX_INPUT) {
		return 0;
	}
	c.f = make_field(data);
	c.max_entities = g_limits[data[4] & 15u];
	c.start = kpnp_test_num(c.f.has_default ? c.f.default_add : rd64(data + START_AT)); /* an event starts from its default */
	m = model_of(&c, data + BYTES_AT, size - BYTES_AT);
	val = c.start;
	kpnp_reader_init(&r, kpnp_span_of(data + BYTES_AT, size - BYTES_AT));
	res = kpnp_field_read(&r, &c.f, c.max_entities, &val, NULL);
	CHECK(res == m.res);
	CHECK(res == KPNP_OK || res == KPNP_E_SHORT || res == KPNP_E_MALFORMED || res == KPNP_E_RANGE ||
	      res == KPNP_E_INVALID);
	if (res != KPNP_OK) {
		CHECK(val.v == c.start.v && val.bytes.n == c.start.bytes.n);
		return 0;
	}
	CHECK(kpnp_reader_pos(&r) == m.used);
	if (!c.f.known) {
		/* a value of an encoding this document does not define is stepped over and not stored (15) */
		CHECK(val.v == c.start.v && val.bytes.n == c.start.bytes.n);
		check_prefixes(&c, data + BYTES_AT, m.used);
		return 0;
	}
	if (c.f.form == 2u) {
		CHECK(kpnp_span_eq(val.bytes, m.bytes) && val.v == 0u);
	} else {
		CHECK(val.v == m.v && val.bytes.n == 0u);
	}
	check_prefixes(&c, data + BYTES_AT, m.used);
	check_write_back(&c, &val, &m, data + BYTES_AT);
	return 0;
}
