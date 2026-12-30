/* SPDX-License-Identifier: GPL-2.0-or-later */
/* perf.snap_cost: what the snapshot encoder (sm/kpnp_snapenc.h) does a tick for 64 clients on a classic level (RFC
   14.3): 600 entities present, 200 visible to each client, every client a snapshot every tick, each against the one
   before (acknowledged at once). The counted gates: with every client given the same visible entities, the entity
   rows decoded and the records computed a tick are those of one client, and so are the bytes the tick store
   compares beyond each client's player row (the record of a pair of rows is computed once a tick); with each
   client's own view, the rows decoded a tick are at most three for each entity present (a record from the
   base and one from zero). The records written and the
   bytes copied are printed for each scenario and pinned; the processor time a tick is printed (median and 99th
   percentile), not judged. With hold-back with a base (each client's own view at direct_max 400, at most four parts,
   so most snapshots rank): every record of a snapshot is encoded once at most, the records computed a snapshot being
   no more than those written straight into parts and those staged (placed, or tried and not placed; a removal is
   staged and not computed), with the memo and with the acknowledgement 2 snapshots late; with a memo that remembers
   nothing, a snapshot that ranks computes again what its direct path computed before the first record that did not
   fit, so at most twice what it staged.

   Then the scenarios of clients on different bases. Each client acknowledges 1 to 4 snapshots late (drawn from a
   seed, fixed for the client): the records computed a tick are at most the distinct pairs, over the clients, of an
   entity a client is due a record for (new to it, changed since its base, or with an "event" due) and the row its
   base holds for it, however many clients share the pair (with nothing held back, the rows of a base tick: one
   pair an entity a base tick); with every client given the same view, the rows decoded and the records computed
   are those of four clients, one at each lateness. The records written, the history entries and the bytes copied
   are pinned. Hold-back with a base at the part bodies of an mtu of 576 and
   of 1200 (559 and 1183 bytes) keeps the gates of direct_max 400. With a baseline for every entity present at the
   first tick, acknowledged: the baseline rows fetched do not grow with the clients that share them, and the first
   snapshots start records from baselines (their bytes, with and without, are printed). A world of 8192 entity
   numbers, 8191 present and every row changed each tick, with 16 and 64 clients seeing 200 each: the bound of the
   different bases holds, and hold-back keeps its work array. The bytes of a snapshot datagram (the body, the
   header and the SNAP frame head of each part) are printed for 1 and 8 clients. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "acutest.h"
#include "base/kpnp_bytes.h"
#include "codec/kpnp_rowpack.h"
#include "kpnp_test_rand.h"
#include "kpnp_test_result.h"
#include "kpnp_test_snapenc.h"

#define CLIENTS KC_MAX_CLIENTS
#define PRESENT 600u
#define VISIBLE 200u
#define EDICTS KC_MAX_EDICTS
#define TICKS 60u
#define BUDGET ((size_t)64 << 20)
/* The figures of the scenarios, pinned: a change to them is reviewed as a change of a hash is. */
#define SHARED_WRITTEN UINT64_C(11744)  /* records written for one client over the ticks */
#define SHARED_COPIED UINT64_C(143811)  /* and their bytes copied into parts */
#define OWN_WRITTEN UINT64_C(750988)    /* records written for 64 clients with their own views */
#define NOMEMO_ENCODED UINT64_C(706887) /* records computed for the ranked own views with no memo: a snapshot that
                                           ranks computes its direct path's records again, and this shows growth */
#define OWN_COPIED UINT64_C(9239516)

typedef struct cost {
	kpnp_snapenc_stats enc;
	uint64_t bytes_compared;
	uint64_t rows_read;    /* the rows the encoder read from the tick store */
	uint64_t player_bytes; /* the player rows compared, one a client a tick */
	uint64_t usec[TICKS];
} cost;

static uint64_t now_usec(void)
{
	clock_t c = clock();

	return c == (clock_t)-1 ? 0u : (uint64_t)c * 1000000u / (uint64_t)CLOCKS_PER_SEC;
}

static int by_value(const void *a, const void *b)
{
	uint64_t x = *(const uint64_t *)a;
	uint64_t y = *(const uint64_t *)b;

	return x < y ? -1 : (x > y ? 1 : 0);
}

/* TICKS ticks of the world; clients 0 to clients - 1 each make a snapshot a tick, with client 0's view when shared. */
static bool run(size_t clients, bool shared, cost *out)
{
	kts_config c = {BUDGET, CLIENTS, EDICTS, EDICTS, 16384u, (size_t)4 << 20};
	kc_world_config wc = {0x5EED0501u, CLIENTS, PRESENT, VISIBLE, EDICTS, {0}};
	static size_t prev[CLIENTS];
	kpnp_tickstore_stats t0;
	kpnp_tickstore_stats t1;
	kc_world *w;
	kts *t = NULL;
	unsigned step;
	bool ok = kts_open(&t, &c);

	TEST_CHECK_(ok, "the fixture opens");
	memset(out, 0, sizeof *out);
	memset(prev, 0, sizeof prev);
	w = ok ? kc_world_create(&wc) : NULL;
	TEST_CHECK(w != NULL);
	if (w == NULL) {
		TEST_CHECK(kts_close());
		return false;
	}
	kpnp_tickstore_stats_get(t->ts, &t0);
	for (step = 1u; step <= TICKS; step++) {
		uint64_t start;
		size_t i;

		kc_world_step(w);
		kts_world_tick(t, w);
		start = now_usec();
		for (i = 0u; i < clients; i++) {
			kpnp_snapenc_in in = kts_in(t, i, step, step - 1u);
			kpnp_snapenc_out o;
			size_t pb = 0u;

			kts_world_view(t, w, shared ? 0u : (uint32_t)i, &in);
			if (shared) {
				kpnp_view v;

				kc_world_view(w, (uint32_t)i, &v);
				memset(t->player, 0, sizeof t->player);
				CHECK_R(kpnp_bind_from_row(t->bind[KC_PLAYER], v.player_row, t->player), KPNP_OK);
			}
			in.has_last = step > 1u;
			in.last_tick = kpnp_tick_of(w->tick);
			CHECK_R(kpnp_snapenc_make(t->enc, t->ts, &in, &o), KPNP_OK);
			CHECK_R(kpnp_rowpack_size(in.player.cls, t->player, &pb), KPNP_OK);
			/* the store compares the player rows' bytes when the base's is as long */
			out->player_bytes += step > 1u && pb == prev[i] ? pb : 0u;
			prev[i] = pb;
		}
		out->usec[step - 1u] = now_usec() - start;
	}
	kpnp_tickstore_stats_get(t->ts, &t1);
	kpnp_snapenc_stats_get(t->enc, &out->enc);
	out->bytes_compared = t1.bytes_compared - t0.bytes_compared;
	out->rows_read = t1.rows_read - t0.rows_read;
	kc_world_destroy(w);
	TEST_CHECK(kts_close());
	return true;
}

static void report(const char *name, size_t clients, cost *c)
{
	qsort(c->usec, TICKS, sizeof c->usec[0], by_value);
	printf("%s, %llu clients: a tick %llu us median, %llu us 99th; a tick: rows decoded %llu, records computed %llu, "
	       "written %llu, bytes copied %llu, bytes compared %llu, rows read %llu\n",
	       name, (unsigned long long)clients, (unsigned long long)c->usec[TICKS / 2u],
	       (unsigned long long)c->usec[TICKS * 99u / 100u], (unsigned long long)(c->enc.rows_unpacked / TICKS),
	       (unsigned long long)(c->enc.records_encoded / TICKS), (unsigned long long)(c->enc.records_written / TICKS),
	       (unsigned long long)(c->enc.bytes_copied / TICKS), (unsigned long long)(c->bytes_compared / TICKS),
	       (unsigned long long)(c->rows_read / TICKS));
	printf("%s, %llu clients, in all: records written %llu, bytes copied %llu\n", name, (unsigned long long)clients,
	       (unsigned long long)c->enc.records_written, (unsigned long long)c->enc.bytes_copied);
}

/* The work of a tick does not grow with the clients that share a base tick. */
static void shared_base_work_is_one_clients(void)
{
	static cost one;
	static cost all;

	if (!run(1u, true, &one) || !run(CLIENTS, true, &all)) {
		return;
	}
	report("shared view", 1u, &one);
	report("shared view", CLIENTS, &all);
	TEST_CHECK(one.enc.records_encoded != 0u);
	TEST_CHECK_(all.enc.rows_unpacked == one.enc.rows_unpacked, "rows decoded %llu against %llu",
	            (unsigned long long)all.enc.rows_unpacked, (unsigned long long)one.enc.rows_unpacked);
	TEST_CHECK(all.enc.records_encoded == one.enc.records_encoded);
	TEST_CHECK_(all.bytes_compared - all.player_bytes == one.bytes_compared - one.player_bytes,
	            "entity bytes compared %llu against %llu",
	            (unsigned long long)(all.bytes_compared - all.player_bytes),
	            (unsigned long long)(one.bytes_compared - one.player_bytes));
	TEST_CHECK(all.enc.records_written == CLIENTS * one.enc.records_written);
	TEST_CHECK(one.enc.records_written == SHARED_WRITTEN && one.enc.bytes_copied == SHARED_COPIED);
	TEST_CHECK(all.enc.held == 0u && all.enc.not_remembered == 0u);
}

/* Each client's own view: at most three rows decoded a tick for each entity present, whatever the clients. */
static void own_views_decode_at_most_the_world(void)
{
	static cost all;

	if (!run(CLIENTS, false, &all)) {
		return;
	}
	report("own views", CLIENTS, &all);
	TEST_CHECK_(all.enc.rows_unpacked <= (uint64_t)TICKS * PRESENT * 3u, "rows decoded %llu",
	            (unsigned long long)all.enc.rows_unpacked);
	TEST_CHECK(all.enc.held == 0u && all.enc.not_remembered == 0u);
	TEST_CHECK(all.enc.records_written == OWN_WRITTEN && all.enc.bytes_copied == OWN_COPIED);
}

/* Whether a snapshot with a base computed more records than it may (between the counts a and b): each once, written
   straight into its part or staged; with no memo (memo false), a snapshot that ranks computes again what its direct
   path computed, every one of which it stages, so twice what it staged at most. */
static bool computed_over(const kpnp_snapenc_stats *a, const kpnp_snapenc_stats *b, bool memo)
{
	uint64_t enc = b->records_encoded - a->records_encoded;
	uint64_t staged = b->records_staged - a->records_staged;
	uint64_t direct = b->records_direct - a->records_direct;

	return enc > direct + (memo ? staged : 2u * staged);
}

/* What run_ranked counts of its snapshots with a base: those that computed more records than they may
   (computed_over), those that staged removals, which are not computed, and those that computed again what their
   direct path computed (more records than they wrote straight into parts and staged: none with a memo). */
typedef struct ranked_seen {
	uint64_t over;
	uint64_t short_of;
	uint64_t again;
} ranked_seen;

/* Each client's own view, ranked within four parts of 400 bytes, the acknowledgement late snapshots late; the
   gates of hold-back with a base, a snapshot at a time. pool 0: the memo keeps no record. */
static bool run_ranked(size_t pool, unsigned late, cost *out, ranked_seen *seen)
{
	kts_config c = {BUDGET, CLIENTS, EDICTS, EDICTS, 16384u, pool};
	kc_world_config wc = {0x5EED0501u, CLIENTS, PRESENT, VISIBLE, EDICTS, {0}};
	kpnp_tickstore_stats t0;
	kpnp_tickstore_stats t1;
	kc_world *w;
	kts *t = NULL;
	unsigned step;
	bool ok = kts_open_work(&t, &c, EDICTS);

	TEST_CHECK_(ok, "the fixture opens");
	memset(out, 0, sizeof *out);
	memset(seen, 0, sizeof *seen);
	w = ok ? kc_world_create(&wc) : NULL;
	TEST_CHECK(w != NULL);
	if (w == NULL) {
		TEST_CHECK(kts_close());
		return false;
	}
	kpnp_tickstore_stats_get(t->ts, &t0);
	for (step = 1u; step <= TICKS; step++) {
		uint64_t start;
		size_t i;

		kc_world_step(w);
		kts_world_tick(t, w);
		start = now_usec();
		for (i = 0u; i < CLIENTS; i++) {
			kpnp_snapenc_in in = kts_in(t, i, step, step > late + 1u ? step - 1u - late : 0u);
			kpnp_snapenc_stats a;
			kpnp_snapenc_stats b;
			kpnp_snapenc_out o;

			kts_world_view(t, w, (uint32_t)i, &in);
			in.has_last = step > 1u;
			in.last_tick = kpnp_tick_of(w->tick);
			in.send.direct_max = 400u;
			kpnp_snapenc_stats_get(t->enc, &a);
			CHECK_R(kpnp_snapenc_make(t->enc, t->ts, &in, &o), KPNP_OK);
			kpnp_snapenc_stats_get(t->enc, &b);
			if (step > late + 1u) {
				uint64_t enc = b.records_encoded - a.records_encoded;
				uint64_t staged = b.records_staged - a.records_staged + b.records_direct - a.records_direct;

				seen->over += computed_over(&a, &b, pool != 0u) ? 1u : 0u;
				seen->short_of += enc < staged ? 1u : 0u;
				seen->again += enc > staged ? 1u : 0u;
			}
		}
		out->usec[step - 1u] = now_usec() - start;
	}
	kpnp_tickstore_stats_get(t->ts, &t1);
	kpnp_snapenc_stats_get(t->enc, &out->enc);
	out->bytes_compared = t1.bytes_compared - t0.bytes_compared;
	out->rows_read = t1.rows_read - t0.rows_read;
	kc_world_destroy(w);
	TEST_CHECK(kts_close());
	return true;
}

/* Hold-back with a base: no record encoded twice in a snapshot, with the memo and without, and with the
   acknowledgement 2 late. */
static void ranked_encodes_each_record_once(void)
{
	static cost memo;
	static cost none;
	static cost late2;
	ranked_seen seen;

	if (!run_ranked((size_t)4 << 20, 0u, &memo, &seen)) {
		return;
	}
	report("ranked own views", CLIENTS, &memo);
	printf("ranked own views: staged %llu, held %llu, events lost %llu, unranked %llu\n",
	       (unsigned long long)memo.enc.records_staged, (unsigned long long)memo.enc.held,
	       (unsigned long long)memo.enc.events_lost, (unsigned long long)memo.enc.unranked);
	TEST_CHECK_(seen.over == 0u && seen.again == 0u, "%llu snapshots computed more records than they placed",
	            (unsigned long long)seen.over);
	TEST_CHECK(memo.enc.held != 0u && memo.enc.unranked == 0u && memo.enc.records_staged != 0u);
	if (!run_ranked(0u, 0u, &none, &seen)) {
		return;
	}
	report("ranked own views, no memo", CLIENTS, &none);
	printf("ranked own views, no memo: %llu snapshots staged removals, which are not computed; %llu computed again "
	       "what their direct path computed; %llu records computed\n",
	       (unsigned long long)seen.short_of, (unsigned long long)seen.again,
	       (unsigned long long)none.enc.records_encoded);
	TEST_CHECK_(seen.over == 0u && none.enc.not_remembered != 0u, "no memo: %llu snapshots computed more than twice "
	            "what they staged", (unsigned long long)seen.over);
	TEST_CHECK_(none.enc.records_encoded == NOMEMO_ENCODED, "no memo: %llu records computed, pinned %llu",
	            (unsigned long long)none.enc.records_encoded, (unsigned long long)NOMEMO_ENCODED);
	TEST_CHECK(none.enc.records_written == memo.enc.records_written && none.enc.held == memo.enc.held);
	if (!run_ranked((size_t)4 << 20, 2u, &late2, &seen)) {
		return;
	}
	report("ranked own views, acknowledged 2 late", CLIENTS, &late2);
	printf("ranked own views, acknowledged 2 late: staged %llu, held %llu, events lost %llu\n",
	       (unsigned long long)late2.enc.records_staged, (unsigned long long)late2.enc.held,
	       (unsigned long long)late2.enc.events_lost);
	TEST_CHECK_(seen.over == 0u, "2 late: %llu snapshots computed more records than they placed",
	            (unsigned long long)seen.over);
	TEST_CHECK(late2.enc.held != 0u && late2.enc.unranked == 0u);
}

/* ---- clients on different bases, the mtu figures, baselines, 8192 entity numbers, bytes a datagram ---- */

#define LATE_MAX 4u
#define PAIRS ((size_t)CLIENTS * 256u) /* the pairs of the bound a tick holds */
#define WIDE 8192u             /* the entity numbers of the wide world */
#define WIDE_PRESENT (WIDE - 1u)
#define WIDE_SEEN 200u
#define WIDE_STEP 40u          /* client i sees 1 + 3 x (i mod 8), then every WIDE_STEP-th entity */
#define MEMO ((size_t)4 << 20)
/* The figures of the late acknowledgements, pinned as those above. An entity that a snapshot between the base and this
   one lacked is removed where the records once held it as the base has it: 4,381 fewer held, 403 more records written
   (removals count), 4,872 fewer entries (a removed entity has none); no snapshot was evicted and as many were made
   with no base (225) as before. */
#define LATE_WRITTEN UINT64_C(720121)
#define LATE_ENTRIES UINT64_C(767911)
#define LATE_COPIED UINT64_C(17463942)

/* A scenario: its clients, each acknowledging late[i] snapshots late (0: at once), and its world. */
typedef struct scen {
	size_t clients;
	bool shared;      /* every client sees the entities client 0 sees, with its own player row */
	bool one_player;  /* and client 0's player row too: every client of one base makes the same snapshot */
	bool wide;        /* the wide world: WIDE_PRESENT rows of kts_tick, every row changed a tick */
	bool baselines;   /* a baseline of every entity present at the first tick, acknowledged */
	bool bound;       /* count the records a tick may compute */
	size_t direct_max;
	size_t pool;
	unsigned late[CLIENTS];
} scen;

/* What a scenario did. */
typedef struct tally {
	kpnp_snapenc_stats enc;
	uint64_t entries;     /* history entries the store wrote */
	uint64_t evictions;   /* snapshots the store dropped at its budget */
	uint64_t no_base;     /* snapshots made with no base */
	uint64_t over;        /* snapshots with a base that computed more records than they may (computed_over) */
	uint64_t past_bound;  /* ticks that computed more records than the bound */
	uint64_t bound;       /* the bound, summed over the ticks */
	uint64_t marked;      /* the pairs marked, each client's counted, summed over the ticks */
	uint64_t first_bytes; /* the bodies of client 0's first snapshot */
	uint64_t first_from_baseline;
	uint64_t parts;
	uint64_t dgram_bytes; /* each part as a datagram: header, SNAP frame head and body */
} tally;

typedef struct scen_run {
	const scen *sc;
	kts *t;
	kc_world *w;
	tally *out;
} scen_run;

/* The pairs of the bound, this tick: an entity a client is due a record for, above the row its base holds for it (0:
   none). */
static uint64_t g_pair[PAIRS];
static size_t g_pairs;
static kpnp_entity g_wide_vis[CLIENTS][WIDE_SEEN];

/* The body bytes of a SNAP part in a datagram of mtu bytes, as delivery figures them: the header with an
   acknowledgement, the type and the length of the frame, and the body. */
static size_t body_max(size_t mtu)
{
	size_t room = mtu - KPNP_HEADER_WITH_ACK - kpnp_varint_size(KPNP_MSG_SNAP);
	size_t n = room - 1u;

	while (n > 0u && kpnp_varint_size(n) + n > room) {
		n--;
	}
	return n;
}

/* Each client 1 to LATE_MAX snapshots late, drawn from seed. */
static void seeded_lates(unsigned *late, size_t n, uint64_t seed)
{
	kpnp_test_rand r = kpnp_test_rand_seed(seed);
	size_t i;

	for (i = 0u; i < n; i++) {
		uint64_t v = kpnp_test_rand_next(&r);

		late[i] = 1u + (unsigned)(v % LATE_MAX);
	}
}

/* Client i's view of the wide world: clients i and i + 8 see the same entities, so pairs are shared. */
static void wide_views(void)
{
	uint32_t i;
	uint32_t k;

	for (i = 0u; i < CLIENTS; i++) {
		for (k = 0u; k < WIDE_SEEN; k++) {
			g_wide_vis[i][k] = kpnp_entity_of(1u + 3u * (i % 8u) + WIDE_STEP * k);
		}
	}
}

/* The fixture and the world of r->sc; false, with nothing left open, when either cannot be made. */
static bool scen_open(scen_run *r)
{
	const scen *sc = r->sc;
	size_t n = sc->wide ? WIDE : EDICTS;
	kts_config c = {BUDGET, CLIENTS, n, n, sc->wide ? 32768u : 16384u, sc->pool};
	kc_world_config wc = {0x5EED0501u, CLIENTS, PRESENT, VISIBLE, EDICTS, {0}};
	bool ok = kts_open_work(&r->t, &c, n);

	TEST_CHECK_(ok, "the fixture opens");
	r->w = ok && !sc->wide ? kc_world_create(&wc) : NULL;
	TEST_CHECK(!ok || sc->wide || r->w != NULL);
	if (!ok || (!sc->wide && r->w == NULL)) {
		TEST_CHECK(kts_close());
		return false;
	}
	TEST_CHECK(kpnp_snapenc_entities(r->t->enc) == n);
	if (sc->wide) {
		wide_views();
	}
	return true;
}

/* A baseline of each entity present in the world now, its rows as they are, declared 2, 3, ... and acknowledged. */
static void scen_baselines(kts *t, const kc_world *w)
{
	kpnp_rows rows;
	uint32_t decl = 1u;
	size_t e;

	kc_world_rows(w, &rows);
	for (e = 1u; e < rows.count && e < KC_MAX_EDICTS; e++) {
		const uint8_t *row = (const uint8_t *)rows.base + e * rows.stride;

		if (rows.class_of[e].v == 0u) {
			continue;
		}
		memset(t->row, 0, sizeof t->row);
		CHECK_R(kpnp_bind_from_row(t->bind[KC_ENTITY], row, t->row), KPNP_OK);
		decl++;
		TEST_CHECK(kts_baseline(t, kpnp_entity_of((uint32_t)e), kpnp_class_id_of(KC_ENTITY + 1u), t->row, decl));
	}
	t->decl_acked = decl;
}

/* The tick of step: the wide world's rows, frame = step + e, or the classic world's next. */
static void scen_tick(scen_run *r, unsigned step)
{
	if (r->sc->wide) {
		kts_tick(r->t, step, r->t->cls[KC_ENTITY + 1u], WIDE_PRESENT, step);
		return;
	}
	kc_world_step(r->w);
	if (r->sc->baselines && step == 1u) {
		scen_baselines(r->t, r->w);
	}
	kts_world_tick(r->t, r->w);
}

/* Client i's snapshot step of the tick, against the one it acknowledged. */
static kpnp_snapenc_in scen_in(scen_run *r, size_t i, unsigned step)
{
	unsigned late = r->sc->late[i];
	kpnp_snapenc_in in = kts_in(r->t, i, step, step > late + 1u ? step - 1u - late : 0u);

	in.has_last = step > 1u;
	in.send.direct_max = r->sc->direct_max;
	if (r->sc->wide) { /* the wide world has no kc_world */
		in.visible = g_wide_vis[r->sc->shared ? 0u : i];
		in.visible_count = WIDE_SEEN;
		in.last_tick = kpnp_tick_of(step - 1u);
		return in;
	}
	TEST_CHECK(r->w != NULL);
	if (r->w == NULL) {
		return in;
	}
	kts_world_view(r->t, r->w, r->sc->shared ? 0u : (uint32_t)i, &in);
	in.last_tick = kpnp_tick_of(r->w->tick);
	if (r->sc->shared && !r->sc->one_player) { /* client 0's entities, the client's own player row (as run()) */
		kpnp_view v;

		kc_world_view(r->w, (uint32_t)i, &v);
		memset(r->t->player, 0, sizeof r->t->player);
		CHECK_R(kpnp_bind_from_row(r->t->bind[KC_PLAYER], v.player_row, r->t->player), KPNP_OK);
	}
	return in;
}

/* The row base (NULL: none) holds for entity e, none (0) when it holds none; *j walks base's entries in rising
   order. */
static kpnp_tickstore_ref base_row(const kpnp_tickstore_snap *base, size_t *j, kpnp_entity e)
{
	kpnp_tickstore_ref none = {0u};

	if (base == NULL) {
		return none;
	}
	while (*j < base->count && base->entries[*j].e.v < e.v) {
		(*j)++;
	}
	return *j < base->count && base->entries[*j].e.v == e.v ? base->entries[*j].ref : none;
}

/* Whether entity e carries an "event" in the snapshot: given after the snapshot before (any, for the first). */
static bool event_due(const kts *t, kpnp_entity e, const kpnp_snapenc_in *in)
{
	uint64_t v = 0u;
	kpnp_tick at = kpnp_tick_of(0u);

	return kpnp_tickstore_event(t->ts, e, &v, &at) == KPNP_OK && (!in->has_last || at.v > in->last_tick.v);
}

/* The pairs of the snapshot of in: each entity the newest tick holds that is new to the client, changed since its
   base, or with an "event" due, with the row its base holds for it. */
static void mark_client(kts *t, const kpnp_snapenc_in *in)
{
	kpnp_tickstore_snap snap;
	bool has = in->acked.v != 0u && kpnp_tickstore_get(t->ts, in->client, in->acked, &snap) == KPNP_OK;
	size_t j = 0u;
	size_t k;

	for (k = 0u; k < in->visible_count; k++) {
		kpnp_entity e = in->visible[k];
		kpnp_tickstore_ref now;
		kpnp_tickstore_ref from;

		if (kpnp_tickstore_row_of(t->ts, e, &now) != KPNP_OK) {
			continue; /* not shown */
		}
		from = base_row(has ? &snap : NULL, &j, e);
		if (from.h != 0u && kpnp_tickstore_same(t->ts, from, now) && !event_due(t, e, in)) {
			continue; /* nothing to send */
		}
		TEST_CHECK(g_pairs < PAIRS);
		if (g_pairs < PAIRS) {
			g_pair[g_pairs++] = (uint64_t)e.v << 32 | from.h;
		}
	}
}

/* The records the tick computed (since a) against its distinct pairs, which are then forgotten. The target: the
   records computed a tick are at most the distinct (entity, base row) pairs. The encoder remembers a record by
   (entity, base row, new row, start, event); here every client of a tick has the same newest row, start and
   "event" for an entity, so the pair alone tells the records apart. The pairs marked, each client's counted, are
   summed too: a bound below them shows that clients shared pairs, so a tick computing a record for each client's
   pair would pass the bound. */
static void bound_tick(scen_run *r, const kpnp_snapenc_stats *a)
{
	kpnp_snapenc_stats b;
	uint64_t bound = 0u;
	size_t k;

	kpnp_snapenc_stats_get(r->t->enc, &b);
	qsort(g_pair, g_pairs, sizeof g_pair[0], by_value);
	for (k = 0u; k < g_pairs; k++) {
		bound += k == 0u || g_pair[k] != g_pair[k - 1u] ? 1u : 0u;
	}
	r->out->bound += bound;
	r->out->marked += g_pairs;
	r->out->past_bound += b.records_encoded - a->records_encoded > bound ? 1u : 0u;
	g_pairs = 0u;
}

/* Client i's snapshot step: made, its staged records judged, its parts counted as datagrams. */
static void scen_client(scen_run *r, size_t i, unsigned step)
{
	kpnp_snapenc_in in = scen_in(r, i, step);
	kpnp_snapenc_stats a;
	kpnp_snapenc_stats b;
	kpnp_snapenc_out o;
	size_t at = 0u;
	size_t p;

	if (r->sc->bound) {
		mark_client(r->t, &in);
	}
	kpnp_snapenc_stats_get(r->t->enc, &a);
	CHECK_R(kpnp_snapenc_make(r->t->enc, r->t->ts, &in, &o), KPNP_OK);
	kpnp_snapenc_stats_get(r->t->enc, &b);
	if (o.base.v != 0u && computed_over(&a, &b, r->sc->pool != 0u)) {
		r->out->over++;
	}
	r->out->no_base += o.base.v == 0u ? 1u : 0u;
	if (step == 1u && i == 0u) {
		r->out->first_bytes = o.parts != 0u ? o.part_end[o.parts - 1u] : 0u;
		r->out->first_from_baseline = b.from_baseline - a.from_baseline;
	}
	for (p = 0u; p < o.parts; p++) {
		size_t n = o.part_end[p] - at;

		r->out->dgram_bytes += KPNP_HEADER_WITH_ACK + kpnp_varint_size(KPNP_MSG_SNAP) + kpnp_varint_size(n) + n;
		at = o.part_end[p];
	}
	r->out->parts += o.parts;
}

/* TICKS ticks of sc; false when the fixture or the world could not be made. */
static bool scen_go(const scen *sc, tally *out)
{
	kpnp_tickstore_stats t0;
	kpnp_tickstore_stats t1;
	scen_run r;
	unsigned step;

	memset(out, 0, sizeof *out);
	g_pairs = 0u;
	r.sc = sc;
	r.out = out;
	if (!scen_open(&r)) {
		return false;
	}
	kpnp_tickstore_stats_get(r.t->ts, &t0);
	for (step = 1u; step <= TICKS; step++) {
		kpnp_snapenc_stats a;
		size_t i;

		scen_tick(&r, step);
		kpnp_snapenc_stats_get(r.t->enc, &a);
		for (i = 0u; i < sc->clients; i++) {
			scen_client(&r, i, step);
		}
		if (sc->bound) {
			bound_tick(&r, &a);
		}
	}
	kpnp_tickstore_stats_get(r.t->ts, &t1);
	kpnp_snapenc_stats_get(r.t->enc, &out->enc);
	out->entries = t1.entries_written - t0.entries_written;
	out->evictions = t1.evictions - t0.evictions;
	if (r.w != NULL) {
		kc_world_destroy(r.w);
	}
	TEST_CHECK(kts_close());
	return true;
}

static void scen_report(const char *name, const scen *sc, const tally *c)
{
	printf("%s, %llu clients: a tick: rows decoded %llu, records computed %llu (bound %llu, pairs marked %llu), "
	       "written %llu, bytes copied %llu, entries %llu\n",
	       name, (unsigned long long)sc->clients, (unsigned long long)(c->enc.rows_unpacked / TICKS),
	       (unsigned long long)(c->enc.records_encoded / TICKS), (unsigned long long)(c->bound / TICKS),
	       (unsigned long long)(c->marked / TICKS),
	       (unsigned long long)(c->enc.records_written / TICKS), (unsigned long long)(c->enc.bytes_copied / TICKS),
	       (unsigned long long)(c->entries / TICKS));
	printf("%s, %llu clients, in all: written %llu, entries %llu, copied %llu, held %llu, events lost %llu, "
	       "unranked %llu, staged %llu, not remembered %llu, from baselines %llu, baseline rows %llu, evictions %llu, "
	       "without a base %llu\n",
	       name, (unsigned long long)sc->clients, (unsigned long long)c->enc.records_written,
	       (unsigned long long)c->entries, (unsigned long long)c->enc.bytes_copied, (unsigned long long)c->enc.held,
	       (unsigned long long)c->enc.events_lost, (unsigned long long)c->enc.unranked,
	       (unsigned long long)c->enc.records_staged, (unsigned long long)c->enc.not_remembered,
	       (unsigned long long)c->enc.from_baseline, (unsigned long long)c->enc.baseline_rows,
	       (unsigned long long)c->evictions, (unsigned long long)c->no_base);
}

static void scen_init(scen *sc, size_t clients, size_t direct_max)
{
	memset(sc, 0, sizeof *sc);
	sc->clients = clients;
	sc->direct_max = direct_max;
	sc->pool = MEMO;
}

/* Clients on different bases, each its own view: the records computed a tick are within the bound. */
static void late_acks_within_the_bound(void)
{
	static scen sc;
	static tally own;

	scen_init(&sc, CLIENTS, body_max(1200u));
	sc.bound = true;
	seeded_lates(sc.late, CLIENTS, 0x5EED0502u);
	if (!scen_go(&sc, &own)) {
		return;
	}
	scen_report("own views, acknowledged 1 to 4 late", &sc, &own);
	TEST_CHECK_(own.past_bound == 0u, "%llu ticks computed more records than their bases are due",
	            (unsigned long long)own.past_bound);
	TEST_CHECK_(own.bound < own.marked, "bound %llu, pairs marked %llu: no pair shared",
	            (unsigned long long)own.bound, (unsigned long long)own.marked);
	TEST_CHECK(own.enc.not_remembered == 0u && own.over == 0u && own.enc.unranked == 0u);
	TEST_CHECK_(own.enc.records_written == LATE_WRITTEN && own.entries == LATE_ENTRIES &&
	                own.enc.bytes_copied == LATE_COPIED,
	            "written %llu, entries %llu, copied %llu", (unsigned long long)own.enc.records_written,
	            (unsigned long long)own.entries, (unsigned long long)own.enc.bytes_copied);
}

/* Clients on different bases, one view and one player row: the rows decoded and the records computed are those of
   one client a base. (Player rows of their own differ in size, so part 0's room, and with it what each client's
   snapshot holds back, would differ between clients of one base.) */
static void late_acks_shared_work_is_one_a_base(void)
{
	static scen all;
	static scen four;
	static tally a;
	static tally f;
	bool seen[LATE_MAX + 1u] = {false};
	unsigned i;

	scen_init(&all, CLIENTS, body_max(1200u));
	all.shared = true;
	all.one_player = true;
	seeded_lates(all.late, CLIENTS, 0x5EED0502u);
	for (i = 0u; i < CLIENTS; i++) {
		seen[all.late[i]] = true;
	}
	TEST_CHECK(seen[1] && seen[2] && seen[3] && seen[4]);
	scen_init(&four, LATE_MAX, body_max(1200u));
	four.shared = true;
	four.one_player = true;
	for (i = 0u; i < LATE_MAX; i++) {
		four.late[i] = i + 1u;
	}
	if (!scen_go(&all, &a) || !scen_go(&four, &f)) {
		return;
	}
	scen_report("shared view, acknowledged 1 to 4 late", &all, &a);
	scen_report("shared view, acknowledged 1 to 4 late", &four, &f);
	TEST_CHECK_(a.enc.rows_unpacked == f.enc.rows_unpacked, "rows decoded %llu against %llu",
	            (unsigned long long)a.enc.rows_unpacked, (unsigned long long)f.enc.rows_unpacked);
	TEST_CHECK(a.enc.records_encoded == f.enc.records_encoded && a.enc.not_remembered == 0u);
}

/* Hold-back with a base at the part bodies of an mtu of 576 and of 1200: the gates of direct_max 400. */
static void ranked_at_the_mtu_figures(void)
{
	static const size_t mtus[2] = {576u, 1200u};
	static scen sc;
	static tally memo;
	static tally none;
	size_t m;

	TEST_CHECK(body_max(576u) == 559u && body_max(1200u) == 1183u);
	for (m = 0u; m < 2u; m++) {
		char name[48];

		scen_init(&sc, CLIENTS, body_max(mtus[m]));
		(void)snprintf(name, sizeof name, "ranked own views, direct_max %u", (unsigned)sc.direct_max);
		if (!scen_go(&sc, &memo)) {
			return;
		}
		scen_report(name, &sc, &memo);
		TEST_CHECK_(memo.over == 0u, "%s: %llu snapshots computed more than they placed", name,
		            (unsigned long long)memo.over);
		/* every record fits at 1183 bytes: written straight into parts, none staged */
		TEST_CHECK(memo.enc.unranked == 0u && memo.enc.records_staged + memo.enc.records_direct != 0u);
		TEST_CHECK(memo.enc.held != 0u || memo.enc.records_staged == 0u);
		if (mtus[m] == 576u) { /* 4 parts of 559 bytes cannot carry every change: ranked, so staged */
			TEST_CHECK(memo.enc.held != 0u && memo.enc.records_staged != 0u);
		}
		sc.pool = 0u;
		if (!scen_go(&sc, &none)) {
			return;
		}
		TEST_CHECK_(none.over == 0u && none.enc.not_remembered != 0u, "%s, no memo: %llu over", name,
		            (unsigned long long)none.over);
		TEST_CHECK(none.enc.records_written == memo.enc.records_written && none.enc.held == memo.enc.held);
	}
}

/* Baselines in: the baseline rows fetched do not grow with the clients sharing them, and first snapshots start
   records from them. */
static void baselines_shared_and_used(void)
{
	static scen sc;
	static tally one;
	static tally all;
	static tally without;

	scen_init(&sc, 1u, body_max(1200u));
	sc.shared = true;
	sc.baselines = true;
	if (!scen_go(&sc, &one)) {
		return;
	}
	sc.clients = CLIENTS;
	if (!scen_go(&sc, &all)) {
		return;
	}
	sc.clients = 1u;
	sc.baselines = false;
	if (!scen_go(&sc, &without)) {
		return;
	}
	scen_report("shared view, baselines", &sc, &all);
	printf("first snapshot with no base: %llu bytes with baselines (%llu records from them), %llu without\n",
	       (unsigned long long)one.first_bytes, (unsigned long long)one.first_from_baseline,
	       (unsigned long long)without.first_bytes);
	TEST_CHECK_(all.enc.baseline_rows == one.enc.baseline_rows, "baseline rows %llu against %llu",
	            (unsigned long long)all.enc.baseline_rows, (unsigned long long)one.enc.baseline_rows);
	TEST_CHECK(one.first_from_baseline != 0u && one.enc.baseline_rows != 0u);
	TEST_CHECK(without.enc.from_baseline == 0u);
}

/* 8192 entity numbers, every row changed a tick, 16 and 64 clients on different bases: the bound holds, and
   hold-back with a base keeps its work array. */
static void wide_world_within_the_bound(void)
{
	static const size_t counts[2] = {16u, CLIENTS};
	static scen sc;
	static tally c;
	size_t k;

	for (k = 0u; k < 2u; k++) {
		scen_init(&sc, counts[k], body_max(1200u));
		sc.wide = true;
		sc.bound = true;
		seeded_lates(sc.late, CLIENTS, 0x5EED0504u);
		if (!scen_go(&sc, &c)) {
			return;
		}
		scen_report("8192 entity numbers, own views, acknowledged 1 to 4 late", &sc, &c);
		TEST_CHECK_(c.past_bound == 0u, "%llu clients: %llu ticks past the bound", (unsigned long long)counts[k],
		            (unsigned long long)c.past_bound);
		TEST_CHECK_(c.bound < c.marked, "%llu clients: bound %llu, pairs marked %llu: no pair shared",
		            (unsigned long long)counts[k], (unsigned long long)c.bound, (unsigned long long)c.marked);
		TEST_CHECK(c.enc.not_remembered == 0u && c.over == 0u && c.enc.unranked == 0u);
	}
}

/* The mean bytes of a snapshot datagram, and of a snapshot, at 1 and 8 clients: printed. */
static void bytes_per_snapshot_datagram(void)
{
	static scen sc;
	static tally c;
	size_t clients;

	for (clients = 1u; clients <= 8u; clients += 7u) {
		scen_init(&sc, clients, body_max(1200u));
		if (!scen_go(&sc, &c)) {
			return;
		}
		TEST_CHECK(c.parts != 0u && c.enc.snapshots != 0u);
		if (c.parts == 0u || c.enc.snapshots == 0u) {
			return;
		}
		printf("own views, %llu clients: %llu bytes a snapshot datagram, %llu a snapshot, %llu parts a snapshot "
		       "(times 1000)\n",
		       (unsigned long long)clients, (unsigned long long)(c.dgram_bytes / c.parts),
		       (unsigned long long)(c.dgram_bytes / c.enc.snapshots),
		       (unsigned long long)(c.parts * 1000u / c.enc.snapshots));
	}
}

TEST_LIST = {
	{"shared_base_work_is_one_clients", shared_base_work_is_one_clients},
	{"own_views_decode_at_most_the_world", own_views_decode_at_most_the_world},
	{"ranked_encodes_each_record_once", ranked_encodes_each_record_once},
	{"late_acks_within_the_bound", late_acks_within_the_bound},
	{"late_acks_shared_work_is_one_a_base", late_acks_shared_work_is_one_a_base},
	{"ranked_at_the_mtu_figures", ranked_at_the_mtu_figures},
	{"baselines_shared_and_used", baselines_shared_and_used},
	{"wide_world_within_the_bound", wide_world_within_the_bound},
	{"bytes_per_snapshot_datagram", bytes_per_snapshot_datagram},
	{NULL, NULL}
};
