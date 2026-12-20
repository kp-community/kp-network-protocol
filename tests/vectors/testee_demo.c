/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The area demo: vectors of kind demo (13): a whole demo file. */

#include "testee.h"

static const char *end_name(uint32_t end)
{
	switch (end) {
	case KPNP_DEMO_EOF:
		return "end";
	case KPNP_DEMO_CUT:
		return "cut";
	default:
		return "broken";
	}
}

static int decode_demo(const tv_req *r, tv_out *o, const char **outcome)
{
	kpnp_span in;
	kpnp_demo_iter it;
	kpnp_demo_record rec;
	kpnp_result res;
	unsigned i = 0;
	int st = tv_need_bytes(r, &in, outcome);

	if (st != TV_OK) {
		return st;
	}
	TV_INIT(&it);
	res = kpnp_demo_begin(&it, in);
	while (res == KPNP_OK) {
		TV_INIT(&rec);
		res = kpnp_demo_next(&it, &rec);
		if (res == KPNP_OK) {
			tv_put_uintf(o, rec.kind, "records/%u/kind", i);
			tv_put_uintf(o, rec.time_us, "records/%u/time", i);
			tv_put_hexf(o, rec.body, "records/%u/body", i);
			i++;
		}
	}
	if (res != KPNP_EMPTY) {
		return tv_status(res, KPNP_AT_BODY, outcome);
	}
	tv_put_sym(o, "end", end_name(it.end));
	return TV_OK;
}

static int encode_demo(const tv_req *r, tv_out *o, const char **outcome)
{
	size_t cap;
	uint8_t *buf = tv_scratch(&cap);
	size_t len = 0;
	size_t used = 0;
	unsigned i;
	kpnp_result res = kpnp_demo_signature_write(kpnp_mspan_of(buf, cap), &len);

	for (i = 0; res == KPNP_OK; i++) {
		kpnp_demo_record rec;
		kpnp_span body = {NULL, 0};

		TV_INIT(&rec);
		if (!tv_get_uf(r, &rec.kind, "records/%u/kind", i)) {
			break;
		}
		if (!tv_get_uf(r, &rec.time_us, "records/%u/time", i) || !tv_get_bytesf(r, &body, "records/%u/body", i)) {
			return tv_errf(outcome, "records/%u is a kind, a time and a body", i);
		}
		rec.body = body;
		res = kpnp_demo_record_write(&rec, kpnp_mspan_of(buf + len, cap - len), &used);
		len += used;
	}
	return tv_answer_bytes(res, buf, &len, o, outcome);
}

const tv_route tv_demo_routes[] = {
	{"demo", NULL, decode_demo, encode_demo},
	{NULL, NULL, NULL, NULL},
};
