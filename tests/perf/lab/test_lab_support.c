/* SPDX-License-Identifier: GPL-2.0-or-later */
/* lab.support: the lab's shared helpers. The JSON writer (escaping, nesting, commas, and the three ways it fails),
   the series and its summary (nearest rank, empty, one value, a sum that saturates, values dropped when full),
   the counting allocator (calls, releases, live and peak bytes, the mark) and the clock (monotonic, a grain above
   zero, a thread time that does not run backwards); and what the writers of a results file share (the file's
   opening, the interruption rule, the median across repeats tick by tick, the parsing of a number). */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "acutest.h"
#include "lab_alloc.h"
#include "lab_clock.h"
#include "lab_json.h"
#include "lab_run.h"
#include "lab_stats.h"

#define TMP_NAME "lab_support.tmp"
#define TEXT_MAX 1024u

/* ---- the JSON writer ---- */

/* Runs fill on a writer over a scratch file and returns what it wrote as text; finish gets the writer's verdict. */
static bool written(void (*fill)(lab_json *j), char *text, size_t cap)
{
	FILE *f = fopen(TMP_NAME, "wb+");
	lab_json j;
	size_t n;
	bool ok;

	TEST_ASSERT(f != NULL);
	if (f == NULL) {
		return false;
	}
	lab_json_begin(&j, f);
	fill(&j);
	ok = lab_json_finish(&j);
	ok = ok && fseek(f, 0, SEEK_SET) == 0;
	n = ok ? fread(text, 1u, cap - 1u, f) : 0u; /* NOLINT(clang-analyzer-unix.Errno): a short read shows in the text */
	text[n] = '\0';
	(void)fclose(f);
	(void)remove(TMP_NAME);
	return ok;
}

static void fill_nested(lab_json *j)
{
	lab_json_object(j, NULL);
	lab_json_u64(j, "n", UINT64_MAX);
	lab_json_bool(j, "yes", true);
	lab_json_bool(j, "no", false);
	lab_json_array(j, "list");
	lab_json_u64(j, NULL, 1u);
	lab_json_str(j, NULL, "two");
	lab_json_object(j, NULL);
	lab_json_end(j);
	lab_json_array(j, NULL);
	lab_json_end(j);
	lab_json_end(j);
	lab_json_object(j, "empty");
	lab_json_end(j);
	lab_json_end(j);
}

static void json_nesting_and_commas(void)
{
	char text[TEXT_MAX];

	TEST_CHECK(written(fill_nested, text, sizeof text));
	TEST_CHECK(strcmp(text, "{\"n\":18446744073709551615,\"yes\":true,\"no\":false,\"list\":[1,\"two\",{},[]],"
		"\"empty\":{}}\n") == 0);
}

static void fill_escapes(lab_json *j)
{
	static const char raw[] = "a\"b\\c\n\t\x01\x1f" "z\xc3\xa9";

	lab_json_array(j, NULL);
	lab_json_str(j, NULL, raw);
	lab_json_str(j, NULL, NULL);
	lab_json_end(j);
}

static void json_escapes_quotes_backslashes_and_controls(void)
{
	char text[TEXT_MAX];

	TEST_CHECK(written(fill_escapes, text, sizeof text));
	TEST_CHECK(strcmp(text, "[\"a\\\"b\\\\c\\u000a\\u0009\\u0001\\u001fz\xc3\xa9\",\"\"]\n") == 0);
}

static void fill_summary(lab_json *j)
{
	lab_summary s = {3u, 60u, 10u, 20u, 30u, 30u, 30u, 0u, 0u};

	lab_json_object(j, NULL);
	lab_json_summary(j, "time", &s);
	lab_json_end(j);
}

static void json_summary_has_its_seven_members(void)
{
	char text[TEXT_MAX];

	TEST_CHECK(written(fill_summary, text, sizeof text));
	TEST_CHECK(strcmp(text, "{\"time\":{\"n\":3,\"sum\":60,\"min\":10,\"median\":20,\"p90\":30,\"p99\":30,"
		"\"max\":30}}\n") == 0);
}

static void fill_summary_dropped(lab_json *j)
{
	lab_summary s = {1u, 5u, 5u, 5u, 5u, 5u, 5u, 2u, 4u};

	lab_json_object(j, NULL);
	lab_json_summary(j, "t", &s);
	lab_json_end(j);
}

static void json_summary_says_what_it_dropped_and_its_stride(void)
{
	char text[TEXT_MAX];

	TEST_CHECK(written(fill_summary_dropped, text, sizeof text));
	TEST_CHECK(strcmp(text, "{\"t\":{\"n\":1,\"sum\":5,\"min\":5,\"median\":5,\"p90\":5,\"p99\":5,\"max\":5,"
		"\"dropped\":2,\"stride\":4}}\n") == 0);
}

static void fill_key_in_array(lab_json *j)
{
	lab_json_array(j, NULL);
	lab_json_u64(j, "k", 1u);
	lab_json_end(j);
}

static void fill_no_key_in_object(lab_json *j)
{
	lab_json_object(j, NULL);
	lab_json_u64(j, NULL, 1u);
	lab_json_end(j);
}

static void fill_too_deep(lab_json *j)
{
	uint32_t i;

	for (i = 0u; i <= LAB_JSON_DEPTH; i++) {
		lab_json_array(j, NULL);
	}
	for (i = 0u; i <= LAB_JSON_DEPTH; i++) {
		lab_json_end(j);
	}
}

static void fill_unended(lab_json *j)
{
	lab_json_object(j, NULL);
	lab_json_object(j, "open");
}

static void fill_empty(lab_json *j)
{
	(void)j;
}

static void fill_two_tops(lab_json *j)
{
	lab_json_object(j, NULL);
	lab_json_end(j);
	lab_json_object(j, NULL);
	lab_json_end(j);
}

static void fill_extra_end(lab_json *j)
{
	lab_json_object(j, NULL);
	lab_json_end(j);
	lab_json_end(j);
}

static void json_failures_are_reported_by_finish(void)
{
	char text[TEXT_MAX];

	TEST_CHECK(!written(fill_key_in_array, text, sizeof text));
	TEST_CHECK(!written(fill_no_key_in_object, text, sizeof text));
	TEST_CHECK(!written(fill_too_deep, text, sizeof text));
	TEST_CHECK(!written(fill_unended, text, sizeof text));
	TEST_CHECK(!written(fill_empty, text, sizeof text));
	TEST_CHECK(!written(fill_two_tops, text, sizeof text));
	TEST_CHECK(!written(fill_extra_end, text, sizeof text));
}

static void fill_at_the_depth_limit(lab_json *j)
{
	uint32_t i;

	for (i = 0u; i + 1u < LAB_JSON_DEPTH; i++) {
		lab_json_array(j, NULL);
	}
	for (i = 0u; i + 1u < LAB_JSON_DEPTH; i++) {
		lab_json_end(j);
	}
}

static void json_depth_up_to_the_limit_is_fine(void)
{
	char text[TEXT_MAX];

	TEST_CHECK(written(fill_at_the_depth_limit, text, sizeof text));
}

/* ---- the series ---- */

static void fill_series(lab_series *s, const uint64_t *v, size_t n)
{
	size_t i;

	for (i = 0u; i < n; i++) {
		lab_series_add(s, v[i]);
	}
}

static void series_nearest_rank(void)
{
	static const uint64_t V[10] = {9u, 1u, 8u, 2u, 7u, 3u, 6u, 4u, 5u, 10u};
	lab_series s;
	lab_summary out;

	memset(&s, 0, sizeof s);
	TEST_ASSERT(lab_series_reserve(&s, 10u));
	fill_series(&s, V, 10u);
	lab_series_summary(&s, &out);
	TEST_CHECK(out.n == 10u && out.sum == 55u && out.min == 1u && out.max == 10u);
	TEST_CHECK(out.median == 5u); /* rank ceil(0.50 * 10) = 5 */
	TEST_CHECK(out.p90 == 9u);    /* rank 9 */
	TEST_CHECK(out.p99 == 10u);   /* rank ceil(9.9) = 10 */
	lab_series_free(&s);
}

static void series_of_a_hundred_has_rank_values(void)
{
	lab_series s;
	lab_summary out;
	uint64_t i;

	memset(&s, 0, sizeof s);
	TEST_ASSERT(lab_series_reserve(&s, 100u));
	for (i = 100u; i >= 1u; i--) {
		lab_series_add(&s, i);
	}
	lab_series_summary(&s, &out);
	TEST_CHECK(out.median == 50u && out.p90 == 90u && out.p99 == 99u && out.max == 100u);
	lab_series_free(&s);
}

static void series_empty_and_single(void)
{
	lab_series s;
	lab_summary out;

	memset(&s, 0, sizeof s);
	TEST_ASSERT(lab_series_reserve(&s, 4u));
	lab_series_summary(&s, &out);
	TEST_CHECK(out.n == 0u && out.sum == 0u && out.min == 0u && out.median == 0u && out.p90 == 0u &&
		out.p99 == 0u && out.max == 0u);
	lab_series_add(&s, 7u);
	lab_series_summary(&s, &out);
	TEST_CHECK(out.n == 1u && out.sum == 7u && out.min == 7u && out.median == 7u && out.p90 == 7u &&
		out.p99 == 7u && out.max == 7u);
	lab_series_free(&s);
	TEST_CHECK(s.v == NULL && s.n == 0u && s.cap == 0u);
}

static void series_sum_saturates(void)
{
	lab_series s;
	lab_summary out;

	memset(&s, 0, sizeof s);
	TEST_ASSERT(lab_series_reserve(&s, 3u));
	lab_series_add(&s, UINT64_MAX - 1u);
	lab_series_add(&s, 5u);
	lab_series_add(&s, 9u);
	lab_series_summary(&s, &out);
	TEST_CHECK(out.sum == UINT64_MAX && out.max == UINT64_MAX - 1u && out.min == 5u);
	lab_series_free(&s);
}

static void series_never_grows_and_counts_what_it_drops(void)
{
	lab_series s;
	lab_summary out;
	uint64_t *before;

	memset(&s, 0, sizeof s);
	TEST_ASSERT(lab_series_reserve(&s, 2u));
	before = s.v;
	lab_series_add(&s, 3u);
	lab_series_add(&s, 1u);
	lab_series_add(&s, 2u);
	lab_series_add(&s, 9u);
	TEST_CHECK(s.v == before && s.n == 2u && s.cap == 2u && s.dropped == 2u);
	lab_series_summary(&s, &out);
	TEST_CHECK(out.n == 2u && out.sum == 4u);
	TEST_CHECK(!lab_series_reserve(&s, 8u)); /* reserved once */
	lab_series_free(&s);
}

static void series_with_a_stride_keeps_every_kth_value(void)
{
	lab_series s;
	lab_summary out;
	uint64_t i;

	memset(&s, 0, sizeof s);
	TEST_ASSERT(lab_series_reserve_for(&s, 4u, 10u)); /* 10 expected in 4 places: every third, from the first */
	TEST_CHECK(s.stride == 3u);
	for (i = 1u; i <= 10u; i++) {
		lab_series_add(&s, i);
	}
	TEST_CHECK(s.n == 4u && s.dropped == 0u && s.v[0] == 1u && s.v[1] == 4u && s.v[2] == 7u && s.v[3] == 10u);
	lab_series_add(&s, 11u);
	lab_series_add(&s, 12u);
	lab_series_add(&s, 13u); /* on the stride, and the series is full */
	lab_series_summary(&s, &out);
	TEST_CHECK(out.n == 4u && out.dropped == 1u && out.stride == 3u && out.sum == 22u);
	lab_series_free(&s);
	memset(&s, 0, sizeof s);
	TEST_ASSERT(lab_series_reserve_for(&s, 8u, 8u)); /* the estimate fits: every value */
	lab_series_add(&s, 1u);
	lab_series_add(&s, 2u);
	lab_series_summary(&s, &out);
	TEST_CHECK(out.n == 2u && out.stride == 0u && out.dropped == 0u);
	lab_series_free(&s);
}

static void series_without_room_drops_everything(void)
{
	lab_series s;

	memset(&s, 0, sizeof s);
	TEST_CHECK(lab_series_reserve(&s, 0u));
	lab_series_add(&s, 1u);
	TEST_CHECK(s.n == 0u && s.dropped == 1u);
	TEST_CHECK(!lab_series_reserve(&s, SIZE_MAX / 2u)); /* more than can be allocated: refused, not aborted */
	lab_series_free(&s);
}

/* ---- the allocator ---- */

static void alloc_counts_live_and_peak_bytes(void)
{
	lab_alloc a;
	void *p;
	void *q;

	lab_alloc_init(&a);
	p = a.port.allocate(a.port.ctx, 100u, 16u);
	q = a.port.allocate(a.port.ctx, 50u, 1u);
	TEST_ASSERT(p != NULL && q != NULL);
	TEST_CHECK((uintptr_t)p % 16u == 0u);
	TEST_CHECK(a.calls == 2u && a.releases == 0u && a.live_bytes == 150u && a.peak_bytes == 150u);
	a.port.release(a.port.ctx, p, 100u);
	TEST_CHECK(a.releases == 1u && a.live_bytes == 50u && a.peak_bytes == 150u);
	a.port.release(a.port.ctx, q, 50u);
	TEST_CHECK(a.live_bytes == 0u && a.peak_bytes == 150u && a.failed == 0u);
}

static void alloc_mark_restarts_the_count_of_calls(void)
{
	lab_alloc a;
	void *p;

	lab_alloc_init(&a);
	p = a.port.allocate(a.port.ctx, 8u, 8u);
	TEST_ASSERT(p != NULL);
	TEST_CHECK(lab_alloc_since_mark(&a) == 1u);
	lab_alloc_mark(&a);
	TEST_CHECK(lab_alloc_since_mark(&a) == 0u);
	a.port.release(a.port.ctx, p, 8u);
	TEST_CHECK(lab_alloc_since_mark(&a) == 0u); /* a release is not an allocation */
	p = a.port.allocate(a.port.ctx, 8u, 8u);
	TEST_CHECK(lab_alloc_since_mark(&a) == 1u && a.calls == 2u);
	a.port.release(a.port.ctx, p, 8u);
}

static void alloc_failure_is_counted_and_holds_nothing(void)
{
	lab_alloc a;

	lab_alloc_init(&a);
	TEST_CHECK(a.port.allocate(a.port.ctx, KPNP_ALLOC_MAX + 1u, 1u) == NULL); /* above what the port allows */
	TEST_CHECK(a.calls == 1u && a.failed == 1u && a.live_bytes == 0u && a.peak_bytes == 0u);
}

/* ---- the clock ---- */

static void clock_is_monotonic_and_has_a_grain(void)
{
	uint64_t t0 = lab_wall_ns();
	uint64_t t1;
	uint64_t grain = lab_clock_grain_ns();
	uint32_t i;

	TEST_CHECK(grain > 0u);
	for (i = 0u; i < 1000u; i++) {
		t1 = lab_wall_ns();
		TEST_CHECK(t1 >= t0);
		t0 = t1;
	}
	TEST_CHECK(grain < UINT64_C(1000000000));
}

static void thread_time_does_not_run_backwards(void)
{
	uint64_t t0 = lab_thread_ns();
	uint64_t t1;
	volatile uint32_t spin = 0u;
	uint32_t i;

	for (i = 0u; i < 100000u; i++) {
		spin += i;
	}
	(void)spin;
	t1 = lab_thread_ns();
	TEST_CHECK(t1 >= t0);
	TEST_CHECK(t1 > 0u);
}

static void load_refuses_what_it_cannot_measure(void)
{
	uint32_t a = 77u;
	uint32_t b = 77u;
	uint32_t c = 77u;

	TEST_CHECK(!lab_cpu_load(0u, 0u, 0u, &a, &b, &c));         /* no time to measure over */
	TEST_CHECK(!lab_cpu_load(100000u, 0u, 10u, &a, &b, &c));   /* no such processor */
	TEST_CHECK(a == 77u && b == 77u && c == 77u);
	if (lab_cpu_load(0u, 0u, 20u, &a, &b, &c)) {
		TEST_CHECK(a <= 100u && b <= 100u && c <= 100u);
	}
}

/* ---- what the writers of a results file share ---- */

static void fill_file_begin(lab_json *j)
{
	lab_run_info r = {100u, 77u, UINT32_MAX, 5u, 1u, 0u, false};

	lab_json_file_begin(j, j->f, &r);
	lab_json_end(j);
}

static void run_file_opens_with_its_schema_and_run(void)
{
	char text[TEXT_MAX];
	char want[TEXT_MAX];

	(void)snprintf(want, sizeof want, "{\"schema\":\"kpnp-lab/1\",\"run\":{\"side\":\"lib\",\"pointer_bits\":%u,"
		"\"clock_resolution_ns\":100,\"clock_overhead_ns\":77,\"repeats\":5,\"warmup\":1}}\n",
		(unsigned)(sizeof(void *) * 8u));
	TEST_CHECK(written(fill_file_begin, text, sizeof text));
	TEST_CHECK(strcmp(text, want) == 0);
	TEST_MSG("wrote %s", text);
}

static void fill_file_begin_phase(lab_json *j)
{
	lab_run_info r = {100u, 77u, UINT32_MAX, 5u, 1u, 671u, true};

	lab_json_file_begin(j, j->f, &r);
	lab_json_end(j);
}

/* The phase pair (both clocks) is its own member, after the wall pair's clock_overhead_ns. */
static void run_file_names_the_phase_overhead_beside_the_wall_one(void)
{
	char text[TEXT_MAX];
	char want[TEXT_MAX];

	(void)snprintf(want, sizeof want, "{\"schema\":\"kpnp-lab/1\",\"run\":{\"side\":\"lib\",\"pointer_bits\":%u,"
		"\"clock_resolution_ns\":100,\"clock_overhead_ns\":77,\"phase_overhead_ns\":671,\"repeats\":5,"
		"\"warmup\":1}}\n", (unsigned)(sizeof(void *) * 8u));
	TEST_CHECK(written(fill_file_begin_phase, text, sizeof text));
	TEST_CHECK(strcmp(text, want) == 0);
	TEST_MSG("wrote %s", text);
}

/* Both pairs are measured, and neither is zero or absurd (their order is not checked: they are timed apart, on a
   machine that may be busy). */
static void run_both_overheads_are_measured(void)
{
	uint64_t wall;
	uint64_t phase;

	(void)lab_thread_ns();
	wall = lab_wall_overhead_ns();
	phase = lab_phase_overhead_ns();
	TEST_CHECK(wall < 1000000u && phase < 1000000u);
	TEST_CHECK(wall != 0u && phase != 0u);
	TEST_MSG("wall pair %llu ns, phase pair %llu ns", (unsigned long long)wall, (unsigned long long)phase);
}

static void run_interruption_rule(void)
{
	TEST_CHECK(lab_interrupted(200000u, 100000u));
	TEST_CHECK(!lab_interrupted(110000u, 100000u));   /* 10 us lost: below 50 us */
	TEST_CHECK(!lab_interrupted(1000000u, 950000u));  /* 50 us lost, but within 10 % */
	TEST_CHECK(!lab_interrupted(1000u, 2000u));
}

/* Repeat r's ticks into p, as lab_phase_end would add them. */
static void phase_of(lab_phase *p, const uint64_t *wall, const uint64_t *flag, size_t n)
{
	size_t i;

	lab_phase_clear(p);
	for (i = 0u; i < n; i++) {
		lab_series_add(&p->wall, wall[i]);
		lab_series_add(&p->flag, flag[i]);
		p->interrupted += flag[i];
	}
	p->calls = n;
}

static void run_repeats_take_the_median_tick_by_tick(void)
{
	static const uint64_t wall[3][3] = {{10u, 100u, 30u}, {20u, 50u, 40u}, {30u, 60u, 50u}};
	static const uint64_t flag[3][3] = {{0u, 1u, 0u}, {1u, 0u, 0u}, {0u, 0u, 0u}};
	static const uint64_t none[3] = {0u, 0u, 0u};
	lab_phase p;
	lab_repeats a;
	lab_repeats b;
	lab_summary s;
	size_t k;

	memset(&p, 0, sizeof p);
	TEST_ASSERT(lab_phase_reserve(&p, 3u));
	TEST_ASSERT(lab_repeats_reserve(&a, 3u, 3u) && lab_repeats_reserve(&b, 3u, 3u));
	for (k = 0u; k < 3u; k++) {
		phase_of(&p, wall[k], k == 0u ? flag[0] : none, 3u);
		TEST_CHECK(lab_repeats_take(&a, &p));
		phase_of(&p, wall[k], flag[k], 3u);
		TEST_CHECK(lab_repeats_take(&b, &p));
	}
	TEST_CHECK(!lab_repeats_take(&a, &p)); /* every repeat taken */
	TEST_CHECK(lab_repeats_summary(&a, &s));
	/* tick 0: 20 of 10, 20, 30; tick 1: 50 of 50 and 60 (100 interrupted); tick 2: 40 of 30, 40, 50 */
	TEST_CHECK(s.n == 3u && s.min == 20u && s.median == 40u && s.max == 50u);
	TEST_CHECK(a.median[0] == 30u && a.median[1] == 40u && a.p99[2] == 60u);
	TEST_CHECK(lab_repeats_interrupted(&a, NULL) == 0u); /* 1, 0, 0 */
	TEST_CHECK(lab_repeats_interrupted(&a, &b) == 1u);   /* 1 (tick 1 in both counts once), 1, 0 */
	lab_repeats_free(&a);
	lab_repeats_free(&b);
	lab_phase_free(&p);
	TEST_CHECK(!lab_repeats_reserve(&a, 0u, 3u) && !lab_repeats_reserve(&a, LAB_REPEATS_MAX + 1u, 3u));
}

static void run_parse_takes_decimal_numbers_only(void)
{
	uint32_t v = 0u;

	TEST_CHECK(lab_parse_u32("12", 12u, &v) && v == 12u);
	TEST_CHECK(!lab_parse_u32("13", 12u, &v));
	TEST_CHECK(!lab_parse_u32("", 12u, &v));
	TEST_CHECK(!lab_parse_u32("-1", 12u, &v));
	TEST_CHECK(!lab_parse_u32("1x", 12u, &v));
	TEST_CHECK(!lab_parse_u32(NULL, 12u, &v));
}

TEST_LIST = {
	{ "json_nesting_and_commas", json_nesting_and_commas },
	{ "json_escapes_quotes_backslashes_and_controls", json_escapes_quotes_backslashes_and_controls },
	{ "json_summary_has_its_seven_members", json_summary_has_its_seven_members },
	{ "json_summary_says_what_it_dropped_and_its_stride", json_summary_says_what_it_dropped_and_its_stride },
	{ "json_failures_are_reported_by_finish", json_failures_are_reported_by_finish },
	{ "json_depth_up_to_the_limit_is_fine", json_depth_up_to_the_limit_is_fine },
	{ "series_nearest_rank", series_nearest_rank },
	{ "series_of_a_hundred_has_rank_values", series_of_a_hundred_has_rank_values },
	{ "series_empty_and_single", series_empty_and_single },
	{ "series_sum_saturates", series_sum_saturates },
	{ "series_never_grows_and_counts_what_it_drops", series_never_grows_and_counts_what_it_drops },
	{ "series_with_a_stride_keeps_every_kth_value", series_with_a_stride_keeps_every_kth_value },
	{ "series_without_room_drops_everything", series_without_room_drops_everything },
	{ "alloc_counts_live_and_peak_bytes", alloc_counts_live_and_peak_bytes },
	{ "alloc_mark_restarts_the_count_of_calls", alloc_mark_restarts_the_count_of_calls },
	{ "alloc_failure_is_counted_and_holds_nothing", alloc_failure_is_counted_and_holds_nothing },
	{ "clock_is_monotonic_and_has_a_grain", clock_is_monotonic_and_has_a_grain },
	{ "thread_time_does_not_run_backwards", thread_time_does_not_run_backwards },
	{ "load_refuses_what_it_cannot_measure", load_refuses_what_it_cannot_measure },
	{ "run_file_opens_with_its_schema_and_run", run_file_opens_with_its_schema_and_run },
	{ "run_file_names_the_phase_overhead_beside_the_wall_one", run_file_names_the_phase_overhead_beside_the_wall_one },
	{ "run_both_overheads_are_measured", run_both_overheads_are_measured },
	{ "run_interruption_rule", run_interruption_rule },
	{ "run_repeats_take_the_median_tick_by_tick", run_repeats_take_the_median_tick_by_tick },
	{ "run_parse_takes_decimal_numbers_only", run_parse_takes_decimal_numbers_only },
	{ NULL, NULL }
};
