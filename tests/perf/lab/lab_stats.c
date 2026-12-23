/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A fixed-size series and its summary (lab_stats.h). */

#include "lab_stats.h"

#include <stdlib.h>
#include <string.h>

bool lab_series_reserve(lab_series *s, size_t cap)
{
	if (s->v != NULL || cap > SIZE_MAX / sizeof *s->v) {
		return false;
	}
	s->n = 0u;
	s->cap = 0u;
	s->dropped = 0u;
	s->stride = 0u;
	s->offered = 0u;
	if (cap == 0u) {
		return true;
	}
	s->v = malloc(cap * sizeof *s->v);
	if (s->v == NULL) {
		return false;
	}
	memset(s->v, 0xA5, cap * sizeof *s->v); /* not zero: a compiler may turn malloc and a zeroing into calloc */
	s->cap = cap;
	return true;
}

bool lab_series_reserve_for(lab_series *s, size_t cap, uint64_t est)
{
	if (!lab_series_reserve(s, cap)) {
		return false;
	}
	if (cap != 0u && est > cap) {
		s->stride = est / cap + (est % cap != 0u ? 1u : 0u);
	}
	return true;
}

void lab_series_add(lab_series *s, uint64_t v)
{
	uint64_t at = s->offered++;

	if (s->stride > 1u && at % s->stride != 0u) {
		return;
	}
	if (s->n >= s->cap) {
		s->dropped++;
		return;
	}
	s->v[s->n++] = v;
}

void lab_series_clear(lab_series *s)
{
	s->n = 0u;
	s->dropped = 0u;
	s->offered = 0u;
}

static int compare(const void *a, const void *b)
{
	uint64_t x = *(const uint64_t *)a;
	uint64_t y = *(const uint64_t *)b;

	return x < y ? -1 : (x > y ? 1 : 0);
}

/* The nearest-rank value at per cent p of n sorted values: the one at rank ceil(p * n / 100), counted from 1. */
static uint64_t rank_value(const uint64_t *v, size_t n, unsigned p)
{
	size_t rank = n / 100u * p + (n % 100u * p + 99u) / 100u;

	return v[(rank == 0u ? 1u : rank) - 1u];
}

void lab_series_summary(lab_series *s, lab_summary *out)
{
	size_t i;

	memset(out, 0, sizeof *out);
	out->dropped = s->dropped;
	out->stride = s->stride > 1u ? s->stride : 0u;
	out->n = s->n;
	if (s->n == 0u) {
		return;
	}
	qsort(s->v, s->n, sizeof *s->v, compare);
	for (i = 0u; i < s->n; i++) {
		out->sum = out->sum > UINT64_MAX - s->v[i] ? UINT64_MAX : out->sum + s->v[i];
	}
	out->min = s->v[0];
	out->max = s->v[s->n - 1u];
	out->median = rank_value(s->v, s->n, 50u);
	out->p90 = rank_value(s->v, s->n, 90u);
	out->p99 = rank_value(s->v, s->n, 99u);
}

void lab_series_free(lab_series *s)
{
	free(s->v);
	memset(s, 0, sizeof *s);
}
