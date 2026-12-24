/* SPDX-License-Identifier: GPL-2.0-or-later */
/* client_clock: the time a client spends on a snapshot: its decoder (sm/kpnp_snapdec.h) fed the SNAP parts the
   encoder makes for it (kpnp_test_snapenc.h), as perf.client_pool feeds it, each snapshot against the newest the
   decoder holds, and then a full read of that snapshot: every entry's row unpacked to its values, as a client
   engine reads a snapshot to draw a frame.

     client_clock [--visible V] [--present P] [--ticks T] [--repeats R] [--world stress|play] [--json F] [--pin N]

   Without --visible it runs 80, 200 and 600 visible entities in turn. The stress world (the default) keeps twice as
   many present as visible, at most what it can hold (kc_world_present_max), unless --present says otherwise, and
   refuses more visible than present; the play world keeps as many present as are visible and takes no --present.
   The decoder is a client's (kts_decoder_open): its arena has the level arena's budget for the library's default
   limits and its pool the budget a client endpoint gives it. Each snapshot is made untimed; its decode (every part)
   and its read are timed apart, from the second tick on (the first has no base). Each case runs once to warm up
   and then R times (default 5), each from a new fixture, world and decoder of the same seed; a figure is the
   summary over ticks of each tick's median across the repeats (an interrupted tick left out unless every repeat of
   it is). It prints the median and 99th percentile of those medians in microseconds and the work the encoder did
   (parts, records, records held back, bytes), and with --json writes them as a kpnp-lab/1 file (one case for each
   visible count; the work and the entries read in scene_stats, the allocator's peak in memory). With a base a
   snapshot has at most KPNP_SNAPENC_BASE_PARTS parts, so a view that does not fit is held back: the held count
   says so, and the entries read say what the decoder was given. --pin runs the process on one processor. A tool
   run by hand on an optimised build; never a test. Exit status 0 when every case ran, 1 when one failed (a
   snapshot refused, dropped for room or incomplete; two repeats that did different work), 2 for a bad option. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "codec/kpnp_rowpack.h"
#include "kpnp_alloc_source.h"
#include "kpnp_test_snapenc.h"
#include "lab_alloc.h"
#include "lab_clock.h"
#include "lab_json.h"
#include "lab_run.h"
#include "sm/kpnp_snapdec.h"

#define TICKS_MAX 100000u
#define BUDGET ((size_t)64 << 20)
#define HISTORY 32u
#define MAX_PARTS 32u
#define DIRECT_MAX 1183u /* the body of a SNAP part at an mtu of 1200 */

static const uint32_t g_visible[3] = {80u, 200u, 600u};

typedef enum world_kind { WORLD_STRESS, WORLD_PLAY } world_kind;

typedef struct options {
	uint32_t visible; /* 0: the three counts */
	uint32_t present; /* 0: by the world */
	uint32_t ticks;
	uint32_t repeats;
	uint32_t pin;
	bool pinned;
	world_kind world;
	const char *json;
} options;

/* The work of one repeat over its timed ticks, from what the encoder returns, and what the decoder was given. */
typedef struct work {
	uint64_t parts;
	uint64_t records;
	uint64_t held;
	uint64_t bytes;
	uint64_t entries; /* the entries of the last snapshot read */
} work;

/* A case: the fixture (a pointer to its static storage), the decoder in its arena over the counting allocator,
   what it did, the two parts timed and their repeats. */
typedef struct clock_run {
	const options *o;
	uint32_t visible;
	kts *t;
	kts_decoder dec;
	kpnp_arena arena;
	lab_alloc alloc;
	kpnp_alloc_source src;
	uint64_t made;
	uint64_t complete;
	uint64_t bad; /* parts refused, or dropped for room */
	work now;
	work first;
	size_t peak; /* the allocator's peak in the first repeat kept */
	lab_phase decode;
	lab_phase read;
	lab_repeats decode_r;
	lab_repeats read_r;
} clock_run;

static clock_run g_run; /* its repeats and fixture pointer: one case at a time */

/* One option and its value into o; false for one that is unknown or whose value is out of range. */
static bool take_option(options *o, const char *name, const char *val)
{
	if (strcmp(name, "--visible") == 0) {
		return lab_parse_u32(val, KC_MAX_EDICTS - 1u, &o->visible) && o->visible != 0u;
	}
	if (strcmp(name, "--present") == 0) {
		return lab_parse_u32(val, KC_MAX_EDICTS - 1u, &o->present) && o->present != 0u;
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
	if (strcmp(name, "--world") == 0) {
		o->world = strcmp(val, "play") == 0 ? WORLD_PLAY : WORLD_STRESS;
		return o->world == WORLD_PLAY || strcmp(val, "stress") == 0;
	}
	if (strcmp(name, "--json") == 0) {
		o->json = val;
		return true;
	}
	return false;
}

/* The entities present in the case of visible entities: as many as visible in the play world; in the stress world
   --present, or twice visible within what the world holds. */
static uint32_t present_of(const options *o, uint32_t visible)
{
	uint32_t most = kc_world_present_max(1u, KC_MAX_EDICTS);

	if (o->world == WORLD_PLAY) {
		return visible;
	}
	if (o->present != 0u) {
		return o->present;
	}
	return visible * 2u < most ? visible * 2u : most;
}

/* Every case asked for fits the fixture: the stress world at most kc_world_present_max present and no more visible
   than present; a message for the first that does not. */
static bool cases_fit(const options *o)
{
	uint32_t most = kc_world_present_max(1u, KC_MAX_EDICTS);
	size_t k;

	if (o->world == WORLD_PLAY && o->present != 0u) {
		fprintf(stderr, "client_clock: the play world keeps as many present as visible: --present is not taken\n");
		return false;
	}
	for (k = 0u; k < sizeof g_visible / sizeof g_visible[0]; k++) {
		uint32_t visible = o->visible != 0u ? o->visible : g_visible[k];
		uint32_t present = present_of(o, visible);

		if (o->world == WORLD_STRESS && (present > most || visible > present)) {
			fprintf(stderr, "client_clock: the stress world holds at most %u present, and sees at most what is "
			        "present: %u visible of %u present does not run\n", (unsigned)most, (unsigned)visible,
			        (unsigned)present);
			return false;
		}
	}
	return true;
}

/* The command line; false, and a message, for an option that is unknown, without its value or out of range. */
static bool parse_args(int argc, char **argv, options *o)
{
	int i;

	o->ticks = 300u;
	o->repeats = 5u;
	for (i = 1; i < argc; i += 2) {
		if (i + 1 >= argc) {
			fprintf(stderr, "client_clock: %s needs a value\n", argv[i]);
			return false;
		}
		if (!take_option(o, argv[i], argv[i + 1])) {
			fprintf(stderr, "client_clock: %s %s: not an option, or not a value it takes\n", argv[i], argv[i + 1]);
			return false;
		}
	}
	if (o->ticks < 2u) {
		fprintf(stderr, "client_clock: need ticks >= 2 (the first snapshot has no base and is not timed)\n");
		return false;
	}
	return cases_fit(o);
}

/* The decoder of a client of the tests' limits in its arena, over the counting allocator. */
static bool decoder_open(clock_run *r)
{
	kpnp_limits l = kts_client_limits(2048u, HISTORY, MAX_PARTS);

	lab_alloc_init(&r->alloc);
	kpnp_alloc_source_init(&r->src, &r->alloc.port);
	memset(&r->dec, 0, sizeof r->dec);
	r->dec.arena = &r->arena;
	return kts_decoder_open(r->t, &l, &r->src.source, &r->dec);
}

/* Snapshot n for client 0, against the newest the decoder holds. */
static bool make_snapshot(clock_run *r, const kc_world *w, uint64_t n, kpnp_snapenc_out *o)
{
	kpnp_snap_num newest = kpnp_snap_num_of(0u);
	kpnp_snapenc_in in;

	(void)kpnp_snapdec_newest(r->dec.d, &newest);
	in = kts_in(r->t, 0u, n, newest.v);
	in.history = HISTORY;
	in.max_parts = MAX_PARTS;
	in.send.direct_max = DIRECT_MAX;
	in.has_last = n > 1u;
	kts_world_view(r->t, w, 0u, &in);
	in.last_tick = kpnp_tick_of(w->tick);
	return kpnp_snapenc_make(r->t->enc, r->t->ts, &in, o) == KPNP_OK;
}

/* The parts of o given to the decoder; the tally of what it did. */
static void decode_parts(clock_run *r, const kpnp_snapenc_out *o)
{
	size_t at = 0u;
	size_t i;

	for (i = 0u; i < o->parts; i++) {
		kpnp_snapdec_out d;
		kpnp_result res;

		memset(&d, 0, sizeof d);
		res = kpnp_snapdec_part(r->dec.d, &r->t->ctx, kpnp_span_of(r->t->out + at, o->part_end[i] - at), &d);
		at = o->part_end[i];
		r->bad += (res != KPNP_OK || d.diag == KPNP_DIAG_SNAP_NO_ROOM) ? 1u : 0u;
		r->complete += d.complete ? 1u : 0u;
	}
}

/* A full read of the newest snapshot: each entry's row unpacked to its values; false when one cannot be. */
static bool read_newest(clock_run *r)
{
	const kpnp_rec_ctx *ctx = &r->t->ctx;
	kpnp_wval v[KPNP_CLASS_MAX_FIELDS];
	kpnp_snap_num n = kpnp_snap_num_of(0u);
	kpnp_snapdec_snap s;
	size_t i;

	if (!kpnp_snapdec_newest(r->dec.d, &n) || kpnp_snapdec_get(r->dec.d, n, &s) != KPNP_OK) {
		return false;
	}
	for (i = 0u; i <= s.count; i++) {
		kpnp_snapdec_row row;
		const kpnp_class *c;

		if (kpnp_snapdec_row_at(&s, i, &row) != KPNP_OK) {
			return false;
		}
		c = ctx->class_of(ctx->user, row.cls);
		if (c == NULL || kpnp_rowpack_unpack(c, row.packed, v) != KPNP_OK) {
			return false;
		}
	}
	r->now.entries = s.count + 1u;
	return true;
}

/* The encoder's work for one timed snapshot, added outside the timed calls. */
static void add_work(work *w, const kpnp_snapenc_out *o)
{
	w->parts += o->parts;
	w->records += o->records;
	w->held += o->held;
	w->bytes += o->parts != 0u ? o->part_end[o->parts - 1u] : 0u;
}

/* Tick step: the snapshot made untimed; its decode and its read timed from the second tick on. */
static bool one_tick(clock_run *r, kc_world *w, uint32_t step)
{
	kpnp_snapenc_out o;
	bool timed = step > 1u;

	kc_world_step(w);
	kts_world_tick(r->t, w);
	if (!make_snapshot(r, w, step, &o)) {
		return false;
	}
	r->made++;
	lab_phase_begin(&r->decode);
	decode_parts(r, &o);
	if (timed) {
		lab_phase_end(&r->decode, 1u);
	}
	lab_phase_begin(&r->read);
	if (!read_newest(r)) {
		return false;
	}
	if (timed) {
		lab_phase_end(&r->read, 1u);
		add_work(&r->now, &o);
	}
	return true;
}

/* The world of one case; NULL when the fixture refuses it. */
static kc_world *world_make(const options *o, uint32_t visible)
{
	kc_world_config wc = {0x5EED0701u, 1u, 0u, 0u, KC_MAX_EDICTS, {0}};

	wc.visible = visible;
	wc.present = present_of(o, visible);
	if (o->world == WORLD_PLAY) {
		/* every present entity is seen (radius 0), so the count present is the count visible */
		wc.scene.kind = KC_SCENE_PLAY;
		wc.scene.movers_pm = 100u;
		wc.scene.animated_pm = 100u;
		wc.scene.event_pm = 20u;
		wc.scene.churn_pm = 20u;
		wc.scene.players_moving_pm = 500u;
		wc.scene.speed = 200u;
		wc.scene.turn_deg = 10u;
	}
	return kc_world_create(&wc);
}

/* The ticks of one repeat, once the fixture, the world and the decoder are there; false on any failure. */
static bool run_ticks(clock_run *r, kc_world *w)
{
	uint32_t step;

	for (step = 1u; step <= r->o->ticks; step++) {
		if (!one_tick(r, w, step)) {
			fprintf(stderr, "client_clock: snapshot %u: refused or unreadable\n", (unsigned)step);
			return false;
		}
	}
	if (r->bad != 0u || r->complete != r->made) {
		fprintf(stderr, "client_clock: %llu snapshots, %llu complete, %llu parts refused or dropped for room\n",
		        (unsigned long long)r->made, (unsigned long long)r->complete, (unsigned long long)r->bad);
		return false;
	}
	return true;
}

/* One repeat from a new fixture, world and decoder; false on any failure. */
static bool run_repeat(clock_run *r)
{
	kts_config c = {BUDGET, 1u, KC_MAX_EDICTS, KC_MAX_EDICTS, 16384u, (size_t)4 << 20};
	kc_world *w = NULL;
	bool ok = kts_open_work(&r->t, &c, KC_MAX_EDICTS);

	lab_phase_clear(&r->decode);
	lab_phase_clear(&r->read);
	memset(&r->now, 0, sizeof r->now);
	r->made = 0u;
	r->complete = 0u;
	r->bad = 0u;
	if (ok) {
		w = world_make(r->o, r->visible);
		if (w == NULL) {
			fprintf(stderr, "client_clock: the fixture refuses the %s world with %u visible\n",
			        r->o->world == WORLD_PLAY ? "play" : "stress", (unsigned)r->visible);
		}
		ok = w != NULL && decoder_open(r) && run_ticks(r, w);
	}
	kts_decoder_close(&r->dec);
	kc_world_destroy(w);
	return kts_close() && ok;
}

/* The warm-up and the repeats of a case, each kept and its work checked against the first; false on any failure. */
static bool run_case(clock_run *r)
{
	uint32_t k;

	if (!run_repeat(r)) {
		return false;
	}
	for (k = 0u; k < r->o->repeats; k++) {
		if (!run_repeat(r) || !lab_repeats_take(&r->decode_r, &r->decode) ||
		    !lab_repeats_take(&r->read_r, &r->read)) {
			return false;
		}
		if (k == 0u) {
			r->first = r->now;
			r->peak = r->alloc.peak_bytes;
		} else if (memcmp(&r->now, &r->first, sizeof r->now) != 0) {
			fprintf(stderr, "client_clock: repeat %u did other work than the first\n", (unsigned)k + 1u);
			return false;
		}
	}
	return true;
}

/* The line of one part of a case, in microseconds. */
static void print_phase(const char *name, const lab_repeats *p)
{
	lab_summary s;

	(void)lab_repeats_summary(p, &s);
	printf("  %-6s %llu us median, %llu us 99th percentile over ticks (medians of %u repeats)\n", name,
	       (unsigned long long)(s.median / 1000u), (unsigned long long)(s.p99 / 1000u), (unsigned)p->taken);
}

/* The case's lines: what ran, the work and the two parts. */
static void print_case(const clock_run *r)
{
	printf("client_clock: %s world, %u visible of %u present, %u ticks, %llu entries read: %llu parts, %llu records, "
	       "%llu held back, %llu bytes%s\n", r->o->world == WORLD_PLAY ? "play" : "stress", (unsigned)r->visible,
	       (unsigned)present_of(r->o, r->visible), (unsigned)r->o->ticks, (unsigned long long)r->first.entries,
	       (unsigned long long)r->first.parts, (unsigned long long)r->first.records,
	       (unsigned long long)r->first.held, (unsigned long long)r->first.bytes,
	       r->first.held != 0u ? " (capped by the parts a snapshot with a base may have)" : "");
	print_phase("decode", &r->decode_r);
	print_phase("read", &r->read_r);
}

/* One case of the file: the configuration and the work, the two parts timed and the allocator's peak. */
static void json_case(lab_json *j, const clock_run *r)
{
	lab_json_object(j, NULL);
	lab_json_str(j, "scene", "client_clock");
	lab_json_str(j, "protocol", "kpnp");
	lab_json_u64(j, "clients", 1u);
	lab_json_object(j, "scene_stats");
	lab_json_str(j, "world", r->o->world == WORLD_PLAY ? "play" : "stress");
	lab_json_u64(j, "visible", r->visible);
	lab_json_u64(j, "present", present_of(r->o, r->visible));
	lab_json_u64(j, "entries_read", r->first.entries);
	lab_json_u64(j, "ticks", r->o->ticks);
	lab_json_u64(j, "parts", r->first.parts);
	lab_json_u64(j, "records", r->first.records);
	lab_json_u64(j, "held", r->first.held);
	lab_json_u64(j, "bytes", r->first.bytes);
	lab_json_end(j);
	lab_json_object(j, "cpu");
	lab_json_object(j, "client");
	lab_json_timed(j, "decode", &r->decode_r);
	lab_json_timed(j, "read", &r->read_r);
	lab_json_end(j);
	lab_json_u64(j, "interrupted_ticks", lab_repeats_interrupted(&r->decode_r, &r->read_r));
	lab_json_end(j);
	lab_json_object(j, "memory");
	lab_json_object(j, "client_max");
	lab_json_u64(j, "peak", r->peak);
	lab_json_end(j);
	lab_json_end(j);
	lab_json_end(j);
}

/* The case at a visible count, run, printed and, when j is not NULL, written; false on any failure. */
static bool clock_one(const options *o, uint32_t visible, lab_json *j)
{
	clock_run *r = &g_run;
	size_t timed = (size_t)o->ticks - 1u;
	bool ok;

	memset(r, 0, sizeof *r);
	r->o = o;
	r->visible = visible;
	ok = lab_phase_reserve(&r->decode, timed) && lab_phase_reserve(&r->read, timed) &&
	     lab_repeats_reserve(&r->decode_r, o->repeats, timed) && lab_repeats_reserve(&r->read_r, o->repeats, timed);
	ok = ok && run_case(r);
	if (ok) {
		print_case(r);
		if (j != NULL) {
			json_case(j, r);
		}
	} else {
		fprintf(stderr, "client_clock: %u visible: the case failed\n", (unsigned)visible);
	}
	lab_phase_free(&r->decode);
	lab_phase_free(&r->read);
	lab_repeats_free(&r->decode_r);
	lab_repeats_free(&r->read_r);
	return ok;
}

/* Every visible count asked for, into the file when there is one; the status of the process. */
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
	for (k = 0u; k < sizeof g_visible / sizeof g_visible[0]; k++) {
		uint32_t visible = o->visible != 0u ? o->visible : g_visible[k];

		status = clock_one(o, visible, f != NULL ? &j : NULL) ? status : 1;
		if (o->visible != 0u) {
			break;
		}
	}
	if (f != NULL) {
		lab_json_end(&j);
		lab_json_end(&j);
		if (!lab_json_finish(&j)) {
			fprintf(stderr, "client_clock: the file %s could not be written\n", o->json);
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
		fprintf(stderr, "client_clock: cannot pin to processor %u\n", (unsigned)o.pin);
		return 1;
	}
	if (o.json != NULL) {
		f = fopen(o.json, "wb");
		if (f == NULL) {
			fprintf(stderr, "client_clock: cannot write %s\n", o.json);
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
