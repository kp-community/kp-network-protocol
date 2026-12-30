/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The fuzz target of the demo player (kpnp/kpnp.h, 13): the input is a control byte and the bytes of a demo file, fed
   in the pieces the control byte chooses, with the events taken as it chooses, and the file's end given or not. The
   rules are worked out apart from the player:
     - every result is one kpnp/kpnp.h lists for its call, and kpnp_demo_player_feed sets *taken on every return and
       takes at most what it is given;
     - the progress rule: a feed that takes nothing of a file that is not all taken leaves an event to take, unless
       play has ended; so a caller that takes events always gets the whole file fed;
     - play ends with exactly one KPNP_CEV_CLOSED, the last event, by_peer 1 for a peer's close and 0 for every other
       cause, a KPNP_CEV_DIAGNOSTIC for its code just before it, and demo_time never falls; nothing comes after it;
     - the end is the one kpnp_demo_begin and kpnp_demo_next find over the same bytes: a file they refuse is refused
       (KPNP_DIAG_DEMO_REFUSED, or KPNP_DIAG_DEMO_ORDER for a first two records not of kinds 1 and 2); one they walk
       to a record of kind 5, to its end or to a malformed header is played to the same end, unless play ended
       earlier for a reason the walk cannot see (a protocol error of a message, a record beyond a limit the player
       holds lower, a limit the player cannot play under, an extension the library lacks that takes a block, a CLOSE,
       the allocator); play never ends as a cut file or a broken one where the walk does not;
     - KPNP_CAUSE_FAULT only when the allocator refused a request (found by a feed, which returns KPNP_E_NOMEM, or
       while kpnp_demo_player_next_event plays on, which no feed returns), and then every allocation is given back;
     - the allocator is asked for no more than the player took at create and the level arena's budget.

   Bit 5 of the control byte gives the player a list of two extensions, one with a block (4.7): a file whose server
   activates it plays its messages, and every rule above holds as it does for a player with none.

   The same entry point is linked into the libFuzzer binary fuzz_demoplay (clang-fuzz) and into the smoke test every
   preset runs (fuzz_smoke_main.c). A broken rule aborts, which the fuzzer reports as a crash. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define FUZZ_TARGET "fuzz_demoplay"
#include "fuzz_check.h"
#include "kpnp/codec/demofmt.h"
#include "kpnp/diag.h"
#include "kpnp/kpnp.h"
#include "kpnp_test_alloc.h"

#define SMALL 65536u
#define LEVEL_BUDGET 262144u
#define MAX_FEEDS 100000u
#define SEEDS 64u /* the seeds the smoke run goes through first, with room for more */

static kpnp_test_alloc g_alloc;
static kpnp_ext_offer g_list[2];

/* The pieces the file is fed in, chosen by the low bits of the control byte. */
static const size_t chunks[8] = {1u, 3u, 7u, 61u, 509u, 4096u, 65536u, SIZE_MAX};

/* What the player gave of its end. */
typedef struct ending {
	bool closed;
	uint32_t cause;
	uint32_t by_peer;
	uint64_t reason;
	uint32_t close_diag;
	uint32_t prev_kind; /* the kind of the event before it */
	uint32_t prev_diag;
} ending;

typedef struct taker {
	kpnp_demo_player *p;
	ending end;
	uint64_t last_time;
	uint32_t last_kind;
	uint32_t last_diag;
	bool nomem;    /* a feed returned KPNP_E_NOMEM, or the allocator refused a request */
	bool fed_all;  /* the whole file was taken */
} taker;

static void config(kpnp_limits *lim, kpnp_demo_player_config *cfg)
{
	memset(lim, 0, sizeof *lim);
	lim->size = (uint32_t)sizeof *lim;
	lim->max_table_bytes = SMALL;
	lim->max_manifest = SMALL;
	lim->max_entities = 2048u;
	lim->max_classes = 256u;
	lim->max_tables = 64u;
	lim->max_table_entries = 65536u;
	lim->history = 32u;
	lim->max_parts = 32u;
	memset(cfg, 0, sizeof *cfg);
	cfg->size = (uint32_t)sizeof *cfg;
	cfg->limits = lim;
	cfg->alloc = &g_alloc.port;
	cfg->level_arena_budget = LEVEL_BUDGET;
}

/* Takes every event the player gives; the rules about events. */
static size_t take_events(taker *t)
{
	size_t got = 0u;

	for (;;) {
		kpnp_client_event ev;
		kpnp_result r;

		memset(&ev, 0, sizeof ev);
		ev.size = (uint32_t)sizeof ev;
		r = kpnp_demo_player_next_event(t->p, &ev);
		CHECK(r == KPNP_OK || r == KPNP_EMPTY || r == KPNP_E_CLOSED);
		if (r != KPNP_OK) {
			CHECK(r != KPNP_E_CLOSED || t->end.closed);
			return got;
		}
		CHECK(!t->end.closed);
		CHECK(ev.demo_time.v >= t->last_time);
		t->last_time = ev.demo_time.v;
		got++;
		if (ev.kind == KPNP_CEV_CLOSED) {
			t->end.closed = true;
			t->end.cause = ev.u.closed.cause;
			t->end.by_peer = ev.u.closed.by_peer;
			t->end.reason = ev.u.closed.reason.v;
			t->end.close_diag = ev.u.closed.summary->close_diag;
			t->end.prev_kind = t->last_kind;
			t->end.prev_diag = t->last_diag;
		}
		t->last_kind = ev.kind;
		t->last_diag = ev.kind == KPNP_CEV_DIAGNOSTIC ? ev.u.diagnostic.diag : 0u;
	}
}

/* ---- the walk the end is compared with ---- */

/* How the container walk over the whole input ends. */
typedef enum walk_end { WALK_REFUSED, WALK_EOF, WALK_CUT, WALK_BROKEN } walk_end;

static walk_end walk_of(kpnp_span file)
{
	kpnp_demo_iter it;
	kpnp_demo_record rec;

	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	if (kpnp_demo_begin(&it, file) != KPNP_OK) {
		return WALK_REFUSED;
	}
	for (;;) {
		kpnp_result r;

		memset(&rec, 0, sizeof rec);
		rec.size = (uint32_t)sizeof rec;
		r = kpnp_demo_next(&it, &rec);
		if (r == KPNP_E_RANGE) {
			return WALK_REFUSED;
		}
		if (r != KPNP_OK) {
			break;
		}
	}
	CHECK(it.end != KPNP_DEMO_RUNNING);
	return it.end == KPNP_DEMO_EOF ? WALK_EOF : (it.end == KPNP_DEMO_CUT ? WALK_CUT : WALK_BROKEN);
}

/* What every end looks like, whatever the file: one cause with its by_peer and reason, the diagnostic that names it. */
static void check_shape(const ending *e, bool nomem)
{
	CHECK(e->closed);
	CHECK(e->by_peer == (e->cause == KPNP_CAUSE_PEER ? 1u : 0u));
	CHECK(e->cause != KPNP_CAUSE_FAULT || nomem);
	if (e->close_diag != 0u) {
		CHECK(e->prev_kind == KPNP_CEV_DIAGNOSTIC && e->prev_diag == e->close_diag);
	}
	if (e->cause == KPNP_CAUSE_DEMO) {
		CHECK(e->reason == 0u);
		CHECK(e->close_diag == 0u || e->close_diag == KPNP_DIAG_DEMO_CUT || e->close_diag == KPNP_DIAG_DEMO_BROKEN ||
		      e->close_diag == KPNP_DIAG_DEMO_EXT || e->close_diag == KPNP_DIAG_DEMO_LIMIT);
	}
	CHECK(e->cause != KPNP_CAUSE_PROTOCOL || e->close_diag != 0u);
}

/* The end the player gave against the walk's: a file the walk refuses is refused, and an end of the file's own kind
   is the one the walk found; any other end is for a reason of a message the walk does not look at. */
static void check_end(const ending *e, walk_end w, bool nomem)
{
	check_shape(e, nomem);
	if (w == WALK_REFUSED) { /* no signature, or kpnp_demo_next's KPNP_E_RANGE: the first two records' kinds */
		CHECK(e->cause == KPNP_CAUSE_PROTOCOL &&
		      (e->close_diag == KPNP_DIAG_DEMO_REFUSED || e->close_diag == KPNP_DIAG_DEMO_ORDER));
	} else if (e->cause == KPNP_CAUSE_DEMO && e->close_diag == 0u) {
		CHECK(w == WALK_EOF);
	} else if (e->cause == KPNP_CAUSE_DEMO && e->close_diag == KPNP_DIAG_DEMO_CUT) {
		CHECK(w == WALK_CUT);
	} else if (e->cause == KPNP_CAUSE_DEMO && e->close_diag == KPNP_DIAG_DEMO_BROKEN) {
		CHECK(w == WALK_BROKEN);
	}
}

/* One piece of the file to the player; true while the file goes on. The results are the lists of kpnp/kpnp.h. */
static bool feed_piece(taker *t, kpnp_span piece, size_t *taken)
{
	kpnp_result r;

	*taken = (size_t)-1;
	r = kpnp_demo_player_feed(t->p, piece, taken);
	CHECK(*taken <= piece.n);
	CHECK(r == KPNP_OK || r == KPNP_E_PROTOCOL || r == KPNP_E_LIMIT || r == KPNP_E_CLOSED || r == KPNP_E_NOMEM);
	t->nomem = t->nomem || r == KPNP_E_NOMEM;
	if (r == KPNP_E_CLOSED) {
		CHECK(*taken == 0u);
		return false;
	}
	return true;
}

/* The file fed in pieces of chunk; the events taken after each piece when each, and whenever feed takes nothing: a
   feed that takes nothing leaves an event to take (the progress rule), or play has ended. */
static void feed_all(taker *t, kpnp_span file, size_t chunk, bool each)
{
	size_t at = 0u;
	size_t feeds = 0u;

	while (at < file.n && feeds++ < MAX_FEEDS) {
		size_t give = file.n - at < chunk ? file.n - at : chunk;
		size_t taken = 0u;

		if (!feed_piece(t, kpnp_span_of(file.p + at, give), &taken)) {
			return;
		}
		at += taken;
		if (each || taken == 0u) {
			size_t got = take_events(t);

			CHECK(taken != 0u || got != 0u || t->end.closed);
		}
	}
	t->fed_all = at == file.n;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

/* The smoke run (KPNP_FUZZ_SPARSE) gives the target 200000 inputs after the seeds, and each one creates a player,
   which takes some 570 KB from the allocator at create (its record buffer and the client's stores, sized by the
   limits): it takes the seeds (the first SEEDS calls) and then one input in 4, by a hash of its bytes. The fuzzer
   runs every input. */
static bool taken_by_smoke(const uint8_t *data, size_t size)
{
#ifdef KPNP_FUZZ_SPARSE
	static size_t calls;
	uint64_t h = UINT64_C(1469598103934665603);
	size_t i;

	for (i = 0u; i < size; i++) {
		h = (h ^ data[i]) * UINT64_C(1099511628211);
	}
	return calls++ < SEEDS || (h >> 20) % 4u == 0u;
#else
	(void)data;
	(void)size;
	return true;
#endif
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	kpnp_limits lim;
	kpnp_demo_player_config cfg;
	taker t;
	kpnp_span file;
	uint8_t ctrl;
	size_t created;
	bool finish;
	kpnp_result r;

	if (size == 0u || !taken_by_smoke(data, size)) {
		return 0;
	}
	ctrl = data[0];
	file = kpnp_span_of(data + 1, size - 1u);
	finish = (ctrl & 0x10u) != 0u;
	kpnp_test_alloc_init(&g_alloc, 0u, 0u);
	config(&lim, &cfg);
	if ((ctrl & 0x20u) != 0u) {
		memset(g_list, 0, sizeof g_list);
		g_list[0].size = g_list[1].size = (uint32_t)sizeof g_list[0];
		g_list[0].name = "KP_SEA_V1";
		g_list[0].needs_block = 1u;
		g_list[1].name = "KP_SEB_V1";
		cfg.ext = g_list;
		cfg.ext_count = 2u;
	}
	memset(&t, 0, sizeof t);
	r = kpnp_demo_player_create(&cfg, &t.p);
	CHECK(r == KPNP_OK && t.p != NULL);
	created = g_alloc.live_bytes;
	if ((ctrl & 0xC0u) != 0u) {
		/* an allocator that runs out: what the level arena asks for beyond the create-time figure fails */
		g_alloc.budget = created + (size_t)(ctrl >> 6) * 4096u - 4096u;
	}
	feed_all(&t, file, chunks[ctrl & 7u], (ctrl & 0x08u) != 0u);
	if (t.fed_all && finish) {
		r = kpnp_demo_player_finish(t.p);
		CHECK(r == KPNP_OK || r == KPNP_E_CLOSED);
		(void)take_events(&t);
		CHECK(t.end.closed); /* every file has its end by now */
	} else {
		(void)take_events(&t);
	}
	t.nomem = t.nomem || g_alloc.failed != 0u; /* create asked with no budget, so a refusal is play's */
	if (t.end.closed) {
		check_end(&t.end, walk_of(file), t.nomem);
	}
	CHECK(g_alloc.peak_bytes <= created + LEVEL_BUDGET + 4096u);
	kpnp_demo_player_destroy(t.p);
	CHECK(kpnp_test_alloc_clean(&g_alloc));
	return 0;
}
