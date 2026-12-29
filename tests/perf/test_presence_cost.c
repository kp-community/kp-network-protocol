/* SPDX-License-Identifier: GPL-2.0-or-later */
/* perf.presence_cost: what the tick store's presence (kpnp_tickstore_config.presence, 8.2) costs a snapshot kept: the
   work is the snapshot's entries, and never grows with the entity numbers the store is made for. A store of 2,048
   entity numbers and one of 8,192 each keep 300 snapshots for one client slot, of 64, 10 and no entities in turn;
   the count of presence entries the store updated (kpnp_tickstore_stats.presence_written) rises, with each snapshot
   kept, by the snapshot's entries and by nothing else, and the same in both stores. A snapshot that is not kept
   updates none, and a store without presence updates none. The counts are printed. The lab times it. */

#include <stdio.h>
#include <string.h>

#include "acutest.h"
#include "kpnp_test_tickfix.h"
#include "sm/kpnp_tickstore.h"

#define PRESENT 64u    /* the entities of the tick: 1 to 64 */
#define SNAPSHOTS 300u
#define BUDGET ((size_t)8 << 20)

static kpnp_wval g_player[KC_MAX_FIELDS];

/* A store of entities entity numbers, one client slot, with or without presence; the tick of entities 1 to PRESENT
   kept, the slot begun. */
static kpnp_tickstore *store_open(size_t entities, bool presence)
{
	kpnp_tickstore_config cfg;
	kpnp_tickstore *ts;
	kpnp_wval row[KC_MAX_FIELDS];
	size_t e;

	memset(&cfg, 0, sizeof cfg);
	cfg.budget = BUDGET;
	cfg.clients = 1u;
	cfg.entities = entities;
	cfg.presence = presence;
	ts = tickfix_open(&cfg);
	CHECK_R(kpnp_tickstore_client_reset(ts, 0u, 32u), KPNP_OK);
	CHECK_R(kpnp_tickstore_tick_begin(ts, kpnp_tick_of(1u)), KPNP_OK);
	for (e = 1u; e <= PRESENT; e++) {
		memset(row, 0, sizeof row);
		row[0].v = e;
		CHECK_R(kpnp_tickstore_tick_row(ts, kpnp_entity_of((uint32_t)e), g_cls[KC_ENTITY], row), KPNP_OK);
	}
	CHECK_R(kpnp_tickstore_tick_end(ts, true), KPNP_OK);
	return ts;
}

/* Snapshot n of slot 0 holding entities 1 to count of the tick; kept or dropped. */
static void snapshot(kpnp_tickstore *ts, uint64_t n, size_t count, bool keep)
{
	kpnp_tickstore_wire player = {g_cls[KC_PLAYER], g_player};
	size_t e;

	CHECK_R(kpnp_tickstore_snap_begin(ts, 0u, kpnp_snap_num_of(n), player, count), KPNP_OK);
	for (e = 1u; e <= count; e++) {
		kpnp_tickstore_ref ref;

		CHECK_R(kpnp_tickstore_row_of(ts, kpnp_entity_of((uint32_t)e), &ref), KPNP_OK);
		CHECK_R(kpnp_tickstore_snap_add(ts, kpnp_entity_of((uint32_t)e), ref), KPNP_OK);
	}
	CHECK_R(kpnp_tickstore_snap_end(ts, keep), KPNP_OK);
}

static uint64_t written(const kpnp_tickstore *ts)
{
	kpnp_tickstore_stats st;

	memset(&st, 0, sizeof st);
	kpnp_tickstore_stats_get(ts, &st);
	return st.presence_written;
}

/* The entities of snapshot n in the run: PRESENT, 10 and none in turn. */
static size_t entries_of(uint64_t n)
{
	static const size_t count[3] = {PRESENT, 10u, 0u};

	return count[n % 3u];
}

/* The run on a store of entities entity numbers: each kept snapshot raises the count by its entries. */
static uint64_t run(size_t entities, bool presence)
{
	kpnp_tickstore *ts = store_open(entities, presence);
	uint64_t n;
	uint64_t total = 0u;

	for (n = 1u; n <= SNAPSHOTS; n++) {
		uint64_t before = written(ts);
		size_t want = presence ? entries_of(n) : 0u;

		snapshot(ts, n, entries_of(n), true);
		TEST_CHECK_(written(ts) - before == want, "entities %u, snapshot %u: %u presence entries, want %u",
		            (unsigned)entities, (unsigned)n, (unsigned)(written(ts) - before), (unsigned)want);
		total += written(ts) - before;
	}
	tickfix_close();
	return total;
}

/* The presence entries written for a snapshot are its entries, whatever the entity numbers of the store. */
static void entries_not_entity_numbers(void)
{
	uint64_t narrow = run(2048u, true);
	uint64_t wide = run(8192u, true);

	(void)printf("presence entries written for %u snapshots: %llu at 2048 entity numbers, %llu at 8192\n",
	             (unsigned)SNAPSHOTS, (unsigned long long)narrow, (unsigned long long)wide);
	TEST_CHECK(narrow == wide && narrow != 0u);
}

/* A snapshot that is not kept writes none, and a store without presence writes none. */
static void nothing_else_is_written(void)
{
	kpnp_tickstore *ts = store_open(2048u, true);
	uint64_t before;

	snapshot(ts, 1u, PRESENT, true);
	before = written(ts);
	snapshot(ts, 2u, PRESENT, false);
	TEST_CHECK(written(ts) == before);
	tickfix_close();
	TEST_CHECK(run(2048u, false) == 0u);
}

TEST_LIST = {
	{"entries_not_entity_numbers", entries_not_entity_numbers},
	{"nothing_else_is_written", nothing_else_is_written},
	{NULL, NULL}
};
