/* SPDX-License-Identifier: GPL-2.0-or-later */
/* kpnp-peer's judge of a client's run against the world (peer.h). Until the stage that builds it, it judges
   nothing and finds no difference. */

#include "peer.h"

peer_judge *peer_judge_create(uint64_t seed)
{
	(void)seed;
	return NULL;
}

void peer_judge_snapshot(peer_judge *j, const kpnp_client *c, kpnp_snap_num n, kpnp_tick tick)
{
	(void)j;
	(void)c;
	(void)n;
	(void)tick;
}

bool peer_judge_ok(const peer_judge *j, const char **why)
{
	(void)j;
	*why = "";
	return true;
}

void peer_judge_destroy(peer_judge *j)
{
	(void)j;
}
