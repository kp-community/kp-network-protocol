/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The fuzz target of two delivery objects over a fuzzed link.

   Input layout:
     byte 0: config (bits 0..1: window index, including small windows so messages exceed the window;
                     bits 2..3: history index; bit 4: ignore_rate; bit 5: grease; bits 6..7: peer_hello timing)
     byte 1: MTU index (low nibble), rate index (high nibble)
     rest:   phase-1 operations: queue messages (including messages larger than the window on stream 0),
             queue FILEDATA on stream 1, queue direct messages, poll either side onto an in-flight buffer,
             deliver any in-flight packet (reordering), duplicate, drop, cut, advance time, or change peer rate.

   Phase 2 switches to a clean, lossless, in-order link and pumps both sides until every queued message has
   arrived and every unacknowledged stream byte has been acknowledged.

   Invariants checked throughout and at the end:
     - every stream message sent on client stream 0, server stream 0, and server stream 1 arrives EXACTLY ONCE,
       IN ORDER, byte-for-byte identical — including messages larger than the window;
     - emitted datagrams stay within the peer MTU and empty datagrams never outnumber received ones;
     - direct messages handed up match permitted types for the sender side, and each is, byte for byte, one the
       peer queued (its first body byte names it), handed up at most once. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define FUZZ_TARGET "fuzz_delivery_pair"
#include "base/kpnp_arith.h"
#include "base/kpnp_count.h"
#include "conn/kpnp_delivery.h"
#include "fuzz_check.h"
#include "fuzz_delivery_oracle.h"
#include "kpnp/arena.h"
#include "kpnp/registry.h"
#include "kpnp_test_arena.h"

#define MAX_INPUT 4096u
#define MAX_OPS 256u
#define ARENA_BYTES (1u << 19)
#define CONN_ID 0x5E01C2A7u
#define DG_MAX 1400u
#define MAX_FLIGHT 64u
#define MAX_MSGS_PER_STREAM 64u
#define MAX_BODY_STORE 16384u
#define MAX_CLEAN_STEPS 4000u
#define MAX_DIRECTS 256u /* direct messages queued in one run: at most one per operation */

static const uint64_t g_windows[] = { 256u, 512u, 1024u, 4096u };
static const size_t g_histories[] = { 8u, 16u, 32u, 64u };
static const uint32_t g_mtus[] = { 576u, 600u, 1000u, 1200u, 1392u };
static const uint64_t g_rates[] = { 25000u, 50000u, 100000u, 500000u, 1000000u, 10000000u };
static const uint64_t g_dts[] = {
	0u, 1000u, 5000u, 10000u, 25000u, 50000u, 100000u, 250000u,
	500000u, 750000u, 1000000u, 1500000u, 2000000u, 3000000u, 5000000u, 10000000u,
};
static const uint64_t g_c0_types[] = { KPNP_MSG_HELLO, KPNP_MSG_PARAM, KPNP_MSG_COMMAND, KPNP_MSG_USERINFO, KPNP_MSG_CEVENT };
static const uint64_t g_s0_types[] = { KPNP_MSG_HELLO, KPNP_MSG_PARAM, KPNP_MSG_EVENT, KPNP_MSG_LEGACY };
static const uint64_t g_s1_types[] = { KPNP_MSG_FILEDATA };

#define CH_C2S0 0u
#define CH_S2C0 1u
#define CH_S2C1 2u

typedef struct msg_rec {
	uint64_t type;
	size_t off;
	size_t len;
} msg_rec;

typedef struct channel {
	msg_rec msgs[MAX_MSGS_PER_STREAM];
	size_t sent_n;
	size_t recv_n;
	size_t store_used;
	uint64_t framed_total;
	uint8_t store[MAX_BODY_STORE];
} channel;

/* A direct message queued: who sent it and its length; its body is direct_byte(id, i). */
typedef struct direct_rec {
	uint32_t sender;
	size_t len;
	bool received;
} direct_rec;

typedef struct packet {
	uint32_t to; /* 0 = client, 1 = server */
	size_t n;
	uint8_t b[DG_MAX];
} packet;

typedef struct pair_state {
	kpnp_arena arena[2];
	kpnp_delivery *d[2];
	uint64_t now;
	uint64_t last_rx[2];
	uint64_t rx_count[2];
	uint64_t tx_empty[2];
	uint64_t window[2];
	uint64_t max_msg;
	uint32_t mtu[2];
	uint64_t rate[2];
	bool hello_exchanged;
	packet flight[MAX_FLIGHT];
	size_t flight_n;
	channel ch[3];
	direct_rec directs[MAX_DIRECTS];
	size_t directs_n;
	uint64_t empty_directs[2]; /* direct messages of no body queued by each side */
	uint64_t empty_received[2];
} pair_state;

static uint8_t g_pair_mem[2][ARENA_BYTES];
static uint8_t g_msg_scratch[6144];
static pair_state g_ps;

static size_t channel_of(uint32_t sender, uint32_t stream)
{
	if (sender == 0u) {
		return CH_C2S0;
	}
	return stream == 0u ? CH_S2C0 : CH_S2C1;
}

static bool all_received(const pair_state *ps)
{
	size_t i;

	for (i = 0u; i < 3u; i++) {
		if (ps->ch[i].recv_n != ps->ch[i].sent_n) {
			return false;
		}
	}
	return true;
}

static bool all_acked(const pair_state *ps)
{
	static const struct {
		uint32_t sender;
		uint32_t sid;
	} map[3] = { { 0u, 0u }, { 1u, 0u }, { 1u, 1u } };
	size_t i;

	for (i = 0u; i < 3u; i++) {
		kpnp_stream_id id = kpnp_stream_id_of(map[i].sid);
		uint64_t u = kpnp_delivery_unacked(ps->d[map[i].sender], id).v;
		uint64_t d = kpnp_delivery_delivered(ps->d[map[i].sender ^ 1u], id).v;

		if (u != ps->ch[i].framed_total || d != ps->ch[i].framed_total) {
			return false;
		}
	}
	return true;
}

static void check_emitted_pair(pair_state *ps, uint32_t side, const uint8_t *buf, size_t n)
{
	uint32_t max_len = ps->hello_exchanged ? ps->mtu[side ^ 1u] : KPNP_PRE_HELLO_MTU;
	size_t hlen = (buf[0] & 0x01u) != 0u ? KPNP_HEADER_WITH_ACK : KPNP_HEADER_MIN;

	CHECK(n >= hlen && n <= max_len);
	if (n == hlen) {
		ps->tx_empty[side]++;
		CHECK(ps->tx_empty[side] <= ps->rx_count[side]);
	}
}

/* Byte i of the body of direct message id: the first byte is the id, so a body names its message. */
static uint8_t direct_byte(size_t id, size_t i)
{
	return (uint8_t)(i == 0u ? id : id * 7u + i * 13u + 1u);
}

/* A direct message handed up to side: one the peer queued, byte for byte, and not handed up before. */
static void check_direct(pair_state *ps, uint32_t side, const kpnp_delivery_msg *m)
{
	uint32_t sender = side ^ 1u;
	direct_rec *r;
	size_t i;

	CHECK(m->type.v == (side == 0u ? KPNP_MSG_SNAP : KPNP_MSG_INPUT));
	if (m->body.n == 0u) {
		ps->empty_received[side]++;
		CHECK(ps->empty_received[side] <= ps->empty_directs[sender]);
		return;
	}
	CHECK(m->body.p[0] < ps->directs_n);
	r = &ps->directs[m->body.p[0]];
	CHECK(r->sender == sender && r->len == m->body.n && !r->received);
	for (i = 0u; i < m->body.n; i++) {
		CHECK(m->body.p[i] == direct_byte(m->body.p[0], i));
	}
	r->received = true;
}

static void queue_direct(pair_state *ps, uint32_t sender, size_t len)
{
	uint8_t body[128];
	size_t id = ps->directs_n;
	size_t i;
	kpnp_result res;

	if (id >= MAX_DIRECTS || len > sizeof body) {
		return;
	}
	for (i = 0u; i < len; i++) {
		body[i] = direct_byte(id, i);
	}
	res = kpnp_delivery_direct(ps->d[sender], kpnp_msg_type_of(sender == 0u ? KPNP_MSG_INPUT : KPNP_MSG_SNAP),
		kpnp_span_of(body, len), kpnp_time_of(ps->now + 500000u));
	if (res != KPNP_OK) {
		return;
	}
	if (len == 0u) {
		ps->empty_directs[sender]++;
		return;
	}
	ps->directs[id].sender = sender;
	ps->directs[id].len = len;
	ps->directs[id].received = false;
	ps->directs_n++;
}

static void drain_side(pair_state *ps, uint32_t side)
{
	kpnp_delivery_msg m;
	kpnp_result res;

	while ((res = kpnp_delivery_next(ps->d[side], &m)) == KPNP_OK) {
		if (m.place == KPNP_PLACE_S0 || m.place == KPNP_PLACE_S1) {
			uint32_t sender = side ^ 1u;
			uint32_t sid = m.place == KPNP_PLACE_S0 ? 0u : 1u;
			channel *c = &ps->ch[channel_of(sender, sid)];
			const msg_rec *want;

			CHECK(c->recv_n < c->sent_n);
			want = &c->msgs[c->recv_n];
			CHECK(m.stream.v == sid && m.type.v == want->type && m.body.n == want->len);
			if (want->len > 0u) {
				CHECK(memcmp(m.body.p, c->store + want->off, want->len) == 0);
			}
			c->recv_n++;
		} else {
			CHECK(m.place == KPNP_PLACE_D);
			check_direct(ps, side, &m);
		}
	}
	CHECK(res == KPNP_EMPTY);
}

static void deliver_bytes(pair_state *ps, uint32_t to, const uint8_t *b, size_t n)
{
	uint8_t copy[DG_MAX];
	kpnp_result res;

	memcpy(copy, b, n);
	res = kpnp_delivery_datagram(ps->d[to], kpnp_span_of(copy, n), kpnp_time_of(ps->now));
	CHECK(res == KPNP_OK || res == KPNP_DISCARDED);
	if (res == KPNP_OK) {
		ps->last_rx[to] = ps->now;
		ps->rx_count[to]++;
		drain_side(ps, to);
	}
}

static void deliver_flight_at(pair_state *ps, size_t idx, bool keep)
{
	packet pkt;

	if (idx >= ps->flight_n) {
		return;
	}
	pkt = ps->flight[idx];
	if (!keep) {
		ps->flight[idx] = ps->flight[--ps->flight_n];
	}
	deliver_bytes(ps, pkt.to, pkt.b, pkt.n);
}

static void poll_into_flight(pair_state *ps, uint32_t side)
{
	uint8_t buf[DG_MAX];
	size_t len = 0u;
	kpnp_result res = kpnp_delivery_poll(ps->d[side], kpnp_time_of(ps->now), kpnp_mspan_of(buf, sizeof buf), &len);

	if (res == KPNP_EMPTY) {
		return;
	}
	CHECK(res == KPNP_OK);
	check_emitted_pair(ps, side, buf, len);
	if (ps->flight_n < MAX_FLIGHT) {
		ps->flight[ps->flight_n].to = side ^ 1u;
		ps->flight[ps->flight_n].n = len;
		memcpy(ps->flight[ps->flight_n].b, buf, len);
		ps->flight_n++;
	}
}

static void queue_stream_msg(pair_state *ps, uint32_t sender, uint32_t sid, uint64_t type, size_t body_len)
{
	channel *c = &ps->ch[channel_of(sender, sid)];
	uint8_t head[20];
	size_t hlen;
	size_t i;
	kpnp_result res;

	if (body_len > sizeof g_msg_scratch || body_len > ps->max_msg) {
		return;
	}
	if (c->sent_n >= MAX_MSGS_PER_STREAM || c->store_used + body_len > MAX_BODY_STORE) {
		return;
	}
	for (i = 0u; i < body_len; i++) {
		g_msg_scratch[i] = (uint8_t)((uint8_t)c->sent_n ^ (uint8_t)(i & 0xFFu) ^ (uint8_t)(i >> 8));
	}
	res = kpnp_delivery_stream(ps->d[sender], kpnp_stream_id_of(sid), kpnp_msg_type_of(type),
		kpnp_span_of(g_msg_scratch, body_len));
	if (res == KPNP_E_BUFFER || res == KPNP_E_LIMIT) {
		return;
	}
	CHECK(res == KPNP_OK);
	hlen = fz_put_varint(head, type);
	hlen += fz_put_varint(head + hlen, body_len);
	c->msgs[c->sent_n].type = type;
	c->msgs[c->sent_n].off = c->store_used;
	c->msgs[c->sent_n].len = body_len;
	if (body_len > 0u) {
		memcpy(c->store + c->store_used, g_msg_scratch, body_len);
		c->store_used += body_len;
	}
	c->framed_total += hlen + body_len;
	c->sent_n++;
}

static void exchange_hello(pair_state *ps)
{
	uint32_t side;

	for (side = 0u; side < 2u; side++) {
		uint32_t peer = side ^ 1u;
		kpnp_delivery_limits lim = {
			ps->mtu[peer], kpnp_rate_of(ps->rate[peer]), ps->window[peer],
			ps->max_msg, kpnp_dur_of(25000u),
		};

		CHECK(kpnp_delivery_peer_hello(ps->d[side], &lim, kpnp_time_of(ps->now)) == KPNP_OK);
	}
	ps->hello_exchanged = true;
}

static void advance_phase1(pair_state *ps, uint64_t dt)
{
	uint64_t min_rx = ps->last_rx[0] < ps->last_rx[1] ? ps->last_rx[0] : ps->last_rx[1];

	if (ps->now + dt <= min_rx + UINT64_C(20000000)) {
		ps->now += dt;
	}
}

static void clean_drain(pair_state *ps)
{
	uint32_t steps;
	uint32_t side;
	kpnp_delivery_end_info ei;

	if (!ps->hello_exchanged) {
		exchange_hello(ps);
	}
	while (ps->flight_n > 0u) {
		deliver_flight_at(ps, 0u, false);
	}
	for (steps = 0u; steps < MAX_CLEAN_STEPS; steps++) {
		bool moved = false;
		uint64_t next_t = kpnp_time_never().v;

		for (side = 0u; side < 2u; side++) {
			uint8_t buf[DG_MAX];
			size_t len = 0u;
			kpnp_result res;

			while ((res = kpnp_delivery_poll(ps->d[side], kpnp_time_of(ps->now),
				kpnp_mspan_of(buf, sizeof buf), &len)) == KPNP_OK) {
				check_emitted_pair(ps, side, buf, len);
				deliver_bytes(ps, side ^ 1u, buf, len);
				moved = true;
			}
			CHECK(res == KPNP_EMPTY);
		}
		if (all_received(ps) && all_acked(ps)) {
			break; /* what goes on now is keep-alives, a second apart, which a received datagram no longer hastens */
		}
		for (side = 0u; side < 2u; side++) {
			uint64_t w = kpnp_delivery_wake(ps->d[side]).v;

			if (w < next_t) {
				next_t = w;
			}
		}
		if (next_t == kpnp_time_never().v) {
			break;
		}
		ps->now = next_t > ps->now ? next_t : (moved ? ps->now : ps->now + 1000u);
	}
	CHECK(all_received(ps));
	CHECK(all_acked(ps));
	for (side = 0u; side < 2u; side++) {
		CHECK(kpnp_delivery_end(ps->d[side], &ei) == KPNP_E_STATE);
	}
}

static void dispatch_op(pair_state *ps, fz_cursor *cur, uint8_t op)
{
	uint8_t a = 0u;
	uint8_t b = 0u;

	switch (op & 0x0Fu) {
	case 0u:
		if (fz_cur_u8(cur, &a) && fz_cur_u8(cur, &b)) {
			uint32_t sender = a & 1u;
			uint32_t sid = sender == 1u ? ((a >> 1) & 1u) : 0u;
			uint64_t type = sid == 1u ? g_s1_types[b % COUNT_OF(g_s1_types)]
				: (sender == 0u ? g_c0_types[b % COUNT_OF(g_c0_types)] : g_s0_types[b % COUNT_OF(g_s0_types)]);

			queue_stream_msg(ps, sender, sid, type, (size_t)(a >> 2) * 8u);
		}
		break;
	case 1u:
		if (fz_cur_u8(cur, &a)) {
			uint32_t sender = a & 1u;
			size_t len = (size_t)ps->window[sender ^ 1u] + 128u + (size_t)(a >> 1) * 4u;

			if (!ps->hello_exchanged) {
				exchange_hello(ps);
			}
			queue_stream_msg(ps, sender, 0u, sender == 0u ? KPNP_MSG_CEVENT : KPNP_MSG_EVENT, len);
		}
		break;
	case 2u:
		if (fz_cur_u8(cur, &a)) {
			queue_direct(ps, a & 1u, (size_t)(a >> 1));
		}
		break;
	case 3u:
	case 4u:
		poll_into_flight(ps, (op & 0x0Fu) == 3u ? 0u : 1u);
		break;
	case 5u:
	case 6u:
		if (ps->flight_n > 0u && fz_cur_u8(cur, &a)) {
			deliver_flight_at(ps, (size_t)(a % ps->flight_n), (op & 0x0Fu) == 6u);
		}
		break;
	case 7u:
		if (ps->flight_n > 0u && fz_cur_u8(cur, &a)) {
			size_t idx = (size_t)(a % ps->flight_n);

			ps->flight[idx] = ps->flight[--ps->flight_n];
		}
		break;
	case 8u:
		CHECK(kpnp_delivery_cut(ps->d[(op >> 4) & 1u], kpnp_time_of(ps->now)) == KPNP_DISCARDED);
		break;
	case 9u:
		advance_phase1(ps, g_dts[op >> 4]);
		break;
	case 10u:
		if (!ps->hello_exchanged) {
			exchange_hello(ps);
		}
		break;
	case 11u:
	{
		uint32_t who = (op >> 4) & 1u;
		uint64_t r = g_rates[(op >> 5) % COUNT_OF(g_rates)];

		ps->rate[who ^ 1u] = r;
		CHECK(kpnp_delivery_peer_rate(ps->d[who], kpnp_rate_of(r), kpnp_time_of(ps->now)) == KPNP_OK);
		break;
	}
	default:
		if (ps->flight_n > 0u) {
			deliver_flight_at(ps, 0u, false);
		}
		break;
	}
}

static void init_pair(uint8_t b0, uint8_t b1)
{
	uint32_t side;
	uint32_t mtu = g_mtus[(b1 & 0x0Fu) % COUNT_OF(g_mtus)];
	uint64_t rate = g_rates[(b1 >> 4) % COUNT_OF(g_rates)];

	memset(&g_ps, 0, sizeof g_ps);
	g_ps.window[0] = g_windows[b0 & 3u];
	g_ps.window[1] = (b0 & 0x20u) != 0u ? g_windows[((b0 & 3u) + 1u) & 3u] : g_ps.window[0];
	g_ps.max_msg = 6144u;
	g_ps.now = 1000000u;
	g_ps.last_rx[0] = g_ps.now;
	g_ps.last_rx[1] = g_ps.now;
	g_ps.mtu[0] = mtu;
	g_ps.mtu[1] = mtu;
	g_ps.rate[0] = rate;
	g_ps.rate[1] = rate;

	for (side = 0u; side < 2u; side++) {
		kpnp_arena_config ac;
		kpnp_delivery_config cfg;

		kpnp_test_arena_start(&g_ps.arena[side]);
		ac = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_pair_mem[side], sizeof g_pair_mem[side]), NULL);
		CHECK(kpnp_arena_init(&g_ps.arena[side], &ac) == KPNP_OK);

		memset(&cfg, 0, sizeof cfg);
		cfg.side = side == 0u ? KPNP_FROM_CLIENT : KPNP_FROM_SERVER;
		cfg.conn = kpnp_conn_id_of(CONN_ID);
		cfg.own.mtu = g_ps.mtu[side];
		cfg.own.rate = kpnp_rate_of(g_ps.rate[side]);
		cfg.own.window = g_ps.window[side];
		cfg.own.max_message = g_ps.max_msg;
		cfg.own.ack_delay = kpnp_dur_of(25000u);
		cfg.send_queue[0] = 24576u;
		cfg.send_queue[1] = 24576u;
		cfg.direct_queue = 2048u;
		cfg.history = g_histories[(b0 >> 2) & 3u];
		cfg.pacing.keepalive = kpnp_dur_of(1000000u);
		cfg.pacing.idle = kpnp_dur_of(30000000u);
		cfg.pacing.close_gap = kpnp_dur_of(50000u);
		cfg.pacing.ignore_rate = (b0 >> 4) & 1u;
		cfg.grease = (b0 >> 5) & 1u;
		CHECK(kpnp_delivery_create(&g_ps.arena[side], &cfg, kpnp_time_of(g_ps.now), &g_ps.d[side]) == KPNP_OK);
	}
	if ((b0 & 0xC0u) == 0u || g_ps.window[0] < KPNP_PRE_HELLO_STREAM_OFFSET ||
		g_ps.window[1] < KPNP_PRE_HELLO_STREAM_OFFSET) {
		exchange_hello(&g_ps);
	}
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	fz_cursor cur;
	uint8_t op;
	uint32_t ops = 0u;

	if (size < 2u || size > MAX_INPUT) {
		return 0;
	}
	cur.p = data;
	cur.n = size;
	cur.at = 2u;
	init_pair(data[0], data[1]);
	while (ops < MAX_OPS && fz_cur_u8(&cur, &op)) {
		ops++;
		dispatch_op(&g_ps, &cur, op);
	}
	clean_drain(&g_ps);
	return 0;
}
