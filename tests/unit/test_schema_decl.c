/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.schema_decl: a schema's declarations as the kpnp_decl_set a writer reads (sm/kpnp_schema.h; 7.2, 7.5, 8.5,
   13): each list in order and walked again from its start when an index behind is asked for, the owner the caller
   gave, the baselines a peer of max_entities holds (kpnp_schema_baseline_held), the room kept values take
   (kpnp_schema_values_need), and the messages kpnp_decl_write_next makes of the set. */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "kpnp/codec/decl.h"
#include "kpnp_test_arena.h"
#include "sm/kpnp_schema.h"

#define LEVEL_BYTES (1u << 18)
#define MAX_ENTITIES 64u
#define CLASSES 3u
#define TABLES 2u
#define VALUES 2u

static uint8_t g_level_mem[LEVEL_BYTES];
static kpnp_arena g_level;
static kpnp_schema *g_sc;
static kpnp_fielddef g_fields[KPNP_CLASS_MAX_FIELDS];

/* ---- set-up ---- */

static kpnp_name name_of(const char *t)
{
	kpnp_name n;

	memset(&n, 0, sizeof n);
	n.len = (uint8_t)strlen(t);
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): a counted text, its length beside it, no zero needed */
	memcpy(n.text, t, n.len);
	return n;
}

/* A class of kind with one field: a plain one, or (entity_ref) one that holds an entity number. */
static kpnp_result add_class(uint32_t id, uint64_t kind, const char *name, bool entity_ref, uint32_t decl)
{
	kpnp_schema_class_in in;
	kpnp_schema_class_out out;
	kpnp_classdef d;

	memset(g_fields, 0, sizeof g_fields[0]);
	g_fields[0].size = (uint32_t)sizeof g_fields[0];
	g_fields[0].name = name_of("TST_f");
	g_fields[0].enc = entity_ref ? 5u : 0u;
	memset(&d, 0, sizeof d);
	d.size = (uint32_t)sizeof d;
	d.id = kpnp_class_id_of(id);
	d.kind = kind;
	d.name = name_of(name);
	d.fields = g_fields;
	d.field_count = 1u;
	memset(&in, 0, sizeof in);
	in.d = &d;
	in.decl = decl;
	return kpnp_schema_class_add(g_sc, &in, &out);
}

static kpnp_result add_table(uint32_t id, uint32_t decl)
{
	kpnp_tabledef t;

	memset(&t, 0, sizeof t);
	t.size = (uint32_t)sizeof t;
	t.id = kpnp_table_id_of(id);
	t.entries = 4u;
	t.length = 16u;
	t.name = name_of("TST_tab");
	return kpnp_schema_table_add(g_sc, &t, decl);
}

static kpnp_result set_value(uint32_t table, uint64_t index)
{
	kpnp_tableset m;

	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	m.table = kpnp_table_id_of(table);
	m.index = index;
	m.value = kpnp_span_of("ab", 2u);
	return kpnp_schema_set(g_sc, &m);
}

static kpnp_result add_baseline(uint32_t e, uint64_t ref, uint32_t decl)
{
	kpnp_wval row[1];

	memset(row, 0, sizeof row);
	row[0].v = ref;
	return kpnp_schema_baseline_add(g_sc, kpnp_entity_of(e), kpnp_class_id_of(3u), row, decl);
}

/* A schema over a fixed level arena: the tables 1 and 2, the classes 1 (player), 2 (input) and 3 (entity, with a
   field that holds an entity number), the values (1, 0) and (2, 3), and the baselines of the entities 5 (referring to
   entity 9), 6 (to entity 70) and 7 (to entity 63). */
static void fresh(bool keep_values)
{
	kpnp_arena_config a = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_level_mem, sizeof g_level_mem), NULL);
	kpnp_schema_limits l;

	l.max_entities = MAX_ENTITIES;
	l.max_classes = 8u;
	l.max_tables = 4u;
	l.max_table_entries = 16u;
	l.max_table_bytes = 64u;
	kpnp_test_arena_start(&g_level);
	TEST_ASSERT(kpnp_arena_init(&g_level, &a) == KPNP_OK);
	TEST_ASSERT(kpnp_schema_create(&g_level, &l, &g_sc) == KPNP_OK);
	if (keep_values) {
		TEST_ASSERT(kpnp_schema_keep_values(g_sc) == KPNP_OK);
	}
	TEST_ASSERT(add_table(1u, 2u) == KPNP_OK && add_table(2u, 3u) == KPNP_OK);
	TEST_ASSERT(add_class(1u, KPNP_KIND_PLAYER, "TST_pl", false, 4u) == KPNP_OK);
	TEST_ASSERT(add_class(2u, KPNP_KIND_INPUT, "TST_in", false, 5u) == KPNP_OK);
	TEST_ASSERT(add_class(3u, KPNP_KIND_ENTITY, "TST_ent", true, 6u) == KPNP_OK);
	TEST_ASSERT(set_value(1u, 0u) == KPNP_OK && set_value(2u, 3u) == KPNP_OK);
	TEST_ASSERT(add_baseline(5u, 9u, 9u) == KPNP_OK);
	TEST_ASSERT(add_baseline(6u, 70u, 10u) == KPNP_OK);
	TEST_ASSERT(add_baseline(7u, 63u, 11u) == KPNP_OK);
}

static void release(void)
{
	kpnp_arena_release(&g_level);
}

/* ---- the lists ---- */

/* The tables and the classes of set in the order of declaration. */
static void check_tables_and_classes(const kpnp_decl_set *set)
{
	kpnp_tabledef t;
	const kpnp_class *c = NULL;

	memset(&t, 0, sizeof t);
	t.size = (uint32_t)sizeof t;
	TEST_CHECK(set->table_at(set->user, 0u, &t) == KPNP_OK && t.id.v == 1u);
	TEST_CHECK(set->table_at(set->user, 1u, &t) == KPNP_OK && t.id.v == 2u);
	TEST_CHECK(set->table_at(set->user, 2u, &t) == KPNP_E_INVALID);
	TEST_CHECK(set->class_at(set->user, 0u, &c) == KPNP_OK && c == kpnp_schema_class_at(g_sc, 0u));
	TEST_CHECK(set->class_at(set->user, 2u, &c) == KPNP_OK && c == kpnp_schema_class_at(g_sc, 2u));
	TEST_CHECK(set->class_at(set->user, 3u, &c) == KPNP_E_INVALID);
}

/* The values and the baselines of set: the baseline of entity 6 is left out. */
static void check_values_and_baselines(const kpnp_decl_set *set)
{
	kpnp_tableset v;
	kpnp_baseline_item b;

	memset(&v, 0, sizeof v);
	v.size = (uint32_t)sizeof v;
	TEST_CHECK(set->value_at(set->user, 0u, &v) == KPNP_OK && v.table.v == 1u && v.index == 0u && v.value.n == 2u);
	TEST_CHECK(set->value_at(set->user, 1u, &v) == KPNP_OK && v.table.v == 2u && v.index == 3u);
	TEST_CHECK(set->value_at(set->user, 2u, &v) == KPNP_E_INVALID);
	memset(&b, 0, sizeof b);
	b.size = (uint32_t)sizeof b;
	TEST_CHECK(set->baseline_at(set->user, 0u, &b) == KPNP_OK && b.entity.v == 5u);
	TEST_CHECK(set->baseline_at(set->user, 1u, &b) == KPNP_OK && b.entity.v == 7u);
	TEST_CHECK(set->baseline_at(set->user, 2u, &b) == KPNP_E_INVALID);
}

/* 7.2, 7.5, 8.5: the counts, and each list in the order of declaration; the baseline of entity 6 refers to an entity
   past max_entities, so a peer of that limit is not given it (8.5: a baseline is optional). The owner comes back
   through set->user. */
static void lists_in_order(void)
{
	static int owner;
	kpnp_schema_walks u;
	kpnp_decl_set set;

	fresh(true);
	kpnp_schema_decl_set(g_sc, &owner, MAX_ENTITIES, &u, &set);
	TEST_CHECK(set.size == (uint32_t)sizeof set && set.user == &u && u.owner == &owner && u.sc == g_sc);
	TEST_CHECK(set.table_count == TABLES && set.value_count == VALUES && set.class_count == CLASSES);
	TEST_CHECK(set.baseline_count == 2u);
	check_tables_and_classes(&set);
	check_values_and_baselines(&set);
	release();
}

/* The writer asks for each list in order, and a walk begins again for an index behind it. */
static void walks_begin_again(void)
{
	kpnp_schema_walks u;
	kpnp_decl_set set;
	kpnp_tabledef t;
	kpnp_baseline_item b;
	const kpnp_class *c = NULL;

	fresh(true);
	kpnp_schema_decl_set(g_sc, NULL, MAX_ENTITIES, &u, &set);
	memset(&t, 0, sizeof t);
	t.size = (uint32_t)sizeof t;
	TEST_CHECK(set.table_at(set.user, 1u, &t) == KPNP_OK && t.id.v == 2u);
	TEST_CHECK(set.table_at(set.user, 0u, &t) == KPNP_OK && t.id.v == 1u);
	TEST_CHECK(set.table_at(set.user, 1u, &t) == KPNP_OK && t.id.v == 2u);
	memset(&b, 0, sizeof b);
	b.size = (uint32_t)sizeof b;
	TEST_CHECK(set.baseline_at(set.user, 1u, &b) == KPNP_OK && b.entity.v == 7u);
	TEST_CHECK(set.baseline_at(set.user, 0u, &b) == KPNP_OK && b.entity.v == 5u);
	TEST_CHECK(set.class_at(set.user, 1u, &c) == KPNP_OK && c == kpnp_schema_class_at(g_sc, 1u));
	TEST_CHECK(set.class_at(set.user, 0u, &c) == KPNP_OK && c == kpnp_schema_class_at(g_sc, 0u));
	TEST_CHECK(set.class_at(set.user, 2u, &c) == KPNP_OK && c == kpnp_schema_class_at(g_sc, 2u));
	TEST_CHECK(set.class_at(set.user, 2u, &c) == KPNP_OK && c == kpnp_schema_class_at(g_sc, 2u));
	TEST_CHECK(set.class_at(set.user, 5u, &c) == KPNP_E_INVALID);
	TEST_CHECK(set.class_at(set.user, 0u, &c) == KPNP_OK && c == kpnp_schema_class_at(g_sc, 0u));
	release();
}

/* 8.5, 7.6: a baseline is held by a peer of max_entities when its entity and its greatest entity field value are
   below it, the value kept with the baseline; an entity with no baseline is not held. */
static void baseline_rule(void)
{
	fresh(true);
	TEST_ASSERT(add_baseline(40u, 1u, 9u) == KPNP_OK);
	TEST_CHECK(kpnp_schema_baseline_held(g_sc, 64u, kpnp_entity_of(7u))); /* refers to 63 */
	TEST_CHECK(!kpnp_schema_baseline_held(g_sc, 63u, kpnp_entity_of(7u))); /* the field value is not below */
	TEST_CHECK(kpnp_schema_baseline_held(g_sc, 10u, kpnp_entity_of(5u))); /* refers to 9 */
	TEST_CHECK(!kpnp_schema_baseline_held(g_sc, 9u, kpnp_entity_of(5u)));
	TEST_CHECK(kpnp_schema_baseline_held(g_sc, 41u, kpnp_entity_of(40u)));
	TEST_CHECK(!kpnp_schema_baseline_held(g_sc, 40u, kpnp_entity_of(40u))); /* the entity is not below */
	TEST_CHECK(!kpnp_schema_baseline_held(g_sc, 0u, kpnp_entity_of(40u)));
	TEST_CHECK(!kpnp_schema_baseline_held(g_sc, 64u, kpnp_entity_of(8u))); /* no baseline */
	TEST_CHECK(!kpnp_schema_baseline_held(NULL, 64u, kpnp_entity_of(7u)));
	TEST_CHECK(kpnp_schema_baselines_held(g_sc, 64u) == 3u && kpnp_schema_baselines_held(g_sc, 41u) == 2u);
	TEST_CHECK(kpnp_schema_baselines_held(NULL, 64u) == 0u);
	release();
}

/* A set for a peer of max_entities 8 holds no baseline (entity 5 refers to entity 9), one of 10 the baseline of entity
   5, one of 100 all three. */
static void baselines_by_max_entities(void)
{
	kpnp_schema_walks u;
	kpnp_decl_set set;

	fresh(true);
	kpnp_schema_decl_set(g_sc, NULL, 8u, &u, &set);
	TEST_CHECK(set.baseline_count == 0u);
	kpnp_schema_decl_set(g_sc, NULL, 10u, &u, &set);
	TEST_CHECK(set.baseline_count == 1u); /* the baselines of 6 and 7 name entities 70 and 63 */
	kpnp_schema_decl_set(g_sc, NULL, 100u, &u, &set);
	TEST_CHECK(set.baseline_count == 3u);
	release();
}

/* 7.6: the room kept values take holds four times max_table_bytes, an array entry for each entry max_table_entries
   allows, and the arena's record of each block, more with more entries to share the bytes among; it saturates. */
static void values_need_grows_with_the_limits(void)
{
	kpnp_schema_limits l;
	size_t one;
	size_t more;

	memset(&l, 0, sizeof l);
	l.max_tables = 4u;
	l.max_table_entries = 1u;
	l.max_table_bytes = 64u;
	one = kpnp_schema_values_need(&l, 24u);
	TEST_CHECK(one >= 4u * 64u + 8u + 4u * 24u + 3u * 24u); /* one entry of 64 bytes: up to 1 + 7 blocks of it */
	TEST_CHECK(kpnp_schema_values_need(&l, 0u) < one);
	l.max_table_entries = 16u;
	more = kpnp_schema_values_need(&l, 24u);
	TEST_CHECK(more > one && more >= 4u * 64u + 16u * 8u + 16u * 4u * 24u); /* 16 of 4 bytes: 4 blocks each */
	l.max_table_bytes = UINT64_MAX;
	l.max_table_entries = UINT64_MAX;
	TEST_CHECK(kpnp_schema_values_need(&l, 24u) == SIZE_MAX);
}

/* No schema (a server before its first declaration): an empty set, and the accessors answer nothing. */
static void no_schema_is_empty(void)
{
	kpnp_schema_walks u;
	kpnp_decl_set set;

	kpnp_schema_decl_set(NULL, NULL, MAX_ENTITIES, &u, &set);
	TEST_CHECK(set.table_count == 0u && set.value_count == 0u && set.class_count == 0u && set.baseline_count == 0u);
	TEST_CHECK(set.size == (uint32_t)sizeof set && set.manifest_count == 0u);
}

/* 7.1, 7.2, 7.5, 8.5: the writer makes of the set the LEVEL, the TABLEDEFs, the CLASSDEFs, the TABLESETs and the
   BASELINEs a peer of max_entities holds, in that order. */
static void writer_gives_the_declarations(void)
{
	static const uint32_t want[] = {KPNP_MSG_LEVEL, KPNP_MSG_TABLEDEF, KPNP_MSG_TABLEDEF, KPNP_MSG_CLASSDEF,
	                                KPNP_MSG_CLASSDEF, KPNP_MSG_CLASSDEF, KPNP_MSG_TABLESET, KPNP_MSG_TABLESET,
	                                KPNP_MSG_BASELINE, KPNP_MSG_BASELINE};
	uint8_t body[1024];
	kpnp_schema_walks u;
	kpnp_decl_set set;
	kpnp_decl_cursor cur;
	kpnp_level lv;
	size_t i = 0u;

	fresh(true);
	memset(&lv, 0, sizeof lv);
	lv.size = (uint32_t)sizeof lv;
	lv.serial = kpnp_level_serial_of(1u);
	lv.player = kpnp_entity_of(1u);
	lv.tick_usec = 100000u;
	lv.map = kpnp_span_of("m1", 2u);
	lv.title = kpnp_span_of("t", 1u);
	lv.move_id = kpnp_span_of("pm", 2u);
	lv.game.len = 4u;
	memcpy(lv.game.text, "main", 4u);
	lv.movement = name_of("kp.pmove");
	kpnp_schema_decl_set(g_sc, NULL, MAX_ENTITIES, &u, &set);
	set.level = &lv;
	set.max_message = 4096u;
	set.max_manifest = 4096u;
	memset(&cur, 0, sizeof cur);
	cur.size = (uint32_t)sizeof cur;
	TEST_ASSERT(kpnp_decl_cursor_init(&cur) == KPNP_OK);
	for (;;) {
		kpnp_msg_type t;
		size_t n = 0u;
		kpnp_result r = kpnp_decl_write_next(&set, &cur, &t, kpnp_mspan_of(body, sizeof body), &n);

		if (r == KPNP_EMPTY) {
			break;
		}
		TEST_ASSERT_(r == KPNP_OK, "message %u: %d", (unsigned)i, (int)r);
		TEST_ASSERT(i < sizeof want / sizeof want[0]);
		TEST_CHECK_(t.v == want[i], "message %u is type %u", (unsigned)i, (unsigned)t.v);
		i++;
	}
	TEST_CHECK(i == sizeof want / sizeof want[0]);
	release();
}

TEST_LIST = {
	{"lists_in_order", lists_in_order},
	{"walks_begin_again", walks_begin_again},
	{"baseline_rule", baseline_rule},
	{"baselines_by_max_entities", baselines_by_max_entities},
	{"values_need_grows_with_the_limits", values_need_grows_with_the_limits},
	{"no_schema_is_empty", no_schema_is_empty},
	{"writer_gives_the_declarations", writer_gives_the_declarations},
	{NULL, NULL}
};
