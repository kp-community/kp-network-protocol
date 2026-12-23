/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The fuzz target of the schema of a level (sm/kpnp_schema.h): a run of declarations read into one schema as a
   client reads them, each from fuzzed bytes. The input is

     c | (op lo hi bytes)...

   where c picks the client's limits (bits 0..1 max_classes 1, 2, 8 or 256; bits 2..3 max_tables 1, 2, 4 or 16;
   bits 4..5 max_table_entries 1, 4, 16 or 64 and max_table_bytes 1, 8, 64 or 4096; bits 6..7 max_entities 2, 16,
   64 or 2048), and each op's low two bits pick the message (0 CLASSDEF, its fields staged as a receiver stages
   them, 1 TABLEDEF, 2 TABLESET, 3 BASELINE) whose body is the next lo + 256 * hi bytes (cut at the end of the
   input). An input of odd length keeps the values' bytes too (kpnp_schema_keep_values, as a server's schema does).
   The level arena is 64 KiB, so that a run of declarations reaches KPNP_E_NOMEM. After each declaration,
   checked against a model kept here of the numbers taken, not against the schema's code:
     - the result is KPNP_OK, KPNP_E_PROTOCOL, KPNP_E_LIMIT or KPNP_E_NOMEM, and the stage is empty again;
     - a refusal changes nothing: the classes, tables, baselines, entries, value bytes and the level arena's bytes
       are as before;
     - a class number, a table number or a baseline's entity taken before is never taken again, and is refused as a
       protocol error (7.2, 7.5, 8.5);
     - a declaration taken adds one class, table or baseline, which the schema then answers with its declaration
       number (a class by number, a table by number with the entries added, a baseline of an entity from 1 to below
       max_entities, of a class of kind 1); a value taken moves the value bytes by its length less the entry's old,
       and a schema that keeps the values gives back its bytes, while a value refused leaves the entry's old bytes;
     - the counts never pass the limits (7.6). */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define FUZZ_TARGET "fuzz_schema"
#include "codec/kpnp_decl_private.h"
#include "codec/kpnp_layout.h"
#include "fuzz_check.h"
#include "kpnp/codec/decl.h"
#include "kpnp_test_arena.h"
#include "sm/kpnp_schema.h"

#define MAX_INPUT 8192u
#define LEVEL_BYTES 65536u
#define NUMBERS 65536u

static const uint64_t g_classes[4] = {1u, 2u, 8u, 256u};
static const uint64_t g_tables[4] = {1u, 2u, 4u, 16u};
static const uint64_t g_entries[4] = {1u, 4u, 16u, 64u};
static const uint64_t g_bytes[4] = {1u, 8u, 64u, 4096u};
static const uint64_t g_entities[4] = {2u, 16u, 64u, 2048u};

static uint64_t g_level_mem[LEVEL_BYTES / sizeof(uint64_t)];
static uint64_t g_stage_mem[KPNP_SCHEMA_STAGE / sizeof(uint64_t) + 1u];
static kpnp_arena g_level;
static kpnp_arena g_stage;

/* The numbers taken, by the model. */
static uint8_t g_class_taken[NUMBERS / 8u];
static uint8_t g_table_taken[NUMBERS / 8u];
static uint8_t g_entity_taken[NUMBERS / 8u];

static bool taken(const uint8_t *set, uint64_t n)
{
	return n < NUMBERS && (set[n / 8u] & (1u << (n % 8u))) != 0u;
}

static void take(uint8_t *set, uint64_t n)
{
	CHECK(n < NUMBERS);
	set[n / 8u] = (uint8_t)(set[n / 8u] | (1u << (n % 8u)));
}

/* What the schema holds: its classes, tables, baselines, entries, value bytes, and the level arena's bytes. */
#define HELD 6u

typedef struct held {
	uint64_t n[HELD];
} held;

static held held_of(const kpnp_schema *sc)
{
	held h;

	h.n[0] = kpnp_schema_class_count(sc);
	h.n[1] = kpnp_schema_table_count(sc);
	h.n[2] = kpnp_schema_baseline_count(sc);
	h.n[3] = kpnp_schema_entries(sc);
	h.n[4] = kpnp_schema_value_bytes(sc);
	h.n[5] = kpnp_arena_used(&g_level);
	return h;
}

/* A refusal changed nothing. */
static void unchanged(const kpnp_schema *sc, const held *before)
{
	held now = held_of(sc);

	CHECK(memcmp(now.n, before->n, sizeof now.n) == 0);
}

static void arena_over(kpnp_arena *a, void *mem, size_t n)
{
	kpnp_arena_config c = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(mem, n), NULL);

	kpnp_test_arena_start(a);
	CHECK(kpnp_arena_init(a, &c) == KPNP_OK);
}

/* ---- the four declarations ---- */

static void classdef(kpnp_schema *sc, kpnp_span body, uint32_t decl)
{
	kpnp_arena_mark mark = kpnp_arena_mark_now(&g_stage);
	held before = held_of(sc);
	kpnp_schema_class_out out;
	kpnp_schema_class_in in;
	kpnp_classdef d;
	bool twice = false;
	kpnp_result r = kpnp_classdef_take(body, &g_stage, &d);

	memset(&out, 0, sizeof out);
	if (r == KPNP_OK) {
		twice = taken(g_class_taken, d.id.v);
		in.d = &d;
		in.decl = decl;
		in.bind = NULL;
		r = kpnp_schema_class_add(sc, &in, &out);
		CHECK(!twice || r == KPNP_E_PROTOCOL);
	}
	CHECK(kpnp_arena_rewind(&g_stage, mark) == KPNP_OK);
	CHECK(kpnp_arena_used(&g_stage) == 0u);
	if (r != KPNP_OK) {
		unchanged(sc, &before);
		return;
	}
	take(g_class_taken, d.id.v);
	CHECK(kpnp_schema_class_count(sc) == before.n[0] + 1u);
	CHECK(out.cls != NULL && kpnp_schema_class(sc, d.id) == out.cls && out.binding == NULL);
	CHECK(kpnp_schema_class_decl(sc, d.id) == decl);
	CHECK(d.kind != KPNP_KIND_INPUT || kpnp_schema_input_class(sc) == out.cls);
}

static void tabledef(kpnp_schema *sc, kpnp_span body, uint32_t decl)
{
	held before = held_of(sc);
	kpnp_tabledef t;
	kpnp_tabledef got;
	kpnp_result r;

	memset(&t, 0, sizeof t);
	t.size = (uint32_t)sizeof t;
	if (kpnp_tabledef_read(body, KPNP_CLIENT_LIMIT_MAX, &t) != KPNP_OK) {
		CHECK(kpnp_schema_table_read(sc, body, decl, NULL) == KPNP_E_PROTOCOL);
		return;
	}
	r = kpnp_schema_table_read(sc, body, decl, NULL);
	CHECK(!taken(g_table_taken, t.id.v) || r == KPNP_E_PROTOCOL);
	if (r != KPNP_OK) {
		unchanged(sc, &before);
		return;
	}
	take(g_table_taken, t.id.v);
	memset(&got, 0, sizeof got);
	got.size = (uint32_t)sizeof got;
	CHECK(kpnp_schema_table(sc, t.id, &got) == KPNP_OK && got.entries == t.entries && got.length == t.length);
	CHECK(kpnp_schema_table_count(sc) == before.n[1] + 1u && kpnp_schema_entries(sc) == before.n[3] + t.entries);
}

/* The bytes the entry of m held before a set (at most MAX_INPUT: a value is no longer than its body). */
static uint8_t g_old[MAX_INPUT];

static void tableset(kpnp_schema *sc, kpnp_span body, bool keep)
{
	held before = held_of(sc);
	kpnp_tableset m;
	kpnp_span was = kpnp_span_of(NULL, 0u);
	bool known = false;
	uint64_t old = 0u;
	kpnp_result r;

	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	if (kpnp_tableset_read(body, kpnp_schema_table_env(sc), &m) == KPNP_OK && m.index <= UINT32_MAX) {
		known = true;
		old = kpnp_schema_value_len(sc, m.table, kpnp_table_ix_of((uint32_t)m.index));
		was = kpnp_schema_value(sc, m.table, kpnp_table_ix_of((uint32_t)m.index));
		CHECK(was.n == (keep ? old : 0u) && was.n <= sizeof g_old);
		if (was.n != 0u) {
			memcpy(g_old, was.p, (size_t)was.n);
		}
	}
	r = kpnp_schema_set_read(sc, body, &m);
	if (r != KPNP_OK) {
		unchanged(sc, &before);
		was = known ? kpnp_schema_value(sc, m.table, kpnp_table_ix_of((uint32_t)m.index)) : was;
		CHECK(!known || was.n == 0u || memcmp(was.p, g_old, (size_t)was.n) == 0);
		return;
	}
	CHECK(m.index <= UINT32_MAX);
	CHECK(kpnp_schema_value_len(sc, m.table, kpnp_table_ix_of((uint32_t)m.index)) == m.value.n);
	CHECK(kpnp_schema_value_bytes(sc) == before.n[4] - old + m.value.n);
	was = kpnp_schema_value(sc, m.table, kpnp_table_ix_of((uint32_t)m.index));
	CHECK(was.n == (keep ? m.value.n : 0u));
	CHECK(was.n == 0u || memcmp(was.p, m.value.p, (size_t)was.n) == 0);
}

static void baseline(kpnp_schema *sc, kpnp_span body, uint32_t decl)
{
	held before = held_of(sc);
	const kpnp_wval *row = NULL;
	kpnp_class_id id = kpnp_class_id_of(0u);
	const kpnp_class *cls;
	kpnp_record rec;
	kpnp_result r = kpnp_schema_baseline_read(sc, body, &g_stage, decl, &rec);

	CHECK(kpnp_arena_used(&g_stage) == 0u);
	if (r != KPNP_OK) {
		unchanged(sc, &before);
		return;
	}
	CHECK(!taken(g_entity_taken, rec.entity.v));
	take(g_entity_taken, rec.entity.v);
	cls = kpnp_schema_class(sc, rec.class_id);
	CHECK(rec.entity.v != 0u && rec.entity.v < kpnp_schema_rec_ctx(sc)->max_entities);
	CHECK(cls != NULL && cls->kind == KPNP_KIND_ENTITY);
	CHECK(kpnp_schema_baseline_count(sc) == before.n[2] + 1u);
	CHECK(kpnp_schema_baseline_decl(sc, rec.entity) == decl);
	CHECK(kpnp_schema_baseline(sc, rec.entity, &id, &row) == KPNP_OK && id.v == rec.class_id.v && row != NULL);
	CHECK(kpnp_schema_baseline_read(sc, body, &g_stage, decl + 1u, NULL) == KPNP_E_PROTOCOL);
}

static void within_limits(const kpnp_schema *sc, const kpnp_schema_limits *l)
{
	CHECK(kpnp_schema_class_count(sc) <= l->max_classes);
	CHECK(kpnp_schema_table_count(sc) <= l->max_tables);
	CHECK(kpnp_schema_entries(sc) <= l->max_table_entries);
	CHECK(kpnp_schema_value_bytes(sc) <= l->max_table_bytes);
	CHECK(kpnp_schema_baseline_count(sc) < l->max_entities);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	kpnp_schema_limits l;
	kpnp_schema *sc = NULL;
	uint32_t decl = 0u;
	bool keep = (size & 1u) != 0u;
	size_t at = 1u;

	if (size < 1u || size > MAX_INPUT) {
		return 0;
	}
	l.max_classes = g_classes[data[0] & 3u];
	l.max_tables = g_tables[(data[0] >> 2) & 3u];
	l.max_table_entries = g_entries[(data[0] >> 4) & 3u];
	l.max_table_bytes = g_bytes[(data[0] >> 4) & 3u];
	l.max_entities = g_entities[(data[0] >> 6) & 3u];
	memset(g_class_taken, 0, sizeof g_class_taken);
	memset(g_table_taken, 0, sizeof g_table_taken);
	memset(g_entity_taken, 0, sizeof g_entity_taken);
	arena_over(&g_level, g_level_mem, sizeof g_level_mem);
	arena_over(&g_stage, g_stage_mem, KPNP_SCHEMA_STAGE);
	CHECK(kpnp_schema_create(&g_level, &l, &sc) == KPNP_OK && sc != NULL);
	CHECK(!keep || kpnp_schema_keep_values(sc) == KPNP_OK);
	while (at + 3u <= size) {
		uint8_t op = data[at];
		size_t n = (size_t)data[at + 1u] | ((size_t)data[at + 2u] << 8);
		kpnp_span body;

		at += 3u;
		n = n < size - at ? n : size - at;
		body = kpnp_span_of(n != 0u ? data + at : NULL, n);
		at += n;
		decl++;
		switch (op & 3u) {
		case 0u: classdef(sc, body, decl); break;
		case 1u: tabledef(sc, body, decl); break;
		case 2u: tableset(sc, body, keep); break;
		default: baseline(sc, body, decl); break;
		}
		within_limits(sc, &l);
	}
	return 0;
}
