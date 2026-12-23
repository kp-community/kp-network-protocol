/* SPDX-License-Identifier: GPL-2.0-or-later */
/* snap_clock: the wall-clock time of a tick of the snapshot encoder (sm/kpnp_snapenc.h) for 64 clients on a classic
   level (RFC 14.3, 600 present, 200 visible to each client by its own view), with hold-back with a base (the work
   array, the part bodies at direct_max 400, and at 559 and 1183, the bodies of a SNAP part at an mtu of 576 and of
   1200) and a baseline of every entity present at the first tick, acknowledged: each client's snapshot made and
   its parts copied out, as a server copies them into its queue. It prints the median and the 99th percentile of
   1000 ticks, in microseconds, for each direct_max. A tool run by hand on an optimised build; never a test, and
   nothing here is judged. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "kpnp_test_snapenc.h"

#define CLIENTS KC_MAX_CLIENTS
#define EDICTS KC_MAX_EDICTS
#define TICKS 1000u
#define BUDGET ((size_t)64 << 20)

static uint64_t g_usec[TICKS];
static uint8_t g_copy[KTS_OUT_BYTES];

/* The part bodies timed: direct_max 400, and the body of a SNAP part at an mtu of 576 and of 1200 (the mtu less
   the header with an acknowledgement, the SNAP type and the frame's length, as perf.snap_cost derives them). */
static const size_t g_direct_max[3] = {400u, 559u, 1183u};

/* The wall clock in microseconds (C11 timespec_get; not monotonic: a tick spanning a clock step is off). */
static uint64_t now_usec(void)
{
	struct timespec ts;

	if (timespec_get(&ts, TIME_UTC) != TIME_UTC) {
		return 0u;
	}
	return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

static int by_value(const void *a, const void *b)
{
	uint64_t x = *(const uint64_t *)a;
	uint64_t y = *(const uint64_t *)b;

	return x < y ? -1 : (x > y ? 1 : 0);
}

/* A baseline of each entity present in the world now, declared 2, 3, ... and acknowledged; false on a refusal. */
static bool baselines(kts *t, const kc_world *w)
{
	kpnp_rows rows;
	uint32_t decl = 1u;
	size_t e;

	kc_world_rows(w, &rows);
	for (e = 1u; e < rows.count && e < KC_MAX_EDICTS; e++) {
		const uint8_t *row = (const uint8_t *)rows.base + e * rows.stride;

		if (rows.class_of[e].v == 0u) {
			continue;
		}
		memset(t->row, 0, sizeof t->row);
		decl++;
		if (kpnp_bind_from_row(t->bind[KC_ENTITY], row, t->row) != KPNP_OK ||
		    !kts_baseline(t, kpnp_entity_of((uint32_t)e), kpnp_class_id_of(KC_ENTITY + 1u), t->row, decl)) {
			return false;
		}
	}
	t->decl_acked = decl;
	return true;
}

/* Client i's snapshot of step, made and copied out; false when it is refused. */
static bool client_snapshot(kts *t, const kc_world *w, uint32_t i, unsigned step, size_t direct_max)
{
	kpnp_snapenc_in in = kts_in(t, i, step, step - 1u);
	kpnp_snapenc_out o;

	kts_world_view(t, w, i, &in);
	in.has_last = step > 1u;
	in.last_tick = kpnp_tick_of(w->tick);
	in.send.direct_max = direct_max;
	if (kpnp_snapenc_make(t->enc, t->ts, &in, &o) != KPNP_OK) {
		return false;
	}
	if (o.parts != 0u) {
		memcpy(g_copy, t->out, o.part_end[o.parts - 1u]); /* NOLINT: the parts lie within t->out, of this size */
	}
	return true;
}

/* TICKS ticks, each timed; false on any refusal. */
static bool run(kts *t, kc_world *w, size_t direct_max)
{
	unsigned step;

	for (step = 1u; step <= TICKS; step++) {
		uint64_t start;
		uint32_t i;

		kc_world_step(w);
		if (step == 1u && !baselines(t, w)) {
			return false;
		}
		kts_world_tick(t, w);
		start = now_usec();
		for (i = 0u; i < CLIENTS; i++) {
			if (!client_snapshot(t, w, i, step, direct_max)) {
				return false;
			}
		}
		g_usec[step - 1u] = now_usec() - start;
	}
	return true;
}

/* The run at direct_max, from a new fixture and world, and its line; false on any failure. */
static bool clock_one(size_t direct_max)
{
	kts_config c = {BUDGET, CLIENTS, EDICTS, EDICTS, 16384u, (size_t)4 << 20};
	kc_world_config wc = {0x5EED0501u, CLIENTS, 600u, 200u, EDICTS, {0}};
	kts *t = NULL;
	kc_world *w = NULL;
	bool ok = kts_open_work(&t, &c, EDICTS);

	if (ok) {
		w = kc_world_create(&wc);
		ok = w != NULL && run(t, w, direct_max);
	}
	kc_world_destroy(w);
	ok = kts_close() && ok;
	if (!ok) {
		fprintf(stderr, "snap_clock: direct_max %u: the fixture, the world or a snapshot failed\n",
		        (unsigned)direct_max);
		return false;
	}
	qsort(g_usec, TICKS, sizeof g_usec[0], by_value);
	printf("snap_clock: %u clients, %u ticks, direct_max %u: a tick %llu us median, %llu us 99th percentile\n",
	       (unsigned)CLIENTS, (unsigned)TICKS, (unsigned)direct_max, (unsigned long long)g_usec[TICKS / 2u],
	       (unsigned long long)g_usec[TICKS * 99u / 100u]);
	return true;
}

int main(void)
{
	size_t k;
	int status = 0;

	for (k = 0u; k < sizeof g_direct_max / sizeof g_direct_max[0]; k++) {
		status = clock_one(g_direct_max[k]) ? status : 1;
	}
	return status;
}
