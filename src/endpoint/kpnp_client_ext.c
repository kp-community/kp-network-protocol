/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The client's messages of an extension's block (4.7, kpnp_client_ext_send): the message is judged
   (kpnp_args_ext_msg) before the connection's state; then, once connected, the extension's name is turned into the
   message's type, the limits and the room are checked, and the session queues the message as an action that is
   carried out before the call returns. */

#include "base/kpnp_bytes.h"
#include "conn/kpnp_session_ext.h"
#include "endpoint/kpnp_client_impl.h"
#include "endpoint/kpnp_endargs.h"

/* 4.7: the message of type t in place, whose body is len bytes, within the limits of the peer: a stream message at
   its max_message, a direct one within one datagram (no move to stream 0). */
static kpnp_result limit_ok(const kpnp_client *c, kpnp_msg_type t, uint32_t place, size_t len)
{
	if (place == KPNP_EXT_DIRECT) {
		return len > kpnp_delivery_direct_max_for(c->conn.d, t) ? KPNP_E_LIMIT : KPNP_OK;
	}
	return (uint64_t)len > kpnp_params_peer_limits(kpnp_session_params(c->conn.sess))->max_message ? KPNP_E_LIMIT
	                                                                                               : KPNP_OK;
}

/* Whether the queue the message goes in has room for it now (the figures leave out what the session holds). */
static bool room_ok(const kpnp_client *c, uint32_t place, kpnp_msg_type t, size_t len)
{
	if (place == KPNP_EXT_DIRECT) {
		return kpnp_endpump_ungrouped_room(&c->conn) >= (uint64_t)len + KPNP_DELIVERY_DIRECT_ENTRY;
	}
	return kpnp_endpump_s0_room(&c->conn) >= (uint64_t)kpnp_framed_size(t, len);
}

/* The connection, connected and not closing: KPNP_E_STATE before KPNP_CEV_CONNECTED, KPNP_E_CLOSED once it is
   closing or over. */
static kpnp_result gate(const kpnp_client *c)
{
	kpnp_result r = kpnp_cli_live(c);

	if (r != KPNP_OK) {
		return r;
	}
	if (c->state != KPNP_CLI_KPNP || !c->connected) {
		return KPNP_E_STATE;
	}
	return kpnp_endpump_closing(&c->conn) ? KPNP_E_CLOSED : KPNP_OK;
}

/* 4.7 */
kpnp_result kpnp_client_ext_send(kpnp_client *c, const kpnp_ext_msg_out *m)
{
	kpnp_msg_type t;
	kpnp_result r;

	if (c == NULL || m == NULL) {
		return KPNP_E_INVALID;
	}
	r = kpnp_args_ext_msg(m, KPNP_EXT_DIRECT | KPNP_EXT_STREAM0);
	if (r == KPNP_OK) {
		r = gate(c);
	}
	if (r != KPNP_OK) {
		return r;
	}
	if (!kpnp_session_ext_type(c->conn.sess, m->ext, m->offset, &t)) {
		return KPNP_E_INVALID;
	}
	r = limit_ok(c, t, m->place, m->body.n);
	if (r == KPNP_OK && !room_ok(c, m->place, t, m->body.n)) {
		r = KPNP_E_BUFFER;
	}
	if (r != KPNP_OK) {
		return r;
	}
	r = kpnp_session_ext_send(c->conn.sess, t, (kpnp_reg_place)m->place, m->body, c->now);
	kpnp_cli_drain(c);
	kpnp_cli_check_end(c);
	return r;
}
