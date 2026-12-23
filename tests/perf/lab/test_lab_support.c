/* SPDX-License-Identifier: GPL-2.0-or-later */
/* lab.support: the lab's shared helpers. The JSON writer (escaping, nesting, commas, and the three ways it fails),
   the series and its summary (nearest rank, empty, one value, a sum that saturates, values dropped when full),
   the counting allocator (calls, releases, live and peak bytes, the mark) and the clock (monotonic, a grain above
   zero, a thread time that does not run backwards). */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "acutest.h"
#include "lab_alloc.h"
#include "lab_clock.h"
#include "lab_json.h"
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
	lab_summary s = {3u, 60u, 10u, 20u, 30u, 30u, 30u};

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

TEST_LIST = {
	{ "json_nesting_and_commas", json_nesting_and_commas },
	{ "json_escapes_quotes_backslashes_and_controls", json_escapes_quotes_backslashes_and_controls },
	{ "json_summary_has_its_seven_members", json_summary_has_its_seven_members },
	{ "json_failures_are_reported_by_finish", json_failures_are_reported_by_finish },
	{ "json_depth_up_to_the_limit_is_fine", json_depth_up_to_the_limit_is_fine },
	{ "series_nearest_rank", series_nearest_rank },
	{ "series_of_a_hundred_has_rank_values", series_of_a_hundred_has_rank_values },
	{ "series_empty_and_single", series_empty_and_single },
	{ "series_sum_saturates", series_sum_saturates },
	{ "series_never_grows_and_counts_what_it_drops", series_never_grows_and_counts_what_it_drops },
	{ "series_without_room_drops_everything", series_without_room_drops_everything },
	{ "alloc_counts_live_and_peak_bytes", alloc_counts_live_and_peak_bytes },
	{ "alloc_mark_restarts_the_count_of_calls", alloc_mark_restarts_the_count_of_calls },
	{ "alloc_failure_is_counted_and_holds_nothing", alloc_failure_is_counted_and_holds_nothing },
	{ "clock_is_monotonic_and_has_a_grain", clock_is_monotonic_and_has_a_grain },
	{ "thread_time_does_not_run_backwards", thread_time_does_not_run_backwards },
	{ "load_refuses_what_it_cannot_measure", load_refuses_what_it_cannot_measure },
	{ NULL, NULL }
};
