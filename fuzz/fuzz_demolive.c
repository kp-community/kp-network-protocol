/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The fuzz target of playback equal to live (kpnp/kpnp.h, 13): a real server and a real client joined in memory
   (kpnp_test_live.h), driven by fuzzed operations while the client records its connection, and the recorded file
   played into a demo player in fuzzed pieces and cut at a fuzzed byte.

   Input layout:
     byte 0: config, below 16 (bits 0..1: the client's mtu, 600, 900, 1200 or 1392; bits 2..3: the chance a datagram
                     either way is lost, 0, 5, 10 or 20 per cent); an input whose first byte is 16 or more is none
     byte 1: bits 0..1: the chance a server datagram is given after the next, 0, 10, 25 or 40 per cent; bit 2: the
                     client keeps its table values (a recording can then start in a level); bits 3..5: how the file is
                     fed to the player (whole, or in pieces of 1, 7, 61, 509 or 4096 bytes); bit 6: the player's events
                     are taken after each piece
     byte 2: bits 0..3: the world's seed; bits 4..7: the cut: 0 plays the whole file only, n plays the file whole and
                     then its first n sixteenths
     rest:   operations, one byte each with its argument after it (the op table below): a tick of the world with its
             snapshot, an event sent reliably or not, a LEGACY unit (of a size of up to 30000 bytes), a table entry,
             a change of rate, the first LEVEL and the next ones, pumping, the start and the stop of the recording (a
             start after a stop records again into an empty file).

   The rules checked, each from kpnp/kpnp.h (the function or paragraph in brackets):
     - a recording that began (KPNP_OK) and that the file buffer held in full plays to the live client's events, one
       for one and with the bytes they carry, a snapshot's rows as a checksum, CONNECTED as the live client's, a start
       set as the client held its level, but for the snapshots the recording waited past and the client's own close,
       with the same events_dropped, a demo_time that is the client's time since the start, and one KPNP_CEV_CLOSED,
       cause KPNP_CAUSE_DEMO at the record of kind 5 [13, kpnp_demo_player_next_event]; the oracle is klive_judge of
       kpnp_test_live.c, which measures all of it on the live side and reads no code of the library;
     - whatever pieces the file is fed in, level changes included (the player plays no record while a snapshot
       event waits), feed never takes none while no event waits and play has not ended [kpnp_demo_player_feed], and
       nothing follows the CLOSED event;
     - the file cut at any byte plays the events the whole file's first records give and ends with one KPNP_CEV_CLOSED,
       cause KPNP_CAUSE_DEMO with KPNP_DIAG_DEMO_CUT, or KPNP_CAUSE_PROTOCOL with KPNP_DIAG_DEMO_REFUSED for a cut
       inside the signature [13, REQ-DEMO-003];
     - at the end both sides and the player are destroyed, and nothing is left allocated.

   The same entry point is linked into the libFuzzer binary fuzz_demolive (clang-fuzz) and into the smoke test every
   preset runs (fuzz_smoke_main.c). A broken rule aborts, which the fuzzer reports as a crash. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define FUZZ_TARGET "fuzz_demolive"
#include "fuzz_check.h"
#include "kpnp/codec/demofmt.h"
#include "kpnp/diag.h"
#include "kpnp_test_alloc.h"
#include "kpnp_test_live.h"

#define MAX_INPUT 512u
#define MAX_OPS 48u
#define FILE_CAP (1u << 21)
#define UNIT_SIZES 8u
#define SEEDS 16u /* the seeds the smoke run goes through first, with room for more */

static klive g_l;
static klive_log g_live;
static klive_log g_play;
static klive_log g_full;
static klive_play_end g_end;
static uint8_t g_file[FILE_CAP];
static kpnp_test_alloc g_pair_alloc;
static kpnp_test_alloc g_play_alloc;
static kpnp_limits g_limits;

static const uint32_t g_mtu[4] = {600u, 900u, 1200u, 1392u};
static const uint32_t g_loss[4] = {0u, 5u, 10u, 20u};
static const uint32_t g_swap[4] = {0u, 10u, 25u, 40u};
static const size_t g_piece[8] = {0u, 1u, 7u, 61u, 509u, 4096u, 0u, 61u};
static const size_t g_unit[UNIT_SIZES] = {3u, 40u, 600u, 1500u, 4096u, 9000u, 20000u, 30000u};

typedef struct reader {
	const uint8_t *p;
	size_t n;
	size_t at;
} reader;

static uint8_t next(reader *r)
{
	return r->at < r->n ? r->p[r->at++] : 0u;
}

static bool pair_clean(void *ctx)
{
	return kpnp_test_alloc_clean(ctx) && kpnp_test_alloc_drain(ctx) == 0u;
}

static const krepl_alloc g_alloc = {&g_pair_alloc.port, pair_clean, &g_pair_alloc};

typedef struct state {
	bool level;     /* the first LEVEL was sent */
	bool started;   /* a recording began (the last one is judged) */
	bool stopped;
	uint32_t units; /* the units sent, for the fill */
} state;

/* A recording starts, or starts again after a stop (the file then holds the new one only). */
static void op_start(state *s)
{
	kpnp_result r;

	if (s->started && !s->stopped) {
		return;
	}
	r = klive_rec_start(&g_l, 0u);
	CHECK(r == KPNP_OK || r == KPNP_E_STATE);
	if (r == KPNP_OK) {
		s->started = true;
		s->stopped = false;
	}
}

static void op_stop(state *s)
{
	if (s->started && !s->stopped) {
		(void)klive_rec_stop(&g_l);
		s->stopped = true;
	}
}

static void op_level(state *s, uint8_t a)
{
	if (!s->level) {
		s->level = krepl_enter(&g_l.r) == KPNP_OK;
	} else {
		(void)krepl_level(&g_l.r, a % 4u == 0u ? 50000u : 0u);
	}
}

static void op_send(state *s, uint8_t op, uint8_t a)
{
	char text[4] = {'t', (char)('a' + a % 26u), '\0', '\0'};

	switch (op) {
	case 1:
		(void)klive_sound(&g_l, (a & 1u) != 0u);
		break;
	case 2:
		(void)klive_unit(&g_l, g_unit[a % UNIT_SIZES], (uint8_t)s->units++, (a & 0x80u) != 0u);
		break;
	case 3:
		(void)klive_table(&g_l, 1u + (a >> 5) % 3u, a % 32u, text);
		break;
	default:
		(void)klive_rate(&g_l, 20000u + 1000u * (uint64_t)(a % 50u));
		break;
	}
}

static void run_op(state *s, uint8_t op, uint8_t a)
{
	switch (op % 11u) {
	case 0:
		(void)klive_tick(&g_l);
		krepl_pump(&g_l.r, 1u);
		break;
	case 1:
	case 2:
	case 3:
	case 4:
		op_send(s, (uint8_t)(op % 11u), a);
		break;
	case 5:
		krepl_pump(&g_l.r, 1u + a % 16u);
		break;
	case 6:
		op_level(s, a);
		break;
	case 7:
		op_start(s);
		break;
	case 8:
		op_stop(s);
		break;
	default:
		(void)klive_tick(&g_l);
		(void)klive_tick(&g_l);
		krepl_pump(&g_l.r, 2u);
		break;
	}
}

static void play(size_t len, size_t piece, bool take_each, klive_log *out)
{
	klive_play_cfg pc;

	kpnp_test_alloc_init(&g_play_alloc, 0u, 0u);
	memset(&pc, 0, sizeof pc);
	pc.piece = piece;
	pc.take_each = take_each;
	pc.alloc = &g_play_alloc.port;
	pc.limits = &g_limits;
	klive_play(g_l.file, len, &pc, out, &g_end);
	CHECK(kpnp_test_alloc_clean(&g_play_alloc) && kpnp_test_alloc_drain(&g_play_alloc) == 0u);
	CHECK(g_end.created && !g_end.stuck && !g_end.late_events && out->end.closed_events == 1u);
}

static bool same(const klive_log *a, size_t i, const klive_log *b, size_t j)
{
	return a->ev[i].kind == b->ev[j].kind && a->ev[i].len == b->ev[j].len &&
	       memcmp(a->blob + a->ev[i].off, b->blob + b->ev[j].off, a->ev[i].len) == 0;
}

/* The file cut after cut sixteenths of its bytes: the whole file's first events, then a cut. */
static void judge_cut(unsigned cut, size_t piece, bool take_each)
{
	size_t len = g_l.file_n / 16u * cut;
	size_t i;

	play(len, piece, take_each, &g_play);
	if (len < KPNP_DEMO_SIGNATURE_LEN) {
		CHECK(g_play.end.cause == KPNP_CAUSE_PROTOCOL && g_play.end.diag == KPNP_DIAG_DEMO_REFUSED);
		return;
	}
	CHECK(g_play.end.cause == KPNP_CAUSE_DEMO && g_play.end.diag == KPNP_DIAG_DEMO_CUT && g_play.end.by_peer == 0u);
	CHECK(g_play.n <= g_full.n);
	for (i = 0u; i + 1u < g_play.n; i++) {
		if (!same(&g_play, i, &g_full, i)) {
			(void)fprintf(stderr, "%s: cut %u of 16 (%lu of %lu bytes): event %lu is kind %lu, the whole file's kind %lu\n",
			              FUZZ_TARGET, cut, (unsigned long)len, (unsigned long)g_l.file_n, (unsigned long)i,
			              (unsigned long)g_play.ev[i].kind, (unsigned long)g_full.ev[i].kind);
		}
		CHECK(same(&g_play, i, &g_full, i));
	}
}

static void judge(size_t piece, bool take_each, unsigned cut)
{
	const char *why;

	klive_player_limits(&g_l, &g_limits);
	play(g_l.file_n, piece, take_each, &g_play);
	why = klive_judge(&g_l, &g_play, &g_end, KLIVE_STOPPED);
	if (why != NULL) {
		(void)fprintf(stderr, "%s: %s\n", FUZZ_TARGET, why);
	}
	CHECK(why == NULL);
	if (cut != 0u) {
		memcpy(&g_full, &g_play, sizeof g_full);
		judge_cut(cut, piece, take_each);
	}
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

/* The smoke run (KPNP_FUZZ_SPARSE) gives the target 200000 inputs after the seeds, each of which would run a server, a
   client, a recording and a player: it takes the seeds (the first SEEDS calls) and then one input in 64, by a hash of
   its bytes. The fuzzer runs every input. */
static bool taken_by_smoke(const uint8_t *data, size_t size)
{
#ifdef KPNP_FUZZ_SPARSE
	static size_t calls;
	uint64_t h = UINT64_C(1469598103934665603);
	size_t i;

	for (i = 0u; i < size; i++) {
		h = (h ^ data[i]) * UINT64_C(1099511628211);
	}
	return calls++ < SEEDS || (h >> 20) % 64u == 0u;
#else
	(void)data;
	(void)size;
	return true;
#endif
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	klive_cfg cfg;
	reader r;
	state s;
	size_t ops;

	if (size < 3u || size > MAX_INPUT || data[0] >= 16u || !taken_by_smoke(data, size)) {
		return 0;
	}
	memset(&cfg, 0, sizeof cfg);
	cfg.mtu = g_mtu[data[0] & 3u];
	cfg.loss_pct = g_loss[(data[0] >> 2) & 3u];
	cfg.swap_pct = g_swap[data[1] & 3u];
	cfg.keep_values = (data[1] & 4u) != 0u;
	cfg.seed = data[2] & 15u;
	cfg.alloc = &g_alloc;
	memset(&s, 0, sizeof s);
	kpnp_test_alloc_init(&g_pair_alloc, 0u, 0u);
	if (klive_open(&g_l, &cfg, &g_live, g_file, sizeof g_file) != KPNP_OK) {
		CHECK(klive_close(&g_l));
		return 0;
	}
	r.p = data + 3u;
	r.n = size - 3u;
	r.at = 0u;
	for (ops = 0u; ops < MAX_OPS && r.at < r.n; ops++) {
		uint8_t op = next(&r);

		run_op(&s, op, next(&r));
	}
	op_stop(&s);
	if (s.started && !g_l.file_full) {
		judge(g_piece[(data[1] >> 3) & 7u], (data[1] & 0x40u) != 0u, (unsigned)(data[2] >> 4));
	}
	CHECK(klive_close(&g_l));
	return 0;
}
