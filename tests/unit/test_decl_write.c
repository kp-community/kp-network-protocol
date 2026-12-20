/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.decl_write: the declaration writer of kpnp/codec/decl.h (kpnp_decl_cursor_init, kpnp_decl_write_next). The
   declarations of Appendix A.2 are handed out by accessors, written message by message and read back with the
   readers; the same stream comes out of every window size; limits and accessor errors leave the cursor where it
   was. Expected values are worked out in this file (sizes, orders), apart from the writer. */

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_count.h"
#include "kpnp/codec/decl.h"
#include "kpnp_test_a2.h"
#include "kpnp_test_arena.h"
#include "kpnp_test_rand.h"
#include "kpnp_test_result.h"
#include "kpnp_test_row.h"

#define MAX_ENTITIES 2048u
#define MAN_MAX 400u
#define LIST_MAX 24u
#define STREAM_CAP (256u * 1024u)
#define WIN_CAP (32u * 1024u)
#define BIG_MESSAGE 4096u
#define BIG_MANIFEST (1024u * 1024u)

/* ---- the declarations a set hands out, and the accessors over them ---- */

typedef struct model {
	kpnp_level level;
	size_t nman;
	kpnp_manifest_item man[MAN_MAX];
	size_t ntab;
	kpnp_tabledef tab[LIST_MAX];
	size_t nval;
	kpnp_tableset val[LIST_MAX];
	size_t ncls;
	const kpnp_class *cls[LIST_MAX];
	size_t nbase;
	kpnp_baseline_item base[LIST_MAX];
	size_t calls;     /* accessor calls made */
	size_t fail_at;   /* the call (counted from 0) that fails, once */
	kpnp_result fail; /* with this */
} model;

static model g_m;
static kpnp_a2 g_a2;
static uint8_t g_block[KPNP_A2_ARENA_BYTES * 8u];
static kpnp_arena g_arena;
static kpnp_rec_ctx g_ctx;

/* Whether this call is the one to fail. */
static bool failing(model *m)
{
	bool f = m->calls == m->fail_at;

	m->calls++;
	if (f) {
		m->fail_at = SIZE_MAX;
	}
	return f;
}

static kpnp_result manifest_at(void *user, size_t i, kpnp_manifest_item *out)
{
	model *m = (model *)user;

	if (failing(m)) {
		return m->fail;
	}
	*out = m->man[i];
	return KPNP_OK;
}

static kpnp_result table_at(void *user, size_t i, kpnp_tabledef *out)
{
	model *m = (model *)user;

	if (failing(m)) {
		return m->fail;
	}
	*out = m->tab[i];
	return KPNP_OK;
}

static kpnp_result value_at(void *user, size_t i, kpnp_tableset *out)
{
	model *m = (model *)user;

	if (failing(m)) {
		return m->fail;
	}
	*out = m->val[i];
	return KPNP_OK;
}

static kpnp_result class_at(void *user, size_t i, const kpnp_class **out)
{
	model *m = (model *)user;

	if (failing(m)) {
		return m->fail;
	}
	*out = m->cls[i];
	return KPNP_OK;
}

static kpnp_result baseline_at(void *user, size_t i, kpnp_baseline_item *out)
{
	model *m = (model *)user;

	if (failing(m)) {
		return m->fail;
	}
	*out = m->base[i];
	return KPNP_OK;
}

static kpnp_decl_set set_of(model *m, uint64_t max_message, uint64_t max_manifest)
{
	kpnp_decl_set s;

	memset(&s, 0, sizeof s);
	s.size = (uint32_t)sizeof s;
	s.max_message = max_message;
	s.max_manifest = max_manifest;
	s.level = &m->level;
	s.user = m;
	s.manifest_count = m->nman;
	s.table_count = m->ntab;
	s.value_count = m->nval;
	s.class_count = m->ncls;
	s.baseline_count = m->nbase;
	s.manifest_at = manifest_at;
	s.table_at = table_at;
	s.value_at = value_at;
	s.class_at = class_at;
	s.baseline_at = baseline_at;
	return s;
}

static void setup(void)
{
	kpnp_arena_config cfg = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_block, sizeof g_block), NULL);
	kpnp_manifest_iter it;
	kpnp_manifest_item item;
	kpnp_tableset ts;
	uint32_t n;

	memset(&g_m, 0, sizeof g_m);
	memset(&g_a2, 0, sizeof g_a2);
	kpnp_a2_init(&g_a2);
	kpnp_test_arena_start(&g_arena);
	TEST_ASSERT(kpnp_arena_init(&g_arena, &cfg) == KPNP_OK);
	TEST_ASSERT(kpnp_a2_compile(&g_a2, &g_arena) == KPNP_OK);
	memset(&g_ctx, 0, sizeof g_ctx);
	g_ctx.size = (uint32_t)sizeof g_ctx;
	g_ctx.max_entities = MAX_ENTITIES;
	g_ctx.user = &g_a2;
	g_ctx.class_of = kpnp_a2_class_of;
	g_ctx.start_of = kpnp_a2_start_of;

	g_m.level.size = (uint32_t)sizeof g_m.level;
	TEST_ASSERT(kpnp_level_read(kpnp_a2_level_body(), MAX_ENTITIES, &g_m.level) == KPNP_OK);
	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	memset(&item, 0, sizeof item);
	item.size = (uint32_t)sizeof item;
	TEST_ASSERT(kpnp_manifest_begin(&it, kpnp_a2_manifest_body()) == KPNP_OK);
	TEST_ASSERT(kpnp_manifest_next(&it, &item) == KPNP_OK);
	g_m.man[0] = item;
	g_m.nman = 1u;
	for (n = 1u; n <= KPNP_A2_TABLES; n++) {
		g_m.tab[n - 1u] = g_a2.table[n];
	}
	g_m.ntab = KPNP_A2_TABLES;
	memset(&ts, 0, sizeof ts);
	ts.size = (uint32_t)sizeof ts;
	TEST_ASSERT(kpnp_tableset_read(kpnp_a2_tableset_body(), &g_a2.env, &ts) == KPNP_OK);
	g_m.val[0] = ts;
	g_m.nval = 1u;
	for (n = 1u; n <= KPNP_A2_CLASSES; n++) {
		TEST_ASSERT(g_a2.cls[n] != NULL);
		g_m.cls[n - 1u] = g_a2.cls[n];
	}
	g_m.ncls = KPNP_A2_CLASSES;
	g_m.base[0].size = (uint32_t)sizeof g_m.base[0];
	g_m.base[0].entity = kpnp_entity_of(5u);
	g_m.base[0].cls = g_a2.cls[1];
	g_m.base[0].row = g_a2.baseline;
	g_m.nbase = 1u;
	g_m.fail_at = SIZE_MAX;
	g_m.fail = KPNP_E_NOMEM;
}

/* ---- the stream a set is written as ---- */

/* Each message as its type (one byte), its length (four bytes, little-endian) and its body. */
typedef struct stream {
	uint8_t b[STREAM_CAP];
	size_t n;
	size_t count;
} stream;

static stream g_ref;
static stream g_got;
static uint8_t g_win[WIN_CAP];

static void stream_add(stream *st, uint64_t type, const uint8_t *p, size_t len)
{
	size_t i;

	TEST_ASSERT(len <= STREAM_CAP - st->n - 5u);
	st->b[st->n++] = (uint8_t)type;
	for (i = 0u; i < 4u; i++) {
		st->b[st->n++] = (uint8_t)(len >> (8u * i));
	}
	memcpy(st->b + st->n, p, len);
	st->n += len;
	st->count++;
}

/* The message at *pos: false at the end. */
static bool stream_next(const stream *st, size_t *pos, uint32_t *type, kpnp_span *body)
{
	size_t len = 0u;
	size_t i;

	if (*pos >= st->n) {
		return false;
	}
	*type = st->b[(*pos)++];
	for (i = 0u; i < 4u; i++) {
		len |= (size_t)st->b[(*pos)++] << (8u * i);
	}
	*body = kpnp_span_of(st->b + *pos, len);
	*pos += len;
	return true;
}

static bool stream_same(const stream *a, const stream *b)
{
	return a->n == b->n && a->count == b->count && memcmp(a->b, b->b, a->n) == 0;
}

static bool cursor_same(const kpnp_decl_cursor *a, const kpnp_decl_cursor *b)
{
	return a->size == b->size && a->phase == b->phase && a->next == b->next;
}

/* Writes the whole set into st through a window of win bytes that grows by a quarter and one byte each time the
   writer says KPNP_E_BUFFER, which must leave the cursor and *len as they were. A failing accessor (KPNP_E_NOMEM) is
   tried again, as the caller of a session would; the tries are counted in *retries. Every body is at most
   max_message. Returns the first other result that is not KPNP_OK. */
static kpnp_result drain(const kpnp_decl_set *s, size_t win, stream *st, size_t *retries)
{
	kpnp_decl_cursor cur;
	size_t w = win;

	memset(st, 0, sizeof *st);
	cur.size = (uint32_t)sizeof cur;
	TEST_ASSERT(kpnp_decl_cursor_init(&cur) == KPNP_OK);
	for (;;) {
		kpnp_decl_cursor before = cur;
		kpnp_msg_type type = kpnp_msg_type_of(KPNP_MSG_PAD);
		size_t len = 99u;
		kpnp_result r = kpnp_decl_write_next(s, &cur, &type, kpnp_mspan_of(g_win, w), &len);

		if (r == KPNP_E_BUFFER || r == KPNP_E_NOMEM) {
			TEST_CHECK(cursor_same(&before, &cur) && len == 0u);
			if (r == KPNP_E_NOMEM) {
				if (retries != NULL) {
					(*retries)++;
				}
			} else {
				w += 1u + w / 4u;
				TEST_ASSERT(w <= WIN_CAP);
			}
			continue;
		}
		if (r == KPNP_EMPTY) {
			TEST_CHECK(len == 0u);
			return KPNP_OK;
		}
		if (r != KPNP_OK) {
			TEST_CHECK(cursor_same(&before, &cur) && len == 0u);
			return r;
		}
		TEST_ASSERT(len <= w && len <= s->max_message);
		stream_add(st, type.v, g_win, len);
	}
}

/* ---- A.2 ---- */

/* A.2's expected messages in order: type and body. */
typedef struct expect {
	uint32_t type;
	kpnp_span body;
} expect;

static size_t a2_expected(expect *e)
{
	size_t n = 0u;
	uint32_t i;

	e[n].type = KPNP_MSG_LEVEL;
	e[n++].body = kpnp_a2_level_body();
	e[n].type = KPNP_MSG_MANIFEST;
	e[n++].body = kpnp_a2_manifest_body();
	for (i = 1u; i <= KPNP_A2_TABLES; i++) {
		e[n].type = KPNP_MSG_TABLEDEF;
		e[n++].body = kpnp_a2_tabledef_body(i);
	}
	for (i = 1u; i <= KPNP_A2_CLASSES; i++) {
		e[n].type = KPNP_MSG_CLASSDEF;
		e[n++].body = kpnp_a2_classdef_body(i);
	}
	e[n].type = KPNP_MSG_TABLESET;
	e[n++].body = kpnp_a2_tableset_body();
	e[n].type = KPNP_MSG_BASELINE;
	e[n++].body = kpnp_a2_baseline_body();
	return n;
}

#define A2_MESSAGES (1u + 1u + KPNP_A2_TABLES + KPNP_A2_CLASSES + 1u + 1u)

/* The length of the shortest varint of v, counted here apart from the library's kpnp_varint_size: an oracle
   for the sizes of the bodies. */
static size_t varint_len(uint64_t v)
{
	size_t n = 1u;

	while (v >= 0x80u) {
		v >>= 7;
		n++;
	}
	return n;
}

static size_t entry_len(const kpnp_manifest_item *e)
{
	return 1u + e->path.len + varint_len(e->file_size) + 32u + varint_len(e->flags);
}

/* ---- reading a stream back against the model ---- */

/* Where the read-back is in the model's lists: the next item of each. */
typedef struct progress {
	size_t man, tab, val, cls, base;
	size_t bodies; /* messages read */
	size_t man_bodies;
} progress;

static bool name_is(const kpnp_name *a, const kpnp_name *b)
{
	return a->len == b->len && memcmp(a->text, b->text, a->len) == 0;
}

/* Whether two compiled classes hold the same declaration: head and every field. */
static bool class_same(const kpnp_class *a, const kpnp_class *b)
{
	kpnp_classdef x;
	kpnp_classdef y;
	size_t i;

	memset(&x, 0, sizeof x);
	x.size = (uint32_t)sizeof x;
	y = x;
	if (kpnp_class_info(a, &x) != KPNP_OK || kpnp_class_info(b, &y) != KPNP_OK || x.id.v != y.id.v ||
	    x.kind != y.kind || x.rate != y.rate || x.field_count != y.field_count || !name_is(&x.name, &y.name)) {
		return false;
	}
	for (i = 0u; i < x.field_count; i++) {
		kpnp_fielddef f;
		kpnp_fielddef g;

		memset(&f, 0, sizeof f);
		f.size = (uint32_t)sizeof f;
		g = f;
		if (kpnp_class_field(a, i, &f) != KPNP_OK || kpnp_class_field(b, i, &g) != KPNP_OK || f.form != g.form ||
		    f.enc != g.enc || f.param != g.param || f.flags != g.flags || !name_is(&f.name, &g.name)) {
			return false;
		}
	}
	return true;
}

static void read_back_manifest(const model *m, kpnp_span body, progress *pr)
{
	kpnp_manifest_iter it;
	kpnp_manifest_item e;

	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	memset(&e, 0, sizeof e);
	e.size = (uint32_t)sizeof e;
	CHECK_R(kpnp_manifest_begin(&it, body), KPNP_OK);
	while (kpnp_manifest_next(&it, &e) == KPNP_OK) {
		const kpnp_manifest_item *w;

		TEST_ASSERT(pr->man < m->nman);
		w = &m->man[pr->man];
		TEST_CHECK(kpnp_manifest_path_eq(&e.path, &w->path) && e.file_size == w->file_size && e.flags == w->flags);
		TEST_CHECK(memcmp(e.hash.b, w->hash.b, sizeof e.hash.b) == 0);
		pr->man++;
	}
	pr->man_bodies++;
}

static void read_back_class(const model *m, kpnp_span body, progress *pr)
{
	static uint8_t scratch[KPNP_A2_ARENA_BYTES * 8u];
	kpnp_arena arena;
	kpnp_arena_config cfg = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(scratch, sizeof scratch), NULL);
	const kpnp_class *c = NULL;

	kpnp_test_arena_start(&arena);
	TEST_ASSERT(kpnp_arena_init(&arena, &cfg) == KPNP_OK);
	CHECK_R(kpnp_classdef_read(body, &g_a2.env, &arena, &c), KPNP_OK);
	TEST_ASSERT(pr->cls < m->ncls);
	TEST_CHECK(c != NULL && class_same(c, m->cls[pr->cls]));
	pr->cls++;
}

static void read_back_baseline(const model *m, kpnp_span body, progress *pr)
{
	kpnp_record rec;
	kpnp_wval row[KPNP_CLASS_MAX_FIELDS];
	kpnp_classdef info;

	memset(&rec, 0, sizeof rec);
	rec.size = (uint32_t)sizeof rec;
	CHECK_R(kpnp_baseline_read(body, &g_ctx, &rec, row), KPNP_OK);
	TEST_ASSERT(pr->base < m->nbase);
	TEST_CHECK(rec.entity.v == m->base[pr->base].entity.v);
	memset(&info, 0, sizeof info);
	info.size = (uint32_t)sizeof info;
	TEST_CHECK(kpnp_class_info(m->base[pr->base].cls, &info) == KPNP_OK && rec.class_id.v == info.id.v);
	TEST_CHECK(kpnp_test_rows_equal(m->base[pr->base].cls, row, m->base[pr->base].row));
	pr->base++;
}

/* One message of a stream, read with the reader of its type and compared with the next item of the model's list. */
static void read_back_one(const model *m, uint32_t type, kpnp_span body, progress *pr)
{
	kpnp_level lv;
	kpnp_tabledef td;
	kpnp_tableset ts;

	pr->bodies++;
	switch (type) {
	case KPNP_MSG_LEVEL:
		memset(&lv, 0, sizeof lv);
		lv.size = (uint32_t)sizeof lv;
		CHECK_R(kpnp_level_read(body, MAX_ENTITIES, &lv), KPNP_OK);
		TEST_CHECK(lv.serial.v == m->level.serial.v && lv.tick_usec == m->level.tick_usec &&
		           lv.map.n == m->level.map.n);
		break;
	case KPNP_MSG_MANIFEST:
		read_back_manifest(m, body, pr);
		break;
	case KPNP_MSG_TABLEDEF:
		memset(&td, 0, sizeof td);
		td.size = (uint32_t)sizeof td;
		CHECK_R(kpnp_tabledef_read(body, KPNP_CLIENT_LIMIT_MAX, &td), KPNP_OK);
		TEST_ASSERT(pr->tab < m->ntab);
		TEST_CHECK(td.id.v == m->tab[pr->tab].id.v && name_is(&td.name, &m->tab[pr->tab].name));
		TEST_CHECK(td.entries == m->tab[pr->tab].entries && td.length == m->tab[pr->tab].length);
		pr->tab++;
		break;
	case KPNP_MSG_CLASSDEF:
		read_back_class(m, body, pr);
		break;
	case KPNP_MSG_TABLESET:
		memset(&ts, 0, sizeof ts);
		ts.size = (uint32_t)sizeof ts;
		CHECK_R(kpnp_tableset_read(body, &g_a2.env, &ts), KPNP_OK);
		TEST_ASSERT(pr->val < m->nval);
		TEST_CHECK(ts.table.v == m->val[pr->val].table.v && ts.index == m->val[pr->val].index);
		TEST_CHECK(kpnp_span_eq(ts.value, m->val[pr->val].value));
		pr->val++;
		break;
	default:
		TEST_CHECK(type == KPNP_MSG_BASELINE);
		read_back_baseline(m, body, pr);
		break;
	}
}

/* The messages of stream st in the order of 7.2 and 11.1, each read back to the model's next item, the lists
   used up, and the count of messages what the model and max_message say. */
static void check_stream(const model *m, const stream *st, uint64_t max_message)
{
	static const uint32_t order[] = { KPNP_MSG_LEVEL,    KPNP_MSG_MANIFEST, KPNP_MSG_TABLEDEF,
	                                  KPNP_MSG_CLASSDEF, KPNP_MSG_TABLESET, KPNP_MSG_BASELINE };
	progress pr;
	size_t pos = 0u;
	size_t phase = 0u;
	uint32_t type;
	kpnp_span body;
	size_t want_bodies = 0u;
	size_t at = 0u;

	memset(&pr, 0, sizeof pr);
	while (stream_next(st, &pos, &type, &body)) {
		while (phase < COUNT_OF(order) && order[phase] != type) {
			phase++;
		}
		TEST_ASSERT(phase < COUNT_OF(order));
		read_back_one(m, type, body, &pr);
	}
	TEST_CHECK(pr.man == m->nman && pr.tab == m->ntab && pr.val == m->nval && pr.cls == m->ncls &&
	           pr.base == m->nbase);
	/* the bodies the manifest makes: as full as max_message allows, counted here from the model's lengths */
	while (at < m->nman) {
		size_t n = 0u;
		size_t sum = 0u;

		while (at + n < m->nman && varint_len(n + 1u) + sum + entry_len(&m->man[at + n]) <= max_message) {
			sum += entry_len(&m->man[at + n]);
			n++;
		}
		TEST_ASSERT(n != 0u);
		at += n;
		want_bodies++;
	}
	TEST_CHECK(pr.man_bodies == want_bodies);
	TEST_CHECK(pr.bodies == 1u + want_bodies + m->ntab + m->ncls + m->nval + m->nbase);
}

/* The declarations of A.2 as a set: the messages come out in the order LEVEL, MANIFEST, TABLEDEFs, CLASSDEFs,
   TABLESET, BASELINE, each with A.2's bytes, and every body reads back with the reader of its message to what the
   set held. */
static void a2_sequence_read_back(void)
{
	expect e[A2_MESSAGES];
	kpnp_decl_set s;
	size_t pos = 0u;
	size_t k = 0u;
	uint32_t type;
	kpnp_span body;

	setup();
	s = set_of(&g_m, BIG_MESSAGE, BIG_MANIFEST);
	TEST_ASSERT(a2_expected(e) == A2_MESSAGES);
	CHECK_R(drain(&s, 4096u, &g_got, NULL), KPNP_OK);
	TEST_CHECK(g_got.count == A2_MESSAGES);
	while (stream_next(&g_got, &pos, &type, &body) && k < A2_MESSAGES) {
		TEST_CASE_("message %u", (unsigned)k);
		TEST_CHECK(type == e[k].type);
		TEST_CHECK(body.n == e[k].body.n && memcmp(body.p, e[k].body.p, body.n) == 0);
		k++;
	}
	TEST_CHECK(k == A2_MESSAGES);
	check_stream(&g_m, &g_got, BIG_MESSAGE);
	/* once everything is written, the answer stays KPNP_EMPTY */
	{
		kpnp_decl_cursor cur;
		kpnp_msg_type t = kpnp_msg_type_of(KPNP_MSG_PAD);
		size_t len = 5u;
		size_t i;

		cur.size = (uint32_t)sizeof cur;
		TEST_ASSERT(kpnp_decl_cursor_init(&cur) == KPNP_OK);
		for (i = 0u; i < A2_MESSAGES; i++) {
			CHECK_R(kpnp_decl_write_next(&s, &cur, &t, kpnp_mspan_of(g_win, sizeof g_win), &len), KPNP_OK);
		}
		CHECK_R(kpnp_decl_write_next(&s, &cur, &t, kpnp_mspan_of(g_win, sizeof g_win), &len), KPNP_EMPTY);
		TEST_CHECK(len == 0u && t.v == KPNP_MSG_BASELINE);
		CHECK_R(kpnp_decl_write_next(&s, &cur, &t, kpnp_mspan_of(g_win, sizeof g_win), &len), KPNP_EMPTY);
	}
}

/* Lists that are empty are skipped; a set of a level alone is one message. */
static void empty_lists(void)
{
	kpnp_decl_set s;

	setup();
	g_m.nman = 0u;
	g_m.ntab = 0u;
	g_m.nval = 0u;
	g_m.ncls = 0u;
	g_m.nbase = 0u;
	s = set_of(&g_m, BIG_MESSAGE, BIG_MANIFEST);
	s.manifest_at = NULL;
	s.table_at = NULL;
	s.value_at = NULL;
	s.class_at = NULL;
	s.baseline_at = NULL;
	CHECK_R(drain(&s, 100u, &g_got, NULL), KPNP_OK);
	TEST_CHECK(g_got.count == 1u && g_got.b[0] == KPNP_MSG_LEVEL);
	g_m.nman = 1u;
	g_m.nbase = 1u;
	s = set_of(&g_m, BIG_MESSAGE, BIG_MANIFEST);
	CHECK_R(drain(&s, 100u, &g_got, NULL), KPNP_OK);
	TEST_CHECK(g_got.count == 3u);
}

/* The cursor is the caller's to keep, and a phase past the end is not one the writer made. */
static void cursor_checks(void)
{
	kpnp_decl_set s;
	kpnp_decl_cursor cur;
	kpnp_msg_type t = kpnp_msg_type_of(KPNP_MSG_PAD);
	size_t len = 7u;
	kpnp_mspan room = kpnp_mspan_of(g_win, sizeof g_win);

	setup();
	s = set_of(&g_m, BIG_MESSAGE, BIG_MANIFEST);
	cur.size = (uint32_t)sizeof cur;
	TEST_ASSERT(kpnp_decl_cursor_init(&cur) == KPNP_OK);
	cur.phase = 99u;
	CHECK_R(kpnp_decl_write_next(&s, &cur, &t, room, &len), KPNP_E_INVALID);
	TEST_CHECK(cur.phase == 99u && len == 0u);
	/* an index past the phase's count: the level is one message, the manifest of A.2 one entry */
	len = 7u;
	cur.phase = 0u;
	cur.next = 2u;
	CHECK_R(kpnp_decl_write_next(&s, &cur, &t, room, &len), KPNP_E_INVALID);
	TEST_CHECK(len == 0u && cur.next == 2u);
	cur.phase = 1u;
	cur.next = 2u;
	len = 7u;
	CHECK_R(kpnp_decl_write_next(&s, &cur, &t, room, &len), KPNP_E_INVALID);
	TEST_CHECK(len == 0u);
	cur.phase = 6u;
	cur.next = 1u;
	len = 7u;
	CHECK_R(kpnp_decl_write_next(&s, &cur, &t, room, &len), KPNP_E_INVALID);
	TEST_CHECK(len == 0u);
	/* every refusal clears *len */
	TEST_ASSERT(kpnp_decl_cursor_init(&cur) == KPNP_OK);
	len = 7u;
	CHECK_R(kpnp_decl_write_next(NULL, &cur, &t, room, &len), KPNP_E_INVALID);
	TEST_CHECK(len == 0u);
	len = 7u;
	CHECK_R(kpnp_decl_write_next(&s, NULL, &t, room, &len), KPNP_E_INVALID);
	TEST_CHECK(len == 0u);
	len = 7u;
	CHECK_R(kpnp_decl_write_next(&s, &cur, NULL, room, &len), KPNP_E_INVALID);
	TEST_CHECK(len == 0u);
	len = 7u;
	CHECK_R(kpnp_decl_write_next(&s, &cur, &t, kpnp_mspan_of(NULL, 1u), &len), KPNP_E_INVALID);
	TEST_CHECK(len == 0u);
	len = 7u;
	s.level = NULL;
	CHECK_R(kpnp_decl_write_next(&s, &cur, &t, room, &len), KPNP_E_INVALID);
	TEST_CHECK(len == 0u);
}

/* ---- resumption ---- */

/* The stream is the same through a window of every size from one byte up: a window too small for the next body is
   KPNP_E_BUFFER with the cursor where it was, and the call tried again with more room resumes there. */
static void window_every_size(void)
{
	kpnp_decl_set s;
	size_t win;
	size_t largest = 0u;
	size_t pos = 0u;
	uint32_t type;
	kpnp_span body;

	setup();
	s = set_of(&g_m, BIG_MESSAGE, BIG_MANIFEST);
	CHECK_R(drain(&s, WIN_CAP, &g_ref, NULL), KPNP_OK);
	TEST_CHECK(g_ref.count == A2_MESSAGES);
	while (stream_next(&g_ref, &pos, &type, &body)) {
		largest = body.n > largest ? body.n : largest;
	}
	for (win = 1u; win <= largest + 2u; win++) {
		TEST_CASE_("window %u", (unsigned)win);
		CHECK_R(drain(&s, win, &g_got, NULL), KPNP_OK);
		TEST_CHECK(stream_same(&g_ref, &g_got));
	}
	/* a window of the largest body's size or more never says KPNP_E_BUFFER */
	{
		kpnp_decl_cursor cur;
		kpnp_msg_type t = kpnp_msg_type_of(KPNP_MSG_PAD);
		size_t len = 0u;
		kpnp_result r;

		cur.size = (uint32_t)sizeof cur;
		TEST_ASSERT(kpnp_decl_cursor_init(&cur) == KPNP_OK);
		do {
			r = kpnp_decl_write_next(&s, &cur, &t, kpnp_mspan_of(g_win, largest), &len);
			TEST_CHECK(r == KPNP_OK || r == KPNP_EMPTY);
		} while (r == KPNP_OK);
	}
}

/* ---- the manifest ---- */

/* n entries "maps/fNNN.bsp" with sizes that make their lengths differ. */
static void make_manifest(model *m, size_t n)
{
	size_t i;

	for (i = 0u; i < n; i++) {
		kpnp_manifest_item *e = &m->man[i];
		int len;

		memset(e, 0, sizeof *e);
		e->size = (uint32_t)sizeof *e;
		len = snprintf(e->path.text, sizeof e->path.text, "maps/f%03u.bsp", (unsigned)i);
		e->path.len = (uint8_t)len;
		e->file_size = (uint64_t)i * (uint64_t)i * 37u;
		e->flags = i % 3u;
		e->hash.b[0] = (uint8_t)i;
		e->hash.b[31] = (uint8_t)(i >> 8);
	}
	m->nman = n;
}

/* 12.1: 300 entries under a max_message of 4096 come as several bodies, each within it and as full as it can be
   made, which together hold every entry once, in order. */
static void manifest_split_300(void)
{
	kpnp_decl_set s;
	size_t pos = 0u;
	size_t next = 0u;
	uint32_t type;
	kpnp_span body;
	size_t bodies = 0u;

	setup();
	make_manifest(&g_m, 300u);
	g_m.ntab = 0u;
	g_m.nval = 0u;
	g_m.ncls = 0u;
	g_m.nbase = 0u;
	s = set_of(&g_m, 4096u, BIG_MANIFEST);
	CHECK_R(drain(&s, 4096u, &g_got, NULL), KPNP_OK);
	while (stream_next(&g_got, &pos, &type, &body)) {
		kpnp_manifest_iter it;
		kpnp_manifest_item e;
		size_t used = 0u;
		size_t held = 0u;

		if (type != KPNP_MSG_MANIFEST) {
			TEST_CHECK(type == KPNP_MSG_LEVEL);
			continue;
		}
		bodies++;
		TEST_CHECK(body.n <= 4096u);
		memset(&it, 0, sizeof it);
		it.size = (uint32_t)sizeof it;
		memset(&e, 0, sizeof e);
		e.size = (uint32_t)sizeof e;
		CHECK_R(kpnp_manifest_begin(&it, body), KPNP_OK);
		while (kpnp_manifest_next(&it, &e) == KPNP_OK) {
			TEST_CHECK(next < 300u && kpnp_manifest_path_eq(&e.path, &g_m.man[next].path));
			TEST_CHECK(e.file_size == g_m.man[next].file_size && e.flags == g_m.man[next].flags);
			TEST_CHECK(memcmp(e.hash.b, g_m.man[next].hash.b, 32u) == 0);
			used += entry_len(&g_m.man[next]);
			next++;
			held++;
		}
		TEST_CHECK(used + varint_len(held) == body.n);
		/* full: the next entry would not fit (every body but the last) */
		if (next < 300u) {
			TEST_CHECK(body.n + entry_len(&g_m.man[next]) > 4096u);
		}
	}
	TEST_CHECK(next == 300u);
	TEST_CHECK_(bodies > 1u, "bodies %u", (unsigned)bodies);
	/* the bytes of the stream do not depend on the window */
	g_ref = g_got;
	CHECK_R(drain(&s, 1u, &g_got, NULL), KPNP_OK);
	TEST_CHECK(stream_same(&g_ref, &g_got));
}

/* REQ-MANIFEST-006: the bodies of the manifest together reach max_manifest and no further; one byte less is
   KPNP_E_LIMIT at the first MANIFEST, after the LEVEL, with the cursor where it was. */
static void manifest_limit(void)
{
	kpnp_decl_set s;
	kpnp_decl_cursor cur;
	kpnp_msg_type t = kpnp_msg_type_of(KPNP_MSG_PAD);
	size_t len = 0u;
	size_t pos = 0u;
	size_t total = 0u;
	uint32_t type;
	kpnp_span body;

	setup();
	make_manifest(&g_m, 300u);
	g_m.ntab = 0u;
	g_m.nval = 0u;
	g_m.ncls = 0u;
	g_m.nbase = 0u;
	s = set_of(&g_m, 4096u, BIG_MANIFEST);
	CHECK_R(drain(&s, 4096u, &g_ref, NULL), KPNP_OK);
	while (stream_next(&g_ref, &pos, &type, &body)) {
		total += type == KPNP_MSG_MANIFEST ? body.n : 0u;
	}
	s = set_of(&g_m, 4096u, total);
	CHECK_R(drain(&s, 4096u, &g_got, NULL), KPNP_OK);
	TEST_CHECK(stream_same(&g_ref, &g_got));
	s = set_of(&g_m, 4096u, total - 1u);
	cur.size = (uint32_t)sizeof cur;
	TEST_ASSERT(kpnp_decl_cursor_init(&cur) == KPNP_OK);
	CHECK_R(kpnp_decl_write_next(&s, &cur, &t, kpnp_mspan_of(g_win, sizeof g_win), &len), KPNP_OK);
	TEST_CHECK(t.v == KPNP_MSG_LEVEL);
	{
		kpnp_decl_cursor before = cur;

		CHECK_R(kpnp_decl_write_next(&s, &cur, &t, kpnp_mspan_of(g_win, sizeof g_win), &len), KPNP_E_LIMIT);
		TEST_CHECK(len == 0u && cursor_same(&before, &cur));
		CHECK_R(kpnp_decl_write_next(&s, &cur, &t, kpnp_mspan_of(g_win, sizeof g_win), &len), KPNP_E_LIMIT);
	}
	/* a manifest of nothing within a limit of nothing */
	g_m.nman = 0u;
	s = set_of(&g_m, 4096u, 0u);
	CHECK_R(drain(&s, 4096u, &g_got, NULL), KPNP_OK);
}

/* ---- max_message ---- */

/* A message over max_message is KPNP_E_LIMIT whatever the room, once the room is as large as max_message; a smaller
   window is KPNP_E_BUFFER. Each message of A.2 in turn: the ones before it are written, then max_message is one
   byte below the message's length, and then at its length. */
static void over_max_message(void)
{
	expect e[A2_MESSAGES];
	size_t j;

	setup();
	TEST_ASSERT(a2_expected(e) == A2_MESSAGES);
	for (j = 0u; j < A2_MESSAGES; j++) {
		kpnp_decl_set big = set_of(&g_m, BIG_MESSAGE, BIG_MANIFEST);
		kpnp_decl_set tight = set_of(&g_m, e[j].body.n - 1u, BIG_MANIFEST);
		kpnp_decl_set exact = set_of(&g_m, e[j].body.n, BIG_MANIFEST);
		kpnp_decl_cursor cur;
		kpnp_decl_cursor before;
		kpnp_msg_type t = kpnp_msg_type_of(KPNP_MSG_PAD);
		size_t len = 0u;
		size_t i;

		TEST_CASE_("message %u", (unsigned)j);
		cur.size = (uint32_t)sizeof cur;
		TEST_ASSERT(kpnp_decl_cursor_init(&cur) == KPNP_OK);
		for (i = 0u; i < j; i++) {
			CHECK_R(kpnp_decl_write_next(&big, &cur, &t, kpnp_mspan_of(g_win, sizeof g_win), &len), KPNP_OK);
		}
		before = cur;
		CHECK_R(kpnp_decl_write_next(&tight, &cur, &t, kpnp_mspan_of(g_win, sizeof g_win), &len), KPNP_E_LIMIT);
		TEST_CHECK(len == 0u && cursor_same(&before, &cur));
		CHECK_R(kpnp_decl_write_next(&tight, &cur, &t, kpnp_mspan_of(g_win, e[j].body.n - 1u), &len), KPNP_E_LIMIT);
		TEST_CHECK(len == 0u && cursor_same(&before, &cur));
		CHECK_R(kpnp_decl_write_next(&big, &cur, &t, kpnp_mspan_of(g_win, e[j].body.n - 1u), &len), KPNP_E_BUFFER);
		TEST_CHECK(len == 0u && cursor_same(&before, &cur));
		CHECK_R(kpnp_decl_write_next(&exact, &cur, &t, kpnp_mspan_of(g_win, e[j].body.n), &len), KPNP_OK);
		TEST_CHECK(len == e[j].body.n && t.v == e[j].type && memcmp(g_win, e[j].body.p, len) == 0);
	}
}

/* ---- accessors ---- */

/* An accessor's error stops the call with the cursor where it was; the next call, with the accessor well again,
   goes on from there: whichever call of the whole stream fails, and with whatever error, the stream is the same. */
static void accessor_errors(void)
{
	static const kpnp_result errors[] = { KPNP_E_NOMEM, KPNP_E_RANGE, KPNP_E_MALFORMED };
	kpnp_decl_set s;
	size_t calls;
	size_t k;
	size_t r;

	setup();
	make_manifest(&g_m, 40u);
	s = set_of(&g_m, 512u, BIG_MANIFEST);
	CHECK_R(drain(&s, WIN_CAP, &g_ref, NULL), KPNP_OK);
	calls = g_m.calls;
	TEST_CHECK(calls > 40u);
	for (r = 0u; r < COUNT_OF(errors); r++) {
		for (k = 0u; k < calls; k++) {
			kpnp_decl_cursor cur;
			kpnp_msg_type t = kpnp_msg_type_of(KPNP_MSG_PAD);
			size_t failures = 0u;
			kpnp_result res;

			TEST_CASE_("error %d at call %u", (int)errors[r], (unsigned)k);
			g_m.calls = 0u;
			g_m.fail_at = k;
			g_m.fail = errors[r];
			memset(&g_got, 0, sizeof g_got);
			cur.size = (uint32_t)sizeof cur;
			TEST_ASSERT(kpnp_decl_cursor_init(&cur) == KPNP_OK);
			do {
				kpnp_decl_cursor before = cur;
				size_t len = 7u;

				res = kpnp_decl_write_next(&s, &cur, &t, kpnp_mspan_of(g_win, WIN_CAP), &len);
				if (res == errors[r]) {
					failures++;
					TEST_CHECK(len == 0u && cursor_same(&before, &cur));
				} else if (res == KPNP_OK) {
					stream_add(&g_got, t.v, g_win, len);
				}
			} while (res == KPNP_OK || res == errors[r]);
			TEST_CHECK(res == KPNP_EMPTY && failures == 1u);
			TEST_CHECK(stream_same(&g_ref, &g_got));
		}
	}
}

/* An accessor that answers "none" for an index below its count has broken its count: not the end of the set. */
static kpnp_result none_manifest(void *user, size_t i, kpnp_manifest_item *out)
{
	(void)user;
	(void)i;
	(void)out;
	return KPNP_EMPTY;
}

static void accessor_says_empty(void)
{
	kpnp_decl_set s;
	kpnp_decl_cursor cur;
	kpnp_msg_type t = kpnp_msg_type_of(KPNP_MSG_PAD);
	size_t len = 0u;

	setup();
	s = set_of(&g_m, BIG_MESSAGE, BIG_MANIFEST);
	s.manifest_at = none_manifest;
	cur.size = (uint32_t)sizeof cur;
	TEST_ASSERT(kpnp_decl_cursor_init(&cur) == KPNP_OK);
	CHECK_R(kpnp_decl_write_next(&s, &cur, &t, kpnp_mspan_of(g_win, sizeof g_win), &len), KPNP_OK);
	CHECK_R(kpnp_decl_write_next(&s, &cur, &t, kpnp_mspan_of(g_win, sizeof g_win), &len), KPNP_E_INVALID);
}

/* ---- property: random sets, any window ---- */

static kpnp_test_rand g_rng;

static uint64_t rnd(void)
{
	return kpnp_test_rand_next(&g_rng);
}

static size_t below(size_t n)
{
	return (size_t)(rnd() % n);
}

/* Fills the lists of g_m at random: entries of the manifest with paths of any length, tables, values of A.2's tables
   (so that the reader finds the table and the index), classes and baselines of A.2's. */
static void random_model(model *m)
{
	size_t i;
	size_t j;

	m->nman = below(MAN_MAX + 1u);
	for (i = 0u; i < m->nman; i++) {
		kpnp_manifest_item *e = &m->man[i];
		size_t len = 1u + below(127u);

		memset(e, 0, sizeof *e);
		e->size = (uint32_t)sizeof *e;
		for (j = 0u; j < len; j++) {
			e->path.text[j] = (char)('a' + below(26u));
		}
		e->path.len = (uint8_t)len;
		e->file_size = rnd() >> below(64u);
		e->flags = rnd() >> below(64u);
		for (j = 0u; j < 32u; j++) {
			e->hash.b[j] = (uint8_t)rnd();
		}
	}
	m->ntab = below(LIST_MAX + 1u);
	for (i = 0u; i < m->ntab; i++) {
		m->tab[i] = g_a2.table[1u + below(KPNP_A2_TABLES)];
		m->tab[i].id = kpnp_table_id_of((uint32_t)(1u + below(65535u)));
		m->tab[i].entries = (rnd() >> below(64u)) & KPNP_CLIENT_LIMIT_MAX;
		m->tab[i].length = rnd() >> below(64u);
	}
	m->nval = below(LIST_MAX + 1u);
	for (i = 0u; i < m->nval; i++) {
		static char text[LIST_MAX][64];
		size_t len = below(64u);

		for (j = 0u; j < len; j++) {
			text[i][j] = (char)('A' + below(50u));
		}
		m->val[i].size = (uint32_t)sizeof m->val[i];
		m->val[i].table = kpnp_table_id_of((uint32_t)(1u + below(KPNP_A2_TABLES)));
		m->val[i].index = below((size_t)g_a2.table[1].entries);
		m->val[i].value = kpnp_span_of(text[i], len);
	}
	m->ncls = below(LIST_MAX + 1u);
	for (i = 0u; i < m->ncls; i++) {
		m->cls[i] = g_a2.cls[1u + below(KPNP_A2_CLASSES)];
	}
	m->nbase = below(LIST_MAX + 1u);
	for (i = 0u; i < m->nbase; i++) {
		m->base[i].size = (uint32_t)sizeof m->base[i];
		m->base[i].entity = kpnp_entity_of((uint32_t)(1u + below(MAX_ENTITIES - 1u)));
		m->base[i].cls = g_a2.cls[1];
		m->base[i].row = g_a2.baseline;
	}
}

/* Whatever the set and whatever the window, the bytes of the stream are the same; each body is within max_message;
   and the stream reads back, in the order of 7.2 and 11.1, to the model's items one by one, in the number of
   messages the model and max_message make. */
static void random_sets_any_window(void)
{
	static const uint64_t limits[] = { 512u, 4096u, 16384u };
	size_t round;

	setup();
	g_rng = kpnp_test_rand_seed(UINT64_C(0x5EED0001));
	for (round = 0u; round < 60u; round++) {
		kpnp_decl_set s;
		size_t w;
		uint64_t max_message = limits[round % COUNT_OF(limits)];

		TEST_CASE_("round %u", (unsigned)round);
		random_model(&g_m);
		s = set_of(&g_m, max_message, BIG_MANIFEST * 4u);
		CHECK_R(drain(&s, WIN_CAP, &g_ref, NULL), KPNP_OK);
		for (w = 0u; w < 6u; w++) {
			size_t win = w == 0u ? 1u : 1u + below(700u);

			CHECK_R(drain(&s, win, &g_got, NULL), KPNP_OK);
			TEST_CHECK_(stream_same(&g_ref, &g_got), "window %u", (unsigned)win);
		}
		check_stream(&g_m, &g_ref, max_message);
	}
}

TEST_LIST = {
	{"a2_sequence_read_back", a2_sequence_read_back},
	{"empty_lists", empty_lists},
	{"cursor_checks", cursor_checks},
	{"window_every_size", window_every_size},
	{"manifest_split_300", manifest_split_300},
	{"manifest_limit", manifest_limit},
	{"over_max_message", over_max_message},
	{"accessor_errors", accessor_errors},
	{"accessor_says_empty", accessor_says_empty},
	{"random_sets_any_window", random_sets_any_window},
	{NULL, NULL},
};
