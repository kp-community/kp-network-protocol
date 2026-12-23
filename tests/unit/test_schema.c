/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.schema: the schema of a level (sm/kpnp_schema.h; 7.2, 7.5, 7.6, 8.5), white-box: the rules across messages,
   each limit at its value and one past it, the bytes of the values set, the baselines kept as packed rows and given
   back through the record context, a CLASSDEF's fields staged apart from the level's memory, and every declaration
   under a level arena that runs out at each point. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "acutest.h"
#include "codec/kpnp_decl_private.h"
#include "kpnp/codec/decl.h"
#include "kpnp_test_arena.h"
#include "sm/kpnp_schema.h"

#define LEVEL_BYTES (1u << 18)
#define SWEEP_MAX 16384u

static uint8_t g_level_mem[LEVEL_BYTES];
static uint64_t g_stage_mem[KPNP_SCHEMA_STAGE / sizeof(uint64_t) + 1u];
static uint8_t g_other_mem[LEVEL_BYTES];
static kpnp_arena g_level;
static kpnp_arena g_stage;
static kpnp_arena g_other;
static kpnp_schema *g_sc;
static kpnp_fielddef g_fields[KPNP_CLASS_MAX_FIELDS];
static uint8_t g_body[1u << 16];

/* ---- set-up ---- */

static kpnp_schema_limits limits(void)
{
	kpnp_schema_limits l;

	l.max_entities = 64u;
	l.max_classes = 8u;
	l.max_tables = 4u;
	l.max_table_entries = 16u;
	l.max_table_bytes = 32u;
	return l;
}

static void arena_over(kpnp_arena *a, void *mem, size_t n)
{
	kpnp_arena_config c = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(mem, n), NULL);

	kpnp_test_arena_start(a);
	TEST_ASSERT(kpnp_arena_init(a, &c) == KPNP_OK);
}

/* A schema over lim in a fixed level arena of level_bytes, and the stage. */
static void fresh_in(const kpnp_schema_limits *lim, size_t level_bytes)
{
	arena_over(&g_level, g_level_mem, level_bytes);
	arena_over(&g_stage, g_stage_mem, KPNP_SCHEMA_STAGE);
	g_sc = NULL;
	TEST_ASSERT(kpnp_schema_create(&g_level, lim, &g_sc) == KPNP_OK);
	TEST_CHECK(g_sc != NULL);
	if (g_sc == NULL) {
		return;
	}
}

static void fresh(void)
{
	kpnp_schema_limits l = limits();

	fresh_in(&l, LEVEL_BYTES);
}

static kpnp_name name_of(const char *t)
{
	kpnp_name n;

	memset(&n, 0, sizeof n);
	n.len = (uint8_t)strlen(t);
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): a counted text, its length beside it, no zero needed */
	memcpy(n.text, t, n.len);
	return n;
}

/* Field i of g_fields: "TST_fNNN", form 0, encoding 0. */
static void field_plain(size_t i)
{
	char t[16];

	memset(&g_fields[i], 0, sizeof g_fields[i]);
	g_fields[i].size = (uint32_t)sizeof g_fields[i];
	(void)snprintf(t, sizeof t, "TST_f%03u", (unsigned)i);
	g_fields[i].name = name_of(t);
}

/* A class of n plain fields (g_fields). */
static kpnp_classdef class_def(uint32_t id, uint64_t kind, const char *name, size_t n)
{
	kpnp_classdef d;
	size_t i;

	for (i = 0u; i < n; i++) {
		field_plain(i);
	}
	memset(&d, 0, sizeof d);
	d.size = (uint32_t)sizeof d;
	d.id = kpnp_class_id_of(id);
	d.kind = kind;
	d.rate = kind == KPNP_KIND_CLIENT_EVENT ? 1u : 0u;
	d.name = name_of(name);
	d.fields = n != 0u ? g_fields : NULL;
	d.field_count = n;
	return d;
}

static kpnp_result add_def(const kpnp_classdef *d, uint32_t decl, const kpnp_bind_src *bind)
{
	kpnp_schema_class_in in;
	kpnp_schema_class_out out;

	in.d = d;
	in.decl = decl;
	in.bind = bind;
	return kpnp_schema_class_add(g_sc, &in, &out);
}

static kpnp_result add_class(uint32_t id, uint64_t kind, const char *name, uint32_t decl)
{
	kpnp_classdef d = class_def(id, kind, name, 0u);

	return add_def(&d, decl, NULL);
}

/* A class of kind 1 whose one field "TST_ix" is an index into table. */
static kpnp_result add_index_class(uint32_t id, uint32_t table)
{
	kpnp_classdef d = class_def(id, KPNP_KIND_ENTITY, "TST_indexed", 1u);

	g_fields[0].name = name_of("TST_ix");
	g_fields[0].enc = 4u;
	g_fields[0].param = table;
	return add_def(&d, 1u, NULL);
}

static kpnp_result add_table(uint32_t id, uint64_t entries, uint64_t length)
{
	kpnp_tabledef t;

	memset(&t, 0, sizeof t);
	t.size = (uint32_t)sizeof t;
	t.id = kpnp_table_id_of(id);
	t.entries = entries;
	t.length = length;
	t.name = name_of("TST_tab");
	return kpnp_schema_table_add(g_sc, &t, 1u);
}

static kpnp_result set_n(uint32_t table, uint64_t index, size_t n)
{
	static const uint8_t bytes[64] = "abcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyzabcdefghijk";
	kpnp_tableset m;

	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	m.table = kpnp_table_id_of(table);
	m.index = index;
	m.value = kpnp_span_of(n != 0u ? bytes : NULL, n);
	return kpnp_schema_set(g_sc, &m);
}

/* ---- creation ---- */

/* A NULL argument and a limit of 0 or past 4.5's range are refused; a level arena too small takes nothing. */
static void create_refusals(void)
{
	kpnp_schema_limits l = limits();
	kpnp_schema *sc = NULL;

	arena_over(&g_level, g_level_mem, LEVEL_BYTES);
	TEST_CHECK(kpnp_schema_create(NULL, &l, &sc) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_schema_create(&g_level, NULL, &sc) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_schema_create(&g_level, &l, NULL) == KPNP_E_INVALID);
	l.max_tables = 0u;
	TEST_CHECK(kpnp_schema_create(&g_level, &l, &sc) == KPNP_E_INVALID);
	l = limits();
	l.max_table_bytes = (uint64_t)KPNP_CLIENT_LIMIT_MAX + 1u;
	TEST_CHECK(kpnp_schema_create(&g_level, &l, &sc) == KPNP_E_INVALID);
	l = limits();
	arena_over(&g_level, g_level_mem, 16u);
	TEST_CHECK(kpnp_schema_create(&g_level, &l, &sc) == KPNP_E_NOMEM);
	TEST_CHECK(kpnp_arena_used(&g_level) == 0u && sc == NULL);
}

/* ---- classes ---- */

/* 7.2, REQ-CLASS-006, -007, -009: a number twice, a name twice and a second class of kind 4 break a rule; a class of
   a kind 7.2 does not define is kept. The classes keep their order and their declaration numbers. */
static void class_rules_across_messages(void)
{
	fresh();
	TEST_CHECK(add_class(1u, KPNP_KIND_PLAYER, "TST_a", 3u) == KPNP_OK);
	TEST_CHECK(add_class(1u, KPNP_KIND_ENTITY, "TST_b", 4u) == KPNP_E_PROTOCOL);
	TEST_CHECK(add_class(2u, KPNP_KIND_ENTITY, "TST_a", 4u) == KPNP_E_PROTOCOL);
	TEST_CHECK(add_class(3u, KPNP_KIND_INPUT, "TST_in", 5u) == KPNP_OK);
	TEST_CHECK(add_class(4u, KPNP_KIND_INPUT, "TST_in2", 6u) == KPNP_E_PROTOCOL);
	TEST_CHECK(add_class(9u, 9u, "TST_odd", 7u) == KPNP_OK);
	TEST_CHECK(add_class(0u, KPNP_KIND_ENTITY, "TST_zero", 8u) == KPNP_E_PROTOCOL);
	TEST_CHECK(kpnp_schema_class_count(g_sc) == 3u);
	TEST_CHECK(kpnp_schema_input_class(g_sc) == kpnp_schema_class(g_sc, kpnp_class_id_of(3u)));
	TEST_CHECK(kpnp_schema_rec_ctx(g_sc)->input_class == kpnp_schema_input_class(g_sc));
	TEST_CHECK(kpnp_schema_class_at(g_sc, 0u) == kpnp_schema_class(g_sc, kpnp_class_id_of(1u)));
	TEST_CHECK(kpnp_schema_class_at(g_sc, 2u) == kpnp_schema_class(g_sc, kpnp_class_id_of(9u)));
	TEST_CHECK(kpnp_schema_class_at(g_sc, 3u) == NULL);
	TEST_CHECK(kpnp_schema_class(g_sc, kpnp_class_id_of(2u)) == NULL);
	TEST_CHECK(kpnp_schema_class_decl(g_sc, kpnp_class_id_of(1u)) == 3u);
	TEST_CHECK(kpnp_schema_class_decl(g_sc, kpnp_class_id_of(9u)) == 7u);
	TEST_CHECK(kpnp_schema_class_decl(g_sc, kpnp_class_id_of(2u)) == 0u);
	TEST_CHECK(kpnp_schema_rec_ctx(g_sc)->class_of(kpnp_schema_rec_ctx(g_sc)->user, kpnp_class_id_of(9u)) ==
		kpnp_schema_class(g_sc, kpnp_class_id_of(9u)));
}

/* 7.6, REQ-LIMIT-002: max_classes classes are taken, whatever their kind; one more passes the limit and takes
   nothing. */
static void class_limit_at_n_and_n_plus_1(void)
{
	kpnp_schema_limits l = limits();
	size_t used;

	l.max_classes = 3u;
	fresh_in(&l, LEVEL_BYTES);
	TEST_CHECK(add_class(1u, KPNP_KIND_PLAYER, "TST_a", 1u) == KPNP_OK);
	TEST_CHECK(add_class(2u, 9u, "TST_b", 2u) == KPNP_OK);
	TEST_CHECK(add_class(3u, KPNP_KIND_ENTITY, "TST_c", 3u) == KPNP_OK);
	used = kpnp_arena_used(&g_level);
	TEST_CHECK(add_class(4u, KPNP_KIND_ENTITY, "TST_d", 4u) == KPNP_E_LIMIT);
	TEST_CHECK(kpnp_schema_class_count(g_sc) == 3u && kpnp_arena_used(&g_level) == used);
}

/* 7.2, 7.3, REQ-FORM-005: an index field is compiled against the tables declared so far: one naming a table not
   declared breaks a rule, and the same class compiles once the table is. */
static void class_index_field_needs_its_table(void)
{
	kpnp_tabledef t;

	fresh();
	TEST_CHECK(add_index_class(5u, 1u) == KPNP_E_PROTOCOL);
	TEST_CHECK(add_table(1u, 4u, 8u) == KPNP_OK);
	TEST_CHECK(add_index_class(5u, 1u) == KPNP_OK);
	TEST_CHECK(add_index_class(6u, 2u) == KPNP_E_PROTOCOL);
	TEST_CHECK(kpnp_schema_class(g_sc, kpnp_class_id_of(5u)) != NULL);
	memset(&t, 0, sizeof t);
	t.size = (uint32_t)sizeof t;
	TEST_CHECK(kpnp_schema_table_env(g_sc)->table_of(kpnp_schema_table_env(g_sc)->user, kpnp_table_id_of(1u), &t) ==
		KPNP_OK);
	TEST_CHECK(t.entries == 4u && t.length == 8u);
	TEST_CHECK(kpnp_schema_table_env(g_sc)->table_of(kpnp_schema_table_env(g_sc)->user, kpnp_table_id_of(2u), &t) ==
		KPNP_EMPTY);
}

/* A binding is compiled with its class; one the binding compiler refuses leaves the class unbound, which is not an
   error of the declaration. */
static void class_binding_kept_or_refused(void)
{
	kpnp_bind_elem e;
	kpnp_bind_src src;
	kpnp_schema_class_in in;
	kpnp_schema_class_out out;
	kpnp_classdef d;
	size_t row = 0u;

	fresh();
	memset(&out, 0, sizeof out);
	memset(&e, 0, sizeof e);
	e.ctype = KPNP_CT_U32;
	e.name = name_of("TST_f000");
	memset(&src, 0, sizeof src);
	src.elems = &e;
	src.count = 1u;
	src.row_size = 4u;
	src.max_entities = 64u;
	src.client = true;
	d = class_def(1u, KPNP_KIND_PLAYER, "TST_p", 1u);
	in.d = &d;
	in.decl = 1u;
	in.bind = &src;
	TEST_CHECK(kpnp_schema_class_add(g_sc, &in, &out) == KPNP_OK);
	TEST_CHECK(out.binding != NULL && out.bind_result == KPNP_OK && out.cls != NULL);
	TEST_CHECK(kpnp_schema_binding(g_sc, kpnp_class_id_of(1u), &row) == out.binding && row == 4u);
	src.row_size = 2u; /* the member no longer lies in the row */
	d = class_def(2u, KPNP_KIND_ENTITY, "TST_e", 1u);
	TEST_CHECK(kpnp_schema_class_add(g_sc, &in, &out) == KPNP_OK);
	TEST_CHECK(out.binding == NULL && out.bind_result != KPNP_OK && out.cls != NULL);
	TEST_CHECK(kpnp_schema_binding(g_sc, kpnp_class_id_of(2u), &row) == NULL && row == 0u);
	TEST_CHECK(kpnp_schema_binding(g_sc, kpnp_class_id_of(7u), NULL) == NULL);
}

/* ---- tables ---- */

/* 7.5, REQ-TABLE-008, -009, -007: a number of 0 or past 65535, and one declared before, break a rule; a table of
   no entries and two tables of one name are kept. */
static void table_rules(void)
{
	kpnp_tabledef t;

	fresh();
	TEST_CHECK(add_table(0u, 1u, 1u) == KPNP_E_PROTOCOL);
	TEST_CHECK(add_table(65536u, 1u, 1u) == KPNP_E_PROTOCOL);
	TEST_CHECK(add_table(65535u, 2u, 8u) == KPNP_OK);
	TEST_CHECK(add_table(65535u, 1u, 1u) == KPNP_E_PROTOCOL);
	TEST_CHECK(add_table(1u, 0u, 8u) == KPNP_OK); /* same name, no entries */
	TEST_CHECK(kpnp_schema_table_count(g_sc) == 2u && kpnp_schema_entries(g_sc) == 2u);
	memset(&t, 0, sizeof t);
	t.size = (uint32_t)sizeof t;
	TEST_CHECK(kpnp_schema_table(g_sc, kpnp_table_id_of(65535u), &t) == KPNP_OK && t.entries == 2u);
	TEST_CHECK(kpnp_schema_table(g_sc, kpnp_table_id_of(2u), &t) == KPNP_EMPTY);
	TEST_CHECK(set_n(1u, 0u, 1u) == KPNP_E_PROTOCOL); /* a table of no entries has no index */
}

/* 7.6, REQ-LIMIT-003: max_tables tables and max_table_entries entries in all are taken; one table more, or one entry
   more, passes the limit and takes nothing. */
static void table_limits_at_n_and_n_plus_1(void)
{
	size_t used;

	fresh();
	TEST_CHECK(add_table(1u, 5u, 8u) == KPNP_OK);
	TEST_CHECK(add_table(2u, 5u, 8u) == KPNP_OK);
	TEST_CHECK(add_table(3u, 6u, 8u) == KPNP_OK);
	TEST_CHECK(kpnp_schema_entries(g_sc) == 16u);
	used = kpnp_arena_used(&g_level);
	TEST_CHECK(add_table(4u, 1u, 8u) == KPNP_E_LIMIT);
	TEST_CHECK(kpnp_arena_used(&g_level) == used);
	TEST_CHECK(add_table(4u, 0u, 8u) == KPNP_OK);
	TEST_CHECK(add_table(5u, 0u, 8u) == KPNP_E_LIMIT);
	TEST_CHECK(kpnp_schema_table_count(g_sc) == 4u && kpnp_schema_entries(g_sc) == 16u);
}

/* 7.5, REQ-TABLE-001, -003 to -006: a value is set in a declared table, below its entries, no longer than its
   length and with no zero byte, at any time; anything else breaks a rule and changes nothing. */
static void set_rules(void)
{
	kpnp_tableset m;
	uint8_t zero[3] = {'a', 0u, 'b'};

	fresh();
	TEST_CHECK(set_n(1u, 0u, 1u) == KPNP_E_PROTOCOL);
	TEST_CHECK(add_table(1u, 4u, 8u) == KPNP_OK);
	TEST_CHECK(set_n(1u, 4u, 1u) == KPNP_E_PROTOCOL);
	TEST_CHECK(set_n(1u, 3u, 9u) == KPNP_E_PROTOCOL);
	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	m.table = kpnp_table_id_of(1u);
	m.value = kpnp_span_of(zero, sizeof zero);
	TEST_CHECK(kpnp_schema_set(g_sc, &m) == KPNP_E_PROTOCOL);
	TEST_CHECK(kpnp_schema_value_bytes(g_sc) == 0u);
	TEST_CHECK(set_n(1u, 3u, 8u) == KPNP_OK);
	TEST_CHECK(kpnp_schema_value_len(g_sc, kpnp_table_id_of(1u), kpnp_table_ix_of(3u)) == 8u);
	TEST_CHECK(kpnp_schema_value_len(g_sc, kpnp_table_id_of(1u), kpnp_table_ix_of(4u)) == 0u);
	TEST_CHECK(kpnp_schema_value_len(g_sc, kpnp_table_id_of(2u), kpnp_table_ix_of(0u)) == 0u);
}

/* 7.5, 7.6, REQ-LIMIT-004: the values set at one time hold max_table_bytes and no more; an entry set again counts
   its new value only, and an empty value clears it. */
static void set_bytes_limit_and_empty_clears(void)
{
	fresh();
	TEST_CHECK(add_table(1u, 4u, 32u) == KPNP_OK);
	TEST_CHECK(set_n(1u, 0u, 16u) == KPNP_OK);
	TEST_CHECK(set_n(1u, 1u, 16u) == KPNP_OK);
	TEST_CHECK(kpnp_schema_value_bytes(g_sc) == 32u);
	TEST_CHECK(set_n(1u, 2u, 1u) == KPNP_E_LIMIT);
	TEST_CHECK(kpnp_schema_value_bytes(g_sc) == 32u);
	TEST_CHECK(set_n(1u, 0u, 0u) == KPNP_OK);
	TEST_CHECK(kpnp_schema_value_bytes(g_sc) == 16u);
	TEST_CHECK(kpnp_schema_value_len(g_sc, kpnp_table_id_of(1u), kpnp_table_ix_of(0u)) == 0u);
	TEST_CHECK(set_n(1u, 2u, 1u) == KPNP_OK);
	TEST_CHECK(set_n(1u, 1u, 31u) == KPNP_OK); /* 16 out, 31 in: 32 */
	TEST_CHECK(set_n(1u, 1u, 32u) == KPNP_E_LIMIT);
	TEST_CHECK(kpnp_schema_value_bytes(g_sc) == 32u);
}

/* ---- baselines ---- */

/* Class 10: kind 1, a form 0 field and a form 2 field of up to 8 bytes; class 11: kind 2. */
static void baseline_classes(void)
{
	kpnp_classdef d = class_def(10u, KPNP_KIND_ENTITY, "TST_ent", 2u);

	g_fields[1].form = 2u;
	g_fields[1].param = 8u;
	TEST_ASSERT(add_def(&d, 1u, NULL) == KPNP_OK);
	TEST_ASSERT(add_class(11u, KPNP_KIND_PLAYER, "TST_pl", 2u) == KPNP_OK);
}

static kpnp_result add_baseline(uint32_t e, uint32_t cls, uint64_t v, const char *s, uint32_t decl)
{
	kpnp_wval row[2];

	memset(row, 0, sizeof row);
	row[0].v = v;
	row[1].bytes = kpnp_span_of(s, strlen(s));
	return kpnp_schema_baseline_add(g_sc, kpnp_entity_of(e), kpnp_class_id_of(cls), row, decl);
}

/* 8.5, REQ-BASELINE-004 to -007: a baseline for entity 0, at or past max_entities, of a class not of kind 1 or not
   declared, and a second for an entity, break a rule; one that is taken is given back as it was, through the
   schema and its record context, with its declaration number. */
static void baseline_rules(void)
{
	const kpnp_rec_ctx *ctx;
	const kpnp_wval *row = NULL;
	kpnp_class_id id = kpnp_class_id_of(0u);

	fresh();
	baseline_classes();
	TEST_CHECK(add_baseline(0u, 10u, 1u, "a", 3u) == KPNP_E_PROTOCOL);
	TEST_CHECK(add_baseline(64u, 10u, 1u, "a", 3u) == KPNP_E_PROTOCOL);
	TEST_CHECK(add_baseline(5u, 11u, 1u, "a", 3u) == KPNP_E_PROTOCOL);
	TEST_CHECK(add_baseline(5u, 12u, 1u, "a", 3u) == KPNP_E_PROTOCOL);
	TEST_CHECK(add_baseline(63u, 10u, 7u, "", 3u) == KPNP_OK);
	TEST_CHECK(add_baseline(5u, 10u, 0x1234u, "abc", 4u) == KPNP_OK);
	TEST_CHECK(add_baseline(5u, 10u, 1u, "x", 5u) == KPNP_E_PROTOCOL);
	TEST_CHECK(kpnp_schema_baseline_count(g_sc) == 2u);
	TEST_CHECK(kpnp_schema_baseline_decl(g_sc, kpnp_entity_of(5u)) == 4u);
	TEST_CHECK(kpnp_schema_baseline_decl(g_sc, kpnp_entity_of(6u)) == 0u);
	TEST_CHECK(kpnp_schema_baseline(g_sc, kpnp_entity_of(5u), &id, &row) == KPNP_OK);
	TEST_CHECK(row != NULL);
	if (row == NULL) {
		return;
	}
	TEST_CHECK(id.v == 10u && row[0].v == 0x1234u && row[1].bytes.n == 3u);
	TEST_CHECK(row[1].bytes.n == 3u && memcmp(row[1].bytes.p, "abc", 3u) == 0);
	TEST_CHECK(kpnp_schema_baseline(g_sc, kpnp_entity_of(6u), &id, &row) == KPNP_EMPTY);
	ctx = kpnp_schema_rec_ctx(g_sc);
	row = NULL;
	TEST_CHECK(ctx->start_of(ctx->user, KPNP_START_BASELINE, kpnp_entity_of(63u), kpnp_class_id_of(10u), &id, &row) ==
		KPNP_OK);
	TEST_CHECK(row != NULL);
	if (row == NULL) {
		return;
	}
	TEST_CHECK(id.v == 10u && row[0].v == 7u && row[1].bytes.n == 0u);
	TEST_CHECK(ctx->start_of(ctx->user, KPNP_START_BASE, kpnp_entity_of(63u), kpnp_class_id_of(0u), &id, &row) ==
		KPNP_EMPTY);
	TEST_CHECK(ctx->max_entities == 64u);
}

/* 8.5: a BASELINE body read in the stage, which is empty again after; a second for its entity, and a body cut
   short, break a rule. */
static void baseline_read_in_stage(void)
{
	const uint8_t body[] = {0x05u, 0x0Au, 0x0Cu, 0x03u, 0x02u, 'h', 'i'}; /* entity 5, class 10, head {2,3} */
	kpnp_record rec;

	fresh();
	baseline_classes();
	memset(&rec, 0, sizeof rec);
	TEST_CHECK(kpnp_schema_baseline_read(g_sc, kpnp_span_of(body, sizeof body), &g_stage, 9u, &rec) == KPNP_OK);
	TEST_CHECK(rec.entity.v == 5u && rec.class_id.v == 10u);
	TEST_CHECK(kpnp_arena_used(&g_stage) == 0u);
	TEST_CHECK(kpnp_schema_baseline_decl(g_sc, kpnp_entity_of(5u)) == 9u);
	TEST_CHECK(kpnp_schema_baseline_read(g_sc, kpnp_span_of(body, sizeof body), &g_stage, 10u, NULL) ==
		KPNP_E_PROTOCOL);
	TEST_CHECK(kpnp_schema_baseline_read(g_sc, kpnp_span_of(body, 3u), &g_stage, 10u, NULL) == KPNP_E_PROTOCOL);
	TEST_CHECK(kpnp_arena_used(&g_stage) == 0u && kpnp_schema_baseline_count(g_sc) == 1u);
}

/* ---- values kept ---- */

static bool value_is(uint32_t table, uint32_t index, size_t n)
{
	static const uint8_t bytes[64] = "abcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyzabcdefghijk";
	kpnp_span v = kpnp_schema_value(g_sc, kpnp_table_id_of(table), kpnp_table_ix_of(index));

	return v.n == n && (n == 0u || memcmp(v.p, bytes, n) == 0);
}

/* 7.5, 7.6: a schema that keeps the values gives each back; an entry's block grows by doubling to its table's
   length and is then reused, so one entry set again and again at the byte limit leaves the level arena as it was.
   keep_values is refused once a table is declared; a schema that keeps lengths only gives no bytes. */
static void values_kept_in_blocks_reused(void)
{
	size_t used;
	int k;

	fresh();
	TEST_CHECK(kpnp_schema_keep_values(NULL) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_schema_keep_values(g_sc) == KPNP_OK);
	TEST_CHECK(add_table(1u, 4u, 32u) == KPNP_OK);
	TEST_CHECK(kpnp_schema_keep_values(g_sc) == KPNP_E_STATE);
	TEST_CHECK(set_n(1u, 2u, 3u) == KPNP_OK && value_is(1u, 2u, 3u));
	TEST_CHECK(set_n(1u, 2u, 32u) == KPNP_OK && value_is(1u, 2u, 32u)); /* 3, 6, 12, 24, 48: the length, 32 */
	used = kpnp_arena_used(&g_level);
	for (k = 0; k < 100; k++) {
		TEST_CHECK(set_n(1u, 2u, (size_t)(k % 2 == 0 ? 32 : 1)) == KPNP_OK); /* the byte limit, 32 */
	}
	TEST_CHECK(kpnp_arena_used(&g_level) == used && value_is(1u, 2u, 1u));
	TEST_CHECK(set_n(1u, 2u, 0u) == KPNP_OK && value_is(1u, 2u, 0u) && kpnp_schema_value_count(g_sc) == 0u);
	TEST_CHECK(set_n(1u, 2u, 32u) == KPNP_OK && kpnp_arena_used(&g_level) == used);
	TEST_CHECK(value_is(1u, 0u, 0u) && value_is(1u, 4u, 0u) && value_is(2u, 0u, 0u));
	fresh();
	TEST_CHECK(add_table(1u, 4u, 32u) == KPNP_OK && set_n(1u, 2u, 3u) == KPNP_OK && value_is(1u, 2u, 0u));
	TEST_CHECK(kpnp_schema_value_len(g_sc, kpnp_table_id_of(1u), kpnp_table_ix_of(2u)) == 3u);
}

/* 7.5: a larger value the level arena cannot hold is KPNP_E_NOMEM, and the entry keeps its value, the totals
   theirs and the arena its use. */
static void value_nomem_keeps_the_old(void)
{
	size_t used;
	void *p = NULL;

	fresh();
	TEST_ASSERT(kpnp_schema_keep_values(g_sc) == KPNP_OK);
	TEST_ASSERT(add_table(1u, 4u, 32u) == KPNP_OK);
	TEST_ASSERT(set_n(1u, 1u, 4u) == KPNP_OK);
	used = kpnp_arena_used(&g_level);
	TEST_ASSERT(kpnp_arena_alloc(&g_level, LEVEL_BYTES - used, 1u, &p) == KPNP_OK);
	used = kpnp_arena_used(&g_level);
	TEST_CHECK(set_n(1u, 1u, 5u) == KPNP_E_NOMEM);
	TEST_CHECK(value_is(1u, 1u, 4u) && kpnp_schema_value_bytes(g_sc) == 4u && kpnp_schema_value_count(g_sc) == 1u);
	TEST_CHECK(set_n(1u, 2u, 1u) == KPNP_E_NOMEM && kpnp_schema_value_count(g_sc) == 1u);
	TEST_CHECK(kpnp_arena_used(&g_level) == used);
	TEST_CHECK(set_n(1u, 1u, 2u) == KPNP_OK && value_is(1u, 1u, 2u)); /* it fits the block */
}

/* The values set, in the order of the tables and their entries' indices; an entry cleared left out. */
static void values_walk(void)
{
	kpnp_schema_cursor c;
	kpnp_tableset m;

	memset(&c, 0, sizeof c);
	m.size = (uint32_t)sizeof m;
	TEST_CHECK(kpnp_schema_value_next(g_sc, &c, &m) == KPNP_OK && m.table.v == 3u && m.index == 1u);
	TEST_CHECK(m.value.n == 1u && m.value.p[0] == 'a');
	TEST_CHECK(kpnp_schema_value_next(g_sc, &c, &m) == KPNP_OK && m.table.v == 1u && m.index == 0u);
	TEST_CHECK(kpnp_schema_value_next(g_sc, &c, &m) == KPNP_OK && m.table.v == 1u && m.index == 3u);
	TEST_CHECK(m.value.n == 2u && memcmp(m.value.p, "ab", 2u) == 0);
	TEST_CHECK(kpnp_schema_value_next(g_sc, &c, &m) == KPNP_EMPTY && kpnp_schema_value_count(g_sc) == 3u);
	TEST_CHECK(kpnp_schema_value_next(g_sc, &c, &m) == KPNP_EMPTY);
}

/* Baselines of entities 9 and 5, given back in that order. */
static void baselines_walk(void)
{
	kpnp_schema_cursor c;
	kpnp_baseline_item b;

	baseline_classes();
	TEST_CHECK(add_baseline(9u, 10u, 7u, "x", 4u) == KPNP_OK && add_baseline(5u, 10u, 8u, "yz", 5u) == KPNP_OK);
	memset(&c, 0, sizeof c);
	b.size = (uint32_t)sizeof b;
	TEST_CHECK(kpnp_schema_baseline_next(g_sc, &c, &b) == KPNP_OK && b.entity.v == 9u && b.row[0].v == 7u);
	TEST_CHECK(b.cls == kpnp_schema_class(g_sc, kpnp_class_id_of(10u)) && b.row[1].bytes.n == 1u);
	TEST_CHECK(kpnp_schema_baseline_next(g_sc, &c, &b) == KPNP_OK && b.entity.v == 5u && b.row[0].v == 8u);
	TEST_CHECK(b.row[1].bytes.n == 2u && memcmp(b.row[1].bytes.p, "yz", 2u) == 0);
	TEST_CHECK(kpnp_schema_baseline_next(g_sc, &c, &b) == KPNP_EMPTY);
	TEST_CHECK(kpnp_schema_baseline_next(NULL, &c, &b) == KPNP_E_INVALID);
}

/* The cursors give the tables and the baselines in the order of declaration, and the values set by table in that
   order and by index, an entry cleared left out; KPNP_EMPTY past the last, and again after. */
static void cursors_in_declaration_order(void)
{
	kpnp_schema_cursor c;
	kpnp_tabledef t;
	kpnp_tableset m;

	fresh();
	memset(&c, 0, sizeof c);
	m.size = (uint32_t)sizeof m;
	TEST_CHECK(kpnp_schema_value_next(g_sc, &c, &m) == KPNP_E_STATE); /* lengths only */
	TEST_CHECK(kpnp_schema_keep_values(g_sc) == KPNP_OK);
	TEST_CHECK(add_table(3u, 2u, 8u) == KPNP_OK && add_table(1u, 4u, 8u) == KPNP_OK);
	TEST_CHECK(set_n(1u, 3u, 2u) == KPNP_OK && set_n(3u, 1u, 1u) == KPNP_OK && set_n(1u, 0u, 3u) == KPNP_OK);
	TEST_CHECK(set_n(1u, 1u, 1u) == KPNP_OK && set_n(1u, 1u, 0u) == KPNP_OK); /* set, then cleared */
	t.size = (uint32_t)sizeof t;
	TEST_CHECK(kpnp_schema_table_next(g_sc, &c, &t) == KPNP_OK && t.id.v == 3u);
	TEST_CHECK(kpnp_schema_table_next(g_sc, &c, &t) == KPNP_OK && t.id.v == 1u && t.entries == 4u);
	TEST_CHECK(kpnp_schema_table_next(g_sc, &c, &t) == KPNP_EMPTY);
	TEST_CHECK(kpnp_schema_table_next(g_sc, &c, &t) == KPNP_EMPTY);
	values_walk();
	baselines_walk();
}

/* Classes or tables forgotten after the first n are as if never declared: their numbers and names may be declared
   again, the input class and the entries go with them, and a larger n changes nothing. */
static void classes_and_tables_forgotten(void)
{
	fresh();
	TEST_CHECK(add_class(1u, KPNP_KIND_PLAYER, "TST_a", 2u) == KPNP_OK);
	TEST_CHECK(add_class(2u, KPNP_KIND_INPUT, "TST_b", 3u) == KPNP_OK);
	TEST_CHECK(add_class(3u, KPNP_KIND_ENTITY, "TST_c", 4u) == KPNP_OK);
	kpnp_schema_classes_keep(g_sc, 5u);
	TEST_CHECK(kpnp_schema_class_count(g_sc) == 3u);
	kpnp_schema_classes_keep(g_sc, 1u);
	TEST_CHECK(kpnp_schema_class_count(g_sc) == 1u && kpnp_schema_input_class(g_sc) == NULL);
	TEST_CHECK(kpnp_schema_class(g_sc, kpnp_class_id_of(2u)) == NULL && kpnp_schema_class_at(g_sc, 1u) == NULL);
	TEST_CHECK(add_class(3u, KPNP_KIND_INPUT, "TST_b", 5u) == KPNP_OK && kpnp_schema_input_class(g_sc) != NULL);
	TEST_CHECK(kpnp_schema_class_at(g_sc, 1u) == kpnp_schema_class(g_sc, kpnp_class_id_of(3u)));
	kpnp_schema_classes_keep(g_sc, 0u);
	TEST_CHECK(kpnp_schema_class_count(g_sc) == 0u && kpnp_schema_class_at(g_sc, 0u) == NULL);
	TEST_CHECK(add_class(1u, KPNP_KIND_PLAYER, "TST_a", 2u) == KPNP_OK);
	TEST_CHECK(add_table(1u, 5u, 8u) == KPNP_OK && add_table(2u, 6u, 8u) == KPNP_OK);
	kpnp_schema_tables_keep(g_sc, 1u);
	TEST_CHECK(kpnp_schema_table_count(g_sc) == 1u && kpnp_schema_entries(g_sc) == 5u);
	TEST_CHECK(add_table(2u, 11u, 8u) == KPNP_OK && kpnp_schema_entries(g_sc) == 16u);
	kpnp_schema_tables_keep(g_sc, 0u);
	TEST_CHECK(kpnp_schema_table_count(g_sc) == 0u && kpnp_schema_entries(g_sc) == 0u);
	TEST_CHECK(add_table(2u, 16u, 8u) == KPNP_OK);
}

/* ---- staging ---- */

/* 7.6: a CLASSDEF of 255 fields read in the stage leaves the level arena holding what compiling the class takes
   and the schema's own node, nothing of the field definitions; read in place, the same body leaves them. */
static void classdef_staged_leaves_level_clean(void)
{
	kpnp_classdef d = class_def(1u, KPNP_KIND_ENTITY, "TST_wide", KPNP_CLASS_MAX_FIELDS);
	const kpnp_class *cls = NULL;
	kpnp_classdef taken;
	size_t len = 0u;
	size_t before;
	size_t staged;
	size_t compiled;
	size_t in_place;

	fresh();
	TEST_ASSERT(kpnp_classdef_write(&d, kpnp_mspan_of(g_body, sizeof g_body), &len) == KPNP_OK);
	before = kpnp_arena_used(&g_level);
	TEST_ASSERT(kpnp_classdef_take(kpnp_span_of(g_body, len), &g_stage, &taken) == KPNP_OK);
	TEST_CHECK(taken.field_count == KPNP_CLASS_MAX_FIELDS);
	TEST_CHECK(add_def(&taken, 1u, NULL) == KPNP_OK);
	staged = kpnp_arena_used(&g_level) - before;
	TEST_CHECK(kpnp_arena_used(&g_stage) >= KPNP_CLASS_MAX_FIELDS * sizeof(kpnp_fielddef));
	TEST_CHECK(kpnp_arena_used(&g_stage) <= KPNP_SCHEMA_STAGE);
	arena_over(&g_other, g_other_mem, sizeof g_other_mem);
	TEST_ASSERT(kpnp_class_compile(&taken, kpnp_schema_table_env(g_sc), &g_other, &cls) == KPNP_OK);
	compiled = kpnp_arena_used(&g_other);
	arena_over(&g_other, g_other_mem, sizeof g_other_mem);
	TEST_ASSERT(kpnp_classdef_read(kpnp_span_of(g_body, len), kpnp_schema_table_env(g_sc), &g_other, &cls) ==
		KPNP_OK);
	in_place = kpnp_arena_used(&g_other);
	TEST_CHECK_(staged <= compiled + 128u, "staged %u, compiled %u", (unsigned)staged, (unsigned)compiled);
	TEST_CHECK(in_place >= compiled + KPNP_CLASS_MAX_FIELDS * sizeof(kpnp_fielddef));
}

/* ---- the allocation sweep ---- */

typedef kpnp_result (*declare_fn)(void);

static kpnp_result declare_class(void)
{
	kpnp_classdef d = class_def(20u, KPNP_KIND_ENTITY, "TST_swept", 3u);
	kpnp_bind_elem e;
	kpnp_bind_src src;

	memset(&e, 0, sizeof e);
	e.ctype = KPNP_CT_U32;
	e.name = name_of("TST_f001");
	memset(&src, 0, sizeof src);
	src.elems = &e;
	src.count = 1u;
	src.row_size = 4u;
	src.client = true;
	return add_def(&d, 2u, &src);
}

static kpnp_result declare_table(void)
{
	return add_table(7u, 6u, 8u);
}

static kpnp_result declare_value(void)
{
	return set_n(1u, 1u, 4u);
}

static kpnp_result declare_baseline(void)
{
	return add_baseline(9u, 10u, 3u, "ab", 2u);
}

/* Entry 0 of table 1, set to 2 bytes by sweep_level, set to 8: a schema that keeps the values takes a larger
   block. */
static kpnp_result declare_value_grown(void)
{
	return set_n(1u, 0u, 8u);
}

/* The sweep's schemas keep the values (kpnp_schema_keep_values) in its second round. */
static bool g_keep;

/* What the schema holds, to show a refusal changed nothing. */
typedef struct held {
	size_t classes;
	size_t tables;
	size_t baselines;
	uint64_t entries;
	uint64_t bytes;
	size_t used;
	kpnp_span value0; /* entry 0 of table 1, kept */
} held;

static held held_now(void)
{
	held h;

	h.classes = kpnp_schema_class_count(g_sc);
	h.tables = kpnp_schema_table_count(g_sc);
	h.baselines = kpnp_schema_baseline_count(g_sc);
	h.entries = kpnp_schema_entries(g_sc);
	h.bytes = kpnp_schema_value_bytes(g_sc);
	h.used = kpnp_arena_used(&g_level);
	h.value0 = kpnp_schema_value(g_sc, kpnp_table_id_of(1u), kpnp_table_ix_of(0u));
	return h;
}

static bool held_same(const held *a, const held *b)
{
	return a->classes == b->classes && a->tables == b->tables && a->baselines == b->baselines &&
	       a->entries == b->entries && a->bytes == b->bytes && a->used == b->used && a->value0.n == b->value0.n &&
	       (a->value0.n == 0u || memcmp(a->value0.p, b->value0.p, a->value0.n) == 0);
}

/* The schema with a table, a value of it set and the baseline classes, then the level arena filled to room bytes
   left. */
static void sweep_level(size_t room)
{
	size_t used;
	void *p = NULL;

	fresh();
	if (g_keep) {
		TEST_ASSERT(kpnp_schema_keep_values(g_sc) == KPNP_OK);
	}
	TEST_ASSERT(add_table(1u, 4u, 8u) == KPNP_OK);
	TEST_ASSERT(set_n(1u, 0u, 2u) == KPNP_OK);
	baseline_classes();
	used = kpnp_arena_used(&g_level);
	if (LEVEL_BYTES - used > room) {
		TEST_ASSERT(kpnp_arena_alloc(&g_level, LEVEL_BYTES - used - room, 1u, &p) == KPNP_OK);
	}
}

/* KPNP_E_NOMEM at every point a declaration takes level memory, with nothing taken (the value kept before
   included), until it fits; in a schema that keeps lengths only, and in one that keeps the values. */
static void sweep_alloc_each_declaration(void)
{
	static const declare_fn fns[] = {declare_class, declare_table, declare_value, declare_baseline,
		declare_value_grown};
	size_t k;
	size_t i;

	for (k = 0u; k < 2u * (sizeof fns / sizeof fns[0]); k++) {
		i = k % (sizeof fns / sizeof fns[0]);
		g_keep = k >= sizeof fns / sizeof fns[0];
		size_t room;
		bool done = false;

		for (room = 0u; room < SWEEP_MAX && !done; room++) {
			held before;
			kpnp_result r;

			sweep_level(room);
			before = held_now();
			r = fns[i]();
			done = r == KPNP_OK;
			if (!done) {
				held after = held_now();

				TEST_CHECK_(r == KPNP_E_NOMEM, "declaration %u, %u bytes free: %d", (unsigned)i,
					(unsigned)room, (int)r);
				TEST_CHECK(held_same(&before, &after));
			}
		}
		TEST_CHECK_(done, "declaration %u never fits", (unsigned)i);
	}
}

TEST_LIST = {
	{"create_refusals", create_refusals},
	{"class_rules_across_messages", class_rules_across_messages},
	{"class_limit_at_n_and_n_plus_1", class_limit_at_n_and_n_plus_1},
	{"class_index_field_needs_its_table", class_index_field_needs_its_table},
	{"class_binding_kept_or_refused", class_binding_kept_or_refused},
	{"table_rules", table_rules},
	{"table_limits_at_n_and_n_plus_1", table_limits_at_n_and_n_plus_1},
	{"set_rules", set_rules},
	{"set_bytes_limit_and_empty_clears", set_bytes_limit_and_empty_clears},
	{"baseline_rules", baseline_rules},
	{"baseline_read_in_stage", baseline_read_in_stage},
	{"classdef_staged_leaves_level_clean", classdef_staged_leaves_level_clean},
	{"sweep_alloc_each_declaration", sweep_alloc_each_declaration},
	{"values_kept_in_blocks_reused", values_kept_in_blocks_reused},
	{"value_nomem_keeps_the_old", value_nomem_keeps_the_old},
	{"cursors_in_declaration_order", cursors_in_declaration_order},
	{"classes_and_tables_forgotten", classes_and_tables_forgotten},
	{NULL, NULL}
};
