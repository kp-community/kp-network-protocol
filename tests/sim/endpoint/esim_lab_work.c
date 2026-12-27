/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The lab mode's counted work (esim_lab.h, esim_lab_priv.h): what the library did in the steady window, read from its
   own counts, so that a change of the work shows as a change of a figure and not of a clock. At each server tick the
   tick store's and the encoder's own counts, and the server's of the rows its tick compared with the shadow and of
   those it packed with no compare (kpnp_server_tick.c, "The rest"), are read (white-box) and the growth since the
   tick before goes into the window's series. A count that falls (the store and the encoder are made anew with a
   level) starts again from zero. A snapshot's parts and held-back records, and the entities and class runs of a
   frame's read, are added where they happen. */

#include "esim_lab_priv.h"

#include <string.h>

#include "endpoint/kpnp_server_impl.h"
#include "esim_repl.h"
#include "sm/kpnp_snapenc.h"
#include "sm/kpnp_tickstore.h"

/* A series for about est values (as esim_lab.c's own: every k-th above LAB_SERIES_MAX). */
static bool reserve_for(lab_series *s, uint64_t est)
{
	size_t cap = est < 64u ? 64u : (est > LAB_SERIES_MAX ? LAB_SERIES_MAX : (size_t)est);

	return lab_series_reserve_for(s, cap, est);
}

bool esim_lab_work_reserve(lab_work *k, uint64_t ticks, uint64_t snaps)
{
	bool ok = reserve_for(&k->parts, snaps) && reserve_for(&k->held, snaps) && reserve_for(&k->rows, snaps) &&
		reserve_for(&k->runs, snaps) && reserve_for(&k->level_us, snaps) && reserve_for(&k->based_us, snaps);
	unsigned i;

	for (i = 0u; i < LAB_WORK; i++) {
		ok = ok && reserve_for(&k->per_tick[i], ticks);
	}
	return ok;
}

void esim_lab_work_free(lab_work *k)
{
	unsigned i;

	for (i = 0u; i < LAB_WORK; i++) {
		lab_series_free(&k->per_tick[i]);
	}
	lab_series_free(&k->parts);
	lab_series_free(&k->held);
	lab_series_free(&k->rows);
	lab_series_free(&k->runs);
	lab_series_free(&k->level_us);
	lab_series_free(&k->based_us);
}

enum {
	WK_ROWS_PACKED, WK_ROWS_COPIED, WK_ROWS_COMPARED, WK_ROWS_COMPARE_SKIPPED, WK_BYTES_COMPARED, WK_ROWS_READ,
	WK_EVICTIONS, WK_ROWS_UNPACKED, WK_RECORDS_ENCODED, WK_RECORDS_REMEMBERED, WK_HELD, WK_RECORDS_STAGED,
	WK_RECORDS_DIRECT
};

_Static_assert(WK_RECORDS_DIRECT + 1u == LAB_WORK, "the counts of the work figures");

/* The library's own counts, in the order of the enum above (zero before the first tick). */
static void work_read(const kpnp_server *s, uint64_t out[LAB_WORK])
{
	kpnp_tickstore_stats ts;
	kpnp_snapenc_stats en;

	memset(out, 0, LAB_WORK * sizeof *out);
	out[WK_ROWS_COMPARED] = s->shadow_compared;
	out[WK_ROWS_COMPARE_SKIPPED] = s->shadow_skipped;
	if (s->ts != NULL) {
		memset(&ts, 0, sizeof ts);
		kpnp_tickstore_stats_get(s->ts, &ts);
		out[WK_ROWS_PACKED] = ts.rows_packed;
		out[WK_ROWS_COPIED] = ts.rows_copied;
		out[WK_BYTES_COMPARED] = ts.bytes_compared;
		out[WK_ROWS_READ] = ts.rows_read;
		out[WK_EVICTIONS] = ts.evictions;
	}
	if (s->enc != NULL) {
		memset(&en, 0, sizeof en);
		kpnp_snapenc_stats_get(s->enc, &en);
		out[WK_ROWS_UNPACKED] = en.rows_unpacked;
		out[WK_RECORDS_ENCODED] = en.records_encoded;
		out[WK_RECORDS_REMEMBERED] = en.records_remembered;
		out[WK_HELD] = en.held;
		out[WK_RECORDS_STAGED] = en.records_staged;
		out[WK_RECORDS_DIRECT] = en.records_direct;
	}
}

void esim_lab_work_tick(esim_world *w, struct esim_lab *l)
{
	lab_work *k = &l->work;
	uint64_t now[LAB_WORK];
	unsigned i;

	work_read(w->s, now);
	for (i = 0u; i < LAB_WORK; i++) {
		uint64_t grown = now[i] >= k->seen[i] ? now[i] - k->seen[i] : now[i];

		k->seen[i] = now[i];
		if (l->steady) {
			lab_series_add(&k->per_tick[i], grown);
		}
	}
}

void esim_lab_snapshot(esim_world *w, uint32_t peer, uint64_t parts, uint64_t held, uint64_t max_parts)
{
	struct esim_lab *l = w != NULL ? w->lab : NULL;
	uint64_t base_cap = max_parts < KPNP_SNAPENC_BASE_PARTS ? max_parts : KPNP_SNAPENC_BASE_PARTS;
	lab_work *k;

	if (l == NULL || peer >= w->sc->npeers || !l->steady || l->failed) {
		return;
	}
	if (l->peer[peer].last_nobase) {
		base_cap = max_parts; /* a snapshot with no base may have all the parts the client takes */
	}
	k = &l->work;
	k->snapshots++;
	lab_series_add(&k->parts, parts);
	lab_series_add(&k->held, held);
	if (held != 0u) {
		k->held_snaps++;
		k->held_snaps_lvl += l->peer[peer].lvl_open ? 1u : 0u;
		k->held_records_lvl += l->peer[peer].lvl_open ? held : 0u;
		k->by_parts += parts >= base_cap ? 1u : 0u;
		k->by_credit += parts >= base_cap ? 0u : 1u;
	}
}

/* The runs of one class among the rows a read gave, the player's first: a class differs from the row before. */
static uint64_t class_runs(const kpnp_rows_out *out)
{
	bool player = out->player_row != NULL;
	uint64_t runs = player ? 1u : 0u;
	size_t i;

	for (i = 0u; out->class_of != NULL && i < out->count; i++) {
		kpnp_class_id prev = i > 0u ? out->class_of[i - 1u] : out->player_class;

		runs += (i == 0u && !player) || !kpnp_class_id_eq(out->class_of[i], prev) ? 1u : 0u;
	}
	return runs;
}

void esim_lab_read(esim_world *w, uint32_t peer, const kpnp_rows_out *out)
{
	struct esim_lab *l = w != NULL ? w->lab : NULL;

	if (l == NULL || out == NULL || peer >= w->sc->npeers || !l->steady || l->failed) {
		return;
	}
	l->work.reads++;
	l->work.multi_frames += ++l->peer[peer].reads_in_frame == 2u ? 1u : 0u;
	lab_series_add(&l->work.rows, out->count);
	lab_series_add(&l->work.runs, class_runs(out));
}

static void work_series(lab_json *j, const char *key, lab_series *s)
{
	lab_summary sum;

	lab_series_summary(s, &sum);
	lab_json_summary(j, key, &sum);
}

void esim_lab_work_json(const esim_world *w, lab_json *j)
{
	struct esim_lab *l = w->lab;
	lab_work *k;

	if (l == NULL || w->repl == NULL) {
		return;
	}
	k = &l->work;
	lab_json_object(j, "work");
	lab_json_object(j, "tick_store");
	work_series(j, "rows_packed", &k->per_tick[WK_ROWS_PACKED]);
	work_series(j, "rows_copied", &k->per_tick[WK_ROWS_COPIED]);
	work_series(j, "rows_compared", &k->per_tick[WK_ROWS_COMPARED]);
	work_series(j, "rows_compare_skipped", &k->per_tick[WK_ROWS_COMPARE_SKIPPED]);
	work_series(j, "bytes_compared", &k->per_tick[WK_BYTES_COMPARED]);
	work_series(j, "rows_read", &k->per_tick[WK_ROWS_READ]);
	work_series(j, "evictions", &k->per_tick[WK_EVICTIONS]);
	lab_json_end(j);
	lab_json_object(j, "encoder");
	work_series(j, "rows_unpacked", &k->per_tick[WK_ROWS_UNPACKED]);
	work_series(j, "records_encoded", &k->per_tick[WK_RECORDS_ENCODED]);
	work_series(j, "records_remembered", &k->per_tick[WK_RECORDS_REMEMBERED]);
	work_series(j, "held", &k->per_tick[WK_HELD]);
	work_series(j, "records_staged", &k->per_tick[WK_RECORDS_STAGED]);
	work_series(j, "records_direct", &k->per_tick[WK_RECORDS_DIRECT]);
	lab_json_end(j);
	lab_json_object(j, "snapshots");
	lab_json_u64(j, "made", k->snapshots);
	lab_json_u64(j, "completed", k->completed);
	work_series(j, "parts", &k->parts);
	work_series(j, "held_per_snapshot", &k->held);
	lab_json_u64(j, "held_snapshots", k->held_snaps);
	lab_json_u64(j, "held_at_part_cap", k->by_parts);
	lab_json_u64(j, "held_below_part_cap", k->by_credit);
	lab_json_u64(j, "held_snapshots_after_level_start", k->held_snaps_lvl);
	lab_json_u64(j, "held_records_after_level_start", k->held_records_lvl);
	lab_json_end(j);
	lab_json_object(j, "level_change");
	lab_json_u64(j, "starts", k->level_starts);
	work_series(j, "time_us", &k->level_us);
	work_series(j, "to_based_us", &k->based_us);
	lab_json_end(j);
	lab_json_object(j, "client");
	lab_json_u64(j, "reads", k->reads);
	lab_json_u64(j, "frames_with_several_reads", k->multi_frames);
	work_series(j, "rows_per_read", &k->rows);
	work_series(j, "class_runs_per_read", &k->runs);
	lab_json_end(j);
	lab_json_end(j);
}
