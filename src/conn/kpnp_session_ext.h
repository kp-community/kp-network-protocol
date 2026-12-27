/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The messages of an extension's block (4.7, 6.3), as the session takes and sends them. The library does not read
   their bodies: a message whose type lies in the block of an extension active on the connection is kept as it
   arrived and given as one KPNP_SESEV_EXT_MESSAGE event, odd or even; a message to send is one SEND_S0, SEND_S1 or
   SEND_DIRECT action. A type of 64 and above in no active block is the base's (6.3: skipped when even, a protocol
   error when odd). Which extension a type belongs to, and the bases, are the parameter state's
   (kpnp_params_ext_of, kpnp_params_ext_named, kpnp_params_ext_bases). */

#ifndef KPNP_SESSION_EXT_H
#define KPNP_SESSION_EXT_H

#include <stdbool.h>

#include "conn/kpnp_session.h"

/* 5.5, 4.7: a message of an extension's block sent directly is dropped when it has not gone this long (250
   milliseconds) after the call that queued it. */
#define KPNP_SESSION_EXT_DIRECT_LIFE_US UINT64_C(250000)

/* Whether a message of type t that came in place is one of an extension's: its type lies in the block of an active
   extension, and the place is D, S0, or S1 with the peer a server (a client has no stream 1, 6.4). */
bool kpnp_session_ext_owns(const kpnp_session *s, kpnp_msg_type t, kpnp_reg_place place);

/* 4.7: a message of an extension's block that kpnp_session_ext_owns holds, given as one KPNP_SESEV_EXT_MESSAGE event
   with the type, the place and the body. Its body stays where it stands (valid until no event waits, see
   kpnp_session.h), except on a server whose hold queue holds messages of stream 0 (10): a message inside stream 0
   then keeps stream 0's order behind them (kpnp_session_hold_ext). */
void kpnp_session_ext_rx(kpnp_session *s, kpnp_msg_type t, kpnp_reg_place place, kpnp_span body);

/* 4.7: sends one message of type t, which must lie in the block of an active extension, to the peer in place (D, S0,
   or S1 from a server): the action SEND_DIRECT, SEND_S0 or SEND_S1 whose body is body, as the caller's bytes stand
   (the endpoint carries the action out before it returns), a direct one dropped KPNP_SESSION_EXT_DIRECT_LIFE_US
   after now. The room is the endpoint's to check before the call, as for every send of a server's. KPNP_E_INVALID
   for a type in no active block, a place the side lacks or an invalid span; the session's gate otherwise
   (kpnp_session_gate_send). Nothing changes on a refusal. */
kpnp_result kpnp_session_ext_send(kpnp_session *s, kpnp_msg_type t, kpnp_reg_place place, kpnp_span body,
	kpnp_time_us now);

#endif /* KPNP_SESSION_EXT_H */
