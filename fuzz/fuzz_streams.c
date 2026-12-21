/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The fuzz target of the reliable byte streams (sm/kpnp_streams.h, Sections 6.1 and 6.4).

   Input layout:
     byte 0: mode/config (bit 0: mode 0 tx->rx, mode 1 raw rx edges; bit 1: stream id 0 or 1;
                          bits 2..4: window index; bits 5..7: segment table size index)
     byte 1: queue_bytes index (bits 0..2), max_message index (bits 4..6)
     rest:   a sequence of operations.

   Properties checked against an independent byte/message oracle:
     - mode 0 (tx->rx): messages queued with arbitrary sizes, sent into small/normal rooms with a tiny segment
       table (down to 2 entries), acked/lost/resent with overlapping, partial, and duplicate ranges, and delivered
       out-of-order with overlaps, slices, duplicates, and conflicting-byte injections always emerge from
       kpnp_stream_rx_next byte-for-byte identical, once each, in exact FIFO order; kpnp_stream_rx_scan agrees
       with rx_next; after flushing remaining bytes at the end, unacked == delivered == queued_end.
     - mode 1 (raw rx edges): offsets near 2^64 - 1, overlapping/duplicate/conflicting ranges, zero-length chunks
       at any offset, and malformed or oversized messages obey REQ-STREAM-004, -008, -009, -013, -015, never
       overwrite a previously received byte (verified via rx_next against g_rx_data), agree between rx_scan and
       rx_next, stay sticky after KPNP_E_PROTOCOL, and leave D unchanged on KPNP_E_PROTOCOL or KPNP_E_BUFFER. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define FUZZ_TARGET "fuzz_streams"
#include "base/kpnp_bytes.h"
#include "base/kpnp_count.h"
#include "fuzz_check.h"
#include "fuzz_delivery_oracle.h"
#include "kpnp/codec/frame.h"
#include "kpnp/diag.h"
#include "sm/kpnp_streams.h"

#define MAX_INPUT 4096u
#define MAX_OPS 384u
#define MAX_MSGS 128u
#define MAX_LOG 16384u
#define MAX_CHUNKS 96u
#define MAX_CHUNK_BYTES 1500u
#define TX_BUF_BYTES 32768u
#define RX_BUF_BYTES 32768u

static const uint64_t g_windows[] = { 1u, 7u, 16u, 64u, 256u, 1024u, 2048u, 4096u };
static const size_t g_segments[] = { 2u, 2u, 3u, 4u, 5u, 8u, 12u, 16u };
static const size_t g_queues[] = { 8u, 16u, 32u, 64u, 128u, 256u, 1024u, 4096u };
static const uint64_t g_max_msgs[] = { 0u, 1u, 4u, 16u, 64u, 256u, 1024u, 4096u };
static const size_t g_rooms[] = { 1u, 4u, 5u, 6u, 8u, 12u, 24u, 64u, 128u, 256u, 576u, 1200u, 1392u, 1500u };
static const uint64_t g_edge_offsets[] = {
	0u, 1u, 2u, 7u, 15u, 16u, 4095u, 4096u,
	UINT64_MAX - 4096u, UINT64_MAX - 64u, UINT64_MAX - 16u, UINT64_MAX - 2u,
	UINT64_MAX - 1u, UINT64_MAX, UINT64_C(0x8000000000000000), UINT64_C(0xFFFFFFFF00000000),
};

static _Alignas(16) uint8_t g_tx_buf[TX_BUF_BYTES];
static _Alignas(16) uint8_t g_rx_buf[RX_BUF_BYTES];
static uint8_t g_stream_log[MAX_LOG];
static uint8_t g_rx_seen[MAX_LOG];
static uint8_t g_rx_data[MAX_LOG];

typedef struct exp_msg {
	uint64_t type;
	uint64_t byte_off;
	size_t body_off;
	size_t body_len;
} exp_msg;

typedef struct chunk {
	uint64_t off;
	size_t len;
	uint8_t data[MAX_CHUNK_BYTES];
} chunk;

typedef struct stream_frame_check {
	const uint8_t *buf;
	size_t n;
	const kpnp_ack_range *r;
	uint64_t limit;
} stream_frame_check;

static chunk g_chunks[MAX_CHUNKS];
static exp_msg g_msgs[MAX_MSGS];

typedef struct txrx_state {
	kpnp_stream_tx *tx;
	kpnp_stream_rx *rx;
	kpnp_stream_id id;
	uint64_t window;
	uint64_t max_msg;
	size_t queue_bytes;
	uint64_t log_len;
	size_t msg_n;
	size_t msg_rd;
	size_t scan_idx;
	size_t chunk_n;
	uint64_t prev_unacked;
	uint64_t prev_delivered;
	uint64_t stream_limit;
	uint64_t last_backoff;
} txrx_state;

typedef struct raw_rx_state {
	kpnp_stream_rx *rx;
	uint64_t window;
	uint64_t max_msg;
	uint64_t model_d;
	uint64_t read_off;
	uint64_t scan_off;
	bool scan_faulted;
	bool next_faulted;
	uint32_t fault_diag;
} raw_rx_state;

/* Parses a single STREAM frame written by kpnp_stream_tx_fill and checks its bytes against g_stream_log. */
static void parse_and_check_stream_frame(const txrx_state *st, const stream_frame_check *fc, uint8_t *out_data)
{
	size_t pos = 0u;
	uint64_t mtype = 0u;
	uint64_t mlen = 0u;
	uint64_t sid = 0u;
	uint64_t off = 0u;
	size_t data_len;

	CHECK(fz_get_varint(fc->buf, fc->n, &pos, &mtype) && mtype == KPNP_MSG_STREAM);
	CHECK(fz_get_varint(fc->buf, fc->n, &pos, &mlen) && pos + mlen == fc->n);
	CHECK(fz_get_varint(fc->buf, fc->n, &pos, &sid) && sid == st->id.v);
	CHECK(fz_get_varint(fc->buf, fc->n, &pos, &off));
	CHECK(pos <= fc->n);
	data_len = fc->n - pos;
	CHECK(data_len > 0u && data_len <= MAX_CHUNK_BYTES);
	CHECK(fc->r->stream.v == st->id.v && fc->r->off.v == off && fc->r->len == data_len);
	CHECK(off <= UINT64_MAX - data_len && off + data_len <= fc->limit);
	CHECK(off + data_len <= st->log_len);
	CHECK(memcmp(fc->buf + pos, g_stream_log + off, data_len) == 0);
	memcpy(out_data, fc->buf + pos, data_len);
}

static void drain_rx(txrx_state *st)
{
	kpnp_msg_type t;
	kpnp_msg_view v;
	uint32_t diag = 0u;
	kpnp_result res;

	while ((res = kpnp_stream_rx_scan(st->rx, &t, &diag)) == KPNP_OK) {
		CHECK(st->scan_idx < st->msg_n);
		CHECK(t.v == g_msgs[st->scan_idx].type);
		st->scan_idx++;
	}
	CHECK(res == KPNP_EMPTY);

	while ((res = kpnp_stream_rx_next(st->rx, &v, &diag)) == KPNP_OK) {
		const exp_msg *em;

		CHECK(st->msg_rd < st->msg_n);
		em = &g_msgs[st->msg_rd];
		CHECK(v.type.v == em->type);
		CHECK(v.body.n == em->body_len);
		if (em->body_len > 0u) {
			CHECK(memcmp(v.body.p, g_stream_log + em->body_off, em->body_len) == 0);
		}
		st->msg_rd++;
		CHECK(st->msg_rd <= st->scan_idx);
	}
	CHECK(res == KPNP_EMPTY);
	CHECK(kpnp_stream_rx_delivered(st->rx).v >= st->prev_delivered);
	st->prev_delivered = kpnp_stream_rx_delivered(st->rx).v;
}

static void txrx_queue_msg(txrx_state *st, uint64_t type, size_t body_len, uint8_t fill)
{
	uint8_t head[20];
	uint8_t body[MAX_CHUNK_BYTES];
	size_t hlen;
	size_t total;
	uint64_t held;
	kpnp_result res;
	size_t i;

	if (body_len > MAX_CHUNK_BYTES) {
		body_len = MAX_CHUNK_BYTES;
	}
	if (st->msg_n >= MAX_MSGS) {
		return;
	}
	hlen = fz_put_varint(head, type);
	hlen += fz_put_varint(head + hlen, body_len);
	total = hlen + body_len;
	if (st->log_len + total > MAX_LOG) {
		return;
	}
	for (i = 0u; i < body_len; i++) {
		body[i] = (uint8_t)(fill + (uint8_t)i);
	}
	res = kpnp_stream_tx_message(st->tx, kpnp_msg_type_of(type), kpnp_span_of(body, body_len), st->max_msg,
		kpnp_stream_off_of(st->stream_limit));
	if (body_len > st->max_msg) {
		CHECK(res == KPNP_E_LIMIT);
		return;
	}
	held = st->log_len - kpnp_stream_tx_unacked(st->tx).v;
	if (total > st->queue_bytes - held ||
		(st->id.v == 1u && (st->log_len >= st->stream_limit || total > st->stream_limit - st->log_len))) {
		CHECK(res == KPNP_E_BUFFER);
		return;
	}
	CHECK(res == KPNP_OK);
	memcpy(g_stream_log + st->log_len, head, hlen);
	if (body_len > 0u) {
		memcpy(g_stream_log + st->log_len + hlen, body, body_len);
	}
	g_msgs[st->msg_n].type = type;
	g_msgs[st->msg_n].byte_off = st->log_len;
	g_msgs[st->msg_n].body_off = (size_t)(st->log_len + hlen);
	g_msgs[st->msg_n].body_len = body_len;
	st->msg_n++;
	st->log_len += total;
}

static void txrx_fill(txrx_state *st, size_t room, uint64_t limit)
{
	uint8_t buf[MAX_CHUNK_BYTES + 32u];
	kpnp_writer w;
	kpnp_ack_range r;
	kpnp_dur_us backoff;
	stream_frame_check fc;
	size_t slot;

	if (room > MAX_CHUNK_BYTES) {
		room = MAX_CHUNK_BYTES;
	}
	kpnp_writer_init(&w, kpnp_mspan_of(buf, room));
	if (kpnp_stream_tx_fill(st->tx, kpnp_stream_off_of(limit), &w, &r, &backoff) == KPNP_EMPTY) {
		return;
	}
	fc.buf = buf;
	fc.n = kpnp_writer_written(&w).n;
	fc.r = &r;
	fc.limit = limit;
	slot = st->chunk_n < MAX_CHUNKS ? st->chunk_n++ : (size_t)(r.off.v % MAX_CHUNKS);
	parse_and_check_stream_frame(st, &fc, g_chunks[slot].data);
	g_chunks[slot].off = r.off.v;
	g_chunks[slot].len = (size_t)r.len;
	st->last_backoff = backoff.v;
}

static void txrx_ack(txrx_state *st, uint64_t off, size_t len)
{
	kpnp_ack_range r;
	uint64_t u;

	r.stream = st->id;
	r.off = kpnp_stream_off_of(off);
	r.len = len;
	kpnp_stream_tx_acked(st->tx, &r);
	u = kpnp_stream_tx_unacked(st->tx).v;
	CHECK(u >= st->prev_unacked);
	CHECK(u <= st->log_len);
	st->prev_unacked = u;
}

static void txrx_loss(txrx_state *st, uint64_t off, size_t len, uint64_t backoff)
{
	kpnp_ack_range r;

	r.stream = st->id;
	r.off = kpnp_stream_off_of(off);
	r.len = len;
	kpnp_stream_tx_lost(st->tx, &r, kpnp_dur_of(backoff));
}

static void txrx_deliver(txrx_state *st, uint64_t off, const uint8_t *p, size_t len)
{
	uint64_t d = kpnp_stream_rx_delivered(st->rx).v;
	uint32_t diag = 0u;
	kpnp_result res = kpnp_stream_rx_bytes(st->rx, kpnp_stream_off_of(off), kpnp_span_of(p, len), &diag);

	if (len == 0u) {
		CHECK(res == KPNP_OK);
		return;
	}
	if (off > UINT64_MAX - len) {
		CHECK(res == KPNP_E_PROTOCOL && diag == KPNP_DIAG_STREAM_END);
		CHECK(kpnp_stream_rx_delivered(st->rx).v == d);
		return;
	}
	if (off + len > fz_sat_add(d, st->window)) {
		CHECK(res == KPNP_E_PROTOCOL && diag == KPNP_DIAG_STREAM_WINDOW);
		CHECK(kpnp_stream_rx_delivered(st->rx).v == d);
		return;
	}
	CHECK(res == KPNP_OK || res == KPNP_E_BUFFER);
	if (res == KPNP_E_BUFFER) {
		CHECK(kpnp_stream_rx_delivered(st->rx).v == d);
		return;
	}
	CHECK(kpnp_stream_rx_delivered(st->rx).v >= d);
	st->prev_delivered = kpnp_stream_rx_delivered(st->rx).v;
}

static void txrx_op_deliver_chunk(txrx_state *st, uint8_t op, uint8_t a, uint8_t b)
{
	const chunk *ch = &g_chunks[a % st->chunk_n];
	size_t sub_off = 0u;
	size_t sub_len = ch->len;

	if (ch->len > 0u && (a & 0x80u) == 0u) {
		sub_off = (size_t)(b % ch->len);
		sub_len = ch->len - sub_off;
		if ((op & 0x10u) != 0u && sub_len > 1u) {
			sub_len = 1u + (size_t)((op >> 5) % sub_len);
		}
	}
	if ((op & 0x80u) != 0u && sub_len > 0u && ch->off + sub_off + sub_len <= st->prev_delivered) {
		/* Inject a conflicting copy strictly below D: must be ignored so first copy wins. */
		uint8_t bad[MAX_CHUNK_BYTES];
		size_t i;

		for (i = 0u; i < sub_len; i++) {
			bad[i] = (uint8_t)(ch->data[sub_off + i] ^ 0xFFu);
		}
		txrx_deliver(st, ch->off + sub_off, bad, sub_len);
		return;
	}
	txrx_deliver(st, ch->off + sub_off, ch->data + sub_off, sub_len);
}

static void txrx_op_ack_or_loss(txrx_state *st, uint8_t op, uint8_t a, uint8_t b, bool is_ack)
{
	const chunk *ch = &g_chunks[a % st->chunk_n];
	size_t sub_off = (op & 0x10u) != 0u && ch->len > 0u ? (size_t)(b % ch->len) : 0u;
	size_t sub_len = (op & 0x20u) != 0u && ch->len > sub_off ? 1u + (size_t)(b % (ch->len - sub_off))
		: ch->len - sub_off;

	if (is_ack) {
		txrx_ack(st, ch->off + sub_off, sub_len);
		st->stream_limit = fz_sat_add(kpnp_stream_tx_unacked(st->tx).v, st->window);
	} else {
		txrx_loss(st, ch->off + sub_off, sub_len, (uint64_t)(1u + (op >> 4)) * 100000u);
	}
}

static void txrx_dispatch(txrx_state *st, fz_cursor *cur, uint8_t op)
{
	uint8_t a = 0u;
	uint8_t b = 0u;

	switch (op & 7u) {
	case 0u:
		if (fz_cur_u8(cur, &a) && fz_cur_u8(cur, &b)) {
			size_t body_len = (op & 0x80u) != 0u ? (size_t)(a & 0x0Fu) * 96u + (size_t)(b & 0x1Fu) : (size_t)a;

			txrx_queue_msg(st, UINT64_C(2) + (uint64_t)(b & 0x3Eu), body_len, op);
		}
		break;
	case 1u:
		st->stream_limit = fz_sat_add(kpnp_stream_tx_unacked(st->tx).v, st->window);
		txrx_fill(st, g_rooms[(op >> 4) % COUNT_OF(g_rooms)], st->stream_limit);
		break;
	case 2u:
		if (st->chunk_n > 0u && fz_cur_u8(cur, &a) && fz_cur_u8(cur, &b)) {
			txrx_op_deliver_chunk(st, op, a, b);
		}
		break;
	case 3u:
	case 4u:
		if (st->chunk_n > 0u && fz_cur_u8(cur, &a) && fz_cur_u8(cur, &b)) {
			txrx_op_ack_or_loss(st, op, a, b, (op & 7u) == 3u);
		}
		break;
	case 5u:
		drain_rx(st);
		break;
	case 6u:
		txrx_deliver(st, g_edge_offsets[(op >> 4) % COUNT_OF(g_edge_offsets)], NULL, 0u);
		break;
	default:
		if (st->log_len > 0u && fz_cur_u8(cur, &a) && fz_cur_u8(cur, &b)) {
			uint64_t d = kpnp_stream_rx_delivered(st->rx).v;
			uint64_t off = d + (uint64_t)(a % (st->window + 8u));
			size_t len = 1u + (size_t)(b & 0x3Fu);

			if (off < st->log_len) {
				txrx_deliver(st, off, g_stream_log + off, len > (size_t)(st->log_len - off)
					? (size_t)(st->log_len - off) : len);
			}
		}
		break;
	}
}

/* Flush every remaining byte through tx -> rx with clean acks and verify exact FIFO delivery. Whatever is still in
   flight from the operations before never arrives, so it is reported lost first, as a sender's loss timer would
   (5.4): a range sent and never acknowledged or reported lost is otherwise never sent again, and a full segment
   table that folds acknowledged bytes back into a lost segment would resend the same bytes for ever. */
static void txrx_flush_and_verify(txrx_state *st)
{
	uint32_t guard;
	uint64_t u0 = kpnp_stream_tx_unacked(st->tx).v;

	drain_rx(st);
	if (u0 < st->log_len) {
		txrx_loss(st, u0, (size_t)(st->log_len - u0), 250000u);
	}
	for (guard = 0u; guard < MAX_LOG + 64u; guard++) {
		uint64_t u = kpnp_stream_tx_unacked(st->tx).v;
		uint64_t d = kpnp_stream_rx_delivered(st->rx).v;

		if (u == st->log_len && d == st->log_len && st->msg_rd == st->msg_n) {
			break;
		}
		if (d < u) {
			uint64_t miss = u - d;

			txrx_deliver(st, d, g_stream_log + d, miss > st->window ? (size_t)st->window : (size_t)miss);
			drain_rx(st);
		} else if (u < st->log_len) {
			uint8_t buf[MAX_CHUNK_BYTES + 32u];
			kpnp_writer w;
			kpnp_ack_range r;
			kpnp_dur_us backoff;
			kpnp_result res;
			uint64_t lim = fz_sat_add(d, st->window);

			kpnp_writer_init(&w, kpnp_mspan_of(buf, MAX_CHUNK_BYTES));
			res = kpnp_stream_tx_fill(st->tx, kpnp_stream_off_of(lim), &w, &r, &backoff);
			if (res == KPNP_EMPTY) {
				txrx_loss(st, u, (size_t)(st->log_len - u), 250000u);
				kpnp_writer_init(&w, kpnp_mspan_of(buf, MAX_CHUNK_BYTES));
				res = kpnp_stream_tx_fill(st->tx, kpnp_stream_off_of(lim), &w, &r, &backoff);
			}
			if (res == KPNP_OK) {
				stream_frame_check fc = { buf, kpnp_writer_written(&w).n, &r, lim };
				uint8_t copy[MAX_CHUNK_BYTES];

				parse_and_check_stream_frame(st, &fc, copy);
				txrx_deliver(st, r.off.v, copy, (size_t)r.len);
				txrx_ack(st, r.off.v, (size_t)r.len);
				drain_rx(st);
			} else {
				break;
			}
		} else {
			uint64_t miss = st->log_len - d;

			txrx_deliver(st, d, g_stream_log + d, miss > st->window ? (size_t)st->window : (size_t)miss);
			drain_rx(st);
		}
	}
	CHECK(kpnp_stream_tx_unacked(st->tx).v == st->log_len);
	CHECK(kpnp_stream_rx_delivered(st->rx).v == st->log_len);
	CHECK(st->msg_rd == st->msg_n);
}

static void run_txrx(fz_cursor *cur, uint8_t b0, uint8_t b1)
{
	txrx_state st;
	size_t segs = g_segments[(b0 >> 5) & 7u];
	uint8_t op;
	uint32_t ops = 0u;

	memset(&st, 0, sizeof st);
	st.id = kpnp_stream_id_of((uint32_t)((b0 >> 1) & 1u));
	st.window = g_windows[(b0 >> 2) & 7u];
	st.queue_bytes = g_queues[b1 & 7u];
	st.max_msg = g_max_msgs[(b1 >> 4) & 7u];
	st.stream_limit = st.window;
	CHECK(kpnp_stream_tx_size(st.queue_bytes, segs) <= sizeof g_tx_buf);
	CHECK(kpnp_stream_rx_size(st.window, st.max_msg) <= sizeof g_rx_buf);
	st.tx = (kpnp_stream_tx *)g_tx_buf;
	st.rx = (kpnp_stream_rx *)g_rx_buf;
	CHECK(kpnp_stream_tx_init(st.tx, st.id, st.queue_bytes, segs) == KPNP_OK);
	CHECK(kpnp_stream_rx_init(st.rx, st.id, st.window, st.max_msg) == KPNP_OK);

	while (ops < MAX_OPS && fz_cur_u8(cur, &op)) {
		ops++;
		txrx_dispatch(&st, cur, op);
	}
	txrx_flush_and_verify(&st);
}

static void raw_record_first_copy(raw_rx_state *st, uint64_t off, const uint8_t *buf, size_t len)
{
	size_t i;

	for (i = 0u; i < len; i++) {
		if (g_rx_seen[off + i] == 0u) {
			g_rx_seen[off + i] = 1u;
			g_rx_data[off + i] = buf[i];
		}
	}
	while (st->model_d < MAX_LOG && g_rx_seen[st->model_d] != 0u) {
		st->model_d++;
	}
	CHECK(kpnp_stream_rx_delivered(st->rx).v == st->model_d);
}

static void raw_feed(raw_rx_state *st, uint64_t off, const uint8_t *buf, size_t len)
{
	uint64_t d_before = kpnp_stream_rx_delivered(st->rx).v;
	uint32_t diag = 0u;
	kpnp_result res;

	if (len > 0u && off <= UINT64_MAX - len && off + len <= fz_sat_add(st->model_d, st->window) &&
		off + len > MAX_LOG) {
		return; /* keep in-window writes inside the independent byte log */
	}
	res = kpnp_stream_rx_bytes(st->rx, kpnp_stream_off_of(off), kpnp_span_of(buf, len), &diag);
	if (len == 0u) {
		CHECK(res == KPNP_OK);
	} else if (off > UINT64_MAX - len) {
		CHECK(res == KPNP_E_PROTOCOL && diag == KPNP_DIAG_STREAM_END);
		CHECK(kpnp_stream_rx_delivered(st->rx).v == d_before);
	} else if (off + len > fz_sat_add(st->model_d, st->window)) {
		CHECK(res == KPNP_E_PROTOCOL && diag == KPNP_DIAG_STREAM_WINDOW);
		CHECK(kpnp_stream_rx_delivered(st->rx).v == d_before);
	} else if (res == KPNP_E_BUFFER) {
		CHECK(kpnp_stream_rx_delivered(st->rx).v == d_before);
	} else {
		CHECK(res == KPNP_OK);
		raw_record_first_copy(st, off, buf, len);
	}
}

static void raw_op_scan(raw_rx_state *st)
{
	kpnp_msg_type t;
	uint32_t diag = 0u;
	kpnp_result res = kpnp_stream_rx_scan(st->rx, &t, &diag);

	if (st->scan_faulted) {
		CHECK(res == KPNP_E_PROTOCOL && diag == st->fault_diag);
		return;
	}
	CHECK(res == KPNP_OK || res == KPNP_EMPTY || res == KPNP_E_PROTOCOL);
	if (res == KPNP_E_PROTOCOL) {
		CHECK(diag == KPNP_DIAG_STREAM_MAX_MESSAGE || diag == KPNP_DIAG_STREAM_MALFORMED);
		st->scan_faulted = true;
		st->fault_diag = diag;
		return;
	}
	if (res == KPNP_OK) {
		size_t pos = (size_t)st->scan_off;
		uint64_t wt = 0u;
		uint64_t wl = 0u;

		CHECK(fz_get_varint(g_rx_data, (size_t)st->model_d, &pos, &wt));
		CHECK(fz_get_varint(g_rx_data, (size_t)st->model_d, &pos, &wl));
		CHECK(wt == t.v && pos + wl <= st->model_d);
		st->scan_off = pos + wl;
	}
}

static void raw_op_next(raw_rx_state *st)
{
	kpnp_msg_view v;
	uint32_t diag = 0u;
	kpnp_result res = kpnp_stream_rx_next(st->rx, &v, &diag);

	if (st->next_faulted) {
		CHECK(res == KPNP_E_PROTOCOL);
		return;
	}
	CHECK(res == KPNP_OK || res == KPNP_EMPTY || res == KPNP_E_PROTOCOL);
	if (res == KPNP_E_PROTOCOL) {
		CHECK(diag == KPNP_DIAG_STREAM_MAX_MESSAGE || diag == KPNP_DIAG_STREAM_MALFORMED);
		st->next_faulted = true;
		return;
	}
	if (res == KPNP_OK) {
		uint8_t head[20];
		size_t hlen = fz_put_varint(head, v.type.v);

		hlen += fz_put_varint(head + hlen, v.body.n);
		CHECK(v.body.n <= st->max_msg);
		CHECK(st->read_off + hlen + v.body.n <= st->model_d);
		CHECK(memcmp(g_rx_data + st->read_off, head, hlen) == 0);
		if (v.body.n > 0u) {
			CHECK(memcmp(g_rx_data + st->read_off + hlen, v.body.p, v.body.n) == 0);
		}
		st->read_off += hlen + v.body.n;
		if (st->scan_off < st->read_off) {
			st->scan_off = st->read_off;
		}
	}
}

static void raw_dispatch(raw_rx_state *st, fz_cursor *cur, uint8_t op)
{
	uint8_t a = 0u;
	uint8_t b = 0u;
	uint8_t buf[64];
	size_t i;

	switch (op & 3u) {
	case 0u:
		if (fz_cur_u8(cur, &a)) {
			size_t len = (size_t)(a % 33u);

			for (i = 0u; i < len; i++) {
				buf[i] = (uint8_t)(a + (uint8_t)i);
			}
			raw_feed(st, g_edge_offsets[(op >> 4) % COUNT_OF(g_edge_offsets)], buf, len);
		}
		break;
	case 1u:
		if (fz_cur_u8(cur, &a) && fz_cur_u8(cur, &b)) {
			uint64_t off = (op & 0x80u) != 0u ? st->model_d + (uint64_t)(a % (st->window + 4u))
				: (st->model_d > (uint64_t)(a & 0x0Fu) ? st->model_d - (uint64_t)(a & 0x0Fu) : 0u);
			size_t len = (size_t)(b & 0x3Fu);

			for (i = 0u; i < len; i++) {
				buf[i] = (uint8_t)(op ^ (uint8_t)i);
			}
			raw_feed(st, off, buf, len);
		}
		break;
	case 2u:
		raw_op_scan(st);
		break;
	default:
		raw_op_next(st);
		break;
	}
}

static void run_raw_rx(fz_cursor *cur, uint8_t b0, uint8_t b1)
{
	raw_rx_state st;
	kpnp_stream_id id = kpnp_stream_id_of((uint32_t)((b0 >> 1) & 1u));
	uint8_t op;
	uint32_t ops = 0u;

	memset(&st, 0, sizeof st);
	st.window = g_windows[(b0 >> 2) & 7u];
	st.max_msg = g_max_msgs[(b1 >> 4) & 7u];
	CHECK(kpnp_stream_rx_size(st.window, st.max_msg) <= sizeof g_rx_buf);
	st.rx = (kpnp_stream_rx *)g_rx_buf;
	CHECK(kpnp_stream_rx_init(st.rx, id, st.window, st.max_msg) == KPNP_OK);
	memset(g_rx_seen, 0, sizeof g_rx_seen);
	memset(g_rx_data, 0, sizeof g_rx_data);

	while (ops < MAX_OPS && fz_cur_u8(cur, &op)) {
		ops++;
		raw_dispatch(&st, cur, op);
	}
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	fz_cursor cur;

	if (size < 2u || size > MAX_INPUT) {
		return 0;
	}
	cur.p = data;
	cur.n = size;
	cur.at = 2u;
	if ((data[0] & 1u) == 0u) {
		run_txrx(&cur, data[0], data[1]);
	} else {
		run_raw_rx(&cur, data[0], data[1]);
	}
	return 0;
}
