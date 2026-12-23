# SPDX-License-Identifier: GPL-2.0-or-later
# The session core; each replication area has its own fragment, cmake/src/session_<area>.cmake.
kpnp_add_sources(session src/conn/kpnp_session.c src/conn/kpnp_session_rx.c src/conn/kpnp_session_level.c
	src/conn/kpnp_session_hold.c)
