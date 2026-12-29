/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The checks of the endpoint simulator that judge an ending event, a client's extensions, the events of a whole
   run and the expect lines (esim_world.h). Written from kpnp/kpnp.h, kpnp/diag.h and the RFC. */

#include <inttypes.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esim_repl.h"
#include "esim_world.h"
#include "sim_stat.h"
#include "sim_text.h"

/* ---- summaries ---- */

/* Members of kpnp_conn_stats that are not counters or maxima: a later value may be lower. */
static bool may_fall(const char *name)
{
	return strcmp(name, "rtt_latest") == 0 || strcmp(name, "rtt_min") == 0 || strcmp(name, "rtt_smoothed") == 0;
}

static void check_counts(esim_world *w, char side, const esim_peer *p, const kpnp_conn_summary *s)
{
	uint64_t sum = 0u;
	size_t i;

	if (s->diag_counts == NULL || s->diag_code_count != (size_t)kpnp_diag_count() + 1u) {
		esim_breach(w, "%s %c: the summary's counts are not kpnp_diag_count() + 1", p->cfg->name, side);
		return;
	}
	if (s->diag_counts[0] != 0u) {
		esim_breach(w, "%s %c: the summary counts code 0", p->cfg->name, side);
	}
	for (i = 0u; i < s->diag_code_count; i++) {
		sum += s->diag_counts[i];
	}
	if (sum != s->stats->diagnostics) {
		esim_breach(w, "%s %c: diagnostics %" PRIu64 " is not the sum of the counts %" PRIu64, p->cfg->name, side,
			s->stats->diagnostics, sum);
	}
	if (s->close_diag != 0u && (s->close_diag >= s->diag_code_count || s->diag_counts[s->close_diag] == 0u)) {
		esim_breach(w, "%s %c: close_diag %u is not counted", p->cfg->name, side, s->close_diag);
	}
}

void esim_check_summary(esim_world *w, char side, const esim_peer *p, const kpnp_conn_summary *s,
	const kpnp_conn_stats *pull)
{
	uint32_t i;

	if (s == NULL || s->stats == NULL) {
		esim_breach(w, "%s %c: an ending event without a summary or statistics", p->cfg->name, side);
		return;
	}
	check_counts(w, side, p, s);
	if ((side == 'c') != (s->peer == NULL)) {
		esim_breach(w, "%s %c: the summary's peer address", p->cfg->name, side);
	}
	if (pull == NULL) {
		return;
	}
	if (pull->opened.v != s->stats->opened.v) {
		esim_breach(w, "%s %c: opened %" PRIu64 " in the summary, %" PRIu64 " pulled", p->cfg->name, side,
			s->stats->opened.v, pull->opened.v);
	}
	for (i = 1u; i < sim_stat_count(); i++) {
		uint64_t now = sim_stat_value(s->stats, i);
		uint64_t then = sim_stat_value(pull, i);

		if (now < then && !may_fall(sim_stat_name(i))) {
			esim_breach(w, "%s %c: %s %" PRIu64 " in the summary, below %" PRIu64 " pulled before", p->cfg->name, side,
				sim_stat_name(i), now, then);
		}
	}
}

/* ---- identifiers ---- */

void esim_check_new_cid(esim_world *w, kpnp_conn_id c)
{
	size_t i;

	if (c.v == 0u) {
		esim_breach(w, "the identifier zero was given");
	}
	for (i = 0u; i < w->nended; i++) {
		if (w->ended[i].cid == c.v && w->now < w->ended[i].at + ESIM_HOLD_US) {
			esim_breach(w, "identifier %08" PRIx32 " given again %" PRIu64 " us after its connection ended", c.v,
				w->now - w->ended[i].at);
		}
	}
}

void esim_note_ended_cid(esim_world *w, kpnp_conn_id c)
{
	if (w->nended == w->cap_ended) {
		size_t cap = w->cap_ended == 0u ? 16u : w->cap_ended * 2u;
		esim_ended_id *grown = realloc(w->ended, cap * sizeof *grown);

		if (grown == NULL) {
			esim_breach(w, "out of memory for the ended identifiers");
			return;
		}
		w->ended = grown;
		w->cap_ended = cap;
	}
	w->ended[w->nended].cid = c.v;
	w->ended[w->nended].at = w->now;
	w->nended++;
}

/* ---- extensions ---- */

static bool offered(const esim_peer *p, const kpnp_ext_info *e)
{
	uint32_t i;

	for (i = 0u; i < p->cfg->ext.n; i++) {
		size_t n = strlen(p->cfg->ext.name[i]);

		if (e->name.len == n && memcmp(e->name.text, p->cfg->ext.name[i], n) == 0) {
			return true;
		}
	}
	return false;
}

void esim_check_client_ext(esim_world *w, esim_peer *p, const kpnp_ev_hello *h)
{
	size_t i;
	size_t j;

	for (i = 0u; i < h->ext_count; i++) {
		const kpnp_ext_info *e = kpnp_strided_at(h->ext, i);

		if (!offered(p, e)) {
			esim_breach(w, "%s: an extension in use that the client did not offer", p->cfg->name);
		}
		if (e->base != 0u && (e->base < KPNP_EXT_BASE_MIN || e->base % KPNP_EXT_BLOCK != 0u)) {
			esim_breach(w, "%s: base %" PRIu64 " is no block of 4.7", p->cfg->name, e->base);
		}
		for (j = 0u; j < i; j++) {
			const kpnp_ext_info *f = kpnp_strided_at(h->ext, j);

			if (e->base != 0u && f->base == e->base) {
				esim_breach(w, "%s: base %" PRIu64 " given twice", p->cfg->name, e->base);
			}
		}
	}
}

/* ---- the events of a run ---- */

static void account(esim_world *w, const esim_peer *p, const char *what, uint64_t got, uint64_t sent)
{
	if (got != sent) {
		esim_breach(w, "%s: %" PRIu64 " %s events for %" PRIu64 " sent", p->cfg->name, got, what, sent);
	}
}

void esim_check_accounts(esim_world *w)
{
	uint32_t i;

	for (i = 0u; i < w->sc->npeers; i++) {
		esim_peer *p = &w->peer[i];
		const esim_result *r = &p->res;
		uint64_t end = p->ended_at < w->sc->run_until ? p->ended_at : w->sc->run_until;

		if (p->cfg->kind != ESIM_PEER_KPNP || r->s_connected == 0u || r->c_connected == 0u || p->crashed ||
			end < p->sent.last + ESIM_SETTLE_US) {
			continue;
		}
		p->res.s_accounted = 1u;
		account(w, p, "LEVEL", r->c_level, p->sent.levels);
		account(w, p, "READY", r->c_ready, p->sent.levels);
		account(w, p, "client PARAM", r->c_param, p->sent.sparam);
		account(w, p, "ENTER", r->s_enter, p->sent.enter);
		account(w, p, "COMMAND", r->s_command, p->sent.console);
		account(w, p, "USERINFO", r->s_userinfo, p->sent.userinfo);
		account(w, p, "server PARAM", r->s_param, p->sent.param);
	}
}

void esim_check_clients(esim_world *w)
{
	uint32_t i;

	for (i = 0u; i < w->sc->npeers; i++) {
		const esim_peer *p = &w->peer[i];

		if (p->cfg->kind == ESIM_PEER_KPNP && p->rnd.calls != 0u) {
			esim_breach(w, "%s: the client drew %" PRIu64 " random numbers", p->cfg->name, p->rnd.calls);
		}
	}
}

/* ---- expect lines ---- */

#define FACT(name) {#name, offsetof(esim_result, name)}

static const struct {
	const char *name;
	size_t off;
} FACTS[] = {
	FACT(s_requests), FACT(s_answers), FACT(s_refusals), FACT(s_silent), FACT(s_p32), FACT(s_cids),
	FACT(s_connected), FACT(s_closed), FACT(s_replaced), FACT(s_enter), FACT(s_command), FACT(s_userinfo),
	FACT(s_param), FACT(s_diag), FACT(s_cause), FACT(s_reason), FACT(s_reason_off), FACT(s_close_diag), FACT(s_ok),
	FACT(s_discarded), FACT(s_not_mine), FACT(s_version), FACT(s_ext), FACT(s_sum_ext), FACT(s_lost),
	FACT(c_aout), FACT(c_connected), FACT(c_level), FACT(c_class), FACT(c_bound), FACT(c_ready), FACT(c_param),
	FACT(c_diag), FACT(c_closed), FACT(c_cause), FACT(c_reason), FACT(c_close_diag), FACT(c_ext), FACT(c_ext_block),
	FACT(c_datagrams), FACT(c_lost),
	FACT(p_answers), FACT(p_prints), FACT(p_print_len), FACT(p_request_len), FACT(p_sent), FACT(p_replies),
	FACT(p_not_mine), FACT(s_accounted), FACT(s_close_dgs), FACT(s_answer_at), FACT(s_rx_at), FACT(s_end_at),
	FACT(s_end_after_answer), FACT(s_end_after_rx), FACT(c_answer_at), FACT(c_end_at), FACT(c_end_after_answer),
	FACT(c_gap_max), FACT(s_s0_sent), FACT(s_s0_resent)
};

/* end less start, or 0 when either is missing. */
static uint64_t after(uint64_t end, uint64_t start)
{
	return end != 0u && start != 0u && end >= start ? end - start : 0u;
}

/* The value of a fact of r ("s.closed", "c.sum.levels"): 1, or 0 when there is no such fact. */
static int fact_value(const esim_result *r, const char *fact, uint64_t *out)
{
	char key[ESIM_FACT_BYTES];
	size_t n = strlen(fact);
	size_t i;

	if (n < 3u || fact[1] != '.' || n >= sizeof key) {
		return 0;
	}
	if (strncmp(fact + 2, "sum.", 4u) == 0) {
		const kpnp_conn_stats *st = fact[0] == 's' ? &r->s_sum : &r->c_sum;
		uint32_t k;

		for (k = 0u; k < sim_stat_count(); k++) {
			if (strcmp(sim_stat_name(k), fact + 6) == 0) {
				*out = sim_stat_value(st, k);
				return 1;
			}
		}
		return 0;
	}
	memcpy(key, fact, n + 1u);
	key[1] = '_';
	for (i = 0u; i < sizeof FACTS / sizeof FACTS[0]; i++) {
		if (strcmp(FACTS[i].name, key) == 0) {
			memcpy(out, (const uint8_t *)r + FACTS[i].off, sizeof *out);
			return 1;
		}
	}
	return 0;
}

/* The figures of a peer that its end gives: for a client still live, the gap from its last snapshot to the time
   the engines stop (the end of the run without a world), and the server's stream 0 bytes from its latest statistics
   of the connection or from its summary. */
static void end_figures(const esim_world *w, esim_peer *p)
{
	esim_result *r = &p->res;
	const kpnp_conn_stats *st = p->has_s_pull ? &p->s_pull : &r->s_sum;
	uint64_t stop = w->repl != NULL && w->repl->stop_at < w->now ? w->repl->stop_at : w->now;

	if (r->c_snap_at != 0u && !p->over && stop > r->c_snap_at && stop - r->c_snap_at > r->c_gap_max) {
		r->c_gap_max = stop - r->c_snap_at;
	}
	r->s_s0_sent = st->stream0_sent;
	r->s_s0_resent = st->stream0_resent;
}

void esim_check_expects(esim_world *w)
{
	uint32_t i;

	for (i = 0u; i < w->sc->npeers; i++) {
		esim_result *r = &w->peer[i].res;

		r->s_lost = r->s_sum.lost_by_count + r->s_sum.lost_by_time;
		r->c_lost = r->c_sum.lost_by_count + r->c_sum.lost_by_time;
		r->s_close_dgs = w->peer[i].n_close[1];
		r->s_end_after_answer = after(r->s_end_at, r->s_answer_at);
		r->s_end_after_rx = after(r->s_end_at, r->s_rx_at);
		r->c_end_after_answer = after(r->c_end_at, r->c_answer_at);
		end_figures(w, &w->peer[i]);
	}
	for (i = 0u; i < w->sc->nexpects; i++) {
		const esim_expect *e = &w->sc->expect[i];
		bool world = e->peer == ESIM_PEER_WORLD;
		const char *name = world ? "world" : w->peer[e->peer].cfg->name;
		uint64_t got = 0u;
		bool found = world ? esim_repl_fact(w, e->fact, &got) : fact_value(&w->peer[e->peer].res, e->fact, &got);
		bool counted = !world && !found && esim_repl_peer_fact(w, e->peer, e->fact, &got);

		if ((world || counted) && w->judge_off) {
			continue; /* the lab run has no judge: nothing of the world, and no count of its judge, is asserted */
		}
		if (!found && !counted) {
			esim_breach(w, "expect %s: no fact %s", name, e->fact);
		} else if (!sim_op_holds(e->op, got, e->value)) {
			esim_breach(w, "expect %s %s %s %" PRIu64 ": it is %" PRIu64, name, e->fact, sim_op_word(e->op), e->value,
				got);
		}
	}
}
