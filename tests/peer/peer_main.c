/* SPDX-License-Identifier: GPL-2.0-or-later */
/* kpnp-peer's command line (peer.h). Until the stage that builds it, no command line is accepted. */

#include <stdio.h>

#include "peer.h"

bool peer_opts_parse(int argc, char **argv, peer_opts *o, const char **why)
{
	(void)argc;
	(void)argv;
	(void)o;
	*why = "no command is built yet";
	return false;
}

int main(int argc, char **argv)
{
	peer_opts o;
	const char *why = "";

	if (!peer_opts_parse(argc, argv, &o, &why)) {
		(void)fprintf(stderr, "kpnp-peer: %s\nusage: kpnp-peer serve|connect|pair [options]\n", why);
		return 2;
	}
	return 3;
}
