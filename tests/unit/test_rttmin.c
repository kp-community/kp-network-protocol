/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.rttmin: the least round-trip sample of a recent window (src/sm/kpnp_rttmin.h). Times are in microseconds;
   each expected value follows from windows of KPNP_RTTMIN_WINDOW_US (2 s) cut from the first sample: a sample counts
   while its window and the one after it are current, and a gap of two windows or more forgets every sample. */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_arith.h"
#include "sm/kpnp_rttmin.h"

#define AT(us) kpnp_time_of(us)
#define DUR(us) kpnp_dur_of(us)
#define WINDOW KPNP_RTTMIN_WINDOW_US

static kpnp_rttmin fresh(void)
{
	kpnp_rttmin m;

	memset(&m, 0, sizeof m);
	return m;
}

/* The least of m, or UINT64_MAX when it has none. */
static uint64_t least_of(const kpnp_rttmin *m)
{
	kpnp_dur_us least = DUR(0u);

	return kpnp_rttmin_least(m, &least) ? least.v : UINT64_MAX;
}

static void empty_has_no_least(void)
{
	kpnp_rttmin m = fresh();
	kpnp_dur_us least = DUR(77u);

	TEST_CHECK(!kpnp_rttmin_least(&m, &least));
	TEST_CHECK(least.v == 77u); /* untouched */
}

static void one_sample_is_the_least(void)
{
	kpnp_rttmin m = fresh();

	kpnp_rttmin_add(&m, DUR(40000u), AT(5000000u));
	TEST_CHECK(least_of(&m) == 40000u);
}

static void lower_then_higher(void)
{
	kpnp_rttmin m = fresh();

	kpnp_rttmin_add(&m, DUR(90000u), AT(0u));
	kpnp_rttmin_add(&m, DUR(30000u), AT(100000u));
	TEST_CHECK(least_of(&m) == 30000u);
	kpnp_rttmin_add(&m, DUR(60000u), AT(200000u));
	TEST_CHECK(least_of(&m) == 30000u);
	kpnp_rttmin_add(&m, DUR(30000u), AT(300000u)); /* an equal one */
	TEST_CHECK(least_of(&m) == 30000u);
}

/* One sample of 1 ms, then one every 100 ms at 100 ms: the 1 ms sample counts for at least one window (2 s) and less
   than two (4 s) after it was taken. */
static void a_low_sample_is_forgotten(void)
{
	kpnp_rttmin m = fresh();
	uint64_t t;

	kpnp_rttmin_add(&m, DUR(1000u), AT(0u));
	for (t = 100000u; t <= 1900000u; t += 100000u) {
		kpnp_rttmin_add(&m, DUR(100000u), AT(t));
	}
	TEST_CHECK(least_of(&m) == 1000u); /* at 1.9 s */
	for (t = 2000000u; t < 4000000u; t += 100000u) {
		kpnp_rttmin_add(&m, DUR(100000u), AT(t));
	}
	TEST_CHECK(least_of(&m) == 1000u); /* at 3.9 s: in the window before the current one */
	kpnp_rttmin_add(&m, DUR(100000u), AT(4000000u));
	TEST_CHECK(least_of(&m) == 100000u); /* at 4 s: gone */
}

/* A sample and the next 3.9 s later: a gap of under two windows rotates once, so the first sample's window becomes
   the one before the current and the first still counts; a sample at 4 s, two windows after the first, drops it. */
static void a_sample_before_a_long_gap_is_gone(void)
{
	kpnp_rttmin m = fresh();
	uint64_t t0 = 7000000u;

	kpnp_rttmin_add(&m, DUR(1000u), AT(t0));
	kpnp_rttmin_add(&m, DUR(100000u), AT(t0 + 3900000u));
	TEST_CHECK(least_of(&m) == 1000u); /* the window of t0 is the one before the current: it still counts */
	kpnp_rttmin_add(&m, DUR(100000u), AT(t0 + 4000000u));
	TEST_CHECK(least_of(&m) == 100000u);
}

/* A sample late in its window, at 1.9 s, with samples every 100 ms: it still counts at 3.9 s, in the window before the
   current one, and goes at 4 s, when the window after its own ends; so it counts for a little over one window. */
static void a_late_sample_counts_a_window_on(void)
{
	kpnp_rttmin m = fresh();
	uint64_t t;

	kpnp_rttmin_add(&m, DUR(100000u), AT(0u));
	kpnp_rttmin_add(&m, DUR(1000u), AT(1900000u));
	for (t = 2000000u; t < 4000000u; t += 100000u) {
		kpnp_rttmin_add(&m, DUR(100000u), AT(t));
	}
	TEST_CHECK(least_of(&m) == 1000u); /* at 3.9 s */
	kpnp_rttmin_add(&m, DUR(100000u), AT(4000000u));
	TEST_CHECK(least_of(&m) == 100000u); /* at 4 s: gone */
}

/* A clock that goes back: a sample before the current window's start joins the current window, and the windows end
   at their times as before. */
static void a_sample_before_the_window_joins_it(void)
{
	kpnp_rttmin m = fresh();

	kpnp_rttmin_add(&m, DUR(50000u), AT(5000000u));
	kpnp_rttmin_add(&m, DUR(20000u), AT(4000000u)); /* before the window's start */
	TEST_CHECK(least_of(&m) == 20000u);
	kpnp_rttmin_add(&m, DUR(90000u), AT(6900000u)); /* the same window */
	TEST_CHECK(least_of(&m) == 20000u);
	kpnp_rttmin_add(&m, DUR(90000u), AT(7000000u)); /* rotates: 20000 is the window before */
	TEST_CHECK(least_of(&m) == 20000u);
	kpnp_rttmin_add(&m, DUR(90000u), AT(9000000u)); /* rotates again: 20000 is gone */
	TEST_CHECK(least_of(&m) == 90000u);
}

static void a_gap_of_two_windows_forgets_both(void)
{
	kpnp_rttmin m = fresh();

	kpnp_rttmin_add(&m, DUR(1000u), AT(0u));
	kpnp_rttmin_add(&m, DUR(2000u), AT(WINDOW)); /* rotates: 1000 is the window before */
	TEST_CHECK(least_of(&m) == 1000u);
	/* under two windows from the window's start: rotates */
	kpnp_rttmin_add(&m, DUR(90000u), AT(WINDOW + 2u * WINDOW - 1u));
	TEST_CHECK(least_of(&m) == 2000u);
	kpnp_rttmin_add(&m, DUR(80000u), AT(WINDOW + 2u * WINDOW - 1u + 2u * WINDOW)); /* two windows on: both dropped */
	TEST_CHECK(least_of(&m) == 80000u);
	/* the windows start again at the sample's time */
	kpnp_rttmin_add(&m, DUR(70000u), AT(WINDOW + 2u * WINDOW - 1u + 2u * WINDOW + WINDOW - 1u));
	TEST_CHECK(least_of(&m) == 70000u);
	kpnp_rttmin_add(&m, DUR(95000u), AT(WINDOW + 2u * WINDOW - 1u + 2u * WINDOW + WINDOW));
	TEST_CHECK(least_of(&m) == 70000u); /* the window that held 70000 is the one before */
}

/* A window whose end would pass the end of time never ends: a sample near the end of time neither wraps a window's
   end nor forgets a sample early. */
static void now_near_the_end_of_time(void)
{
	kpnp_rttmin m = fresh();

	kpnp_rttmin_add(&m, DUR(5000u), AT(UINT64_MAX - 10u));
	kpnp_rttmin_add(&m, DUR(9000u), AT(UINT64_MAX));
	TEST_CHECK(least_of(&m) == 5000u);
	kpnp_rttmin_add(&m, DUR(3000u), AT(UINT64_MAX));
	TEST_CHECK(least_of(&m) == 3000u);

	m = fresh();
	kpnp_rttmin_add(&m, DUR(5000u), AT(UINT64_MAX - WINDOW)); /* the window's end is exactly the end of time */
	kpnp_rttmin_add(&m, DUR(9000u), AT(UINT64_MAX));
	TEST_CHECK(least_of(&m) == 5000u);
	kpnp_rttmin_add(&m, DUR(7000u), AT(UINT64_MAX));
	TEST_CHECK(least_of(&m) == 5000u);

	m = fresh();
	kpnp_rttmin_add(&m, DUR(5000u), AT(UINT64_MAX - 1u)); /* the sum passes the end of time: no window ends */
	kpnp_rttmin_add(&m, DUR(6000u), AT(UINT64_MAX));
	TEST_CHECK(least_of(&m) == 5000u);

	m = fresh();
	kpnp_rttmin_add(&m, DUR(5000u), AT(0u)); /* a jump of the clock to the end of time forgets both windows */
	kpnp_rttmin_add(&m, DUR(8000u), AT(UINT64_MAX));
	TEST_CHECK(least_of(&m) == 8000u);
}

TEST_LIST = {
	{"empty_has_no_least", empty_has_no_least},
	{"one_sample_is_the_least", one_sample_is_the_least},
	{"lower_then_higher", lower_then_higher},
	{"a_low_sample_is_forgotten", a_low_sample_is_forgotten},
	{"a_sample_before_a_long_gap_is_gone", a_sample_before_a_long_gap_is_gone},
	{"a_late_sample_counts_a_window_on", a_late_sample_counts_a_window_on},
	{"a_sample_before_the_window_joins_it", a_sample_before_the_window_joins_it},
	{"a_gap_of_two_windows_forgets_both", a_gap_of_two_windows_forgets_both},
	{"now_near_the_end_of_time", now_near_the_end_of_time},
	{NULL, NULL}
};
