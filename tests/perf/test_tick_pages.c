/* SPDX-License-Identifier: GPL-2.0-or-later */
/* perf.tick_pages: the server's tick store sized by kpnp_server_tick on a real server of 64 connections under the
   default tick_store_budget, its store and encoder read white-box. A classic level (RFC 14.3) of 1024 entity numbers:
   the store is made for 2048, its budget is the default for 64 connections and 2048 entity numbers, and the memory
   of hold-back with a base is taken (a work entry for each of the 2048 entity numbers, their ages in a block of 4096
   bytes a client). The same level with a class of kind 1 whose form 2 field has a greatest length of 65535: the
   page, the budget and the first tick's result are pinned. A world of 8192 rows of the classic entity class: the
   first tick's result is pinned. The store's figures are printed: its fixed part and pages, and what the encoder,
   the part buffer and the arena's chunk heads take beside them. */

#include <stdio.h>
#include <string.h>

#include "acutest.h"
#include "endpoint/kpnp_server_impl.h"
#include "kpnp_test_classic.h"
#include "kpnp_test_result.h"
#include "server_harness.h"
#include "sm/kpnp_snapenc.h"
#include "sm/kpnp_tickstore.h"

#define CONNS 64u
#define LEAST 2048u                      /* the least entity numbers a store is made for */
/* 64 x (262144 + 2048 x 8 + 264) + 2048 x 28 x 320 + 2048 x 9: each client slot's kept events (16) take 2048 x 8 + 264,
   and each entity number's afresh mark (a tick and a byte, in the fixed part) 9 */
#define DEFAULT_2048 ((size_t)36211200u)
#define BIG_CLASS 5u
#define BIG_LEN 65535u
#define BIG_ROWS 8u
#define WIDE_ROWS 8192u
/* The figures of the class with a field of 65535 bytes, pinned: a change to them is reviewed as a change of a hash
   is. */
#define BIG_PAGE ((size_t)65560u)
#define BIG_RESULT KPNP_OK
#define WIDE_RESULT KPNP_OK

static sh g;
static kc_profile g_p;

/* A row of the class of the long field: its length, then its bytes, as a BYTES binding has them. */
typedef struct big_row {
	uint32_t len;
	uint8_t bytes[BIG_LEN];
} big_row;

/* A row of the world: a classic entity or one of the class of the long field. */
typedef union tp_row {
	gs_entity ent;
	big_row big;
} tp_row;

static tp_row g_rows[BIG_ROWS];
static gs_entity g_wide[WIDE_ROWS];
static kpnp_class_id g_cls[WIDE_ROWS];
static kpnp_field_bind g_big_bind;
static kpnp_field_desc g_big_desc;

/* A server of CONNS connections, the default budgets, nothing begun. */
static void server(void)
{
	sh_config(&g, CONNS);
	g.cfg.level_arena_budget = 0u;
	g.cfg.tick_store_budget = 0u;
	TEST_ASSERT(kpnp_server_create(&g.cfg, &g.s) == KPNP_OK);
	kc_profile_init(&g_p);
}

/* The class of the long field: one form 2 field "test.blob" of greatest length BIG_LEN. */
static kpnp_class_desc big_class(void)
{
	kpnp_class_desc c;

	memset(&g_big_bind, 0, sizeof g_big_bind);
	g_big_bind.size = (uint32_t)sizeof g_big_bind;
	g_big_bind.ctype = KPNP_CT_BYTES;
	g_big_bind.name = "test.blob";
	g_big_bind.offset = offsetof(big_row, len);
	g_big_bind.count = 1u;
	g_big_bind.capacity = BIG_LEN;
	memset(&g_big_desc, 0, sizeof g_big_desc);
	g_big_desc.size = (uint32_t)sizeof g_big_desc;
	g_big_desc.form = 2u;
	g_big_desc.param = BIG_LEN;
	g_big_desc.bind = &g_big_bind;
	memset(&c, 0, sizeof c);
	c.size = (uint32_t)sizeof c;
	c.id = kpnp_class_id_of(BIG_CLASS);
	c.kind = KPNP_KIND_ENTITY;
	c.name = "test.big";
	c.row_size = sizeof(big_row);
	c.fields = &g_big_desc;
	c.field_count = 1u;
	return c;
}

/* The classic level, with the class of the long field when big. */
static kpnp_result classic_level(bool big)
{
	kpnp_class_desc c[KC_CLASSES + 1u];
	kpnp_result r = kpnp_server_level_begin(g.s, &g_p.level);

	memcpy(c, g_p.cls, sizeof g_p.cls);
	c[KC_CLASSES] = big_class();
	if (r == KPNP_OK) {
		r = kpnp_server_tables(g.s, g_p.table, KC_TABLES);
	}
	return r == KPNP_OK ? kpnp_server_classes(g.s, c, big ? KC_CLASSES + 1u : KC_CLASSES) : r;
}

static kpnp_rows rows_of(const void *base, size_t stride, size_t count)
{
	kpnp_rows w;

	memset(&w, 0, sizeof w);
	w.size = (uint32_t)sizeof w;
	w.base = base;
	w.stride = stride;
	w.class_of = g_cls;
	w.count = count;
	return w;
}

/* The store's figures: its fixed part and pages, and the rest of its arena (the encoder, the part buffer and the
   arena's chunk heads). */
static void store_report(const char *name)
{
	kpnp_tickstore *ts = kpnp_srv_ticks(g.s);
	kpnp_tickstore_stats st;
	size_t held = kpnp_arena_held(&g.s->tick_arena);

	TEST_CHECK(ts != NULL);
	if (ts == NULL) {
		return;
	}
	kpnp_tickstore_stats_get(ts, &st);
	printf("%s: entity numbers %llu, work entries %llu, client block %llu, page %llu, arena held %llu, fixed part "
	       "%llu, pages %llu, encoder, part buffer and chunk heads %llu\n",
	       name, (unsigned long long)g.s->ts_entities, (unsigned long long)kpnp_snapenc_entities(g.s->enc),
	       (unsigned long long)kpnp_tickstore_client_block_bytes(ts), (unsigned long long)st.page_bytes,
	       (unsigned long long)held, (unsigned long long)st.fixed_bytes, (unsigned long long)st.pages,
	       (unsigned long long)(held - st.fixed_bytes - st.pages * st.page_bytes));
}

/* The classic world of 64 clients, 600 present, as kpnp_server_tick takes it: the store is made for 2048 entity
   numbers under the default budget for 64 connections, and takes the memory of hold-back with a base. */
static void classic_store_at_64_connections(void)
{
	kc_world_config wc = {0x5EED0505u, CONNS, 600u, 200u, KC_MAX_EDICTS, {0}};
	kc_world *w;
	kpnp_rows rows;

	server();
	CHECK_R(classic_level(false), KPNP_OK);
	w = kc_world_create(&wc);
	TEST_CHECK(w != NULL);
	if (w == NULL) {
		TEST_CHECK(sh_destroy(&g));
		return;
	}
	kc_world_step(w);
	kc_world_rows(w, &rows);
	CHECK_R(kpnp_server_tick(g.s, kpnp_tick_of(1u), &rows), KPNP_OK);
	TEST_CHECK(kpnp_tickstore_default_budget(CONNS, LEAST) == DEFAULT_2048);
	TEST_CHECK(g.s->ts_entities == LEAST && kpnp_snapenc_entities(g.s->enc) == LEAST);
	TEST_CHECK(kpnp_srv_ticks(g.s) != NULL && kpnp_tickstore_client_block_bytes(kpnp_srv_ticks(g.s)) == 4096u);
	store_report("classic, 64 connections");
	kc_world_destroy(w);
	TEST_CHECK(sh_destroy(&g));
}

/* The classic level and the class of the long field, three classic entities and four of the long field at its
   greatest length: the page holds the largest row, the budget is the default, and the first tick's result is
   pinned. */
static void page_for_a_field_of_65535(void)
{
	kpnp_rows rows = rows_of(g_rows, sizeof g_rows[0], BIG_ROWS);
	kpnp_result r;
	size_t e;

	server();
	CHECK_R(classic_level(true), KPNP_OK);
	memset(g_rows, 0, sizeof g_rows);
	memset(g_cls, 0, sizeof g_cls);
	for (e = 1u; e < BIG_ROWS; e++) {
		if (e < 4u) {
			g_cls[e] = kpnp_class_id_of(KC_ENTITY + 1u);
			g_rows[e].ent.frame = (int32_t)e;
			continue;
		}
		g_cls[e] = kpnp_class_id_of(BIG_CLASS);
		g_rows[e].big.len = BIG_LEN;
		memset(g_rows[e].big.bytes, (int)(0x40u + e), BIG_LEN);
	}
	r = kpnp_server_tick(g.s, kpnp_tick_of(1u), &rows);
	TEST_CHECK_(r == BIG_RESULT, "the first tick: %s", kpnp_result_name(r));
	TEST_CHECK_(g.s->ts_page == BIG_PAGE, "page %llu", (unsigned long long)g.s->ts_page);
	TEST_CHECK(g.s->ts_page >= (size_t)BIG_LEN + KPNP_TICKSTORE_ROW_HEAD);
	TEST_CHECK(g.s->ts_entities == LEAST && kpnp_snapenc_entities(g.s->enc) == LEAST);
	if (r == KPNP_OK) {
		store_report("a field of 65535 bytes, 64 connections");
	}
	TEST_CHECK(sh_destroy(&g));
}

/* A world of 8192 rows of the classic entity class, 8191 present, through kpnp_server_tick at 64 connections: the
   store is made for 8192 entity numbers, and the first tick's result is pinned. */
static void tick_of_8192_rows(void)
{
	kpnp_rows rows = rows_of(g_wide, sizeof g_wide[0], WIDE_ROWS);
	kpnp_result r;
	size_t e;

	server();
	CHECK_R(classic_level(false), KPNP_OK);
	memset(g_wide, 0, sizeof g_wide);
	memset(g_cls, 0, sizeof g_cls);
	for (e = 1u; e < WIDE_ROWS; e++) {
		g_cls[e] = kpnp_class_id_of(KC_ENTITY + 1u);
		g_wide[e].frame = (int32_t)e;
	}
	r = kpnp_server_tick(g.s, kpnp_tick_of(1u), &rows);
	TEST_CHECK_(r == WIDE_RESULT, "the first tick: %s", kpnp_result_name(r));
	TEST_CHECK(g.s->ts_entities == WIDE_ROWS);
	if (r == KPNP_OK) {
		store_report("8192 rows, 64 connections");
	}
	TEST_CHECK(sh_destroy(&g));
}

TEST_LIST = {
	{"classic_store_at_64_connections", classic_store_at_64_connections},
	{"page_for_a_field_of_65535", page_for_a_field_of_65535},
	{"tick_of_8192_rows", tick_of_8192_rows},
	{NULL, NULL}
};
