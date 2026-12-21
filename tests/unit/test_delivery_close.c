/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.delivery_close: closing a connection and what stands after it (src/conn/kpnp_delivery.h: close, poll, wake,
   end; Section 5.6). The CLOSE datagrams are polled into copies and taken apart by tests/support/kpnp_test_dsend.h. */

#include "kpnp_test_dsend.h"

static const uint8_t bye[] = {'b', 'y', 'e'};

static kpnp_result close_with(uint64_t reason, kpnp_span text, uint64_t t)
{
	return kpnp_delivery_close(dl, kpnp_close_reason_of(reason), text, AT(t));
}

/* The datagrams polled up to and including t (every poll at t; earlier times are not polled); the count. */
static size_t poll_all(uint64_t t)
{
	ds_dg g;

	return ds_drain(t, &g);
}

/* REQ-CLOSE-015, -018: a CLOSE needs no HELLO before it, and the first datagram of a connection can hold it. */
static void bare_close_before_the_first_datagram(void)
{
	ds_dg g;

	ds_open_as(KPNP_FROM_CLIENT);
	TEST_ASSERT(close_with(0u, kpnp_span_of(bye, sizeof bye), 0u) == KPNP_OK);
	TEST_ASSERT(ds_poll(0u, &g) == KPNP_OK);
	TEST_CHECK(ds_seq(&g) == 0u);
	TEST_CHECK(!ds_has_ack(&g)); /* nothing was received */
	TEST_CHECK(g.b[0] == KPNP_HEADER_FIXED);
	TEST_CHECK(ds_is_close(&g, 0u, 3u));
	TEST_CHECK(g.n == KPNP_HEADER_MIN + 1u + 1u + 1u + 3u);
	TEST_CHECK(ds_ended(KPNP_DCAUSE_CALLER, 0u, 0u));
}

/* REQ-CLOSE-006, -018: three datagrams, each with its own sequence, and then nothing. */
static void close_is_sent_in_three_datagrams(void)
{
	ds_dg a;
	ds_dg b;
	ds_dg c;
	ds_dg g;

	ds_open_as(KPNP_FROM_SERVER);
	TEST_ASSERT(close_with(4u, kpnp_span_of(bye, sizeof bye), 100u) == KPNP_OK);
	TEST_ASSERT(ds_poll(100u, &a) == KPNP_OK);
	TEST_CHECK(ds_poll(100u, &g) == KPNP_EMPTY);
	TEST_CHECK(ds_poll(50099u, &g) == KPNP_EMPTY);
	TEST_ASSERT(ds_poll(50100u, &b) == KPNP_OK);
	TEST_CHECK(ds_poll(100099u, &g) == KPNP_EMPTY);
	TEST_ASSERT(ds_poll(100100u, &c) == KPNP_OK);
	TEST_CHECK(ds_seq(&a) == 0u && ds_seq(&b) == 1u && ds_seq(&c) == 2u);
	TEST_CHECK(ds_is_close(&a, 4u, 3u) && ds_is_close(&b, 4u, 3u) && ds_is_close(&c, 4u, 3u));
	TEST_CHECK(a.n == b.n && a.n == c.n && memcmp(a.b + 7, b.b + 7, a.n - 7u) == 0);
	TEST_CHECK(poll_all(200000u) + poll_all(6000000u) + poll_all(60000000u) == 0u);
	TEST_CHECK(kpnp_time_eq(kpnp_delivery_wake(dl), kpnp_time_never()));
}

/* REQ-CLOSE-018: a repeat carries the CLOSE and no other message, though bytes wait and their period runs out. */
static void repeats_carry_only_the_close(void)
{
	ds_dg g;
	uint64_t t;
	size_t sent = 0u;
	static const uint8_t body[] = {1, 2, 3};

	ds_open_as(KPNP_FROM_SERVER);
	TEST_ASSERT(ds_feed(0u, 0u, -1, 0u) == KPNP_OK);
	TEST_ASSERT(ds_stream(0u, 48u, 40u, 1u) == KPNP_OK);
	TEST_ASSERT(ds_poll(0u, &g) == KPNP_OK); /* bytes in flight, to be sent again at P */
	TEST_ASSERT(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_LEGACY), kpnp_span_of(body, sizeof body),
		kpnp_time_of(UINT64_MAX)) == KPNP_OK);
	TEST_ASSERT(close_with(0u, NO_BYTES, 1000u) == KPNP_OK);
	for (t = 1000u; t <= 10000000u; t += 25000u) {
		while (ds_poll(t, &g) == KPNP_OK) {
			TEST_CHECK(ds_is_close(&g, 0u, 0u));
			TEST_CHECK(ds_has_ack(&g)); /* the header still acknowledges */
			sent++;
		}
	}
	TEST_CHECK(sent == 3u);
}

/* REQ-CLOSE-018: the repeats are sent no later than five seconds after the first; a poll that comes later sends none. */
static void repeats_end_at_five_seconds(void)
{
	ds_dg g;

	ds_open_as(KPNP_FROM_CLIENT);
	TEST_ASSERT(close_with(0u, NO_BYTES, 0u) == KPNP_OK);
	TEST_ASSERT(ds_poll(0u, &g) == KPNP_OK);
	TEST_CHECK(ds_poll(5000001u, &g) == KPNP_EMPTY);
	TEST_CHECK(ds_poll(5000002u, &g) == KPNP_EMPTY);
	TEST_CHECK(ds_ended(KPNP_DCAUSE_CALLER, 0u, 0u));
	TEST_CHECK(kpnp_time_eq(kpnp_delivery_wake(dl), kpnp_time_never()));
}

static void repeat_due_at_five_seconds_still_goes(void)
{
	ds_dg g;

	ds_open_as(KPNP_FROM_CLIENT);
	TEST_ASSERT(close_with(0u, NO_BYTES, 0u) == KPNP_OK);
	TEST_ASSERT(ds_poll(0u, &g) == KPNP_OK);
	TEST_CHECK(ds_poll(5000000u, &g) == KPNP_OK); /* exactly five seconds after the first */
	TEST_CHECK(ds_is_close(&g, 0u, 0u));
}

/* REQ-CLOSE-003: a text over 255 bytes is cut. */
static void close_text_is_cut_at_255(void)
{
	uint8_t text[300];
	ds_dg g;
	size_t n;

	memset(text, 'x', sizeof text);
	ds_open_as(KPNP_FROM_CLIENT);
	TEST_ASSERT(close_with(0u, kpnp_span_of(text, sizeof text), 0u) == KPNP_OK);
	TEST_ASSERT(ds_poll(0u, &g) == KPNP_OK);
	TEST_CHECK(ds_is_close(&g, 0u, 255u));
	n = 255u;
	TEST_CHECK(g.n == KPNP_HEADER_MIN + 1u + 2u + 1u + n); /* a length of 256 takes two bytes */
}

/* REQ-TERM-001, REQ-CLOSE-006: a protocol error is answered with three CLOSE datagrams of reason 1. */
static void protocol_error_sends_three_closes(void)
{
	kpnp_dg d;
	ds_dg g;
	size_t k;

	ds_open_as(KPNP_FROM_SERVER);
	kpnp_dg_start(&d, DS_CONN, 0u);
	kpnp_dg_msg(&d, KPNP_MSG_SNAP, "\x00", 1u); /* a message only a server sends, from a client */
	TEST_CHECK(kpnp_delivery_datagram(dl, kpnp_dg_span(&d), AT(0u)) == KPNP_E_PROTOCOL);
	TEST_CHECK(ds_ended(KPNP_DCAUSE_PROTOCOL, 1u, KPNP_DIAG_WRONG_SIDE));
	for (k = 0u; k < 3u; k++) {
		TEST_ASSERT(ds_poll(k * 50000u, &g) == KPNP_OK);
		TEST_CHECK(ds_is_close(&g, 1u, 0u));
		TEST_CHECK(ds_has_ack(&g)); /* the faulty datagram was received */
		TEST_CHECK(ds_seq(&g) == k);
	}
	TEST_CHECK(poll_all(150000u) == 0u);
	TEST_CHECK(poll_all(10000000u) == 0u);
}

/* REQ-CLOSE-017: nothing at all after the peer's CLOSE. */
static void nothing_after_the_peers_close(void)
{
	ds_dg g;
	kpnp_dg d;
	uint64_t t;
	static const uint8_t body[] = {1};

	ds_open_as(KPNP_FROM_CLIENT);
	TEST_ASSERT(ds_send_hello(0u) == KPNP_OK);
	TEST_ASSERT(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_INPUT), kpnp_span_of(body, sizeof body),
		kpnp_time_of(UINT64_MAX)) == KPNP_OK);
	kpnp_dg_start(&d, DS_CONN, 0u);
	kpnp_dg_close(&d, 4u, "gone", 4u);
	TEST_ASSERT(kpnp_delivery_datagram(dl, kpnp_dg_span(&d), AT(0u)) == KPNP_OK);
	TEST_CHECK(ds_ended(KPNP_DCAUSE_PEER, 4u, 0u));
	for (t = 0u; t <= 20000000u; t += 100000u) {
		TEST_ASSERT(ds_poll(t, &g) == KPNP_EMPTY);
	}
	TEST_CHECK(kpnp_time_eq(kpnp_delivery_wake(dl), kpnp_time_never()));
	TEST_CHECK(close_with(0u, NO_BYTES, 20000000u) == KPNP_E_CLOSED);
}

/* REQ-CLOSE-017: a CLOSE that stands after the messages the side has to send first still silences it. */
static void peers_close_silences_an_owed_acknowledgement(void)
{
	ds_dg g;
	kpnp_dg d;

	ds_open_as(KPNP_FROM_SERVER);
	kpnp_dg_start(&d, DS_CONN, 0u);
	kpnp_dg_stream(&d, 0u, 0u, "\x09\x03\x01", 3u); /* asks for an acknowledgement */
	kpnp_dg_close(&d, 0u, "", 0u);
	TEST_ASSERT(kpnp_delivery_datagram(dl, kpnp_dg_span(&d), AT(0u)) == KPNP_OK);
	TEST_CHECK(ds_poll(0u, &g) == KPNP_EMPTY);
	TEST_CHECK(ds_poll(25000u, &g) == KPNP_EMPTY);
	TEST_CHECK(ds_poll(1000000u, &g) == KPNP_EMPTY);
}

/* REQ-CLOSE-018, REQ-CLOSE-008: after the side's CLOSE nothing new is taken or sent, and a datagram is discarded. */
static void after_own_close_nothing_new_goes(void)
{
	ds_dg g;
	static const uint8_t body[] = {1};
	kpnp_dg d;

	ds_open_as(KPNP_FROM_SERVER);
	TEST_ASSERT(close_with(2u, NO_BYTES, 0u) == KPNP_OK);
	TEST_CHECK(close_with(3u, NO_BYTES, 0u) == KPNP_E_CLOSED); /* the first reason stands */
	TEST_CHECK(ds_ended(KPNP_DCAUSE_CALLER, 2u, 0u));
	TEST_CHECK(ds_stream(0u, 48u, 1u, 1u) == KPNP_E_CLOSED);
	TEST_CHECK(kpnp_delivery_direct(dl, kpnp_msg_type_of(KPNP_MSG_LEGACY), kpnp_span_of(body, 1u),
		kpnp_time_of(UINT64_MAX)) == KPNP_E_CLOSED);
	kpnp_dg_start(&d, DS_CONN, 0u);
	kpnp_dg_stream(&d, 0u, 0u, "\x09", 1u);
	TEST_CHECK(kpnp_delivery_datagram(dl, kpnp_dg_span(&d), AT(10u)) == KPNP_E_CLOSED);
	TEST_ASSERT(ds_poll(10u, &g) == KPNP_OK);
	TEST_CHECK(ds_is_close(&g, 2u, 0u));
	TEST_CHECK(!ds_has_ack(&g)); /* the datagram was discarded: it is not acknowledged */
}

/* A close is the end of the connection: the idle limit does not give it up with another cause. */
static void closing_is_not_given_up(void)
{
	ds_dg g;

	ds_open_as(KPNP_FROM_CLIENT);
	TEST_ASSERT(close_with(0u, NO_BYTES, 0u) == KPNP_OK);
	TEST_ASSERT(ds_poll(0u, &g) == KPNP_OK);
	TEST_CHECK(poll_all(40000000u) == 0u);
	TEST_CHECK(ds_ended(KPNP_DCAUSE_CALLER, 0u, 0u));
}

static void wake_follows_the_copies(void)
{
	ds_dg g;

	ds_open_as(KPNP_FROM_CLIENT);
	TEST_ASSERT(close_with(0u, NO_BYTES, 7u) == KPNP_OK);
	TEST_CHECK(kpnp_time_eq(kpnp_delivery_wake(dl), AT(7u)));
	TEST_ASSERT(ds_poll(7u, &g) == KPNP_OK);
	TEST_CHECK(ds_poll(7u, &g) == KPNP_EMPTY);
	TEST_CHECK(kpnp_time_eq(kpnp_delivery_wake(dl), AT(50007u)));
	TEST_ASSERT(ds_poll(50007u, &g) == KPNP_OK);
	TEST_CHECK(ds_poll(50007u, &g) == KPNP_EMPTY);
	TEST_CHECK(kpnp_time_eq(kpnp_delivery_wake(dl), AT(100007u)));
	TEST_ASSERT(ds_poll(100007u, &g) == KPNP_OK);
	TEST_CHECK(kpnp_time_eq(kpnp_delivery_wake(dl), kpnp_time_never()));
}

/* The CLOSE is paced like any datagram with a message: a rate that cannot take it yet delays it, within five seconds. */
static void close_waits_for_the_rate(void)
{
	ds_dg g;
	uint8_t text[200];
	uint64_t t;
	size_t sent = 0u;

	memset(text, 'x', sizeof text);
	ds_open_as(KPNP_FROM_CLIENT);
	ds_hello(0u, 576u, 2500u, 4096u, 4096u);
	TEST_ASSERT(ds_stream(0u, 48u, 4000u, 1u) == KPNP_OK);
	for (t = 0u; t < 400000u; t += 1000u) {
		while (ds_poll(t, &g) == KPNP_OK) {
			sent++;
		}
	}
	TEST_ASSERT(close_with(0u, kpnp_span_of(text, sizeof text), 400000u) == KPNP_OK);
	sent = 0u;
	for (t = 400000u; t < 5400000u; t += 1000u) {
		while (ds_poll(t, &g) == KPNP_OK) {
			TEST_CHECK(ds_is_close(&g, 0u, 200u));
			sent++;
		}
	}
	TEST_CHECK(sent >= 1u && sent <= 3u);
}

TEST_LIST = {
	{"bare_close_before_the_first_datagram", bare_close_before_the_first_datagram},
	{"close_is_sent_in_three_datagrams", close_is_sent_in_three_datagrams},
	{"repeats_carry_only_the_close", repeats_carry_only_the_close},
	{"repeats_end_at_five_seconds", repeats_end_at_five_seconds},
	{"repeat_due_at_five_seconds_still_goes", repeat_due_at_five_seconds_still_goes},
	{"close_text_is_cut_at_255", close_text_is_cut_at_255},
	{"protocol_error_sends_three_closes", protocol_error_sends_three_closes},
	{"nothing_after_the_peers_close", nothing_after_the_peers_close},
	{"peers_close_silences_an_owed_acknowledgement", peers_close_silences_an_owed_acknowledgement},
	{"after_own_close_nothing_new_goes", after_own_close_nothing_new_goes},
	{"closing_is_not_given_up", closing_is_not_given_up},
	{"wake_follows_the_copies", wake_follows_the_copies},
	{"close_waits_for_the_rate", close_waits_for_the_rate},
	{NULL, NULL}};
