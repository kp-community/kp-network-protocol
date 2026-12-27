/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The client's messages of an extension's block (4.7, kpnp_client_ext_send): the message is judged
   (kpnp_args_ext_msg) before the connection's state; then, once connected, the extension's name is turned into the
   message's type, the limits and the room are checked, and the session queues the message as an action that is
   carried out before the call returns. */

#include <string.h>

#include "conn/kpnp_session_ext.h"
#include "endpoint/kpnp_client_impl.h"
#include "endpoint/kpnp_endargs.h"

/* The connection, connected and not closing, in the order of the client's other sends: KPNP_E_CLOSED once it is
   closing or over, KPNP_E_STATE before KPNP_CEV_CONNECTED. */
static kpnp_result gate(const kpnp_client *c)
{
	kpnp_result r = kpnp_cli_live(c);

	if (r != KPNP_OK) {
		return r;
	}
	if (c->state != KPNP_CLI_KPNP) {
		return KPNP_E_STATE;
	}
	if (kpnp_endpump_closing(&c->conn)) {
		return KPNP_E_CLOSED;
	}
	return c->connected ? KPNP_OK : KPNP_E_STATE;
}

/* 4.7 */
kpnp_result kpnp_client_ext_send(kpnp_client *c, const kpnp_ext_msg_out *m)
{
	const kpnp_param_ext *e;
	kpnp_reg_place place;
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
	e = kpnp_params_ext_named(kpnp_session_params(c->conn.sess), kpnp_span_of(m->ext, strlen(m->ext)));
	if (e == NULL) {
		return KPNP_E_INVALID;
	}
	t = kpnp_msg_type_of(e->base + m->offset); /* the offset is below 32 (kpnp_args_ext_msg) */
	place = (kpnp_reg_place)m->place;          /* the values of KPNP_EXT_* (kpnp_endargs.h) */
	r = kpnp_endpump_ext_limit(&c->conn, t, place, m->body.n);
	if (r == KPNP_OK && !kpnp_endpump_ext_fits(&c->conn, t, place, m->body.n)) {
		r = KPNP_E_BUFFER;
	}
	if (r != KPNP_OK) {
		return r;
	}
	r = kpnp_session_ext_send(c->conn.sess, t, place, m->body, c->now);
	kpnp_cli_drain(c);
	kpnp_cli_check_end(c);
	return r;
}
