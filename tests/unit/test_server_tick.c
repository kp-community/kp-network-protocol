/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.server_tick: the server's tick (8.1) on a real server, its tick store read white-box: each present row but
   row 0 judged and packed once, the caller's rows not kept, tick numbers rising within a level, a refused tick
   leaving the newest as it was, the store sized from the rows and the classes and made again for a level it cannot
   hold, tick_store_budget shared with the level blocks, the snapshot encoder and part buffer made with the store
   and kept by its reset, the memory of hold-back with a base (the encoder's work array, the ages in each client's
   block) taken whole when the store fits with it and not at all when it does not, never making the least budget
   that ticks larger, and the allocator failing at every call. The
   tick of the classes of 16, which name tables, waits for the server's tables. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "codec/kpnp_rowpack.h"
#include "endpoint/kpnp_server_impl.h"
#include "kpnp_test_sweep.h"
#include "server_harness.h"
#include "sm/kpnp_snapenc.h"
#include "sm/kpnp_tickstore.h"

static sh g;

/* ---- the entity class of these tests ---- */

#define ENT_CLASS 3u
#define ENT_CLASS_B 4u
#define BYTES_ROOM 8u

/* Its row: "xval" (form 0, unsigned), "xreal" (form 1), "event" (16: kept beside the row, not in it) and "xbytes"
   (form 2, at most BYTES_ROOM bytes). */
typedef struct ent_row {
	uint32_t xval;
	float xreal;
	uint32_t event;
	uint32_t len;
	uint8_t bytes[BYTES_ROOM];
} ent_row;

enum { F_XVAL = 0, F_XREAL = 1, F_EVENT = 2, F_XBYTES = 3, F_N = 4 };

static kpnp_field_desc g_fd[F_N];
static kpnp_field_bind g_fb[F_N];

static void field(size_t i, const char *name, uint64_t form, uint64_t param, uint32_t ctype, size_t offset)
{
	memset(&g_fd[i], 0, sizeof g_fd[i]);
	memset(&g_fb[i], 0, sizeof g_fb[i]);
	g_fd[i].size = (uint32_t)sizeof g_fd[i];
	g_fd[i].form = form;
	g_fd[i].param = param;
	g_fd[i].bind = &g_fb[i];
	g_fb[i].size = (uint32_t)sizeof g_fb[i];
	g_fb[i].ctype = ctype;
	g_fb[i].name = name;
	g_fb[i].offset = offset;
	g_fb[i].count = 1u;
}

/* The least classes, and the entity class over rows of row_size bytes whose "xbytes" holds at most room bytes, with
   the first fields of ent_row (F_N: all of them) and, when two, a second entity class of the same fields (a class
   change that no byte shows). */
static kpnp_result classes_n(kpnp_server *s, size_t row_size, size_t room, size_t fields, bool two)
{
	kpnp_class_desc c[4];
	size_t n = two ? 4u : 3u;
	size_t i;

	field(F_XVAL, "xval", 0u, 0u, KPNP_CT_U32, offsetof(ent_row, xval));
	field(F_XREAL, "xreal", 1u, 0u, KPNP_CT_F32, offsetof(ent_row, xreal));
	field(F_EVENT, "event", 0u, 0u, KPNP_CT_U32, offsetof(ent_row, event));
	field(F_XBYTES, "xbytes", 2u, room, KPNP_CT_BYTES, offsetof(ent_row, len));
	g_fb[F_XBYTES].capacity = room;
	memset(c, 0, sizeof c);
	c[0].id = kpnp_class_id_of(1u);
	c[0].kind = KPNP_KIND_PLAYER;
	c[0].name = "kp.player";
	c[1].id = kpnp_class_id_of(2u);
	c[1].kind = KPNP_KIND_INPUT;
	c[1].name = "kp.input";
	c[2].id = kpnp_class_id_of(ENT_CLASS);
	c[2].kind = KPNP_KIND_ENTITY;
	c[2].name = "kp.entity";
	c[3].id = kpnp_class_id_of(ENT_CLASS_B);
	c[3].kind = KPNP_KIND_ENTITY;
	c[3].name = "kp.entity2";
	for (i = 0u; i < n; i++) {
		c[i].size = (uint32_t)sizeof c[0];
		if (i >= 2u) {
			c[i].row_size = row_size;
			c[i].fields = g_fd;
			c[i].field_count = fields;
		}
	}
	return kpnp_server_classes(s, c, n);
}

static kpnp_result classes_with(kpnp_server *s, size_t row_size, size_t room)
{
	return classes_n(s, row_size, room, F_N, false);
}

static kpnp_result classes(kpnp_server *s)
{
	return classes_with(s, sizeof(ent_row), BYTES_ROOM);
}

/* A server of conns connections with the harness's level and the classes above. */
static void server_with_classes(size_t conns)
{
	sh_config(&g, conns);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(classes(g.s) == KPNP_OK);
}

/* A new level of the server, with the classes above. */
static void next_level(void)
{
	TEST_ASSERT(sh_level(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(classes(g.s) == KPNP_OK);
}

/* ---- the world ---- */

#define WORLD_MAX 8200u

static ent_row g_row[WORLD_MAX];
static kpnp_class_id g_cls[WORLD_MAX];
static kpnp_rows g_w;

static uint32_t f32_bits(float x)
{
	uint32_t b;

	memcpy(&b, &x, sizeof b);
	return b;
}

static float f32_of(uint32_t b)
{
	float x;

	memcpy(&x, &b, sizeof x);
	return x;
}

/* Entity e present, its values drawn from n. */
static void put(uint32_t e, uint32_t n)
{
	g_cls[e] = kpnp_class_id_of(ENT_CLASS);
	g_row[e].xval = 1000u + n;
	g_row[e].xreal = (float)n + 0.5f;
	g_row[e].event = 0u;
	g_row[e].len = n % (BYTES_ROOM + 1u);
	memset(g_row[e].bytes, (int)(n & 0xFFu), sizeof g_row[e].bytes);
}

/* A world of count rows, none present. */
static void world(size_t count)
{
	memset(g_row, 0, sizeof g_row);
	memset(g_cls, 0, sizeof g_cls);
	memset(&g_w, 0, sizeof g_w);
	g_w.size = (uint32_t)sizeof g_w;
	g_w.base = g_row;
	g_w.stride = sizeof g_row[0];
	g_w.class_of = g_cls;
	g_w.count = count;
}

static kpnp_result tick(uint64_t t)
{
	return kpnp_server_tick(g.s, kpnp_tick_of(t), &g_w);
}

/* ---- the store, white-box ---- */

static kpnp_tickstore *store(void)
{
	return kpnp_srv_ticks(g.s);
}

static uint64_t newest(void)
{
	kpnp_tick t = kpnp_tick_of(0u);
	kpnp_tickstore *ts = store();

	TEST_CHECK(ts != NULL);
	if (ts == NULL) {
		return 0u;
	}
	TEST_CHECK(kpnp_tickstore_newest(ts, &t) == KPNP_OK);
	return t.v;
}

/* Whether the newest tick holds entity e with the values n gave (put). */
static bool holds(uint32_t e, uint32_t n)
{
	const kpnp_srv_class *k = kpnp_srv_class_of(g.s, kpnp_class_id_of(ENT_CLASS));
	kpnp_tickstore *ts = store();
	kpnp_tickstore_ref ref;
	kpnp_tickstore_row row;
	kpnp_wval wv[F_N];
	uint8_t want[BYTES_ROOM];
	uint32_t len = n % (BYTES_ROOM + 1u);

	if (k == NULL || ts == NULL || kpnp_tickstore_row_of(ts, kpnp_entity_of(e), &ref) != KPNP_OK ||
	    kpnp_tickstore_row_get(ts, ref, &row) != KPNP_OK || kpnp_rowpack_unpack(k->cls, row.packed, wv) != KPNP_OK) {
		return false;
	}
	memset(want, (int)(n & 0xFFu), sizeof want);
	return row.cls.v == ENT_CLASS && wv[F_XVAL].v == 1000u + n && wv[F_XREAL].v == f32_bits((float)n + 0.5f) &&
	       wv[F_XBYTES].bytes.n == len && (len == 0u || memcmp(wv[F_XBYTES].bytes.p, want, len) == 0);
}

static bool absent(uint32_t e)
{
	kpnp_tickstore_ref ref;
	kpnp_tickstore *ts = store();

	return ts != NULL && kpnp_tickstore_row_of(ts, kpnp_entity_of(e), &ref) == KPNP_EMPTY;
}

static void finish(void)
{
	TEST_CHECK(sh_destroy(&g));
}

/* ---- the tick ---- */

/* Each present row but row 0 is turned into wire values once and packed; absent rows and row 0 are not kept, the
   field "event" is kept beside the row (16), and the caller's rows can change once the call has returned. */
static void stores_present_rows(void)
{
	kpnp_tickstore_stats st;
	uint64_t ev = 0u;
	kpnp_tick at = kpnp_tick_of(0u);

	server_with_classes(2u);
	TEST_CHECK(store() == NULL);
	world(6u);
	g_cls[0] = kpnp_class_id_of(99u); /* row 0 is not read: neither its class nor its values */
	g_row[0].xreal = f32_of(0x7FC00000u);
	put(1u, 1u);
	put(3u, 3u);
	g_row[3].event = 5u;
	put(4u, 8u);
	TEST_CHECK(tick(10u) == KPNP_OK);
	TEST_CHECK(newest() == 10u);
	TEST_CHECK(holds(1u, 1u) && holds(3u, 3u) && holds(4u, 8u));
	TEST_CHECK(absent(0u) && absent(2u) && absent(5u));
	TEST_CHECK(kpnp_tickstore_event(store(), kpnp_entity_of(3u), &ev, &at) == KPNP_OK && ev == 5u && at.v == 10u);
	TEST_CHECK(kpnp_tickstore_event(store(), kpnp_entity_of(1u), &ev, &at) == KPNP_EMPTY);
	kpnp_tickstore_stats_get(store(), &st);
	TEST_CHECK(st.rows_packed == 3u);
	TEST_MSG("rows packed: %llu", (unsigned long long)st.rows_packed);
	put(1u, 77u);
	g_cls[4] = kpnp_class_id_of(0u);
	TEST_CHECK(holds(1u, 1u) && holds(4u, 8u)); /* no pointer into the rows was kept */
	finish();
}

/* 8.1: t is above the tick before in this level, ticks may be skipped, and a new level starts the numbers again. */
static void tick_numbers(void)
{
	server_with_classes(1u);
	world(4u);
	put(2u, 2u);
	TEST_CHECK(tick(5u) == KPNP_OK);
	TEST_CHECK(tick(5u) == KPNP_E_INVALID);
	TEST_CHECK(tick(4u) == KPNP_E_INVALID);
	TEST_CHECK(newest() == 5u);
	TEST_CHECK(tick(9u) == KPNP_OK);
	TEST_CHECK(newest() == 9u);
	next_level();
	TEST_CHECK(store() == NULL); /* the store holds no tick of this level */
	TEST_CHECK(tick(1u) == KPNP_OK);
	TEST_CHECK(newest() == 1u && holds(2u, 2u));
	finish();
}

/* A value its field cannot carry, a class the level does not declare or that is not of kind 1: the tick is not
   stored and the one before stays the newest, row for row. */
static void refused_tick_keeps_newest(void)
{
	server_with_classes(1u);
	world(5u);
	put(1u, 1u);
	put(3u, 3u);
	TEST_CHECK(tick(1u) == KPNP_OK);
	put(1u, 11u);
	g_row[3].xreal = f32_of(0x7F800000u);
	TEST_CHECK(tick(2u) == KPNP_E_RANGE);
	put(3u, 3u);
	g_row[3].len = BYTES_ROOM + 1u;
	TEST_CHECK(tick(2u) == KPNP_E_RANGE);
	put(3u, 3u);
	g_cls[4] = kpnp_class_id_of(99u);
	TEST_CHECK(tick(2u) == KPNP_E_INVALID);
	g_cls[4] = kpnp_class_id_of(1u); /* the player class */
	TEST_CHECK(tick(2u) == KPNP_E_INVALID);
	TEST_CHECK(newest() == 1u && holds(1u, 1u) && holds(3u, 3u) && absent(4u));
	g_cls[4] = kpnp_class_id_of(0u);
	TEST_CHECK(tick(2u) == KPNP_OK);
	TEST_CHECK(newest() == 2u && holds(1u, 11u) && holds(3u, 3u));
	finish();
}

/* No level begun: there is no class to read a row by. */
static void no_level_is_state(void)
{
	sh_config(&g, 1u);
	TEST_ASSERT(kpnp_server_create(&g.cfg, &g.s) == KPNP_OK);
	world(2u);
	TEST_CHECK(tick(1u) == KPNP_E_STATE);
	world(0u);
	TEST_CHECK(tick(1u) == KPNP_E_STATE);
	finish();
}

/* kpnp_rows.count is the capacity of the caller's array, fixed by the level's first stored tick: a present row at
   count - 1 is taken, one at count is KPNP_E_INVALID and nothing of that tick is kept, and rows beyond it given
   class 0 are fine. A refused first tick fixes nothing: the next one's count stands. */
static void count_fixed_by_first_tick(void)
{
	server_with_classes(1u);
	world(5u);
	put(1u, 1u);
	TEST_CHECK(tick(1u) == KPNP_OK);
	world(8u); /* a larger array, its rows from 5 on present in the next tick */
	put(2u, 2u);
	put(4u, 4u);
	TEST_CHECK(tick(2u) == KPNP_OK);
	TEST_CHECK(newest() == 2u && holds(4u, 4u));
	put(5u, 5u);
	put(1u, 11u);
	TEST_CHECK(tick(3u) == KPNP_E_INVALID);
	TEST_CHECK(newest() == 2u && holds(4u, 4u) && absent(1u) && absent(5u));
	world(5u); /* the same count, the rows of the tick before now absent */
	put(3u, 3u);
	TEST_CHECK(tick(3u) == KPNP_OK);
	TEST_CHECK(newest() == 3u && holds(3u, 3u) && absent(2u) && absent(4u));
	world(8u);
	put(7u, 7u);
	g_cls[7] = kpnp_class_id_of(0u);
	TEST_CHECK(tick(4u) == KPNP_OK); /* rows at and past the count, all of class 0 */
	next_level();
	world(5u);
	put(1u, 1u);
	g_row[1].xreal = f32_of(0x7F800000u);
	TEST_CHECK(tick(1u) == KPNP_E_RANGE); /* the level's first tick, refused */
	{
		kpnp_tick none = kpnp_tick_of(0u);

		TEST_CHECK(store() != NULL && kpnp_tickstore_newest(store(), &none) == KPNP_EMPTY);
	}
	world(10u);
	put(9u, 9u);
	TEST_CHECK(tick(1u) == KPNP_OK);
	TEST_CHECK(newest() == 1u && holds(9u, 9u));
	finish();
}

/* 8.1: a level that states entity_capacity takes ticks of at most that count: a greater count is KPNP_E_INVALID,
   before anything is stored, from the level's first tick on, and a level that states 0 goes by its first tick as
   before. (Before KPNP_API_REVISION 2 a stated capacity took that count only, so a smaller count was refused
   too.) */
static void count_stated_by_level(void)
{
	sh_config(&g, 1u);
	g.level.entity_capacity = 6u;
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(classes(g.s) == KPNP_OK);
	world(7u);
	put(1u, 1u);
	TEST_CHECK(tick(1u) == KPNP_E_INVALID && store() == NULL);
	world(6u);
	put(1u, 1u);
	TEST_CHECK(tick(1u) == KPNP_OK && newest() == 1u && holds(1u, 1u));
	TEST_CHECK(g.s->ts_count == 6u);
	world(8u);
	put(2u, 2u);
	TEST_CHECK(tick(2u) == KPNP_E_INVALID && newest() == 1u && absent(2u));
	world(6u);
	put(1u, 11u);
	TEST_CHECK(tick(2u) == KPNP_OK && newest() == 2u && holds(1u, 11u)); /* the refusal fixed nothing */
	g.level.entity_capacity = 0u;
	next_level();
	world(8u);
	put(7u, 7u);
	TEST_CHECK(tick(1u) == KPNP_OK && newest() == 1u && holds(7u, 7u));
	finish();
}

/* A capacity above the store's least makes the store for the capacity, whatever the first count: a present row
   near it in a later tick is stored. A capacity at or below the least leaves the store at its least. */
static void capacity_sizes_the_store(void)
{
	sh_config(&g, 1u);
	g.level.entity_capacity = 3000u;
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(classes(g.s) == KPNP_OK);
	world(10u);
	put(9u, 9u);
	TEST_CHECK(tick(1u) == KPNP_OK && g.s->ts_entities == 3000u && g.s->ts_count == 3000u && holds(9u, 9u));
	world(3000u);
	put(2999u, 2u);
	TEST_CHECK(tick(2u) == KPNP_OK && holds(2999u, 2u) && absent(9u));
	world(3001u);
	put(3000u, 3u);
	TEST_CHECK(tick(3u) == KPNP_E_INVALID && newest() == 2u);
	g.level.entity_capacity = 100u;
	next_level();
	world(10u);
	put(9u, 9u);
	TEST_CHECK(tick(1u) == KPNP_OK && g.s->ts_entities == 3000u && g.s->ts_count == 100u);
	finish();
}

/* ---- the store's shape ---- */

/* The store is made for the level's count (at least 2048): a row past it in a later tick is the caller's misuse,
   and the next level's first tick makes the store again for a larger count, or resets it for a smaller one. */
static void entities_from_the_world(void)
{
	server_with_classes(1u);
	world(2100u);
	put(2099u, 1u);
	TEST_CHECK(tick(1u) == KPNP_OK);
	TEST_CHECK(g.s->ts_entities == 2100u);
	world(2200u);
	put(2150u, 2u);
	TEST_CHECK(tick(2u) == KPNP_E_INVALID);
	TEST_CHECK(newest() == 1u && holds(2099u, 1u) && absent(2150u));
	next_level();
	TEST_CHECK(tick(1u) == KPNP_OK);
	TEST_CHECK(g.s->ts_entities == 2200u && holds(2150u, 2u));
	next_level();
	world(3u); /* a smaller world: the store is kept, and reset */
	put(1u, 4u);
	TEST_CHECK(tick(1u) == KPNP_OK);
	TEST_CHECK(g.s->ts_entities == 2200u && holds(1u, 4u) && absent(2150u));
	finish();
}

#define BIG_ROOM 20000u

/* A row of BIG_ROOM bytes after the four fields: the page of the store holds the largest row of the classes. */
static uint8_t g_big[4u][sizeof(ent_row) + BIG_ROOM];

static void page_from_the_classes(void)
{
	uint32_t len = BIG_ROOM;
	size_t i;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(classes_with(g.s, sizeof g_big[0], BIG_ROOM) == KPNP_OK);
	memset(g_big, 0x5A, sizeof g_big);
	world(4u);
	g_w.base = g_big;
	g_w.stride = sizeof g_big[0];
	for (i = 1u; i < 4u; i++) {
		g_cls[i] = kpnp_class_id_of(ENT_CLASS);
		memset(g_big[i], 0, offsetof(ent_row, len));
		memcpy(g_big[i] + offsetof(ent_row, len), &len, sizeof len);
	}
	TEST_CHECK(tick(1u) == KPNP_OK);
	TEST_CHECK(g.s->ts_page >= (size_t)BIG_ROOM + KPNP_TICKSTORE_ROW_HEAD);
	TEST_CHECK(g.s->shadow == NULL); /* rows of 20 KB leave no room for one */
	TEST_MSG("page %llu", (unsigned long long)g.s->ts_page);
	finish();
}

/* ---- memory ---- */

/* What a store of the least entity numbers (2048) takes in its fixed part beyond its rows: the kept events of conns
   client slots, E x 8 + KPNP_TICKSTORE_EVENT_HEAD bytes a slot; a bit an entity number for whether its "event"
   compares signed; and KPNP_TICKSTORE_AFRESH_BYTES an entity number for its afresh mark. A configured budget not
   raised by as much leaves the store fewer pages. */
#define FIXED_EXTRA(conns) \
	((size_t)(conns) * (2048u * 8u + KPNP_TICKSTORE_EVENT_HEAD) + 2048u / 8u + 2048u * KPNP_TICKSTORE_AFRESH_BYTES)

/* The two bytes presence takes for each client slot (max_connections and as many pending) and entity number of such a
   store, in its fixed part on every level: a budget set by the caller holds them, so a budget tuned for the room it
   leaves the store's pages or the encoder is raised by them, and by twice them where the level blocks take half of
   what is added (a budget below 262,144 bytes a connection). */
#define PRESENCE_EXTRA(conns) ((size_t)2u * (conns) * 2048u * 2u)

/* tick_store_budget holds the level blocks, two a connection of at most a quarter of its share each, and the store
   the rest; 0 gives each block the default. */
static void budget_shared_with_level_blocks(void)
{
	TEST_CHECK(kpnp_srv_level_block(0u, 2u) == KPNP_SRV_LEVEL_BLOCK);
	TEST_CHECK(kpnp_srv_level_block((size_t)262144u, 2u) == 32768u);
	TEST_CHECK(kpnp_srv_level_block((size_t)64u << 20, 2u) == KPNP_SRV_LEVEL_BLOCK);
	TEST_CHECK(kpnp_srv_level_block(7u, 2u) == 1u);
	TEST_CHECK(kpnp_srv_level_block((size_t)524288u, 2u) == 65536u);
	sh_config(&g, 2u);
	/* the store's share holds the snapshot encoder and part buffer too, and the kept events of two slots */
	g.cfg.tick_store_budget = 524288u + FIXED_EXTRA(2u) + PRESENCE_EXTRA(2u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(classes(g.s) == KPNP_OK);
	TEST_CHECK(g.s->block_budget == 65536u);
	world(40u);
	put(1u, 1u);
	put(39u, 2u);
	TEST_CHECK(tick(1u) == KPNP_OK);
	TEST_CHECK(kpnp_arena_held(&g.s->tick_arena) <= g.cfg.tick_store_budget - 4u * 65536u);
	TEST_MSG("held %llu", (unsigned long long)kpnp_arena_held(&g.s->tick_arena));
	finish();
}

/* A budget that cannot hold the store with nothing in it: KPNP_E_NOMEM, every time, and nothing is left behind. */
static void budget_too_small(void)
{
	sh_config(&g, 1u);
	g.cfg.tick_store_budget = 4096u;
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(classes(g.s) == KPNP_OK);
	world(3u);
	put(1u, 1u);
	TEST_CHECK(tick(1u) == KPNP_E_NOMEM);
	TEST_CHECK(tick(1u) == KPNP_E_NOMEM);
	TEST_CHECK(store() == NULL);
	finish();
}

/* A connection's history begins in the store of the current level, once a tick of it is stored. */
static void client_history_begins(void)
{
	kpnp_tickstore_snap snap;

	server_with_classes(1u);
	TEST_CHECK(kpnp_srv_tick_client(g.s, &g.s->slot[0], 8u) == KPNP_E_STATE);
	world(3u);
	put(1u, 1u);
	TEST_CHECK(tick(1u) == KPNP_OK);
	TEST_CHECK(kpnp_srv_tick_client(g.s, &g.s->slot[0], 8u) == KPNP_OK);
	TEST_CHECK(kpnp_tickstore_get(store(), 0u, kpnp_snap_num_of(1u), &snap) == KPNP_EMPTY);
	next_level();
	TEST_CHECK(kpnp_srv_tick_client(g.s, &g.s->slot[0], 8u) == KPNP_E_STATE);
	finish();
}

/* The encoder and the part buffer of the snapshots are made with the store, within its share of the budget: kept
   when a level's first tick resets the store (the encoder forgets the records of the level before), made again
   when the store is, and given back with it. */
static void encoder_beside_the_store(void)
{
	const kpnp_snapenc *enc;
	kpnp_snapenc_stats st;

	server_with_classes(1u);
	TEST_CHECK(g.s->enc == NULL && g.s->snap_out.p == NULL);
	world(3u);
	put(1u, 1u);
	TEST_CHECK(tick(1u) == KPNP_OK);
	TEST_CHECK(g.s->enc != NULL && g.s->snap_out.p != NULL && g.s->snap_out.n == (size_t)8u * KPNP_MTU_MAX);
	enc = g.s->enc;
	kpnp_snapenc_stats_get(g.s->enc, &st);
	TEST_CHECK(st.snapshots == 0u);
	next_level();
	TEST_CHECK(tick(1u) == KPNP_OK); /* reset: the same encoder */
	TEST_CHECK(g.s->enc == enc && holds(1u, 1u));
	next_level();
	world(2300u); /* more entity numbers: the store, its encoder and buffer made again */
	put(2299u, 3u);
	TEST_CHECK(tick(1u) == KPNP_OK);
	TEST_CHECK(g.s->enc != NULL && g.s->snap_out.n == (size_t)8u * KPNP_MTU_MAX && holds(2299u, 3u));
	kpnp_srv_tick_release(g.s);
	TEST_CHECK(g.s->enc == NULL && g.s->snap_out.p == NULL && g.s->snap_out.n == 0u && store() == NULL);
	finish();
}

/* ---- hold-back with a base: its memory ---- */

static const kpnp_class *srv_class_of(void *user, kpnp_class_id id)
{
	const kpnp_srv_class *k = kpnp_srv_class_of((const kpnp_server *)user, id);

	return k != NULL ? k->cls : NULL;
}

static uint8_t g_parts[(size_t)8u * KPNP_MTU_MAX];
static kpnp_entity g_seen[3];
static kpnp_wval g_player[1];
static kpnp_rec_ctx g_ctx;

/* Client 0's snapshot number of the newest tick, made by the server's encoder in the server's store against the
   snapshot acked (0: none), entities 1 to 3 visible. */
static kpnp_result snapshot(uint64_t number, uint64_t acked, kpnp_snapenc_out *out)
{
	kpnp_snapenc_in in;
	uint32_t e;

	memset(&g_ctx, 0, sizeof g_ctx);
	g_ctx.size = (uint32_t)sizeof g_ctx;
	g_ctx.max_entities = 65536u;
	g_ctx.user = g.s;
	g_ctx.class_of = srv_class_of;
	for (e = 0u; e < 3u; e++) {
		g_seen[e] = kpnp_entity_of(e + 1u);
	}
	memset(&in, 0, sizeof in);
	in.level = kpnp_level_serial_of(1u);
	in.number = kpnp_snap_num_of(number);
	in.acked = kpnp_snap_num_of(acked);
	in.history = 8u;
	in.max_parts = 4u;
	in.player.cls = srv_class_of(g.s, kpnp_class_id_of(1u));
	in.player.row = g_player;
	in.visible = g_seen;
	in.visible_count = 3u;
	in.ctx = &g_ctx;
	in.send.credit = in.send.room = UINT64_C(1) << 30;
	in.send.direct_max = 1200u;
	in.out = kpnp_mspan_of(g_parts, sizeof g_parts);
	return kpnp_snapenc_make(g.s->enc, store(), &in, out);
}

/* Under the default budget, a store of 2048 and of 8192 entity numbers: the encoder takes a work entry for each,
   and each client's level block holds their ages. */
static void hold_back_memory_at_the_default(void)
{
	static const size_t counts[2] = {2048u, 8192u};
	size_t i;

	for (i = 0u; i < 2u; i++) {
		server_with_classes(2u);
		world(counts[i]);
		put((uint32_t)counts[i] - 1u, 1u);
		TEST_CHECK(tick(1u) == KPNP_OK);
		TEST_CHECK(g.s->ts_entities == counts[i] && kpnp_snapenc_entities(g.s->enc) == counts[i]);
		TEST_CHECK(kpnp_tickstore_client_block_bytes(store()) == kpnp_snapenc_ages_bytes(counts[i]));
		TEST_CHECK(kpnp_snapenc_ages_bytes(counts[i]) == counts[i] * 2u);
		TEST_MSG("entities %llu: work %llu, block %llu", (unsigned long long)counts[i],
		         (unsigned long long)kpnp_snapenc_entities(g.s->enc),
		         (unsigned long long)kpnp_tickstore_client_block_bytes(store()));
		finish();
	}
}

/* A tick_store_budget whose store share cannot take the memory of hold-back (16 connections sharing 2,000,000 bytes and
   twice the bytes of presence: below 262,144 bytes a connection the level blocks take half of each byte added, so the
   store's share is 1,000,000 and the bytes of presence, which holds the store with the kept events of 16 slots, and an
   eighth of it is less than the encoder with its work array): no work entry and no block, and snapshots, with a base
   too, are still made. */
static void hold_back_memory_left_out(void)
{
	kpnp_snapenc_out out;

	sh_config(&g, 16u);
	g.cfg.tick_store_budget = 2000000u + 2u * PRESENCE_EXTRA(16u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(classes(g.s) == KPNP_OK);
	world(4u);
	put(1u, 1u);
	put(2u, 2u);
	put(3u, 3u);
	TEST_CHECK(tick(1u) == KPNP_OK);
	TEST_CHECK(kpnp_snapenc_entities(g.s->enc) == 0u && kpnp_tickstore_client_block_bytes(store()) == 0u);
	TEST_CHECK(kpnp_tickstore_client_block(store(), 0u) == NULL);
	TEST_CHECK(kpnp_srv_tick_client(g.s, &g.s->slot[0], 8u) == KPNP_OK);
	TEST_CHECK(snapshot(1u, 0u, &out) == KPNP_OK && out.parts >= 1u && out.records == 3u && out.base.v == 0u);
	put(2u, 7u);
	TEST_CHECK(tick(2u) == KPNP_OK);
	TEST_CHECK(snapshot(2u, 1u, &out) == KPNP_OK && out.base.v == 1u && out.records == 1u && out.held == 0u);
	finish();
}

/* A server of one connection with tick_store_budget budget, and its first tick of a world of 3 rows: -1 when the
   tick is refused, else 1 with the memory of hold-back with a base and 0 without it; never one part of it alone. */
static int hold_back_at(size_t budget)
{
	kpnp_result r;
	int got = -1;

	sh_config(&g, 1u);
	g.cfg.tick_store_budget = budget;
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(classes(g.s) == KPNP_OK);
	world(3u);
	put(1u, 1u);
	r = tick(1u);
	TEST_CHECK_(r == KPNP_OK || r == KPNP_E_NOMEM, "budget %llu: result %d", (unsigned long long)budget, (int)r);
	if (r == KPNP_OK) {
		size_t work = kpnp_snapenc_entities(g.s->enc);
		size_t block = kpnp_tickstore_client_block_bytes(store());

		TEST_CHECK_((work == 0u) == (block == 0u), "budget %llu: work %llu, block %llu", (unsigned long long)budget,
		            (unsigned long long)work, (unsigned long long)block);
		got = work != 0u ? 1 : 0;
	}
	finish();
	return got;
}

/* The least budget from lo below hi at which hold_back_at gives at least want (hi does). */
static size_t least_budget(size_t lo, size_t hi, int want)
{
	while (lo < hi) {
		size_t mid = lo + (hi - lo) / 2u;

		if (hold_back_at(mid) >= want) {
			hi = mid;
		} else {
			lo = mid + 1u;
		}
	}
	return lo;
}

#define BUDGET_HIGH ((size_t)64u << 20)

/* The least tick_store_budget that ticks takes no memory of hold-back: it is the least the store needs without it,
   one byte less is refused. */
static void least_budget_without_hold_back_memory(void)
{
	size_t least = least_budget(4096u, BUDGET_HIGH, 0);

	TEST_CHECK(hold_back_at(least) == 0 && hold_back_at(least - 1u) == -1);
	TEST_MSG("least %llu", (unsigned long long)least);
}

/* At every budget the work array and the ages block are both taken or both left out (hold_back_at checks it). */
static void hold_back_memory_whole_or_none(void)
{
	static const size_t budgets[6] = {524288u, 1048576u, 2097152u, 4194304u, (size_t)16u << 20, 0u};
	size_t i;

	for (i = 0u; i < 6u; i++) {
		int got = hold_back_at(budgets[i]);

		TEST_CHECK_(got >= 0, "budget %llu ticks", (unsigned long long)budgets[i]);
	}
	TEST_CHECK(hold_back_at(0u) == 1 && hold_back_at(BUDGET_HIGH) == 1);
}

/* One byte either side of the budget from which the store fits with the memory of hold-back: below it, neither
   part and the tick is still stored; at it, both. */
static void hold_back_memory_one_byte_either_side(void)
{
	size_t on = least_budget(4096u, BUDGET_HIGH, 1);

	TEST_CHECK(hold_back_at(on - 1u) == 0 && hold_back_at(on) == 1);
	TEST_MSG("from %llu", (unsigned long long)on);
}

/* ---- rows that equal the tick before are copied, not judged and packed again ---- */

static void level_shape(size_t fields, bool two)
{
	TEST_ASSERT(sh_level(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(classes_n(g.s, sizeof(ent_row), BYTES_ROOM, fields, two) == KPNP_OK);
}

static void server_shape(size_t fields, bool two, size_t budget)
{
	sh_config(&g, 1u);
	g.cfg.tick_store_budget = budget;
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(classes_n(g.s, sizeof(ent_row), BYTES_ROOM, fields, two) == KPNP_OK);
}

static kpnp_tickstore_stats counts(void)
{
	kpnp_tickstore_stats st;

	memset(&st, 0, sizeof st);
	TEST_ASSERT(store() != NULL);
	kpnp_tickstore_stats_get(store(), &st);
	return st;
}

/* The newest tick's row of entity e: its class and "xval" (0 and 0 for none). */
static uint32_t class_in_newest(uint32_t e, uint64_t *xval)
{
	const kpnp_srv_class *k = kpnp_srv_class_of(g.s, kpnp_class_id_of(ENT_CLASS));
	kpnp_tickstore_ref ref;
	kpnp_tickstore_row row;
	kpnp_wval wv[F_N];

	*xval = 0u;
	if (k == NULL || kpnp_tickstore_row_of(store(), kpnp_entity_of(e), &ref) != KPNP_OK ||
	    kpnp_tickstore_row_get(store(), ref, &row) != KPNP_OK || kpnp_rowpack_unpack(k->cls, row.packed, wv) != KPNP_OK) {
		return 0u;
	}
	*xval = wv[F_XVAL].v;
	return row.cls.v;
}

/* A row whose bytes equal the tick before's, under the same class, is copied; one whose class changes with the
   same bytes is packed under the new class. */
static void copies_unchanged_rows_only(void)
{
	kpnp_tickstore_stats st;

	server_shape(F_N, true, 0u);
	world(6u);
	put(1u, 1u);
	put(2u, 2u);
	put(3u, 3u);
	TEST_CHECK(tick(1u) == KPNP_OK);
	TEST_CHECK(g.s->shadow != NULL && g.s->shadow_row == sizeof(ent_row));
	TEST_CHECK(counts().rows_packed == 3u && counts().rows_copied == 0u);
	TEST_CHECK(tick(2u) == KPNP_OK);
	st = counts();
	TEST_CHECK(st.rows_packed == 3u && st.rows_copied == 3u);
	TEST_CHECK(holds(1u, 1u) && holds(2u, 2u) && holds(3u, 3u));
	put(2u, 9u);
	TEST_CHECK(tick(3u) == KPNP_OK);
	st = counts();
	TEST_CHECK(st.rows_packed == 4u && st.rows_copied == 5u);
	TEST_CHECK(holds(1u, 1u) && holds(2u, 9u) && holds(3u, 3u));
	finish();
}

/* An entity whose class changes between ticks with the same row bytes is packed under the new class, and copied
   again from the tick after. */
static void class_change_with_the_same_bytes(void)
{
	uint64_t x;

	server_shape(F_N, true, 0u);
	world(4u);
	put(1u, 1u);
	put(2u, 2u);
	TEST_CHECK(tick(1u) == KPNP_OK);
	g_cls[1] = kpnp_class_id_of(ENT_CLASS_B);
	TEST_CHECK(tick(2u) == KPNP_OK);
	TEST_CHECK(class_in_newest(1u, &x) == ENT_CLASS_B && x == 1001u);
	TEST_CHECK(class_in_newest(2u, &x) == ENT_CLASS && x == 1002u);
	TEST_CHECK(counts().rows_packed == 3u && counts().rows_copied == 1u);
	TEST_CHECK(tick(3u) == KPNP_OK);
	TEST_CHECK(class_in_newest(1u, &x) == ENT_CLASS_B);
	TEST_CHECK(counts().rows_packed == 3u && counts().rows_copied == 3u);
	g_cls[1] = kpnp_class_id_of(ENT_CLASS); /* and back */
	TEST_CHECK(tick(4u) == KPNP_OK);
	TEST_CHECK(class_in_newest(1u, &x) == ENT_CLASS && counts().rows_packed == 4u);
	g_cls[2] = kpnp_class_id_of(0u); /* gone, and back with the bytes it had */
	TEST_CHECK(tick(5u) == KPNP_OK && absent(2u));
	g_cls[2] = kpnp_class_id_of(ENT_CLASS);
	TEST_CHECK(tick(6u) == KPNP_OK);
	TEST_CHECK(class_in_newest(2u, &x) == ENT_CLASS && x == 1002u && counts().rows_packed == 5u);
	finish();
}

/* A tick with fewer rows than the one before, then one with more: the rows past the smaller count are not in the
   newest tick, so the store refuses to copy them and they are judged and packed. */
static void rows_past_a_smaller_count(void)
{
	uint32_t e;

	server_shape(F_N, false, 0u);
	world(10u);
	for (e = 1u; e <= 9u; e++) {
		put(e, e);
	}
	TEST_CHECK(tick(1u) == KPNP_OK);
	g_w.count = 5u;
	TEST_CHECK(tick(2u) == KPNP_OK);
	TEST_CHECK(counts().rows_packed == 9u && counts().rows_copied == 4u);
	TEST_CHECK(holds(4u, 4u) && absent(5u) && absent(9u));
	g_w.count = 10u;
	TEST_CHECK(tick(3u) == KPNP_OK);
	TEST_CHECK(counts().rows_packed == 9u + 5u && counts().rows_copied == 4u + 4u);
	for (e = 1u; e <= 9u; e++) {
		TEST_CHECK(holds(e, e));
	}
	TEST_CHECK(tick(4u) == KPNP_OK && counts().rows_copied == 4u + 4u + 9u);
	finish();
}

/* The same non-zero "event" on three ticks in a row is recorded at each, and a zero one after it records nothing
   new. */
static void repeated_event_is_recorded_each_tick(void)
{
	uint64_t ev = 0u;
	kpnp_tick at = kpnp_tick_of(0u);
	uint64_t t;

	server_shape(F_N, false, 0u);
	world(3u);
	put(1u, 1u);
	put(2u, 2u);
	g_row[1].event = 5u;
	for (t = 1u; t <= 3u; t++) {
		TEST_CHECK(tick(t) == KPNP_OK);
		TEST_CHECK(kpnp_tickstore_event(store(), kpnp_entity_of(1u), &ev, &at) == KPNP_OK && ev == 5u && at.v == t);
	}
	TEST_CHECK(counts().rows_packed == 4u && counts().rows_copied == 2u); /* entity 2 copied twice */
	g_row[1].event = 0u;
	TEST_CHECK(tick(4u) == KPNP_OK);
	TEST_CHECK(counts().rows_packed == 5u && counts().rows_copied == 3u);
	TEST_CHECK(tick(5u) == KPNP_OK);
	TEST_CHECK(counts().rows_packed == 5u && counts().rows_copied == 5u);
	TEST_CHECK(kpnp_tickstore_event(store(), kpnp_entity_of(1u), &ev, &at) == KPNP_OK && ev == 5u && at.v == 3u);
	finish();
}

/* A tick refused when it begins walked no row: the shadow stays, and the next tick copies what did not change and
   packs what did, whether it changed before or after the refused call. */
static void refused_before_rows_keeps_the_shadow(void)
{
	server_shape(F_N, false, 0u);
	world(5u);
	put(1u, 1u);
	put(2u, 2u);
	put(3u, 3u);
	TEST_CHECK(tick(5u) == KPNP_OK);
	put(1u, 11u);
	TEST_CHECK(tick(5u) == KPNP_E_INVALID); /* not above the newest: before any row */
	TEST_CHECK(counts().rows_packed == 3u && counts().rows_copied == 0u);
	TEST_CHECK(tick(6u) == KPNP_OK);
	TEST_CHECK(counts().rows_packed == 4u && counts().rows_copied == 2u);
	TEST_CHECK(holds(1u, 11u) && holds(2u, 2u) && holds(3u, 3u));
	finish();
}

/* A tick refused after rows were walked forgets the shadow: the next tick judges and packs every row. */
static void refused_after_rows_forgets_the_shadow(void)
{
	server_shape(F_N, false, 0u);
	world(5u);
	put(1u, 1u);
	put(2u, 2u);
	put(3u, 3u);
	TEST_CHECK(tick(1u) == KPNP_OK);
	g_row[3].xreal = f32_of(0x7F800000u);
	TEST_CHECK(tick(2u) == KPNP_E_RANGE);
	TEST_CHECK(counts().rows_packed == 3u && counts().rows_copied == 2u); /* rows 1 and 2 of the dropped tick */
	put(3u, 3u);
	TEST_CHECK(tick(2u) == KPNP_OK);
	TEST_CHECK(counts().rows_packed == 6u && counts().rows_copied == 2u);
	TEST_CHECK(tick(3u) == KPNP_OK);
	TEST_CHECK(counts().rows_packed == 6u && counts().rows_copied == 5u);
	TEST_CHECK(holds(1u, 1u) && holds(2u, 2u) && holds(3u, 3u));
	finish();
}

/* A level whose rows need a larger shadow row than the level before: the store is made again, and the shadow holds
   the new classes' rows, so they are copied. */
static void level_with_larger_rows(void)
{
	kpnp_tickstore_stats before;
	uint64_t x;

	server_shape(2u, false, 0u);
	world(4u);
	put(1u, 1u);
	put(2u, 2u);
	TEST_CHECK(tick(1u) == KPNP_OK && tick(2u) == KPNP_OK);
	TEST_CHECK(g.s->shadow != NULL && g.s->shadow_row == 8u && counts().rows_copied == 2u);
	level_shape(F_N, false);
	TEST_CHECK(tick(1u) == KPNP_OK);
	TEST_CHECK(g.s->shadow != NULL && g.s->shadow_row == sizeof(ent_row) && counts().rows_packed == 2u);
	TEST_CHECK(tick(2u) == KPNP_OK);
	TEST_CHECK(counts().rows_packed == 2u && counts().rows_copied == 2u);
	TEST_CHECK(class_in_newest(2u, &x) == ENT_CLASS && x == 1002u);
	level_shape(2u, false); /* and back to rows that fit: the store is kept, the shadow forgotten */
	TEST_CHECK(tick(1u) == KPNP_OK);
	before = counts();
	TEST_CHECK(tick(2u) == KPNP_OK);
	TEST_CHECK(counts().rows_packed == before.rows_packed && counts().rows_copied == before.rows_copied + 2u);
	finish();
}

/* ---- an entity whose row keeps changing rests ---- */

/* The rest of kpnp_server_tick.c: the changed ticks in a row that begin it, and its ticks. */
#define REST_CHANGES 3u
#define REST_TICKS 32u

/* The server's counts of rows compared with the shadow and of rows packed with no compare. */
static uint64_t compared(void)
{
	return g.s->shadow_compared;
}

static uint64_t skipped(void)
{
	return g.s->shadow_skipped;
}

/* Entity 1 changes at every tick, entity 3 until a tick inside its rest, entity 2 never. After REST_CHANGES changes
   in a row an entity rests: REST_TICKS ticks packed with no compare. The tick after keeps its bytes again (packed);
   from the next, entity 3, which stopped, is copied, and entity 1, which did not, rests again. */
static void changing_rows_rest(void)
{
	uint32_t t;

	server_shape(F_N, false, 0u);
	world(4u);
	put(1u, 1u);
	put(2u, 2u);
	put(3u, 3u);
	TEST_CHECK(tick(1u) == KPNP_OK);
	for (t = 2u; t <= 1u + REST_CHANGES + REST_TICKS; t++) {
		put(1u, 100u + t);
		put(3u, 200u + (t < 20u ? t : 20u));
		TEST_CHECK(tick(t) == KPNP_OK);
		if (t == 1u + REST_CHANGES) { /* the third change: packed, compared, and the rest begins */
			TEST_CHECK(counts().rows_packed == 3u + 2u * REST_CHANGES && counts().rows_copied == REST_CHANGES);
			TEST_CHECK(compared() == 3u + 3u * REST_CHANGES && skipped() == 0u);
		}
	}
	TEST_CHECK(skipped() == 2u * REST_TICKS && compared() == 3u + 3u * REST_CHANGES + REST_TICKS);
	TEST_CHECK(counts().rows_packed == 3u + 2u * (REST_CHANGES + REST_TICKS));
	TEST_CHECK(counts().rows_copied == REST_CHANGES + REST_TICKS);
	TEST_CHECK(holds(1u, 100u + t - 1u) && holds(2u, 2u) && holds(3u, 220u));
	put(1u, 100u + t);
	TEST_CHECK(tick(t) == KPNP_OK); /* the tick after the rest: 1 and 3 packed, their bytes kept */
	TEST_CHECK(counts().rows_packed == 5u + 2u * (REST_CHANGES + REST_TICKS));
	TEST_CHECK(compared() == 6u + 3u * REST_CHANGES + REST_TICKS);
	put(1u, 101u + t);
	TEST_CHECK(tick(t + 1u) == KPNP_OK); /* 1 changed again: it rests; 3 is copied */
	TEST_CHECK(counts().rows_packed == 6u + 2u * (REST_CHANGES + REST_TICKS));
	TEST_CHECK(counts().rows_copied == 3u + REST_CHANGES + REST_TICKS);
	put(1u, 102u + t);
	TEST_CHECK(tick(t + 2u) == KPNP_OK);
	TEST_CHECK(skipped() == 2u * REST_TICKS + 1u && counts().rows_copied == 5u + REST_CHANGES + REST_TICKS);
	TEST_CHECK(holds(1u, 102u + t) && holds(2u, 2u) && holds(3u, 220u));
	finish();
}

/* Rows that change on fewer ticks in a row than begin a rest are copied whenever they do not: an "event" given and
   cleared (two changes), and a row that changes at every other tick. */
static void short_changes_do_not_rest(void)
{
	uint32_t t;

	server_shape(F_N, false, 0u);
	world(3u);
	put(1u, 1u);
	put(2u, 2u);
	TEST_CHECK(tick(1u) == KPNP_OK);
	for (t = 2u; t <= 41u; t++) {
		g_row[1].event = t % 10u == 2u ? 7u : 0u; /* given at ticks 2, 12, 22, 32, cleared at the tick after */
		if (t % 2u == 0u) {
			put(2u, 100u + t);
		}
		TEST_CHECK(tick(t) == KPNP_OK);
	}
	TEST_CHECK(skipped() == 0u);
	TEST_CHECK_(counts().rows_packed == 2u + 8u + 20u && counts().rows_copied == 40u - 8u + 20u,
	            "packed %llu copied %llu", (unsigned long long)counts().rows_packed,
	            (unsigned long long)counts().rows_copied);
	finish();
}

/* The one pattern the rest does worse at than a shadow with no rest (kpnp_server_tick.c, "The rest"): three
   changes and 31 still ticks, over and over. Once the entity rests at a burst, its rest ends and its bytes are kept
   just before the next burst, which begins a rest again: in each 34 ticks it is packed at all 34, never copied, and
   compared at 2 (a shadow with no rest packs 3 and compares 34; no shadow packs 34). Entity 2, which never
   changes, is copied throughout. */
static void bursts_bound(void)
{
	const uint32_t period = 3u + 31u;
	kpnp_tickstore_stats before;
	uint64_t compared_before = 0u;
	uint64_t skipped_before = 0u;
	uint32_t serial = 1u;
	uint32_t t;

	memset(&before, 0, sizeof before);
	server_shape(F_N, false, 0u);
	world(3u);
	put(1u, serial);
	put(2u, 2u);
	for (t = 1u; t <= 37u + 3u * period; t++) {
		if (t > 1u && (t - 1u) % period < 3u) {
			put(1u, ++serial);
		}
		TEST_CHECK(tick(t) == KPNP_OK);
		if (t == 37u) { /* the third change of the second burst: the rest begins */
			before = counts();
			compared_before = compared();
			skipped_before = skipped();
		}
	}
	TEST_CHECK_(counts().rows_packed - before.rows_packed == 3u * period, "packed %llu",
	            (unsigned long long)(counts().rows_packed - before.rows_packed));
	TEST_CHECK(counts().rows_copied - before.rows_copied == 3u * period); /* entity 2 alone */
	TEST_CHECK_(compared() - compared_before == 3u * 2u + 3u * period && skipped() - skipped_before == 3u * 32u,
	            "compared %llu skipped %llu", (unsigned long long)(compared() - compared_before),
	            (unsigned long long)(skipped() - skipped_before));
	TEST_CHECK(holds(1u, serial) && holds(2u, 2u));
	finish();
}

/* ---- two servers, one with no room for the shadow ---- */

#define RUN_TICKS 160u
#define RUN_ENTITIES 40u
#define RUN_COUNT 48u
#define RUN_LEVEL_AT 90u
#define NO_SHADOW_BUDGET ((size_t)64u << 20) /* a configured budget leaves no room for a shadow */

typedef struct run_trace {
	kpnp_result result[RUN_TICKS];
	uint64_t digest[RUN_TICKS];
	uint64_t packed;
	uint64_t copied;
	uint64_t skipped;        /* rows packed with no compare because their entity rested */
	uint32_t copied_rested;  /* rows copied at the tick after an entity's rest ended (rest_ended) */
	uint32_t walk_refused;
	bool shadow;
} run_trace;

static uint32_t g_seed;
static uint8_t g_class_was[WORLD_MAX];

static uint32_t draw(uint32_t n)
{
	g_seed ^= g_seed << 13;
	g_seed ^= g_seed >> 17;
	g_seed ^= g_seed << 5;
	return g_seed % n;
}

static uint64_t mix(uint64_t h, uint64_t v)
{
	return (h ^ v) * 1099511628211u;
}

/* What the newest tick holds of the world: every entity's class, tick and packed bytes, and its newest "event". */
static uint64_t newest_digest(size_t count)
{
	uint64_t h = 14695981039346656037u;
	uint32_t e;

	for (e = 1u; e < count; e++) {
		kpnp_tickstore_ref ref;
		kpnp_tickstore_row row;
		uint64_t ev = 0u;
		kpnp_tick at = kpnp_tick_of(0u);
		size_t i;

		if (kpnp_tickstore_row_of(store(), kpnp_entity_of(e), &ref) == KPNP_OK &&
		    kpnp_tickstore_row_get(store(), ref, &row) == KPNP_OK) {
			h = mix(mix(mix(h, e), row.cls.v), row.tick.v);
			for (i = 0u; i < row.packed.n; i++) {
				h = mix(h, row.packed.p[i]);
			}
		}
		if (kpnp_tickstore_event(store(), kpnp_entity_of(e), &ev, &at) == KPNP_OK) {
			h = mix(mix(h, ev), at.v);
		}
	}
	return h;
}

/* One tick's changes to the world: moves, removals (of an entity above kept), returns with the bytes they had,
   class changes with the same bytes, events given and cleared. */
static void world_turn(uint32_t *serial, uint32_t kept)
{
	uint32_t e;

	for (e = 1u; e <= RUN_ENTITIES; e++) {
		uint32_t d = draw(100u);

		if (d < 55u) {
			continue;
		}
		if (d < 70u && g_cls[e].v != 0u) {
			uint32_t was = g_cls[e].v;
			uint32_t ev = g_row[e].event;

			put(e, ++*serial);
			g_cls[e] = kpnp_class_id_of(was);
			g_row[e].event = ev;
		} else if (d < 76u && g_cls[e].v != 0u && e > kept) {
			g_class_was[e] = (uint8_t)g_cls[e].v;
			g_cls[e] = kpnp_class_id_of(0u);
		} else if (d < 84u && g_cls[e].v == 0u) {
			g_cls[e] = kpnp_class_id_of(g_class_was[e] != 0u ? g_class_was[e] : ENT_CLASS);
		} else if (d < 90u && g_cls[e].v != 0u) {
			g_cls[e] = kpnp_class_id_of(g_cls[e].v == ENT_CLASS ? ENT_CLASS_B : ENT_CLASS);
		} else if (d < 95u) {
			g_row[e].event = 1u + draw(3u);
		} else {
			g_row[e].event = 0u;
		}
	}
}

/* The entities whose rest ended at the tick just walked: their bytes are kept again, one change short of a rest.
   The last tick of a rest leaves the rest's byte one change short with no class in the shadow (waiting[e] on
   entry), and the tick after keeps the bytes under the class (ended[e] on return); waiting[e] is made ready for the
   next tick. None when the server has no shadow. */
static void rest_ended(const kpnp_server *s, bool *waiting, bool *ended)
{
	uint32_t e;

	for (e = 1u; e < RUN_COUNT; e++) {
		bool short_one = s->shadow_rest != NULL && s->shadow_rest[e] == REST_CHANGES - 1u;

		ended[e] = short_one && waiting[e] && s->shadow_cls[e].v != 0u;
		waiting[e] = short_one && s->shadow_cls[e].v == 0u;
	}
}

/* Entities whose rest ended at the tick before (ended), whose rows are the same as at it, with no "event", and
   which the shadow now holds with the changes begun again: only a copy does that (a row that repeats an "event" or
   that the store refuses to copy keeps the count too, and those are left out; a tick refused forgets the shadow,
   and the caller counts only when both ticks were kept). */
static uint32_t copied_after_rest(const kpnp_server *s, const bool *ended, const ent_row *was_row,
                                  const kpnp_class_id *was_cls)
{
	uint32_t n = 0u;
	uint32_t e;

	for (e = 1u; e < RUN_COUNT && s->shadow_rest != NULL; e++) {
		bool same = memcmp(&was_row[e], &g_row[e], sizeof g_row[e]) == 0 && was_cls[e].v == g_cls[e].v;

		bool copied = s->shadow_rest[e] == 0u && s->shadow_cls[e].v != 0u;

		n += ended[e] && same && g_row[e].event == 0u && copied ? 1u : 0u;
	}
	return n;
}

/* How a seeded run goes: a walk refused every refuse_every ticks, and entities 1 to kept never removed (their rests
   are not cut short). */
typedef struct run_shape {
	uint32_t refuse_every;
	uint32_t kept;
} run_shape;

/* What a seeded run keeps between its ticks: the serial of the values put, the tick number, the rows as they were
   before the tick's changes, and the entities whose rest ends (rest_ended). */
typedef struct run_state {
	ent_row was_row[RUN_COUNT];
	kpnp_class_id was_cls[RUN_COUNT];
	bool waiting[RUN_COUNT];
	bool ended[RUN_COUNT];
	uint32_t serial;
	uint64_t now;
} run_state;

/* Tick i of a seeded run as shape says, into out. */
static void run_step(const run_shape *shape, uint32_t i, run_state *st, run_trace *out)
{
	kpnp_result r;
	bool refuse = i % shape->refuse_every == shape->refuse_every - 1u;
	bool again = i % 23u == 22u;
	bool level = i == RUN_LEVEL_AT;

	if (level) {
		level_shape(F_N, true);
		st->now = 0u;
	}
	memcpy(st->was_row, g_row, sizeof st->was_row);
	memcpy(st->was_cls, g_cls, sizeof st->was_cls);
	world_turn(&st->serial, shape->kept);
	g_w.count = i % 9u == 8u && !level && st->now != 0u ? 30u : RUN_COUNT;
	if (refuse) { /* the last entity fails the judge, so every row before it is walked */
		put(RUN_ENTITIES, ++st->serial);
		g_row[RUN_ENTITIES].xreal = f32_of(0x7F800000u);
	}
	r = tick(again ? st->now : ++st->now);
	if (r == KPNP_OK && !level && i > 0u && out->result[i - 1u] == KPNP_OK) {
		out->copied_rested += copied_after_rest(g.s, st->ended, st->was_row, st->was_cls);
	}
	rest_ended(g.s, st->waiting, st->ended);
	if (refuse) {
		put(RUN_ENTITIES, ++st->serial);
	}
	out->result[i] = r;
	out->walk_refused += r == KPNP_E_RANGE ? 1u : 0u;
	out->shadow = out->shadow || g.s->shadow != NULL;
	out->digest[i] = store() != NULL ? newest_digest(RUN_COUNT) : 0u;
}

/* The seeded run at a budget, as shape says: its tick results, what the store holds after each, the counts, whether
   there was a shadow and the copies of an entity at the tick after its rest ended. */
static void seeded_run(size_t budget, const run_shape *shape, run_trace *out)
{
	static run_state st;
	uint32_t e;
	uint32_t i;

	memset(out, 0, sizeof *out);
	memset(&st, 0, sizeof st);
	g_seed = 0x2468ACEu;
	server_shape(F_N, true, budget);
	world(RUN_COUNT);
	memset(g_class_was, 0, sizeof g_class_was);
	for (e = 1u; e <= RUN_ENTITIES; e++) {
		put(e, ++st.serial);
	}
	for (i = 0u; i < RUN_TICKS; i++) {
		run_step(shape, i, &st, out);
	}
	out->packed = counts().rows_packed;
	out->copied = counts().rows_copied;
	out->skipped = g.s->shadow_skipped;
	finish();
}

/* The ticks of two runs whose result or newest tick differ. */
static size_t runs_differ(const run_trace *a, const run_trace *b)
{
	size_t differ = 0u;
	size_t i;

	for (i = 0u; i < RUN_TICKS; i++) {
		differ += a->result[i] != b->result[i] || a->digest[i] != b->digest[i] ? 1u : 0u;
	}
	return differ;
}

/* What the newest tick of the store holds, after each tick of a seeded world (moves, removals, returns with the
   bytes they had, class changes with the same bytes, events, ticks refused before and after their rows, a count
   that varies, a level change): the same in a server with a shadow and in one without. */
static void servers_store_equal_ticks(void)
{
	static const run_shape shape = {31u, 0u};
	static run_trace a;
	static run_trace b;
	size_t i;
	size_t differ;
	size_t begin_refused = 0u;

	seeded_run(0u, &shape, &a);
	seeded_run(NO_SHADOW_BUDGET, &shape, &b);
	TEST_CHECK(a.shadow && !b.shadow);
	differ = runs_differ(&a, &b);
	for (i = 0u; i < RUN_TICKS; i++) {
		begin_refused += a.result[i] == KPNP_E_INVALID ? 1u : 0u;
	}
	TEST_CHECK_(differ == 0u, "%u of %u ticks differ", (unsigned)differ, (unsigned)RUN_TICKS);
	TEST_CHECK_(begin_refused >= 5u && a.walk_refused >= 4u, "%u ticks refused before their rows, %u after",
	            (unsigned)begin_refused, (unsigned)a.walk_refused);
	TEST_CHECK_(b.copied == 0u && a.copied > a.packed / 4u, "copied %llu packed %llu (no shadow: %llu, %llu)",
	            (unsigned long long)a.copied, (unsigned long long)a.packed, (unsigned long long)b.copied,
	            (unsigned long long)b.packed);
	TEST_CHECK(a.packed + a.copied == b.packed);
}

/* The seeded world with a walk refused only every 70 ticks, so that the shadow is kept for 69 ticks before the
   first refusal and 49 after the level change, and twenty entities never removed: rests begin and end (the tick
   after one keeps the entity's bytes again, and an entity that has stopped is copied at the next), and the server
   with a shadow stores the same ticks as the one without. */
static void servers_store_equal_ticks_after_rests(void)
{
	static const run_shape shape = {70u, 20u};
	static run_trace a;
	static run_trace b;
	size_t differ;

	seeded_run(0u, &shape, &a);
	seeded_run(NO_SHADOW_BUDGET, &shape, &b);
	TEST_CHECK(a.shadow && !b.shadow);
	differ = runs_differ(&a, &b);
	TEST_CHECK_(differ == 0u, "%u of %u ticks differ", (unsigned)differ, (unsigned)RUN_TICKS);
	TEST_CHECK(a.walk_refused == 2u && b.skipped == 0u);
	TEST_CHECK_(a.skipped > 0u && a.copied_rested > 0u, "packed with no compare %llu, copied after a rest %u",
	            (unsigned long long)a.skipped, (unsigned)a.copied_rested);
	TEST_CHECK(a.packed + a.copied == b.packed && b.copied == 0u);
}

#define SCATTER_TICKS 40u
#define SCATTER_MOVING 108u

/* The crowded world of rows_packed_equal_rows_changed with a different set of 108 entities changing at each tick,
   at a budget: what the newest tick holds after each of the 40 steady ticks, and the rows packed and copied in
   them. */
static void scattered_run(size_t budget, uint64_t digest[SCATTER_TICKS], uint64_t *packed, uint64_t *copied)
{
	kpnp_tickstore_stats before;
	uint32_t serial = 0u;
	uint32_t e;
	uint32_t t;

	server_shape(F_N, false, budget);
	world(301u);
	for (e = 1u; e <= 300u; e++) {
		put(e, ++serial);
	}
	TEST_CHECK(tick(1u) == KPNP_OK);
	before = counts();
	for (t = 2u; t <= 1u + SCATTER_TICKS; t++) {
		for (e = 0u; e < SCATTER_MOVING; e++) {
			put(1u + (t * 7u + e * 13u) % 300u, ++serial);
		}
		TEST_CHECK(tick(t) == KPNP_OK);
		digest[t - 2u] = newest_digest(301u);
	}
	*packed = counts().rows_packed - before.rows_packed;
	*copied = counts().rows_copied - before.rows_copied;
	finish();
}

/* Rows that change on scattered ticks: some change on three ticks in a row and rest, and are packed while they do,
   so the rows packed are at least the rows that changed; every present row is packed or copied, and the ticks are
   those of a server with no shadow. */
static void scattered_rows(void)
{
	static uint64_t with[SCATTER_TICKS];
	static uint64_t without[SCATTER_TICKS];
	uint64_t packed = 0u;
	uint64_t copied = 0u;
	uint64_t packed_none = 0u;
	uint64_t copied_none = 0u;

	scattered_run(0u, with, &packed, &copied);
	scattered_run(NO_SHADOW_BUDGET, without, &packed_none, &copied_none);
	TEST_CHECK(memcmp(with, without, sizeof with) == 0);
	TEST_CHECK_(packed >= SCATTER_TICKS * SCATTER_MOVING && packed + copied == SCATTER_TICKS * 300u,
	            "per tick: packed %.1f copied %.1f", (double)packed / SCATTER_TICKS, (double)copied / SCATTER_TICKS);
	TEST_CHECK(packed_none == SCATTER_TICKS * 300u && copied_none == 0u);
}

/* A crowded world of 300 entities over 40 steady ticks: the rows packed in a tick are the rows that changed, the
   rest are copied. Idle: six move at every tick; crowded: 108 do (90 moving, 18 animated). The same entities move
   at every tick, as the lab's movers do, so those that rest are those that change. A last pass moves a different
   set at each tick (scattered_rows). */
static void rows_packed_equal_rows_changed(void)
{
	static const uint32_t moving[2] = {6u, 108u};
	size_t pass;

	for (pass = 0u; pass < 2u; pass++) {
		kpnp_tickstore_stats before;
		kpnp_tickstore_stats after;
		uint32_t serial = 0u;
		uint32_t e;
		uint64_t t;

		server_shape(F_N, false, 0u);
		world(301u);
		for (e = 1u; e <= 300u; e++) {
			put(e, ++serial);
		}
		TEST_CHECK(tick(1u) == KPNP_OK);
		before = counts();
		TEST_CHECK(before.rows_packed == 300u && before.rows_copied == 0u);
		for (t = 2u; t <= 41u; t++) {
			for (e = 0u; e < moving[pass]; e++) {
				put(1u + (e * 37u) % 300u, ++serial);
			}
			TEST_CHECK(tick(t) == KPNP_OK);
		}
		after = counts();
		TEST_CHECK_(after.rows_packed - before.rows_packed == 40u * moving[pass] &&
		            after.rows_copied == 40u * (300u - moving[pass]),
		            "per tick: packed %.1f copied %.1f", (double)(after.rows_packed - before.rows_packed) / 40.0,
		            (double)after.rows_copied / 40.0);
		finish();
	}
	scattered_rows();
}

/* A late class declared with the first fields of ent_row (F_N: all). */
static kpnp_result class_late(kpnp_server *s, size_t fields)
{
	kpnp_class_desc c;

	memset(&c, 0, sizeof c);
	c.size = (uint32_t)sizeof c;
	c.id = kpnp_class_id_of(ENT_CLASS_B);
	c.kind = KPNP_KIND_ENTITY;
	c.name = "kp.entity2";
	c.row_size = sizeof(ent_row);
	c.fields = g_fd;
	c.field_count = fields;
	return kpnp_server_classes(s, &c, 1u);
}

/* The "xval" of the newest tick's row of entity e, which must be of class cls. */
static bool row_xval_is(uint32_t e, uint32_t cls, uint64_t xval)
{
	const kpnp_srv_class *k = kpnp_srv_class_of(g.s, kpnp_class_id_of(cls));
	kpnp_tickstore_ref ref;
	kpnp_tickstore_row row;
	kpnp_wval wv[F_N];

	return k != NULL && kpnp_tickstore_row_of(store(), kpnp_entity_of(e), &ref) == KPNP_OK &&
	       kpnp_tickstore_row_get(store(), ref, &row) == KPNP_OK && row.cls.v == cls &&
	       kpnp_rowpack_unpack(k->cls, row.packed, wv) == KPNP_OK && wv[F_XVAL].v == xval;
}

/* A class declared after the first tick whose members are larger than the shadow's row is judged and packed every
   tick, beside entities of the class that fits, which are copied; an entity that changes between the two classes
   is packed each time, and no entity's bytes are read from another's. */
static void class_larger_than_the_shadow_row(void)
{
	uint32_t e;

	server_shape(2u, false, 0u); /* "xval" and "xreal": a shadow row of 8 bytes */
	world(8u);
	for (e = 1u; e <= 6u; e++) {
		put(e, e);
	}
	TEST_CHECK(tick(1u) == KPNP_OK);
	TEST_CHECK(g.s->shadow != NULL && g.s->shadow_row == 8u && counts().rows_packed == 6u);
	TEST_ASSERT(class_late(g.s, F_N) == KPNP_OK); /* 24 bytes of members, after the store was made */
	for (e = 4u; e <= 6u; e++) {
		g_cls[e] = kpnp_class_id_of(ENT_CLASS_B);
	}
	for (e = 2u; e <= 4u; e++) {
		uint64_t t = e; /* ticks 2, 3 and 4: entity 1 alternates, the others hold still */

		g_cls[1] = kpnp_class_id_of(t % 2u == 0u ? ENT_CLASS_B : ENT_CLASS);
		TEST_CHECK(tick(t) == KPNP_OK);
	}
	TEST_CHECK(counts().rows_copied == 6u && counts().rows_packed == 18u);
	TEST_CHECK(g.s->shadow_row == 8u);
	TEST_CHECK(row_xval_is(1u, ENT_CLASS_B, 1001u));
	TEST_CHECK(row_xval_is(2u, ENT_CLASS, 1002u) && row_xval_is(3u, ENT_CLASS, 1003u));
	TEST_CHECK(row_xval_is(4u, ENT_CLASS_B, 1004u) && row_xval_is(5u, ENT_CLASS_B, 1005u) &&
	           row_xval_is(6u, ENT_CLASS_B, 1006u));
	finish();
}

/* The shadow has room only under the library's default budget, and is then outside the store's share: a server
   with a shadow and one with the same share configured (no shadow) hold the same pages, and a configured budget
   that the store reaches keeps no shadow. */
static void run_pages(size_t budget, kpnp_tickstore_stats *out, size_t *held, bool *shadow)
{
	uint32_t serial = 0u;
	uint32_t e;
	uint64_t t;

	server_shape(F_N, false, budget);
	world(301u);
	for (e = 1u; e <= 300u; e++) {
		put(e, ++serial);
	}
	for (t = 1u; t <= 40u; t++) {
		for (e = 0u; e < 108u; e++) {
			put(1u + (uint32_t)((t * 7u + e * 13u) % 300u), ++serial);
		}
		TEST_CHECK(tick(t) == KPNP_OK);
	}
	*out = counts();
	*shadow = g.s->shadow != NULL;
	*held = kpnp_arena_held(&g.s->tick_arena);
	finish();
}

static void shadow_is_outside_the_stores_share(void)
{
	kpnp_tickstore_stats a;
	kpnp_tickstore_stats b;
	size_t held_a;
	size_t held_b;
	bool shadow_a;
	bool shadow_b;
	size_t same_share = kpnp_tickstore_default_budget(1u, 2048u) + PRESENCE_EXTRA(1u) + 2u * KPNP_SRV_LEVEL_BLOCK;

	run_pages(0u, &a, &held_a, &shadow_a);
	run_pages(same_share, &b, &held_b, &shadow_b);
	TEST_CHECK(shadow_a && !shadow_b);
	TEST_CHECK(a.pages == b.pages && a.page_bytes == b.page_bytes && a.fixed_bytes == b.fixed_bytes);
	TEST_CHECK(held_a == held_b); /* the store's arena holds the same */
	TEST_CHECK(a.evictions == b.evictions && a.ticks_peak == b.ticks_peak);
	TEST_CHECK(a.rows_packed + a.rows_copied == b.rows_packed);
}

/* With a stated capacity a count below it is a tick whose rows from the count on are absent, as rows of class 0 are
   (in the newest tick and in a snapshot against a base that held them), and a count of 0 is a tick with no
   entities. */
static void count_below_capacity(void)
{
	kpnp_snapenc_out out;

	sh_config(&g, 1u);
	g.level.entity_capacity = 6u;
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(classes(g.s) == KPNP_OK);
	world(6u);
	put(1u, 1u);
	put(2u, 2u);
	put(3u, 3u);
	put(5u, 5u);
	TEST_CHECK(tick(1u) == KPNP_OK && holds(3u, 3u) && holds(5u, 5u));
	TEST_CHECK(kpnp_srv_tick_client(g.s, &g.s->slot[0], 8u) == KPNP_OK);
	TEST_CHECK(snapshot(1u, 0u, &out) == KPNP_OK && out.records == 3u);
	world(3u); /* entities 3 and 5 are past the count */
	put(1u, 1u);
	put(2u, 2u);
	TEST_CHECK(tick(2u) == KPNP_OK && newest() == 2u && holds(1u, 1u) && holds(2u, 2u));
	TEST_CHECK(absent(3u) && absent(5u));
	TEST_CHECK(snapshot(2u, 1u, &out) == KPNP_OK && out.base.v == 1u && out.records == 1u); /* entity 3 removed */
	world(0u);
	TEST_CHECK(tick(3u) == KPNP_OK && newest() == 3u && absent(1u) && absent(2u));
	TEST_CHECK(snapshot(3u, 2u, &out) == KPNP_OK && out.records == 2u); /* entities 1 and 2 removed */
	world(1u);
	TEST_CHECK(tick(4u) == KPNP_OK && absent(1u));
	finish();
}

/* A tight-count run: TIGHT_TICKS ticks of a world whose highest present entity moves (TIGHT_HIGH), so that it
   leaves and returns; entities 1 to it present but entity 4 at odd ticks, the values of even ones moving. Each tick
   is given with count rows (0: the highest present entity plus one) of an array of cap, in a level that states
   cap; two clients see entities 1 to TIGHT_SEEN, client 0 on the snapshot before, client 1 on the one two back.
   What each tick's newest holds, each client's snapshot bytes, and the store's counts are kept for the compare. */
#define TIGHT_TICKS 8u
#define TIGHT_SEEN 8u
#define TIGHT_BYTES 2048u
static const uint32_t TIGHT_HIGH[TIGHT_TICKS] = {8u, 5u, 8u, 3u, 6u, 8u, 2u, 7u};

typedef struct tight_trace {
	uint64_t digest[TIGHT_TICKS];
	uint8_t bytes[TIGHT_TICKS][2][TIGHT_BYTES];
	size_t len[TIGHT_TICKS][2];
	uint64_t copied;
	uint64_t packed;
} tight_trace;

static tight_trace g_tight[2];
static kpnp_entity g_tight_seen[TIGHT_SEEN];

/* Client i's snapshot number of the newest tick against acked (0: none), entities 1 to TIGHT_SEEN visible, made
   by the server's encoder in its store. */
static kpnp_result tight_snapshot(size_t i, uint64_t number, uint64_t acked, kpnp_snapenc_out *out)
{
	kpnp_snapenc_in in;
	uint32_t e;

	memset(&g_ctx, 0, sizeof g_ctx);
	g_ctx.size = (uint32_t)sizeof g_ctx;
	g_ctx.max_entities = 65536u;
	g_ctx.user = g.s;
	g_ctx.class_of = srv_class_of;
	for (e = 0u; e < TIGHT_SEEN; e++) {
		g_tight_seen[e] = kpnp_entity_of(e + 1u);
	}
	memset(&in, 0, sizeof in);
	in.client = i;
	in.level = kpnp_level_serial_of(1u);
	in.number = kpnp_snap_num_of(number);
	in.acked = kpnp_snap_num_of(acked);
	in.history = 8u;
	in.max_parts = 4u;
	in.player.cls = srv_class_of(g.s, kpnp_class_id_of(1u));
	in.player.row = g_player;
	in.visible = g_tight_seen;
	in.visible_count = TIGHT_SEEN;
	in.ctx = &g_ctx;
	in.send.credit = in.send.room = UINT64_C(1) << 30;
	in.send.direct_max = 1200u;
	in.out = kpnp_mspan_of(g_parts, sizeof g_parts);
	return kpnp_snapenc_make(g.s->enc, store(), &in, out);
}

static void tight_run(size_t cap, size_t count, tight_trace *tr)
{
	kpnp_snapenc_out out;
	uint32_t t;
	uint32_t e;
	size_t i;

	sh_config(&g, 2u);
	g.level.entity_capacity = cap;
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(classes(g.s) == KPNP_OK);
	for (t = 1u; t <= TIGHT_TICKS; t++) {
		uint32_t high = TIGHT_HIGH[t - 1u];

		world(count != 0u ? count : high + 1u);
		for (e = 1u; e <= high; e++) {
			if (!(e == 4u && t % 2u == 1u)) {
				put(e, e + (e % 2u == 0u ? 10u * t : 0u));
			}
		}
		TEST_CHECK(tick(t) == KPNP_OK);
		for (i = 0u; t == 1u && i < 2u; i++) {
			TEST_CHECK(kpnp_srv_tick_client(g.s, &g.s->slot[i], 8u) == KPNP_OK);
		}
		tr->digest[t - 1u] = newest_digest(cap);
		for (i = 0u; i < 2u; i++) {
			uint64_t back = i + 1u;
			size_t *len = &tr->len[t - 1u][i];

			TEST_CHECK(tight_snapshot(i, t, t > back ? t - back : 0u, &out) == KPNP_OK && out.parts >= 1u);
			*len = out.parts >= 1u ? out.part_end[out.parts - 1u] : 0u;
			TEST_ASSERT(*len <= TIGHT_BYTES);
			memcpy(tr->bytes[t - 1u][i], g_parts, *len);
		}
	}
	tr->copied = counts().rows_copied;
	tr->packed = counts().rows_packed;
	finish();
}

/* The same world given with a tight count (the highest present entity plus one, so entities leave the count and
   come back) and with the full one, in a level that states its capacity, is stored as the same rows, gives each
   client, on bases one and two back, the same snapshot bytes, and copies and packs the same rows: rows from the
   count on are absent, as rows of class 0 are. */
static void tight_count_equals_full_count(void)
{
	const tight_trace *a = &g_tight[0];
	const tight_trace *b = &g_tight[1];
	uint32_t t;
	size_t i;

	tight_run(64u, 0u, &g_tight[0]);
	tight_run(64u, 64u, &g_tight[1]);
	for (t = 0u; t < TIGHT_TICKS; t++) {
		TEST_CHECK_(a->digest[t] == b->digest[t], "tick %u: the newest rows", (unsigned)t + 1u);
		for (i = 0u; i < 2u; i++) {
			TEST_CHECK_(a->len[t][i] == b->len[t][i] && a->len[t][i] > 0u &&
			                    memcmp(a->bytes[t][i], b->bytes[t][i], a->len[t][i]) == 0,
			            "tick %u, client %u: the snapshot's bytes", (unsigned)t + 1u, (unsigned)i);
		}
	}
	TEST_CHECK_(a->copied == b->copied && a->packed == b->packed, "copied %llu and %llu, packed %llu and %llu",
	            (unsigned long long)a->copied, (unsigned long long)b->copied, (unsigned long long)a->packed,
	            (unsigned long long)b->packed);
}

/* An entity past this tick's count is forgotten by the shadow as a row of class 0 is: when its row comes back with
   the bytes it had, it is judged and packed, never copied (its neighbours, which stayed, are copied). */
static void row_past_the_count_is_forgotten(void)
{
	kpnp_tickstore_stats before;
	uint32_t e;

	sh_config(&g, 1u);
	g.level.entity_capacity = 8u;
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(classes(g.s) == KPNP_OK);
	world(8u);
	for (e = 1u; e <= 7u; e++) {
		put(e, e);
	}
	TEST_CHECK(tick(1u) == KPNP_OK);
	TEST_CHECK(g.s->shadow != NULL && g.s->ts_walked == 8u);
	world(4u);
	for (e = 1u; e <= 3u; e++) {
		put(e, e);
	}
	before = counts();
	TEST_CHECK(tick(2u) == KPNP_OK && g.s->ts_walked == 4u);
	TEST_CHECK(counts().rows_copied == before.rows_copied + 3u && absent(4u) && absent(7u));
	world(8u); /* entities 4 to 7 come back with the bytes they had */
	for (e = 1u; e <= 7u; e++) {
		put(e, e);
	}
	before = counts();
	TEST_CHECK(tick(3u) == KPNP_OK);
	TEST_CHECK(counts().rows_copied == before.rows_copied + 3u && counts().rows_packed == before.rows_packed + 4u);
	for (e = 1u; e <= 7u; e++) {
		TEST_CHECK(holds(e, e));
	}
	before = counts();
	TEST_CHECK(tick(4u) == KPNP_OK && counts().rows_copied == before.rows_copied + 7u); /* all copied again */
	finish();
}

/* Entities 1 to n present with the values e gives, in a world of count rows. */
static void present_to(size_t count, uint32_t n)
{
	uint32_t e;

	world(count);
	for (e = 1u; e <= n; e++) {
		put(e, e);
	}
}

/* The count the shadow last walked: 0 after a tick whose walk is refused, so no row is copied at the next; with no
   stated capacity a count that falls short of the first clears the shadow past it too; and a new level's store,
   reset at its first tick, starts with nothing to copy. */
static void walked_count_forgotten(void)
{
	kpnp_tickstore_stats before;

	server_with_classes(1u); /* no stated capacity: the first tick fixes it at 8 */
	present_to(8u, 7u);
	TEST_CHECK(tick(1u) == KPNP_OK && g.s->ts_walked == 8u);
	present_to(4u, 3u);
	before = counts();
	TEST_CHECK(tick(2u) == KPNP_OK && g.s->ts_walked == 4u && absent(4u) && absent(7u));
	TEST_CHECK(counts().rows_copied == before.rows_copied + 3u);
	present_to(8u, 7u);
	before = counts();
	TEST_CHECK(tick(3u) == KPNP_OK && g.s->ts_walked == 8u);
	TEST_CHECK(counts().rows_copied == before.rows_copied + 3u && counts().rows_packed == before.rows_packed + 4u);
	present_to(8u, 7u);
	g_row[7].xreal = f32_of(0x7F800000u); /* the judge refuses the last row: the walk fails */
	TEST_CHECK(tick(4u) == KPNP_E_RANGE && g.s->ts_walked == 0u);
	present_to(8u, 7u);
	before = counts();
	TEST_CHECK(tick(4u) == KPNP_OK && g.s->ts_walked == 8u);
	TEST_CHECK(counts().rows_copied == before.rows_copied && counts().rows_packed == before.rows_packed + 7u);
	before = counts(); /* the store is reset, not made again, at the new level's first tick: its counts run on */
	next_level();
	present_to(8u, 7u);
	TEST_CHECK(tick(1u) == KPNP_OK && g.s->ts_walked == 8u);
	TEST_CHECK(counts().rows_copied == before.rows_copied && counts().rows_packed == before.rows_packed + 7u);
	finish();
}

/* One snapshot of the newest tick for the client in slot 0 (its player row is class 1 with no fields). */
static kpnp_result snapshot_of_newest(uint64_t n, uint32_t count)
{
	kpnp_tickstore *ts = store();
	const kpnp_srv_class *pk = kpnp_srv_class_of(g.s, kpnp_class_id_of(1u));
	kpnp_wval pw[KPNP_CLASS_MAX_FIELDS];
	kpnp_tickstore_wire player;
	kpnp_result r;
	uint32_t e;

	memset(pw, 0, sizeof pw);
	player.cls = pk->cls;
	player.row = pw;
	r = kpnp_tickstore_snap_begin(ts, 0u, kpnp_snap_num_of(n), player, count);
	for (e = 1u; e <= count && r == KPNP_OK; e++) {
		kpnp_tickstore_ref ref;

		if (kpnp_tickstore_row_of(ts, kpnp_entity_of(e), &ref) == KPNP_OK) {
			r = kpnp_tickstore_snap_add(ts, kpnp_entity_of(e), ref);
		}
	}
	TEST_CHECK(kpnp_tickstore_snap_end(ts, r == KPNP_OK) == KPNP_OK);
	return r;
}

/* A configured budget that the store reaches: it evicts, holds within the budget, and has no shadow to take
   pages from it. */
static void configured_budget_at_its_ceiling(void)
{
	uint64_t t;
	uint32_t e;

	server_shape(F_N, false, (size_t)1u << 20);
	world(1001u);
	for (e = 1u; e <= 1000u; e++) {
		put(e, e);
	}
	TEST_CHECK(tick(1u) == KPNP_OK);
	TEST_CHECK(kpnp_srv_tick_client(g.s, &g.s->slot[0], 32u) == KPNP_OK);
	for (t = 1u; t <= 100u; t++) {
		for (e = 1u; e <= 1000u; e++) {
			put(e, (uint32_t)(t * 1000u + e));
		}
		TEST_CHECK(tick(t + 1u) == KPNP_OK);
		TEST_CHECK(snapshot_of_newest(t, 1000u) == KPNP_OK);
	}
	TEST_CHECK(g.s->shadow == NULL && counts().rows_copied == 0u);
	TEST_CHECK(counts().evictions > 0u);
	TEST_CHECK(kpnp_arena_held(&g.s->tick_arena) <= (size_t)1u << 20);
	TEST_MSG("evictions %llu", (unsigned long long)counts().evictions);
	finish();
}

/* A store made without a shadow (the rows of its level were too large for the room) is made again for a level
   whose rows leave room for one. */
static void store_gains_a_shadow_when_remade(void)
{
	uint32_t len = BIG_ROOM;
	size_t i;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(classes_with(g.s, sizeof g_big[0], BIG_ROOM) == KPNP_OK);
	memset(g_big, 0x5A, sizeof g_big);
	world(4u);
	g_w.base = g_big;
	g_w.stride = sizeof g_big[0];
	for (i = 1u; i < 4u; i++) {
		g_cls[i] = kpnp_class_id_of(ENT_CLASS);
		memset(g_big[i], 0, offsetof(ent_row, len));
		memcpy(g_big[i] + offsetof(ent_row, len), &len, sizeof len);
	}
	TEST_CHECK(tick(1u) == KPNP_OK);
	TEST_CHECK(g.s->shadow == NULL);
	next_level();
	world(4u);
	put(1u, 1u);
	put(2u, 2u);
	TEST_CHECK(tick(1u) == KPNP_OK);
	TEST_CHECK(g.s->shadow != NULL && tick(2u) == KPNP_OK && counts().rows_copied == 2u);
	finish();
}

/* The allocator fails at each of its calls in turn over two levels of ticks: every failure is KPNP_E_NOMEM and
   leaves nothing allocated. */
static kpnp_result scenario(void *ctx, const kpnp_allocator *a, const kpnp_random *r)
{
	static sh h;
	kpnp_result res;
	bool noshadow = false;

	(void)ctx;
	sh_config(&h, 1u);
	h.cfg.alloc = a;
	h.cfg.random = r;
	res = kpnp_server_create(&h.cfg, &h.s);
	if (res != KPNP_OK) {
		return res;
	}
	res = sh_level(&h, KPNP_LEVEL_OPEN);
	if (res == KPNP_OK) {
		res = classes(h.s);
	}
	world(40u);
	put(1u, 1u);
	put(30u, 2u);
	if (res == KPNP_OK) {
		res = kpnp_server_tick(h.s, kpnp_tick_of(1u), &g_w);
	}
	noshadow = noshadow || (res == KPNP_OK && h.s->shadow == NULL);
	if (res == KPNP_OK) {
		res = kpnp_server_tick(h.s, kpnp_tick_of(2u), &g_w);
	}
	if (res == KPNP_OK) {
		res = sh_level(&h, KPNP_LEVEL_OPEN);
	}
	if (res == KPNP_OK) {
		res = classes(h.s);
	}
	if (res == KPNP_OK) {
		res = kpnp_server_tick(h.s, kpnp_tick_of(1u), &g_w);
	}
	noshadow = noshadow || (res == KPNP_OK && h.s->shadow == NULL);
	kpnp_server_destroy(h.s);
	/* the shadow is optional memory: a failed allocation for it gives a server that works without one, and the sweep
	   counts that as the refusal it injected */
	return res == KPNP_OK && noshadow ? KPNP_E_NOMEM : res;
}

static bool expect_nomem(void *ctx, size_t failed_call, kpnp_result result)
{
	(void)ctx;
	return failed_call == 0u ? result == KPNP_OK : result == KPNP_E_NOMEM;
}

static kpnp_test_alloc g_sweep;

static void sweep_alloc_ticks(void)
{
	kpnp_test_sweep_case k;
	kpnp_test_sweep_result res;

	memset(&k, 0, sizeof k);
	k.run = scenario;
	k.expect = expect_nomem;
	k.seed = 5u;
	k.limit = 200u;
	kpnp_test_sweep_alloc(&g_sweep, &k, &res);
	TEST_CHECK(res.check.failed == 0u && res.injected >= 3u && res.calls_to_finish >= 3u);
	TEST_MSG("%s (runs %llu)", res.check.first, (unsigned long long)res.runs);
}


TEST_LIST = {
	{"stores_present_rows", stores_present_rows},
	{"tick_numbers", tick_numbers},
	{"refused_tick_keeps_newest", refused_tick_keeps_newest},
	{"no_level_is_state", no_level_is_state},
	{"count_fixed_by_first_tick", count_fixed_by_first_tick},
	{"count_stated_by_level", count_stated_by_level},
	{"count_below_capacity", count_below_capacity},
	{"capacity_sizes_the_store", capacity_sizes_the_store},
	{"tight_count_equals_full_count", tight_count_equals_full_count},
	{"row_past_the_count_is_forgotten", row_past_the_count_is_forgotten},
	{"walked_count_forgotten", walked_count_forgotten},
	{"entities_from_the_world", entities_from_the_world},
	{"page_from_the_classes", page_from_the_classes},
	{"budget_shared_with_level_blocks", budget_shared_with_level_blocks},
	{"budget_too_small", budget_too_small},
	{"client_history_begins", client_history_begins},
	{"encoder_beside_the_store", encoder_beside_the_store},
	{"hold_back_memory_at_the_default", hold_back_memory_at_the_default},
	{"hold_back_memory_left_out", hold_back_memory_left_out},
	{"least_budget_without_hold_back_memory", least_budget_without_hold_back_memory},
	{"hold_back_memory_whole_or_none", hold_back_memory_whole_or_none},
	{"hold_back_memory_one_byte_either_side", hold_back_memory_one_byte_either_side},
	{"copies_unchanged_rows_only", copies_unchanged_rows_only},
	{"class_change_with_the_same_bytes", class_change_with_the_same_bytes},
	{"rows_past_a_smaller_count", rows_past_a_smaller_count},
	{"repeated_event_is_recorded_each_tick", repeated_event_is_recorded_each_tick},
	{"refused_before_rows_keeps_the_shadow", refused_before_rows_keeps_the_shadow},
	{"refused_after_rows_forgets_the_shadow", refused_after_rows_forgets_the_shadow},
	{"level_with_larger_rows", level_with_larger_rows},
	{"changing_rows_rest", changing_rows_rest},
	{"short_changes_do_not_rest", short_changes_do_not_rest},
	{"bursts_bound", bursts_bound},
	{"rows_packed_equal_rows_changed", rows_packed_equal_rows_changed},
	{"class_larger_than_the_shadow_row", class_larger_than_the_shadow_row},
	{"shadow_is_outside_the_stores_share", shadow_is_outside_the_stores_share},
	{"configured_budget_at_its_ceiling", configured_budget_at_its_ceiling},
	{"store_gains_a_shadow_when_remade", store_gains_a_shadow_when_remade},
	{"servers_store_equal_ticks", servers_store_equal_ticks},
	{"servers_store_equal_ticks_after_rests", servers_store_equal_ticks_after_rests},
	{"sweep_alloc_ticks", sweep_alloc_ticks},
	{NULL, NULL}
};
