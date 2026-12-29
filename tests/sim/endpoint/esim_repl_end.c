/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The end of a run of the synthetic world (esim_repl.h): the checks of the whole run, the end lines of the trace,
   the facts an "expect world" line names, and the measures printed beside the result (memory figures differ by
   target, so they never enter the trace). */

#include <inttypes.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "conn/kpnp_delivery.h"
#include "endpoint/kpnp_client_impl.h"
#include "endpoint/kpnp_server_impl.h"
#include "esim_lab.h"
#include "esim_repl.h"
#include "sm/kpnp_snapenc.h"
#include "sm/kpnp_snapenc_impl.h"
#include "sm/kpnp_tickstore.h"

typedef enum agg {
	AGG_SUM,
	AGG_MAX,
	AGG_MIN
} agg;

typedef struct count_fact {
	const char *name;
	size_t off;
	agg how;
} count_fact;

#define CF(name, member, how) {(name), offsetof(esim_rcount, member), (how)}

static const count_fact COUNT_FACTS[] = {
	CF("judged", judged, AGG_SUM), CF("judged_min", judged, AGG_MIN), CF("fresh_min", fresh, AGG_MIN),
	CF("stepbacks", stepbacks, AGG_SUM), CF("unsettled", unsettled, AGG_MAX), CF("deep", deep, AGG_SUM),
	CF("protected", protected_, AGG_SUM), CF("streak", streak_max, AGG_MAX), CF("g_max", g_max, AGG_MAX),
	CF("ev_arrived", ev_arrived, AGG_SUM), CF("ev_lost", ev_lost, AGG_SUM), CF("rel_sent", rel_sent, AGG_SUM),
	CF("unrel_sent", unrel_sent, AGG_SUM), CF("unrel_taken", unrel_taken, AGG_SUM),
	CF("cmds_sent", cmds_sent, AGG_SUM), CF("cmds_taken", cmds_taken, AGG_SUM),
	CF("nobase_after", nobase_after, AGG_MAX), CF("late_shown", late_after, AGG_MAX), CF("read", read, AGG_SUM),
	CF("kept_max", kept_max, AGG_MAX), CF("above_max", above_max, AGG_SUM), CF("first_based", first_based, AGG_SUM),
	CF("parts_max", parts_max, AGG_MAX), CF("cap4", cap4, AGG_SUM), CF("read_gone", read_gone, AGG_SUM),
	CF("snap_events", snap_events, AGG_SUM), CF("frame_reads", frame_reads, AGG_SUM),
	CF("frames_multi", frames_multi, AGG_SUM), CF("new_entries", new_entries, AGG_SUM),
	CF("fresh_entries", fresh_entries, AGG_SUM), CF("steady_judged", steady_judged, AGG_SUM),
	CF("steady_new", steady_new, AGG_SUM), CF("ev_greater", ev_greater, AGG_SUM),
	CF("afresh_taken", afresh_taken, AGG_SUM), CF("afresh_deferred", afresh_deferred, AGG_SUM),
	CF("afresh_streak", afresh_streak, AGG_MAX), CF("returned_taken", returned_taken, AGG_SUM),
	CF("returned_stale", returned_stale, AGG_SUM), CF("returned_held", returned_held, AGG_SUM),
	CF("returned_removed", returned_removed, AGG_SUM), CF("held_starts", held_starts, AGG_SUM),
	CF("stale_starts", stale_starts, AGG_SUM), CF("removal_starts", removal_starts, AGG_SUM),
	CF("removal_stale", removal_stale, AGG_SUM), CF("removal_full", removal_full, AGG_SUM),
	CF("removal_open", removal_open, AGG_SUM), CF("shown_removed", shown_removed, AGG_SUM),
	CF("gone_max", gone_max, AGG_MAX), CF("waits", waits, AGG_SUM), CF("wait_median", wait_median, AGG_MAX),
	CF("wait_p95", wait_p95, AGG_MAX)};

static uint64_t count_of(const esim_rcount *n, size_t off)
{
	uint64_t v;

	memcpy(&v, (const uint8_t *)n + off, sizeof v);
	return v;
}

/* The count fact of the clients from to (exclusive), summed or taken at its most or least as the fact says. False
   when no count has that name. */
static bool count_fact_value(const esim_world *w, const char *fact, uint32_t from, uint32_t to, uint64_t *out)
{
	size_t i;
	uint32_t k;

	for (i = 0u; i < sizeof COUNT_FACTS / sizeof COUNT_FACTS[0]; i++) {
		const count_fact *f = &COUNT_FACTS[i];
		uint64_t v = f->how == AGG_MIN ? UINT64_MAX : 0u;

		if (strcmp(f->name, fact) != 0) {
			continue;
		}
		for (k = from; k < to; k++) {
			uint64_t x = count_of(&w->repl->peer[k].n, f->off);

			v = f->how == AGG_SUM ? v + x : (f->how == AGG_MAX ? (x > v ? x : v) : (x < v ? x : v));
		}
		*out = v;
		return true;
	}
	return false;
}

bool esim_repl_peer_fact(const esim_world *w, uint32_t peer, const char *fact, uint64_t *out)
{
	return w->repl != NULL && peer < w->sc->npeers && count_fact_value(w, fact, peer, peer + 1u, out);
}

/* ---- what the end reads of the endpoints (white-box) ---- */

/* The most bytes live at once in a side's allocator. */
static size_t peak_of(const esim_world *w, uint32_t peer)
{
	size_t live;
	size_t peak;

	esim_repl_mem(w, peer, &live, &peak);
	return peak;
}

static void end_server(esim_world *w, esim_rend *e)
{
	kpnp_snapenc_stats st;
	kpnp_tickstore_stats ts;

	memset(&st, 0, sizeof st);
	memset(&ts, 0, sizeof ts);
	if (w->s->enc != NULL) {
		kpnp_snapenc_stats_get(w->s->enc, &st);
		e->enc_entities = kpnp_snapenc_entities(w->s->enc);
	}
	if (w->s->ts != NULL) {
		kpnp_tickstore_stats_get(w->s->ts, &ts);
	}
	e->unranked = st.unranked;
	e->from_baseline = st.from_baseline;
	e->events_lost = st.events_lost;
	e->enc_held = st.held;
	e->not_remembered = st.not_remembered;
	e->client_peak = ts.client_peak;
	e->evictions = ts.evictions;
	e->store_bytes = ts.fixed_bytes + ts.pages * ts.page_bytes;
	e->tick_held = kpnp_arena_held(&w->s->tick_arena);
	e->evict_last = w->repl->evict_last;
	e->server_peak = peak_of(w, ESIM_LAB_SERVER);
	/* The bound holds the server's fixed part, the store's default budget with the bytes its slots' presence takes
	   (the default leaves them out), and each connection's budget and two level blocks. */
	e->server_bound = w->repl->server_fixed + kpnp_tickstore_default_budget(w->s->max_conn, w->s->ts_entities) +
		w->s->max_conn * (w->s->conn_budget + 2u * w->s->block_budget);
	if (w->s->ts != NULL) {
		kpnp_tickstore_config cfg;

		memset(&cfg, 0, sizeof cfg);
		cfg.clients = w->s->n_slots;
		cfg.entities = w->s->ts_entities;
		e->server_bound += kpnp_tickstore_presence_bytes(&cfg);
	}
	e->server_over = e->server_peak > e->server_bound ? e->server_peak - e->server_bound : 0u;
}

static void end_peer(esim_world *w, const esim_peer *p, esim_rend *e)
{
	const esim_rpeer *rp = &w->repl->peer[p->index];
	uint64_t missing = rp->n.rel_sent > rp->n.rel_taken + p->c_pull.events_dropped
		? rp->n.rel_sent - rp->n.rel_taken - p->c_pull.events_dropped : 0u;

	e->held += rp->counts.held;
	e->evicted += rp->counts.evicted;
	e->evicted_min = p->index == 0u || rp->counts.evicted < e->evicted_min ? rp->counts.evicted : e->evicted_min;
	e->no_base += rp->counts.no_base;
	e->rel_missing += missing;
	e->cmds_missing += rp->n.cmds_sent > rp->n.cmds_taken + p->s_pull.events_dropped
		? rp->n.cmds_sent - rp->n.cmds_taken - p->s_pull.events_dropped : 0u;
	e->s_events_dropped += p->s_pull.events_dropped;
	e->unrel_missing += rp->n.unrel_sent - rp->n.unrel_taken;
	e->c_diag += p->c_pull.diagnostics;
	e->c_closed += p->res.c_closed;
	e->incomplete += p->c_pull.snaps_incomplete;
	e->events_dropped += p->c_pull.events_dropped;
	e->direct_dropped += p->s_pull.direct_dropped;
	e->late_unshown += rp->late_class && !rp->late_shown ? 1u : 0u;
	e->late_table_missing += w->repl->late_table_on && p->res.c_closed == 0u &&
	                                 (!rp->late_table || rp->late_sets != ESIM_REPL_LATE_ENTRIES / 8u)
	                             ? 1u
	                             : 0u;
	if (p->c != NULL && p->c->conn.d != NULL) {
		size_t count = 0u;
		const uint64_t *d = kpnp_delivery_diag_counts(p->c->conn.d, &count);

		e->no_room += d != NULL && count > KPNP_DIAG_SNAP_NO_ROOM ? d[KPNP_DIAG_SNAP_NO_ROOM] : 0u;
	}
}

/* ---- the checks of the whole run ---- */

/* Whether nothing on the client's links loses or holds back a datagram: no loss, no burst, no bottleneck, no drop
   rule and no "link" step. On such a link a complete snapshot follows within the history, so a frame never finds
   its snapshot given up (8.3). */
static bool unimpaired(const esim_world *w, const esim_peer *p)
{
	uint32_t i;

	for (i = 0u; i < 2u; i++) {
		const sim_link_cfg *l = &p->cfg->link[i];

		if (l->loss_pm != 0u || l->to_bad_pm != 0u || l->rate != 0u || l->queue_bytes != 0u) {
			return false;
		}
	}
	for (i = 0u; i < w->sc->nsteps; i++) {
		const esim_step *s = &w->sc->step[i];

		if (s->kind == ESIM_ST_LINK && (s->all != 0u || s->peer == p->index)) {
			return false;
		}
	}
	return w->sc->ndrops == 0u;
}

/* Every client is served: it connected and (judging) was shown snapshots it could judge, and its frames found a
   snapshot to draw wherever its link lost nothing. */
static void check_served(esim_world *w, const esim_peer *p)
{
	const esim_rpeer *rp = &w->repl->peer[p->index];

	if (p->res.c_connected == 0u || (!w->judge_off && (rp->n.judged == 0u || rp->n.fresh == 0u))) {
		esim_breach(w, "%s: %" PRIu64 " snapshots judged, %" PRIu64 " fresh", p->cfg->name, rp->n.judged, rp->n.fresh);
	}
	if (rp->n.read_gone != 0u && unimpaired(w, p)) {
		esim_breach(w, "%s: %" PRIu64 " frame reads found the snapshot given up on an unimpaired link (8.3)",
			p->cfg->name, rp->n.read_gone);
	}
}

/* A frame client accounts for every snapshot event: read by a frame, given up (read_gone), dropped by a LEVEL
   event, or still waiting for a frame when the run ends. */
static void check_frames(esim_world *w, const esim_peer *p)
{
	const esim_rpeer *rp = &w->repl->peer[p->index];
	const esim_rcount *n = &rp->n;

	if (n->snap_events != n->frame_reads + n->read_gone + n->level_dropped + rp->reads.count) {
		esim_breach(w, "%s: %" PRIu64 " snapshot events, %" PRIu64 " read, %" PRIu64 " gone, %" PRIu64
			" dropped at a level and %u waiting", p->cfg->name, n->snap_events, n->frame_reads, n->read_gone,
			n->level_dropped, (unsigned)rp->reads.count);
	}
}

static void check_peer(esim_world *w, const esim_peer *p)
{
	const esim_rpeer *rp = &w->repl->peer[p->index];
	uint32_t bound = w->sc->world.bound;

	check_served(w, p);
	check_frames(w, p);
	if (rp->counts.held == 0u && rp->counts.made != 0u && rp->n.stepbacks != 0u) {
		esim_breach(w, "%s: %" PRIu64 " step-backs on a connection that held nothing back", p->cfg->name,
			rp->n.stepbacks);
	}
	if (rp->n.g_max > (rp->lim.history < 32u ? rp->lim.history : 32u)) {
		esim_breach(w, "%s: a base %" PRIu64 " below a snapshot, above the history %u or 32 (8.3)", p->cfg->name,
			rp->n.g_max, (unsigned)rp->lim.history);
	}
	if (bound != 0u && rp->n.streak_max > bound) {
		esim_breach(w, "%s: a streak of %" PRIu64 " held snapshots, above the bound %u", p->cfg->name,
			rp->n.streak_max, (unsigned)bound);
	}
	if (rp->n.parts_max > rp->lim.max_parts) {
		esim_breach(w, "%s: %" PRIu64 " parts, above max_parts %u (8.4)", p->cfg->name, rp->n.parts_max,
			(unsigned)rp->lim.max_parts);
	}
	if (rp->n.nover != 0u) {
		esim_breach(w, "%s: the oracle kept no versions for %" PRIu64 " bases", p->cfg->name, rp->n.nover);
	}
	if (rp->n.above_max != 0u) {
		esim_breach(w, "%s: %" PRIu64 " entities at or above max_entities (7.6)", p->cfg->name, rp->n.above_max);
	}
}

static void trace_peer(esim_world *w, const esim_peer *p)
{
	const esim_rcount *n = &w->repl->peer[p->index].n;
	char entries[384] = "";
	size_t at = 0u;

	if (w->sc->world.afresh != 0u) {
		/* only where the world marks rows, so that the trace of every other scenario is as it was */
		at = (size_t)snprintf(entries, sizeof entries, " fresh_entries %" PRIu64 " afresh %" PRIu64 " deferred %"
			PRIu64 " afresh_streak %" PRIu64, n->fresh_entries, n->afresh_taken, n->afresh_deferred, n->afresh_streak);
	} else if (w->sc->world.fresh != 0u) {
		/* only where the world has fresh fields, so that the trace of every other scenario is as it was */
		at = (size_t)snprintf(entries, sizeof entries, " fresh_entries %" PRIu64, n->fresh_entries);
	}
	if (w->sc->world.fresh != 0u) {
		snprintf(entries + at, sizeof entries - at, " returned %" PRIu64 " stale %" PRIu64 " removed %" PRIu64
			" held %" PRIu64 " held_starts %" PRIu64 " stale_starts %" PRIu64 " removal_starts %" PRIu64
			" removal_stale %" PRIu64 " removal_full %" PRIu64, n->returned_taken, n->returned_stale,
			n->returned_removed, n->returned_held, n->held_starts, n->stale_starts, n->removal_starts,
			n->removal_stale, n->removal_full);
	}
	esim_line(w, "end %s world: judged %" PRIu64 " fresh %" PRIu64 " held %" PRIu64 " back %" PRIu64
		" deep %" PRIu64 " protected %" PRIu64 " streak %" PRIu64 " unsettled %" PRIu64 " g_max %" PRIu64 "%s",
		p->cfg->name, n->judged, n->fresh, n->held, n->stepbacks, n->deep, n->protected_, n->streak_max,
		n->unsettled, n->g_max, entries);
	if (p->cfg->fps != 0u) {
		/* a line of its own, only where frames run, so that the trace of a scenario without frames is as it was */
		esim_line(w, "end %s frames: read_gone %" PRIu64, p->cfg->name, n->read_gone);
	}
	esim_line(w, "end %s events: rel %" PRIu64 "/%" PRIu64 " unrel %" PRIu64 "/%" PRIu64 " refused %" PRIu64
		" arrived %" PRIu64 " lost %" PRIu64 " cmds %" PRIu64 "/%" PRIu64 " parts %" PRIu64
		" cap4 %" PRIu64 "/%" PRIu64, p->cfg->name, n->rel_taken, n->rel_sent, n->unrel_taken, n->unrel_sent,
		n->ev_refused, n->ev_arrived, n->ev_lost, n->cmds_taken, n->cmds_sent, n->parts_max, n->cap4,
		n->cap4_held);
}

/* The figures of the hold-back bound: the fewest records a ranked snapshot took, the most candidates, g_max, and
   the bound they give, ceil(candidates / fewest) x g_max snapshots. */
static void trace_bound(esim_world *w)
{
	const esim_repl *r = w->repl;
	uint64_t g = 0u;
	uint64_t per = r->per_min == UINT64_MAX ? 0u : r->per_min;
	uint32_t i;

	(void)count_fact_value(w, "g_max", 0u, w->sc->npeers, &g);
	esim_line(w, "end world bound: per %" PRIu64 " candidates %" PRIu64 " g_max %" PRIu64 " gives %" PRIu64
		" declared %u ring %" PRIu64, per, r->cand_max, g, per != 0u ? (r->cand_max + per - 1u) / per * g : 0u,
		(unsigned)w->sc->world.bound, r->ring_max);
	for (i = 0u; i < w->sc->npeers; i++) {
		trace_peer(w, &w->peer[i]);
	}
}

/* ---- the measures: printed, never traced ---- */

/* The length of the wait that is the share (of 100) of the waits ended, in the histogram of lengths: the shortest
   length that at least that share of the waits are no longer than; 0 for no wait. */
static uint64_t wait_share(const esim_rcount *n, uint64_t share)
{
	uint64_t seen = 0u;
	uint64_t at;

	for (at = 0u; at < ESIM_REPL_WAITS && n->waits != 0u; at++) {
		seen += n->wait_hist[at];
		if (seen * 100u >= n->waits * share) {
			return at;
		}
	}
	return 0u;
}

/* The waits of each client's entities, ended by a snapshot that shows them fresh, as the facts give them (their count,
   median and 95th percentile: the last length counted holds every longer wait), and, for each client, what it was
   shown again from the base after it had removed it, the shown-then-removed entities and the waits, in every world. */
static void end_removals(esim_world *w)
{
	uint32_t i;
	uint32_t at;

	for (i = 0u; i < w->sc->npeers; i++) {
		esim_rcount *n = &w->repl->peer[i].n;

		n->waits = 0u;
		for (at = 0u; at < ESIM_REPL_WAITS; at++) {
			n->waits += n->wait_hist[at];
		}
		n->wait_median = wait_share(n, 50u);
		n->wait_p95 = wait_share(n, 95u);
		printf("measure %s: %s removal_starts %" PRIu64 " removal_stale %" PRIu64 " removal_full %" PRIu64
			" removal_open %" PRIu64 " shown_removed %" PRIu64 " waits %" PRIu64 " median %" PRIu64 " p95 %" PRIu64
			" longest %" PRIu64 " gone_max %" PRIu64 "\n", w->sc->name, w->peer[i].cfg->name, n->removal_starts,
			n->removal_stale, n->removal_full, n->removal_open, n->shown_removed, n->waits, n->wait_median,
			n->wait_p95, n->streak_max, n->gone_max);
	}
}

static void print_measures(esim_world *w)
{
	const esim_repl *r = w->repl;
	const esim_rend *e = &r->end;
	size_t cmin = SIZE_MAX;
	size_t cmax = 0u;
	size_t lmax = 0u;
	uint64_t fmin = UINT64_MAX;
	uint64_t fmax = 0u;
	uint32_t i;

	for (i = 0u; i < w->sc->npeers; i++) {
		const esim_peer *p = &w->peer[i];
		size_t peak = peak_of(w, i);

		fmin = r->peer[i].n.first_bytes < fmin ? r->peer[i].n.first_bytes : fmin;
		fmax = r->peer[i].n.first_bytes > fmax ? r->peer[i].n.first_bytes : fmax;
		cmin = peak < cmin ? peak : cmin;
		cmax = peak > cmax ? peak : cmax;
		if (p->c != NULL) {
			size_t held = kpnp_arena_held(&p->c->level_arena);

			lmax = held > lmax ? held : lmax;
		}
	}
	printf("measure %s: first snapshot record bytes %" PRIu64 "..%" PRIu64 "\n", w->sc->name, fmin, fmax);
	printf("measure %s: server peak %" PRIu64 " bound %" PRIu64 " (fixed %llu)\n", w->sc->name, e->server_peak,
		e->server_bound, (unsigned long long)r->server_fixed);
	printf("measure %s: clients %u server peak %llu store client_peak %" PRIu64 " evictions %" PRIu64
		" client peak %llu..%llu level arena held %llu\n", w->sc->name, (unsigned)w->sc->npeers,
		(unsigned long long)peak_of(w, ESIM_LAB_SERVER), e->client_peak, e->evictions, (unsigned long long)cmin,
		(unsigned long long)cmax, (unsigned long long)lmax);
	printf("measure %s: encoder side %" PRIu64 " (tick arena %" PRIu64 " less store %" PRIu64 ") work %" PRIu64
		" x %u not_remembered %" PRIu64 " enc_held %" PRIu64 " events_lost %" PRIu64 "\n", w->sc->name,
		e->tick_held - e->store_bytes, e->tick_held, e->store_bytes, e->enc_entities,
		(unsigned)KPNP_SNAPENC_WORK_ENTRY, e->not_remembered, e->enc_held, e->events_lost);
}

void esim_repl_end(esim_world *w)
{
	esim_repl *r = w->repl;
	uint32_t i;

	if (r == NULL) {
		return;
	}
	memset(&r->end, 0, sizeof r->end);
	end_server(w, &r->end);
	for (i = 0u; i < w->sc->npeers; i++) {
		end_peer(w, &w->peer[i], &r->end);
		check_peer(w, &w->peer[i]);
	}
	end_removals(w);
	trace_bound(w);
	esim_line(w, "end world: held %" PRIu64 " evicted %" PRIu64 " no_base %" PRIu64 " evictions %" PRIu64
		" unranked %" PRIu64 " from_baseline %" PRIu64 " events_lost %" PRIu64 " rel_missing %" PRIu64
		" cmds_missing %" PRIu64 " dropped %" PRIu64 "/%" PRIu64 " incomplete %" PRIu64 " direct_dropped %" PRIu64,
		r->end.held, r->end.evicted, r->end.no_base, r->end.evictions, r->end.unranked, r->end.from_baseline,
		r->end.events_lost, r->end.rel_missing, r->end.cmds_missing, r->end.events_dropped, r->end.s_events_dropped,
		r->end.incomplete, r->end.direct_dropped);
	print_measures(w);
}

/* ---- facts ---- */

typedef struct end_fact {
	const char *name;
	size_t off;
} end_fact;

#define EF(member) {#member, offsetof(esim_rend, member)}

static const end_fact END_FACTS[] = {
	EF(held), EF(evicted), EF(no_base), EF(rel_missing), EF(c_diag), EF(c_closed), EF(incomplete),
	EF(events_dropped), EF(direct_dropped), EF(late_unshown), EF(unranked), EF(from_baseline), EF(events_lost),
	EF(evictions), EF(enc_entities), EF(client_peak), EF(evict_last), EF(no_room), EF(server_over), EF(cmds_missing),
	EF(s_events_dropped), EF(unrel_missing), EF(evicted_min), EF(late_table_missing)};

bool esim_repl_fact(const esim_world *w, const char *fact, uint64_t *out)
{
	size_t i;

	if (w->repl == NULL) {
		return false;
	}
	if (count_fact_value(w, fact, 0u, w->sc->npeers, out)) {
		return true;
	}
	for (i = 0u; i < sizeof END_FACTS / sizeof END_FACTS[0]; i++) {
		if (strcmp(END_FACTS[i].name, fact) == 0) {
			memcpy(out, (const uint8_t *)&w->repl->end + END_FACTS[i].off, sizeof *out);
			return true;
		}
	}
	return false;
}
