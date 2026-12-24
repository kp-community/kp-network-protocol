/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The file's opening, timed phases and their repeats, and option parsing (lab_run.h). */

#include "lab_run.h"

#include <stdlib.h>
#include <string.h>

#include "lab_clock.h"

#define OVERHEAD_PAIRS 100000u
#define INTERRUPT_MIN_NS UINT64_C(50000)

void lab_json_file_begin(lab_json *j, FILE *f, const lab_run_info *r)
{
	lab_json_begin(j, f);
	lab_json_object(j, NULL);
	lab_json_str(j, "schema", "kpnp-lab/1");
	lab_json_object(j, "run");
	lab_json_str(j, "side", "lib");
	lab_json_u64(j, "pointer_bits", (uint64_t)sizeof(void *) * 8u);
	if (r->pin_cpu != UINT32_MAX) {
		lab_json_u64(j, "pinned_cpu", r->pin_cpu);
		lab_json_str(j, "priority", "high");
	}
	lab_json_u64(j, "clock_resolution_ns", r->grain_ns);
	lab_json_u64(j, "clock_overhead_ns", r->overhead_ns);
	if (r->has_phase) {
		lab_json_u64(j, "phase_overhead_ns", r->phase_overhead_ns);
	}
	lab_json_u64(j, "repeats", r->repeats);
	lab_json_u64(j, "warmup", r->warmup);
	lab_json_end(j);
}

bool lab_interrupted(uint64_t wall_ns, uint64_t thread_ns)
{
	return wall_ns > thread_ns + thread_ns / 10u && wall_ns - thread_ns > INTERRUPT_MIN_NS;
}

bool lab_phase_reserve(lab_phase *p, size_t ticks)
{
	return lab_series_reserve(&p->wall, ticks) && lab_series_reserve(&p->flag, ticks);
}

void lab_phase_clear(lab_phase *p)
{
	lab_series_clear(&p->wall);
	lab_series_clear(&p->flag);
	p->calls = 0u;
	p->interrupted = 0u;
}

void lab_phase_free(lab_phase *p)
{
	lab_series_free(&p->wall);
	lab_series_free(&p->flag);
	memset(p, 0, sizeof *p);
}

void lab_phase_begin(lab_phase *p)
{
	p->wall0 = lab_wall_ns();
	p->thread0 = lab_thread_ns();
}

void lab_phase_end(lab_phase *p, uint64_t calls)
{
	uint64_t wall = lab_wall_ns() - p->wall0;
	uint64_t thread = lab_thread_ns() - p->thread0;
	bool interrupted = lab_interrupted(wall, thread);

	lab_series_add(&p->wall, wall);
	lab_series_add(&p->flag, interrupted ? 1u : 0u);
	p->calls += calls;
	p->interrupted += interrupted ? 1u : 0u;
}

uint64_t lab_phase_overhead_ns(void)
{
	lab_phase p;
	uint64_t total;
	uint32_t i;

	memset(&p, 0, sizeof p);
	(void)lab_phase_reserve(&p, OVERHEAD_PAIRS); /* without room the pair still runs, and counts what it drops */
	total = lab_wall_ns();
	for (i = 0u; i < OVERHEAD_PAIRS; i++) {
		lab_phase_begin(&p);
		lab_phase_end(&p, 1u);
	}
	total = lab_wall_ns() - total;
	lab_phase_free(&p);
	return total / OVERHEAD_PAIRS;
}

uint64_t lab_wall_overhead_ns(void)
{
	volatile uint64_t sink = 0u; /* the difference is kept, so that the pair is not removed */
	uint64_t total;
	uint32_t i;

	total = lab_wall_ns();
	for (i = 0u; i < OVERHEAD_PAIRS; i++) {
		uint64_t begun = lab_wall_ns();

		sink = lab_wall_ns() - begun;
	}
	total = lab_wall_ns() - total;
	(void)sink;
	return total / OVERHEAD_PAIRS;
}

bool lab_repeats_reserve(lab_repeats *r, uint32_t repeats, size_t ticks)
{
	memset(r, 0, sizeof *r);
	if (repeats == 0u || repeats > LAB_REPEATS_MAX || ticks == 0u || ticks > SIZE_MAX / sizeof *r->v / repeats) {
		return false;
	}
	r->v = malloc((size_t)repeats * ticks * sizeof *r->v);
	r->flag = malloc((size_t)repeats * ticks);
	if (r->v == NULL || r->flag == NULL) {
		lab_repeats_free(r);
		return false;
	}
	memset(r->v, 0, (size_t)repeats * ticks * sizeof *r->v);
	memset(r->flag, 0, (size_t)repeats * ticks);
	r->repeats = repeats;
	r->ticks = ticks;
	return true;
}

bool lab_repeats_take(lab_repeats *r, lab_phase *p)
{
	lab_summary s;
	size_t at;
	size_t i;

	if (r->v == NULL || r->taken >= r->repeats || p->wall.n != r->ticks || p->flag.n != r->ticks) {
		return false;
	}
	at = (size_t)r->taken * r->ticks;
	for (i = 0u; i < r->ticks; i++) {
		r->v[at + i] = p->wall.v[i];
		r->flag[at + i] = p->flag.v[i] != 0u ? 1u : 0u;
	}
	lab_series_summary(&p->wall, &s);
	r->median[r->taken] = s.median;
	r->p99[r->taken] = s.p99;
	r->interrupted[r->taken] = p->interrupted;
	r->calls = p->calls;
	r->taken++;
	return true;
}

static int compare_u64(const void *a, const void *b)
{
	uint64_t x = *(const uint64_t *)a;
	uint64_t y = *(const uint64_t *)b;

	return x < y ? -1 : (x > y ? 1 : 0);
}

/* The nearest-rank median of n values (sorted here), n at least 1. */
static uint64_t median_of(uint64_t *v, size_t n)
{
	qsort(v, n, sizeof *v, compare_u64);
	return v[(n + 1u) / 2u - 1u];
}

/* Tick i's median across the repeats taken, the interrupted ones left out unless all are. */
static uint64_t tick_median(const lab_repeats *r, size_t i)
{
	uint64_t v[LAB_REPEATS_MAX];
	size_t n = 0u;
	uint32_t k;

	for (k = 0u; k < r->taken; k++) {
		if (r->flag[(size_t)k * r->ticks + i] == 0u) {
			v[n++] = r->v[(size_t)k * r->ticks + i];
		}
	}
	for (k = 0u; n == 0u && k < r->taken; k++) {
		v[k] = r->v[(size_t)k * r->ticks + i];
	}
	return median_of(v, n != 0u ? n : r->taken);
}

bool lab_repeats_summary(const lab_repeats *r, lab_summary *out)
{
	lab_series s;
	size_t i;

	memset(&s, 0, sizeof s);
	memset(out, 0, sizeof *out);
	if (r->taken == 0u || !lab_series_reserve(&s, r->ticks)) {
		return false;
	}
	for (i = 0u; i < r->ticks; i++) {
		lab_series_add(&s, tick_median(r, i));
	}
	lab_series_summary(&s, out);
	lab_series_free(&s);
	return true;
}

uint64_t lab_repeats_interrupted(const lab_repeats *a, const lab_repeats *b)
{
	uint64_t per[LAB_REPEATS_MAX];
	uint32_t k;
	size_t i;

	if (a->taken == 0u) {
		return 0u;
	}
	for (k = 0u; k < a->taken; k++) {
		size_t at = (size_t)k * a->ticks;

		per[k] = 0u;
		for (i = 0u; i < a->ticks; i++) {
			bool other = b != NULL && k < b->taken && i < b->ticks && b->flag[(size_t)k * b->ticks + i] != 0u;

			per[k] += (a->flag[at + i] != 0u || other) ? 1u : 0u;
		}
	}
	return median_of(per, a->taken);
}

void lab_repeats_free(lab_repeats *r)
{
	free(r->v);
	free(r->flag);
	memset(r, 0, sizeof *r);
}

void lab_json_timed(lab_json *j, const char *name, const lab_repeats *r)
{
	lab_summary s;
	uint64_t lo = UINT64_MAX;
	uint64_t hi = 0u;
	uint32_t k;

	(void)lab_repeats_summary(r, &s);
	lab_json_object(j, name);
	lab_json_summary(j, "per_tick_ns", &s);
	lab_json_u64(j, "calls", r->calls);
	lab_json_array(j, "repeat_medians");
	for (k = 0u; k < r->taken; k++) {
		lab_json_u64(j, NULL, r->median[k]);
		lo = r->median[k] < lo ? r->median[k] : lo;
		hi = r->median[k] > hi ? r->median[k] : hi;
	}
	lab_json_end(j);
	lab_json_array(j, "repeat_p99s");
	for (k = 0u; k < r->taken; k++) {
		lab_json_u64(j, NULL, r->p99[k]);
	}
	lab_json_end(j);
	lab_json_u64(j, "spread", r->taken != 0u ? hi - lo : 0u);
	lab_json_end(j);
}

bool lab_parse_u32(const char *text, uint32_t max, uint32_t *out)
{
	char *end = NULL;
	unsigned long v;

	if (text == NULL || *text < '0' || *text > '9') {
		return false;
	}
	v = strtoul(text, &end, 10);
	if (*end != '\0' || v > max) {
		return false;
	}
	*out = (uint32_t)v; /* NOLINT: v is at most max, a uint32_t */
	return true;
}
