/* SPDX-License-Identifier: GPL-2.0-or-later */
/* kpnp-peer's log (peer.h). Until the stage that builds it, nothing is logged. */

#include "peer.h"

peer_log *peer_log_open(const char *path)
{
	(void)path;
	return NULL;
}

void peer_log_event(peer_log *l, uint64_t t_us, const char *side, uint32_t conn, const char *what,
	const char *detail)
{
	(void)l;
	(void)t_us;
	(void)side;
	(void)conn;
	(void)what;
	(void)detail;
}

void peer_log_close(peer_log *l, bool ok, const char *why)
{
	(void)l;
	(void)ok;
	(void)why;
}
