/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The fuzz target of size and rate pacing (sm/kpnp_pacing.h, Sections 4.5, 5.5, 5.6).

   Input layout:
     byte 0: flags (bit 0: ignore_rate, bits 1..2: start time index, bits 3..5: idle index, bits 6..7: close_gap)
     byte 1: keepalive index (bits 0..2)
     rest:   a sequence of operations driving peer_hello, peer_rate (including mid-burst), may_send,
             sent, received, empty sends, backwards time, extreme rates/MTUs, and timers.

   Properties checked against an independent oracle (using exact 128-bit unsigned arithmetic in C11):
     - over every interval [t_i, t_j] of sent datagrams with messages (when ignore_rate is 0),
       bytes_sent * 1_000_000 <= sum(rate_k * dt_k) + max_burst_in_interval * 1_000_000;
     - backwards time adds no tokens, wakes at max(now, bucket_at) + wait, never rewinds last_sent/last_received,
       and never inflates counts.paced;
     - empty datagrams are allowed iff empty_sent < received and do not consume rate allowance;
     - datagrams above mtu are always refused with wake = never;
     - close_time yields 3 copies within 2 * min(close_gap, 1s) <= 2s, and never for copy >= 3;
     - no arithmetic overflow or assertion failure at extreme rates, MTUs, or timestamps near UINT64_MAX. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define FUZZ_TARGET "fuzz_pacing"
#include "base/kpnp_arith.h"
#include "base/kpnp_count.h"
#include "fuzz_check.h"
#include "fuzz_delivery_oracle.h"
#include "sm/kpnp_pacing.h"

#define MAX_INPUT 4096u
#define MAX_OPS 384u
#define MAX_SENDS 384u
#define MAX_SEGS 256u
#define UNITS UINT64_C(1000000)
#define RATE_FLOOR UINT64_C(2500)
#define RATE_CEIL UINT64_C(4294967295)
#define MTU_FLOOR 576u
#define IDLE_FLOOR_US UINT64_C(30000000)
#define CLOSE_GAP_CEIL_US UINT64_C(1000000)
#define PACING_BUF_BYTES 512u

static const uint64_t g_starts[] = { 0u, 1000000u, UINT64_MAX - 10000000u, UINT64_MAX - 100u };
static const uint64_t g_rates[] = {
	0u, 1u, 2499u, 2500u, 2501u, 7000u, 25000u, 27840u,
	27850u, 100000u, 1000000u, 10000000u, 100000000u, RATE_CEIL, RATE_CEIL + 1u, UINT64_MAX,
};
static const uint32_t g_mtus[] = { 0u, 100u, 575u, 576u, 577u, 1392u, 1u << 20, UINT32_MAX };
static const uint64_t g_dts[] = {
	0u, 1u, 10u, 999u, 1000u, 5000u, 15200u, 50000u,
	100000u, 230400u, 500000u, 1000000u, 5000000u, 30000000u, 86400000000u, UINT64_MAX,
};
static const uint64_t g_idles[] = { 0u, 1000u, 5000000u, 29999999u, 30000000u, 60000000u, 90000000u, UINT64_MAX };
static const uint64_t g_gaps[] = { 0u, 50000u, 1000000u, 60000000u };
static const uint64_t g_keepalives[] = { 0u, 1u, 1000u, 100000u, 1000000u, 5000000u, 60000000u, UINT64_MAX };

static _Alignas(16) uint8_t g_pacing_buf[PACING_BUF_BYTES];

typedef struct u128 {
	uint64_t hi;
	uint64_t lo;
} u128;

static u128 u128_sat_add(u128 a, u128 b)
{
	u128 r;

	r.lo = a.lo + b.lo;
	r.hi = a.hi + b.hi + (r.lo < a.lo ? 1u : 0u);
	if (r.hi < a.hi || (r.hi == a.hi && r.lo < a.lo)) {
		r.hi = UINT64_MAX;
		r.lo = UINT64_MAX;
	}
	return r;
}

static bool u128_gt(u128 a, u128 b)
{
	return a.hi != b.hi ? a.hi > b.hi : a.lo > b.lo;
}

static u128 u128_mul64(uint64_t a, uint64_t b)
{
	uint64_t a0 = a & UINT32_MAX;
	uint64_t a1 = a >> 32;
	uint64_t b0 = b & UINT32_MAX;
	uint64_t b1 = b >> 32;
	uint64_t p00 = a0 * b0;
	uint64_t p01 = a0 * b1;
	uint64_t p10 = a1 * b0;
	uint64_t p11 = a1 * b1;
	uint64_t mid = (p00 >> 32) + (p01 & UINT32_MAX) + (p10 & UINT32_MAX);
	u128 r;

	r.lo = (p00 & UINT32_MAX) | (mid << 32);
	r.hi = p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32);
	return r;
}

static uint64_t clamp_rate_m(uint64_t r)
{
	if (r < RATE_FLOOR) {
		return RATE_FLOOR;
	}
	return r > RATE_CEIL ? RATE_CEIL : r;
}

static uint32_t clamp_mtu_m(uint32_t m)
{
	return m < MTU_FLOOR ? MTU_FLOOR : m;
}

static uint64_t burst_m(uint64_t rate, uint32_t mtu)
{
	uint64_t tenth = rate / 10u;
	uint64_t two_mtu = 2u * (uint64_t)mtu;

	return tenth > two_mtu ? tenth : two_mtu;
}

typedef struct rate_seg {
	uint64_t t;
	uint64_t rate;
	uint64_t burst;
} rate_seg;

typedef struct send_rec {
	uint64_t t;
	uint64_t len;
	size_t seg;
} send_rec;

typedef struct pacing_state {
	kpnp_pacing *p;
	uint64_t now;
	uint64_t p_now; /* latest time passed into kpnp_pacing (matches bucket_at) */
	uint64_t last_sent;
	uint64_t last_recv;
	uint64_t keepalive;
	uint64_t idle;
	uint64_t close_gap;
	uint64_t received;
	uint64_t empty_sent;
	uint64_t paced_total;
	bool held;
	uint64_t held_since;
	uint32_t ignore_rate;
	uint32_t mtu;
	uint64_t rate;
	rate_seg segs[MAX_SEGS];
	size_t nsegs;
	send_rec sends[MAX_SENDS];
	size_t nsends;
	bool has_fail;
	uint64_t fail_t;
	size_t fail_len;
} pacing_state;

static void push_seg(pacing_state *st, uint64_t t_eff, uint64_t rate, uint32_t mtu)
{
	if (st->nsegs == MAX_SEGS) {
		return;
	}
	st->segs[st->nsegs].t = t_eff;
	st->segs[st->nsegs].rate = rate;
	st->segs[st->nsegs].burst = burst_m(rate, mtu);
	st->nsegs++;
}

static u128 span_allowance(const pacing_state *st, size_t seg_i, uint64_t from, size_t seg_j, uint64_t to)
{
	u128 acc = { 0u, 0u };
	uint64_t max_b = st->segs[seg_i].burst;
	uint64_t cur_t = from;
	size_t k;

	for (k = seg_i; k < seg_j; k++) {
		uint64_t next_t = st->segs[k + 1u].t;

		if (next_t > cur_t) {
			acc = u128_sat_add(acc, u128_mul64(st->segs[k].rate, next_t - cur_t));
			cur_t = next_t;
		}
		if (st->segs[k + 1u].burst > max_b) {
			max_b = st->segs[k + 1u].burst;
		}
	}
	if (to > cur_t) {
		acc = u128_sat_add(acc, u128_mul64(st->segs[seg_j].rate, to - cur_t));
	}
	return u128_sat_add(acc, u128_mul64(max_b, UNITS));
}

static void check_bound_latest(const pacing_state *st)
{
	size_t j;
	uint64_t bytes = 0u;
	size_t i;

	if (st->ignore_rate != 0u || st->nsends == 0u) {
		return;
	}
	j = st->nsends - 1u;
	for (i = j + 1u; i-- > 0u;) {
		bytes += st->sends[i].len;
		CHECK(!u128_gt(u128_mul64(bytes, UNITS),
			span_allowance(st, st->sends[i].seg, st->sends[i].t, st->sends[j].seg, st->sends[j].t)));
	}
}

static void note_hold(pacing_state *st, uint64_t base)
{
	if (!st->held) {
		st->held = true;
		st->held_since = base;
	}
}

static void note_sent_msg(pacing_state *st, uint64_t len, bool record)
{
	if (st->held) {
		uint64_t dt = st->now >= st->held_since ? st->now - st->held_since : 0u;

		st->paced_total = fz_sat_add(st->paced_total, dt);
		st->held = false;
	}
	if (st->ignore_rate == 0u && st->now > st->p_now) {
		st->p_now = st->now;
	}
	if (st->now > st->last_sent) {
		st->last_sent = st->now;
	}
	st->has_fail = false;
	CHECK(kpnp_pacing_counts_of(st->p)->paced.v == st->paced_total);
	if (record && st->nsends < MAX_SENDS && st->nsegs > 0u) {
		st->sends[st->nsends].t = st->p_now;
		st->sends[st->nsends].len = len;
		st->sends[st->nsends].seg = st->nsegs - 1u;
		st->nsends++;
		check_bound_latest(st);
	}
}

static void op_timers(const pacing_state *st)
{
	uint64_t dt_s = st->now >= st->last_sent ? st->now - st->last_sent : 0u;
	uint64_t dt_r = st->now >= st->last_recv ? st->now - st->last_recv : 0u;
	kpnp_time_us ka_at;
	kpnp_time_us idle_at;
	kpnp_time_us want_wake;

	CHECK(kpnp_pacing_keepalive_due(st->p, kpnp_time_of(st->now)) == (dt_s >= st->keepalive));
	CHECK(kpnp_pacing_idle_expired(st->p, kpnp_time_of(st->now)) == (dt_r >= st->idle));
	ka_at = kpnp_time_add(kpnp_time_of(st->last_sent), kpnp_dur_of(st->keepalive), &ka_at)
		? ka_at : kpnp_time_never();
	idle_at = kpnp_time_add(kpnp_time_of(st->last_recv), kpnp_dur_of(st->idle), &idle_at)
		? idle_at : kpnp_time_never();
	want_wake = ka_at.v < idle_at.v ? ka_at : idle_at;
	CHECK(kpnp_pacing_wake(st->p).v == want_wake.v);
	CHECK(kpnp_pacing_close_time(st->p, kpnp_time_of(st->now), 0u).v == st->now);
	CHECK(kpnp_pacing_close_time(st->p, kpnp_time_of(st->now), 1u).v == fz_sat_add(st->now, st->close_gap));
	CHECK(kpnp_pacing_close_time(st->p, kpnp_time_of(st->now), 2u).v == fz_sat_add(st->now, st->close_gap * 2u));
	CHECK(kpnp_pacing_close_time(st->p, kpnp_time_of(st->now), 3u).v == kpnp_time_never().v);
	CHECK(kpnp_pacing_close_time(st->p, kpnp_time_of(st->now), UINT32_MAX).v == kpnp_time_never().v);
}

static size_t pick_len(const pacing_state *st, uint8_t sel)
{
	switch (sel & 7u) {
	case 0u:
		return 0u;
	case 1u:
		return 1u;
	case 2u:
		return 20u;
	case 3u:
		return (size_t)(st->mtu - 1u);
	case 4u:
		return (size_t)st->mtu;
	case 5u:
		return st->mtu < UINT32_MAX ? (size_t)st->mtu + 1u : (size_t)st->mtu;
	case 6u:
		return 576u;
	default:
		return 1u + (size_t)sel * 6u;
	}
}

static void op_send(pacing_state *st, size_t len, bool wait_for_wake)
{
	kpnp_time_us at;
	bool ok = kpnp_pacing_may_send(st->p, len, kpnp_time_of(st->now), &at);

	if (len > st->mtu) {
		CHECK(!ok && at.v == kpnp_time_never().v);
		return;
	}
	if (!ok) {
		uint64_t base = st->now < st->p_now ? st->p_now : st->now;

		CHECK(at.v > base || at.v == kpnp_time_never().v);
		note_hold(st, base);
		st->has_fail = true;
		st->fail_t = st->now;
		st->fail_len = len;
		if (!wait_for_wake || at.v == kpnp_time_never().v) {
			return;
		}
		st->now = at.v;
		CHECK(kpnp_pacing_may_send(st->p, len, kpnp_time_of(st->now), &at));
	}
	kpnp_pacing_sent(st->p, len, true, kpnp_time_of(st->now));
	note_sent_msg(st, len, true);
}

static void op_backwards(pacing_state *st, uint64_t back)
{
	kpnp_time_us at;
	uint64_t earlier = back > st->now ? 0u : st->now - back;

	if (st->now == 0u) {
		return;
	}
	if (st->has_fail && earlier <= st->fail_t && st->fail_len <= st->mtu) {
		CHECK(!kpnp_pacing_may_send(st->p, st->fail_len, kpnp_time_of(earlier), &at));
		CHECK(at.v > st->p_now || at.v == kpnp_time_never().v);
	}
	st->now = earlier;
	op_timers(st);
}

static void op_drain(pacing_state *st)
{
	kpnp_time_us at;
	uint32_t k;

	for (k = 0u; k < 8u && st->nsends < MAX_SENDS; k++) {
		if (!kpnp_pacing_may_send(st->p, st->mtu, kpnp_time_of(st->now), &at)) {
			note_hold(st, st->now < st->p_now ? st->p_now : st->now);
			break;
		}
		kpnp_pacing_sent(st->p, st->mtu, true, kpnp_time_of(st->now));
		note_sent_msg(st, st->mtu, true);
	}
}

static void op_empty_send(pacing_state *st, uint8_t a)
{
	size_t len = (a & 1u) != 0u ? (size_t)st->mtu + ((a & 2u) != 0u ? 1u : 0u) : 0u;

	CHECK(kpnp_pacing_may_send_empty(st->p) == (st->empty_sent < st->received));
	if (kpnp_pacing_may_send_empty(st->p)) {
		kpnp_pacing_sent(st->p, len, false, kpnp_time_of(st->now));
		st->empty_sent++;
		if (st->now > st->last_sent) {
			st->last_sent = st->now;
		}
		CHECK(kpnp_pacing_counts_of(st->p)->paced.v == st->paced_total);
	}
}

static void op_hello(pacing_state *st, uint8_t a)
{
	uint32_t raw_mtu = g_mtus[a & 7u];
	uint64_t raw_rate = g_rates[(a >> 4) & 0x0Fu];

	kpnp_pacing_peer_hello(st->p, raw_mtu, kpnp_rate_of(raw_rate), kpnp_time_of(st->now));
	if (st->now > st->p_now) {
		st->p_now = st->now;
	}
	st->mtu = clamp_mtu_m(raw_mtu);
	st->rate = clamp_rate_m(raw_rate);
	CHECK(kpnp_pacing_mtu(st->p) == st->mtu);
	push_seg(st, st->p_now, st->rate, st->mtu);
	st->has_fail = false;
}

static void op_rate(pacing_state *st, uint64_t raw_rate)
{
	kpnp_pacing_peer_rate(st->p, kpnp_rate_of(raw_rate), kpnp_time_of(st->now));
	if (st->now > st->p_now) {
		st->p_now = st->now;
	}
	st->rate = clamp_rate_m(raw_rate);
	push_seg(st, st->p_now, st->rate, st->mtu);
	st->has_fail = false;
}

static void dispatch_op(pacing_state *st, fz_cursor *cur, uint8_t op)
{
	uint8_t a = 0u;

	switch (op & 0x0Fu) {
	case 0u:
		if (st->nsegs < MAX_SEGS && fz_cur_u8(cur, &a)) {
			op_hello(st, a);
		}
		break;
	case 1u:
		if (st->nsegs < MAX_SEGS) {
			op_rate(st, g_rates[op >> 4]);
		}
		break;
	case 2u:
		st->now = fz_sat_add(st->now, g_dts[op >> 4]);
		break;
	case 3u:
	case 4u:
		if (fz_cur_u8(cur, &a)) {
			op_send(st, pick_len(st, a), (op & 0x0Fu) == 4u);
		}
		break;
	case 5u:
		op_backwards(st, g_dts[op >> 4]);
		break;
	case 6u:
		kpnp_pacing_received(st->p, kpnp_time_of(st->now));
		st->received++;
		if (st->now > st->last_recv) {
			st->last_recv = st->now;
		}
		break;
	case 7u:
		op_empty_send(st, op >> 4);
		break;
	case 8u:
		op_drain(st);
		break;
	case 9u:
		if (fz_cur_u8(cur, &a)) {
			size_t len = (a & 1u) != 0u ? SIZE_MAX : (st->mtu < UINT32_MAX ? (size_t)st->mtu + 1000u : SIZE_MAX);

			kpnp_pacing_sent(st->p, len, true, kpnp_time_of(st->now));
			note_sent_msg(st, len, false);
		}
		break;
	default:
		op_timers(st);
		break;
	}
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	fz_cursor cur;
	kpnp_pacing_config cfg;
	pacing_state st;
	uint32_t ops = 0u;
	uint8_t op;

	if (size < 2u || size > MAX_INPUT) {
		return 0;
	}
	cur.p = data;
	cur.n = size;
	cur.at = 2u;

	memset(&st, 0, sizeof st);
	st.ignore_rate = data[0] & 1u;
	st.now = g_starts[(data[0] >> 1) & 3u];
	st.p_now = st.now;
	st.last_sent = st.now;
	st.last_recv = st.now;
	cfg.keepalive = kpnp_dur_of(g_keepalives[data[1] & 7u]);
	cfg.idle = kpnp_dur_of(g_idles[(data[0] >> 3) & 7u]);
	cfg.close_gap = kpnp_dur_of(g_gaps[(data[0] >> 6) & 3u]);
	cfg.ignore_rate = st.ignore_rate;
	st.keepalive = cfg.keepalive.v;
	st.idle = cfg.idle.v < IDLE_FLOOR_US ? IDLE_FLOOR_US : cfg.idle.v;
	st.close_gap = cfg.close_gap.v > CLOSE_GAP_CEIL_US ? CLOSE_GAP_CEIL_US : cfg.close_gap.v;

	CHECK(kpnp_pacing_size() <= sizeof g_pacing_buf);
	st.p = (kpnp_pacing *)g_pacing_buf;
	kpnp_pacing_init(st.p, &cfg, kpnp_time_of(st.now));
	st.mtu = 576u;
	st.rate = 25000u;
	CHECK(kpnp_pacing_mtu(st.p) == st.mtu);
	push_seg(&st, st.p_now, st.rate, st.mtu);

	while (ops < MAX_OPS && fz_cur_u8(&cur, &op)) {
		ops++;
		dispatch_op(&st, &cur, op);
		CHECK(kpnp_pacing_may_send_empty(st.p) == (st.empty_sent < st.received));
		CHECK(kpnp_pacing_counts_of(st.p)->empty_sent == st.empty_sent);
	}
	return 0;
}
