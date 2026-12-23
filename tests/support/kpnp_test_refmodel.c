/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The reference model of kpnp_test_refmodel.h, written from KP-RFC 0003 alone: every rule below names the section
   it comes from. Not part of the library. */

#include "kpnp_test_refmodel.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- reading (6.1) ---- */

#define BITS_MAX 37u /* 6.1: the longest bit string */

typedef struct rd {
	const uint8_t *p;
	size_t n;
	size_t at;
	kref_model *m;
} rd;

/* A head: the seven-bit groups of a bit string. */
typedef struct head {
	uint8_t g[BITS_MAX];
	size_t n;
} head;

static kref_result fail(kref_model *m, const char *why)
{
	m->why = why;
	return KREF_PROTOCOL;
}

static bool rd_fail(rd *r, const char *why)
{
	r->m->why = why;
	return false;
}

static bool rd_end(const rd *r)
{
	return r->at >= r->n;
}

/* 6.1: a varint of at most ten bytes, the tenth at most one, and no zero last byte after the first. */
static bool rd_varint(rd *r, uint64_t *out)
{
	uint64_t v = 0u;
	size_t i;

	for (i = 0u; i < 10u; i++) {
		uint8_t b;

		if (rd_end(r)) {
			return rd_fail(r, "6.1: a varint cut short");
		}
		b = r->p[r->at++];
		if (i == 9u && b > 1u) {
			return rd_fail(r, "6.1: a varint whose tenth byte is above one");
		}
		v |= (uint64_t)(b & 0x7Fu) << (7u * i);
		if ((b & 0x80u) == 0u) {
			if (i > 0u && b == 0u) {
				return rd_fail(r, "6.1: a varint that is not the shortest");
			}
			*out = v;
			return true;
		}
	}
	return rd_fail(r, "6.1: a varint of more than ten bytes");
}

/* 6.1: a bit string of at most 37 bytes, with no zero last byte after the first. */
static bool rd_bits(rd *r, head *h)
{
	h->n = 0u;
	for (;;) {
		uint8_t b;

		if (rd_end(r)) {
			return rd_fail(r, "6.1: a bit string cut short");
		}
		if (h->n == BITS_MAX) {
			return rd_fail(r, "6.1: a bit string of more than 37 bytes");
		}
		b = r->p[r->at++];
		h->g[h->n++] = (uint8_t)(b & 0x7Fu);
		if ((b & 0x80u) == 0u) {
			break;
		}
	}
	if (h->n > 1u && h->g[h->n - 1u] == 0u) {
		return rd_fail(r, "6.1: a bit string that is not the shortest");
	}
	return true;
}

static bool head_bit(const head *h, size_t k)
{
	return k / 7u < h->n && (h->g[k / 7u] & (1u << (k % 7u))) != 0u;
}

/* The highest bit set plus one; 0 when no bit is set. */
static size_t head_len(const head *h)
{
	size_t k = h->n * 7u;

	while (k > 0u && !head_bit(h, k - 1u)) {
		k--;
	}
	return k;
}

/* 6.1: a byte run. */
static bool rd_run(rd *r, kref_bytes *out)
{
	uint64_t len;

	if (!rd_varint(r, &len)) {
		return false;
	}
	if (len > r->n - r->at) {
		return rd_fail(r, "6.1: a byte run cut short");
	}
	out->p = r->p + r->at;
	out->n = (size_t)len;
	r->at += (size_t)len;
	return true;
}

static bool is_letter(uint8_t c)
{
	return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

/* 6.1: a name is 1 to 63 bytes, begins with a letter and holds only A-Z, a-z, 0-9, "_" and ".". */
static bool name_ok(const uint8_t *p, size_t n)
{
	size_t i;

	if (n < 1u || n > KREF_NAME_MAX || !is_letter(p[0])) {
		return false;
	}
	for (i = 1u; i < n; i++) {
		if (!is_letter(p[i]) && !(p[i] >= '0' && p[i] <= '9') && p[i] != '_' && p[i] != '.') {
			return false;
		}
	}
	return true;
}

static bool rd_name(rd *r, char out[KREF_NAME_MAX + 1u])
{
	kref_bytes b;

	if (!rd_run(r, &b)) {
		return false;
	}
	if (!name_ok(b.p, b.n)) {
		return rd_fail(r, "6.1: a name that breaks the rule for names");
	}
	memcpy(out, b.p, b.n);
	out[b.n] = '\0';
	return true;
}

static uint64_t unzigzag(uint64_t u)
{
	return (u >> 1) ^ (0u - (u & 1u));
}

/* ---- maps ---- */

kref_map *kref_map_create(size_t max_entities, size_t max_fields, size_t pool_bytes)
{
	kref_map *m;

	if (max_entities == 0u || max_fields == 0u || max_entities > SIZE_MAX / max_fields / sizeof(kref_val)) {
		return NULL;
	}
	m = calloc(1u, sizeof *m);
	if (m == NULL) {
		return NULL;
	}
	m->max_entities = max_entities;
	m->max_fields = max_fields;
	m->pool_cap = pool_bytes;
	m->held = calloc(max_entities, sizeof *m->held);
	m->cls = calloc(max_entities, sizeof *m->cls);
	m->val = calloc(max_entities * max_fields, sizeof *m->val);
	m->pool = malloc(pool_bytes > 0u ? pool_bytes : 1u);
	if (m->held == NULL || m->cls == NULL || m->val == NULL || m->pool == NULL) {
		kref_map_destroy(m);
		return NULL;
	}
	return m;
}

void kref_map_destroy(kref_map *m)
{
	if (m == NULL) {
		return;
	}
	free(m->held);
	free(m->cls);
	free(m->val);
	free(m->pool);
	free(m);
}

void kref_map_clear(kref_map *m)
{
	memset(m->held, 0, m->max_entities * sizeof *m->held);
	memset(m->cls, 0, m->max_entities * sizeof *m->cls);
	memset(m->val, 0, m->max_entities * m->max_fields * sizeof *m->val);
	m->level = 0u;
	m->number = 0u;
	m->base = 0u;
	m->tick = 0u;
	m->input = 0u;
	m->pool_used = 0u;
	m->vis_off = 0u;
	m->vis_len = 0u;
	m->vis_all = false;
}

/* Puts n bytes into the pool; *off is where. */
static kref_result pool_put(kref_map *m, const uint8_t *p, size_t n, uint32_t *off)
{
	if (n > m->pool_cap - m->pool_used || m->pool_used + n > UINT32_MAX) {
		return KREF_ROOM;
	}
	if (n > 0u) {
		memcpy(m->pool + m->pool_used, p, n);
	}
	*off = (uint32_t)m->pool_used;
	m->pool_used += n;
	return KREF_OK;
}

static kref_val *row_of(const kref_map *m, uint32_t e)
{
	return &m->val[(size_t)e * m->max_fields];
}

/* Entity e of src into dst, its bytes moved into dst's pool. */
static kref_result entity_copy(kref_map *dst, const kref_map *src, uint32_t e)
{
	const kref_val *from = row_of(src, e);
	kref_val *to = row_of(dst, e);
	kref_result r = KREF_OK;
	size_t f;

	dst->held[e] = true;
	dst->cls[e] = src->cls[e];
	for (f = 0u; f < src->max_fields && r == KREF_OK; f++) {
		to[f] = from[f];
		r = pool_put(dst, src->pool + from[f].off, from[f].len, &to[f].off);
	}
	return r;
}

/* The pool of dst holds only what dst holds, so that a chain of snapshots does not grow it. */
kref_result kref_map_copy(kref_map *dst, const kref_map *src)
{
	uint32_t e;
	kref_result r = KREF_OK;

	if (dst->max_entities != src->max_entities || dst->max_fields != src->max_fields) {
		return KREF_ROOM;
	}
	if (dst == src) {
		return KREF_OK;
	}
	kref_map_clear(dst);
	for (e = 0u; e < src->max_entities && r == KREF_OK; e++) {
		if (src->held[e]) {
			r = entity_copy(dst, src, e);
		}
	}
	if (r == KREF_OK) {
		r = pool_put(dst, src->pool + src->vis_off, src->vis_len, &dst->vis_off);
	}
	dst->vis_len = src->vis_len;
	dst->vis_all = src->vis_all;
	dst->level = src->level;
	dst->number = src->number;
	dst->base = src->base;
	dst->tick = src->tick;
	dst->input = src->input;
	return r;
}

const kref_val *kref_map_get(const kref_map *m, uint32_t e, uint32_t f)
{
	if (e >= m->max_entities || f >= m->max_fields || !m->held[e]) {
		return NULL;
	}
	return &row_of(m, e)[f];
}

kref_bytes kref_map_bytes(const kref_map *m, const kref_val *v)
{
	kref_bytes b;

	b.p = m->pool + v->off;
	b.n = v->len;
	return b;
}

kref_bytes kref_map_vis(const kref_map *m)
{
	kref_bytes b;

	b.p = m->pool + m->vis_off;
	b.n = m->vis_len;
	return b;
}

kref_result kref_map_set_vis(kref_map *map, kref_bytes vis)
{
	kref_result r = pool_put(map, vis.p, vis.n, &map->vis_off);

	if (r == KREF_OK) {
		map->vis_len = (uint32_t)vis.n;
		map->vis_all = false;
	}
	return r;
}

static bool bytes_eq(kref_bytes a, kref_bytes b)
{
	return a.n == b.n && (a.n == 0u || memcmp(a.p, b.p, a.n) == 0);
}

/* The number of fields of a held entity's class (the map's dimension when the class is not declared). */
static size_t fields_of(const kref_model *model, const kref_map *m, uint32_t e)
{
	const kref_class *c = kref_class_of(model, m->cls[e]);
	size_t n = c != NULL ? c->field_count : m->max_fields;

	return n < m->max_fields ? n : m->max_fields;
}

/* Where kref_map_equal says what differs. */
typedef struct report {
	char *why;
	size_t cap;
} report;

static void say(report to, const char *what, uint32_t e, size_t f)
{
	if (to.cap > 0u) {
		(void)snprintf(to.why, to.cap, "%s: entity %u field %u", what, (unsigned)e, (unsigned)f);
	}
}

static bool entity_equal(const kref_model *model, const kref_map *a, const kref_map *b, uint32_t e, report to)
{
	size_t f;
	size_t n;

	if (a->held[e] != b->held[e]) {
		say(to, "held in one map only", e, 0u);
		return false;
	}
	if (!a->held[e]) {
		return true;
	}
	if (a->cls[e] != b->cls[e]) {
		say(to, "classes differ", e, 0u);
		return false;
	}
	n = fields_of(model, a, e);
	for (f = 0u; f < n; f++) {
		const kref_val *x = &row_of(a, e)[f];
		const kref_val *y = &row_of(b, e)[f];

		if (x->v != y->v || !bytes_eq(kref_map_bytes(a, x), kref_map_bytes(b, y))) {
			say(to, "values differ", e, f);
			return false;
		}
	}
	return true;
}

bool kref_map_equal(const kref_model *model, const kref_map *a, const kref_map *b, char *why, size_t cap)
{
	report to;
	uint32_t e;

	to.why = why;
	to.cap = cap;
	if (a->max_entities != b->max_entities || a->max_fields != b->max_fields) {
		say(to, "the maps have other dimensions", 0u, 0u);
		return false;
	}
	for (e = 0u; e < a->max_entities; e++) {
		if (!entity_equal(model, a, b, e, to)) {
			return false;
		}
	}
	if (a->vis_all != b->vis_all || !bytes_eq(kref_map_vis(a), kref_map_vis(b))) {
		say(to, "vis differs", 0u, 0u);
		return false;
	}
	return true;
}

static uint64_t fnv(uint64_t h, const void *p, size_t n)
{
	const uint8_t *b = p;
	size_t i;

	for (i = 0u; i < n; i++) {
		h = (h ^ b[i]) * UINT64_C(0x100000001B3);
	}
	return h;
}

static uint64_t fnv64(uint64_t h, uint64_t v)
{
	uint8_t b[8];
	unsigned i;

	for (i = 0u; i < 8u; i++) {
		b[i] = (uint8_t)(v >> (8u * i));
	}
	return fnv(h, b, sizeof b);
}

uint64_t kref_map_hash(const kref_model *model, const kref_map *m, uint64_t h)
{
	uint32_t e;
	kref_bytes vis = kref_map_vis(m);

	h = fnv64(fnv64(fnv64(h, m->number), m->tick), m->input);
	for (e = 0u; e < m->max_entities; e++) {
		size_t f;
		size_t n;

		if (!m->held[e]) {
			continue;
		}
		h = fnv64(fnv64(h, e), m->cls[e]);
		n = fields_of(model, m, e);
		for (f = 0u; f < n; f++) {
			const kref_val *v = &row_of(m, e)[f];
			kref_bytes b = kref_map_bytes(m, v);

			h = fnv(fnv64(fnv64(h, v->v), b.n), b.p, b.n);
		}
	}
	h = fnv64(h, m->vis_all ? 1u : 0u);
	return fnv(fnv64(h, vis.n), vis.p, vis.n);
}

/* ---- declarations (7.1, 7.2, 7.3, 7.5) ---- */

kref_model *kref_model_create(uint64_t max_entities, size_t max_fields)
{
	kref_model *m;

	if (max_entities == 0u || max_entities > SIZE_MAX) {
		return NULL;
	}
	m = calloc(1u, sizeof *m);
	if (m == NULL) {
		return NULL;
	}
	m->max_entities = max_entities;
	m->baselines = kref_map_create((size_t)max_entities, max_fields, 1048576u);
	if (m->baselines == NULL) {
		free(m);
		return NULL;
	}
	return m;
}

void kref_model_destroy(kref_model *m)
{
	if (m == NULL) {
		return;
	}
	kref_map_destroy(m->baselines);
	free(m);
}

void kref_level(kref_model *m, uint64_t serial)
{
	m->level = serial;
	m->class_count = 0u;
	m->table_count = 0u;
	kref_map_clear(m->baselines);
}

const kref_class *kref_class_of(const kref_model *m, uint64_t number)
{
	size_t i;

	for (i = 0u; i < m->class_count; i++) {
		if (m->cls[i].number == number) {
			return &m->cls[i];
		}
	}
	return NULL;
}

const kref_table *kref_table_of(const kref_model *m, uint64_t number)
{
	size_t i;

	for (i = 0u; i < m->table_count; i++) {
		if (m->table[i].number == number) {
			return &m->table[i];
		}
	}
	return NULL;
}

static bool cstr_name_ok(const char *s)
{
	return name_ok((const uint8_t *)s, strlen(s));
}

/* 7.3: the checks of one field. */
static kref_result field_check(kref_model *m, const kref_field *f)
{
	if (!cstr_name_ok(f->name)) {
		return fail(m, "6.1: a field name that breaks the rule for names");
	}
	if (f->form > 2u) {
		return fail(m, "7.3: a form other than 0, 1 or 2");
	}
	if (f->form == 0u && f->enc == 3u && (f->param < 8u || f->param > 32u)) {
		return fail(m, "7.3: bits outside 8 to 32");
	}
	if (f->form == 0u && f->enc == 4u && kref_table_of(m, f->param) == NULL) {
		return fail(m, "7.3: a table number that has not been declared");
	}
	if (f->form == 2u && f->enc <= 1u && f->param > UINT32_MAX) {
		return fail(m, "7.3: a greatest length above 4294967295");
	}
	return KREF_OK;
}

/* 7.2: the checks of the class as a whole against the level. */
static kref_result class_level_check(kref_model *m, const kref_class *c)
{
	size_t i;

	if (c->number == 0u || c->number > 65535u) {
		return fail(m, "7.2: a class number of zero or above 65535");
	}
	if (!cstr_name_ok(c->name)) {
		return fail(m, "6.1: a class name that breaks the rule for names");
	}
	if (c->kind == 5u && c->rate == 0u) {
		return fail(m, "7.2: a rate of zero in a class of kind 5");
	}
	if (c->field_count > KREF_MAX_FIELDS) {
		return fail(m, "7.2: a field count above 255");
	}
	for (i = 0u; i < m->class_count; i++) {
		if (m->cls[i].number == c->number) {
			return fail(m, "7.2: a class number declared twice in one level");
		}
		if (strcmp(m->cls[i].name, c->name) == 0) {
			return fail(m, "7.2: two classes with the same name in one level");
		}
		if (c->kind == 4u && m->cls[i].kind == 4u) {
			return fail(m, "7.2: a second class of kind 4 in a level");
		}
	}
	return KREF_OK;
}

static kref_result class_check(kref_model *m, const kref_class *c)
{
	kref_result r = class_level_check(m, c);
	size_t i;
	size_t j;

	for (i = 0u; i < c->field_count && r == KREF_OK; i++) {
		r = field_check(m, &c->field[i]);
		for (j = 0u; j < i && r == KREF_OK; j++) {
			if (strcmp(c->field[i].name, c->field[j].name) == 0) {
				r = fail(m, "7.2: two fields of one class with the same name");
			}
		}
	}
	return r;
}

/* Declares the class in the free slot m->cls[m->class_count]. */
static kref_result class_commit(kref_model *m)
{
	kref_result r = class_check(m, &m->cls[m->class_count]);

	if (r == KREF_OK) {
		m->class_count++;
	}
	return r;
}

kref_result kref_class_add(kref_model *m, const kref_class *c)
{
	if (m->class_count == KREF_MAX_CLASSES) {
		return KREF_ROOM;
	}
	m->cls[m->class_count] = *c;
	return class_commit(m);
}

kref_result kref_table_add(kref_model *m, uint32_t number, const char *name, uint64_t entries, uint64_t length)
{
	kref_table *t;

	if (number == 0u || number > 65535u) {
		return fail(m, "7.5: a table number of zero or above 65535");
	}
	if (kref_table_of(m, number) != NULL) {
		return fail(m, "7.5: a table number declared twice in one level");
	}
	if (!cstr_name_ok(name)) {
		return fail(m, "7.5: a table name that breaks the rule for names");
	}
	if (m->table_count == KREF_MAX_TABLES) {
		return KREF_ROOM;
	}
	t = &m->table[m->table_count++];
	t->number = number;
	t->entries = entries;
	t->length = length;
	(void)snprintf(t->name, sizeof t->name, "%s", name);
	return KREF_OK;
}

static rd rd_of(kref_model *m, kref_bytes b)
{
	rd r;

	r.p = b.p;
	r.n = b.n;
	r.at = 0u;
	r.m = m;
	return r;
}

static bool rd_field(rd *r, kref_field *f)
{
	return rd_name(r, f->name) && rd_varint(r, &f->form) && rd_varint(r, &f->enc) && rd_varint(r, &f->param) &&
	       rd_varint(r, &f->flags);
}

kref_result kref_classdef(kref_model *m, kref_bytes body)
{
	rd r = rd_of(m, body);
	kref_class *c;
	uint64_t number;
	uint64_t count;
	uint32_t i;

	if (m->class_count == KREF_MAX_CLASSES) {
		return KREF_ROOM;
	}
	c = &m->cls[m->class_count];
	memset(c, 0, sizeof *c);
	if (!rd_varint(&r, &number) || !rd_varint(&r, &c->kind) || !rd_name(&r, c->name) || !rd_varint(&r, &c->rate) ||
	    !rd_varint(&r, &count)) {
		return KREF_PROTOCOL;
	}
	if (number == 0u || number > 65535u) {
		return fail(m, "7.2: a class number of zero or above 65535");
	}
	if (count > KREF_MAX_FIELDS) {
		return fail(m, "7.2: a field count above 255");
	}
	c->number = (uint32_t)number;
	c->field_count = (uint32_t)count;
	for (i = 0u; i < c->field_count; i++) {
		if (!rd_field(&r, &c->field[i])) {
			return KREF_PROTOCOL;
		}
	}
	return class_commit(m);
}

kref_result kref_tabledef(kref_model *m, kref_bytes body)
{
	rd r = rd_of(m, body);
	uint64_t number;
	uint64_t entries;
	uint64_t length;
	char name[KREF_NAME_MAX + 1u];

	if (!rd_varint(&r, &number) || !rd_name(&r, name) || !rd_varint(&r, &entries) || !rd_varint(&r, &length)) {
		return KREF_PROTOCOL;
	}
	if (number == 0u || number > 65535u) {
		return fail(m, "7.5: a table number of zero or above 65535");
	}
	return kref_table_add(m, (uint32_t)number, name, entries, length);
}

/* ---- records (8.2, 8.5) ---- */

/* 16: "event" of an entity class is not state: its start value is zero in every record. */
static bool is_event(const kref_class *c, size_t f)
{
	return c->kind == 1u && strcmp(c->field[f].name, "event") == 0;
}

/* Where a record starts: a row of a map, or zero in every field (src NULL); and where it goes. */
typedef struct start {
	const kref_map *src;
	uint32_t e;
} start;

typedef struct dest {
	kref_map *map;
	uint32_t e;
} dest;

/* 7.3: a form 0 value against its start. */
static kref_result value_int(rd *r, const kref_field *fd, uint64_t sv, uint64_t *v)
{
	uint64_t u;
	const kref_table *t;

	if (!rd_varint(r, &u)) {
		return KREF_PROTOCOL;
	}
	switch (fd->enc) {
	case 1u:
		*v = unzigzag(u);
		return KREF_OK;
	case 2u:
		*v = sv + unzigzag(u);
		return KREF_OK;
	case 3u:
		*v = (sv + unzigzag(u)) & ((UINT64_C(1) << fd->param) - 1u);
		return KREF_OK;
	case 4u:
		t = kref_table_of(r->m, fd->param);
		if (u != 0u && (t == NULL || u >= t->entries)) {
			return fail(r->m, "7.3: an index at or beyond the table's entries");
		}
		break;
	case 5u:
		if (u >= r->m->max_entities) {
			return fail(r->m, "7.3: an entity number at or above max_entities");
		}
		break;
	default:
		break;
	}
	*v = u;
	return KREF_OK;
}

/* 7.3: a form 2 value. */
static kref_result value_run(rd *r, const kref_field *fd, kref_map *out, kref_val *v)
{
	kref_bytes b;

	if (!rd_run(r, &b)) {
		return KREF_PROTOCOL;
	}
	if (fd->enc <= 1u && b.n > fd->param) {
		return fail(r->m, "7.3: a form 2 value longer than its param");
	}
	if (fd->enc == 1u && b.n > 0u && memchr(b.p, 0, b.n) != NULL) {
		return fail(r->m, "7.3: a text that holds a zero byte");
	}
	v->v = 0u;
	v->len = (uint32_t)b.n;
	return pool_put(out, b.p, b.n, &v->off);
}

static kref_result value_read(rd *r, const kref_field *fd, const kref_val *sv, kref_map *out, kref_val *v)
{
	if (fd->form == 2u) {
		return value_run(r, fd, out, v);
	}
	v->off = 0u;
	v->len = 0u;
	if (fd->form == 1u) {
		size_t i;

		if (r->n - r->at < 4u) {
			return fail(r->m, "7.3: a form 1 value cut short");
		}
		v->v = 0u;
		for (i = 0u; i < 4u; i++) {
			v->v |= (uint64_t)r->p[r->at++] << (8u * i);
		}
		return KREF_OK;
	}
	return value_int(r, fd, sv->v, &v->v);
}

/* The start value of field f, with its bytes moved into out's pool. */
static kref_result start_value(const kref_class *c, size_t f, const start *s, kref_map *out, kref_val *v)
{
	const kref_val *sv;

	memset(v, 0, sizeof *v);
	if (s->src == NULL || is_event(c, f)) {
		return KREF_OK;
	}
	sv = &row_of(s->src, s->e)[f];
	v->v = sv->v;
	v->len = sv->len;
	return pool_put(out, s->src->pool + sv->off, sv->len, &v->off);
}

/* 8.2: the values of a record of class c whose head is h, from start s, into entity d.e of d.map. */
static kref_result values_read(rd *r, const kref_class *c, const head *h, const start *s, dest d)
{
	kref_val row[KREF_MAX_FIELDS];
	kref_map *out = d.map;
	uint32_t e = d.e;
	size_t f;

	if (head_len(h) > 2u + c->field_count) {
		return fail(r->m, "8.2: a head bit beyond the fields of the class");
	}
	if (c->field_count > out->max_fields) {
		return KREF_ROOM;
	}
	for (f = 0u; f < c->field_count; f++) {
		kref_val sv;
		kref_result res = start_value(c, f, s, out, &sv);

		if (res == KREF_OK) {
			res = head_bit(h, 2u + f) ? value_read(r, &c->field[f], &sv, out, &row[f]) : KREF_OK;
		}
		if (res != KREF_OK) {
			return res;
		}
		if (!head_bit(h, 2u + f)) {
			row[f] = sv;
		}
	}
	memset(row_of(out, e), 0, out->max_fields * sizeof(kref_val));
	if (c->field_count > 0u) {
		memcpy(row_of(out, e), row, c->field_count * sizeof(kref_val));
	}
	out->held[e] = true;
	out->cls[e] = c->number;
	return KREF_OK;
}

static dest dest_of(kref_map *map, uint32_t e)
{
	dest d;

	d.map = map;
	d.e = e;
	return d;
}

/* A class of the kind given, by number. */
static const kref_class *class_kind(const kref_model *m, uint64_t number, uint64_t kind)
{
	const kref_class *c = kref_class_of(m, number);

	return c != NULL && c->kind == kind ? c : NULL;
}

kref_result kref_baseline(kref_model *m, kref_bytes body)
{
	rd r = rd_of(m, body);
	uint64_t e;
	uint64_t number;
	head h;
	const kref_class *c;
	start s = {NULL, 0u};
	kref_result res;

	if (!rd_varint(&r, &e) || !rd_varint(&r, &number) || !rd_bits(&r, &h)) {
		return KREF_PROTOCOL;
	}
	if (e == 0u || e >= m->max_entities) {
		return fail(m, "8.5: a baseline for entity number zero or at or above max_entities");
	}
	if (e >= m->baselines->max_entities) {
		return KREF_ROOM;
	}
	if (m->baselines->held[e]) {
		return fail(m, "8.5: a second baseline for the same entity number");
	}
	c = class_kind(m, number, 1u);
	if (c == NULL) {
		return fail(m, "8.5: a baseline for a class that is not of kind 1");
	}
	if (head_bit(&h, 0u) || head_bit(&h, 1u)) {
		return fail(m, "8.5: a baseline head with bit 0 or 1 set (this model's reading)");
	}
	res = values_read(&r, c, &h, &s, dest_of(m->baselines, (uint32_t)e));
	if (res == KREF_OK && !rd_end(&r)) {
		m->baselines->held[e] = false;
		return fail(m, "6.2: bytes after the record of a BASELINE");
	}
	return res;
}

/* ---- snapshots (8.1 to 8.4) ---- */

/* What a snapshot's records refer to. */
typedef struct snapctx {
	kref_model *m;
	const kref_map *base; /* NULL: no base */
	kref_map *out;
} snapctx;

/* 8.2: the player record of part 0. */
static kref_result player_record(rd *r, const snapctx *x)
{
	head h;
	uint64_t ref;
	const kref_class *c;
	start s = {NULL, 0u};

	if (!rd_bits(r, &h)) {
		return KREF_PROTOCOL;
	}
	if (head_bit(&h, 0u)) {
		return fail(x->m, "8.2: head bit 0 in a player record");
	}
	if (head_bit(&h, 1u)) {
		if (!rd_varint(r, &ref)) {
			return KREF_PROTOCOL;
		}
		if ((ref & 1u) != 0u) {
			return fail(x->m, "8.2: a ref in a player record that refers to a baseline");
		}
		c = class_kind(x->m, ref >> 1, 2u);
		if (c == NULL) {
			return fail(x->m, "8.2: a class number that is not declared or is of the wrong kind");
		}
		return values_read(r, c, &h, &s, dest_of(x->out, 0u));
	}
	if (x->base == NULL || !x->base->held[0]) {
		return fail(x->m, "8.2: a player record without head bit 1 in a snapshot with no base");
	}
	s.src = x->base;
	c = kref_class_of(x->m, x->base->cls[0]);
	return c != NULL ? values_read(r, c, &h, &s, dest_of(x->out, 0u)) : KREF_BASE_CLASS;
}

static bool base_holds(const snapctx *x, uint32_t e)
{
	return x->base != NULL && x->base->held[e];
}

/* 8.2, 8.5: an entity record with head bit 1: its class and where it starts. */
static kref_result entity_ref(rd *r, const snapctx *x, uint32_t e, const kref_class **c, start *s)
{
	uint64_t ref;
	const kref_map *bl = x->m->baselines;

	if (!rd_varint(r, &ref)) {
		return KREF_PROTOCOL;
	}
	*c = class_kind(x->m, ref >> 1, 1u);
	if (*c == NULL) {
		return fail(x->m, "8.2: a class number that is not declared or is of the wrong kind");
	}
	s->src = NULL;
	if ((ref & 1u) != 0u) {
		if (e >= bl->max_entities || !bl->held[e] || bl->cls[e] != (*c)->number) {
			return fail(x->m, "8.2: a ref to a baseline the client does not hold for that entity and class");
		}
		s->src = bl;
		s->e = e;
	}
	return KREF_OK;
}

/* 8.2: one entity record of entity e, whose step has been read. */
static kref_result entity_record(rd *r, const snapctx *x, uint32_t e)
{
	head h;
	const kref_class *c;
	start s = {NULL, 0u};
	kref_result res;

	if (!rd_bits(r, &h)) {
		return KREF_PROTOCOL;
	}
	if (head_bit(&h, 0u)) {
		if (head_len(&h) > 1u) {
			return fail(x->m, "8.2: head bit 0 together with another bit");
		}
		if (!base_holds(x, e)) {
			return fail(x->m, "8.2: a removal for an entity the base does not hold");
		}
		x->out->held[e] = false;
		return KREF_OK;
	}
	if (head_bit(&h, 1u)) {
		res = entity_ref(r, x, e, &c, &s);
		return res == KREF_OK ? values_read(r, c, &h, &s, dest_of(x->out, e)) : res;
	}
	if (!base_holds(x, e)) {
		return fail(x->m, "8.2: a record without head bit 1 for an entity the base does not hold");
	}
	c = kref_class_of(x->m, x->base->cls[e]);
	s.src = x->base;
	s.e = e;
	return c != NULL ? values_read(r, c, &h, &s, dest_of(x->out, e)) : KREF_BASE_CLASS;
}

/* The head of one part (8.1). */
typedef struct part {
	kref_bytes body;
	uint64_t level;
	uint64_t number;
	uint64_t base;
	uint64_t tick;
	uint64_t index;
	bool last;
	size_t at;           /* where the rest of the body begins */
	uint64_t lo;         /* the lowest and highest entity numbers of its records; lo above hi when none */
	uint64_t hi;
} part;

/* 6.5, 8.3: a part of another level is not read beyond its serial, and one whose base is not held not beyond
   its level, number and base. */
static kref_result part_ident(rd *r, const kref_map *base, part *p)
{
	kref_model *m = r->m;

	if (!rd_varint(r, &p->level)) {
		return KREF_PROTOCOL;
	}
	if (p->level != m->level) {
		m->why = "8.1: a SNAP of another level";
		return KREF_NOT_HELD;
	}
	if (!rd_varint(r, &p->number) || !rd_varint(r, &p->base)) {
		return KREF_PROTOCOL;
	}
	if (p->number == 0u) {
		return fail(m, "8.1: a SNAP numbered 0");
	}
	if (p->base != 0u &&
	    (p->base >= p->number || base == NULL || base->level != p->level || base->number != p->number - p->base)) {
		m->why = "8.3: a SNAP whose base the client does not hold";
		return KREF_NOT_HELD;
	}
	return KREF_OK;
}

static kref_result part_head(kref_model *m, kref_bytes body, const kref_map *base, part *p)
{
	rd r = rd_of(m, body);
	uint64_t pf;
	kref_result res = part_ident(&r, base, p);

	if (res != KREF_OK) {
		return res;
	}
	if (!rd_varint(&r, &p->tick) || !rd_varint(&r, &pf)) {
		return KREF_PROTOCOL;
	}
	p->body = body;
	p->index = pf >> 1;
	p->last = (pf & 1u) != 0u;
	p->at = r.at;
	p->lo = UINT64_MAX;
	p->hi = 0u;
	return KREF_OK;
}

/* 8.1: part 0's input, player record and vis. */
static kref_result part_zero(rd *r, const snapctx *x)
{
	kref_bytes vis;
	kref_result res;

	if (!rd_varint(r, &x->out->input)) {
		return KREF_PROTOCOL;
	}
	res = player_record(r, x);
	if (res != KREF_OK) {
		return res;
	}
	if (!rd_run(r, &vis)) {
		return KREF_PROTOCOL;
	}
	if (vis.n > 0u) {
		return kref_map_set_vis(x->out, vis);
	}
	if (x->base == NULL) {
		x->out->vis_len = 0u;
		x->out->vis_all = true;
	}
	return KREF_OK;
}

/* 8.1, 8.2: the records of one part. */
static kref_result part_apply(const snapctx *x, part *p)
{
	rd r = rd_of(x->m, p->body);
	uint64_t e = 0u;
	kref_result res = KREF_OK;

	r.at = p->at;
	if (p->index == 0u) {
		res = part_zero(&r, x);
	}
	while (res == KREF_OK && !rd_end(&r)) {
		uint64_t step;

		if (!rd_varint(&r, &step)) {
			return KREF_PROTOCOL;
		}
		if (step == 0u) {
			return fail(x->m, "8.2: a step of zero");
		}
		if (step >= x->m->max_entities - e) {
			return fail(x->m, "7.6: an entity number at or above max_entities");
		}
		e += step;
		if (e >= x->out->max_entities) {
			return KREF_ROOM;
		}
		p->lo = p->lo < e ? p->lo : e;
		p->hi = e;
		res = entity_record(&r, x, (uint32_t)e);
	}
	return res;
}

/* 8.4: the parts given are of one snapshot, numbered once each, none above the last. */
static kref_result parts_agree(kref_model *m, const part *p, size_t n)
{
	size_t i;
	size_t j;

	for (i = 0u; i < n; i++) {
		if (p[i].level != p[0].level || p[i].number != p[0].number) {
			return fail(m, "8.4: the parts given are not of one snapshot");
		}
		if (p[i].base != p[0].base || p[i].tick != p[0].tick) {
			return fail(m, "8.4: parts of one snapshot that differ in base or tick");
		}
		for (j = 0u; j < n; j++) {
			if (j != i && p[j].index == p[i].index) {
				return fail(m, "8.4: two parts with the same part number");
			}
			if (p[j].last && p[i].index > p[j].index) {
				return fail(m, "8.4: a part numbered above the one marked last");
			}
		}
	}
	return KREF_OK;
}

/* 8.4: every part from zero to the one marked last is given. */
static bool parts_complete(const part *p, size_t n)
{
	size_t i;

	for (i = 0u; i < n; i++) {
		if (p[i].last) {
			return p[i].index == n - 1u;
		}
	}
	return false;
}

/* 8.4: the entity numbers of a later part are all higher than those of an earlier part. */
static kref_result parts_ordered(kref_model *m, const part *p, size_t n)
{
	size_t i;
	size_t j;

	for (i = 0u; i < n; i++) {
		for (j = 0u; j < n; j++) {
			if (p[i].index < p[j].index && p[i].lo <= p[i].hi && p[j].lo <= p[j].hi && p[i].hi >= p[j].lo) {
				return fail(m, "8.4: parts whose entity numbers are not in the order of their part numbers");
			}
		}
	}
	return KREF_OK;
}

/* out holds what the base holds, or nothing; "event" is zero for every entity without a record (16). */
static kref_result snap_begin(const snapctx *x, const part *p)
{
	uint32_t e;

	if (x->base != NULL) {
		if (kref_map_copy(x->out, x->base) != KREF_OK) {
			return KREF_ROOM;
		}
	} else {
		kref_map_clear(x->out);
	}
	for (e = 0u; e < x->out->max_entities; e++) {
		const kref_class *c = x->out->held[e] ? kref_class_of(x->m, x->out->cls[e]) : NULL;
		size_t f;

		for (f = 0u; c != NULL && f < c->field_count && f < x->out->max_fields; f++) {
			if (is_event(c, f)) {
				row_of(x->out, e)[f].v = 0u;
			}
		}
	}
	x->out->level = p->level;
	x->out->number = p->number;
	x->out->base = x->base != NULL ? x->base->number : 0u;
	x->out->tick = p->tick;
	return KREF_OK;
}

static kref_result parts_read(kref_model *m, const kref_map *base, const kref_bytes *parts, size_t n, part *p)
{
	size_t i;
	kref_result r = KREF_OK;

	if (n == 0u) {
		return KREF_INCOMPLETE;
	}
	if (n > KREF_MAX_PARTS) {
		return KREF_ROOM;
	}
	for (i = 0u; i < n && r == KREF_OK; i++) {
		r = part_head(m, parts[i], base, &p[i]);
	}
	return r == KREF_OK ? parts_agree(m, p, n) : r;
}

kref_result kref_snap_apply(kref_model *m, const kref_map *base, const kref_bytes *parts, size_t n, kref_map *out)
{
	part p[KREF_MAX_PARTS];
	snapctx x;
	size_t i;
	kref_result r = parts_read(m, base, parts, n, p);

	if (r == KREF_OK && !parts_complete(p, n)) {
		m->why = "8.4: a part of the snapshot is missing";
		r = KREF_INCOMPLETE;
	}
	if (r != KREF_OK) {
		return r;
	}
	x.m = m;
	x.base = p[0].base != 0u ? base : NULL;
	x.out = out;
	r = snap_begin(&x, &p[0]);
	for (i = 0u; i < n && r == KREF_OK; i++) {
		r = part_apply(&x, &p[i]);
	}
	return r == KREF_OK ? parts_ordered(m, p, n) : r;
}

bool kref_must_keep(uint64_t held, uint64_t newest_seen, uint64_t history)
{
	return newest_seen <= held || newest_seen - held <= history;
}

/* ---- the wire values of a game's rows (7.3, 14.3) ---- */

static uint64_t step_of(uint64_t s)
{
	return s == 0u ? 1u : s;
}

/* The width in bytes of an integer member, and whether it is signed. */
static size_t int_width(kref_ctype ct, bool *is_signed)
{
	*is_signed = ct == KREF_CT_I8 || ct == KREF_CT_I16 || ct == KREF_CT_I32 || ct == KREF_CT_I64;
	switch (ct) {
	case KREF_CT_I8:
	case KREF_CT_U8:
		return 1u;
	case KREF_CT_I16:
	case KREF_CT_U16:
		return 2u;
	case KREF_CT_I32:
	case KREF_CT_U32:
		return 4u;
	default:
		return 8u;
	}
}

/* The integer member at p (little-endian, as every platform of the tests is), as a two's complement 64-bit value;
   *neg when it is below zero. */
static uint64_t member_int(kref_ctype ct, const uint8_t *p, bool *neg)
{
	bool is_signed;
	size_t w = int_width(ct, &is_signed);
	uint64_t u = 0u;
	size_t i;

	for (i = 0u; i < w; i++) {
		u |= (uint64_t)p[i] << (8u * i);
	}
	*neg = is_signed && (u >> (8u * w - 1u)) != 0u;
	if (*neg && w < 8u) {
		u |= ~((UINT64_C(1) << (8u * w)) - 1u);
	}
	return u;
}

/* 14.3: a scaled float cut toward zero to an integer of 64 bits. */
static kref_result cut(double x, uint64_t *v)
{
	if (!isfinite(x) || x < -9223372036854775808.0 || x >= 9223372036854775808.0) {
		return KREF_RANGE;
	}
	*v = (uint64_t)(int64_t)x;
	return KREF_OK;
}

/* A float member: a fixed-point field, an angle as a fraction of a turn, or a form 1 field. */
static kref_result wire_float(const kref_field *fd, const kref_member *mb, const uint8_t *p, uint64_t *v)
{
	float f;
	uint32_t bits;
	kref_result r;

	memcpy(&f, p, sizeof f);
	if (fd->form == 1u) {
		memcpy(&bits, &f, sizeof bits);
		*v = bits;
		return KREF_OK;
	}
	if (fd->form != 0u || fd->enc > 3u) {
		return KREF_ROOM;
	}
	if (fd->enc == 3u) {
		if (mb->ctype != KREF_CT_F32_DEG) {
			return KREF_ROOM;
		}
		r = cut((double)f * (double)(UINT64_C(1) << fd->param) / 360.0, v);
		*v &= (UINT64_C(1) << fd->param) - 1u;
		return r;
	}
	r = cut((double)f * (double)step_of(fd->param), v);
	if (r == KREF_OK && fd->enc == 0u && (int64_t)*v < 0) {
		return KREF_RANGE;
	}
	return r;
}

/* An integer member held at its field's own step. */
static kref_result wire_int(const kref_field *fd, const kref_member *mb, const uint8_t *p, uint64_t *v)
{
	bool neg;

	if (fd->form != 0u) {
		return KREF_ROOM;
	}
	*v = member_int(mb->ctype, p, &neg);
	if (fd->enc == 3u) {
		if (mb->scale != fd->param) {
			return KREF_ROOM;
		}
		*v &= (UINT64_C(1) << fd->param) - 1u;
		return KREF_OK;
	}
	if (fd->enc <= 2u && step_of(mb->scale) != step_of(fd->param)) {
		return KREF_ROOM;
	}
	if (fd->enc >= 4u && step_of(mb->scale) != 1u) {
		return KREF_ROOM;
	}
	return neg && fd->enc != 1u && fd->enc != 2u ? KREF_RANGE : KREF_OK;
}

static kref_result wire_bytes(const kref_field *fd, const uint8_t *p, kref_map *map, kref_val *out)
{
	uint32_t len;

	if (fd->form != 2u) {
		return KREF_ROOM;
	}
	memcpy(&len, p, sizeof len);
	if (len > fd->param) {
		return KREF_RANGE;
	}
	out->len = len;
	return pool_put(map, p + sizeof len, len, &out->off);
}

static kref_result wire_of(const kref_field *fd, const kref_member *mb, const uint8_t *row, kref_map *map,
                           kref_val *out)
{
	const uint8_t *p = row + mb->offset;

	memset(out, 0, sizeof *out);
	switch (mb->ctype) {
	case KREF_CT_BYTES:
		return wire_bytes(fd, p, map, out);
	case KREF_CT_F32:
	case KREF_CT_F32_DEG:
		return wire_float(fd, mb, p, &out->v);
	default:
		return wire_int(fd, mb, p, &out->v);
	}
}

kref_result kref_map_set_row(kref_map *map, uint32_t e, const kref_class *c, const kref_member *members,
                             const void *row)
{
	kref_val *dst;
	size_t f;

	if (e >= map->max_entities || c->field_count > map->max_fields) {
		return KREF_ROOM;
	}
	dst = row_of(map, e);
	memset(dst, 0, map->max_fields * sizeof *dst);
	for (f = 0u; f < c->field_count; f++) {
		kref_result r = wire_of(&c->field[f], &members[f], row, map, &dst[f]);

		if (r != KREF_OK) {
			return r;
		}
	}
	map->held[e] = true;
	map->cls[e] = c->number;
	return KREF_OK;
}
