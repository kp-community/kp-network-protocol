/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The fuzz target of the declaration bodies (kpnp/codec/decl.h). The input is

     k | [m |] bytes

   where k modulo 6 picks the message: 0 a LEVEL (then m picks the client's max_entities from g_limits, 1 to
   2^32 - 1), 1 a MANIFEST, 2 a CLASSDEF, 3 a TABLEDEF, 4 a TABLESET, 5 a BASELINE. The bytes are read as that
   message's body. The last four are read over the classes and tables of Appendix A.2 (the TABLESET's tables and the
   CLASSDEF's table references; the BASELINE's classes, with 2048 entities). Each result is checked against a model
   worked out apart from the codec (a small reader of the body in this file), and against re-encoding:
     - LEVEL: the codec accepts exactly the bodies the model accepts, with the same values; any other result is
       KPNP_E_SHORT, KPNP_E_MALFORMED or KPNP_E_RANGE and leaves the struct as it was; an accepted body is written
       back to the bytes it was read from (the body less what follows move_id); one byte less room is
       KPNP_E_BUFFER with nothing written; every shorter prefix of an accepted body is KPNP_E_SHORT;
     - MANIFEST: the count is refused with KPNP_E_SHORT exactly when it passes (bytes left / 35); a walk gives an
       entry exactly when the model reads one (a path of at most 127 bytes with no zero byte, a size, 32 bytes of
       hash, flags) and ends in KPNP_EMPTY or an error that leaves the walk where it was; the entries of a walk that ended well are written back to the bytes read; the tally accepts the body at
       its own length as max_manifest and refuses it one byte under;
     - CLASSDEF (the arena of 64 KiB is reset for each input): the wire is read by the model, which says SHORT, RANGE
       (a count over 255, a class number over 2^32 - 1), a name error (MALFORMED for a zero byte or a grammar error, RANGE for a length outside 1 to 63) or a body to compile; a field is at least 6 bytes; a
       body to compile is KPNP_OK or KPNP_E_RANGE, and RANGE whenever the model finds a rule broken that it knows
       (class number 0 or over 65535, a repeated field name, a form over 2, kind 5 with rate 0); an accepted class
       has the model's values and is written back to the bytes it was read from; any other result leaves the arena as
       it was; every prefix cut short is KPNP_E_SHORT;
     - TABLEDEF: the model's SHORT, RANGE (a number of 0 or over 65535, which comes before the name's error) or name
       error, else the model's values, written back to the bytes read; every shorter prefix is KPNP_E_SHORT;
     - TABLESET: SHORT before the value; RANGE for a table that A.2 does not hold (1 and 2), an index of 8 or more,
       a value over 63 bytes; MALFORMED for a zero byte; else the model's values, written back to the body;
     - BASELINE: one of SHORT, MALFORMED, RANGE and TRAILING; RANGE when the entity (or a class number that A.2 does
       not hold, or one of a kind other than 1) is in the first bytes; an accepted body has an entity below 2048,
       a class of kind 1, a start of zero, is cut short by every proper prefix, is TRAILING with a byte added, and
       written again reads as the same record and values, which write the same bytes.
   A broken rule aborts, which the fuzzer reports as a crash. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FUZZ_TARGET "fuzz_decl"
#include "base/kpnp_bytes.h"
#include "base/kpnp_count.h"
#include "fuzz_check.h"
#include "kpnp/codec/decl.h"
#include "kpnp/codec/prim.h"
#include "kpnp_test_a2.h"
#include "kpnp_test_arena.h"

#define MAX_INPUT 4096u
#define KINDS 6u
#define ARENA_BYTES 65536u
#define A2_MAX_ENTITIES 2048u
#define HASH_BYTES 32u
#define ENTRY_MIN 35u
#define ENTRIES_MAX (MAX_INPUT / ENTRY_MIN + 1u)
#define PREFIX_TRIED 12u

static const uint64_t g_limits[8] = {1u, 2u, 3u, 255u, 2048u, 65536u, 0x7FFFFFFFu, 0xFFFFFFFFu};

/* ---- the model: the body read apart from the codec ---- */

typedef struct model {
	kpnp_span rest;
	bool ok;
} model;

static uint64_t m_varint(model *m)
{
	uint64_t v = 0u;
	size_t used = 0u;

	if (!m->ok || kpnp_varint_decode(m->rest, &v, &used) != KPNP_OK) {
		m->ok = false;
		return 0u;
	}
	m->rest = kpnp_span_of(m->rest.p + used, m->rest.n - used);
	return v;
}

/* A run: its length, then that many bytes. */
static kpnp_span m_run(model *m)
{
	uint64_t n = m_varint(m);
	kpnp_span s;

	if (!m->ok || n > m->rest.n) {
		m->ok = false;
		return kpnp_span_of(NULL, 0u);
	}
	s = kpnp_span_of(m->rest.p, (size_t)n);
	m->rest = kpnp_span_of(m->rest.p + n, m->rest.n - (size_t)n);
	return s;
}

static bool has_zero(kpnp_span s)
{
	size_t i;

	for (i = 0u; i < s.n; i++) {
		if (s.p[i] == 0u) {
			return true;
		}
	}
	return false;
}

static bool is_letter(uint8_t c)
{
	return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

/* A byte of a game directory (dash) or of a name (dot): letters, digits, "_" and the one more. */
static bool in_set(uint8_t c, bool dash_ok, bool dot_ok)
{
	return is_letter(c) || (c >= '0' && c <= '9') || c == '_' || (dash_ok && c == '-') || (dot_ok && c == '.');
}

static bool all_in_set(kpnp_span s, bool dash_ok, bool dot_ok)
{
	size_t i;

	for (i = 0u; i < s.n; i++) {
		if (!in_set(s.p[i], dash_ok, dot_ok)) {
			return false;
		}
	}
	return true;
}

/* 7.1: whether the body is a LEVEL, and how many bytes it takes. */
static bool model_level(kpnp_span body, uint64_t max_entities, kpnp_level *want, size_t *used)
{
	model m;
	kpnp_span game;
	kpnp_span movement;
	uint64_t player;

	m.rest = body;
	m.ok = true;
	want->serial = kpnp_level_serial_of(m_varint(&m));
	want->flags = m_varint(&m);
	want->tick_usec = m_varint(&m);
	player = m_varint(&m);
	game = m_run(&m);
	want->map = m_run(&m);
	want->title = m_run(&m);
	movement = m_run(&m);
	want->move_id = m_run(&m);
	if (!m.ok || want->tick_usec < 1000u || want->tick_usec > 1000000u || player >= max_entities || game.n < 1u || game.n > 63u || !all_in_set(game, true, false) || want->map.n > 63u ||
	    has_zero(want->map) || want->title.n > 255u || has_zero(want->title) || want->move_id.n > 64u ||
	    movement.n < 1u || movement.n > 63u || !all_in_set(movement, false, true) || !is_letter(movement.p[0])) {
		return false;
	}
	want->player = kpnp_entity_of((uint32_t)player);
	want->game.len = (uint8_t)game.n;
	memcpy(want->game.text, game.p, game.n);
	want->movement.len = (uint8_t)movement.n;
	memcpy(want->movement.text, movement.p, movement.n);
	*used = body.n - m.rest.n;
	return true;
}

static bool same_span(kpnp_span a, kpnp_span b)
{
	return a.n == b.n && (a.n == 0u || memcmp(a.p, b.p, a.n) == 0);
}

static void check_level_prefixes(kpnp_span body, uint64_t max_entities, size_t used)
{
	kpnp_level m;
	size_t cut;

	for (cut = used > PREFIX_TRIED ? used - PREFIX_TRIED : 0u; cut < used; cut++) {
		memset(&m, 0, sizeof m);
		m.size = (uint32_t)sizeof m;
		CHECK(kpnp_level_read(kpnp_span_of(body.p, cut), max_entities, &m) == KPNP_E_SHORT);
	}
}

static void check_level_write(const kpnp_level *got, kpnp_span body, size_t used)
{
	uint8_t out[MAX_INPUT];
	size_t len = 1u;

	CHECK(kpnp_level_write(got, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK);
	CHECK(len == used && memcmp(out, body.p, used) == 0);
	len = 1u;
	CHECK(kpnp_level_write(got, kpnp_mspan_of(out, used - 1u), &len) == KPNP_E_BUFFER && len == 0u);
}

static void run_level(kpnp_span body, uint64_t max_entities)
{
	kpnp_level got;
	kpnp_level before;
	kpnp_level want;
	size_t used = 0u;
	kpnp_result r;

	memset(&got, 0x5A, sizeof got);
	got.size = (uint32_t)sizeof got;
	before = got;
	memset(&want, 0, sizeof want);
	r = kpnp_level_read(body, max_entities, &got);
	if (!model_level(body, max_entities, &want, &used)) {
		CHECK(r == KPNP_E_SHORT || r == KPNP_E_MALFORMED || r == KPNP_E_RANGE);
		CHECK(memcmp(&got, &before, sizeof got) == 0);
		return;
	}
	CHECK(r == KPNP_OK);
	CHECK(got.serial.v == want.serial.v && got.flags == want.flags && got.tick_usec == want.tick_usec);
	CHECK(got.player.v == want.player.v && same_span(got.map, want.map) && same_span(got.title, want.title));
	CHECK(same_span(got.move_id, want.move_id) && kpnp_gamedir_eq(&got.game, &want.game));
	CHECK(kpnp_name_eq(&got.movement, &want.movement));
	check_level_write(&got, body, used);
	check_level_prefixes(body, max_entities, used);
}

/* ---- MANIFEST ---- */

static void check_manifest_write(const kpnp_manifest_item *items, size_t n, kpnp_span body, size_t used)
{
	uint8_t out[MAX_INPUT];
	size_t len = 1u;

	CHECK(kpnp_manifest_write(items, n, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK);
	CHECK(len == used && memcmp(out, body.p, used) == 0);
}

/* 12.1: whether the model reads one entry at the start of the walk's rest, and the bytes it takes. */
static bool model_entry(kpnp_span rest, size_t *used)
{
	model m;
	kpnp_span path;

	m.rest = rest;
	m.ok = true;
	path = m_run(&m);
	(void)m_varint(&m);
	if (m.ok && m.rest.n >= HASH_BYTES) {
		m.rest = kpnp_span_of(m.rest.p + HASH_BYTES, m.rest.n - HASH_BYTES);
	} else {
		m.ok = false;
	}
	(void)m_varint(&m);
	*used = rest.n - m.rest.n;
	return m.ok && path.n <= KPNP_PATH_MAX && !has_zero(path);
}

static void check_item(const kpnp_manifest_item *e)
{
	CHECK(e->size == sizeof *e && e->pad == 0u && e->path.len <= KPNP_PATH_MAX && e->path.text[e->path.len] == '\0');
	CHECK(memchr(e->path.text, 0, e->path.len) == NULL);
}

static void run_tally(kpnp_span body)
{
	uint64_t total = 0u;

	CHECK(kpnp_manifest_tally(&total, body, body.n) == KPNP_OK && total == body.n);
	total = 0u;
	CHECK(body.n == 0u || (kpnp_manifest_tally(&total, body, body.n - 1u) == KPNP_E_LIMIT && total == 0u));
}

static void run_manifest(kpnp_span body)
{
	static kpnp_manifest_item items[ENTRIES_MAX];
	kpnp_manifest_iter it;
	kpnp_manifest_item e;
	uint64_t count = 0u;
	size_t used = 0u;
	size_t n = 0u;
	kpnp_result r;
	kpnp_result begun;

	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	begun = kpnp_manifest_begin(&it, body);
	r = kpnp_varint_decode(body, &count, &used);
	if (r != KPNP_OK) {
		CHECK(begun == r);
		return;
	}
	if (count > (body.n - used) / ENTRY_MIN) {
		CHECK(begun == KPNP_E_SHORT);
		return;
	}
	CHECK(begun == KPNP_OK && it.left == count);
	run_tally(body);
	for (;;) {
		kpnp_manifest_iter keep = it;

		memset(&e, 0, sizeof e);
		e.size = (uint32_t)sizeof e;
		r = kpnp_manifest_next(&it, &e);
		{
			size_t taken = 0u;
			bool good = keep.left != 0u && model_entry(keep.rest, &taken);

			CHECK((r == KPNP_OK) == good);
			CHECK(!good || it.rest.n == keep.rest.n - taken);
		}
		if (r != KPNP_OK) {
			CHECK(r == KPNP_EMPTY || r == KPNP_E_SHORT || r == KPNP_E_MALFORMED || r == KPNP_E_RANGE);
			CHECK((r == KPNP_EMPTY) == (count == n));
			CHECK(it.left == keep.left && it.rest.n == keep.rest.n);
			break;
		}
		CHECK(n < ENTRIES_MAX && it.left + 1u == keep.left && it.rest.n < keep.rest.n);
		check_item(&e);
		items[n++] = e;
	}
	if (r == KPNP_EMPTY) {
		check_manifest_write(items, n, body, body.n - it.rest.n);
	}
}

/* ---- the fixture of CLASSDEF, TABLEDEF, TABLESET and BASELINE: A.2's tables and classes ---- */

static kpnp_a2 g_a2;
static kpnp_arena g_fix_arena;
static uint8_t g_fix_block[KPNP_A2_ARENA_BYTES];
static kpnp_arena g_arena;
static uint8_t g_block[ARENA_BYTES];
static kpnp_rec_ctx g_ctx;
static bool g_ready;

static void ready(void)
{
	kpnp_arena_config cfg;

	if (g_ready) {
		return;
	}
	kpnp_a2_init(&g_a2);
	cfg = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_fix_block, sizeof g_fix_block), NULL);
	kpnp_test_arena_start(&g_fix_arena);
	CHECK(kpnp_arena_init(&g_fix_arena, &cfg) == KPNP_OK);
	CHECK(kpnp_a2_compile(&g_a2, &g_fix_arena) == KPNP_OK);
	cfg = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_block, sizeof g_block), NULL);
	kpnp_test_arena_start(&g_arena);
	CHECK(kpnp_arena_init(&g_arena, &cfg) == KPNP_OK);
	g_ctx.size = (uint32_t)sizeof g_ctx;
	g_ctx.max_entities = A2_MAX_ENTITIES;
	g_ctx.user = &g_a2;
	g_ctx.class_of = kpnp_a2_class_of;
	g_ctx.start_of = kpnp_a2_start_of;
	g_ctx.input_class = g_a2.cls[4];
	g_ready = true;
}

/* 6.1: a name is 1 to 63 bytes, a letter and then letters, digits, "_" and ".": what the model says of a run read as
   a name (a zero byte and a grammar error are KPNP_E_MALFORMED, a length outside 1 to 63 KPNP_E_RANGE). */
static kpnp_result name_error(kpnp_span s)
{
	if (has_zero(s)) {
		return KPNP_E_MALFORMED;
	}
	if (s.n < 1u || s.n > KPNP_NAME_MAX) {
		return KPNP_E_RANGE;
	}
	return is_letter(s.p[0]) && all_in_set(s, false, true) ? KPNP_OK : KPNP_E_MALFORMED;
}

/* The result the model expects for a name that is not good (set with the verdict V_NAME). */
static kpnp_result g_name_err;

static bool name_is(const kpnp_name *n, kpnp_span s)
{
	return n->len == s.n && (s.n == 0u || memcmp(n->text, s.p, s.n) == 0);
}

/* What the model says of a body. */
enum { V_SHORT, V_COUNT, V_RANGE, V_NAME, V_GOOD };

typedef struct mfield {
	kpnp_span name;
	uint64_t form;
	uint64_t enc;
	uint64_t param;
	uint64_t flags;
} mfield;

typedef struct mclass {
	uint64_t id;
	uint64_t kind;
	uint64_t rate;
	uint64_t count;
	kpnp_span name;
	mfield f[KPNP_CLASS_MAX_FIELDS];
} mclass;

static int model_field(model *m, mfield *f)
{
	f->name = m_run(m);
	f->form = m_varint(m);
	f->enc = m_varint(m);
	f->param = m_varint(m);
	f->flags = m_varint(m);
	if (!m->ok) {
		return V_SHORT;
	}
	g_name_err = name_error(f->name);
	return g_name_err == KPNP_OK ? V_GOOD : V_NAME;
}

/* 7.2: the wire of a CLASSDEF, in the order of the bytes. */
static int model_classdef(kpnp_span body, mclass *c, size_t *used)
{
	model m;
	uint64_t i;
	int v;

	m.rest = body;
	m.ok = true;
	c->id = m_varint(&m);
	c->kind = m_varint(&m);
	c->name = m_run(&m);
	c->rate = m_varint(&m);
	if (!m.ok) {
		return V_SHORT;
	}
	if (c->id > UINT32_MAX) {
		return V_RANGE;
	}
	g_name_err = name_error(c->name);
	if (g_name_err != KPNP_OK) {
		return V_NAME;
	}
	c->count = m_varint(&m);
	if (!m.ok) {
		return V_SHORT;
	}
	if (c->count > KPNP_CLASS_MAX_FIELDS) {
		return V_RANGE;
	}
	if (c->count > m.rest.n / 6u) { /* a field is at least 6 bytes (decl.h) */
		return V_COUNT;
	}
	for (i = 0u; i < c->count; i++) {
		v = model_field(&m, &c->f[i]);
		if (v != V_GOOD) {
			return v;
		}
	}
	*used = body.n - m.rest.n;
	return V_GOOD;
}

/* 7.2 to 7.4: whether the model knows a rule that the class breaks. */
static bool model_class_refused(const mclass *c)
{
	uint64_t i;
	uint64_t j;

	if (c->id == 0u || c->id > KPNP_CLASS_NUM_MAX || (c->kind == KPNP_KIND_CLIENT_EVENT && c->rate == 0u)) {
		return true;
	}
	for (i = 0u; i < c->count; i++) {
		if (c->f[i].form > 2u) {
			return true;
		}
		/* 7.3: a greatest length above 4294967295 in a form 2 field of encoding 0 or 1 */
		if (c->f[i].form == 2u && c->f[i].enc <= 1u && c->f[i].param > UINT64_C(4294967295)) {
			return true;
		}
		for (j = 0u; j < i; j++) {
			if (same_span(c->f[i].name, c->f[j].name)) {
				return true;
			}
		}
	}
	return false;
}

static void check_class_values(const kpnp_class *cls, const mclass *m)
{
	kpnp_classdef d;
	uint64_t i;

	memset(&d, 0, sizeof d);
	d.size = (uint32_t)sizeof d;
	CHECK(kpnp_class_info(cls, &d) == KPNP_OK);
	CHECK(d.id.v == m->id && d.kind == m->kind && d.rate == m->rate && d.field_count == m->count);
	CHECK(name_is(&d.name, m->name));
	for (i = 0u; i < m->count; i++) {
		kpnp_fielddef f;

		memset(&f, 0, sizeof f);
		f.size = (uint32_t)sizeof f;
		CHECK(kpnp_class_field(cls, (size_t)i, &f) == KPNP_OK);
		CHECK(f.form == m->f[i].form && f.enc == m->f[i].enc && f.param == m->f[i].param && f.flags == m->f[i].flags);
		CHECK(name_is(&f.name, m->f[i].name));
	}
}

/* An accepted class, written from what the library says it holds, gives the bytes it was read from. */
static void check_class_write(const kpnp_class *cls, kpnp_span body, size_t used)
{
	static kpnp_fielddef fields[KPNP_CLASS_MAX_FIELDS];
	uint8_t out[MAX_INPUT];
	kpnp_classdef d;
	size_t len = 1u;
	size_t i;

	memset(&d, 0, sizeof d);
	d.size = (uint32_t)sizeof d;
	CHECK(kpnp_class_info(cls, &d) == KPNP_OK);
	for (i = 0u; i < d.field_count; i++) {
		memset(&fields[i], 0, sizeof fields[i]);
		fields[i].size = (uint32_t)sizeof fields[i];
		CHECK(kpnp_class_field(cls, i, &fields[i]) == KPNP_OK);
	}
	d.fields = fields;
	CHECK(kpnp_classdef_write(&d, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK);
	CHECK(len == used && memcmp(out, body.p, used) == 0);
	len = 1u;
	CHECK(kpnp_classdef_write(&d, kpnp_mspan_of(out, used - 1u), &len) == KPNP_E_BUFFER && len == 0u);
}

static void check_class_prefixes(kpnp_span body, size_t used)
{
	size_t cut;

	for (cut = used > PREFIX_TRIED ? used - PREFIX_TRIED : 0u; cut < used; cut++) {
		const kpnp_class *c = (const kpnp_class *)body.p;
		size_t before = kpnp_arena_used(&g_arena);

		CHECK(kpnp_classdef_read(kpnp_span_of(body.p, cut), &g_a2.env, &g_arena, &c) == KPNP_E_SHORT);
		CHECK(c == NULL && kpnp_arena_used(&g_arena) == before);
	}
}

static void run_classdef(kpnp_span body)
{
	static mclass m;
	const kpnp_class *c = (const kpnp_class *)body.p;
	size_t used = 0u;
	size_t before;
	kpnp_result r;
	int v;

	ready();
	kpnp_arena_reset(&g_arena);
	before = kpnp_arena_used(&g_arena);
	v = model_classdef(body, &m, &used);
	r = kpnp_classdef_read(body, &g_a2.env, &g_arena, &c);
	CHECK(v != V_SHORT || r == KPNP_E_SHORT || r == KPNP_E_MALFORMED); /* a varint too long is MALFORMED */
	CHECK(v != V_COUNT || r == KPNP_E_SHORT);
	CHECK(v != V_RANGE || r == KPNP_E_RANGE);
	CHECK(v != V_NAME || r == g_name_err);
	CHECK(v != V_GOOD || r == KPNP_OK || r == KPNP_E_RANGE);
	CHECK(v != V_GOOD || !model_class_refused(&m) || r == KPNP_E_RANGE);
	if (r != KPNP_OK) {
		CHECK(c == NULL && kpnp_arena_used(&g_arena) == before);
		return;
	}
	CHECK(c != NULL && kpnp_arena_used(&g_arena) > before);
	check_class_values(c, &m);
	check_class_write(c, body, used);
	check_class_prefixes(body, used);
}

/* ---- TABLEDEF ---- */

static void run_tabledef(kpnp_span body)
{
	model m;
	kpnp_tabledef t;
	kpnp_tabledef before;
	kpnp_span name;
	uint64_t id;
	uint64_t entries;
	uint64_t length;
	size_t used;
	kpnp_result r;

	m.rest = body;
	m.ok = true;
	id = m_varint(&m);
	name = m_run(&m);
	entries = m_varint(&m);
	length = m_varint(&m);
	used = body.n - m.rest.n;
	memset(&t, 0x5A, sizeof t);
	t.size = (uint32_t)sizeof t;
	before = t;
	r = kpnp_tabledef_read(body, KPNP_CLIENT_LIMIT_MAX, &t);
	if (!m.ok) {
		CHECK(r == KPNP_E_SHORT || r == KPNP_E_MALFORMED);
	} else if (id == 0u || id > KPNP_TABLE_NUM_MAX || entries > KPNP_CLIENT_LIMIT_MAX) {
		CHECK(r == KPNP_E_RANGE);
	} else if (name_error(name) != KPNP_OK) {
		CHECK(r == name_error(name));
	} else {
		CHECK(r == KPNP_OK);
	}
	if (r != KPNP_OK) {
		CHECK(memcmp(&t, &before, sizeof t) == 0);
		return;
	}
	CHECK(t.id.v == id && t.entries == entries && t.length == length && name_is(&t.name, name));
	{
		uint8_t out[MAX_INPUT];
		size_t len = 1u;
		size_t cut;

		CHECK(kpnp_tabledef_write(&t, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK);
		CHECK(len == used && memcmp(out, body.p, used) == 0);
		len = 1u;
		CHECK(kpnp_tabledef_write(&t, kpnp_mspan_of(out, used - 1u), &len) == KPNP_E_BUFFER && len == 0u);
		for (cut = used > PREFIX_TRIED ? used - PREFIX_TRIED : 0u; cut < used; cut++) {
			memset(&t, 0, sizeof t);
			t.size = (uint32_t)sizeof t;
			CHECK(kpnp_tabledef_read(kpnp_span_of(body.p, cut), KPNP_CLIENT_LIMIT_MAX, &t) == KPNP_E_SHORT);
		}
	}
}

/* ---- TABLESET ---- */

static void run_tableset(kpnp_span body)
{
	model m;
	kpnp_tableset t;
	kpnp_tableset before;
	uint64_t table;
	uint64_t index;
	kpnp_span value;
	size_t head;
	kpnp_result r;

	ready();
	m.rest = body;
	m.ok = true;
	table = m_varint(&m);
	index = m_varint(&m);
	value = m.rest;
	head = body.n - value.n;
	memset(&t, 0x5A, sizeof t);
	t.size = (uint32_t)sizeof t;
	before = t;
	r = kpnp_tableset_read(body, &g_a2.env, &t);
	if (!m.ok) {
		CHECK(r == KPNP_E_SHORT || r == KPNP_E_MALFORMED);
	} else if (table < 1u || table > KPNP_A2_TABLES || index >= g_a2.table[table].entries ||
	           value.n > g_a2.table[table].length) {
		CHECK(r == KPNP_E_RANGE);
	} else if (has_zero(value)) {
		CHECK(r == KPNP_E_MALFORMED);
	} else {
		CHECK(r == KPNP_OK);
	}
	if (r != KPNP_OK) {
		CHECK(memcmp(&t, &before, sizeof t) == 0);
		return;
	}
	CHECK(t.table.v == table && t.index == index && same_span(t.value, value));
	{
		uint8_t out[MAX_INPUT];
		size_t len = 1u;
		size_t cut;

		CHECK(kpnp_tableset_write(&t, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK);
		CHECK(len == body.n && memcmp(out, body.p, len) == 0);
		len = 1u;
		CHECK(body.n == 0u || (kpnp_tableset_write(&t, kpnp_mspan_of(out, body.n - 1u), &len) == KPNP_E_BUFFER &&
		                       len == 0u));
		for (cut = 0u; cut < head; cut++) {
			memset(&t, 0, sizeof t);
			t.size = (uint32_t)sizeof t;
			CHECK(kpnp_tableset_read(kpnp_span_of(body.p, cut), &g_a2.env, &t) == KPNP_E_SHORT);
		}
	}
}

/* ---- BASELINE ---- */

static bool rows_equal(const kpnp_class *cls, const kpnp_wval *a, const kpnp_wval *b)
{
	kpnp_classdef d;
	size_t i;

	memset(&d, 0, sizeof d);
	d.size = (uint32_t)sizeof d;
	CHECK(kpnp_class_info(cls, &d) == KPNP_OK);
	for (i = 0u; i < d.field_count; i++) {
		if (a[i].v != b[i].v || !same_span(a[i].bytes, b[i].bytes)) {
			return false;
		}
	}
	return true;
}

/* 8.5: the head of the model's first bytes: the entity and the class number. */
static void check_baseline_refusals(kpnp_span body, kpnp_result r)
{
	model m;
	uint64_t entity;
	uint64_t cls;

	m.rest = body;
	m.ok = true;
	entity = m_varint(&m);
	if (!m.ok) {
		CHECK(r == KPNP_E_SHORT || r == KPNP_E_MALFORMED);
		return;
	}
	if (entity == 0u || entity >= A2_MAX_ENTITIES) {
		CHECK(r == KPNP_E_RANGE);
		return;
	}
	cls = m_varint(&m);
	if (!m.ok) {
		CHECK(r == KPNP_E_SHORT || r == KPNP_E_MALFORMED);
		return;
	}
	if (cls < 1u || cls > KPNP_A2_CLASSES || g_a2.def[cls].kind != KPNP_KIND_ENTITY) {
		CHECK(r == KPNP_E_RANGE);
	}
}

static void check_baseline_rewrite(const kpnp_record *rec, const kpnp_wval *row, size_t used)
{
	const kpnp_class *cls = kpnp_a2_class_of(&g_a2, rec->class_id);
	uint8_t out[MAX_INPUT];
	uint8_t again[MAX_INPUT];
	kpnp_record rec2;
	kpnp_wval row2[KPNP_CLASS_MAX_FIELDS];
	size_t len = 0u;
	size_t len2 = 0u;

	CHECK(cls != NULL && used > 0u);
	CHECK(kpnp_baseline_write(rec, cls, row, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK);
	memset(&rec2, 0, sizeof rec2);
	rec2.size = (uint32_t)sizeof rec2;
	CHECK(kpnp_baseline_read(kpnp_span_of(out, len), &g_ctx, &rec2, row2) == KPNP_OK);
	CHECK(rec2.entity.v == rec->entity.v && rec2.class_id.v == rec->class_id.v);
	CHECK(memcmp(&rec2.head, &rec->head, sizeof rec2.head) == 0 && rows_equal(cls, row, row2));
	CHECK(kpnp_baseline_write(&rec2, cls, row2, kpnp_mspan_of(again, sizeof again), &len2) == KPNP_OK);
	CHECK(len2 == len && memcmp(out, again, len) == 0);
}

static void run_baseline(kpnp_span body)
{
	uint8_t longer[MAX_INPUT + 1u];
	kpnp_record rec;
	kpnp_wval row[KPNP_CLASS_MAX_FIELDS];
	kpnp_result r;
	size_t cut;

	ready();
	memset(&rec, 0, sizeof rec);
	rec.size = (uint32_t)sizeof rec;
	r = kpnp_baseline_read(body, &g_ctx, &rec, row);
	CHECK(r == KPNP_OK || r == KPNP_E_SHORT || r == KPNP_E_MALFORMED || r == KPNP_E_RANGE || r == KPNP_E_TRAILING);
	check_baseline_refusals(body, r);
	if (r != KPNP_OK) {
		return;
	}
	CHECK(rec.entity.v >= 1u && rec.entity.v < A2_MAX_ENTITIES && rec.shape == KPNP_SHAPE_BASELINE);
	CHECK(rec.start == KPNP_START_ZERO && g_a2.def[rec.class_id.v].kind == KPNP_KIND_ENTITY);
	CHECK(!kpnp_bits_test(&rec.head, 0u) && !kpnp_bits_test(&rec.head, 1u));
	for (cut = body.n > PREFIX_TRIED ? body.n - PREFIX_TRIED : 0u; cut < body.n; cut++) {
		kpnp_record part = rec;

		CHECK(kpnp_baseline_read(kpnp_span_of(body.p, cut), &g_ctx, &part, row) == KPNP_E_SHORT);
	}
	memcpy(longer, body.p, body.n);
	longer[body.n] = 0u;
	CHECK(kpnp_baseline_read(kpnp_span_of(longer, body.n + 1u), &g_ctx, &rec, row) == KPNP_E_TRAILING);
	CHECK(kpnp_baseline_read(body, &g_ctx, &rec, row) == KPNP_OK);
	check_baseline_rewrite(&rec, row, body.n);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size == 0u || size > MAX_INPUT) {
		return 0;
	}
	switch (data[0] % KINDS) {
	case 0u:
		if (size >= 2u) {
			run_level(kpnp_span_of(data + 2u, size - 2u), g_limits[data[1] % COUNT_OF(g_limits)]);
		}
		break;
	case 1u:
		run_manifest(kpnp_span_of(data + 1u, size - 1u));
		break;
	case 2u:
		run_classdef(kpnp_span_of(data + 1u, size - 1u));
		break;
	case 3u:
		run_tabledef(kpnp_span_of(data + 1u, size - 1u));
		break;
	case 4u:
		run_tableset(kpnp_span_of(data + 1u, size - 1u));
		break;
	default:
		run_baseline(kpnp_span_of(data + 1u, size - 1u));
		break;
	}
	return 0;
}
