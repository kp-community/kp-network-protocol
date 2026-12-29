/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The fuzz target of the tick store's record of which snapshots held an entity (sm/kpnp_tickstore.h,
   kpnp_tickstore_absent_after, Section 8.2): a store of three client slots over the classic classes, with up to
   40 entity numbers a snapshot may hold, driven by the input and compared with a model that keeps, for each slot and
   entity, the newest snapshot kept that did not hold it. The snapshot numbers the input makes rise by one, by a skip
   of none to 255, and by a skip of 250 or more, and one set can be kept 300 times, so that the runs saturate, the
   low byte of a number is reached again, and a base is more than 255 numbers below the newest.

   Input layout:
     byte 0: config (bit 0: the store keeps presence; bits 1..2: its budget, big or tight enough to evict)
     rest:   operations, one byte each (the high nibble the operation, the low nibble the slot, modulo 3) with its
             arguments after it:
               0 keep the set (5 bytes: bit e - 1 of them is entity e, 1 to 40) with the slot's next number
               1 keep a set n times in a row (2 bytes, big end first, n = value modulo 301; then the 5 bytes of the set)
               2 skip numbers (1 byte: 0 to 255 numbers the slot's next number rises by)
               3 skip 250 or more (2 bytes: 250 + value modulo 300)
               4 make a snapshot of the set (5 bytes) and drop it
               5 the client acknowledges (1 byte: the snapshot that many below its newest, modulo 40)
               6 a new tick of the 40 entities, which later snapshots refer to
               7 the slot is reset (a connection takes it)
               8 the level is reset
             Any other operation does nothing. A snapshot the store refuses changes nothing in the model.

   The rules checked after every operation, for the newest snapshots the store keeps for the slot, and after the last
   for every snapshot kept (each base that holds an entity, whether the store still has it or not), each worked out
   from the header and not from the code:
     - the answer is never false for an entity that some snapshot kept above the base did not hold, for any numbers
       and any base;
     - with presence, and the numbers from the base to the newest all kept and the newest at most 255 above it, the
       answer is the model's;
     - at or above the slot's newest snapshot the answer is false, and below it without presence, or for an entity
       number past the store's, true; a slot not begun since the level's reset, or none, is true;
     - the store's own count of presence entries written for a snapshot kept is that snapshot's entries (none with
       no presence, none for a snapshot dropped).

   The same entry point is linked into the libFuzzer binary fuzz_presence (clang-fuzz) and into the smoke test every
   preset runs (fuzz_smoke_main.c). A broken rule aborts, which the fuzzer reports as a crash. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define FUZZ_TARGET "fuzz_presence"
#include "fuzz_check.h"
#include "kpnp_test_arena.h"
#include "kpnp_test_classic.h"
#include "sm/kpnp_tickstore.h"

#define MAX_INPUT 1024u
#define MAX_OPS 24u
#define SLOTS 3u
#define ENTITIES 41u   /* the store's entity numbers */
#define USED 40u       /* the entity numbers a snapshot holds: 1 to USED, the store's highest among them */
#define SET_BYTES 5u
#define NUMS 2048u     /* the snapshot numbers the model follows: an operation that would pass it does nothing */
#define MAX_KEPT 400u  /* the snapshots one input keeps at most */
#define RECENT 40u     /* the newest snapshots of a slot checked after each operation */
#define HISTORY 32u
#define CLASS_ARENA 262144u
#define STORE_BYTES ((size_t)4 << 20)
#define TIGHT_PAGES 4u /* a tight budget: the fixed part and this many pages */

static uint8_t g_class_block[CLASS_ARENA];
static uint8_t g_store_block[STORE_BYTES];
static kpnp_arena g_class_arena;
static kpnp_arena g_arena;
static kc_profile g_profile;
static const kpnp_class *g_cls[KC_CLASSES];
static kpnp_wval g_player[KC_MAX_FIELDS];
static bool g_ready;

static kpnp_tickstore *g_ts;
static bool g_presence;
static uint64_t g_tick;
static size_t g_kept; /* snapshots kept in this input */

/* The model: per slot, the entities of each snapshot kept, the newest that lacked each entity, the newest number
   that was skipped, the newest snapshot, and whether the slot is begun. */
typedef struct slot_model {
	bool begun;
	uint64_t last;
	uint64_t skip;                /* numbers the next snapshot skips */
	uint64_t gap_top;             /* the greatest number below the newest that was not kept (0: none) */
	uint64_t absent_at[ENTITIES]; /* the newest snapshot kept that did not hold the entity (0: none) */
	uint64_t recent[RECENT];      /* the newest snapshots kept, the newest at recent_n - 1 */
	size_t recent_n;
	bool kept[NUMS];
	uint8_t in[NUMS][ENTITIES];
} slot_model;

static slot_model g_m[SLOTS];

static void classes_open(void)
{
	kpnp_arena_config cfg = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_class_block, sizeof g_class_block), NULL);
	size_t k;

	kpnp_test_arena_start(&g_class_arena);
	CHECK(kpnp_arena_init(&g_class_arena, &cfg) == KPNP_OK);
	kc_profile_init(&g_profile);
	for (k = 0u; k < KC_CLASSES; k++) {
		CHECK(kpnp_class_compile(&g_profile.def[k], &g_profile.env, &g_class_arena, &g_cls[k]) == KPNP_OK);
	}
}

/* The model of slot k forgotten, as a reset of the slot or of the level does. */
static void model_forget(size_t k, bool begun)
{
	slot_model *m = &g_m[k];
	size_t n;

	for (n = 0u; n < NUMS && n <= m->last; n++) {
		m->kept[n] = false;
		memset(m->in[n], 0, sizeof m->in[n]);
	}
	m->begun = begun;
	m->last = 0u;
	m->skip = 0u;
	m->gap_top = 0u;
	memset(m->absent_at, 0, sizeof m->absent_at);
	m->recent_n = 0u;
}

/* A tick of the entities 1 to USED, kept; false when the store refuses it. */
static bool tick_put(void)
{
	kpnp_wval row[KC_MAX_FIELDS];
	size_t e;

	if (kpnp_tickstore_tick_begin(g_ts, kpnp_tick_of(g_tick + 1u)) != KPNP_OK) {
		return false;
	}
	for (e = 1u; e <= USED; e++) {
		memset(row, 0, sizeof row);
		row[0].v = (g_tick + 1u) * 100u + e;
		if (kpnp_tickstore_tick_row(g_ts, kpnp_entity_of((uint32_t)e), g_cls[KC_ENTITY], row) != KPNP_OK) {
			CHECK(kpnp_tickstore_tick_end(g_ts, false) == KPNP_OK);
			return false;
		}
	}
	CHECK(kpnp_tickstore_tick_end(g_ts, true) == KPNP_OK);
	g_tick++;
	return true;
}

static void store_open(uint8_t config)
{
	kpnp_tickstore_config cfg;
	kpnp_arena_config ac;
	size_t tight;
	size_t k;

	memset(&cfg, 0, sizeof cfg);
	cfg.clients = SLOTS;
	cfg.entities = ENTITIES;
	cfg.presence = (config & 1u) != 0u;
	cfg.budget = STORE_BYTES;
	tight = kpnp_tickstore_fixed_bytes(&cfg) + (size_t)TIGHT_PAGES * kpnp_tickstore_page_bytes(&cfg) + 1024u;
	cfg.budget = ((config >> 1) & 3u) == 1u ? tight : STORE_BYTES;
	ac = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_store_block, cfg.budget), NULL);
	kpnp_test_arena_start(&g_arena);
	CHECK(kpnp_arena_init(&g_arena, &ac) == KPNP_OK);
	CHECK(kpnp_tickstore_create(&g_arena, &cfg, &g_ts) == KPNP_OK);
	g_presence = cfg.presence;
	g_tick = 0u;
	g_kept = 0u;
	for (k = 0u; k < SLOTS; k++) {
		model_forget(k, true);
		CHECK(kpnp_tickstore_client_reset(g_ts, k, HISTORY) == KPNP_OK);
	}
	CHECK(tick_put());
}

static void store_close(void)
{
	size_t k;

	kpnp_arena_release(&g_arena);
	for (k = 0u; k < SLOTS; k++) {
		model_forget(k, false);
	}
	g_ts = NULL;
}

/* The presence entries the store has written so far. */
static uint64_t written(void)
{
	kpnp_tickstore_stats st;

	memset(&st, 0, sizeof st);
	kpnp_tickstore_stats_get(g_ts, &st);
	return st.presence_written;
}

static bool absent(size_t k, uint32_t e, uint64_t base)
{
	return kpnp_tickstore_absent_after(g_ts, k, kpnp_entity_of(e), kpnp_snap_num_of(base));
}

/* The answer for entity e of a base that holds it, against the model. */
static void check_one(size_t k, uint32_t e, uint64_t base)
{
	const slot_model *m = &g_m[k];
	bool got = absent(k, e, base);
	bool missing = m->absent_at[e] > base;

	CHECK(!missing || got);
	CHECK(base < m->last || !got);
	CHECK(!(base < m->last) || g_presence || got);
	if (g_presence && base < m->last && m->last - base <= 255u && base > m->gap_top) {
		CHECK(got == missing);
	}
}

/* The rules for slot k and the snapshot of number n it kept: for each entity it held, and for an entity number
   past the store's. */
static void check_number(size_t k, uint64_t n)
{
	const slot_model *m = &g_m[k];
	uint32_t e;

	for (e = 1u; e <= USED; e++) {
		if (m->in[n][e] != 0u) {
			check_one(k, e, n);
		}
	}
	CHECK(absent(k, ENTITIES, n) == (n < m->last));
	CHECK(absent(k, ENTITIES + 100u, n) == (n < m->last));
}

/* The newest snapshots of every slot, those the store still keeps (kpnp_tickstore_get). */
static void check_recent(void)
{
	size_t k;
	size_t i;

	for (k = 0u; k < SLOTS; k++) {
		const slot_model *m = &g_m[k];

		CHECK(m->begun || absent(k, 1u, 1u));
		for (i = 0u; m->begun && i < m->recent_n; i++) {
			kpnp_tickstore_snap s;

			if (kpnp_tickstore_get(g_ts, k, kpnp_snap_num_of(m->recent[i]), &s) == KPNP_OK) {
				check_number(k, m->recent[i]);
			}
		}
	}
}

/* Every snapshot kept, kept in the store still or not. */
static void check_all(void)
{
	size_t k;
	uint64_t n;

	for (k = 0u; k < SLOTS; k++) {
		for (n = 1u; g_m[k].begun && n <= g_m[k].last && n < NUMS; n++) {
			if (g_m[k].kept[n]) {
				check_number(k, n);
			}
		}
	}
}

/* The entities of the 5 bytes: bit e - 1 is entity e, 1 to USED. */
static void set_of(const uint8_t *b, uint8_t *set)
{
	uint32_t e;

	memset(set, 0, ENTITIES);
	for (e = 1u; e <= USED; e++) {
		set[e] = (uint8_t)((b[(e - 1u) / 8u] >> ((e - 1u) % 8u)) & 1u);
	}
}

/* The model takes snapshot n of the set as kept for slot k. */
static void model_keep(slot_model *m, uint64_t n, const uint8_t *set)
{
	uint32_t e;

	for (e = 1u; e <= USED; e++) {
		m->in[n][e] = set[e];
		m->absent_at[e] = set[e] != 0u ? m->absent_at[e] : n;
	}
	m->gap_top = m->last != 0u && n > m->last + 1u ? n - 1u : m->gap_top;
	m->kept[n] = true;
	m->last = n;
	m->skip = 0u;
	if (m->recent_n == RECENT) {
		memmove(m->recent, m->recent + 1, (RECENT - 1u) * sizeof m->recent[0]);
		m->recent_n--;
	}
	m->recent[m->recent_n++] = n;
	g_kept++;
}

/* Slot k's snapshot n of the set, made and kept or dropped, the entities of it entered; false when the store
   refuses it. */
static bool snapshot_put(size_t k, uint64_t n, const uint8_t *set, size_t count, bool keep)
{
	kpnp_tickstore_wire player = {g_cls[KC_PLAYER], g_player};
	uint64_t before;
	uint32_t e;

	if (kpnp_tickstore_snap_begin(g_ts, k, kpnp_snap_num_of(n), player, count) != KPNP_OK) {
		return false;
	}
	for (e = 1u; e <= USED; e++) {
		kpnp_tickstore_ref ref;

		if (set[e] != 0u) {
			CHECK(kpnp_tickstore_row_of(g_ts, kpnp_entity_of(e), &ref) == KPNP_OK);
			CHECK(kpnp_tickstore_snap_add(g_ts, kpnp_entity_of(e), ref) == KPNP_OK);
		}
	}
	before = written();
	CHECK(kpnp_tickstore_snap_end(g_ts, keep) == KPNP_OK);
	CHECK(written() - before == (keep && g_presence ? count : 0u));
	return true;
}

/* Slot k's snapshot n of the set, kept or dropped. The model takes a snapshot kept. False: the store refused it, or
   the number is beyond the model's, and nothing changed. */
static bool snapshot(size_t k, uint64_t n, const uint8_t *set, bool keep)
{
	size_t count = 0u;
	uint32_t e;

	if (n >= NUMS || (keep && g_kept >= MAX_KEPT)) {
		return false;
	}
	for (e = 1u; e <= USED; e++) {
		count += set[e] != 0u ? 1u : 0u;
	}
	if (!snapshot_put(k, n, set, count, keep)) {
		return false;
	}
	if (keep) {
		model_keep(&g_m[k], n, set);
	}
	return true;
}

/* The slot's next number: its newest, the skip, and one. */
static uint64_t next_of(size_t k)
{
	return g_m[k].last + g_m[k].skip + 1u;
}

static void op_keep(size_t k, const uint8_t *arg, uint64_t times)
{
	uint8_t set[ENTITIES];

	set_of(arg, set);
	while (times-- > 0u && snapshot(k, next_of(k), set, true)) {
	}
}

static void op_ack(size_t k, uint8_t back)
{
	slot_model *m = &g_m[k];
	uint64_t to = m->last > back % 40u ? m->last - back % 40u : 1u;

	(void)kpnp_tickstore_drop_below(g_ts, k, kpnp_snap_num_of(to));
}

static void op_reset(size_t k)
{
	if (kpnp_tickstore_client_reset(g_ts, k, HISTORY) == KPNP_OK) {
		model_forget(k, true);
	}
}

static void op_level(void)
{
	size_t k;

	kpnp_tickstore_reset(g_ts);
	g_tick = 0u;
	for (k = 0u; k < SLOTS; k++) {
		model_forget(k, false);
	}
}

/* The bytes of each operation's arguments, by its number. */
static const uint8_t ARGS[16] = {SET_BYTES, 2u + SET_BYTES, 1u, 2u, SET_BYTES, 1u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u};

/* One operation at in[at], with its arguments: how many bytes it took, 0 when they run out. */
static size_t op_run(const uint8_t *in, size_t at, size_t size)
{
	uint8_t op = in[at] >> 4;
	size_t k = (size_t)(in[at] & 15u) % SLOTS;
	size_t take = ARGS[op];
	uint8_t set[ENTITIES];

	if (size - at < 1u + take) {
		return 0u;
	}
	if (op == 0u) {
		op_keep(k, in + at + 1u, 1u);
	} else if (op == 1u) {
		op_keep(k, in + at + 3u, (uint64_t)((in[at + 1u] << 8) | in[at + 2u]) % 301u);
	} else if (op == 2u) {
		g_m[k].skip += in[at + 1u];
	} else if (op == 3u) {
		g_m[k].skip += 250u + (uint64_t)((in[at + 1u] << 8) | in[at + 2u]) % 300u;
	} else if (op == 4u) {
		set_of(in + at + 1u, set);
		(void)snapshot(k, next_of(k), set, false);
	} else if (op == 5u) {
		op_ack(k, in[at + 1u]);
	} else if (op == 6u) {
		(void)tick_put();
	} else if (op == 7u) {
		op_reset(k);
	} else if (op == 8u) {
		op_level();
	}
	return 1u + take;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	size_t at = 1u;
	size_t ops;

	if (size < 2u || size > MAX_INPUT) {
		return 0;
	}
	if (!g_ready) {
		classes_open();
		g_ready = true;
	}
	store_open(data[0]);
	for (ops = 0u; ops < MAX_OPS && at < size; ops++) {
		size_t took = op_run(data, at, size);

		if (took == 0u) {
			break;
		}
		at += took;
		if (data[at - took] >> 4 <= 1u || data[at - took] >> 4 == 7u || data[at - took] >> 4 == 8u) {
			check_recent();
		}
	}
	check_all();
	store_close();
	return 0;
}
