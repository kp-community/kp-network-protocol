/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.demo_live: playback equals live (kpnp/kpnp.h, 13). A real server and a real client are joined in memory
   (kpnp_test_live.h), the client records its connection, and the file is played into a demo player: the events the
   player gives are the events the client gave, one for one, with the bytes they carry (a snapshot's rows as a
   checksum), the same events_dropped, CONNECTED with the live client's bytes, a start set with the level's events as
   the client held them, and a demo_time that is the client's time since the start. Recordings begin before the
   first LEVEL and in the middle of a level, with datagrams lost and swapped, across level changes, with units of
   tens of thousands of bytes; the file is fed in pieces of every size; every cut of a recording plays to its last
   whole record and ends in a cut (13); a CLOSE the connection ended with is not in the file, which ends with its
   record of kind 5; a recording that holds a CLOSE ends play as the peer's close. Public interface and test support
   only. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "kpnp/codec/control.h"
#include "kpnp/codec/demofmt.h"
#include "kpnp/codec/frame.h"
#include "kpnp/diag.h"
#include "kpnp/kpnp.h"
#include "kpnp_test_alloc.h"
#include "kpnp_test_demo.h"
#include "kpnp_test_live.h"

#define FILE_MAX (1u << 21)
#define MTU_SMALL 600u
#define RECORDS_MAX 8192u
#define TICK_SHORT 50000u /* a level tick shorter than the profile's */

static klive g_l;
static klive_log g_live;
static klive_log g_play;
static klive_log g_full;
static klive_play_end g_end;
static uint8_t g_file[FILE_MAX];
static uint8_t g_copy[FILE_MAX];
static kpnp_test_alloc g_pair_alloc;
static kpnp_test_alloc g_play_alloc;
static kpnp_limits g_limits;

static bool pair_clean(void *ctx)
{
	return kpnp_test_alloc_clean(ctx) && kpnp_test_alloc_drain(ctx) == 0u;
}

static const krepl_alloc g_alloc = {&g_pair_alloc.port, pair_clean, &g_pair_alloc};

static klive_cfg cfg_of(uint64_t seed, uint32_t loss, uint32_t swap, bool keep)
{
	klive_cfg c;

	memset(&c, 0, sizeof c);
	c.seed = seed;
	c.mtu = MTU_SMALL;
	c.loss_pct = loss;
	c.swap_pct = swap;
	c.keep_values = keep;
	c.alloc = &g_alloc;
	return c;
}

static void open_pair(const klive_cfg *c)
{
	kpnp_test_alloc_init(&g_pair_alloc, 0u, 0u);
	TEST_ASSERT(klive_open(&g_l, c, &g_live, g_file, sizeof g_file) == KPNP_OK);
}

/* The pair closed with nothing left allocated by either side. */
static void close_pair(void)
{
	TEST_CHECK(klive_close(&g_l));
}

/* n ticks of the world, each with its snapshot, and, in turn, the other things a server gives a client: an event
   sent reliably and not, a LEGACY unit of a few bytes, a table entry and a change of rate. */
static void run(size_t n)
{
	size_t i;

	for (i = 0u; i < n; i++) {
		char text[24];

		TEST_ASSERT(klive_tick(&g_l) == KPNP_OK);
		if (i % 3u == 0u) {
			TEST_CHECK(klive_sound(&g_l, i % 2u == 0u) == KPNP_OK);
		}
		if (i % 4u == 1u) {
			TEST_CHECK(klive_unit(&g_l, 20u + i, (uint8_t)i, i % 8u == 1u) == KPNP_OK);
		}
		if (i % 5u == 2u) {
			text[0] = 'm';
			text[1] = (char)('a' + i % 26u);
			text[2] = '\0';
			TEST_CHECK(klive_table(&g_l, KC_TABLE_MODELS, (uint32_t)i % 16u, text) == KPNP_OK);
		}
		if (i == 4u) {
			TEST_CHECK(klive_rate(&g_l, 40000u + i) == KPNP_OK);
		}
		krepl_pump(&g_l.r, 1u);
	}
}

/* bytes of n played into a player of its own allocator in pieces (0: whole); its events in g_play. True when every
   allocation was given back. */
static bool play_bytes(const uint8_t *bytes, size_t n, size_t piece, bool take_each)
{
	klive_play_cfg pc;

	klive_player_limits(&g_l, &g_limits);
	kpnp_test_alloc_init(&g_play_alloc, 0u, 0u);
	memset(&pc, 0, sizeof pc);
	pc.piece = piece;
	pc.take_each = take_each;
	pc.alloc = &g_play_alloc.port;
	pc.limits = &g_limits;
	klive_play(bytes, n, &pc, &g_play, &g_end);
	return kpnp_test_alloc_clean(&g_play_alloc) && kpnp_test_alloc_drain(&g_play_alloc) == 0u;
}

/* The recorded file played. */
static bool play_file(size_t piece, bool take_each)
{
	return play_bytes(g_l.file, g_l.file_n, piece, take_each);
}

static size_t count_kind(const klive_log *l, uint32_t kind)
{
	size_t n = 0u;
	size_t i;

	for (i = 0u; i < l->n; i++) {
		n += l->ev[i].kind == kind ? 1u : 0u;
	}
	return n;
}

/* Whether event i of a and event j of b are of one kind with the same bytes. */
static bool same_event_of(const klive_log *a, size_t i, const klive_log *b, size_t j)
{
	return a->ev[i].kind == b->ev[j].kind && a->ev[i].len == b->ev[j].len &&
	       memcmp(a->blob + a->ev[i].off, b->blob + b->ev[j].off, a->ev[i].len) == 0;
}

/* The player's events are the live client's, whatever the pieces the file was fed in. */
static void judge(unsigned flags, size_t piece, bool take_each)
{
	const char *why;

	TEST_CHECK_(play_file(piece, take_each), "the player left memory allocated (pieces of %u)", (unsigned)piece);
	why = klive_judge(&g_l, &g_play, &g_end, flags);
	TEST_CHECK_(why == NULL, "pieces of %u, each taken %d: %s", (unsigned)piece, take_each ? 1 : 0, why);
}

/* The pieces the file is fed in, and when the events are taken. */
static void judge_every_piece(unsigned flags)
{
	static const size_t pieces[] = {0u, 1u, 3u, 64u, 1000u, 4096u};
	size_t i;

	for (i = 0u; i < sizeof pieces / sizeof pieces[0]; i++) {
		judge(flags, pieces[i], true);
		judge(flags, pieces[i], false);
	}
}

/* The parts of each snapshot the file holds are those the client was given, in its order (klive_judge_parts). */
static void judge_parts(klive_parts_seen *seen)
{
	const char *pw = klive_judge_parts(&g_l, seen);

	TEST_CHECK_(pw == NULL, "%s", pw);
	TEST_CHECK_(seen->multi != 0u, "no snapshot of several parts was compared (%u compared)", (unsigned)seen->compared);
}

/* A recording from the connection's start (CONNECTED taken, no LEVEL yet) over a level and ten ticks, stopped. */
static void record_from_connected(const klive_cfg *c, size_t ticks)
{
	open_pair(c);
	TEST_ASSERT(klive_rec_start(&g_l, 0u) == KPNP_OK);
	TEST_ASSERT(krepl_enter(&g_l.r) == KPNP_OK);
	run(ticks);
	krepl_pump(&g_l.r, 3u);
	TEST_ASSERT(klive_rec_stop(&g_l) == KPNP_OK);
	TEST_ASSERT(!g_l.file_full);
}

/* 13: what the file holds of the live client's events, from the connection's start: a level, snapshots of several
   parts, events, units, table entries and a change of rate. */
static void from_the_connections_start(void)
{
	klive_cfg c = cfg_of(11u, 0u, 0u, false);
	klive_parts_seen seen;

	record_from_connected(&c, 24u);
	TEST_CHECK(g_live.n > 30u && g_live.diagnostics == 0u);
	judge_every_piece(KLIVE_STOPPED);
	judge_parts(&seen);
	TEST_CHECK(g_play.diagnostics == 0u);
	TEST_CHECK(count_kind(&g_play, KPNP_CEV_LEVEL) == 1u && count_kind(&g_play, KPNP_CEV_READY) == 1u);
	TEST_CHECK(count_kind(&g_play, KPNP_CEV_CLASS) == KC_CLASSES && count_kind(&g_play, KPNP_CEV_TABLE) == KC_TABLES);
	TEST_CHECK(count_kind(&g_play, KPNP_CEV_SNAPSHOT) >= 20u);
	TEST_CHECK(count_kind(&g_play, KPNP_CEV_EVENT) != 0u && count_kind(&g_play, KPNP_CEV_GAME_BYTES) != 0u);
	TEST_CHECK(count_kind(&g_play, KPNP_CEV_TABLE_SET) != 0u && count_kind(&g_play, KPNP_CEV_PARAM) != 0u);
	TEST_CHECK(g_end.dropped == 0u);
	close_pair();
}

/* 13: an event peeked is held while feed takes the next piece of the file, then taken: snapshots, events of a bound
   class, units and the rest are still the live client's, each at the time its peek gave, whatever the pieces. */
static void peek_holds_while_fed(void)
{
	static const size_t pieces[] = {1u, 64u, 4096u};
	klive_cfg c = cfg_of(11u, 0u, 0u, false);
	klive_play_cfg pc;
	size_t i;

	record_from_connected(&c, 24u);
	for (i = 0u; i < sizeof pieces / sizeof pieces[0]; i++) {
		const char *why;

		klive_player_limits(&g_l, &g_limits);
		kpnp_test_alloc_init(&g_play_alloc, 0u, 0u);
		memset(&pc, 0, sizeof pc);
		pc.piece = pieces[i];
		pc.take_each = true;
		pc.peek_each = true;
		pc.alloc = &g_play_alloc.port;
		pc.limits = &g_limits;
		klive_play(g_l.file, g_l.file_n, &pc, &g_play, &g_end);
		TEST_CHECK(kpnp_test_alloc_clean(&g_play_alloc) && kpnp_test_alloc_drain(&g_play_alloc) == 0u);
		TEST_CHECK_(!g_end.peek_wrong, "pieces of %u: a peek's time was not the event's", (unsigned)pieces[i]);
		why = klive_judge(&g_l, &g_play, &g_end, KLIVE_STOPPED);
		TEST_CHECK_(why == NULL, "pieces of %u: %s", (unsigned)pieces[i], why);
		TEST_CHECK(count_kind(&g_play, KPNP_CEV_SNAPSHOT) >= 20u && count_kind(&g_play, KPNP_CEV_EVENT) != 0u);
	}
	close_pair();
}

/* 13, 8.3: a recording that begins in the middle of a level (the client keeps its table values for it): the start
   set the file writes gives the events the live client gave for the level (its level, tables, classes and READY,
   each table entry as it stands, the server's rate), and what follows is the live client's, but for the snapshots
   the recording waited past for its first, which has no base. */
static void mid_level(void)
{
	klive_cfg c = cfg_of(23u, 0u, 0u, true);
	klive_parts_seen seen;

	open_pair(&c);
	TEST_ASSERT(krepl_enter(&g_l.r) == KPNP_OK);
	run(12u);
	TEST_ASSERT(klive_rec_start(&g_l, 0u) == KPNP_OK);
	run(24u);
	krepl_pump(&g_l.r, 3u);
	TEST_ASSERT(klive_rec_stop(&g_l) == KPNP_OK);
	TEST_CHECK(!g_l.file_full && g_live.diagnostics == 0u);
	judge_every_piece(KLIVE_STOPPED);
	judge_parts(&seen);
	TEST_CHECK(play_file(0u, true) && klive_start_set(&g_l, &g_play) >= 1u + KC_CLASSES + KC_TABLES);
	TEST_CHECK(count_kind(&g_play, KPNP_CEV_SNAPSHOT) >= 15u);
	close_pair();
}

/* The 8-byte word w of event i's bytes. */
static uint64_t word_of(const klive_log *l, size_t i, size_t w)
{
	uint64_t v = 0u;
	size_t k;

	for (k = 0u; k < 8u; k++) {
		v |= (uint64_t)l->blob[l->ev[i].off + 8u * w + k] << (8u * k);
	}
	return v;
}

/* The index of the first of the player's events from 1 to to of kind; SIZE_MAX when none. */
static size_t first_of(const klive_log *l, size_t to, uint32_t kind)
{
	size_t i;

	for (i = 1u; i < to; i++) {
		if (l->ev[i].kind == kind) {
			return i;
		}
	}
	return SIZE_MAX;
}

/* A recording begun in a level whose table entries were set twice and whose rate changed. */
static void record_mid_level_with_values(void)
{
	klive_cfg c = cfg_of(29u, 0u, 0u, true);

	open_pair(&c);
	TEST_ASSERT(krepl_enter(&g_l.r) == KPNP_OK);
	TEST_CHECK(klive_table(&g_l, KC_TABLE_MODELS, 3u, "one") == KPNP_OK);
	TEST_CHECK(klive_table(&g_l, KC_TABLE_MODELS, 3u, "two") == KPNP_OK);
	TEST_CHECK(klive_table(&g_l, KC_TABLE_SOUNDS, 0u, "a sound") == KPNP_OK);
	TEST_CHECK(klive_rate(&g_l, 45000u) == KPNP_OK);
	run(8u);
	TEST_ASSERT(klive_rec_start(&g_l, 0u) == KPNP_OK);
	run(8u);
	TEST_ASSERT(klive_rec_stop(&g_l) == KPNP_OK);
	TEST_ASSERT(play_file(0u, true));
}

/* 13 ("the table values as they are at that moment"), the client's keep_table_values: klive_judge holds the start
   set to the live client's level (each table entry with its latest value, the declarations and READY in their
   order, one PARAM with the latest rate); here, that it does so for a level whose entries were set twice. */
static void start_set_as_the_client_held_it(void)
{
	size_t pre;
	size_t sets = 0u;
	size_t param;
	size_t i;

	record_mid_level_with_values();
	TEST_CHECK(klive_judge(&g_l, &g_play, &g_end, KLIVE_STOPPED) == NULL);
	pre = klive_start_set(&g_l, &g_play);
	TEST_ASSERT(pre != 0u);
	TEST_CHECK(g_play.ev[1].kind == KPNP_CEV_LEVEL);
	for (i = 1u; i < 1u + pre; i++) {
		sets += g_play.ev[i].kind == KPNP_CEV_TABLE_SET ? 1u : 0u;
	}
	TEST_CHECK(sets >= 2u);
	param = first_of(&g_play, 1u + pre, KPNP_CEV_PARAM);
	/* run(8) changed the rate to 40004 after 45000; the PARAM carries both values */
	TEST_ASSERT(param != SIZE_MAX);
	TEST_CHECK(word_of(&g_play, param, 0u) == 40004u && word_of(&g_play, param, 2u) == 1u &&
	           word_of(&g_play, param, 3u) == 1u);
	close_pair();
}

/* The last of the live client's events before the recording began that is of kind; SIZE_MAX when none. */
static size_t last_live_of(uint32_t kind)
{
	size_t i;

	for (i = g_l.rec_from; i > 0u; i--) {
		if (g_live.ev[i - 1u].kind == kind) {
			return i - 1u;
		}
	}
	return SIZE_MAX;
}

/* 4.6 ("At every LEVEL it reads the value again, from the value as sent, with the tick length of that level"), 13:
   a recording begun in a level whose tick is longer than the interval the server sent in the level before, and
   before the server sends the new one. The live client's last PARAM showed the interval of the level before; the
   client now holds it as a whole tick of the new level, and so does the start set's PARAM, which plays after the
   start set's LEVEL. */
static void start_after_the_tick_grew(void)
{
	klive_cfg c = cfg_of(31u, 0u, 0u, true);
	uint64_t tick = krepl_profile()->level.tick_len.v;
	size_t live;
	size_t pre;
	size_t param;

	TEST_ASSERT(TICK_SHORT < tick);
	open_pair(&c);
	TEST_ASSERT(krepl_enter(&g_l.r) == KPNP_OK);
	TEST_ASSERT(krepl_level(&g_l.r, TICK_SHORT) == KPNP_OK);
	run(4u);
	TEST_ASSERT(krepl_level(&g_l.r, 0u) == KPNP_OK);
	TEST_ASSERT(klive_rec_start(&g_l, 0u) == KPNP_OK);
	run(4u);
	krepl_pump(&g_l.r, 3u);
	TEST_ASSERT(klive_rec_stop(&g_l) == KPNP_OK);
	live = last_live_of(KPNP_CEV_PARAM);
	TEST_ASSERT(live != SIZE_MAX);
	TEST_CHECK(word_of(&g_live, live, 1u) == TICK_SHORT && word_of(&g_live, live, 3u) == 1u);
	judge_every_piece(KLIVE_STOPPED);
	pre = klive_start_set(&g_l, &g_play);
	param = first_of(&g_play, 1u + pre, KPNP_CEV_PARAM);
	TEST_ASSERT(param != SIZE_MAX);
	TEST_CHECK_(word_of(&g_play, param, 1u) == tick, "the start set's interval is %llu",
	            (unsigned long long)word_of(&g_play, param, 1u));
	close_pair();
}

/* g_full as g_play with its events of kind dropped (all of them, or only the first when first_only). */
static void drop_events(uint32_t kind, bool first_only)
{
	size_t i;
	size_t n = 0u;
	bool dropped = false;

	memcpy(&g_full, &g_play, sizeof g_full);
	for (i = 0u; i < g_play.n; i++) {
		if (g_play.ev[i].kind == kind && !(first_only && dropped)) {
			dropped = true;
			continue;
		}
		g_full.ev[n++] = g_play.ev[i];
	}
	g_full.n = n;
}

static void expect_found(const char *what)
{
	TEST_CHECK_(klive_judge(&g_l, &g_full, &g_end, KLIVE_STOPPED) != NULL, "the judge passed %s", what);
}

/* The judge fails a player that differs from the live client in what it measures on the live side: CONNECTED's
   limits, a start set entry with another value, a PARAM with another rate, an event with another demo_time, no
   snapshot at all, and a wait for the second snapshot with no base where the first ends it. */
static void judge_finds_differences(void)
{
	size_t pre;
	size_t i;

	record_mid_level_with_values();
	TEST_ASSERT(klive_judge(&g_l, &g_play, &g_end, KLIVE_STOPPED) == NULL);
	pre = klive_start_set(&g_l, &g_play);
	memcpy(&g_full, &g_play, sizeof g_full);
	g_full.blob[g_full.ev[0].off] ^= 1u;
	expect_found("a CONNECTED with another mtu");
	memcpy(&g_full, &g_play, sizeof g_full);
	i = first_of(&g_full, 1u + pre, KPNP_CEV_TABLE_SET);
	TEST_ASSERT(i != SIZE_MAX && g_full.ev[i].len > 24u);
	g_full.blob[g_full.ev[i].off + 24u] ^= 1u;
	expect_found("a table entry with another value");
	memcpy(&g_full, &g_play, sizeof g_full);
	i = first_of(&g_full, 1u + pre, KPNP_CEV_PARAM);
	TEST_ASSERT(i != SIZE_MAX);
	g_full.blob[g_full.ev[i].off] ^= 1u;
	expect_found("a PARAM with another rate");
	memcpy(&g_full, &g_play, sizeof g_full);
	g_full.ev[g_full.n / 2u].time_us += 1u;
	g_full.ev[g_full.n / 2u + 1u].time_us += 1u;
	expect_found("events with another demo_time");
	drop_events(KPNP_CEV_SNAPSHOT, false);
	expect_found("a player that gives no snapshot");
	drop_events(KPNP_CEV_SNAPSHOT, true);
	expect_found("a recording that waits for the second snapshot with no base");
	close_pair();
}

/* 13: the same, with datagrams lost both ways and server datagrams given out of order: the recording is what the
   client was given, in the order it was given it, the reliable stream whole after its retransmissions. */
static void with_loss_and_swaps(void)
{
	klive_cfg c = cfg_of(37u, 12u, 25u, false);
	klive_cfg m = cfg_of(41u, 10u, 25u, true);
	klive_parts_seen seen;

	record_from_connected(&c, 40u);
	judge(KLIVE_STOPPED, 0u, true);
	judge(KLIVE_STOPPED, 97u, false);
	judge_parts(&seen);
	close_pair();
	open_pair(&m);
	TEST_ASSERT(krepl_enter(&g_l.r) == KPNP_OK);
	run(10u);
	TEST_ASSERT(klive_rec_start(&g_l, 0u) == KPNP_OK);
	run(40u);
	krepl_pump(&g_l.r, 5u);
	TEST_ASSERT(klive_rec_stop(&g_l) == KPNP_OK);
	judge(KLIVE_STOPPED, 0u, true);
	judge(KLIVE_STOPPED, 211u, false);
	judge_parts(&seen);
	close_pair();
}

/* 13, REQ-DEMO-019, -021, -022: the parts of a snapshot are in the file in the order the client was given them (a
   datagram delayed past the next gives a snapshot whose parts are out of their order), each part but the last in a
   record of its own, every record after the first of them with a time of 0, and the file plays to the snapshots the
   client held. */
static void parts_in_the_order_received(void)
{
	klive_cfg c = cfg_of(43u, 0u, 40u, false);
	klive_parts_seen seen;

	record_from_connected(&c, 30u);
	judge_parts(&seen);
	TEST_CHECK_(seen.unordered != 0u, "no snapshot of the file has its parts out of order (%u compared)",
	            (unsigned)seen.compared);
	judge(KLIVE_STOPPED, 0u, true);
	close_pair();
}

/* 13: units and events whose bytes are far above the delivery limits of the player's default store reach the player
   whole and in order: nothing is dropped by either. */
static void large_units(void)
{
	static const size_t sizes[] = {1100u, 4090u, 4100u, 9000u, 20000u, 30000u};
	klive_cfg c = cfg_of(47u, 0u, 0u, false);
	size_t i;
	size_t big = 0u;

	open_pair(&c);
	TEST_ASSERT(klive_rec_start(&g_l, 0u) == KPNP_OK);
	TEST_ASSERT(krepl_enter(&g_l.r) == KPNP_OK);
	for (i = 0u; i < sizeof sizes / sizeof sizes[0]; i++) {
		kpnp_result r = klive_unit(&g_l, sizes[i], (uint8_t)i, true);
		size_t tries;

		for (tries = 0u; r == KPNP_E_BUFFER && tries < 20u; tries++) {
			krepl_pump(&g_l.r, 5u);
			r = klive_unit(&g_l, sizes[i], (uint8_t)i, true);
		}
		TEST_ASSERT_(r == KPNP_OK, "a unit of %u bytes: result %d", (unsigned)sizes[i], (int)r);
		TEST_ASSERT(klive_tick(&g_l) == KPNP_OK);
		krepl_pump(&g_l.r, 4u);
	}
	krepl_pump(&g_l.r, 20u);
	TEST_ASSERT(klive_rec_stop(&g_l) == KPNP_OK);
	TEST_CHECK(!g_l.file_full);
	judge_every_piece(KLIVE_STOPPED);
	for (i = 0u; i < g_play.n; i++) {
		big += g_play.ev[i].kind == KPNP_CEV_GAME_BYTES && g_play.ev[i].len > 25000u ? 1u : 0u;
	}
	TEST_CHECK_(big == 1u, "%u events of 30000 bytes", (unsigned)big);
	TEST_CHECK(count_kind(&g_play, KPNP_CEV_GAME_BYTES) == sizeof sizes / sizeof sizes[0] && g_end.dropped == 0u);
	close_pair();
}

/* A recording over four levels, ten and then eight ticks each. */
static void record_level_changes(const klive_cfg *c)
{
	size_t i;

	open_pair(c);
	TEST_ASSERT(klive_rec_start(&g_l, 0u) == KPNP_OK);
	TEST_ASSERT(krepl_enter(&g_l.r) == KPNP_OK);
	run(10u);
	for (i = 0u; i < 3u; i++) {
		TEST_ASSERT(krepl_level(&g_l.r, i == 1u ? 50000u : 0u) == KPNP_OK);
		run(8u);
	}
	krepl_pump(&g_l.r, 3u);
	TEST_ASSERT(klive_rec_stop(&g_l) == KPNP_OK);
}

/* 7.1, 13, 8.1: levels follow each other in one recording; each level's snapshots are the live client's, and every
   snapshot event can be read when it is taken, whatever the pieces the file is fed in: the player plays no record
   while a snapshot event or the event of a record waits (kpnp.h, the demo player), so a LEVEL never runs past one
   and drops nothing the live client took. */
static void level_change_in_the_recording(void)
{
	klive_cfg c = cfg_of(53u, 0u, 0u, false);

	record_level_changes(&c);
	judge_every_piece(KLIVE_STOPPED);
	TEST_CHECK(count_kind(&g_play, KPNP_CEV_LEVEL) == 4u && count_kind(&g_play, KPNP_CEV_READY) == 4u);
	close_pair();
}

/* 8.1, 8.3, 13: a client with the least history (4.5), below the events a player's client can hold, and the file
   fed whole with its events taken only when feed takes less: each snapshot is still read from its event, since the
   player waits for it to be taken. */
static void small_history_fed_whole(void)
{
	klive_cfg c = cfg_of(57u, 0u, 0u, false);

	c.history = KPNP_HISTORY_MIN;
	record_level_changes(&c);
	judge(KLIVE_STOPPED, 0u, false);
	judge(KLIVE_STOPPED, 0u, true);
	TEST_CHECK(count_kind(&g_play, KPNP_CEV_SNAPSHOT) >= 30u);
	close_pair();
}

/* The recorded file copied with its first record's time set to first_time, its record of kind 5 given body, and
   tail after it; how many bytes. */
static size_t file_copy(uint64_t first_time, kpnp_span body, kpnp_span tail)
{
	kpnp_test_demo d;
	kpnp_demo_record r;
	size_t n = kpnp_test_demo_count(klive_file(&g_l));
	size_t i;

	kpnp_test_demo_init(&d, g_copy, sizeof g_copy);
	for (i = 0u; i < n; i++) {
		TEST_ASSERT(kpnp_test_demo_at(klive_file(&g_l), i, &r));
		kpnp_test_demo_record(&d, r.kind, i == 0u ? first_time : r.time_us,
		                      r.kind == KPNP_DEMO_KIND_END ? body : r.body);
	}
	TEST_ASSERT(!d.failed && tail.n <= sizeof g_copy - d.len);
	if (tail.n != 0u) {
		memcpy(g_copy + d.len, tail.p, tail.n);
	}
	return d.len + tail.n;
}

/* 13, 5.6, REQ-DEMO-005: the server's CLOSE ends the live client's connection with the cause PEER (by_peer 1) and
   the recording with its record of kind 5, taken after the CLOSED event; the player gives every event before it and
   ends with the cause DEMO, reason 0, by_peer 0, diag 0: the file does not hold the CLOSE. A record of kind 5 ends
   play whatever its body, and the bytes after it are ignored. */
static void peer_close_ends_the_file(void)
{
	static const char tail[] = "\x04\x00\x07 bytes after the end";
	klive_cfg c = cfg_of(59u, 0u, 0u, false);
	size_t n;
	size_t pieces;

	open_pair(&c);
	TEST_ASSERT(klive_rec_start(&g_l, 0u) == KPNP_OK);
	TEST_ASSERT(krepl_enter(&g_l.r) == KPNP_OK);
	run(10u);
	TEST_ASSERT(klive_server_close(&g_l, KPNP_CLOSE_RESTART, "map change") == KPNP_OK);
	krepl_pump(&g_l.r, 30u);
	(void)klive_rec_stop(&g_l);
	TEST_CHECK(g_live.end.has_closed && g_live.end.cause == KPNP_CAUSE_PEER && g_live.end.by_peer == 1u &&
	           g_live.end.reason == KPNP_CLOSE_RESTART);
	TEST_CHECK(g_live.end.text_n == 10u && memcmp(g_live.end.text, "map change", 10u) == 0);
	judge(KLIVE_STOPPED, 0u, true);
	TEST_CHECK(g_play.end.cause == KPNP_CAUSE_DEMO && g_play.end.by_peer == 0u && g_play.end.reason == 0u &&
	           g_play.end.diag == 0u && g_play.end.text_n == 0u);
	memcpy(&g_full, &g_play, sizeof g_full);
	n = file_copy(0u, kpnp_span_of("a body", 6u), kpnp_span_of(tail, sizeof tail - 1u));
	for (pieces = 0u; pieces < 2u; pieces++) {
		TEST_CHECK(play_bytes(g_copy, n, pieces == 0u ? 0u : 5u, pieces != 0u));
		TEST_CHECK(klive_judge(&g_l, &g_play, &g_end, KLIVE_STOPPED) == NULL);
		TEST_CHECK(g_play.n == g_full.n && g_end.first_error == KPNP_OK && !g_end.late_events);
	}
	close_pair();
}

/* A file made from the recorded one: its records but the last (kind 5), then a record of kind 4 holding the CLOSE
   with reason and text, then the record of kind 5 unless with_end is false. */
static size_t file_with_close(uint64_t reason, const char *text, bool with_end, uint8_t *out, size_t cap)
{
	kpnp_test_demo d;
	kpnp_demo_record r;
	uint8_t body[300];
	size_t len = 0u;
	kpnp_close m;
	kpnp_test_msg msg;
	size_t n = kpnp_test_demo_count(klive_file(&g_l));
	size_t i;

	kpnp_test_demo_init(&d, out, cap);
	for (i = 0u; i + 1u < n; i++) {
		TEST_ASSERT(kpnp_test_demo_at(klive_file(&g_l), i, &r));
		kpnp_test_demo_record(&d, r.kind, r.time_us, r.body);
	}
	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	m.reason = kpnp_close_reason_of(reason);
	m.text = kpnp_span_of(text, strlen(text));
	TEST_ASSERT(kpnp_close_write(&m, kpnp_mspan_of(body, sizeof body), &len) == KPNP_OK);
	msg.type.v = KPNP_MSG_CLOSE;
	msg.body = kpnp_span_of(body, len);
	kpnp_test_demo_msgs(&d, 4u, 10000u, &msg, 1u);
	if (with_end) {
		kpnp_test_demo_end(&d, 1000u);
	}
	TEST_ASSERT(!d.failed);
	return d.len;
}

/* 13, 5.6: a CLOSE in a record of kind 4 ends play as it ends a client: the cause PEER, by_peer 1, the reason and
   the text the client gives for the same CLOSE, after every event the file holds before it; nothing follows. */
static void close_in_the_file_is_a_peer_close(void)
{
	klive_cfg c = cfg_of(61u, 0u, 0u, false);
	klive_closed live_close;
	size_t n;
	size_t pieces;

	open_pair(&c);
	TEST_ASSERT(klive_rec_start(&g_l, 0u) == KPNP_OK);
	TEST_ASSERT(krepl_enter(&g_l.r) == KPNP_OK);
	run(10u);
	krepl_pump(&g_l.r, 3u);
	TEST_ASSERT(klive_server_close(&g_l, KPNP_CLOSE_REMOVED, "kicked for the test") == KPNP_OK);
	krepl_pump(&g_l.r, 30u);
	(void)klive_rec_stop(&g_l);
	live_close = g_live.end;
	TEST_ASSERT(live_close.has_closed && live_close.cause == KPNP_CAUSE_PEER && live_close.by_peer == 1u);
	n = file_with_close(KPNP_CLOSE_REMOVED, "kicked for the test", true, g_copy, sizeof g_copy);
	for (pieces = 0u; pieces < 2u; pieces++) {
		TEST_CHECK(play_bytes(g_copy, n, pieces == 0u ? 0u : 331u, pieces != 0u));
		TEST_CHECK(klive_judge(&g_l, &g_play, &g_end, 0u) == NULL);
		TEST_CHECK(g_play.end.closed_events == 1u && g_play.end.cause == KPNP_CAUSE_PEER && g_play.end.by_peer == 1u);
		TEST_CHECK(g_play.end.reason == live_close.reason && g_play.end.text_n == live_close.text_n);
		TEST_CHECK(live_close.text_n == 0u || memcmp(g_play.end.text, live_close.text, live_close.text_n) == 0);
		TEST_CHECK(g_play.end.diag == 0u && !g_end.late_events && !g_end.stuck);
	}
	/* a reason this library does not know is read as 1 by a client, and by the player */
	n = file_with_close(77u, "unknown reason", false, g_copy, sizeof g_copy);
	TEST_CHECK(play_bytes(g_copy, n, 0u, false));
	TEST_CHECK(g_play.end.cause == KPNP_CAUSE_PEER && g_play.end.by_peer == 1u && g_play.end.reason == KPNP_CLOSE_PROTOCOL);
	TEST_CHECK(klive_judge(&g_l, &g_play, &g_end, 0u) == NULL);
	close_pair();
}

/* A record of the recorded file: where it ends, the sum of the record times to it (the first's left out, 13), and
   whether it ends a run of records the next of which has a time above 0 (or is the last, or of kind 5): the events
   with a demo_time up to its sum are then those of the records up to it. */
typedef struct rec_mark {
	size_t start;
	size_t end;
	uint64_t sum;
	bool group_end;
} rec_mark;

/* The records of the recorded file, at most cap; how many. */
static size_t record_marks(rec_mark *out, size_t cap)
{
	kpnp_demo_iter it;
	kpnp_demo_record r;
	uint64_t sum = 0u;
	size_t n = 0u;
	size_t at = KPNP_DEMO_SIGNATURE_LEN;

	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	if (kpnp_demo_begin(&it, klive_file(&g_l)) != KPNP_OK) {
		return 0u;
	}
	memset(&r, 0, sizeof r);
	r.size = (uint32_t)sizeof r;
	while (n < cap && kpnp_demo_next(&it, &r) == KPNP_OK) {
		sum += n != 0u ? r.time_us : 0u;
		if (n != 0u) {
			out[n - 1u].group_end = r.time_us != 0u || r.kind == KPNP_DEMO_KIND_END;
		}
		out[n].start = at;
		out[n].end = g_l.file_n - it.rest.n;
		out[n].sum = sum;
		out[n].group_end = true;
		at = out[n].end;
		n++;
	}
	return n;
}

/* The recorded file cut after len bytes, played whole into a player: its events in g_play. */
static void play_cut(size_t len)
{
	TEST_ASSERT_(play_bytes(g_l.file, len, 0u, true), "memory left at a cut of %u", (unsigned)len);
	TEST_ASSERT_(g_end.created && !g_end.stuck && !g_end.late_events && g_play.end.closed_events == 1u,
	             "a cut of %u bytes: no single CLOSED", (unsigned)len);
}

/* How the cut of len bytes ended: a refusal inside the signature, the record of kind 5 for the whole file, else a cut. */
static void check_cut_end(size_t len)
{
	if (len < KPNP_DEMO_SIGNATURE_LEN) {
		TEST_CHECK_(g_play.end.cause == KPNP_CAUSE_PROTOCOL && g_play.end.diag == KPNP_DIAG_DEMO_REFUSED && g_play.n == 1u,
		            "a cut of %u bytes inside the signature", (unsigned)len);
	} else if (len == g_l.file_n) {
		TEST_CHECK(g_play.end.cause == KPNP_CAUSE_DEMO && g_play.end.diag == 0u);
	} else {
		TEST_CHECK_(g_play.end.cause == KPNP_CAUSE_DEMO && g_play.end.diag == KPNP_DIAG_DEMO_CUT &&
		                g_end.first_error == KPNP_OK && g_play.end.by_peer == 0u,
		            "a cut of %u bytes: cause %u diag %u", (unsigned)len, (unsigned)g_play.end.cause,
		            (unsigned)g_play.end.diag);
	}
}

/* The events of the whole file before its CLOSED with a demo_time up to sum. */
static size_t full_events_upto(uint64_t sum)
{
	size_t n = 0u;
	size_t i;

	for (i = 0u; i + 1u < g_full.n; i++) {
		n += g_full.ev[i].time_us <= sum ? 1u : 0u;
	}
	return n;
}

/* The events of the cut are the whole file's first events (g_full), no fewer than a shorter cut gave (prev), and at
   the end of a run of records (m, else NULL) all of those its records give: the cut plays to its last whole
   record. */
static void check_cut_events(size_t len, size_t prev, const rec_mark *m)
{
	size_t at;

	TEST_CHECK_(g_play.n - 1u >= prev && g_play.n <= g_full.n, "a cut of %u bytes gave %u events", (unsigned)len,
	            (unsigned)g_play.n - 1u);
	for (at = 0u; at + 1u < g_play.n && at < g_full.n; at++) {
		TEST_ASSERT_(same_event_of(&g_play, at, &g_full, at), "a cut of %u bytes: event %u is not the whole file's",
		             (unsigned)len, (unsigned)at);
	}
	if (m != NULL) {
		TEST_CHECK_(g_play.n - 1u == full_events_upto(m->sum), "a cut of %u bytes after a whole record gave %u events, "
		            "its records %u", (unsigned)len, (unsigned)g_play.n - 1u, (unsigned)full_events_upto(m->sum));
	}
}

/* The record whose run ends at len; NULL when none does. */
static const rec_mark *group_ending_at(const rec_mark *marks, size_t n, size_t len)
{
	size_t i;

	for (i = 0u; i < n; i++) {
		if (marks[i].end == len && marks[i].group_end) {
			return &marks[i];
		}
	}
	return NULL;
}

/* Whether len is one of the cuts tried: every byte of the first hundred, from a byte before each record's start to
   twelve after it (its header and the start of its messages), every 61st byte, and the file's end. */
static bool tried_cut(const rec_mark *marks, size_t n, size_t *next, size_t len)
{
	while (*next < n && marks[*next].start + 12u < len) {
		(*next)++;
	}
	return len <= 100u || len % 61u == 0u || len == g_l.file_n || (*next < n && marks[*next].start <= len + 1u);
}

/* 13, REQ-DEMO-003: a file cut at any byte plays to its last whole record. Each cut ends with one CLOSED, cause
   DEMO and the diag for a cut (a refusal for a file that ends inside its signature), after events that are the whole
   file's first events, never fewer than a shorter cut gave, and, at the end of a record after which time moves on,
   every event the records up to it give. */
static void every_cut_point(void)
{
	static rec_mark marks[RECORDS_MAX];
	klive_cfg c = cfg_of(67u, 0u, 0u, false);
	size_t prev = 0u;
	size_t cuts = 0u;
	size_t ends = 0u;
	size_t next = 0u;
	size_t n;
	size_t len;

	record_from_connected(&c, 12u);
	n = record_marks(marks, RECORDS_MAX);
	TEST_ASSERT_(n > 10u && n < RECORDS_MAX, "%u records", (unsigned)n);
	TEST_ASSERT(play_file(0u, true));
	TEST_CHECK(klive_judge(&g_l, &g_play, &g_end, KLIVE_STOPPED) == NULL);
	memcpy(&g_full, &g_play, sizeof g_full);
	for (len = 0u; len <= g_l.file_n; len++) {
		const rec_mark *m;

		if (!tried_cut(marks, n, &next, len)) {
			continue;
		}
		play_cut(len);
		cuts++;
		check_cut_end(len);
		if (len >= KPNP_DEMO_SIGNATURE_LEN) {
			m = len != g_l.file_n ? group_ending_at(marks, n, len) : NULL;
			ends += m != NULL ? 1u : 0u;
			check_cut_events(len, prev, m);
			prev = g_play.n - 1u;
		}
	}
	TEST_CHECK(cuts > 400u && ends > 10u);
	close_pair();
}

/* 13, REQ-DEMO-007: each event's demo_time is the client's time since the start (klive_judge), and CLOSED's the
   file's total; the recorder writes its first record with a time of 0, and a reader ignores that record's time: a
   copy whose first record has another plays to the same events at the same times. */
static void demo_time_runs_from_the_first_record(void)
{
	klive_cfg c = cfg_of(71u, 0u, 0u, false);
	kpnp_demo_record r;
	size_t n;
	size_t i;

	open_pair(&c);
	krepl_pump(&g_l.r, 25u);
	TEST_ASSERT(klive_rec_start(&g_l, 0u) == KPNP_OK);
	TEST_ASSERT(krepl_enter(&g_l.r) == KPNP_OK);
	run(10u);
	TEST_ASSERT(klive_rec_stop(&g_l) == KPNP_OK);
	judge(KLIVE_STOPPED, 0u, true);
	TEST_CHECK(g_play.ev[g_play.n - 1u].time_us > 100000u && g_play.ev[g_play.n - 1u].time_us < 3000000u);
	TEST_ASSERT(kpnp_test_demo_at(klive_file(&g_l), 0u, &r));
	TEST_CHECK(r.kind == 1u && r.time_us == 0u);
	TEST_ASSERT(kpnp_test_demo_at(klive_file(&g_l), kpnp_test_demo_count(klive_file(&g_l)) - 1u, &r));
	memcpy(&g_full, &g_play, sizeof g_full);
	n = file_copy(777777u, r.body, kpnp_span_of(NULL, 0u));
	TEST_CHECK(play_bytes(g_copy, n, 0u, true));
	TEST_ASSERT(g_play.n == g_full.n);
	for (i = 0u; i < g_play.n; i++) {
		TEST_CHECK_(same_event_of(&g_play, i, &g_full, i) && g_play.ev[i].time_us == g_full.ev[i].time_us,
		            "event %u differs when the first record has a time", (unsigned)i);
	}
	close_pair();
}

TEST_LIST = {
	{"from_the_connections_start", from_the_connections_start},
	{"peek_holds_while_fed", peek_holds_while_fed},
	{"mid_level", mid_level},
	{"start_set_as_the_client_held_it", start_set_as_the_client_held_it},
	{"start_after_the_tick_grew", start_after_the_tick_grew},
	{"judge_finds_differences", judge_finds_differences},
	{"with_loss_and_swaps", with_loss_and_swaps},
	{"parts_in_the_order_received", parts_in_the_order_received},
	{"large_units", large_units},
	{"level_change_in_the_recording", level_change_in_the_recording},
	{"small_history_fed_whole", small_history_fed_whole},
	{"peer_close_ends_the_file", peer_close_ends_the_file},
	{"close_in_the_file_is_a_peer_close", close_in_the_file_is_a_peer_close},
	{"every_cut_point", every_cut_point},
	{"demo_time_runs_from_the_first_record", demo_time_runs_from_the_first_record},
	{NULL, NULL}
};
