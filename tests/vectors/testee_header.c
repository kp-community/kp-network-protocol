/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The area header: vectors of kind datagram: the header of 5.1 here, the run of messages after it in testee_frame.c. */

#include "testee.h"

static void put_header(tv_out *o, const kpnp_header *h)
{
	tv_put_uint(o, "header/flags", h->flags);
	tv_put_uint(o, "header/conn", h->conn.v);
	tv_put_uint(o, "header/seq", h->seq.v);
	if ((h->flags & KPNP_HEADER_ACK) != 0u) {
		tv_put_uint(o, "header/ack", h->ack.v);
		tv_put_uint(o, "header/ack_bits", h->ack_bits);
		tv_put_uint(o, "header/ack_delay", h->ack_delay_ms);
	}
}

static int decode_datagram(const tv_req *r, tv_out *o, const char **outcome)
{
	kpnp_span in;
	kpnp_header h;
	size_t hlen = 0;
	uint64_t conn;
	kpnp_result res;
	int st = tv_need_bytes(r, &in, outcome);

	if (st != TV_OK) {
		return st;
	}
	TV_INIT(&h);
	res = kpnp_header_decode(in, false, &h, &hlen);
	if (res != KPNP_OK) {
		return tv_status(res, KPNP_AT_DATAGRAM, outcome);
	}
	if (tv_get_u(r, "conn", &conn) && conn != h.conn.v) {
		*outcome = "discard"; /* not the connection's identifier (5.1) */
		return TV_REJECT;
	}
	st = tv_msgs_decode(r, o, kpnp_span_of(in.p + hlen, in.n - hlen), outcome);
	if (st == TV_OK) {
		put_header(o, &h);
	}
	return st;
}

/* The header fields the request gives; the ack fields stay zero when it gives none. */
static bool header_of(const tv_req *r, kpnp_header *h)
{
	uint64_t flags;
	uint64_t conn;
	uint64_t seq;
	uint64_t v;

	TV_INIT(h);
	if (!tv_get_u(r, "header/flags", &flags) || !tv_get_u(r, "header/conn", &conn) ||
	    !tv_get_u(r, "header/seq", &seq) || flags > 0xFFu || conn > UINT32_MAX || seq > 0xFFFFu) {
		return false;
	}
	h->flags = (uint32_t)flags;
	h->conn = kpnp_conn_id_of((uint32_t)conn);
	h->seq.v = (uint16_t)seq;
	if (tv_get_u(r, "header/ack", &v) && v <= 0xFFFFu) {
		h->ack.v = (uint16_t)v;
	}
	if (tv_get_u(r, "header/ack_bits", &v) && v <= UINT32_MAX) {
		h->ack_bits = (uint32_t)v;
	}
	if (tv_get_u(r, "header/ack_delay", &v) && v <= 0xFFu) {
		h->ack_delay_ms = (uint32_t)v;
	}
	return true;
}

static int encode_datagram(const tv_req *r, tv_out *o, const char **outcome)
{
	size_t cap;
	uint8_t *buf = tv_scratch(&cap);
	kpnp_header h;
	size_t hlen = 0;
	size_t mlen = 0;
	kpnp_result res;
	int st;

	if (!header_of(r, &h)) {
		return tv_errf(outcome, "the header fields are missing or out of range");
	}
	res = kpnp_header_encode(&h, kpnp_mspan_of(buf, cap), &hlen);
	if (res != KPNP_OK) {
		return tv_enc_status(res, outcome);
	}
	st = tv_msgs_encode(r, buf + hlen, cap - hlen, &mlen, outcome);
	hlen += mlen;
	return st != TV_OK ? st : tv_answer_bytes(KPNP_OK, buf, &hlen, o, outcome);
}

const tv_route tv_header_routes[] = {
	{"datagram", NULL, decode_datagram, encode_datagram},
	{NULL, NULL, NULL, NULL},
};
