/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The area prim: vectors of kind value, one primitive of 6.1. */

#include "testee.h"

#define ROOM 512u

/* Reads one primitive from in and puts it as `value`; *used is the bytes it took. */
typedef kpnp_result (*read_fn)(kpnp_span in, tv_out *o, size_t *used);

static kpnp_result read_varint(kpnp_span in, tv_out *o, size_t *used)
{
	uint64_t v = 0;
	kpnp_result res = kpnp_varint_decode(in, &v, used);

	if (res == KPNP_OK) {
		tv_put_uint(o, "value", v);
	}
	return res;
}

static kpnp_result read_zigzag(kpnp_span in, tv_out *o, size_t *used)
{
	int64_t v = 0;
	kpnp_result res = kpnp_zigzag_decode(in, &v, used);

	if (res == KPNP_OK) {
		tv_put_sint(o, "value", v);
	}
	return res;
}

static kpnp_result read_bits(kpnp_span in, tv_out *o, size_t *used)
{
	kpnp_bits b;
	kpnp_result res;

	memset(&b, 0, sizeof b);
	res = kpnp_bits_decode(in, &b, used);
	if (res == KPNP_OK) {
		tv_put_set(o, "value", &b);
	}
	return res;
}

static kpnp_result read_run(kpnp_span in, tv_out *o, size_t *used)
{
	kpnp_span s = {NULL, 0};
	kpnp_result res = kpnp_run_decode(in, &s, used);

	if (res == KPNP_OK) {
		tv_put_hex(o, "value", s);
	}
	return res;
}

static kpnp_result read_string(kpnp_span in, tv_out *o, size_t *used)
{
	kpnp_span s = {NULL, 0};
	kpnp_result res = kpnp_string_decode(in, &s, used);

	if (res == KPNP_OK) {
		tv_put_str(o, "value", s);
	}
	return res;
}

static kpnp_result read_name(kpnp_span in, tv_out *o, size_t *used)
{
	kpnp_name n;
	kpnp_result res;

	memset(&n, 0, sizeof n);
	res = kpnp_name_decode(in, &n, used);
	if (res == KPNP_OK) {
		tv_put_str(o, "value", kpnp_name_span(&n));
	}
	return res;
}

/* The vector's bytes are the one primitive: bytes after it are a fault. */
static int decode_with(read_fn read, const tv_req *r, tv_out *o, const char **outcome)
{
	kpnp_span in;
	size_t used = 0;
	kpnp_result res;
	int st = tv_need_bytes(r, &in, outcome);

	if (st != TV_OK) {
		return st;
	}
	res = read(in, o, &used);
	if (res == KPNP_OK && used != in.n) {
		res = KPNP_E_TRAILING;
	}
	return tv_status(res, KPNP_AT_BODY, outcome);
}

static int decode_varint(const tv_req *r, tv_out *o, const char **outcome)
{
	return decode_with(read_varint, r, o, outcome);
}

static int decode_zigzag(const tv_req *r, tv_out *o, const char **outcome)
{
	return decode_with(read_zigzag, r, o, outcome);
}

static int decode_bits(const tv_req *r, tv_out *o, const char **outcome)
{
	return decode_with(read_bits, r, o, outcome);
}

static int decode_run(const tv_req *r, tv_out *o, const char **outcome)
{
	return decode_with(read_run, r, o, outcome);
}

static int decode_string(const tv_req *r, tv_out *o, const char **outcome)
{
	return decode_with(read_string, r, o, outcome);
}

static int decode_name(const tv_req *r, tv_out *o, const char **outcome)
{
	return decode_with(read_name, r, o, outcome);
}

/* ---- encoding: the `value` of the request, as the form each type takes ---- */

static const tv_param *value_of(const tv_req *r, enum tv_form form, const char **outcome)
{
	const tv_param *p = tv_find(r, "value");

	if (p == NULL || p->lit.form != form) {
		(void)tv_errf(outcome, "the value is not a literal of the type %s", r->type);
		return NULL;
	}
	return p;
}

static int encode_varint(const tv_req *r, tv_out *o, const char **outcome)
{
	uint8_t buf[ROOM];
	size_t len = 0;
	const tv_param *p = value_of(r, TV_UINT, outcome);

	return p == NULL ? TV_ERROR
	                 : tv_answer_bytes(kpnp_varint_encode(p->lit.u, kpnp_mspan_of(buf, sizeof buf), &len), buf, &len, o,
	                                   outcome);
}

static int encode_zigzag(const tv_req *r, tv_out *o, const char **outcome)
{
	uint8_t buf[ROOM];
	size_t len = 0;
	const tv_param *p = value_of(r, TV_SINT, outcome);

	return p == NULL ? TV_ERROR
	                 : tv_answer_bytes(kpnp_zigzag_encode(p->lit.s, kpnp_mspan_of(buf, sizeof buf), &len), buf, &len, o,
	                                   outcome);
}

static int encode_bits(const tv_req *r, tv_out *o, const char **outcome)
{
	uint8_t buf[ROOM];
	size_t len = 0;
	const tv_param *p = value_of(r, TV_SET, outcome);

	return p == NULL ? TV_ERROR
	                 : tv_answer_bytes(kpnp_bits_encode(&p->lit.bits, kpnp_mspan_of(buf, sizeof buf), &len), buf, &len, o,
	                                   outcome);
}

static int encode_run(const tv_req *r, tv_out *o, const char **outcome)
{
	uint8_t buf[ROOM];
	size_t len = 0;
	const tv_param *p = value_of(r, TV_HEX, outcome);

	return p == NULL ? TV_ERROR
	                 : tv_answer_bytes(kpnp_run_encode(kpnp_span_of(p->lit.bytes, p->lit.n),
	                                                   kpnp_mspan_of(buf, sizeof buf), &len),
	                                   buf, &len, o, outcome);
}

/* A name is written as the string it is. */
static int encode_string(const tv_req *r, tv_out *o, const char **outcome)
{
	uint8_t buf[ROOM];
	size_t len = 0;
	const tv_param *p = value_of(r, TV_STR, outcome);

	return p == NULL ? TV_ERROR
	                 : tv_answer_bytes(kpnp_string_encode(kpnp_span_of(p->lit.bytes, p->lit.n),
	                                                      kpnp_mspan_of(buf, sizeof buf), &len),
	                                   buf, &len, o, outcome);
}

const tv_route tv_prim_routes[] = {
	{"value", "varint", decode_varint, encode_varint},
	{"value", "zigzag", decode_zigzag, encode_zigzag},
	{"value", "bits", decode_bits, encode_bits},
	{"value", "run", decode_run, encode_run},
	{"value", "string", decode_string, encode_string},
	{"value", "name", decode_name, encode_string},
	{NULL, NULL, NULL, NULL},
};
