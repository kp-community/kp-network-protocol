/* SPDX-License-Identifier: GPL-2.0-or-later */
/* snap_clock: the time of a tick of the server's snapshot work (sm/kpnp_tickstore.h, sm/kpnp_snapenc.h) for a
   number of clients on a classic level (RFC 14.3), with hold-back with a base: the world's rows stored as the
   tick (kts_world_tick) and, apart, each client's snapshot made and its parts copied out, as a server copies them
   into its queue. The part bodies are timed at direct_max 400, and at 559 and 1183, the bodies of a SNAP part at an
   mtu of 576 and of 1200. A baseline of every entity present at the first tick is acknowledged.

     snap_clock [--clients N] [--visible V] [--present P] [--ticks T] [--repeats R] [--json F] [--pin N]

   The defaults are 64 clients, 200 visible of 600 present, 1000 ticks, 5 repeats. Each case runs once to warm up
   and then R times, each from a new fixture and world of the same seed, so that tick i is the same work in every
   repeat; a figure is the summary over ticks of each tick's median across the repeats (an interrupted tick left
   out unless every repeat of it is). It prints the median and the 99th percentile of those medians for each part
   and the work the encoder did (parts, records, records held back, bytes), and with --json writes them as a
   kpnp-lab/1 file (one case for each direct_max; the work in scene_stats). With a base a snapshot has at most
   KPNP_SNAPENC_BASE_PARTS parts, so a small direct_max holds records back: the held count says how much of the view
   was sent. Times come from the monotonic clock of the lab; --pin runs the process on one processor. A tool run by
   hand on an optimised build; never a test, and nothing here is judged. Exit status 0 when every case ran, 1 when
   one failed (or two repeats did different work), 2 for a bad option. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kpnp_test_snapenc.h"
#include "lab_clock.h"
#include "lab_json.h"
#include "lab_run.h"

#define TICKS_MAX 100000u
#define BUDGET ((size_t)64 << 20)

static uint8_t g_copy[KTS_OUT_BYTES];

/* The part bodies timed: direct_max 400, and the body of a SNAP part at an mtu of 576 and of 1200 (the mtu less
   the header with an acknowledgement, the SNAP type and the frame's length, as perf.snap_cost derives them). */
static const size_t g_direct_max[3] = {400u, 559u, 1183u};

typedef struct options {
	uint32_t clients;
	uint32_t visible;
	uint32_t present;
	uint32_t ticks;
	uint32_t repeats;
	uint32_t pin;
	bool pinned;
	const char *json;
} options;

/* The work of one repeat, summed over its ticks from what the encoder returns. */
typedef struct work {
	uint64_t parts;
	uint64_t records;
	uint64_t held;
	uint64_t bytes;
} work;

/* One case: its options and direct_max, the two parts timed, their repeats, and the work of the repeat running and
   of the first repeat kept. */
typedef struct bench_case {
	const options *o;
	size_t direct_max;
	lab_phase store;
	lab_phase enc;
	lab_repeats store_r;
	lab_repeats enc_r;
	work now;
	work first;
} bench_case;

/* One option and its value into o; false for one that is unknown or whose value is out of range. */
static bool take_option(options *o, const char *name, const char *val)
{
	if (strcmp(name, "--clients") == 0) {
		return lab_parse_u32(val, KC_MAX_CLIENTS, &o->clients);
	}
	if (strcmp(name, "--visible") == 0) {
		return lab_parse_u32(val, KC_MAX_EDICTS, &o->visible);
	}
	if (strcmp(name, "--present") == 0) {
		return lab_parse_u32(val, KC_MAX_EDICTS, &o->present);
	}
	if (strcmp(name, "--ticks") == 0) {
		return lab_parse_u32(val, TICKS_MAX, &o->ticks);
	}
	if (strcmp(name, "--repeats") == 0) {
		return lab_parse_u32(val, LAB_REPEATS_MAX, &o->repeats) && o->repeats != 0u;
	}
	if (strcmp(name, "--pin") == 0) {
		o->pinned = true;
		return lab_parse_u32(val, 1023u, &o->pin);
	}
	if (strcmp(name, "--json") == 0) {
		o->json = val;
		return true;
	}
	return false;
}

/* The command line; false, and a message, for an option that is unknown, without its value or out of range. */
static bool parse_args(int argc, char **argv, options *o)
{
	uint32_t most;
	int i;

	o->clients = KC_MAX_CLIENTS;
	o->visible = 200u;
	o->present = 600u;
	o->ticks = 1000u;
	o->repeats = 5u;
	for (i = 1; i < argc; i += 2) {
		if (i + 1 >= argc) {
			fprintf(stderr, "snap_clock: %s needs a value\n", argv[i]);
			return false;
		}
		if (!take_option(o, argv[i], argv[i + 1])) {
			fprintf(stderr, "snap_clock: %s %s: not an option, or not a value it takes\n", argv[i], argv[i + 1]);
			return false;
		}
	}
	most = kc_world_present_max(o->clients, KC_MAX_EDICTS);
	if (o->clients < 1u || o->ticks < 1u || o->present < o->clients + 1u || o->present > most ||
	    o->visible > o->present) {
		fprintf(stderr, "snap_clock: the fixture holds at %u clients at most %u entities present: need 1 <= clients "
		        "< present <= %u, visible <= present, ticks >= 1\n", (unsigned)o->clients, (unsigned)most,
		        (unsigned)most);
		return false;
	}
	return true;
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

/* Client i's snapshot of step, made and copied out, its work added to c->now; false when it is refused. */
static bool client_snapshot(kts *t, const kc_world *w, uint32_t i, unsigned step, bench_case *c)
{
	kpnp_snapenc_in in = kts_in(t, i, step, step - 1u);
	kpnp_snapenc_out o;

	kts_world_view(t, w, i, &in);
	in.has_last = step > 1u;
	in.last_tick = kpnp_tick_of(w->tick);
	in.send.direct_max = c->direct_max;
	if (kpnp_snapenc_make(t->enc, t->ts, &in, &o) != KPNP_OK) {
		return false;
	}
	if (o.parts != 0u) {
		memcpy(g_copy, t->out, o.part_end[o.parts - 1u]); /* NOLINT: the parts lie within t->out, of this size */
		c->now.bytes += o.part_end[o.parts - 1u];
	}
	c->now.parts += o.parts;
	c->now.records += o.records;
	c->now.held += o.held;
	return true;
}

/* Every client's snapshot of step, timed as the tick's encoding; false on any refusal. */
static bool encode_clients(kts *t, kc_world *w, unsigned step, bench_case *c)
{
	uint32_t i;

	lab_phase_begin(&c->enc);
	for (i = 0u; i < c->o->clients; i++) {
		if (!client_snapshot(t, w, i, step, c)) {
			return false;
		}
	}
	lab_phase_end(&c->enc, c->o->clients);
	return true;
}

/* The ticks of one repeat, the store and the encoder timed apart; false on any refusal. */
static bool run(kts *t, kc_world *w, bench_case *c)
{
	unsigned step;

	for (step = 1u; step <= c->o->ticks; step++) {
		kc_world_step(w);
		if (step == 1u && !baselines(t, w)) {
			return false;
		}
		lab_phase_begin(&c->store);
		kts_world_tick(t, w);
		lab_phase_end(&c->store, 1u);
		if (!encode_clients(t, w, step, c)) {
			return false;
		}
	}
	return true;
}

/* One repeat from a new fixture and world; false on any failure. */
static bool run_repeat(bench_case *c)
{
	const options *o = c->o;
	kts_config kc = {BUDGET, o->clients, KC_MAX_EDICTS, KC_MAX_EDICTS, 16384u, (size_t)4 << 20};
	kc_world_config wc = {0x5EED0501u, o->clients, o->present, o->visible, KC_MAX_EDICTS, {0}};
	kts *t = NULL;
	kc_world *w = NULL;
	bool ok = kts_open_work(&t, &kc, KC_MAX_EDICTS);

	lab_phase_clear(&c->store);
	lab_phase_clear(&c->enc);
	memset(&c->now, 0, sizeof c->now);
	if (ok) {
		w = kc_world_create(&wc);
		ok = w != NULL && run(t, w, c);
	}
	kc_world_destroy(w);
	return kts_close() && ok;
}

/* The warm-up and the repeats of a case, each repeat kept and its work checked against the first; false on any
   failure. */
static bool run_case(bench_case *c)
{
	uint32_t k;

	if (!run_repeat(c)) {
		return false;
	}
	for (k = 0u; k < c->o->repeats; k++) {
		if (!run_repeat(c) || !lab_repeats_take(&c->store_r, &c->store) || !lab_repeats_take(&c->enc_r, &c->enc)) {
			return false;
		}
		if (k == 0u) {
			c->first = c->now;
		} else if (memcmp(&c->now, &c->first, sizeof c->now) != 0) {
			fprintf(stderr, "snap_clock: repeat %u did other work than the first\n", (unsigned)k + 1u);
			return false;
		}
	}
	return true;
}

/* The line of one part of a case, in microseconds. */
static void print_phase(const char *name, const lab_repeats *r)
{
	lab_summary s;

	(void)lab_repeats_summary(r, &s);
	printf("  %-9s %llu us median, %llu us 99th percentile over ticks (medians of %u repeats)\n", name,
	       (unsigned long long)(s.median / 1000u), (unsigned long long)(s.p99 / 1000u), (unsigned)r->taken);
}

/* The case's lines: what ran, the work and the two parts. */
static void print_case(const bench_case *c)
{
	const options *o = c->o;

	printf("snap_clock: %u clients, %u ticks, %u visible of %u present, direct_max %u: %llu parts, %llu records, "
	       "%llu held back, %llu bytes%s\n", (unsigned)o->clients, (unsigned)o->ticks, (unsigned)o->visible,
	       (unsigned)o->present, (unsigned)c->direct_max, (unsigned long long)c->first.parts,
	       (unsigned long long)c->first.records, (unsigned long long)c->first.held,
	       (unsigned long long)c->first.bytes, c->first.held != 0u ? " (capped: not the whole view was sent)" : "");
	print_phase("tickstore", &c->store_r);
	print_phase("encode", &c->enc_r);
}

/* One case of the file: the configuration and the work in scene_stats, and the two parts timed. */
static void json_case(lab_json *j, const bench_case *c)
{
	const options *o = c->o;

	lab_json_object(j, NULL);
	lab_json_str(j, "scene", "snap_clock");
	lab_json_str(j, "protocol", "kpnp");
	lab_json_u64(j, "clients", o->clients);
	lab_json_object(j, "scene_stats");
	lab_json_u64(j, "present", o->present);
	lab_json_u64(j, "visible", o->visible);
	lab_json_u64(j, "ticks", o->ticks);
	lab_json_u64(j, "direct_max", c->direct_max);
	lab_json_u64(j, "parts", c->first.parts);
	lab_json_u64(j, "records", c->first.records);
	lab_json_u64(j, "held", c->first.held);
	lab_json_u64(j, "bytes", c->first.bytes);
	lab_json_end(j);
	lab_json_object(j, "cpu");
	lab_json_object(j, "server");
	lab_json_timed(j, "tickstore", &c->store_r);
	lab_json_timed(j, "encode", &c->enc_r);
	lab_json_end(j);
	lab_json_u64(j, "interrupted_ticks", lab_repeats_interrupted(&c->store_r, &c->enc_r));
	lab_json_end(j);
	lab_json_end(j);
}

/* The case at direct_max, run, printed and, when j is not NULL, written; false on any failure. */
static bool clock_one(const options *o, size_t direct_max, lab_json *j)
{
	static bench_case c; /* its repeats are large */
	bool ok;

	memset(&c, 0, sizeof c);
	c.o = o;
	c.direct_max = direct_max;
	ok = lab_phase_reserve(&c.store, o->ticks) && lab_phase_reserve(&c.enc, o->ticks) &&
	     lab_repeats_reserve(&c.store_r, o->repeats, o->ticks) && lab_repeats_reserve(&c.enc_r, o->repeats, o->ticks);
	ok = ok && run_case(&c);
	if (ok) {
		print_case(&c);
		if (j != NULL) {
			json_case(j, &c);
		}
	} else {
		fprintf(stderr, "snap_clock: direct_max %u: the fixture, the world or a snapshot failed\n",
		        (unsigned)direct_max);
	}
	lab_phase_free(&c.store);
	lab_phase_free(&c.enc);
	lab_repeats_free(&c.store_r);
	lab_repeats_free(&c.enc_r);
	return ok;
}

/* Every direct_max, into the file when there is one; the status of the process. */
static int run_all(const options *o, FILE *f)
{
	lab_json j;
	lab_run_info run;
	size_t k;
	int status = 0;

	memset(&j, 0, sizeof j);
	if (f != NULL) {
		memset(&run, 0, sizeof run);
		run.grain_ns = lab_clock_grain_ns();
		run.overhead_ns = lab_wall_overhead_ns();
		run.phase_overhead_ns = lab_phase_overhead_ns();
		run.has_phase = true;
		run.pin_cpu = o->pinned ? o->pin : UINT32_MAX;
		run.repeats = o->repeats;
		run.warmup = 1u;
		lab_json_file_begin(&j, f, &run);
		lab_json_array(&j, "cases");
	}
	for (k = 0u; k < sizeof g_direct_max / sizeof g_direct_max[0]; k++) {
		status = clock_one(o, g_direct_max[k], f != NULL ? &j : NULL) ? status : 1;
	}
	if (f != NULL) {
		lab_json_end(&j);
		lab_json_end(&j);
		if (!lab_json_finish(&j)) {
			fprintf(stderr, "snap_clock: the file %s could not be written\n", o->json);
			status = 1;
		}
	}
	return status;
}

int main(int argc, char **argv)
{
	options o;
	FILE *f = NULL;
	int status;

	memset(&o, 0, sizeof o);
	if (!parse_args(argc, argv, &o)) {
		return 2;
	}
	if (o.pinned && !lab_pin_to_cpu(o.pin)) {
		fprintf(stderr, "snap_clock: cannot pin to processor %u\n", (unsigned)o.pin);
		return 1;
	}
	if (o.json != NULL) {
		f = fopen(o.json, "wb");
		if (f == NULL) {
			fprintf(stderr, "snap_clock: cannot write %s\n", o.json);
			return 1;
		}
	}
	(void)lab_thread_ns(); /* the first call measures the cycle rate: before anything is timed */
	status = run_all(&o, f);
	if (f != NULL && fclose(f) != 0) {
		status = 1;
	}
	return status;
}
