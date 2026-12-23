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

/* The least classes, and the entity class over rows of row_size bytes whose "xbytes" holds at most room bytes. */
static kpnp_result classes_with(kpnp_server *s, size_t row_size, size_t room)
{
	kpnp_class_desc c[3];

	field(F_XVAL, "xval", 0u, 0u, KPNP_CT_U32, offsetof(ent_row, xval));
	field(F_XREAL, "xreal", 1u, 0u, KPNP_CT_F32, offsetof(ent_row, xreal));
	field(F_EVENT, "event", 0u, 0u, KPNP_CT_U32, offsetof(ent_row, event));
	field(F_XBYTES, "xbytes", 2u, room, KPNP_CT_BYTES, offsetof(ent_row, len));
	g_fb[F_XBYTES].capacity = room;
	memset(c, 0, sizeof c);
	c[0].size = c[1].size = c[2].size = (uint32_t)sizeof c[0];
	c[0].id = kpnp_class_id_of(1u);
	c[0].kind = KPNP_KIND_PLAYER;
	c[0].name = "kp.player";
	c[1].id = kpnp_class_id_of(2u);
	c[1].kind = KPNP_KIND_INPUT;
	c[1].name = "kp.input";
	c[2].id = kpnp_class_id_of(ENT_CLASS);
	c[2].kind = KPNP_KIND_ENTITY;
	c[2].name = "kp.entity";
	c[2].row_size = row_size;
	c[2].fields = g_fd;
	c[2].field_count = F_N;
	return kpnp_server_classes(s, c, 3u);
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
	TEST_MSG("page %llu", (unsigned long long)g.s->ts_page);
	finish();
}

/* ---- memory ---- */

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
	g.cfg.tick_store_budget = 524288u; /* the store's share holds the snapshot encoder and part buffer too */
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(classes(g.s) == KPNP_OK);
	TEST_CHECK(g.s->block_budget == 65536u);
	world(40u);
	put(1u, 1u);
	put(39u, 2u);
	TEST_CHECK(tick(1u) == KPNP_OK);
	TEST_CHECK(kpnp_arena_held(&g.s->tick_arena) <= 524288u - 4u * 65536u);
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

/* A tick_store_budget whose store share cannot take the memory of hold-back (16 connections sharing 1,000,000
   bytes: the store's share is about half, an eighth of which is less than the encoder with its work array): no
   work entry and no block, and snapshots, with a base too, are still made. */
static void hold_back_memory_left_out(void)
{
	kpnp_snapenc_out out;

	sh_config(&g, 16u);
	g.cfg.tick_store_budget = 1000000u;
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

/* The allocator fails at each of its calls in turn over two levels of ticks: every failure is KPNP_E_NOMEM and
   leaves nothing allocated. */
static kpnp_result scenario(void *ctx, const kpnp_allocator *a, const kpnp_random *r)
{
	static sh h;
	kpnp_result res;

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
	kpnp_server_destroy(h.s);
	return res;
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
	{"sweep_alloc_ticks", sweep_alloc_ticks},
	{NULL, NULL}
};
