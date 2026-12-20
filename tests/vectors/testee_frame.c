/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The area frame: vectors of kind message (one message of 6.2, in a datagram or in a stream), and the run of messages
   of a datagram, which the area header uses. */

#include <stdlib.h>

#include "testee.h"
#include "testee_io.h"

static kpnp_reg_place place_of(const tv_req *r)
{
	if (r->in != NULL && strcmp(r->in, "S0") == 0) {
		return KPNP_PLACE_S0;
	}
	if (r->in != NULL && strcmp(r->in, "S1") == 0) {
		return KPNP_PLACE_S1;
	}
	return KPNP_PLACE_D;
}

int tv_msgs_decode(const tv_req *r, tv_out *o, kpnp_span run, const char **outcome)
{
	kpnp_frame_iter it;
	kpnp_msg_view m;
	kpnp_reg_from from;
	size_t count = 0;
	size_t i;
	bool refused = false;
	kpnp_result res;

	if (!tv_from(r, &from)) {
		return tv_errf(outcome, "a datagram is decoded from client or server");
	}
	res = kpnp_frame_check(run, &count);
	if (res != KPNP_OK) {
		return tv_status(res, KPNP_AT_DATAGRAM, outcome);
	}
	TV_INIT(&it);
	res = kpnp_frame_begin(&it, run);
	for (i = 0; res == KPNP_OK && i < count; i++) {
		uint32_t rule = 0;

		TV_INIT(&m);
		res = kpnp_frame_next(&it, &m);
		if (res == KPNP_OK) {
			res = kpnp_frame_rule(m.type, KPNP_PLACE_D, from, &rule);
		}
		if (res != KPNP_OK) {
			break;
		}
		refused = refused || rule == KPNP_MSG_REFUSE;
		tv_put_uintf(o, m.type.v, "messages/%u/type", (unsigned)i);
		tv_put_hexf(o, m.body, "messages/%u/body", (unsigned)i);
		tv_put_symf(o, rule == KPNP_MSG_SKIP ? "skip" : "read", "messages/%u/rule", (unsigned)i);
	}
	if (res == KPNP_OK && refused) {
		*outcome = "close 1"; /* a message that must be refused is a protocol error (6.3) */
		return TV_REJECT;
	}
	return tv_status(res, KPNP_AT_DATAGRAM, outcome);
}

int tv_msgs_encode(const tv_req *r, uint8_t *buf, size_t cap, size_t *len, const char **outcome)
{
	unsigned i;

	*len = 0;
	for (i = 0;; i++) {
		kpnp_span body = {NULL, 0};
		size_t used = 0;
		kpnp_msg_type type;
		kpnp_result res;

		if (!tv_get_uf(r, &type.v, "messages/%u/type", i)) {
			return TV_OK;
		}
		(void)tv_get_bytesf(r, &body, "messages/%u/body", i);
		res = kpnp_frame_write(type, body, kpnp_mspan_of(buf + *len, cap - *len), &used);
		if (res != KPNP_OK) {
			return tv_enc_status(res, outcome);
		}
		*len += used;
	}
}

/* A message that is read has a body of its type, which its area decodes: its refusals are the message's. A body that the
   testee cannot decode yet does not make the framing wrong. */
static int check_body(const tv_req *r, const kpnp_msg_view *m, const char **outcome)
{
	const kpnp_reg_msg *msg = kpnp_reg_msg_find(m->type);
	const tv_route *route = msg != NULL ? tv_route_find("body", msg->name) : NULL;
	tv_out *sink;
	tv_req q = *r;
	tv_param p;
	int st = TV_OK;

	if (route == NULL || route->decode == NULL) {
		return TV_OK;
	}
	memset(&p, 0, sizeof p);
	p.path = (char[]){"bytes"};
	p.lit.form = TV_HEX;
	p.lit.n = m->body.n;
	p.lit.bytes = malloc(m->body.n + 1u);
	sink = tv_out_open();
	if (p.lit.bytes == NULL || sink == NULL) {
		free(p.lit.bytes);
		tv_out_close(sink);
		return tv_errf(outcome, "out of memory");
	}
	if (m->body.n > 0) {
		memcpy(p.lit.bytes, m->body.p, m->body.n);
	}
	q.op = "decode";
	q.kind = "body";
	q.type = msg->name;
	q.in = NULL;
	q.params = &p;
	q.nparams = 1;
	st = route->decode(&q, sink, outcome);
	free(p.lit.bytes);
	tv_out_close(sink);
	return st == TV_REJECT ? TV_REJECT : TV_OK;
}

static int decode_message(const tv_req *r, tv_out *o, const char **outcome)
{
	kpnp_span in;
	kpnp_msg_view m;
	kpnp_reg_from from;
	size_t used = 0;
	kpnp_result res;
	uint32_t rule = 0;
	uint32_t at = KPNP_AT_DATAGRAM;
	int st = tv_need_bytes(r, &in, outcome);

	if (st != TV_OK) {
		return st;
	}
	if (!tv_from(r, &from)) {
		return tv_errf(outcome, "a message is decoded from client or server");
	}
	TV_INIT(&m);
	if (r->in != NULL) {
		at = KPNP_AT_STREAM;
		res = kpnp_frame_stream_next(in, tv_limit(r->ctx, "max_message"), &m, &used);
	} else {
		kpnp_frame_iter it;
		size_t count = 0;

		TV_INIT(&it);
		res = kpnp_frame_check(in, &count);
		res = res == KPNP_OK ? kpnp_frame_begin(&it, in) : res;
		res = res == KPNP_OK ? kpnp_frame_next(&it, &m) : res;
		used = in.n - it.rest.n;
		used = count == 1u ? used : 0u; /* the vector's bytes are one message */
	}
	if (res == KPNP_OK && used != in.n) {
		res = KPNP_E_TRAILING;
	}
	if (res == KPNP_OK) {
		res = kpnp_frame_rule(m.type, place_of(r), from, &rule);
	}
	if (res != KPNP_OK) {
		return tv_status(res, at, outcome);
	}
	if (rule == KPNP_MSG_SKIP || rule == KPNP_MSG_REFUSE) {
		*outcome = rule == KPNP_MSG_SKIP ? "skip" : "close 1";
		return TV_REJECT;
	}
	st = check_body(r, &m, outcome);
	if (st != TV_OK) {
		return st;
	}
	tv_put_uint(o, "type", m.type.v);
	tv_put_hex(o, "body", m.body);
	return TV_OK;
}

static int encode_message(const tv_req *r, tv_out *o, const char **outcome)
{
	size_t cap;
	uint8_t *buf = tv_scratch(&cap);
	kpnp_span body = {NULL, 0};
	kpnp_msg_type type;
	size_t len = 0;

	if (!tv_get_u(r, "type", &type.v)) {
		return tv_errf(outcome, "no type");
	}
	(void)tv_get_bytes(r, "body", &body);
	return tv_answer_bytes(kpnp_frame_write(type, body, kpnp_mspan_of(buf, cap), &len), buf, &len, o, outcome);
}

const tv_route tv_frame_routes[] = {
	{"message", NULL, decode_message, encode_message},
	{NULL, NULL, NULL, NULL},
};
