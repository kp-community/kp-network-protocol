/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.delivery_stats: connection statistics gathering (kpnp_delivery_stats), diagnostic event queuing,
   rate limiting and eviction (kpnp_delivery_next_diag), and component counters (white-box). */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "kpnp_test_dsend.h"

static kpnp_conn_stats get_stats(const kpnp_delivery *d)
{
	kpnp_conn_stats st;

	memset(&st, 0, sizeof st);
	st.size = (uint32_t)sizeof st;
	TEST_ASSERT(kpnp_delivery_stats(d, &st) == KPNP_OK);
	return st;
}

static void feed_short(uint64_t t)
{
	static const uint8_t raw[3] = { 0x40u, 0x01u, 0x02u };

	TEST_ASSERT(kpnp_delivery_datagram(dl, kpnp_span_of(raw, sizeof raw), AT(t)) == KPNP_DISCARDED);
}

static void send_seq_burst(uint32_t count, uint64_t t)
{
	ds_dg g;
	uint32_t i;

	for (i = 0u; i < count; i++) {
		TEST_ASSERT(ds_stream(0u, 48u, 1u, (uint8_t)i) == KPNP_OK);
		TEST_ASSERT(ds_poll(t, &g) == KPNP_OK);
	}
}

/* Fills the 8-entry diagnostic queue in strict FIFO order:
   SHORT_HEADER, BAD_FLAGS, SEALED, WRONG_CONN, BAD_FRAMING, ACK_IGNORED, SNAP_NO_ROOM, CANNOT_HOLD_CLASS. The old
   acknowledgement also counts RTT_NO_SAMPLE, which is count-only and takes no place in the queue. */
static void fill_diag_queue(uint64_t t)
{
	static const uint8_t short_dg[3] = { 0x40u, 0x01u, 0x02u };
	static const uint8_t bad_flags[7] = { 0x00u, 0u, 0u, 0u, 0u, 0u, 0u };
	static const uint8_t sealed[7] = { 0x60u, 0u, 0u, 0u, 0u, 0u, 0u };
	kpnp_dg wrong_conn;
	kpnp_dg bad_frame;
	kpnp_dg bad_ack;
	kpnp_dg old_ack;
	kpnp_delivery_limits peer;

	TEST_ASSERT(kpnp_delivery_datagram(dl, kpnp_span_of(short_dg, sizeof short_dg), AT(t)) == KPNP_DISCARDED);
	TEST_ASSERT(kpnp_delivery_datagram(dl, kpnp_span_of(bad_flags, sizeof bad_flags), AT(t)) == KPNP_DISCARDED);
	TEST_ASSERT(kpnp_delivery_datagram(dl, kpnp_span_of(sealed, sizeof sealed), AT(t)) == KPNP_DISCARDED);
	kpnp_dg_start(&wrong_conn, DS_CONN + 1u, 0u);
	TEST_ASSERT(kpnp_delivery_datagram(dl, kpnp_dg_span(&wrong_conn), AT(t)) == KPNP_DISCARDED);
	kpnp_dg_start(&bad_frame, DS_CONN, 0u);
	kpnp_dg_raw(&bad_frame, "\x30\x10", 2u);
	TEST_ASSERT(kpnp_delivery_datagram(dl, kpnp_dg_span(&bad_frame), AT(t)) == KPNP_DISCARDED);
	kpnp_dg_start(&bad_ack, DS_CONN, 0u);
	kpnp_dg_acking(&bad_ack, 0u, 0u, 0u);
	TEST_ASSERT(kpnp_delivery_datagram(dl, kpnp_dg_span(&bad_ack), AT(t)) == KPNP_OK);

	memset(&peer, 0, sizeof peer);
	peer.mtu = 1200u;
	peer.rate = kpnp_rate_of(10000000u);
	peer.window = 65536u;
	peer.max_message = 65536u;
	peer.ack_delay = kpnp_dur_of(25000u);
	ds_hello_with(t, &peer);
	send_seq_burst(65u, t + 1000u);

	kpnp_dg_start(&old_ack, DS_CONN, 1u);
	kpnp_dg_acking(&old_ack, 0u, 0u, 0u);
	TEST_ASSERT(kpnp_delivery_datagram(dl, kpnp_dg_span(&old_ack), AT(t + 1000u)) == KPNP_OK);
	TEST_ASSERT(dl->diag_counts[KPNP_DIAG_RTT_NO_SAMPLE] == 1u);
	kpnp_delivery_note_diag(dl, KPNP_DIAG_SNAP_NO_ROOM, KPNP_OK, NULL);
	kpnp_delivery_note_diag(dl, KPNP_DIAG_CANNOT_HOLD_CLASS, KPNP_E_CANNOT_HOLD, NULL);
}

static void initial_stats_and_age(void)
{
	kpnp_arena_config ac = kpnp_test_arena_config(0, 0, kpnp_mspan_of(ds_storage, sizeof ds_storage), NULL);
	kpnp_delivery_config cfg;
	kpnp_conn_stats st;
	ds_dg g;

	memset(&cfg, 0, sizeof cfg);
	cfg.side = KPNP_FROM_CLIENT;
	cfg.conn = kpnp_conn_id_of(DS_CONN);
	cfg.own.mtu = 1200u;
	cfg.own.rate = kpnp_rate_of(100000u);
	cfg.own.window = 4096u;
	cfg.own.max_message = 4096u;
	cfg.own.ack_delay = kpnp_dur_of(25000u);
	cfg.send_queue[0] = 4096u;
	cfg.direct_queue = 1024u;
	cfg.history = 64u;
	cfg.pacing.keepalive = kpnp_dur_of(1000000u);
	cfg.pacing.idle = kpnp_dur_of(30000000u);
	cfg.pacing.close_gap = kpnp_dur_of(50000u);
	kpnp_test_arena_start(&ds_arena);
	TEST_ASSERT(kpnp_arena_init(&ds_arena, &ac) == KPNP_OK);
	TEST_ASSERT(kpnp_delivery_create(&ds_arena, &cfg, AT(5000u), &dl) == KPNP_OK);

	st = get_stats(dl);
	TEST_CHECK(st.size == sizeof st && st.pad == 0u);
	TEST_CHECK(st.opened.v == 5000u && st.age.v == 0u);
	TEST_CHECK(st.datagrams_sent == 0u && st.datagrams_received == 0u && st.datagrams_discarded == 0u);
	TEST_CHECK(st.bytes_sent == 0u && st.bytes_received == 0u && st.empty_sent == 0u);
	TEST_CHECK(st.diagnostics == 0u && st.window_stalled.v == 0u && st.paced.v == 0u);
	TEST_CHECK(st.snaps_sent == 0u && st.snaps_dropped == 0u && st.snaps_received == 0u);
	TEST_CHECK(st.snaps_incomplete == 0u && st.levels == 0u && st.level.v == 0u);

	TEST_CHECK(ds_poll(12500u, &g) == KPNP_EMPTY);
	st = get_stats(dl);
	TEST_CHECK(st.opened.v == 5000u && st.age.v == 7500u);
}

static void stats_input_rule_and_canary(void)
{
	typedef struct guarded_stats {
		kpnp_conn_stats st;
		uint8_t canary[16];
	} guarded_stats;
	guarded_stats buf;
	guarded_stats before;
	const uint32_t bad_sizes[6] = {
		0u,
		(uint32_t)sizeof(kpnp_conn_stats) - 1u,
		(uint32_t)sizeof(kpnp_conn_stats) - 4u,
		(uint32_t)offsetof(kpnp_conn_stats, entities_held) - 8u,
		(uint32_t)sizeof(kpnp_conn_stats) + 1u,
		(uint32_t)sizeof(kpnp_conn_stats) + 8u,
	};
	uint8_t expected[16];
	size_t i;

	ds_open_as(KPNP_FROM_CLIENT);
	TEST_CHECK(kpnp_delivery_stats(NULL, &buf.st) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_stats(dl, NULL) == KPNP_E_INVALID);

	for (i = 0u; i < 6u; i++) {
		memset(&buf, 0xA5, sizeof buf);
		buf.st.size = bad_sizes[i];
		before = buf;
		TEST_CHECK(kpnp_delivery_stats(dl, &buf.st) == KPNP_E_STRUCT_SIZE);
		TEST_CHECK(memcmp(&buf, &before, sizeof buf) == 0);
	}

	memset(&buf, 0x5A, sizeof buf);
	buf.st.size = (uint32_t)sizeof buf.st;
	TEST_CHECK(kpnp_delivery_stats(dl, &buf.st) == KPNP_OK);
	TEST_CHECK(buf.st.size == (uint32_t)sizeof buf.st && buf.st.pad == 0u);
	memset(expected, 0x5A, sizeof expected);
	TEST_CHECK(memcmp(buf.canary, expected, sizeof expected) == 0);
}

static void datagram_and_byte_counters(void)
{
	ds_dg g;
	kpnp_dg rx;
	kpnp_conn_stats st;

	ds_open_as(KPNP_FROM_CLIENT);
	TEST_ASSERT(ds_send_hello(0u) == KPNP_OK);
	TEST_ASSERT(ds_poll(1000u, &g) == KPNP_OK);
	kpnp_dg_start(&rx, DS_CONN, 0u);
	kpnp_dg_acking(&rx, 0u, 0u, 0u);
	TEST_ASSERT(kpnp_delivery_datagram(dl, kpnp_dg_span(&rx), AT(2000u)) == KPNP_OK);
	feed_short(3000u);
	TEST_CHECK(kpnp_delivery_cut(dl, AT(4000u)) == KPNP_DISCARDED);

	st = get_stats(dl);
	TEST_CHECK(st.datagrams_sent == 1u && st.bytes_sent == g.n);
	TEST_CHECK(st.datagrams_received == 1u && st.bytes_received == kpnp_dg_span(&rx).n);
	TEST_CHECK(st.datagrams_discarded == 2u);
	TEST_CHECK(st.diagnostics == 1u);
}

static void gathers_ackwin_counts(void)
{
	const kpnp_ackwin_counts *ac;
	ds_open o;
	ds_dg g;
	kpnp_dg rx;
	kpnp_conn_stats st;
	uint32_t i;

	memset(&o, 0, sizeof o);
	o.side = KPNP_FROM_CLIENT;
	o.history = 64u;
	ds_start(&o);
	ds_hello(0u, 1200u, 1000000u, 65536u, 65536u);
	for (i = 0u; i < 5u; i++) {
		TEST_ASSERT(ds_stream(0u, 48u, 4u, (uint8_t)i) == KPNP_OK);
		TEST_ASSERT(ds_poll(1000u * i, &g) == KPNP_OK);
	}
	/* Sample 1: seq 3 sent at 3000, acked at 103000, delay 0 -> 100000; seq 0 lost_by_count. */
	kpnp_dg_start(&rx, DS_CONN, 5u);
	kpnp_dg_acking(&rx, 3u, 0x00u, 0u);
	TEST_ASSERT(kpnp_delivery_datagram(dl, kpnp_dg_span(&rx), AT(103000u)) == KPNP_OK);
	/* Ack seq 4 with delay 255 -> peer_ack_delay_max == 255000 (no RTT sample). */
	kpnp_dg_start(&rx, DS_CONN, 6u);
	kpnp_dg_acking(&rx, 4u, 0x00u, 255u);
	TEST_ASSERT(kpnp_delivery_datagram(dl, kpnp_dg_span(&rx), AT(130000u)) == KPNP_OK);
	/* Receive seq 2 (distance 4 below highest seq 6) -> reorder_max == 4. */
	TEST_ASSERT(ds_feed(135000u, 2u, -1, 0u) == KPNP_OK);
	/* Sample 2: seq 5 sent at 140000, acked at 160000, delay 0 -> 20000; smoothed = 90000. */
	TEST_ASSERT(ds_stream(0u, 48u, 4u, 5u) == KPNP_OK);
	TEST_ASSERT(ds_poll(140000u, &g) == KPNP_OK);
	kpnp_dg_start(&rx, DS_CONN, 7u);
	kpnp_dg_acking(&rx, 5u, 0x00u, 0u);
	TEST_ASSERT(kpnp_delivery_datagram(dl, kpnp_dg_span(&rx), AT(160000u)) == KPNP_OK);
	/* Sample 3: seq 6 sent at 160000, acked at 212000, delay 0 -> 52000; smoothed = 85250. */
	TEST_ASSERT(ds_stream(0u, 48u, 4u, 6u) == KPNP_OK);
	TEST_ASSERT(ds_poll(160000u, &g) == KPNP_OK);
	kpnp_dg_start(&rx, DS_CONN, 8u);
	kpnp_dg_acking(&rx, 6u, 0x00u, 0u);
	TEST_ASSERT(kpnp_delivery_datagram(dl, kpnp_dg_span(&rx), AT(212000u)) == KPNP_OK);
	/* Let seq 7 expire by time (lost_by_time). */
	TEST_ASSERT(ds_stream(0u, 48u, 4u, 7u) == KPNP_OK);
	TEST_ASSERT(ds_poll(212000u, &g) == KPNP_OK);
	TEST_ASSERT(ds_poll(2000000u, &g) == KPNP_OK);

	st = get_stats(dl);
	ac = kpnp_ackwin_counts_of(dl->ack);
	TEST_CHECK(st.lost_by_count >= 1u && st.lost_by_count == ac->lost_by_count);
	TEST_CHECK(st.lost_by_time >= 1u && st.lost_by_time == ac->lost_by_time);
	TEST_CHECK(st.reorder_max == 4u && st.reorder_max == ac->reorder_max);
	TEST_CHECK(st.rtt_samples == 3u && st.rtt_samples == ac->rtt_samples);
	TEST_CHECK(st.rtt_min.v == 20000u && st.rtt_min.v == ac->rtt_min.v);
	TEST_CHECK(st.rtt_latest.v == 52000u && st.rtt_latest.v == ac->rtt_latest.v);
	TEST_CHECK(st.rtt_smoothed.v == 85250u && st.rtt_smoothed.v == ac->rtt_smoothed.v);
	TEST_CHECK(st.rtt_max.v == 100000u && st.rtt_max.v == ac->rtt_max.v);
	TEST_CHECK(st.rtt_sum.v == 172000u && st.rtt_sum.v == ac->rtt_sum.v);
	TEST_CHECK(st.peer_ack_delay_max.v == 255000u && st.peer_ack_delay_max.v == ac->peer_ack_delay_max.v);
}

static void gathers_streams_counts(void)
{
	ds_dg g;
	kpnp_dg rx;
	kpnp_delivery_msg m;
	kpnp_conn_stats st;
	uint8_t s0[8] = { 17u, 6u, 'a', 'b', 'c', 'd', 'e', 'f' };
	uint8_t s1[5] = { 35u, 3u, 'x', 'y', 'z' };

	ds_open_as(KPNP_FROM_SERVER);
	ds_hello(0u, 1200u, 1000000u, 65536u, 65536u);
	TEST_ASSERT(ds_stream(0u, 48u, 5u, 1u) == KPNP_OK);
	TEST_ASSERT(ds_stream(1u, 48u, 6u, 2u) == KPNP_OK);
	TEST_ASSERT(ds_poll(0u, &g) == KPNP_OK);
	TEST_ASSERT(ds_poll(1000000u, &g) == KPNP_OK);

	st = get_stats(dl);
	TEST_CHECK(st.stream0_sent == 14u && st.stream0_resent == 7u);
	TEST_CHECK(st.stream1_sent == 16u && st.stream1_resent == 8u);

	/* Out-of-order bytes: stream 0 holds 6 (> stream 1's 2) so stream_held_max picks rx0. */
	ds_open_as(KPNP_FROM_CLIENT);
	kpnp_dg_start(&rx, DS_CONN, 0u);
	kpnp_dg_stream(&rx, 0u, 2u, s0 + 2, 6u);
	kpnp_dg_stream(&rx, 1u, 3u, s1 + 3, 2u);
	TEST_ASSERT(kpnp_delivery_datagram(dl, kpnp_dg_span(&rx), AT(1000u)) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_next(dl, &m) == KPNP_EMPTY);
	st = get_stats(dl);
	TEST_CHECK(st.stream_held_max == 6u);
	TEST_CHECK(st.stream0_delivered == 0u && st.stream1_delivered == 0u);

	kpnp_dg_start(&rx, DS_CONN, 1u);
	kpnp_dg_stream(&rx, 0u, 0u, s0, 2u);
	kpnp_dg_stream(&rx, 1u, 0u, s1, 3u);
	TEST_ASSERT(kpnp_delivery_datagram(dl, kpnp_dg_span(&rx), AT(2000u)) == KPNP_OK);
	while (kpnp_delivery_next(dl, &m) == KPNP_OK) {
	}
	st = get_stats(dl);
	TEST_CHECK(st.stream0_delivered == 8u && st.stream1_delivered == 5u);
	TEST_CHECK(st.stream_held_max == 6u);
}

static void check_pacing_counts(void)
{
	static const uint8_t s0_msg[5] = { 17u, 3u, 'a', 'b', 'c' };
	const kpnp_pacing_counts *pc;
	kpnp_delivery_msg m;
	kpnp_dg rx;
	ds_dg g;
	kpnp_conn_stats st;
	uint32_t i;

	ds_open_as(KPNP_FROM_CLIENT);
	kpnp_dg_start(&rx, DS_CONN, 0u);
	kpnp_dg_stream(&rx, 0u, 0u, s0_msg, sizeof s0_msg);
	TEST_ASSERT(kpnp_delivery_datagram(dl, kpnp_dg_span(&rx), AT(0u)) == KPNP_OK);
	while (kpnp_delivery_next(dl, &m) == KPNP_OK) {
	}
	TEST_ASSERT(ds_poll(100000u, &g) == KPNP_OK);
	TEST_CHECK(g.n == KPNP_HEADER_WITH_ACK);

	ds_hello(100000u, 576u, 2500u, 65536u, 65536u);
	for (i = 0u; i < 12u; i++) {
		TEST_ASSERT(ds_stream(0u, 48u, 150u, (uint8_t)i) == KPNP_OK);
	}
	while (ds_poll(100000u, &g) == KPNP_OK) {
	}
	TEST_ASSERT(ds_poll(100000u, &g) == KPNP_EMPTY);
	TEST_ASSERT(ds_poll(400000u, &g) == KPNP_OK);

	st = get_stats(dl);
	pc = kpnp_pacing_counts_of(dl->pacing);
	TEST_CHECK(st.empty_sent == 1u && st.empty_sent == pc->empty_sent);
	TEST_CHECK(st.paced.v > 0u && st.paced.v == pc->paced.v);
}

/* Queues a direct INPUT message of n bytes of fill that never expires. */
static kpnp_result ds_direct(size_t n, uint8_t fill)
{
	static uint8_t body[512];

	memset(body, fill, sizeof body);
	return kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_INPUT), kpnp_span_of(body, n), AT(UINT64_MAX));
}

static void gathers_pacing_and_window_stalled(void)
{
	ds_open o;
	ds_dg g;
	kpnp_conn_stats st;

	check_pacing_counts();

	/* history-full stall: accumulates while stalled and stays flat once cleared. */
	memset(&o, 0, sizeof o);
	o.side = KPNP_FROM_CLIENT;
	o.history = 1u;
	o.ignore_rate = 1u;
	ds_start(&o);
	TEST_ASSERT(ds_stream(0u, 48u, 10u, 1u) == KPNP_OK);
	TEST_ASSERT(ds_poll(1000u, &g) == KPNP_OK);
	TEST_ASSERT(ds_stream(0u, 48u, 10u, 2u) == KPNP_OK);
	TEST_CHECK(ds_poll(2000u, &g) == KPNP_EMPTY);
	st = get_stats(dl);
	TEST_CHECK(st.window_stalled.v == 0u);
	TEST_CHECK(ds_poll(5000u, &g) == KPNP_EMPTY);
	TEST_CHECK(get_stats(dl).window_stalled.v == 3000u);
	TEST_ASSERT(ds_feed(7000u, 0u, 0, 0u) == KPNP_OK);
	TEST_ASSERT(ds_poll(7000u, &g) == KPNP_OK);
	TEST_CHECK(get_stats(dl).window_stalled.v == 5000u);
	TEST_CHECK(ds_poll(20000u, &g) == KPNP_EMPTY);
	TEST_CHECK(get_stats(dl).window_stalled.v == 5000u);

	/* peer-window stall: from the poll whose datagram filled the window (window 16, a message of 34 bytes framed)
	   to the one after the ack that lets the last bytes go, flat afterwards. */
	ds_open_as(KPNP_FROM_CLIENT);
	ds_hello(0u, 1200u, 10000000u, 16u, 65536u);
	TEST_ASSERT(ds_stream(0u, 48u, 32u, 3u) == KPNP_OK);
	TEST_ASSERT(ds_poll(1000u, &g) == KPNP_OK);
	TEST_CHECK(ds_poll(2000u, &g) == KPNP_EMPTY);
	TEST_CHECK(ds_poll(5000u, &g) == KPNP_EMPTY);
	TEST_CHECK(get_stats(dl).window_stalled.v == 4000u);
	TEST_ASSERT(ds_feed(7000u, 0u, 0, 0u) == KPNP_OK);
	TEST_ASSERT(ds_poll(7000u, &g) == KPNP_OK); /* bytes 16 to 32: the window is full again */
	TEST_CHECK(get_stats(dl).window_stalled.v == 6000u);
	TEST_ASSERT(ds_feed(8000u, 1u, 1, 0u) == KPNP_OK);
	TEST_ASSERT(ds_poll(8000u, &g) == KPNP_OK); /* the last two bytes */
	TEST_CHECK(get_stats(dl).window_stalled.v == 7000u);
	TEST_CHECK(ds_poll(20000u, &g) == KPNP_EMPTY);
	TEST_CHECK(get_stats(dl).window_stalled.v == 7000u);

	/* a poll the rate holds does not end a stall: the window stays full from 1000 while direct messages use up
	   the allowance (rate 1000, burst two datagrams of 576) */
	ds_open_as(KPNP_FROM_CLIENT);
	ds_hello(0u, 576u, 1000u, 16u, 65536u);
	TEST_ASSERT(ds_stream(0u, 48u, 32u, 3u) == KPNP_OK);
	TEST_ASSERT(ds_poll(1000u, &g) == KPNP_OK);
	TEST_ASSERT(ds_direct(500u, 8u) == KPNP_OK);
	TEST_ASSERT(ds_poll(1000u, &g) == KPNP_OK);
	TEST_ASSERT(ds_direct(500u, 9u) == KPNP_OK);
	TEST_ASSERT(ds_poll(1000u, &g) == KPNP_OK);
	TEST_ASSERT(ds_direct(500u, 10u) == KPNP_OK);
	TEST_CHECK(ds_poll(2000u, &g) == KPNP_EMPTY); /* held by the rate */
	TEST_CHECK(ds_poll(5000u, &g) == KPNP_EMPTY);
	TEST_CHECK(get_stats(dl).window_stalled.v == 4000u);

	/* pre-HELLO 4096-byte cap stall, and post-close clamping of window_stalled. */
	memset(&o, 0, sizeof o);
	o.side = KPNP_FROM_CLIENT;
	o.ignore_rate = 1u;
	ds_start(&o);
	TEST_ASSERT(ds_stream(0u, 48u, 4090u, 4u) == KPNP_OK);
	TEST_ASSERT(ds_stream(0u, 48u, 20u, 5u) == KPNP_OK);
	while (ds_poll(1000u, &g) == KPNP_OK) {
	}
	/* the final EMPTY poll at 1000u started the stall clock */
	TEST_CHECK(ds_poll(2000u, &g) == KPNP_EMPTY);
	TEST_CHECK(ds_poll(6000u, &g) == KPNP_EMPTY);
	TEST_CHECK(get_stats(dl).window_stalled.v == 5000u);
	TEST_ASSERT(kpnp_delivery_close(dl, kpnp_close_reason_of(0u), NO_BYTES, AT(8000u)) == KPNP_OK);
	TEST_CHECK(get_stats(dl).window_stalled.v == 7000u);
	TEST_CHECK(ds_feed(50000u, 0u, -1, 0u) == KPNP_E_CLOSED);
	TEST_CHECK(get_stats(dl).window_stalled.v == 7000u);
}

static void direct_dropped_and_direct_to_stream(void)
{
	uint8_t big[600];
	static const uint8_t snap_body[4] = { 1u, 2u, 3u, 4u };
	ds_dg g;
	kpnp_conn_stats st;

	ds_open_as(KPNP_FROM_SERVER);
	memset(big, 0x42, sizeof big);
	TEST_ASSERT(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_EVENT),
		kpnp_span_of(big, sizeof big), AT(1000000u)) == KPNP_OK);
	TEST_ASSERT(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_SNAP),
		kpnp_span_of(snap_body, sizeof snap_body), AT(5000u)) == KPNP_OK);
	TEST_ASSERT(ds_poll(6000u, &g) == KPNP_OK);
	st = get_stats(dl);
	TEST_CHECK(st.direct_to_stream == 1u);
	TEST_CHECK(st.direct_dropped == 1u);
	TEST_CHECK(st.diagnostics == 1u);
}

static void count_only_codes_never_queue_events(void)
{
	kpnp_delivery_diag ev;
	kpnp_conn_stats st;
	uint8_t snap_body[2] = { 1u, 2u };
	ds_dg g;

	ds_open_as(KPNP_FROM_SERVER);
	TEST_ASSERT(ds_feed(100u, 40u, -1, 0u) == KPNP_OK);
	TEST_CHECK(ds_feed(200u, 40u, -1, 0u) == KPNP_DISCARDED);
	TEST_CHECK(ds_feed(300u, 0u, -1, 0u) == KPNP_DISCARDED);
	TEST_ASSERT(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_SNAP),
		kpnp_span_of(snap_body, sizeof snap_body), AT(350u)) == KPNP_OK);
	(void)ds_poll(400u, &g);
	TEST_ASSERT(kpnp_delivery_close(dl, kpnp_close_reason_of(0u), NO_BYTES, AT(500u)) == KPNP_OK);
	TEST_CHECK(ds_feed(600u, 41u, -1, 0u) == KPNP_E_CLOSED);

	st = get_stats(dl);
	TEST_CHECK(st.diagnostics == 4u);
	TEST_CHECK(dl->diag_counts[KPNP_DIAG_DUPLICATE] == 1u);
	TEST_CHECK(dl->diag_counts[KPNP_DIAG_TOO_OLD] == 1u);
	TEST_CHECK(dl->diag_counts[KPNP_DIAG_DIRECT_EXPIRED] == 1u);
	TEST_CHECK(dl->diag_counts[KPNP_DIAG_AFTER_CLOSE] == 1u);
	TEST_CHECK(kpnp_delivery_next_diag(dl, &ev) == KPNP_EMPTY);
}

static void rtt_no_sample_cases(void)
{
	kpnp_delivery_diag ev;
	kpnp_dg rx;
	ds_open o;

	memset(&o, 0, sizeof o);
	o.side = KPNP_FROM_CLIENT;
	o.history = 128u;
	o.ignore_rate = 1u;
	ds_start(&o);
	send_seq_burst(4u, 10000u);

	/* (a) ack_delay == 255 counts RTT_NO_SAMPLE; it is count-only, so no event is queued for it. */
	kpnp_dg_start(&rx, DS_CONN, 0u);
	kpnp_dg_acking(&rx, 0u, 0u, 255u);
	TEST_ASSERT(kpnp_delivery_datagram(dl, kpnp_dg_span(&rx), AT(100000u)) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_next_diag(dl, &ev) == KPNP_EMPTY);
	TEST_CHECK(dl->diag_counts[KPNP_DIAG_RTT_NO_SAMPLE] == 1u);
	kpnp_dg_start(&rx, DS_CONN, 1u);
	kpnp_dg_acking(&rx, 0u, 0u, 255u);
	TEST_ASSERT(kpnp_delivery_datagram(dl, kpnp_dg_span(&rx), AT(2000000u)) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_next_diag(dl, &ev) == KPNP_EMPTY);
	TEST_CHECK(dl->diag_counts[KPNP_DIAG_RTT_NO_SAMPLE] == 1u);

	/* (b) ack_delay * 1000 > elapsed (25ms > 10ms) counts RTT_NO_SAMPLE. */
	send_seq_burst(1u, 2000000u); /* seq 4 */
	kpnp_dg_start(&rx, DS_CONN, 2u);
	kpnp_dg_acking(&rx, 4u, 0u, 25u);
	TEST_ASSERT(kpnp_delivery_datagram(dl, kpnp_dg_span(&rx), AT(2010000u)) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_next_diag(dl, &ev) == KPNP_EMPTY);
	TEST_CHECK(dl->diag_counts[KPNP_DIAG_RTT_NO_SAMPLE] == 2u);

	/* (c) out-of-ring ack (>64 datagrams old, newer than the newest usable ack, 4) counts; an older out-of-ring ack does
	   not. */
	send_seq_burst(65u, 3500000u); /* seq 5..69 (next = 70, last = 69) */
	kpnp_dg_start(&rx, DS_CONN, 3u);
	kpnp_dg_acking(&rx, 5u, 0u, 0u);
	TEST_ASSERT(kpnp_delivery_datagram(dl, kpnp_dg_span(&rx), AT(3500000u)) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_next_diag(dl, &ev) == KPNP_EMPTY);
	TEST_CHECK(dl->diag_counts[KPNP_DIAG_RTT_NO_SAMPLE] == 3u);
	kpnp_dg_start(&rx, DS_CONN, 4u);
	kpnp_dg_acking(&rx, 2u, 0u, 0u); /* older than the newest usable ack, 5 */
	TEST_ASSERT(kpnp_delivery_datagram(dl, kpnp_dg_span(&rx), AT(5000000u)) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_next_diag(dl, &ev) == KPNP_EMPTY);
	TEST_CHECK(dl->diag_counts[KPNP_DIAG_RTT_NO_SAMPLE] == 3u);

	/* Ring-slot reuse: sending seq 64 wrapped slot 0, so the window no longer records that slot as named. */
	kpnp_dg_start(&rx, DS_CONN, 5u);
	kpnp_dg_acking(&rx, 64u, 0u, 255u);
	TEST_ASSERT(kpnp_delivery_datagram(dl, kpnp_dg_span(&rx), AT(6500000u)) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_next_diag(dl, &ev) == KPNP_EMPTY);
	TEST_CHECK(dl->diag_counts[KPNP_DIAG_RTT_NO_SAMPLE] == 4u);
}

static void discard_and_survived_events_and_rate_limit(void)
{
	static const uint32_t expected_fifo[KPNP_DELIVERY_DIAG_QUEUE] = {
		KPNP_DIAG_SHORT_HEADER,
		KPNP_DIAG_BAD_FLAGS,
		KPNP_DIAG_SEALED,
		KPNP_DIAG_WRONG_CONN,
		KPNP_DIAG_BAD_FRAMING,
		KPNP_DIAG_ACK_IGNORED,
		KPNP_DIAG_SNAP_NO_ROOM,
		KPNP_DIAG_CANNOT_HOLD_CLASS,
	};
	kpnp_delivery_diag ev;
	kpnp_dg rx;
	ds_open o;
	uint32_t i;
	uint64_t before;

	ds_open_as(KPNP_FROM_CLIENT);
	feed_short(0u);
	feed_short(999999u);
	TEST_CHECK(kpnp_delivery_next_diag(dl, &ev) == KPNP_OK);
	TEST_CHECK(ev.diag == KPNP_DIAG_SHORT_HEADER && ev.code == KPNP_DISCARDED && ev.when.v == 0u);
	TEST_CHECK(ev.has_msg_type == 0u && ev.text.n > 0u);
	TEST_CHECK(kpnp_delivery_next_diag(dl, &ev) == KPNP_EMPTY);
	feed_short(1000000u);
	TEST_CHECK(kpnp_delivery_next_diag(dl, &ev) == KPNP_OK);
	TEST_CHECK(ev.diag == KPNP_DIAG_SHORT_HEADER && ev.when.v == 1000000u);

	kpnp_dg_start(&rx, DS_CONN, 0u);
	kpnp_dg_acking(&rx, 5u, 0u, 0u);
	TEST_ASSERT(kpnp_delivery_datagram(dl, kpnp_dg_span(&rx), AT(1000000u)) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_next_diag(dl, &ev) == KPNP_OK);
	TEST_CHECK(ev.diag == KPNP_DIAG_ACK_IGNORED && ev.code == KPNP_OK);

	/* Queue full: verify per-code counts, FIFO order, drop of 9th non-ending code without updating diag_last. */
	memset(&o, 0, sizeof o);
	o.side = KPNP_FROM_CLIENT;
	o.history = 128u;
	ds_start(&o);
	fill_diag_queue(5000000u);
	TEST_CHECK(dl->diag_counts[KPNP_DIAG_BAD_FLAGS] == 1u);
	TEST_CHECK(dl->diag_counts[KPNP_DIAG_SEALED] == 1u);
	TEST_CHECK(dl->diag_counts[KPNP_DIAG_WRONG_CONN] == 1u);
	TEST_CHECK(dl->diag_counts[KPNP_DIAG_BAD_FRAMING] == 1u);
	before = get_stats(dl).diagnostics;
	kpnp_delivery_note_diag(dl, KPNP_DIAG_CANNOT_HOLD_VALUE, KPNP_E_CANNOT_HOLD, NULL);
	TEST_CHECK(get_stats(dl).diagnostics == before + 1u);
	TEST_CHECK(dl->diag_counts[KPNP_DIAG_CANNOT_HOLD_VALUE] == 1u);
	for (i = 0u; i < KPNP_DELIVERY_DIAG_QUEUE; i++) {
		TEST_CHECK(kpnp_delivery_next_diag(dl, &ev) == KPNP_OK && ev.diag == expected_fifo[i]);
	}
	TEST_CHECK(kpnp_delivery_next_diag(dl, &ev) == KPNP_EMPTY);
	kpnp_delivery_note_diag(dl, KPNP_DIAG_CANNOT_HOLD_VALUE, KPNP_E_CANNOT_HOLD, NULL);
	TEST_CHECK(kpnp_delivery_next_diag(dl, &ev) == KPNP_OK && ev.diag == KPNP_DIAG_CANNOT_HOLD_VALUE);
}

static void check_given_up_acks(void)
{
	static const uint8_t one = 0x01u;
	kpnp_delivery_diag ev;
	ds_open o;
	ds_dg g;
	uint32_t i;
	bool saw_ended = false;

	memset(&o, 0, sizeof o);
	o.side = KPNP_FROM_CLIENT;
	o.ignore_rate = 1u;
	ds_start(&o);
	for (i = 0u; i < 16384u; i++) {
		TEST_ASSERT(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_INPUT),
			kpnp_span_of(&one, 1u), AT(UINT64_MAX)) == KPNP_OK);
		TEST_ASSERT(ds_poll(0u, &g) == KPNP_OK);
	}
	TEST_CHECK(ds_poll(0u, &g) == KPNP_EMPTY);
	while (kpnp_delivery_next_diag(dl, &ev) == KPNP_OK) {
		if (ev.diag == KPNP_DIAG_GIVEN_UP_ACKS) {
			saw_ended = true;
			TEST_CHECK(ev.code == KPNP_E_CLOSED && ev.has_msg_type == 0u);
		}
	}
	TEST_CHECK(saw_ended);
}

static void protocol_and_ended_events_always_emit(void)
{
	static const uint32_t after_evict[KPNP_DELIVERY_DIAG_QUEUE - 1u] = {
		KPNP_DIAG_BAD_FLAGS,
		KPNP_DIAG_SEALED,
		KPNP_DIAG_WRONG_CONN,
		KPNP_DIAG_BAD_FRAMING,
		KPNP_DIAG_ACK_IGNORED,
		KPNP_DIAG_SNAP_NO_ROOM,
		KPNP_DIAG_CANNOT_HOLD_CLASS,
	};
	kpnp_delivery_diag ev;
	kpnp_dg rx;
	ds_open o;
	ds_dg g;
	uint32_t i;

	/* Protocol error evicts oldest (SHORT_HEADER) and delivers remaining 7 + UNKNOWN_TYPE in FIFO order. */
	memset(&o, 0, sizeof o);
	o.side = KPNP_FROM_CLIENT;
	o.history = 128u;
	ds_start(&o);
	fill_diag_queue(1000000u);
	kpnp_dg_start(&rx, DS_CONN, 2u);
	kpnp_dg_raw(&rx, "\x3F\x00", 2u);
	TEST_CHECK(kpnp_delivery_datagram(dl, kpnp_dg_span(&rx), AT(1001001u)) == KPNP_E_PROTOCOL);
	for (i = 0u; i < KPNP_DELIVERY_DIAG_QUEUE - 1u; i++) {
		TEST_CHECK(kpnp_delivery_next_diag(dl, &ev) == KPNP_OK && ev.diag == after_evict[i]);
	}
	TEST_CHECK(kpnp_delivery_next_diag(dl, &ev) == KPNP_OK);
	TEST_CHECK(ev.diag == KPNP_DIAG_UNKNOWN_TYPE && ev.code == KPNP_E_PROTOCOL);
	TEST_CHECK(ev.has_msg_type == 1u && ev.msg_type.v == 63u);
	TEST_CHECK(kpnp_delivery_next_diag(dl, &ev) == KPNP_EMPTY);

	/* Ended diagnostic (silence) evicts oldest when queue is full. */
	ds_start(&o);
	fill_diag_queue(1000000u);
	TEST_CHECK(ds_poll(31001001u, &g) == KPNP_EMPTY);
	for (i = 0u; i < KPNP_DELIVERY_DIAG_QUEUE - 1u; i++) {
		TEST_CHECK(kpnp_delivery_next_diag(dl, &ev) == KPNP_OK && ev.diag == after_evict[i]);
	}
	TEST_CHECK(kpnp_delivery_next_diag(dl, &ev) == KPNP_OK);
	TEST_CHECK(ev.diag == KPNP_DIAG_GIVEN_UP_SILENCE && ev.code == KPNP_E_CLOSED && ev.has_msg_type == 0u);
	TEST_CHECK(kpnp_delivery_next_diag(dl, &ev) == KPNP_EMPTY);

	check_given_up_acks();
}

static void next_diag_null_and_empty(void)
{
	kpnp_delivery_diag ev;

	ds_open_as(KPNP_FROM_CLIENT);
	TEST_CHECK(kpnp_delivery_next_diag(NULL, &ev) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_next_diag(dl, NULL) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_next_diag(dl, &ev) == KPNP_EMPTY);
}

TEST_LIST = {
	{ "initial_stats_and_age", initial_stats_and_age },
	{ "stats_input_rule_and_canary", stats_input_rule_and_canary },
	{ "datagram_and_byte_counters", datagram_and_byte_counters },
	{ "gathers_ackwin_counts", gathers_ackwin_counts },
	{ "gathers_streams_counts", gathers_streams_counts },
	{ "gathers_pacing_and_window_stalled", gathers_pacing_and_window_stalled },
	{ "direct_dropped_and_direct_to_stream", direct_dropped_and_direct_to_stream },
	{ "count_only_codes_never_queue_events", count_only_codes_never_queue_events },
	{ "rtt_no_sample_cases", rtt_no_sample_cases },
	{ "discard_and_survived_events_and_rate_limit", discard_and_survived_events_and_rate_limit },
	{ "protocol_and_ended_events_always_emit", protocol_and_ended_events_always_emit },
	{ "next_diag_null_and_empty", next_diag_null_and_empty },
	{ NULL, NULL }
};
