/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The server's messages of an extension's block (4.7, kpnp_server_ext_send): the message is judged
   (kpnp_args_ext_msg) before the connection is looked at; then the extension's name is turned into the message's
   type, the limits and the room are checked, and the session queues the message as an action that is carried out
   before the call returns. Room is judged before the action is queued: an action delivery refuses faults the
   connection (kpnp_srv_drain). */

#include <string.h>

#include "conn/kpnp_session_ext.h"
#include "endpoint/kpnp_endargs.h"
#include "endpoint/kpnp_server_impl.h"

/* 4.7: a direct message or one on stream 1 waits until the client has acknowledged the whole of the server's HELLO,
   which it has then read (the receiver's rule in 4.7 is for a client that has not). */
static bool hello_wait(const kpnp_srv_slot *x, kpnp_reg_place place)
{
	return place != KPNP_PLACE_S0 && !kpnp_delivery_hello_acked(x->conn.d);
}

/* 4.7: the checks of a message to a connection that is open and connected, and the send. */
static kpnp_result send_on(kpnp_server *s, kpnp_srv_slot *x, const kpnp_ext_msg_out *m)
{
	const kpnp_param_ext *e = kpnp_params_ext_named(kpnp_session_params(x->conn.sess),
		kpnp_span_of(m->ext, strlen(m->ext)));
	kpnp_reg_place place = (kpnp_reg_place)m->place; /* the values of KPNP_EXT_* (kpnp_endargs.h) */
	kpnp_msg_type t;
	kpnp_result r;

	if (e == NULL) {
		return KPNP_E_INVALID;
	}
	t = kpnp_msg_type_of(e->base + m->offset); /* the offset is below 32 (kpnp_args_ext_msg) */
	r = kpnp_endpump_ext_limit(&x->conn, t, place, m->body.n);
	if (r != KPNP_OK) {
		return r;
	}
	if (hello_wait(x, place)) {
		return KPNP_E_STATE;
	}
	if (!kpnp_endpump_ext_fits(&x->conn, t, place, m->body.n)) {
		return KPNP_E_BUFFER;
	}
	r = kpnp_session_ext_send(x->conn.sess, t, place, m->body, s->now);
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
