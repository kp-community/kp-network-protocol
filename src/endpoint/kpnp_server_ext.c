/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The server's messages of an extension's block (4.7, kpnp_server_ext_send): the message is judged
   (kpnp_args_ext_msg) before the connection is looked at; then the extension's name is turned into the message's
   type, the limits and the room are checked, and the session queues the message as an action that is carried out
   before the call returns. Room is judged before the action is queued: an action delivery refuses faults the
   connection (kpnp_srv_drain). */

#include "base/kpnp_bytes.h"
#include "conn/kpnp_session_ext.h"
#include "endpoint/kpnp_endargs.h"
#include "endpoint/kpnp_server_impl.h"

/* 4.7: the message of type t in place, whose body is len bytes, within the limits of the peer: a stream message at
   its max_message, a direct one within one datagram (no move to stream 0). */
static kpnp_result limit_ok(const kpnp_srv_slot *x, kpnp_msg_type t, uint32_t place, size_t len)
{
	if (place == KPNP_EXT_DIRECT) {
		return len > kpnp_delivery_direct_max_for(x->conn.d, t) ? KPNP_E_LIMIT : KPNP_OK;
	}
	return (uint64_t)len > kpnp_params_peer_limits(kpnp_session_params(x->conn.sess))->max_message ? KPNP_E_LIMIT
	                                                                                               : KPNP_OK;
}

/* 4.7: a direct message or one on stream 1 waits until the client has acknowledged the whole of the server's HELLO,
   which it has then read (the receiver's rule in 4.7 is for a client that has not). */
static bool hello_wait(const kpnp_srv_slot *x, uint32_t place)
{
	return place != KPNP_EXT_STREAM0 && !kpnp_delivery_hello_acked(x->conn.d);
}

/* Whether the queue the message goes in has room for it now (the figures leave out what the session holds). */
static bool room_ok(const kpnp_srv_slot *x, uint32_t place, kpnp_msg_type t, size_t len)
{
	if (place == KPNP_EXT_DIRECT) {
		return kpnp_endpump_ungrouped_room(&x->conn) >= (uint64_t)len + KPNP_DELIVERY_DIRECT_ENTRY;
	}
	return (place == KPNP_EXT_STREAM0 ? kpnp_endpump_s0_room(&x->conn) : kpnp_endpump_s1_room(&x->conn)) >=
	       (uint64_t)kpnp_framed_size(t, len);
}

/* 4.7: the checks of a message to a connection that is open and connected, and the send. */
static kpnp_result send_on(kpnp_server *s, kpnp_srv_slot *x, const kpnp_ext_msg_out *m)
{
	kpnp_msg_type t;
	kpnp_result r;

	if (!kpnp_session_ext_type(x->conn.sess, m->ext, m->offset, &t)) {
		return KPNP_E_INVALID;
	}
	r = limit_ok(x, t, m->place, m->body.n);
	if (r != KPNP_OK) {
		return r;
	}
	if (hello_wait(x, m->place)) {
		return KPNP_E_STATE;
	}
	if (!room_ok(x, m->place, t, m->body.n)) {
		return KPNP_E_BUFFER;
	}
	r = kpnp_session_ext_send(x->conn.sess, t, (kpnp_reg_place)m->place, m->body, s->now);
	kpnp_srv_drain(s, x);
	kpnp_srv_check_end(s, x);
	return r;
}

/* 4.7 */
kpnp_result kpnp_server_ext_send(kpnp_server *s, kpnp_conn_id c, const kpnp_ext_msg_out *m)
{
	kpnp_srv_slot *x;
	kpnp_result r;

	if (s == NULL || !kpnp_conn_id_valid(c) || m == NULL) {
		return KPNP_E_INVALID;
	}
	r = kpnp_args_ext_msg(m, KPNP_EXT_DIRECT | KPNP_EXT_STREAM0 | KPNP_EXT_STREAM1);
	if (r != KPNP_OK) {
		return r;
	}
	kpnp_srv_settle(s);
	r = kpnp_srv_open_conn(s, c, &x);
	if (r != KPNP_OK) {
		return r;
	}
	return x->connected ? send_on(s, x, m) : KPNP_E_STATE;
}
