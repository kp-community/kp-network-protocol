/* SPDX-License-Identifier: GPL-2.0-or-later */
/* kpnp-peer's UDP socket on posix (peer.h). Until the stage that builds it, none can be opened. */

#include "peer.h"

bool peer_udp_open(peer_udp **out, uint16_t port)
{
	(void)port;
	*out = NULL;
	return false;
}

uint16_t peer_udp_port(const peer_udp *u)
{
	(void)u;
	return 0u;
}

bool peer_udp_send(peer_udp *u, const kpnp_addr *to, kpnp_span b)
{
	(void)u;
	(void)to;
	(void)b;
	return false;
}

int peer_udp_recv(peer_udp *u, kpnp_addr *from, kpnp_mspan b, size_t *n, uint64_t wait_us)
{
	(void)u;
	(void)from;
	(void)b;
	(void)n;
	(void)wait_us;
	return -1;
}

void peer_udp_close(peer_udp *u)
{
	(void)u;
}
