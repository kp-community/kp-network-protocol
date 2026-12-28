/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.delivery: the receive path of one connection's datagrams (src/conn/kpnp_delivery.h, 5.1, 5.3, 5.6 and 6.2 to
   6.5). Datagrams are built byte by byte (kpnp_test_dgram.h); what a datagram must not have changed is read from
   the parts of the object (the acknowledgement window, the pacing record, the counters). */

#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_arith.h"
#include "base/kpnp_count.h"
#include "conn/kpnp_delivery.h"
#include "conn/kpnp_delivery_impl.h"
#include "kpnp/kpnp.h"
#include "kpnp_test_arena.h"
#include "kpnp_test_dgram.h"

#define CONN 0x5E01C2A7u
#define AT(us) kpnp_time_of(us)
#define NO_BYTES kpnp_span_of(NULL, 0u)
#define BODY_MAX 64u

/* A well-formed HELLO as a stream carries it: type 9, length 3, "offered" 1. */
static const uint8_t hello_msg[] = {0x09, 0x03, 0x01, 0x01, 0x01};

static uint8_t storage[1u << 18];
static kpnp_arena arena;
static kpnp_delivery *dl;

/* One message handed up, its body copied. */
typedef struct got {
	uint64_t type;
	kpnp_reg_place place;
	uint32_t stream;
	size_t n;
	uint8_t body[BODY_MAX];
} got;

static kpnp_delivery_config config_of(kpnp_reg_from side, uint64_t window, uint64_t max_message)
{
	kpnp_delivery_config cfg;

	memset(&cfg, 0, sizeof cfg);
	cfg.side = side;
	cfg.conn = kpnp_conn_id_of(CONN);
	cfg.own.mtu = 1200u;
	cfg.own.rate = kpnp_rate_of(100000u);
	cfg.own.window = window;
	cfg.own.max_message = max_message;
	cfg.own.ack_delay = kpnp_dur_of(25000u);
	cfg.send_queue[0] = 4096u;
	cfg.send_queue[1] = 4096u;
	cfg.direct_queue = 1024u;
	cfg.history = 64u;
	cfg.pacing.keepalive = kpnp_dur_of(1000000u);
	cfg.pacing.idle = kpnp_dur_of(30000000u);
	cfg.pacing.close_gap = kpnp_dur_of(50000u);
	return cfg;
}

static void open_with(const kpnp_delivery_config *cfg)
{
	kpnp_arena_config ac = kpnp_test_arena_config(0, 0, kpnp_mspan_of(storage, sizeof storage), NULL);

	kpnp_test_arena_start(&arena);
	TEST_ASSERT(kpnp_arena_init(&arena, &ac) == KPNP_OK);
	TEST_ASSERT(kpnp_delivery_create(&arena, cfg, AT(0u), &dl) == KPNP_OK);
}

static void open_side(kpnp_reg_from side, uint64_t window, uint64_t max_message)
{
	kpnp_delivery_config cfg = config_of(side, window, max_message);

	open_with(&cfg);
}

/* A side whose extensions need blocks of their own (4.7): room for blocks of them, pending on a client. */
static void open_blocks(kpnp_reg_from side, uint32_t blocks)
{
	kpnp_delivery_config cfg = config_of(side, 4096u, 4096u);

	cfg.ext_blocks = blocks;
	open_with(&cfg);
}

/* The common setup: a server whose window and largest message are the least 4.5 allows. */
static void open_server(void)
{
	open_side(KPNP_FROM_SERVER, 4096u, 4096u);
}

static void open_client(void)
{
	open_side(KPNP_FROM_CLIENT, 4096u, 4096u);
}

static kpnp_result feed(kpnp_dg *g, uint64_t t)
{
	return kpnp_delivery_datagram(dl, kpnp_dg_span(g), AT(t));
}

/* A datagram of the connection with sequence seq. */
static void start(kpnp_dg *g, uint16_t seq)
{
	kpnp_dg_start(g, CONN, seq);
}

/* Takes every message there is; *last is how the taking ended (KPNP_EMPTY, or KPNP_E_PROTOCOL). */
static size_t take_all(got *out, size_t max, kpnp_result *last)
{
	size_t n = 0u;
	kpnp_delivery_msg m;
	kpnp_result res = KPNP_EMPTY;

	memset(out, 0, max * sizeof *out);
	while (n < max && (res = kpnp_delivery_next(dl, &m)) == KPNP_OK) {
		out[n].type = m.type.v;
		out[n].place = m.place;
		out[n].stream = m.stream.v;
		out[n].n = m.body.n < BODY_MAX ? m.body.n : BODY_MAX;
		if (out[n].n > 0u) {
			memcpy(out[n].body, m.body.p, out[n].n);
		}
		n++;
	}
	*last = res;
	return n;
}

static bool open_still(void)
{
	kpnp_delivery_end_info e;

	return kpnp_delivery_end(dl, &e) == KPNP_E_STATE;
}

/* The connection ended the way e says, with the diagnostic code diag (0 for none). */
static bool ended_as(kpnp_delivery_cause cause, uint64_t reason, uint32_t diag)
{
	kpnp_delivery_end_info e;

	return kpnp_delivery_end(dl, &e) == KPNP_OK && e.cause == cause && e.reason.v == reason && e.diag == diag;
}

/* A message type for a stream: its framed bytes into buf. */
static size_t framed(uint8_t *buf, uint64_t type, const void *body, size_t n)
{
	return kpnp_dg_frame(buf, type, body, n);
}

/* ---- the receive order: each row stops at its step and changes nothing but its counters ---- */

typedef struct order_row {
	const char *what;
	uint8_t flags;
	uint32_t conn;
	uint16_t seq;
	const uint8_t *msgs;
	size_t n;
	size_t cut;      /* the datagram is cut to this many bytes when not zero */
	int prime;       /* a header-only datagram with this sequence is received first, or -1 */
	uint32_t diag;
} order_row;

/* 6.2: a CLOSE whose length passes the end; a type written with a spare byte; a good STREAM and then a message that
   passes the end. */
static const uint8_t past_end[] = {0x07, 0x09, 0x00};
static const uint8_t spare_byte[] = {0x80, 0x00};
static const uint8_t stream_then_past[] = {0x01, 0x05, 0x00, 0x00, 'a', 'b', 'c', 0x07, 0x09};

/* REQ-HDR-005 to -009, REQ-ACK-002, REQ-FRAME-002, REQ-INT-004: every row is discarded at its own step. */
static const order_row order_rows[] = {
	{"header shorter than seven bytes", 0x40u, CONN, 1u, NULL, 0u, 6u, -1, KPNP_DIAG_SHORT_HEADER},
	{"acknowledgement flag with ten bytes", 0x41u, CONN, 1u, NULL, 0u, 10u, -1, KPNP_DIAG_SHORT_HEADER},
	{"bit 6 clear", 0x00u, CONN, 1u, NULL, 0u, 0u, -1, KPNP_DIAG_BAD_FLAGS},
	{"bit 7 set", 0xC0u, CONN, 1u, NULL, 0u, 0u, -1, KPNP_DIAG_BAD_FLAGS},
	{"every bit set", 0xFFu, CONN, 1u, NULL, 0u, 0u, -1, KPNP_DIAG_BAD_FLAGS},
	{"bit 5 set, no sealing", 0x60u, CONN, 1u, NULL, 0u, 0u, -1, KPNP_DIAG_SEALED},
	{"another identifier", 0x40u, 0x11111111u, 1u, NULL, 0u, 0u, -1, KPNP_DIAG_WRONG_CONN},
	{"a sequence received before", 0x40u, CONN, 5u, NULL, 0u, 0u, 5, KPNP_DIAG_DUPLICATE},
	{"a sequence 40 below the highest", 0x40u, CONN, 60u, NULL, 0u, 0u, 100, KPNP_DIAG_TOO_OLD},
	{"a length past the end", 0x40u, CONN, 1u, past_end, sizeof past_end, 0u, -1, KPNP_DIAG_BAD_FRAMING},
	{"a type with a spare byte", 0x40u, CONN, 1u, spare_byte, sizeof spare_byte, 0u, -1, KPNP_DIAG_BAD_FRAMING},
	{"a good STREAM, then a message past the end", 0x40u, CONN, 1u, stream_then_past, sizeof stream_then_past, 0u,
		-1, KPNP_DIAG_BAD_FRAMING},
};

static void order_row_run(const order_row *row)
{
	kpnp_dg g;
	kpnp_dg prime;
	kpnp_span dg;
	kpnp_result last;
	got msgs[4];
	bool duplicate_row = row->diag == KPNP_DIAG_DUPLICATE || row->diag == KPNP_DIAG_TOO_OLD;

	open_server();
	if (row->prime >= 0) {
		start(&prime, (uint16_t)row->prime);
		TEST_CHECK_(feed(&prime, 1000u) == KPNP_OK, "%s: the first datagram is received", row->what);
	}
	kpnp_dg_start(&g, row->conn, row->seq);
	kpnp_dg_flags(&g, row->flags);
	kpnp_dg_raw(&g, row->msgs, row->n);
	dg = kpnp_dg_span(&g);
	if (row->cut != 0u) {
		dg.n = row->cut;
	}
	TEST_CHECK_(kpnp_delivery_datagram(dl, dg, AT(2000u)) == KPNP_DISCARDED, "%s: discarded", row->what);
	TEST_CHECK_(dl->counts.datagrams_discarded == 1u, "%s: counted discarded", row->what);
	TEST_CHECK_(dl->counts.datagrams_received == (row->prime >= 0 ? 1u : 0u), "%s: not counted received", row->what);
	TEST_CHECK_(dl->diag_counts[row->diag] == 1u, "%s: its diagnostic is counted", row->what);
	TEST_CHECK_(duplicate_row || kpnp_ackwin_classify(dl->ack, kpnp_seq16_of(row->seq)) != KPNP_RX_DUPLICATE,
		"%s: its sequence is not recorded", row->what);
	TEST_CHECK_(kpnp_pacing_may_send_empty(dl->pacing) == (row->prime >= 0), "%s: earns no credit", row->what);
	TEST_CHECK_(kpnp_time_eq(kpnp_ackwin_ack_due(dl->ack), kpnp_time_never()), "%s: owes nothing", row->what);
	TEST_CHECK_(take_all(msgs, 4u, &last) == 0u && last == KPNP_EMPTY, "%s: hands nothing up", row->what);
	TEST_CHECK_(open_still(), "%s: the connection is open", row->what);
}

static void receive_order_table(void)
{
	size_t i;

	for (i = 0u; i < COUNT_OF(order_rows); i++) {
		order_row_run(&order_rows[i]);
	}
}

/* REQ-HDR-010, REQ-ACK-007: a datagram received whole is recorded, counted and acknowledged. */
static void received_datagram_is_recorded(void)
{
	kpnp_dg g;
	got msgs[2];
	kpnp_result last;

	open_server();
	start(&g, 3u);
	TEST_CHECK(feed(&g, 1000u) == KPNP_OK);
	TEST_CHECK(dl->counts.datagrams_received == 1u && dl->counts.bytes_received == 7u);
	TEST_CHECK(kpnp_ackwin_classify(dl->ack, kpnp_seq16_of(3u)) == KPNP_RX_DUPLICATE);
	TEST_CHECK(kpnp_time_eq(kpnp_ackwin_ack_due(dl->ack), kpnp_time_never()));
	TEST_CHECK(take_all(msgs, 2u, &last) == 0u && last == KPNP_EMPTY);
	start(&g, 4u);
	kpnp_dg_stream(&g, 0u, 0u, hello_msg, sizeof hello_msg);
	TEST_CHECK(feed(&g, 2000u) == KPNP_OK);
	TEST_CHECK(dl->counts.datagrams_received == 2u);
	TEST_CHECK(kpnp_time_eq(kpnp_ackwin_ack_due(dl->ack), AT(2000u + 25000u)));
}

/* REQ-RATE-004, REQ-RATE-007, REQ-RATE-008: only a datagram received earns a datagram with no message; a discarded
   one earns nothing, whatever it was discarded for. */
static void discarded_datagrams_earn_no_credit(void)
{
	kpnp_dg g;
	kpnp_span dg;

	open_server();
	TEST_CHECK(!kpnp_pacing_may_send_empty(dl->pacing));
	kpnp_dg_start(&g, 0x01020304u, 0u);
	TEST_CHECK(feed(&g, 10u) == KPNP_DISCARDED);
	kpnp_dg_start(&g, CONN, 1u);
	kpnp_dg_flags(&g, 0x00u);
	TEST_CHECK(feed(&g, 20u) == KPNP_DISCARDED);
	start(&g, 2u);
	kpnp_dg_raw(&g, past_end, sizeof past_end);
	TEST_CHECK(feed(&g, 30u) == KPNP_DISCARDED);
	TEST_CHECK(!kpnp_pacing_may_send_empty(dl->pacing));
	start(&g, 7u);
	TEST_CHECK(feed(&g, 40u) == KPNP_OK);
	TEST_CHECK(kpnp_pacing_may_send_empty(dl->pacing));
	kpnp_pacing_sent(dl->pacing, 7u, false, AT(50u));
	TEST_CHECK(!kpnp_pacing_may_send_empty(dl->pacing));
	start(&g, 7u);
	dg = kpnp_dg_span(&g);
	TEST_CHECK(kpnp_delivery_datagram(dl, dg, AT(60u)) == KPNP_DISCARDED);
	TEST_CHECK(!kpnp_pacing_may_send_empty(dl->pacing));
}

/* REQ-RATE-012: a datagram the socket cut short is discarded as if it had not arrived, whatever its framing, and is
   no protocol error. The caller does not give it to kpnp_delivery_datagram; this counts it. */
static void cut_datagram_has_no_effect(void)
{
	got msgs[2];
	kpnp_result last;

	open_server();
	TEST_CHECK(kpnp_delivery_cut(dl, AT(1000u)) == KPNP_DISCARDED);
	TEST_CHECK(dl->counts.datagrams_discarded == 1u && dl->counts.datagrams_received == 0u);
	TEST_CHECK(!kpnp_pacing_may_send_empty(dl->pacing));
	TEST_CHECK(kpnp_time_eq(kpnp_ackwin_ack_due(dl->ack), kpnp_time_never()));
	TEST_CHECK(take_all(msgs, 2u, &last) == 0u && last == KPNP_EMPTY);
	TEST_CHECK(open_still());
	TEST_CHECK(kpnp_delivery_cut(dl, AT(500u)) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_cut(NULL, AT(0u)) == KPNP_E_INVALID);
}

/* The queued stream bytes of stream 0 of the object, sent in datagram number next_seq, which is returned. */
static kpnp_ack_range sent_with_bytes(uint64_t t)
{
	static const uint8_t body[] = {1u, 1u, 1u};
	uint8_t buf[64];
	kpnp_writer w;
	kpnp_ack_range r;
	kpnp_dur_us backoff;

	kpnp_writer_init(&w, kpnp_mspan_of(buf, sizeof buf));
	memset(&r, 0, sizeof r);
	TEST_ASSERT(kpnp_stream_tx_message(dl->tx[0], kpnp_msg_type_of(9u), kpnp_span_of(body, sizeof body), 4096u,
		kpnp_stream_off_of(4096u)) == KPNP_OK);
	TEST_ASSERT(kpnp_stream_tx_fill(dl->tx[0], kpnp_stream_off_of(4096u), &w, &r, &backoff) == KPNP_OK);
	TEST_ASSERT(kpnp_ackwin_sent(dl->ack, kpnp_ackwin_next_seq(dl->ack), AT(t), &r, 1u, kpnp_dur_of(0u)) == KPNP_OK);
	return r;
}

/* REQ-HDR-010: a datagram that carries a good STREAM and a message that passes the end is discarded whole: it is
   not recorded, and its acknowledgement fields are not used. The same fields in a datagram received are. */
static void discarded_datagram_acks_are_unused(void)
{
	kpnp_dg g;

	open_server();
	(void)sent_with_bytes(1000u);
	TEST_CHECK(kpnp_delivery_unacked(dl, kpnp_stream_id_of(0u)).v == 0u);
	start(&g, 0u);
	kpnp_dg_acking(&g, 0u, 0u, 0u);
	kpnp_dg_stream(&g, 0u, 0u, hello_msg, sizeof hello_msg);
	kpnp_dg_raw(&g, past_end, sizeof past_end);
	TEST_CHECK(feed(&g, 5000u) == KPNP_DISCARDED);
	TEST_CHECK(kpnp_ackwin_counts_of(dl->ack)->rtt_samples == 0u);
	TEST_CHECK(kpnp_delivery_unacked(dl, kpnp_stream_id_of(0u)).v == 0u);
	TEST_CHECK(kpnp_delivery_delivered(dl, kpnp_stream_id_of(0u)).v == 0u);
	TEST_CHECK(kpnp_ackwin_classify(dl->ack, kpnp_seq16_of(0u)) != KPNP_RX_DUPLICATE);
	start(&g, 0u);
	kpnp_dg_acking(&g, 0u, 0u, 0u);
	kpnp_dg_stream(&g, 0u, 0u, hello_msg, sizeof hello_msg);
	TEST_CHECK(feed(&g, 6000u) == KPNP_OK);
	TEST_CHECK(kpnp_ackwin_counts_of(dl->ack)->rtt_samples == 1u);
	TEST_CHECK(kpnp_delivery_unacked(dl, kpnp_stream_id_of(0u)).v == 5u);
	TEST_CHECK(kpnp_delivery_delivered(dl, kpnp_stream_id_of(0u)).v == 5u);
}

/* REQ-ACK-002, REQ-ACK-007: the window counts a duplicate and a sequence too old, and records neither; the second
   copy has no other effect. */
static void duplicates_are_counted_not_recorded(void)
{
	kpnp_dg g;
	const kpnp_ackwin_counts *c;

	open_server();
	start(&g, 50u);
	TEST_CHECK(feed(&g, 1000u) == KPNP_OK);
	TEST_CHECK(feed(&g, 2000u) == KPNP_DISCARDED);
	start(&g, 10u);
	TEST_CHECK(feed(&g, 3000u) == KPNP_DISCARDED);
	c = kpnp_ackwin_counts_of(dl->ack);
	TEST_CHECK(c->discarded_duplicate == 1u && c->discarded_too_old == 1u);
	TEST_CHECK(dl->counts.datagrams_received == 1u && dl->counts.datagrams_discarded == 2u);
	start(&g, 18u);
	TEST_CHECK(feed(&g, 4000u) == KPNP_OK);
	TEST_CHECK(kpnp_ackwin_classify(dl->ack, kpnp_seq16_of(18u)) == KPNP_RX_DUPLICATE);
}

/* REQ-ACK-003, REQ-ACK-006 and 5.3, 5.4: the acknowledgement fields of a datagram received reach the streams: the
   bytes of the datagram named are acknowledged, and one lost by the count rule is sent again. */
static void acks_and_losses_reach_the_streams(void)
{
	kpnp_dg g;
	kpnp_ack_range first;
	kpnp_ack_range r;
	kpnp_writer w;
	uint8_t buf[64];
	kpnp_dur_us backoff;
	kpnp_stream_id s0 = kpnp_stream_id_of(0u);
	int i;

	open_server();
	first = sent_with_bytes(1000u);
	for (i = 1; i < 4; i++) {
		(void)sent_with_bytes(1000u + (uint64_t)i);
	}
	TEST_CHECK(kpnp_delivery_unacked(dl, s0).v == 0u);
	start(&g, 0u);
	kpnp_dg_acking(&g, 3u, 0u, 0u);
	TEST_CHECK(feed(&g, 9000u) == KPNP_OK);
	TEST_CHECK(kpnp_ackwin_counts_of(dl->ack)->lost_by_count == 1u);
	kpnp_writer_init(&w, kpnp_mspan_of(buf, sizeof buf));
	TEST_CHECK(kpnp_stream_tx_fill(dl->tx[0], kpnp_stream_off_of(4096u), &w, &r, &backoff) == KPNP_OK);
	TEST_CHECK(r.off.v == first.off.v && r.len == first.len);
	TEST_ASSERT(kpnp_ackwin_sent(dl->ack, kpnp_ackwin_next_seq(dl->ack), AT(9050u), &r, 1u, backoff) == KPNP_OK);
	start(&g, 1u);
	kpnp_dg_acking(&g, 4u, 0x7u, 0u);
	TEST_CHECK(feed(&g, 9100u) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_unacked(dl, s0).v == 20u);
}

/* ---- wrong side, wrong place, unknown type ---- */

typedef struct place_row {
	const char *what;
	kpnp_reg_from side;   /* the side that receives */
	uint64_t type;
	uint32_t diag;
} place_row;

/* REQ-MSG-004, REQ-MSG-005, REQ-UNKNOWN-002, REQ-UNKNOWN-004, REQ-TERM-001: a message sent directly that this side
   may not receive from the peer, or that is not for a datagram, or whose odd type is unknown. */
static const place_row direct_rows[] = {
	{"server: SNAP is a server's", KPNP_FROM_SERVER, KPNP_MSG_SNAP, KPNP_DIAG_WRONG_SIDE},
	{"server: EVENT is a server's", KPNP_FROM_SERVER, KPNP_MSG_EVENT, KPNP_DIAG_WRONG_SIDE},
	{"server: LEGACY is a server's", KPNP_FROM_SERVER, KPNP_MSG_LEGACY, KPNP_DIAG_WRONG_SIDE},
	{"server: GAMEDATA is a server's", KPNP_FROM_SERVER, KPNP_MSG_GAMEDATA, KPNP_DIAG_WRONG_SIDE},
	{"server: LEVEL is a server's and in a stream", KPNP_FROM_SERVER, KPNP_MSG_LEVEL, KPNP_DIAG_WRONG_SIDE},
	{"server: HELLO is for stream 0", KPNP_FROM_SERVER, KPNP_MSG_HELLO, KPNP_DIAG_WRONG_PLACE},
	{"server: COMMAND is for stream 0", KPNP_FROM_SERVER, KPNP_MSG_COMMAND, KPNP_DIAG_WRONG_PLACE},
	{"server: PARAM is for stream 0", KPNP_FROM_SERVER, KPNP_MSG_PARAM, KPNP_DIAG_WRONG_PLACE},
	{"client: INPUT is a client's", KPNP_FROM_CLIENT, KPNP_MSG_INPUT, KPNP_DIAG_WRONG_SIDE},
	{"client: CEVENT is a client's", KPNP_FROM_CLIENT, KPNP_MSG_CEVENT, KPNP_DIAG_WRONG_SIDE},
	{"client: ENTER is a client's", KPNP_FROM_CLIENT, KPNP_MSG_ENTER, KPNP_DIAG_WRONG_SIDE},
	{"client: HELLO is for stream 0", KPNP_FROM_CLIENT, KPNP_MSG_HELLO, KPNP_DIAG_WRONG_PLACE},
	{"client: FILEDATA is for stream 1", KPNP_FROM_CLIENT, KPNP_MSG_FILEDATA, KPNP_DIAG_WRONG_PLACE},
	{"client: LEVEL is for stream 0", KPNP_FROM_CLIENT, KPNP_MSG_LEVEL, KPNP_DIAG_WRONG_PLACE},
	{"server: an odd type below 64 that is none", KPNP_FROM_SERVER, 43u, KPNP_DIAG_UNKNOWN_TYPE},
	{"server: the odd type 63", KPNP_FROM_SERVER, 63u, KPNP_DIAG_UNKNOWN_TYPE},
	{"client: the odd type 65", KPNP_FROM_CLIENT, 65u, KPNP_DIAG_UNKNOWN_TYPE},
	{"client: an odd type of two bytes", KPNP_FROM_CLIENT, 1001u, KPNP_DIAG_UNKNOWN_TYPE},
};

/* The connection closed with reason 1 for the diagnostic diag, and what is sent now is the CLOSE: the datagram that
   found the fault is still a received one (its sequence stays recorded). */
static bool closed_for(uint32_t diag, uint16_t seq)
{
	kpnp_dg g;

	start(&g, (uint16_t)(seq + 1u));
	return ended_as(KPNP_DCAUSE_PROTOCOL, KPNP_CLOSE_PROTOCOL, diag) && dl->state == KPNP_DSTATE_CLOSING &&
		dl->tx_close_left == KPNP_DELIVERY_CLOSE_COPIES &&
		kpnp_ackwin_classify(dl->ack, kpnp_seq16_of(seq)) == KPNP_RX_DUPLICATE &&
		dl->counts.datagrams_received == 1u && dl->diag_counts[diag] == 1u && feed(&g, 1000000u) == KPNP_E_CLOSED;
}

static void direct_rows_close_with_reason_one(void)
{
	size_t i;

	for (i = 0u; i < COUNT_OF(direct_rows); i++) {
		const place_row *row = &direct_rows[i];
		kpnp_dg g;
		got msgs[2];
		kpnp_result last;

		open_side(row->side, 4096u, 4096u);
		start(&g, 4u);
		kpnp_dg_msg(&g, row->type, "x", 1u);
		TEST_CHECK_(feed(&g, 100u) == KPNP_E_PROTOCOL, "%s: a protocol error", row->what);
		TEST_CHECK_(closed_for(row->diag, 4u), "%s: closed with reason 1 and its code", row->what);
		TEST_CHECK_(take_all(msgs, 2u, &last) == 0u && last == KPNP_EMPTY, "%s: not handed up", row->what);
	}
}

typedef struct stream_row {
	const char *what;
	kpnp_reg_from side;
	uint32_t stream;
	uint64_t type;
	uint32_t diag;
} stream_row;

/* REQ-MSG-004, REQ-MSG-005, REQ-UNKNOWN-002: a message in a stream that is not for that place or not from that side:
   PAD, STREAM and CLOSE belong to a datagram; found when the datagram that makes it whole is read (6.4). */
static const stream_row stream_rows[] = {
	{"server stream 0: PAD", KPNP_FROM_SERVER, 0u, KPNP_MSG_PAD, KPNP_DIAG_WRONG_PLACE},
	{"server stream 0: STREAM", KPNP_FROM_SERVER, 0u, KPNP_MSG_STREAM, KPNP_DIAG_WRONG_PLACE},
	{"server stream 0: CLOSE", KPNP_FROM_SERVER, 0u, KPNP_MSG_CLOSE, KPNP_DIAG_WRONG_PLACE},
	{"server stream 0: INPUT", KPNP_FROM_SERVER, 0u, KPNP_MSG_INPUT, KPNP_DIAG_WRONG_PLACE},
	{"server stream 0: SNAP", KPNP_FROM_SERVER, 0u, KPNP_MSG_SNAP, KPNP_DIAG_WRONG_SIDE},
	{"server stream 0: LEVEL", KPNP_FROM_SERVER, 0u, KPNP_MSG_LEVEL, KPNP_DIAG_WRONG_SIDE},
	{"server stream 0: FILEDATA", KPNP_FROM_SERVER, 0u, KPNP_MSG_FILEDATA, KPNP_DIAG_WRONG_SIDE},
	{"server stream 0: the odd type 45", KPNP_FROM_SERVER, 0u, 45u, KPNP_DIAG_UNKNOWN_TYPE},
	{"client stream 0: INPUT", KPNP_FROM_CLIENT, 0u, KPNP_MSG_INPUT, KPNP_DIAG_WRONG_SIDE},
	{"client stream 0: ENTER", KPNP_FROM_CLIENT, 0u, KPNP_MSG_ENTER, KPNP_DIAG_WRONG_SIDE},
	{"client stream 0: FILEDATA", KPNP_FROM_CLIENT, 0u, KPNP_MSG_FILEDATA, KPNP_DIAG_WRONG_PLACE},
	{"client stream 1: HELLO", KPNP_FROM_CLIENT, 1u, KPNP_MSG_HELLO, KPNP_DIAG_WRONG_PLACE},
	{"client stream 1: LEVEL", KPNP_FROM_CLIENT, 1u, KPNP_MSG_LEVEL, KPNP_DIAG_WRONG_PLACE},
	{"client stream 1: COMMAND", KPNP_FROM_CLIENT, 1u, KPNP_MSG_COMMAND, KPNP_DIAG_WRONG_SIDE},
};

static void stream_rows_close_with_reason_one(void)
{
	size_t i;

	for (i = 0u; i < COUNT_OF(stream_rows); i++) {
		const stream_row *row = &stream_rows[i];
		kpnp_dg g;
		uint8_t bytes[32];
		size_t n = framed(bytes, row->type, "\0", 1u);
		got msgs[2];
		kpnp_result last;

		open_side(row->side, 4096u, 4096u);
		start(&g, 4u);
		kpnp_dg_stream(&g, row->stream, 0u, bytes, n);
		TEST_CHECK_(feed(&g, 100u) == KPNP_E_PROTOCOL, "%s: refused when the datagram is read", row->what);
		TEST_CHECK_(take_all(msgs, 2u, &last) == 0u && last == KPNP_EMPTY, "%s: not handed up", row->what);
		TEST_CHECK_(closed_for(row->diag, 4u), "%s: closed with reason 1 and its code", row->what);
	}
}

/* The messages a side may receive are handed up, each in its place and with its stream. */
static void messages_of_each_place_are_handed_up(void)
{
	kpnp_dg g;
	uint8_t bytes[64];
	size_t n;
	got msgs[4];
	kpnp_result last;

	open_client();
	n = framed(bytes, KPNP_MSG_HELLO, "\1\1\1", 3u);
	start(&g, 0u);
	kpnp_dg_stream(&g, 0u, 0u, bytes, n);
	n = framed(bytes, KPNP_MSG_FILEDATA, "abc", 3u);
	kpnp_dg_stream(&g, 1u, 0u, bytes, n);
	kpnp_dg_msg(&g, KPNP_MSG_EVENT, "ev", 2u);
	TEST_CHECK(feed(&g, 10u) == KPNP_OK);
	TEST_CHECK(take_all(msgs, 4u, &last) == 3u && last == KPNP_EMPTY);
	TEST_CHECK(msgs[0].type == KPNP_MSG_HELLO && msgs[0].place == KPNP_PLACE_S0 && msgs[0].stream == 0u);
	TEST_CHECK(msgs[0].n == 3u && memcmp(msgs[0].body, "\1\1\1", 3u) == 0);
	TEST_CHECK(msgs[1].type == KPNP_MSG_FILEDATA && msgs[1].place == KPNP_PLACE_S1 && msgs[1].stream == 1u);
	TEST_CHECK(msgs[1].n == 3u && memcmp(msgs[1].body, "abc", 3u) == 0);
	TEST_CHECK(msgs[2].type == KPNP_MSG_EVENT && msgs[2].place == KPNP_PLACE_D && msgs[2].stream == 0u);
	TEST_CHECK(open_still());
}

/* REQ-UNKNOWN-001, REQ-UNKNOWN-004, REQ-UNKNOWN-005: a type with the lowest bit zero that is not a core type is
   skipped by its length, and not handed up, directly and in a stream; types 48 to 62 are among them. */
static void even_unknown_types_are_skipped(void)
{
	static const uint64_t types[] = {44u, 46u, 48u, 50u, 62u, 64u, 66u, 1000u};
	size_t i;

	for (i = 0u; i < COUNT_OF(types); i++) {
		kpnp_dg g;
		uint8_t bytes[64];
		size_t n = framed(bytes, types[i], "skipped", 7u);
		got msgs[4];
		kpnp_result last;

		open_server();
		start(&g, 0u);
		kpnp_dg_msg(&g, types[i], "direct", 6u);
		kpnp_dg_msg(&g, KPNP_MSG_INPUT, "in", 2u);
		kpnp_dg_stream(&g, 0u, 0u, bytes, n);
		n += framed(bytes + n, KPNP_MSG_HELLO, "\1\1\1", 3u);
		kpnp_dg_stream(&g, 0u, 0u, bytes, n);
		TEST_CHECK_(feed(&g, 10u) == KPNP_OK, "type %u: received", (unsigned)types[i]);
		TEST_CHECK_(take_all(msgs, 4u, &last) == 2u && last == KPNP_EMPTY, "type %u: only the others", (unsigned)types[i]);
		TEST_CHECK_(msgs[0].type == KPNP_MSG_INPUT && msgs[1].type == KPNP_MSG_HELLO, "type %u: in order",
			(unsigned)types[i]);
		TEST_CHECK_(open_still(), "type %u: open", (unsigned)types[i]);
	}
}

/* REQ-MSG-003: PAD is ignored, whatever its body. */
static void pad_is_ignored(void)
{
	kpnp_dg g;
	got msgs[3];
	kpnp_result last;

	open_server();
	start(&g, 0u);
	kpnp_dg_msg(&g, KPNP_MSG_PAD, "garbage\0\xFF", 9u);
	kpnp_dg_msg(&g, KPNP_MSG_INPUT, "in", 2u);
	kpnp_dg_msg(&g, KPNP_MSG_PAD, NULL, 0u);
	TEST_CHECK(feed(&g, 10u) == KPNP_OK);
	TEST_CHECK(take_all(msgs, 3u, &last) == 1u && last == KPNP_EMPTY && msgs[0].type == KPNP_MSG_INPUT);
	TEST_CHECK(open_still());
}

/* 6.4, 6.2: messages are handed up in the order they are read: a direct message where it stands, a stream message
   where the STREAM message that delivers its last byte stands. */
static void messages_are_handed_up_in_order(void)
{
	kpnp_dg g;
	got msgs[5];
	kpnp_result last;

	open_server();
	start(&g, 0u);
	kpnp_dg_msg(&g, KPNP_MSG_INPUT, "a", 1u);
	kpnp_dg_stream(&g, 0u, 0u, hello_msg, sizeof hello_msg);
	kpnp_dg_msg(&g, KPNP_MSG_CEVENT, "b", 1u);
	TEST_CHECK(feed(&g, 10u) == KPNP_OK);
	TEST_CHECK(take_all(msgs, 5u, &last) == 3u && last == KPNP_EMPTY);
	TEST_CHECK(msgs[0].type == KPNP_MSG_INPUT && msgs[0].body[0] == 'a');
	TEST_CHECK(msgs[1].type == KPNP_MSG_HELLO && msgs[1].place == KPNP_PLACE_S0);
	TEST_CHECK(msgs[2].type == KPNP_MSG_CEVENT && msgs[2].body[0] == 'b');
	TEST_CHECK(kpnp_delivery_next(dl, &(kpnp_delivery_msg){0}) == KPNP_EMPTY);
}

/* ---- the order messages are handed up in (6.4, 6.2) ---- */

/* The types of the messages taken, in order, against want. */
static bool taken_are(const uint64_t *want, size_t n)
{
	got msgs[8];
	kpnp_result last;
	size_t i;

	if (take_all(msgs, COUNT_OF(msgs), &last) != n || last != KPNP_EMPTY) {
		return false;
	}
	for (i = 0u; i < n; i++) {
		if (msgs[i].type != want[i]) {
			return false;
		}
	}
	return true;
}

/* 6.5, 6.4: a LEVEL that a STREAM message makes whole before a SNAP is read first, so the SNAP of that level is read
   against it; a SNAP that stands before the STREAM message is read first. */
static void level_and_snap_in_their_order(void)
{
	static const uint64_t level_first[] = {KPNP_MSG_LEVEL, KPNP_MSG_SNAP};
	static const uint64_t snap_first[] = {KPNP_MSG_SNAP, KPNP_MSG_LEVEL};
	kpnp_dg g;
	uint8_t bytes[16];
	size_t n = framed(bytes, KPNP_MSG_LEVEL, "\1\2", 2u);

	open_client();
	start(&g, 0u);
	kpnp_dg_stream(&g, 0u, 0u, bytes, n);
	kpnp_dg_msg(&g, KPNP_MSG_SNAP, "\1", 1u);
	TEST_CHECK(feed(&g, 10u) == KPNP_OK);
	TEST_CHECK(taken_are(level_first, COUNT_OF(level_first)));
	open_client();
	start(&g, 0u);
	kpnp_dg_msg(&g, KPNP_MSG_SNAP, "\1", 1u);
	kpnp_dg_stream(&g, 0u, 0u, bytes, n);
	TEST_CHECK(feed(&g, 10u) == KPNP_OK);
	TEST_CHECK(taken_are(snap_first, COUNT_OF(snap_first)));
	open_client();
	start(&g, 0u);
	kpnp_dg_stream(&g, 0u, 0u, bytes, 2u);
	kpnp_dg_msg(&g, KPNP_MSG_SNAP, "\1", 1u);
	kpnp_dg_stream(&g, 0u, 2u, bytes + 2, n - 2u);
	TEST_CHECK(feed(&g, 10u) == KPNP_OK);
	TEST_CHECK(taken_are(snap_first, COUNT_OF(snap_first)));
}

/* Stream messages of both streams made whole by STREAM messages before, between and after direct messages, and two
   made whole by one STREAM message: each where its STREAM message stands. */
static void stream_messages_between_direct_ones(void)
{
	static const uint64_t want[] = {KPNP_MSG_HELLO, KPNP_MSG_EVENT, KPNP_MSG_FILEDATA, KPNP_MSG_EVENT, KPNP_MSG_LEVEL,
		KPNP_MSG_READY, KPNP_MSG_SNAP};
	kpnp_dg g;
	uint8_t s0[32];
	uint8_t s1[16];
	size_t hello = framed(s0, KPNP_MSG_HELLO, "\1\1\1", 3u);
	size_t n0 = hello;
	size_t n1 = framed(s1, KPNP_MSG_FILEDATA, "f", 1u);

	n0 += framed(s0 + n0, KPNP_MSG_LEVEL, "\1", 1u);
	n0 += framed(s0 + n0, KPNP_MSG_READY, "\1", 1u);
	open_client();
	start(&g, 0u);
	kpnp_dg_stream(&g, 0u, 0u, s0, hello);
	kpnp_dg_msg(&g, KPNP_MSG_EVENT, "a", 1u);
	kpnp_dg_stream(&g, 1u, 0u, s1, n1);
	kpnp_dg_msg(&g, KPNP_MSG_EVENT, "b", 1u);
	kpnp_dg_stream(&g, 0u, hello, s0 + hello, n0 - hello);
	kpnp_dg_msg(&g, KPNP_MSG_SNAP, "\1", 1u);
	TEST_CHECK(feed(&g, 10u) == KPNP_OK);
	TEST_CHECK(taken_are(want, COUNT_OF(want)));
}

/* A datagram larger than 5.5 allows, with more STREAM messages that make a message whole than a datagram within the
   mtu rule can hold: every message is still handed up, and those past the steps kept come after the rest. */
static void more_steps_than_a_datagram_holds(void)
{
	static const uint8_t empty_hello[] = {0x09, 0x00};
	static got msgs[KPNP_DELIVERY_STEPS + 30u];
	kpnp_dg g;
	kpnp_result last;
	size_t total = KPNP_DELIVERY_STEPS + 20u;
	size_t i;

	open_server();
	start(&g, 0u);
	for (i = 0u; i < total; i++) {
		kpnp_dg_stream(&g, 0u, 2u * i, empty_hello, sizeof empty_hello);
		if (i == KPNP_DELIVERY_STEPS + 10u) {
			kpnp_dg_msg(&g, KPNP_MSG_INPUT, "a", 1u);
		}
	}
	TEST_CHECK(feed(&g, 10u) == KPNP_OK);
	TEST_CHECK(take_all(msgs, COUNT_OF(msgs), &last) == total + 1u && last == KPNP_EMPTY);
	for (i = 0u; i < total + 1u; i++) {
		TEST_CHECK_(msgs[i].type == (i == KPNP_DELIVERY_STEPS ? KPNP_MSG_INPUT : KPNP_MSG_HELLO), "message %u",
			(unsigned)i);
	}
}

/* ---- CLOSE and protocol errors in the order of a datagram ---- */

/* REQ-CLOSE-014: a CLOSE takes effect where it stands: the messages before it are acted on, those after it are not
   read, so that one a receiver would refuse after it is no fault. */
static void close_mid_datagram_acts_on_what_stands_before(void)
{
	kpnp_dg g;
	got msgs[4];
	kpnp_result last;
	kpnp_delivery_end_info e;

	open_server();
	start(&g, 0u);
	kpnp_dg_msg(&g, KPNP_MSG_INPUT, "a", 1u);
	kpnp_dg_stream(&g, 0u, 0u, hello_msg, sizeof hello_msg);
	kpnp_dg_close(&g, 0u, "bye", 3u);
	kpnp_dg_msg(&g, KPNP_MSG_INPUT, "b", 1u);
	kpnp_dg_msg(&g, KPNP_MSG_SNAP, "x", 1u);
	kpnp_dg_stream(&g, 0u, 5u, hello_msg, sizeof hello_msg);
	TEST_CHECK(feed(&g, 1234u) == KPNP_OK);
	TEST_CHECK(take_all(msgs, 4u, &last) == 2u && last == KPNP_EMPTY);
	TEST_CHECK(msgs[0].type == KPNP_MSG_INPUT && msgs[0].body[0] == 'a' && msgs[1].type == KPNP_MSG_HELLO);
	TEST_CHECK(kpnp_delivery_end(dl, &e) == KPNP_OK && e.cause == KPNP_DCAUSE_PEER && e.reason.v == 0u);
	TEST_CHECK(e.text.n == 3u && memcmp(e.text.p, "bye", 3u) == 0 && e.diag == 0u && kpnp_time_eq(e.when, AT(1234u)));
	TEST_CHECK(kpnp_delivery_delivered(dl, kpnp_stream_id_of(0u)).v == 5u);
	TEST_CHECK(dl->tx_close_left == 0u && dl->diag_counts[KPNP_DIAG_WRONG_SIDE] == 0u);
}

/* REQ-CLOSE-015, REQ-CLOSE-001 (C1): a CLOSE as the first datagram of a connection, before any HELLO, is acted on. */
static void bare_close_first_datagram_is_acted_on(void)
{
	kpnp_dg g;
	got msgs[2];
	kpnp_result last;

	open_client();
	start(&g, 0u);
	kpnp_dg_close(&g, 6u, "restart", 7u);
	TEST_CHECK(feed(&g, 50u) == KPNP_OK);
	TEST_CHECK(ended_as(KPNP_DCAUSE_PEER, 6u, 0u));
	TEST_CHECK(take_all(msgs, 2u, &last) == 0u && last == KPNP_EMPTY);
	TEST_CHECK(dl->counts.datagrams_received == 1u);
}

/* REQ-CLOSE-012, REQ-CLOSE-003: a body with no well-formed reason is reason 1 with no text; the text kept is the
   text as it is shown: cut at the first zero byte and at 255 bytes. */
static void close_body_is_read_as_5_6_says(void)
{
	kpnp_dg g;
	kpnp_delivery_end_info e;
	uint8_t big[300];

	memset(big, 'x', sizeof big);
	open_server();
	start(&g, 0u);
	kpnp_dg_msg(&g, KPNP_MSG_CLOSE, NULL, 0u);
	TEST_CHECK(feed(&g, 1u) == KPNP_OK && ended_as(KPNP_DCAUSE_PEER, 1u, 0u));
	TEST_CHECK(kpnp_delivery_end(dl, &e) == KPNP_OK && e.text.n == 0u);
	open_server();
	start(&g, 0u);
	kpnp_dg_msg(&g, KPNP_MSG_CLOSE, "\x80", 1u);
	TEST_CHECK(feed(&g, 1u) == KPNP_OK && ended_as(KPNP_DCAUSE_PEER, 1u, 0u));
	open_server();
	start(&g, 0u);
	kpnp_dg_close(&g, 4u, "abc\0def", 7u);
	TEST_CHECK(feed(&g, 1u) == KPNP_OK && ended_as(KPNP_DCAUSE_PEER, 4u, 0u));
	TEST_CHECK(kpnp_delivery_end(dl, &e) == KPNP_OK && e.text.n == 3u && memcmp(e.text.p, "abc", 3u) == 0);
	open_server();
	start(&g, 0u);
	kpnp_dg_close(&g, 0u, big, sizeof big);
	TEST_CHECK(feed(&g, 1u) == KPNP_OK && ended_as(KPNP_DCAUSE_PEER, 0u, 0u));
	TEST_CHECK(kpnp_delivery_end(dl, &e) == KPNP_OK && e.text.n == 255u);
}

/* REQ-CLOSE-016, REQ-TERM-001: a protocol error ends the reading of its datagram: what stood before it is acted on;
   a CLOSE after it, and every message after it, are ignored; the connection closes with reason 1. */
static void protocol_error_ends_the_reading(void)
{
	kpnp_dg g;
	got msgs[4];
	kpnp_result last;

	open_server();
	start(&g, 0u);
	kpnp_dg_msg(&g, KPNP_MSG_INPUT, "a", 1u);
	kpnp_dg_msg(&g, KPNP_MSG_SNAP, "x", 1u);
	kpnp_dg_msg(&g, KPNP_MSG_INPUT, "b", 1u);
	kpnp_dg_close(&g, 0u, "bye", 3u);
	TEST_CHECK(feed(&g, 10u) == KPNP_E_PROTOCOL);
	TEST_CHECK(take_all(msgs, 4u, &last) == 1u && last == KPNP_EMPTY && msgs[0].body[0] == 'a');
	TEST_CHECK(closed_for(KPNP_DIAG_WRONG_SIDE, 0u));
	open_server();
	start(&g, 0u);
	kpnp_dg_msg(&g, KPNP_MSG_SNAP, "x", 1u);
	kpnp_dg_close(&g, 0u, "bye", 3u);
	TEST_CHECK(feed(&g, 10u) == KPNP_E_PROTOCOL);
	TEST_CHECK(ended_as(KPNP_DCAUSE_PROTOCOL, KPNP_CLOSE_PROTOCOL, KPNP_DIAG_WRONG_SIDE));
}

/* REQ-CLOSE-016: the bytes of a STREAM message before the fault count; those of one after it, and after a CLOSE, do
   not. */
static void stream_bytes_after_the_stop_are_not_read(void)
{
	kpnp_dg g;
	got msgs[3];
	kpnp_result last;
	kpnp_stream_id s0 = kpnp_stream_id_of(0u);

	open_server();
	start(&g, 0u);
	kpnp_dg_stream(&g, 0u, 0u, hello_msg, sizeof hello_msg);
	kpnp_dg_msg(&g, KPNP_MSG_SNAP, "x", 1u);
	kpnp_dg_stream(&g, 0u, 5u, hello_msg, sizeof hello_msg);
	TEST_CHECK(feed(&g, 10u) == KPNP_E_PROTOCOL);
	TEST_CHECK(kpnp_delivery_delivered(dl, s0).v == 5u);
	TEST_CHECK(take_all(msgs, 3u, &last) == 1u && msgs[0].type == KPNP_MSG_HELLO);
	open_server();
	start(&g, 0u);
	kpnp_dg_close(&g, 0u, NULL, 0u);
	kpnp_dg_stream(&g, 0u, 0u, hello_msg, sizeof hello_msg);
	TEST_CHECK(feed(&g, 10u) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_delivered(dl, s0).v == 0u);
}

/* REQ-CLOSE-016, REQ-CLOSE-014: a fault in a message of a stream, made whole by a STREAM message that stands before
   a CLOSE, comes first: the CLOSE after it is ignored (5.6). A good message before the CLOSE is handed up and the
   CLOSE stands. */
static void stream_fault_before_a_close_wins(void)
{
	kpnp_dg g;
	uint8_t bytes[16];
	size_t n = framed(bytes, KPNP_MSG_PAD, "\0", 1u);
	got msgs[3];
	kpnp_result last;

	open_server();
	start(&g, 0u);
	kpnp_dg_stream(&g, 0u, 0u, bytes, n);
	kpnp_dg_close(&g, 0u, "bye", 3u);
	TEST_CHECK(feed(&g, 10u) == KPNP_E_PROTOCOL);
	TEST_CHECK(take_all(msgs, 3u, &last) == 0u && last == KPNP_EMPTY);
	TEST_CHECK(ended_as(KPNP_DCAUSE_PROTOCOL, KPNP_CLOSE_PROTOCOL, KPNP_DIAG_WRONG_PLACE));
	TEST_CHECK(dl->state == KPNP_DSTATE_CLOSING && dl->tx_close_left == KPNP_DELIVERY_CLOSE_COPIES);
	open_server();
	start(&g, 0u);
	kpnp_dg_stream(&g, 0u, 0u, hello_msg, sizeof hello_msg);
	kpnp_dg_close(&g, 0u, "bye", 3u);
	TEST_CHECK(feed(&g, 10u) == KPNP_OK);
	TEST_CHECK(take_all(msgs, 3u, &last) == 1u && last == KPNP_EMPTY && msgs[0].type == KPNP_MSG_HELLO);
	TEST_CHECK(ended_as(KPNP_DCAUSE_PEER, 0u, 0u));
}

/* ---- a fault ends the reading of its datagram: every combination (5.6, 6.2, 6.4) ----

   5.6: "A protocol error ends the reading of its datagram ...: the receiver ignores the messages after the fault, a
   CLOSE among them included". 6.4: a receiver reads each message of a stream as soon as its bytes are delivered,
   and several STREAM messages of a datagram are read in the order they stand; 6.2: the messages of a stream follow
   one another in its bytes. So a message of a stream is read where the STREAM message that delivers its last byte
   stands, after the stream's messages before it: those come before a fault in it, and so do the direct messages
   and the stream messages of the STREAM messages that stand before it. Nothing after the fault is handed up. */

/* A fault in a stream message made whole by a STREAM message: the direct message before that STREAM message and the
   stream message before the faulty one are handed up; the stream message after it, the direct message after the
   STREAM message and the CLOSE are not. */
static void stream_fault_stops_the_direct_messages_after_it(void)
{
	kpnp_dg g;
	uint8_t bytes[64];
	size_t n = framed(bytes, KPNP_MSG_HELLO, "\1\1\1", 3u);
	got msgs[6];
	kpnp_result last;

	n += framed(bytes + n, KPNP_MSG_PAD, "p", 1u);
	n += framed(bytes + n, KPNP_MSG_PARAM, "\2", 1u);
	open_server();
	start(&g, 0u);
	kpnp_dg_msg(&g, KPNP_MSG_INPUT, "a", 1u);
	kpnp_dg_stream(&g, 0u, 0u, bytes, n);
	kpnp_dg_msg(&g, KPNP_MSG_INPUT, "b", 1u);
	kpnp_dg_close(&g, 0u, "bye", 3u);
	TEST_CHECK(feed(&g, 10u) == KPNP_E_PROTOCOL);
	TEST_CHECK(take_all(msgs, 6u, &last) == 2u && last == KPNP_EMPTY);
	TEST_CHECK(msgs[0].type == KPNP_MSG_INPUT && msgs[0].body[0] == 'a');
	TEST_CHECK(msgs[1].type == KPNP_MSG_HELLO && msgs[1].place == KPNP_PLACE_S0);
	TEST_CHECK(closed_for(KPNP_DIAG_WRONG_PLACE, 0u));
}

/* A client receives both streams. The fault is in stream 0, made whole by the second STREAM message: the stream 1
   message of the first STREAM message and the direct messages before the second come first and are handed up, in
   the order they were read; the direct message and the stream 1 bytes after it are not read (D of stream 1 stays
   where the first left it). */
static void stream_fault_among_two_streams(void)
{
	kpnp_dg g;
	uint8_t s1a[16];
	uint8_t s1b[16];
	uint8_t s0[32];
	size_t n1a = framed(s1a, KPNP_MSG_FILEDATA, "f", 1u);
	size_t n1b = framed(s1b, KPNP_MSG_FILEDATA, "g", 1u);
	size_t n0 = framed(s0, KPNP_MSG_HELLO, "\1\1\1", 3u);
	got msgs[8];
	kpnp_result last;

	n0 += framed(s0 + n0, KPNP_MSG_INPUT, "i", 1u);
	open_client();
	start(&g, 3u);
	kpnp_dg_msg(&g, KPNP_MSG_EVENT, "a", 1u);
	kpnp_dg_stream(&g, 1u, 0u, s1a, n1a);
	kpnp_dg_msg(&g, KPNP_MSG_EVENT, "b", 1u);
	kpnp_dg_stream(&g, 0u, 0u, s0, n0);
	kpnp_dg_msg(&g, KPNP_MSG_EVENT, "c", 1u);
	kpnp_dg_stream(&g, 1u, n1a, s1b, n1b);
	TEST_CHECK(feed(&g, 10u) == KPNP_E_PROTOCOL);
	TEST_CHECK(take_all(msgs, 8u, &last) == 4u && last == KPNP_EMPTY);
	TEST_CHECK(msgs[0].type == KPNP_MSG_EVENT && msgs[0].body[0] == 'a');
	TEST_CHECK(msgs[1].type == KPNP_MSG_FILEDATA && msgs[1].stream == 1u && msgs[1].body[0] == 'f');
	TEST_CHECK(msgs[2].type == KPNP_MSG_EVENT && msgs[2].body[0] == 'b');
	TEST_CHECK(msgs[3].type == KPNP_MSG_HELLO && msgs[3].stream == 0u);
	TEST_CHECK(kpnp_delivery_delivered(dl, kpnp_stream_id_of(1u)).v == n1a);
	TEST_CHECK(closed_for(KPNP_DIAG_WRONG_SIDE, 3u));
}

/* A faulty stream message begun in one datagram and made whole by the next: the fault stands where the second
   datagram's STREAM message does, so the direct message before it is handed up and the one after it is not. */
static void stream_fault_made_whole_by_a_later_datagram(void)
{
	kpnp_dg g;
	uint8_t bytes[16];
	size_t n = framed(bytes, KPNP_MSG_CLOSE, "\0abc", 4u);
	got msgs[4];
	kpnp_result last;

	open_server();
	start(&g, 0u);
	kpnp_dg_stream(&g, 0u, 0u, bytes, 3u);
	kpnp_dg_msg(&g, KPNP_MSG_INPUT, "z", 1u);
	TEST_CHECK(feed(&g, 10u) == KPNP_OK);
	TEST_CHECK(take_all(msgs, 4u, &last) == 1u && last == KPNP_EMPTY && msgs[0].body[0] == 'z');
	start(&g, 1u);
	kpnp_dg_msg(&g, KPNP_MSG_INPUT, "a", 1u);
	kpnp_dg_stream(&g, 0u, 3u, bytes + 3, n - 3u);
	kpnp_dg_msg(&g, KPNP_MSG_INPUT, "b", 1u);
	TEST_CHECK(feed(&g, 20u) == KPNP_E_PROTOCOL);
	TEST_CHECK(take_all(msgs, 4u, &last) == 1u && last == KPNP_EMPTY && msgs[0].body[0] == 'a');
	TEST_CHECK(ended_as(KPNP_DCAUSE_PROTOCOL, KPNP_CLOSE_PROTOCOL, KPNP_DIAG_WRONG_PLACE));
}

/* A fault in a direct message: the stream message of the STREAM message before it is handed up; the stream message
   the STREAM message after it would make whole, and the direct message after it, are not. */
static void direct_fault_between_stream_messages(void)
{
	kpnp_dg g;
	uint8_t bytes[32];
	size_t n = framed(bytes, KPNP_MSG_HELLO, "\1\1\1", 3u);
	size_t first = n;
	got msgs[4];
	kpnp_result last;

	n += framed(bytes + n, KPNP_MSG_PARAM, "\2", 1u);
	open_server();
	start(&g, 0u);
	kpnp_dg_stream(&g, 0u, 0u, bytes, first);
	kpnp_dg_msg(&g, KPNP_MSG_SNAP, "x", 1u);
	kpnp_dg_stream(&g, 0u, first, bytes + first, n - first);
	kpnp_dg_msg(&g, KPNP_MSG_INPUT, "b", 1u);
	TEST_CHECK(feed(&g, 10u) == KPNP_E_PROTOCOL);
	TEST_CHECK(take_all(msgs, 4u, &last) == 1u && last == KPNP_EMPTY && msgs[0].type == KPNP_MSG_HELLO);
	TEST_CHECK(kpnp_delivery_delivered(dl, kpnp_stream_id_of(0u)).v == first);
	TEST_CHECK(closed_for(KPNP_DIAG_WRONG_SIDE, 0u));
}

/* A fault of a STREAM message itself (a byte at D + W): the direct message before it is handed up, the one after it
   is not. */
static void stream_window_fault_stops_what_follows(void)
{
	kpnp_dg g;
	got msgs[4];
	kpnp_result last;

	open_server();
	start(&g, 0u);
	kpnp_dg_msg(&g, KPNP_MSG_INPUT, "a", 1u);
	kpnp_dg_stream(&g, 0u, 4096u, "x", 1u);
	kpnp_dg_msg(&g, KPNP_MSG_INPUT, "b", 1u);
	TEST_CHECK(feed(&g, 10u) == KPNP_E_PROTOCOL);
	TEST_CHECK(take_all(msgs, 4u, &last) == 1u && last == KPNP_EMPTY && msgs[0].body[0] == 'a');
	TEST_CHECK(closed_for(KPNP_DIAG_STREAM_WINDOW, 0u));
}

/* A CLOSE before a STREAM message that would make a faulty message whole: the CLOSE takes effect where it stands and
   the STREAM message is not read, so there is no fault. */
static void close_before_a_stream_fault_stands(void)
{
	kpnp_dg g;
	uint8_t bytes[16];
	size_t n = framed(bytes, KPNP_MSG_PAD, "p", 1u);
	got msgs[2];
	kpnp_result last;

	open_server();
	start(&g, 0u);
	kpnp_dg_msg(&g, KPNP_MSG_INPUT, "a", 1u);
	kpnp_dg_close(&g, 0u, "bye", 3u);
	kpnp_dg_stream(&g, 0u, 0u, bytes, n);
	TEST_CHECK(feed(&g, 10u) == KPNP_OK);
	TEST_CHECK(take_all(msgs, 2u, &last) == 1u && last == KPNP_EMPTY && msgs[0].body[0] == 'a');
	TEST_CHECK(ended_as(KPNP_DCAUSE_PEER, 0u, 0u) && dl->diag_counts[KPNP_DIAG_WRONG_PLACE] == 0u);
	TEST_CHECK(kpnp_delivery_delivered(dl, kpnp_stream_id_of(0u)).v == 0u);
}

/* 6.4: the bytes of one datagram in several STREAM messages: a sender that keeps its rule (no byte at U + W or
   beyond) never makes the stream refuse a byte below D + W for want of room. Bytes past C + W + KPNP_MTU_MAX, where
   C is D as the datagram found it, are at U + W or beyond (U <= that D): a protocol error, and the stream messages
   made whole before it are still taken. Window 65536, max_message 4096: 8000 bytes of 10-byte messages held out of
   order, then one datagram fills the hole and sends a byte beyond. */
static void bytes_past_what_the_peer_may_send(void)
{
	static uint8_t stream[8000];
	kpnp_dg g;
	got msgs[1];
	kpnp_result last;
	size_t i;

	for (i = 0u; i < sizeof stream; i += 10u) {
		(void)framed(stream + i, 44u, "12345678", 8u);
	}
	open_side(KPNP_FROM_SERVER, 65536u, 4096u);
	for (i = 0u; i < 4u; i++) {
		size_t from = i == 0u ? 1u : i * 2000u;

		start(&g, (uint16_t)i);
		kpnp_dg_stream(&g, 0u, from, stream + from, (i + 1u) * 2000u - from);
		TEST_CHECK(feed(&g, 10u + i) == KPNP_OK);
		TEST_CHECK(take_all(msgs, 1u, &last) == 0u && last == KPNP_EMPTY);
	}
	TEST_CHECK(kpnp_delivery_delivered(dl, kpnp_stream_id_of(0u)).v == 0u);
	start(&g, 4u);
	kpnp_dg_stream(&g, 0u, 0u, stream, 1u);
	kpnp_dg_stream(&g, 0u, 8000u + 65536u - 10u, "abcdefghij", 10u);
	TEST_CHECK(feed(&g, 20u) == KPNP_E_PROTOCOL);
	TEST_CHECK(kpnp_delivery_delivered(dl, kpnp_stream_id_of(0u)).v == 8000u);
	TEST_CHECK(take_all(msgs, 1u, &last) == 0u && last == KPNP_EMPTY);
	TEST_CHECK(ended_as(KPNP_DCAUSE_PROTOCOL, KPNP_CLOSE_PROTOCOL, KPNP_DIAG_STREAM_WINDOW));
}

/* The caller takes every message of a datagram before it gives the next: a datagram given while one is left, even one
   the rules skip, is KPNP_E_STATE and changes nothing; once they are taken it is received. */
static void a_datagram_waits_for_the_last_ones_messages(void)
{
	kpnp_dg g;
	kpnp_dg h;
	uint8_t bytes[16];
	size_t n = framed(bytes, 44u, "s", 1u);
	got msgs[2];
	kpnp_result last;

	open_server();
	start(&g, 0u);
	kpnp_dg_msg(&g, KPNP_MSG_INPUT, "a", 1u);
	TEST_CHECK(feed(&g, 10u) == KPNP_OK);
	start(&h, 1u);
	kpnp_dg_msg(&h, KPNP_MSG_SNAP, "x", 1u);
	TEST_CHECK(feed(&h, 20u) == KPNP_E_STATE);
	TEST_CHECK(dl->counts.datagrams_received == 1u && dl->counts.datagrams_discarded == 0u && open_still());
	TEST_CHECK(kpnp_ackwin_classify(dl->ack, kpnp_seq16_of(1u)) != KPNP_RX_DUPLICATE);
	TEST_CHECK(take_all(msgs, 2u, &last) == 1u && last == KPNP_EMPTY && msgs[0].body[0] == 'a');
	start(&g, 2u);
	kpnp_dg_stream(&g, 0u, 0u, bytes, n);
	TEST_CHECK(feed(&g, 30u) == KPNP_OK);
	TEST_CHECK(feed(&h, 40u) == KPNP_E_STATE);
	TEST_CHECK(take_all(msgs, 2u, &last) == 0u && last == KPNP_EMPTY);
	TEST_CHECK(feed(&h, 50u) == KPNP_E_PROTOCOL);
}

/* The bytes n on stream 0 at off in the datagram seq (given at 100 + 10 * seq), while messages of the one before
   wait: whether delivery can carry it, and what it then makes of it (KPNP_E_STATE: nothing). */
static kpnp_result carry(uint16_t seq, uint64_t off, const uint8_t *bytes, size_t n, bool *can)
{
	kpnp_dg g;

	start(&g, seq);
	kpnp_dg_stream(&g, 0u, off, bytes, n);
	*can = kpnp_delivery_can_carry(dl, kpnp_dg_span(&g));
	return feed(&g, 100u + 10u * seq);
}

/* 6.4, REQ-STREAM-006: a datagram of stream bytes alone, given while stream messages of the one before wait, is
   carried: received, its messages handed up after the waiting ones, each with the sequence of the datagram that made
   it whole. While a direct message waits it is refused (KPNP_E_STATE, nothing changes). */
static void a_stream_datagram_is_carried_beside_waiting_ones(void)
{
	uint8_t bytes[64];
	size_t n = framed(bytes, KPNP_MSG_PARAM, "a", 1u);
	uint64_t off;
	kpnp_delivery_msg m;
	kpnp_dg g;
	got msgs[4];
	kpnp_result last;
	bool can = false;

	open_server();
	n += framed(bytes + n, KPNP_MSG_PARAM, "b", 1u);
	TEST_CHECK(carry(0u, 0u, bytes, n, &can) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_next(dl, &m) == KPNP_OK && m.body.p[0] == 'a');
	off = n;
	n = framed(bytes, KPNP_MSG_PARAM, "c", 1u);
	TEST_CHECK(carry(1u, off, bytes, n, &can) == KPNP_OK && can);
	TEST_CHECK(kpnp_delivery_next(dl, &m) == KPNP_OK && m.body.p[0] == 'b' && m.seq.v == 65536u);
	TEST_CHECK(kpnp_delivery_next(dl, &m) == KPNP_OK && m.body.p[0] == 'c' && m.seq.v == 65537u);
	TEST_CHECK(kpnp_delivery_next(dl, &m) == KPNP_EMPTY);
	off += n;
	start(&g, 2u);
	kpnp_dg_msg(&g, KPNP_MSG_INPUT, "i", 1u);
	TEST_CHECK(feed(&g, 120u) == KPNP_OK);
	n = framed(bytes, KPNP_MSG_PARAM, "d", 1u);
	TEST_CHECK(carry(3u, off, bytes, n, &can) == KPNP_E_STATE && !can);
	TEST_CHECK(take_all(msgs, 4u, &last) == 1u && msgs[0].type == KPNP_MSG_INPUT);
	TEST_CHECK(carry(3u, off, bytes, n, &can) == KPNP_OK);
	TEST_CHECK(take_all(msgs, 4u, &last) == 1u && msgs[0].body[0] == 'd');
}

/* 6.4, REQ-STREAM-014: beside a whole message that waits, a datagram is carried only within what the stream holds:
   the message buffer and one datagram's bytes (4116 + 1392 here, less the 4003 bytes waiting), and not when it also
   holds a message for the session. The bytes after the message waiting begin another such message. */
static void a_carried_datagram_stays_within_the_stream(void)
{
	static uint8_t big[4000];
	uint8_t bytes[4096];
	size_t n;
	kpnp_delivery_msg m;
	kpnp_dg g;
	bool can = false;

	open_server();
	n = framed(bytes, KPNP_MSG_PARAM, big, sizeof big);
	TEST_CHECK(n == 4003u && carry(0u, 0u, bytes, n, &can) == KPNP_OK);
	start(&g, 1u);
	kpnp_dg_stream(&g, 0u, n, bytes, 10u);
	kpnp_dg_msg(&g, KPNP_MSG_INPUT, "j", 1u);
	TEST_CHECK(!kpnp_delivery_can_carry(dl, kpnp_dg_span(&g)) && feed(&g, 110u) == KPNP_E_STATE);
	TEST_CHECK(carry(1u, n, bytes, 1506u, &can) == KPNP_E_STATE && !can);
	TEST_CHECK(carry(1u, n, bytes, 1505u, &can) == KPNP_OK && can);
	TEST_CHECK(kpnp_delivery_delivered(dl, kpnp_stream_id_of(0u)).v == n + 1505u);
	TEST_CHECK(kpnp_delivery_next(dl, &m) == KPNP_OK && m.body.n == sizeof big && m.seq.v == 65536u);
	TEST_CHECK(kpnp_delivery_next(dl, &m) == KPNP_EMPTY && open_still());
}

/* The next message is of type t, its first body byte b (0: any) and its datagram seq + 65536. */
static bool next_is(uint64_t t, uint8_t b, uint64_t seq)
{
	kpnp_delivery_msg m;

	if (kpnp_delivery_next(dl, &m) != KPNP_OK || m.type.v != t || m.seq.v != 65536u + seq) {
		return false;
	}
	return b == 0u || (m.body.n > 0u && m.body.p[0] == b);
}

/* A STREAM message on stream s at *off of one PARAM message whose body is the byte b, added to g; *off moves on. */
static void param_at(kpnp_dg *g, uint64_t s, uint64_t *off, uint8_t b)
{
	uint8_t bytes[8];
	size_t n = framed(bytes, KPNP_MSG_PARAM, &b, 1u);

	kpnp_dg_stream(g, s, *off, bytes, n);
	*off += n;
}

/* 6.4: a run taken in part with a whole step waiting behind it (the record moves it to the front), and two more
   datagrams carried in turn: every message comes in the order of its bytes with the sequence of the datagram that
   made it whole. */
static void three_carried_datagrams_keep_order_and_seq(void)
{
	uint8_t bytes[16];
	uint64_t off = 0u;
	size_t n = framed(bytes, KPNP_MSG_PARAM, "a", 1u);
	kpnp_dg g;

	open_server();
	n += framed(bytes + n, KPNP_MSG_PARAM, "b", 1u);
	start(&g, 0u);
	kpnp_dg_stream(&g, 0u, off, bytes, n);
	off += n;
	param_at(&g, 0u, &off, 'c');
	TEST_CHECK(feed(&g, 10u) == KPNP_OK);
	TEST_CHECK(next_is(KPNP_MSG_PARAM, 'a', 0u)); /* b left in the run, c's step waits behind it */
	start(&g, 1u);
	param_at(&g, 0u, &off, 'd');
	TEST_CHECK(kpnp_delivery_can_carry(dl, kpnp_dg_span(&g)) && feed(&g, 20u) == KPNP_OK);
	TEST_CHECK(next_is(KPNP_MSG_PARAM, 'b', 0u) && next_is(KPNP_MSG_PARAM, 'c', 0u));
	start(&g, 2u);
	param_at(&g, 0u, &off, 'e');
	TEST_CHECK(kpnp_delivery_can_carry(dl, kpnp_dg_span(&g)) && feed(&g, 30u) == KPNP_OK);
	TEST_CHECK(next_is(KPNP_MSG_PARAM, 'd', 1u) && next_is(KPNP_MSG_PARAM, 'e', 2u));
	TEST_CHECK(!kpnp_delivery_has_untaken(dl));
}

/* 6.4: bytes held beyond a hole count against what is carried: a whole message of 3003 bytes waits and 300 bytes of
   the next are held past a hole of 100, so 4116 + 1392 - 3003 - 300 = 2205 bytes fit, not 2206. */
static void held_bytes_count_against_the_carry(void)
{
	static uint8_t big[4000];
	static uint8_t bytes[4096];
	static uint8_t after[4096];
	size_t n = framed(bytes, KPNP_MSG_PARAM, big, 3000u);
	bool can = false;
	kpnp_dg g;

	open_server();
	(void)framed(after, KPNP_MSG_PARAM, big, sizeof big); /* the next message, part of which is held */
	start(&g, 0u);
	kpnp_dg_stream(&g, 0u, 0u, bytes, n);
	kpnp_dg_stream(&g, 0u, n + 100u, after + 100, 300u);
	TEST_CHECK(n == 3003u && feed(&g, 10u) == KPNP_OK);
	TEST_CHECK(carry(1u, n, after, 2206u, &can) == KPNP_E_STATE && !can);
	TEST_CHECK(carry(1u, n, after, 2205u, &can) == KPNP_OK && can);
	TEST_CHECK(kpnp_delivery_delivered(dl, kpnp_stream_id_of(0u)).v == n + 2205u);
	TEST_CHECK(next_is(KPNP_MSG_PARAM, 0u, 0u) && !kpnp_delivery_has_untaken(dl) && open_still());
}

/* 5.6: a carried datagram that ends in CLOSE: the waiting messages, then its own before the CLOSE, then the end
   with the peer's reason; nothing more is carried. */
static void close_in_carried_datagram(void)
{
	uint64_t off = 0u;
	kpnp_dg g;

	open_server();
	start(&g, 0u);
	param_at(&g, 0u, &off, 'a');
	param_at(&g, 0u, &off, 'b');
	TEST_CHECK(feed(&g, 10u) == KPNP_OK && next_is(KPNP_MSG_PARAM, 'a', 0u));
	start(&g, 1u);
	param_at(&g, 0u, &off, 'c');
	kpnp_dg_close(&g, 4u, "x", 1u);
	TEST_CHECK(kpnp_delivery_can_carry(dl, kpnp_dg_span(&g)) && feed(&g, 20u) == KPNP_OK);
	TEST_CHECK(ended_as(KPNP_DCAUSE_PEER, 4u, 0u));
	start(&g, 2u);
	param_at(&g, 0u, &off, 'd');
	TEST_CHECK(!kpnp_delivery_can_carry(dl, kpnp_dg_span(&g)));
	TEST_CHECK(next_is(KPNP_MSG_PARAM, 'b', 0u) && next_is(KPNP_MSG_PARAM, 'c', 1u));
	TEST_CHECK(!kpnp_delivery_has_untaken(dl));
}

/* 5.6, 6.4: a carried datagram whose second STREAM message passes D + W: the waiting messages and the first STREAM
   message's are still handed up, the connection closes with reason 1, and nothing more is carried. */
static void fault_in_carried_datagram(void)
{
	uint64_t off = 0u;
	uint64_t past = 4096u + 100u;
	kpnp_dg g;

	open_server();
	start(&g, 0u);
	param_at(&g, 0u, &off, 'a');
	param_at(&g, 0u, &off, 'b');
	TEST_CHECK(feed(&g, 10u) == KPNP_OK && next_is(KPNP_MSG_PARAM, 'a', 0u));
	start(&g, 1u);
	param_at(&g, 0u, &off, 'c');
	param_at(&g, 0u, &past, 'z');
	TEST_CHECK(kpnp_delivery_can_carry(dl, kpnp_dg_span(&g)) && feed(&g, 20u) == KPNP_E_PROTOCOL);
	TEST_CHECK(ended_as(KPNP_DCAUSE_PROTOCOL, KPNP_CLOSE_PROTOCOL, KPNP_DIAG_STREAM_WINDOW));
	start(&g, 2u);
	param_at(&g, 0u, &off, 'd');
	TEST_CHECK(!kpnp_delivery_can_carry(dl, kpnp_dg_span(&g)) && feed(&g, 30u) == KPNP_E_STATE);
	TEST_CHECK(next_is(KPNP_MSG_PARAM, 'b', 0u) && next_is(KPNP_MSG_PARAM, 'c', 1u));
	TEST_CHECK(!kpnp_delivery_has_untaken(dl));
}

/* g: a datagram of sequence seq with steps STREAM messages, each making one PARAM whole. */
static void steps_dg(kpnp_dg *g, uint16_t seq, size_t steps, uint64_t *off)
{
	size_t i;

	start(g, seq);
	for (i = 0u; i < steps; i++) {
		param_at(g, 0u, off, 'p');
	}
}

/* Takes every message there is; how many. */
static size_t take_count(void)
{
	kpnp_delivery_msg m;
	size_t n = 0u;

	while (kpnp_delivery_next(dl, &m) == KPNP_OK) {
		n++;
	}
	return n;
}

/* Refused, and nothing changes: messages waiting beyond the record of steps, and the record full (KPNP_DELIVERY_STEPS
   - 1 steps waiting, and two more); one more fits. */
static void carry_refused_past_the_record(void)
{
	uint64_t off = 0u;
	uint64_t at;
	kpnp_dg g;
	kpnp_dg h;

	open_server();
	steps_dg(&g, 0u, KPNP_DELIVERY_STEPS + 1u, &off);
	TEST_CHECK(feed(&g, 10u) == KPNP_OK && next_is(KPNP_MSG_PARAM, 'p', 0u));
	steps_dg(&h, 1u, 1u, &off);
	TEST_CHECK(!kpnp_delivery_can_carry(dl, kpnp_dg_span(&h)) && feed(&h, 20u) == KPNP_E_STATE);
	TEST_CHECK(take_count() == KPNP_DELIVERY_STEPS && open_still());
	open_server();
	off = 0u;
	steps_dg(&g, 0u, KPNP_DELIVERY_STEPS, &off);
	TEST_CHECK(feed(&g, 10u) == KPNP_OK && next_is(KPNP_MSG_PARAM, 'p', 0u));
	at = off;
	steps_dg(&h, 1u, 2u, &off);
	TEST_CHECK(!kpnp_delivery_can_carry(dl, kpnp_dg_span(&h)) && feed(&h, 20u) == KPNP_E_STATE);
	off = at;
	steps_dg(&h, 1u, 1u, &off);
	TEST_CHECK(kpnp_delivery_can_carry(dl, kpnp_dg_span(&h)) && feed(&h, 20u) == KPNP_OK);
	TEST_CHECK(take_count() == KPNP_DELIVERY_STEPS && open_still());
}

/* 5.1, 5.3, 6.2, 6.4: refused before anything is read, counting nothing: another identifier, a sequence received
   before or more than 32 below the highest, a framing fault, and a STREAM message for stream 1, which a server does
   not receive. */
static void carry_refused_for_a_datagram_not_received(void)
{
	uint64_t off = 0u;
	uint64_t one = 0u;
	kpnp_dg g;

	open_server();
	start(&g, 100u);
	param_at(&g, 0u, &off, 'a');
	param_at(&g, 0u, &off, 'b');
	TEST_CHECK(feed(&g, 10u) == KPNP_OK && next_is(KPNP_MSG_PARAM, 'a', 100u));
	kpnp_dg_start(&g, CONN ^ 1u, 101u);
	param_at(&g, 0u, &off, 'c');
	TEST_CHECK(!kpnp_delivery_can_carry(dl, kpnp_dg_span(&g)));
	start(&g, 100u);
	param_at(&g, 0u, &off, 'c');
	TEST_CHECK(!kpnp_delivery_can_carry(dl, kpnp_dg_span(&g)));
	start(&g, 60u);
	param_at(&g, 0u, &off, 'c');
	TEST_CHECK(!kpnp_delivery_can_carry(dl, kpnp_dg_span(&g)));
	start(&g, 101u);
	kpnp_dg_raw(&g, "\x01\x7f", 2u);
	TEST_CHECK(!kpnp_delivery_can_carry(dl, kpnp_dg_span(&g)));
	start(&g, 101u);
	param_at(&g, 1u, &one, 'c');
	TEST_CHECK(!kpnp_delivery_can_carry(dl, kpnp_dg_span(&g)));
	TEST_CHECK(dl->counts.datagrams_received == 1u && dl->counts.datagrams_discarded == 0u);
	TEST_CHECK(next_is(KPNP_MSG_PARAM, 'b', 100u) && open_still());
}

/* 6.4: on a client, bytes of the server's stream 1 are carried beside waiting messages of stream 0 and come after
   them, in place S1. */
static void stream1_carried_beside_stream0(void)
{
	uint64_t off = 0u;
	uint8_t bytes[8];
	size_t n = framed(bytes, KPNP_MSG_FILEDATA, "f", 1u);
	kpnp_delivery_msg m;
	kpnp_dg g;

	open_client();
	start(&g, 0u);
	param_at(&g, 0u, &off, 'a');
	param_at(&g, 0u, &off, 'b');
	TEST_CHECK(feed(&g, 10u) == KPNP_OK && next_is(KPNP_MSG_PARAM, 'a', 0u));
	start(&g, 1u);
	kpnp_dg_stream(&g, 1u, 0u, bytes, n);
	TEST_CHECK(kpnp_delivery_can_carry(dl, kpnp_dg_span(&g)) && feed(&g, 20u) == KPNP_OK);
	TEST_CHECK(next_is(KPNP_MSG_PARAM, 'b', 0u));
	TEST_CHECK(kpnp_delivery_next(dl, &m) == KPNP_OK && m.type.v == KPNP_MSG_FILEDATA && m.place == KPNP_PLACE_S1);
	TEST_CHECK(m.stream.v == 1u && m.seq.v == 65537u && kpnp_delivery_next(dl, &m) == KPNP_EMPTY);
}

/* REQ-CLOSE-008: for five seconds after the end, and after it, a datagram of the connection is discarded and has no
   effect: nothing is recorded. */
static void datagrams_after_the_end_are_discarded(void)
{
	kpnp_dg g;
	kpnp_delivery_end_info e;

	open_server();
	start(&g, 0u);
	kpnp_dg_close(&g, 0u, NULL, 0u);
	TEST_CHECK(feed(&g, 1000000u) == KPNP_OK);
	start(&g, 1u);
	TEST_CHECK(feed(&g, 1000000u + 4999999u) == KPNP_E_CLOSED);
	start(&g, 2u);
	kpnp_dg_stream(&g, 0u, 0u, hello_msg, sizeof hello_msg);
	TEST_CHECK(feed(&g, 1000000u + 5000001u) == KPNP_E_CLOSED);
	TEST_CHECK(dl->counts.datagrams_discarded == 2u && dl->counts.datagrams_received == 1u);
	TEST_CHECK(dl->diag_counts[KPNP_DIAG_AFTER_CLOSE] == 2u);
	TEST_CHECK(kpnp_ackwin_classify(dl->ack, kpnp_seq16_of(1u)) != KPNP_RX_DUPLICATE);
	TEST_CHECK(kpnp_delivery_delivered(dl, kpnp_stream_id_of(0u)).v == 0u);
	TEST_CHECK(kpnp_delivery_end(dl, &e) == KPNP_OK && e.cause == KPNP_DCAUSE_PEER);
}

/* Time never goes backwards: an earlier now is KPNP_E_INVALID and changes nothing. */
static void now_going_back_is_invalid(void)
{
	kpnp_dg g;

	open_server();
	start(&g, 0u);
	TEST_CHECK(feed(&g, 1000u) == KPNP_OK);
	start(&g, 1u);
	TEST_CHECK(feed(&g, 999u) == KPNP_E_INVALID);
	TEST_CHECK(dl->counts.datagrams_received == 1u && dl->counts.datagrams_discarded == 0u);
	TEST_CHECK(kpnp_ackwin_classify(dl->ack, kpnp_seq16_of(1u)) != KPNP_RX_DUPLICATE);
	TEST_CHECK(feed(&g, 1000u) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_datagram(dl, NO_BYTES, AT(1000u)) == KPNP_DISCARDED);
	TEST_CHECK(kpnp_delivery_datagram(dl, kpnp_span_of(NULL, 1u), AT(1000u)) == KPNP_E_INVALID);
}

/* ---- the rules of 6.4 and 6.2 at delivery ---- */

typedef struct fault_row {
	const char *what;
	kpnp_reg_from side;
	uint64_t stream;
	uint64_t off;
	size_t n;
	uint32_t diag;
} fault_row;

/* REQ-STREAM-008, -009, -010, -011, -013, -015: a STREAM message that the receiver cannot take. Window 4096. */
static const fault_row fault_rows[] = {
	{"a byte at D + W", KPNP_FROM_SERVER, 0u, 4096u, 1u, KPNP_DIAG_STREAM_WINDOW},
	{"bytes from below D + W to past it", KPNP_FROM_SERVER, 0u, 4090u, 10u, KPNP_DIAG_STREAM_WINDOW},
	{"the client's stream 1", KPNP_FROM_SERVER, 1u, 0u, 1u, KPNP_DIAG_STREAM_UNKNOWN},
	{"stream 2 at a server", KPNP_FROM_SERVER, 2u, 0u, 1u, KPNP_DIAG_STREAM_UNKNOWN},
	{"stream 2 at a client", KPNP_FROM_CLIENT, 2u, 0u, 1u, KPNP_DIAG_STREAM_UNKNOWN},
	{"no byte, a stream that does not exist", KPNP_FROM_SERVER, 7u, 0u, 0u, KPNP_DIAG_STREAM_UNKNOWN},
	{"no byte, the client's stream 1", KPNP_FROM_SERVER, 1u, 0u, 0u, KPNP_DIAG_STREAM_UNKNOWN},
	{"an end past 2^64 - 1", KPNP_FROM_SERVER, 0u, UINT64_MAX, 1u, KPNP_DIAG_STREAM_END},
	{"an end past 2^64 - 1, stream 1 at a client", KPNP_FROM_CLIENT, 1u, UINT64_MAX - 2u, 4u, KPNP_DIAG_STREAM_END},
};

static void stream_message_faults_close_with_reason_one(void)
{
	size_t i;

	for (i = 0u; i < COUNT_OF(fault_rows); i++) {
		const fault_row *row = &fault_rows[i];
		kpnp_dg g;
		uint8_t bytes[16];

		memset(bytes, 0xAA, sizeof bytes);
		open_side(row->side, 4096u, 4096u);
		start(&g, 6u);
		kpnp_dg_stream(&g, row->stream, row->off, bytes, row->n);
		TEST_CHECK_(feed(&g, 100u) == KPNP_E_PROTOCOL, "%s: a protocol error", row->what);
		TEST_CHECK_(closed_for(row->diag, 6u), "%s: closed with reason 1 and its code", row->what);
	}
}

/* REQ-STREAM-004, -014, -015: bytes below D + W are held in any order; several STREAM messages of a datagram are read
   in the order they stand; a message with no byte is accepted at any offset of a stream that exists. */
static void stream_messages_are_read_in_order(void)
{
	kpnp_dg g;
	got msgs[3];
	kpnp_result last;

	open_server();
	start(&g, 0u);
	kpnp_dg_stream(&g, 0u, 3u, hello_msg + 3, 2u);
	kpnp_dg_stream(&g, 0u, 0u, hello_msg, 3u);
	kpnp_dg_stream(&g, 0u, 123456u, NULL, 0u);
	TEST_CHECK(feed(&g, 10u) == KPNP_OK);
	TEST_CHECK(take_all(msgs, 3u, &last) == 1u && msgs[0].type == KPNP_MSG_HELLO);
	TEST_CHECK(kpnp_delivery_delivered(dl, kpnp_stream_id_of(0u)).v == 5u);
	start(&g, 1u);
	kpnp_dg_stream(&g, 0u, 0u, hello_msg, sizeof hello_msg);
	TEST_CHECK(feed(&g, 20u) == KPNP_OK);
	TEST_CHECK(take_all(msgs, 3u, &last) == 0u && kpnp_delivery_delivered(dl, kpnp_stream_id_of(0u)).v == 5u);
}

/* REQ-FRAME-004, REQ-INT-005: a message in a stream longer than max_message is a protocol error as soon as its length
   is read, without its body: the reading of the datagram ends at the STREAM message that delivered the length, so
   the direct message after it is not handed up (5.6); a length that is not the one accepted form is one too. */
static void stream_message_length_and_form(void)
{
	static const uint8_t too_long[] = {0x09, 0x88, 0x27};   /* length 5000 */
	static const uint8_t spare[] = {0x09, 0x80, 0x00};      /* length 0 with a spare byte */
	kpnp_dg g;
	got msgs[2];
	kpnp_result last;

	open_server();
	start(&g, 0u);
	kpnp_dg_msg(&g, KPNP_MSG_INPUT, "a", 1u);
	kpnp_dg_stream(&g, 0u, 0u, too_long, sizeof too_long);
	kpnp_dg_msg(&g, KPNP_MSG_INPUT, "b", 1u);
	TEST_CHECK(feed(&g, 10u) == KPNP_E_PROTOCOL);
	TEST_CHECK(take_all(msgs, 2u, &last) == 1u && last == KPNP_EMPTY && msgs[0].body[0] == 'a');
	TEST_CHECK(ended_as(KPNP_DCAUSE_PROTOCOL, KPNP_CLOSE_PROTOCOL, KPNP_DIAG_STREAM_MAX_MESSAGE));
	open_server();
	start(&g, 0u);
	kpnp_dg_stream(&g, 0u, 0u, spare, sizeof spare);
	TEST_CHECK(feed(&g, 10u) == KPNP_E_PROTOCOL);
	TEST_CHECK(take_all(msgs, 2u, &last) == 0u && last == KPNP_EMPTY);
	TEST_CHECK(ended_as(KPNP_DCAUSE_PROTOCOL, KPNP_CLOSE_PROTOCOL, KPNP_DIAG_STREAM_MALFORMED));
}

/* The first fault of a connection is the one it records. */
static void the_first_fault_wins(void)
{
	kpnp_dg g;

	open_server();
	start(&g, 0u);
	kpnp_dg_msg(&g, KPNP_MSG_SNAP, "x", 1u);
	TEST_CHECK(feed(&g, 10u) == KPNP_E_PROTOCOL);
	start(&g, 1u);
	kpnp_dg_msg(&g, KPNP_MSG_HELLO, "x", 1u);
	TEST_CHECK(feed(&g, 20u) == KPNP_E_CLOSED);
	TEST_CHECK(ended_as(KPNP_DCAUSE_PROTOCOL, KPNP_CLOSE_PROTOCOL, KPNP_DIAG_WRONG_SIDE));
}

/* Create: a connection is open with the limits of 4.5 for the peer, and refuses a configuration it cannot start. */
static void create_starts_open_with_the_pre_hello_limits(void)
{
	kpnp_delivery_end_info e;
	kpnp_delivery_config cfg;
	kpnp_delivery *d = NULL;

	open_server();
	TEST_CHECK(kpnp_delivery_end(dl, &e) == KPNP_E_STATE);
	TEST_CHECK(dl->peer.mtu == KPNP_PRE_HELLO_MTU && dl->peer.rate.v == KPNP_PRE_HELLO_RATE);
	TEST_CHECK(dl->peer.max_message == KPNP_PRE_HELLO_MESSAGE_BODY && dl->peer_known == 0u);
	TEST_CHECK(dl->tx[0] != NULL && dl->tx[1] != NULL && dl->rx[0] != NULL && dl->rx[1] == NULL);
	open_client();
	TEST_CHECK(dl->tx[0] != NULL && dl->tx[1] == NULL && dl->rx[0] != NULL && dl->rx[1] != NULL);
	TEST_CHECK(kpnp_delivery_delivered(dl, kpnp_stream_id_of(5u)).v == 0u);
	TEST_CHECK(kpnp_delivery_delivered(NULL, kpnp_stream_id_of(0u)).v == 0u);
	memset(&cfg, 0, sizeof cfg);
	TEST_CHECK(kpnp_delivery_create(&arena, &cfg, AT(0u), &d) == KPNP_E_INVALID && d == NULL);
}

/* ---- an extension's blocks (4.7) ---- */

/* 4.7: the blocks are judged whole before any is kept: NULL, a base below 64 or not a multiple of 32, and more than
   the side's extensions that need one are KPNP_E_INVALID with nothing changed; the blocks are given once. A side with
   no such extension takes none. */
static void ext_blocks_refusals(void)
{
	static const uint64_t bad_low[1] = {32u};
	static const uint64_t bad_odd[2] = {64u, 70u};
	static const uint64_t good[2] = {64u, 96u};
	static const uint64_t three[3] = {64u, 96u, 128u};

	open_blocks(KPNP_FROM_CLIENT, 2u);
	TEST_CHECK(kpnp_delivery_ext_blocks(NULL, good, 2u) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_ext_blocks(dl, NULL, 1u) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_ext_blocks(dl, bad_low, 1u) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_ext_blocks(dl, bad_odd, 2u) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_ext_blocks(dl, three, 3u) == KPNP_E_INVALID);
	TEST_CHECK(dl->ext_given == 0u && dl->ext_n == 0u && dl->ext_base[0] == 0u);
	TEST_CHECK(kpnp_delivery_ext_blocks(dl, good, 2u) == KPNP_OK && dl->ext_n == 2u && dl->ext_base[1] == 96u);
	TEST_CHECK(kpnp_delivery_ext_blocks(dl, good, 2u) == KPNP_E_STATE);
	open_blocks(KPNP_FROM_SERVER, 0u);
	TEST_CHECK(dl->ext_base == NULL);
	TEST_CHECK(kpnp_delivery_ext_blocks(dl, good, 1u) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_ext_blocks(dl, NULL, 0u) == KPNP_OK);
}

/* 4.7: the HELLO is acknowledged only once one was queued and its bytes acknowledged; NULL gives false, and the
   largest direct body of NULL is 0. */
static void hello_acked_before_a_hello(void)
{
	open_client();
	TEST_CHECK(!kpnp_delivery_hello_acked(dl) && !kpnp_delivery_hello_acked(NULL));
	TEST_CHECK(kpnp_delivery_direct_max_for(NULL, kpnp_msg_type_of(64u)) == 0u);
	TEST_CHECK(kpnp_delivery_direct_max_for(dl, kpnp_msg_type_of(64u)) == kpnp_delivery_direct_max(dl));
}

/* 4.7, 6.3: a datagram is judged, when it arrives and when its messages are handed up, by the blocks as they stood
   when it arrived. A server that learns its blocks after the stream message of a client's HELLO is handed up does not
   hand up the even type 64 it skipped on arrival, and hands up the INPUT after it. */
static void a_server_judges_a_datagram_by_its_arrival(void)
{
	static const uint64_t base[1] = {64u};
	kpnp_dg g;
	got msgs[3];
	kpnp_result last;

	open_blocks(KPNP_FROM_SERVER, 1u);
	start(&g, 0u);
	kpnp_dg_stream(&g, 0u, 0u, hello_msg, sizeof hello_msg);
	kpnp_dg_msg(&g, 64u, "e", 1u);
	kpnp_dg_msg(&g, KPNP_MSG_INPUT, "x", 1u);
	TEST_ASSERT(feed(&g, 10u) == KPNP_OK);
	TEST_ASSERT(take_all(msgs, 1u, &last) == 1u && msgs[0].type == KPNP_MSG_HELLO);
	TEST_ASSERT(kpnp_delivery_ext_blocks(dl, base, 1u) == KPNP_OK);
	TEST_CHECK(take_all(msgs, 3u, &last) == 1u && last == KPNP_EMPTY && msgs[0].type == KPNP_MSG_INPUT &&
	           msgs[0].body[0] == 'x');
	TEST_CHECK(!kpnp_delivery_has_untaken(dl));
	start(&g, 1u);
	kpnp_dg_msg(&g, 64u, "f", 1u); /* the next datagram arrives under the block */
	TEST_ASSERT(feed(&g, 20u) == KPNP_OK);
	TEST_CHECK(take_all(msgs, 3u, &last) == 1u && msgs[0].type == 64u && msgs[0].body[0] == 'f');
}

/* 4.7, 6.3: a client whose blocks were pending when a datagram arrived hands up every type of 64 and above of it,
   for its session to judge, even once the blocks are given, and nothing of it is left waiting; the next datagram is
   judged by the blocks: an even type in none is skipped, an odd one is a protocol error. */
static void a_pending_client_hands_up_what_it_read(void)
{
	static const uint64_t base[1] = {64u};
	kpnp_dg g;
	got msgs[3];
	kpnp_result last;

	open_blocks(KPNP_FROM_CLIENT, 1u);
	start(&g, 0u);
	kpnp_dg_stream(&g, 0u, 0u, hello_msg, sizeof hello_msg);
	kpnp_dg_msg(&g, 100u, "w", 1u);
	TEST_ASSERT(feed(&g, 10u) == KPNP_OK);
	TEST_ASSERT(take_all(msgs, 1u, &last) == 1u && msgs[0].type == KPNP_MSG_HELLO);
	TEST_ASSERT(kpnp_delivery_ext_blocks(dl, base, 1u) == KPNP_OK);
	TEST_CHECK(take_all(msgs, 3u, &last) == 1u && last == KPNP_EMPTY && msgs[0].type == 100u);
	TEST_CHECK(!kpnp_delivery_has_untaken(dl));
	start(&g, 1u);
	kpnp_dg_msg(&g, 100u, "v", 1u);
	kpnp_dg_msg(&g, 65u, "b", 1u);
	TEST_ASSERT(feed(&g, 20u) == KPNP_OK);
	TEST_CHECK(take_all(msgs, 3u, &last) == 1u && msgs[0].type == 65u);
	start(&g, 2u);
	kpnp_dg_msg(&g, 97u, "c", 1u);
	TEST_CHECK(feed(&g, 30u) == KPNP_E_PROTOCOL);
}

/* 4.7, 6.3: the pending state is the receiver's: a pending client may not send an odd type of no block it knows,
   and may once the block is given. */
static void pending_opens_no_send(void)
{
	static const uint64_t base[1] = {64u};

	open_blocks(KPNP_FROM_CLIENT, 1u);
	TEST_CHECK(kpnp_delivery_direct(dl, kpnp_msg_type_of(65u), kpnp_span_of("a", 1u), AT(1000000u)) ==
	           KPNP_E_INVALID);
	TEST_ASSERT(kpnp_delivery_ext_blocks(dl, base, 1u) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_direct(dl, kpnp_msg_type_of(65u), kpnp_span_of("a", 1u), AT(1000000u)) == KPNP_OK);
}

TEST_LIST = {
	{ "receive_order_table", receive_order_table },
	{ "received_datagram_is_recorded", received_datagram_is_recorded },
	{ "discarded_datagrams_earn_no_credit", discarded_datagrams_earn_no_credit },
	{ "cut_datagram_has_no_effect", cut_datagram_has_no_effect },
	{ "discarded_datagram_acks_are_unused", discarded_datagram_acks_are_unused },
	{ "duplicates_are_counted_not_recorded", duplicates_are_counted_not_recorded },
	{ "acks_and_losses_reach_the_streams", acks_and_losses_reach_the_streams },
	{ "direct_rows_close_with_reason_one", direct_rows_close_with_reason_one },
	{ "stream_rows_close_with_reason_one", stream_rows_close_with_reason_one },
	{ "messages_of_each_place_are_handed_up", messages_of_each_place_are_handed_up },
	{ "even_unknown_types_are_skipped", even_unknown_types_are_skipped },
	{ "pad_is_ignored", pad_is_ignored },
	{ "messages_are_handed_up_in_order", messages_are_handed_up_in_order },
	{ "level_and_snap_in_their_order", level_and_snap_in_their_order },
	{ "stream_messages_between_direct_ones", stream_messages_between_direct_ones },
	{ "more_steps_than_a_datagram_holds", more_steps_than_a_datagram_holds },
	{ "close_mid_datagram_acts_on_what_stands_before", close_mid_datagram_acts_on_what_stands_before },
	{ "bare_close_first_datagram_is_acted_on", bare_close_first_datagram_is_acted_on },
	{ "close_body_is_read_as_5_6_says", close_body_is_read_as_5_6_says },
	{ "protocol_error_ends_the_reading", protocol_error_ends_the_reading },
	{ "stream_bytes_after_the_stop_are_not_read", stream_bytes_after_the_stop_are_not_read },
	{ "stream_fault_before_a_close_wins", stream_fault_before_a_close_wins },
	{ "stream_fault_stops_the_direct_messages_after_it", stream_fault_stops_the_direct_messages_after_it },
	{ "stream_fault_among_two_streams", stream_fault_among_two_streams },
	{ "stream_fault_made_whole_by_a_later_datagram", stream_fault_made_whole_by_a_later_datagram },
	{ "direct_fault_between_stream_messages", direct_fault_between_stream_messages },
	{ "stream_window_fault_stops_what_follows", stream_window_fault_stops_what_follows },
	{ "close_before_a_stream_fault_stands", close_before_a_stream_fault_stands },
	{ "bytes_past_what_the_peer_may_send", bytes_past_what_the_peer_may_send },
	{ "a_datagram_waits_for_the_last_ones_messages", a_datagram_waits_for_the_last_ones_messages },
	{ "a_stream_datagram_is_carried_beside_waiting_ones", a_stream_datagram_is_carried_beside_waiting_ones },
	{ "a_carried_datagram_stays_within_the_stream", a_carried_datagram_stays_within_the_stream },
	{ "three_carried_datagrams_keep_order_and_seq", three_carried_datagrams_keep_order_and_seq },
	{ "held_bytes_count_against_the_carry", held_bytes_count_against_the_carry },
	{ "close_in_carried_datagram", close_in_carried_datagram },
	{ "fault_in_carried_datagram", fault_in_carried_datagram },
	{ "carry_refused_past_the_record", carry_refused_past_the_record },
	{ "carry_refused_for_a_datagram_not_received", carry_refused_for_a_datagram_not_received },
	{ "stream1_carried_beside_stream0", stream1_carried_beside_stream0 },
	{ "datagrams_after_the_end_are_discarded", datagrams_after_the_end_are_discarded },
	{ "now_going_back_is_invalid", now_going_back_is_invalid },
	{ "stream_message_faults_close_with_reason_one", stream_message_faults_close_with_reason_one },
	{ "stream_messages_are_read_in_order", stream_messages_are_read_in_order },
	{ "stream_message_length_and_form", stream_message_length_and_form },
	{ "the_first_fault_wins", the_first_fault_wins },
	{ "create_starts_open_with_the_pre_hello_limits", create_starts_open_with_the_pre_hello_limits },
	{ "ext_blocks_refusals", ext_blocks_refusals },
	{ "hello_acked_before_a_hello", hello_acked_before_a_hello },
	{ "a_server_judges_a_datagram_by_its_arrival", a_server_judges_a_datagram_by_its_arrival },
	{ "a_pending_client_hands_up_what_it_read", a_pending_client_hands_up_what_it_read },
	{ "pending_opens_no_send", pending_opens_no_send },
	{ NULL, NULL }
};
