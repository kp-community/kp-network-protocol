/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.tickstore: the server's tick store (sm/kpnp_tickstore.h) on the classes of a classic level (RFC 14.3): ticks
   kept or refused whole, the newest "event" of each entity and the greatest since each client's last snapshot (16),
   the marks of entities afresh (8.2), histories put, read and dropped below an acknowledgement (8.3), reference
   counts under random acknowledgements against a model, the order of eviction at the budget and the mark it leaves,
   the memory a level gives back, the size of a client's level block, the bytes presence takes, and an allocation
   sweep. The rows of a seeded world, stored and read back, are compared with the wire values the reference model
   gives (written from the RFC alone). */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "codec/kpnp_bind.h"
#include "codec/kpnp_rowpack.h"
#include "kpnp_alloc_source.h"
#include "kpnp_test_alloc.h"
#include "kpnp_test_arena.h"
#include "kpnp_test_classic.h"
#include "kpnp_test_rand.h"
#include "kpnp_test_result.h"
#include "sm/kpnp_tickstore.h"

#define CLASS_ARENA 262144u
#define ENTITIES 64u
#define BIG_BUDGET ((size_t)8 << 20)
#define MODEL_CLIENTS 3u
#define MODEL_TICKS 120u
#define MODEL_HISTORY 4u

static kpnp_test_alloc g_alloc;
static kpnp_alloc_source g_src;
static kpnp_arena g_arena;
static uint8_t g_class_block[CLASS_ARENA];
static kpnp_arena g_class_arena;
static kc_profile g_profile;
static const kpnp_class *g_cls[KC_CLASSES];
static const kpnp_binding *g_bind[KC_CLASSES];
static kpnp_tickstore *g_ts;
static kpnp_tickstore_config g_cfg;

/* The classes, and a binding over the game's rows for the entity and player classes. */
static void classes_open(void)
{
	kpnp_arena_config cfg = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_class_block, sizeof g_class_block), NULL);
	size_t k;

	kpnp_test_arena_start(&g_class_arena);
	TEST_ASSERT(kpnp_arena_init(&g_class_arena, &cfg) == KPNP_OK);
	kc_profile_init(&g_profile);
	for (k = 0u; k < KC_CLASSES; k++) {
		kpnp_bind_elem el[KC_MAX_FIELDS];
		kpnp_bind_src src;
		size_t count;
		const kc_field *f = kc_fields(k, &count);
		size_t i;

		CHECK_R(kpnp_class_compile(&g_profile.def[k], &g_profile.env, &g_class_arena, &g_cls[k]), KPNP_OK);
		memset(el, 0, sizeof el);
		for (i = 0u; i < count; i++) {
			el[i].ctype = f[i].ctype;
			el[i].scale = f[i].scale;
			el[i].offset = f[i].offset;
			el[i].capacity = f[i].capacity;
			el[i].name = g_profile.fdef[k][i].name;
		}
		memset(&src, 0, sizeof src);
		src.elems = el;
		src.count = count;
		src.row_size = g_profile.cls[k].row_size;
		CHECK_R(kpnp_bind_compile(g_cls[k], &src, &g_class_arena, &g_bind[k]), KPNP_OK);
	}
}

static kpnp_tickstore_config config(size_t budget, size_t clients, size_t entities, size_t block)
{
	kpnp_tickstore_config c;

	memset(&c, 0, sizeof c);
	c.budget = budget;
	c.clients = clients;
	c.entities = entities;
	c.client_block = block;
	return c;
}

/* A store over a counting allocator; the arena takes one chunk a block. */
static void store_open(const kpnp_tickstore_config *cfg, size_t fail_at)
{
	kpnp_arena_config ac;

	classes_open();
	kpnp_test_alloc_init(&g_alloc, fail_at, 0u);
	kpnp_alloc_source_init(&g_src, &g_alloc.port);
	ac = kpnp_test_arena_config(cfg->budget, 0u, kpnp_mspan_of(NULL, 0u), &g_src.source);
	kpnp_test_arena_start(&g_arena);
	TEST_ASSERT(kpnp_arena_init(&g_arena, &ac) == KPNP_OK);
	g_cfg = *cfg;
	g_ts = NULL;
	if (fail_at == 0u) {
		CHECK_R(kpnp_tickstore_create(&g_arena, cfg, &g_ts), KPNP_OK);
		TEST_ASSERT(g_ts != NULL);
	}
}

static void store_close(void)
{
	kpnp_arena_release(&g_arena);
	TEST_CHECK_(g_alloc.live_blocks == 0u && g_alloc.misuse == 0u, "live %u, misuse 0x%x",
	            (unsigned)g_alloc.live_blocks, (unsigned)g_alloc.misuse);
	(void)kpnp_test_alloc_drain(&g_alloc);
	g_ts = NULL;
}

/* An entity row whose "frame" is frame and whose "event" is ev; the rest zero. */
static void entity_row(kpnp_wval *row, uint64_t frame, uint64_t ev)
{
	memset(row, 0, KC_MAX_FIELDS * sizeof row[0]);
	row[0].v = frame;
	row[kpnp_rowpack_kept_out(g_cls[KC_ENTITY])].v = ev;
}

/* Tick t with entities 1 to n, frame = salt + e; keep or drop it. */
static kpnp_result tick_put(uint64_t t, size_t n, uint64_t salt, bool keep)
{
	kpnp_wval row[KC_MAX_FIELDS];
	kpnp_result r = kpnp_tickstore_tick_begin(g_ts, kpnp_tick_of(t));
	size_t e;

	if (r != KPNP_OK) {
		return r;
	}
	for (e = 1u; e <= n && r == KPNP_OK; e++) {
		entity_row(row, salt + e, 0u);
		r = kpnp_tickstore_tick_row(g_ts, kpnp_entity_of((uint32_t)e), g_cls[KC_ENTITY], row);
	}
	CHECK_R(kpnp_tickstore_tick_end(g_ts, keep && r == KPNP_OK), KPNP_OK);
	return r;
}

static kpnp_wval g_player[KC_MAX_FIELDS];

static kpnp_tickstore_stats stats(void)
{
	kpnp_tickstore_stats s;

	kpnp_tickstore_stats_get(g_ts, &s);
	return s;
}

static uint64_t frame_of(kpnp_tickstore_ref ref)
{
	kpnp_tickstore_row row;
	kpnp_wval w[KC_MAX_FIELDS];

	if (kpnp_tickstore_row_get(g_ts, ref, &row) != KPNP_OK ||
	    kpnp_rowpack_unpack(g_cls[KC_ENTITY], row.packed, w) != KPNP_OK) {
		return UINT64_MAX;
	}
	return w[0].v;
}

/* ---- ticks ---- */

static void create_refusals(void)
{
	kpnp_tickstore_config c = config(BIG_BUDGET, 2u, ENTITIES, 0u);
	kpnp_tickstore *ts = NULL;

	store_open(&c, 0u);
	CHECK_R(kpnp_tickstore_create(NULL, &c, &ts), KPNP_E_INVALID);
	CHECK_R(kpnp_tickstore_create(&g_arena, NULL, &ts), KPNP_E_INVALID);
	CHECK_R(kpnp_tickstore_create(&g_arena, &c, NULL), KPNP_E_INVALID);
	c.clients = 0u;
	CHECK_R(kpnp_tickstore_create(&g_arena, &c, &ts), KPNP_E_INVALID);
	c = config(BIG_BUDGET, 2u, 1u, 0u);
	CHECK_R(kpnp_tickstore_create(&g_arena, &c, &ts), KPNP_E_INVALID);
	c = config(BIG_BUDGET, 2u, ENTITIES, 0u);
	c.page_bytes = KPNP_TICKSTORE_PAGE_MIN - 8u;
	CHECK_R(kpnp_tickstore_create(&g_arena, &c, &ts), KPNP_E_INVALID);
	TEST_CHECK(kpnp_tickstore_page_bytes(&c) == 0u && kpnp_tickstore_fixed_bytes(&c) == 0u);
	c = config(KPNP_TICKSTORE_PAGE_MIN + 100u, 2u, ENTITIES, 0u);
	CHECK_R(kpnp_tickstore_create(&g_arena, &c, &ts), KPNP_E_NOMEM);
	TEST_CHECK(stats().fixed_bytes == kpnp_tickstore_fixed_bytes(&g_cfg));
	TEST_CHECK(stats().page_bytes == KPNP_TICKSTORE_PAGE_MIN);
	c = config(BIG_BUDGET, 2u, 4096u, 0u);
	TEST_CHECK(kpnp_tickstore_page_bytes(&c) == 4097u * 8u);
	TEST_CHECK(kpnp_tickstore_default_budget(1u, 2u) == KPNP_TICKSTORE_BUDGET_MIN);
	/* each client slot also takes its kept events, 8 bytes an entity number and the list (16) */
	TEST_CHECK(kpnp_tickstore_default_budget(64u, 0u) ==
	           (size_t)64u * (KPNP_TICKSTORE_CLIENT_BUDGET + KPNP_TICKSTORE_EVENT_HEAD));
	TEST_CHECK(kpnp_tickstore_default_budget(64u, 2048u) ==
	           (size_t)64u * (KPNP_TICKSTORE_CLIENT_BUDGET + 2048u * 8u + KPNP_TICKSTORE_EVENT_HEAD) +
	                   (size_t)2048u * KPNP_TICKSTORE_TICKS_HELD * KPNP_TICKSTORE_ROW_BUDGET +
	                   (size_t)2048u * KPNP_TICKSTORE_AFRESH_BYTES); /* and each entity number's afresh mark */
	TEST_CHECK(kpnp_tickstore_default_budget(2u, SIZE_MAX / 8u) == SIZE_MAX); /* the kept events alone pass it */
	TEST_CHECK(kpnp_tickstore_default_budget(SIZE_MAX, 0u) == SIZE_MAX);
	TEST_CHECK(kpnp_tickstore_default_budget(1u, SIZE_MAX / 2u) == SIZE_MAX);
	c = config(BIG_BUDGET, 2u, (size_t)1 << 21, 0u); /* (E + 1) x 8 past the largest page */
	TEST_CHECK(kpnp_tickstore_page_bytes(&c) == 0u);
	CHECK_R(kpnp_tickstore_create(&g_arena, &c, &ts), KPNP_E_INVALID);
	c.entities = ((size_t)1 << 21) - 1u;
	TEST_CHECK(kpnp_tickstore_page_bytes(&c) == (size_t)1 << 24);
	c = config(BIG_BUDGET, SIZE_MAX / 2u, ENTITIES, 0u);
	CHECK_R(kpnp_tickstore_create(&g_arena, &c, &ts), KPNP_E_INVALID);
	c = config(BIG_BUDGET, 2u, ENTITIES, SIZE_MAX / 2u);
	TEST_CHECK(kpnp_tickstore_fixed_bytes(&c) == 0u);
	store_close();
}

/* The fixed part of 32 client slots and 2048 entity numbers with the budget BIG_BUDGET at each pointer width: it holds
   presence's 131,072 bytes, and a part of the layout dropped or doubled changes it. */
#if SIZE_MAX <= UINT32_MAX
#define FIXED_32_2048 833920u
#else
#define FIXED_32_2048 836624u
#endif

/* Presence takes two bytes for each client slot and entity number, whatever the budget and the page say, and the fixed
   part holds them. */
static void presence_bytes_formula(void)
{
	static const size_t clients[2] = {32u, 128u};
	static const size_t entities[2] = {2048u, 8192u};
	static const size_t want[4] = {131072u, 524288u, 524288u, 2097152u};
	size_t i;
	size_t j;
	kpnp_tickstore_config c;

	for (i = 0u; i < 2u; i++) {
		for (j = 0u; j < 2u; j++) {
			c = config(BIG_BUDGET, clients[i], entities[j], 0u);
			TEST_CHECK(kpnp_tickstore_presence_bytes(&c) == want[i * 2u + j]);
			TEST_CHECK(kpnp_tickstore_presence_bytes(&c) < kpnp_tickstore_fixed_bytes(&c));
			c.budget = 1u; /* nothing here depends on the budget or the page */
			c.page_bytes = 12345u;
			TEST_CHECK(kpnp_tickstore_presence_bytes(&c) == want[i * 2u + j]);
		}
	}
	c = config(BIG_BUDGET, 32u, 2048u, 0u);
	TEST_CHECK_(kpnp_tickstore_fixed_bytes(&c) == FIXED_32_2048, "the fixed part for 32 slots and 2048 entity numbers "
	            "is %llu bytes", (unsigned long long)kpnp_tickstore_fixed_bytes(&c));
	c = config(BIG_BUDGET, 3u, 3u, 0u); /* 18 bytes, rounded to 32 */
	TEST_CHECK(kpnp_tickstore_presence_bytes(&c) == 32u);
	c = config(BIG_BUDGET, 0u, ENTITIES, 0u);
	TEST_CHECK(kpnp_tickstore_presence_bytes(&c) == 0u);
	c = config(BIG_BUDGET, (UINT32_MAX - 2u) / KPNP_TICKSTORE_HISTORY_MAX + 1u, 2u, 0u); /* one slot too many */
	TEST_CHECK(kpnp_tickstore_presence_bytes(&c) == 0u);
	c = config(BIG_BUDGET, 2u, 1u, 0u);
	TEST_CHECK(kpnp_tickstore_presence_bytes(&c) == 0u);
	c = config(BIG_BUDGET, 2u, KPNP_TICKSTORE_ENTITIES_MAX, 0u); /* the most: 8,388,604 bytes, rounded */
	TEST_CHECK(kpnp_tickstore_presence_bytes(&c) == 8388608u);
	TEST_CHECK(kpnp_tickstore_presence_bytes(&c) < kpnp_tickstore_fixed_bytes(&c));
	c = config(BIG_BUDGET, 2u, (size_t)KPNP_TICKSTORE_ENTITIES_MAX + 1u, 0u);
	TEST_CHECK(kpnp_tickstore_presence_bytes(&c) == 0u);
	TEST_CHECK(kpnp_tickstore_presence_bytes(NULL) == 0u);
	c = config(BIG_BUDGET, (size_t)1 << 20, (size_t)1 << 12, 0u); /* 2^33 bytes: past a 32-bit size_t */
#if SIZE_MAX <= UINT32_MAX
	TEST_CHECK(kpnp_tickstore_presence_bytes(&c) == 0u);
	c = config(BIG_BUDGET, 16383u, 131080u, 0u); /* 2^32 - 16 bytes: the product fits, its rounding does not */
	TEST_CHECK(kpnp_tickstore_presence_bytes(&c) == 0u);
#else
	TEST_CHECK(kpnp_tickstore_presence_bytes(&c) == (size_t)1 << 33);
#endif
}

/* A tick is kept or refused whole: a dropped one leaves the newest, its rows and its events as they were. */
static void tick_kept_or_refused_whole(void)
{
	kpnp_tickstore_config c = config(BIG_BUDGET, 1u, ENTITIES, 0u);
	kpnp_tickstore_ref r1;
	kpnp_tickstore_ref r2;
	kpnp_wval row[KC_MAX_FIELDS];
	kpnp_tick t;

	store_open(&c, 0u);
	CHECK_R(kpnp_tickstore_newest(g_ts, &t), KPNP_EMPTY);
	CHECK_R(kpnp_tickstore_row_of(g_ts, kpnp_entity_of(1u), &r1), KPNP_EMPTY);
	CHECK_R(tick_put(5u, 10u, 100u, true), KPNP_OK);
	CHECK_R(kpnp_tickstore_newest(g_ts, &t), KPNP_OK);
	TEST_CHECK(t.v == 5u);
	CHECK_R(kpnp_tickstore_row_of(g_ts, kpnp_entity_of(3u), &r1), KPNP_OK);
	TEST_CHECK(frame_of(r1) == 103u);
	CHECK_R(tick_put(6u, 20u, 200u, false), KPNP_OK);
	CHECK_R(kpnp_tickstore_newest(g_ts, &t), KPNP_OK);
	TEST_CHECK(t.v == 5u);
	CHECK_R(kpnp_tickstore_row_of(g_ts, kpnp_entity_of(3u), &r2), KPNP_OK);
	TEST_CHECK(kpnp_tickstore_ref_eq(r1, r2) && frame_of(r2) == 103u);
	CHECK_R(kpnp_tickstore_row_of(g_ts, kpnp_entity_of(15u), &r2), KPNP_EMPTY);
	TEST_CHECK(stats().ticks_kept == 1u);
	CHECK_R(tick_put(5u, 1u, 0u, true), KPNP_E_INVALID);
	CHECK_R(kpnp_tickstore_tick_end(g_ts, true), KPNP_E_STATE);
	entity_row(row, 1u, 0u);
	CHECK_R(kpnp_tickstore_tick_row(g_ts, kpnp_entity_of(1u), g_cls[KC_ENTITY], row), KPNP_E_STATE);
	CHECK_R(kpnp_tickstore_tick_begin(g_ts, kpnp_tick_of(7u)), KPNP_OK);
	CHECK_R(kpnp_tickstore_tick_begin(g_ts, kpnp_tick_of(8u)), KPNP_E_STATE);
	CHECK_R(kpnp_tickstore_tick_row(g_ts, kpnp_entity_of(0u), g_cls[KC_ENTITY], row), KPNP_E_INVALID);
	CHECK_R(kpnp_tickstore_tick_row(g_ts, kpnp_entity_of(ENTITIES), g_cls[KC_ENTITY], row), KPNP_E_INVALID);
	CHECK_R(kpnp_tickstore_tick_row(g_ts, kpnp_entity_of(2u), g_cls[KC_ENTITY], row), KPNP_OK);
	CHECK_R(kpnp_tickstore_tick_row(g_ts, kpnp_entity_of(2u), g_cls[KC_ENTITY], row), KPNP_E_INVALID);
	CHECK_R(kpnp_tickstore_tick_end(g_ts, true), KPNP_OK);
	CHECK_R(kpnp_tickstore_row_of(g_ts, kpnp_entity_of(3u), &r2), KPNP_EMPTY);
	TEST_CHECK(stats().ticks_kept == 1u && stats().rows_packed == 31u);
	store_close();
}

/* 16: the newest non-zero "event" of each entity and its tick; a refused tick changes none. */
static void newest_event_per_entity(void)
{
	kpnp_tickstore_config c = config(BIG_BUDGET, 1u, ENTITIES, 0u);
	kpnp_wval row[KC_MAX_FIELDS];
	uint64_t v = 0u;
	kpnp_tick t;

	store_open(&c, 0u);
	CHECK_R(kpnp_tickstore_event(g_ts, kpnp_entity_of(5u), &v, &t), KPNP_EMPTY);
	CHECK_R(kpnp_tickstore_tick_begin(g_ts, kpnp_tick_of(1u)), KPNP_OK);
	entity_row(row, 0u, 3u);
	CHECK_R(kpnp_tickstore_tick_row(g_ts, kpnp_entity_of(5u), g_cls[KC_ENTITY], row), KPNP_OK);
	CHECK_R(kpnp_tickstore_tick_end(g_ts, true), KPNP_OK);
	CHECK_R(kpnp_tickstore_tick_begin(g_ts, kpnp_tick_of(2u)), KPNP_OK);
	entity_row(row, 0u, 0u);
	CHECK_R(kpnp_tickstore_tick_row(g_ts, kpnp_entity_of(5u), g_cls[KC_ENTITY], row), KPNP_OK);
	entity_row(row, 0u, 9u);
	CHECK_R(kpnp_tickstore_tick_row(g_ts, kpnp_entity_of(6u), g_cls[KC_ENTITY], row), KPNP_OK);
	CHECK_R(kpnp_tickstore_tick_end(g_ts, true), KPNP_OK);
	CHECK_R(kpnp_tickstore_tick_begin(g_ts, kpnp_tick_of(3u)), KPNP_OK);
	entity_row(row, 0u, 4u);
	CHECK_R(kpnp_tickstore_tick_row(g_ts, kpnp_entity_of(5u), g_cls[KC_ENTITY], row), KPNP_OK);
	CHECK_R(kpnp_tickstore_tick_end(g_ts, false), KPNP_OK);
	CHECK_R(kpnp_tickstore_event(g_ts, kpnp_entity_of(5u), &v, &t), KPNP_OK);
	TEST_CHECK(v == 3u && t.v == 1u);
	CHECK_R(kpnp_tickstore_event(g_ts, kpnp_entity_of(6u), &v, &t), KPNP_OK);
	TEST_CHECK(v == 9u && t.v == 2u);
	CHECK_R(kpnp_tickstore_event(g_ts, kpnp_entity_of(ENTITIES), &v, &t), KPNP_E_INVALID);
	store_close();
}

/* A tick t that marks the entities in marks (n of them) afresh, kept or dropped. */
static void mark_tick(uint64_t t, const uint32_t *marks, size_t n, bool keep)
{
	size_t i;

	CHECK_R(kpnp_tickstore_tick_begin(g_ts, kpnp_tick_of(t)), KPNP_OK);
	for (i = 0u; i < n; i++) {
		CHECK_R(kpnp_tickstore_mark_afresh(g_ts, kpnp_entity_of(marks[i])), KPNP_OK);
	}
	CHECK_R(kpnp_tickstore_tick_end(g_ts, keep), KPNP_OK);
}

static bool marked_after(uint32_t e, uint64_t row_tick)
{
	return kpnp_tickstore_afresh_after(g_ts, kpnp_entity_of(e), kpnp_tick_of(row_tick));
}

/* 8.2: a mark kept with its tick: an entity is marked after a row's tick when the mark's tick is later, the newest
   mark is the one kept, a tick refused keeps none (nor its bytes for the next tick), and a reset forgets them. A mark
   at tick 0 is after no row; the first and the last entity numbers each keep their own. */
static void afresh_marks(void)
{
	kpnp_tickstore_config c = config(BIG_BUDGET, 1u, ENTITIES, 0u);
	static const uint32_t three[1] = {3u};
	static const uint32_t four[1] = {4u};
	static const uint32_t edges[2] = {1u, ENTITIES - 1u};

	store_open(&c, 0u);
	CHECK_R(kpnp_tickstore_mark_afresh(g_ts, kpnp_entity_of(3u)), KPNP_E_STATE);
	CHECK_R(kpnp_tickstore_tick_begin(g_ts, kpnp_tick_of(5u)), KPNP_OK);
	CHECK_R(kpnp_tickstore_mark_afresh(g_ts, kpnp_entity_of(0u)), KPNP_E_INVALID);
	CHECK_R(kpnp_tickstore_mark_afresh(g_ts, kpnp_entity_of(ENTITIES)), KPNP_E_INVALID);
	CHECK_R(kpnp_tickstore_mark_afresh(g_ts, kpnp_entity_of(3u)), KPNP_OK);
	CHECK_R(kpnp_tickstore_mark_afresh(g_ts, kpnp_entity_of(3u)), KPNP_OK);
	TEST_CHECK(!marked_after(3u, 0u)); /* the tick being built has made none yet */
	CHECK_R(kpnp_tickstore_tick_end(g_ts, true), KPNP_OK);
	TEST_CHECK(marked_after(3u, 0u) && marked_after(3u, 4u) && !marked_after(3u, 5u) && !marked_after(3u, 6u));
	TEST_CHECK(!marked_after(4u, 0u) && !marked_after(0u, 0u) && !marked_after(ENTITIES, 0u));
	mark_tick(6u, four, 1u, false);
	TEST_CHECK(!marked_after(4u, 0u));
	mark_tick(6u, NULL, 0u, true); /* the dropped tick's mark of 4 is not in this one */
	TEST_CHECK(!marked_after(4u, 0u) && marked_after(3u, 4u) && !marked_after(3u, 5u));
	mark_tick(7u, three, 1u, true);
	TEST_CHECK(marked_after(3u, 6u) && !marked_after(3u, 7u));
	kpnp_tickstore_reset(g_ts);
	TEST_CHECK(!marked_after(3u, 0u));
	mark_tick(0u, edges, 2u, true);
	TEST_CHECK(!marked_after(1u, 0u) && !marked_after(ENTITIES - 1u, 0u));
	mark_tick(1u, edges, 2u, true);
	TEST_CHECK(marked_after(1u, 0u) && !marked_after(1u, 1u));
	TEST_CHECK(marked_after(ENTITIES - 1u, 0u) && !marked_after(ENTITIES - 1u, 1u) && !marked_after(2u, 0u));
	store_close();
}

/* The newest tick's rows of a seeded classic world, read back from the store, against the reference model's wire
   values of the same rows; an angle of encoding 3 modulo 2^bits. */
static void check_entity(kref_map *map, uint32_t e)
{
	kpnp_tickstore_ref ref;
	kpnp_tickstore_row row;
	kpnp_wval w[KC_MAX_FIELDS];
	size_t count;
	const kc_field *f = kc_fields(KC_ENTITY, &count);
	size_t i;

	CHECK_R(kpnp_tickstore_row_of(g_ts, kpnp_entity_of(e), &ref), KPNP_OK);
	CHECK_R(kpnp_tickstore_row_get(g_ts, ref, &row), KPNP_OK);
	CHECK_R(kpnp_rowpack_unpack(g_cls[KC_ENTITY], row.packed, w), KPNP_OK);
	TEST_CHECK(row.cls.v == KC_ENTITY + 1u);
	for (i = 0u; i < count; i++) {
		const kref_val *rv = kref_map_get(map, e, (uint32_t)i);
		uint64_t mask = f[i].enc == 3u ? (UINT64_C(1) << f[i].param) - 1u : UINT64_MAX;
		kref_bytes b;

		TEST_ASSERT(rv != NULL);
		if (!kpnp_rowpack_has_slot(g_cls[KC_ENTITY], i)) {
			continue;
		}
		TEST_CHECK(w[i].v <= mask); /* an angle is reduced modulo 2^bits */
		if (f[i].form == 2u) {
			b = kref_map_bytes(map, rv);
			TEST_CHECK(b.n == w[i].bytes.n && (b.n == 0u || memcmp(b.p, w[i].bytes.p, b.n) == 0));
		} else {
			TEST_CHECK_((w[i].v & mask) == (rv->v & mask), "entity %u field %s", (unsigned)e, f[i].name);
		}
	}
}

/* The world's rows into a tick, as kpnp_server_tick gives them. */
static void world_tick(const kc_world *w)
{
	kpnp_rows rows;
	kpnp_wval wire[KC_MAX_FIELDS];
	size_t e;

	kc_world_rows(w, &rows);
	CHECK_R(kpnp_tickstore_tick_begin(g_ts, kpnp_tick_of(w->tick + 1u)), KPNP_OK);
	for (e = 1u; e < rows.count; e++) {
		const uint8_t *row = (const uint8_t *)rows.base + e * rows.stride;

		if (rows.class_of[e].v == 0u) {
			continue;
		}
		memset(wire, 0, sizeof wire);
		CHECK_R(kpnp_bind_from_row(g_bind[KC_ENTITY], row, wire), KPNP_OK);
		CHECK_R(kpnp_tickstore_tick_row(g_ts, kpnp_entity_of((uint32_t)e), g_cls[KC_ENTITY], wire), KPNP_OK);
	}
	CHECK_R(kpnp_tickstore_tick_end(g_ts, true), KPNP_OK);
}

static void world_rows_match_the_reference(void)
{
	kc_world_config wc = {0x5EED0101u, 4u, 120u, 20u, 256u, {0}};
	kpnp_tickstore_config c = config(BIG_BUDGET, 4u, 256u, 0u);
	kc_world *w;
	kref_map *map;
	unsigned step;

	store_open(&c, 0u);
	w = kc_world_create(&wc);
	map = kref_map_create(256u, KC_MAX_FIELDS, 256u * 2u * GS_BYTES_CAP + 64u);
	TEST_CHECK(w != NULL && map != NULL);
	if (w == NULL || map == NULL) {
		kc_world_destroy(w);
		kref_map_destroy(map);
		store_close();
		return;
	}
	for (step = 0u; step < 20u; step++) {
		uint32_t e;

		kc_world_step(w);
		world_tick(w);
		TEST_ASSERT(kc_world_wire(w, &g_profile, map) == KREF_OK);
		for (e = 1u; e < wc.edicts; e++) {
			uint64_t v = 0u;
			kpnp_tick t;

			if (w->class_of[e].v == 0u) {
				continue;
			}
			check_entity(map, e);
			if (w->ent[e].s.event != 0) {
				CHECK_R(kpnp_tickstore_event(g_ts, kpnp_entity_of(e), &v, &t), KPNP_OK);
				TEST_CHECK(v == kref_map_get(map, e, 13u)->v && t.v == w->tick + 1u);
			}
		}
	}
	kref_map_destroy(map);
	kc_world_destroy(w);
	store_close();
}

/* ---- histories ---- */

/* Client k's snapshot n of the newest tick: entities 1 to count from the newest tick, except those named in held,
   which keep the reference of the snapshot from. */
static kpnp_result snap_put(size_t k, uint64_t n, size_t count, uint64_t from, const bool *held)
{
	kpnp_tickstore_snap base = {{0u}, {0u}, NULL, 0u};
	bool have_base;
	size_t e;
	kpnp_tickstore_wire player = {g_cls[KC_PLAYER], g_player};
	kpnp_result r = kpnp_tickstore_snap_begin(g_ts, k, kpnp_snap_num_of(n), player, count);

	if (r != KPNP_OK) {
		return r;
	}
	have_base = from != 0u && kpnp_tickstore_get(g_ts, k, kpnp_snap_num_of(from), &base) == KPNP_OK;
	for (e = 1u; e <= count && r == KPNP_OK; e++) {
		kpnp_tickstore_ref ref;

		if (kpnp_tickstore_row_of(g_ts, kpnp_entity_of((uint32_t)e), &ref) != KPNP_OK) {
			continue;
		}
		if (have_base && held != NULL && held[e] && e < base.count && base.entries[e].e.v == e) {
			ref = base.entries[e].ref;
		}
		r = kpnp_tickstore_snap_add(g_ts, kpnp_entity_of((uint32_t)e), ref);
	}
	CHECK_R(kpnp_tickstore_snap_end(g_ts, r == KPNP_OK), KPNP_OK);
	return r;
}

/* ---- the greatest event since a client's last snapshot (16) ---- */

#define EV_ENTITIES 128u
#define EV_FIELDS_BARE 13u /* the entity class's fields before "event" */

static kpnp_fielddef g_ev_fields[KC_MAX_FIELDS];
static const kpnp_class *g_unsigned; /* the entity class with "event" of encoding 0 */
static const kpnp_class *g_bare;     /* the entity class without "event" */

/* The entity class with "event" of encoding enc, or without it (fields EV_FIELDS_BARE), as class number id. */
static const kpnp_class *class_variant(uint32_t id, size_t fields, uint64_t enc)
{
	kpnp_classdef d = g_profile.def[KC_ENTITY];
	const kpnp_class *c = NULL;
	size_t ev = kpnp_rowpack_kept_out(g_cls[KC_ENTITY]);

	memcpy(g_ev_fields, g_profile.fdef[KC_ENTITY], sizeof g_ev_fields);
	g_ev_fields[ev].enc = enc;
	d.fields = g_ev_fields;
	d.field_count = fields;
	d.id = kpnp_class_id_of(id);
	CHECK_R(kpnp_class_compile(&d, &g_profile.env, &g_class_arena, &c), KPNP_OK);
	return c;
}

/* A store of two client slots and EV_ENTITIES entity numbers, both slots begun, and the class variants. */
static void ev_open(void)
{
	kpnp_tickstore_config c = config(BIG_BUDGET, 2u, EV_ENTITIES, 0u);

	store_open(&c, 0u);
	g_unsigned = class_variant(KC_CLASSES + 1u, g_profile.def[KC_ENTITY].field_count, 0u);
	g_bare = class_variant(KC_CLASSES + 2u, EV_FIELDS_BARE, 0u);
	CHECK_R(kpnp_tickstore_client_reset(g_ts, 0u, 8u), KPNP_OK);
	CHECK_R(kpnp_tickstore_client_reset(g_ts, 1u, 8u), KPNP_OK);
}

/* Tick t of entities 1 to 8: entity e of class c (the entity class when NULL) with event v, the others with none;
   kept or dropped. e of 0: no event. */
static void ev_tick(uint64_t t, uint32_t e, uint64_t v, const kpnp_class *c, bool keep)
{
	kpnp_wval row[KC_MAX_FIELDS];
	uint32_t k;

	CHECK_R(kpnp_tickstore_tick_begin(g_ts, kpnp_tick_of(t)), KPNP_OK);
	for (k = 1u; k <= 8u; k++) {
		entity_row(row, k, k == e ? v : 0u);
		CHECK_R(kpnp_tickstore_tick_row(g_ts, kpnp_entity_of(k), k == e && c != NULL ? c : g_cls[KC_ENTITY], row),
		        KPNP_OK);
	}
	CHECK_R(kpnp_tickstore_tick_end(g_ts, keep), KPNP_OK);
}

/* Tick t of entities 1 to n, entity e with event ev[e]. */
static void ev_tick_all(uint64_t t, uint32_t n, const uint64_t *ev)
{
	kpnp_wval row[KC_MAX_FIELDS];
	uint32_t e;

	CHECK_R(kpnp_tickstore_tick_begin(g_ts, kpnp_tick_of(t)), KPNP_OK);
	for (e = 1u; e <= n; e++) {
		entity_row(row, e, ev[e]);
		CHECK_R(kpnp_tickstore_tick_row(g_ts, kpnp_entity_of(e), g_cls[KC_ENTITY], row), KPNP_OK);
	}
	CHECK_R(kpnp_tickstore_tick_end(g_ts, true), KPNP_OK);
}

/* Client k's snapshot n of the newest tick with its entities 1 to count, kept. */
static void ev_snap(size_t k, uint64_t n, size_t count)
{
	CHECK_R(snap_put(k, n, count, 0u, NULL), KPNP_OK);
}

/* Client k's snapshot n begun and then dropped, as one that does not fit. */
static void ev_refused(size_t k, uint64_t n)
{
	kpnp_tickstore_wire player = {g_cls[KC_PLAYER], g_player};

	CHECK_R(kpnp_tickstore_snap_begin(g_ts, k, kpnp_snap_num_of(n), player, 0u), KPNP_OK);
	CHECK_R(kpnp_tickstore_snap_end(g_ts, false), KPNP_OK);
}

/* The event entity e's record carries in client k's snapshot after the tick *last (NULL: its first). */
static uint64_t ev_due(size_t k, uint32_t e, const kpnp_tick *last)
{
	uint64_t v = UINT64_MAX;

	CHECK_R(kpnp_tickstore_event_due(g_ts, k, kpnp_entity_of(e), last, &v), KPNP_OK);
	return v;
}

#define EV_IS(k, e, last, want)                                                                                      \
	TEST_CHECK_(ev_due(k, e, last) == (uint64_t)(want), "client %u entity %u: %llu, want %llu", (unsigned)(k),     \
	            (unsigned)(e), (unsigned long long)ev_due(k, e, last), (unsigned long long)(uint64_t)(want))

/* An event below zero, as the field holds it (two's complement, 7.3). */
static uint64_t neg(uint64_t v)
{
	return (uint64_t)0u - v;
}

/* REQ-REG-025: the greatest of the events since the client's last snapshot, not the newest, for any spacing; and
   none again once a snapshot carried it. A slot with a snapshot kept does not read *last. */
static void event_greatest_since_the_snapshot(void)
{
	kpnp_tick t1 = kpnp_tick_of(1u);

	ev_open();
	ev_tick(1u, 0u, 0u, NULL, true);
	ev_snap(0u, 1u, 8u);
	ev_tick(2u, 5u, 7u, NULL, true);
	ev_tick(3u, 5u, 5u, NULL, true);
	EV_IS(0u, 5u, &t1, 7u); /* greatest, not newest */
	ev_snap(0u, 2u, 8u);
	ev_tick(4u, 5u, 5u, NULL, true);
	ev_tick(5u, 5u, 7u, NULL, true);
	EV_IS(0u, 5u, &t1, 7u);
	ev_snap(0u, 3u, 8u);
	ev_tick(6u, 0u, 0u, NULL, true);
	EV_IS(0u, 5u, &t1, 0u); /* no repeat */
	ev_snap(0u, 4u, 8u);
	ev_tick(7u, 5u, 9u, NULL, true); /* a window of five ticks, falling */
	ev_tick(8u, 5u, 8u, NULL, true);
	ev_tick(9u, 5u, 7u, NULL, true);
	ev_tick(10u, 5u, 6u, NULL, true);
	ev_tick(11u, 5u, 5u, NULL, true);
	EV_IS(0u, 5u, &t1, 9u);
	ev_snap(0u, 5u, 8u);
	ev_tick(12u, 5u, 5u, NULL, true); /* rise then fall */
	ev_tick(13u, 5u, 7u, NULL, true);
	ev_tick(14u, 5u, 6u, NULL, true);
	EV_IS(0u, 5u, &t1, 7u);
	ev_snap(0u, 6u, 8u);
	ev_tick(15u, 5u, 5u, NULL, true); /* equal */
	ev_tick(16u, 5u, 5u, NULL, true);
	EV_IS(0u, 5u, &t1, 5u);
	EV_IS(0u, 4u, &t1, 0u);
	ev_snap(0u, 7u, 8u);
	EV_IS(0u, 5u, &t1, 0u); /* a second snapshot of the same tick: none */
	store_close();
}

/* REQ-REG-025: events compare as the field holds them: an event below zero is kept against ticks without one, and
   a class that changes between two events compares by the newer. */
static void event_greatest_signed(void)
{
	kpnp_tick t1 = kpnp_tick_of(1u);

	ev_open();
	ev_tick(1u, 0u, 0u, NULL, true);
	ev_snap(0u, 1u, 8u);
	ev_tick(2u, 5u, neg(3u), NULL, true);
	ev_tick(3u, 0u, 0u, NULL, true);
	EV_IS(0u, 5u, &t1, neg(3u)); /* alone at a skipped tick */
	ev_snap(0u, 2u, 8u);
	ev_tick(4u, 5u, neg(3u), NULL, true);
	ev_tick(5u, 5u, neg(5u), NULL, true);
	EV_IS(0u, 5u, &t1, neg(3u));
	ev_snap(0u, 3u, 8u);
	ev_tick(6u, 5u, neg(3u), NULL, true);
	ev_tick(7u, 5u, 2u, NULL, true);
	EV_IS(0u, 5u, &t1, 2u);
	ev_snap(0u, 4u, 8u);
	ev_tick(8u, 5u, neg(3u), NULL, true); /* signed, then unsigned: compared unsigned */
	ev_tick(9u, 5u, 2u, g_unsigned, true);
	EV_IS(0u, 5u, &t1, neg(3u));
	ev_snap(0u, 5u, 8u);
	ev_tick(10u, 5u, neg(3u), g_unsigned, true); /* unsigned, then signed: compared signed */
	ev_tick(11u, 5u, 2u, NULL, true);
	EV_IS(0u, 5u, &t1, 2u);
	ev_snap(0u, 6u, 8u);
	ev_tick(12u, 5u, UINT64_C(1) << 63, g_unsigned, true);
	ev_tick(13u, 5u, 1u, g_unsigned, true);
	EV_IS(0u, 5u, &t1, UINT64_C(1) << 63);
	store_close();
}

/* REQ-REG-026: a client's first snapshot carries the event of its tick, and the next carries none of the ticks
   before (a slot is kept only from its first snapshot on). A slot with no snapshot kept is not kept: it gives the
   newest event after *last. */
static void event_first_snapshot(void)
{
	kpnp_tick t0 = kpnp_tick_of(0u);
	kpnp_tick t2 = kpnp_tick_of(2u);

	ev_open();
	ev_tick(1u, 5u, 9u, NULL, true);
	ev_tick(2u, 5u, 5u, NULL, true);
	EV_IS(0u, 5u, NULL, 5u);
	EV_IS(1u, 5u, &t0, 5u); /* the newest after tick 0, not the greatest */
	ev_snap(0u, 1u, 8u);
	ev_tick(3u, 0u, 0u, NULL, true);
	EV_IS(0u, 5u, &t2, 0u);
	EV_IS(1u, 5u, &t0, 5u);
	EV_IS(1u, 5u, &t2, 0u);
	EV_IS(1u, 5u, NULL, 0u);
	store_close();
}

/* REQ-REG-021: every snapshot kept ends the window, also for an entity it held back or did not show; a snapshot
   refused ends nothing, so the next carries the greatest of both windows. */
static void event_window_ends_at_a_kept_snapshot(void)
{
	kpnp_tick t1 = kpnp_tick_of(1u);

	ev_open();
	ev_tick(1u, 0u, 0u, NULL, true);
	ev_snap(0u, 1u, 8u);
	ev_snap(1u, 1u, 8u);
	ev_tick(2u, 6u, 4u, NULL, true);
	ev_snap(0u, 2u, 3u); /* entity 6 not in it */
	ev_tick(3u, 0u, 0u, NULL, true);
	EV_IS(0u, 6u, &t1, 0u);
	EV_IS(1u, 6u, &t1, 4u);
	ev_tick(4u, 5u, 7u, NULL, true);
	ev_refused(0u, 3u);
	ev_tick(5u, 5u, 5u, NULL, true);
	EV_IS(0u, 5u, &t1, 7u);
	ev_snap(0u, 4u, 8u);
	EV_IS(0u, 5u, &t1, 0u);
	store_close();
}

/* How many of client 0's events due for entities 1 to n differ from mul x e + add (0 for an e above upto). */
static uint32_t ev_wrong(uint32_t n, uint32_t upto, uint64_t mul, uint64_t add)
{
	kpnp_tick t1 = kpnp_tick_of(1u);
	uint32_t wrong = 0u;
	uint32_t e;

	for (e = 1u; e <= n; e++) {
		wrong += ev_due(0u, e, &t1) != (e <= upto ? mul * e + add : 0u) ? 1u : 0u;
	}
	return wrong;
}

/* The list of a slot's entries holds 64 entity numbers; past that it is full and the whole array is cleared at the
   next snapshot kept (counted); every answer is the greatest either way, and the list works again after. A reset
   clears a full list and counts nothing. */
static void event_list_full(void)
{
	static uint64_t ev[EV_ENTITIES];
	kpnp_tick t1 = kpnp_tick_of(1u);
	uint64_t t = 1u;
	uint32_t n;
	uint32_t e;

	ev_open();
	memset(ev, 0, sizeof ev);
	ev_tick_all(t, 100u, ev);
	ev_snap(0u, t, 100u);
	for (n = KPNP_TICKSTORE_EVENT_LIST; n <= KPNP_TICKSTORE_EVENT_LIST + 1u; n++) {
		for (e = 1u; e <= 100u; e++) {
			ev[e] = e <= n ? 2u * e + 1u : 0u;
		}
		ev_tick_all(++t, 100u, ev);
		for (e = 1u; e <= 100u; e++) {
			ev[e] = e <= n ? e : 0u;
		}
		ev_tick_all(++t, 100u, ev);
		TEST_CHECK_(ev_wrong(100u, n, 2u, 1u) == 0u, "%u entities", (unsigned)n);
		ev_snap(0u, t, 100u);
		TEST_CHECK(stats().event_lists_full == (n > KPNP_TICKSTORE_EVENT_LIST ? 1u : 0u));
		memset(ev, 0, sizeof ev);
		ev_tick_all(++t, 100u, ev);
		TEST_CHECK_(ev_wrong(100u, 0u, 0u, 0u) == 0u, "%u entities, cleared", (unsigned)n);
	}
	ev[40] = 3u; /* the list again */
	ev_tick_all(++t, 100u, ev);
	EV_IS(0u, 40u, &t1, 3u);
	ev_snap(0u, t, 100u);
	ev[40] = 0u;
	ev_tick_all(++t, 100u, ev);
	EV_IS(0u, 40u, &t1, 0u);
	for (e = 1u; e <= 100u; e++) {
		ev[e] = 1u;
	}
	ev_tick_all(++t, 100u, ev);
	CHECK_R(kpnp_tickstore_client_reset(g_ts, 0u, 8u), KPNP_OK);
	TEST_CHECK(stats().event_lists_full == 1u);
	ev_snap(0u, 1u, 100u);
	TEST_CHECK(stats().event_lists_full == 1u); /* the reset left no full list for the snapshot to count */
	memset(ev, 0, sizeof ev);
	ev_tick_all(++t, 100u, ev);
	TEST_CHECK_(ev_wrong(100u, 0u, 0u, 0u) == 0u, "after the reset");
	store_close();
}

/* An entity number freed and given again between two snapshots carries the old entity's kept event when it is
   greater, as protocol 32 keeps events by number; given again in a class without "event", the store still holds
   the entry (the encoder carries no event for that class) until the snapshot clears it. */
static void event_number_given_again(void)
{
	kpnp_tick t1 = kpnp_tick_of(1u);
	kpnp_wval row[KC_MAX_FIELDS];

	ev_open();
	ev_tick(1u, 0u, 0u, NULL, true);
	ev_snap(0u, 1u, 8u);
	ev_tick(2u, 5u, 7u, NULL, true);
	CHECK_R(kpnp_tickstore_tick_begin(g_ts, kpnp_tick_of(3u)), KPNP_OK); /* entity 5 freed */
	entity_row(row, 1u, 0u);
	CHECK_R(kpnp_tickstore_tick_row(g_ts, kpnp_entity_of(1u), g_cls[KC_ENTITY], row), KPNP_OK);
	CHECK_R(kpnp_tickstore_tick_end(g_ts, true), KPNP_OK);
	ev_tick(4u, 5u, 3u, NULL, true);
	EV_IS(0u, 5u, &t1, 7u);
	ev_snap(0u, 2u, 8u);
	ev_tick(5u, 5u, 7u, NULL, true);
	ev_tick(6u, 5u, 0u, g_bare, true);
	EV_IS(0u, 5u, &t1, 7u);
	ev_snap(0u, 3u, 8u);
	ev_tick(7u, 0u, 0u, NULL, true);
	EV_IS(0u, 5u, &t1, 0u);
	store_close();
}

/* A dropped tick folds nothing; a level clears every kept event; kpnp_tickstore_event still gives the newest. */
static void event_dropped_tick_and_level(void)
{
	kpnp_tick t1 = kpnp_tick_of(1u);
	kpnp_tick t;
	uint64_t v = 0u;

	ev_open();
	ev_tick(1u, 0u, 0u, NULL, true);
	ev_snap(0u, 1u, 8u);
	ev_tick(2u, 5u, 9u, NULL, false);
	ev_tick(3u, 5u, 4u, NULL, true);
	EV_IS(0u, 5u, &t1, 4u);
	ev_tick(4u, 5u, 2u, NULL, true);
	EV_IS(0u, 5u, &t1, 4u);
	CHECK_R(kpnp_tickstore_event(g_ts, kpnp_entity_of(5u), &v, &t), KPNP_OK);
	TEST_CHECK(v == 2u && t.v == 4u);
	kpnp_tickstore_reset(g_ts);
	CHECK_R(kpnp_tickstore_client_reset(g_ts, 0u, 8u), KPNP_OK);
	ev_tick(1u, 0u, 0u, NULL, true);
	EV_IS(0u, 5u, NULL, 0u);
	ev_snap(0u, 1u, 8u);
	ev_tick(2u, 0u, 0u, NULL, true);
	EV_IS(0u, 5u, &t1, 0u);
	CHECK_R(kpnp_tickstore_event(g_ts, kpnp_entity_of(5u), &v, &t), KPNP_EMPTY);
	store_close();
}

static void history_put_get_drop(void)
{
	kpnp_tickstore_config c = config(BIG_BUDGET, 2u, ENTITIES, 64u);
	kpnp_tickstore_snap s;
	kpnp_tickstore_ref ref;
	uint8_t *block;
	uint64_t n;

	store_open(&c, 0u);
	CHECK_R(snap_put(0u, 1u, 5u, 0u, NULL), KPNP_E_INVALID); /* slot not begun */
	CHECK_R(kpnp_tickstore_client_reset(g_ts, 0u, 3u), KPNP_OK);
	CHECK_R(snap_put(0u, 1u, 5u, 0u, NULL), KPNP_E_STATE);   /* no tick */
	CHECK_R(tick_put(1u, 10u, 0u, true), KPNP_OK);
	for (n = 1u; n <= 5u; n++) {
		CHECK_R(snap_put(0u, n, 5u, 0u, NULL), KPNP_OK);
	}
	CHECK_R(kpnp_tickstore_get(g_ts, 0u, kpnp_snap_num_of(2u), &s), KPNP_EMPTY);
	CHECK_R(kpnp_tickstore_get(g_ts, 0u, kpnp_snap_num_of(3u), &s), KPNP_OK);
	TEST_CHECK(s.count == 6u && s.entries[0].e.v == 0u && s.entries[5].e.v == 5u && s.tick.v == 1u);
	TEST_CHECK(stats().snaps_kept == 3u && stats().entries_written == 30u);
	CHECK_R(snap_put(0u, 5u, 5u, 0u, NULL), KPNP_E_INVALID);
	CHECK_R(snap_put(0u, 6u, ENTITIES, 0u, NULL), KPNP_E_INVALID);
	CHECK_R(kpnp_tickstore_drop_below(g_ts, 0u, kpnp_snap_num_of(5u)), KPNP_OK);
	TEST_CHECK(stats().snaps_kept == 1u);
	CHECK_R(kpnp_tickstore_drop_below(g_ts, 0u, kpnp_snap_num_of(2u)), KPNP_OK);
	CHECK_R(kpnp_tickstore_get(g_ts, 0u, kpnp_snap_num_of(5u), &s), KPNP_OK);
	CHECK_R(kpnp_tickstore_get(g_ts, 2u, kpnp_snap_num_of(5u), &s), KPNP_E_INVALID);
	/* the refusals of a snapshot being built */
	TEST_CHECK(kpnp_tickstore_snap_player(g_ts).h == 0u);
	CHECK_R(kpnp_tickstore_snap_begin(g_ts, 0u, kpnp_snap_num_of(9u), (kpnp_tickstore_wire){g_cls[KC_PLAYER], g_player},
	                                  2u), KPNP_OK);
	{
		kpnp_tickstore_snap base;
		kpnp_tickstore_ref player = kpnp_tickstore_snap_player(g_ts);

		CHECK_R(kpnp_tickstore_get(g_ts, 0u, kpnp_snap_num_of(5u), &base), KPNP_OK);
		TEST_CHECK(player.h != 0u && !kpnp_tickstore_ref_eq(player, base.entries[0].ref));
		TEST_CHECK(kpnp_tickstore_same(g_ts, player, base.entries[0].ref)); /* the same player values */
	}
	CHECK_R(kpnp_tickstore_tick_begin(g_ts, kpnp_tick_of(2u)), KPNP_E_STATE);
	CHECK_R(kpnp_tickstore_drop_below(g_ts, 0u, kpnp_snap_num_of(9u)), KPNP_E_STATE);
	CHECK_R(kpnp_tickstore_row_of(g_ts, kpnp_entity_of(4u), &ref), KPNP_OK);
	CHECK_R(kpnp_tickstore_snap_add(g_ts, kpnp_entity_of(0u), ref), KPNP_E_INVALID);
	CHECK_R(kpnp_tickstore_snap_add(g_ts, kpnp_entity_of(4u), (kpnp_tickstore_ref){0u}), KPNP_E_INVALID);
	CHECK_R(kpnp_tickstore_snap_add(g_ts, kpnp_entity_of(4u), (kpnp_tickstore_ref){UINT32_MAX}), KPNP_E_INVALID);
	CHECK_R(kpnp_tickstore_snap_add(g_ts, kpnp_entity_of(4u), ref), KPNP_OK);
	CHECK_R(kpnp_tickstore_snap_add(g_ts, kpnp_entity_of(4u), ref), KPNP_E_INVALID);
	CHECK_R(kpnp_tickstore_snap_add(g_ts, kpnp_entity_of(5u), ref), KPNP_OK);
	CHECK_R(kpnp_tickstore_snap_add(g_ts, kpnp_entity_of(6u), ref), KPNP_E_INVALID); /* room for 2 */
	CHECK_R(kpnp_tickstore_snap_end(g_ts, false), KPNP_OK);
	CHECK_R(kpnp_tickstore_snap_end(g_ts, false), KPNP_E_STATE);
	CHECK_R(kpnp_tickstore_snap_add(g_ts, kpnp_entity_of(6u), ref), KPNP_E_STATE);
	CHECK_R(kpnp_tickstore_get(g_ts, 0u, kpnp_snap_num_of(9u), &s), KPNP_EMPTY);
	/* the level block */
	block = kpnp_tickstore_client_block(g_ts, 1u);
	TEST_CHECK(block != NULL && kpnp_tickstore_client_block(g_ts, 2u) == NULL);
	if (block != NULL) {
		memset(block, 0x77, 64u);
		CHECK_R(kpnp_tickstore_client_reset(g_ts, 1u, 40u), KPNP_OK);
		TEST_CHECK(block[0] == 0u && block[63] == 0u);
	}
	CHECK_R(kpnp_tickstore_client_reset(g_ts, 1u, 0u), KPNP_E_INVALID);
	store_close();
}

/* The size of the level block as configured, and no block when it is 0. */
static void client_block_bytes(void)
{
	kpnp_tickstore_config c = config(BIG_BUDGET, 2u, ENTITIES, 64u);

	store_open(&c, 0u);
	TEST_CHECK(kpnp_tickstore_client_block_bytes(g_ts) == 64u && kpnp_tickstore_client_block_bytes(NULL) == 0u);
	TEST_CHECK(kpnp_tickstore_client_block(g_ts, 0u) != NULL && kpnp_tickstore_client_block(g_ts, 2u) == NULL);
	store_close();
	c = config(BIG_BUDGET, 1u, ENTITIES, 0u);
	store_open(&c, 0u);
	TEST_CHECK(kpnp_tickstore_client_block_bytes(g_ts) == 0u && kpnp_tickstore_client_block(g_ts, 0u) == NULL);
	store_close();
}

/* Two kept rows of equal values are the same: by reference at no cost, else by their bytes, counted. */
static void same_rows(void)
{
	kpnp_tickstore_config c = config(BIG_BUDGET, 1u, ENTITIES, 0u);
	kpnp_tickstore_ref a;
	kpnp_tickstore_ref b;
	kpnp_tickstore_ref other;
	bool held[ENTITIES];

	store_open(&c, 0u);
	CHECK_R(kpnp_tickstore_client_reset(g_ts, 0u, 8u), KPNP_OK);
	CHECK_R(tick_put(1u, 4u, 10u, true), KPNP_OK);
	CHECK_R(snap_put(0u, 1u, 4u, 0u, NULL), KPNP_OK);
	CHECK_R(tick_put(2u, 4u, 10u, true), KPNP_OK);
	memset(held, 0, sizeof held);
	held[2] = true;
	CHECK_R(snap_put(0u, 2u, 4u, 1u, held), KPNP_OK);
	CHECK_R(kpnp_tickstore_row_of(g_ts, kpnp_entity_of(1u), &b), KPNP_OK);
	{
		kpnp_tickstore_snap s;

		CHECK_R(kpnp_tickstore_get(g_ts, 0u, kpnp_snap_num_of(1u), &s), KPNP_OK);
		a = s.entries[1].ref;
		other = s.entries[2].ref;
		CHECK_R(kpnp_tickstore_get(g_ts, 0u, kpnp_snap_num_of(2u), &s), KPNP_OK);
		TEST_CHECK(kpnp_tickstore_ref_eq(s.entries[2].ref, other));
	}
	TEST_CHECK(kpnp_tickstore_same(g_ts, b, b) && stats().bytes_compared == 0u);
	{
		kpnp_tickstore_row rb;

		CHECK_R(kpnp_tickstore_row_get(g_ts, b, &rb), KPNP_OK);
		TEST_CHECK(kpnp_tickstore_same(g_ts, a, b) && stats().bytes_compared == rb.packed.n);
	}
	TEST_CHECK(!kpnp_tickstore_same(g_ts, other, b));
	TEST_CHECK(!kpnp_tickstore_same(g_ts, (kpnp_tickstore_ref){0u}, (kpnp_tickstore_ref){0u}));
	store_close();
}

/* kpnp_tickstore_same_rows agrees with kpnp_tickstore_same on rows as row_get gave them, and counts the same
   bytes: equal rows, different rows, one row twice, and a row not kept. Each row found is counted read, a
   reference to none is not, and same_rows reads none. */
static void same_rows_agree(void)
{
	kpnp_tickstore_config c = config(BIG_BUDGET, 1u, ENTITIES, 0u);
	kpnp_tickstore_ref a;
	kpnp_tickstore_ref b;
	kpnp_tickstore_ref other;
	kpnp_tickstore_row ra;
	kpnp_tickstore_row rb;
	kpnp_tickstore_row ro;
	kpnp_tickstore_row none = {{0u}, {0u}, {NULL, 0u}};
	bool held[ENTITIES];
	uint64_t before;
	uint64_t reads;

	store_open(&c, 0u);
	CHECK_R(kpnp_tickstore_client_reset(g_ts, 0u, 8u), KPNP_OK);
	CHECK_R(tick_put(1u, 4u, 10u, true), KPNP_OK);
	CHECK_R(snap_put(0u, 1u, 4u, 0u, NULL), KPNP_OK);
	CHECK_R(tick_put(2u, 4u, 10u, true), KPNP_OK);
	memset(held, 0, sizeof held);
	held[2] = true;
	CHECK_R(snap_put(0u, 2u, 4u, 1u, held), KPNP_OK);
	CHECK_R(kpnp_tickstore_row_of(g_ts, kpnp_entity_of(1u), &b), KPNP_OK);
	{
		kpnp_tickstore_snap s;

		CHECK_R(kpnp_tickstore_get(g_ts, 0u, kpnp_snap_num_of(1u), &s), KPNP_OK);
		a = s.entries[1].ref;
		other = s.entries[2].ref;
	}
	reads = stats().rows_read;
	CHECK_R(kpnp_tickstore_row_get(g_ts, a, &ra), KPNP_OK);
	CHECK_R(kpnp_tickstore_row_get(g_ts, b, &rb), KPNP_OK);
	CHECK_R(kpnp_tickstore_row_get(g_ts, other, &ro), KPNP_OK);
	TEST_CHECK(stats().rows_read == reads + 3u);
	TEST_CHECK(kpnp_tickstore_row_get(g_ts, (kpnp_tickstore_ref){0u}, &ro) == KPNP_E_INVALID);
	TEST_CHECK(stats().rows_read == reads + 3u);

	before = stats().bytes_compared;
	TEST_CHECK(kpnp_tickstore_same_rows(g_ts, &rb, &rb) && stats().bytes_compared == before); /* the same storage */
	TEST_CHECK(stats().rows_read == reads + 3u);
	TEST_CHECK(kpnp_tickstore_same_rows(g_ts, &ra, &rb) == kpnp_tickstore_same(g_ts, a, b));
	TEST_CHECK(stats().rows_read == reads + 5u);
	TEST_CHECK(stats().bytes_compared == before + 2u * rb.packed.n); /* each call compared the packed bytes once */
	TEST_CHECK(kpnp_tickstore_same_rows(g_ts, &ro, &rb) == kpnp_tickstore_same(g_ts, other, b));
	TEST_CHECK(!kpnp_tickstore_same_rows(g_ts, &ro, &rb));
	TEST_CHECK(!kpnp_tickstore_same_rows(g_ts, &none, &none));
	TEST_CHECK(!kpnp_tickstore_same_rows(g_ts, &none, &rb) && !kpnp_tickstore_same_rows(g_ts, &rb, &none));
	TEST_CHECK(!kpnp_tickstore_same(g_ts, (kpnp_tickstore_ref){0u}, b));
	store_close();
}

/* ---- rows copied from the newest tick ---- */

static uint64_t kept_from(size_t k, uint64_t hi);

/* The newest tick's row of entity e as the store keeps it. */
static kpnp_tickstore_row row_in_newest(uint32_t e)
{
	kpnp_tickstore_row row;
	kpnp_tickstore_ref ref;

	memset(&row, 0, sizeof row);
	CHECK_R(kpnp_tickstore_row_of(g_ts, kpnp_entity_of(e), &ref), KPNP_OK);
	CHECK_R(kpnp_tickstore_row_get(g_ts, ref, &row), KPNP_OK);
	return row;
}

/* A copied row is a row of the tick being built: its class, tick and packed bytes are the newest tick's row's, the
   tick is the new one, no "event" is recorded for it, and the counts say copied and not packed. */
static void tick_same_copies_the_newest_row(void)
{
	kpnp_tickstore_config c = config(BIG_BUDGET, 1u, ENTITIES, 0u);
	kpnp_wval row[KC_MAX_FIELDS];
	kpnp_tickstore_row was;
	kpnp_tickstore_row now;
	kpnp_tickstore_stats before;
	uint64_t v = 0u;
	kpnp_tick t;

	store_open(&c, 0u);
	CHECK_R(kpnp_tickstore_tick_begin(g_ts, kpnp_tick_of(1u)), KPNP_OK);
	entity_row(row, 11u, 0u);
	CHECK_R(kpnp_tickstore_tick_row(g_ts, kpnp_entity_of(1u), g_cls[KC_ENTITY], row), KPNP_OK);
	entity_row(row, 12u, 7u);
	CHECK_R(kpnp_tickstore_tick_row(g_ts, kpnp_entity_of(2u), g_cls[KC_ENTITY], row), KPNP_OK);
	CHECK_R(kpnp_tickstore_tick_end(g_ts, true), KPNP_OK);
	before = stats();
	TEST_CHECK(before.rows_copied == 0u && before.rows_packed == 2u);
	was = row_in_newest(1u);
	CHECK_R(kpnp_tickstore_tick_begin(g_ts, kpnp_tick_of(2u)), KPNP_OK);
	CHECK_R(kpnp_tickstore_tick_same(g_ts, kpnp_entity_of(1u)), KPNP_OK);
	CHECK_R(kpnp_tickstore_tick_same(g_ts, kpnp_entity_of(2u)), KPNP_OK);
	CHECK_R(kpnp_tickstore_tick_end(g_ts, true), KPNP_OK);
	now = row_in_newest(1u);
	TEST_CHECK(now.cls.v == was.cls.v && now.tick.v == 2u && was.tick.v == 1u);
	TEST_CHECK(now.packed.n == was.packed.n && memcmp(now.packed.p, was.packed.p, was.packed.n) == 0);
	TEST_CHECK(now.packed.p != was.packed.p);
	now = row_in_newest(2u);
	TEST_CHECK(now.tick.v == 2u && now.cls.v == g_cls[KC_ENTITY]->id.v);
	CHECK_R(kpnp_tickstore_event(g_ts, kpnp_entity_of(2u), &v, &t), KPNP_OK);
	TEST_CHECK(v == 7u && t.v == 1u); /* the copy records no "event": the one of tick 1 stays */
	TEST_CHECK(stats().rows_copied == 2u && stats().rows_packed == before.rows_packed);
	TEST_CHECK(stats().row_bytes_packed == before.row_bytes_packed);
	store_close();
}

static kpnp_result same_in_tick(uint64_t t, uint32_t e)
{
	kpnp_result r;

	CHECK_R(kpnp_tickstore_tick_begin(g_ts, kpnp_tick_of(t)), KPNP_OK);
	r = kpnp_tickstore_tick_same(g_ts, kpnp_entity_of(e));
	CHECK_R(kpnp_tickstore_tick_end(g_ts, false), KPNP_OK);
	return r;
}

/* A row is copied only for an entity the newest tick holds, once, while a tick is being built. */
static void tick_same_refusals(void)
{
	kpnp_tickstore_config c = config(BIG_BUDGET, 1u, ENTITIES, 0u);
	kpnp_wval row[KC_MAX_FIELDS];

	store_open(&c, 0u);
	CHECK_R(kpnp_tickstore_tick_same(g_ts, kpnp_entity_of(1u)), KPNP_E_STATE);
	CHECK_R(same_in_tick(1u, 1u), KPNP_E_INVALID); /* there is no newest tick */
	CHECK_R(kpnp_tickstore_tick_same(NULL, kpnp_entity_of(1u)), KPNP_E_INVALID);
	CHECK_R(tick_put(1u, 3u, 10u, true), KPNP_OK);
	CHECK_R(kpnp_tickstore_tick_begin(g_ts, kpnp_tick_of(2u)), KPNP_OK);
	CHECK_R(kpnp_tickstore_tick_same(g_ts, kpnp_entity_of(0u)), KPNP_E_INVALID);
	CHECK_R(kpnp_tickstore_tick_same(g_ts, kpnp_entity_of(ENTITIES)), KPNP_E_INVALID);
	CHECK_R(kpnp_tickstore_tick_same(g_ts, kpnp_entity_of(ENTITIES + 5u)), KPNP_E_INVALID);
	CHECK_R(kpnp_tickstore_tick_same(g_ts, kpnp_entity_of(4u)), KPNP_E_INVALID); /* not in the newest tick */
	CHECK_R(kpnp_tickstore_tick_same(g_ts, kpnp_entity_of(2u)), KPNP_OK);
	CHECK_R(kpnp_tickstore_tick_same(g_ts, kpnp_entity_of(2u)), KPNP_E_INVALID); /* twice */
	entity_row(row, 5u, 0u);
	CHECK_R(kpnp_tickstore_tick_row(g_ts, kpnp_entity_of(2u), g_cls[KC_ENTITY], row), KPNP_E_INVALID);
	CHECK_R(kpnp_tickstore_tick_row(g_ts, kpnp_entity_of(3u), g_cls[KC_ENTITY], row), KPNP_OK);
	CHECK_R(kpnp_tickstore_tick_same(g_ts, kpnp_entity_of(3u)), KPNP_E_INVALID); /* given as a row */
	CHECK_R(kpnp_tickstore_tick_end(g_ts, true), KPNP_OK);
	TEST_CHECK(stats().rows_copied == 1u);
	CHECK_R(kpnp_tickstore_tick_same(g_ts, kpnp_entity_of(2u)), KPNP_E_STATE);
	store_close();
}

/* A dropped tick drops its copies: the newest tick and the rows it holds stay as they were. */
static void tick_same_dropped_with_its_tick(void)
{
	kpnp_tickstore_config c = config(BIG_BUDGET, 1u, ENTITIES, 0u);
	kpnp_tickstore_ref copied;
	kpnp_tickstore_row row;
	kpnp_tickstore_stats before;
	size_t e;

	store_open(&c, 0u);
	CHECK_R(tick_put(1u, 8u, 10u, true), KPNP_OK);
	before = stats();
	CHECK_R(kpnp_tickstore_tick_begin(g_ts, kpnp_tick_of(2u)), KPNP_OK);
	for (e = 1u; e <= 8u; e++) {
		CHECK_R(kpnp_tickstore_tick_same(g_ts, kpnp_entity_of((uint32_t)e)), KPNP_OK);
	}
	CHECK_R(kpnp_tickstore_tick_end(g_ts, false), KPNP_OK);
	TEST_CHECK(stats().ticks_kept == before.ticks_kept);
	CHECK_R(kpnp_tickstore_row_of(g_ts, kpnp_entity_of(1u), &copied), KPNP_OK);
	CHECK_R(kpnp_tickstore_row_get(g_ts, copied, &row), KPNP_OK);
	TEST_CHECK(row.tick.v == 1u && frame_of(copied) == 11u);
	CHECK_R(kpnp_tickstore_tick_begin(g_ts, kpnp_tick_of(2u)), KPNP_OK);
	CHECK_R(kpnp_tickstore_tick_same(g_ts, kpnp_entity_of(1u)), KPNP_OK);
	CHECK_R(kpnp_tickstore_tick_end(g_ts, true), KPNP_OK);
	CHECK_R(kpnp_tickstore_tick_begin(g_ts, kpnp_tick_of(3u)), KPNP_OK);
	CHECK_R(kpnp_tickstore_tick_same(g_ts, kpnp_entity_of(1u)), KPNP_OK);
	CHECK_R(kpnp_tickstore_tick_end(g_ts, false), KPNP_OK);
	CHECK_R(kpnp_tickstore_row_of(g_ts, kpnp_entity_of(1u), &copied), KPNP_OK);
	CHECK_R(kpnp_tickstore_row_get(g_ts, copied, &row), KPNP_OK); /* tick 2's row stays */
	TEST_CHECK(row.tick.v == 2u && frame_of(copied) == 11u && stats().rows_copied == 8u + 1u + 1u);
	store_close();
}

/* 30 rows a tick over a budget that evicts, one in four changing: with every unchanged row packed again, and with
   it copied, the same snapshots are dropped at the same ticks. */
static void eviction_run(bool copy, uint64_t *evictions, uint64_t *signature, uint64_t *copied)
{
	kpnp_tickstore_config c = config(0u, 3u, ENTITIES, 0u);
	uint64_t t;
	size_t k;

	c.budget = kpnp_tickstore_fixed_bytes(&c) + 1024u + 8u * (KPNP_TICKSTORE_PAGE_MIN + 256u);
	store_open(&c, 0u);
	for (k = 0u; k < 3u; k++) {
		CHECK_R(kpnp_tickstore_client_reset(g_ts, k, 32u), KPNP_OK);
	}
	*signature = 0u;
	for (t = 1u; t <= 60u; t++) {
		kpnp_wval row[KC_MAX_FIELDS];
		size_t e;

		CHECK_R(kpnp_tickstore_tick_begin(g_ts, kpnp_tick_of(t)), KPNP_OK);
		for (e = 1u; e <= 30u; e++) {
			bool moves = (e + t) % 4u == 0u;

			if (copy && t > 1u && !moves && kpnp_tickstore_tick_same(g_ts, kpnp_entity_of((uint32_t)e)) == KPNP_OK) {
				continue;
			}
			entity_row(row, moves ? 1000u * t + e : e, 0u);
			CHECK_R(kpnp_tickstore_tick_row(g_ts, kpnp_entity_of((uint32_t)e), g_cls[KC_ENTITY], row), KPNP_OK);
		}
		CHECK_R(kpnp_tickstore_tick_end(g_ts, true), KPNP_OK);
		for (k = 0u; k < 3u; k++) {
			CHECK_R(snap_put(k, t, 30u, 0u, NULL), KPNP_OK);
			*signature = *signature * 131u + kept_from(k, t);
		}
		CHECK_R(kpnp_tickstore_drop_below(g_ts, 2u, kpnp_snap_num_of(t)), KPNP_OK);
	}
	*evictions = stats().evictions;
	*copied = stats().rows_copied;
	store_close();
}

static void tick_same_evicts_as_packed_rows(void)
{
	uint64_t ev_pack;
	uint64_t ev_copy;
	uint64_t sig_pack;
	uint64_t sig_copy;
	uint64_t copied;
	uint64_t none;

	eviction_run(false, &ev_pack, &sig_pack, &none);
	eviction_run(true, &ev_copy, &sig_copy, &copied);
	TEST_CHECK_(ev_pack > 0u, "the budget evicts: %u", (unsigned)ev_pack);
	TEST_CHECK_(ev_pack == ev_copy && sig_pack == sig_copy, "evictions %u and %u, snapshots kept %s",
	            (unsigned)ev_pack, (unsigned)ev_copy, sig_pack == sig_copy ? "the same" : "differ");
	TEST_CHECK(none == 0u && copied > 0u);
}

/* ---- the model of reference counts ---- */

typedef struct model_snap {
	uint64_t num;
	uint64_t ticks[ENTITIES + 1u]; /* the tick of each entry's row */
	size_t count;
} model_snap;

typedef struct model_client {
	model_snap snap[MODEL_HISTORY];
	size_t n;
	uint64_t next;
	uint64_t base;
} model_client;

static model_client g_model[MODEL_CLIENTS];

static void model_drop_first(model_client *m)
{
	memmove(&m->snap[0], &m->snap[1], (m->n - 1u) * sizeof m->snap[0]);
	m->n--;
}

/* The snapshot the store kept, as the model records it. */
static void model_add(size_t k, uint64_t n)
{
	model_client *m = &g_model[k];
	kpnp_tickstore_snap s;
	size_t i;

	if (m->n == MODEL_HISTORY) {
		model_drop_first(m);
	}
	CHECK_R(kpnp_tickstore_get(g_ts, k, kpnp_snap_num_of(n), &s), KPNP_OK);
	m->snap[m->n].num = n;
	m->snap[m->n].count = s.count;
	for (i = 0u; i < s.count; i++) {
		kpnp_tickstore_row row;

		CHECK_R(kpnp_tickstore_row_get(g_ts, s.entries[i].ref, &row), KPNP_OK);
		m->snap[m->n].ticks[i] = row.tick.v;
	}
	m->n++;
}

static bool snap_holds_tick(const model_snap *s, uint64_t t)
{
	size_t i;

	for (i = 0u; i < s->count; i++) {
		if (s->ticks[i] == t) {
			return true;
		}
	}
	return false;
}

static bool model_holds_tick(uint64_t t)
{
	size_t k;

	for (k = 0u; k < MODEL_CLIENTS; k++) {
		size_t j;

		for (j = 0u; j < g_model[k].n; j++) {
			if (snap_holds_tick(&g_model[k].snap[j], t)) {
				return true;
			}
		}
	}
	return false;
}

/* The store keeps the ticks the model's snapshots refer to and the newest; every kept snapshot's entries
   refer to the ticks the model recorded. */
static void model_compare(uint64_t newest)
{
	size_t expect = 1u;
	size_t snaps = 0u;
	uint64_t t;
	size_t k;

	for (t = 1u; t < newest; t++) {
		expect += model_holds_tick(t) ? 1u : 0u;
	}
	for (k = 0u; k < MODEL_CLIENTS; k++) {
		size_t j;

		snaps += g_model[k].n;
		for (j = 0u; j < g_model[k].n; j++) {
			kpnp_tickstore_snap s;
			kpnp_tickstore_row row;
			size_t i;

			CHECK_R(kpnp_tickstore_get(g_ts, k, kpnp_snap_num_of(g_model[k].snap[j].num), &s), KPNP_OK);
			TEST_CHECK(s.count == g_model[k].snap[j].count);
			for (i = 0u; i < s.count && i < g_model[k].snap[j].count; i++) {
				CHECK_R(kpnp_tickstore_row_get(g_ts, s.entries[i].ref, &row), KPNP_OK);
				TEST_CHECK(row.tick.v == g_model[k].snap[j].ticks[i]);
			}
		}
	}
	TEST_CHECK_(stats().ticks_kept == expect, "tick %u: kept %u, model %u", (unsigned)newest,
	            (unsigned)stats().ticks_kept, (unsigned)expect);
	TEST_CHECK(stats().snaps_kept == snaps);
}

/* One client's turn of a tick: perhaps a snapshot with some entities held, perhaps an acknowledgement. */
static void model_turn(kpnp_test_rand *rng, size_t k)
{
	model_client *m = &g_model[k];
	bool held[ENTITIES];
	size_t e;

	for (e = 0u; e < ENTITIES; e++) {
		held[e] = kpnp_test_rand_next(rng) % 4u == 0u;
	}
	if (kpnp_test_rand_next(rng) % 3u != 0u) {
		uint64_t from = m->n > 0u ? m->snap[m->n - 1u].num : 0u;

		CHECK_R(snap_put(k, m->next, 20u, from, held), KPNP_OK);
		model_add(k, m->next);
		m->next++;
	}
	if (m->n > 0u && kpnp_test_rand_next(rng) % 4u == 0u) {
		uint64_t ack = m->snap[kpnp_test_rand_next(rng) % m->n].num;

		CHECK_R(kpnp_tickstore_drop_below(g_ts, k, kpnp_snap_num_of(ack)), KPNP_OK);
		if (ack > m->base) {
			m->base = ack;
			while (m->n > 0u && m->snap[0].num < ack) {
				model_drop_first(m);
			}
		}
	}
}

static void refcounts_against_a_model(void)
{
	kpnp_tickstore_config c = config(BIG_BUDGET, MODEL_CLIENTS, ENTITIES, 0u);
	kpnp_test_rand rng = kpnp_test_rand_seed(0x5EED0201u);
	uint64_t t;
	size_t k;

	store_open(&c, 0u);
	memset(g_model, 0, sizeof g_model);
	for (k = 0u; k < MODEL_CLIENTS; k++) {
		CHECK_R(kpnp_tickstore_client_reset(g_ts, k, MODEL_HISTORY), KPNP_OK);
		g_model[k].next = 1u;
	}
	for (t = 1u; t <= MODEL_TICKS; t++) {
		CHECK_R(tick_put(t, 20u + t % 7u, t * 100u, true), KPNP_OK);
		for (k = 0u; k < MODEL_CLIENTS; k++) {
			model_turn(&rng, k);
		}
		model_compare(t);
	}
	for (k = 0u; k < MODEL_CLIENTS; k++) {
		CHECK_R(kpnp_tickstore_client_reset(g_ts, k, MODEL_HISTORY), KPNP_OK);
		g_model[k].n = 0u;
	}
	model_compare(MODEL_TICKS);
	TEST_CHECK(stats().evictions == 0u && stats().history_bytes == 0u);
	TEST_CHECK(stats().row_bytes <= 2u * stats().page_bytes);
	store_close();
}

/* ---- eviction ---- */

/* The snapshot numbers client k keeps are lo to hi, every one of them. */
static uint64_t kept_from(size_t k, uint64_t hi)
{
	kpnp_tickstore_snap s;
	uint64_t lo = hi;

	while (lo > 1u && kpnp_tickstore_get(g_ts, k, kpnp_snap_num_of(lo - 1u), &s) == KPNP_OK) {
		lo--;
	}
	return lo;
}

/* After its acknowledgement of a snapshot the store keeps, client 0 takes no mark and its next snapshot can use
   that base. */
static void ack_after_loss(uint64_t t, uint64_t *base0)
{
	kpnp_tickstore_snap s;
	bool held[ENTITIES];

	CHECK_R(kpnp_tickstore_drop_below(g_ts, 0u, kpnp_snap_num_of(t)), KPNP_OK);
	TEST_CHECK(!kpnp_tickstore_take_mark(g_ts, 0u));
	CHECK_R(kpnp_tickstore_get(g_ts, 0u, kpnp_snap_num_of(t), &s), KPNP_OK);
	*base0 = t;
	memset(held, 1, sizeof held);
	CHECK_R(snap_put(0u, t + 1000u, 30u, t, held), KPNP_OK); /* every entity kept from the base */
	CHECK_R(kpnp_tickstore_get(g_ts, 0u, kpnp_snap_num_of(t + 1000u), &s), KPNP_OK);
}

/* Clients 0 and 1 never acknowledge but as said; 2 acknowledges each snapshot at once. At the budget the oldest
   tick goes, with every snapshot that refers to it, in both clients at once. The test for 0's base is
   kpnp_tickstore_get: the first time it is lost, an acknowledgement of a kept snapshot clears the mark and gives a
   base again; the second time the mark is read. */
static void eviction_order_and_mark(void)
{
	kpnp_tickstore_config c = config(0u, 3u, ENTITIES, 0u);
	uint64_t t;
	uint64_t base0 = 1u;
	size_t losses = 0u;
	size_t marks = 0u;

	c.budget = kpnp_tickstore_fixed_bytes(&c) + 1024u + 8u * (KPNP_TICKSTORE_PAGE_MIN + 256u);
	store_open(&c, 0u);
	for (t = 0u; t < 3u; t++) {
		CHECK_R(kpnp_tickstore_client_reset(g_ts, (size_t)t, 32u), KPNP_OK);
	}
	for (t = 1u; t <= 80u && marks == 0u; t++) {
		kpnp_tickstore_snap s;
		size_t k;

		CHECK_R(tick_put(t, 30u, t, true), KPNP_OK);
		for (k = 0u; k < 3u; k++) {
			CHECK_R(snap_put(k, losses == 0u || k != 0u ? t : t + 1000u + t, 30u, 0u, NULL), KPNP_OK);
		}
		CHECK_R(kpnp_tickstore_drop_below(g_ts, 2u, kpnp_snap_num_of(t)), KPNP_OK);
		if (t == 1u) {
			CHECK_R(kpnp_tickstore_drop_below(g_ts, 0u, kpnp_snap_num_of(1u)), KPNP_OK);
		}
		if (losses == 0u) {
			uint64_t lo0 = kept_from(0u, t);

			TEST_CHECK_(lo0 == kept_from(1u, t), "tick %u: client 0 keeps from %u", (unsigned)t, (unsigned)lo0);
		}
		TEST_CHECK(!kpnp_tickstore_take_mark(g_ts, 1u) && !kpnp_tickstore_take_mark(g_ts, 2u));
		TEST_CHECK(!kpnp_tickstore_take_mark(g_ts, 9u));
		if (kpnp_tickstore_get(g_ts, 0u, kpnp_snap_num_of(base0), &s) == KPNP_OK) {
			TEST_CHECK(losses == 0u || !kpnp_tickstore_take_mark(g_ts, 0u));
			continue;
		}
		if (++losses == 1u) {
			ack_after_loss(t, &base0);
		} else {
			marks += kpnp_tickstore_take_mark(g_ts, 0u) ? 1u : 0u;
			TEST_CHECK(!kpnp_tickstore_take_mark(g_ts, 0u));
		}
	}
	TEST_CHECK(losses == 2u && marks == 1u);
	TEST_CHECK(stats().evictions > 0u);
	TEST_CHECK(g_alloc.live_bytes <= c.budget);
	store_close();
}

/* Only what an empty store cannot hold is refused, and the newest stays. */
static void nothing_left_to_evict(void)
{
	kpnp_tickstore_config c = config(0u, 1u, ENTITIES, 0u);
	kpnp_wval row[KC_MAX_FIELDS];
	kpnp_tickstore_ref before;
	kpnp_tickstore_ref after;
	bool refused = false;
	uint64_t t;
	size_t e;

	c.budget = kpnp_tickstore_fixed_bytes(&c) + 1024u + 2u * (KPNP_TICKSTORE_PAGE_MIN + 256u);
	store_open(&c, 0u);
	CHECK_R(tick_put(1u, 10u, 0u, true), KPNP_OK);
	for (t = 2u; t < 40u && !refused; t++) {
		kpnp_tick newest;
		kpnp_result r;

		CHECK_R(kpnp_tickstore_row_of(g_ts, kpnp_entity_of(1u), &before), KPNP_OK);
		CHECK_R(kpnp_tickstore_newest(g_ts, &newest), KPNP_OK);
		CHECK_R(kpnp_tickstore_tick_begin(g_ts, kpnp_tick_of(t)), KPNP_OK);
		entity_row(row, t, 0u);
		r = KPNP_OK;
		for (e = 1u; e < ENTITIES && r == KPNP_OK && e <= t * 8u; e++) {
			r = kpnp_tickstore_tick_row(g_ts, kpnp_entity_of((uint32_t)e), g_cls[KC_ENTITY], row);
		}
		TEST_CHECK(r == KPNP_OK || r == KPNP_E_NOMEM);
		CHECK_R(kpnp_tickstore_tick_end(g_ts, r == KPNP_OK), KPNP_OK);
		if (r == KPNP_E_NOMEM) {
			kpnp_tick still;

			refused = true;
			CHECK_R(kpnp_tickstore_newest(g_ts, &still), KPNP_OK);
			CHECK_R(kpnp_tickstore_row_of(g_ts, kpnp_entity_of(1u), &after), KPNP_OK);
			TEST_CHECK(still.v == newest.v && kpnp_tickstore_ref_eq(before, after));
			TEST_CHECK(frame_of(after) == newest.v || newest.v == 1u);
		}
	}
	TEST_CHECK(refused);
	store_close();
}

/* A level gives every page back; the counts stay. */
static void reset_gives_pages_back(void)
{
	kpnp_tickstore_config c = config(BIG_BUDGET, 2u, ENTITIES, 32u);
	size_t held;
	uint64_t i;
	kpnp_tick t;
	uint8_t *block;

	store_open(&c, 0u);
	held = kpnp_arena_held(&g_arena);
	CHECK_R(kpnp_tickstore_client_reset(g_ts, 0u, 8u), KPNP_OK);
	block = kpnp_tickstore_client_block(g_ts, 0u);
	TEST_ASSERT(block != NULL);
	block[5] = 1u;
	for (i = 1u; i <= 10u; i++) {
		CHECK_R(tick_put(i, 40u, i, true), KPNP_OK);
		CHECK_R(snap_put(0u, i, 40u, 0u, NULL), KPNP_OK);
	}
	TEST_CHECK(kpnp_arena_held(&g_arena) > held && stats().pages > 0u);
	kpnp_tickstore_reset(g_ts);
	TEST_CHECK(kpnp_arena_held(&g_arena) == held);
	TEST_CHECK(stats().pages == 0u && stats().ticks_kept == 0u && stats().snaps_kept == 0u);
	TEST_CHECK(stats().rows_packed == 10u * 41u && block[5] == 0u);
	CHECK_R(kpnp_tickstore_newest(g_ts, &t), KPNP_EMPTY);
	CHECK_R(snap_put(0u, 11u, 4u, 0u, NULL), KPNP_E_INVALID); /* the slot begins again with its level */
	CHECK_R(kpnp_tickstore_client_reset(g_ts, 0u, 8u), KPNP_OK);
	CHECK_R(tick_put(1u, 4u, 0u, true), KPNP_OK);
	CHECK_R(snap_put(0u, 1u, 4u, 0u, NULL), KPNP_OK);
	kpnp_tickstore_reset(NULL);
	store_close();
}

/* Every allocation, failed in turn: each call either works or is KPNP_E_NOMEM, and nothing leaks. */
static void allocation_sweep(void)
{
	kpnp_tickstore_config c = config(0u, 2u, ENTITIES, 16u);
	size_t fail_at;

	c.budget = kpnp_tickstore_fixed_bytes(&c) + 1024u + 6u * (KPNP_TICKSTORE_PAGE_MIN + 256u);
	for (fail_at = 1u; fail_at <= 12u; fail_at++) {
		kpnp_result r;
		uint64_t t;

		store_open(&c, fail_at);
		r = kpnp_tickstore_create(&g_arena, &c, &g_ts);
		TEST_CHECK(r == KPNP_OK || r == KPNP_E_NOMEM);
		if (r != KPNP_OK) {
			store_close();
			continue;
		}
		CHECK_R(kpnp_tickstore_client_reset(g_ts, 0u, 4u), KPNP_OK);
		CHECK_R(kpnp_tickstore_client_reset(g_ts, 1u, 32u), KPNP_OK);
		for (t = 1u; t <= 30u; t++) {
			r = tick_put(t, 30u, t, true);
			TEST_CHECK_(r == KPNP_OK || r == KPNP_E_NOMEM, "fail_at %u tick %u", (unsigned)fail_at, (unsigned)t);
			r = snap_put(t % 2u, t, 30u, 0u, NULL);
			TEST_CHECK(r == KPNP_OK || r == KPNP_E_NOMEM || r == KPNP_E_STATE);
		}
		kpnp_tickstore_reset(g_ts);
		store_close();
	}
}

TEST_LIST = {
	{"create_refusals", create_refusals},
	{"presence_bytes_formula", presence_bytes_formula},
	{"tick_kept_or_refused_whole", tick_kept_or_refused_whole},
	{"newest_event_per_entity", newest_event_per_entity},
	{"afresh_marks", afresh_marks},
	{"event_greatest_since_the_snapshot", event_greatest_since_the_snapshot},
	{"event_greatest_signed", event_greatest_signed},
	{"event_first_snapshot", event_first_snapshot},
	{"event_window_ends_at_a_kept_snapshot", event_window_ends_at_a_kept_snapshot},
	{"event_list_full", event_list_full},
	{"event_number_given_again", event_number_given_again},
	{"event_dropped_tick_and_level", event_dropped_tick_and_level},
	{"world_rows_match_the_reference", world_rows_match_the_reference},
	{"history_put_get_drop", history_put_get_drop},
	{"same_rows", same_rows},
	{"same_rows_agree", same_rows_agree},
	{"tick_same_copies_the_newest_row", tick_same_copies_the_newest_row},
	{"tick_same_refusals", tick_same_refusals},
	{"tick_same_dropped_with_its_tick", tick_same_dropped_with_its_tick},
	{"tick_same_evicts_as_packed_rows", tick_same_evicts_as_packed_rows},
	{"client_block_bytes", client_block_bytes},
	{"refcounts_against_a_model", refcounts_against_a_model},
	{"eviction_order_and_mark", eviction_order_and_mark},
	{"nothing_left_to_evict", nothing_left_to_evict},
	{"reset_gives_pages_back", reset_gives_pages_back},
	{"allocation_sweep", allocation_sweep},
	{NULL, NULL}
};
