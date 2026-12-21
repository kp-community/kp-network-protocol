/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The fuzz target of the acknowledgement window (sm/kpnp_ackwin.h, Sections 5.3 and 5.4).

   Input layout:
     byte 0: config (bits 0..2: history index, bits 3..4: start time index)
     byte 1: ack delay selectors (bits 0..2: peer_delay index, bits 4..6: own_delay index)
     rest:   a sequence of operations executed in order until bytes run out or MAX_OPS is reached.

   Properties checked against an independent model (nothing taken from kpnp_ackwin.c):
     - every reported acknowledged or lost range names a sequence and slot that was actually sent with ranges;
     - no (sequence, slot) pair is ever reported twice (neither acked twice, lost twice, nor both);
     - an acknowledgement only reports sequences named by ack/ack_bits and within 16384 of the last sent,
       and count-based losses are at least 3 below the highest acknowledged sequence;
     - the 16384th unacknowledged datagram is sent and sending then stops with KPNP_E_CLOSED (never on on_ack);
     - backwards time returns KPNP_E_INVALID on sent/on_ack/on_time and changes nothing;
     - receive-side classification matches an independent 16-bit/32-bit sliding window, DUPLICATE/TOO_OLD
       do not alter ack/ack_bits/ack_due, ack_delay_ms is always at most 255, ack_due obeys own_delay and
       the 16th-datagram rule, and kpnp_ackwin_wake never sleeps past ack_due. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define FUZZ_TARGET "fuzz_ackwin"
#include "base/kpnp_arith.h"
#include "base/kpnp_count.h"
#include "fuzz_check.h"
#include "fuzz_delivery_oracle.h"
#include "kpnp/codec/header.h"
#include "sm/kpnp_ackwin.h"

#define MAX_INPUT 4096u
#define MAX_OPS 512u
#define MAX_SEND 70000u /* large enough to reach 16384 unacked and 16-bit TX wrap-around */
#define ACKWIN_BUF_BYTES 32768u
#define BACKOFF_CAP_US UINT64_C(2000000)

/* Each sent datagram with ranges records its range offset as (seq * 8 + slot), length 1, stream (slot & 1). */
#define SLOT_STRIDE 8u
#define RANGE_UNSENT 0u
#define RANGE_LIVE 1u
#define RANGE_REPORTED 2u

static const size_t g_histories[] = { 1u, 2u, 3u, 4u, 8u, 16u, 32u, 128u };
static const uint64_t g_starts[] = { 0u, 1000000u, UINT64_MAX - 5000000u, UINT64_MAX - 50u };
static const uint64_t g_delays[] = { 0u, 1000u, 25000u, 100000u, 255000u, 500000u, 5000000u, UINT64_MAX };
static const uint64_t g_dts[] = {
	0u, 1u, 999u, 1000u, 24999u, 25000u, 100000u, 250000u,
	500000u, 1000000u, 2000000u, 5000000u, 10000000u, 60000000u, 2000000000u, UINT64_MAX,
};
static const uint64_t g_periods[] = { 0u, 1u, 1000u, 250000u, 1000000u, 2000000u, 10000000u, UINT64_MAX };
static const uint32_t g_bits_table[] = {
	0x00000000u, 0x00000001u, 0x00000002u, 0x00000004u,
	0x00000007u, 0x00000008u, 0x000000FFu, 0x0000FFFFu,
	0x55555555u, 0xAAAAAAAAu, 0x80000000u, 0xC0000001u,
	0x7FFFFFFFu, 0xFFFFFFFEu, 0xFFFFFFFFu, 0x00010001u,
};
static const uint16_t g_rx_bases[] = { 0u, 1u, 32u, 0x7FF0u, 0x8000u, 0xFFE0u, 0xFFF0u, 0xFFFFu };

/* Independent per-slot state of every datagram sent in a run. Only the used prefix is cleared after each input. */
static uint8_t g_slot_state[MAX_SEND * KPNP_ACKWIN_RANGES];
/* The period each datagram with ranges was sent with (zero: P of the moment); written when it is sent. */
static uint64_t g_sent_period[MAX_SEND];
static _Alignas(KPNP_ACKWIN_ALIGN) uint8_t g_win_buf[ACKWIN_BUF_BYTES];

typedef struct ack_view_model {
	bool is_ack;
	bool has_view;
	uint64_t acked;
	uint32_t bits;
	uint64_t last_sent;
} ack_view_model;

typedef struct ackwin_state {
	kpnp_ackwin *w;
	fz_rx_win rx;
	uint64_t now;
	uint64_t w_now; /* latest time actually passed into kpnp_ackwin */
	uint64_t highest_rx_at;
	bool owed;
	uint64_t ask_at;
	uint64_t late_due;
	uint32_t after_ask;
	uint64_t own_delay;
	uint64_t peer_delay;
	uint64_t sent_count;
	bool have_acked;
	uint64_t newest_acked;
	size_t live_ranges;
	size_t reported_ranges;
	size_t history;
	size_t in_history;
	uint64_t dirty_slots;
} ackwin_state;

/* Independent extension of a 16-bit ack field relative to last_sent (Section 5.3 wrap rule). */
static bool extend_ack(uint16_t ack16, uint64_t last_sent, uint64_t *out)
{
	uint16_t last16 = (uint16_t)(last_sent & 0xFFFFu);
	int32_t delta = (int32_t)(uint16_t)(ack16 - last16);

	if (delta >= 0x8000) {
		delta -= 0x10000;
	}
	if (delta < 0) {
		uint64_t back = (uint64_t)(-delta);

		if (back > last_sent) {
			return false;
		}
		*out = last_sent - back;
		return true;
	}
	if ((uint64_t)delta > UINT64_MAX - last_sent) {
		return false;
	}
	*out = last_sent + (uint64_t)delta;
	return true;
}

static bool ack_names_seq(uint64_t acked, uint32_t bits, uint64_t last_sent, uint64_t s)
{
	uint64_t d;

	if (s > acked || s > last_sent || last_sent - s > KPNP_ACK_RANGE_MAX) {
		return false;
	}
	d = acked - s;
	if (d == 0u) {
		return true;
	}
	return d <= KPNP_ACK_BITS && ((bits >> (d - 1u)) & 1u) != 0u;
}

static uint64_t expected_ack_due(const ackwin_state *st)
{
	uint64_t by_delay;

	if (!st->owed) {
		return kpnp_time_never().v;
	}
	by_delay = fz_sat_add(st->ask_at, st->own_delay);
	return st->late_due < by_delay ? st->late_due : by_delay;
}

static void check_range_once(ackwin_state *st, const kpnp_ack_range *r, const ack_view_model *vm)
{
	uint64_t slot = r->off.v % SLOT_STRIDE;
	uint64_t seq = r->off.v / SLOT_STRIDE;
	size_t idx;

	CHECK(r->len == 1u);
	CHECK(slot < KPNP_ACKWIN_RANGES);
	CHECK(r->stream.v == (slot & 1u));
	CHECK(seq < st->sent_count);
	idx = (size_t)(seq * KPNP_ACKWIN_RANGES + slot);
	CHECK(g_slot_state[idx] == RANGE_LIVE);
	g_slot_state[idx] = RANGE_REPORTED;
	CHECK(st->live_ranges > 0u);
	st->live_ranges--;
	st->reported_ranges++;
	if (vm->has_view) {
		if (vm->is_ack) {
			CHECK(ack_names_seq(vm->acked, vm->bits, vm->last_sent, seq));
		} else {
			CHECK(!ack_names_seq(vm->acked, vm->bits, vm->last_sent, seq));
			CHECK(st->have_acked && seq + 3u <= st->newest_acked);
		}
	}
}

static void check_report(ackwin_state *st, const kpnp_ack_report *rep, const ack_view_model *base)
{
	ack_view_model vm = *base;
	uint64_t seen_seq[2u * KPNP_ACKWIN_REPORT]; /* the acked and the lost each name up to KPNP_ACKWIN_REPORT */
	size_t nseen = 0u;
	size_t i;

	CHECK(rep->acked_n <= KPNP_ACKWIN_REPORT);
	CHECK(rep->lost_n <= KPNP_ACKWIN_REPORT);
	vm.is_ack = true;
	for (i = 0u; i < rep->acked_n; i++) {
		uint64_t s = rep->acked[i].off.v / SLOT_STRIDE;

		check_range_once(st, &rep->acked[i], &vm);
		if (nseen == 0u || seen_seq[nseen - 1u] != s) {
			seen_seq[nseen++] = s;
		}
	}
	vm.is_ack = false;
	for (i = 0u; i < rep->lost_n; i++) {
		uint64_t s = rep->lost[i].range.off.v / SLOT_STRIDE;

		uint64_t rtt = kpnp_ackwin_rtt(st->w).v;
		uint64_t floor_p = fz_sat_add(fz_sat_add(rtt, rtt / 8u), st->peer_delay);

		check_range_once(st, &rep->lost[i].range, &vm);
		if (vm.has_view) {
			/* 5.4: a loss by count does not double, and a doubling ends only with the ack: the back-off the
			   datagram was sent with is passed on (at least P), and none when it was sent with P of the moment */
			uint64_t given = g_sent_period[s];

			CHECK(rep->lost[i].backoff.v == (given == 0u ? 0u : given > floor_p ? given : floor_p));
		} else {
			uint64_t max_b = floor_p > BACKOFF_CAP_US ? floor_p : BACKOFF_CAP_US;

			CHECK(rep->lost[i].backoff.v >= floor_p && rep->lost[i].backoff.v <= max_b);
		}
		if (nseen == 0u || seen_seq[nseen - 1u] != s) {
			seen_seq[nseen++] = s;
		}
	}
	CHECK(st->in_history >= nseen);
	st->in_history -= nseen;
}

static void op_send(ackwin_state *st, size_t n, uint64_t period)
{
	kpnp_ack_range ranges[KPNP_ACKWIN_RANGES];
	kpnp_seq seq = kpnp_ackwin_next_seq(st->w);
	bool full_before = kpnp_ackwin_history_full(st->w);
	uint64_t since = st->have_acked ? seq.v - st->newest_acked : seq.v + 1u;
	kpnp_result res;
	size_t i;

	CHECK(seq.v == st->sent_count);
	CHECK(full_before == (st->in_history >= st->history));
	if (seq.v >= MAX_SEND) {
		return;
	}
	if (n > KPNP_ACKWIN_RANGES) {
		n = KPNP_ACKWIN_RANGES;
	}
	for (i = 0u; i < n; i++) {
		ranges[i].stream = kpnp_stream_id_of((uint32_t)(i & 1u));
		ranges[i].off = kpnp_stream_off_of(seq.v * SLOT_STRIDE + i);
		ranges[i].len = 1u;
	}
	res = kpnp_ackwin_sent(st->w, seq, kpnp_time_of(st->now), n > 0u ? ranges : NULL, n, kpnp_dur_of(period));
	if (since > KPNP_ACK_RANGE_MAX) {
		CHECK(res == KPNP_E_CLOSED);
		CHECK(kpnp_ackwin_next_seq(st->w).v == st->sent_count);
		return;
	}
	if (n > 0u && full_before) {
		CHECK(res == KPNP_E_LIMIT);
		CHECK(kpnp_ackwin_next_seq(st->w).v == st->sent_count);
		return;
	}
	CHECK(res == KPNP_OK);
	st->w_now = st->now;
	if (n > 0u) {
		g_sent_period[seq.v] = period;
		for (i = 0u; i < n; i++) {
			size_t idx = (size_t)(seq.v * KPNP_ACKWIN_RANGES + i);

			CHECK(g_slot_state[idx] == RANGE_UNSENT);
			g_slot_state[idx] = RANGE_LIVE;
			st->live_ranges++;
		}
		st->in_history++;
	}
	st->sent_count++;
	if (st->sent_count > st->dirty_slots) {
		st->dirty_slots = st->sent_count;
	}
}

static void op_send_burst(ackwin_state *st, uint32_t count)
{
	uint32_t i;

	for (i = 0u; i < count && st->sent_count < MAX_SEND; i++) {
		kpnp_seq seq = kpnp_ackwin_next_seq(st->w);
		uint64_t since = st->have_acked ? seq.v - st->newest_acked : seq.v + 1u;
		kpnp_result res = kpnp_ackwin_sent(st->w, seq, kpnp_time_of(st->now), NULL, 0u, kpnp_dur_of(0u));

		if (since > KPNP_ACK_RANGE_MAX) {
			CHECK(res == KPNP_E_CLOSED);
			break;
		}
		CHECK(res == KPNP_OK);
		st->w_now = st->now;
		st->sent_count++;
	}
}

static void update_newest_acked(ackwin_state *st, uint64_t acked, uint32_t bits, uint64_t last_sent)
{
	uint64_t d = acked > last_sent ? acked - last_sent : 0u;

	for (; d <= KPNP_ACK_BITS && d <= acked; d++) {
		uint64_t s = acked - d;

		if (ack_names_seq(acked, bits, last_sent, s)) {
			if (!st->have_acked || s > st->newest_acked) {
				st->have_acked = true;
				st->newest_acked = s;
			}
			return;
		}
	}
}

static void op_on_ack(ackwin_state *st, const kpnp_header *h)
{
	kpnp_ack_report rep;
	ack_view_model vm;
	uint32_t spins = 0u;

	memset(&vm, 0, sizeof vm);
	vm.last_sent = st->sent_count > 0u ? st->sent_count - 1u : 0u;
	vm.bits = h->ack_bits;
	if ((h->flags & KPNP_HEADER_ACK) != 0u && st->sent_count > 0u) {
		vm.has_view = extend_ack(h->ack.v, vm.last_sent, &vm.acked);
		if (vm.has_view) {
			update_newest_acked(st, vm.acked, vm.bits, vm.last_sent);
		}
	}
	do {
		CHECK(kpnp_ackwin_on_ack(st->w, h, kpnp_time_of(st->now), &rep) == KPNP_OK);
		st->w_now = st->now;
		if ((h->flags & KPNP_HEADER_ACK) == 0u || !vm.has_view) {
			CHECK(rep.acked_n == 0u && rep.lost_n == 0u && !rep.more);
		} else {
			check_report(st, &rep, &vm);
		}
		spins++;
		CHECK(spins <= st->history + 4u);
	} while (rep.more);
}

static void op_on_ack_rel(ackwin_state *st, uint8_t op, uint8_t arg1)
{
	kpnp_header h;
	int32_t rel = (int32_t)(op >> 4) * 3 - 32;

	memset(&h, 0, sizeof h);
	h.size = (uint32_t)sizeof h;
	h.flags = (arg1 & 0x10u) != 0u ? (KPNP_HEADER_FIXED | KPNP_HEADER_ACK) : KPNP_HEADER_FIXED;
	h.ack = kpnp_seq16_of((uint16_t)((uint64_t)st->sent_count + (uint64_t)(int64_t)rel));
	h.ack_bits = g_bits_table[arg1 & 0x0Fu];
	h.ack_delay_ms = (arg1 & 0x20u) != 0u ? 255u : (uint8_t)(arg1 >> 2);
	op_on_ack(st, &h);
}

static void op_on_ack_abs(ackwin_state *st, uint16_t ack16, uint8_t arg1)
{
	kpnp_header h;

	memset(&h, 0, sizeof h);
	h.size = (uint32_t)sizeof h;
	h.flags = KPNP_HEADER_FIXED | KPNP_HEADER_ACK;
	h.ack = kpnp_seq16_of(ack16);
	h.ack_bits = g_bits_table[arg1 & 0x0Fu];
	h.ack_delay_ms = (arg1 & 0x80u) != 0u ? 255u : arg1;
	op_on_ack(st, &h);
}

static void op_on_time(ackwin_state *st)
{
	kpnp_ack_report rep;
	ack_view_model vm;
	uint32_t spins = 0u;

	memset(&vm, 0, sizeof vm);
	do {
		CHECK(kpnp_ackwin_on_time(st->w, kpnp_time_of(st->now), &rep) == KPNP_OK);
		st->w_now = st->now;
		CHECK(rep.acked_n == 0u);
		check_report(st, &rep, &vm);
		spins++;
		CHECK(spins <= st->history + 4u);
	} while (rep.more);
}

static void op_recv(ackwin_state *st, uint16_t seq16, bool asks_ack)
{
	kpnp_rx_class want = fz_rx_classify(&st->rx, seq16);
	kpnp_rx_class got = kpnp_ackwin_classify(st->w, kpnp_seq16_of(seq16));
	uint64_t due_before = kpnp_ackwin_ack_due(st->w).v;

	CHECK(got == want);
	kpnp_ackwin_record(st->w, kpnp_seq16_of(seq16), asks_ack, kpnp_time_of(st->now));
	st->w_now = st->now;
	if (want == KPNP_RX_DUPLICATE || want == KPNP_RX_TOO_OLD) {
		CHECK(kpnp_ackwin_ack_due(st->w).v == due_before);
		return;
	}
	fz_rx_record(&st->rx, seq16);
	if (want == KPNP_RX_NEWER) {
		st->highest_rx_at = st->w_now;
	}
	if (st->owed) {
		if (st->after_ask < KPNP_ACK_EVERY) {
			st->after_ask++;
			if (st->after_ask == KPNP_ACK_EVERY) {
				st->late_due = st->w_now;
			}
		}
	} else if (asks_ack) {
		st->owed = true;
		st->ask_at = st->w_now;
		st->late_due = kpnp_time_never().v;
		st->after_ask = 0u;
	}
	CHECK(kpnp_ackwin_classify(st->w, kpnp_seq16_of(seq16)) != KPNP_RX_NEWER);
	CHECK(kpnp_ackwin_ack_due(st->w).v == expected_ack_due(st));
}

static void op_ack_fields(ackwin_state *st)
{
	kpnp_header h;

	memset(&h, 0, sizeof h);
	h.size = (uint32_t)sizeof h;
	h.flags = KPNP_HEADER_FIXED;
	kpnp_ackwin_ack_fields(st->w, kpnp_time_of(st->now), &h);
	st->w_now = st->now;
	if (!st->rx.any) {
		CHECK((h.flags & KPNP_HEADER_ACK) == 0u);
		return;
	}
	{
		uint64_t ms = (st->w_now - st->highest_rx_at) / 1000u;
		uint32_t want_ms = ms > KPNP_ACK_DELAY_MAX ? KPNP_ACK_DELAY_MAX : (uint32_t)ms;

		CHECK((h.flags & KPNP_HEADER_ACK) != 0u);
		CHECK(h.ack.v == (uint16_t)(st->rx.highest & 0xFFFFu));
		CHECK(h.ack_bits == st->rx.bits);
		CHECK(h.ack_delay_ms == want_ms);
		st->owed = false;
		st->after_ask = 0u;
		st->late_due = kpnp_time_never().v;
		CHECK(kpnp_ackwin_ack_due(st->w).v == kpnp_time_never().v);
	}
}

static void op_backwards_time(ackwin_state *st, uint64_t back)
{
	kpnp_time_us earlier;
	kpnp_time_us due_before;
	kpnp_time_us wake_before;
	kpnp_seq seq_before;
	bool full_before;
	kpnp_header h;
	kpnp_ack_report rep;

	if (st->w_now == 0u) {
		return;
	}
	earlier = kpnp_time_of(back > st->w_now ? 0u : st->w_now - back);
	if (earlier.v == st->w_now) {
		earlier.v--;
	}
	due_before = kpnp_ackwin_ack_due(st->w);
	wake_before = kpnp_ackwin_wake(st->w);
	seq_before = kpnp_ackwin_next_seq(st->w);
	full_before = kpnp_ackwin_history_full(st->w);
	memset(&h, 0, sizeof h);
	h.size = (uint32_t)sizeof h;
	h.flags = KPNP_HEADER_FIXED | KPNP_HEADER_ACK;
	CHECK(kpnp_ackwin_sent(st->w, seq_before, earlier, NULL, 0u, kpnp_dur_of(0u)) == KPNP_E_INVALID);
	CHECK(kpnp_ackwin_on_ack(st->w, &h, earlier, &rep) == KPNP_E_INVALID);
	CHECK(kpnp_ackwin_on_time(st->w, earlier, &rep) == KPNP_E_INVALID);
	CHECK(kpnp_ackwin_ack_due(st->w).v == due_before.v);
	CHECK(kpnp_ackwin_wake(st->w).v == wake_before.v);
	CHECK(kpnp_ackwin_next_seq(st->w).v == seq_before.v);
	CHECK(kpnp_ackwin_history_full(st->w) == full_before);
}

static void op_wrong_seq(ackwin_state *st, uint64_t delta)
{
	kpnp_seq wrong = kpnp_seq_of(st->sent_count + (delta == 0u ? 1u : delta));

	CHECK(kpnp_ackwin_sent(st->w, wrong, kpnp_time_of(st->now), NULL, 0u, kpnp_dur_of(0u)) == KPNP_E_INVALID);
	CHECK(kpnp_ackwin_next_seq(st->w).v == st->sent_count);
}

static void op_set_delays(ackwin_state *st, uint8_t arg1)
{
	st->own_delay = g_delays[arg1 & 7u];
	st->peer_delay = g_delays[(arg1 >> 4) & 7u];
	kpnp_ackwin_own_ack_delay(st->w, kpnp_dur_of(st->own_delay));
	kpnp_ackwin_peer_ack_delay(st->w, kpnp_dur_of(st->peer_delay));
}

static void dispatch_op(ackwin_state *st, fz_cursor *cur, uint8_t op)
{
	uint8_t a = 0u;
	uint16_t a16 = 0u;

	switch (op & 0x0Fu) {
	case 0u:
		if (fz_cur_u8(cur, &a)) {
			op_send(st, (size_t)(a % 5u), g_periods[(a >> 4) & 7u]);
		}
		break;
	case 1u:
		st->now = fz_sat_add(st->now, g_dts[op >> 4]);
		break;
	case 2u:
		if (fz_cur_u8(cur, &a)) {
			op_on_ack_rel(st, op, a);
		}
		break;
	case 3u:
		if (fz_cur_u16(cur, &a16) && fz_cur_u8(cur, &a)) {
			op_on_ack_abs(st, a16, a);
		}
		break;
	case 4u:
		op_on_time(st);
		break;
	case 5u:
		if (fz_cur_u8(cur, &a)) {
			op_recv(st, (uint16_t)(g_rx_bases[op >> 5] + (uint16_t)(a & 0x3Fu)), (a & 0x40u) != 0u);
		}
		break;
	case 6u:
		if (fz_cur_u16(cur, &a16)) {
			op_recv(st, a16, (op & 0x10u) != 0u);
		}
		break;
	case 7u:
		op_ack_fields(st);
		break;
	case 8u:
		op_send_burst(st, (uint32_t)(1u + (op >> 4)) * 64u);
		break;
	case 9u:
		op_backwards_time(st, g_dts[op >> 4] == 0u ? 1u : g_dts[op >> 4]);
		break;
	case 10u:
		op_wrong_seq(st, UINT64_C(1) + (uint64_t)(op >> 4));
		break;
	case 11u:
		if (fz_cur_u8(cur, &a)) {
			op_set_delays(st, a);
		}
		break;
	default:
		if (fz_cur_u8(cur, &a)) {
			int32_t off = (int32_t)(a & 0x3Fu) - 34;

			op_recv(st, (uint16_t)((int32_t)(st->rx.highest & 0xFFFFu) + off), (op & 0x10u) != 0u);
		}
		break;
	}
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	fz_cursor cur;
	kpnp_ackwin_config cfg;
	ackwin_state st;
	uint32_t ops = 0u;
	uint8_t op;

	if (size < 2u || size > MAX_INPUT) {
		return 0;
	}
	cur.p = data;
	cur.n = size;
	cur.at = 2u;

	memset(&st, 0, sizeof st);
	st.history = g_histories[data[0] & 7u];
	st.now = g_starts[(data[0] >> 3) & 3u];
	st.w_now = st.now;
	st.late_due = kpnp_time_never().v;
	st.own_delay = g_delays[(data[1] >> 4) & 7u];
	st.peer_delay = g_delays[data[1] & 7u];

	cfg.history = st.history;
	CHECK(kpnp_ackwin_size(&cfg) <= sizeof g_win_buf);
	st.w = (kpnp_ackwin *)g_win_buf;
	CHECK(kpnp_ackwin_init(st.w, &cfg, kpnp_time_of(st.now)) == KPNP_OK);
	kpnp_ackwin_own_ack_delay(st.w, kpnp_dur_of(st.own_delay));
	kpnp_ackwin_peer_ack_delay(st.w, kpnp_dur_of(st.peer_delay));

	while (ops < MAX_OPS && fz_cur_u8(&cur, &op)) {
		ops++;
		dispatch_op(&st, &cur, op);
		CHECK(kpnp_ackwin_next_seq(st.w).v == st.sent_count);
		CHECK(kpnp_ackwin_history_full(st.w) == (st.in_history >= st.history));
		CHECK(kpnp_ackwin_ack_due(st.w).v == expected_ack_due(&st));
		CHECK(kpnp_ackwin_wake(st.w).v <= kpnp_ackwin_ack_due(st.w).v);
		CHECK(st.reported_ranges <= st.dirty_slots * KPNP_ACKWIN_RANGES);
	}
	if (st.dirty_slots > 0u) {
		memset(g_slot_state, 0, (size_t)(st.dirty_slots * KPNP_ACKWIN_RANGES));
	}
	return 0;
}
