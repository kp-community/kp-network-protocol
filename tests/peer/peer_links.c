/* SPDX-License-Identifier: GPL-2.0-or-later */
/* kpnp-peer's link profiles (peer.h), by name, for the relay of pair mode. Four are the links of the endpoint
   simulator's scenarios, so that a peer run and a simulated run see the same network: wan (repl-1-clean), loss
   (repl-8-level), lossy (repl-8-loss-5) and loss20 (repl-64-loss-20). lan, jitter and burst are the peer's own. */

#include <string.h>

#include "peer.h"

typedef struct peer_link_entry {
	const char *name;
	sim_link_cfg cfg;
} peer_link_entry;

static const peer_link_entry LINKS[] = {
	{"lan", {.delay_us = 500u}},
	{"wan", {.delay_us = 20000u}},
	{"jitter", {.delay_us = 20000u, .jitter_us = 5000u}},
	{"loss", {.loss_pm = 50u, .delay_us = 20000u, .jitter_us = 5000u}},
	{"lossy",
		{.loss_pm = 50u, .delay_us = 20000u, .jitter_us = 5000u, .reorder_pm = 20u, .reorder_us = 30000u,
			.dup_pm = 10u}},
	{"loss20", {.loss_pm = 200u, .delay_us = 20000u, .jitter_us = 5000u, .reorder_pm = 50u, .reorder_us = 30000u}},
	{"burst",
		{.loss_pm = 20u, .bad_loss_pm = 500u, .to_bad_pm = 20u, .to_good_pm = 200u, .delay_us = 20000u,
			.jitter_us = 5000u}},
};

const sim_link_cfg *peer_link(const char *name)
{
	size_t i;

	if (name == NULL) {
		return NULL;
	}
	for (i = 0u; i < sizeof LINKS / sizeof LINKS[0]; i++) {
		if (strcmp(LINKS[i].name, name) == 0) {
			return &LINKS[i].cfg;
		}
	}
	return NULL;
}
