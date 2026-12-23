/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The area control: bodies of HELLO, PARAM, CLOSE, STREAM, COMMAND and USERINFO (Sections 4.5, 4.6, 5.6, 6.4, 10). */

#include "testee.h"

#define EXT_MAX 16u
#define PRESENT_BITS 64u

/* The HELLO parameters that are one varint, by their name in the table of 4.5: where the value lives in kpnp_hello. */
static uint64_t *numeric_slot(kpnp_hello *h, const char *name)
{
	const struct {
		const char *name;
		uint64_t *slot;
	} slots[] = {
		{"mtu", &h->mtu},
		{"rate", &h->rate.v},
		{"window", &h->window},
		{"max_message", &h->max_message},
		{"max_entities", &h->max_entities},
		{"max_classes", &h->max_classes},
		{"max_table_bytes", &h->max_table_bytes},
		{"max_table_entries", &h->max_table_entries},
		{"snap_usec", &h->snap_usec},
		{"max_tables", &h->max_tables},
		{"history", &h->history},
		{"max_parts", &h->max_parts},
		{"max_manifest", &h->max_manifest},
		{"ack_delay", &h->ack_delay},
	};
	size_t i;

	for (i = 0; i < TV_COUNT(slots); i++) {
		if (strcmp(slots[i].name, name) == 0) {
			return slots[i].slot;
		}
	}
	return NULL;
}

/* The ids of a body as a set: parameter n of the table is bit n. */
static void put_present(tv_out *o, uint64_t present)
{
	kpnp_bits b;

	memset(&b, 0, sizeof b);
	b.w[0] = present;
	tv_put_set(o, "present", &b);
}

static bool is_present(uint64_t present, uint64_t id)
{
	return id < PRESENT_BITS && ((present >> id) & 1u) != 0u;
}

/* One parameter of the body that kpnp_hello_read read, at index i of the body's order. */
static kpnp_result put_hello_param(tv_out *o, kpnp_hello *h, const kpnp_param_view *p, unsigned i, size_t *ext_i)
{
	const kpnp_reg_param *reg = kpnp_reg_param_find(p->id);
	uint64_t *slot = reg != NULL ? numeric_slot(h, reg->name) : NULL;

	tv_put_uintf(o, p->id.v, "params/%u/id", i);
	if (!is_present(h->present, p->id.v) || reg == NULL) {
		tv_put_hexf(o, p->value, "params/%u/raw", i);
	} else if (strcmp(reg->name, "offered") == 0) {
		uint32_t j;

		for (j = 0; j < h->offered_count; j++) {
			tv_put_uintf(o, h->offered[j].v, "params/%u/values/%u", i, (unsigned)j);
		}
	} else if (strcmp(reg->name, "software") == 0) {
		tv_put_strf(o, h->software, "params/%u/text", i);
	} else if (strcmp(reg->name, "ext") == 0) {
		kpnp_ext_view e;
		kpnp_result res;

		TV_INIT(&e);
		res = kpnp_hello_ext(h, (*ext_i)++, &e);
		if (res != KPNP_OK) {
			return res;
		}
		tv_put_uintf(o, e.base, "params/%u/base", i);
		tv_put_strf(o, e.name, "params/%u/name", i);
		tv_put_hexf(o, e.bytes, "params/%u/data", i);
		tv_put_uintf(o, e.name_ok, "params/%u/name_ok", i);
	} else if (slot != NULL) {
		uint64_t wire = *slot;
		size_t used = 0u;

		/* The value as the bytes carry it: a client limit above its greatest is read as the greatest. */
		if (kpnp_varint_decode(p->value, &wire, &used) != KPNP_OK) {
			wire = *slot;
		}
		tv_put_uintf(o, wire, "params/%u/value", i);
	} else {
		tv_put_hexf(o, p->value, "params/%u/raw", i);
	}
	return KPNP_OK;
}

static kpnp_result put_hello(tv_out *o, kpnp_span body, kpnp_hello *h)
{
	kpnp_param_iter it;
	kpnp_param_view p;
	kpnp_result res;
	size_t ext_i = 0;
	unsigned i = 0;

	TV_INIT(&it);
	res = kpnp_params_begin(&it, body);
	while (res == KPNP_OK) {
		TV_INIT(&p);
		res = kpnp_params_next(&it, &p);
		if (res == KPNP_OK) {
			res = put_hello_param(o, h, &p, i++, &ext_i);
		}
	}
	if (res == KPNP_EMPTY) {
		put_present(o, h->present);
		return KPNP_OK;
	}
	return res;
}

static int decode_hello(const tv_req *r, tv_out *o, const char **outcome)
{
	kpnp_span in;
	kpnp_hello h;
	kpnp_reg_from from;
	kpnp_result res;
	int st = tv_need_bytes(r, &in, outcome);

	if (st != TV_OK) {
		return st;
	}
	if (!tv_from(r, &from)) {
		return tv_errf(outcome, "a HELLO is decoded from client or server");
	}
	TV_INIT(&h);
	res = kpnp_hello_read(in, from, &h);
	if (res == KPNP_OK) {
		res = put_hello(o, in, &h);
	}
	return tv_status(res, KPNP_AT_BODY, outcome);
}

static int offered_of(const tv_req *r, unsigned i, kpnp_hello *h, const char **outcome)
{
	uint64_t v;

	for (h->offered_count = 0; tv_get_uf(r, &v, "params/%u/values/%u", i, h->offered_count); h->offered_count++) {
		if (h->offered_count >= KPNP_CONNECT_VERSIONS_MAX || v > UINT32_MAX) {
			return tv_errf(outcome, "params/%u/values are version numbers", i);
		}
		h->offered[h->offered_count].v = (uint32_t)v;
	}
	return TV_OK;
}

static int ext_of(const tv_req *r, unsigned i, kpnp_hello *h, kpnp_ext_view *ext, const char **outcome)
{
	kpnp_ext_view *e = &ext[h->ext_count];
	kpnp_span name = {NULL, 0};

	TV_INIT(e);
	if (h->ext_count >= EXT_MAX || !tv_get_uf(r, &e->base, "params/%u/base", i) ||
	    !tv_get_bytesf(r, &name, "params/%u/name", i)) {
		return tv_errf(outcome, "params/%u is not an ext", i);
	}
	e->name = name;
	(void)tv_get_bytesf(r, &e->bytes, "params/%u/data", i);
	h->ext_count++;
	return TV_OK;
}

/* The one parameter at index i of the request, whose registry entry is reg. */
static int param_of(const tv_req *r, unsigned i, const kpnp_reg_param *reg, kpnp_hello *h, kpnp_ext_view *ext,
                    const char **outcome)
{
	uint64_t *slot = numeric_slot(h, reg->name);

	if (strcmp(reg->name, "offered") == 0) {
		return offered_of(r, i, h, outcome);
	}
	if (strcmp(reg->name, "ext") == 0) {
		return ext_of(r, i, h, ext, outcome);
	}
	if (strcmp(reg->name, "software") == 0) {
		return tv_get_bytesf(r, &h->software, "params/%u/text", i) ? TV_OK : tv_errf(outcome, "params/%u has no text", i);
	}
	if (slot == NULL) {
		return tv_errf(outcome, "params/%u: %s takes no value", i, reg->name);
	}
	return tv_get_uf(r, slot, "params/%u/value", i) ? TV_OK : tv_errf(outcome, "params/%u has no value", i);
}

/* The parameters the request lists, as the writer wants them. */
static int hello_of(const tv_req *r, kpnp_hello *h, kpnp_ext_view *ext, const char **outcome)
{
	uint64_t id;
	unsigned i;

	TV_INIT(h);
	for (i = 0; tv_get_uf(r, &id, "params/%u/id", i); i++) {
		const kpnp_reg_param *reg = id < PRESENT_BITS ? kpnp_reg_param_find((kpnp_param_id){id}) : NULL;
		int st;

		if (reg == NULL || tv_findf(r, "params/%u/raw", i) != NULL) {
			return tv_errf(outcome, "params/%u: the writer writes the ids of the table, not a raw one", i);
		}
		h->present |= (uint64_t)1 << id;
		st = param_of(r, i, reg, h, ext, outcome);
		if (st != TV_OK) {
			return st;
		}
	}
	h->ext = ext;
	return TV_OK;
}

static int encode_hello(const tv_req *r, tv_out *o, const char **outcome)
{
	size_t cap;
	uint8_t *buf = tv_scratch(&cap);
	kpnp_hello h;
	kpnp_ext_view ext[EXT_MAX];
	kpnp_reg_from from;
	size_t len = 0;
	int st;

	if (!tv_from(r, &from)) {
		return tv_errf(outcome, "a HELLO is encoded from client or server");
	}
	st = hello_of(r, &h, ext, outcome);
	return st != TV_OK ? st : tv_answer_bytes(kpnp_hello_write(&h, from, kpnp_mspan_of(buf, cap), &len), buf, &len, o, outcome);
}

/* ---- PARAM: "rate" and "snap_usec", by their names in the registry ---- */

static int decode_param(const tv_req *r, tv_out *o, const char **outcome)
{
	kpnp_span in;
	kpnp_param pr;
	kpnp_param_iter it;
	kpnp_param_view p;
	kpnp_reg_from from;
	kpnp_result res;
	unsigned i = 0;
	int st = tv_need_bytes(r, &in, outcome);

	if (st != TV_OK) {
		return st;
	}
	if (!tv_from(r, &from)) {
		return tv_errf(outcome, "a PARAM is decoded from client or server");
	}
	TV_INIT(&pr);
	res = kpnp_param_read(in, from, &pr);
	TV_INIT(&it);
	res = res == KPNP_OK ? kpnp_params_begin(&it, in) : res;
	while (res == KPNP_OK) {
		const kpnp_reg_param *reg;

		TV_INIT(&p);
		res = kpnp_params_next(&it, &p);
		if (res != KPNP_OK) {
			break;
		}
		reg = kpnp_reg_param_find(p.id);
		tv_put_uintf(o, p.id.v, "params/%u/id", i);
		if (is_present(pr.present, p.id.v) && reg != NULL && strcmp(reg->name, "rate") == 0) {
			tv_put_uintf(o, pr.rate.v, "params/%u/value", i);
		} else if (is_present(pr.present, p.id.v) && reg != NULL && strcmp(reg->name, "snap_usec") == 0) {
			tv_put_uintf(o, pr.snap_usec, "params/%u/value", i);
		} else {
			tv_put_hexf(o, p.value, "params/%u/raw", i);
		}
		i++;
	}
	if (res == KPNP_EMPTY) {
		put_present(o, pr.present);
		return TV_OK;
	}
	return tv_status(res, KPNP_AT_BODY, outcome);
}

/* Where a PARAM keeps the value of the parameter reg: only "rate" and "snap_usec" are read. */
static uint64_t *param_slot(kpnp_param *pr, const kpnp_reg_param *reg)
{
	if (reg == NULL) {
		return NULL;
	}
	if (strcmp(reg->name, "rate") == 0) {
		return &pr->rate.v;
	}
	return strcmp(reg->name, "snap_usec") == 0 ? &pr->snap_usec : NULL;
}

static int encode_param(const tv_req *r, tv_out *o, const char **outcome)
{
	uint8_t buf[64];
	kpnp_param pr;
	kpnp_reg_from from;
	uint64_t id;
	size_t len = 0;
	unsigned i;

	if (!tv_from(r, &from)) {
		return tv_errf(outcome, "a PARAM is encoded from client or server");
	}
	TV_INIT(&pr);
	for (i = 0; tv_get_uf(r, &id, "params/%u/id", i); i++) {
		const kpnp_reg_param *reg = id < PRESENT_BITS ? kpnp_reg_param_find((kpnp_param_id){id}) : NULL;
		uint64_t *slot = param_slot(&pr, reg);

		if (slot == NULL || !tv_get_uf(r, slot, "params/%u/value", i)) {
			return tv_errf(outcome, "params/%u: a PARAM writes rate and snap_usec", i);
		}
		pr.present |= (uint64_t)1 << id;
	}
	return tv_answer_bytes(kpnp_param_write(&pr, from, kpnp_mspan_of(buf, sizeof buf), &len), buf, &len, o, outcome);
}

/* ---- the bodies of a few fields ---- */

static int decode_close(const tv_req *r, tv_out *o, const char **outcome)
{
	kpnp_span in;
	kpnp_close m;
	kpnp_result res;
	int st = tv_need_bytes(r, &in, outcome);

	if (st != TV_OK) {
		return st;
	}
	TV_INIT(&m);
	res = kpnp_close_read(in, &m);
	if (res == KPNP_OK) {
		tv_put_uint(o, "reason", m.reason.v);
		tv_put_str(o, "text", m.text);
	}
	return tv_status(res, KPNP_AT_BODY, outcome);
}

static int encode_close(const tv_req *r, tv_out *o, const char **outcome)
{
	uint8_t buf[KPNP_CLOSE_TEXT_MAX + 16u];
	kpnp_close m;
	size_t len = 0;

	TV_INIT(&m);
	if (!tv_get_u(r, "reason", &m.reason.v) || !tv_get_bytes(r, "text", &m.text)) {
		return tv_errf(outcome, "a CLOSE is a reason and a text");
	}
	return tv_answer_bytes(kpnp_close_write(&m, kpnp_mspan_of(buf, sizeof buf), &len), buf, &len, o, outcome);
}

static int decode_command(const tv_req *r, tv_out *o, const char **outcome)
{
	kpnp_span in;
	kpnp_command m;
	kpnp_result res;
	int st = tv_need_bytes(r, &in, outcome);

	if (st != TV_OK) {
		return st;
	}
	TV_INIT(&m);
	res = kpnp_command_read(in, &m);
	if (res == KPNP_OK) {
		tv_put_uint(o, "after", m.after.v);
		tv_put_str(o, "text", m.text);
	}
	return tv_status(res, KPNP_AT_BODY, outcome);
}

static int encode_command(const tv_req *r, tv_out *o, const char **outcome)
{
	uint8_t buf[KPNP_COMMAND_TEXT_MAX + 16u];
	kpnp_command m;
	size_t len = 0;

	TV_INIT(&m);
	if (!tv_get_u(r, "after", &m.after.v) || !tv_get_bytes(r, "text", &m.text)) {
		return tv_errf(outcome, "a COMMAND is after and a text");
	}
	return tv_answer_bytes(kpnp_command_write(&m, kpnp_mspan_of(buf, sizeof buf), &len), buf, &len, o, outcome);
}

static int decode_userinfo(const tv_req *r, tv_out *o, const char **outcome)
{
	kpnp_span in;
	kpnp_span text = {NULL, 0};
	kpnp_result res;
	int st = tv_need_bytes(r, &in, outcome);

	if (st != TV_OK) {
		return st;
	}
	res = kpnp_userinfo_read(in, &text);
	if (res == KPNP_OK) {
		tv_put_str(o, "text", text);
	}
	return tv_status(res, KPNP_AT_BODY, outcome);
}

static int encode_userinfo(const tv_req *r, tv_out *o, const char **outcome)
{
	uint8_t buf[KPNP_USERINFO_MAX + 16u];
	kpnp_span text = {NULL, 0};
	size_t len = 0;

	if (!tv_get_bytes(r, "text", &text)) {
		return tv_errf(outcome, "a USERINFO is a text");
	}
	return tv_answer_bytes(kpnp_userinfo_write(text, kpnp_mspan_of(buf, sizeof buf), &len), buf, &len, o, outcome);
}

static int decode_stream(const tv_req *r, tv_out *o, const char **outcome)
{
	kpnp_span in;
	kpnp_stream m;
	kpnp_reg_from from;
	kpnp_result res;
	int st = tv_need_bytes(r, &in, outcome);

	if (st != TV_OK) {
		return st;
	}
	if (!tv_from(r, &from)) {
		return tv_errf(outcome, "a STREAM is decoded from client or server");
	}
	TV_INIT(&m);
	res = kpnp_stream_read(in, from, &m);
	if (res == KPNP_OK) {
		tv_put_uint(o, "stream", m.stream.v);
		tv_put_uint(o, "offset", m.offset.v);
		tv_put_hex(o, "data", m.data);
	}
	return tv_status(res, KPNP_AT_BODY, outcome);
}

static int encode_stream(const tv_req *r, tv_out *o, const char **outcome)
{
	size_t cap;
	uint8_t *buf = tv_scratch(&cap);
	kpnp_stream m;
	kpnp_reg_from from;
	uint64_t stream;
	size_t len = 0;

	TV_INIT(&m);
	if (!tv_from(r, &from)) {
		return tv_errf(outcome, "a STREAM is encoded from client or server");
	}
	if (!tv_get_u(r, "stream", &stream) || stream > UINT32_MAX || !tv_get_u(r, "offset", &m.offset.v)) {
		return tv_errf(outcome, "a STREAM is stream, offset and data");
	}
	m.stream = kpnp_stream_id_of((uint32_t)stream);
	(void)tv_get_bytes(r, "data", &m.data);
	return tv_answer_bytes(kpnp_stream_write(&m, from, kpnp_mspan_of(buf, cap), &len), buf, &len, o, outcome);
}

const tv_route tv_control_routes[] = {
	{"body", "HELLO", decode_hello, encode_hello},
	{"body", "PARAM", decode_param, encode_param},
	{"body", "CLOSE", decode_close, encode_close},
	{"body", "STREAM", decode_stream, encode_stream},
	{"body", "COMMAND", decode_command, encode_command},
	{"body", "USERINFO", decode_userinfo, encode_userinfo},
	{NULL, NULL, NULL, NULL},
};
