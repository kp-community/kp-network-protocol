/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The area payload-misc: bodies of READY, ENTER, LEGACY, GAMEDATA, FILEREQ and FILEDATA (Sections 6.5, 9.2, 9.3, 12.3). */

#include "testee.h"

/* ---- GAMEDATA ---- */

static void put_item(tv_out *o, const kpnp_gamedata_item *it, unsigned i)
{
	unsigned j;

	tv_put_uintf(o, it->kind, "items/%u/kind", i);
	switch (it->kind) {
	case KPNP_GD_BYTE:
	case KPNP_GD_SHORT:
	case KPNP_GD_LONG:
		tv_put_sintf(o, it->num, "items/%u/value", i);
		break;
	case KPNP_GD_FLOAT:
		tv_put_f32f(o, it->f32, "items/%u/value", i);
		break;
	case KPNP_GD_STRING:
		tv_put_strf(o, it->text, "items/%u/value", i);
		break;
	case KPNP_GD_POSITION:
		for (j = 0; j < 3u; j++) {
			tv_put_sintf(o, it->pos[j], "items/%u/pos/%u", i, j);
		}
		break;
	default:
		tv_put_uintf(o, (uint64_t)it->num, "items/%u/value", i);
		break;
	}
}

static kpnp_result put_items(tv_out *o, kpnp_span rest)
{
	size_t at = 0;
	unsigned i = 0;
	kpnp_result res = KPNP_OK;

	while (res == KPNP_OK && at < rest.n) {
		kpnp_gamedata_item it;
		size_t used = 0;

		TV_INIT(&it);
		res = kpnp_gamedata_read(kpnp_span_of(rest.p + at, rest.n - at), &it, &used);
		if (res == KPNP_OK) {
			put_item(o, &it, i++);
			at += used;
		}
	}
	return res;
}

/* The item at index i of the request. */
static bool item_of(const tv_req *r, unsigned i, kpnp_gamedata_item *it)
{
	const tv_param *kind = tv_findf(r, "items/%u/kind", i);
	const tv_param *v = tv_findf(r, "items/%u/value", i);
	unsigned j;

	TV_INIT(it);
	if (kind == NULL || kind->lit.form != TV_UINT || kind->lit.u > UINT32_MAX) {
		return false;
	}
	it->kind = (uint32_t)kind->lit.u;
	if (it->kind == KPNP_GD_POSITION) {
		const tv_param *c;

		for (j = 0; j < 3u; j++) {
			c = tv_findf(r, "items/%u/pos/%u", i, j);
			if (c == NULL || c->lit.form != TV_SINT) {
				return false;
			}
			it->pos[j] = c->lit.s;
		}
		return true;
	}
	if (v == NULL) {
		return false;
	}
	switch (v->lit.form) {
	case TV_SINT:
		it->num = v->lit.s;
		return true;
	case TV_UINT:
		it->num = (int64_t)v->lit.u;
		return true;
	case TV_F32:
		it->f32 = (uint32_t)v->lit.u;
		return true;
	case TV_STR:
		it->text = kpnp_span_of(v->lit.bytes, v->lit.n);
		return true;
	default:
		return false;
	}
}

static int encode_gamedata(const tv_req *r, tv_out *o, const char **outcome)
{
	size_t cap;
	uint8_t *buf = tv_scratch(&cap);
	uint8_t *items = buf + cap / 2u; /* the items first, then the body: the serial and the items */
	size_t len = 0;
	size_t used = 0;
	unsigned i;
	kpnp_level_serial serial;
	kpnp_result res = KPNP_OK;

	if (!tv_get_u(r, "level", &serial.v)) {
		return tv_errf(outcome, "no level");
	}
	for (i = 0; tv_findf(r, "items/%u/kind", i) != NULL && res == KPNP_OK; i++) {
		kpnp_gamedata_item it;

		if (!item_of(r, i, &it)) {
			return tv_errf(outcome, "items/%u is not an item", i);
		}
		res = kpnp_gamedata_write(&it, kpnp_mspan_of(items + len, cap - cap / 2u - len), &used);
		len += used;
	}
	if (res == KPNP_OK) {
		res = kpnp_serial_body_write(serial, kpnp_span_of(items, len), kpnp_mspan_of(buf, cap / 2u), &used);
	}
	return tv_answer_bytes(res, buf, &used, o, outcome);
}

/* ---- the level-prefixed bodies ---- */

/* The serial that begins a body and the rest of it (a body of another level than the current one is dropped without
   error: LEGACY and GAMEDATA 6.5, READY 11.1, ENTER 11.1, FILEREQ 12.3). */
static int read_serial(const tv_req *r, bool current_only, kpnp_level_serial *level, kpnp_span *rest,
                       const char **outcome)
{
	kpnp_span body;

	return tv_level_body_read(r, current_only, &body, level, rest, outcome);
}

static int decode_serial(const tv_req *r, tv_out *o, const char **outcome)
{
	kpnp_level_serial level;
	kpnp_span rest;
	int st = read_serial(r, true, &level, &rest, outcome);

	if (st == TV_OK) {
		tv_put_uint(o, "serial", level.v);
	}
	return st;
}

static int decode_legacy(const tv_req *r, tv_out *o, const char **outcome)
{
	kpnp_level_serial level;
	kpnp_span rest;
	int st = read_serial(r, true, &level, &rest, outcome);

	if (st == TV_OK) {
		tv_put_uint(o, "level", level.v);
		tv_put_hex(o, "messages", rest);
	}
	return st;
}

static int decode_gamedata(const tv_req *r, tv_out *o, const char **outcome)
{
	kpnp_level_serial level;
	kpnp_span rest;
	int st = read_serial(r, true, &level, &rest, outcome);

	if (st == TV_OK) {
		tv_put_uint(o, "level", level.v);
		st = tv_status(put_items(o, rest), KPNP_AT_BODY, outcome);
	}
	return st;
}

static int encode_serial(const tv_req *r, tv_out *o, const char **outcome)
{
	size_t cap;
	uint8_t *buf = tv_scratch(&cap);
	kpnp_span rest = {NULL, 0};
	kpnp_level_serial serial;
	size_t len = 0;

	if (!tv_get_u(r, "serial", &serial.v)) {
		return tv_errf(outcome, "no serial");
	}
	return tv_answer_bytes(kpnp_serial_body_write(serial, rest, kpnp_mspan_of(buf, cap), &len), buf, &len, o, outcome);
}

static int encode_legacy(const tv_req *r, tv_out *o, const char **outcome)
{
	size_t cap;
	uint8_t *buf = tv_scratch(&cap);
	kpnp_span rest = {NULL, 0};
	kpnp_level_serial serial;
	size_t len = 0;

	if (!tv_get_u(r, "level", &serial.v)) {
		return tv_errf(outcome, "no level");
	}
	(void)tv_get_bytes(r, "messages", &rest);
	return tv_answer_bytes(kpnp_serial_body_write(serial, rest, kpnp_mspan_of(buf, cap), &len), buf, &len, o, outcome);
}

/* ---- FILEREQ and FILEDATA ---- */

static int decode_filereq(const tv_req *r, tv_out *o, const char **outcome)
{
	kpnp_span in;
	kpnp_span rest;
	kpnp_level_serial level;
	kpnp_filereq m;
	kpnp_result res;
	int st = tv_level_body_read(r, true, &in, &level, &rest, outcome);

	if (st != TV_OK) {
		return st;
	}
	TV_INIT(&m);
	res = kpnp_filereq_read(in, &m);
	if (res == KPNP_OK) {
		tv_put_uint(o, "serial", m.serial.v);
		tv_put_uint(o, "entry", m.entry);
		tv_put_uint(o, "offset", m.offset.v);
	}
	return tv_status(res, KPNP_AT_BODY, outcome);
}

static int decode_filedata(const tv_req *r, tv_out *o, const char **outcome)
{
	kpnp_span in;
	kpnp_filedata m;
	kpnp_result res;
	int st = tv_need_bytes(r, &in, outcome);

	if (st != TV_OK) {
		return st;
	}
	TV_INIT(&m);
	res = kpnp_filedata_read(in, &m);
	if (res == KPNP_OK) {
		tv_put_uint(o, "serial", m.serial.v);
		tv_put_uint(o, "entry", m.entry);
		tv_put_uint(o, "offset", m.offset.v);
		tv_put_uint(o, "status", m.status);
		tv_put_hex(o, "data", m.data);
	}
	return tv_status(res, KPNP_AT_BODY, outcome);
}

static int encode_filereq(const tv_req *r, tv_out *o, const char **outcome)
{
	uint8_t buf[64];
	kpnp_filereq m;
	size_t len = 0;

	TV_INIT(&m);
	if (!tv_get_u(r, "serial", &m.serial.v) || !tv_get_u(r, "entry", &m.entry) || !tv_get_u(r, "offset", &m.offset.v)) {
		return tv_errf(outcome, "a FILEREQ is serial, entry and offset");
	}
	return tv_answer_bytes(kpnp_filereq_write(&m, kpnp_mspan_of(buf, sizeof buf), &len), buf, &len, o, outcome);
}

static int encode_filedata(const tv_req *r, tv_out *o, const char **outcome)
{
	size_t cap;
	uint8_t *buf = tv_scratch(&cap);
	kpnp_filedata m;
	size_t len = 0;

	TV_INIT(&m);
	if (!tv_get_u(r, "serial", &m.serial.v) || !tv_get_u(r, "entry", &m.entry) || !tv_get_u(r, "offset", &m.offset.v) ||
	    !tv_get_u(r, "status", &m.status)) {
		return tv_errf(outcome, "a FILEDATA is serial, entry, offset, status and data");
	}
	(void)tv_get_bytes(r, "data", &m.data);
	return tv_answer_bytes(kpnp_filedata_write(&m, kpnp_mspan_of(buf, cap), &len), buf, &len, o, outcome);
}

const tv_route tv_payload_misc_routes[] = {
	{"body", "READY", decode_serial, encode_serial},
	{"body", "ENTER", decode_serial, encode_serial},
	{"body", "LEGACY", decode_legacy, encode_legacy},
	{"body", "GAMEDATA", decode_gamedata, encode_gamedata},
	{"body", "FILEREQ", decode_filereq, encode_filereq},
	{"body", "FILEDATA", decode_filedata, encode_filedata},
	{NULL, NULL, NULL, NULL},
};
