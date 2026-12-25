/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.delivery_tx: the send path of one connection's datagrams (src/conn/kpnp_delivery.h: stream, direct,
   peer_hello, peer_rate, poll, wake; Sections 4.5, 5.1, 5.3, 5.4, 5.5, 5.6 and 6.4). Datagrams are polled into
   copies and taken apart by tests/support/kpnp_test_dsend.h; what a poll must not have changed is read from the parts
   of the object (white-box). The CLOSE tests are in test_delivery_close.c. */

#include "kpnp_test_dsend.h"

/* The peer's datagrams are numbered from here by ds_ack_all. */
static uint16_t peer_seq;

/* Polls at t until nothing is left, acknowledging each datagram with a datagram of the peer. *max_end and *max_len
   are the highest stream 0 byte and the longest datagram seen. */
static void run_acking(uint64_t t, uint64_t *max_end, size_t *max_len)
{
	ds_dg g;

	while (ds_poll(t, &g) == KPNP_OK) {
		uint64_t end = ds_stream_end(&g, 0u);

		*max_end = end > *max_end ? end : *max_end;
		*max_len = g.n > *max_len ? g.n : *max_len;
		TEST_ASSERT(ds_feed(t, peer_seq++, ds_seq(&g), 0u) == KPNP_OK);
	}
}

/* ---- the acknowledgement fields (REQ-ACK-001) ---- */

static void ack_flag_follows_the_first_receive(void)
{
	ds_dg g;
	uint64_t t;
	size_t seen = 0u;

	ds_open_as(KPNP_FROM_CLIENT);
	TEST_ASSERT(ds_send_hello(0u) == KPNP_OK);
	TEST_ASSERT(ds_poll(0u, &g) == KPNP_OK);
	TEST_CHECK(!ds_has_ack(&g));
	TEST_CHECK(g.n == KPNP_HEADER_MIN + 4u + 5u); /* the STREAM message: type, length, stream, offset, the HELLO */
	TEST_CHECK(ds_seq(&g) == 0u);
	TEST_ASSERT(ds_feed(1000u, 0u, -1, 0u) == KPNP_OK);
	TEST_ASSERT(ds_stream(0u, 48u, 1u, 7u) == KPNP_OK);
	TEST_ASSERT(ds_poll(1000u, &g) == KPNP_OK);
	TEST_CHECK(ds_has_ack(&g));
	TEST_CHECK(g.b[7] == 0u && g.b[8] == 0u); /* ack = 0 */
	TEST_CHECK(g.b[9] == 0u && g.b[10] == 0u && g.b[11] == 0u && g.b[12] == 0u);
	TEST_CHECK(ds_seq(&g) == 1u);
	for (t = 100000u; t <= 3000000u; t += 100000u) {
		while (ds_poll(t, &g) == KPNP_OK) {
			TEST_CHECK(ds_has_ack(&g));
			seen++;
		}
	}
	TEST_CHECK(seen >= 2u);
}

static void ack_fields_name_what_was_received(void)
{
	ds_dg g;
	kpnp_dg d;

	ds_open_as(KPNP_FROM_SERVER);
	TEST_ASSERT(ds_feed(0u, 0u, -1, 0u) == KPNP_OK);
	TEST_ASSERT(ds_feed(0u, 1u, -1, 0u) == KPNP_OK);
	kpnp_dg_start(&d, DS_CONN, 3u);
	TEST_ASSERT(kpnp_delivery_datagram(dl, kpnp_dg_span(&d), AT(5000u)) == KPNP_OK);
	TEST_ASSERT(ds_stream(0u, 48u, 1u, 1u) == KPNP_OK);
	TEST_ASSERT(ds_poll(9000u, &g) == KPNP_OK);
	TEST_CHECK(ds_has_ack(&g));
	TEST_CHECK(g.b[7] == 3u);  /* the highest sequence received */
	TEST_CHECK(g.b[9] == 0x06u); /* bit 0: sequence 2 was not received; bits 1 and 2: sequences 1 and 0 were */
	TEST_CHECK(g.b[13] == 4u); /* the ack delay: 9000 - 5000 microseconds, in whole milliseconds */
}

/* ---- a discarded datagram is no acknowledgement (REQ-HDR-010, REQ-ACK-007) ---- */

static void discarded_datagram_is_not_an_acknowledgement(void)
{
	ds_dg g;
	kpnp_dg d;

	ds_open_as(KPNP_FROM_CLIENT);
	TEST_ASSERT(ds_send_hello(0u) == KPNP_OK);
	TEST_ASSERT(ds_poll(0u, &g) == KPNP_OK);
	kpnp_dg_start(&d, DS_CONN, 0u);
	kpnp_dg_acking(&d, 0u, 0u, 0u);
	kpnp_dg_raw(&d, "\x30\x10", 2u); /* a message that runs past the datagram: 6.2 discards it */
	TEST_CHECK(kpnp_delivery_datagram(dl, kpnp_dg_span(&d), AT(1000u)) == KPNP_DISCARDED);
	TEST_CHECK(ds_poll(306249u, &g) == KPNP_EMPTY);
	TEST_ASSERT(ds_poll(306250u, &g) == KPNP_OK);
	TEST_CHECK(ds_covers(&g, 0u, 0u, 5u));
	TEST_CHECK(!ds_has_ack(&g)); /* nothing was received, so nothing is acknowledged */
	TEST_CHECK(ds_seq(&g) == 1u);
}

/* ---- the schedule of resends (5.4) ---- */

static void policy_loss_schedule(void)
{
	ds_dg g;

	ds_open_as(KPNP_FROM_CLIENT);
	TEST_ASSERT(ds_send_hello(0u) == KPNP_OK);
	TEST_CHECK(kpnp_time_eq(kpnp_delivery_wake(dl), AT(0u)));
	TEST_ASSERT(ds_poll(0u, &g) == KPNP_OK);
	TEST_CHECK(kpnp_time_eq(kpnp_delivery_wake(dl), AT(0u))); /* it may have more */
	TEST_CHECK(ds_poll(0u, &g) == KPNP_EMPTY);
	TEST_CHECK(kpnp_time_eq(kpnp_delivery_wake(dl), AT(306250u)));
	TEST_CHECK(ds_poll(306249u, &g) == KPNP_EMPTY);
	TEST_ASSERT(ds_poll(306250u, &g) == KPNP_OK); /* P: 250 ms and an eighth of it and the peer's 25 ms */
	TEST_CHECK(ds_covers(&g, 0u, 0u, 5u));
	TEST_CHECK(ds_poll(918749u, &g) == KPNP_EMPTY);
	TEST_ASSERT(ds_poll(918750u, &g) == KPNP_OK); /* twice P after it */
	TEST_CHECK(ds_covers(&g, 0u, 0u, 5u));
}

static void policy_period_fixed_at_send(void)
{
	ds_dg g;

	ds_open_as(KPNP_FROM_CLIENT);
	TEST_ASSERT(ds_send_hello(0u) == KPNP_OK);
	TEST_ASSERT(ds_poll(0u, &g) == KPNP_OK);
	ds_hello_ack_delay(1000u, 100000u); /* the peer's ack_delay is now 100 ms */
	TEST_CHECK(ds_poll(306249u, &g) == KPNP_EMPTY);
	TEST_ASSERT(ds_poll(306250u, &g) == KPNP_OK); /* P was fixed when the datagram was sent */
	TEST_CHECK(ds_covers(&g, 0u, 0u, 5u));
}

static void open_backoff_longest(void)
{
	ds_dg g;

	ds_open_as(KPNP_FROM_CLIENT);
	TEST_ASSERT(ds_stream(0u, 48u, 1u, 1u) == KPNP_OK);
	TEST_ASSERT(ds_poll(0u, &g) == KPNP_OK); /* bytes 0 to 3, P of 306250 */
	ds_hello_ack_delay(500u, 100000u);
	TEST_ASSERT(ds_stream(0u, 48u, 1u, 2u) == KPNP_OK);
	TEST_ASSERT(ds_poll(1000u, &g) == KPNP_OK); /* bytes 3 to 6, P of 381250 */
	TEST_ASSERT(ds_poll(400000u, &g) == KPNP_OK); /* both ran out: one datagram sends both again */
	TEST_CHECK(ds_covers(&g, 0u, 0u, 6u));
	TEST_CHECK(ds_poll(1162499u, &g) == KPNP_EMPTY); /* 2 * 381250 after it, not 2 * 306250 */
	TEST_ASSERT(ds_poll(1162500u, &g) == KPNP_OK);
	TEST_CHECK(ds_covers(&g, 0u, 0u, 6u));
}

/* ---- before the peer's HELLO (4.5, REQ-HELLO-013) ---- */

static void pre_hello_limits_hold(void)
{
	uint64_t max_end = 0u;
	size_t max_len = 0u;
	uint64_t t;

	ds_open_as(KPNP_FROM_CLIENT);
	peer_seq = 0u;
	TEST_ASSERT(ds_stream(0u, 48u, 3000u, 1u) == KPNP_OK);
	TEST_ASSERT(ds_stream(0u, 48u, 3000u, 2u) == KPNP_OK);
	for (t = 0u; t <= 3000000u; t += 10000u) {
		run_acking(t, &max_end, &max_len);
	}
	TEST_CHECK(max_len <= KPNP_PRE_HELLO_MTU);
	TEST_CHECK(max_len > 500u);
	TEST_CHECK(max_end == 4096u); /* no byte at an offset of 4096 or more, though U reached 4096 */
	TEST_CHECK(kpnp_delivery_unacked(dl, kpnp_stream_id_of(0u)).v == 4096u);
	ds_hello(3000000u, 1200u, 100000u, 65536u, 65536u);
	for (t = 3000000u; t <= 4000000u; t += 10000u) {
		run_acking(t, &max_end, &max_len);
	}
	TEST_CHECK(max_end == 6006u);
	TEST_CHECK(max_len > KPNP_PRE_HELLO_MTU);
	TEST_CHECK(kpnp_delivery_unacked(dl, kpnp_stream_id_of(0u)).v == 6006u);
}

static void pre_hello_message_body_limit(void)
{
	ds_open_as(KPNP_FROM_CLIENT);
	TEST_CHECK(ds_stream(0u, 48u, 4097u, 1u) == KPNP_E_LIMIT);
	TEST_CHECK(ds_stream(0u, 48u, 4096u, 1u) == KPNP_OK);
	ds_hello(0u, 1200u, 100000u, 65536u, 8000u);
	TEST_CHECK(ds_stream(0u, 48u, 5000u, 1u) == KPNP_OK);
	TEST_CHECK(ds_stream(0u, 48u, 8001u, 1u) == KPNP_E_LIMIT);
}

static void pre_hello_rate_paces_poll(void)
{
	ds_dg g;
	uint64_t total = 0u;
	uint64_t t;
	size_t i;

	ds_open_as(KPNP_FROM_CLIENT);
	for (i = 0u; i < 4u; i++) {
		TEST_ASSERT(ds_stream(0u, 48u, 4000u, 1u) == KPNP_OK);
	}
	for (t = 0u; t <= 2000000u; t += 1000u) {
		while (ds_poll(t, &g) == KPNP_OK) {
			total += g.n;
			/* 25000 bytes a second and a burst of two datagrams of 576 (REQ-HELLO-013, REQ-RATE-003) */
			TEST_ASSERT(total <= 25000u * t / 1000000u + 2500u);
		}
	}
	TEST_CHECK(total >= 4096u);
}

/* ---- size and the peer's HELLO (5.5) ---- */

static void poll_never_passes_the_mtu(void)
{
	ds_dg g;
	uint8_t tight[699];
	size_t n = 0u;
	size_t most = 0u;
	uint64_t t;
	uint64_t sent;
	kpnp_seq next;

	ds_open_as(KPNP_FROM_CLIENT);
	ds_hello(0u, 700u, 10000000u, 65536u, 65536u);
	TEST_ASSERT(ds_stream(0u, 48u, 3000u, 1u) == KPNP_OK);
	TEST_ASSERT(ds_stream(0u, 48u, 3000u, 2u) == KPNP_OK);
	/* out smaller than the peer's mtu: nothing changes (REQ-RATE-001) */
	sent = dl->counts.datagrams_sent;
	next = kpnp_ackwin_next_seq(dl->ack);
	TEST_CHECK(kpnp_delivery_poll(dl, AT(0u), kpnp_mspan_of(tight, sizeof tight), &n) == KPNP_E_BUFFER);
	TEST_CHECK(n == 0u);
	TEST_CHECK(dl->counts.datagrams_sent == sent);
	TEST_CHECK(kpnp_seq_eq(kpnp_ackwin_next_seq(dl->ack), next));
	for (t = 0u; t < 20000u; t += 1000u) {
		while (ds_poll(t, &g) == KPNP_OK) {
			TEST_ASSERT(g.n <= 700u);
			most = g.n > most ? g.n : most;
		}
	}
	TEST_CHECK(most == 700u);
}

static void rate_holds_the_poll(void)
{
	ds_dg g;
	uint64_t total = 0u;
	uint64_t t;
	size_t i;

	ds_open_as(KPNP_FROM_CLIENT);
	ds_hello(0u, 576u, 2500u, 65536u, 65536u); /* the least rate: B is two datagrams, 1152 bytes */
	for (i = 0u; i < 4u; i++) {
		TEST_ASSERT(ds_stream(0u, 48u, 4000u, 1u) == KPNP_OK);
	}
	for (t = 0u; t <= 4000000u; t += 1000u) {
		while (ds_poll(t, &g) == KPNP_OK) {
			total += g.n;
			TEST_ASSERT(total <= 2500u * t / 1000000u + 1152u); /* REQ-RATE-003 */
		}
	}
	TEST_CHECK(total >= 9000u);
}

static void peer_rate_changes_what_follows(void)
{
	ds_dg g;
	uint64_t total = 0u;
	uint64_t t;

	ds_open_as(KPNP_FROM_CLIENT);
	ds_hello(0u, 576u, 100000u, 65536u, 65536u);
	TEST_ASSERT(ds_stream(0u, 48u, 4000u, 1u) == KPNP_OK);
	TEST_ASSERT(ds_stream(0u, 48u, 4000u, 1u) == KPNP_OK);
	TEST_ASSERT(ds_stream(0u, 48u, 4000u, 1u) == KPNP_OK);
	TEST_ASSERT(kpnp_delivery_peer_rate(dl, kpnp_rate_of(2500u), AT(0u)) == KPNP_OK);
	for (t = 0u; t <= 2000000u; t += 1000u) {
		while (ds_poll(t, &g) == KPNP_OK) {
			total += g.n;
		}
	}
	TEST_CHECK(total <= 2500u * 2u + 1152u + 100000u / 10u); /* the new rate holds, its burst and the old one's */
	TEST_CHECK(total >= 3000u);
}

/* A server side at rate 25000 (B is 2500 bytes) that sent stream 0's 2300 bytes in two datagrams at 0, which spent
   all but about 170 bytes of the bucket, and has a direct EVENT of n bytes waiting: its poll at 4000 is held by the
   rate for room for a whole datagram, which bytes in flight that may be lost ask for. The wake before the peer
   acknowledges them is in *held. */
static void held_for_bytes_in_flight(size_t n, kpnp_time_us *held)
{
	uint8_t body[400];
	ds_dg g;

	TEST_ASSERT(n <= sizeof body);
	memset(body, 7, n);
	ds_open_as(KPNP_FROM_SERVER);
	TEST_ASSERT(ds_feed(0u, 0u, -1, 0u) == KPNP_OK);
	ds_hello(0u, 1200u, 25000u, 65536u, 65536u);
	TEST_ASSERT(ds_stream(0u, 48u, 2300u, 1u) == KPNP_OK);
	TEST_ASSERT(ds_poll(0u, &g) == KPNP_OK && ds_seq(&g) == 0u);
	TEST_ASSERT(ds_poll(0u, &g) == KPNP_OK && ds_seq(&g) == 1u);
	TEST_ASSERT(ds_poll(0u, &g) == KPNP_EMPTY);
	TEST_ASSERT(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_EVENT), kpnp_span_of(body, n),
		kpnp_time_of(UINT64_MAX)) == KPNP_OK);
	TEST_CHECK(ds_poll(4000u, &g) == KPNP_EMPTY);
	*held = kpnp_delivery_wake(dl);
	TEST_CHECK(kpnp_time_lt(AT(4000u), *held));
}

/* 5.5: the peer's datagram acknowledges every byte in flight: the EVENT the rate allows now goes at once, and the
   wake says so, not the time a whole datagram would have been allowed. */
static void acked_bytes_in_flight_let_the_held_poll_send(void)
{
	kpnp_time_us held;
	ds_dg g;

	held_for_bytes_in_flight(40u, &held);
	TEST_ASSERT(ds_feed(4000u, 1u, 1, 1u) == KPNP_OK); /* acknowledges sequences 1 and 0 and asks for nothing */
	TEST_CHECK(kpnp_time_eq(kpnp_delivery_wake(dl), AT(4000u)));
	TEST_ASSERT(ds_poll(4000u, &g) == KPNP_OK);
	TEST_CHECK(ds_has_type(&g, KPNP_MSG_EVENT));
}

/* 5.5: as above with an EVENT the rate does not allow yet: the wake moves to the time it does, before the time a
   whole datagram would have been allowed, and the poll then sends it. */
static void acked_bytes_in_flight_bring_the_held_poll_forward(void)
{
	kpnp_time_us held;
	kpnp_time_us wake;
	ds_dg g;

	held_for_bytes_in_flight(400u, &held);
	TEST_ASSERT(ds_feed(4000u, 1u, 1, 1u) == KPNP_OK);
	wake = kpnp_delivery_wake(dl);
	TEST_CHECK(kpnp_time_lt(AT(4000u), wake));
	TEST_CHECK(kpnp_time_lt(wake, held));
	TEST_CHECK(ds_poll(wake.v - 1u, &g) == KPNP_EMPTY);
	TEST_ASSERT(ds_poll(wake.v, &g) == KPNP_OK);
	TEST_CHECK(ds_has_type(&g, KPNP_MSG_EVENT));
}

/* ---- what goes direct and what goes in stream 0 (REQ-RATE-006) ---- */

static void large_direct_messages_go_on_stream_0(void)
{
	static const uint64_t types[] = {KPNP_MSG_EVENT, KPNP_MSG_LEGACY, KPNP_MSG_GAMEDATA, KPNP_MSG_CEVENT};
	static const kpnp_reg_from sides[] = {KPNP_FROM_SERVER, KPNP_FROM_SERVER, KPNP_FROM_SERVER, KPNP_FROM_CLIENT};
	uint8_t body[600];
	ds_dg g;
	size_t i;

	memset(body, 9, sizeof body);
	for (i = 0u; i < 4u; i++) {
		ds_open_as(sides[i]);
		TEST_ASSERT(kpnp_delivery_direct(dl, kpnp_msg_type_of(types[i]), kpnp_span_of(body, sizeof body),
			kpnp_time_of(UINT64_MAX)) == KPNP_OK);
		TEST_CHECK(dl->counts.direct_to_stream == 1u);
		TEST_ASSERT(ds_poll(0u, &g) == KPNP_OK);
		TEST_CHECK(ds_has_type(&g, KPNP_MSG_STREAM));
		TEST_CHECK(!ds_has_type(&g, types[i]));
		TEST_CHECK(ds_covers(&g, 0u, 0u, 100u));
	}
	/* a SNAP too large is not a stream message */
	ds_open_as(KPNP_FROM_SERVER);
	TEST_CHECK(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_SNAP), kpnp_span_of(body, sizeof body),
		kpnp_time_of(UINT64_MAX)) == KPNP_E_INVALID);
	TEST_CHECK(dl->counts.direct_to_stream == 0u);
	TEST_CHECK(ds_poll(0u, &g) == KPNP_EMPTY);
}

static void direct_to_stream_is_counted(void)
{
	uint8_t body[600];
	kpnp_conn_stats st;

	memset(body, 9, sizeof body);
	TEST_CHECK(kpnp_delivery_direct_to_stream(NULL) == 0u);
	ds_open_as(KPNP_FROM_SERVER);
	TEST_CHECK(kpnp_delivery_direct_to_stream(dl) == 0u);
	TEST_ASSERT(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_EVENT), kpnp_span_of(body, 100u),
		kpnp_time_of(UINT64_MAX)) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_direct_to_stream(dl) == 0u);
	TEST_ASSERT(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_EVENT), kpnp_span_of(body, sizeof body),
		kpnp_time_of(UINT64_MAX)) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_direct_to_stream(dl) == 1u);
	memset(&st, 0, sizeof st);
	st.size = (uint32_t)sizeof st;
	TEST_ASSERT(kpnp_delivery_stats(dl, &st) == KPNP_OK);
	TEST_CHECK(st.direct_to_stream == kpnp_delivery_direct_to_stream(dl));
}

static void direct_message_fits_the_peers_mtu(void)
{
	uint8_t body[600];
	ds_dg g;
	ds_msg m[DS_MSGS];
	size_t i;

	for (i = 0u; i < sizeof body; i++) {
		body[i] = (uint8_t)(i * 7u + 13u);
	}
	ds_open_as(KPNP_FROM_SERVER);
	ds_hello(0u, 1200u, 100000u, 4096u, 4096u);
	TEST_ASSERT(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_EVENT), kpnp_span_of(body, sizeof body),
		kpnp_time_of(UINT64_MAX)) == KPNP_OK);
	TEST_CHECK(dl->counts.direct_to_stream == 0u);
	TEST_ASSERT(ds_poll(0u, &g) == KPNP_OK);
	TEST_CHECK(ds_has_type(&g, KPNP_MSG_EVENT));
	TEST_CHECK(!ds_has_type(&g, KPNP_MSG_STREAM));
	TEST_ASSERT(ds_messages(&g, m) == 1u && m[0].type == KPNP_MSG_EVENT && m[0].body.n == sizeof body);
	TEST_CHECK(memcmp(m[0].body.p, body, sizeof body) == 0);
	/* a SNAP of 1200 bytes does not fit even then */
	TEST_CHECK(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_SNAP), kpnp_span_of(body, 1190u),
		kpnp_time_of(UINT64_MAX)) == KPNP_E_INVALID);
}

static void direct_messages_expire(void)
{
	static const uint8_t body[] = {1, 2, 3, 4};
	ds_dg g;
	ds_msg m[DS_MSGS];

	ds_open_as(KPNP_FROM_CLIENT);
	TEST_ASSERT(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_INPUT), kpnp_span_of(body, sizeof body),
		AT(1000u)) == KPNP_OK);
	TEST_CHECK(ds_poll(2000u, &g) == KPNP_EMPTY); /* still unsent at its expiry: dropped, and counted */
	TEST_CHECK(dl->counts.direct_dropped == 1u);
	TEST_ASSERT(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_INPUT), kpnp_span_of(body, sizeof body),
		AT(5000u)) == KPNP_OK);
	TEST_ASSERT(ds_poll(5000u, &g) == KPNP_OK); /* it may go while the time is not later than its expiry */
	TEST_CHECK(ds_messages(&g, m) == 1u && m[0].type == KPNP_MSG_INPUT && m[0].body.n == 4u);
	TEST_CHECK(memcmp(m[0].body.p, body, sizeof body) == 0);
	TEST_CHECK(dl->counts.direct_dropped == 1u);
}

static void direct_queue_is_bounded(void)
{
	uint8_t body[300];
	ds_open o;

	memset(&o, 0, sizeof o);
	o.side = KPNP_FROM_CLIENT;
	o.direct_queue = 1024u;
	ds_start(&o);
	memset(body, 1, sizeof body);
	TEST_CHECK(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_INPUT), kpnp_span_of(body, sizeof body),
		kpnp_time_of(UINT64_MAX)) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_INPUT), kpnp_span_of(body, sizeof body),
		kpnp_time_of(UINT64_MAX)) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_INPUT), kpnp_span_of(body, sizeof body),
		kpnp_time_of(UINT64_MAX)) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_INPUT), kpnp_span_of(body, sizeof body),
		kpnp_time_of(UINT64_MAX)) == KPNP_E_BUFFER);
}

static void send_refuses_what_this_side_may_not_send(void)
{
	/* 6.3, 6.5, REQ-UNKNOWN-003, REQ-MSG-004, REQ-MSG-005: a sender never sends what its peer must refuse */
	static const uint8_t body[] = {1};
	kpnp_span b = kpnp_span_of(body, sizeof body);
	ds_dg g;

	ds_open_as(KPNP_FROM_CLIENT);
	TEST_CHECK(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_LEGACY), b, AT(UINT64_MAX)) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_HELLO), b, AT(UINT64_MAX)) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_direct(dl, kpnp_msg_type_of(49u), b, AT(UINT64_MAX)) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_direct(dl, kpnp_msg_type_of(65u), b, AT(UINT64_MAX)) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_STREAM), b, AT(UINT64_MAX)) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_CLOSE), b, AT(UINT64_MAX)) == KPNP_E_INVALID);
	TEST_CHECK(ds_stream(0u, KPNP_MSG_INPUT, 1u, 1u) == KPNP_E_INVALID);
	TEST_CHECK(ds_stream(0u, KPNP_MSG_LEVEL, 1u, 1u) == KPNP_E_INVALID);
	TEST_CHECK(ds_stream(0u, KPNP_MSG_PAD, 1u, 1u) == KPNP_E_INVALID);
	TEST_CHECK(ds_stream(0u, 51u, 1u, 1u) == KPNP_E_INVALID);
	TEST_CHECK(ds_poll(0u, &g) == KPNP_EMPTY); /* nothing was queued */
	/* what this side may send there is taken: a core type of its own, and a type a receiver skips */
	TEST_CHECK(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_INPUT), b, AT(UINT64_MAX)) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_direct(dl, kpnp_msg_type_of(50u), b, AT(UINT64_MAX)) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_PAD), b, AT(UINT64_MAX)) == KPNP_OK);
	TEST_CHECK(ds_send_hello(0u) == KPNP_OK);
	TEST_CHECK(ds_stream(0u, KPNP_MSG_COMMAND, 1u, 1u) == KPNP_OK);

	ds_open_as(KPNP_FROM_SERVER);
	TEST_CHECK(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_INPUT), b, AT(UINT64_MAX)) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_CEVENT), b, AT(UINT64_MAX)) == KPNP_E_INVALID);
	TEST_CHECK(ds_stream(1u, KPNP_MSG_LEVEL, 1u, 1u) == KPNP_E_INVALID);
	TEST_CHECK(ds_stream(0u, KPNP_MSG_FILEDATA, 1u, 1u) == KPNP_E_INVALID);
	TEST_CHECK(ds_stream(1u, KPNP_MSG_FILEDATA, 1u, 1u) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_SNAP), b, AT(UINT64_MAX)) == KPNP_OK);
}

static void policy_fill_order(void)
{
	static const uint8_t body[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
	ds_dg g;
	ds_msg m[DS_MSGS];

	ds_open_as(KPNP_FROM_CLIENT);
	ds_hello(0u, 1200u, 100000u, 65536u, 4096u);
	TEST_ASSERT(ds_stream(0u, 48u, 100u, 1u) == KPNP_OK);
	TEST_ASSERT(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_INPUT), kpnp_span_of(body, sizeof body),
		kpnp_time_of(UINT64_MAX)) == KPNP_OK);
	TEST_ASSERT(ds_poll(0u, &g) == KPNP_OK);
	TEST_CHECK(ds_messages(&g, m) == 2u);
	TEST_CHECK(m[0].type == KPNP_MSG_STREAM && m[1].type == KPNP_MSG_INPUT);
}

static void policy_stream_zero_does_not_starve_direct(void)
{
	ds_dg g;
	uint8_t body[20];
	ds_msg m[DS_MSGS];
	size_t i;
	size_t n;

	memset(body, 3, sizeof body);
	ds_open_as(KPNP_FROM_CLIENT);
	ds_hello(0u, 1200u, 10000000u, 65536u, 65536u);
	TEST_ASSERT(ds_stream(0u, 48u, 8000u, 1u) == KPNP_OK);
	TEST_ASSERT(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_INPUT), kpnp_span_of(body, sizeof body),
		kpnp_time_of(UINT64_MAX)) == KPNP_OK);
	TEST_ASSERT(ds_poll(0u, &g) == KPNP_OK);
	n = ds_messages(&g, m);
	TEST_CHECK(n >= 3u); /* stream 0 first, then the direct message, then more of stream 0 */
	for (i = 0u; i < n; i++) {
		TEST_CHECK(i == 1u ? m[i].type == KPNP_MSG_INPUT : m[i].type == KPNP_MSG_STREAM);
	}
}

static void policy_stream_zero_does_not_starve_a_large_direct_message(void)
{
	/* a snapshot part larger than the half of the datagram that stream 0 leaves goes first in the next one, though
	   stream 0 has bytes for many datagrams */
	static uint8_t body[1000];
	ds_dg g;
	ds_msg m[DS_MSGS];
	ds_open o;

	memset(body, 3, sizeof body);
	memset(&o, 0, sizeof o);
	o.side = KPNP_FROM_SERVER;
	o.direct_queue = 2048u; /* the part and its entry in the queue */
	ds_start(&o);
	ds_hello(0u, 1200u, 10000000u, 65536u, 65536u);
	TEST_ASSERT(ds_stream(0u, 48u, 8000u, 1u) == KPNP_OK);
	TEST_ASSERT(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_SNAP), kpnp_span_of(body, sizeof body),
		kpnp_time_of(UINT64_MAX)) == KPNP_OK);
	TEST_ASSERT(ds_poll(0u, &g) == KPNP_OK);
	TEST_CHECK(!ds_has_type(&g, KPNP_MSG_SNAP)); /* stream 0's half came first; the part did not fit beside it */
	TEST_CHECK(ds_stream_end(&g, 0u) > 0u);
	TEST_ASSERT(ds_poll(0u, &g) == KPNP_OK);
	TEST_ASSERT(ds_messages(&g, m) >= 1u);
	TEST_CHECK(m[0].type == KPNP_MSG_SNAP && m[0].body.n == sizeof body);
	TEST_ASSERT(ds_poll(1000u, &g) == KPNP_OK); /* and then stream 0 has its share again (the bucket refilled) */
	TEST_CHECK(ds_stream_end(&g, 0u) > 0u && !ds_has_type(&g, KPNP_MSG_SNAP));
}

/* ---- the reserved type (6.3, REQ-UNKNOWN-006) ---- */

static void grease_goes_once_after_the_hello(void)
{
	ds_dg g;
	ds_msg m[DS_MSGS];
	ds_open o;

	memset(&o, 0, sizeof o);
	o.side = KPNP_FROM_CLIENT;
	o.grease = 1u;
	ds_start(&o);
	TEST_CHECK(ds_poll(0u, &g) == KPNP_EMPTY); /* no HELLO yet */
	TEST_ASSERT(ds_send_hello(0u) == KPNP_OK);
	TEST_ASSERT(ds_poll(0u, &g) == KPNP_OK);
	TEST_ASSERT(ds_messages(&g, m) == 2u);
	TEST_CHECK(m[0].type == KPNP_MSG_STREAM);
	TEST_CHECK(m[1].type == 62u && m[1].body.n == 0u); /* 48 + 2 * (conn mod 8): even, in 48 to 62 */
	TEST_CHECK(ds_poll(0u, &g) == KPNP_EMPTY);
	TEST_CHECK(ds_poll(1500000u, &g) == KPNP_OK);
	TEST_CHECK(!ds_has_type(&g, 62u)); /* once */
}

static void grease_waits_for_the_hellos_last_byte(void)
{
	ds_dg g;
	ds_open o;

	memset(&o, 0, sizeof o);
	o.side = KPNP_FROM_CLIENT;
	o.grease = 1u;
	ds_start(&o);
	TEST_ASSERT(ds_stream(0u, KPNP_MSG_HELLO, 1000u, 1u) == KPNP_OK); /* a HELLO that takes two datagrams */
	TEST_ASSERT(ds_poll(0u, &g) == KPNP_OK);
	TEST_CHECK(!ds_has_type(&g, 62u));
	TEST_ASSERT(ds_poll(0u, &g) == KPNP_OK);
	TEST_CHECK(ds_has_type(&g, 62u));
}

/* ---- the own ack_delay (5.3, reading 3) ---- */

/* The peer's datagram that holds a STREAM message with these bytes of its stream 0 at off, so that it asks for an
   acknowledgement. */
static void feed_asking(uint64_t t, uint16_t seq, uint64_t off, const uint8_t *bytes, size_t n)
{
	kpnp_dg d;
	kpnp_delivery_msg m;

	kpnp_dg_start(&d, DS_CONN, seq);
	kpnp_dg_stream(&d, 0u, off, bytes, n);
	TEST_ASSERT(kpnp_delivery_datagram(dl, kpnp_dg_span(&d), AT(t)) == KPNP_OK);
	while (kpnp_delivery_next(dl, &m) == KPNP_OK) {
	}
}

static void open_own_hello_sent(void)
{
	static const uint8_t frag[] = {0x09, 0x03, 0x01, 0x01, 0x01};
	static const uint8_t skip[] = {0x30, 0x00};
	ds_open o;
	ds_dg g;

	memset(&o, 0, sizeof o);
	o.side = KPNP_FROM_SERVER;
	o.ack_delay_us = 10000u;
	ds_start(&o);
	feed_asking(0u, 0u, 0u, frag, sizeof frag);
	TEST_CHECK(kpnp_time_eq(kpnp_ackwin_ack_due(dl->ack), AT(25000u))); /* the default until the HELLO is sent */
	TEST_ASSERT(ds_send_hello(0u) == KPNP_OK);
	TEST_ASSERT(ds_poll(1000u, &g) == KPNP_OK);
	feed_asking(100000u, 1u, 5u, skip, sizeof skip);
	TEST_CHECK(kpnp_time_eq(kpnp_ackwin_ack_due(dl->ack), AT(110000u))); /* the declared 10 ms */
}

static void open_own_hello_waits_for_its_last_byte(void)
{
	static const uint8_t frag[] = {0x09, 0x03, 0x01, 0x01, 0x01};
	static const uint8_t skip[] = {0x30, 0x00};
	ds_open o;
	ds_dg g;

	memset(&o, 0, sizeof o);
	o.side = KPNP_FROM_SERVER;
	o.ack_delay_us = 10000u;
	ds_start(&o);
	feed_asking(0u, 0u, 0u, frag, sizeof frag);
	TEST_ASSERT(ds_stream(0u, KPNP_MSG_HELLO, 1000u, 1u) == KPNP_OK); /* two datagrams of 576 */
	TEST_ASSERT(ds_poll(1000u, &g) == KPNP_OK);
	feed_asking(50000u, 1u, 5u, skip, sizeof skip);
	TEST_CHECK(kpnp_time_eq(kpnp_ackwin_ack_due(dl->ack), AT(75000u))); /* the HELLO is not all sent */
	TEST_ASSERT(ds_poll(60000u, &g) == KPNP_OK);
	feed_asking(100000u, 2u, 7u, skip, sizeof skip);
	TEST_CHECK(kpnp_time_eq(kpnp_ackwin_ack_due(dl->ack), AT(110000u))); /* now it is */
}

/* ---- the window of the peer (6.4, REQ-STREAM-003) ---- */

/* 6.4, REQ-STREAM-007: the room of stream 1 is what one message may take past what is queued, within the peer's
   window: a message of that many bytes is queued, one byte more is refused; stream 0 counts its queue only. */
static void stream_room_counts_the_window(void)
{
	const kpnp_stream_id s0 = kpnp_stream_id_of(0u);
	const kpnp_stream_id s1 = kpnp_stream_id_of(1u);

	ds_open_as(KPNP_FROM_SERVER);
	TEST_CHECK(kpnp_delivery_stream_room(dl, s0) == 16384u);
	TEST_CHECK(kpnp_delivery_stream_room(dl, s1) == KPNP_PRE_HELLO_STREAM_OFFSET); /* 4.5: before the HELLO */
	ds_hello(0u, 1200u, 100000u, 4096u, 65536u);
	TEST_CHECK(kpnp_delivery_stream_room(dl, s0) == 16384u);
	TEST_CHECK(kpnp_delivery_stream_room(dl, s1) == 4096u); /* a type of 1 byte, a length of 2, 4093 of body */
	TEST_CHECK(ds_stream(1u, KPNP_MSG_FILEDATA, 4094u, 1u) == KPNP_E_BUFFER);
	TEST_CHECK(ds_stream(1u, KPNP_MSG_FILEDATA, 4093u, 1u) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_stream_room(dl, s1) == 0u);
	TEST_CHECK(kpnp_delivery_stream_room(dl, s0) == 16384u);
	TEST_CHECK(ds_stream(0u, 48u, 100u, 1u) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_stream_room(dl, s0) == 16384u - 102u);
	TEST_CHECK(kpnp_delivery_stream_room(NULL, s1) == 0u);
	TEST_CHECK(kpnp_delivery_stream_room(dl, kpnp_stream_id_of(2u)) == 0u);
}

static void stream_bytes_stay_below_u_plus_w(void)
{
	ds_dg g;
	uint64_t t;
	uint64_t max_end = 0u;

	ds_open_as(KPNP_FROM_CLIENT);
	ds_hello(0u, 1200u, 100000u, 4096u, 65536u);
	TEST_ASSERT(ds_stream(0u, 48u, 3000u, 1u) == KPNP_OK);
	TEST_ASSERT(ds_stream(0u, 48u, 3000u, 2u) == KPNP_OK);
	for (t = 0u; t < 100000u; t += 1000u) {
		while (ds_poll(t, &g) == KPNP_OK) {
			uint64_t end = ds_stream_end(&g, 0u);

			max_end = end > max_end ? end : max_end;
		}
	}
	TEST_CHECK(max_end == 4096u); /* U is 0 and W is 4096 */
	TEST_ASSERT(ds_feed(100000u, 0u, 0, 0u) == KPNP_OK); /* the first datagram's bytes are acknowledged */
	TEST_CHECK(kpnp_delivery_unacked(dl, kpnp_stream_id_of(0u)).v > 0u);
	while (ds_poll(200000u, &g) == KPNP_OK) {
		uint64_t end = ds_stream_end(&g, 0u);

		max_end = end > max_end ? end : max_end;
		TEST_ASSERT(end <= kpnp_delivery_unacked(dl, kpnp_stream_id_of(0u)).v + 4096u);
	}
	TEST_CHECK(max_end > 4096u);
}

static void history_full_sends_no_stream_bytes(void)
{
	ds_open o;
	ds_dg g;
	size_t with_bytes = 0u;

	memset(&o, 0, sizeof o);
	o.side = KPNP_FROM_CLIENT;
	o.history = 4u;
	ds_start(&o);
	ds_hello(0u, 1200u, 10000000u, 65536u, 65536u);
	TEST_ASSERT(ds_stream(0u, 48u, 3000u, 1u) == KPNP_OK);
	TEST_ASSERT(ds_stream(0u, 48u, 3000u, 2u) == KPNP_OK);
	TEST_ASSERT(ds_stream(0u, 48u, 3000u, 3u) == KPNP_OK);
	while (ds_poll(1000u, &g) == KPNP_OK) {
		with_bytes += ds_stream_end(&g, 0u) > 0u ? 1u : 0u;
	}
	TEST_CHECK(with_bytes == 4u); /* the history holds four datagrams; the fifth waits, with no error */
	TEST_ASSERT(ds_feed(5000u, 0u, 0, 0u) == KPNP_OK);
	TEST_CHECK(ds_poll(5000u, &g) == KPNP_OK);
	TEST_CHECK(ds_stream_end(&g, 0u) > 0u);
	TEST_CHECK(dl->counts.window_stalled.v == 4000u); /* from the poll that found no room to the one that did */
}

static size_t stream_messages(const ds_dg *g)
{
	ds_msg m[DS_MSGS];
	size_t n = ds_messages(g, m);
	size_t i;
	size_t k = 0u;

	for (i = 0u; i < n; i++) {
		k += m[i].type == KPNP_MSG_STREAM ? 1u : 0u;
	}
	return k;
}

static void history_is_the_limit_with_two_ranges_a_datagram(void)
{
	/* the stream's table of ranges is no smaller limit than the history when each datagram carries two ranges of
	   stream 0, a part before the direct message and the rest after it: a history of four sends four */
	static const uint8_t body[] = {1};
	ds_open o;
	ds_dg g;
	size_t i;
	size_t with_bytes = 0u;

	memset(&o, 0, sizeof o);
	o.side = KPNP_FROM_CLIENT;
	o.history = 4u;
	ds_start(&o);
	ds_hello(0u, 1200u, 10000000u, 65536u, 65536u);
	TEST_ASSERT(ds_stream(0u, 48u, 8000u, 1u) == KPNP_OK);
	for (i = 0u; i < 6u; i++) {
		TEST_ASSERT(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_INPUT), kpnp_span_of(body, sizeof body),
			kpnp_time_of(UINT64_MAX)) == KPNP_OK);
		TEST_ASSERT(ds_poll(1000u, &g) == KPNP_OK);
		TEST_CHECK(ds_has_type(&g, KPNP_MSG_INPUT));
		if (ds_stream_end(&g, 0u) > 0u) {
			TEST_CHECK(stream_messages(&g) == 2u);
			with_bytes++;
		}
	}
	TEST_CHECK(with_bytes == 4u);
	TEST_MSG("datagrams with stream bytes: %u", (unsigned)with_bytes);
}

/* ---- empty datagrams, the keep-alive and silence (5.5, 5.6) ---- */

static void empty_datagrams_need_received_ones(void)
{
	static const uint8_t frag[] = {0x09, 0x03, 0x01};
	ds_dg g;
	ds_msg m[DS_MSGS];
	uint64_t t;
	size_t empty = 0u;
	size_t pads = 0u;

	ds_open_as(KPNP_FROM_SERVER);
	feed_asking(0u, 0u, 0u, frag, sizeof frag);
	TEST_CHECK(ds_poll(24999u, &g) == KPNP_EMPTY);
	TEST_ASSERT(ds_poll(25000u, &g) == KPNP_OK); /* the acknowledgement, no later than the declared ack_delay */
	TEST_CHECK(g.n == KPNP_HEADER_WITH_ACK && ds_has_ack(&g) && ds_messages(&g, m) == 0u);
	empty++;
	for (t = 26000u; t <= 3100000u; t += 1000u) {
		while (ds_poll(t, &g) == KPNP_OK) {
			if (ds_messages(&g, m) == 0u) {
				empty++;
			} else {
				TEST_CHECK(m[0].type == KPNP_MSG_PAD); /* the keep-alive, when no empty datagram may go */
				pads++;
			}
		}
	}
	TEST_CHECK(empty == 1u); /* as many as datagrams received (REQ-RATE-004) */
	TEST_CHECK(pads >= 2u);  /* REQ-CLOSE-001: about one a second */
}

/* REQ-RATE-008: only a datagram that was received earns credit for an empty one. */
static void discarded_datagram_earns_no_empty_credit(void)
{
	kpnp_dg d;
	ds_dg g;
	ds_msg m[DS_MSGS];
	uint64_t t;

	ds_open_as(KPNP_FROM_SERVER);
	kpnp_dg_start(&d, DS_CONN, 0u);
	kpnp_dg_flags(&d, 0x00u); /* bit 6 clear: discarded */
	TEST_CHECK(kpnp_delivery_datagram(dl, kpnp_dg_span(&d), AT(0u)) == KPNP_DISCARDED);
	for (t = 0u; t <= 3100000u; t += 1000u) {
		while (ds_poll(t, &g) == KPNP_OK) {
			TEST_CHECK(ds_messages(&g, m) > 0u); /* every datagram holds a message: no empty one may go */
		}
	}
}

static void nothing_is_sent_before_anything_is_due(void)
{
	ds_dg g;

	ds_open_as(KPNP_FROM_SERVER);
	TEST_CHECK(ds_poll(0u, &g) == KPNP_EMPTY);
	TEST_CHECK(ds_poll(999999u, &g) == KPNP_EMPTY);
	TEST_CHECK(kpnp_time_eq(kpnp_delivery_wake(dl), AT(1000000u)));
	TEST_ASSERT(ds_poll(1000000u, &g) == KPNP_OK); /* the keep-alive */
	TEST_CHECK(!ds_has_ack(&g) && g.n == KPNP_HEADER_MIN + 2u);
}

static void silence_is_given_up_after_30_seconds(void)
{
	ds_dg g;
	uint64_t t;

	ds_open_as(KPNP_FROM_CLIENT);
	for (t = 0u; t < 30000000u; t += 500000u) {
		while (ds_poll(t, &g) == KPNP_OK) {
			TEST_CHECK(!ds_has_type(&g, KPNP_MSG_CLOSE)); /* a side that gives up need not send CLOSE */
		}
		TEST_ASSERT(ds_open_still());
	}
	TEST_CHECK(ds_poll(29999999u, &g) != KPNP_E_INVALID);
	TEST_ASSERT(ds_open_still());
	TEST_CHECK(ds_poll(30000000u, &g) == KPNP_EMPTY);
	TEST_CHECK(ds_ended(KPNP_DCAUSE_TIMEOUT, 0u, KPNP_DIAG_GIVEN_UP_SILENCE));
	TEST_CHECK(ds_poll(31000000u, &g) == KPNP_EMPTY);
	TEST_CHECK(kpnp_time_eq(kpnp_delivery_wake(dl), kpnp_time_never()));
}

static void silence_is_counted_from_the_last_datagram(void)
{
	ds_dg g;
	ds_open o;

	memset(&o, 0, sizeof o);
	o.side = KPNP_FROM_SERVER;
	ds_start(&o);
	TEST_ASSERT(ds_feed(10000000u, 0u, -1, 0u) == KPNP_OK);
	TEST_CHECK(ds_poll(39999999u, &g) != KPNP_E_INVALID);
	TEST_CHECK(ds_open_still());
	TEST_CHECK(ds_poll(40000000u, &g) == KPNP_EMPTY);
	TEST_CHECK(ds_ended(KPNP_DCAUSE_TIMEOUT, 0u, KPNP_DIAG_GIVEN_UP_SILENCE));
}

/* ---- the 16384 rule (5.3, REQ-ACK-004) ---- */

static void send_direct_and_poll(ds_dg *g)
{
	static const uint8_t body[] = {1, 2};

	TEST_ASSERT(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_INPUT), kpnp_span_of(body, sizeof body),
		kpnp_time_of(UINT64_MAX)) == KPNP_OK);
	(void)ds_poll(0u, g);
}

static void open_lost_no_close(void)
{
	ds_open o;
	ds_dg g;
	size_t sent = 0u;

	memset(&o, 0, sizeof o);
	o.side = KPNP_FROM_CLIENT;
	o.ignore_rate = 1u;
	ds_start(&o);
	while (ds_open_still()) {
		send_direct_and_poll(&g);
		TEST_ASSERT(g.n > 0u && !ds_has_type(&g, KPNP_MSG_CLOSE));
		sent++;
		TEST_ASSERT(sent < 20000u);
	}
	TEST_CHECK(sent == 16384u); /* the 16384th is sent, and the connection is then lost */
	TEST_CHECK(ds_ended(KPNP_DCAUSE_TIMEOUT, 0u, KPNP_DIAG_GIVEN_UP_ACKS));
	TEST_CHECK(ds_poll(10000000u, &g) == KPNP_EMPTY);
}

static void open_lost_before_any_ack(void)
{
	ds_open o;
	ds_dg g;
	size_t i;

	memset(&o, 0, sizeof o);
	o.side = KPNP_FROM_CLIENT;
	o.ignore_rate = 1u;
	ds_start(&o);
	for (i = 0u; i < 16000u; i++) {
		send_direct_and_poll(&g);
		TEST_ASSERT(g.n > 0u);
	}
	/* the newest datagram is acknowledged: the count begins again from it */
	TEST_ASSERT(ds_feed(0u, 0u, 15999, 0u) == KPNP_OK);
	for (i = 0u; i < 16000u; i++) {
		send_direct_and_poll(&g);
		TEST_ASSERT(g.n > 0u);
	}
	TEST_CHECK(ds_open_still());
}

static void send_after_the_end_is_refused(void)
{
	static const uint8_t body[] = {1};
	ds_dg g;

	ds_open_as(KPNP_FROM_CLIENT);
	(void)ds_poll(30000000u, &g);
	TEST_ASSERT(!ds_open_still());
	TEST_CHECK(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_INPUT), kpnp_span_of(body, 1u),
		kpnp_time_of(UINT64_MAX)) == KPNP_E_CLOSED);
	TEST_CHECK(ds_stream(0u, 48u, 1u, 1u) == KPNP_E_CLOSED);
}

static void time_never_goes_back(void)
{
	ds_dg g;

	ds_open_as(KPNP_FROM_CLIENT);
	TEST_ASSERT(ds_poll(5000u, &g) == KPNP_EMPTY);
	TEST_CHECK(ds_poll(4999u, &g) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_peer_rate(dl, kpnp_rate_of(5000u), AT(4999u)) == KPNP_E_INVALID);
}

static void null_arguments_are_invalid(void)
{
	uint8_t buf[600];
	size_t n = 0u;
	kpnp_span none = kpnp_span_of(NULL, 0u);

	ds_open_as(KPNP_FROM_CLIENT);
	TEST_CHECK(kpnp_delivery_poll(NULL, AT(0u), kpnp_mspan_of(buf, sizeof buf), &n) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_poll(dl, AT(0u), kpnp_mspan_of(buf, sizeof buf), NULL) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_stream(NULL, kpnp_stream_id_of(0u), kpnp_msg_type_of(48u), none) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_stream(dl, kpnp_stream_id_of(1u), kpnp_msg_type_of(48u), none) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_direct(NULL, kpnp_msg_type_of(27u), none, AT(0u)) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_peer_hello(dl, NULL, AT(0u)) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_time_eq(kpnp_delivery_wake(NULL), kpnp_time_never()));
}

/* ---- the parts of a snapshot, the queue's room and its flush (8.4, 5.5, 11.2) ---- */

/* An EVENT body one byte above what a datagram of mtu 1200 holds. */
static const uint8_t big_event[1184] = {0};

/* The messages of type `type` in a polled datagram. */
static size_t count_type(const ds_dg *g, uint64_t type)
{
	ds_msg m[DS_MSGS];
	size_t n = ds_messages(g, m);
	size_t k = 0u;
	size_t i;

	for (i = 0u; i < n; i++) {
		k += m[i].type == type ? 1u : 0u;
	}
	return k;
}

/* A side of the server with the peer's HELLO given (mtu 1200) and a direct queue of queue bytes. */
static void open_server(size_t queue)
{
	ds_open o;

	memset(&o, 0, sizeof o);
	o.side = KPNP_FROM_SERVER;
	o.direct_queue = queue;
	ds_start(&o);
	ds_hello(0u, 1200u, 100000u, 65536u, 4096u);
}

static kpnp_result put_part(size_t n, uint64_t group)
{
	uint8_t body[1200];

	memset(body, (int)(group & 0xFFu), n);
	return kpnp_delivery_direct_part(dl, kpnp_msg_type_of(KPNP_MSG_SNAP), kpnp_span_of(body, n),
		kpnp_time_of(UINT64_MAX), kpnp_snap_num_of(group));
}

static void parts_of_one_group_leave_in_two_datagrams(void)
{
	static const uint8_t ev[] = {1, 2, 3};
	ds_dg g;

	open_server(4096u);
	TEST_ASSERT(ds_stream(0u, 48u, 40u, 1u) == KPNP_OK);
	TEST_ASSERT(put_part(400u, 7u) == KPNP_OK);
	TEST_ASSERT(put_part(400u, 7u) == KPNP_OK);
	TEST_ASSERT(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_EVENT), kpnp_span_of(ev, sizeof ev),
		kpnp_time_of(UINT64_MAX)) == KPNP_OK);
	/* room for both parts and more, yet the second waits: the event behind it keeps its place */
	TEST_ASSERT(ds_poll(0u, &g) == KPNP_OK);
	TEST_CHECK(count_type(&g, KPNP_MSG_SNAP) == 1u);
	TEST_CHECK(count_type(&g, KPNP_MSG_STREAM) >= 1u);
	TEST_CHECK(count_type(&g, KPNP_MSG_EVENT) == 0u);
	TEST_ASSERT(ds_poll(0u, &g) == KPNP_OK);
	TEST_CHECK(count_type(&g, KPNP_MSG_SNAP) == 1u);
	TEST_CHECK(count_type(&g, KPNP_MSG_EVENT) == 1u);
	TEST_CHECK(ds_poll(0u, &g) == KPNP_EMPTY);
}

static void parts_of_two_groups_may_share_a_datagram(void)
{
	ds_dg g;

	open_server(4096u);
	TEST_ASSERT(put_part(300u, 7u) == KPNP_OK);
	TEST_ASSERT(put_part(300u, 8u) == KPNP_OK);
	TEST_ASSERT(ds_poll(0u, &g) == KPNP_OK);
	TEST_CHECK(count_type(&g, KPNP_MSG_SNAP) == 2u);
}

static void older_groups_unsent_part_gives_way(void)
{
	static const uint8_t in[] = {1};
	ds_dg g;
	ds_msg m[DS_MSGS];

	TEST_CHECK(kpnp_delivery_parts_replaced(NULL) == 0u);
	open_server(1024u);
	TEST_ASSERT(put_part(300u, 1u) == KPNP_OK);
	TEST_ASSERT(put_part(300u, 1u) == KPNP_OK); /* 664 of 1024 bytes taken */
	TEST_CHECK(kpnp_delivery_direct_room(dl) == 1024u);
	/* a message of no group never replaces one */
	TEST_CHECK(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_EVENT), kpnp_span_of(in, sizeof in),
		kpnp_time_of(UINT64_MAX)) == KPNP_OK);
	/* one part of group 1 would make room, yet both go: the snapshot is no use with a part missing */
	TEST_CHECK(put_part(400u, 2u) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_parts_replaced(dl) == 2u);
	TEST_CHECK(dl->counts.direct_dropped == 2u);
	TEST_ASSERT(ds_poll(0u, &g) == KPNP_OK); /* what is left leaves in order: the event, group 2 */
	TEST_ASSERT(ds_messages(&g, m) == 2u);
	TEST_CHECK(m[0].type == KPNP_MSG_EVENT);
	TEST_CHECK(m[1].type == KPNP_MSG_SNAP && m[1].body.n == 400u && m[1].body.p[0] == 2u);
}

static void older_groups_give_way_oldest_first_until_room(void)
{
	static const uint8_t in[] = {1};
	ds_dg g;
	ds_msg m[DS_MSGS];

	open_server(1024u);
	TEST_ASSERT(put_part(200u, 1u) == KPNP_OK);
	TEST_ASSERT(put_part(200u, 2u) == KPNP_OK);
	TEST_ASSERT(put_part(200u, 3u) == KPNP_OK);
	TEST_ASSERT(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_EVENT), kpnp_span_of(in, sizeof in),
		kpnp_time_of(UINT64_MAX)) == KPNP_OK); /* 729 bytes taken */
	/* 632 bytes needed: group 1 is not enough, groups 1 and 2 are; group 3 stays */
	TEST_CHECK(put_part(600u, 4u) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_parts_replaced(dl) == 2u && dl->counts.direct_dropped == 2u);
	/* a part of a group no higher than every waiting one replaces none */
	TEST_CHECK(put_part(300u, 1u) == KPNP_E_BUFFER);
	/* nor does a newer one that all the older parts together would not make room for */
	TEST_CHECK(put_part(1000u, 5u) == KPNP_E_BUFFER);
	TEST_CHECK(kpnp_delivery_parts_replaced(dl) == 2u && dl->counts.direct_dropped == 2u);
	TEST_ASSERT(ds_poll(0u, &g) == KPNP_OK);
	TEST_ASSERT(ds_messages(&g, m) == 3u);
	TEST_CHECK(m[0].type == KPNP_MSG_SNAP && m[0].body.n == 200u && m[0].body.p[0] == 3u);
	TEST_CHECK(m[1].type == KPNP_MSG_EVENT);
	TEST_CHECK(m[2].type == KPNP_MSG_SNAP && m[2].body.n == 600u && m[2].body.p[0] == 4u);
}

/* A direct message that did not fit beside stream 0 goes first in the next datagram, though a part behind it gave
   way to a newer one meanwhile. */
static void deferred_head_stays_first_after_a_give_way(void)
{
	static uint8_t ev[1000];
	ds_dg g;
	ds_msg m[DS_MSGS];
	ds_open o;

	memset(&o, 0, sizeof o);
	o.side = KPNP_FROM_SERVER;
	o.direct_queue = 2048u;
	ds_start(&o);
	ds_hello(0u, 1200u, 10000000u, 65536u, 65536u);
	TEST_ASSERT(ds_stream(0u, 48u, 8000u, 1u) == KPNP_OK);
	TEST_ASSERT(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_EVENT), kpnp_span_of(ev, sizeof ev),
		kpnp_time_of(UINT64_MAX)) == KPNP_OK);
	TEST_ASSERT(ds_poll(0u, &g) == KPNP_OK);
	TEST_CHECK(!ds_has_type(&g, KPNP_MSG_EVENT)); /* stream 0's half came first */
	TEST_CHECK(dl->tx_direct_first == 1u);
	TEST_ASSERT(put_part(400u, 1u) == KPNP_OK);
	TEST_ASSERT(put_part(600u, 2u) == KPNP_OK); /* group 1 gives way; the event is not touched */
	TEST_CHECK(kpnp_delivery_parts_replaced(dl) == 1u);
	TEST_CHECK(dl->tx_direct_first == 1u);
	TEST_ASSERT(ds_poll(0u, &g) == KPNP_OK);
	TEST_ASSERT(ds_messages(&g, m) >= 1u);
	TEST_CHECK(m[0].type == KPNP_MSG_EVENT && m[0].body.n == sizeof ev);
}

/* Whatever the queue holds, a part of a group above every waiting one is taken when its body and entry fit in
   kpnp_delivery_direct_room. */
static void part_within_room_is_always_taken(void)
{
	static const uint8_t in[600] = {0};
	static const size_t queues[] = {1024u, 2048u, 4096u};
	uint32_t x = 12345u;
	size_t trial;

	for (trial = 0u; trial < 300u; trial++) {
		size_t ops;
		size_t room;
		size_t body;
		uint64_t group = 1u;
		ds_dg g;

		x = x * 1103515245u + 12345u;
		open_server(queues[(x >> 16) % 3u]);
		for (ops = 0u; ops < 12u; ops++) {
			size_t n;

			x = x * 1103515245u + 12345u;
			n = (size_t)((x >> 8) % 600u);
			switch ((x >> 24) % 4u) {
			case 0u:
				(void)kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_EVENT), kpnp_span_of(in, n),
					kpnp_time_of(UINT64_MAX));
				break;
			case 1u:
				group++;
				(void)put_part(n, group);
				break;
			case 2u:
				(void)put_part(n, group);
				break;
			default:
				(void)ds_poll(0u, &g);
				break;
			}
		}
		room = kpnp_delivery_direct_room(dl);
		if (room < KPNP_DELIVERY_DIRECT_ENTRY) {
			continue;
		}
		body = room - KPNP_DELIVERY_DIRECT_ENTRY;
		body = body < kpnp_delivery_direct_max(dl) ? body : kpnp_delivery_direct_max(dl);
		TEST_CHECK(put_part(body, 100u) == KPNP_OK);
		TEST_MSG("trial %u: room %u, body %u", (unsigned)trial, (unsigned)room, (unsigned)body);
	}
}

/* The largest body direct_max names is queued; one byte more is too large, as kpnp_delivery_direct judges it. */
static void direct_max_is_the_too_large_limit(void)
{
	ds_open o;

	TEST_CHECK(kpnp_delivery_direct_max(NULL) == 0u);
	memset(&o, 0, sizeof o);
	o.side = KPNP_FROM_SERVER;
	o.direct_queue = 4096u;
	ds_start(&o);
	/* mtu 576 before the peer's HELLO: 576 - 14 (header) - 1 (type) - 2 (length) */
	TEST_CHECK(kpnp_delivery_direct_max(dl) == 559u);
	TEST_CHECK(put_part(560u, 1u) == KPNP_E_INVALID);
	TEST_CHECK(put_part(559u, 1u) == KPNP_OK);
	ds_hello(0u, 1200u, 100000u, 65536u, 4096u);
	TEST_CHECK(kpnp_delivery_direct_max(dl) == 1183u);
	TEST_CHECK(put_part(1184u, 2u) == KPNP_E_INVALID);
	TEST_CHECK(put_part(1183u, 2u) == KPNP_OK);
	/* an EVENT one byte too large goes on stream 0 instead */
	TEST_CHECK(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_EVENT), kpnp_span_of(big_event, sizeof big_event),
		kpnp_time_of(UINT64_MAX)) == KPNP_OK);
	TEST_CHECK(dl->counts.direct_to_stream == 1u);
}

static void direct_room_before_and_after_a_poll(void)
{
	static const uint8_t body[100] = {0};
	ds_dg g;

	TEST_CHECK(kpnp_delivery_direct_room(NULL) == 0u);
	open_server(1024u);
	TEST_CHECK(kpnp_delivery_direct_room(dl) == 1024u);
	TEST_ASSERT(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_EVENT), kpnp_span_of(body, sizeof body),
		kpnp_time_of(UINT64_MAX)) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_direct_room(dl) == 1024u - 100u - KPNP_DELIVERY_DIRECT_ENTRY);
	TEST_ASSERT(put_part(200u, 4u) == KPNP_OK); /* a waiting part still counts as room: it gives way */
	TEST_CHECK(kpnp_delivery_direct_room(dl) == 1024u - 100u - KPNP_DELIVERY_DIRECT_ENTRY);
	TEST_ASSERT(ds_poll(0u, &g) == KPNP_OK);
	TEST_CHECK(count_type(&g, KPNP_MSG_EVENT) == 1u && count_type(&g, KPNP_MSG_SNAP) == 1u);
	TEST_CHECK(kpnp_delivery_direct_room(dl) == 1024u);
	TEST_ASSERT(kpnp_delivery_close(dl, kpnp_close_reason_of(0u), NO_BYTES, AT(0u)) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_direct_room(dl) == 0u);
}

/* 8.4: a message of no group has the free bytes only: the parts of a group give way to a newer group, never to it.
   A queue full of an older group's parts refuses room to a message of group 0, and the figure says so first. */
static void group0_room_is_free_bytes_only(void)
{
	static const uint8_t body[200] = {0};
	const size_t free_bytes = 1024u - 2u * (400u + KPNP_DELIVERY_DIRECT_ENTRY);

	TEST_CHECK(kpnp_delivery_direct_room_for(NULL, kpnp_snap_num_of(0u)) == 0u);
	open_server(1024u);
	TEST_ASSERT(put_part(400u, 3u) == KPNP_OK);
	TEST_ASSERT(put_part(400u, 3u) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_direct_room_for(dl, kpnp_snap_num_of(0u)) == free_bytes);
	TEST_CHECK(kpnp_delivery_direct_room_for(dl, kpnp_snap_num_of(3u)) == free_bytes);
	TEST_CHECK(kpnp_delivery_direct_room_for(dl, kpnp_snap_num_of(4u)) == 1024u);
	TEST_CHECK(kpnp_delivery_direct_room(dl) == 1024u);
	TEST_CHECK(free_bytes < sizeof body + KPNP_DELIVERY_DIRECT_ENTRY);
	TEST_CHECK(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_EVENT), kpnp_span_of(body, sizeof body),
		kpnp_time_of(UINT64_MAX)) == KPNP_E_BUFFER);
	TEST_CHECK(kpnp_delivery_direct_room_for(dl, kpnp_snap_num_of(0u)) == free_bytes); /* nothing gave way */
	TEST_ASSERT(kpnp_delivery_close(dl, kpnp_close_reason_of(0u), NO_BYTES, AT(0u)) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_direct_room_for(dl, kpnp_snap_num_of(4u)) == 0u);
}

static void flush_drops_only_unsent_direct_messages(void)
{
	ds_dg g;

	TEST_CHECK(kpnp_delivery_direct_flush(NULL) == 0u);
	open_server(4096u);
	TEST_ASSERT(put_part(300u, 1u) == KPNP_OK);
	TEST_ASSERT(ds_poll(0u, &g) == KPNP_OK); /* sent: no longer the queue's */
	TEST_CHECK(count_type(&g, KPNP_MSG_SNAP) == 1u);
	TEST_ASSERT(put_part(300u, 2u) == KPNP_OK);
	TEST_ASSERT(put_part(300u, 2u) == KPNP_OK);
	TEST_ASSERT(ds_stream(0u, 48u, 20u, 1u) == KPNP_OK);
	TEST_ASSERT(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_EVENT), kpnp_span_of(big_event, sizeof big_event),
		kpnp_time_of(UINT64_MAX)) == KPNP_OK); /* too large: on stream 0, which the flush does not touch */
	TEST_CHECK(kpnp_delivery_direct_flush(dl) == 2u);
	TEST_CHECK(dl->counts.direct_dropped == 2u);
	TEST_CHECK(kpnp_delivery_direct_room(dl) == 4096u);
	TEST_CHECK(kpnp_delivery_direct_flush(dl) == 0u);
	TEST_ASSERT(ds_poll(0u, &g) == KPNP_OK);
	TEST_CHECK(count_type(&g, KPNP_MSG_SNAP) == 0u && count_type(&g, KPNP_MSG_STREAM) >= 1u);
	TEST_CHECK(ds_covers(&g, 0u, 0u, 22u));
}

/* ---- the credit of the rate (5.5) ---- */

/* An INPUT of 100 bytes polled at t; the datagram's length. */
static size_t send_input(uint64_t t)
{
	static const uint8_t body[100] = {0};
	ds_dg g;

	TEST_ASSERT(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_INPUT), kpnp_span_of(body, sizeof body),
		kpnp_time_of(UINT64_MAX)) == KPNP_OK);
	TEST_ASSERT(ds_poll(t, &g) == KPNP_OK);
	return g.n;
}

static void credit_at_rate_25000(void)
{
	ds_dg g;
	size_t n;

	TEST_CHECK(kpnp_delivery_credit(NULL, AT(0u)) == 0u);
	ds_open_as(KPNP_FROM_CLIENT);
	TEST_CHECK(kpnp_delivery_credit(dl, AT(0u)) == 2500u); /* before the HELLO: a tenth of 25000 */
	ds_hello(0u, 1200u, 25000u, 65536u, 4096u);
	TEST_CHECK(kpnp_delivery_credit(dl, AT(0u)) == 2500u); /* the larger of 2500 and two datagrams of 1200 */
	n = send_input(0u);
	TEST_CHECK(n > 100u && kpnp_delivery_credit(dl, AT(0u)) == 2500u - n);
	TEST_CHECK(kpnp_delivery_credit(dl, AT(2000u)) == 2500u - n + 50u); /* 25 bytes a millisecond */
	TEST_CHECK(kpnp_delivery_credit(dl, AT(1000000u)) == 2500u); /* never above the burst */
	TEST_CHECK(ds_poll(4000u, &g) == KPNP_EMPTY); /* nothing to send; the latest now is 4000 */
	TEST_CHECK(kpnp_delivery_credit(dl, AT(0u)) == kpnp_delivery_credit(dl, AT(4000u))); /* an earlier now */
	TEST_ASSERT(kpnp_delivery_close(dl, kpnp_close_reason_of(0u), NO_BYTES, AT(4000u)) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_credit(dl, AT(4000u)) == 0u);
}

/* After the rate has held the sender, a datagram sent later moves the bucket's time on; a now before it neither
   refills nor wraps the allowance. */
static void credit_before_the_buckets_time(void)
{
	ds_dg g;
	size_t k;
	size_t at_send;
	ds_open o;

	memset(&o, 0, sizeof o);
	o.side = KPNP_FROM_CLIENT;
	o.direct_queue = 4096u; /* twenty messages of 100 bytes */
	ds_start(&o);
	ds_hello(0u, 576u, 2500u, 65536u, 4096u);
	for (k = 0u; k < 20u; k++) {
		static const uint8_t body[100] = {0};

		TEST_ASSERT(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_INPUT), kpnp_span_of(body, sizeof body),
			kpnp_time_of(UINT64_MAX)) == KPNP_OK);
	}
	TEST_CHECK(ds_drain(0u, &g) < 20u); /* the rate held it */
	TEST_ASSERT(ds_poll(300000u, &g) == KPNP_OK); /* the bucket has refilled past a datagram of the mtu */
	at_send = kpnp_pacing_allowance(dl->pacing, AT(300000u));
	TEST_CHECK(kpnp_pacing_allowance(dl->pacing, AT(310000u)) == at_send + 25u); /* 2.5 bytes a millisecond */
	TEST_CHECK(kpnp_pacing_allowance(dl->pacing, AT(200000u)) == at_send);
	TEST_CHECK(kpnp_delivery_credit(dl, AT(200000u)) == at_send);
	TEST_CHECK(kpnp_pacing_allowance(NULL, AT(0u)) == 0u);
}

static void credit_at_rate_2500(void)
{
	size_t n;
	ds_open o;

	ds_open_as(KPNP_FROM_CLIENT);
	ds_hello(0u, 576u, 2500u, 65536u, 4096u);
	TEST_CHECK(kpnp_delivery_credit(dl, AT(0u)) == 1152u); /* two datagrams of 576, above a tenth of 2500 */
	n = send_input(0u);
	TEST_CHECK(kpnp_delivery_credit(dl, AT(0u)) == 1152u - n);
	TEST_CHECK(kpnp_delivery_credit(dl, AT(10000u)) == 1152u - n + 25u); /* 2.5 bytes a millisecond */
	memset(&o, 0, sizeof o);
	o.side = KPNP_FROM_CLIENT;
	o.ignore_rate = 1u;
	ds_start(&o);
	TEST_CHECK(kpnp_delivery_credit(dl, AT(0u)) == SIZE_MAX); /* a loopback pair ignores the rate (4.8) */
}

/* ---- stream 1's turn (5.5, REQ-RATE-005) ---- */

/* The datagrams with messages in a row that may go without a turn of stream 1 while it has bytes to send: S1_TURN
   of kpnp_delivery_policy.c (a change of one needs the other). */
#define TURN 4u

/* The stream of a STREAM message; UINT64_MAX for another message. */
static uint64_t stream_of(const ds_msg *m)
{
	kpnp_stream sm;

	memset(&sm, 0, sizeof sm);
	sm.size = (uint32_t)sizeof sm;
	if (m->type != KPNP_MSG_STREAM || kpnp_stream_read(m->body, KPNP_FROM_SERVER, &sm) != KPNP_OK) {
		return UINT64_MAX;
	}
	return sm.stream.v;
}

/* The bytes message i of g takes, from its type to the end of its body. */
static size_t framed_at(const ds_dg *g, const ds_msg *m, size_t i)
{
	size_t start = i == 0u ? ds_header_len(g) : m[i - 1u].off + m[i - 1u].body.n;

	return m[i].off + m[i].body.n - start;
}

/* A side of the server that has received a datagram (so its own carry the acknowledgement fields and a direct
   message of kpnp_delivery_body_max fills one), the peer's HELLO given with this window, a direct queue of three
   such messages and stream queues of 65536 bytes. */
static void open_turn(uint64_t window)
{
	ds_open o;

	memset(&o, 0, sizeof o);
	o.side = KPNP_FROM_SERVER;
	o.direct_queue = 3u * (1200u + KPNP_DELIVERY_DIRECT_ENTRY);
	o.queue = 65536u;
	ds_start(&o);
	ds_hello(0u, 1200u, 10000000u, window, 65536u);
	peer_seq = 0u;
	TEST_ASSERT(ds_feed(0u, peer_seq++, -1, 0u) == KPNP_OK);
}

/* Direct messages of n bytes queued until two wait. */
static void top_up(size_t n)
{
	static const uint8_t body[1200] = {0};

	TEST_ASSERT(n <= sizeof body);
	while (dl->direct_used < 2u * (n + KPNP_DELIVERY_DIRECT_ENTRY)) {
		TEST_ASSERT(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_EVENT), kpnp_span_of(body, n),
			AT(UINT64_MAX)) == KPNP_OK);
	}
}

/* Direct messages that fill every datagram and stream 1 holding bytes: stream 1 has bytes in one datagram of every
   TURN + 1, and the direct messages keep the rest. */
static void s1_turn_within_every_five(void)
{
	size_t body;
	size_t since = 0u;
	size_t turns = 0u;
	size_t direct = 0u;
	uint64_t end = 0u;
	uint64_t t = 0u;
	ds_dg g;
	size_t k;

	open_turn(65536u);
	body = kpnp_delivery_body_max(dl, kpnp_msg_type_of(KPNP_MSG_EVENT));
	TEST_ASSERT(ds_stream(1u, KPNP_MSG_FILEDATA, 8000u, 1u) == KPNP_OK);
	TEST_ASSERT(ds_stream(1u, KPNP_MSG_FILEDATA, 8000u, 2u) == KPNP_OK);
	for (k = 0u; k < 50u; k++) {
		uint64_t e;

		top_up(body);
		t += 10000u;
		TEST_ASSERT(ds_poll(t, &g) == KPNP_OK);
		e = ds_stream_end(&g, 1u);
		turns += e > 0u ? 1u : 0u;
		direct += count_type(&g, KPNP_MSG_EVENT);
		end = e > end ? e : end;
		since = e > 0u ? 0u : since + 1u;
		TEST_CHECK_(since <= TURN, "datagram %u: %u in a row without stream 1", (unsigned)k, (unsigned)since);
		TEST_ASSERT(ds_feed(t, peer_seq++, ds_seq(&g), 0u) == KPNP_OK);
	}
	TEST_CHECK_(turns == 50u / (TURN + 1u), "%u datagrams with stream 1", (unsigned)turns);
	TEST_CHECK(direct == 50u - turns);
	TEST_CHECK(end > 0u);
}

/* Stream 0's lost bytes go ahead of stream 1's turn, in the datagram that takes it. */
static void s1_turn_never_ahead_of_stream_0_lost_bytes(void)
{
	ds_msg m[DS_MSGS];
	size_t body;
	ds_dg g;
	size_t n;
	size_t k;

	open_turn(65536u);
	body = kpnp_delivery_body_max(dl, kpnp_msg_type_of(KPNP_MSG_EVENT));
	TEST_ASSERT(ds_stream(0u, 48u, 40u, 1u) == KPNP_OK);
	for (k = 0u; k < TURN + 1u; k++) { /* stream 0's bytes, then the direct messages; nothing is acknowledged */
		top_up(body);
		TEST_ASSERT(ds_poll(10000u * (k + 1u), &g) == KPNP_OK);
	}
	TEST_ASSERT(ds_stream(1u, KPNP_MSG_FILEDATA, 8000u, 1u) == KPNP_OK);
	top_up(body);
	TEST_ASSERT(ds_poll(400000u, &g) == KPNP_OK); /* stream 0's bytes were lost by now */
	n = ds_messages(&g, m);
	TEST_ASSERT(n >= 2u);
	TEST_CHECK(stream_of(&m[0]) == 0u && ds_covers(&g, 0u, 0u, 42u));
	TEST_CHECK(stream_of(&m[1]) == 1u);
}

/* Stream 0 with bytes for many datagrams keeps its half of the room ahead of the turn, which takes no more than half
   of what is left. */
static void s1_turn_keeps_stream_0s_half(void)
{
	ds_msg m[DS_MSGS];
	size_t body;
	size_t turns = 0u;
	uint64_t t = 0u;
	size_t k;

	open_turn(65536u);
	body = kpnp_delivery_body_max(dl, kpnp_msg_type_of(KPNP_MSG_EVENT));
	TEST_ASSERT(ds_stream(0u, 48u, 8000u, 1u) == KPNP_OK);
	TEST_ASSERT(ds_stream(0u, 48u, 8000u, 2u) == KPNP_OK);
	TEST_ASSERT(ds_stream(1u, KPNP_MSG_FILEDATA, 8000u, 1u) == KPNP_OK);
	for (k = 0u; k < 20u; k++) {
		size_t room;
		size_t s0;
		ds_dg g;
		size_t n;

		top_up(body);
		t += 10000u;
		TEST_ASSERT(ds_poll(t, &g) == KPNP_OK);
		TEST_ASSERT(ds_feed(t, peer_seq++, ds_seq(&g), 0u) == KPNP_OK);
		if (ds_stream_end(&g, 1u) == 0u) {
			continue;
		}
		turns++;
		n = ds_messages(&g, m);
		room = 1200u - ds_header_len(&g);
		TEST_ASSERT(n >= 2u);
		s0 = framed_at(&g, m, 0u);
		TEST_CHECK_(stream_of(&m[0]) == 0u && s0 + 2u >= room / 2u && s0 <= room / 2u, "stream 0 %u of %u",
			(unsigned)s0, (unsigned)room);
		TEST_CHECK(stream_of(&m[1]) == 1u && framed_at(&g, m, 1u) <= (room - s0) / 2u);
	}
	TEST_CHECK_(turns >= 20u / (TURN + 1u) - 1u, "%u turns", (unsigned)turns);
}

/* Stream 1's bytes never pass U + W (6.4), turn or not: with a window of 4096 and nothing acknowledged, they stop
   at 4096 while the direct messages go on. A turn that finds nothing it may send (the window held all stream 1
   had) takes nothing from them: from then on every datagram that resends no byte of stream 1 carries a direct
   message. */
static void s1_turn_stays_below_u_plus_w(void)
{
	size_t body;
	size_t without = 0u;
	uint64_t end = 0u;
	ds_dg g;
	size_t k;

	open_turn(4096u);
	body = kpnp_delivery_body_max(dl, kpnp_msg_type_of(KPNP_MSG_EVENT));
	TEST_ASSERT(ds_stream(1u, KPNP_MSG_FILEDATA, 4000u, 1u) == KPNP_OK);
	for (k = 0u; k < 40u; k++) {
		uint64_t e;
		bool shut = end > 4000u;

		top_up(body);
		TEST_ASSERT(ds_poll(10000u * (k + 1u), &g) == KPNP_OK);
		e = ds_stream_end(&g, 1u);
		end = e > end ? e : end;
		without += shut && e == 0u && count_type(&g, KPNP_MSG_EVENT) == 0u ? 1u : 0u;
	}
	TEST_CHECK_(end > 4000u && end <= 4096u, "stream 1 reached %u", (unsigned)end);
	TEST_CHECK_(without == 0u, "%u datagrams without a direct message once the window shut", (unsigned)without);
}

/* Direct messages that leave a few bytes of every datagram, which stream 1's last stage takes: those bytes put off
   no turn, so stream 1 still has a turn in every TURN + 1 datagrams, each of at least a quarter of the room. */
static void s1_turn_not_put_off_by_left_over_bytes(void)
{
	size_t body;
	size_t turns = 0u;
	size_t room = 0u;
	uint64_t end = 0u;
	uint64_t t = 0u;
	ds_dg g;
	size_t k;

	open_turn(65536u);
	body = kpnp_delivery_body_max(dl, kpnp_msg_type_of(KPNP_MSG_EVENT));
	TEST_ASSERT(ds_stream(1u, KPNP_MSG_FILEDATA, 8000u, 1u) == KPNP_OK);
	TEST_ASSERT(ds_stream(1u, KPNP_MSG_FILEDATA, 8000u, 2u) == KPNP_OK);
	for (k = 0u; k < 50u; k++) {
		uint64_t e;

		top_up(body - 10u);
		t += 10000u;
		TEST_ASSERT(ds_poll(t, &g) == KPNP_OK);
		room = 1200u - ds_header_len(&g);
		e = ds_stream_end(&g, 1u);
		turns += e > end + room / 4u ? 1u : 0u;
		end = e > end ? e : end;
		TEST_ASSERT(ds_feed(t, peer_seq++, ds_seq(&g), 0u) == KPNP_OK);
	}
	TEST_CHECK_(turns >= 50u / (TURN + 1u) - 1u, "%u turns", (unsigned)turns);
	TEST_CHECK_(end >= (uint64_t)turns * room / 4u, "stream 1 reached %u in %u turns", (unsigned)end, (unsigned)turns);
}

/* Stream 0 and stream 1 with bytes for many datagrams and direct messages of the largest body, which do not fit
   beside stream 0's half: a direct message that does not fit goes first in the next datagram, turn or not, so none
   waits more than one datagram and they have every other one; stream 1 still has its turns. */
static void s1_turn_with_stream_0_and_large_messages(void)
{
	size_t body;
	size_t turns = 0u;
	size_t direct = 0u;
	size_t since = 0u;
	size_t longest = 0u;
	uint64_t t = 0u;
	ds_dg g;
	size_t k;

	open_turn(65536u);
	body = kpnp_delivery_body_max(dl, kpnp_msg_type_of(KPNP_MSG_EVENT));
	TEST_ASSERT(ds_stream(0u, 48u, 8000u, 1u) == KPNP_OK);
	TEST_ASSERT(ds_stream(0u, 48u, 8000u, 2u) == KPNP_OK);
	TEST_ASSERT(ds_stream(1u, KPNP_MSG_FILEDATA, 8000u, 1u) == KPNP_OK);
	TEST_ASSERT(ds_stream(1u, KPNP_MSG_FILEDATA, 8000u, 2u) == KPNP_OK);
	for (k = 0u; k < 30u; k++) {
		size_t n;

		top_up(body);
		t += 10000u;
		TEST_ASSERT(ds_poll(t, &g) == KPNP_OK);
		TEST_ASSERT(ds_feed(t, peer_seq++, ds_seq(&g), 0u) == KPNP_OK);
		n = count_type(&g, KPNP_MSG_EVENT);
		direct += n;
		since = n > 0u ? 0u : since + 1u;
		longest = since > longest ? since : longest;
		turns += ds_stream_end(&g, 1u) > 0u ? 1u : 0u;
	}
	TEST_CHECK_(longest <= 1u, "a direct message waited %u datagrams", (unsigned)longest);
	TEST_CHECK_(direct >= 30u / 2u, "%u direct messages in 30 datagrams", (unsigned)direct);
	TEST_CHECK_(turns >= 30u / (TURN + 2u) - 1u, "%u datagrams with stream 1", (unsigned)turns);
}

/* Nothing competing: with no direct message waiting, stream 1 follows stream 0 in one STREAM message, as without the
   turn, also when many datagrams without stream 1 went before. */
static void s1_turn_absent_when_nothing_competes(void)
{
	ds_msg m[DS_MSGS];
	uint64_t t = 0u;
	ds_dg g;
	size_t n;
	size_t k;

	open_turn(65536u);
	for (k = 0u; k < TURN + 2u; k++) { /* datagrams of stream 0 alone */
		TEST_ASSERT(ds_stream(0u, 48u, 20u, 1u) == KPNP_OK);
		t += 10000u;
		TEST_ASSERT(ds_poll(t, &g) == KPNP_OK);
		TEST_ASSERT(ds_feed(t, peer_seq++, ds_seq(&g), 0u) == KPNP_OK);
	}
	TEST_ASSERT(ds_stream(0u, 48u, 20u, 2u) == KPNP_OK);
	TEST_ASSERT(ds_stream(1u, KPNP_MSG_FILEDATA, 3000u, 1u) == KPNP_OK);
	for (k = 0u; k < 3u; k++) {
		t += 10000u;
		TEST_ASSERT(ds_poll(t, &g) == KPNP_OK);
		TEST_ASSERT(ds_feed(t, peer_seq++, ds_seq(&g), 0u) == KPNP_OK);
		n = ds_messages(&g, m);
		TEST_ASSERT(n >= 1u);
		TEST_CHECK(count_type(&g, KPNP_MSG_STREAM) == n);
		TEST_CHECK(stream_of(&m[n - 1u]) == 1u);
		TEST_CHECK(k == 0u ? n == 2u && stream_of(&m[0]) == 0u : n == 1u);
	}
}

TEST_LIST = {
	{"ack_flag_follows_the_first_receive", ack_flag_follows_the_first_receive},
	{"ack_fields_name_what_was_received", ack_fields_name_what_was_received},
	{"discarded_datagram_is_not_an_acknowledgement", discarded_datagram_is_not_an_acknowledgement},
	{"policy_loss_schedule", policy_loss_schedule},
	{"policy_period_fixed_at_send", policy_period_fixed_at_send},
	{"open_backoff_longest", open_backoff_longest},
	{"pre_hello_limits_hold", pre_hello_limits_hold},
	{"pre_hello_message_body_limit", pre_hello_message_body_limit},
	{"pre_hello_rate_paces_poll", pre_hello_rate_paces_poll},
	{"poll_never_passes_the_mtu", poll_never_passes_the_mtu},
	{"rate_holds_the_poll", rate_holds_the_poll},
	{"peer_rate_changes_what_follows", peer_rate_changes_what_follows},
	{"acked_bytes_in_flight_let_the_held_poll_send", acked_bytes_in_flight_let_the_held_poll_send},
	{"acked_bytes_in_flight_bring_the_held_poll_forward", acked_bytes_in_flight_bring_the_held_poll_forward},
	{"large_direct_messages_go_on_stream_0", large_direct_messages_go_on_stream_0},
	{"direct_to_stream_is_counted", direct_to_stream_is_counted},
	{"direct_message_fits_the_peers_mtu", direct_message_fits_the_peers_mtu},
	{"direct_messages_expire", direct_messages_expire},
	{"direct_queue_is_bounded", direct_queue_is_bounded},
	{"send_refuses_what_this_side_may_not_send", send_refuses_what_this_side_may_not_send},
	{"policy_fill_order", policy_fill_order},
	{"policy_stream_zero_does_not_starve_direct", policy_stream_zero_does_not_starve_direct},
	{"policy_stream_zero_does_not_starve_a_large_direct_message",
		policy_stream_zero_does_not_starve_a_large_direct_message},
	{"s1_turn_within_every_five", s1_turn_within_every_five},
	{"s1_turn_never_ahead_of_stream_0_lost_bytes", s1_turn_never_ahead_of_stream_0_lost_bytes},
	{"s1_turn_keeps_stream_0s_half", s1_turn_keeps_stream_0s_half},
	{"s1_turn_stays_below_u_plus_w", s1_turn_stays_below_u_plus_w},
	{"s1_turn_not_put_off_by_left_over_bytes", s1_turn_not_put_off_by_left_over_bytes},
	{"s1_turn_with_stream_0_and_large_messages", s1_turn_with_stream_0_and_large_messages},
	{"s1_turn_absent_when_nothing_competes", s1_turn_absent_when_nothing_competes},
	{"grease_goes_once_after_the_hello", grease_goes_once_after_the_hello},
	{"grease_waits_for_the_hellos_last_byte", grease_waits_for_the_hellos_last_byte},
	{"open_own_hello_sent", open_own_hello_sent},
	{"open_own_hello_waits_for_its_last_byte", open_own_hello_waits_for_its_last_byte},
	{"stream_room_counts_the_window", stream_room_counts_the_window},
	{"stream_bytes_stay_below_u_plus_w", stream_bytes_stay_below_u_plus_w},
	{"history_full_sends_no_stream_bytes", history_full_sends_no_stream_bytes},
	{"history_is_the_limit_with_two_ranges_a_datagram", history_is_the_limit_with_two_ranges_a_datagram},
	{"empty_datagrams_need_received_ones", empty_datagrams_need_received_ones},
	{"discarded_datagram_earns_no_empty_credit", discarded_datagram_earns_no_empty_credit},
	{"nothing_is_sent_before_anything_is_due", nothing_is_sent_before_anything_is_due},
	{"silence_is_given_up_after_30_seconds", silence_is_given_up_after_30_seconds},
	{"silence_is_counted_from_the_last_datagram", silence_is_counted_from_the_last_datagram},
	{"open_lost_no_close", open_lost_no_close},
	{"open_lost_before_any_ack", open_lost_before_any_ack},
	{"send_after_the_end_is_refused", send_after_the_end_is_refused},
	{"time_never_goes_back", time_never_goes_back},
	{"null_arguments_are_invalid", null_arguments_are_invalid},
	{"parts_of_one_group_leave_in_two_datagrams", parts_of_one_group_leave_in_two_datagrams},
	{"parts_of_two_groups_may_share_a_datagram", parts_of_two_groups_may_share_a_datagram},
	{"older_groups_unsent_part_gives_way", older_groups_unsent_part_gives_way},
	{"older_groups_give_way_oldest_first_until_room", older_groups_give_way_oldest_first_until_room},
	{"deferred_head_stays_first_after_a_give_way", deferred_head_stays_first_after_a_give_way},
	{"part_within_room_is_always_taken", part_within_room_is_always_taken},
	{"direct_max_is_the_too_large_limit", direct_max_is_the_too_large_limit},
	{"direct_room_before_and_after_a_poll", direct_room_before_and_after_a_poll},
	{"group0_room_is_free_bytes_only", group0_room_is_free_bytes_only},
	{"flush_drops_only_unsent_direct_messages", flush_drops_only_unsent_direct_messages},
	{"credit_at_rate_25000", credit_at_rate_25000},
	{"credit_at_rate_2500", credit_at_rate_2500},
	{"credit_before_the_buckets_time", credit_before_the_buckets_time},
	{NULL, NULL}};
