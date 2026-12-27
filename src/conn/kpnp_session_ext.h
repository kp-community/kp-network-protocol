/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The messages of an extension's block (4.7, 6.3), as the session takes and sends them. The library does not read
   their bodies: a message whose type lies in the block of an extension active on the connection is kept as it
   arrived and given as one KPNP_SESEV_EXT_MESSAGE event, odd or even; a message to send is one SEND_S0, SEND_S1 or
   SEND_DIRECT action. A type of 64 and above in no active block is the base's (6.3: skipped when even, a protocol
   error when odd). */

#ifndef KPNP_SESSION_EXT_H
#define KPNP_SESSION_EXT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "conn/kpnp_session.h"

/* 5.5, 4.7: a message of an extension's block sent directly is dropped when it has not gone this long (250
   milliseconds) after the call that queued it. */
#define KPNP_SESSION_EXT_DIRECT_LIFE_US UINT64_C(250000)

/* Whether a message of type t that came in place is one of an extension's: its type lies in the block of an active
   extension, and the place is D, S0, or S1 with the peer a server (a client has no stream 1, 6.4). */
bool kpnp_session_ext_owns(const kpnp_session *s, kpnp_reg_place place, kpnp_msg_type t);

/* 4.7: a message of an extension's block that kpnp_session_ext_owns holds: its body kept where it stands (it stays
   valid until no event waits, see kpnp_session.h), and one KPNP_SESEV_EXT_MESSAGE event queued with the type, the
   place and the body. Always KPNP_OK. */
kpnp_result kpnp_session_ext_rx(kpnp_session *s, kpnp_msg_type t, kpnp_reg_place place, kpnp_span body);

/* 4.7: the extension whose block holds type t, as the connection's parameter state keeps its name (valid for the
   life of the session), and t less its base into *offset; NULL, *offset untouched, when no active extension holds t. */
const kpnp_ext_name *kpnp_session_ext_name(const kpnp_session *s, kpnp_msg_type t, uint32_t *offset);

/* 4.7: the type of the message the extension named name (a NUL-terminated name as the caller offered it) has at offset
   (0 to 31): its active base plus offset, into *t; false, *t untouched, when no extension of that name is active with
   a block (a base of 0 numbers nothing) or offset is 32 or more. */
bool kpnp_session_ext_type(const kpnp_session *s, const char *name, size_t offset, kpnp_msg_type *t);

/* 4.7: the bases of the blocks of the active extensions (those with a base other than 0, in the order of the active
   list) into out, at most cap; how many there are, which the parameter state bounds at KPNP_PARAMS_MAX_EXT. */
size_t kpnp_session_ext_bases(const kpnp_session *s, uint64_t *out, size_t cap);

/* 4.7: sends one message of type t, which must lie in the block of an active extension, to the peer in place (D, S0,
   or S1 from a server): the action SEND_DIRECT, SEND_S0 or SEND_S1 whose body is body, as the caller's bytes stand
   (the endpoint carries the action out before it returns), a direct one dropped KPNP_SESSION_EXT_DIRECT_LIFE_US
   after now. The room is the endpoint's to check before the call, as for every send of a server's. KPNP_E_INVALID
   for a type in no active block, a place the side lacks or an invalid span; the session's gate otherwise
   (kpnp_session_gate_send). Nothing changes on a refusal. */
kpnp_result kpnp_session_ext_send(kpnp_session *s, kpnp_msg_type t, kpnp_reg_place place, kpnp_span body,
	kpnp_time_us now);

#endif /* KPNP_SESSION_EXT_H */
