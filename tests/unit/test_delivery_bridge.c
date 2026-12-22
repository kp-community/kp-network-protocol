/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.delivery_bridge: delivery helpers used by the session and endpoints (protocol_error, note_survived,
   diag_counts, rx_was_newest, stream_room, finished, out_need) and the shared kpnp_cmd_is_p32_signon helper. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "base/kpnp_count.h"
#include "codec/kpnp_stuffed.h"
#include "kpnp_test_dsend.h"

static kpnp_span text_span(const char *s)
{
	return kpnp_span_of(s, strlen(s));
}

static void protocol_error_closes_and_sends_three(void)
{
	static const uint8_t nul_text[] = {'b', 'a', 'd', '\0', 'h', 'i', 'd', 'd', 'e', 'n'};
	kpnp_msg_type t = kpnp_msg_type_of(KPNP_MSG_HELLO);
	kpnp_delivery_end_info e;
	kpnp_delivery_diag gd;
	ds_dg g;
	size_t count = 0u;
	const uint64_t *dc;

	ds_open_as(KPNP_FROM_SERVER);
	TEST_CHECK(kpnp_delivery_protocol_error(NULL, KPNP_DIAG_HELLO_BAD, &t, text_span("x"), AT(10u)) ==
	           KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_protocol_error(dl, 0u, &t, text_span("x"), AT(10u)) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_protocol_error(dl, kpnp_diag_count() + 1u, &t, text_span("x"), AT(10u)) ==
	           KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_protocol_error(dl, KPNP_DIAG_HELLO_BAD, &t, kpnp_span_of(NULL, 1u), AT(10u)) ==
	           KPNP_E_INVALID);
	TEST_CHECK(ds_poll(100u, &g) == KPNP_EMPTY);
	TEST_CHECK(kpnp_delivery_protocol_error(dl, KPNP_DIAG_HELLO_BAD, &t, text_span("x"), AT(50u)) ==
	           KPNP_E_INVALID);
	TEST_CHECK(ds_open_still());

	TEST_CHECK(kpnp_delivery_protocol_error(dl, KPNP_DIAG_HELLO_BAD, &t,
	                                        kpnp_span_of(nul_text, sizeof nul_text), AT(100u)) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_end(dl, &e) == KPNP_OK);
	TEST_CHECK(e.cause == KPNP_DCAUSE_PROTOCOL);
	TEST_CHECK(e.reason.v == KPNP_CLOSE_PROTOCOL);
	TEST_CHECK(e.diag == KPNP_DIAG_HELLO_BAD);
	TEST_CHECK(e.when.v == 100u);
	TEST_CHECK(e.text.n == 3u && memcmp(e.text.p, "bad", 3u) == 0);

	/* Second call returns KPNP_E_CLOSED and leaves end info and diag counts untouched. */
	TEST_CHECK(kpnp_delivery_protocol_error(dl, KPNP_DIAG_EXT_BAD, NULL, text_span("later"), AT(200u)) ==
	           KPNP_E_CLOSED);
	TEST_CHECK(kpnp_delivery_end(dl, &e) == KPNP_OK);
	TEST_CHECK(e.diag == KPNP_DIAG_HELLO_BAD && e.when.v == 100u);
	dc = kpnp_delivery_diag_counts(dl, &count);
	TEST_ASSERT(dc != NULL && count == (size_t)kpnp_diag_count() + 1u);
	TEST_CHECK(dc[KPNP_DIAG_HELLO_BAD] == 1u && dc[KPNP_DIAG_EXT_BAD] == 0u);

	TEST_CHECK(kpnp_delivery_next_diag(dl, &gd) == KPNP_OK);
	TEST_CHECK(gd.diag == KPNP_DIAG_HELLO_BAD && gd.code == KPNP_E_PROTOCOL);
	TEST_CHECK(gd.has_msg_type == 1u && gd.msg_type.v == KPNP_MSG_HELLO);

	/* Exactly three CLOSE copies are emitted. */
	TEST_CHECK(ds_poll(100u, &g) == KPNP_OK && ds_is_close(&g, KPNP_CLOSE_PROTOCOL, 3u));
	TEST_CHECK(ds_poll(60100u, &g) == KPNP_OK && ds_is_close(&g, KPNP_CLOSE_PROTOCOL, 3u));
	TEST_CHECK(ds_poll(120100u, &g) == KPNP_OK && ds_is_close(&g, KPNP_CLOSE_PROTOCOL, 3u));
	TEST_CHECK(ds_poll(200100u, &g) == KPNP_EMPTY);
}

static void note_survived_and_count_only(void)
{
	kpnp_msg_type t = kpnp_msg_type_of(KPNP_MSG_COMMAND);
	kpnp_delivery_diag gd;
	const uint64_t *dc;
	size_t count = 0u;
	ds_dg g;

	ds_open_as(KPNP_FROM_SERVER);
	TEST_CHECK(ds_poll(500u, &g) == KPNP_EMPTY);

	/* NULL and unknown diag are silently ignored. */
	kpnp_delivery_note_survived(NULL, KPNP_DIAG_PORT_MOVED, KPNP_OK, NULL, AT(600u));
	kpnp_delivery_note_survived(dl, 0u, KPNP_OK, NULL, AT(600u));
	kpnp_delivery_note_survived(dl, kpnp_diag_count() + 1u, KPNP_OK, NULL, AT(600u));
	TEST_CHECK(kpnp_delivery_next_diag(dl, &gd) == KPNP_EMPTY);

	/* Count-only increments count but queues no event; backwards now is clamped. */
	kpnp_delivery_note_survived(dl, KPNP_DIAG_STALE_LEVEL, KPNP_OK, &t, AT(100u));
	TEST_CHECK(kpnp_delivery_next_diag(dl, &gd) == KPNP_EMPTY);

	/* Survived queues event and uses clamped time (500u). */
	kpnp_delivery_note_survived(dl, KPNP_DIAG_FORBIDDEN_CMD, KPNP_OK, &t, AT(100u));
	TEST_CHECK(kpnp_delivery_next_diag(dl, &gd) == KPNP_OK);
	TEST_CHECK(gd.diag == KPNP_DIAG_FORBIDDEN_CMD && gd.code == KPNP_OK && gd.when.v == 500u);
	TEST_CHECK(gd.has_msg_type == 1u && gd.msg_type.v == KPNP_MSG_COMMAND);

	/* Forward now advances clock; rate limit suppresses immediate repeat. */
	kpnp_delivery_note_survived(dl, KPNP_DIAG_FORBIDDEN_CMD, KPNP_OK, &t, AT(1000u));
	TEST_CHECK(kpnp_delivery_next_diag(dl, &gd) == KPNP_EMPTY);
	kpnp_delivery_note_survived(dl, KPNP_DIAG_FORBIDDEN_CMD, KPNP_OK, &t, AT(1000500u));
	TEST_CHECK(kpnp_delivery_next_diag(dl, &gd) == KPNP_OK && gd.when.v == 1000500u);

	dc = kpnp_delivery_diag_counts(dl, &count);
	TEST_ASSERT(dc != NULL);
	TEST_CHECK(dc[KPNP_DIAG_STALE_LEVEL] == 1u);
	TEST_CHECK(dc[KPNP_DIAG_FORBIDDEN_CMD] == 3u);
}

static void diag_counts_array(void)
{
	size_t count = 99u;
	const uint64_t *dc;
	size_t i;

	TEST_CHECK(kpnp_delivery_diag_counts(NULL, &count) == NULL && count == 0u);
	TEST_CHECK(kpnp_delivery_diag_counts(NULL, NULL) == NULL);

	ds_open_as(KPNP_FROM_CLIENT);
	dc = kpnp_delivery_diag_counts(dl, &count);
	TEST_ASSERT(dc != NULL);
	TEST_CHECK(count == (size_t)kpnp_diag_count() + 1u);
	for (i = 0u; i < count; i++) {
		TEST_CHECK(dc[i] == 0u);
	}
	kpnp_delivery_note_survived(dl, KPNP_DIAG_PORT_MOVED, KPNP_OK, NULL, AT(10u));
	TEST_CHECK(dc[0] == 0u && dc[KPNP_DIAG_PORT_MOVED] == 1u);
}

static void rx_was_newest_edges(void)
{
	static const uint8_t short_dg[3] = {0x40u, 0x01u, 0x02u};
	kpnp_dg bad_frame;

	TEST_CHECK(!kpnp_delivery_rx_was_newest(NULL));
	ds_open_as(KPNP_FROM_SERVER);
	TEST_CHECK(!kpnp_delivery_rx_was_newest(dl));

	/* First valid datagram (seq 10) is newest. */
	TEST_CHECK(ds_feed(100u, 10u, -1, 0u) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_rx_was_newest(dl));

	/* Reordered older datagram (seq 9) is valid but NOT newest. */
	TEST_CHECK(ds_feed(200u, 9u, -1, 0u) == KPNP_OK);
	TEST_CHECK(!kpnp_delivery_rx_was_newest(dl));

	/* Higher sequence (seq 12) is newest again. */
	TEST_CHECK(ds_feed(300u, 12u, -1, 0u) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_rx_was_newest(dl));

	/* Duplicate clears the flag. */
	TEST_CHECK(ds_feed(400u, 12u, -1, 0u) == KPNP_DISCARDED);
	TEST_CHECK(!kpnp_delivery_rx_was_newest(dl));

	/* Higher sequence sets it, then framing error clears it. */
	TEST_CHECK(ds_feed(500u, 13u, -1, 0u) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_rx_was_newest(dl));
	kpnp_dg_start(&bad_frame, DS_CONN, 14u);
	kpnp_dg_raw(&bad_frame, "\x30\x10", 2u);
	TEST_CHECK(kpnp_delivery_datagram(dl, kpnp_dg_span(&bad_frame), AT(600u)) == KPNP_DISCARDED);
	TEST_CHECK(!kpnp_delivery_rx_was_newest(dl));

	/* Higher sequence sets it, then short header and cut clear it. */
	TEST_CHECK(ds_feed(700u, 15u, -1, 0u) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_rx_was_newest(dl));
	TEST_CHECK(kpnp_delivery_datagram(dl, kpnp_span_of(short_dg, sizeof short_dg), AT(800u)) == KPNP_DISCARDED);
	TEST_CHECK(!kpnp_delivery_rx_was_newest(dl));

	TEST_CHECK(ds_feed(900u, 16u, -1, 0u) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_rx_was_newest(dl));
	TEST_CHECK(kpnp_delivery_cut(dl, AT(1000u)) == KPNP_DISCARDED);
	TEST_CHECK(!kpnp_delivery_rx_was_newest(dl));
}

/* A refused call (KPNP_E_INVALID, KPNP_E_STATE) leaves no stale newest flag from the call before. */
static void rx_was_newest_cleared_by_refusal(void)
{
	kpnp_dg g;

	ds_open_as(KPNP_FROM_SERVER);
	TEST_CHECK(ds_feed(100u, 10u, -1, 0u) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_rx_was_newest(dl));
	/* The time runs backwards: refused as invalid. */
	TEST_CHECK(ds_feed(50u, 11u, -1, 0u) == KPNP_E_INVALID);
	TEST_CHECK(!kpnp_delivery_rx_was_newest(dl));
	/* An invalid span. */
	TEST_CHECK(ds_feed(200u, 12u, -1, 0u) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_rx_was_newest(dl));
	TEST_CHECK(kpnp_delivery_datagram(dl, kpnp_span_of(NULL, 1u), AT(300u)) == KPNP_E_INVALID);
	TEST_CHECK(!kpnp_delivery_rx_was_newest(dl));

	/* A datagram whose message is not taken yet: the next call is refused as a state error. */
	kpnp_dg_start(&g, DS_CONN, 13u);
	kpnp_dg_msg(&g, KPNP_MSG_INPUT, "a", 1u);
	TEST_CHECK(kpnp_delivery_datagram(dl, kpnp_dg_span(&g), AT(400u)) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_rx_was_newest(dl));
	kpnp_dg_start(&g, DS_CONN, 14u);
	kpnp_dg_msg(&g, KPNP_MSG_SNAP, "x", 1u);
	TEST_CHECK(kpnp_delivery_datagram(dl, kpnp_dg_span(&g), AT(500u)) == KPNP_E_STATE);
	TEST_CHECK(!kpnp_delivery_rx_was_newest(dl));
}

/* seq16 edges: a first datagram near and after the wrap, newer across the wrap, and one outside the window. */
static void rx_was_newest_wrap_and_window(void)
{
	ds_open_as(KPNP_FROM_SERVER);
	TEST_CHECK(ds_feed(100u, 0xFFF0u, -1, 0u) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_rx_was_newest(dl));

	ds_open_as(KPNP_FROM_SERVER);
	TEST_CHECK(ds_feed(100u, 0x0003u, -1, 0u) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_rx_was_newest(dl));

	/* 0x0001 is newer than 0xFFFF across the wrap; 0xFFFF again is a duplicate. */
	ds_open_as(KPNP_FROM_SERVER);
	TEST_CHECK(ds_feed(100u, 0xFFFFu, -1, 0u) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_rx_was_newest(dl));
	TEST_CHECK(ds_feed(200u, 0x0001u, -1, 0u) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_rx_was_newest(dl));
	TEST_CHECK(ds_feed(300u, 0xFFFFu, -1, 0u) == KPNP_DISCARDED);
	TEST_CHECK(!kpnp_delivery_rx_was_newest(dl));

	/* Far below the highest (outside the window): discarded, not newest. */
	ds_open_as(KPNP_FROM_SERVER);
	TEST_CHECK(ds_feed(100u, 1000u, -1, 0u) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_rx_was_newest(dl));
	TEST_CHECK(ds_feed(200u, 10u, -1, 0u) == KPNP_DISCARDED);
	TEST_CHECK(!kpnp_delivery_rx_was_newest(dl));
}

static void p32_signon_helper(void)
{
	static const char *const blocked[] = {
		"new",       "configstrings", "baselines", "begin",
		"download",  "nextdl",        "download5", "nextdl2",
		"\"begin\"", "  new extra",   "download maps/a.bsp"
	};
	static const char *const allowed[] = {
		"", "   ", "Begin", "NEW", "say new", "newest", "downloads", "say hello"
	};
	size_t i;

	for (i = 0u; i < COUNT_OF(blocked); i++) {
		TEST_CHECK_(kpnp_cmd_is_p32_signon(text_span(blocked[i])), "blocked: %s", blocked[i]);
	}
	for (i = 0u; i < COUNT_OF(allowed); i++) {
		TEST_CHECK_(!kpnp_cmd_is_p32_signon(text_span(allowed[i])), "allowed: %s", allowed[i]);
	}
}

/* A queue of 16384 bytes per stream: a message takes its type, its length and its body; the room comes back when
   the bytes are acknowledged, and is zero once the connection closes. */
static void stream_room_counts_whole_messages(void)
{
	ds_dg g;

	ds_open_as(KPNP_FROM_SERVER);
	TEST_CHECK(kpnp_delivery_stream_room(NULL, kpnp_stream_id_of(0u)) == 0u);
	TEST_CHECK(kpnp_delivery_stream_room(dl, kpnp_stream_id_of(2u)) == 0u);
	TEST_CHECK(kpnp_delivery_stream_room(dl, kpnp_stream_id_of(0u)) == 16384u);
	TEST_CHECK(ds_send_hello(0u) == KPNP_OK); /* type, length and 3 bytes */
	TEST_CHECK(kpnp_delivery_stream_room(dl, kpnp_stream_id_of(0u)) == 16384u - 5u);
	TEST_CHECK(kpnp_delivery_stream_room(dl, kpnp_stream_id_of(1u)) == 16384u);
	TEST_CHECK(ds_stream(0u, KPNP_MSG_PARAM, 1000u, 0x11u) == KPNP_OK); /* 1 + 2 + 1000 */
	TEST_CHECK(kpnp_delivery_stream_room(dl, kpnp_stream_id_of(0u)) == 16384u - 5u - 1003u);
	TEST_CHECK(ds_poll(0u, &g) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_close(dl, kpnp_close_reason_of(0u), NO_BYTES, AT(10u)) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_stream_room(dl, kpnp_stream_id_of(0u)) == 0u);
}

/* 5.6: finished once the third CLOSE has been polled, never before; at once for a CLOSE received. */
static void finished_after_close_copies(void)
{
	ds_dg g;

	ds_open_as(KPNP_FROM_SERVER);
	TEST_CHECK(!kpnp_delivery_finished(NULL));
	TEST_CHECK(!kpnp_delivery_finished(dl));
	TEST_CHECK(kpnp_delivery_close(dl, kpnp_close_reason_of(0u), NO_BYTES, AT(100u)) == KPNP_OK);
	TEST_CHECK(!kpnp_delivery_finished(dl));
	TEST_CHECK(ds_poll(100u, &g) == KPNP_OK && !kpnp_delivery_finished(dl));
	TEST_CHECK(ds_poll(60100u, &g) == KPNP_OK && !kpnp_delivery_finished(dl));
	TEST_CHECK(ds_poll(120100u, &g) == KPNP_OK && kpnp_delivery_finished(dl));

	ds_open_as(KPNP_FROM_SERVER);
	{
		kpnp_dg d;

		kpnp_dg_start(&d, DS_CONN, 0u);
		kpnp_dg_close(&d, 0u, NULL, 0u);
		TEST_CHECK(kpnp_delivery_datagram(dl, kpnp_dg_span(&d), AT(5u)) == KPNP_OK);
	}
	TEST_CHECK(kpnp_delivery_finished(dl));
}

/* 5.5, 4.5: the room poll needs is 576 bytes before the peer's HELLO and its mtu after. */
static void out_need_follows_peer_mtu(void)
{
	uint8_t short_buf[600];
	size_t len = 0u;

	ds_open_as(KPNP_FROM_SERVER);
	TEST_CHECK(kpnp_delivery_out_need(NULL) == 0u);
	TEST_CHECK(kpnp_delivery_out_need(dl) == 576u);
	ds_hello(0u, 1200u, 100000u, 65536u, 65536u);
	TEST_CHECK(kpnp_delivery_out_need(dl) == 1200u);
	TEST_CHECK(kpnp_delivery_poll(dl, AT(0u), kpnp_mspan_of(short_buf, sizeof short_buf), &len) == KPNP_E_BUFFER);
}

/* Messages of the datagram received last wait until kpnp_delivery_next has given KPNP_EMPTY. */
static void has_untaken_until_empty(void)
{
	kpnp_delivery_msg m;
	kpnp_dg d;
	uint8_t framed[16];
	size_t n = kpnp_dg_frame(framed, KPNP_MSG_HELLO, "\x01\x01\x01", 3u);

	ds_open_as(KPNP_FROM_SERVER);
	TEST_CHECK(!kpnp_delivery_has_untaken(NULL) && !kpnp_delivery_has_untaken(dl));
	kpnp_dg_start(&d, DS_CONN, 0u);
	kpnp_dg_stream(&d, 0u, 0u, framed, n);
	TEST_CHECK(kpnp_delivery_datagram(dl, kpnp_dg_span(&d), AT(1u)) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_has_untaken(dl));
	TEST_CHECK(kpnp_delivery_next(dl, &m) == KPNP_OK && m.type.v == KPNP_MSG_HELLO);
	TEST_CHECK(kpnp_delivery_next(dl, &m) == KPNP_EMPTY && !kpnp_delivery_has_untaken(dl));
}

TEST_LIST = {
	{"protocol_error_closes_and_sends_three", protocol_error_closes_and_sends_three},
	{"note_survived_and_count_only", note_survived_and_count_only},
	{"diag_counts_array", diag_counts_array},
	{"rx_was_newest_edges", rx_was_newest_edges},
	{"rx_was_newest_cleared_by_refusal", rx_was_newest_cleared_by_refusal},
	{"rx_was_newest_wrap_and_window", rx_was_newest_wrap_and_window},
	{"p32_signon_helper", p32_signon_helper},
	{"stream_room_counts_whole_messages", stream_room_counts_whole_messages},
	{"finished_after_close_copies", finished_after_close_copies},
	{"out_need_follows_peer_mtu", out_need_follows_peer_mtu},
	{"has_untaken_until_empty", has_untaken_until_empty},
	{NULL, NULL}
};
