/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The fuzz target of a single delivery object (conn/kpnp_delivery.h).

   Input layout:
     byte 0: config (bit 0: side 0=client, 1=server; bit 1: grease; bit 2: ignore_rate;
                     bits 3..4: own window index; bits 5..6: history index)
     byte 1: own max_message index (bits 0..1), own ack_delay index (bits 2..3), start time index (bits 4..5),
             extension blocks (bits 6..7: 0 none; 1 a client that offered a block: pending until the first stream 0
             message is handed up, when it is given the block 64 in the middle of that datagram's messages, as a
             client given the server's HELLO; 2 the block 64; 3 the blocks 96 and 128)
     rest:   a sequence of operations: receive crafted/raw datagrams, cut, queue stream/direct messages,
             peer_hello, peer_rate, advance time, backwards time, poll, short-buffer poll, wake-and-poll, close.

   Properties checked after every step (using independent decoders and models, never delivery's internals):
     1. every datagram sent is well formed (valid header, reserved bits 0, conn id, sequential 16-bit seq,
        ack flag iff a datagram was received, exact ack/ack_bits, valid minimal framing, valid STREAM messages
        for streams this side sends, permitted direct types, grease at most once after HELLO's last byte) and
        within the peer's MTU (576 pre-HELLO) and stream offset limit (4096 pre-HELLO, U + peer_window after);
        every direct message sent is, type, length and body, the oldest queued one still waiting, those before it
        having expired (an empty PAD or the reserved type may be the keep-alive's or the grease);
     2. delivered stream bytes only grow, and every stream message handed up (skipping KPNP_MSG_SKIP types)
        matches the first copy of those bytes received across accepted datagrams; every message handed up is one
        the model reads, by the blocks the datagram being read arrived under;
     3. empty datagrams sent never outnumber datagrams received;
     4. nothing is sent after a peer CLOSE or after local closing finishes (at most 3 CLOSE-only datagrams within
        5 s of the first when closing locally or on protocol error);
     5. waking up at the time kpnp_delivery_wake named after a quiet poll always makes progress (sends a datagram,
        ends the connection, or strictly advances the wake time). */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define FUZZ_TARGET "fuzz_delivery"
#include "base/kpnp_arith.h"
#include "base/kpnp_count.h"
#include "conn/kpnp_delivery.h"
#include "fuzz_check.h"
#include "fuzz_delivery_oracle.h"
#include "kpnp/arena.h"
#include "kpnp/codec/frame.h"
#include "kpnp/codec/header.h"
#include "kpnp/registry.h"
#include "kpnp_test_arena.h"

#define MAX_INPUT 4096u
#define MAX_OPS 256u
#define ARENA_BYTES (1u << 19)
#define CONN_ID 0x5E01C2A7u
#define DG_BUF_MAX 2048u
#define RX_LOG_CAP 16384u
#define CLOSE_WINDOW_US UINT64_C(5000000)
#define MAX_DIRECTS MAX_OPS /* direct messages queued in one run: at most one per operation */

static const uint64_t g_windows[] = { 1024u, 4096u, 4096u, 8192u };
static const size_t g_histories[] = { 1u, 2u, 8u, 32u };
static const uint64_t g_max_msgs[] = { 512u, 1024u, 4096u, 4096u };
static const uint64_t g_ack_delays[] = { 0u, 5000u, 25000u, 100000u };
static const uint64_t g_starts[] = { 0u, 1000000u, 50000000u, UINT64_MAX - 60000000u };
static const uint32_t g_mtus[] = { 100u, 576u, 600u, 1000u, 1200u, 1392u };
static const uint64_t g_rates[] = { 2500u, 10000u, 25000u, 100000u, 1000000u, 4294967295u };
static const uint64_t g_dts[] = {
	0u, 1u, 100u, 1000u, 10000u, 25000u, 50000u, 100000u,
	250000u, 500000u, 1000000u, 2000000u, 5000000u, 10000000u, 29999999u, 30000000u,
};
static const uint64_t g_send_types[] = {
	KPNP_MSG_HELLO, KPNP_MSG_PARAM, KPNP_MSG_LEVEL, KPNP_MSG_SNAP,
	KPNP_MSG_INPUT, KPNP_MSG_EVENT, KPNP_MSG_CEVENT, KPNP_MSG_COMMAND,
	KPNP_MSG_LEGACY, KPNP_MSG_GAMEDATA, KPNP_MSG_FILEDATA, KPNP_MSG_PAD,
	KPNP_MSG_STREAM, KPNP_MSG_CLOSE, 48u, 64u, 65u, 96u, 97u, 159u, 160u,
};

static uint8_t g_arena_mem[ARENA_BYTES];
static uint8_t g_rx_seen[2][RX_LOG_CAP];
static uint8_t g_rx_bytes[2][RX_LOG_CAP];
static uint8_t g_dg_live[DG_BUF_MAX];

/* A direct message queued, in the order queued: its body is len bytes of fill. maybe_stream: a type that goes on
   stream 0 when a datagram of the peer's mtu cannot hold it, and long enough that it may have. */
typedef struct direct_rec {
	uint64_t type;
	size_t len;
	uint8_t fill;
	uint64_t expires;
	bool maybe_stream;
} direct_rec;

static direct_rec g_directs[MAX_DIRECTS];
static size_t g_directs_head;
static size_t g_directs_n;

typedef struct hdr_spec {
	uint32_t conn;
	uint16_t seq;
	bool ack;
	uint16_t ack_seq;
	uint32_t bits;
	uint8_t delay_ms;
} hdr_spec;

typedef struct msg_spec {
	uint64_t type;
	const uint8_t *body;
	size_t len;
} msg_spec;

typedef struct deliv_state {
	kpnp_delivery *d;
	uint64_t base[2];            /* the bases of the extension blocks given to the object, nbase of them */
	size_t nbase;
	bool pending;                /* a client's blocks are pending: every type of 64 and above from the peer is read */
	bool give_on_s0;             /* the block 64 is given when the next stream 0 message is handed up */
	size_t rx_nbase;             /* nbase and pending as they stood when the datagram being read arrived */
	bool rx_pending;
	kpnp_reg_from side;
	kpnp_reg_from peer_side;
	uint64_t own_window;
	uint64_t own_max_msg;
	bool peer_known;
	uint32_t peer_mtu;
	uint64_t peer_window;
	uint32_t grease_on;
	bool grease_seen;
	uint64_t first_s0_end;
	uint64_t s0_sent_hi;
	uint64_t now;
	uint64_t d_now;
	fz_rx_win rxw;
	uint64_t rx_received;
	uint64_t tx_empty;
	uint64_t tx_seq;
	uint64_t prev_delivered[2];
	uint64_t msg_cursor[2];
	uint64_t rx_d_model[2];
	bool closed_by_peer;
	bool closed_locally;
	bool ended_permanently;
	uint32_t close_copies;
	uint64_t first_close_at;
	bool last_poll_quiet;
} deliv_state;

/* What a side does with type t in place from side from, as the model of 4.7 and 6.3 has it: a type in a block the
   object was given is read (not on stream 1 from a client), while a client's blocks are pending every type of 64 and
   above from the peer is read, and any other is the frame rule's. The peer's messages are judged by the blocks the
   datagram being read arrived under, this side's by those it has now. */
static kpnp_result model_rule(const deliv_state *st, uint64_t t, kpnp_reg_place place, kpnp_reg_from from,
	uint32_t *rule)
{
	bool peer = from == st->peer_side;
	bool placed = place != KPNP_PLACE_S1 || from == KPNP_FROM_SERVER;
	size_t nbase = peer ? st->rx_nbase : st->nbase;
	size_t i;

	for (i = 0u; i < nbase; i++) {
		if (placed && t >= st->base[i] && t - st->base[i] < KPNP_EXT_BLOCK) {
			*rule = KPNP_MSG_READ;
			return KPNP_OK;
		}
	}
	if (placed && peer && st->rx_pending && t >= KPNP_EXT_BASE_MIN) {
		*rule = KPNP_MSG_READ;
		return KPNP_OK;
	}
	return kpnp_frame_rule(kpnp_msg_type_of(t), place, from, rule);
}

/* The extension blocks of mode (byte 1, bits 6..7) given to the object: 2 the block 64, 3 the blocks 96 and 128, 1
   the block 64 of a pending client (when it reads the server's HELLO); a second call is refused. */
static void give_blocks(deliv_state *st, uint8_t mode)
{
	st->nbase = mode == 3u ? 2u : 1u;
	st->base[0] = mode == 3u ? 96u : 64u;
	st->base[1] = 128u;
	st->pending = false;
	CHECK(kpnp_delivery_ext_blocks(st->d, st->base, st->nbase) == KPNP_OK);
	CHECK(kpnp_delivery_ext_blocks(st->d, st->base, st->nbase) == KPNP_E_STATE);
}

/* The blocks the object is made for in mode (byte 1, bits 6..7), and a client's pending state of mode 1. */
static uint32_t ext_mode(deliv_state *st, uint8_t mode)
{
	st->pending = mode == 1u && st->side == KPNP_FROM_CLIENT;
	st->give_on_s0 = st->pending;
	if (mode == 0u) {
		return 0u;
	}
	return mode == 3u ? 2u : 1u;
}

static bool side_sends_stream(const deliv_state *st, uint64_t sid)
{
	return sid == 0u || (sid == 1u && st->side == KPNP_FROM_SERVER);
}

static bool side_recvs_stream(const deliv_state *st, uint64_t sid)
{
	return sid == 0u || (sid == 1u && st->side == KPNP_FROM_CLIENT);
}

static void note_d_now(deliv_state *st)
{
	if (st->now > st->d_now) {
		st->d_now = st->now;
	}
}

static void check_emitted_stream(deliv_state *st, const uint8_t *buf, size_t pos, size_t mlen)
{
	size_t sp = pos;
	uint64_t sid = 0u;
	uint64_t off = 0u;
	size_t dlen;
	uint64_t lim;

	CHECK(fz_get_varint(buf, pos + mlen, &sp, &sid));
	CHECK(side_sends_stream(st, sid));
	CHECK(fz_get_varint(buf, pos + mlen, &sp, &off));
	dlen = (pos + mlen) - sp;
	CHECK(off <= UINT64_MAX - dlen);
	if (!st->peer_known) {
		lim = KPNP_PRE_HELLO_STREAM_OFFSET;
	} else {
		uint64_t u = kpnp_delivery_unacked(st->d, kpnp_stream_id_of((uint32_t)sid)).v;

		lim = fz_sat_add(u, st->peer_window);
	}
	CHECK(off + dlen <= lim);
	if (sid == 0u && off + dlen > st->s0_sent_hi) {
		st->s0_sent_hi = off + dlen;
	}
}

static bool direct_matches(const direct_rec *r, uint64_t mtype, const uint8_t *body, size_t mlen)
{
	size_t i;

	if (r->type != mtype || r->len != mlen) {
		return false;
	}
	for (i = 0u; i < mlen; i++) {
		if (body[i] != r->fill) {
			return false;
		}
	}
	return true;
}

/* A direct message sent: the oldest queued one still waiting. A queued message whose time passed before this poll
   was dropped at its start, so it is passed over (two queued messages can be alike, and the later one is the one
   sent), and so is one that may have gone on stream 0. An empty PAD or the reserved type that is not the one
   expected is the keep-alive's or the grease, and takes nothing off the queue. */
static void check_emitted_direct(const deliv_state *st, uint64_t mtype, const uint8_t *body, size_t mlen,
	uint64_t grease_t)
{
	size_t at = g_directs_head;
	bool filler = mlen == 0u && (mtype == KPNP_MSG_PAD || mtype == grease_t);

	while (at < g_directs_n && (st->now > g_directs[at].expires ||
		(g_directs[at].maybe_stream && !direct_matches(&g_directs[at], mtype, body, mlen)))) {
		at++;
	}
	if (at == g_directs_n || !direct_matches(&g_directs[at], mtype, body, mlen)) {
		CHECK(filler);
		return;
	}
	g_directs_head = at + 1u;
}

static void check_emitted_msg(deliv_state *st, uint64_t mtype, const uint8_t *buf, size_t pos, size_t mlen)
{
	uint32_t rule = 0u;
	uint64_t grease_t = 48u + 2u * (uint64_t)(CONN_ID % 8u);

	if (mtype == KPNP_MSG_STREAM) {
		check_emitted_stream(st, buf, pos, mlen);
		return;
	}
	if (mtype == KPNP_MSG_CLOSE) {
		return;
	}
	CHECK(model_rule(st, mtype, KPNP_PLACE_D, st->side, &rule) == KPNP_OK);
	CHECK(rule != KPNP_MSG_REFUSE);
	check_emitted_direct(st, mtype, buf + pos, mlen, grease_t);
	if (st->grease_on != 0u && mtype == grease_t) {
		CHECK(!st->grease_seen);
		CHECK(st->first_s0_end != 0u && st->s0_sent_hi >= st->first_s0_end);
		st->grease_seen = true;
	}
}

static void check_emitted(deliv_state *st, const uint8_t *buf, size_t n)
{
	bool has_ack;
	size_t hlen;
	size_t pos;
	size_t msgs = 0u;
	bool has_close = false;

	CHECK(n >= KPNP_HEADER_MIN && n <= st->peer_mtu);
	CHECK((buf[0] & 0xC0u) == 0x40u && (buf[0] & 0x20u) == 0u && (buf[0] & 0x1Eu) == 0u);
	has_ack = (buf[0] & 0x01u) != 0u;
	CHECK(has_ack == (st->rx_received > 0u));
	hlen = has_ack ? KPNP_HEADER_WITH_ACK : KPNP_HEADER_MIN;
	CHECK(n >= hlen && fz_get_u32le(buf + 1u) == CONN_ID);
	CHECK(fz_get_u16le(buf + 5u) == (uint16_t)(st->tx_seq & 0xFFFFu));
	if (has_ack) {
		CHECK(fz_get_u16le(buf + 7u) == (uint16_t)(st->rxw.highest & 0xFFFFu));
		CHECK(fz_get_u32le(buf + 9u) == st->rxw.bits);
	}
	st->tx_seq++;

	pos = hlen;
	while (pos < n) {
		uint64_t mtype = 0u;
		uint64_t mlen = 0u;

		CHECK(fz_get_varint(buf, n, &pos, &mtype));
		CHECK(fz_get_varint(buf, n, &pos, &mlen));
		CHECK(mlen <= n - pos);
		has_close = has_close || mtype == KPNP_MSG_CLOSE;
		check_emitted_msg(st, mtype, buf, pos, (size_t)mlen);
		pos += (size_t)mlen;
		msgs++;
	}
	CHECK(pos == n);
	CHECK(!st->closed_by_peer && !st->ended_permanently);
	if (st->closed_locally) {
		CHECK(has_close && msgs == 1u);
		if (st->close_copies == 0u) {
			st->first_close_at = st->now;
		} else {
			CHECK(st->now <= fz_sat_add(st->first_close_at, CLOSE_WINDOW_US));
		}
		st->close_copies++;
		CHECK(st->close_copies <= 3u);
		if (st->close_copies == 3u) {
			st->ended_permanently = true;
		}
	} else {
		CHECK(!has_close);
	}
	if (msgs == 0u) {
		st->tx_empty++;
		CHECK(st->tx_empty <= st->rx_received);
	}
}

static void check_delivered_monotone(deliv_state *st)
{
	uint32_t s;

	for (s = 0u; s < 2u; s++) {
		uint64_t d = kpnp_delivery_delivered(st->d, kpnp_stream_id_of(s)).v;

		CHECK(d >= st->prev_delivered[s]);
		st->prev_delivered[s] = d;
	}
}

static bool record_stream_msg(deliv_state *st, const uint8_t *buf, size_t body_pos, size_t body_end)
{
	size_t sp = body_pos;
	uint64_t sid = 0u;
	uint64_t off = 0u;
	size_t dlen;
	size_t i;

	if (!fz_get_varint(buf, body_end, &sp, &sid) || !fz_get_varint(buf, body_end, &sp, &off)) {
		return false;
	}
	if (sid > 1u || !side_recvs_stream(st, sid)) {
		return false;
	}
	dlen = body_end - sp;
	if (dlen == 0u) {
		return true;
	}
	if (off > UINT64_MAX - dlen || off + dlen > fz_sat_add(st->rx_d_model[sid], st->own_window)) {
		return false;
	}
	for (i = 0u; i < dlen; i++) {
		if (off + i < RX_LOG_CAP && g_rx_seen[sid][off + i] == 0u) {
			g_rx_seen[sid][off + i] = 1u;
			g_rx_bytes[sid][off + i] = buf[sp + i];
		}
	}
	while (st->rx_d_model[sid] < RX_LOG_CAP && g_rx_seen[sid][st->rx_d_model[sid]] != 0u) {
		st->rx_d_model[sid]++;
	}
	return true;
}

static void record_first_copy_bytes(deliv_state *st, const uint8_t *buf, size_t n, size_t hlen)
{
	size_t pos = hlen;

	while (pos < n) {
		uint64_t mtype = 0u;
		uint64_t mlen = 0u;
		size_t body_pos;
		size_t body_end;
		uint32_t rule = 0u;

		if (!fz_get_varint(buf, n, &pos, &mtype) || !fz_get_varint(buf, n, &pos, &mlen) || mlen > n - pos) {
			return;
		}
		body_pos = pos;
		body_end = pos + (size_t)mlen;
		pos = body_end;
		if (model_rule(st, mtype, KPNP_PLACE_D, st->peer_side, &rule) != KPNP_OK ||
			rule == KPNP_MSG_REFUSE || mtype == KPNP_MSG_CLOSE) {
			return;
		}
		if (rule == KPNP_MSG_SKIP || mtype == KPNP_MSG_PAD) {
			continue;
		}
		if (mtype == KPNP_MSG_STREAM && !record_stream_msg(st, buf, body_pos, body_end)) {
			return;
		}
	}
}

/* Advance msg_cursor[s] past any KPNP_MSG_SKIP stream messages that kpnp_delivery_next silently consumed. */
static void skip_ignored_stream_msgs(deliv_state *st, uint32_t s)
{
	kpnp_reg_place place = s == 0u ? KPNP_PLACE_S0 : KPNP_PLACE_S1;

	while (st->msg_cursor[s] < st->rx_d_model[s]) {
		size_t pos = (size_t)st->msg_cursor[s];
		uint64_t mtype = 0u;
		uint64_t mlen = 0u;
		uint32_t rule = 0u;

		if (!fz_get_varint(g_rx_bytes[s], (size_t)st->rx_d_model[s], &pos, &mtype) ||
			!fz_get_varint(g_rx_bytes[s], (size_t)st->rx_d_model[s], &pos, &mlen)) {
			return;
		}
		if (model_rule(st, mtype, place, st->peer_side, &rule) != KPNP_OK ||
			rule != KPNP_MSG_SKIP) {
			return;
		}
		st->msg_cursor[s] = pos + mlen;
	}
}

static void verify_stream_msg(deliv_state *st, const kpnp_delivery_msg *m)
{
	uint32_t s = m->place == KPNP_PLACE_S0 ? 0u : 1u;
	uint8_t head[20];
	size_t hlen;
	uint64_t off;
	size_t i;

	CHECK(m->stream.v == s && side_recvs_stream(st, s));
	skip_ignored_stream_msgs(st, s);
	off = st->msg_cursor[s];
	hlen = fz_put_varint(head, m->type.v);
	hlen += fz_put_varint(head + hlen, m->body.n);
	if (off + hlen + m->body.n <= RX_LOG_CAP) {
		for (i = 0u; i < hlen; i++) {
			CHECK(g_rx_seen[s][off + i] != 0u && g_rx_bytes[s][off + i] == head[i]);
		}
		for (i = 0u; i < m->body.n; i++) {
			CHECK(g_rx_seen[s][off + hlen + i] != 0u && g_rx_bytes[s][off + hlen + i] == m->body.p[i]);
		}
	}
	st->msg_cursor[s] += hlen + m->body.n;
}

static void drain_next_messages(deliv_state *st)
{
	kpnp_delivery_msg m;
	kpnp_result res;

	while ((res = kpnp_delivery_next(st->d, &m)) == KPNP_OK) {
		uint32_t rule = 0u;

		CHECK(model_rule(st, m.type.v, m.place, st->peer_side, &rule) == KPNP_OK && rule == KPNP_MSG_READ);
		if (m.place == KPNP_PLACE_S0 || m.place == KPNP_PLACE_S1) {
			verify_stream_msg(st, &m);
		} else {
			CHECK(m.place == KPNP_PLACE_D);
			CHECK(m.type.v != KPNP_MSG_STREAM && m.type.v != KPNP_MSG_CLOSE && m.type.v != KPNP_MSG_PAD);
		}
		if (st->give_on_s0 && m.place == KPNP_PLACE_S0) {
			st->give_on_s0 = false;
			give_blocks(st, 1u); /* the messages of this datagram are still judged as pending */
		}
	}
	CHECK(res == KPNP_EMPTY);
}

static bool classify_incoming(const deliv_state *st, const uint8_t *buf, size_t n, size_t *hlen_out, uint16_t *seq_out)
{
	size_t hlen;
	size_t pos;

	if (n < KPNP_HEADER_MIN || (buf[0] & 0xC0u) != 0x40u || (buf[0] & 0x20u) != 0u) {
		return false;
	}
	hlen = (buf[0] & 0x01u) != 0u ? KPNP_HEADER_WITH_ACK : KPNP_HEADER_MIN;
	if (n < hlen || fz_get_u32le(buf + 1u) != CONN_ID) {
		return false;
	}
	*seq_out = fz_get_u16le(buf + 5u);
	if (fz_rx_classify(&st->rxw, *seq_out) == KPNP_RX_DUPLICATE ||
		fz_rx_classify(&st->rxw, *seq_out) == KPNP_RX_TOO_OLD) {
		return false;
	}
	pos = hlen;
	while (pos < n) {
		uint64_t mt = 0u;
		uint64_t ml = 0u;

		if (!fz_get_varint(buf, n, &pos, &mt) || !fz_get_varint(buf, n, &pos, &ml) || ml > n - pos) {
			return false;
		}
		pos += (size_t)ml;
	}
	*hlen_out = hlen;
	return true;
}

static bool dg_has_direct_read(const deliv_state *st, const uint8_t *buf, size_t n, size_t hlen)
{
	size_t pos = hlen;

	while (pos < n) {
		uint64_t mt = 0u;
		uint64_t ml = 0u;
		uint32_t rule = 0u;

		if (!fz_get_varint(buf, n, &pos, &mt) || !fz_get_varint(buf, n, &pos, &ml) || ml > n - pos) {
			return false;
		}
		if (model_rule(st, mt, KPNP_PLACE_D, st->peer_side, &rule) != KPNP_OK ||
			rule == KPNP_MSG_REFUSE || mt == KPNP_MSG_CLOSE) {
			return false;
		}
		if (rule == KPNP_MSG_READ && mt != KPNP_MSG_PAD && mt != KPNP_MSG_STREAM) {
			return true;
		}
		pos += (size_t)ml;
	}
	return false;
}

/* A datagram the object will read (accepted, the connection open) is judged by the blocks as they stand now. */
static void latch_blocks(deliv_state *st, bool accepted)
{
	if (accepted && !st->closed_by_peer && !st->closed_locally && !st->ended_permanently) {
		st->rx_nbase = st->nbase;
		st->rx_pending = st->pending;
	}
}

static void feed_datagram(deliv_state *st, const uint8_t *buf, size_t n)
{
	size_t hlen = 0u;
	uint16_t seq16 = 0u;
	bool accepted_shape;
	kpnp_result res;
	kpnp_delivery_end_info ei;

	CHECK(n <= sizeof g_dg_live);
	if (n > 0u) {
		memcpy(g_dg_live, buf, n);
	}
	accepted_shape = classify_incoming(st, g_dg_live, n, &hlen, &seq16);
	latch_blocks(st, accepted_shape);
	res = kpnp_delivery_datagram(st->d, kpnp_span_of(g_dg_live, n), kpnp_time_of(st->now));
	note_d_now(st);
	if (st->closed_by_peer || st->closed_locally || st->ended_permanently) {
		CHECK(res == KPNP_E_CLOSED);
		return;
	}
	if (!accepted_shape) {
		CHECK(res == KPNP_DISCARDED);
		return;
	}
	CHECK(res == KPNP_OK || res == KPNP_E_PROTOCOL);
	fz_rx_record(&st->rxw, seq16);
	st->rx_received++;
	record_first_copy_bytes(st, g_dg_live, n, hlen);
	if (res == KPNP_E_PROTOCOL) {
		CHECK(kpnp_delivery_end(st->d, &ei) == KPNP_OK);
		CHECK(ei.cause == KPNP_DCAUSE_PROTOCOL && ei.reason.v == KPNP_CLOSE_PROTOCOL);
		st->closed_locally = true;
	} else if (kpnp_delivery_end(st->d, &ei) == KPNP_OK && ei.cause == KPNP_DCAUSE_PEER) {
		st->closed_by_peer = true;
		st->ended_permanently = true;
	}
	if (res == KPNP_OK && dg_has_direct_read(st, g_dg_live, n, hlen)) {
		/* Undrained message must cause kpnp_delivery_datagram to refuse with KPNP_E_STATE. */
		CHECK(kpnp_delivery_datagram(st->d, kpnp_span_of(g_dg_live, 0u), kpnp_time_of(st->now)) == KPNP_E_STATE);
	}
	drain_next_messages(st);
	check_delivered_monotone(st);
	st->last_poll_quiet = false;
}

static void sync_end_state(deliv_state *st)
{
	kpnp_delivery_end_info ei;

	if (kpnp_delivery_end(st->d, &ei) != KPNP_OK) {
		return;
	}
	if (ei.cause == KPNP_DCAUSE_TIMEOUT) {
		st->ended_permanently = true;
	} else if (ei.cause == KPNP_DCAUSE_PEER) {
		st->closed_by_peer = true;
		st->ended_permanently = true;
	} else {
		st->closed_locally = true;
	}
}

static kpnp_result do_poll(deliv_state *st)
{
	uint8_t out[DG_BUF_MAX];
	size_t len = 0u;
	kpnp_result res = kpnp_delivery_poll(st->d, kpnp_time_of(st->now), kpnp_mspan_of(out, sizeof out), &len);

	note_d_now(st);
	if (res == KPNP_OK) {
		check_emitted(st, out, len);
		st->last_poll_quiet = false;
	} else {
		uint64_t wake;

		CHECK(res == KPNP_EMPTY && len == 0u);
		sync_end_state(st);
		if (st->closed_locally && !st->ended_permanently && st->close_copies > 0u &&
			st->now > fz_sat_add(st->first_close_at, CLOSE_WINDOW_US)) {
			st->ended_permanently = true;
		}
		st->last_poll_quiet = true;
		wake = kpnp_delivery_wake(st->d).v;
		if (!st->ended_permanently && wake != kpnp_time_never().v) {
			CHECK(wake > st->now);
		}
	}
	check_delivered_monotone(st);
	return res;
}

static void op_wake_progress(deliv_state *st)
{
	uint64_t w;
	kpnp_result res;

	if (!st->last_poll_quiet || st->ended_permanently) {
		return;
	}
	w = kpnp_delivery_wake(st->d).v;
	if (w == kpnp_time_never().v || w <= st->now || w - st->now > UINT64_C(60000000)) {
		return;
	}
	st->now = w;
	res = do_poll(st);
	if (res == KPNP_OK || st->ended_permanently) {
		return;
	}
	CHECK(kpnp_delivery_wake(st->d).v > w);
}

static void build_header(fz_buf *b, const hdr_spec *hs)
{
	uint8_t h[KPNP_HEADER_WITH_ACK];

	h[0] = hs->ack ? (KPNP_HEADER_FIXED | KPNP_HEADER_ACK) : KPNP_HEADER_FIXED;
	fz_put_u32le(h + 1u, hs->conn);
	fz_put_u16le(h + 5u, hs->seq);
	if (!hs->ack) {
		(void)fz_buf_append(b, h, KPNP_HEADER_MIN);
		return;
	}
	fz_put_u16le(h + 7u, hs->ack_seq);
	fz_put_u32le(h + 9u, hs->bits);
	h[13] = hs->delay_ms;
	(void)fz_buf_append(b, h, KPNP_HEADER_WITH_ACK);
}

static void append_msg(fz_buf *b, const msg_spec *ms)
{
	uint8_t head[20];
	size_t hlen = fz_put_varint(head, ms->type);

	hlen += fz_put_varint(head + hlen, ms->len);
	if (hlen + ms->len > b->cap - b->pos) {
		return;
	}
	(void)fz_buf_append(b, head, hlen);
	(void)fz_buf_append(b, ms->body, ms->len);
}

static void append_stream(fz_buf *b, uint64_t sid, uint64_t off, kpnp_span data)
{
	uint8_t sbody[512];
	size_t slen = fz_put_varint(sbody, sid);
	msg_spec ms;

	slen += fz_put_varint(sbody + slen, off);
	if (slen + data.n > sizeof sbody) {
		return;
	}
	if (data.n > 0u) {
		memcpy(sbody + slen, data.p, data.n);
		slen += data.n;
	}
	ms.type = KPNP_MSG_STREAM;
	ms.body = sbody;
	ms.len = slen;
	append_msg(b, &ms);
}

static void op_send_stream(deliv_state *st, uint8_t op, uint8_t a, uint8_t b)
{
	uint32_t sid = (uint32_t)(st->side == KPNP_FROM_SERVER ? (a & 1u) : 0u);
	uint64_t type = g_send_types[b % COUNT_OF(g_send_types)];
	uint8_t body[512];
	size_t len = (size_t)(a >> 1) + ((op & 0x80u) != 0u ? 128u : 0u);
	kpnp_result res;

	memset(body, (int)op, len);
	res = kpnp_delivery_stream(st->d, kpnp_stream_id_of(sid), kpnp_msg_type_of(type), kpnp_span_of(body, len));
	if (st->closed_by_peer || st->closed_locally || st->ended_permanently) {
		CHECK(res == KPNP_E_CLOSED || res == KPNP_E_INVALID);
		return;
	}
	CHECK(res == KPNP_OK || res == KPNP_E_INVALID || res == KPNP_E_LIMIT || res == KPNP_E_BUFFER);
	if (res == KPNP_OK) {
		if (sid == 0u && st->first_s0_end == 0u) {
			uint8_t head[20];
			size_t hl = fz_put_varint(head, type);

			hl += fz_put_varint(head + hl, len);
			st->first_s0_end = hl + len;
		}
		st->last_poll_quiet = false;
	}
}

static void op_send_direct(deliv_state *st, uint8_t a, uint8_t b)
{
	uint64_t type = g_send_types[b % COUNT_OF(g_send_types)];
	uint8_t body[1500];
	size_t len = (size_t)a * 6u;
	kpnp_time_us exp = kpnp_time_of(fz_sat_add(st->now, g_dts[(b >> 4) & 0x0Fu]));
	kpnp_result res;

	if (len > sizeof body) {
		len = sizeof body;
	}
	memset(body, (int)b, len);
	res = kpnp_delivery_direct(st->d, kpnp_msg_type_of(type), kpnp_span_of(body, len), exp);
	if (st->closed_by_peer || st->closed_locally || st->ended_permanently) {
		CHECK(res == KPNP_E_CLOSED || res == KPNP_E_INVALID);
		return;
	}
	CHECK(res == KPNP_OK || res == KPNP_E_INVALID || res == KPNP_E_LIMIT || res == KPNP_E_BUFFER);
	if (res == KPNP_OK) {
		uint8_t head[20];
		size_t hl = fz_put_varint(head, type);
		bool to_s0 = (type == KPNP_MSG_EVENT || type == KPNP_MSG_LEGACY ||
			type == KPNP_MSG_GAMEDATA || type == KPNP_MSG_CEVENT);

		hl += fz_put_varint(head + hl, len);
		if (to_s0 && hl + len > (size_t)st->peer_mtu - KPNP_HEADER_WITH_ACK && st->first_s0_end == 0u) {
			st->first_s0_end = hl + len;
		}
		if (g_directs_n < MAX_DIRECTS) {
			direct_rec *r = &g_directs[g_directs_n++];

			r->type = type;
			r->len = len;
			r->fill = b;
			r->expires = exp.v;
			r->maybe_stream = to_s0 && hl + len > (size_t)KPNP_PRE_HELLO_MTU - KPNP_HEADER_WITH_ACK;
		}
		st->last_poll_quiet = false;
	}
}

static void op_peer_hello(deliv_state *st, uint8_t op, uint8_t a)
{
	kpnp_delivery_limits lim;

	lim.mtu = g_mtus[a % COUNT_OF(g_mtus)];
	lim.rate = kpnp_rate_of(g_rates[(a >> 3) % COUNT_OF(g_rates)]);
	lim.window = g_windows[(a >> 6) & 3u];
	lim.max_message = g_max_msgs[(op >> 4) & 3u];
	lim.ack_delay = kpnp_dur_of(g_ack_delays[(op >> 6) & 3u]);
	CHECK(kpnp_delivery_peer_hello(st->d, &lim, kpnp_time_of(st->now)) == KPNP_OK);
	note_d_now(st);
	if (!st->closed_by_peer && !st->closed_locally && !st->ended_permanently) {
		st->peer_known = true;
		st->peer_mtu = lim.mtu < KPNP_PRE_HELLO_MTU ? KPNP_PRE_HELLO_MTU : lim.mtu;
		st->peer_window = lim.window;
		st->last_poll_quiet = false;
	}
}

static void op_crafted_dg(deliv_state *st, uint8_t op, uint8_t a, uint8_t b, uint16_t *rx_next_seq)
{
	uint8_t dg[DG_BUF_MAX];
	fz_buf fb = { dg, 0u, sizeof dg };
	hdr_spec hs;
	uint8_t payload[64];
	msg_spec ms;
	static const uint8_t valid_s0_skip[2] = { 48u, 0u };
	static const uint8_t close_ok[4] = { 0x06u, 'b', 'y', 'e' };
	static const uint8_t close_unk[1] = { 0x1Eu };
	static const uint8_t close_bad[2] = { 0x80u, 0x80u };

	hs.conn = CONN_ID;
	hs.seq = (a & 0x80u) != 0u ? (uint16_t)(*rx_next_seq - (uint16_t)(a & 0x1Fu)) : (*rx_next_seq)++;
	hs.ack = (b & 0x80u) != 0u && st->tx_seq > 0u;
	hs.ack_seq = (uint16_t)((st->tx_seq > 0u ? st->tx_seq - 1u : 0u) - (uint16_t)(b & 0x0Fu));
	hs.bits = 0xFFFFFFFFu;
	hs.delay_ms = (uint8_t)(a & 0x3Fu);
	build_header(&fb, &hs);
	memset(payload, (int)b, sizeof payload);

	switch ((op >> 4) & 7u) {
	case 0u:
		break;
	case 1u:
		append_stream(&fb, 0u, st->rx_d_model[0], kpnp_span_of(payload, (size_t)(a & 0x1Fu)));
		break;
	case 2u:
		append_stream(&fb, (uint64_t)(b & 1u), st->rx_d_model[b & 1u] + (uint64_t)(a & 0x1Fu),
			kpnp_span_of(payload, 8u));
		break;
	case 3u:
	{
		uint32_t k;
		uint32_t limit = (uint32_t)(st->own_window / 2u);

		if (limit > 282u) {
			limit = 282u;
		}
		for (k = 0u; k < limit; k++) {
			append_stream(&fb, 0u, st->rx_d_model[0] + (uint64_t)k * 2u, kpnp_span_of(valid_s0_skip, 2u));
		}
		break;
	}
	case 4u:
		ms = (msg_spec){ KPNP_MSG_PAD, NULL, 0u };
		append_msg(&fb, &ms);
		ms = (msg_spec){ 48u + 2u * (a & 7u), payload, (size_t)(a & 7u) };
		append_msg(&fb, &ms);
		break;
	case 5u:
		if ((a & 3u) == 0u) {
			ms = (msg_spec){ KPNP_MSG_CLOSE, close_bad, sizeof close_bad };
		} else if ((a & 3u) == 1u) {
			ms = (msg_spec){ KPNP_MSG_CLOSE, close_unk, sizeof close_unk };
		} else {
			ms = (msg_spec){ KPNP_MSG_CLOSE, close_ok, sizeof close_ok };
		}
		append_msg(&fb, &ms);
		ms = (msg_spec){ (a & 4u) != 0u ? 65u : KPNP_MSG_PAD, NULL, 0u };
		append_msg(&fb, &ms);
		break;
	case 6u:
		ms = (msg_spec){ (a & 1u) != 0u ? 65u : KPNP_MSG_HELLO, payload, 4u };
		append_msg(&fb, &ms);
		ms = (msg_spec){ KPNP_MSG_CLOSE, close_ok, sizeof close_ok };
		append_msg(&fb, &ms);
		break;
	default:
		append_stream(&fb, (uint64_t)(a & 3u),
			(b & 1u) != 0u ? UINT64_MAX : st->rx_d_model[0] + st->own_window, kpnp_span_of(payload, 4u));
		break;
	}
	feed_datagram(st, dg, fb.pos);
}

static void op_backwards_time(deliv_state *st)
{
	kpnp_time_us earlier;
	uint8_t out[DG_BUF_MAX];
	size_t len = 99u;
	kpnp_delivery_limits lim = { 1200u, kpnp_rate_of(100000u), 4096u, 4096u, kpnp_dur_of(25000u) };

	if (st->d_now == 0u) {
		return;
	}
	earlier = kpnp_time_of(st->d_now - 1u);
	CHECK(kpnp_delivery_datagram(st->d, kpnp_span_of(g_dg_live, 0u), earlier) == KPNP_E_INVALID);
	CHECK(kpnp_delivery_cut(st->d, earlier) == KPNP_E_INVALID);
	CHECK(kpnp_delivery_peer_hello(st->d, &lim, earlier) == KPNP_E_INVALID);
	CHECK(kpnp_delivery_peer_rate(st->d, kpnp_rate_of(50000u), earlier) == KPNP_E_INVALID);
	CHECK(kpnp_delivery_poll(st->d, earlier, kpnp_mspan_of(out, sizeof out), &len) == KPNP_E_INVALID);
	CHECK(kpnp_delivery_close(st->d, kpnp_close_reason_of(1u), kpnp_span_of(NULL, 0u), earlier) == KPNP_E_INVALID);
}

static void op_local_close(deliv_state *st, uint8_t op, uint8_t a)
{
	uint8_t text[260];
	size_t len = (size_t)a + ((op & 0x10u) != 0u ? 4u : 0u);
	kpnp_result res;

	memset(text, 'x', len);
	res = kpnp_delivery_close(st->d, kpnp_close_reason_of(1u + (op >> 5)),
		kpnp_span_of(text, len), kpnp_time_of(st->now));
	if (st->closed_by_peer || st->closed_locally || st->ended_permanently) {
		CHECK(res == KPNP_E_CLOSED);
		return;
	}
	CHECK(res == KPNP_OK);
	note_d_now(st);
	st->closed_locally = true;
	st->last_poll_quiet = false;
}

static void dispatch_op(deliv_state *st, fz_cursor *cur, uint8_t op, uint16_t *rx_next_seq)
{
	uint8_t a = 0u;
	uint8_t b = 0u;
	uint16_t s16 = 0u;
	uint8_t small[KPNP_PRE_HELLO_MTU - 1u];
	size_t len = 0u;

	switch (op & 0x0Fu) {
	case 0u:
		(void)do_poll(st);
		break;
	case 1u:
		st->now = fz_sat_add(st->now, g_dts[op >> 4]);
		break;
	case 2u:
		op_wake_progress(st);
		break;
	case 3u:
		if (fz_cur_u8(cur, &a) && fz_cur_u8(cur, &b)) {
			op_send_stream(st, op, a, b);
		}
		break;
	case 4u:
		if (fz_cur_u8(cur, &a) && fz_cur_u8(cur, &b)) {
			op_send_direct(st, a, b);
		}
		break;
	case 5u:
		if (fz_cur_u8(cur, &a)) {
			op_peer_hello(st, op, a);
		}
		break;
	case 6u:
		CHECK(kpnp_delivery_peer_rate(st->d, kpnp_rate_of(g_rates[(op >> 4) % COUNT_OF(g_rates)]),
			kpnp_time_of(st->now)) == KPNP_OK);
		note_d_now(st);
		st->last_poll_quiet = false;
		break;
	case 7u:
		if (fz_cur_u8(cur, &a) && fz_cur_u8(cur, &b)) {
			op_crafted_dg(st, op, a, b, rx_next_seq);
		}
		break;
	case 8u:
		if (fz_cur_u8(cur, &a)) {
			size_t n = (size_t)a > cur->n - cur->at ? cur->n - cur->at : (size_t)a;

			feed_datagram(st, cur->p + cur->at, n);
			cur->at += n;
		}
		break;
	case 9u:
	{
		kpnp_result res = kpnp_delivery_cut(st->d, kpnp_time_of(st->now));

		note_d_now(st);
		CHECK(res == (st->closed_by_peer || st->closed_locally || st->ended_permanently
			? KPNP_E_CLOSED : KPNP_DISCARDED));
		break;
	}
	case 10u:
		if (fz_cur_u8(cur, &a)) {
			op_local_close(st, op, a);
		}
		break;
	case 11u:
		op_backwards_time(st);
		break;
	case 12u:
		CHECK(kpnp_delivery_poll(st->d, kpnp_time_of(st->now), kpnp_mspan_of(small, sizeof small), &len)
			== KPNP_E_BUFFER && len == 0u);
		break;
	default:
		if (fz_cur_u16(cur, &s16)) {
			uint8_t dg[KPNP_HEADER_WITH_ACK];
			fz_buf fb = { dg, 0u, sizeof dg };
			hdr_spec hs = { CONN_ID, (*rx_next_seq)++, true, s16, 0x00000001u, 0u };

			build_header(&fb, &hs);
			feed_datagram(st, dg, fb.pos);
		}
		break;
	}
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	fz_cursor cur;
	kpnp_arena arena;
	kpnp_arena_config ac;
	kpnp_delivery_config cfg;
	deliv_state st;
	uint8_t op;
	uint32_t ops = 0u;
	uint16_t rx_next_seq = 0u;

	if (size < 2u || size > MAX_INPUT) {
		return 0;
	}
	cur.p = data;
	cur.n = size;
	cur.at = 2u;

	memset(&st, 0, sizeof st);
	g_directs_head = 0u;
	g_directs_n = 0u;
	st.side = (data[0] & 1u) == 0u ? KPNP_FROM_CLIENT : KPNP_FROM_SERVER;
	st.peer_side = st.side == KPNP_FROM_CLIENT ? KPNP_FROM_SERVER : KPNP_FROM_CLIENT;
	st.grease_on = (data[0] >> 1) & 1u;
	st.own_window = g_windows[(data[0] >> 3) & 3u];
	st.own_max_msg = g_max_msgs[data[1] & 3u];
	st.peer_mtu = KPNP_PRE_HELLO_MTU;
	st.peer_window = KPNP_PRE_HELLO_STREAM_OFFSET;
	st.now = g_starts[(data[1] >> 4) & 3u];
	st.d_now = st.now;

	kpnp_test_arena_start(&arena);
	ac = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_arena_mem, sizeof g_arena_mem), NULL);
	CHECK(kpnp_arena_init(&arena, &ac) == KPNP_OK);

	memset(&cfg, 0, sizeof cfg);
	cfg.side = st.side;
	cfg.conn = kpnp_conn_id_of(CONN_ID);
	cfg.own.mtu = 1200u;
	cfg.own.rate = kpnp_rate_of(100000u);
	cfg.own.window = st.own_window;
	cfg.own.max_message = st.own_max_msg;
	cfg.own.ack_delay = kpnp_dur_of(g_ack_delays[(data[1] >> 2) & 3u]);
	cfg.send_queue[0] = 16384u;
	cfg.send_queue[1] = 16384u;
	cfg.direct_queue = 2048u;
	cfg.history = g_histories[(data[0] >> 5) & 3u];
	cfg.pacing.keepalive = kpnp_dur_of(1000000u);
	cfg.pacing.idle = kpnp_dur_of(30000000u);
	cfg.pacing.close_gap = kpnp_dur_of(50000u);
	cfg.pacing.ignore_rate = (data[0] >> 2) & 1u;
	cfg.grease = st.grease_on;
	cfg.ext_blocks = ext_mode(&st, data[1] >> 6);
	CHECK(kpnp_delivery_create(&arena, &cfg, kpnp_time_of(st.now), &st.d) == KPNP_OK);
	if ((data[1] >> 6) >= 2u) {
		give_blocks(&st, data[1] >> 6);
	}
	memset(g_rx_seen, 0, sizeof g_rx_seen);
	memset(g_rx_bytes, 0, sizeof g_rx_bytes);

	while (ops < MAX_OPS && fz_cur_u8(&cur, &op)) {
		ops++;
		dispatch_op(&st, &cur, op, &rx_next_seq);
		check_delivered_monotone(&st);
		CHECK(st.tx_empty <= st.rx_received);
	}
	return 0;
}
