/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.record_props: properties of the records over random schemas (seeded; kpnp/codec/record.h, RFC 8.2, 8.5, 9.1,
   9.5, 10). A schema is a class of 1 to 255 fields of every form and encoding, with random params; a case is a
   shape with a start and a row. For each:
     - diff finds the fields that differ from the start, by a model of equality worked out here, and no others;
     - write of that head gives bytes that are the re-encoding, with this file's own varints and bit string, of the
       head, the "ref" and what kpnp_record_sent says is sent (so the head is the fewest bytes, REQ-INT-002);
     - read gives back the head, the "ref", the entity, the class, and every value of the row, bit for bit, and uses
       every byte;
     - kpnp_record_sent gives what a field sends, by a model of 7.3 and 7.4 worked out here (a form 1 field with a
       registered default is left to the read back);
     - every proper prefix of the bytes is KPNP_E_SHORT: all of them for a record of 40 bytes or fewer, and for a
       longer one ten spread over it and the last. */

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
#include "kpnp/codec/record.h"
#include "kpnp_test_a2.h"
#include "kpnp_test_arena.h"
#include "kpnp_test_rand.h"
#include "kpnp_test_result.h"

#define SCHEMAS 2000u
#define ROWS 50u
#define MAX_ENTITIES 1000u
#define OUT_BYTES 8192u
#define POOL_BYTES 24u
#define ARENA_BYTES 65536u

/* ---- the schema ---- */

typedef struct fspec {
	uint64_t form;
	uint64_t enc;
	uint64_t param;
	int reg;              /* 0: an unregistered name; 1: "volume"; 2: "attenuation" (event classes) */
} fspec;

typedef struct schema {
	uint64_t kind;
	size_t n;
	fspec f[KPNP_CLASS_MAX_FIELDS];
} schema;

/* A shape with the start it is read against. */
typedef struct variant {
	uint32_t shape;
	uint32_t start;       /* KPNP_START_*, what a reader reports */
	bool explicit_start;  /* the writer is given a start row; else NULL */
	bool ref;             /* head bit 1: "ref" (entity, player) or "cmd" (event) */
	bool odd;             /* "ref" starts from the baseline */
	bool removal;
} variant;

static const variant variants[] = {
	{KPNP_SHAPE_ENTITY, KPNP_START_ZERO, false, true, false, false},
	{KPNP_SHAPE_ENTITY, KPNP_START_BASE, true, false, false, false},
	{KPNP_SHAPE_ENTITY, KPNP_START_BASELINE, true, true, true, false},
	{KPNP_SHAPE_ENTITY, KPNP_START_BASE, false, false, false, true},
	{KPNP_SHAPE_BASELINE, KPNP_START_ZERO, false, false, false, false},
	{KPNP_SHAPE_PLAYER, KPNP_START_ZERO, false, true, false, false},
	{KPNP_SHAPE_PLAYER, KPNP_START_BASE, true, false, false, false},
	{KPNP_SHAPE_EVENT, KPNP_START_DEFAULT, false, false, false, false},
	{KPNP_SHAPE_EVENT, KPNP_START_DEFAULT, false, true, false, false},
	{KPNP_SHAPE_COMMAND, KPNP_START_ZERO, false, false, false, false},
	{KPNP_SHAPE_COMMAND, KPNP_START_PREVIOUS, true, false, false, false},
	{KPNP_SHAPE_CEVENT, KPNP_START_ZERO, false, false, false, false}};

static uint64_t shape_kind(uint32_t shape)
{
	switch (shape) {
	case KPNP_SHAPE_ENTITY:
	case KPNP_SHAPE_BASELINE:
		return KPNP_KIND_ENTITY;
	case KPNP_SHAPE_PLAYER:
		return KPNP_KIND_PLAYER;
	case KPNP_SHAPE_EVENT:
		return KPNP_KIND_EVENT;
	case KPNP_SHAPE_COMMAND:
		return KPNP_KIND_INPUT;
	default:
		return KPNP_KIND_CLIENT_EVENT;
	}
}

/* ---- the world: one schema at a time ---- */

typedef struct world {
	kpnp_a2 a2;
	kpnp_arena arena;
	kpnp_test_rand rnd;
	schema sc;
	const kpnp_class *cls;
	kpnp_rec_ctx ctx;
	uint32_t entity;      /* the entity of the case: the base and the baseline hold it */
	bool has_base;
	bool has_baseline;
	kpnp_wval base[KPNP_CLASS_MAX_FIELDS];
	kpnp_wval baseline[KPNP_CLASS_MAX_FIELDS];
	kpnp_wval start[KPNP_CLASS_MAX_FIELDS];
	kpnp_wval row[KPNP_CLASS_MAX_FIELDS];
	kpnp_wval back[KPNP_CLASS_MAX_FIELDS];
	kpnp_wval sent[KPNP_CLASS_MAX_FIELDS];
	uint8_t pool_start[KPNP_CLASS_MAX_FIELDS][POOL_BYTES];
	uint8_t pool_row[KPNP_CLASS_MAX_FIELDS][POOL_BYTES];
	kpnp_fielddef defs[KPNP_CLASS_MAX_FIELDS];
	uint8_t block[ARENA_BYTES];
} world;

static world g_w;
static unsigned g_cases;
static unsigned g_schemas_used;

static uint64_t below(kpnp_test_rand *r, uint64_t n)
{
	return kpnp_test_rand_next(r) % n;
}

/* A 64-bit value, biased to the edges and to small numbers. */
static uint64_t any64(kpnp_test_rand *r)
{
	switch (below(r, 6u)) {
	case 0u:
		return 0u;
	case 1u:
		return below(r, 130u);
	case 2u:
		return below(r, UINT64_C(1) << 20);
	case 3u:
		return UINT64_C(1) << 63;
	case 4u:
		return UINT64_MAX - below(r, 3u);
	default:
		return kpnp_test_rand_next(r);
	}
}

/* ---- generating a schema ---- */

static void gen_plain_field(kpnp_test_rand *r, fspec *f)
{
	static const uint64_t divisors[] = {0u, 1u, 8u, 255u, 1000u};

	f->reg = 0;
	f->form = below(r, 3u);
	f->param = 0u;
	if (f->form == 0u) {
		f->enc = below(r, 10u);
		if (f->enc <= 2u) {
			f->param = divisors[below(r, COUNT_OF(divisors))];
		} else if (f->enc == 3u) {
			f->param = 8u + below(r, 25u);
		} else if (f->enc == 4u) {
			f->param = 1u + below(r, 2u);
		} else if (f->enc >= 6u) {
			f->param = any64(r);
		}
	} else if (f->form == 1u) {
		f->enc = below(r, 4u) == 0u ? 3u : 0u;
		f->param = f->enc == 0u ? 0u : any64(r);
	} else {
		static const uint64_t encs[] = {0u, 1u, 6u};

		f->enc = encs[below(r, COUNT_OF(encs))];
		f->param = below(r, POOL_BYTES + 1u);
	}
}

/* An event class may hold the two registered fields with a default; each at most once. */
static void gen_registered_field(kpnp_test_rand *r, fspec *f, int which)
{
	f->reg = which;
	f->form = below(r, 3u) == 0u ? 1u : 0u;
	f->enc = f->form == 0u ? below(r, 3u) : 0u;
	f->param = f->form == 0u ? (which == 1 ? 255u : 64u) : 0u;
}

static void gen_schema(kpnp_test_rand *r, schema *s)
{
	static const uint64_t kinds[] = {KPNP_KIND_ENTITY, KPNP_KIND_ENTITY, KPNP_KIND_PLAYER, KPNP_KIND_EVENT,
	                                 KPNP_KIND_EVENT,  KPNP_KIND_INPUT,  KPNP_KIND_CLIENT_EVENT};
	size_t i;
	bool used[3] = {false, false, false};

	s->kind = kinds[below(r, COUNT_OF(kinds))];
	switch (below(r, 20u)) {
	case 0u:
		s->n = 1u + (size_t)below(r, KPNP_CLASS_MAX_FIELDS);
		break;
	case 1u:
	case 2u:
	case 3u:
		s->n = 9u + (size_t)below(r, 32u);
		break;
	default:
		s->n = 1u + (size_t)below(r, 8u);
		break;
	}
	for (i = 0u; i < s->n; i++) {
		int which = s->kind == KPNP_KIND_EVENT && below(r, 4u) == 0u ? 1 + (int)below(r, 2u) : 0;

		if (which != 0 && !used[which]) {
			used[which] = true;
			gen_registered_field(r, &s->f[i], which);
		} else {
			gen_plain_field(r, &s->f[i]);
		}
	}
}

static const char *const reg_names[] = {NULL, "volume", "attenuation"};

/* Declares the schema as class 1 of the world. KPNP_OK or the compile's result. */
static kpnp_result compile_schema(world *w)
{
	kpnp_classdef d;
	size_t i;

	memset(&d, 0, sizeof d);
	for (i = 0u; i < w->sc.n; i++) {
		char name[16];
		const fspec *f = &w->sc.f[i];

		memset(&w->defs[i], 0, sizeof w->defs[i]);
		w->defs[i].size = (uint32_t)sizeof w->defs[i];
		w->defs[i].form = f->form;
		w->defs[i].enc = f->enc;
		w->defs[i].param = f->param;
		if (f->reg != 0) {
			TEST_ASSERT(kpnp_name_from_cstr(reg_names[f->reg], &w->defs[i].name) == KPNP_OK);
		} else {
			(void)snprintf(name, sizeof name, "MYMOD_%03u", (unsigned)i);
			TEST_ASSERT(kpnp_name_from_cstr(name, &w->defs[i].name) == KPNP_OK);
		}
	}
	d.size = (uint32_t)sizeof d;
	d.id = kpnp_class_id_of(1u);
	d.kind = w->sc.kind;
	d.rate = w->sc.kind == KPNP_KIND_CLIENT_EVENT ? 1u : 0u;
	d.fields = w->defs;
	d.field_count = w->sc.n;
	TEST_ASSERT(kpnp_name_from_cstr("MYMOD_class", &d.name) == KPNP_OK);
	return kpnp_class_compile(&d, &w->a2.env, &w->arena, &w->cls);
}

/* ---- generating values ---- */

static uint32_t mask_bits(uint64_t bits)
{
	return bits >= 32u ? UINT32_MAX : (uint32_t)((UINT64_C(1) << bits) - 1u);
}

static uint64_t gen_form0(kpnp_test_rand *r, const fspec *f)
{
	uint64_t d = f->param != 0u ? f->param : 1u;

	if (f->enc == 3u) {
		return any64(r) & mask_bits(f->param);
	}
	if (f->enc == 4u) {
		return below(r, 8u);
	}
	if (f->enc == 5u) {
		return below(r, MAX_ENTITIES);
	}
	if (f->reg == 1) {
		return below(r, d + 1u);  /* volume: from 0 to its divisor, the range 7.4 gives */
	}
	return any64(r);
}

static uint32_t gen_form1(kpnp_test_rand *r, const fspec *f)
{
	static const uint32_t unit[] = {0x00000000u, 0x3E800000u, 0x3F000000u, 0x3F800000u};
	static const uint32_t loose[] = {0x00000000u, 0x80000000u, 0x3F800000u, 0x7FC00000u, 0x7F800000u, 0xFF800000u,
	                                 0x00000001u, 0x40200000u};

	if (f->reg == 1) {
		return unit[below(r, COUNT_OF(unit))];  /* volume: 0 to 1 */
	}
	if (f->reg == 2) {
		return below(r, 2u) == 0u ? unit[below(r, COUNT_OF(unit))] : 0x40200000u;
	}
	return below(r, 2u) == 0u ? loose[below(r, COUNT_OF(loose))] : (uint32_t)kpnp_test_rand_next(r);
}

static kpnp_wval gen_form2(kpnp_test_rand *r, const fspec *f, uint8_t *pool)
{
	kpnp_wval v;
	size_t cap = f->enc <= 1u && f->param < POOL_BYTES ? (size_t)f->param : POOL_BYTES;
	size_t n = (size_t)below(r, cap + 1u);
	size_t i;

	for (i = 0u; i < n; i++) {
		pool[i] = (uint8_t)(f->enc == 1u ? 1u + below(r, 255u) : below(r, 256u));
	}
	v.v = 0u;
	v.bytes = kpnp_span_of(n != 0u ? pool : NULL, n);
	return v;
}

static kpnp_wval gen_value(kpnp_test_rand *r, const fspec *f, uint8_t *pool)
{
	kpnp_wval v;

	if (f->form == 2u) {
		return gen_form2(r, f, pool);
	}
	v.v = f->form == 0u ? gen_form0(r, f) : gen_form1(r, f);
	v.bytes = kpnp_span_of(NULL, 0u);
	return v;
}

static void gen_row(world *w, kpnp_wval *row, uint8_t (*pool)[POOL_BYTES])
{
	size_t i;

	for (i = 0u; i < w->sc.n; i++) {
		row[i] = gen_value(&w->rnd, &w->sc.f[i], pool[i]);
	}
}

/* ---- the models ---- */

/* Whether two values of field f are one value of it, by form: this file's own reading of 7.3. */
static bool same_value(const fspec *f, const kpnp_wval *a, const kpnp_wval *b)
{
	if (f->form == 0u) {
		uint64_t m = f->enc == 3u ? mask_bits(f->param) : UINT64_MAX;

		return ((a->v ^ b->v) & m) == 0u;
	}
	if (f->form == 1u) {
		return (uint32_t)a->v == (uint32_t)b->v;
	}
	return a->bytes.n == b->bytes.n && (a->bytes.n == 0u || memcmp(a->bytes.p, b->bytes.p, a->bytes.n) == 0);
}

/* 15: a field of an encoding this document does not define (form 0 from 6, form 1 from 1, form 2 from 2): a read
   steps over it and leaves its entry as the start. */
static bool unknown_encoding(const fspec *f)
{
	return (f->form == 0u && f->enc >= 6u) || (f->form == 1u && f->enc >= 1u) || (f->form == 2u && f->enc >= 2u);
}

/* Whether a read gave the very value that was written: nothing may differ, not even bits an angle ignores. */
static bool identical(const fspec *f, const kpnp_wval *a, const kpnp_wval *b)
{
	if (f->form == 0u) {
		return a->v == b->v;
	}
	return same_value(f, a, b);
}

/* 7.3, 7.4: what field f sends for row against start, as this file works it out: the integer of the encoding (the
   difference for encodings 2 and 3, reduced to a half turn either way for 3, and for an event field with a default
   the value less the default; the value itself for the others) or the bytes. A form 1 field with a registered
   default is not modelled (true). */
static bool model_sent_ok(const fspec *f, const kpnp_wval *start, const kpnp_wval *row, const kpnp_wval *got)
{
	uint64_t want;

	if (f->form == 1u) {
		return f->reg != 0 || (uint32_t)got->v == (uint32_t)row->v;
	}
	if (f->form == 2u) {
		return same_value(f, got, row) && got->v == 0u;
	}
	if (f->enc == 3u) {
		uint64_t m = mask_bits(f->param);
		uint64_t half = (m >> 1) + 1u;

		want = ((row->v - start->v + half) & m) - half;
	} else if (f->enc == 2u || (f->reg != 0 && f->enc <= 1u)) {
		want = row->v - start->v;
	} else {
		want = row->v;
	}
	return got->v == want;
}

static size_t put_varint(uint8_t *out, uint64_t v)
{
	size_t n = 0u;

	while (v >= 0x80u) {
		out[n++] = (uint8_t)(v | 0x80u);
		v >>= 7;
	}
	out[n++] = (uint8_t)v;
	return n;
}

/* The head's bit string, the fewest bytes. */
static size_t put_head(uint8_t *out, const kpnp_bits *h)
{
	size_t top = 0u;
	size_t nbytes;
	size_t k;
	size_t i;

	for (i = 0u; i < KPNP_HEAD_MAX_BITS; i++) {
		if (kpnp_bits_test(h, i)) {
			top = i + 1u;
		}
	}
	nbytes = top == 0u ? 1u : (top + 6u) / 7u;
	for (k = 0u; k < nbytes; k++) {
		unsigned b = 0u;
		unsigned j;

		for (j = 0u; j < 7u; j++) {
			b |= kpnp_bits_test(h, 7u * k + j) ? 1u << j : 0u;
		}
		out[k] = (uint8_t)(b | (k + 1u < nbytes ? 0x80u : 0u));
	}
	return nbytes;
}

/* 7.3: what a field puts on the wire for the value sent. */
static size_t put_sent(uint8_t *out, const fspec *f, const kpnp_wval *s)
{
	bool known_signed = f->form == 0u && f->enc >= 1u && f->enc <= 3u;
	size_t n = 0u;
	size_t i;

	if (f->form == 0u) {
		uint64_t v = s->v;

		return put_varint(out, known_signed ? (v << 1) ^ (uint64_t)(-(int64_t)(v >> 63)) : v);
	}
	if (f->form == 1u) {
		for (i = 0u; i < 4u; i++) {
			out[n++] = (uint8_t)(s->v >> (8u * i));
		}
		return n;
	}
	n = put_varint(out, s->bytes.n);
	if (s->bytes.n != 0u) {
		memcpy(out + n, s->bytes.p, s->bytes.n);
	}
	return n + s->bytes.n;
}

/* The record's bytes as this file works them out from the head and what is sent. */
static size_t expected_bytes(const world *w, const variant *v, const kpnp_record *rec, uint8_t *out)
{
	size_t n = 0u;
	size_t i;

	if (v->shape == KPNP_SHAPE_ENTITY) {
		n += put_varint(out + n, rec->step);
	} else if (v->shape == KPNP_SHAPE_BASELINE) {
		n += put_varint(out + n, rec->entity.v);
		n += put_varint(out + n, 1u);
	} else if (v->shape == KPNP_SHAPE_EVENT || v->shape == KPNP_SHAPE_CEVENT) {
		n += put_varint(out + n, 1u);
	}
	n += put_head(out + n, &rec->head);
	if (kpnp_bits_test(&rec->head, 0u)) {
		return n;
	}
	if (kpnp_bits_test(&rec->head, 1u)) {
		n += put_varint(out + n, rec->ref);
	}
	for (i = 0u; i < w->sc.n; i++) {
		if (kpnp_bits_test(&rec->head, 2u + i)) {
			n += put_sent(out + n, &w->sc.f[i], &w->sent[i]);
		}
	}
	return n;
}

/* ---- the context of the case ---- */

static const kpnp_class *p_class_of(void *user, kpnp_class_id id)
{
	world *w = (world *)user;

	return id.v == 1u ? w->cls : NULL;
}

static kpnp_result p_start_of(void *user, uint32_t start, kpnp_entity e, kpnp_class_id want, kpnp_class_id *cls,
                              const kpnp_wval **row)
{
	world *w = (world *)user;

	if (start == KPNP_START_BASE && w->has_base && (e.v == w->entity || e.v == 0u)) {
		*cls = kpnp_class_id_of(1u);
		*row = w->base;
		return KPNP_OK;
	}
	if (start == KPNP_START_BASELINE && w->has_baseline && e.v == w->entity && want.v == 1u) {
		*cls = want;
		*row = w->baseline;
		return KPNP_OK;
	}
	return KPNP_EMPTY;
}

/* ---- one case ---- */

static unsigned g_failures;

/* One check of a case; the first few failures say where. */
static void check_case(bool ok, unsigned si, unsigned ri, unsigned vi, const char *what)
{
	if (ok) {
		return;
	}
	g_failures++;
	TEST_CHECK_(false, "schema %u row %u variant %u: %s", si, ri, vi, what);
	TEST_ASSERT(g_failures < 12u);
}

/* The registered default of a field of an event class, worked out from the registry's entries as 7.4 states them:
   1 times the divisor for form 0, the binary32 of 1.0 for form 1. */
static uint64_t default_of(const fspec *f)
{
	if (f->reg == 0) {
		return 0u;
	}
	return f->form == 1u ? 0x3F800000u : (f->param != 0u ? f->param : 1u);
}

/* What a record of the variant starts from, field by field. */
static void model_start(const world *w, const variant *v, kpnp_wval *out)
{
	size_t i;

	for (i = 0u; i < w->sc.n; i++) {
		if (v->explicit_start) {
			out[i] = w->start[i];
		} else {
			out[i].v = v->shape == KPNP_SHAPE_EVENT ? default_of(&w->sc.f[i]) : 0u;
			out[i].bytes = kpnp_span_of(NULL, 0u);
		}
	}
}

/* The head the writer is given: bits 0 and 1 by the variant, the fields' bits from the head diff found, and, now
   and then, the bit of a field whose value is the start's (the writer then sends the start again). */
static void build_record(world *w, const variant *v, kpnp_record *rec, uint32_t prev)
{
	memset(rec, 0, sizeof *rec);
	rec->size = (uint32_t)sizeof *rec;
	rec->shape = v->shape;
	rec->class_id = kpnp_class_id_of(1u);
	rec->start = v->start;
	rec->entity = kpnp_entity_of(v->shape == KPNP_SHAPE_ENTITY || v->shape == KPNP_SHAPE_BASELINE ? w->entity : 0u);
	rec->step = v->shape == KPNP_SHAPE_ENTITY ? w->entity - prev : 0u;
	if (v->removal) {
		kpnp_bits_set(&rec->head, 0u);
	} else if (v->ref) {
		rec->ref = v->shape == KPNP_SHAPE_EVENT ? any64(&w->rnd) : 2u + (v->odd ? 1u : 0u);
		kpnp_bits_set(&rec->head, 1u);
	}
}

/* The fields' bits of head are exactly the fields that differ by the model, and no other bit is set. */
static bool diff_matches(const world *w, const kpnp_wval *mstart, const kpnp_wval *row, const kpnp_bits *h)
{
	size_t i;

	if (kpnp_bits_highest(h) > w->sc.n + 2u || kpnp_bits_test(h, 0u) || kpnp_bits_test(h, 1u)) {
		return false;
	}
	for (i = 0u; i < w->sc.n; i++) {
		if (kpnp_bits_test(h, 2u + i) == same_value(&w->sc.f[i], &mstart[i], &row[i])) {
			return false;
		}
	}
	return true;
}

/* Reads the bytes back and compares everything. */
static bool read_back(world *w, const variant *v, const kpnp_record *rec, const uint8_t *bytes, size_t len,
                      uint32_t prev, const kpnp_wval *start)
{
	kpnp_record back;
	size_t used = 0u;
	size_t i;
	bool ok;

	memset(&back, 0, sizeof back);
	back.size = (uint32_t)sizeof back;
	back.shape = v->shape;
	back.entity = kpnp_entity_of(v->shape == KPNP_SHAPE_ENTITY ? prev : 0u);
	back.start = v->shape == KPNP_SHAPE_COMMAND ? v->start : 0u;
	memset(w->back, 0, sizeof w->back);
	if (v->shape == KPNP_SHAPE_COMMAND && v->start == KPNP_START_PREVIOUS) {
		memcpy(w->back, start, w->sc.n * sizeof w->back[0]);
	}
	if (kpnp_record_read(kpnp_span_of(bytes, len), &w->ctx, &back, w->back, &used) != KPNP_OK || used != len) {
		return false;
	}
	ok = back.shape == rec->shape && back.start == v->start && memcmp(&back.head, &rec->head, sizeof back.head) == 0;
	ok = ok && back.step == rec->step && back.entity.v == rec->entity.v;
	ok = ok && back.ref == (kpnp_bits_test(&rec->head, 1u) ? rec->ref : 0u);
	ok = ok && back.class_id.v == (v->removal ? 0u : 1u);
	for (i = 0u; ok && !v->removal && i < w->sc.n; i++) {
		ok = unknown_encoding(&w->sc.f[i]) ? identical(&w->sc.f[i], &w->back[i], &start[i])
		                                    : identical(&w->sc.f[i], &w->back[i], &w->row[i]);
	}
	return ok;
}

/* Whether the bytes cut to k are short (a reader's input that ends inside the record). */
static bool short_at(world *w, const variant *v, const uint8_t *bytes, size_t k, uint32_t prev)
{
	kpnp_record back;
	size_t used = 7u;

	memset(&back, 0, sizeof back);
	back.size = (uint32_t)sizeof back;
	back.shape = v->shape;
	back.entity = kpnp_entity_of(v->shape == KPNP_SHAPE_ENTITY ? prev : 0u);
	back.start = v->shape == KPNP_SHAPE_COMMAND ? v->start : 0u;
	memcpy(w->back, w->start, sizeof w->back);
	return kpnp_record_read(kpnp_span_of(bytes, k), &w->ctx, &back, w->back, &used) == KPNP_E_SHORT && used == 0u;
}

/* Every proper prefix is short (every one of a short record, a spread of them and the last for a long one). */
static bool prefixes_short(world *w, const variant *v, const uint8_t *bytes, size_t len, uint32_t prev)
{
	size_t step = len > 40u ? len / 10u : 1u;
	size_t k;

	for (k = 0u; k < len; k += step) {
		if (!short_at(w, v, bytes, k, prev)) {
			return false;
		}
	}
	return len == 0u || short_at(w, v, bytes, len - 1u, prev);
}

/* The start row the writer is given (NULL: the record's own), and what the reader's callbacks hold. */
static const kpnp_wval *prepare_start(world *w, const variant *v)
{
	w->has_base = v->start == KPNP_START_BASE;
	w->has_baseline = v->start == KPNP_START_BASELINE;
	if (w->has_base) {
		memcpy(w->base, w->start, sizeof w->base);
	}
	if (w->has_baseline) {
		memcpy(w->baseline, w->start, sizeof w->baseline);
	}
	return v->explicit_start ? w->start : NULL;
}

/* A row for the case: the start's value in about half the fields, a new value in the others. */
static void gen_case_row(world *w, const kpnp_wval *mstart)
{
	size_t i;

	gen_row(w, w->row, w->pool_row);
	for (i = 0u; i < w->sc.n; i++) {
		if (below(&w->rnd, 2u) == 0u) {
			w->row[i] = mstart[i];
		}
	}
}

/* Sets the head's field bits to the fields the model says differ, and now and then one more. */
static void set_field_bits(world *w, kpnp_record *rec, const kpnp_wval *mstart)
{
	size_t i;

	for (i = 0u; i < w->sc.n; i++) {
		bool differs = !same_value(&w->sc.f[i], &mstart[i], &w->row[i]);

		if (differs || below(&w->rnd, 8u) == 0u) {
			kpnp_bits_set(&rec->head, 2u + i);
		}
	}
}

static void run_case(world *w, const variant *v, unsigned si, unsigned ri, unsigned vi)
{
	kpnp_wval mstart[KPNP_CLASS_MAX_FIELDS];
	uint8_t out[OUT_BYTES];
	uint8_t want[OUT_BYTES];
	kpnp_record rec;
	kpnp_bits diffh;
	const kpnp_wval *start;
	size_t len = 0u;
	uint32_t prev;
	uint64_t nent = MAX_ENTITIES - 1u;
	size_t i;

	w->entity = 1u + (uint32_t)below(&w->rnd, nent);
	prev = (uint32_t)below(&w->rnd, w->entity);
	gen_row(w, w->start, w->pool_start);
	model_start(w, v, mstart);
	gen_case_row(w, mstart);
	start = prepare_start(w, v);
	build_record(w, v, &rec, prev);
	if (!v->removal) {
		check_case(kpnp_record_diff(&rec, w->cls, start, w->row, &diffh) == KPNP_OK &&
		               diff_matches(w, mstart, w->row, &diffh),
		           si, ri, vi, "diff is the model's");
		set_field_bits(w, &rec, mstart);
		check_case(kpnp_record_sent(&rec, w->cls, start, w->row, w->sent) == KPNP_OK, si, ri, vi, "sent");
		for (i = 0u; i < w->sc.n; i++) {
			check_case(model_sent_ok(&w->sc.f[i], &mstart[i], &w->row[i], &w->sent[i]), si, ri, vi,
			           "sent is the model's");
		}
	}
	check_case(kpnp_record_write(&rec, w->cls, start, w->row, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK, si, ri,
	           vi, "write");
	check_case(len == expected_bytes(w, v, &rec, want) && memcmp(out, want, len) == 0, si, ri, vi,
	           "the bytes are the re-encoding of the head and of what is sent");
	check_case(read_back(w, v, &rec, out, len, prev, start != NULL ? start : mstart), si, ri, vi,
	           "read gives the record back");
	check_case(prefixes_short(w, v, out, len, prev), si, ri, vi, "a proper prefix is short");
	g_cases++;
}

/* The variants of the schema's kind. */
static size_t pick_variants(uint64_t kind, size_t *which)
{
	size_t n = 0u;
	size_t i;

	for (i = 0u; i < COUNT_OF(variants); i++) {
		if (shape_kind(variants[i].shape) == kind) {
			which[n++] = i;
		}
	}
	return n;
}

static void run_schema(world *w, unsigned si)
{
	size_t which[COUNT_OF(variants)];
	size_t n;
	unsigned ri;

	kpnp_arena_reset(&w->arena);
	gen_schema(&w->rnd, &w->sc);
	check_case(compile_schema(w) == KPNP_OK, si, 0u, 0u, "the schema compiles");
	w->ctx.input_class = w->sc.kind == KPNP_KIND_INPUT ? w->cls : NULL;
	n = pick_variants(w->sc.kind, which);
	for (ri = 0u; ri < ROWS; ri++) {
		size_t vi = which[below(&w->rnd, n)];

		run_case(w, &variants[vi], si, ri, (unsigned)vi);
	}
	g_schemas_used++;
}

static void test_property_diff_write_read(void)
{
	world *w = &g_w;
	kpnp_arena_config cfg;
	unsigned si;

	memset(w, 0, sizeof *w);
	g_failures = 0u;
	g_cases = 0u;
	g_schemas_used = 0u;
	kpnp_a2_init(&w->a2);
	cfg = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(w->block, sizeof w->block), NULL);
	kpnp_test_arena_start(&w->arena);
	TEST_ASSERT(kpnp_arena_init(&w->arena, &cfg) == KPNP_OK);
	w->rnd = kpnp_test_rand_seed(UINT64_C(0x5EED2600));
	w->ctx.size = (uint32_t)sizeof w->ctx;
	w->ctx.max_entities = MAX_ENTITIES;
	w->ctx.user = w;
	w->ctx.class_of = p_class_of;
	w->ctx.start_of = p_start_of;
	for (si = 0u; si < SCHEMAS; si++) {
		run_schema(w, si);
	}
	TEST_CHECK(g_schemas_used == SCHEMAS && g_cases == SCHEMAS * ROWS);
	kpnp_arena_release(&w->arena);
}

TEST_LIST = {{"property_diff_write_read", test_property_diff_write_read}, {NULL, NULL}};
