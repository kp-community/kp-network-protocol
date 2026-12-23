/* SPDX-License-Identifier: GPL-2.0-or-later */
/* perf.client_pool: one client's snapshot decoder (sm/kpnp_snapdec.h) fed the SNAP parts the encoder makes for it
   (kpnp_test_snapenc.h), each snapshot against the newest the decoder holds, at a history of 32 and at most 32 parts.

   The decoder's pool budget is derived as a client endpoint derives it: the level arena's budget for the client's
   limits (kpnp_endpump_level_budget, the library default), less what the level arena holds when the level's first
   SNAP comes, taken here as the classic classes compiled (measured), the most the tables may take (max_table_bytes
   + max_manifest) and the decoder's fixed part, and then less the reserve for later declarations
   (kpnp_session_snap_rx_budget). The decoder's arena has the level arena's budget.

   A long level: 3000 ticks of the classic world (RFC 14.3, 600 present, 200 visible, entities born and removed);
   the bytes the arena holds, the rows and blocks live are printed every 300 ticks. Gates: the most the arena holds
   over ticks 2700 to 3000 is at most 1.25 times the most over ticks 300 to 600 (the history full); every snapshot
   is complete, none dropped for room (KPNP_DIAG_SNAP_NO_ROOM); and every 300 ticks the decoder holds each snapshot
   that 8.3 makes it keep (those numbered at most "history" below the newest SNAP taken). 8192 entity numbers, 8191
   present and every row changed a tick, 200 and then 2000 visible: every snapshot is complete, none dropped for
   room, and each snapshot 8.3 keeps is held. */

#include <stdio.h>
#include <string.h>

#include "acutest.h"
#include "conn/kpnp_session_snap_rx.h"
#include "endpoint/kpnp_endpump.h"
#include "kpnp/diag.h"
#include "kpnp_alloc_source.h"
#include "kpnp_test_alloc.h"
#include "kpnp_test_arena.h"
#include "kpnp_test_result.h"
#include "kpnp_test_snapenc.h"
#include "sm/kpnp_snapdec.h"

#define HISTORY 32u
#define MAX_PARTS 32u
#define DIRECT_MAX 1183u /* the body of a SNAP part at an mtu of 1200 */
#define BUDGET ((size_t)64 << 20)
#define LONG_TICKS 3000u
#define WATCHES 10u      /* the figures are printed this many times a run */
#define PRESENT 600u
#define VISIBLE 200u
#define WIDE 8192u
#define WIDE_PRESENT (WIDE - 1u)
#define WIDE_TICKS 100u
#define WIDE_MOST 2000u
#define SCHEMA_BLOCK 524288u

/* A run: the fixture, the decoder in its arena, and what it did. */
typedef struct pool_run {
	kts *t;
	kpnp_snapdec *d;
	uint64_t made;
	uint64_t complete;
	uint64_t no_room;
	uint64_t refused;   /* parts the decoder did not take with KPNP_OK */
	uint64_t not_kept;  /* snapshots 8.3 keeps that the decoder did not hold, at the watches */
	size_t early;       /* the most the arena held over the second tenth of the ticks */
	size_t late;        /* and over the last tenth */
	bool arena_on;      /* the decoder's arena is made */
} pool_run;

static kpnp_test_alloc g_alloc;
static kpnp_alloc_source g_src;
static kpnp_arena g_arena;
static uint8_t g_schema[SCHEMA_BLOCK];
static kpnp_entity g_visible[WIDE_MOST];

/* The limits the tests' clients state. */
static kpnp_limits client_limits(uint32_t max_entities)
{
	kpnp_limits l;

	memset(&l, 0, sizeof l);
	l.size = (uint32_t)sizeof l;
	l.mtu = 1200u;
	l.rate = kpnp_rate_of(1000000u);
	l.window = 65536u;
	l.max_message = 65536u;
	l.max_table_bytes = 65536u;
	l.max_manifest = 4096u;
	l.max_entities = max_entities;
	l.max_classes = 256u;
	l.max_tables = 64u;
	l.max_table_entries = 65536u;
	l.history = HISTORY;
	l.max_parts = MAX_PARTS;
	return l;
}

/* The bytes the classic classes take compiled, measured in an arena of their own. */
static size_t classic_schema_bytes(kts *t)
{
	kpnp_arena_config cfg = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_schema, sizeof g_schema), NULL);
	kpnp_arena a;
	size_t used;
	size_t k;

	kpnp_test_arena_start(&a);
	CHECK_R(kpnp_arena_init(&a, &cfg), KPNP_OK);
	for (k = 0u; k < KC_CLASSES; k++) {
		const kpnp_class *c = NULL;

		CHECK_R(kpnp_class_compile(&t->profile.def[k], &t->profile.env, &a, &c), KPNP_OK);
	}
	used = kpnp_arena_used(&a);
	kpnp_arena_release(&a);
	return used;
}

/* The decoder of a client of these limits in an arena of the level arena's budget, its pool budget derived as the
   header comment says. */
static bool pool_open(pool_run *r, const kpnp_limits *l)
{
	size_t level = kpnp_endpump_level_budget(l, l->max_classes, 0u);
	size_t schema = classic_schema_bytes(r->t);
	size_t held = schema + (size_t)(l->max_table_bytes + l->max_manifest) + kpnp_snapdec_fixed_need(HISTORY);
	kpnp_arena_config ac;
	kpnp_snapdec_config dc;

	kpnp_test_alloc_init(&g_alloc, 0u, 0u);
	kpnp_alloc_source_init(&g_src, &g_alloc.port);
	ac = kpnp_test_arena_config(level, 0u, kpnp_mspan_of(NULL, 0u), &g_src.source);
	kpnp_test_arena_start(&g_arena);
	CHECK_R(kpnp_arena_init(&g_arena, &ac), KPNP_OK);
	r->arena_on = true;
	memset(&dc, 0, sizeof dc);
	dc.level = kpnp_level_serial_of(KTS_SERIAL);
	dc.max_entities = l->max_entities;
	dc.history = HISTORY;
	dc.max_parts = MAX_PARTS;
	dc.budget = kpnp_session_snap_rx_budget(level, held);
	printf("level arena %llu bytes, classic classes %llu, pool budget %llu\n", (unsigned long long)level,
	       (unsigned long long)schema, (unsigned long long)dc.budget);
	CHECK_R(kpnp_snapdec_create(&g_arena, &dc, &r->d), KPNP_OK);
	return r->d != NULL;
}

/* The decoder's arena given back, when it was made: nothing is left allocated. */
static void pool_close(pool_run *r)
{
	if (!r->arena_on) {
		return;
	}
	kpnp_arena_release(&g_arena);
	TEST_CHECK(g_alloc.live_blocks == 0u && g_alloc.misuse == 0u);
	(void)kpnp_test_alloc_drain(&g_alloc);
	r->arena_on = false;
}

/* Snapshot in->number made for client 0 and given to the decoder part by part. */
static void pool_snapshot(pool_run *r, const kpnp_snapenc_in *in)
{
	kpnp_snapenc_out o;
	size_t at = 0u;
	size_t i;

	CHECK_R(kpnp_snapenc_make(r->t->enc, r->t->ts, in, &o), KPNP_OK);
	r->made++;
	for (i = 0u; i < o.parts; i++) {
		kpnp_snapdec_out d;
		kpnp_result res;

		memset(&d, 0, sizeof d);
		res = kpnp_snapdec_part(r->d, &r->t->ctx, kpnp_span_of(r->t->out + at, o.part_end[i] - at), &d);
		at = o.part_end[i];
		r->refused += res != KPNP_OK ? 1u : 0u;
		r->no_room += d.diag == KPNP_DIAG_SNAP_NO_ROOM ? 1u : 0u;
		r->complete += d.complete ? 1u : 0u;
	}
}

/* The input of snapshot n, against the newest the decoder holds. */
static kpnp_snapenc_in pool_in(pool_run *r, uint64_t n)
{
	kpnp_snap_num newest = kpnp_snap_num_of(0u);
	kpnp_snapenc_in in;

	(void)kpnp_snapdec_newest(r->d, &newest);
	in = kts_in(r->t, 0u, n, newest.v);
	in.history = HISTORY;
	in.max_parts = MAX_PARTS;
	in.send.direct_max = DIRECT_MAX;
	in.has_last = n > 1u;
	return in;
}

/* 8.3: each snapshot numbered at most HISTORY below the newest taken is held, while every one was complete (one
   dropped for room was never held). */
static void kept_check(pool_run *r, uint64_t newest)
{
	uint64_t m;

	if (r->no_room != 0u) {
		return;
	}
	for (m = newest > HISTORY ? newest - HISTORY : 1u; m <= newest; m++) {
		kpnp_snapdec_snap s;

		r->not_kept += kpnp_snapdec_get(r->d, kpnp_snap_num_of(m), &s) == KPNP_OK ? 0u : 1u;
	}
}

/* The peaks of the two windows; at each tenth of the ticks the figures and the snapshots 8.3 keeps. */
static void pool_watch(pool_run *r, uint64_t step, uint64_t ticks)
{
	uint64_t every = ticks / WATCHES;
	size_t held = kpnp_arena_held(&g_arena);
	kpnp_snapdec_stats st;

	if (step > every && step <= 2u * every && held > r->early) {
		r->early = held;
	}
	if (step > ticks - every && held > r->late) {
		r->late = held;
	}
	if (step % every != 0u) {
		return;
	}
	kpnp_snapdec_stats_get(r->d, &st);
	printf("tick %llu: arena held %llu, chunks %llu bytes, rows live %llu, blocks live %llu, snapshots held %llu\n",
	       (unsigned long long)step, (unsigned long long)held, (unsigned long long)st.chunk_bytes,
	       (unsigned long long)st.rows_live, (unsigned long long)st.blocks_live, (unsigned long long)st.snaps_held);
	TEST_CHECK(st.snaps_held <= HISTORY + 2u);
	kept_check(r, step);
}

/* What every run asserts: no part refused, every snapshot complete or dropped for room, and those 8.3 keeps held. */
static void pool_gates(const char *name, const pool_run *r)
{
	printf("%s: snapshots %llu, complete %llu, dropped for room %llu\n", name, (unsigned long long)r->made,
	       (unsigned long long)r->complete, (unsigned long long)r->no_room);
	TEST_CHECK_(r->refused == 0u, "%s: %llu parts refused", name, (unsigned long long)r->refused);
	TEST_CHECK_(r->complete + r->no_room == r->made, "%s: %llu made, %llu complete, %llu dropped", name,
	            (unsigned long long)r->made, (unsigned long long)r->complete, (unsigned long long)r->no_room);
	TEST_CHECK_(r->not_kept == 0u, "%s: %llu snapshots kept by 8.3 not held", name, (unsigned long long)r->not_kept);
}

/* 3000 ticks of the classic world: the pool does not grow once the history is full, and nothing is dropped. */
static void long_level_pool_stays_flat(void)
{
	kts_config c = {BUDGET, 1u, KC_MAX_EDICTS, KC_MAX_EDICTS, 16384u, (size_t)4 << 20};
	kc_world_config wc = {0x5EED0506u, 1u, PRESENT, VISIBLE, KC_MAX_EDICTS, {0}};
	kpnp_limits l = client_limits(2048u);
	static pool_run r;
	kc_world *w = NULL;
	uint64_t step;
	bool open;

	memset(&r, 0, sizeof r);
	open = kts_open_work(&r.t, &c, KC_MAX_EDICTS);
	TEST_CHECK_(open, "the fixture opens");
	w = open ? kc_world_create(&wc) : NULL;
	TEST_CHECK(!open || w != NULL);
	if (w != NULL && pool_open(&r, &l)) {
		for (step = 1u; step <= LONG_TICKS; step++) {
			kpnp_snapenc_in in;

			kc_world_step(w);
			kts_world_tick(r.t, w);
			in = pool_in(&r, step);
			kts_world_view(r.t, w, 0u, &in);
			in.last_tick = kpnp_tick_of(w->tick);
			pool_snapshot(&r, &in);
			pool_watch(&r, step, LONG_TICKS);
		}
		pool_gates("long level", &r);
		printf("history 32, 600 present, 200 visible: the arena holds %llu bytes over ticks 300 to 600, %llu over "
		       "ticks 2700 to 3000\n",
		       (unsigned long long)r.early, (unsigned long long)r.late);
		TEST_CHECK(r.no_room == 0u && r.complete == LONG_TICKS);
		TEST_CHECK_(r.late * 4u <= r.early * 5u, "held %llu late against %llu early", (unsigned long long)r.late,
		            (unsigned long long)r.early);
	}
	pool_close(&r);
	kc_world_destroy(w);
	TEST_CHECK(kts_close());
}

/* WIDE_TICKS ticks of 8191 present, every row changed, seen entities spread over the 8192 numbers. */
static void wide_run(size_t seen)
{
	kts_config c = {BUDGET, 1u, WIDE, WIDE, 32768u, (size_t)4 << 20};
	kpnp_limits l = client_limits(WIDE);
	static pool_run r;
	uint64_t step;
	size_t k;

	memset(&r, 0, sizeof r);
	for (k = 0u; k < seen; k++) {
		g_visible[k] = kpnp_entity_of((uint32_t)(1u + k * (WIDE_PRESENT / seen)));
	}
	if (!kts_open_work(&r.t, &c, WIDE) || !pool_open(&r, &l)) {
		TEST_CHECK_(false, "the fixture and the decoder open");
	} else {
		for (step = 1u; step <= WIDE_TICKS; step++) {
			kpnp_snapenc_in in;

			kts_tick(r.t, step, r.t->cls[KC_ENTITY + 1u], WIDE_PRESENT, step);
			in = pool_in(&r, step);
			in.visible = g_visible;
			in.visible_count = seen;
			in.last_tick = kpnp_tick_of(step - 1u);
			pool_snapshot(&r, &in);
			pool_watch(&r, step, WIDE_TICKS);
		}
		pool_gates(seen == WIDE_MOST ? "8192 entity numbers, 2000 visible" : "8192 entity numbers, 200 visible",
		           &r);
		TEST_CHECK_(r.no_room == 0u && r.complete == WIDE_TICKS, "%llu visible: %llu complete, %llu dropped for room",
		            (unsigned long long)seen, (unsigned long long)r.complete, (unsigned long long)r.no_room);
	}
	pool_close(&r);
	TEST_CHECK(kts_close());
}

/* 8192 entity numbers, 200 and 2000 visible. */
static void wide_pool_within_the_budget(void)
{
	wide_run(VISIBLE);
	wide_run(WIDE_MOST);
}

TEST_LIST = {
	{"long_level_pool_stays_flat", long_level_pool_stays_flat},
	{"wide_pool_within_the_budget", wide_pool_within_the_budget},
	{NULL, NULL}
};
