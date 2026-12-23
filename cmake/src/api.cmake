# SPDX-License-Identifier: GPL-2.0-or-later
# The endpoints' core; each replication area's calls have a fragment of their own, api_<side>_<area>.cmake.
kpnp_add_sources(api src/endpoint/kpnp_server.c src/endpoint/kpnp_server_args.c src/endpoint/kpnp_server_front.c
	src/endpoint/kpnp_server_demux.c src/endpoint/kpnp_server_conn.c src/endpoint/kpnp_server_events.c
	src/endpoint/kpnp_server_level.c src/endpoint/kpnp_client.c src/endpoint/kpnp_client_front.c
	src/endpoint/kpnp_client_bind.c src/endpoint/kpnp_client_conn.c src/endpoint/kpnp_client_events.c
	src/endpoint/kpnp_demo.c
	src/endpoint/kpnp_bind_expand.c src/endpoint/kpnp_endmem.c src/endpoint/kpnp_endpump.c src/endpoint/kpnp_endconf.c
	src/endpoint/kpnp_endsum.c src/endpoint/kpnp_endevents.c)
