/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A fixed-size series of unsigned values and its summary (count, sum, least, median, 90th and 99th percentile,
   greatest), the one shape every timed and counted figure of the lab is reported in.

   Used by: the endpoint simulator's lab mode (esim_lab.c, esim_lab_wire.c) for its per-call and per-tick series,
   lab_json_summary, the micro benches and the lab's own test. A series is reserved once, before the window it
   records, so that no growth falls inside a timed call. Not part of the library. */

#ifndef LAB_STATS_H
#define LAB_STATS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct lab_series {
	uint64_t *v;
	size_t n, cap;
	uint64_t dropped; /* values not kept: the series was full (it never grows after lab_series_reserve) */
	uint64_t stride;  /* every stride-th value offered is kept (0 or 1: every value); fixed when reserved */
	uint64_t offered; /* values offered so far */
} lab_series;

typedef struct lab_summary {
	size_t n;
	uint64_t sum, min, median, p90, p99, max; /* nearest rank; all 0 when n is 0; sum saturates */
	uint64_t dropped; /* the series' dropped count (0 for a summary not made from a series) */
	uint64_t stride;  /* the series' stride when above 1, else 0: n, sum and the ranks are of the kept values */
} lab_summary;

/* Allocates room for cap values, once, and writes every page of it (so that no page is first touched inside a timed
   window): false when memory is short (the series is then empty with no room). A second call on a reserved series
   is refused (false). */
bool lab_series_reserve(lab_series *s, size_t cap);

/* As lab_series_reserve, for a series expected to be offered about est values: when est is above cap, every k-th
   value is kept, k the least whole number with est / k at most cap, so that the whole window is covered by a
   regular sample instead of its first cap values. Deterministic: the same values are kept on every run. */
bool lab_series_reserve_for(lab_series *s, size_t cap, uint64_t est);

/* Offers v: kept when it falls on the stride; counted in dropped when it should be kept and the series is full or
   has no room. */
void lab_series_add(lab_series *s, uint64_t v);

/* Forgets the values kept, dropped and offered, and keeps the room and the stride (a series used again). */
void lab_series_clear(lab_series *s);

/* The summary of the values added; sorts s->v in place (qsort), so the order of adding is lost. */
void lab_series_summary(lab_series *s, lab_summary *out);

/* Frees the values and zeroes the series. */
void lab_series_free(lab_series *s);

#endif /* LAB_STATS_H */
