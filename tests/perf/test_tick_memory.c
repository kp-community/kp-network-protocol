/* SPDX-License-Identifier: GPL-2.0-or-later */
/* perf.tick_memory: the memory of the server's tick store (sm/kpnp_tickstore.h) for 64 clients on a classic level
   (RFC 14.3), against its byte formula and the budget: 16 MiB in all and 256 KiB a client beyond the shared
   ticks. The world: 600 entities present, 200 visible to each client, 2048 entity numbers, a history of 32, and
   for each client a level block of 8 bytes an entity number and 1 KiB. Each tick's rows are converted once
   through the bindings and stored; each snapshot refers to the newest tick's rows, except that 10 % of its entries
   keep the row of the client's newest snapshot when that row is 1 to 8 ticks old (an entity held back, 8.4), and
   each entry is compared with that snapshot's as an encoder would.
   Schedules over 300 ticks: every client every tick; intervals of 1, 2 and 3 ticks, staggered; the second with no
   acknowledgement at all; and the second with one client in 16 that never acknowledges. Elsewhere each snapshot is
   acknowledged 2 to 4 ticks later, and 10 % never. The first two must evict nothing; the third must stay within the
   budget by eviction and refuse nothing; in the fourth the acknowledging clients keep their bases. The counted
   gates: the rows converted a tick are the entities present, whatever the number of clients; a snapshot packs one
   row (the player's), writes an entry an entity it holds and one for the player, and compares no more than one
   row's bytes an entity whose reference changed. The library's default budget is run at 1 and 8 clients, and at
   2047 entities of the largest row. The figures are printed so that they scale by the formula. */

#include <stdio.h>
#include <stdlib.h>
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

#define CLIENTS KC_MAX_CLIENTS
#define PRESENT 600u
#define VISIBLE 200u
#define EDICTS KC_MAX_EDICTS
#define ENTITIES 2048u
#define TICKS 300u
#define HISTORY 32u
#define BUDGET ((size_t)16 << 20)
#define CLIENT_LIMIT ((size_t)256 << 10)
#define ACK_LATE_MIN 2u
#define ACK_LATE_SPREAD 3u /* 2 to 4 ticks */
#define LOST_PERCENT 10u
#define HELD_PERCENT 10u
#define HELD_AGE 8u
#define INTERVAL_MAX 3u
#define PENDING 64u
#define CLASS_ARENA 262144u
#define ROW_PACKED_MAX 1024u /* more than any packed row of the classic classes */
#define MIXED_SILENT 16u     /* in the mixed schedule, one client in this many never acknowledges */
#define WIDE_CLIENTS 8u
#define WIDE_TICKS 120u
#define LARGE_ENTITIES 8192u /* a wider map's entities, all present */
#define LARGE_CLIENTS 16u

typedef enum schedule { EVERY_TICK = 0, STAGGERED = 1, NEVER_ACKED = 2, MIXED = 3 } schedule;

static const char *const schedule_name[] = {"every tick", "intervals 1-3", "never acknowledged", "mixed"};

typedef struct client_run {
	uint64_t next;              /* the next snapshot number */
	uint64_t newest;            /* the newest snapshot made, 0 for none */
	uint64_t due[PENDING];      /* acknowledgements on the way: the tick each arrives at */
	uint64_t num[PENDING];
	size_t pending;
	size_t acks;                /* acknowledgements scheduled so far */
} client_run;

typedef struct run_figures {
	size_t peak_alloc;
	size_t peak_rows;
	size_t peak_history;
	size_t present_max;
	size_t chunk_head;
	uint64_t marks;
	uint64_t marks_acking;      /* marks of clients that acknowledge */
	uint64_t gate_misses;
	kpnp_tickstore_stats st;
} run_figures;

/* What a snapshot shows one client. */
typedef struct seen {
	const kpnp_entity *visible;
	size_t count;
	const kpnp_wval *player;
	uint64_t now;
} seen;

static kpnp_test_alloc g_alloc;
static kpnp_alloc_source g_src;
static kpnp_arena g_arena;
static uint8_t g_class_block[CLASS_ARENA];
static kpnp_arena g_class_arena;
static kc_profile g_profile;
static const kpnp_class *g_cls[KC_CLASSES];
static const kpnp_binding *g_bind[KC_CLASSES];
static kpnp_tickstore *g_ts;
static client_run g_client[CLIENTS];
static uint32_t g_clients;
static size_t g_entities = ENTITIES; /* the entity numbers of the store */

/* A client's level block: 8 bytes an entity number and 1 KiB. */
static size_t level_block(void)
{
	return g_entities * 8u + 1024u;
}

/* The classes of the level and the server's bindings of the entity and player rows. */
static void classes_setup(void)
{
	kpnp_arena_config cfg = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_class_block, sizeof g_class_block), NULL);
	size_t k;

	kpnp_test_arena_start(&g_class_arena);
	TEST_ASSERT(kpnp_arena_init(&g_class_arena, &cfg) == KPNP_OK);
	kc_profile_init(&g_profile);
	for (k = 0u; k < KC_CLASSES; k++) {
		kpnp_bind_elem member[KC_MAX_FIELDS];
		kpnp_bind_src src;
		size_t n;
		const kc_field *f = kc_fields(k, &n);
		size_t i;

		TEST_ASSERT(kpnp_class_compile(&g_profile.def[k], &g_profile.env, &g_class_arena, &g_cls[k]) == KPNP_OK);
		memset(member, 0, sizeof member);
		for (i = 0u; i < n; i++) {
			member[i].ctype = f[i].ctype;
			member[i].scale = f[i].scale;
			member[i].offset = f[i].offset;
			member[i].capacity = f[i].capacity;
			member[i].name = g_profile.fdef[k][i].name;
		}
		memset(&src, 0, sizeof src);
		src.elems = member;
		src.count = n;
		src.row_size = g_profile.cls[k].row_size;
		TEST_ASSERT(kpnp_bind_compile(g_cls[k], &src, &g_class_arena, &g_bind[k]) == KPNP_OK);
	}
}

static kpnp_tickstore_config store_config(size_t budget, uint32_t clients)
{
	kpnp_tickstore_config c;

	memset(&c, 0, sizeof c);
	c.budget = budget;
	c.clients = clients;
	c.entities = g_entities;
	c.client_block = level_block();
	return c;
}

static void store_setup(size_t budget, uint32_t clients)
{
	kpnp_tickstore_config c = store_config(budget, clients);
	kpnp_arena_config ac;
	size_t k;

	kpnp_test_alloc_init(&g_alloc, 0u, 0u);
	kpnp_alloc_source_init(&g_src, &g_alloc.port);
	ac = kpnp_test_arena_config(budget, 0u, kpnp_mspan_of(NULL, 0u), &g_src.source);
	kpnp_test_arena_start(&g_arena);
	TEST_ASSERT(kpnp_arena_init(&g_arena, &ac) == KPNP_OK);
	TEST_ASSERT(kpnp_tickstore_create(&g_arena, &c, &g_ts) == KPNP_OK);
	memset(g_client, 0, sizeof g_client);
	g_clients = clients;
	for (k = 0u; k < clients; k++) {
		TEST_ASSERT(kpnp_tickstore_client_reset(g_ts, k, HISTORY) == KPNP_OK);
		g_client[k].next = 1u;
	}
}

static kpnp_tickstore_stats stats(void)
{
	kpnp_tickstore_stats s;

	kpnp_tickstore_stats_get(g_ts, &s);
	return s;
}

static void sample(run_figures *fig)
{
	kpnp_tickstore_stats s = stats();

	if (s.row_bytes > fig->peak_rows) {
		fig->peak_rows = s.row_bytes;
	}
	if (s.history_bytes > fig->peak_history) {
		fig->peak_history = s.history_bytes;
	}
}

static void finish(run_figures *fig)
{
	fig->st = stats();
	fig->peak_alloc = g_alloc.peak_bytes;
	fig->chunk_head = (kpnp_arena_held(&g_arena) - fig->st.fixed_bytes - fig->st.pages * fig->st.page_bytes) /
	                  (fig->st.pages + 1u);
	kpnp_arena_release(&g_arena);
	TEST_CHECK(g_alloc.live_blocks == 0u && g_alloc.misuse == 0u);
	(void)kpnp_test_alloc_drain(&g_alloc);
}

/* The world's tick: each present row converted once and stored. Gate: the rows converted are the rows present. */
static size_t store_tick(const kc_world *w, run_figures *fig)
{
	kpnp_rows rows;
	kpnp_wval wire[KC_MAX_FIELDS];
	uint64_t before = stats().rows_packed;
	size_t present = 0u;
	size_t e;

	kc_world_rows(w, &rows);
	CHECK_R(kpnp_tickstore_tick_begin(g_ts, kpnp_tick_of(w->tick)), KPNP_OK);
	for (e = 1u; e < rows.count; e++) {
		if (rows.class_of[e].v == 0u) {
			continue;
		}
		memset(wire, 0, sizeof wire);
		CHECK_R(kpnp_bind_from_row(g_bind[KC_ENTITY], (const uint8_t *)rows.base + e * rows.stride, wire), KPNP_OK);
		CHECK_R(kpnp_tickstore_tick_row(g_ts, kpnp_entity_of((uint32_t)e), g_cls[KC_ENTITY], wire), KPNP_OK);
		present++;
	}
	CHECK_R(kpnp_tickstore_tick_end(g_ts, true), KPNP_OK);
	fig->gate_misses += stats().rows_packed - before != present ? 1u : 0u;
	return present;
}

static uint32_t draw(kpnp_test_rand *rng, uint32_t n)
{
	return (uint32_t)(kpnp_test_rand_next(rng) % n);
}

/* The entry of from for entity e, walking with at (entries rise with e); NULL when from has none. */
static const kpnp_tickstore_entry *entry_of(const kpnp_tickstore_snap *from, size_t *at, kpnp_entity e)
{
	if (from == NULL) {
		return NULL;
	}
	while (*at < from->count && from->entries[*at].e.v < e.v) {
		(*at)++;
	}
	return *at < from->count && from->entries[*at].e.v == e.v ? &from->entries[*at] : NULL;
}

/* The row the client keeps for entity e: the newest tick's, or now and then old's when that is 1 to 8 ticks old
   (held back). */
static kpnp_tickstore_ref entry_ref(kpnp_test_rand *rng, const kpnp_tickstore_entry *old, kpnp_entity e, uint64_t now)
{
	kpnp_tickstore_ref ref = {0u};
	kpnp_tickstore_row row;
	bool hold = draw(rng, 100u) < HELD_PERCENT;

	CHECK_R(kpnp_tickstore_row_of(g_ts, e, &ref), KPNP_OK);
	if (!hold || old == NULL || kpnp_tickstore_row_get(g_ts, old->ref, &row) != KPNP_OK) {
		return ref;
	}
	return now - row.tick.v >= 1u && now - row.tick.v <= HELD_AGE ? old->ref : ref;
}

/* Whether a and b differ by reference, after comparing them as an encoder would. */
static uint64_t compared(kpnp_tickstore_ref a, kpnp_tickstore_ref b)
{
	(void)kpnp_tickstore_same(g_ts, a, b);
	return kpnp_tickstore_ref_eq(a, b) ? 0u : 1u;
}

/* Client k's snapshot of the newest tick, compared entity by entity with its newest snapshot. Gates: one row
   packed (the player's), one entry an entity and one for the player, and no more bytes compared than one row an
   entity whose reference differs. */
static void snapshot(kpnp_test_rand *rng, size_t k, const seen *v, run_figures *fig)
{
	client_run *c = &g_client[k];
	kpnp_tickstore_wire pw = {g_cls[KC_PLAYER], v->player};
	kpnp_tickstore_snap from = {{0u}, {0u}, NULL, 0u};
	kpnp_tickstore_stats before = stats();
	uint64_t differ = 0u;
	size_t at = 0u;
	size_t i;
	bool have;

	CHECK_R(kpnp_tickstore_snap_begin(g_ts, k, kpnp_snap_num_of(c->next), pw, v->count), KPNP_OK);
	fig->gate_misses += stats().rows_packed - before.rows_packed != 1u ? 1u : 0u;
	if (kpnp_tickstore_take_mark(g_ts, k)) {
		fig->marks++;
		fig->marks_acking += c->acks != 0u ? 1u : 0u;
	}
	have = c->newest != 0u && kpnp_tickstore_get(g_ts, k, kpnp_snap_num_of(c->newest), &from) == KPNP_OK;
	if (have) {
		differ += compared(kpnp_tickstore_snap_player(g_ts), from.entries[0].ref);
	}
	for (i = 0u; i < v->count; i++) {
		const kpnp_tickstore_entry *old = entry_of(have ? &from : NULL, &at, v->visible[i]);
		kpnp_tickstore_ref ref = entry_ref(rng, old, v->visible[i], v->now);

		differ += old != NULL ? compared(ref, old->ref) : 0u;
		CHECK_R(kpnp_tickstore_snap_add(g_ts, v->visible[i], ref), KPNP_OK);
	}
	CHECK_R(kpnp_tickstore_snap_end(g_ts, true), KPNP_OK);
	fig->gate_misses += stats().entries_written - before.entries_written != v->count + 1u ? 1u : 0u;
	fig->gate_misses += stats().bytes_compared - before.bytes_compared > differ * ROW_PACKED_MAX ? 1u : 0u;
	c->newest = c->next++;
}

/* Whether client k makes a snapshot at tick t. */
static bool due(schedule s, size_t k, uint64_t t)
{
	uint64_t interval = s == EVERY_TICK ? 1u : 1u + k % INTERVAL_MAX;

	return (t + k) % interval == 0u;
}

static bool silent(schedule s, size_t k)
{
	return s == NEVER_ACKED || (s == MIXED && k % MIXED_SILENT == 0u);
}

/* The snapshot just made is acknowledged late ticks later. */
static void ack_later(size_t k, uint64_t t, uint64_t late)
{
	client_run *c = &g_client[k];

	if (c->pending == PENDING) {
		return;
	}
	c->due[c->pending] = t + late;
	c->num[c->pending] = c->newest;
	c->pending++;
	c->acks++;
}

/* The snapshot just made is acknowledged 2 to 4 ticks later, or (10 %) never. */
static void schedule_ack(kpnp_test_rand *rng, schedule s, size_t k, uint64_t t)
{
	if (silent(s, k) || draw(rng, 100u) < LOST_PERCENT) {
		return;
	}
	ack_later(k, t, ACK_LATE_MIN + draw(rng, ACK_LATE_SPREAD));
}

/* The acknowledgements that arrive at tick t. */
static void deliver_acks(size_t k, uint64_t t)
{
	client_run *c = &g_client[k];
	size_t i = 0u;

	while (i < c->pending) {
		if (c->due[i] > t) {
			i++;
			continue;
		}
		CHECK_R(kpnp_tickstore_drop_below(g_ts, k, kpnp_snap_num_of(c->num[i])), KPNP_OK);
		c->due[i] = c->due[c->pending - 1u];
		c->num[i] = c->num[c->pending - 1u];
		c->pending--;
	}
}

/* The clients' turn at the world's tick. */
static void clients_turn(const kc_world *w, kpnp_test_rand *rng, schedule s, run_figures *fig)
{
	size_t k;

	for (k = 0u; k < g_clients; k++) {
		kpnp_view v;
		kpnp_wval player[KC_MAX_FIELDS];
		seen sn;

		deliver_acks(k, w->tick);
		if (!due(s, k, w->tick)) {
			continue;
		}
		kc_world_view(w, (uint32_t)k, &v);
		memset(player, 0, sizeof player);
		CHECK_R(kpnp_bind_from_row(g_bind[KC_PLAYER], v.player_row, player), KPNP_OK);
		sn.visible = v.visible;
		sn.count = v.visible_count;
		sn.player = player;
		sn.now = w->tick;
		snapshot(rng, k, &sn, fig);
		schedule_ack(rng, s, k, w->tick);
	}
}

/* 300 ticks of the exit world under schedule s, with this many clients and this budget. */
static run_figures run(schedule s, uint32_t clients, size_t budget)
{
	kc_world_config wc = {0xE417u, clients, PRESENT, VISIBLE, EDICTS, {0}};
	kpnp_test_rand rng = kpnp_test_rand_seed(0x5EED0301u + (uint64_t)s);
	run_figures fig;
	kc_world *w;
	uint64_t t;

	memset(&fig, 0, sizeof fig);
	store_setup(budget, clients);
	w = kc_world_create(&wc);
	TEST_ASSERT(w != NULL);
	for (t = 1u; t <= TICKS; t++) {
		size_t present;

		kc_world_step(w);
		present = store_tick(w, &fig);
		if (present > fig.present_max) {
			fig.present_max = present;
		}
		clients_turn(w, &rng, s, &fig);
		sample(&fig);
	}
	kc_world_destroy(w);
	finish(&fig);
	return fig;
}

/* ---- the formula of kpnp_tickstore.h ---- */

typedef struct formula {
	size_t row;     /* r: the largest stored entity row */
	size_t player;  /* rp: the largest stored player row */
	size_t page;    /* G */
	size_t fixed;   /* F */
	size_t head;    /* an arena chunk's head */
	size_t present; /* P */
	size_t clients; /* C */
} formula;

static size_t round8(size_t n)
{
	return (n + 7u) / 8u * 8u;
}

static formula formula_of(const run_figures *fig, uint32_t clients)
{
	kpnp_tickstore_config c = store_config(BUDGET, clients);
	formula f;

	f.row = KPNP_TICKSTORE_ROW_HEAD + round8(kpnp_rowpack_fixed(g_cls[KC_ENTITY]) + 2u * GS_BYTES_CAP);
	f.player = KPNP_TICKSTORE_ROW_HEAD + round8(kpnp_rowpack_fixed(g_cls[KC_PLAYER]) + GS_BYTES_CAP);
	f.page = kpnp_tickstore_page_bytes(&c);
	f.fixed = fig->st.fixed_bytes;
	f.head = fig->chunk_head;
	f.present = fig->present_max > PRESENT ? fig->present_max : PRESENT;
	f.clients = clients;
	return f;
}

/* K: one client with n snapshots kept. */
static size_t formula_client(const formula *f, size_t n)
{
	size_t s = KPNP_TICKSTORE_ENTRY_BYTES * (VISIBLE + 1u);
	size_t per_page = f->page / s;

	return level_block() + ((n + per_page - 1u) / per_page + 1u) * (f->page + f->head) + n * f->player;
}

/* In all, with ticks kept and n snapshots kept for every client: the player rows lie in the row pages. */
static size_t formula_total(const formula *f, size_t ticks, size_t n)
{
	size_t row_bytes = ticks * f->present * f->row + f->clients * n * f->player;
	size_t row_pages = row_bytes / (f->page - f->row) + 1u;
	size_t s = KPNP_TICKSTORE_ENTRY_BYTES * (VISIBLE + 1u);
	size_t entry_pages = (n + f->page / s - 1u) / (f->page / s) + 1u;

	return f->fixed + f->head + row_pages * (f->page + f->head) + f->clients * entry_pages * (f->page + f->head);
}

/* The average stored row, from the bytes packed. */
static size_t row_average(const kpnp_tickstore_stats *st)
{
	return KPNP_TICKSTORE_ROW_HEAD + (size_t)(st->row_bytes_packed / st->rows_packed);
}

static void report(const char *name, const run_figures *fig, const formula *f, size_t budget)
{
	const kpnp_tickstore_stats *st = &fig->st;

	printf("\n%s, %zu clients: allocator peak %zu bytes of %zu; rows %zu, histories %zu (peaks); ticks kept %zu "
	       "at most; per client %zu of %zu; evictions %llu, marks %llu\n",
	       name, f->clients, fig->peak_alloc, budget, fig->peak_rows, fig->peak_history, st->ticks_peak,
	       st->client_peak, CLIENT_LIMIT, (unsigned long long)st->evictions, (unsigned long long)fig->marks);
	printf("  a row %zu bytes stored on average (at most %zu), a tick %zu bytes, an entry %u bytes; page %zu, "
	       "fixed %zu, chunk head %zu; formula at the ticks kept %zu\n",
	       row_average(st), f->row, row_average(st) * f->present, KPNP_TICKSTORE_ENTRY_BYTES, f->page, f->fixed,
	       fig->chunk_head, formula_total(f, st->ticks_peak, HISTORY + 1u));
}

/* The figures every run meets: within the budget and 256 KiB a client, between one tick of rows and the formula,
   gates kept. */
static void check_common(const char *name, const run_figures *fig, const formula *f, size_t budget)
{
	size_t one_tick = row_average(&fig->st) * PRESENT;

	TEST_CHECK_(fig->peak_alloc <= budget, "%s: %llu bytes", name, (unsigned long long)fig->peak_alloc);
	TEST_CHECK_(fig->st.client_peak <= CLIENT_LIMIT, "%s: %llu bytes a client", name,
	            (unsigned long long)fig->st.client_peak);
	TEST_CHECK(fig->st.client_peak <= formula_client(f, HISTORY + 1u)); /* and the one being built */
	TEST_CHECK_(fig->peak_alloc <= formula_total(f, fig->st.ticks_peak, HISTORY + 1u), "%s: the formula", name);
	TEST_CHECK_(fig->peak_alloc >= f->fixed + one_tick && fig->peak_rows >= one_tick, "%s: below the formula", name);
	TEST_CHECK_(fig->gate_misses == 0u, "%s: %llu ticks or snapshots off the counted gates", name,
	            (unsigned long long)fig->gate_misses);
}

/* The two schedules with acknowledgements fit by the formula (acknowledgements up to 4 ticks late, intervals up to
   3 ticks, entries held up to 8 ticks, three lost in a row, every client at its full history), and evict nothing. */
static void acknowledged_schedules_evict_nothing(void)
{
	size_t ticks_bound = 1u + (ACK_LATE_MIN + ACK_LATE_SPREAD - 1u) + 2u * INTERVAL_MAX + HELD_AGE +
	                     3u * INTERVAL_MAX;
	schedule s;

	classes_setup();
	for (s = EVERY_TICK; s <= STAGGERED; s++) {
		run_figures fig = run(s, CLIENTS, BUDGET);
		formula f = formula_of(&fig, CLIENTS);

		report(schedule_name[s], &fig, &f, BUDGET);
		check_common(schedule_name[s], &fig, &f, BUDGET);
		TEST_CHECK_(fig.st.evictions == 0u && fig.marks == 0u, "%s: %llu evictions", schedule_name[s],
		            (unsigned long long)fig.st.evictions);
		TEST_CHECK_(formula_total(&f, ticks_bound, HISTORY + 1u) <= BUDGET, "the formula: %llu bytes",
		            (unsigned long long)formula_total(&f, ticks_bound, HISTORY + 1u));
		printf("  formula with %zu ticks kept and a full history for every client: %zu bytes\n", ticks_bound,
		       formula_total(&f, ticks_bound, HISTORY + 1u));
	}
}

/* No acknowledgement at all: within the budget by eviction, nothing refused. */
static void never_acknowledged_stays_within_by_eviction(void)
{
	run_figures fig;
	formula f;

	classes_setup();
	fig = run(NEVER_ACKED, CLIENTS, BUDGET);
	f = formula_of(&fig, CLIENTS);
	report(schedule_name[NEVER_ACKED], &fig, &f, BUDGET);
	check_common(schedule_name[NEVER_ACKED], &fig, &f, BUDGET);
	TEST_CHECK(fig.st.evictions > 0u);
	TEST_CHECK(fig.marks == 0u); /* no client has a base to lose */
}

/* A few clients that never acknowledge among good ones: the others keep their bases. */
static void mixed_clients_keep_their_bases(void)
{
	run_figures fig;
	formula f;

	classes_setup();
	fig = run(MIXED, CLIENTS, BUDGET);
	f = formula_of(&fig, CLIENTS);
	report(schedule_name[MIXED], &fig, &f, BUDGET);
	check_common(schedule_name[MIXED], &fig, &f, BUDGET);
	TEST_CHECK_(fig.marks_acking == 0u, "%llu bases lost by acknowledging clients",
	            (unsigned long long)fig.marks_acking);
}

/* The library's default at 1 and 8 clients of the exit world: nothing evicted. */
static void default_budget_few_clients(void)
{
	static const uint32_t counts[] = {1u, 8u};
	size_t i;

	classes_setup();
	for (i = 0u; i < 2u; i++) {
		size_t budget = kpnp_tickstore_default_budget(counts[i], ENTITIES);
		run_figures fig = run(STAGGERED, counts[i], budget);
		formula f = formula_of(&fig, counts[i]);

		report("default budget, intervals 1-3", &fig, &f, budget);
		check_common("default budget", &fig, &f, budget);
		TEST_CHECK_(fig.st.evictions == 0u, "%u clients: %llu evictions", (unsigned)counts[i],
		            (unsigned long long)fig.st.evictions);
	}
}

static int entity_cmp(const void *a, const void *b)
{
	const kpnp_entity *x = a;
	const kpnp_entity *y = b;

	return (x->v > y->v) - (x->v < y->v);
}

/* An entity row of the largest size: both byte fields full; "frame" from salt. */
static void wide_row(kpnp_wval *row, uint64_t salt)
{
	static const uint8_t full[GS_BYTES_CAP] = {1u};

	memset(row, 0, KC_MAX_FIELDS * sizeof row[0]);
	row[0].v = salt;
	row[11].bytes = kpnp_span_of(full, GS_BYTES_CAP); /* "lighting" */
	row[15].bytes = kpnp_span_of(full, GS_BYTES_CAP); /* "parts" */
}

/* A tick of entities 1 to present at the largest row. */
static void wide_tick(uint64_t t, uint32_t present)
{
	static kpnp_wval row[KC_MAX_FIELDS];
	uint32_t e;

	CHECK_R(kpnp_tickstore_tick_begin(g_ts, kpnp_tick_of(t)), KPNP_OK);
	for (e = 1u; e <= present; e++) {
		wide_row(row, t + e);
		CHECK_R(kpnp_tickstore_tick_row(g_ts, kpnp_entity_of(e), g_cls[KC_ENTITY], row), KPNP_OK);
	}
	CHECK_R(kpnp_tickstore_tick_end(g_ts, true), KPNP_OK);
}

/* Entities 1 to present at the largest row, in a store of entities numbers with the default budget, clients at
   intervals of 1 to 3 ticks seeing 200 each, acknowledged 2 to 4 ticks late or (10 %) never. */
static run_figures wide_run(uint32_t present, size_t entities, uint32_t clients, size_t *budget)
{
	static kpnp_entity visible[VISIBLE];
	static kpnp_wval player[KC_MAX_FIELDS];
	kpnp_test_rand rng = kpnp_test_rand_seed(0x5EED0401u + present);
	run_figures fig;
	uint64_t t;

	g_entities = entities;
	*budget = kpnp_tickstore_default_budget(clients, entities);
	memset(&fig, 0, sizeof fig);
	store_setup(*budget, clients);
	for (t = 1u; t <= WIDE_TICKS; t++) {
		size_t k;

		wide_tick(t, present);
		for (k = 0u; k < clients; k++) {
			seen sn = {visible, VISIBLE, player, t};
			size_t i;

			deliver_acks(k, t);
			if (!due(STAGGERED, k, t)) {
				continue;
			}
			for (i = 0u; i < VISIBLE; i++) {
				visible[i] = kpnp_entity_of((uint32_t)(1u + (k * 251u + t + i * 7u) % present));
			}
			qsort(visible, VISIBLE, sizeof visible[0], entity_cmp);
			snapshot(&rng, k, &sn, &fig);
			schedule_ack(&rng, STAGGERED, k, t);
		}
		sample(&fig);
	}
	fig.present_max = present;
	finish(&fig);
	return fig;
}

/* The wide runs against the formula at their own page, rows of the largest size, and the budget. */
static void wide_check(const char *name, const run_figures *fig, uint32_t clients, size_t budget)
{
	formula f = formula_of(fig, clients);
	size_t predicted = formula_total(&f, fig->st.ticks_peak, HISTORY + 1u);

	report(name, fig, &f, budget);
	printf("  the formula predicts %zu bytes at the ticks kept, and %zu at 28 ticks\n", predicted,
	       formula_total(&f, KPNP_TICKSTORE_TICKS_HELD, HISTORY + 1u));
	TEST_CHECK_(fig->peak_alloc <= budget && fig->peak_alloc <= predicted, "%s: %llu bytes", name,
	            (unsigned long long)fig->peak_alloc);
	TEST_CHECK_(fig->st.evictions == 0u && fig->gate_misses == 0u, "%s: %llu evictions", name,
	            (unsigned long long)fig->st.evictions);
	TEST_CHECK(formula_total(&f, KPNP_TICKSTORE_TICKS_HELD, HISTORY + 1u) <= budget);
	g_entities = ENTITIES;
}

/* Every entity number but 0 present at the largest row, 8 clients: the default budget holds it with nothing
   evicted. */
static void default_budget_every_entity(void)
{
	size_t budget;
	run_figures fig;

	classes_setup();
	fig = wide_run(ENTITIES - 1u, ENTITIES, WIDE_CLIENTS, &budget);
	wide_check("default budget, every entity number at the largest row", &fig, WIDE_CLIENTS, budget);
}

/* A wider map: 8192 entities present at the largest row, 16 clients, the default budget for 8193 entity numbers. */
static void default_budget_wide_map(void)
{
	size_t budget;
	run_figures fig;

	classes_setup();
	fig = wide_run(LARGE_ENTITIES, LARGE_ENTITIES + 1u, LARGE_CLIENTS, &budget);
	wide_check("default budget, 8192 entities at the largest row", &fig, LARGE_CLIENTS, budget);
}

TEST_LIST = {
	{"acknowledged_schedules_evict_nothing", acknowledged_schedules_evict_nothing},
	{"never_acknowledged_stays_within_by_eviction", never_acknowledged_stays_within_by_eviction},
	{"mixed_clients_keep_their_bases", mixed_clients_keep_their_bases},
	{"default_budget_few_clients", default_budget_few_clients},
	{"default_budget_every_entity", default_budget_every_entity},
	{"default_budget_wide_map", default_budget_wide_map},
	{NULL, NULL}
};
