/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.simlink: the simulator's own parts. The virtual link alone (loss within binomial bounds, burst loss, jitter,
   duplication, reordering, the bottleneck queue, the mtu drop, the same seed giving the same fates), the virtual
   clock's order, the trace's difference finder, and each oracle shown to fire on a planted breach: a datagram of
   577 bytes before the HELLO, a rate broken by one byte, a byte delivered twice, a rate change the sweep must split
   at, an acknowledgement that is late or missing, a datagram after CLOSE, and the rest of 5.1 to 5.6 that it
   checks. Every planted case has a control beside it that is legal and must pass. */

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "acutest.h"
#include "sim_clock.h"
#include "sim_link.h"
#include "sim_oracle.h"
#include "sim_scenario.h"
#include "sim_trace.h"

#define CONN 0x5E01C2A7u
#define SEC UINT64_C(1000000)

/* ---- the link ---- */

static sim_link_cfg flat(void)
{
	sim_link_cfg c;

	memset(&c, 0, sizeof c);
	return c;
}

static uint64_t isqrt(uint64_t v)
{
	uint64_t r = 0u;

	while ((r + 1u) * (r + 1u) <= v) {
		r++;
	}
	return r;
}

/* Sends n datagrams one a millisecond and returns how many were lost. */
static uint64_t count_lost(sim_link *l, uint64_t n, uint64_t *longest)
{
	uint64_t lost = 0u;
	uint64_t run = 0u;
	uint64_t i;

	*longest = 0u;
	for (i = 0u; i < n; i++) {
		sim_link_out out;

		sim_link_send(l, i * 1000u, 100u, &out);
		if (out.fate == SIM_FATE_LOST) {
			lost++;
			run++;
			*longest = run > *longest ? run : *longest;
		} else {
			run = 0u;
		}
	}
	return lost;
}

static void loss_within_binomial_bounds(void)
{
	static const uint32_t RATES[] = {0u, 10u, 100u, 500u, 900u, 1000u};
	size_t i;

	for (i = 0u; i < sizeof RATES / sizeof RATES[0]; i++) {
		sim_link_cfg c = flat();
		sim_link l;
		uint64_t n = 100000u;
		uint64_t mean = n * RATES[i] / 1000u;
		uint64_t sd = isqrt(n * RATES[i] * (1000u - RATES[i]) / 1000000u);
		uint64_t longest;
		uint64_t lost;

		c.loss_pm = RATES[i];
		sim_link_init(&l, &c, 7u);
		lost = count_lost(&l, n, &longest);
		TEST_CHECK(lost + 5u * sd >= mean && lost <= mean + 5u * sd);
		TEST_MSG("loss %u per mille: %llu of %llu lost, mean %llu sd %llu", (unsigned)RATES[i], (unsigned long long)lost,
			(unsigned long long)n, (unsigned long long)mean, (unsigned long long)sd);
		TEST_CHECK(l.counts.lost == lost && l.counts.sent == n);
	}
}

static void burst_loss_comes_in_runs(void)
{
	sim_link_cfg c = flat();
	sim_link burst;
	sim_link plain;
	uint64_t longest_burst;
	uint64_t longest_plain;
	uint64_t lost;

	c.to_bad_pm = 50u;
	c.to_good_pm = 100u;
	c.bad_loss_pm = 800u;
	sim_link_init(&burst, &c, 11u);
	lost = count_lost(&burst, 100000u, &longest_burst);
	/* a third of the time in the bad state, losing four in five of its datagrams: about 27 per cent */
	TEST_CHECK(lost > 22000u && lost < 31000u);
	TEST_MSG("burst model lost %llu of 100000", (unsigned long long)lost);

	c = flat();
	c.loss_pm = 267u;
	sim_link_init(&plain, &c, 11u);
	(void)count_lost(&plain, 100000u, &longest_plain);
	TEST_CHECK(longest_burst > longest_plain);
	TEST_MSG("longest run of losses: burst %llu, flat %llu", (unsigned long long)longest_burst,
		(unsigned long long)longest_plain);
}

static void jitter_stays_in_its_range(void)
{
	sim_link_cfg c = flat();
	sim_link l;
	uint64_t i;
	uint64_t least = UINT64_MAX;
	uint64_t most = 0u;

	c.delay_us = 1000u;
	c.jitter_us = 500u;
	sim_link_init(&l, &c, 3u);
	for (i = 0u; i < 20000u; i++) {
		sim_link_out out;

		sim_link_send(&l, 0u, 100u, &out);
		TEST_ASSERT(out.fate == SIM_FATE_ARRIVES && out.copies == 1u);
		least = out.at[0] < least ? out.at[0] : least;
		most = out.at[0] > most ? out.at[0] : most;
	}
	TEST_CHECK(least >= 1000u && most <= 1500u);
	TEST_CHECK(least == 1000u && most == 1500u);
}

static void duplicates_arrive_twice_and_later(void)
{
	sim_link_cfg c = flat();
	sim_link l;
	uint64_t i;
	uint64_t twice = 0u;

	c.dup_pm = 100u;
	c.jitter_us = 200u;
	sim_link_init(&l, &c, 5u);
	for (i = 0u; i < 50000u; i++) {
		sim_link_out out;

		sim_link_send(&l, 0u, 100u, &out);
		if (out.copies == 2u) {
			twice++;
			TEST_CHECK(out.at[1] > out.at[0]);
		}
	}
	TEST_CHECK(twice > 4500u && twice < 5500u);
	TEST_CHECK(l.counts.duplicated == twice);
}

static void reordered_datagrams_arrive_late(void)
{
	sim_link_cfg c = flat();
	sim_link l;
	sim_link_out out;

	c.delay_us = 100u;
	c.reorder_pm = 1000u;
	c.reorder_us = 5000u;
	sim_link_init(&l, &c, 1u);
	sim_link_send(&l, 10u, 100u, &out);
	TEST_CHECK(out.fate == SIM_FATE_ARRIVES && out.reordered == 1 && out.at[0] == 10u + 100u + 5000u);
	TEST_CHECK(l.counts.reordered == 1u);
}

static void bottleneck_queue_drops_at_the_tail(void)
{
	sim_link_cfg c = flat();
	sim_link l;
	uint64_t arrive[10];
	size_t arrived = 0u;
	size_t dropped = 0u;
	size_t i;

	c.rate = 1000u;      /* a thousand bytes a second */
	c.queue_bytes = 3000u;
	sim_link_init(&l, &c, 1u);
	for (i = 0u; i < 10u; i++) {
		sim_link_out out;

		sim_link_send(&l, 0u, 1000u, &out);
		if (out.fate == SIM_FATE_ARRIVES) {
			arrive[arrived++] = out.at[0];
		} else {
			TEST_CHECK(out.fate == SIM_FATE_QUEUE_DROP);
			dropped++;
		}
	}
	TEST_CHECK(arrived == 3u && dropped == 7u);
	TEST_CHECK(arrive[0] == SEC && arrive[1] == 2u * SEC && arrive[2] == 3u * SEC);
	TEST_CHECK(l.counts.dropped_queue == 7u);
}

static void bottleneck_drains_with_time(void)
{
	sim_link_cfg c = flat();
	sim_link l;
	sim_link_out out;

	c.rate = 1000u;
	c.queue_bytes = 1000u;
	sim_link_init(&l, &c, 1u);
	sim_link_send(&l, 0u, 1000u, &out);
	TEST_CHECK(out.fate == SIM_FATE_ARRIVES);
	sim_link_send(&l, 0u, 1000u, &out);
	TEST_CHECK(out.fate == SIM_FATE_QUEUE_DROP);
	sim_link_send(&l, 2u * SEC, 1000u, &out);
	TEST_CHECK(out.fate == SIM_FATE_ARRIVES && out.at[0] == 3u * SEC);
}

static void mtu_drop_counts_a_breach(void)
{
	sim_link_cfg c = flat();
	sim_link l;
	sim_link_out out;

	c.mtu = 576u;
	sim_link_init(&l, &c, 1u);
	sim_link_send(&l, 0u, 576u, &out);
	TEST_CHECK(out.fate == SIM_FATE_ARRIVES);
	sim_link_send(&l, 0u, 577u, &out);
	TEST_CHECK(out.fate == SIM_FATE_MTU_DROP && l.counts.dropped_mtu == 1u);
}

static void same_seed_same_fates(void)
{
	sim_link_cfg c = flat();
	sim_link a;
	sim_link b;
	sim_link other;
	uint64_t i;
	int differ = 0;

	c.loss_pm = 200u;
	c.jitter_us = 5000u;
	c.dup_pm = 50u;
	c.reorder_pm = 100u;
	c.reorder_us = 9000u;
	sim_link_init(&a, &c, 99u);
	sim_link_init(&b, &c, 99u);
	sim_link_init(&other, &c, 100u);
	for (i = 0u; i < 5000u; i++) {
		sim_link_out oa, ob, oo;

		sim_link_send(&a, i, 200u, &oa);
		sim_link_send(&b, i, 200u, &ob);
		sim_link_send(&other, i, 200u, &oo);
		TEST_ASSERT(oa.fate == ob.fate && oa.copies == ob.copies && oa.at[0] == ob.at[0] && oa.at[1] == ob.at[1]);
		differ |= oa.fate != oo.fate || oa.at[0] != oo.at[0];
	}
	TEST_CHECK(differ);
}

/* ---- the clock and the trace ---- */

static void clock_orders_by_time_then_insertion(void)
{
	sim_clock c;
	sim_event e;
	uint64_t last = 0u;
	uint32_t i;

	sim_clock_init(&c);
	for (i = 0u; i < 1000u; i++) {
		TEST_ASSERT(sim_clock_push(&c, (i * 7919u) % 50u, SIM_EV_POLL, 0u, i));
	}
	for (i = 0u; i < 1000u; i++) {
		TEST_ASSERT(sim_clock_pop(&c, &e));
		TEST_CHECK(e.at >= last);
		last = e.at;
		TEST_CHECK(c.now == e.at);
	}
	TEST_CHECK(!sim_clock_pop(&c, &e));
	TEST_CHECK(sim_clock_push(&c, 100u, SIM_EV_POLL, 0u, 1u));
	TEST_CHECK(sim_clock_push(&c, 100u, SIM_EV_APP, 0u, 2u));
	TEST_CHECK(sim_clock_push(&c, 5u, SIM_EV_SCRIPT, 0u, 3u));   /* in the past: becomes now */
	TEST_ASSERT(sim_clock_pop(&c, &e));
	TEST_CHECK(e.arg == 3u && e.at == c.now);
	TEST_ASSERT(sim_clock_pop(&c, &e));
	TEST_CHECK(e.arg == 1u);
	sim_clock_free(&c);
}

static void trace_hash_and_difference(void)
{
	sim_trace a;
	sim_trace b;
	char ha[KPNP_SHA256_HEX_SIZE];
	char hb[KPNP_SHA256_HEX_SIZE];
	size_t line = 0u;

	sim_trace_init(&a);
	sim_trace_init(&b);
	sim_trace_line(&a, "t=%d one", 1);
	sim_trace_line(&a, "t=%d two", 2);
	sim_trace_line(&b, "t=%d one", 1);
	sim_trace_line(&b, "t=%d twp", 2);
	TEST_CHECK(sim_trace_first_diff(a.buf, a.len, b.buf, b.len, &line) == 1 && line == 2u);
	TEST_CHECK(sim_trace_first_diff(a.buf, a.len, a.buf, a.len, &line) == 0);
	sim_trace_hash(&a, ha);
	sim_trace_hash(&b, hb);
	TEST_CHECK(strlen(ha) == 64u && strcmp(ha, hb) != 0);
	sim_trace_free(&a);
	sim_trace_free(&b);
}

/* ---- datagrams built for the oracle, by hand, from 5.1 and 6.2 ---- */

typedef struct dgram {
	uint8_t b[2048];
	size_t n;
} dgram;

/* The header without acknowledgement fields. */
static void plain(dgram *d, uint16_t seq)
{
	d->b[0] = 0x40u;
	d->b[1] = (uint8_t)(CONN & 0xFFu);
	d->b[2] = (uint8_t)((CONN >> 8) & 0xFFu);
	d->b[3] = (uint8_t)((CONN >> 16) & 0xFFu);
	d->b[4] = (uint8_t)((CONN >> 24) & 0xFFu);
	d->b[5] = (uint8_t)(seq & 0xFFu);
	d->b[6] = (uint8_t)(seq >> 8);
	d->n = 7u;
}

/* The header with acknowledgement fields. */
static void acked(dgram *d, uint16_t seq, uint16_t ack, uint32_t bits, uint8_t delay)
{
	plain(d, seq);
	d->b[0] |= 0x01u;
	d->b[7] = (uint8_t)(ack & 0xFFu);
	d->b[8] = (uint8_t)(ack >> 8);
	d->b[9] = (uint8_t)bits;
	d->b[10] = (uint8_t)(bits >> 8);
	d->b[11] = (uint8_t)(bits >> 16);
	d->b[12] = (uint8_t)(bits >> 24);
	d->b[13] = delay;
	d->n = 14u;
}

static void add_message(dgram *d, uint64_t type, const uint8_t *body, size_t n)
{
	d->n += sim_varint_put(d->b + d->n, type);
	d->n += sim_varint_put(d->b + d->n, n);
	if (n != 0u) {
		memcpy(d->b + d->n, body, n);
	}
	d->n += n;
}

static void add_stream(dgram *d, uint64_t stream, uint64_t off, const uint8_t *data, size_t n)
{
	uint8_t body[1500];
	size_t h = sim_varint_put(body, stream);

	h += sim_varint_put(body + h, off);
	memcpy(body + h, data, n);
	add_message(d, 1u, body, h + n);
}

/* A datagram of exactly n bytes (136 or fewer, or 138 or more) without acknowledgement fields: one PAD fills it. */
static void padded(dgram *d, uint16_t seq, size_t n)
{
	uint8_t zeros[1500];
	size_t room = n - 7u;
	size_t body = room - 2u < 128u ? room - 2u : room - 3u;

	memset(zeros, 0, sizeof zeros);
	plain(d, seq);
	add_message(d, 0u, zeros, body);
	TEST_ASSERT(d->n == n);
}

static sim_oracle_cfg base_cfg(void)
{
	sim_oracle_cfg c;

	memset(&c, 0, sizeof c);
	c.conn = CONN;
	c.window[0] = c.window[1] = 4096u;
	c.max_message[0] = c.max_message[1] = 65536u;
	c.ack_delay_us[0] = c.ack_delay_us[1] = 25000u;
	c.rate_checked[0] = c.rate_checked[1] = 1u;
	return c;
}

static sim_oracle *fresh(void)
{
	sim_oracle_cfg c = base_cfg();
	sim_oracle *o = sim_oracle_new(&c);

	TEST_ASSERT(o != NULL);
	return o;
}

static sim_wire wire_of(uint32_t side, uint64_t t, const dgram *d)
{
	sim_wire w;

	w.side = side;
	w.t = t;
	w.p = d->b;
	w.n = d->n;
	return w;
}

static void sent(sim_oracle *o, uint32_t side, uint64_t t, const dgram *d)
{
	sim_wire w = wire_of(side, t, d);

	sim_oracle_sent(o, &w);
}

/* A datagram of the peer reaches side, which says it took it. */
static void arrived(sim_oracle *o, uint32_t side, uint64_t t, const dgram *d)
{
	sim_wire w = wire_of(side, t, d);

	sim_oracle_arrived(o, &w, SIM_TOOK_RECEIVED);
}

static void arrived_as(sim_oracle *o, const sim_wire *w, sim_took took)
{
	sim_oracle_arrived(o, w, took);
}

/* The application of side queues one message on stream 0. */
static void queue(sim_oracle *o, uint32_t side, uint64_t type, const uint8_t *body, size_t n)
{
	sim_msg m;

	m.type = type;
	m.body = body;
	m.len = n;
	sim_oracle_queued(o, side, 0u, &m);
}

/* Side is handed one message of type 29 on stream 0. */
static void handed(sim_oracle *o, uint32_t side, const uint8_t *body, size_t n)
{
	sim_msg m;

	m.type = 29u;
	m.body = body;
	m.len = n;
	sim_oracle_message(o, side, 0u, 0u, &m);
}

static void expect_breach(sim_oracle *o, uint64_t end, const char *needle)
{
	TEST_CHECK(sim_oracle_finish(o, end) != 0u);
	TEST_CHECK(sim_oracle_first(o) != NULL && strstr(sim_oracle_first(o), needle) != NULL);
	TEST_MSG("first breach: %s", sim_oracle_first(o) != NULL ? sim_oracle_first(o) : "(none)");
	sim_oracle_free(o);
}

/* The server of a test that has only the client speak owes nothing: its connection is closed. */
static void server_is_quiet(sim_oracle *o)
{
	sim_oracle_ended(o, SIM_SERVER, 0u, 0);
}

static void expect_clean(sim_oracle *o, uint64_t end)
{
	TEST_CHECK(sim_oracle_finish(o, end) == 0u);
	TEST_MSG("a breach was found: %s", sim_oracle_first(o) != NULL ? sim_oracle_first(o) : "(none)");
	sim_oracle_free(o);
}

/* ---- the oracles ---- */

static void oracle_reads_a2_style_datagrams(void)
{
	dgram d;
	sim_dg dg;
	sim_msg m;
	uint64_t stream, off;
	const uint8_t *data;
	size_t n;
	static const uint8_t HELLO[5] = {9u, 3u, 1u, 1u, 1u};

	acked(&d, 0x1234u, 0x0102u, 0x0A0B0C0Du, 17u);
	add_stream(&d, 1u, 300u, HELLO, sizeof HELLO);
	add_message(&d, 0u, HELLO, 2u);
	TEST_ASSERT(sim_dg_open(&dg, d.b, d.n));
	TEST_CHECK(dg.conn == CONN && dg.seq == 0x1234u && dg.has_ack && dg.ack == 0x0102u && dg.bits == 0x0A0B0C0Du
		&& dg.delay == 17u);
	TEST_ASSERT(sim_dg_next(&dg, &m) == 1 && m.type == 1u);
	TEST_ASSERT(sim_stream_body(&m, &stream, &off, &data, &n));
	TEST_CHECK(stream == 1u && off == 300u && n == sizeof HELLO && memcmp(data, HELLO, n) == 0);
	TEST_CHECK(sim_dg_next(&dg, &m) == 1 && m.type == 0u && m.len == 2u);
	TEST_CHECK(sim_dg_next(&dg, &m) == 0);
	d.n -= 1u;   /* the last body now passes the end */
	TEST_ASSERT(sim_dg_open(&dg, d.b, d.n));
	TEST_CHECK(sim_dg_next(&dg, &m) == 1);
	TEST_CHECK(sim_dg_next(&dg, &m) == -1);
}

static void oracle_577_bytes_before_hello(void)
{
	dgram d;
	sim_oracle *o = fresh();

	padded(&d, 0u, 576u);
	sent(o, SIM_CLIENT, 0u, &d);
	expect_clean(o, 100000u);

	o = fresh();
	padded(&d, 0u, 577u);
	sent(o, SIM_CLIENT, 0u, &d);
	expect_breach(o, 100000u, "passes the peer's mtu");
}

static void oracle_577_is_fine_after_a_larger_mtu(void)
{
	dgram d;
	sim_oracle *o = fresh();

	sim_oracle_peer_hello(o, SIM_CLIENT, 0u, 1200u, 1000000u);
	padded(&d, 0u, 1200u);
	sent(o, SIM_CLIENT, 1u, &d);
	expect_clean(o, 100000u);
}

/* A run of datagrams of the given sizes at the given times from the client, after a HELLO of mtu 200 at rate. */
static sim_oracle *rate_run(uint64_t rate, const uint64_t *times, const size_t *sizes, size_t count)
{
	sim_oracle *o = fresh();
	size_t i;

	sim_oracle_peer_hello(o, SIM_CLIENT, 0u, 200u, rate);
	for (i = 0u; i < count; i++) {
		dgram d;

		padded(&d, (uint16_t)i, sizes[i]);
		sent(o, SIM_CLIENT, times[i], &d);
	}
	return o;
}

static void oracle_rate_broken_by_one_byte(void)
{
	/* rate 2500, mtu 200: the burst is 400 bytes; two datagrams of 200 at once are the whole burst, and a tenth of a
	   second later 250 bytes more are allowed */
	static const uint64_t TIMES[4] = {0u, 0u, 100000u, 100000u};
	static const size_t LEGAL[4] = {200u, 200u, 125u, 125u};
	static const size_t ONE_OVER[4] = {200u, 200u, 125u, 126u};

	expect_clean(rate_run(2500u, TIMES, LEGAL, 4u), 200000u);
	expect_breach(rate_run(2500u, TIMES, ONE_OVER, 4u), 200000u, "rate of 5.5");
}

static void oracle_rate_broken_by_one_microsecond(void)
{
	static const uint64_t TIMES[4] = {0u, 0u, 99999u, 99999u};
	static const size_t SIZES[4] = {200u, 200u, 125u, 125u};

	expect_breach(rate_run(2500u, TIMES, SIZES, 4u), 200000u, "rate of 5.5");
}

static void oracle_rate_below_2500_is_read_as_2500(void)
{
	/* a HELLO that says 1000 is read as 2500 (4.5): the run legal at 2500 stays legal */
	static const uint64_t TIMES[4] = {0u, 0u, 100000u, 100000u};
	static const size_t LEGAL[4] = {200u, 200u, 125u, 125u};

	expect_clean(rate_run(1000u, TIMES, LEGAL, 4u), 200000u);
}

static void oracle_rate_change_splits_the_sweep(void)
{
	/* Before the change the rate is 25000 and the burst 2500. The rate then falls to 2500, with a burst of 400. At
	   1.0 s three datagrams (600 bytes) leave at once: against the old rate alone that is within its burst, and
	   against the new one it is not. A sweep that splits at the change sees the second. */
	sim_oracle *o = fresh();
	dgram d;
	size_t i;

	sim_oracle_peer_hello(o, SIM_CLIENT, 0u, 200u, 25000u);
	for (i = 0u; i < 5u; i++) {
		padded(&d, (uint16_t)i, 200u);
		sent(o, SIM_CLIENT, 0u, &d);
	}
	sim_oracle_peer_rate(o, SIM_CLIENT, SEC, 2500u);
	for (i = 5u; i < 8u; i++) {
		padded(&d, (uint16_t)i, 200u);
		sent(o, SIM_CLIENT, SEC, &d);
	}
	expect_breach(o, SEC + 500000u, "rate of 5.5");
}

static void oracle_rate_change_legal_run(void)
{
	sim_oracle *o = fresh();
	dgram d;
	size_t i;

	sim_oracle_peer_hello(o, SIM_CLIENT, 0u, 200u, 25000u);
	for (i = 0u; i < 5u; i++) {
		padded(&d, (uint16_t)i, 200u);
		sent(o, SIM_CLIENT, 0u, &d);
	}
	sim_oracle_peer_rate(o, SIM_CLIENT, SEC, 2500u);
	for (i = 5u; i < 7u; i++) {
		padded(&d, (uint16_t)i, 200u);
		sent(o, SIM_CLIENT, SEC, &d);   /* 400 bytes: the burst after the change */
	}
	server_is_quiet(o);
	expect_clean(o, SEC + 500000u);
}

/* At 0.9 s two datagrams of 600 at a rate of 2500 (mtu 600, burst 1200); at 1 s the rate rises to 50000 (burst
   5000) and last more bytes leave at once. The period [0.9 s, 1 s] spans the change: 5.5 allows 2500 * 0.1 = 250
   bytes, plus the larger burst, 5000. */
static sim_oracle *rising_run(size_t last)
{
	sim_oracle *o = fresh();
	dgram d;
	uint16_t i;

	sim_oracle_peer_hello(o, SIM_CLIENT, 0u, 600u, 2500u);
	for (i = 0u; i < 2u; i++) {
		padded(&d, i, 600u);
		sent(o, SIM_CLIENT, 900000u, &d);
	}
	sim_oracle_peer_rate(o, SIM_CLIENT, SEC, 50000u);
	for (i = 2u; i < 8u; i++) {
		padded(&d, i, 600u);
		sent(o, SIM_CLIENT, SEC, &d);
	}
	padded(&d, 8u, last);
	sent(o, SIM_CLIENT, SEC, &d);
	server_is_quiet(o);
	return o;
}

static void oracle_rate_across_a_change_gets_the_larger_burst(void)
{
	expect_clean(rising_run(450u), SEC + 500000u);              /* 1200 + 4050 = 5250 */
	expect_breach(rising_run(451u), SEC + 500000u, "rate of 5.5"); /* 5251 */
}

static void oracle_pre_hello_rate_is_25000(void)
{
	sim_oracle *o = fresh();
	dgram d;
	size_t i;

	for (i = 0u; i < 5u; i++) {
		padded(&d, (uint16_t)i, 576u);
		sent(o, SIM_CLIENT, 0u, &d);   /* 2880 bytes at once: the burst is 2500 */
	}
	expect_breach(o, 100000u, "rate of 5.5");
}

static void oracle_byte_delivered_twice(void)
{
	static const uint8_t BODY[3] = {'a', 'b', 'c'};
	sim_oracle *o = fresh();

	queue(o, SIM_CLIENT, 29u, BODY, sizeof BODY);
	handed(o, SIM_SERVER, BODY, sizeof BODY);
	expect_clean(o, 1000u);

	o = fresh();
	queue(o, SIM_CLIENT, 29u, BODY, sizeof BODY);
	handed(o, SIM_SERVER, BODY, sizeof BODY);
	handed(o, SIM_SERVER, BODY, sizeof BODY);
	expect_breach(o, 1000u, "never queued");

	o = fresh();
	queue(o, SIM_CLIENT, 29u, BODY, sizeof BODY);
	handed(o, SIM_SERVER, (const uint8_t *)"abd", 3u);
	expect_breach(o, 1000u, "not the next one");
}

static void oracle_delivered_message_must_be_handed_up(void)
{
	static const uint8_t BODY[3] = {'a', 'b', 'c'};
	static const uint8_t FRAMED[5] = {29u, 3u, 'a', 'b', 'c'};
	dgram theirs;
	dgram d;
	sim_oracle *o = fresh();

	queue(o, SIM_CLIENT, 29u, BODY, sizeof BODY);
	plain(&theirs, 0u);
	add_stream(&theirs, 0u, 0u, FRAMED, sizeof FRAMED);
	arrived(o, SIM_SERVER, 1000u, &theirs);
	acked(&d, 0u, 0u, 0u, 1u);
	sent(o, SIM_SERVER, 2000u, &d);
	handed(o, SIM_SERVER, BODY, sizeof BODY);
	expect_clean(o, 3000u);

	o = fresh();
	queue(o, SIM_CLIENT, 29u, BODY, sizeof BODY);
	arrived(o, SIM_SERVER, 1000u, &theirs);
	sent(o, SIM_SERVER, 2000u, &d);
	expect_breach(o, 3000u, "never handed up");
}

static void oracle_stream_bytes_must_be_the_queued_ones(void)
{
	static const uint8_t BODY[4] = {1u, 2u, 3u, 4u};
	static const uint8_t RIGHT[2] = {29u, 4u};
	static const uint8_t WRONG[2] = {29u, 5u};
	sim_oracle *o = fresh();
	dgram d;

	queue(o, SIM_CLIENT, 29u, BODY, sizeof BODY);
	plain(&d, 0u);
	add_stream(&d, 0u, 0u, RIGHT, sizeof RIGHT);
	sent(o, SIM_CLIENT, 0u, &d);
	expect_clean(o, 1000u);

	o = fresh();
	queue(o, SIM_CLIENT, 29u, BODY, sizeof BODY);
	plain(&d, 0u);
	add_stream(&d, 0u, 0u, WRONG, sizeof WRONG);
	sent(o, SIM_CLIENT, 0u, &d);
	expect_breach(o, 1000u, "not what the application queued");

	/* an offset near 2^64 is not read past the end of what was queued */
	o = fresh();
	queue(o, SIM_CLIENT, 29u, BODY, sizeof BODY);
	plain(&d, 0u);
	add_stream(&d, 0u, UINT64_MAX, RIGHT, sizeof RIGHT);
	sent(o, SIM_CLIENT, 0u, &d);
	expect_breach(o, 1000u, "not what the application queued");
}

static void oracle_offset_4096_before_hello(void)
{
	static const uint8_t ONE[1] = {0u};
	uint8_t *big = calloc(5000u, 1u);
	sim_oracle *o = fresh();
	dgram d;

	/* five messages of 1000 bytes: none is longer than 4096 */
	TEST_ASSERT(big != NULL);
	queue(o, SIM_CLIENT, 29u, big, 1000u);
	queue(o, SIM_CLIENT, 29u, big, 1000u);
	queue(o, SIM_CLIENT, 29u, big, 1000u);
	queue(o, SIM_CLIENT, 29u, big, 1000u);
	queue(o, SIM_CLIENT, 29u, big, 1000u);
	plain(&d, 0u);
	add_stream(&d, 0u, 4095u, ONE, 1u);
	sent(o, SIM_CLIENT, 0u, &d);
	expect_clean(o, 1000u);

	o = fresh();
	queue(o, SIM_CLIENT, 29u, big, 5000u);
	plain(&d, 0u);
	add_stream(&d, 0u, 4096u, ONE, 1u);
	sent(o, SIM_CLIENT, 0u, &d);
	expect_breach(o, 1000u, "passes the limit");
	free(big);
}

/* The client sends the first 100 bytes of its stream 0, which holds one message of type 29 with body zero bytes:
   its type, its length and the start of its body. */
static void client_sends_head(sim_oracle *o, uint64_t t, size_t body)
{
	uint8_t bytes[100];
	dgram d;

	memset(bytes, 0, sizeof bytes);
	bytes[0] = 29u;
	(void)sim_varint_put(bytes + 1, body);
	plain(&d, 0u);
	add_stream(&d, 0u, 0u, bytes, sizeof bytes);
	sent(o, SIM_CLIENT, t, &d);
}

static void oracle_message_body_4096_before_hello(void)
{
	uint8_t *big = calloc(5000u, 1u);
	sim_oracle_cfg c = base_cfg();
	sim_oracle *o;

	/* the first bytes of a message of 4096 bytes before the HELLO: legal */
	TEST_ASSERT(big != NULL);
	o = fresh();
	queue(o, SIM_CLIENT, 29u, big, 4096u);
	client_sends_head(o, 0u, 4096u);
	expect_clean(o, 1000u);

	/* one of 4097 bytes: its first bytes break 4.5 */
	o = fresh();
	queue(o, SIM_CLIENT, 29u, big, 4097u);
	client_sends_head(o, 0u, 4097u);
	expect_breach(o, 1000u, "message body of 4097 bytes");

	/* after the HELLO the peer's max_message holds: 4097 is fine under 65536, 5000 is not under 4500 */
	o = fresh();
	queue(o, SIM_CLIENT, 29u, big, 4097u);
	sim_oracle_peer_hello(o, SIM_CLIENT, 0u, 1200u, 1000000u);
	client_sends_head(o, 1u, 4097u);
	expect_clean(o, 1000u);

	c.max_message[SIM_SERVER] = 4500u;
	o = sim_oracle_new(&c);
	TEST_ASSERT(o != NULL);
	queue(o, SIM_CLIENT, 29u, big, 5000u);
	sim_oracle_peer_hello(o, SIM_CLIENT, 0u, 1200u, 1000000u);
	client_sends_head(o, 1u, 5000u);
	expect_breach(o, 1000u, "above the limit 4500");
	free(big);
}

/* The client's stream 0 in the window tests: one message of type 29 with 9000 zero bytes (29, then 9000 as a
   varint, A8 46). */
#define WINDOW_BODY 9000u
static uint8_t window_stream[WINDOW_BODY + 3u] = {29u, 0xA8u, 0x46u};

/* The client sends [off, off + n) of its stream 0 in datagram seq at 1000 + seq, with acknowledgement fields that
   name the server's datagram 0 when it has received it. */
static void client_sends(sim_oracle *o, uint16_t seq, uint64_t off, size_t n, int has_received)
{
	const uint8_t *zeros = window_stream;
	dgram d;

	if (has_received) {
		acked(&d, seq, 0u, 0u, 0u);
	} else {
		plain(&d, seq);
	}
	add_stream(&d, 0u, off, zeros + off, n);
	sent(o, SIM_CLIENT, 1000u + seq, &d);
}

/* A client that has queued its window_stream and read the server's HELLO, with its window of 4096. */
static sim_oracle *window_run(void)
{
	sim_oracle *o = fresh();

	queue(o, SIM_CLIENT, 29u, window_stream + 3u, WINDOW_BODY);
	sim_oracle_peer_hello(o, SIM_CLIENT, 0u, 1200u, 1000000u);
	return o;
}

static void oracle_window_follows_what_the_sender_saw_acknowledged(void)
{
	sim_oracle *o;
	dgram theirs;

	/* nothing acknowledged: U = 0, and the window of 4096 allows offsets below 4096 only */
	o = window_run();
	client_sends(o, 0u, 3000u, 1096u, 0);
	TEST_CHECK(sim_oracle_breaches(o) == 0u);
	client_sends(o, 1u, 4096u, 10u, 0);
	TEST_CHECK(sim_oracle_breaches(o) == 1u);
	sim_oracle_free(o);

	/* the server receiving bytes moves its D, not the client's U: the limit is still 4096 */
	o = window_run();
	plain(&theirs, 0u);
	add_stream(&theirs, 0u, 0u, window_stream, 1000u);
	arrived(o, SIM_SERVER, 900u, &theirs);
	sim_oracle_ended(o, SIM_SERVER, 901u, 0);
	client_sends(o, 0u, 4096u, 10u, 0);
	TEST_CHECK(sim_oracle_breaches(o) == 1u);
	sim_oracle_free(o);

	/* once the client has seen its datagram 0, with bytes [0, 1000), acknowledged, U is 1000 and the limit 5096 */
	o = window_run();
	client_sends(o, 0u, 0u, 1000u, 0);
	acked(&theirs, 0u, 0u, 0u, 0u);
	arrived(o, SIM_CLIENT, 1000u, &theirs);
	client_sends(o, 1u, 4000u, 1096u, 1);
	TEST_CHECK(sim_oracle_breaches(o) == 0u);
	TEST_MSG("first: %s", sim_oracle_first(o) != NULL ? sim_oracle_first(o) : "-");
	client_sends(o, 2u, 5000u, 97u, 1);
	TEST_CHECK(sim_oracle_breaches(o) == 1u);
	sim_oracle_free(o);
}

static void oracle_acknowledgement_late_or_missing(void)
{
	static const uint8_t ONE[1] = {0u};
	uint8_t *big = calloc(10u, 1u);
	dgram theirs;
	dgram d;
	sim_wire w;
	sim_oracle *o = fresh();

	TEST_ASSERT(big != NULL);
	queue(o, SIM_CLIENT, 29u, big, 10u);
	plain(&theirs, 0u);
	add_stream(&theirs, 0u, 0u, ONE, 1u);
	/* in time: acknowledged 20 ms after the datagram arrived at 1000, the delay field says 20 */
	arrived(o, SIM_SERVER, 1000u, &theirs);
	acked(&d, 0u, 0u, 0u, 20u);
	sent(o, SIM_SERVER, 21000u, &d);
	expect_clean(o, 100000u);

	/* too late: 25 ms after arrival is the limit (default ack_delay), 60 ms is not */
	o = fresh();
	arrived(o, SIM_SERVER, 1000u, &theirs);
	acked(&d, 0u, 0u, 0u, 59u);
	sent(o, SIM_SERVER, 60000u, &d);
	expect_breach(o, 100000u, "acknowledged late");

	/* never */
	o = fresh();
	arrived(o, SIM_SERVER, 1000u, &theirs);
	expect_breach(o, 100000u, "not acknowledged by");

	/* still owed when the side ends: the deadline that passed before is a breach */
	o = fresh();
	arrived(o, SIM_SERVER, 1000u, &theirs);
	sim_oracle_ended(o, SIM_SERVER, 50000u, 0);
	expect_breach(o, 100000u, "not acknowledged by");

	/* a datagram that is discarded (another connection's identifier) owes nothing */
	o = fresh();
	theirs.b[1] ^= 1u;
	w = wire_of(SIM_SERVER, 1000u, &theirs);
	arrived_as(o, &w, SIM_TOOK_DISCARDED);
	expect_clean(o, 100000u);
	free(big);
}

static void oracle_sixteenth_datagram_makes_it_due(void)
{
	static const uint8_t ONE[1] = {0u};
	static const uint8_t FIRST[3] = {17u, 1u, 0u};
	dgram theirs;
	dgram d;
	sim_oracle_cfg c = base_cfg();
	sim_oracle *o;
	uint16_t i;

	/* both sides have declared an ack_delay of 100 ms */
	c.ack_delay_us[0] = c.ack_delay_us[1] = 100000u;
	o = sim_oracle_new(&c);
	TEST_ASSERT(o != NULL);
	queue(o, SIM_SERVER, 17u, ONE, 1u);   /* the server's first message: three bytes of stream 0 */
	plain(&d, 0u);
	add_stream(&d, 0u, 0u, FIRST, sizeof FIRST);
	sent(o, SIM_SERVER, 0u, &d);   /* its HELLO is out: its ack_delay holds from here */
	plain(&theirs, 0u);
	add_stream(&theirs, 0u, 0u, ONE, 1u);
	arrived(o, SIM_SERVER, 1000u, &theirs);
	for (i = 1u; i <= 16u; i++) {
		plain(&theirs, i);
		add_message(&theirs, 0u, ONE, 1u);
		arrived(o, SIM_SERVER, 2000u + i * 10u, &theirs);
	}
	/* the sixteenth after the first arrived at 2160: acknowledging at 5000 is late, though the 100 ms are not up */
	acked(&d, 1u, 16u, 0xFFFFu, 2u);
	sent(o, SIM_SERVER, 5000u, &d);
	expect_breach(o, 6000u, "acknowledged late");

	/* the fifteenth does not make it due */
	o = sim_oracle_new(&c);
	TEST_ASSERT(o != NULL);
	queue(o, SIM_SERVER, 17u, ONE, 1u);
	plain(&d, 0u);
	add_stream(&d, 0u, 0u, FIRST, sizeof FIRST);
	sent(o, SIM_SERVER, 0u, &d);
	plain(&theirs, 0u);
	add_stream(&theirs, 0u, 0u, ONE, 1u);
	arrived(o, SIM_SERVER, 1000u, &theirs);
	for (i = 1u; i <= 15u; i++) {
		plain(&theirs, i);
		add_message(&theirs, 0u, ONE, 1u);
		arrived(o, SIM_SERVER, 2000u + i * 10u, &theirs);
	}
	acked(&d, 1u, 15u, 0x7FFFu, 2u);
	sent(o, SIM_SERVER, 5000u, &d);
	expect_clean(o, 6000u);
}

static void oracle_wrong_acknowledgement_fields(void)
{
	static const uint8_t ONE[1] = {0u};
	dgram theirs;
	dgram d;
	sim_oracle *o = fresh();

	plain(&theirs, 5u);
	add_message(&theirs, 0u, ONE, 1u);
	arrived(o, SIM_SERVER, 1000u, &theirs);
	acked(&d, 0u, 5u, 0u, 1u);
	sent(o, SIM_SERVER, 2000u, &d);
	expect_clean(o, 3000u);

	o = fresh();
	arrived(o, SIM_SERVER, 1000u, &theirs);
	acked(&d, 0u, 4u, 0u, 1u);
	sent(o, SIM_SERVER, 2000u, &d);
	expect_breach(o, 3000u, "highest sequence");

	o = fresh();
	arrived(o, SIM_SERVER, 1000u, &theirs);
	acked(&d, 0u, 5u, 1u, 1u);
	sent(o, SIM_SERVER, 2000u, &d);
	expect_breach(o, 3000u, "ack bits");

	o = fresh();
	arrived(o, SIM_SERVER, 1000u, &theirs);
	acked(&d, 0u, 5u, 0u, 7u);
	sent(o, SIM_SERVER, 2000u, &d);
	expect_breach(o, 3000u, "ack delay");

	o = fresh();
	arrived(o, SIM_SERVER, 1000u, &theirs);
	plain(&d, 0u);
	sent(o, SIM_SERVER, 2000u, &d);
	expect_breach(o, 3000u, "no acknowledgement fields");
}

static void oracle_received_is_decided_by_the_oracle(void)
{
	static const uint8_t ONE[1] = {0u};
	dgram theirs;
	sim_wire w;
	sim_oracle *o;

	plain(&theirs, 40u);
	add_message(&theirs, 0u, ONE, 1u);

	/* a side that takes a datagram it has received before breaks 5.3 */
	o = fresh();
	arrived(o, SIM_SERVER, 1000u, &theirs);
	arrived(o, SIM_SERVER, 2000u, &theirs);
	expect_breach(o, 3000u, "has it discard");

	/* so does one that takes a datagram more than 32 older than the highest */
	o = fresh();
	arrived(o, SIM_SERVER, 1000u, &theirs);
	plain(&theirs, 7u);
	add_message(&theirs, 0u, ONE, 1u);
	arrived(o, SIM_SERVER, 2000u, &theirs);
	expect_breach(o, 3000u, "has it discard");

	/* 32 older, never received: taken */
	o = fresh();
	plain(&theirs, 40u);
	add_message(&theirs, 0u, ONE, 1u);
	arrived(o, SIM_SERVER, 1000u, &theirs);
	plain(&theirs, 8u);
	add_message(&theirs, 0u, ONE, 1u);
	arrived(o, SIM_SERVER, 2000u, &theirs);
	server_is_quiet(o);
	expect_clean(o, 3000u);

	/* a side that discards a datagram Section 2 calls received */
	o = fresh();
	w = wire_of(SIM_SERVER, 1000u, &theirs);
	arrived_as(o, &w, SIM_TOOK_DISCARDED);
	expect_breach(o, 3000u, "discarded a datagram");

	/* a protocol error or a closed side is not compared */
	o = fresh();
	arrived_as(o, &w, SIM_TOOK_OTHER);
	server_is_quiet(o);
	expect_clean(o, 3000u);
}

static void oracle_messages_after_a_close_are_ignored(void)
{
	static const uint8_t CLOSE_BODY[1] = {0u};
	static const uint8_t ONE[1] = {0u};
	dgram theirs;
	sim_oracle *o = fresh();

	/* the STREAM message after the CLOSE is not read: nothing is owed, and nothing more is sent */
	plain(&theirs, 0u);
	add_message(&theirs, 7u, CLOSE_BODY, sizeof CLOSE_BODY);
	add_stream(&theirs, 0u, 0u, ONE, 1u);
	arrived(o, SIM_SERVER, 1000u, &theirs);
	expect_clean(o, 100000u);
}

static void oracle_nothing_after_close(void)
{
	static const uint8_t CLOSE_BODY[1] = {0u};
	dgram d;
	sim_oracle *o = fresh();
	uint16_t i;

	for (i = 0u; i < 3u; i++) {
		plain(&d, i);
		add_message(&d, 7u, CLOSE_BODY, sizeof CLOSE_BODY);
		sent(o, SIM_CLIENT, 50000u * i, &d);
	}
	expect_clean(o, 200000u);

	o = fresh();
	plain(&d, 0u);
	add_message(&d, 7u, CLOSE_BODY, sizeof CLOSE_BODY);
	sent(o, SIM_CLIENT, 0u, &d);
	plain(&d, 1u);
	add_message(&d, 0u, CLOSE_BODY, 1u);
	sent(o, SIM_CLIENT, 1000u, &d);
	expect_breach(o, 200000u, "not a repeat of it");

	o = fresh();
	plain(&d, 0u);
	add_message(&d, 7u, CLOSE_BODY, sizeof CLOSE_BODY);
	sent(o, SIM_CLIENT, 0u, &d);
	plain(&d, 1u);
	add_message(&d, 7u, CLOSE_BODY, sizeof CLOSE_BODY);
	add_message(&d, 0u, CLOSE_BODY, 1u);
	sent(o, SIM_CLIENT, 1000u, &d);
	expect_breach(o, 200000u, "repeat of CLOSE");
}

static void oracle_close_repeats_within_five_seconds(void)
{
	static const uint8_t CLOSE_BODY[1] = {0u};
	dgram d;
	sim_oracle *o = fresh();

	plain(&d, 0u);
	add_message(&d, 7u, CLOSE_BODY, sizeof CLOSE_BODY);
	sent(o, SIM_CLIENT, 0u, &d);
	plain(&d, 1u);
	add_message(&d, 7u, CLOSE_BODY, sizeof CLOSE_BODY);
	sent(o, SIM_CLIENT, 5u * SEC, &d);
	expect_clean(o, 6u * SEC);

	o = fresh();
	plain(&d, 0u);
	add_message(&d, 7u, CLOSE_BODY, sizeof CLOSE_BODY);
	sent(o, SIM_CLIENT, 0u, &d);
	plain(&d, 1u);
	add_message(&d, 7u, CLOSE_BODY, sizeof CLOSE_BODY);
	sent(o, SIM_CLIENT, 5u * SEC + 1u, &d);
	expect_breach(o, 6u * SEC, "more than five seconds");
}

static void oracle_close_text_at_most_255(void)
{
	uint8_t body[257];
	dgram d;
	sim_oracle *o = fresh();

	memset(body, 'x', sizeof body);
	body[0] = 0u;   /* reason 0, then the text */
	plain(&d, 0u);
	add_message(&d, 7u, body, 256u);
	sent(o, SIM_CLIENT, 0u, &d);
	expect_clean(o, 1000u);

	o = fresh();
	plain(&d, 0u);
	add_message(&d, 7u, body, 257u);
	sent(o, SIM_CLIENT, 0u, &d);
	expect_breach(o, 1000u, "longer than 255");
}

static void oracle_nothing_at_all_after_a_close_arrived(void)
{
	static const uint8_t CLOSE_BODY[1] = {0u};
	dgram theirs;
	dgram d;
	sim_oracle *o = fresh();

	plain(&theirs, 0u);
	add_message(&theirs, 7u, CLOSE_BODY, sizeof CLOSE_BODY);
	arrived(o, SIM_SERVER, 1000u, &theirs);
	acked(&d, 0u, 0u, 0u, 1u);
	add_message(&d, 0u, CLOSE_BODY, 1u);
	sent(o, SIM_SERVER, 2000u, &d);
	expect_breach(o, 3000u, "after a CLOSE was received");
}

static void oracle_empty_datagrams_are_bounded_by_those_received(void)
{
	static const uint8_t ONE[1] = {0u};
	dgram theirs;
	dgram d;
	sim_wire w;
	sim_oracle *o = fresh();

	plain(&d, 0u);
	sent(o, SIM_CLIENT, 0u, &d);
	expect_breach(o, 1000u, "without a message");

	/* one received, one empty datagram allowed */
	o = fresh();
	plain(&theirs, 0u);
	add_message(&theirs, 0u, ONE, 1u);
	arrived(o, SIM_CLIENT, 100u, &theirs);
	acked(&d, 0u, 0u, 0u, 0u);
	sent(o, SIM_CLIENT, 200u, &d);
	server_is_quiet(o);
	expect_clean(o, 1000u);

	/* a discarded datagram earns nothing (5.5) */
	o = fresh();
	theirs.b[0] |= 0x20u;   /* sealed, and no sealing extension is active: discarded by 5.1 */
	w = wire_of(SIM_CLIENT, 100u, &theirs);
	arrived_as(o, &w, SIM_TOOK_DISCARDED);
	plain(&d, 0u);
	sent(o, SIM_CLIENT, 200u, &d);
	expect_breach(o, 1000u, "without a message");
}

static void oracle_keepalive_is_advice_not_a_breach(void)
{
	dgram d;
	sim_oracle *o = fresh();

	padded(&d, 0u, 100u);
	sent(o, SIM_CLIENT, 0u, &d);
	padded(&d, 1u, 100u);
	sent(o, SIM_CLIENT, SEC, &d);
	server_is_quiet(o);
	TEST_CHECK(sim_oracle_finish(o, SEC + 500000u) == 0u);
	TEST_CHECK(sim_oracle_advisories(o) == 0u);
	sim_oracle_free(o);

	/* a gap of 1.5 s is noted, and the run does not fail: 5.6 says SHOULD */
	o = fresh();
	padded(&d, 0u, 100u);
	sent(o, SIM_CLIENT, 0u, &d);
	padded(&d, 1u, 100u);
	sent(o, SIM_CLIENT, SEC + SEC / 2u, &d);
	server_is_quiet(o);
	TEST_CHECK(sim_oracle_finish(o, 2u * SEC) == 0u);
	TEST_CHECK(sim_oracle_advisories(o) == 1u);
	TEST_CHECK(sim_oracle_first_advisory(o) != NULL && strstr(sim_oracle_first_advisory(o), "open connection") != NULL);
	sim_oracle_free(o);

	/* an ended connection owes nothing */
	o = fresh();
	padded(&d, 0u, 100u);
	sent(o, SIM_CLIENT, 0u, &d);
	sim_oracle_ended(o, SIM_CLIENT, 100u, 0);
	server_is_quiet(o);
	TEST_CHECK(sim_oracle_finish(o, 3u * SEC) == 0u);
	TEST_CHECK(sim_oracle_advisories(o) == 0u);
	sim_oracle_free(o);
}

static void oracle_header_rules(void)
{
	dgram d;
	sim_oracle *o = fresh();

	padded(&d, 0u, 100u);
	sent(o, SIM_CLIENT, 0u, &d);
	padded(&d, 2u, 100u);
	sent(o, SIM_CLIENT, 1u, &d);
	expect_breach(o, 100u, "does not follow");

	o = fresh();
	padded(&d, 3u, 100u);
	sent(o, SIM_CLIENT, 0u, &d);
	expect_breach(o, 100u, "not zero");

	o = fresh();
	padded(&d, 0u, 100u);
	d.b[0] = 0x00u;
	sent(o, SIM_CLIENT, 0u, &d);
	expect_breach(o, 100u, "flags");

	o = fresh();
	padded(&d, 0u, 100u);
	d.b[1] ^= 1u;
	sent(o, SIM_CLIENT, 0u, &d);
	expect_breach(o, 100u, "identifier");
}

static void oracle_sequence_wraps(void)
{
	dgram d;
	sim_oracle *o = fresh();
	uint32_t i;

	sim_oracle_peer_hello(o, SIM_CLIENT, 0u, 200u, 100000000u);
	for (i = 0u; i < 70000u; i++) {
		padded(&d, (uint16_t)i, 100u);
		sent(o, SIM_CLIENT, (uint64_t)i * 1000u, &d);
	}
	server_is_quiet(o);
	expect_clean(o, 70000u * 1000u);
}

static void oracle_unframed_datagram(void)
{
	dgram d;
	sim_oracle *o = fresh();

	plain(&d, 0u);
	d.b[d.n++] = 0u;   /* a type and no length */
	sent(o, SIM_CLIENT, 0u, &d);
	expect_breach(o, 100u, "framed");
}

static void oracle_odd_type_no_rule_defines(void)
{
	static const uint8_t ONE[1] = {0u};
	uint8_t head[100];
	dgram d;
	sim_oracle *o;

	/* legal: CEVENT (41) directly from the client, and a reserved even type (48) */
	o = fresh();
	plain(&d, 0u);
	add_message(&d, 41u, ONE, 1u);
	add_message(&d, 48u, ONE, 1u);
	sent(o, SIM_CLIENT, 0u, &d);
	expect_clean(o, 1000u);

	/* an odd type that 6.5 does not list, directly in a datagram */
	o = fresh();
	plain(&d, 0u);
	add_message(&d, 43u, ONE, 1u);
	sent(o, SIM_CLIENT, 0u, &d);
	expect_breach(o, 1000u, "type 43, an odd type no rule defines (6.3)");

	/* and inside a stream: the first bytes of a message of type 45 */
	o = fresh();
	queue(o, SIM_CLIENT, 45u, ONE, 1u);
	memset(head, 0, sizeof head);
	head[0] = 45u;
	head[1] = 1u;
	plain(&d, 0u);
	add_stream(&d, 0u, 0u, head, 3u);
	sent(o, SIM_CLIENT, 0u, &d);
	expect_breach(o, 1000u, "type 45, an odd type no rule defines (6.3)");
}

/* The server receives the client's datagram d at 1000; when ends, it ends at 2000 with or without a protocol
   error. */
static sim_oracle *protocol_run(const sim_oracle_cfg *c, const dgram *d, int ends, int protocol_error)
{
	sim_oracle *o = sim_oracle_new(c);

	TEST_ASSERT(o != NULL);
	arrived(o, SIM_SERVER, 1000u, d);
	if (ends) {
		sim_oracle_ended(o, SIM_SERVER, 2000u, protocol_error);
	}
	return o;
}

static void oracle_protocol_errors_match_the_side(void)
{
	static const uint8_t ONE[1] = {0u};
	sim_oracle_cfg c = base_cfg();
	dgram d;

	/* an odd unknown type: the side must close for it, and only for a protocol error */
	plain(&d, 0u);
	add_message(&d, 43u, ONE, 1u);
	expect_clean(protocol_run(&c, &d, 1, 1), 3000u);
	expect_breach(protocol_run(&c, &d, 1, 0), 3000u, "not for the protocol error");
	expect_breach(protocol_run(&c, &d, 0, 0), 3000u, "did not close for the protocol error");

	/* a protocol error the oracle does not find */
	plain(&d, 0u);
	add_message(&d, 0u, ONE, 1u);
	expect_breach(protocol_run(&c, &d, 1, 1), 3000u, "does not find");

	/* the faults delivery finds: a SNAP from the client, the client's stream 1, a byte at D + W */
	plain(&d, 0u);
	add_message(&d, 3u, ONE, 1u);
	expect_clean(protocol_run(&c, &d, 1, 1), 3000u);
	plain(&d, 0u);
	add_stream(&d, 1u, 0u, ONE, 1u);
	expect_clean(protocol_run(&c, &d, 1, 1), 3000u);
	plain(&d, 0u);
	add_stream(&d, 0u, 4096u, ONE, 1u);
	expect_clean(protocol_run(&c, &d, 1, 1), 3000u);
	plain(&d, 0u);
	add_stream(&d, 0u, 4095u, ONE, 1u);
	expect_breach(protocol_run(&c, &d, 1, 1), 3000u, "does not find");
}

static void oracle_stream_message_past_max_message_is_a_fault(void)
{
	uint8_t *big = calloc(5000u, 1u);
	uint8_t head[10];
	sim_oracle_cfg c = base_cfg();
	sim_oracle *o;
	dgram d;

	/* the server declared 4500; the client's message of 5000 is found from its length alone */
	TEST_ASSERT(big != NULL);
	c.max_message[SIM_SERVER] = 4500u;
	memset(head, 0, sizeof head);
	head[0] = 29u;
	(void)sim_varint_put(head + 1, 5000u);
	plain(&d, 0u);
	add_stream(&d, 0u, 0u, head, sizeof head);

	o = sim_oracle_new(&c);
	TEST_ASSERT(o != NULL);
	queue(o, SIM_CLIENT, 29u, big, 5000u);
	arrived(o, SIM_SERVER, 1000u, &d);
	sim_oracle_ended(o, SIM_SERVER, 1000u, 1);
	expect_clean(o, 3000u);

	o = sim_oracle_new(&c);
	TEST_ASSERT(o != NULL);
	queue(o, SIM_CLIENT, 29u, big, 4500u);
	head[1] = 0u;
	head[2] = 0u;
	(void)sim_varint_put(head + 1, 4500u);
	plain(&d, 0u);
	add_stream(&d, 0u, 0u, head, sizeof head);
	arrived(o, SIM_SERVER, 1000u, &d);
	sim_oracle_ended(o, SIM_SERVER, 1000u, 1);
	expect_breach(o, 3000u, "does not find");
	free(big);
}

/* The client sends its stream byte [0, 10) at 0, then a PAD every half second up to 11 s, resending the bytes at
   the times in resend (UINT64_MAX ends the list). Returns the advisories. */
static size_t resend_run(const uint64_t *resend, int acknowledged)
{
	static const uint8_t ONE[1] = {0u};
	uint8_t *ten = calloc(10u, 1u);
	sim_oracle *o = fresh();
	dgram d;
	dgram theirs;
	uint64_t t;
	uint16_t seq = 1u;
	size_t advisories;

	TEST_ASSERT(ten != NULL);
	queue(o, SIM_CLIENT, 29u, ten, 7u);
	ten[0] = 29u;
	ten[1] = 7u;
	plain(&d, 0u);
	add_stream(&d, 0u, 0u, ten, 9u);
	sent(o, SIM_CLIENT, 0u, &d);
	if (acknowledged) {
		acked(&theirs, 0u, 0u, 0u, 0u);
		arrived(o, SIM_CLIENT, 100000u, &theirs);
	}
	for (t = 500000u; t <= 11u * SEC; t += 500000u, seq++) {
		if (acknowledged) {
			acked(&d, seq, 0u, 0u, (uint8_t)((t - 100000u) / 1000u > 255u ? 255u : (t - 100000u) / 1000u));
		} else {
			plain(&d, seq);
		}
		if (t == *resend) {
			add_stream(&d, 0u, 0u, ten, 9u);
			resend++;
		} else {
			add_message(&d, 0u, ONE, 1u);
		}
		sent(o, SIM_CLIENT, t, &d);
	}
	server_is_quiet(o);
	TEST_CHECK(sim_oracle_finish(o, 11u * SEC) == 0u);
	TEST_MSG("first breach: %s", sim_oracle_first(o) != NULL ? sim_oracle_first(o) : "(none)");
	advisories = sim_oracle_advisories(o);
	if (advisories != 0u) {
		TEST_CHECK(strstr(sim_oracle_first_advisory(o), "(5.4)") != NULL);
	}
	sim_oracle_free(o);
	free(ten);
	return advisories;
}

static void oracle_resending_is_an_advisory(void)
{
	static const uint64_t NEVER[1] = {UINT64_MAX};
	static const uint64_t EVERY_FIVE[3] = {5u * SEC, 10u * SEC, UINT64_MAX};

	TEST_CHECK(resend_run(NEVER, 0) == 1u);       /* not sent again for eleven seconds: noted, not failed */
	TEST_CHECK(resend_run(EVERY_FIVE, 0) == 0u);  /* sent again in time */
	TEST_CHECK(resend_run(NEVER, 1) == 0u);       /* acknowledged: nothing to send again */
}

/* A HELLO at the largest rate (mtu 1200) at 0 with two datagrams, then the rate falls to 2500 at t and n datagrams
   of 1200 leave at once: the burst is then 2400. */
static sim_oracle *extreme_run(uint64_t t, uint16_t n)
{
	sim_oracle *o = fresh();
	dgram d;
	uint16_t i;

	sim_oracle_peer_hello(o, SIM_CLIENT, 0u, 1200u, SIM_MAX_RATE);
	for (i = 0u; i < 2u; i++) {
		padded(&d, i, 1200u);
		sent(o, SIM_CLIENT, 0u, &d);
	}
	sim_oracle_peer_rate(o, SIM_CLIENT, t, 2500u);
	for (i = 2u; i < 2u + n; i++) {
		padded(&d, i, 1200u);
		sent(o, SIM_CLIENT, t, &d);
	}
	server_is_quiet(o);
	return o;
}

static void oracle_rate_sweep_at_the_extremes(void)
{
	/* the largest rate for 3000 s is 1.3e19 millionths of a byte: more than 64 bits hold */
	expect_clean(extreme_run(3000u * SEC, 2u), 3000u * SEC + 1u);
	expect_breach(extreme_run(3000u * SEC, 3u), 3000u * SEC + 1u, "rate of 5.5");
	/* and up to the end of the oracle's range */
	expect_clean(extreme_run(SIM_MAX_TIME_US - SEC, 2u), SIM_MAX_TIME_US);
	expect_breach(extreme_run(SIM_MAX_TIME_US - SEC, 3u), SIM_MAX_TIME_US, "rate of 5.5");
	/* a time past it is refused */
	expect_breach(extreme_run(SIM_MAX_TIME_US + 1u, 1u), SIM_MAX_TIME_US + 2u, "past the oracle's range");
}

static void scenario_refuses_what_the_oracles_cannot_check(void)
{
	static sim_scenario sc;
	char err[256];

	TEST_CHECK(sim_scenario_parse("scenario: x\nrun until 1125899906842624\n", &sc, err, sizeof err) == 1);
	TEST_MSG("%s", err);
	TEST_CHECK(sim_scenario_parse("scenario: x\nrun until 1125899906842625\n", &sc, err, sizeof err) == 0);
	TEST_CHECK(strstr(err, "past the oracles' range") != NULL);
	TEST_CHECK(sim_scenario_parse("scenario: x\nclient: rate 4294967296\nrun until 1s\n", &sc, err, sizeof err) == 0);
	TEST_CHECK(sim_scenario_parse("scenario: x\nrate c 4294967296 at 0\nrun until 1s\n", &sc, err, sizeof err) == 0);
	TEST_CHECK(strstr(err, "4294967295") != NULL);
	TEST_CHECK(sim_scenario_parse("scenario: x\nrate c 4294967295 at 0\nrun until 1s\n", &sc, err, sizeof err) == 1);
	TEST_MSG("%s", err);
}

static int trace_contains(const sim_trace *tr, const char *needle)
{
	size_t nlen = strlen(needle);
	size_t i;

	if (nlen == 0u || tr->len < nlen) {
		return 0;
	}
	for (i = 0u; i <= tr->len - nlen; i++) {
		if (memcmp(tr->buf + i, needle, nlen) == 0) {
			return 1;
		}
	}
	return 0;
}

static void check_invalid_stat_expects(void)
{
	static char *const bad[][3] = {
		{ "stats.c.no_such", "=", "0" },
		{ "stats.x.age", "=", "0" },
		{ "stats.c.datagrams_sent", "=", "1ms" },
		{ "stats.", "=", "0" },
		{ "stats.c", "=", "0" },
		{ "stats.c.", "=", "0" },
		{ "stats.c.age", "==", "0" },
	};
	char *short_words[2] = { "stats.c.age", "=" };
	sim_expect e;
	char err[128];
	size_t i;

	for (i = 0u; i < sizeof bad / sizeof bad[0]; i++) {
		char *w[3] = { bad[i][0], bad[i][1], bad[i][2] };

		TEST_CHECK(sim_expect_parse(w, 3, &e, err, sizeof err) == 0);
	}
	TEST_CHECK(sim_expect_parse(short_words, 2, &e, err, sizeof err) == 0);
}

static void stats_expect_and_summary(void)
{
	sim_expect e;
	sim_results res;
	sim_trace tr;
	char err[128];
	char msg[128];
	char *words_ok[3] = { "stats.c.bytes_sent", ">=", "100" };
	char *words_time[3] = { "stats.s.rtt_smoothed", "<=", "50ms" };
	char *words_us[3] = { "stats.c.age", "=", "250us" };
	char *words_sec[3] = { "stats.c.paced", ">", "2s" };
	char *words_session[3] = { "stats.c.level", "=", "7" };
	const char *p;
	size_t lines = 0u;

	TEST_CHECK(sim_stat_count() == 36u && sim_stat_delivery_count() == 30u);
	TEST_CHECK(strcmp(sim_stat_name(36u), "") == 0 && sim_stat_value(NULL, 0u) == 0u);
	memset(&res, 0, sizeof res);
	TEST_ASSERT(sim_expect_parse(words_ok, 3, &e, err, sizeof err) == 1);
	res.side[0].stats.bytes_sent = 100u;
	TEST_CHECK(sim_expect_check(&e, &res, msg, sizeof msg) == 1);
	res.side[0].stats.bytes_sent = 99u;
	TEST_CHECK(sim_expect_check(&e, &res, msg, sizeof msg) == 0 && strstr(msg, "stats.c.bytes_sent") != NULL);
	TEST_CHECK(sim_stat_value(&res.side[0].stats, 36u) == 0u);

	TEST_ASSERT(sim_expect_parse(words_time, 3, &e, err, sizeof err) == 1 && e.side == 1u && e.value == 50000u);
	res.side[1].stats.rtt_smoothed = kpnp_dur_of(50000u);
	TEST_CHECK(sim_expect_check(&e, &res, msg, sizeof msg) == 1);
	res.side[1].stats.rtt_smoothed = kpnp_dur_of(50001u);
	TEST_CHECK(sim_expect_check(&e, &res, msg, sizeof msg) == 0);

	TEST_ASSERT(sim_expect_parse(words_us, 3, &e, err, sizeof err) == 1 && e.value == 250u);
	TEST_ASSERT(sim_expect_parse(words_sec, 3, &e, err, sizeof err) == 1 && e.value == 2000000u);
	TEST_ASSERT(sim_expect_parse(words_session, 3, &e, err, sizeof err) == 1);
	res.side[0].stats.level = kpnp_level_serial_of(7u);
	TEST_CHECK(sim_expect_check(&e, &res, msg, sizeof msg) == 1);
	check_invalid_stat_expects();

	sim_trace_init(&tr);
	sim_trace_summary(&tr, 'c', &res.side[0].stats);
	TEST_ASSERT(!tr.failed && tr.buf != NULL);
	for (p = (const char *)tr.buf; p < (const char *)tr.buf + tr.len; p++) {
		lines += *p == '\n' ? 1u : 0u;
	}
	TEST_CHECK(lines == 30u && tr.len >= 19u && memcmp(tr.buf, "stats.c.opened = 0\n", 19u) == 0);
	TEST_CHECK(trace_contains(&tr, "stats.c.bytes_sent = 99\n") && !trace_contains(&tr, "stats.c.level ="));
	sim_trace_free(&tr);
}

static void scenario_fault_directives(void)
{
	static sim_scenario sc;
	char err[256];
	static const char *const GOOD =
		"scenario: faults\n"
		"drop c>s seq 0\n"
		"drop s>c after 2s\n"
		"drop c>s close 2\n"
		"corrupt c>s seq 3\n"
		"run until 5s\n";
	static const char *const BAD[] = {
		"scenario: x\ndrop x>s seq 0\nrun until 1s\n",
		"scenario: x\ndrop c>s bad 0\nrun until 1s\n",
		"scenario: x\ndrop c>s seq\nrun until 1s\n",
		"scenario: x\ndrop c>s seq 1ms\nrun until 1s\n",
		"scenario: x\ncorrupt c>s after 1s\nrun until 1s\n",
		"scenario: x\ncorrupt s>c seq nope\nrun until 1s\n",
	};
	static const char *const TOO_MANY =
		"scenario: max\n"
		"drop c>s seq 0\ndrop c>s seq 1\ndrop c>s seq 2\ndrop c>s seq 3\n"
		"drop c>s seq 4\ndrop c>s seq 5\ndrop c>s seq 6\ndrop c>s seq 7\n"
		"drop c>s seq 8\ndrop c>s seq 9\ndrop c>s seq 10\ndrop c>s seq 11\n"
		"drop c>s seq 12\ndrop c>s seq 13\ndrop c>s seq 14\ndrop c>s seq 15\n"
		"drop c>s seq 16\n"
		"run until 5s\n";
	size_t i;

	TEST_ASSERT(sim_scenario_parse(GOOD, &sc, err, sizeof err) == 1);
	TEST_CHECK(sc.nfaults == 4u);
	TEST_CHECK(sc.faults[0].kind == SIM_FAULT_DROP_SEQ && sc.faults[0].dir == 0u && sc.faults[0].arg == 0u);
	TEST_CHECK(sc.faults[1].kind == SIM_FAULT_DROP_AFTER && sc.faults[1].dir == 1u && sc.faults[1].arg == 2000000u);
	TEST_CHECK(sc.faults[2].kind == SIM_FAULT_DROP_CLOSE && sc.faults[2].dir == 0u && sc.faults[2].arg == 2u);
	TEST_CHECK(sc.faults[3].kind == SIM_FAULT_CORRUPT_SEQ && sc.faults[3].dir == 0u && sc.faults[3].arg == 3u);
	for (i = 0u; i < sizeof BAD / sizeof BAD[0]; i++) {
		TEST_CHECK(sim_scenario_parse(BAD[i], &sc, err, sizeof err) == 0);
	}
	TEST_CHECK(sim_scenario_parse(TOO_MANY, &sc, err, sizeof err) == 0);
	TEST_CHECK(strstr(err, "too many faults") != NULL);
}

static void stats_expect_sum(void)
{
	sim_expect e;
	sim_results res;
	char err[128];
	char msg[128];
	char *ok_sum[5] = { "stats.c.lost_by_count", "+", "lost_by_time", "=", "5" };
	char *ok_time[5] = { "stats.s.rtt_smoothed", "+", "rtt_latest", "<=", "100ms" };
	char *bad_mix[5] = { "stats.c.lost_by_count", "+", "age", "=", "1" };
	char *bad_op[5] = { "stats.c.lost_by_count", "-", "lost_by_time", "=", "1" };
	char *bad_rhs[5] = { "stats.c.lost_by_count", "+", "no_such", "=", "1" };

	memset(&res, 0, sizeof res);
	TEST_ASSERT(sim_expect_parse(ok_sum, 5, &e, err, sizeof err) == 1 && e.has_stat2);
	res.side[0].stats.lost_by_count = 2u;
	res.side[0].stats.lost_by_time = 3u;
	TEST_CHECK(sim_expect_check(&e, &res, msg, sizeof msg) == 1);
	res.side[0].stats.lost_by_time = 4u;
	TEST_CHECK(sim_expect_check(&e, &res, msg, sizeof msg) == 0);
	TEST_CHECK(strstr(msg, "stats.c.lost_by_count + lost_by_time") != NULL);

	TEST_ASSERT(sim_expect_parse(ok_time, 5, &e, err, sizeof err) == 1 && e.value == 100000u);
	res.side[1].stats.rtt_smoothed = kpnp_dur_of(60000u);
	res.side[1].stats.rtt_latest = kpnp_dur_of(40000u);
	TEST_CHECK(sim_expect_check(&e, &res, msg, sizeof msg) == 1);
	res.side[1].stats.rtt_latest = kpnp_dur_of(40001u);
	TEST_CHECK(sim_expect_check(&e, &res, msg, sizeof msg) == 0);

	TEST_CHECK(sim_expect_parse(bad_mix, 5, &e, err, sizeof err) == 0);
	TEST_CHECK(sim_expect_parse(bad_op, 5, &e, err, sizeof err) == 0);
	TEST_CHECK(sim_expect_parse(bad_rhs, 5, &e, err, sizeof err) == 0);
}

TEST_LIST = {
	{ "loss_within_binomial_bounds", loss_within_binomial_bounds },
	{ "burst_loss_comes_in_runs", burst_loss_comes_in_runs },
	{ "jitter_stays_in_its_range", jitter_stays_in_its_range },
	{ "duplicates_arrive_twice_and_later", duplicates_arrive_twice_and_later },
	{ "reordered_datagrams_arrive_late", reordered_datagrams_arrive_late },
	{ "bottleneck_queue_drops_at_the_tail", bottleneck_queue_drops_at_the_tail },
	{ "bottleneck_drains_with_time", bottleneck_drains_with_time },
	{ "mtu_drop_counts_a_breach", mtu_drop_counts_a_breach },
	{ "same_seed_same_fates", same_seed_same_fates },
	{ "clock_orders_by_time_then_insertion", clock_orders_by_time_then_insertion },
	{ "trace_hash_and_difference", trace_hash_and_difference },
	{ "oracle_reads_a2_style_datagrams", oracle_reads_a2_style_datagrams },
	{ "oracle_577_bytes_before_hello", oracle_577_bytes_before_hello },
	{ "oracle_577_is_fine_after_a_larger_mtu", oracle_577_is_fine_after_a_larger_mtu },
	{ "oracle_rate_broken_by_one_byte", oracle_rate_broken_by_one_byte },
	{ "oracle_rate_broken_by_one_microsecond", oracle_rate_broken_by_one_microsecond },
	{ "oracle_rate_below_2500_is_read_as_2500", oracle_rate_below_2500_is_read_as_2500 },
	{ "oracle_rate_change_splits_the_sweep", oracle_rate_change_splits_the_sweep },
	{ "oracle_rate_change_legal_run", oracle_rate_change_legal_run },
	{ "oracle_rate_across_a_change_gets_the_larger_burst", oracle_rate_across_a_change_gets_the_larger_burst },
	{ "oracle_pre_hello_rate_is_25000", oracle_pre_hello_rate_is_25000 },
	{ "oracle_byte_delivered_twice", oracle_byte_delivered_twice },
	{ "oracle_delivered_message_must_be_handed_up", oracle_delivered_message_must_be_handed_up },
	{ "oracle_stream_bytes_must_be_the_queued_ones", oracle_stream_bytes_must_be_the_queued_ones },
	{ "oracle_offset_4096_before_hello", oracle_offset_4096_before_hello },
	{ "oracle_message_body_4096_before_hello", oracle_message_body_4096_before_hello },
	{ "oracle_window_follows_what_the_sender_saw_acknowledged", oracle_window_follows_what_the_sender_saw_acknowledged },
	{ "oracle_acknowledgement_late_or_missing", oracle_acknowledgement_late_or_missing },
	{ "oracle_sixteenth_datagram_makes_it_due", oracle_sixteenth_datagram_makes_it_due },
	{ "oracle_wrong_acknowledgement_fields", oracle_wrong_acknowledgement_fields },
	{ "oracle_received_is_decided_by_the_oracle", oracle_received_is_decided_by_the_oracle },
	{ "oracle_messages_after_a_close_are_ignored", oracle_messages_after_a_close_are_ignored },
	{ "oracle_nothing_after_close", oracle_nothing_after_close },
	{ "oracle_close_repeats_within_five_seconds", oracle_close_repeats_within_five_seconds },
	{ "oracle_close_text_at_most_255", oracle_close_text_at_most_255 },
	{ "oracle_nothing_at_all_after_a_close_arrived", oracle_nothing_at_all_after_a_close_arrived },
	{ "oracle_empty_datagrams_are_bounded_by_those_received", oracle_empty_datagrams_are_bounded_by_those_received },
	{ "oracle_keepalive_is_advice_not_a_breach", oracle_keepalive_is_advice_not_a_breach },
	{ "oracle_header_rules", oracle_header_rules },
	{ "oracle_sequence_wraps", oracle_sequence_wraps },
	{ "oracle_unframed_datagram", oracle_unframed_datagram },
	{ "oracle_odd_type_no_rule_defines", oracle_odd_type_no_rule_defines },
	{ "oracle_protocol_errors_match_the_side", oracle_protocol_errors_match_the_side },
	{ "oracle_stream_message_past_max_message_is_a_fault", oracle_stream_message_past_max_message_is_a_fault },
	{ "oracle_resending_is_an_advisory", oracle_resending_is_an_advisory },
	{ "oracle_rate_sweep_at_the_extremes", oracle_rate_sweep_at_the_extremes },
	{ "scenario_refuses_what_the_oracles_cannot_check", scenario_refuses_what_the_oracles_cannot_check },
	{ "scenario_fault_directives", scenario_fault_directives },
	{ "stats_expect_and_summary", stats_expect_and_summary },
	{ "stats_expect_sum", stats_expect_sum },
	{ NULL, NULL }
};
