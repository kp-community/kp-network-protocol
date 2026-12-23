/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.delivery_bridge: delivery helpers used by the session and endpoints (protocol_error, note_survived, now,
   diag_counts, rx_was_newest, stream_room, finished, out_need, the sequence of a message handed up) and the shared
   kpnp_cmd_is_p32_signon helper. */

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

/* 5.6: a CLOSE text of 255 bytes is kept and sent whole, and a longer one with no zero byte is cut to 255, for a
   protocol error reported from above and for this side's close alike. */
static void close_texts_kept_to_255_bytes(void)
{
	static const size_t lens[] = {255u, 256u, 300u};
	uint8_t text[300];
	kpnp_delivery_end_info e;
	size_t i;
	ds_dg g;

	memset(text, 'a', sizeof text);
	for (i = 0u; i < COUNT_OF(lens); i++) {
		ds_open_as(KPNP_FROM_SERVER);
		TEST_CHECK(kpnp_delivery_protocol_error(dl, KPNP_DIAG_HELLO_BAD, NULL, kpnp_span_of(text, lens[i]),
		                                        AT(10u)) == KPNP_OK);
		TEST_CHECK(kpnp_delivery_end(dl, &e) == KPNP_OK && e.text.n == 255u && memcmp(e.text.p, text, 255u) == 0);
		TEST_CHECK(ds_poll(10u, &g) == KPNP_OK && ds_is_close(&g, KPNP_CLOSE_PROTOCOL, 255u));
		TEST_MSG("protocol error, length %u", (unsigned)lens[i]);

		ds_open_as(KPNP_FROM_CLIENT);
		TEST_CHECK(kpnp_delivery_close(dl, kpnp_close_reason_of(0u), kpnp_span_of(text, lens[i]), AT(10u)) ==
		           KPNP_OK);
		TEST_CHECK(kpnp_delivery_end(dl, &e) == KPNP_OK && e.text.n == 255u && memcmp(e.text.p, text, 255u) == 0);
		TEST_CHECK(ds_poll(10u, &g) == KPNP_OK && ds_is_close(&g, 0u, 255u));
		TEST_MSG("close, length %u", (unsigned)lens[i]);
	}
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

	/* NULL, an unknown code, a code that ends the connection and a backwards now are refused; nothing is
	   recorded and the connection stays open. */
	TEST_CHECK(kpnp_delivery_note_survived(NULL, KPNP_DIAG_PORT_MOVED, KPNP_OK, NULL, AT(600u)) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_note_survived(dl, 0u, KPNP_OK, NULL, AT(600u)) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_note_survived(dl, kpnp_diag_count() + 1u, KPNP_OK, NULL, AT(600u)) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_note_survived(dl, KPNP_DIAG_HELLO_BAD, KPNP_E_PROTOCOL, &t, AT(600u)) ==
	           KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_note_survived(dl, KPNP_DIAG_OWN_FAULT, KPNP_E_CLOSED, NULL, AT(600u)) ==
	           KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_note_survived(dl, KPNP_DIAG_FORBIDDEN_CMD, KPNP_OK, &t, AT(499u)) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_next_diag(dl, &gd) == KPNP_EMPTY);
	TEST_CHECK(kpnp_delivery_now(dl).v == 500u && ds_open_still());

	/* Count-only increments count but queues no event. */
	TEST_CHECK(kpnp_delivery_note_survived(dl, KPNP_DIAG_STALE_LEVEL, KPNP_OK, &t, AT(500u)) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_next_diag(dl, &gd) == KPNP_EMPTY);

	/* Survived queues an event at the time given. */
	TEST_CHECK(kpnp_delivery_note_survived(dl, KPNP_DIAG_FORBIDDEN_CMD, KPNP_OK, &t, AT(600u)) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_next_diag(dl, &gd) == KPNP_OK);
	TEST_CHECK(gd.diag == KPNP_DIAG_FORBIDDEN_CMD && gd.code == KPNP_OK && gd.when.v == 600u);
	TEST_CHECK(gd.has_msg_type == 1u && gd.msg_type.v == KPNP_MSG_COMMAND);
	TEST_CHECK(kpnp_delivery_now(dl).v == 600u);

	/* Forward now advances clock; rate limit suppresses immediate repeat. */
	TEST_CHECK(kpnp_delivery_note_survived(dl, KPNP_DIAG_FORBIDDEN_CMD, KPNP_OK, &t, AT(1000u)) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_next_diag(dl, &gd) == KPNP_EMPTY);
	TEST_CHECK(kpnp_delivery_note_survived(dl, KPNP_DIAG_FORBIDDEN_CMD, KPNP_OK, &t, AT(1000600u)) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_next_diag(dl, &gd) == KPNP_OK && gd.when.v == 1000600u);

	dc = kpnp_delivery_diag_counts(dl, &count);
	TEST_ASSERT(dc != NULL);
	TEST_CHECK(dc[KPNP_DIAG_STALE_LEVEL] == 1u);
	TEST_CHECK(dc[KPNP_DIAG_FORBIDDEN_CMD] == 3u);
	TEST_CHECK(dc[KPNP_DIAG_HELLO_BAD] == 0u && dc[KPNP_DIAG_OWN_FAULT] == 0u && dc[KPNP_DIAG_PORT_MOVED] == 0u);
}

/* The latest now the object was given: the one it was created at, then that of each call that took a time, and
   never that of a refused call. */
static void now_is_the_latest_given(void)
{
	ds_dg g;

	TEST_CHECK(kpnp_delivery_now(NULL).v == 0u);
	ds_open_as(KPNP_FROM_SERVER);
	TEST_CHECK(kpnp_delivery_now(dl).v == 0u);
	TEST_CHECK(ds_feed(100u, 10u, -1, 0u) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_now(dl).v == 100u);
	TEST_CHECK(ds_feed(50u, 11u, -1, 0u) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_now(dl).v == 100u);
	(void)ds_poll(250u, &g);
	TEST_CHECK(kpnp_delivery_now(dl).v == 250u);
	TEST_CHECK(kpnp_delivery_close(dl, kpnp_close_reason_of(0u), NO_BYTES, AT(300u)) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_now(dl).v == 300u);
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
	TEST_CHECK(kpnp_delivery_note_survived(dl, KPNP_DIAG_PORT_MOVED, KPNP_OK, NULL, AT(10u)) == KPNP_OK);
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

/* A refused call (KPNP_E_INVALID, KPNP_E_STATE) changes nothing, the answer for the datagram taken before included;
   the next datagram taken, discarded or received, gives the answer again. */
static void rx_was_newest_kept_by_refused_calls(void)
{
	kpnp_delivery_msg m;
	kpnp_dg g;

	ds_open_as(KPNP_FROM_SERVER);
	TEST_CHECK(ds_feed(100u, 10u, -1, 0u) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_rx_was_newest(dl));
	/* The time runs backwards: refused as invalid. */
	TEST_CHECK(ds_feed(50u, 11u, -1, 0u) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_rx_was_newest(dl));
	/* An invalid span. */
	TEST_CHECK(kpnp_delivery_datagram(dl, kpnp_span_of(NULL, 1u), AT(300u)) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_rx_was_newest(dl));
	/* A duplicate is taken and discarded: not newest. */
	TEST_CHECK(ds_feed(300u, 10u, -1, 0u) == KPNP_DISCARDED);
	TEST_CHECK(!kpnp_delivery_rx_was_newest(dl));

	/* A datagram whose message is not taken yet: the next call is refused as a state error. */
	kpnp_dg_start(&g, DS_CONN, 13u);
	kpnp_dg_msg(&g, KPNP_MSG_INPUT, "a", 1u);
	TEST_CHECK(kpnp_delivery_datagram(dl, kpnp_dg_span(&g), AT(400u)) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_rx_was_newest(dl));
	kpnp_dg_start(&g, DS_CONN, 12u);
	kpnp_dg_msg(&g, KPNP_MSG_INPUT, "b", 1u);
	TEST_CHECK(kpnp_delivery_datagram(dl, kpnp_dg_span(&g), AT(500u)) == KPNP_E_STATE);
	TEST_CHECK(kpnp_delivery_rx_was_newest(dl));
	/* Taken once the message before is: an older sequence, received and not newest. */
	TEST_CHECK(kpnp_delivery_next(dl, &m) == KPNP_OK && m.type.v == KPNP_MSG_INPUT);
	TEST_CHECK(kpnp_delivery_next(dl, &m) == KPNP_EMPTY);
	TEST_CHECK(kpnp_delivery_datagram(dl, kpnp_dg_span(&g), AT(500u)) == KPNP_OK);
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

/* REQ-INPUT-016, REQ-REG-015, B.45: some protocol 32 servers read every byte from 0x80 on as a separator, before the
   first word and at its end; "//", the quotes of a quoted word and the letter case are kept from 4.1.1. 0x7F is no
   separator, and a byte from 0x80 on inside double quotes is part of the word. */
static void p32_signon_high_bytes_separate(void)
{
	static const char *const blocked[] = {
		("\xff" "begin 5"), ("begin" "\xff" "5"), ("\x80" "new"), ("\xff" "\"download\" x"), ("\xa0" "nextdl2"),
		"\xff\"begin", "\xff \x80\tbegin"
	};
	static const char *const allowed[] = {
		("say \xff" "begin"), "Begin", "beginx", "", "// begin", "\xff\xff", "\xff// begin", ("\x7f" "begin"),
		"begin\x7f", "\"begin\xff\"", ("\xff" "Begin")
	};
	size_t i;

	for (i = 0u; i < COUNT_OF(blocked); i++) {
		TEST_CHECK_(kpnp_cmd_is_p32_signon(text_span(blocked[i])), "blocked case %u", (unsigned)i);
	}
	for (i = 0u; i < COUNT_OF(allowed); i++) {
		TEST_CHECK_(!kpnp_cmd_is_p32_signon(text_span(allowed[i])), "allowed case %u", (unsigned)i);
	}
}

/* A queue of 16384 bytes per stream: a message takes its type, its length and its body; the room comes back when
   the bytes are acknowledged, and is zero once the connection closes. Stream 1's is further bounded by the peer's
   window, which is 4096 bytes until its HELLO (kpnp_delivery_tx.c's cases have the window after it). */
static void stream_room_counts_whole_messages(void)
{
	ds_dg g;

	ds_open_as(KPNP_FROM_SERVER);
	TEST_CHECK(kpnp_delivery_stream_room(NULL, kpnp_stream_id_of(0u)) == 0u);
	TEST_CHECK(kpnp_delivery_stream_room(dl, kpnp_stream_id_of(2u)) == 0u);
	TEST_CHECK(kpnp_delivery_stream_room(dl, kpnp_stream_id_of(0u)) == 16384u);
	TEST_CHECK(ds_send_hello(0u) == KPNP_OK); /* type, length and 3 bytes */
	TEST_CHECK(kpnp_delivery_stream_room(dl, kpnp_stream_id_of(0u)) == 16384u - 5u);
	TEST_CHECK(kpnp_delivery_stream_room(dl, kpnp_stream_id_of(1u)) == KPNP_PRE_HELLO_STREAM_OFFSET); /* 4.5: the window */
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

/* ---- the datagram's sequence on each message (5.3) ---- */

/* The client's datagram numbered seq holding one INPUT of body {b}, given at t; the sequence of the message it
   hands up, or UINT64_MAX when it hands up none. */
static uint64_t input_seq(uint64_t t, uint16_t seq, uint8_t b, kpnp_result *res)
{
	kpnp_delivery_msg m;
	kpnp_dg d;

	kpnp_dg_start(&d, DS_CONN, seq);
	kpnp_dg_msg(&d, KPNP_MSG_INPUT, &b, 1u);
	*res = kpnp_delivery_datagram(dl, kpnp_dg_span(&d), AT(t));
	if (kpnp_delivery_next(dl, &m) != KPNP_OK) {
		return UINT64_MAX;
	}
	TEST_CHECK(m.type.v == KPNP_MSG_INPUT && m.body.n == 1u && m.body.p[0] == b);
	TEST_CHECK(kpnp_delivery_next(dl, &m) == KPNP_EMPTY);
	return m.seq.v;
}

static void seq_under_reordering_and_duplicates(void)
{
	kpnp_result res = KPNP_OK;

	ds_open_as(KPNP_FROM_SERVER);
	TEST_CHECK(input_seq(10u, 10u, 1u, &res) == 0x1000Au && res == KPNP_OK); /* the first: in the second wrap */
	TEST_CHECK(input_seq(20u, 12u, 2u, &res) == 0x1000Cu && res == KPNP_OK);
	TEST_CHECK(input_seq(30u, 11u, 3u, &res) == 0x1000Bu && res == KPNP_OK); /* reordered: below the newest */
	TEST_CHECK(input_seq(40u, 12u, 4u, &res) == UINT64_MAX && res == KPNP_DISCARDED); /* a duplicate */
	TEST_CHECK(input_seq(50u, 11u, 5u, &res) == UINT64_MAX && res == KPNP_DISCARDED);
	TEST_CHECK(input_seq(60u, 13u, 6u, &res) == 0x1000Du && res == KPNP_OK);
	/* past the wrap of the 16 bits, and a late one from before it */
	TEST_CHECK(input_seq(70u, 32000u, 7u, &res) == 0x10000u + 32000u && res == KPNP_OK);
	TEST_CHECK(input_seq(75u, 60000u, 7u, &res) == 0x10000u + 60000u && res == KPNP_OK);
	TEST_CHECK(input_seq(80u, 65530u, 8u, &res) == 0x10000u + 65530u && res == KPNP_OK);
	TEST_CHECK(input_seq(90u, 3u, 9u, &res) == 0x20003u && res == KPNP_OK);
	TEST_CHECK(input_seq(100u, 65534u, 10u, &res) == 0x10000u + 65534u && res == KPNP_OK);
	TEST_CHECK(input_seq(110u, 4u, 11u, &res) == 0x20004u && res == KPNP_OK);
}

/* The messages of one datagram share its sequence; a stream message carries the sequence of the datagram whose
   STREAM message made it whole, whichever datagram brought its first bytes. */
static void seq_of_stream_messages_and_shared_datagrams(void)
{
	uint8_t framed[16];
	size_t n = kpnp_dg_frame(framed, KPNP_MSG_HELLO, "\x01\x01\x01", 3u);
	kpnp_delivery_msg m;
	kpnp_dg d;
	uint8_t b = 7u;

	ds_open_as(KPNP_FROM_SERVER);
	kpnp_dg_start(&d, DS_CONN, 5u);
	kpnp_dg_stream(&d, 0u, 0u, framed, 2u); /* the HELLO's first two bytes */
	kpnp_dg_msg(&d, KPNP_MSG_INPUT, &b, 1u);
	kpnp_dg_msg(&d, KPNP_MSG_INPUT, &b, 1u);
	TEST_ASSERT(kpnp_delivery_datagram(dl, kpnp_dg_span(&d), AT(1u)) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_next(dl, &m) == KPNP_OK && m.type.v == KPNP_MSG_INPUT && m.seq.v == 0x10005u);
	TEST_CHECK(kpnp_delivery_next(dl, &m) == KPNP_OK && m.type.v == KPNP_MSG_INPUT && m.seq.v == 0x10005u);
	TEST_CHECK(kpnp_delivery_next(dl, &m) == KPNP_EMPTY);
	kpnp_dg_start(&d, DS_CONN, 7u);
	kpnp_dg_stream(&d, 0u, 2u, framed + 2u, n - 2u); /* the rest, two datagrams later */
	TEST_ASSERT(kpnp_delivery_datagram(dl, kpnp_dg_span(&d), AT(2u)) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_next(dl, &m) == KPNP_OK && m.type.v == KPNP_MSG_HELLO && m.seq.v == 0x10007u);
	TEST_CHECK(kpnp_delivery_next(dl, &m) == KPNP_EMPTY);
}

TEST_LIST = {
	{"protocol_error_closes_and_sends_three", protocol_error_closes_and_sends_three},
	{"close_texts_kept_to_255_bytes", close_texts_kept_to_255_bytes},
	{"note_survived_and_count_only", note_survived_and_count_only},
	{"now_is_the_latest_given", now_is_the_latest_given},
	{"diag_counts_array", diag_counts_array},
	{"rx_was_newest_edges", rx_was_newest_edges},
	{"rx_was_newest_kept_by_refused_calls", rx_was_newest_kept_by_refused_calls},
	{"rx_was_newest_wrap_and_window", rx_was_newest_wrap_and_window},
	{"p32_signon_helper", p32_signon_helper},
	{"p32_signon_high_bytes_separate", p32_signon_high_bytes_separate},
	{"stream_room_counts_whole_messages", stream_room_counts_whole_messages},
	{"finished_after_close_copies", finished_after_close_copies},
	{"out_need_follows_peer_mtu", out_need_follows_peer_mtu},
	{"has_untaken_until_empty", has_untaken_until_empty},
	{"seq_under_reordering_and_duplicates", seq_under_reordering_and_duplicates},
	{"seq_of_stream_messages_and_shared_datagrams", seq_of_stream_messages_and_shared_datagrams},
	{NULL, NULL}
};
