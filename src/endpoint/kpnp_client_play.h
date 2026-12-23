/* SPDX-License-Identifier: GPL-2.0-or-later */
/* What a demo player calls of the client (13): the client inside the player, kept in kpnp_client.c and
   kpnp_client_play.c. The player is the demo component and reaches the client only through this header. */

#ifndef KPNP_CLIENT_PLAY_H
#define KPNP_CLIENT_PLAY_H

#include <stdbool.h>
#include <stdint.h>

#include "conn/kpnp_delivery.h"
#include "kpnp/kpnp.h"

/* 13: the client inside a demo player, from the player's configuration (checked by the caller): no random port,
   player set, state NEW. On failure *out is NULL and nothing is held. In kpnp_client.c. */
kpnp_result kpnp_cli_player_create(const kpnp_demo_player_config *cfg, kpnp_client **out);

/* 13, 4.5: the records of kind 2 and 1: the server's body names the version; the connection opens with the limits
   and extensions of the client's body; the server's body is given (KPNP_CEV_CONNECTED). KPNP_E_LIMIT: a limit of the
   client's body above the player's own; KPNP_E_PROTOCOL: a body the client refuses (play ends); an extension the
   library lacks ends play (cause DEMO). */
kpnp_result kpnp_cli_play_hello(kpnp_client *c, kpnp_span client_hello, kpnp_span server_hello);

/* 13, 6.5: one message of a record (place S0 for kind 3, D for kind 4, seq the player's) by the rules of 6.3 and
   6.5: a CLOSE ends play as a peer's close; any other through kpnp_endpump_give. kpnp_session_recv's result, or
   KPNP_E_CLOSED once play has ended. KPNP_E_PROTOCOL ends play. */
kpnp_result kpnp_cli_play_msg(kpnp_client *c, const kpnp_delivery_msg *m, kpnp_time_us now);

/* 13: play ended without a fault of the file's: the one KPNP_CEV_CLOSED, cause KPNP_CAUSE_DEMO, diag 0 (kind 5),
   KPNP_DIAG_DEMO_CUT, _BROKEN, _EXT or _LIMIT, by_peer 0. Once; nothing after a close already queued. */
void kpnp_cli_play_end(kpnp_client *c, uint32_t diag, kpnp_time_us now);

/* Whether the client can take the events of one more message: a step's entries in its ring, and no backlog. */
bool kpnp_cli_play_room(const kpnp_client *c);

#endif /* KPNP_CLIENT_PLAY_H */
