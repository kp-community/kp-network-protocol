/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.session_repl: the replication half of a session (conn/kpnp_session_repl.h), white-box: a CLASSDEF taken by
   the decl area; the order of INPUT by datagram (8.3); the classes of a level given to every area through the decl
   area (7.2); the declarations acknowledged on stream 0; the ring of a declaration sent after READY; the need of
   the areas; the flush; the statistics of the snapshot areas; the room figures the endpoint gives the areas; and
   the hold ring's texts. Bodies are built here byte by byte (kpnp_test_body.h). */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "conn/kpnp_session_decl.h"
#include "conn/kpnp_session_events.h"
#include "conn/kpnp_session_files.h"
#include "conn/kpnp_session_gamebytes.h"
#include "conn/kpnp_session_hold.h"
#include "conn/kpnp_session_impl.h"
#include "conn/kpnp_session_input.h"
#include "conn/kpnp_session_snap_rx.h"
#include "conn/kpnp_session_snap_tx.h"
#include "endpoint/kpnp_endpump.h"
#include "kpnp/diag.h"
#include "kpnp_test_arena.h"
#include "kpnp_test_body.h"
#include "kpnp_test_session_pair.h"

#define T0 UINT64_C(1000000)
#define SECOND UINT64_C(1000000)

static kpnp_test_session_pair g_pair;
static kpnp_test_pair_level g_level;
static body g_body;

static kpnp_time_us at(uint64_t us)
{
	return kpnp_time_of(T0 + us);
}

static kpnp_time_us step(uint64_t us)
{
	g_pair.now = at(us);
	return g_pair.now;
}

static kpnp_test_pair_side *cli(void)
{
	return &g_pair.client;
}

static kpnp_test_pair_side *srv(void)
{
	return &g_pair.server;
}

static void connect_pair(void)
{
	kpnp_params_config c = kpnp_test_pair_config(KPNP_FROM_CLIENT);
	kpnp_params_config s = kpnp_test_pair_config(KPNP_FROM_SERVER);

	TEST_ASSERT(kpnp_test_session_pair_connect(&g_pair, &c, &s, at(0u)) == KPNP_OK);
}

/* The server sends level serial; the client reads it, then sends ENTER. */
static void play_level(uint64_t serial)
{
	TEST_ASSERT(kpnp_test_pair_level_min(&g_level, serial, "main") == KPNP_OK);
	TEST_ASSERT(kpnp_session_send_level(srv()->s, &g_level.set, UINT64_MAX, g_pair.now, NULL) == KPNP_OK);
	kpnp_test_session_pair_pump(&g_pair);
	TEST_ASSERT(kpnp_session_send_enter(cli()->s, kpnp_level_serial_of(serial), g_pair.now) == KPNP_OK);
	kpnp_test_session_pair_pump(&g_pair);
}

/* A level-prefixed body: serial, then one byte. */
static kpnp_span prefixed(uint64_t serial)
{
	memset(&g_body, 0, sizeof g_body);
	put_varint(&g_body, serial);
	put_byte(&g_body, 0u);
	return kpnp_span_of(g_body.b, g_body.n);
}

/* An INPUT body (10): serial, then a "snap", "newest" and count of 0: no command. */
static kpnp_span input0(uint64_t serial)
{
	memset(&g_body, 0, sizeof g_body);
	put_varint(&g_body, serial);
	put_byte(&g_body, 0u);
	put_byte(&g_body, 0u);
	put_byte(&g_body, 0u);
	return kpnp_span_of(g_body.b, g_body.n);
}

static kpnp_result to(kpnp_test_pair_side *x, kpnp_reg_place place, uint64_t type, kpnp_span b)
{
	return kpnp_test_session_pair_recv(&g_pair, x, place, kpnp_msg_type_of(type), b);
}

/* A CLASSDEF reaches the decl area, which keeps the class and gives its event. */
static void rx_classdef_reaches_decl(void)
{
	connect_pair();
	TEST_ASSERT(kpnp_test_pair_level_min(&g_level, 1u, "main") == KPNP_OK);
	TEST_ASSERT(kpnp_session_send_level(srv()->s, &g_level.set, UINT64_MAX, g_pair.now, NULL) == KPNP_OK);
	kpnp_test_session_pair_pump(&g_pair);
	TEST_CHECK(kpnp_test_pair_events(cli(), KPNP_SESEV_CLASS) == 2u);
	TEST_CHECK(kpnp_session_decl_rec_ctx(cli()->s) != NULL && cli()->rx_result == KPNP_OK);
}

static uint64_t newest(void)
{
	kpnp_seq q = kpnp_seq_of(0u);

	TEST_CHECK(kpnp_session_input_newest(srv()->s, &q));
	return q.v;
}

/* 8.3, 10: the datagram of each INPUT decides which is newest. A CEVENT on stream 0 repaired in a datagram older
   than the newest INPUT leaves that INPUT the newest; an INPUT of an older datagram is not newer; a later INPUT of
   the same datagram is. */
static void stream_cevent_keeps_newest_input(void)
{
	kpnp_seq q;

	connect_pair();
	play_level(1u);
	TEST_CHECK(!kpnp_session_input_newest(srv()->s, &q));
	TEST_CHECK(kpnp_session_note_datagram(srv()->s, kpnp_seq_of(10u)) == KPNP_OK);
	TEST_CHECK(to(srv(), KPNP_PLACE_D, KPNP_MSG_INPUT, input0(1u)) == KPNP_OK);
	TEST_CHECK(newest() == 10u);
	TEST_CHECK(kpnp_session_note_datagram(srv()->s, kpnp_seq_of(8u)) == KPNP_OK);
	TEST_CHECK(to(srv(), KPNP_PLACE_S0, KPNP_MSG_CEVENT, prefixed(1u)) == KPNP_OK);
	TEST_CHECK(newest() == 10u);
	TEST_CHECK(kpnp_session_note_datagram(srv()->s, kpnp_seq_of(9u)) == KPNP_OK);
	TEST_CHECK(to(srv(), KPNP_PLACE_D, KPNP_MSG_INPUT, input0(1u)) == KPNP_OK);
	TEST_CHECK(newest() == 10u);
	TEST_CHECK(kpnp_session_note_datagram(srv()->s, kpnp_seq_of(12u)) == KPNP_OK);
	TEST_CHECK(to(srv(), KPNP_PLACE_S0, KPNP_MSG_CEVENT, prefixed(1u)) == KPNP_OK);
	TEST_CHECK(newest() == 10u);
	TEST_CHECK(to(srv(), KPNP_PLACE_D, KPNP_MSG_INPUT, input0(1u)) == KPNP_OK);
	TEST_CHECK(to(srv(), KPNP_PLACE_D, KPNP_MSG_INPUT, input0(1u)) == KPNP_OK);
	TEST_CHECK(newest() == 12u);
	TEST_CHECK(kpnp_session_note_datagram(NULL, kpnp_seq_of(1u)) == KPNP_E_INVALID);
}

/* 8.3: never told a datagram, the session takes each INPUT as newer than the one before. */
static void datagram_never_noted_each_newer(void)
{
	uint64_t last = 0u;
	size_t i;

	connect_pair();
	play_level(1u);
	for (i = 0u; i < 5u; i++) {
		TEST_CHECK(to(srv(), KPNP_PLACE_D, KPNP_MSG_INPUT, input0(1u)) == KPNP_OK);
		TEST_CHECK(newest() > last);
		last = newest();
	}
}

static const kpnp_class *no_class(void *user, kpnp_class_id id)
{
	(void)user;
	(void)id;
	return NULL;
}

static kpnp_result no_table(void *user, kpnp_table_id id, kpnp_tabledef *out)
{
	(void)user;
	(void)id;
	(void)out;
	return KPNP_EMPTY;
}

/* 7.2: a server's classes and tables come from its endpoint and every area reads them through the decl area; a
   client's are built over the classes it reads, with the input class among them. */
static void level_ctx_reaches_areas(void)
{
	kpnp_rec_ctx ctx;
	kpnp_table_env tables;
	kpnp_arena block;
	const kpnp_rec_ctx *c;

	memset(&ctx, 0, sizeof ctx);
	ctx.size = (uint32_t)sizeof ctx;
	ctx.class_of = no_class;
	memset(&tables, 0, sizeof tables);
	tables.size = (uint32_t)sizeof tables;
	tables.table_of = no_table;
	memset(&block, 0, sizeof block);
	connect_pair();
	TEST_CHECK(kpnp_session_decl_rec_ctx(srv()->s) == NULL && kpnp_session_decl_block(srv()->s) == NULL);
	TEST_CHECK(kpnp_session_set_level_ctx(srv()->s, &ctx, &tables) == KPNP_OK);
	TEST_CHECK(kpnp_session_level_block(srv()->s, &block) == KPNP_OK);
	/* given for the next level: not the current one's until the level is taken */
	TEST_CHECK(kpnp_session_decl_rec_ctx(srv()->s) == NULL && kpnp_session_decl_block(srv()->s) == NULL);
	TEST_CHECK(kpnp_session_set_level_ctx(cli()->s, &ctx, &tables) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_session_set_level_ctx(srv()->s, NULL, &tables) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_session_set_level_ctx(srv()->s, &ctx, NULL) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_session_level_block(cli()->s, &block) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_session_level_block(srv()->s, NULL) == KPNP_E_INVALID);
	play_level(1u);
	TEST_CHECK(kpnp_session_decl_rec_ctx(srv()->s) == &ctx && kpnp_session_decl_tables(srv()->s) == &tables);
	TEST_CHECK(kpnp_session_decl_block(srv()->s) == &block);
	c = kpnp_session_decl_rec_ctx(cli()->s);
	TEST_ASSERT(c != NULL);
	if (c == NULL) {
		return;
	}
	TEST_CHECK(c->class_of(c->user, kpnp_class_id_of(1u)) != NULL);
	TEST_CHECK(c->class_of(c->user, kpnp_class_id_of(2u)) == c->input_class && c->input_class != NULL);
	TEST_CHECK(c->class_of(c->user, kpnp_class_id_of(3u)) == NULL);
	TEST_CHECK(c->max_entities == kpnp_test_pair_config(KPNP_FROM_CLIENT).own.max_entities);
	TEST_CHECK(kpnp_session_decl_tables(cli()->s) != NULL);
	TEST_CHECK(kpnp_session_decl_block(cli()->s) == NULL);
	/* level 2 taken without them: it has none, nothing of level 1's kept */
	play_level(2u);
	TEST_CHECK(kpnp_session_decl_rec_ctx(srv()->s) == NULL && kpnp_session_decl_tables(srv()->s) == NULL);
	TEST_CHECK(kpnp_session_decl_block(srv()->s) == NULL);
}

/* 7.5, 8.5: the declarations of a level batch, numbered by the endpoint (here 1 to 3), are acknowledged together,
   once stream 0 is acknowledged to the batch's end. */
static void decl_acked_with_batch_end(void)
{
	kpnp_stream_off end;

	connect_pair();
	TEST_CHECK(kpnp_session_decl_set_batch(srv()->s, 3u) == KPNP_OK);
	play_level(1u);
	/* every body before READY: LEVEL and the two classes (the level has no MANIFEST). The ENTER the server read
	   sent nothing. */
	end = srv()->s->s0_end;
	TEST_CHECK(kpnp_session_decl_acked(srv()->s) == 0u);
	TEST_CHECK(kpnp_session_note_s0_acked(srv()->s, kpnp_stream_off_of(end.v - 1u)) == KPNP_OK);
	TEST_CHECK(kpnp_session_decl_acked(srv()->s) == 0u);
	TEST_CHECK(kpnp_session_note_s0_acked(srv()->s, end) == KPNP_OK);
	TEST_CHECK(kpnp_session_decl_acked(srv()->s) == 3u);
	TEST_CHECK(kpnp_session_note_s0_acked(srv()->s, kpnp_stream_off_of(1u)) == KPNP_OK);
	TEST_CHECK(kpnp_session_decl_acked(srv()->s) == 3u); /* a lower offset changes nothing */
	TEST_CHECK(kpnp_session_decl_acked(cli()->s) == 0u);
	/* the next level's batch is numbered again, and not acknowledged */
	TEST_CHECK(kpnp_session_decl_set_batch(srv()->s, 3u) == KPNP_OK);
	play_level(2u);
	TEST_CHECK(kpnp_session_decl_acked(srv()->s) == 0u);
	TEST_CHECK(kpnp_session_note_s0_acked(srv()->s, srv()->s->s0_end) == KPNP_OK);
	TEST_CHECK(kpnp_session_decl_acked(srv()->s) == 3u);
	TEST_CHECK(kpnp_session_note_s0_acked(NULL, end) == KPNP_E_INVALID);
}

/* 7.5, 8.5: the first declaration sent after READY takes the ring of its numbers from the level block: a block
   that cannot hold it is KPNP_E_NOMEM, nothing queued and nothing noted; with a block that can, the same send
   goes. */
static void decl_send_ring_nomem(void)
{
	static uint64_t tight[8];
	static uint64_t room[64];
	kpnp_arena_config cfg = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(tight, sizeof tight), NULL);
	kpnp_session_decl_out d;
	kpnp_session_action a;
	kpnp_tableset v;
	kpnp_arena block;

	kpnp_test_arena_start(&block);
	TEST_ASSERT(kpnp_arena_init(&block, &cfg) == KPNP_OK);
	connect_pair();
	TEST_ASSERT(kpnp_session_level_block(srv()->s, &block) == KPNP_OK);
	play_level(1u);
	memset(&v, 0, sizeof v);
	v.size = (uint32_t)sizeof v;
	v.table = kpnp_table_id_of(1u);
	v.value = kpnp_span_of("a", 1u);
	memset(&d, 0, sizeof d);
	d.type = kpnp_msg_type_of(KPNP_MSG_TABLESET);
	d.value = &v;
	d.number = 4u;
	d.room = UINT64_MAX;
	TEST_CHECK(kpnp_session_decl_send(srv()->s, &d, g_pair.now) == KPNP_E_NOMEM);
	TEST_CHECK(kpnp_session_next_action(srv()->s, &a) == KPNP_E_STATE);
	cfg = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(room, sizeof room), NULL);
	kpnp_test_arena_start(&block);
	TEST_ASSERT(kpnp_arena_init(&block, &cfg) == KPNP_OK);
	TEST_CHECK(kpnp_session_decl_send(srv()->s, &d, g_pair.now) == KPNP_OK);
	TEST_CHECK(kpnp_session_next_action(srv()->s, &a) == KPNP_OK && a.kind == KPNP_SACT_SEND_S0);
	TEST_CHECK(a.msg_type.v == KPNP_MSG_TABLESET);
}

/* The replication half's need is its struct and every area's constant, the client's staging scratch included;
   kpnp_session_need counts it. */
static void need_sums_areas(void)
{
	kpnp_params_config c = kpnp_test_pair_config(KPNP_FROM_CLIENT);
	kpnp_params_config s = kpnp_test_pair_config(KPNP_FROM_SERVER);
	size_t both = KPNP_SESSION_INPUT_NEED + KPNP_SESSION_DECL_NEED + KPNP_SESSION_EVENTS_NEED +
	              KPNP_SESSION_GAMEBYTES_NEED + KPNP_SESSION_FILES_NEED;

	TEST_CHECK(kpnp_session_repl_need(NULL) == SIZE_MAX);
	TEST_CHECK(kpnp_session_repl_need(&s) == sizeof(struct kpnp_session_srv) +
	                                             _Alignof(struct kpnp_session_srv) - 1u + both +
	                                             KPNP_SESSION_SNAP_TX_NEED);
	TEST_CHECK(kpnp_session_repl_need(&c) == sizeof(struct kpnp_session_cli) +
	                                             _Alignof(struct kpnp_session_cli) - 1u + both +
	                                             KPNP_SESSION_SNAP_RX_NEED + KPNP_SESSION_DECL_STAGE);
	TEST_CHECK(kpnp_session_need(&s) > kpnp_session_repl_need(&s));
	TEST_CHECK(kpnp_session_need(&c) > kpnp_session_repl_need(&c));
}

/* A flush with nothing held changes nothing: no action waits after it, and nothing is held. An earlier now is
   refused. */
static void flush_with_nothing_held(void)
{
	kpnp_session_action a;
	kpnp_session_held held;

	connect_pair();
	play_level(1u);
	TEST_CHECK(kpnp_session_tick(srv()->s, step(20u)) == KPNP_OK);
	TEST_CHECK(kpnp_session_next_action(srv()->s, &a) == KPNP_E_STATE);
	TEST_CHECK(kpnp_session_flush(srv()->s, step(21u)) == KPNP_OK);
	TEST_CHECK(kpnp_session_flush(cli()->s, step(21u)) == KPNP_OK);
	TEST_CHECK(kpnp_session_flush(srv()->s, at(5u)) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_session_flush(NULL, step(21u)) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_session_next_action(srv()->s, &a) == KPNP_E_STATE);
	TEST_CHECK(!kpnp_session_waiting(srv()->s) && !kpnp_session_waiting(cli()->s));
	kpnp_session_flush_held(srv()->s, &held);
	TEST_CHECK(held.s0 == 0u && held.direct == 0u);
	kpnp_session_flush_held(cli()->s, &held);
	TEST_CHECK(held.s0 == 0u && held.direct == 0u);
}

/* 13: the session's statistics: its levels and level are set, the snapshot counters read zero on a pair that sent
   no snapshot, and a member the session does not keep is left as it was; NULL fills nothing. */
static void fill_stats_keeps_others(void)
{
	kpnp_conn_stats st;
	size_t i;

	connect_pair();
	play_level(1u);
	for (i = 0u; i < 2u; i++) {
		memset(&st, 0, sizeof st);
		st.size = (uint32_t)sizeof st;
		st.datagrams_sent = 7u;
		kpnp_session_fill_stats(i == 0u ? srv()->s : cli()->s, &st);
		TEST_CHECK(st.levels == 1u && st.level.v == 1u && st.datagrams_sent == 7u);
		TEST_CHECK(st.snaps_sent == 0u && st.snaps_dropped == 0u);
		TEST_CHECK(st.snaps_received == 0u && st.snaps_incomplete == 0u);
		TEST_MSG("side %u", (unsigned)i);
	}
	kpnp_session_fill_stats(NULL, &st); /* nothing to fill */
	kpnp_session_fill_stats(srv()->s, NULL);
}

static uint8_t g_conn_storage[1u << 20];

/* The endpoint's room figures (kpnp_endpump_s0_room, kpnp_endpump_send_room) over a server delivery and the
   pair's server session: with nothing held they are delivery's own. */
static void room_figures_equal_delivery_when_nothing_held(void)
{
	kpnp_arena_config ac = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_conn_storage, sizeof g_conn_storage), NULL);
	kpnp_delivery_limits own;
	kpnp_delivery_config dc;
	kpnp_session_send_room room;
	kpnp_arena arena;
	kpnp_endconn c;

	memset(&own, 0, sizeof own);
	own.mtu = 1200u;
	own.rate = kpnp_rate_of(100000u);
	own.window = 4096u;
	own.max_message = 4096u;
	own.ack_delay = kpnp_dur_of(25000u);
	dc = kpnp_endpump_delivery_config(KPNP_FROM_SERVER, kpnp_conn_id_of(1u), &own, 16384u, false);
	connect_pair();
	memset(&c, 0, sizeof c);
	c.sess = srv()->s;
	kpnp_test_arena_start(&arena);
	TEST_ASSERT(kpnp_arena_init(&arena, &ac) == KPNP_OK);
	TEST_ASSERT(kpnp_delivery_create(&arena, &dc, at(0u), &c.d) == KPNP_OK);
	TEST_CHECK(kpnp_endpump_s0_room(&c) == (uint64_t)kpnp_delivery_stream_room(c.d, kpnp_stream_id_of(0u)));
	TEST_CHECK(kpnp_endpump_s0_room(&c) == 16384u);
	kpnp_endpump_send_room(&c, at(0u), &room);
	TEST_CHECK(room.room == (uint64_t)kpnp_delivery_direct_room(c.d) && room.room != 0u);
	TEST_CHECK(room.direct_max == kpnp_delivery_direct_max(c.d));
	TEST_CHECK(room.header == KPNP_HEADER_WITH_ACK && room.entry == KPNP_DELIVERY_DIRECT_ENTRY);
}

/* Message i of the ring test: COMMAND after 1000 (never applied while they come) or, every fourth, USERINFO; its
   text n bytes of one letter, short and long in turn. */
static bool ring_userinfo(size_t i)
{
	return i % 4u == 3u;
}

static size_t ring_len(size_t i)
{
	if (ring_userinfo(i)) {
		return i % 8u == 3u ? 2u : KPNP_USERINFO_MAX;
	}
	return i % 3u == 0u ? 5u : KPNP_COMMAND_TEXT_MAX - (i % 3u);
}

static char ring_char(size_t i)
{
	return (char)('a' + (i % 26u));
}

static kpnp_span ring_body(size_t i)
{
	size_t n = ring_len(i);

	memset(&g_body, 0, sizeof g_body);
	if (!ring_userinfo(i)) {
		put_varint(&g_body, 1000u);
	}
	while (n-- > 0u) {
		put_byte(&g_body, (uint8_t)ring_char(i));
	}
	return kpnp_span_of(g_body.b, g_body.n);
}

static bool text_is(const kpnp_session_event *e, size_t n, char c)
{
	size_t i;

	if (e->text.n != n) {
		return false;
	}
	for (i = 0u; i < n; i++) {
		if (e->text.p[i] != (uint8_t)c) {
			return false;
		}
	}
	return true;
}

/* 10: the held texts share one ring of bytes. COMMAND and USERINFO texts, short and of the longest, held to the
   queue's end and past it (a full queue lets its head go, as does a wait that ends) with the ring wrapping more
   than once, come out whole and in the order they came. They come 40 ms apart, under the rate of REQ-INPUT-007. */
static void hold_ring_texts(void)
{
	size_t i;

	connect_pair();
	for (i = 0u; i < 3u * KPNP_SESSION_HOLD; i++) {
		(void)step(i * 40000u);
		TEST_CHECK(to(srv(), KPNP_PLACE_S0, ring_userinfo(i) ? KPNP_MSG_USERINFO : KPNP_MSG_COMMAND,
			ring_body(i)) == KPNP_OK);
	}
	TEST_CHECK(kpnp_session_note_applied(srv()->s, kpnp_cmd_num_of(1000u), step(3u * SECOND)) == KPNP_OK);
	kpnp_test_session_pair_drain(srv());
	TEST_CHECK(srv()->ev_n == 3u * KPNP_SESSION_HOLD);
	for (i = 0u; i < srv()->ev_n; i++) {
		const kpnp_session_event *e = &srv()->evs[i].e;

		TEST_CHECK(e->kind == (ring_userinfo(i) ? KPNP_SESEV_USERINFO : KPNP_SESEV_COMMAND));
		TEST_CHECK(text_is(e, ring_len(i), ring_char(i)));
		TEST_MSG("event %u", (unsigned)i);
	}
}

TEST_LIST = {
	{"rx_classdef_reaches_decl", rx_classdef_reaches_decl},
	{"stream_cevent_keeps_newest_input", stream_cevent_keeps_newest_input},
	{"datagram_never_noted_each_newer", datagram_never_noted_each_newer},
	{"level_ctx_reaches_areas", level_ctx_reaches_areas},
	{"decl_acked_with_batch_end", decl_acked_with_batch_end},
	{"decl_send_ring_nomem", decl_send_ring_nomem},
	{"need_sums_areas", need_sums_areas},
	{"flush_with_nothing_held", flush_with_nothing_held},
	{"fill_stats_keeps_others", fill_stats_keeps_others},
	{"room_figures_equal_delivery_when_nothing_held", room_figures_equal_delivery_when_nothing_held},
	{"hold_ring_texts", hold_ring_texts},
	{NULL, NULL}
};
