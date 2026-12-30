/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.ackwin: the acknowledgement window of Sections 5.3 and 5.4 (src/sm/kpnp_ackwin.h). Times are in
   microseconds; every expected value is worked out by hand from the RFC and the integer forms of the design. */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_arith.h"
#include "base/kpnp_count.h"
#include "kpnp_test_rand.h"
#include "sm/kpnp_ackwin.h"

#define AT(us) kpnp_time_of(us)
#define DUR(us) kpnp_dur_of(us)
#define NO_PERIOD kpnp_dur_of(0u)
#define P_DEFAULT UINT64_C(306250) /* 250000 + 250000 / 8 + 25000: "about 300 milliseconds" */

static void *block;
static kpnp_ackwin *win;

static void open_win(size_t history)
{
	kpnp_ackwin_config cfg;

	cfg.history = history;
	free(block);
	block = malloc(kpnp_ackwin_size(&cfg));
	TEST_ASSERT(block != NULL);
	win = (kpnp_ackwin *)block;
	TEST_ASSERT(kpnp_ackwin_init(win, &cfg, AT(0u)) == KPNP_OK);
}

static void close_win(void)
{
	free(block);
	block = NULL;
	win = NULL;
}

static kpnp_ack_range rng(uint64_t seq)
{
	kpnp_ack_range r;

	r.stream = kpnp_stream_id_of(0u);
	r.off = kpnp_stream_off_of(seq * 100u);
	r.len = 100u;
	return r;
}

/* Sends datagram seq at t with one range, whose offset is seq * 100. */
static kpnp_result send_rng(uint64_t seq, uint64_t t, kpnp_dur_us period)
{
	kpnp_ack_range r = rng(seq);

	return kpnp_ackwin_sent(win, kpnp_seq_of(seq), AT(t), &r, 1u, period);
}

static kpnp_result send_plain(uint64_t seq, uint64_t t)
{
	return kpnp_ackwin_sent(win, kpnp_seq_of(seq), AT(t), NULL, 0u, NO_PERIOD);
}

static kpnp_header ack_hdr(uint32_t ack, uint32_t bits, uint32_t delay_ms)
{
	kpnp_header h;

	memset(&h, 0, sizeof h);
	h.size = (uint32_t)sizeof h;
	h.flags = KPNP_HEADER_ACK | KPNP_HEADER_FIXED;
	h.ack = kpnp_seq16_of((uint16_t)ack);
	h.ack_bits = bits;
	h.ack_delay_ms = delay_ms;
	return h;
}

static kpnp_ack_report report;

static void ack_at(uint64_t t, uint32_t ack, uint32_t bits, uint32_t delay_ms)
{
	kpnp_header h = ack_hdr(ack, bits, delay_ms);

	TEST_ASSERT(kpnp_ackwin_on_ack(win, &h, AT(t), &report) == KPNP_OK);
}

static void time_at(uint64_t t)
{
	TEST_ASSERT(kpnp_ackwin_on_time(win, AT(t), &report) == KPNP_OK);
}

static const kpnp_ackwin_counts *counts(void)
{
	return kpnp_ackwin_counts_of(win);
}

static kpnp_rx_class cls(uint16_t s)
{
	return kpnp_ackwin_classify(win, kpnp_seq16_of(s));
}

static void rec(uint16_t s, bool asks, uint64_t t)
{
	kpnp_ackwin_record(win, kpnp_seq16_of(s), asks, AT(t));
}

/* ---- the receive side ---- */

static void rx_classify_wrap(void)
{
	/* 5.3, REQ-ACK-002: sequences 65535, 0, 1 and exactly 32768 ahead */
	open_win(4u);
	TEST_CHECK(cls(12345) == KPNP_RX_NEWER); /* the first datagram */
	rec(65535, false, 10u);
	TEST_CHECK(cls(0) == KPNP_RX_NEWER);
	TEST_CHECK(cls(1) == KPNP_RX_NEWER);
	TEST_CHECK(cls(65535) == KPNP_RX_DUPLICATE);
	TEST_CHECK(cls(32766) == KPNP_RX_NEWER);   /* 32767 ahead */
	TEST_CHECK(cls(32767) == KPNP_RX_TOO_OLD); /* exactly 32768 ahead is not newer */
	TEST_CHECK(cls(65503) == KPNP_RX_OLDER);   /* 32 older */
	TEST_CHECK(cls(65502) == KPNP_RX_TOO_OLD); /* 33 older */
	rec(0, false, 20u);
	TEST_CHECK(cls(0) == KPNP_RX_DUPLICATE);
	TEST_CHECK(cls(65535) == KPNP_RX_DUPLICATE);
	TEST_CHECK(cls(65504) == KPNP_RX_OLDER);
	TEST_CHECK(cls(65503) == KPNP_RX_TOO_OLD);
	close_win();
}

static void rx_duplicates_and_the_highest(void)
{
	/* REQ-ACK-002: a datagram received before, the highest included, is discarded; REQ-ACK-007: counted only as
	   a discard */
	kpnp_header h;

	open_win(4u);
	rec(50, false, 1u);
	rec(48, false, 2u);
	TEST_CHECK(cls(50) == KPNP_RX_DUPLICATE);
	TEST_CHECK(cls(48) == KPNP_RX_DUPLICATE);
	TEST_CHECK(cls(49) == KPNP_RX_OLDER);
	rec(50, true, 3u);
	rec(48, true, 4u);
	TEST_CHECK(counts()->discarded_duplicate == 2u);
	TEST_CHECK(counts()->discarded_too_old == 0u);
	TEST_CHECK(kpnp_ackwin_ack_due(win).v == kpnp_time_never().v); /* a discarded datagram asked for nothing */
	memset(&h, 0, sizeof h);
	kpnp_ackwin_ack_fields(win, AT(5u), &h);
	TEST_CHECK(h.ack.v == 50u && h.ack_bits == 0x2u); /* only 48 received before it */
	close_win();
}

static void rx_too_old_counted(void)
{
	/* REQ-ACK-002, REQ-ACK-007 */
	open_win(4u);
	rec(100, false, 1u);
	rec(67, false, 2u); /* 33 older */
	TEST_CHECK(counts()->discarded_too_old == 1u);
	TEST_CHECK(cls(67) == KPNP_RX_TOO_OLD);
	rec(68, false, 3u); /* 32 older: accepted */
	TEST_CHECK(counts()->discarded_too_old == 1u);
	TEST_CHECK(cls(68) == KPNP_RX_DUPLICATE);
	close_win();
}

static void ack_bits_all_positions(void)
{
	/* 5.3, REQ-ACK-001: bit n of "ack bits" is the datagram ack - 1 - n, over all 32 positions, with and
	   without a wrap */
	static const uint16_t tops[] = {100, 5};
	size_t t;
	uint32_t n;
	kpnp_header h;

	for (t = 0; t < COUNT_OF(tops); t++) {
		for (n = 0; n < 32u; n++) {
			open_win(4u);
			rec(tops[t], false, 1u);
			rec((uint16_t)(tops[t] - 1u - n), false, 2u);
			memset(&h, 0, sizeof h);
			kpnp_ackwin_ack_fields(win, AT(3u), &h);
			TEST_CHECK_(h.ack.v == tops[t] && h.ack_bits == (UINT32_C(1) << n), "top %u position %u: %08x",
				(unsigned)tops[t], (unsigned)n, (unsigned)h.ack_bits);
		}
		open_win(4u);
		rec(tops[t], false, 1u);
		for (n = 0; n < 32u; n++) {
			rec((uint16_t)(tops[t] - 1u - n), false, 2u);
		}
		memset(&h, 0, sizeof h);
		kpnp_ackwin_ack_fields(win, AT(3u), &h);
		TEST_CHECK(h.ack_bits == UINT32_MAX);
	}
	close_win();
}

static void ack_fields_flag_and_delay(void)
{
	/* 5.3, REQ-ACK-001: the flag only once a datagram was received; "ack delay" is the time since the "ack"
	   datagram arrived, in whole milliseconds, 255 for 255 or more */
	kpnp_header h;

	open_win(4u);
	memset(&h, 0, sizeof h);
	h.flags = KPNP_HEADER_FIXED | KPNP_HEADER_ACK;
	h.ack = kpnp_seq16_of(9u);
	kpnp_ackwin_ack_fields(win, AT(1000u), &h);
	TEST_CHECK((h.flags & KPNP_HEADER_ACK) == 0u && (h.flags & KPNP_HEADER_FIXED) != 0u);
	TEST_CHECK(h.ack.v == 0u && h.ack_bits == 0u && h.ack_delay_ms == 0u);

	rec(65535, false, 1000u);
	rec(1, false, 5000u); /* highest is 1; 0 is missing */
	rec(0, false, 5500u); /* older: the arrival time of the highest does not move */
	kpnp_ackwin_ack_fields(win, AT(5000u + 2999u), &h);
	TEST_CHECK((h.flags & KPNP_HEADER_ACK) != 0u);
	TEST_CHECK(h.ack.v == 1u && h.ack_bits == 0x3u && h.ack_delay_ms == 2u);
	kpnp_ackwin_ack_fields(win, AT(5000u + 254999u), &h);
	TEST_CHECK(h.ack_delay_ms == 254u);
	kpnp_ackwin_ack_fields(win, AT(5000u + 255000u), &h);
	TEST_CHECK(h.ack_delay_ms == 255u);
	kpnp_ackwin_ack_fields(win, AT(5000u + 9000000u), &h);
	TEST_CHECK(h.ack_delay_ms == 255u);
	close_win();
}

static void ack_delay_whole_ms(void)
{
	/* 5.3, REQ-ACK-001: the "ack delay" is sent in whole milliseconds; a part of a millisecond is dropped */
	kpnp_header h;

	open_win(4u);
	rec(1, false, 1000u);
	memset(&h, 0, sizeof h);
	kpnp_ackwin_ack_fields(win, AT(1000u + 999u), &h);
	TEST_CHECK(h.ack_delay_ms == 0u);
	kpnp_ackwin_ack_fields(win, AT(1000u + 1999u), &h);
	TEST_CHECK(h.ack_delay_ms == 1u);
	kpnp_ackwin_ack_fields(win, AT(1000u + 2000u), &h);
	TEST_CHECK(h.ack_delay_ms == 2u);
	close_win();
}

static void ack_owed_by_delay(void)
{
	/* 5.3, REQ-ACK-005: owed from the arrival of a datagram with a STREAM message until a datagram that
	   acknowledges it is sent; due at arrival + ack_delay (25 ms by default) */
	kpnp_header h;

	open_win(4u);
	TEST_CHECK(kpnp_ackwin_ack_due(win).v == kpnp_time_never().v);
	rec(1, false, 1000u); /* asks for nothing */
	TEST_CHECK(kpnp_ackwin_ack_due(win).v == kpnp_time_never().v);
	rec(2, true, 2000u);
	TEST_CHECK(kpnp_ackwin_ack_due(win).v == 2000u + 25000u);
	rec(3, true, 3000u); /* the first one that asked still decides */
	TEST_CHECK(kpnp_ackwin_ack_due(win).v == 2000u + 25000u);
	TEST_CHECK(kpnp_ackwin_wake(win).v == 2000u + 25000u);
	memset(&h, 0, sizeof h);
	kpnp_ackwin_ack_fields(win, AT(4000u), &h);
	TEST_CHECK(kpnp_ackwin_ack_due(win).v == kpnp_time_never().v);
	TEST_CHECK(kpnp_ackwin_wake(win).v == kpnp_time_never().v);
	rec(4, true, 6000u);
	TEST_CHECK(kpnp_ackwin_ack_due(win).v == 6000u + 25000u);
	close_win();
}

static void ack_own_delay_from_hello_sent(void)
{
	/* 5.3, REQ-ACK-005: the own ack_delay is 25 ms until the side has sent its HELLO (first sent the datagram that
	   carries its last byte, when delivery switches it); then the one it declared */
	open_win(4u);
	rec(1, true, 1000u);
	TEST_CHECK(kpnp_ackwin_ack_due(win).v == 26000u);
	kpnp_ackwin_own_ack_delay(win, DUR(60000u));
	TEST_CHECK(kpnp_ackwin_ack_due(win).v == 61000u);
	kpnp_ackwin_own_ack_delay(win, DUR(0u));
	TEST_CHECK(kpnp_ackwin_ack_due(win).v == 1000u);
	kpnp_ackwin_own_ack_delay(win, DUR(UINT64_MAX));
	TEST_CHECK(kpnp_ackwin_ack_due(win).v == kpnp_time_never().v); /* saturates */
	close_win();
}

static void ack_owed_by_count(void)
{
	/* 5.3, REQ-ACK-005: also due at the arrival of the sixteenth datagram received after the one that asked,
	   whatever it holds; the fifteenth does not make it due, and a discarded datagram is not counted */
	uint16_t s;

	open_win(4u);
	rec(0, true, 1000u);
	for (s = 1; s <= 15u; s++) {
		rec(s, false, 1000u + s);
	}
	TEST_CHECK(kpnp_ackwin_ack_due(win).v == 1000u + 25000u);
	rec(15, false, 1500u); /* a duplicate: discarded, not counted */
	TEST_CHECK(kpnp_ackwin_ack_due(win).v == 1000u + 25000u);
	rec(16, false, 1700u);
	TEST_CHECK(kpnp_ackwin_ack_due(win).v == 1700u);
	TEST_CHECK(kpnp_ackwin_wake(win).v == 1700u);
	rec(17, true, 1800u);
	TEST_CHECK(kpnp_ackwin_ack_due(win).v == 1700u);
	close_win();
}

static void ack_count_restarts_after_an_ack(void)
{
	/* REQ-ACK-005: the count belongs to the datagram that asked; an acknowledgement sent clears it */
	kpnp_header h;
	uint16_t s;

	open_win(4u);
	rec(0, true, 100u);
	for (s = 1; s <= 10u; s++) {
		rec(s, false, 100u + s);
	}
	memset(&h, 0, sizeof h);
	kpnp_ackwin_ack_fields(win, AT(200u), &h);
	rec(11, true, 300u);
	for (s = 12; s <= 26u; s++) { /* 15 after it */
		rec(s, false, 300u + s);
	}
	TEST_CHECK(kpnp_ackwin_ack_due(win).v == 300u + 25000u);
	rec(27, false, 400u);
	TEST_CHECK(kpnp_ackwin_ack_due(win).v == 400u);
	close_win();
}

static void rx_reorder_counted(void)
{
	/* 5.3: the greatest distance below the highest of a sequence received */
	open_win(4u);
	rec(10, false, 1u);
	TEST_CHECK(counts()->reorder_max == 0u);
	rec(5, false, 2u);
	TEST_CHECK(counts()->reorder_max == 5u);
	rec(9, false, 3u);
	TEST_CHECK(counts()->reorder_max == 5u);
	rec(2, false, 4u);
	TEST_CHECK(counts()->reorder_max == 8u);
	rec(3, false, 5u);
	rec(65535, false, 6u); /* 11 below the highest, over the wrap */
	TEST_CHECK(counts()->reorder_max == 11u);
	close_win();
}

/* ---- the send side: numbering and the history ---- */

static void sent_arguments(void)
{
	/* a number out of order, too many ranges, a missing array and a time gone back change nothing */
	kpnp_ack_range r[KPNP_ACKWIN_RANGES + 1];
	size_t i;

	for (i = 0; i < COUNT_OF(r); i++) {
		r[i] = rng(i);
	}
	open_win(4u);
	TEST_CHECK(kpnp_ackwin_sent(win, kpnp_seq_of(1u), AT(10u), r, 1u, NO_PERIOD) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_ackwin_sent(win, kpnp_seq_of(0u), AT(10u), r, KPNP_ACKWIN_RANGES + 1u, NO_PERIOD) ==
		KPNP_E_INVALID);
	TEST_CHECK(kpnp_ackwin_sent(win, kpnp_seq_of(0u), AT(10u), NULL, 1u, NO_PERIOD) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_ackwin_sent(win, kpnp_seq_of(0u), AT(10u), r, KPNP_ACKWIN_RANGES, NO_PERIOD) == KPNP_OK);
	TEST_CHECK(kpnp_ackwin_sent(win, kpnp_seq_of(1u), AT(9u), r, 1u, NO_PERIOD) == KPNP_E_INVALID); /* back */
	TEST_CHECK(kpnp_ackwin_sent(win, kpnp_seq_of(1u), AT(10u), r, 1u, NO_PERIOD) == KPNP_OK);
	TEST_CHECK(kpnp_ackwin_sent(win, kpnp_seq_of(1u), AT(10u), r, 1u, NO_PERIOD) == KPNP_E_INVALID); /* used */
	close_win();
}

static void time_never_goes_back(void)
{
	kpnp_header h = ack_hdr(0u, 0u, 0u);

	open_win(4u);
	TEST_CHECK(send_rng(0u, 100u, NO_PERIOD) == KPNP_OK);
	TEST_CHECK(kpnp_ackwin_on_ack(win, &h, AT(99u), &report) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_ackwin_on_time(win, AT(99u), &report) == KPNP_E_INVALID);
	TEST_CHECK(counts()->rtt_samples == 0u);
	TEST_CHECK(kpnp_ackwin_on_ack(win, &h, AT(100u), &report) == KPNP_OK);
	TEST_CHECK(report.acked_n == 1u);
	close_win();
}

static void sent_history_full(void)
{
	/* 5.4 (the history size is the sender's policy): when full, a datagram with stream bytes is refused with
	   KPNP_E_LIMIT, one without is not, and nothing is consumed */
	open_win(3u);
	TEST_CHECK(send_rng(0u, 1u, NO_PERIOD) == KPNP_OK);
	TEST_CHECK(send_rng(1u, 2u, NO_PERIOD) == KPNP_OK);
	TEST_CHECK(send_plain(2u, 3u) == KPNP_OK); /* not tracked: takes no room */
	TEST_CHECK(send_rng(3u, 4u, NO_PERIOD) == KPNP_OK);
	TEST_CHECK(send_rng(4u, 5u, NO_PERIOD) == KPNP_E_LIMIT);
	TEST_CHECK(send_plain(4u, 5u) == KPNP_OK);
	TEST_CHECK(send_rng(5u, 6u, NO_PERIOD) == KPNP_E_LIMIT);
	ack_at(7u, 4u, 0x1u, 0u); /* names 4 and 3: seq 3 is acknowledged, 0 and 1 are lost by count (4 - 1 = 3) */
	TEST_CHECK(report.acked_n == 1u && report.acked[0].off.v == 300u);
	TEST_CHECK(report.lost_n == 2u);
	TEST_CHECK(send_rng(5u, 8u, NO_PERIOD) == KPNP_OK);
	close_win();
	open_win(0u);
	TEST_CHECK(send_rng(0u, 1u, NO_PERIOD) == KPNP_E_LIMIT);
	TEST_CHECK(send_plain(0u, 1u) == KPNP_OK);
	close_win();
}

static void sent_numbering_and_room(void)
{
	/* 5.1: the window hands out the numbers, from zero; history_full says beforehand what sent refuses */
	open_win(1u);
	TEST_CHECK(kpnp_ackwin_next_seq(win).v == 0u && !kpnp_ackwin_history_full(win));
	TEST_CHECK(send_plain(0u, 1u) == KPNP_OK);
	TEST_CHECK(kpnp_ackwin_next_seq(win).v == 1u && !kpnp_ackwin_history_full(win));
	TEST_CHECK(send_rng(1u, 2u, NO_PERIOD) == KPNP_OK);
	TEST_CHECK(kpnp_ackwin_next_seq(win).v == 2u && kpnp_ackwin_history_full(win));
	TEST_CHECK(send_rng(2u, 3u, NO_PERIOD) == KPNP_E_LIMIT);
	TEST_CHECK(kpnp_ackwin_next_seq(win).v == 2u); /* a refused datagram takes no number */
	ack_at(4u, 1u, 0u, 0u);
	TEST_CHECK(!kpnp_ackwin_history_full(win));
	close_win();
	TEST_CHECK(kpnp_ackwin_next_seq(NULL).v == 0u && kpnp_ackwin_history_full(NULL));
}

static void sent_gives_up_at_16384(void)
{
	/* 5.3, REQ-ACK-004: a side that has sent 16384 datagrams since the newest acknowledged treats the connection
	   as lost: the 16384th is sent, and nothing after it; until one is acknowledged the count is of every
	   datagram sent */
	uint64_t s;

	open_win(2u);
	for (s = 0; s < 16383u; s++) { /* 16383 datagrams */
		TEST_ASSERT(send_plain(s, s) == KPNP_OK);
	}
	TEST_CHECK(!kpnp_ackwin_lost(win));
	TEST_CHECK(send_plain(16383u, 16383u) == KPNP_OK); /* the 16384th */
	TEST_CHECK(kpnp_ackwin_lost(win));
	TEST_CHECK(send_plain(16384u, 16384u) == KPNP_E_CLOSED);
	TEST_CHECK(send_plain(16384u, 16384u) == KPNP_E_CLOSED); /* nothing changed */
	TEST_CHECK(kpnp_ackwin_next_seq(win).v == 16384u);
	ack_at(16400u, 0u, 0u, 0u); /* on_ack never closes; seq 0 is 16383 older than the last sent */
	TEST_CHECK(!kpnp_ackwin_lost(win));                      /* 16383 since seq 0 */
	TEST_CHECK(send_plain(16384u, 16401u) == KPNP_OK);       /* the 16384th since seq 0 */
	TEST_CHECK(kpnp_ackwin_lost(win));
	TEST_CHECK(send_plain(16385u, 16402u) == KPNP_E_CLOSED);
	ack_at(16403u, 0u, 0u, 0u); /* seq 0 again: 16384 older than the last sent, still usable */
	TEST_CHECK(counts()->acks_ignored == 0u);
	ack_at(16404u, 100u, 0u, 0u);
	TEST_CHECK(!kpnp_ackwin_lost(win));
	TEST_CHECK(send_plain(16385u, 16405u) == KPNP_OK);
	TEST_CHECK(!kpnp_ackwin_lost(win));
	TEST_CHECK(kpnp_ackwin_lost(NULL) == false);
	close_win();
}

static void on_ack_never_closes(void)
{
	/* REQ-ACK-004: the result of an acknowledgement is KPNP_OK however stale it is */
	kpnp_header h = ack_hdr(60000u, 0u, 0u);

	open_win(2u);
	TEST_CHECK(send_rng(0u, 1u, NO_PERIOD) == KPNP_OK);
	TEST_CHECK(kpnp_ackwin_on_ack(win, &h, AT(2u), &report) == KPNP_OK);
	h.flags = KPNP_HEADER_FIXED; /* no acknowledgement flag */
	TEST_CHECK(kpnp_ackwin_on_ack(win, &h, AT(3u), &report) == KPNP_OK);
	TEST_CHECK(report.acked_n == 0u && report.lost_n == 0u && !report.more);
	close_win();
}

/* ---- acknowledgements received ---- */

static void ack_reports_ranges(void)
{
	/* 5.3: a datagram is acknowledged by the "ack" or by a bit of "ack bits"; its ranges are reported once */
	kpnp_ack_range two[2];

	open_win(8u);
	two[0] = rng(0u);
	two[1] = rng(50u);
	TEST_CHECK(kpnp_ackwin_sent(win, kpnp_seq_of(0u), AT(1u), two, 2u, NO_PERIOD) == KPNP_OK);
	TEST_CHECK(send_plain(1u, 2u) == KPNP_OK);
	TEST_CHECK(send_rng(2u, 3u, NO_PERIOD) == KPNP_OK);
	ack_at(10u, 2u, 0x2u, 0u); /* 2, and 0 by bit 1; 1 not */
	TEST_CHECK(report.acked_n == 3u && !report.more && report.lost_n == 0u);
	TEST_CHECK(report.acked[0].off.v == 0u && report.acked[1].off.v == 5000u && report.acked[2].off.v == 200u);
	ack_at(11u, 2u, 0x2u, 0u); /* again: nothing new */
	TEST_CHECK(report.acked_n == 0u);
	TEST_CHECK(kpnp_ackwin_wake(win).v == kpnp_time_never().v);
	close_win();
}

static void ack_bits_reach_32_back(void)
{
	/* 5.3: bit 31 of "ack bits" names the datagram ack - 32; bit 30 names ack - 31, not it */
	uint64_t s;

	open_win(4u);
	TEST_CHECK(send_rng(0u, 0u, NO_PERIOD) == KPNP_OK);
	for (s = 1; s <= 32u; s++) {
		TEST_ASSERT(send_plain(s, s) == KPNP_OK);
	}
	ack_at(100u, 32u, UINT32_C(1) << 31, 0u);
	TEST_CHECK(report.acked_n == 1u && report.acked[0].off.v == 0u && report.lost_n == 0u);
	close_win();

	open_win(4u);
	TEST_CHECK(send_rng(0u, 0u, NO_PERIOD) == KPNP_OK);
	for (s = 1; s <= 32u; s++) {
		TEST_ASSERT(send_plain(s, s) == KPNP_OK);
	}
	ack_at(100u, 32u, UINT32_C(1) << 30, 0u);
	TEST_CHECK(report.acked_n == 0u && report.lost_n == 1u); /* 32 higher was acknowledged: lost by count */
	close_win();
}

static void ack_ignored_cases(void)
{
	/* 5.3, REQ-ACK-003: an acknowledgement of a sequence not sent, or one more than 16384 older than the last
	   sent, is ignored and counted; the one 16384 older is used */
	kpnp_header h = ack_hdr(0u, 0u, 0u);
	uint64_t s;

	open_win(4u);
	TEST_CHECK(kpnp_ackwin_on_ack(win, &h, AT(0u), &report) == KPNP_OK); /* nothing sent yet */
	TEST_CHECK(counts()->acks_ignored == 1u);
	TEST_CHECK(send_rng(0u, 1u, NO_PERIOD) == KPNP_OK);
	TEST_CHECK(send_plain(1u, 1u) == KPNP_OK);
	ack_at(2u, 2u, 0u, 0u); /* not sent */
	TEST_CHECK(counts()->acks_ignored == 2u);
	TEST_CHECK(report.acked_n == 0u && report.lost_n == 0u);
	ack_at(2u, 40000u, 0xFFFFu, 0u); /* far newer on the wire, i.e. older than any */
	TEST_CHECK(counts()->acks_ignored == 3u);
	ack_at(3u, 1u, 0u, 0u);
	TEST_CHECK(counts()->acks_ignored == 3u && counts()->rtt_samples == 1u);
	close_win();

	open_win(4u);
	for (s = 0; s <= 20000u; s++) {
		TEST_ASSERT(send_plain(s, s) == KPNP_OK);
		if (s % 1000u == 0u) {
			ack_at(s, (uint32_t)(s & 0xFFFFu), 0u, 0u);
		}
	}
	TEST_CHECK(counts()->acks_ignored == 0u);
	ack_at(20001u, (20000u - 16385u) & 0xFFFFu, 0u, 0u);
	TEST_CHECK(counts()->acks_ignored == 1u);
	ack_at(20002u, (20000u - 16384u) & 0xFFFFu, 0u, 0u);
	TEST_CHECK(counts()->acks_ignored == 1u);
	close_win();
}

static void ack_bits_under_an_unsent_ack(void)
{
	/* 5.3, REQ-ACK-003: each sequence the fields name is judged on its own. An "ack" of a sequence not sent is
	   ignored and counted, and gives no sample and no ack delay; a bit of "ack bits" that names a sequence that
	   was sent still acknowledges it; a bit that names one not sent is ignored */
	open_win(4u);
	TEST_CHECK(send_rng(0u, 0u, NO_PERIOD) == KPNP_OK);
	ack_at(1000u, 20u, UINT32_C(1) << 19, 7u); /* bit 19 names 20 - 1 - 19 = 0 */
	TEST_CHECK(report.acked_n == 1u && report.acked[0].off.v == 0u && report.lost_n == 0u);
	TEST_CHECK(counts()->acks_ignored == 1u && counts()->rtt_samples == 0u);
	TEST_CHECK(counts()->peer_ack_delay_max.v == 0u);
	TEST_CHECK(kpnp_time_eq(kpnp_ackwin_wake(win), kpnp_time_never())); /* no loss timer is left */
	close_win();

	open_win(4u);
	TEST_CHECK(send_rng(0u, 0u, NO_PERIOD) == KPNP_OK);
	TEST_CHECK(send_plain(1u, 0u) == KPNP_OK);
	ack_at(10u, 3u, 0x7u, 0u); /* 2 (not sent) ignored; 1 and 0 acknowledged */
	TEST_CHECK(report.acked_n == 1u && report.acked[0].off.v == 0u);
	TEST_CHECK(counts()->acks_ignored == 1u && counts()->rtt_samples == 0u);
	ack_at(20u, 40u, UINT32_MAX, 0u); /* bits name 39 down to 7: none was sent */
	TEST_CHECK(report.acked_n == 0u && report.lost_n == 0u && counts()->acks_ignored == 2u);
	close_win();
}

static void ack_bits_under_an_unsent_ack_count_rule(void)
{
	/* 5.4, REQ-LOSS-001, REQ-ACK-003: the newest sequence a bit acknowledges under an unsent "ack" is the newest
	   acknowledged, for the three-higher rule */
	uint64_t s;

	open_win(4u);
	TEST_CHECK(send_rng(0u, 0u, NO_PERIOD) == KPNP_OK);
	TEST_CHECK(send_rng(1u, 0u, NO_PERIOD) == KPNP_OK);
	for (s = 2u; s <= 4u; s++) {
		TEST_ASSERT(send_plain(s, 0u) == KPNP_OK);
	}
	ack_at(10u, 6u, UINT32_C(1) << 1, 0u); /* bit 1 names 4: 0 and 1 are at least three below it */
	TEST_CHECK(report.acked_n == 0u && report.lost_n == 2u && counts()->lost_by_count == 2u);
	close_win();
}

static void ack_bits_under_an_unsent_ack_across_the_wrap(void)
{
	/* 5.3, REQ-ACK-003: an "ack" of 1 after 65535 was sent is 65537 (not sent); its bit 1 names 65535 */
	uint64_t s;

	open_win(4u);
	for (s = 0; s < 65535u; s++) {
		TEST_ASSERT(send_plain(s, s) == KPNP_OK);
		if (s % 1000u == 0u) {
			ack_at(s, (uint32_t)(s & 0xFFFFu), 0u, 0u);
		}
	}
	TEST_CHECK(send_rng(65535u, 65535u, NO_PERIOD) == KPNP_OK);
	ack_at(70000u, 1u, UINT32_C(1) << 1, 0u);
	TEST_CHECK(report.acked_n == 1u && report.acked[0].off.v == 65535u * 100u);
	TEST_CHECK(counts()->acks_ignored == 1u);
	close_win();
}

static void ack_report_flags(void)
{
	/* 5.3, REQ-ACK-003: the report says when the "ack" field was refused, and when a usable one named a datagram
	   for the first time without a sample of the round trip */
	uint64_t s;

	open_win(4u);
	ack_at(1u, 0u, 0u, 0u); /* nothing sent yet: refused */
	TEST_CHECK(report.ack_ignored && !report.rtt_no_sample);
	for (s = 0; s < 70u; s++) {
		TEST_ASSERT(send_plain(s, 1000u * (s + 1u)) == KPNP_OK);
	}
	ack_at(70000u, 80u, 0u, 0u); /* 80 was not sent: refused */
	TEST_CHECK(report.ack_ignored && !report.rtt_no_sample);
	ack_at(70000u, 69u, 0u, 255u); /* first naming, "ack delay" 255: no sample */
	TEST_CHECK(!report.ack_ignored && report.rtt_no_sample);
	ack_at(70001u, 69u, 0u, 0u); /* named before: no sample, and nothing to say */
	TEST_CHECK(!report.ack_ignored && !report.rtt_no_sample && counts()->rtt_samples == 0u);
	ack_at(70002u, 68u, 0u, 0u); /* first naming, a sample of 1002 */
	TEST_CHECK(!report.rtt_no_sample && counts()->rtt_samples == 1u);
	ack_at(70003u, 67u, 0u, 3u); /* "ack delay" 3 ms, longer than the 2003 since sending */
	TEST_CHECK(report.rtt_no_sample && counts()->rtt_samples == 1u);
	ack_at(70004u, 2u, 0u, 0u); /* older than the ring, older than the newest usable "ack" (69) */
	TEST_CHECK(!report.ack_ignored && !report.rtt_no_sample);
	close_win();

	open_win(4u);
	for (s = 0; s < 70u; s++) {
		TEST_ASSERT(send_plain(s, s) == KPNP_OK);
	}
	ack_at(100u, 2u, 0u, 0u); /* older than the ring, the first usable "ack": no sample */
	TEST_CHECK(!report.ack_ignored && report.rtt_no_sample);
	ack_at(101u, 2u, 0u, 0u);
	TEST_CHECK(!report.rtt_no_sample);
	close_win();
}

static void loss_by_count(void)
{
	/* 5.4, REQ-LOSS-001 first rule: lost when a datagram at least three higher is acknowledged, counting every
	   datagram sent and not only those with stream bytes */
	open_win(8u);
	TEST_CHECK(send_rng(0u, 1u, NO_PERIOD) == KPNP_OK);
	TEST_CHECK(send_rng(1u, 2u, NO_PERIOD) == KPNP_OK);
	TEST_CHECK(send_plain(2u, 3u) == KPNP_OK);
	TEST_CHECK(send_plain(3u, 4u) == KPNP_OK);
	ack_at(10u, 2u, 0u, 0u); /* two higher than 0: not lost */
	TEST_CHECK(report.lost_n == 0u && report.acked_n == 0u);
	ack_at(11u, 3u, 0u, 0u); /* three higher than 0 (a datagram without stream bytes counts): lost; 1 is not */
	TEST_CHECK(report.lost_n == 1u && report.lost[0].range.off.v == 0u && report.lost[0].backoff.v == 0u);
	TEST_CHECK(report.acked_n == 0u);
	TEST_CHECK(counts()->lost_by_count == 1u && counts()->lost_by_time == 0u);
	ack_at(12u, 3u, 0u, 0u);
	TEST_CHECK(report.lost_n == 0u); /* lost once only */
	close_win();
}

static void loss_by_count_with_acks(void)
{
	/* an "ack" and its bits: the datagrams they name are acknowledged, not lost */
	open_win(8u);
	TEST_CHECK(send_rng(0u, 1u, NO_PERIOD) == KPNP_OK);
	TEST_CHECK(send_rng(1u, 2u, NO_PERIOD) == KPNP_OK);
	TEST_CHECK(send_rng(2u, 3u, NO_PERIOD) == KPNP_OK);
	TEST_CHECK(send_rng(3u, 4u, NO_PERIOD) == KPNP_OK);
	ack_at(5u, 3u, 0x3u, 0u); /* 3, 2 and 1 acknowledged; 0 lost */
	TEST_CHECK(report.acked_n == 3u && report.acked[0].off.v == 100u && report.acked[2].off.v == 300u);
	TEST_CHECK(report.lost_n == 1u && report.lost[0].range.off.v == 0u);
	close_win();
}

static void loss_by_time(void)
{
	/* 5.4, REQ-LOSS-001 second rule, REQ-LOSS-002: lost when P has passed; P with the default round trip is
	   306250 (about 300 ms); lost at P and not at P - 1 */
	open_win(4u);
	TEST_CHECK(send_rng(0u, 1000u, NO_PERIOD) == KPNP_OK);
	TEST_CHECK(kpnp_ackwin_wake(win).v == 1000u + P_DEFAULT);
	time_at(1000u + P_DEFAULT - 1u);
	TEST_CHECK(report.lost_n == 0u && counts()->lost_by_time == 0u);
	time_at(1000u + P_DEFAULT);
	TEST_CHECK(report.lost_n == 1u && report.lost[0].range.off.v == 0u);
	TEST_CHECK(report.lost[0].backoff.v == 2u * P_DEFAULT);
	TEST_CHECK(counts()->lost_by_time == 1u && counts()->lost_by_count == 0u);
	time_at(1000u + P_DEFAULT + 1u);
	TEST_CHECK(report.lost_n == 0u);
	TEST_CHECK(kpnp_ackwin_wake(win).v == kpnp_time_never().v);
	close_win();
}

static void loss_backoff_doubles_to_two_seconds(void)
{
	/* 5.4: the period for the resend is twice the one that ran out, up to two seconds: 612500, 1225000, 2000000 */
	static const uint64_t periods[] = {612500u, 1225000u, 2000000u, 2000000u};
	uint64_t t = 0;
	uint64_t seq;
	kpnp_dur_us p = NO_PERIOD;

	open_win(4u);
	for (seq = 0; seq < COUNT_OF(periods); seq++) {
		TEST_ASSERT(send_rng(seq, t, p) == KPNP_OK);
		t += seq == 0u ? P_DEFAULT : p.v;
		time_at(t - 1u);
		TEST_CHECK_(report.lost_n == 0u, "seq %u early", (unsigned)seq);
		time_at(t);
		TEST_CHECK_(report.lost_n == 1u && report.lost[0].backoff.v == periods[seq], "seq %u: %llu",
			(unsigned)seq, (unsigned long long)report.lost[0].backoff.v);
		p = report.lost[0].backoff;
	}
	close_win();
}

static void loss_backoff_floor_is_p(void)
{
	/* 5.4, REQ-LOSS-001: the period after a doubling is the smaller of twice the one that ran out and two seconds,
	   and never shorter than P as it then stands */
	open_win(4u);
	kpnp_ackwin_peer_ack_delay(win, DUR(3000000u));
	TEST_CHECK(send_rng(0u, 0u, NO_PERIOD) == KPNP_OK); /* P = 250000 + 31250 + 3000000 */
	time_at(3281250u);
	TEST_CHECK(report.lost_n == 1u && report.lost[0].backoff.v == 3281250u);
	close_win();

	open_win(4u);
	TEST_CHECK(send_rng(0u, 0u, NO_PERIOD) == KPNP_OK);
	kpnp_ackwin_peer_ack_delay(win, DUR(1000000u)); /* P is now 1281250, the datagram's period is 306250 */
	time_at(P_DEFAULT);
	TEST_CHECK(report.lost_n == 1u && report.lost[0].backoff.v == 1281250u); /* not 612500 */
	close_win();
}

static void loss_backoff_ends_with_the_ack(void)
{
	/* 5.4: the doubling ends for those bytes when they are acknowledged: no loss follows */
	open_win(4u);
	TEST_CHECK(send_rng(0u, 0u, NO_PERIOD) == KPNP_OK);
	time_at(P_DEFAULT);
	TEST_CHECK(send_rng(1u, P_DEFAULT, report.lost[0].backoff) == KPNP_OK);
	TEST_CHECK(kpnp_ackwin_wake(win).v == P_DEFAULT + 2u * P_DEFAULT);
	ack_at(P_DEFAULT + 1u, 1u, 0u, 0u);
	TEST_CHECK(report.acked_n == 1u && report.acked[0].off.v == 100u);
	time_at(10u * P_DEFAULT);
	TEST_CHECK(report.lost_n == 0u);
	TEST_CHECK(kpnp_ackwin_wake(win).v == kpnp_time_never().v);
	close_win();
}

/* Sends datagram seq at t carrying again the range of datagram 0 (offset 0), with the period given. */
static kpnp_result resend_first(uint64_t seq, uint64_t t, kpnp_dur_us period)
{
	kpnp_ack_range r = rng(0u);

	return kpnp_ackwin_sent(win, kpnp_seq_of(seq), AT(t), &r, 1u, period);
}

static void loss_backoff_survives_a_loss_by_count(void)
{
	/* 5.4: the doubling ends for the bytes only when they are acknowledged; a loss by the first rule between two
	   losses by time does not reset it. Lost by time at P (306250), resent with 612500, lost by count, resent
	   with 612500 again (not P of the moment, 25052 after the sample of 47), and lost by time 612500 later,
	   to be resent with 1225000 */
	open_win(8u);
	TEST_CHECK(send_rng(0u, 0u, NO_PERIOD) == KPNP_OK);
	time_at(P_DEFAULT);
	TEST_CHECK(report.lost_n == 1u && report.lost[0].backoff.v == 2u * P_DEFAULT);
	TEST_CHECK(resend_first(1u, P_DEFAULT, report.lost[0].backoff) == KPNP_OK);
	TEST_CHECK(send_plain(2u, 306251u) == KPNP_OK);
	TEST_CHECK(send_plain(3u, 306252u) == KPNP_OK);
	TEST_CHECK(send_plain(4u, 306253u) == KPNP_OK);
	ack_at(306300u, 4u, 0u, 0u); /* a sample of 47: P is now 47 + 5 + 25000 = 25052 */
	TEST_CHECK(kpnp_ackwin_rtt(win).v == 47u);
	TEST_CHECK(report.lost_n == 1u && report.lost[0].range.off.v == 0u);
	TEST_CHECK(report.lost[0].backoff.v == 2u * P_DEFAULT);
	TEST_CHECK(counts()->lost_by_count == 1u && counts()->lost_by_time == 1u);
	TEST_CHECK(resend_first(5u, 306300u, report.lost[0].backoff) == KPNP_OK);
	TEST_CHECK(kpnp_ackwin_wake(win).v == 918800u); /* 306300 + 612500 */
	time_at(918799u);
	TEST_CHECK(report.lost_n == 0u);
	time_at(918800u);
	TEST_CHECK(report.lost_n == 1u && report.lost[0].range.off.v == 0u);
	TEST_CHECK(report.lost[0].backoff.v == 4u * P_DEFAULT);
	TEST_CHECK(counts()->lost_by_count == 1u && counts()->lost_by_time == 2u);
	close_win();
}

static void loss_by_count_backoff_floor_is_p(void)
{
	/* 5.4: the back-off a loss by count passes on is never shorter than P as it then stands */
	open_win(8u);
	TEST_CHECK(send_rng(0u, 0u, DUR(900000u)) == KPNP_OK);
	TEST_CHECK(send_plain(1u, 1u) == KPNP_OK);
	TEST_CHECK(send_plain(2u, 2u) == KPNP_OK);
	TEST_CHECK(send_plain(3u, 3u) == KPNP_OK);
	kpnp_ackwin_peer_ack_delay(win, DUR(3000000u)); /* P = 250000 + 31250 + 3000000 before any sample */
	ack_at(10u, 3u, 0u, 255u);                      /* no sample: "ack delay" 255 */
	TEST_CHECK(report.lost_n == 1u && report.lost[0].backoff.v == 3281250u);
	close_win();
}

static void loss_backoff_period_as_given(void)
{
	/* 5.4, REQ-LOSS-001: a datagram that carries again the bytes of several lost datagrams takes the longest of
	   their periods; the caller picks it, and the period passed to sent is used as given */
	open_win(4u);
	TEST_CHECK(send_rng(0u, 0u, DUR(900000u)) == KPNP_OK);
	TEST_CHECK(kpnp_ackwin_wake(win).v == 900000u);
	time_at(900000u);
	TEST_CHECK(report.lost_n == 1u && report.lost[0].backoff.v == 1800000u);
	close_win();
}

static void policy_period_fixed_at_send(void)
{
	/* 5.4 leaves it to the sender whether P is worked out once or follows the round trip: here it is worked out
	   when the datagram is sent; a later change of the round trip does not move it, and a period given to sent is
	   used as it is */
	open_win(8u);
	TEST_CHECK(send_rng(0u, 0u, NO_PERIOD) == KPNP_OK);
	TEST_CHECK(send_plain(1u, 0u) == KPNP_OK);
	ack_at(200000u, 1u, 0u, 0u); /* a sample of 200000: P is now 200000 + 25000 + 25000 = 250000 */
	TEST_CHECK(kpnp_ackwin_rtt(win).v == 200000u);
	TEST_CHECK(kpnp_ackwin_wake(win).v == P_DEFAULT); /* still the P of the moment of sending */
	TEST_CHECK(send_rng(2u, 200000u, DUR(150000u)) == KPNP_OK);
	TEST_CHECK(send_rng(3u, 200000u, NO_PERIOD) == KPNP_OK);
	time_at(P_DEFAULT);
	TEST_CHECK(report.lost_n == 1u && report.lost[0].range.off.v == 0u);
	TEST_CHECK(kpnp_ackwin_wake(win).v == 350000u);
	time_at(350000u);
	TEST_CHECK(report.lost_n == 1u && report.lost[0].range.off.v == 200u);
	TEST_CHECK(kpnp_ackwin_wake(win).v == 450000u); /* seq 3: sent at 200000 with P = 250000 */
	close_win();
}

static void sweep_reports_in_pieces(void)
{
	/* more: a call reports at most KPNP_ACKWIN_REPORT ranges; the rest comes on the next call, once each, in
	   the order sent */
	enum { SENT = 40 };
	kpnp_ack_range four[4];
	uint64_t seen[SENT * 4];
	size_t total = 0;
	size_t calls = 0;
	size_t i;
	uint64_t s;

	open_win(SENT);
	for (s = 0; s < SENT; s++) {
		for (i = 0; i < 4u; i++) {
			four[i] = rng(s * 4u + i);
		}
		TEST_ASSERT(kpnp_ackwin_sent(win, kpnp_seq_of(s), AT(s), four, 4u, DUR(1000u)) == KPNP_OK);
	}
	do {
		time_at(100000u);
		for (i = 0; i < report.lost_n; i++) {
			seen[total++] = report.lost[i].range.off.v / 100u;
		}
		calls++;
	} while (report.more && calls < 20u);
	TEST_CHECK(total == SENT * 4u && calls == 5u);
	for (i = 0; i < total && i < SENT * 4u; i++) {
		TEST_CHECK_(seen[i] == i, "range %u comes %llu", (unsigned)i, (unsigned long long)seen[i]);
	}
	TEST_CHECK(counts()->lost_by_time == SENT);
	close_win();
}

static void sweep_keeps_sending_order(void)
{
	/* more: once a datagram's ranges do not fit, a later datagram with fewer ranges waits for the next call */
	kpnp_ack_range four[4];
	uint64_t s;
	size_t i;

	open_win(16u);
	for (i = 0; i < 4u; i++) {
		four[i] = rng(i);
	}
	for (s = 0; s < 7u; s++) { /* 28 ranges */
		TEST_ASSERT(kpnp_ackwin_sent(win, kpnp_seq_of(s), AT(s), four, 4u, DUR(1000u)) == KPNP_OK);
	}
	TEST_ASSERT(kpnp_ackwin_sent(win, kpnp_seq_of(7u), AT(7u), four, 3u, DUR(1000u)) == KPNP_OK); /* 31 */
	TEST_ASSERT(kpnp_ackwin_sent(win, kpnp_seq_of(8u), AT(8u), four, 4u, DUR(1000u)) == KPNP_OK); /* 35: no */
	TEST_ASSERT(send_rng(9u, 9u, DUR(1000u)) == KPNP_OK); /* one range: would fit, but comes later */
	time_at(100000u);
	TEST_CHECK(report.lost_n == 31u && report.more);
	time_at(100000u);
	TEST_CHECK(report.lost_n == 5u && !report.more);
	TEST_CHECK(report.lost[4].range.off.v == 900u);
	TEST_CHECK(counts()->lost_by_time == 10u);
	close_win();
}

static void counts_each_by_its_event(void)
{
	/* each counter moves only by its own event */
	const kpnp_ackwin_counts *c;

	open_win(8u);
	c = counts();
	rec(10, false, 1u);
	rec(10, false, 2u);
	TEST_CHECK(c->discarded_duplicate == 1u && c->discarded_too_old == 0u && c->acks_ignored == 0u);
	rec(100, false, 3u);
	rec(10, false, 4u);
	TEST_CHECK(c->discarded_duplicate == 1u && c->discarded_too_old == 1u);
	ack_at(5u, 7u, 0u, 0u);
	TEST_CHECK(c->acks_ignored == 1u && c->lost_by_count == 0u && c->rtt_samples == 0u);
	TEST_CHECK(send_rng(0u, 6u, NO_PERIOD) == KPNP_OK);
	time_at(6u + P_DEFAULT);
	TEST_CHECK(c->lost_by_time == 1u && c->lost_by_count == 0u && c->rtt_samples == 0u);
	TEST_CHECK(c->peer_ack_delay_max.v == 0u && c->reorder_max == 0u);
	close_win();
}

/* ---- the round trip ---- */

/* Sends datagram seq at t and has it acknowledged at t + rtt + delay_ms * 1000. Returns the time after. */
static uint64_t exchange(uint64_t seq, uint64_t t, uint64_t rtt, uint32_t delay_ms)
{
	uint64_t back = t + rtt + (uint64_t)delay_ms * 1000u;

	TEST_ASSERT(send_plain(seq, t) == KPNP_OK);
	ack_at(back, (uint32_t)(seq & 0xFFFFu), 0u, delay_ms);
	return back;
}

static void rtt_before_any_sample(void)
{
	open_win(4u);
	TEST_CHECK(kpnp_ackwin_rtt(win).v == 250000u);
	TEST_CHECK(counts()->rtt_samples == 0u);
	close_win();
}

static void rtt_first_sample(void)
{
	/* 5.3: the time since the datagram was sent, less the "ack delay"; the first sample is the smoothed value */
	open_win(4u);
	TEST_CHECK(send_rng(0u, 1000u, NO_PERIOD) == KPNP_OK);
	ack_at(1000u + 120000u, 0u, 0u, 20u);
	TEST_CHECK(counts()->rtt_samples == 1u);
	TEST_CHECK(counts()->rtt_latest.v == 100000u && counts()->rtt_min.v == 100000u);
	TEST_CHECK(counts()->rtt_max.v == 100000u && counts()->rtt_sum.v == 100000u);
	TEST_CHECK(counts()->peer_ack_delay_max.v == 20000u);
	TEST_CHECK(kpnp_ackwin_rtt(win).v == 100000u);
	close_win();
}

static void rtt_smoothing_table(void)
{
	/* 5.4: smoothed = first sample; then one eighth of the way to each sample, the step rounded down (toward the
	   old value). By hand from the integer form of 3.6: the round trip used is max(latest, smoothed). */
	static const struct {
		uint64_t sample;
		uint64_t smoothed;
		uint64_t used;
	} t[] = {
		{100000u, 100000u, 100000u}, /* first */
		{180000u, 110000u, 180000u}, /* + 80000 / 8 */
		{20000u, 98750u, 98750u},    /* - 90000 / 8 = 11250 */
		{20000u, 88907u, 88907u},    /* - 78750 / 8 = 9843 */
		{400000u, 127793u, 400000u}, /* + 311093 / 8 = 38886 */
		{400000u, 161818u, 400000u}, /* + 272207 / 8 = 34025 */
		{1000u, 141716u, 141716u},   /* - 160818 / 8 = 20102 */
		{50000u, 130252u, 130252u},  /* - 91716 / 8 = 11464 */
		{130252u, 130252u, 130252u}, /* equal */
		{130260u, 130253u, 130260u}, /* + 8 / 8 */
	};
	size_t i;
	uint64_t now = 0u;
	uint64_t sum = 0u;

	open_win(4u);
	for (i = 0; i < COUNT_OF(t); i++) {
		now = exchange(2u * i, now + 10u, t[i].sample, 0u);
		sum += t[i].sample;
		TEST_CHECK_(kpnp_ackwin_rtt(win).v == t[i].used, "sample %u: %llu", (unsigned)i,
			(unsigned long long)kpnp_ackwin_rtt(win).v);
		TEST_CHECK_(counts()->rtt_latest.v == t[i].sample, "latest %u", (unsigned)i);
		TEST_CHECK_(counts()->rtt_smoothed.v == t[i].smoothed, "smoothed %u: %llu", (unsigned)i,
			(unsigned long long)counts()->rtt_smoothed.v);
		/* a period fixed at send shows the smoothed value: P = used + used / 8 + 25000 */
		TEST_ASSERT(send_rng(2u * i + 1u, now, NO_PERIOD) == KPNP_OK);
		TEST_CHECK_(kpnp_ackwin_wake(win).v == now + t[i].used + t[i].used / 8u + 25000u, "period %u",
			(unsigned)i);
		time_at(now + 1000000u);
		now += 1000000u;
		TEST_ASSERT(report.lost_n == 1u);
		TEST_CHECK(t[i].used == (t[i].sample > t[i].smoothed ? t[i].sample : t[i].smoothed));
	}
	TEST_CHECK(counts()->rtt_samples == 10u && counts()->rtt_sum.v == sum);
	TEST_CHECK(counts()->rtt_min.v == 1000u && counts()->rtt_max.v == 400000u);
	close_win();
}

static void rtt_no_sample_at_255(void)
{
	/* 5.3: an "ack delay" of 255 gives no sample; 254 does */
	open_win(4u);
	exchange(0u, 0u, 400000u, 255u);
	TEST_CHECK(counts()->rtt_samples == 0u);
	TEST_CHECK(counts()->peer_ack_delay_max.v == 255000u);
	TEST_CHECK(kpnp_ackwin_rtt(win).v == 250000u);
	exchange(1u, 1000000u, 400000u, 254u);
	TEST_CHECK(counts()->rtt_samples == 1u && counts()->rtt_latest.v == 400000u);
	close_win();
}

static void rtt_only_by_the_ack_field(void)
{
	/* 5.3: a datagram acknowledged only by a bit gives no sample; a later "ack" naming it does, once */
	open_win(8u);
	TEST_CHECK(send_plain(0u, 0u) == KPNP_OK);
	TEST_CHECK(send_plain(1u, 0u) == KPNP_OK);
	ack_at(100000u, 1u, 0x1u, 0u); /* 1 by the field, 0 by a bit */
	TEST_CHECK(counts()->rtt_samples == 1u);
	ack_at(150000u, 1u, 0x1u, 0u); /* the same again: no second sample */
	TEST_CHECK(counts()->rtt_samples == 1u);
	ack_at(200000u, 0u, 0u, 0u); /* now the field names 0 for the first time */
	TEST_CHECK(counts()->rtt_samples == 2u && counts()->rtt_latest.v == 200000u);
	ack_at(250000u, 0u, 0u, 0u);
	TEST_CHECK(counts()->rtt_samples == 2u);
	close_win();
}

static void rtt_no_sample_delay_over_time(void)
{
	/* 5.3 (the round trip of REQ-LOSS-001): no sample when the "ack delay" is longer than the time since the
	   datagram was sent; equal is a sample of zero */
	open_win(4u);
	TEST_CHECK(send_plain(0u, 0u) == KPNP_OK);
	ack_at(19999u, 0u, 0u, 20u);
	TEST_CHECK(counts()->rtt_samples == 0u && kpnp_ackwin_rtt(win).v == 250000u);
	TEST_CHECK(send_plain(1u, 20000u) == KPNP_OK);
	ack_at(40000u, 1u, 0u, 20u);
	TEST_CHECK(counts()->rtt_samples == 1u && counts()->rtt_latest.v == 0u && kpnp_ackwin_rtt(win).v == 0u);
	close_win();
}

static void rtt_sample_without_stream_bytes(void)
{
	/* 5.3: "a datagram it sent": any datagram gives a sample, with or without stream bytes */
	open_win(4u);
	exchange(0u, 0u, 70000u, 0u);
	TEST_CHECK(counts()->rtt_samples == 1u && kpnp_ackwin_rtt(win).v == 70000u);
	close_win();
}

static void rtt_ring_of_send_times(void)
{
	/* 3.6: a datagram older than the last 64 sent gives no sample, and is not ignored for that */
	uint64_t s;

	open_win(4u);
	for (s = 0; s < 70u; s++) {
		TEST_ASSERT(send_plain(s, s * 10u) == KPNP_OK);
	}
	ack_at(1000u, 5u, 0u, 0u); /* 64 older than the last (69) */
	TEST_CHECK(counts()->rtt_samples == 0u && counts()->acks_ignored == 0u);
	ack_at(1001u, 6u, 0u, 0u); /* 63 older */
	TEST_CHECK(counts()->rtt_samples == 1u && counts()->rtt_latest.v == 1001u - 60u);
	close_win();
}

/* ---- the sequence wraps ---- */

static void wrap_of_the_sequence(void)
{
	/* every rule over a wrap of the 16-bit sequence: numbers 65536 and over, acknowledged by their low 16 bits;
	   the three-higher rule, the period and the sample all across it */
	uint64_t s;
	uint64_t t = 0u;

	open_win(8u);
	for (s = 0; s < 65534u; s++) {
		t += 10u;
		TEST_ASSERT(send_plain(s, t) == KPNP_OK);
		ack_at(t + 5u, (uint32_t)(s & 0xFFFFu), 0u, 0u);
	}
	TEST_CHECK(counts()->acks_ignored == 0u && counts()->rtt_samples == 65534u);
	t += 10u;
	TEST_CHECK(send_rng(65534u, t, NO_PERIOD) == KPNP_OK);
	TEST_CHECK(send_plain(65535u, t) == KPNP_OK);
	TEST_CHECK(send_plain(65536u, t) == KPNP_OK);
	TEST_CHECK(send_rng(65537u, t, NO_PERIOD) == KPNP_OK);
	ack_at(t + 100u, 0u, 0u, 0u); /* 65536 on the wire as 0: two higher than 65534 */
	TEST_CHECK(report.lost_n == 0u && report.acked_n == 0u);
	ack_at(t + 101u, 1u, 0x1u, 0u); /* 65537, and 65536 by the bit */
	TEST_CHECK(report.acked_n == 1u && report.acked[0].off.v == 65537u * 100u);
	TEST_CHECK(report.lost_n == 1u && report.lost[0].range.off.v == 65534u * 100u);
	TEST_CHECK(counts()->lost_by_count == 1u);
	close_win();
}

static void wrap_of_the_period(void)
{
	/* the loss period of a datagram numbered just past the wrap */
	uint64_t s;

	open_win(8u);
	for (s = 0; s < 65540u; s++) {
		TEST_ASSERT(send_plain(s, s * 10u) == KPNP_OK);
		if (s % 100u == 0u) {
			ack_at(s * 10u + 8u, (uint32_t)(s & 0xFFFFu), 0u, 0u); /* a sample of 8: P = 8 + 1 + 25000 */
		}
	}
	TEST_ASSERT(send_rng(65540u, 700000u, NO_PERIOD) == KPNP_OK);
	time_at(700000u + 25009u - 1u);
	TEST_CHECK(report.lost_n == 0u);
	time_at(700000u + 25009u);
	TEST_CHECK(report.lost_n == 1u && report.lost[0].range.off.v == 65540u * 100u);
	close_win();
}

/* ---- the earliest deadline the window keeps ---- */

#define WAKE_SEEDS 8u
#define WAKE_OPS 3000u
#define WAKE_HISTORY 24u

/* What the seeded sequences met, over every seed: each must be met for the check to have covered its cases. */
static struct {
	size_t more;    /* reports with more set */
	size_t full;    /* sends refused for a full history */
	uint64_t by_count;
	uint64_t by_time;
} wake_met;

/* kpnp_ackwin_wake is the least of the acknowledgement due and every deadline of the datagrams the window still
   tracks, and a deadline is asked for only below the count. */
static bool wake_is_least(void)
{
	kpnp_time_us t = kpnp_ackwin_ack_due(win);
	size_t n = kpnp_ackwin_pending(win);
	size_t i;

	for (i = 0u; i < n; i++) {
		kpnp_time_us d = kpnp_ackwin_pending_deadline(win, i);

		t = kpnp_time_lt(d, t) ? d : t;
	}
	return kpnp_ackwin_wake(win).v == t.v && kpnp_ackwin_pending_deadline(win, n).v == kpnp_time_never().v &&
		kpnp_ackwin_pending_deadline(win, n + 1u).v == kpnp_time_never().v;
}

/* One datagram sent at t: with no range or with one to KPNP_ACKWIN_RANGES of them (so that a report can fill), the
   period of the moment or one the caller gives. */
static void wake_send(kpnp_test_rand *g, uint64_t t)
{
	uint64_t seq = kpnp_ackwin_next_seq(win).v;
	uint64_t pick = kpnp_test_rand_next(g);
	kpnp_dur_us period = pick % 3u == 0u ? DUR(100000u + pick / 3u % 1900000u) : NO_PERIOD;
	kpnp_ack_range r[KPNP_ACKWIN_RANGES];
	size_t n = (size_t)(pick / 7u % (KPNP_ACKWIN_RANGES + 1u));
	size_t i;
	kpnp_result res;

	for (i = 0u; i < n; i++) {
		r[i] = rng(seq);
		r[i].off = kpnp_stream_off_of(seq * 100u + i * 25u);
		r[i].len = 25u;
	}
	res = kpnp_ackwin_sent(win, kpnp_seq_of(seq), AT(t), r, n, period);
	TEST_CHECK(res == KPNP_OK || res == KPNP_E_LIMIT || res == KPNP_E_CLOSED);
	if (res == KPNP_E_LIMIT) {
		wake_met.full++;
		TEST_CHECK(send_plain(seq, t) == KPNP_OK);
	}
}

/* n datagrams sent at t, one after another (a burst fills the history). */
static void wake_burst(kpnp_test_rand *g, uint64_t t, uint64_t n)
{
	while (n-- > 0u) {
		wake_send(g, t);
		TEST_CHECK(wake_is_least());
	}
}

/* The report of the call just made: one with more set is counted. */
static void wake_report(void)
{
	wake_met.more += report.more ? 1u : 0u;
	TEST_CHECK(wake_is_least());
}

/* An acknowledgement of a datagram not far below the last sent (now and then one not sent), its bits at random; the
   call is repeated while the report says there is more. */
static void wake_ack(kpnp_test_rand *g, uint64_t t)
{
	uint64_t next = kpnp_ackwin_next_seq(win).v;
	uint64_t pick = kpnp_test_rand_next(g);
	uint64_t back = pick % 8u;
	uint32_t ack = (uint32_t)((next > back ? next - back : 0u) + (pick / 8u % 16u == 0u ? 3u : 0u));
	uint64_t r1 = kpnp_test_rand_next(g);
	uint64_t r2 = kpnp_test_rand_next(g);
	uint32_t bits = pick / 4096u % 4u == 0u ? UINT32_MAX : (uint32_t)(r1 & r2); /* about a quarter of the bits set */
	size_t k;

	ack_at(t, ack & 0xFFFFu, bits, (uint32_t)(pick / 128u % 30u));
	wake_report();
	for (k = 0u; report.more && k < 64u; k++) {
		ack_at(t, ack & 0xFFFFu, bits, (uint32_t)(pick / 128u % 30u));
		wake_report();
	}
}

static void wake_time(uint64_t t)
{
	size_t k;

	time_at(t);
	wake_report();
	for (k = 0u; report.more && k < 64u; k++) {
		time_at(t);
		wake_report();
	}
}

/* One seeded sequence of sends, acknowledgements, datagrams received, time passing and loss by count and by time:
   after each operation the kept earliest deadline answers as the walk over the entries does. */
static void wake_seed(uint64_t seed)
{
	kpnp_test_rand g = kpnp_test_rand_seed(seed);
	uint64_t t = 1000u;
	uint16_t rx = 0u;
	unsigned i;

	open_win(WAKE_HISTORY);
	TEST_CHECK(wake_is_least());
	for (i = 0u; i < WAKE_OPS; i++) {
		uint64_t pick = kpnp_test_rand_next(&g);

		t += pick % 7u == 0u ? 0u : pick / 7u % 4u == 0u ? pick / 28u % 400000u : pick / 28u % 20000u;
		switch (pick / 3000u % 5u) {
		case 0:
		case 1:
			wake_burst(&g, t, pick / 15000u % 6u == 0u ? 1u + pick / 90000u % 30u : 1u);
			break;
		case 2:
			wake_ack(&g, t);
			break;
		case 3:
			wake_time(t);
			break;
		default:
			rec(rx++, pick / 11u % 2u == 0u, t);
			break;
		}
		TEST_CHECK(wake_is_least());
	}
	wake_met.by_count += counts()->lost_by_count;
	wake_met.by_time += counts()->lost_by_time;
	close_win();
}

static void wake_is_the_least_deadline(void)
{
	uint64_t seed;

	memset(&wake_met, 0, sizeof wake_met);
	for (seed = 1u; seed <= WAKE_SEEDS; seed++) {
		wake_seed(seed);
	}
	TEST_CHECK_(wake_met.more > 0u, "a report with more set (%llu)", (unsigned long long)wake_met.more);
	TEST_CHECK_(wake_met.full > 0u, "a send refused for a full history (%llu)", (unsigned long long)wake_met.full);
	TEST_CHECK_(wake_met.by_count > 0u, "a loss by count (%llu)", (unsigned long long)wake_met.by_count);
	TEST_CHECK_(wake_met.by_time > 0u, "a loss by time (%llu)", (unsigned long long)wake_met.by_time);
}

TEST_LIST = {
	{ "rx_classify_wrap", rx_classify_wrap },
	{ "rx_duplicates_and_the_highest", rx_duplicates_and_the_highest },
	{ "rx_too_old_counted", rx_too_old_counted },
	{ "ack_bits_all_positions", ack_bits_all_positions },
	{ "ack_fields_flag_and_delay", ack_fields_flag_and_delay },
	{ "ack_delay_whole_ms", ack_delay_whole_ms },
	{ "ack_owed_by_delay", ack_owed_by_delay },
	{ "ack_own_delay_from_hello_sent", ack_own_delay_from_hello_sent },
	{ "ack_owed_by_count", ack_owed_by_count },
	{ "ack_count_restarts_after_an_ack", ack_count_restarts_after_an_ack },
	{ "rx_reorder_counted", rx_reorder_counted },
	{ "sent_arguments", sent_arguments },
	{ "time_never_goes_back", time_never_goes_back },
	{ "sent_history_full", sent_history_full },
	{ "sent_numbering_and_room", sent_numbering_and_room },
	{ "sent_gives_up_at_16384", sent_gives_up_at_16384 },
	{ "on_ack_never_closes", on_ack_never_closes },
	{ "ack_reports_ranges", ack_reports_ranges },
	{ "ack_bits_reach_32_back", ack_bits_reach_32_back },
	{ "ack_ignored_cases", ack_ignored_cases },
	{ "ack_bits_under_an_unsent_ack", ack_bits_under_an_unsent_ack },
	{ "ack_bits_under_an_unsent_ack_count_rule", ack_bits_under_an_unsent_ack_count_rule },
	{ "ack_bits_under_an_unsent_ack_across_the_wrap", ack_bits_under_an_unsent_ack_across_the_wrap },
	{ "loss_by_count", loss_by_count },
	{ "loss_by_count_with_acks", loss_by_count_with_acks },
	{ "loss_by_time", loss_by_time },
	{ "loss_backoff_doubles_to_two_seconds", loss_backoff_doubles_to_two_seconds },
	{ "loss_backoff_floor_is_p", loss_backoff_floor_is_p },
	{ "loss_backoff_ends_with_the_ack", loss_backoff_ends_with_the_ack },
	{ "ack_report_flags", ack_report_flags },
	{ "loss_backoff_survives_a_loss_by_count", loss_backoff_survives_a_loss_by_count },
	{ "loss_by_count_backoff_floor_is_p", loss_by_count_backoff_floor_is_p },
	{ "loss_backoff_period_as_given", loss_backoff_period_as_given },
	{ "policy_period_fixed_at_send", policy_period_fixed_at_send },
	{ "sweep_reports_in_pieces", sweep_reports_in_pieces },
	{ "sweep_keeps_sending_order", sweep_keeps_sending_order },
	{ "counts_each_by_its_event", counts_each_by_its_event },
	{ "rtt_before_any_sample", rtt_before_any_sample },
	{ "rtt_first_sample", rtt_first_sample },
	{ "rtt_smoothing_table", rtt_smoothing_table },
	{ "rtt_no_sample_at_255", rtt_no_sample_at_255 },
	{ "rtt_only_by_the_ack_field", rtt_only_by_the_ack_field },
	{ "rtt_no_sample_delay_over_time", rtt_no_sample_delay_over_time },
	{ "rtt_sample_without_stream_bytes", rtt_sample_without_stream_bytes },
	{ "rtt_ring_of_send_times", rtt_ring_of_send_times },
	{ "wrap_of_the_sequence", wrap_of_the_sequence },
	{ "wrap_of_the_period", wrap_of_the_period },
	{ "wake_is_the_least_deadline", wake_is_the_least_deadline },
	{ NULL, NULL }
};
