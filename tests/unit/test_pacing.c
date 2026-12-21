/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.pacing: size and rate (sm/kpnp_pacing.h): the allowance of 5.5 as a token bucket, the limits before the
   peer's HELLO, the credit of datagrams with no message, the keep-alive, idle and CLOSE times, and the counts.
   The rate bound is checked by an oracle that knows nothing of the bucket: it takes every pair of datagrams a
   run sent and compares the bytes from one to the other with what 5.5 allows for that period. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_arith.h"
#include "kpnp_test_rand.h"
#include "sm/kpnp_pacing.h"

#define UNITS UINT64_C(1000000)
#define START UINT64_C(1000000) /* where every run begins, so that a time before it exists */
#define MAX_RUN 1200u
#define DRAIN_LIMIT UINT64_C(2000000)
#define RATE_MAX UINT64_C(4294967295)

/* ---- helpers ---------------------------------------------------------------------------------------------- */

static kpnp_pacing *fresh_with(const kpnp_pacing_config *cfg, uint64_t now)
{
	kpnp_pacing *p = malloc(kpnp_pacing_size());

	TEST_ASSERT(p != NULL);
	kpnp_pacing_init(p, cfg, kpnp_time_of(now));
	return p;
}

static kpnp_pacing_config default_config(void)
{
	kpnp_pacing_config c;

	c.keepalive = kpnp_dur_of(1000000u);
	c.idle = kpnp_dur_of(30000000u);
	c.close_gap = kpnp_dur_of(50000u);
	c.ignore_rate = 0u;
	return c;
}

static kpnp_pacing *fresh(uint64_t now)
{
	kpnp_pacing_config c = default_config();

	return fresh_with(&c, now);
}

static kpnp_pacing *copy_of(const kpnp_pacing *p)
{
	kpnp_pacing *q = malloc(kpnp_pacing_size());

	TEST_ASSERT(q != NULL);
	memcpy(q, p, kpnp_pacing_size());
	return q;
}

static void hello(kpnp_pacing *p, uint32_t mtu, uint64_t rate, uint64_t now)
{
	kpnp_pacing_peer_hello(p, mtu, kpnp_rate_of(rate), kpnp_time_of(now));
}

static bool may(kpnp_pacing *p, size_t len, uint64_t now, uint64_t *at)
{
	kpnp_time_us t;
	bool ok = kpnp_pacing_may_send(p, len, kpnp_time_of(now), &t);

	if (at != NULL) {
		*at = t.v;
	}
	return ok;
}

static void do_send(kpnp_pacing *p, size_t len, uint64_t now)
{
	kpnp_pacing_sent(p, len, true, kpnp_time_of(now));
}

/* Sends datagrams of len bytes at now for as long as the allowance lets them; the bytes sent. */
static uint64_t drain(kpnp_pacing *p, size_t len, uint64_t now)
{
	uint64_t total = 0u;
	uint64_t iterations = 0u;

	while (may(p, len, now, NULL) && iterations < DRAIN_LIMIT) {
		do_send(p, len, now);
		total += len;
		iterations++;
	}
	return total;
}

/* The burst B of 5.5, written out again: one tenth of the rate or two datagrams, whichever is larger. */
static uint64_t burst(uint64_t rate, uint64_t mtu)
{
	return rate / 10u > 2u * mtu ? rate / 10u : 2u * mtu;
}

/* ---- the oracle of 5.5 ------------------------------------------------------------------------------------ */

typedef struct sent_at {
	uint64_t t;
	uint64_t len;
} sent_at;

typedef struct run {
	sent_at s[MAX_RUN];
	size_t n;
	uint64_t now;
	kpnp_test_rand rng;
} run;

static run the_run;

static void run_start(uint64_t seed)
{
	memset(&the_run, 0, sizeof the_run);
	the_run.now = START;
	the_run.rng = kpnp_test_rand_seed(seed);
}

/* One datagram: a greedy sender sends at once or as soon as it may, with the largest size; a random one sleeps
   a little first and picks its size. Both ask may_send and obey its answer. */
static void run_one(kpnp_pacing *p, uint64_t rate, uint32_t mtu, bool greedy)
{
	uint64_t gap = 0u;
	uint64_t len = mtu;
	uint64_t at = 0u;
	uint64_t draw;

	if (!greedy) {
		draw = kpnp_test_rand_next(&the_run.rng);
		gap = draw % (UNITS * mtu / rate + 1u);
		draw = kpnp_test_rand_next(&the_run.rng);
		len = 1u + draw % mtu;
	}
	the_run.now += gap;
	if (!may(p, (size_t)len, the_run.now, &at)) {
		TEST_CHECK(at > the_run.now);
		the_run.now = at;
		TEST_CHECK(may(p, (size_t)len, the_run.now, NULL));
	}
	do_send(p, (size_t)len, the_run.now);
	the_run.s[the_run.n].t = the_run.now;
	the_run.s[the_run.n].len = len;
	the_run.n++;
}

static void run_phase(kpnp_pacing *p, size_t count, uint64_t rate, uint32_t mtu, bool greedy)
{
	size_t i;

	for (i = 0u; i < count && the_run.n < MAX_RUN; i++) {
		run_one(p, rate, mtu, greedy);
	}
}

/* What 5.5 allows over [from, to] in units: rate * T + B, and across the change at tc the rate of each part of the
   period and the larger burst. A run with no change has tc at the end of time. */
typedef struct limits {
	uint64_t tc;
	uint64_t rate1;
	uint64_t burst1;
	uint64_t rate2;
	uint64_t burst2;
} limits;

static uint64_t allowance(const limits *l, uint64_t from, uint64_t to)
{
	uint64_t larger = l->burst1 > l->burst2 ? l->burst1 : l->burst2;

	if (to < l->tc) {
		return l->rate1 * (to - from) + l->burst1 * UNITS;
	}
	if (from >= l->tc) {
		return l->rate2 * (to - from) + l->burst2 * UNITS;
	}
	return l->rate1 * (l->tc - from) + l->rate2 * (to - l->tc) + larger * UNITS;
}

static size_t fail_i;
static size_t fail_j;

/* True when no period of the run sent more than the allowance. */
static bool bound_holds(const limits *l)
{
	size_t i;
	size_t j;
	uint64_t bytes;

	for (i = 0u; i < the_run.n; i++) {
		bytes = 0u;
		for (j = i; j < the_run.n; j++) {
			bytes += the_run.s[j].len;
			if (bytes * UNITS > allowance(l, the_run.s[i].t, the_run.s[j].t)) {
				fail_i = i;
				fail_j = j;
				return false;
			}
		}
	}
	return true;
}

static limits one_rate(uint64_t rate, uint32_t mtu)
{
	limits l;

	l.tc = UINT64_MAX;
	l.rate1 = rate;
	l.burst1 = burst(rate, mtu);
	l.rate2 = rate;
	l.burst2 = l.burst1;
	return l;
}

static const uint64_t rates[] = {2500u, 25000u, 1000000u, RATE_MAX};
static const uint32_t mtus[] = {576u, 1392u};
#define NRATES (sizeof rates / sizeof rates[0])
#define NMTUS (sizeof mtus / sizeof mtus[0])

/* ---- tests ------------------------------------------------------------------------------------------------ */

/* 4.5, REQ-HELLO-013, REQ-RATE-001, REQ-RATE-003: before the peer's HELLO the datagram is at most 576 bytes and the
   rate is 25000 a second, so the burst is 2500 bytes. */
static void before_hello_limits(void)
{
	kpnp_pacing *p = fresh(START);
	uint64_t at = 0u;

	TEST_CHECK(kpnp_pacing_mtu(p) == 576u);
	TEST_CHECK(may(p, 576u, START, &at) && at == START);
	TEST_CHECK(!may(p, 577u, START, &at));
	TEST_CHECK(at == kpnp_time_never().v);
	TEST_CHECK(drain(p, 576u, START) == 4u * 576u);
	/* 196 bytes are left; 380 more take 15200 microseconds at 25000 a second. */
	TEST_CHECK(!may(p, 576u, START, &at));
	TEST_CHECK(at == START + 15200u);
	TEST_CHECK(!may(p, 576u, at - 1u, NULL));
	TEST_CHECK(may(p, 576u, at, NULL));
	free(p);
}

/* 4.5, REQ-HELLO-013, REQ-RATE-010: the peer's HELLO lifts the cap of its mtu at once, and the bucket's level is
   not raised by it: what was left stays, and the new burst fills at the new rate. */
static void hello_lifts_the_caps(void)
{
	kpnp_pacing *p = fresh(START);

	hello(p, 1392u, 100000u, START);
	TEST_CHECK(kpnp_pacing_mtu(p) == 1392u);
	TEST_CHECK(may(p, 1392u, START, NULL));
	TEST_CHECK(!may(p, 1393u, START, NULL));
	/* The level of the pre-HELLO burst, 2500 bytes, stayed; it is not the 10000 of the new burst. */
	TEST_CHECK(drain(p, 1u, START) == 2500u);
	/* A second at 100000 a second fills the new burst of 10000 and no more. */
	TEST_CHECK(drain(p, 1u, START + UNITS) == 10000u);
	hello(p, 100u, 100000u, START + UNITS);
	TEST_CHECK(kpnp_pacing_mtu(p) == 576u); /* the floor of the mtu of 4.5 */
	free(p);
}

/* 5.5, REQ-RATE-003: B is one tenth of the rate or two datagrams of the mtu, whichever is larger, at both ends. */
static void burst_is_tenth_of_rate_or_two_mtu(void)
{
	static const struct {
		uint64_t rate;
		uint32_t mtu;
		uint64_t burst;
	} table[] = {
		{2500u, 576u, 1152u}, {2500u, 1392u, 2784u}, {25000u, 576u, 2500u}, {25000u, 1392u, 2784u},
		{100000u, 576u, 10000u}, {1000000u, 1392u, 100000u}, {27840u, 1392u, 2784u}, {27850u, 1392u, 2785u},
	};
	size_t i;

	for (i = 0u; i < sizeof table / sizeof table[0]; i++) {
		kpnp_pacing *p = fresh(START);

		TEST_CHECK(burst(table[i].rate, table[i].mtu) == table[i].burst);
		hello(p, table[i].mtu, table[i].rate, START);
		TEST_CHECK(drain(p, 1u, START + 60u * UNITS) == table[i].burst);
		TEST_MSG("rate %llu mtu %u", (unsigned long long)table[i].rate, (unsigned)table[i].mtu);
		free(p);
	}
}

/* REQ-RATE-003 at the top of the range: a burst of 429496729 bytes, in datagrams of the mtu. */
static void burst_at_the_top_rate(void)
{
	size_t m;

	for (m = 0u; m < NMTUS; m++) {
		kpnp_pacing *p = fresh(START);
		uint64_t b = burst(RATE_MAX, mtus[m]);

		hello(p, mtus[m], RATE_MAX, START);
		TEST_CHECK(b == 429496729u);
		TEST_CHECK(drain(p, mtus[m], START + UNITS) == b / mtus[m] * mtus[m]);
		free(p);
	}
}

/* 5.5, REQ-RATE-003: the wake time of a held datagram is the first microsecond at which the bucket holds its cost:
   it may go at `at` and not at `at - 1`, for a rate that divides the cost and one that does not. */
static void held_datagram_wakes_at_the_first_microsecond(void)
{
	static const struct {
		uint64_t rate;
		uint64_t wait;
	} table[] = {{2500u, 230400u}, {7000u, 82286u}};
	size_t i;

	for (i = 0u; i < sizeof table / sizeof table[0]; i++) {
		kpnp_pacing *p = fresh(START);
		uint64_t now = START + 60u * UNITS;
		uint64_t at = 0u;
		uint64_t b = burst(table[i].rate, 576u);

		hello(p, 576u, table[i].rate, START);
		TEST_CHECK(drain(p, 576u, now) == b / 576u * 576u);
		TEST_CHECK(!may(p, 576u, now, &at));
		TEST_CHECK(at - now == table[i].wait); /* the bucket is empty: the whole cost is missing */
		TEST_CHECK(!may(p, 576u, at - 1u, NULL));
		TEST_CHECK(may(p, 576u, at, NULL));
		free(p);
	}
}

/* 4.5: a "rate" below 2500 is read as 2500 and one above 4294967295 as that bound. */
static void rate_is_held_within_its_range(void)
{
	kpnp_pacing *low = fresh(START);
	kpnp_pacing *high = fresh(START);
	uint64_t at = 0u;

	hello(low, 576u, 1u, START);
	TEST_CHECK(drain(low, 576u, START + 60u * UNITS) == 1152u);
	TEST_CHECK(!may(low, 576u, START + 60u * UNITS, &at) && at == START + 60u * UNITS + 230400u);
	hello(high, 576u, UINT64_C(1) << 40, START);
	TEST_CHECK(drain(high, 576u, START + UNITS) == 429496729u / 576u * 576u);
	free(low);
	free(high);
}

/* 5.5, REQ-RATE-003, REQ-RATE-001: the independent check of "rate * T + B in any period of T seconds" over every
   pair of datagrams, for greedy and random senders, at the rates and mtus of 5.5's range. Half the runs start with
   the burst spent before the first datagram recorded, so that the rate holds the sender within the run even where
   the burst is larger than the run (the top rate); the bound holds for any part of what was sent. */
static void sweep_one(uint64_t rate, uint32_t mtu, unsigned seed)
{
	kpnp_pacing *p = fresh(START);
	limits l = one_rate(rate, mtu);

	hello(p, mtu, rate, START);
	if (seed >= 2u) {
		(void)drain(p, mtu, START);
	}
	run_start(1000u * seed + 7u);
	run_phase(p, 500u, rate, mtu, seed % 2u == 0u);
	TEST_CHECK(bound_holds(&l));
	TEST_MSG("rate %llu mtu %u seed %u", (unsigned long long)rate, (unsigned)mtu, seed);
	free(p);
}

static void rate_bound_sweep(void)
{
	size_t r;
	size_t m;
	unsigned seed;

	for (r = 0u; r < NRATES; r++) {
		for (m = 0u; m < NMTUS; m++) {
			for (seed = 0u; seed < 4u; seed++) {
				sweep_one(rates[r], mtus[m], seed);
			}
		}
	}
}

/* REQ-RATE-003 before the HELLO: the same bound at 25000 a second and 576 bytes (burst 2500). */
static void rate_bound_before_hello(void)
{
	unsigned seed;

	for (seed = 0u; seed < 4u; seed++) {
		kpnp_pacing *p = fresh(START);
		limits l = one_rate(25000u, 576u);

		run_start(seed + 99u);
		run_phase(p, 600u, 25000u, 576u, seed % 2u == 0u);
		TEST_CHECK(bound_holds(&l));
		free(p);
	}
}

/* REQ-RATE-003: the bucket is not stricter than the bound needs. A greedy sender that has used its burst is
   within one datagram's microsecond of rate * T + B over the whole run. */
static void rate_bound_is_nearly_reached(void)
{
	static const uint64_t low_rates[] = {2500u, 25000u};
	size_t r;
	size_t m;

	for (r = 0u; r < 2u; r++) {
		for (m = 0u; m < NMTUS; m++) {
			kpnp_pacing *p = fresh(START);
			uint64_t bytes = 0u;
			size_t i;
			uint64_t t;

			hello(p, mtus[m], low_rates[r], START);
			run_start(1u);
			the_run.now += 60u * UNITS; /* the bucket is full by the first datagram */
			run_phase(p, 400u, low_rates[r], mtus[m], true);
			for (i = 0u; i < the_run.n; i++) {
				bytes += the_run.s[i].len;
			}
			t = the_run.s[the_run.n - 1u].t - the_run.s[0].t;
			TEST_CHECK(t > 0u);
			/* The bucket of the HELLO was full at the first datagram: it spent the burst, then paced. */
			TEST_CHECK(bytes * UNITS + low_rates[r] >= low_rates[r] * t + burst(low_rates[r], mtus[m]) * UNITS);
			free(p);
		}
	}
}

/* REQ-RATE-010, -011: a rate change keeps the level and never raises it, whatever the old and the new rate and
   burst, for a full bucket and for one that was drained at the instant of the change. Named for the sender's choice
   of what a change does to the level. */
static void policy_rate_change(void)
{
	static const uint64_t low_rates[] = {2500u, 25000u, 1000000u};
	size_t a;
	size_t b;
	unsigned drained;

	for (a = 0u; a < 3u; a++) {
		for (b = 0u; b < 3u; b++) {
			for (drained = 0u; drained < 3u; drained++) {
				kpnp_pacing *p = fresh(START);
				kpnp_pacing *q;
				uint64_t before;
				uint64_t after;

				hello(p, 1392u, low_rates[a], START);
				if (drained == 1u) {
					(void)drain(p, 1392u, START + 60u * UNITS);
				} else if (drained == 2u) {
					(void)drain(p, 1u, START + 60u * UNITS);
				}
				q = copy_of(p);
				before = drain(q, 1u, START + 60u * UNITS);
				kpnp_pacing_peer_rate(p, kpnp_rate_of(low_rates[b]), kpnp_time_of(START + 60u * UNITS));
				free(q);
				q = copy_of(p);
				after = drain(q, 1u, START + 60u * UNITS);
				TEST_CHECK(after <= before);
				TEST_MSG("from %llu to %llu drained %u: %llu then %llu", (unsigned long long)low_rates[a],
					(unsigned long long)low_rates[b], drained, (unsigned long long)before,
					(unsigned long long)after);
				/* A smaller burst cuts the level to it; a larger one leaves it where it was. */
				TEST_CHECK(after <= burst(low_rates[b], 1392u));
				free(q);
				free(p);
			}
		}
	}
}

/* The same at the top of the range, in datagrams of 576 bytes (a drain by single bytes would take too long). */
static void rate_change_never_raises_the_level_at_the_top(void)
{
	kpnp_pacing *p = fresh(START);
	kpnp_pacing *q;
	uint64_t before;

	hello(p, 576u, 2500u, START);
	(void)drain(p, 576u, START);
	q = copy_of(p);
	before = drain(q, 576u, START);
	free(q);
	kpnp_pacing_peer_rate(p, kpnp_rate_of(RATE_MAX), kpnp_time_of(START));
	TEST_CHECK(drain(p, 576u, START) <= before);
	kpnp_pacing_peer_rate(p, kpnp_rate_of(2500u), kpnp_time_of(START));
	TEST_CHECK(drain(p, 576u, START) == 0u);
	free(p);
}

/* REQ-RATE-010, -011: over a period that spans a change, no more than each rate allows for its part plus the larger
   burst, for every pair of rates (up and down), with the change by PARAM (rate only) and by HELLO (rate and mtu). */
static void rate_bound_across_a_change(void)
{
	size_t a;
	size_t b;
	size_t m;
	unsigned seed;

	for (a = 0u; a < NRATES; a++) {
		for (b = 0u; b < NRATES; b++) {
			for (m = 0u; m < NMTUS; m++) {
				for (seed = 0u; seed < 4u; seed++) {
					kpnp_pacing *p = fresh(START);
					limits l;

					hello(p, mtus[m], rates[a], START);
					run_start(31u * seed + 5u);
					run_phase(p, 200u, rates[a], mtus[m], seed % 2u == 0u);
					the_run.now += 1u + (kpnp_test_rand_next(&the_run.rng) % 4u) * 100000u; /* after the last datagram */
					l.tc = the_run.now;
					l.rate1 = rates[a];
					l.burst1 = burst(rates[a], mtus[m]);
					l.rate2 = rates[b];
					l.burst2 = burst(rates[b], mtus[m]);
					kpnp_pacing_peer_rate(p, kpnp_rate_of(rates[b]), kpnp_time_of(the_run.now));
					run_phase(p, 200u, rates[b], mtus[m], seed % 2u == 0u);
					TEST_CHECK(bound_holds(&l));
					TEST_MSG("pair %u %u tc %llu: from %llu to %llu mtu %u seed %u", (unsigned)fail_i, (unsigned)fail_j, (unsigned long long)l.tc, (unsigned long long)rates[a],
						(unsigned long long)rates[b], (unsigned)mtus[m], seed);
					free(p);
				}
			}
		}
	}
}

/* REQ-RATE-010, -011, REQ-HELLO-013: the same across the HELLO, which changes the mtu as well: from the limits
   before it (25000 a second, burst 2500) to those it declares. */
static void rate_bound_across_the_hello(void)
{
	size_t b;
	size_t m;
	unsigned seed;

	for (b = 0u; b < NRATES; b++) {
		for (m = 0u; m < NMTUS; m++) {
			for (seed = 0u; seed < 4u; seed++) {
				kpnp_pacing *p = fresh(START);
				limits l;

				run_start(77u * seed + 3u);
				run_phase(p, 100u, 25000u, 576u, seed % 2u == 0u);
				the_run.now += 1u; /* the change is after the last datagram */
				l.tc = the_run.now;
				l.rate1 = 25000u;
				l.burst1 = burst(25000u, 576u);
				l.rate2 = rates[b];
				l.burst2 = burst(rates[b], mtus[m]);
				hello(p, mtus[m], rates[b], the_run.now);
				run_phase(p, 200u, rates[b], mtus[m], seed % 2u == 0u);
				TEST_CHECK(bound_holds(&l));
				free(p);
			}
		}
	}
}

/* REQ-RATE-007, -004: a datagram with no message is never held by the rate, is not counted against the allowance,
   and goes only while fewer have gone than datagrams were given here as received. That a discarded datagram is
   never given here (reading 8, REQ-RATE-008) is delivery's to show. */
static void open_empty_credit_received(void)
{
	kpnp_pacing *p = fresh(START);
	kpnp_pacing *q;
	uint64_t before;

	TEST_CHECK(!kpnp_pacing_may_send_empty(p)); /* nothing received, nothing earned */
	kpnp_pacing_received(p, kpnp_time_of(START));
	kpnp_pacing_received(p, kpnp_time_of(START));
	TEST_CHECK(kpnp_pacing_may_send_empty(p));
	kpnp_pacing_sent(p, 20u, false, kpnp_time_of(START));
	TEST_CHECK(kpnp_pacing_may_send_empty(p));
	kpnp_pacing_sent(p, 20u, false, kpnp_time_of(START));
	TEST_CHECK(!kpnp_pacing_may_send_empty(p)); /* two received, two sent */
	TEST_CHECK(kpnp_pacing_counts_of(p)->empty_sent == 2u);
	kpnp_pacing_received(p, kpnp_time_of(START + 10u));
	TEST_CHECK(kpnp_pacing_may_send_empty(p));

	/* With the bucket empty, an empty datagram still may go; and it spent nothing. */
	(void)drain(p, 576u, START + 10u);
	TEST_CHECK(!may(p, 576u, START + 10u, NULL));
	TEST_CHECK(kpnp_pacing_may_send_empty(p));
	q = copy_of(p);
	before = drain(q, 1u, START + 1000u);
	free(q);
	kpnp_pacing_sent(p, 20u, false, kpnp_time_of(START + 10u));
	q = copy_of(p);
	TEST_CHECK(drain(q, 1u, START + 1000u) == before);
	free(q);
	free(p);
}

/* 5.6, REQ-CLOSE-001: nothing sent for the keep-alive interval makes the keep-alive due, at one second and not
   before; any datagram sent, with a message or without, restarts the interval. */
static void keepalive_due_after_a_second_of_silence(void)
{
	kpnp_pacing *p = fresh(START);

	TEST_CHECK(!kpnp_pacing_keepalive_due(p, kpnp_time_of(START)));
	TEST_CHECK(!kpnp_pacing_keepalive_due(p, kpnp_time_of(START + 999999u)));
	TEST_CHECK(kpnp_pacing_keepalive_due(p, kpnp_time_of(START + 1000000u)));
	TEST_CHECK(kpnp_time_eq(kpnp_pacing_wake(p), kpnp_time_of(START + 1000000u)));
	do_send(p, 100u, START + 600000u);
	TEST_CHECK(!kpnp_pacing_keepalive_due(p, kpnp_time_of(START + 1000000u)));
	TEST_CHECK(kpnp_pacing_keepalive_due(p, kpnp_time_of(START + 1600000u)));
	kpnp_pacing_sent(p, 20u, false, kpnp_time_of(START + 1600000u));
	TEST_CHECK(!kpnp_pacing_keepalive_due(p, kpnp_time_of(START + 2599999u)));
	TEST_CHECK(kpnp_pacing_keepalive_due(p, kpnp_time_of(START + 2600000u)));
	free(p);
}

/* 5.6, REQ-CLOSE-002: a connection is not given up for silence before 30 seconds of nothing received, and is at 30;
   a received datagram restarts the time; a configured limit below 30 seconds is raised to it; a longer one holds. */
static void idle_expires_at_thirty_seconds(void)
{
	kpnp_pacing_config c = default_config();
	kpnp_pacing *p = fresh(START);
	kpnp_pacing *short_idle;
	kpnp_pacing *long_idle;

	TEST_CHECK(!kpnp_pacing_idle_expired(p, kpnp_time_of(START + 29999999u)));
	TEST_CHECK(kpnp_pacing_idle_expired(p, kpnp_time_of(START + 30000000u)));
	kpnp_pacing_received(p, kpnp_time_of(START + 20000000u));
	TEST_CHECK(!kpnp_pacing_idle_expired(p, kpnp_time_of(START + 49999999u)));
	TEST_CHECK(kpnp_pacing_idle_expired(p, kpnp_time_of(START + 50000000u)));
	/* Sending does not restart it. */
	do_send(p, 100u, START + 49000000u);
	TEST_CHECK(kpnp_pacing_idle_expired(p, kpnp_time_of(START + 50000000u)));

	c.idle = kpnp_dur_of(5000000u);
	short_idle = fresh_with(&c, START);
	TEST_CHECK(!kpnp_pacing_idle_expired(short_idle, kpnp_time_of(START + 29999999u)));
	TEST_CHECK(kpnp_pacing_idle_expired(short_idle, kpnp_time_of(START + 30000000u)));
	c.idle = kpnp_dur_of(90000000u);
	long_idle = fresh_with(&c, START);
	TEST_CHECK(!kpnp_pacing_idle_expired(long_idle, kpnp_time_of(START + 89999999u)));
	TEST_CHECK(kpnp_pacing_idle_expired(long_idle, kpnp_time_of(START + 90000000u)));
	free(p);
	free(short_idle);
	free(long_idle);
}

/* The wake is the earlier of the keep-alive and the idle time, and never when the sum passes the end of time. */
static void wake_is_the_earlier_timer(void)
{
	kpnp_pacing_config c = default_config();
	kpnp_pacing *p = fresh(START);
	kpnp_pacing *late;

	TEST_CHECK(kpnp_time_eq(kpnp_pacing_wake(p), kpnp_time_of(START + 1000000u)));
	/* A keep-alive interval longer than the idle limit: the idle time is first. */
	c.keepalive = kpnp_dur_of(60000000u);
	late = fresh_with(&c, START);
	TEST_CHECK(kpnp_time_eq(kpnp_pacing_wake(late), kpnp_time_of(START + 30000000u)));
	free(late);
	late = fresh(UINT64_MAX - 5u);
	TEST_CHECK(kpnp_time_eq(kpnp_pacing_wake(late), kpnp_time_never()));
	free(late);
	free(p);
}

/* 5.6, REQ-CLOSE-006, -018: the three CLOSE datagrams are one gap apart, the gap being the sender's choice; however
   large the gap is configured, the third is due two seconds after the first at most, well inside the five seconds
   of 5.6; there is no fourth. */
static void close_times_are_three(void)
{
	kpnp_pacing_config c = default_config();
	kpnp_pacing *p = fresh(START);
	kpnp_pacing *wide;
	kpnp_time_us first = kpnp_time_of(START + 7u);

	TEST_CHECK(kpnp_time_eq(kpnp_pacing_close_time(p, first, 0u), first));
	TEST_CHECK(kpnp_time_eq(kpnp_pacing_close_time(p, first, 1u), kpnp_time_of(START + 7u + 50000u)));
	TEST_CHECK(kpnp_time_eq(kpnp_pacing_close_time(p, first, 2u), kpnp_time_of(START + 7u + 100000u)));
	TEST_CHECK(kpnp_time_eq(kpnp_pacing_close_time(p, first, 3u), kpnp_time_never()));
	c.close_gap = kpnp_dur_of(60000000u);
	wide = fresh_with(&c, START);
	TEST_CHECK(kpnp_pacing_close_time(wide, first, 1u).v - first.v == 1000000u);
	TEST_CHECK(kpnp_pacing_close_time(wide, first, 2u).v - first.v == 2000000u);
	TEST_CHECK(kpnp_time_eq(kpnp_pacing_close_time(wide, first, 3u), kpnp_time_never()));
	free(wide);
	free(p);
}

/* 4.8, REQ-LOCAL-001: with ignore_rate the allowance holds nothing back, as on a loopback; the mtu, the
   keep-alive and the idle time and the credit of empty datagrams are as before. */
static void ignore_rate_lifts_the_bucket_and_nothing_else(void)
{
	kpnp_pacing_config c = default_config();
	kpnp_pacing *p;
	uint64_t at = 0u;
	unsigned i;

	c.ignore_rate = 1u;
	p = fresh_with(&c, START);
	hello(p, 1392u, 2500u, START);
	for (i = 0u; i < 1000u; i++) {
		TEST_CHECK(may(p, 1392u, START, &at) && at == START);
		do_send(p, 1392u, START);
	}
	TEST_CHECK(!may(p, 1393u, START, &at)); /* the mtu still holds */
	TEST_CHECK(kpnp_pacing_counts_of(p)->paced.v == 0u);
	TEST_CHECK(!kpnp_pacing_may_send_empty(p));
	TEST_CHECK(!kpnp_pacing_keepalive_due(p, kpnp_time_of(START + 999999u)));
	TEST_CHECK(kpnp_pacing_keepalive_due(p, kpnp_time_of(START + 1000000u)));
	TEST_CHECK(kpnp_pacing_idle_expired(p, kpnp_time_of(START + 30000000u)));
	free(p);
	p = fresh_with(&c, START);
	TEST_CHECK(!may(p, 577u, START, NULL)); /* and 576 before the HELLO */
	TEST_CHECK(may(p, 576u, START, NULL));
	free(p);
}

/* REQ-RATE-001: a datagram longer than the peer's mtu may never go; the wake says never. */
static void datagram_over_the_mtu_never_goes(void)
{
	kpnp_pacing *p = fresh(START);
	uint64_t at = 0u;

	hello(p, 1000u, 1000000u, START);
	TEST_CHECK(may(p, 1000u, START + 60u * UNITS, NULL));
	TEST_CHECK(!may(p, 1001u, START + 60u * UNITS, &at));
	TEST_CHECK(at == kpnp_time_never().v);
	TEST_CHECK(!may(p, (size_t)1 << 20, START + 60u * UNITS, &at));
	free(p);
}

/* The counts are kept here: datagrams with no message, and the time the allowance held a sender, from its first
   refusal for the rate to the next datagram with a message that left; what kpnp_conn_stats reports as "paced". */
static void counts_are_kept(void)
{
	kpnp_pacing *p = fresh(START);
	uint64_t at = 0u;
	uint64_t now;

	hello(p, 576u, 2500u, START);
	TEST_CHECK(kpnp_pacing_counts_of(p)->empty_sent == 0u && kpnp_pacing_counts_of(p)->paced.v == 0u);
	now = START + 60u * UNITS;
	/* A burst of 1152 bytes: two datagrams go at once and are not held. */
	TEST_CHECK(may(p, 576u, now, NULL));
	do_send(p, 576u, now);
	do_send(p, 576u, now);
	TEST_CHECK(kpnp_pacing_counts_of(p)->paced.v == 0u);
	/* Refused at now and again later: the hold runs from the first refusal to the send. */
	TEST_CHECK(!may(p, 576u, now, &at) && at == now + 230400u);
	TEST_CHECK(!may(p, 576u, now + 1000u, NULL));
	do_send(p, 576u, at + 7u);
	TEST_CHECK(kpnp_pacing_counts_of(p)->paced.v == 230407u);
	/* A sender that was never refused was never held, however short the bucket was when it came back. */
	now = at + 7u + 100000u;
	do_send(p, 576u, now);
	TEST_CHECK(kpnp_pacing_counts_of(p)->paced.v == 230407u);
	/* A refusal for the mtu holds nothing. */
	TEST_CHECK(!may(p, 577u, now + 60u * UNITS, NULL));
	do_send(p, 576u, now + 60u * UNITS);
	TEST_CHECK(kpnp_pacing_counts_of(p)->paced.v == 230407u);
	/* An empty datagram is never held and does not end a hold. */
	now += 60u * UNITS;
	(void)drain(p, 576u, now);
	TEST_CHECK(!may(p, 576u, now, &at));
	kpnp_pacing_received(p, kpnp_time_of(now));
	kpnp_pacing_sent(p, 20u, false, kpnp_time_of(now + 5u));
	TEST_CHECK(kpnp_pacing_counts_of(p)->empty_sent == 1u);
	TEST_CHECK(kpnp_pacing_counts_of(p)->paced.v == 230407u);
	do_send(p, 576u, at);
	TEST_CHECK(kpnp_pacing_counts_of(p)->paced.v == 230407u + (at - now));
	free(p);
}

/* REQ-RATE-001, -003: a datagram with a message that was sent though larger than the mtu is still charged: it
   empties the bucket, and the next datagram waits for its whole cost. */
static void oversized_datagram_is_charged(void)
{
	kpnp_pacing *p = fresh(START);
	uint64_t at = 0u;

	hello(p, 576u, 2500u, START);
	do_send(p, 100000u, START + 60u * UNITS);
	TEST_CHECK(!may(p, 576u, START + 60u * UNITS, &at) && at == START + 60u * UNITS + 230400u);
	kpnp_pacing_sent(p, SIZE_MAX, true, kpnp_time_of(at));
	TEST_CHECK(!may(p, 576u, at, NULL));
	free(p);
}

/* No intermediate value passes 64 bits: the top rate and the largest mtu a caller can pass, a time that is a day
   or the end of time away, and a wait that passes the end of time. */
static void extremes_do_not_overflow(void)
{
	kpnp_pacing *p = fresh(0u);
	kpnp_pacing *q;
	uint64_t at = 0u;
	uint64_t b;

	hello(p, UINT32_MAX, RATE_MAX, 0u);
	b = burst(RATE_MAX, UINT32_MAX);
	TEST_CHECK(b == 2u * (uint64_t)UINT32_MAX);
	/* A level far in the future is the full burst, in datagrams of 1 MiB. */
	TEST_CHECK(drain(p, 1u << 20, UINT64_MAX - 1u) == b / (1u << 20) * (1u << 20));
	free(p);

	p = fresh(0u);
	hello(p, 576u, 2500u, 0u);
	TEST_CHECK(drain(p, 576u, UINT64_MAX) == 1152u);
	free(p);

	/* A wait that passes the end of time is never. */
	p = fresh(UINT64_MAX - 100u);
	(void)drain(p, 576u, UINT64_MAX - 100u);
	TEST_CHECK(!may(p, 576u, UINT64_MAX - 100u, &at) && at == kpnp_time_never().v);
	free(p);

	/* The bucket of a day: after 86400 s at the lowest rate it holds its burst and no more. */
	p = fresh(START);
	hello(p, 1392u, 2500u, START);
	q = copy_of(p);
	TEST_CHECK(drain(q, 1u, START + UINT64_C(86400) * UNITS) == 2784u);
	free(q);
	free(p);
}

/* A call with an earlier time than the bucket was last settled at adds nothing to it, wakes at bucket_at + wait,
   and does not inflate the paced hold duration. */
static void time_going_back_adds_nothing(void)
{
	kpnp_pacing *p = fresh(START);
	uint64_t at = 0u;

	hello(p, 576u, 2500u, START);
	(void)drain(p, 1u, START);
	TEST_CHECK(!may(p, 1u, START - 500000u, &at));
	TEST_CHECK(at == START + 400u);
	TEST_CHECK(!may(p, 1u, at - 1u, NULL));
	TEST_CHECK(may(p, 1u, at, NULL));
	do_send(p, 1u, at);
	TEST_CHECK(kpnp_pacing_counts_of(p)->paced.v == 400u);
	free(p);
}

/* A NULL pacing is neutral: it holds nothing, schedules nothing and changes nothing. */
static void null_pacing_is_neutral(void)
{
	uint64_t at = 0u;

	kpnp_pacing_init(NULL, NULL, kpnp_time_of(0u));
	kpnp_pacing_peer_hello(NULL, 576u, kpnp_rate_of(2500u), kpnp_time_of(0u));
	kpnp_pacing_peer_rate(NULL, kpnp_rate_of(2500u), kpnp_time_of(0u));
	kpnp_pacing_sent(NULL, 1u, true, kpnp_time_of(0u));
	kpnp_pacing_received(NULL, kpnp_time_of(0u));
	TEST_CHECK(kpnp_pacing_mtu(NULL) == 576u);
	TEST_CHECK(!may(NULL, 1u, 0u, &at) && at == kpnp_time_never().v);
	TEST_CHECK(!kpnp_pacing_keepalive_due(NULL, kpnp_time_of(UINT64_MAX)));
	TEST_CHECK(!kpnp_pacing_idle_expired(NULL, kpnp_time_of(UINT64_MAX)));
	TEST_CHECK(kpnp_time_eq(kpnp_pacing_wake(NULL), kpnp_time_never()));
	TEST_CHECK(kpnp_time_eq(kpnp_pacing_close_time(NULL, kpnp_time_of(0u), 0u), kpnp_time_never()));
	TEST_CHECK(kpnp_pacing_counts_of(NULL)->empty_sent == 0u);
	TEST_CHECK(kpnp_pacing_size() > 0u);
}

TEST_LIST = {
	{ "before_hello_limits", before_hello_limits },
	{ "hello_lifts_the_caps", hello_lifts_the_caps },
	{ "burst_is_tenth_of_rate_or_two_mtu", burst_is_tenth_of_rate_or_two_mtu },
	{ "burst_at_the_top_rate", burst_at_the_top_rate },
	{ "held_datagram_wakes_at_the_first_microsecond", held_datagram_wakes_at_the_first_microsecond },
	{ "rate_is_held_within_its_range", rate_is_held_within_its_range },
	{ "rate_bound_sweep", rate_bound_sweep },
	{ "rate_bound_before_hello", rate_bound_before_hello },
	{ "rate_bound_is_nearly_reached", rate_bound_is_nearly_reached },
	{ "policy_rate_change", policy_rate_change },
	{ "rate_change_never_raises_the_level_at_the_top", rate_change_never_raises_the_level_at_the_top },
	{ "rate_bound_across_a_change", rate_bound_across_a_change },
	{ "rate_bound_across_the_hello", rate_bound_across_the_hello },
	{ "open_empty_credit_received", open_empty_credit_received },
	{ "keepalive_due_after_a_second_of_silence", keepalive_due_after_a_second_of_silence },
	{ "idle_expires_at_thirty_seconds", idle_expires_at_thirty_seconds },
	{ "wake_is_the_earlier_timer", wake_is_the_earlier_timer },
	{ "close_times_are_three", close_times_are_three },
	{ "ignore_rate_lifts_the_bucket_and_nothing_else", ignore_rate_lifts_the_bucket_and_nothing_else },
	{ "datagram_over_the_mtu_never_goes", datagram_over_the_mtu_never_goes },
	{ "counts_are_kept", counts_are_kept },
	{ "oversized_datagram_is_charged", oversized_datagram_is_charged },
	{ "extremes_do_not_overflow", extremes_do_not_overflow },
	{ "time_going_back_adds_nothing", time_going_back_adds_nothing },
	{ "null_pacing_is_neutral", null_pacing_is_neutral },
	{ NULL, NULL }
};
