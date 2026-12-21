/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The virtual link of the simulator (sim_link.h). */

#include "sim_link.h"

#include <string.h>

#define MILLION UINT64_C(1000000)
#define PER_MILLE 1000u
#define RATE_MAX UINT64_C(10000000000)

void sim_link_init(sim_link *l, const sim_link_cfg *cfg, uint64_t seed)
{
	memset(l, 0, sizeof *l);
	l->cfg = *cfg;
	l->rng = kpnp_test_rand_seed(seed);
}

/* A value below n (n above zero), from the link's generator; one draw per call. */
static uint64_t draw(sim_link *l, uint64_t n)
{
	return kpnp_test_rand_next(&l->rng) % n;
}

static int chance(sim_link *l, uint32_t per_mille)
{
	return per_mille != 0u && draw(l, PER_MILLE) < per_mille;
}

/* The burst model: one step per datagram, then whether this one is lost. */
static int lost_now(sim_link *l)
{
	const sim_link_cfg *c = &l->cfg;

	if (c->to_bad_pm != 0u) {
		if (l->bad) {
			l->bad = !chance(l, c->to_good_pm);
		} else {
			l->bad = chance(l, c->to_bad_pm);
		}
		if (l->bad) {
			return chance(l, c->bad_loss_pm);
		}
	}
	return chance(l, c->loss_pm);
}

/* Bytes waiting in the bottleneck at now, rounded up. */
static uint64_t backlog(const sim_link *l, uint64_t now)
{
	uint64_t rate = l->cfg.rate > RATE_MAX ? RATE_MAX : l->cfg.rate;

	if (l->free_at <= now) {
		return 0u;
	}
	return ((l->free_at - now) * rate + MILLION - 1u) / MILLION;
}

/* The bottleneck: false when the queue has no room; else sets *left to the time the datagram leaves it. */
static int bottleneck(sim_link *l, uint64_t now, size_t len, uint64_t *left)
{
	uint64_t rate = l->cfg.rate > RATE_MAX ? RATE_MAX : l->cfg.rate;
	uint64_t start = l->free_at > now ? l->free_at : now;

	if (rate == 0u) {
		*left = now;
		return 1;
	}
	if (l->cfg.queue_bytes != 0u && backlog(l, now) + len > l->cfg.queue_bytes) {
		return 0;
	}
	l->free_at = start + ((uint64_t)len * MILLION + rate - 1u) / rate;
	*left = l->free_at;
	return 1;
}

static void arrivals(sim_link *l, uint64_t left, sim_link_out *out)
{
	const sim_link_cfg *c = &l->cfg;
	uint64_t at = left + c->delay_us + draw(l, c->jitter_us + 1u);

	out->fate = SIM_FATE_ARRIVES;
	out->copies = 1u;
	if (chance(l, c->reorder_pm)) {
		at += c->reorder_us;
		out->reordered = 1;
		l->counts.reordered++;
	}
	out->at[0] = at;
	if (chance(l, c->dup_pm)) {
		out->copies = 2u;
		out->at[1] = at + 1u + draw(l, c->jitter_us + 1000u);
		l->counts.duplicated++;
	}
	l->counts.arrived += out->copies;
}

void sim_link_send(sim_link *l, uint64_t now, size_t len, sim_link_out *out)
{
	uint64_t left;

	memset(out, 0, sizeof *out);
	l->counts.sent++;
	if (l->cfg.mtu != 0u && len > l->cfg.mtu) {
		out->fate = SIM_FATE_MTU_DROP;
		l->counts.dropped_mtu++;
		return;
	}
	if (lost_now(l)) {
		out->fate = SIM_FATE_LOST;
		l->counts.lost++;
		return;
	}
	if (!bottleneck(l, now, len, &left)) {
		out->fate = SIM_FATE_QUEUE_DROP;
		l->counts.dropped_queue++;
		return;
	}
	arrivals(l, left, out);
}
