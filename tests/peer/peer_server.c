/* SPDX-License-Identifier: GPL-2.0-or-later */
/* kpnp-peer's server role (peer.h). Until the stage that builds it, it fails at once. */

#include "peer.h"

int peer_serve(const peer_opts *o, peer_log *l)
{
	(void)o;
	(void)l;
	return 1;
}
