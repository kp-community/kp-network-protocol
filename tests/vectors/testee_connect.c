/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The area connect: vectors of kind connect (Section 4): the connect word of a request, the argument split, the
   server's answer as a client classifies it, and the refusal a server writes. */

#include "testee.h"

/* The versions the request lists under prefix/<j>; false when one is not a number. */
static bool versions_of(const tv_req *r, const char *prefix, kpnp_versions *v)
{
	const tv_param *p;

	TV_INIT(v);
	while ((p = tv_findf(r, "%s/%u", prefix, (unsigned)v->count)) != NULL) {
		if (p->lit.form != TV_UINT || p->lit.u > UINT32_MAX || v->count >= KPNP_CONNECT_VERSIONS_MAX) {
			return false;
		}
		v->v[v->count].v = (uint32_t)p->lit.u;
		v->count++;
	}
	return true;
}

static void put_versions(tv_out *o, const kpnp_versions *v, const char *prefix)
{
	uint32_t i;

	for (i = 0; i < v->count; i++) {
		tv_put_uintf(o, v->v[i].v, "%s/%u", prefix, (unsigned)i);
	}
}

/* A word that the grammar of 4.1 refuses is read as no word (the server treats it so), whatever follows. */
static int decode_request(const tv_req *r, tv_out *o, const char **outcome)
{
	kpnp_span in;
	kpnp_span word = {NULL, 0};
	kpnp_versions v;
	kpnp_result res;
	int st = tv_need_bytes(r, &in, outcome);

	if (st != TV_OK) {
		return st;
	}
	res = kpnp_connect_word_find(in, &word);
	if (res == KPNP_EMPTY) {
		tv_put_none(o, "word");
		return TV_OK;
	}
	if (res != KPNP_OK) {
		return tv_status(res, KPNP_AT_DATAGRAM, outcome);
	}
	TV_INIT(&v);
	res = kpnp_connect_word_parse(word, &v);
	if (res == KPNP_E_NOT_IMPLEMENTED) {
		return TV_UNSUPPORTED;
	}
	if (res != KPNP_OK) {
		tv_put_none(o, "word");
		return TV_OK;
	}
	tv_put_str(o, "word", word);
	put_versions(o, &v, "versions");
	return TV_OK;
}

static int decode_split(const tv_req *r, tv_out *o, const char **outcome)
{
	kpnp_span in;
	kpnp_span arg;
	kpnp_split_iter it;
	kpnp_result res;
	unsigned i = 0;
	int st = tv_need_bytes(r, &in, outcome);

	if (st != TV_OK) {
		return st;
	}
	TV_INIT(&it);
	res = kpnp_split_begin(&it, in);
	while (res == KPNP_OK && (res = kpnp_split_next(&it, &arg)) == KPNP_OK) {
		tv_put_hexf(o, arg, "args/%u", i++);
	}
	return tv_status(res == KPNP_EMPTY ? KPNP_OK : res, KPNP_AT_DATAGRAM, outcome);
}

static const char *answer_kind(uint32_t kind)
{
	switch (kind) {
	case KPNP_ANSWER_P32:
		return "p32";
	case KPNP_ANSWER_KPNP:
		return "kpnp";
	case KPNP_ANSWER_ABANDON:
		return "abandon";
	default:
		return "other";
	}
}

/* The request carries the versions the client sent, which the answer repeats; version and conn are answered for a KPNP
   answer only. */
static int decode_answer(const tv_req *r, tv_out *o, const char **outcome)
{
	kpnp_span in;
	kpnp_versions sent;
	kpnp_answer_read a;
	kpnp_result res;
	int st = tv_need_bytes(r, &in, outcome);

	if (st != TV_OK) {
		return st;
	}
	if (!versions_of(r, "sent", &sent)) {
		return tv_errf(outcome, "sent/<j> are version numbers");
	}
	TV_INIT(&a);
	res = kpnp_answer_classify(in, &sent, &a);
	if (res != KPNP_OK) {
		return tv_status(res, KPNP_AT_DATAGRAM, outcome);
	}
	put_versions(o, &sent, "sent");
	tv_put_sym(o, "kind", answer_kind(a.kind));
	if (a.kind == KPNP_ANSWER_KPNP) {
		tv_put_uint(o, "version", a.version.v);
		tv_put_uint(o, "conn", a.conn.v);
	}
	return TV_OK;
}

/* A refusal is only ever written: the bytes, or none when the server sends no answer. */
static int encode_refusal(const tv_req *r, tv_out *o, const char **outcome)
{
	size_t cap;
	uint8_t *buf = tv_scratch(&cap);
	kpnp_span text = {NULL, 0};
	kpnp_versions server;
	uint64_t request_len;
	size_t len = 0;
	kpnp_result res;

	if (!tv_get_bytes(r, "text", &text) || !tv_get_u(r, "request_len", &request_len) ||
	    !versions_of(r, "versions", &server) || request_len > cap) {
		return tv_errf(outcome, "a refusal is text, request_len and versions/<j>");
	}
	res = kpnp_refusal_write(text, &server, (size_t)request_len, kpnp_mspan_of(buf, cap), &len);
	return res == KPNP_EMPTY ? TV_OK : tv_answer_bytes(res, buf, &len, o, outcome);
}

const tv_route tv_connect_routes[] = {
	{"connect", "request", decode_request, NULL},
	{"connect", "split", decode_split, NULL},
	{"connect", "answer", decode_answer, NULL},
	{"connect", "refusal", NULL, encode_refusal},
	{NULL, NULL, NULL, NULL},
};
