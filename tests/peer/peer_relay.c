/* SPDX-License-Identifier: GPL-2.0-or-later */
/* kpnp-peer's relay (peer.h). Until the stage that builds it, none can be opened. */

#include "peer.h"

bool peer_relay_open(peer_relay **out, uint16_t target, const sim_link_cfg *up, const sim_link_cfg *down,
	uint64_t seed)
{
	(void)target;
	(void)up;
	(void)down;
	(void)seed;
	*out = NULL;
	return false;
}

uint16_t peer_relay_port(const peer_relay *r)
{
	(void)r;
	return 0u;
}

void peer_relay_step(peer_relay *r, uint64_t now_us, uint64_t wait_us)
{
	(void)r;
	(void)now_us;
	(void)wait_us;
}

void peer_relay_close(peer_relay *r)
{
	(void)r;
}
