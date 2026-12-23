/* SPDX-License-Identifier: GPL-2.0-or-later */
/* kpnp-peer's pair mode (peer.h, peer_roles.h): a server and its clients in one process, over UDP on 127.0.0.1.
   With a link profile each client reaches the server through a relay that applies the profile each way, so the
   run sees loss, delay, reordering and duplicates; the world is the seed's, and each client judges what it reads
   against it. One process, so none is left behind. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kpnp_test_rand.h"
#include "peer_roles.h"

#define GRACE_US UINT64_C(2000000)
#define STEP_WAIT_US 500u

typedef struct pair {
	peer_srv *srv;
	uint32_t n;
	peer_cli *cli[PEER_SLOTS];
	peer_relay *relay[PEER_SLOTS];
} pair;

static void pair_close(pair *p)
{
	uint32_t i;

	for (i = 0u; i < p->n; i++) {
		peer_cli_close(p->cli[i]);
		if (p->relay[i] != NULL) {
			peer_relay_close(p->relay[i]);
		}
	}
	peer_srv_close(p->srv);
}

/* The server and the clients, each through its relay when there is a link; false when one cannot be made. */
static bool pair_open(pair *p, const peer_opts *o, peer_log *l, const sim_link_cfg *link)
{
	kpnp_test_rand g = kpnp_test_rand_seed(o->seed);
	uint32_t i;
	uint16_t port;

	p->srv = peer_srv_open(o, l, 0u);
	if (p->srv == NULL) {
		return false;
	}
	port = peer_srv_port(p->srv);
	for (i = 0u; i < p->n; i++) {
		uint16_t to = port;
		uint64_t relay_seed = kpnp_test_rand_next(&g);

		if (link != NULL) {
			if (!peer_relay_open(&p->relay[i], port, link, link, relay_seed)) {
				return false;
			}
			to = peer_relay_port(p->relay[i]);
		}
		p->cli[i] = peer_cli_open(o, l, i, to);
		if (p->cli[i] == NULL) {
			return false;
		}
	}
	return true;
}

static void pair_step(pair *p, uint64_t now)
{
	uint32_t i;

	peer_srv_step(p->srv, now, STEP_WAIT_US);
	for (i = 0u; i < p->n; i++) {
		if (p->relay[i] != NULL) {
			peer_relay_step(p->relay[i], now, 0u);
		}
		peer_cli_step(p->cli[i], now, 0u);
	}
}

static bool pair_over(const pair *p)
{
	uint32_t i;

	for (i = 0u; i < p->n; i++) {
		if (!peer_cli_over(p->cli[i])) {
			return false;
		}
	}
	return true;
}

/* Runs for o->seconds, then asks every client to end and waits for each to take its CLOSED event. */
static void pair_run(pair *p, uint64_t seconds)
{
	uint64_t start = peer_clock_us();
	uint64_t end = start + seconds * UINT64_C(1000000);
	bool finished = false;
	uint64_t now;
	uint32_t i;

	while ((now = peer_clock_us()) < end + GRACE_US && !pair_over(p)) {
		if (now >= end && !finished) {
			finished = true;
			for (i = 0u; i < p->n; i++) {
				peer_cli_finish(p->cli[i]);
			}
		}
		pair_step(p, now);
	}
}

/* Every part's verdict; the first reason is logged and returned. */
static bool pair_judge(const pair *p, const peer_opts *o, peer_log *l, const char **why)
{
	uint32_t i;
	bool ok = peer_srv_ok(p->srv, true, why);

	for (i = 0u; i < p->n && ok; i++) {
		ok = peer_cli_over(p->cli[i]) && peer_cli_ok(p->cli[i], why);
		if (!ok && **why == '\0') {
			*why = "a client did not end in time";
		}
	}
	if (ok && o->demo != NULL) {
		ok = peer_cli_replay(o, why);
	}
	peer_log_event(l, 0u, "pair", 0u, ok ? "pass" : "fail", *why);
	return ok;
}

int peer_pair(const peer_opts *o, peer_log *l)
{
	pair p;
	const sim_link_cfg *link = o->link != NULL ? peer_link(o->link) : NULL;
	const char *why = "";
	bool ok;

	memset(&p, 0, sizeof p);
	p.n = o->clients != 0u ? o->clients : 1u;
	if (!pair_open(&p, o, l, link)) {
		pair_close(&p);
		return 3;
	}
	pair_run(&p, o->seconds);
	ok = pair_judge(&p, o, l, &why);
	pair_close(&p);
	return ok ? 0 : 1;
}
