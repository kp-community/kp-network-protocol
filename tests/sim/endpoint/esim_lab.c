/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The lab mode's timing, latency and link figures and its results file (esim_lab.h; tests/perf/lab/results-schema.md
   says what one run writes).

   The steady window opens 2 s after the first snapshot of the last initial client (one the scenario connects
   before any step of another kind: a client that joins later does not move it) and ends where the engines stop
   (the settle that follows is outside it). Timing: each timed call adds its wall time to the sum of its phase for
   the tick (server) or the frame (client); in the window, at the end of the tick the sums go into the series and,
   with --ticks, a line of the side file; before it, each phase's calls and summed time are kept apart
   (before_steady). The series are reserved at the first tick, from the scenario's own counts; a series whose
   estimate passes LAB_SERIES_MAX keeps every k-th value, so that it covers the whole window.

   Latency is in virtual time and needs no clock. The library's delays are taken less the transit of the datagram
   in question (esim_lab_wire_arrived: the endpoint takes a datagram in the turn it leaves the link), so a delay of
   the link is not counted as the library's; where that transit is not known, the link's configured delay stands
   in for it. A client with frames reads its newest snapshot in its next frame: the frame phase and the time to a
   state end there. */

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "conn/kpnp_session_snap_rx.h"
#include "endpoint/kpnp_client_impl.h"
#include "esim_lab_priv.h"
#include "esim_repl.h"
#include "kpnp/diag.h"
#include "lab_run.h"

#define OVERHEAD_PAIRS 100000u
#define GAP_OVER_US UINT64_C(250000)
#define RING_SECONDS 2u /* the rings of command and made times hold this long, plus the longest outage */

static const char *const PHASE_NAME[ESIM_PH_COUNT] = {"s.tick", "s.due", "s.snap", "s.event_out", "s.level",
	"s.poll", "s.recv", "s.events", "s.due_list", "c.recv", "c.read", "c.cmd", "c.poll", "c.events"};

/* A phase with a per-call series: not one near the clock's grain, and not a poll or the due list, whose calls come
   as often as the simulator's turns (with frames, a turn for every client's frame), which is not an engine's
   figure. */
static bool per_call_kept(esim_phase ph)
{
	return ph != ESIM_PH_S_DUE && ph != ESIM_PH_S_EVENTS && ph != ESIM_PH_S_POLL && ph != ESIM_PH_S_DUE_LIST &&
		ph != ESIM_PH_C_POLL && ph != ESIM_PH_C_EVENTS;
}

static lab_timed *timed_of(struct esim_lab *l, esim_phase ph)
{
	return ph < ESIM_PH_C_RECV ? &l->sph[ph] : &l->cph[ph - ESIM_PH_C_RECV];
}

/* A series for about est values: room for all of them up to LAB_SERIES_MAX, else every k-th (lab_series_reserve_for). */
static bool reserve(lab_series *s, uint64_t est)
{
	size_t cap = est < 64u ? 64u : (est > LAB_SERIES_MAX ? LAB_SERIES_MAX : (size_t)est);

	return lab_series_reserve_for(s, cap, est);
}

static lab_stamp *stamp_at(lab_stamp *ring, size_t cap, uint32_t peer, uint64_t key)
{
	return &ring[(size_t)peer * cap + (size_t)(key % cap)];
}

/* The time a ring slot holds for key; false when the slot has been reused or never held it. */
static bool stamp_find(const lab_stamp *ring, size_t cap, uint32_t peer, uint64_t key, uint64_t *at)
{
	const lab_stamp *s = &ring[(size_t)peer * cap + (size_t)(key % cap)];

	*at = s->at;
	return key != 0u && s->key == key;
}

/* ---- create, destroy ---- */

/* The cost of one begin and end of a timed call: the real pair over an empty statement, with timing on whatever
   the run's switch says, so that the figure is the same on the untimed and the timed repeats. */
static uint64_t measure_overhead(esim_world *w, struct esim_lab *l)
{
	lab_timed *t = &l->sph[ESIM_PH_S_DUE];
	bool time = l->cfg.time;
	uint64_t total;
	uint32_t i;

	l->cfg.time = true;
	total = lab_wall_ns();
	for (i = 0u; i < OVERHEAD_PAIRS; i++) {
		esim_lab_end(w, ESIM_PH_S_DUE, ESIM_LAB_SERVER, lab_wall_ns());
	}
	total = lab_wall_ns() - total;
	l->cfg.time = time;
	t->acc = 0u;
	t->pre_calls = 0u;
	t->pre_ns = 0u;
	return total / OVERHEAD_PAIRS;
}

/* The scenario's link steps in time order (stable); their count. */
static size_t steps_in_order(const esim_scenario *sc, uint32_t *order)
{
	size_t n = 0u;
	uint32_t i;

	for (i = 0u; i < sc->nsteps; i++) {
		size_t k = n;

		if (sc->step[i].kind != ESIM_ST_LINK) {
			continue;
		}
		while (k > 0u && sc->step[order[k - 1u]].at > sc->step[i].at) {
			order[k] = order[k - 1u];
			k--;
		}
		order[k] = i;
		n++;
	}
	return n;
}

/* One link step for peer i: a link back from an outage is noted, with the outage's length. */
static void link_step(struct esim_lab *l, const esim_step *s, uint32_t i, uint32_t loss[2], uint64_t *went)
{
	bool was = loss[0] >= 1000u || loss[1] >= 1000u;
	bool out;

	loss[s->dir] = (uint32_t)s->arg;
	out = loss[0] >= 1000u || loss[1] >= 1000u;
	if (!was && out) {
		*went = s->at;
	} else if (was && !out) {
		lab_outage *o = &l->out[l->nout++];

		o->peer = i;
		o->back_at = s->at;
		o->snap_us = UINT64_MAX;
		o->based_us = UINT64_MAX;
		l->outage_max_us = s->at - *went > l->outage_max_us ? s->at - *went : l->outage_max_us;
	}
}

/* The outages of the scenario's KPNP clients: a link step that takes a peer's link from a direction with every
   datagram lost back to loss below that. Their returns are what recovery is timed from. */
static bool outages_find(struct esim_lab *l, const esim_scenario *sc)
{
	uint32_t order[ESIM_MAX_STEPS];
	uint32_t loss[ESIM_MAX_PEERS][2];
	uint64_t went[ESIM_MAX_PEERS];
	size_t n = steps_in_order(sc, order);
	size_t k;
	uint32_t i;

	l->out = calloc(n * sc->npeers + 1u, sizeof *l->out);
	if (l->out == NULL) {
		return false;
	}
	for (i = 0u; i < sc->npeers; i++) {
		loss[i][0] = sc->peer[i].link[0].loss_pm;
		loss[i][1] = sc->peer[i].link[1].loss_pm;
		went[i] = 0u;
	}
	for (k = 0u; k < n; k++) {
		const esim_step *s = &sc->step[order[k]];

		for (i = 0u; i < sc->npeers && s->dir < 2u; i++) {
			if ((s->all != 0u || i == s->peer) && sc->peer[i].kind == ESIM_PEER_KPNP) {
				link_step(l, s, i, loss[i], &went[i]);
			}
		}
	}
	return true;
}

/* The KPNP clients, their highest frame rate, and the initial ones: those a connect step brings in before the
   scenario's first step of another kind (all of them when there are none such). */
static void count_clients(struct esim_lab *l, const esim_scenario *sc)
{
	uint64_t first_other = UINT64_MAX;
	uint32_t i;

	for (i = 0u; i < sc->nsteps; i++) {
		first_other = sc->step[i].kind != ESIM_ST_CONNECT && sc->step[i].at < first_other ? sc->step[i].at : first_other;
	}
	for (i = 0u; i < sc->nsteps; i++) {
		const esim_step *s = &sc->step[i];

		if (s->kind == ESIM_ST_CONNECT && s->at < first_other && s->peer < sc->npeers &&
			sc->peer[s->peer].kind == ESIM_PEER_KPNP && !l->peer[s->peer].initial) {
			l->peer[s->peer].initial = true;
			l->initial++;
		}
	}
	for (i = 0u; i < sc->npeers; i++) {
		if (sc->peer[i].kind == ESIM_PEER_KPNP) {
			l->clients++;
			l->fps = sc->peer[i].fps > l->fps ? sc->peer[i].fps : l->fps;
			l->peer[i].initial = l->peer[i].initial || l->initial == 0u;
		}
	}
	l->initial = l->initial == 0u ? l->clients : l->initial;
}

/* The side file, with its first line; false (with a message) when it cannot be opened. */
static bool open_ticks(struct esim_lab *l)
{
	uint32_t k;

	if (l->cfg.ticks_path == NULL) {
		return true;
	}
	l->ticks = fopen(l->cfg.ticks_path, "wb");
	if (l->ticks == NULL) {
		fprintf(stderr, "kpnp-esim: cannot write %s\n", l->cfg.ticks_path);
		return false;
	}
	fprintf(l->ticks, "kpnp-lab-ticks/1");
	for (k = 0u; k < ESIM_PH_COUNT; k++) {
		fprintf(l->ticks, " %s", PHASE_NAME[k]);
	}
	fputc('\n', l->ticks);
	return true;
}

bool esim_lab_create(esim_world *w, const esim_lab_cfg *cfg)
{
	struct esim_lab *l;
	uint32_t i;

	if (w == NULL || cfg == NULL) {
		return false;
	}
	l = calloc(1u, sizeof *l);
	if (l == NULL) {
		return false;
	}
	l->cfg = *cfg;
	w->lab = l;
	for (i = 0u; i < ESIM_MAX_PEERS; i++) {
		l->peer[i].recv_transit = UINT64_MAX;
		l->peer[i].srecv_transit = UINT64_MAX;
	}
	count_clients(l, w->sc);
	l->grain_ns = lab_clock_grain_ns();
	if (cfg->time) {
		(void)lab_thread_ns(); /* the first call measures the cycle rate */
	}
	l->overhead_ns = measure_overhead(w, l);
	if (!open_ticks(l) || !outages_find(l, w->sc) || !esim_lab_wire_create(w, cfg)) {
		esim_lab_destroy(w);
		return false;
	}
	return true;
}

static void free_series(struct esim_lab *l)
{
	uint32_t k;

	for (k = 0u; k < LAB_SPH; k++) {
		lab_series_free(&l->sph[k].per_tick);
		lab_series_free(&l->sph[k].per_call);
	}
	for (k = 0u; k < LAB_CPH; k++) {
		lab_series_free(&l->cph[k].per_tick);
		lab_series_free(&l->cph[k].per_call);
	}
	lab_series_free(&l->visible);
	lab_series_free(&l->changes);
	lab_series_free(&l->events);
	lab_series_free(&l->units);
	lab_series_free(&l->polls);
	lab_series_free(&l->polls_empty);
	lab_series_free(&l->lat.send);
	lab_series_free(&l->lat.take);
	lab_series_free(&l->lat.delivery);
	lab_series_free(&l->lat.frame);
	lab_series_free(&l->lat.state);
	lab_series_free(&l->lat.base_age);
	esim_lab_mem_free(l);
	esim_lab_work_free(&l->work);
}

void esim_lab_destroy(esim_world *w)
{
	struct esim_lab *l;

	if (w == NULL) {
		return;
	}
	esim_lab_wire_destroy(w);
	l = w->lab;
	if (l != NULL) {
		if (l->ticks != NULL) {
			fclose(l->ticks);
		}
		free_series(l);
		free(l->cmds);
		free(l->made);
		free(l->out);
	}
	free(l);
	w->lab = NULL;
}

/* ---- the series, reserved at the first tick ---- */

typedef struct lab_counts {
	uint64_t ticks;   /* server ticks in the run */
	uint64_t frames;  /* client frames in the run, every client's */
	uint64_t calls;   /* an upper estimate of the calls of one timed phase, server or client */
	uint64_t cmds;    /* commands in the run, every client's: one a frame (or a tick) */
	uint64_t snaps;   /* snapshots read, every client's */
	uint64_t rate;    /* the most commands or ticks a second */
	uint64_t tick_us; /* the shortest tick */
} lab_counts;

static lab_counts lab_counts_of(const esim_world *w, const struct esim_lab *l)
{
	const esim_repl *r = w->repl;
	uint64_t secs = r->stop_at / UINT64_C(1000000) + 2u;
	uint64_t per_sec;
	lab_counts c;
	uint32_t i;

	c.tick_us = r->tick_us == 0u ? 1u : r->tick_us;
	if (r->cfg->next_tick != 0u && r->cfg->next_tick < c.tick_us) {
		c.tick_us = r->cfg->next_tick;
	}
	per_sec = UINT64_C(1000000) / c.tick_us + 1u;
	c.ticks = secs * per_sec + 2u;
	c.frames = 0u;
	for (i = 0u; i < w->sc->npeers; i++) {
		if (w->sc->peer[i].kind == ESIM_PEER_KPNP) {
			c.frames += w->sc->peer[i].fps != 0u ? secs * w->sc->peer[i].fps + 2u : c.ticks;
		}
	}
	c.rate = l->fps > per_sec ? l->fps : per_sec;
	c.calls = secs * (l->clients + 1u) * c.rate * 4u;
	c.cmds = secs * l->clients * c.rate + 2u;
	c.snaps = secs * l->clients * per_sec + 2u;
	return c;
}

static bool reserve_timing(struct esim_lab *l, const lab_counts *c)
{
	bool ok = true;
	uint32_t k;

	for (k = 0u; k < LAB_SPH; k++) {
		ok = ok && reserve(&l->sph[k].per_tick, c->ticks) &&
			(per_call_kept((esim_phase)k) ? reserve(&l->sph[k].per_call, c->calls) :
				lab_series_reserve(&l->sph[k].per_call, 0u));
	}
	for (k = 0u; k < LAB_CPH; k++) {
		esim_phase ph = (esim_phase)(ESIM_PH_C_RECV + k);

		ok = ok && reserve(&l->cph[k].per_tick, c->frames) &&
			(per_call_kept(ph) ? reserve(&l->cph[k].per_call, c->calls) : lab_series_reserve(&l->cph[k].per_call, 0u));
	}
	return ok;
}

static bool reserve_figures(struct esim_lab *l, const lab_counts *c)
{
	return reserve(&l->visible, c->snaps) && reserve(&l->events, c->snaps) && reserve(&l->units, c->snaps) &&
		reserve(&l->changes, c->ticks) && reserve(&l->polls, c->ticks) &&
		reserve(&l->polls_empty, c->ticks) && reserve(&l->lat.send, c->cmds) &&
		reserve(&l->lat.take, c->cmds) && reserve(&l->lat.delivery, c->snaps) && reserve(&l->lat.frame, c->snaps) &&
		reserve(&l->lat.state, c->cmds) && reserve(&l->lat.base_age, c->snaps);
}

/* The rings of command times and made times: two seconds deep, and as deep again as the longest outage, so that a
   command or a snapshot that waited out an outage is still found. */
static bool reserve_rings(struct esim_lab *l, const esim_world *w, const lab_counts *c)
{
	size_t peers = w->sc->npeers;
	uint64_t secs = RING_SECONDS + (l->outage_max_us + 999999u) / UINT64_C(1000000);

	l->cmd_cap = (size_t)(c->rate * secs + 8u);
	l->made_cap = (size_t)((UINT64_C(1000000) / c->tick_us + 1u) * secs + 8u);
	l->cmds = calloc(peers * l->cmd_cap, sizeof *l->cmds);
	l->made = calloc(peers * l->made_cap, sizeof *l->made);
	return l->cmds != NULL && l->made != NULL;
}

/* False (with a message) when the figures do not fit in memory: the run then fails rather than drop them. */
static bool lab_reserve(esim_world *w, struct esim_lab *l)
{
	lab_counts c;
	bool ok;

	if (w->repl == NULL) {
		return true;
	}
	l->tick_us = w->repl->tick_us;
	c = lab_counts_of(w, l);
	ok = reserve_figures(l, &c) && reserve_rings(l, w, &c) && esim_lab_mem_reserve(l, w->repl->stop_at / 1000000u) &&
		esim_lab_work_reserve(&l->work, c.ticks, c.snaps) && (!l->cfg.time || reserve_timing(l, &c));
	if (!ok) {
		fprintf(stderr, "kpnp-esim: lab: out of memory for the figures of this run\n");
	}
	return ok;
}

/* ---- the window ---- */

/* The steady window ends where the engines stop. A client's frame still open then holds the settle: it is dropped. */
static void settle_check(esim_world *w, struct esim_lab *l)
{
	uint32_t i;

	if (!l->steady || w->repl == NULL || w->now < w->repl->stop_at) {
		return;
	}
	l->steady = false;
	l->settled = true;
	l->steady_end = w->repl->stop_at;
	esim_lab_wire_window(w, ESIM_LAB_SERVER, ESIM_WIN_SETTLE);
	for (i = 0u; i < ESIM_MAX_PEERS; i++) {
		l->peer[i].frame_open = false;
		memset(l->peer[i].csum, 0, sizeof l->peer[i].csum);
	}
}

static bool in_steady(esim_world *w, struct esim_lab *l)
{
	settle_check(w, l);
	return l->steady;
}

static void steady_check(esim_world *w, struct esim_lab *l)
{
	uint32_t i;

	if (l->steady || l->settled || !l->all_first || w->now < l->steady_at || l->failed) {
		return;
	}
	if (w->repl != NULL && w->now >= w->repl->stop_at) {
		return; /* the window would hold nothing */
	}
	l->steady = true;
	l->steady_at = w->now;
	l->tick_us = w->repl != NULL ? w->repl->tick_us : l->tick_us;
	for (i = 0u; i < ESIM_MAX_PEERS; i++) {
		l->peer[i].cmd_open = l->peer[i].last_cmd;
	}
	esim_lab_mem_steady(w);
	esim_lab_wire_window(w, ESIM_LAB_SERVER, ESIM_WIN_STEADY);
}

/* ---- timing ---- */

void esim_lab_end(esim_world *w, esim_phase ph, uint32_t peer, uint64_t begun_ns)
{
	struct esim_lab *l = w != NULL ? w->lab : NULL;
	lab_timed *t;
	uint64_t d;

	if (l == NULL) {
		return;
	}
	if (peer < ESIM_MAX_PEERS && ph == ESIM_PH_S_RECV) {
		l->peer[peer].srecv_at = w->now;
		l->peer[peer].srecv_transit = esim_lab_wire_arrived(w, peer, 0u);
	} else if (peer < ESIM_MAX_PEERS && ph == ESIM_PH_C_RECV) {
		l->peer[peer].recv_at = w->now;
		l->peer[peer].recv_transit = esim_lab_wire_arrived(w, peer, 1u);
	}
	settle_check(w, l);
	if (!l->cfg.time || ph >= ESIM_PH_COUNT || (ph >= ESIM_PH_C_RECV && peer >= ESIM_MAX_PEERS)) {
		return;
	}
	d = lab_wall_ns() - begun_ns;
	t = timed_of(l, ph);
	if (ph < ESIM_PH_C_RECV) {
		t->acc += d;
	} else {
		l->peer[peer].csum[ph - ESIM_PH_C_RECV] += d;
	}
	if (l->steady) {
		t->calls++;
		if (t->per_call.cap != 0u) {
			lab_series_add(&t->per_call, d);
		}
	} else if (!l->settled) {
		t->pre_calls++;
		t->pre_ns += d;
	}
}

/* A client's phase sums of a frame (or, with fps 0, of a server tick) into the series and the side file. */
static void frame_flush(struct esim_lab *l, uint32_t peer, uint64_t n)
{
	lab_peer *lp = &l->peer[peer];
	uint32_t k;

	if (l->steady) {
		bool ok = l->ticks == NULL || fprintf(l->ticks, "F %u %" PRIu64, (unsigned)peer, n) >= 0;

		for (k = 0u; k < LAB_CPH; k++) {
			lab_series_add(&l->cph[k].per_tick, lp->csum[k]);
			ok = ok && (l->ticks == NULL || fprintf(l->ticks, " %" PRIu64, lp->csum[k]) >= 0);
		}
		ok = ok && (l->ticks == NULL || fputc('\n', l->ticks) != EOF);
		l->failed = l->failed || !ok;
	}
	memset(lp->csum, 0, sizeof lp->csum);
}

/* The time to a state of the commands a snapshot covers (in order; those older than the ring are counted as not
   found, those given before the window are not the window's). */
static void note_states(const esim_world *w, struct esim_lab *l, uint32_t peer, uint64_t input)
{
	lab_peer *lp = &l->peer[peer];
	uint64_t n = lp->state_done > lp->cmd_open ? lp->state_done : lp->cmd_open;
	uint64_t at;

	if (input > n + l->cmd_cap) {
		l->lat.cmd_unmatched += input - l->cmd_cap - n;
		n = input - l->cmd_cap;
	}
	for (n++; n <= input; n++) {
		if (!stamp_find(l->cmds, l->cmd_cap, peer, n, &at)) {
			l->lat.cmd_unmatched++;
		} else if (at >= l->steady_at) {
			lab_series_add(&l->lat.state, w->now - at);
		}
	}
	lp->state_done = input > lp->state_done ? input : lp->state_done;
}

/* A frame of a client with frames reads the snapshots its events named since its last frame: the frame phase of
   each, and the times to a state of the commands the newest covers, end here. */
static void frame_reads(esim_world *w, struct esim_lab *l, uint32_t peer)
{
	lab_peer *lp = &l->peer[peer];
	uint32_t k;

	lp->pend = false;
	if (!in_steady(w, l)) {
		lp->pend_n = 0u;
		return;
	}
	for (k = 0u; k < lp->pend_n; k++) {
		lab_series_add(&l->lat.frame, w->now - lp->pend_at[k]);
	}
	lp->pend_n = 0u;
	if (l->cmds != NULL) {
		note_states(w, l, peer, lp->pend_input);
	}
}

void esim_lab_frame(esim_world *w, uint32_t peer)
{
	struct esim_lab *l = w != NULL ? w->lab : NULL;
	lab_peer *lp;

	if (l == NULL || peer >= ESIM_MAX_PEERS) {
		return;
	}
	lp = &l->peer[peer];
	lp->reads_in_frame = 0u;
	if (lp->pend) {
		frame_reads(w, l, peer);
	}
	if (!l->cfg.time) {
		return;
	}
	if (lp->frame_open) {
		frame_flush(l, peer, lp->frame_n);
		lp->frame_n++;
	}
	lp->frame_open = !l->settled;
}

/* The tick's record: the interruption test, the series, the side file's line, and the clients without frames. The
   noise figure is the largest sum of the server's phases in one tick. */
static void tick_record(esim_world *w, struct esim_lab *l, uint64_t wall, uint64_t thread)
{
	bool interrupted = lab_interrupted(wall, thread);
	uint64_t sum = 0u;
	uint32_t k;

	l->interrupted += interrupted ? 1u : 0u;
	if (l->ticks != NULL && fprintf(l->ticks, "T %" PRIu64 " %" PRIu64 " %" PRIu64 " %u", l->n, wall, thread,
		interrupted ? 1u : 0u) < 0) {
		l->failed = true;
	}
	for (k = 0u; k < LAB_SPH; k++) {
		lab_series_add(&l->sph[k].per_tick, l->sph[k].acc);
		sum += l->sph[k].acc;
		if (l->ticks != NULL && fprintf(l->ticks, " %" PRIu64, l->sph[k].acc) < 0) {
			l->failed = true;
		}
		l->sph[k].acc = 0u;
	}
	l->worst_ns = sum > l->worst_ns ? sum : l->worst_ns;
	if (l->ticks != NULL) {
		fputc('\n', l->ticks);
	}
	for (k = 0u; k < w->sc->npeers; k++) {
		if (w->sc->peer[k].kind == ESIM_PEER_KPNP && w->sc->peer[k].fps == 0u) {
			frame_flush(l, k, l->n);
		}
	}
}

/* The tick without a window: its sums are dropped. */
static void tick_drop(esim_world *w, struct esim_lab *l)
{
	uint32_t k;

	for (k = 0u; k < LAB_SPH; k++) {
		l->sph[k].acc = 0u;
	}
	for (k = 0u; k < w->sc->npeers; k++) {
		if (w->sc->peer[k].kind == ESIM_PEER_KPNP && w->sc->peer[k].fps == 0u) {
			memset(l->peer[k].csum, 0, sizeof l->peer[k].csum);
		}
	}
}

/* Entities whose wire values differ from the tick before's (a change of presence counts). */
static void scene_changes(const esim_world *w, struct esim_lab *l)
{
	const esim_repl *r = w->repl;
	const esim_tickrec *cur = &r->rec[r->tick % ESIM_REPL_RING];
	const esim_tickrec *prev = &r->rec[(r->tick + ESIM_REPL_RING - 1u) % ESIM_REPL_RING];
	uint64_t n = 0u;
	uint32_t e;

	if (r->tick < 2u || prev->gen != cur->gen || prev->tick + 1u != cur->tick) {
		return;
	}
	for (e = 0u; e < r->edicts; e++) {
		n += cur->digest[e] != prev->digest[e] ? 1u : 0u;
	}
	lab_series_add(&l->changes, n);
}

/* The server's connection polls of the tick into the window's series, and the counts started again. */
static void polls_tick(struct esim_lab *l)
{
	if (l->steady && !l->failed) {
		lab_series_add(&l->polls, l->polls_acc);
		lab_series_add(&l->polls_empty, l->polls_empty_acc);
	}
	l->polls_acc = 0u;
	l->polls_empty_acc = 0u;
}

void esim_lab_tick(esim_world *w, uint64_t tick, uint64_t wall_begun_ns, uint64_t thread_begun_ns)
{
	struct esim_lab *l = w != NULL ? w->lab : NULL;
	uint64_t wall = 0u;
	uint64_t thread = 0u;

	(void)tick; /* the level's own tick: the run's count is l->n */
	if (l == NULL) {
		return;
	}
	if (l->cfg.time) {
		wall = lab_wall_ns() - wall_begun_ns;
		thread = lab_thread_ns() - thread_begun_ns;
	}
	if (!l->ready) {
		l->ready = true;
		l->failed = !lab_reserve(w, l);
	}
	settle_check(w, l);
	if (l->cfg.time && l->steady && !l->failed) {
		tick_record(w, l, wall, thread);
	} else if (l->cfg.time) {
		tick_drop(w, l);
	}
	if (l->steady && !l->failed && w->repl != NULL) {
		scene_changes(w, l);
	}
	if (!l->failed && w->repl != NULL) {
		esim_lab_work_tick(w, l);
	}
	polls_tick(l);
	l->n++;
	steady_check(w, l);
	esim_lab_mem_sample(w);
}

void esim_lab_poll(esim_world *w, bool sent)
{
	struct esim_lab *l = w != NULL ? w->lab : NULL;

	if (l != NULL) {
		l->polls_acc++;
		l->polls_empty_acc += sent ? 0u : 1u;
	}
}

/* ---- the engines' events: latency and link figures ---- */

/* A level begun inside the steady window: allocations go to its own count until 2 s after every client waiting
   for it has read its first snapshot of it (esim_lab_mem.c). */
void esim_lab_level(esim_world *w, uint32_t peer)
{
	struct esim_lab *l = w != NULL ? w->lab : NULL;

	esim_lab_wire_window(w, peer, ESIM_WIN_LEVEL);
	if (l == NULL || peer >= ESIM_MAX_PEERS || !in_steady(w, l)) {
		return;
	}
	if (!l->peer[peer].lvl_wait) {
		l->peer[peer].lvl_wait = true;
		l->lvl_waiting++;
		l->peer[peer].lvl_open = true;
		l->peer[peer].lvl_snap = false;
		l->peer[peer].lvl_start = w->now;
		l->work.level_starts++;
	}
	l->lvl_busy = true;
	l->lvl_until = UINT64_MAX;
}

/* The client no longer waits for the level's first snapshot (it read one, or its connection closed). */
static void level_done(esim_world *w, struct esim_lab *l, lab_peer *lp)
{
	if (!lp->lvl_wait) {
		return;
	}
	lp->lvl_wait = false;
	l->lvl_waiting--;
	if (l->lvl_waiting == 0u) {
		l->lvl_until = w->now + LAB_STEADY_DELAY_US;
	}
}

/* A level start inside the window: its time to the first snapshot, and to the first with a base (the window of
   level.time_us holds every start, the first at connect too; this holds those inside the steady window only). */
static void level_change(const esim_world *w, struct esim_lab *l, lab_peer *lp, bool based)
{
	if (!lp->lvl_open) {
		return;
	}
	if (!lp->lvl_snap) {
		lp->lvl_snap = true;
		lab_series_add(&l->work.level_us, w->now - lp->lvl_start);
	}
	if (based) {
		lp->lvl_open = false;
		lab_series_add(&l->work.based_us, w->now - lp->lvl_start);
	}
}

/* A snapshot made for a connection that had no base: counted, with the record bytes the encoder wrote for it. The
   encoder is made anew at each level, so a count below the last one starts again from zero; so does a new
   connection of the same peer. */
static void made_nobase(esim_world *w, struct esim_lab *l, uint32_t peer)
{
	lab_peer *lp = &l->peer[peer];
	uint64_t no_base = 0u;
	uint64_t enc = 0u;
	bool live = esim_lab_mem_nobase(w, peer, &no_base, &enc);
	uint64_t bytes = enc >= l->enc_bytes ? enc - l->enc_bytes : enc;

	l->enc_bytes = enc;
	lp->last_nobase = false;
	if (!live) {
		return;
	}
	if (lp->nobase_cid != w->peer[peer].cid.v) {
		lp->nobase_cid = w->peer[peer].cid.v;
		lp->made_nobase = 0u;
	}
	if (no_base > lp->made_nobase) {
		lp->last_nobase = true;
		l->nobase += no_base - lp->made_nobase;
		l->nobase_bytes += bytes;
	}
	lp->made_nobase = no_base;
}

void esim_lab_made(esim_world *w, uint32_t peer, uint64_t tick)
{
	struct esim_lab *l = w != NULL ? w->lab : NULL;

	if (l == NULL || peer >= w->sc->npeers) {
		return;
	}
	if (l->made != NULL) {
		lab_stamp *s = stamp_at(l->made, l->made_cap, peer, tick);

		s->key = tick;
		s->at = w->now;
	}
	made_nobase(w, l, peer);
}

void esim_lab_command(esim_world *w, uint32_t peer, uint64_t num)
{
	struct esim_lab *l = w != NULL ? w->lab : NULL;

	if (l != NULL && peer < w->sc->npeers) {
		l->peer[peer].last_cmd = num;
	}
	if (l != NULL && l->cmds != NULL && peer < w->sc->npeers) {
		lab_stamp *s = stamp_at(l->cmds, l->cmd_cap, peer, num);

		s->key = num;
		s->at = w->now;
	}
}

/* The time from since to at, less a datagram's transit (the link's configured delay when it is not known). */
static uint64_t less_transit(uint64_t at, uint64_t since, uint64_t transit, uint64_t configured)
{
	uint64_t t = transit != UINT64_MAX ? transit : configured;

	return at > since + t ? at - since - t : 0u;
}

void esim_lab_server_event(esim_world *w, uint32_t peer, const kpnp_server_event *ev)
{
	struct esim_lab *l = w != NULL ? w->lab : NULL;
	const lab_peer *lp;
	uint64_t at;

	if (l == NULL || ev->kind != KPNP_SEV_INPUT || peer >= w->sc->npeers || l->cmds == NULL || !in_steady(w, l)) {
		return;
	}
	lp = &l->peer[peer];
	lab_series_add(&l->lat.take, w->now - lp->srecv_at);
	if (stamp_find(l->cmds, l->cmd_cap, peer, ev->u.input.cmd.v, &at)) {
		lab_series_add(&l->lat.send, less_transit(lp->srecv_at, at, lp->srecv_transit,
			w->peer[peer].link[0].cfg.delay_us));
	} else {
		l->lat.send_unmatched++;
	}
}

/* A client's first snapshot, and the gap since its last. */
static void note_gaps(const esim_world *w, struct esim_lab *l, lab_peer *lp)
{
	if (!lp->has_first) {
		lp->has_first = true;
		if (lp->initial && ++l->firsts == l->initial) {
			l->all_first = true;
			l->steady_at = w->now + LAB_STEADY_DELAY_US;
		}
	} else {
		uint64_t gap = w->now - lp->last_snap_at;

		lp->gap_max = gap > lp->gap_max ? gap : lp->gap_max;
		lp->gaps_over += gap > GAP_OVER_US ? 1u : 0u;
	}
	lp->last_snap_at = w->now;
}

/* The snapshot is the first complete one (and perhaps the first with a base) after a link's return. */
static void note_recovery(struct esim_lab *l, uint32_t peer, uint64_t now, bool based)
{
	lab_peer *lp = &l->peer[peer];
	size_t i;

	for (i = lp->out_next; i < l->nout && l->out[i].back_at <= now; i++) {
		lab_outage *o = &l->out[i];

		if (o->peer != peer) {
			continue;
		}
		o->snap_us = o->snap_us == UINT64_MAX ? now - o->back_at : o->snap_us;
		o->based_us = based && o->based_us == UINT64_MAX ? now - o->back_at : o->based_us;
	}
	while (lp->out_next < l->nout && (l->out[lp->out_next].peer != peer || l->out[lp->out_next].based_us != UINT64_MAX)) {
		lp->out_next++;
	}
}

/* The steady window's figures of one snapshot a client's engine took. A client without frames reads it here, so its
   frame phase is 0 and its times to a state end here; a client with frames reads it in its next frame. */
static void note_snapshot(esim_world *w, struct esim_lab *l, uint32_t peer, const kpnp_client_event *ev,
	const kpnp_snapdec_snap *held)
{
	const lab_peer *lp = &l->peer[peer];
	uint64_t at;

	lab_series_add(&l->visible, ev->u.snapshot.entities);
	lab_series_add(&l->events, lp->events);
	lab_series_add(&l->units, lp->units);
	if (held != NULL && held->base.v != 0u) {
		lab_series_add(&l->lat.base_age, ev->u.snapshot.number.v - held->base.v);
	}
	if (l->made != NULL && stamp_find(l->made, l->made_cap, peer, ev->u.snapshot.tick.v, &at)) {
		lab_series_add(&l->lat.delivery, less_transit(lp->recv_at, at, lp->recv_transit,
			w->peer[peer].link[1].cfg.delay_us));
	} else if (l->made != NULL) {
		l->lat.snap_unmatched++;
	}
	if (w->sc->peer[peer].fps == 0u) {
		lab_series_add(&l->lat.frame, 0u);
		if (l->cmds != NULL) {
			note_states(w, l, peer, ev->u.snapshot.input_applied.v);
		}
	}
}

/* The snapshot was made inside the steady window (its stamp is after the window opened, as the count of snapshots
   made is): it counts as completed, whenever the window closes before it arrives. */
static void note_completed(struct esim_lab *l, uint32_t peer, uint64_t tick)
{
	uint64_t at;

	if ((l->steady || l->settled) && l->made != NULL && stamp_find(l->made, l->made_cap, peer, tick, &at) &&
		at > l->steady_at && (l->steady || at < l->steady_end)) {
		l->work.completed++;
	}
}

static void snapshot_event(esim_world *w, struct esim_lab *l, uint32_t peer, const kpnp_client_event *ev)
{
	esim_peer *p = &w->peer[peer];
	lab_peer *lp = &l->peer[peer];
	kpnp_snapdec_snap held;
	bool have;

	memset(&held, 0, sizeof held);
	have = p->c != NULL && kpnp_session_snap_rx_get(p->c->conn.sess, ev->u.snapshot.number, &held) == KPNP_OK;

	note_gaps(w, l, lp);
	note_recovery(l, peer, w->now, have && held.base.v != 0u);
	level_change(w, l, lp, have && held.base.v != 0u);
	level_done(w, l, lp);
	note_completed(l, peer, ev->u.snapshot.tick.v);
	if (w->sc->peer[peer].fps != 0u) {
		lp->pend = true; /* every snapshot is read by the next frame; the commands it covers are the newest's */
		if (lp->pend_n < LAB_PEND_MAX) {
			lp->pend_at[lp->pend_n++] = lp->recv_at;
		}
		lp->pend_input = ev->u.snapshot.input_applied.v;
	}
	if (in_steady(w, l)) {
		note_snapshot(w, l, peer, ev, have ? &held : NULL);
	}
	lp->events = 0u;
	lp->units = 0u;
}

void esim_lab_client_event(esim_world *w, uint32_t peer, const kpnp_client_event *ev)
{
	struct esim_lab *l = w != NULL ? w->lab : NULL;

	esim_lab_wire_client_event(w, peer, ev);
	if (l == NULL || peer >= w->sc->npeers) {
		return;
	}
	if (ev->kind == KPNP_CEV_SNAPSHOT) {
		snapshot_event(w, l, peer, ev);
	} else if (ev->kind == KPNP_CEV_EVENT) {
		l->peer[peer].events++;
	} else if (ev->kind == KPNP_CEV_GAME_BYTES && ev->u.game_bytes.kind == KPNP_GB_LEGACY) {
		l->peer[peer].units += ev->u.game_bytes.unit.n / ESIM_REPL_UNIT_BYTES; /* the world's units are all one size */
	} else if (ev->kind == KPNP_CEV_CLOSED) {
		l->closes++;
		l->peer[peer].pend = false;
		l->peer[peer].pend_n = 0u;
		level_done(w, l, &l->peer[peer]);
	}
}

/* ---- the results file ---- */

static void json_series(lab_json *j, const char *key, lab_series *s)
{
	lab_summary sum;

	lab_series_summary(s, &sum);
	lab_json_summary(j, key, &sum);
}

static void json_timed(lab_json *j, const char *key, lab_timed *t, const char *per_key)
{
	lab_json_object(j, key);
	json_series(j, per_key, &t->per_tick);
	lab_json_u64(j, "calls", t->calls);
	if (t->per_call.cap != 0u) {
		json_series(j, "per_call_ns", &t->per_call);
	}
	lab_json_object(j, "before_steady");
	lab_json_u64(j, "calls", t->pre_calls);
	lab_json_u64(j, "sum_ns", t->pre_ns);
	lab_json_end(j);
	lab_json_end(j);
}

static void json_cpu(lab_json *j, struct esim_lab *l)
{
	uint32_t k;

	lab_json_object(j, "cpu");
	lab_json_object(j, "server");
	for (k = 0u; k < LAB_SPH; k++) {
		json_timed(j, PHASE_NAME[k], &l->sph[k], "per_tick_ns");
	}
	lab_json_end(j);
	lab_json_object(j, "client");
	for (k = 0u; k < LAB_CPH; k++) {
		json_timed(j, PHASE_NAME[ESIM_PH_C_RECV + k], &l->cph[k], "per_frame_ns");
	}
	lab_json_end(j);
	lab_json_u64(j, "interrupted_ticks", l->interrupted);
	lab_json_u64(j, "noise_worst_ns", l->worst_ns);
	lab_json_end(j);
}

static void json_latency(lab_json *j, struct esim_lab *l)
{
	lab_json_object(j, "latency");
	json_series(j, "send_delay_us", &l->lat.send);
	json_series(j, "take_delay_us", &l->lat.take);
	json_series(j, "delivery_delay_us", &l->lat.delivery);
	json_series(j, "frame_phase_us", &l->lat.frame);
	json_series(j, "cmd_to_state_us", &l->lat.state);
	json_series(j, "base_age", &l->lat.base_age);
	lab_json_u64(j, "cmd_unmatched", l->lat.cmd_unmatched);
	lab_json_u64(j, "snap_unmatched", l->lat.snap_unmatched);
	lab_json_u64(j, "send_unmatched", l->lat.send_unmatched);
	lab_json_end(j);
}

/* One entry for each moment a link returned (the worst client of it), in milliseconds; a client that never got a
   snapshot (or a based one) after it is counted to the end of the run, and in "unrecovered". */
static void json_recover(lab_json *j, const char *key, const struct esim_lab *l, uint64_t end_us, bool based)
{
	size_t i = 0u;

	lab_json_array(j, key);
	while (i < l->nout) {
		uint64_t at = l->out[i].back_at;
		uint64_t worst = 0u;

		for (; i < l->nout && l->out[i].back_at == at; i++) {
			uint64_t v = based ? l->out[i].based_us : l->out[i].snap_us;

			v = v == UINT64_MAX ? (end_us > at ? end_us - at : 0u) : v;
			worst = v > worst ? v : worst;
		}
		if (at < end_us) {
			lab_json_u64(j, NULL, worst / 1000u);
		}
	}
	lab_json_end(j);
}

/* The clients' outages after which no complete snapshot came before the end of the run. */
static uint64_t unrecovered(const struct esim_lab *l, uint64_t end_us)
{
	uint64_t n = 0u;
	size_t i;

	for (i = 0u; i < l->nout; i++) {
		n += l->out[i].back_at < end_us && l->out[i].snap_us == UINT64_MAX ? 1u : 0u;
	}
	return n;
}

/* One client's diagnostic counts added to sum, from the connection's delivery layer (white-box: the public
   statistics give a total, the per-code counts come with the ending summary only). */
static void add_diag(const esim_peer *p, uint64_t *sum, size_t codes)
{
	size_t n = 0u;
	const uint64_t *counts;
	size_t d;

	if (p->c == NULL || p->c->conn.d == NULL) {
		return;
	}
	counts = kpnp_delivery_diag_counts(p->c->conn.d, &n);
	for (d = 1u; counts != NULL && d < n && d < codes; d++) {
		sum[d] += counts[d];
	}
}

/* Diagnostic counts by the code's name, those above zero. */
static void json_diag_counts(lab_json *j, const char *key, const uint64_t *sum, size_t codes)
{
	size_t d;

	lab_json_object(j, key);
	for (d = 1u; sum != NULL && d < codes; d++) {
		const kpnp_diag_info *info = kpnp_diag_info_of((uint32_t)d);
		char name[96];

		if (sum[d] != 0u && info != NULL && info->name.n < sizeof name) {
			memcpy(name, info->name.p, info->name.n); /* NOLINT: the length was checked just above */
			name[info->name.n] = '\0';
			lab_json_u64(j, name, sum[d]);
		}
	}
	lab_json_end(j);
}

/* "diag": the clients' diagnostics, summed; "diag_server": the server's, from its connections still held. A
   connection that has closed is no longer counted on either side. */
static void json_diag(lab_json *j, const esim_world *w)
{
	size_t codes = (size_t)kpnp_diag_count() + 1u;
	uint64_t *sum = calloc(codes, sizeof *sum);
	uint64_t *ssum = calloc(codes, sizeof *ssum);
	uint32_t i;

	for (i = 0u; sum != NULL && i < w->sc->npeers; i++) {
		add_diag(&w->peer[i], sum, codes);
	}
	if (ssum != NULL) {
		esim_lab_mem_server_diag(w, ssum, codes);
	}
	json_diag_counts(j, "diag", sum, codes);
	json_diag_counts(j, "diag_server", ssum, codes);
	free(sum);
	free(ssum);
}

/* The link figures, each one number over the clients: gap_max_ms the largest, the counts summed. */
static void json_link(lab_json *j, const esim_world *w, const struct esim_lab *l)
{
	uint64_t gap_max = 0u;
	uint64_t over = 0u;
	uint64_t gone = 0u;
	uint32_t i;

	for (i = 0u; i < w->sc->npeers; i++) {
		gap_max = l->peer[i].gap_max > gap_max ? l->peer[i].gap_max : gap_max;
		over += l->peer[i].gaps_over;
		gone += esim_repl_read_gone(w, i);
	}
	lab_json_object(j, "link");
	lab_json_u64(j, "gap_max_ms", gap_max / 1000u);
	lab_json_u64(j, "gaps_over_250ms", over);
	json_recover(j, "recover_ms", l, w->sc->run_until, false);
	json_recover(j, "recover_based_ms", l, w->sc->run_until, true);
	lab_json_u64(j, "unrecovered", unrecovered(l, w->sc->run_until));
	lab_json_u64(j, "nobase", l->nobase);
	lab_json_u64(j, "nobase_bytes", l->nobase_bytes);
	lab_json_u64(j, "closes", l->closes);
	lab_json_u64(j, "read_gone", gone);
	json_diag(j, w);
	lab_json_end(j);
}

static void json_scene(lab_json *j, struct esim_lab *l)
{
	lab_json_object(j, "scene_stats");
	json_series(j, "visible_per_snapshot", &l->visible);
	json_series(j, "changes_per_frame", &l->changes);
	json_series(j, "events_per_snapshot", &l->events);
	json_series(j, "units_per_snapshot", &l->units);
	lab_json_end(j);
}

/* The hash of the trace so far: a copy of the running state, so that the run's own hash is made later as ever. */
static void trace_hash_now(const esim_world *w, char *out)
{
	kpnp_sha256_ctx c = w->trace.ctx;
	kpnp_sha256 d = kpnp_sha256_final(&c);

	kpnp_sha256_hex(&d, out);
}

/* The case's own members: the scene, its tick (the one in force when the window opened) and the window. */
static void json_case_head(lab_json *j, esim_world *w, const struct esim_lab *l)
{
	bool opened = l->steady || l->settled;

	lab_json_str(j, "scene", w->sc->name);
	lab_json_u64(j, "clients", l->clients);
	lab_json_str(j, "protocol", "kpnp");
	lab_json_u64(j, "seconds", w->sc->run_until / UINT64_C(1000000));
	lab_json_u64(j, "tick_usec", l->tick_us);
	lab_json_u64(j, "snap_usec", l->tick_us);
	lab_json_u64(j, "fps", l->fps);
	lab_json_u64(j, "steady_from_us", opened ? l->steady_at : 0u);
	lab_json_u64(j, "steady_us", opened && l->steady_end > l->steady_at ? l->steady_end - l->steady_at : 0u);
}

/* The judge's step-backs (an entity shown at an older version than a snapshot before showed) and the deep ones,
   the snapshots it judged in the steady window and the entities of them that were new to their client (a record
   with head bit 1 by this library's rule), over the clients; written only when the judge ran. */
static void json_stepbacks(lab_json *j, const esim_world *w)
{
	uint64_t back = 0u;
	uint64_t deep = 0u;
	uint64_t judged = 0u;
	uint64_t entries = 0u;

	if (w->judge_off || w->repl == NULL || !esim_repl_fact(w, "stepbacks", &back) ||
		!esim_repl_fact(w, "deep", &deep) || !esim_repl_fact(w, "steady_judged", &judged) ||
		!esim_repl_fact(w, "steady_new", &entries)) {
		return;
	}
	lab_json_u64(j, "stepbacks", back);
	lab_json_u64(j, "deep_stepbacks", deep);
	lab_json_u64(j, "judged", judged);
	lab_json_u64(j, "new_entries", entries);
}

static void json_case(lab_json *j, esim_world *w, struct esim_lab *l)
{
	char hash[KPNP_SHA256_HEX_SIZE];

	lab_json_object(j, NULL);
	json_case_head(j, w, l);
	if (!w->trace_off) {
		trace_hash_now(w, hash);
		lab_json_str(j, "hash", hash);
	}
	json_scene(j, l);
	esim_lab_wire_json(w, j);
	if (l->cfg.time) {
		json_cpu(j, l);
	}
	esim_lab_mem_json(w, j);
	esim_lab_work_json(w, j);
	lab_json_object(j, "polls");
	json_series(j, "server_per_tick", &l->polls);
	json_series(j, "server_empty_per_tick", &l->polls_empty);
	lab_json_end(j);
	json_latency(j, l);
	json_link(j, w, l);
	lab_json_object(j, "judge");
	lab_json_bool(j, "on", !w->judge_off);
	lab_json_u64(j, "breaches", w->breaches);
	json_stepbacks(j, w);
	lab_json_end(j);
	lab_json_end(j);
}

bool esim_lab_pulls_idle(const esim_world *w)
{
	return w != NULL && w->lab != NULL && w->judge_off && w->trace_off;
}

bool esim_lab_records(const esim_world *w)
{
	return w != NULL && w->lab != NULL && w->lab->cfg.json_path != NULL;
}

bool esim_lab_steady(const esim_world *w)
{
	return w != NULL && w->lab != NULL && w->lab->steady;
}

static void warn_dropped(const char *name, const char *part, const lab_series *s)
{
	if (s->dropped != 0u) {
		fprintf(stderr, "kpnp-esim: lab: %s%s: %llu values not kept (the series was full)\n", name, part,
			(unsigned long long)s->dropped);
	}
}

/* Every series that dropped a value says so (the results file says it too, beside the summary). */
static void warn_all_dropped(const struct esim_lab *l)
{
	const struct {
		const char *name;
		const lab_series *s;
	} fig[] = {
		{"visible", &l->visible}, {"changes", &l->changes}, {"events", &l->events}, {"units", &l->units},
		{"send delay", &l->lat.send},
		{"take delay", &l->lat.take}, {"delivery delay", &l->lat.delivery}, {"frame phase", &l->lat.frame},
		{"time to state", &l->lat.state}, {"base age", &l->lat.base_age}, {"server per level", &l->mem.server_lvl},
		{"client per level", &l->mem.client_lvl}, {"level times", &l->mem.lvl_at},
	};
	size_t k;

	for (k = 0u; k < LAB_SPH; k++) {
		warn_dropped(PHASE_NAME[k], " per call", &l->sph[k].per_call);
		warn_dropped(PHASE_NAME[k], " per tick", &l->sph[k].per_tick);
	}
	for (k = 0u; k < LAB_CPH; k++) {
		warn_dropped(PHASE_NAME[ESIM_PH_C_RECV + k], " per call", &l->cph[k].per_call);
		warn_dropped(PHASE_NAME[ESIM_PH_C_RECV + k], " per frame", &l->cph[k].per_tick);
	}
	for (k = 0u; k < sizeof fig / sizeof fig[0]; k++) {
		warn_dropped(fig[k].name, "", fig[k].s);
	}
}

static bool write_json(esim_world *w, struct esim_lab *l)
{
	lab_run_info run;
	lab_json j;
	FILE *f;
	bool ok;

	if (l->cfg.json_path == NULL) {
		return true;
	}
	f = fopen(l->cfg.json_path, "wb");
	if (f == NULL) {
		fprintf(stderr, "kpnp-esim: cannot write %s\n", l->cfg.json_path);
		return false;
	}
	memset(&run, 0, sizeof run);
	run.grain_ns = l->grain_ns;
	run.overhead_ns = l->overhead_ns;
	run.pin_cpu = l->cfg.pin_cpu;
	run.repeats = 1u;
	run.warmup = 0u;
	lab_json_file_begin(&j, f, &run);
	lab_json_array(&j, "cases");
	json_case(&j, w, l);
	lab_json_end(&j);
	lab_json_end(&j);
	ok = lab_json_finish(&j);
	return fclose(f) == 0 && ok;
}

/* The window ends now if the engines' stop was never seen (a run without a world); a timed run whose window never
   opened has no figure to give, and fails. */
static bool window_finish(esim_world *w, struct esim_lab *l)
{
	if (l->steady) {
		settle_check(w, l);
	}
	if (l->steady) {
		l->steady = false;
		l->settled = true;
		l->steady_end = w->now;
		esim_lab_wire_window(w, ESIM_LAB_SERVER, ESIM_WIN_SETTLE);
	}
	if (l->cfg.time && w->repl != NULL && !l->settled) {
		fprintf(stderr, "kpnp-esim: lab: the steady window never opened (an initial client read no snapshot, or "
			"the run ended within 2 s of the last first snapshot)\n");
		return false;
	}
	return true;
}

bool esim_lab_finish(esim_world *w)
{
	struct esim_lab *l = w != NULL ? w->lab : NULL;
	bool ok = true;

	if (l != NULL) {
		ok = window_finish(w, l);
	}
	esim_lab_wire_window(w, ESIM_LAB_SERVER, ESIM_WIN_END);
	if (esim_lab_wire_failed(w)) {
		ok = false;
	}
	if (l == NULL) {
		return ok;
	}
	warn_all_dropped(l);
	ok = write_json(w, l) && !l->failed && ok;
	if (l->ticks != NULL) {
		ok = fclose(l->ticks) == 0 && ok;
		l->ticks = NULL;
	}
	return ok;
}
