/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The area payload: bodies of SNAP, EVENT, INPUT and CEVENT (Sections 8.1, 9.1, 9.5 and 10). The records inside a
   body are read and written by the library's body walkers and writers; testee_record.c describes and builds each
   one, and the start rows of a snapshot (the base) are the ones `start` gave. */

#include <stdio.h>
#include <stdlib.h>

#include "testee_rec.h"

typedef kpnp_result (*next_fn)(kpnp_body_iter *, const kpnp_rec_ctx *, kpnp_record *, kpnp_wval *);

/* ---- decode ---- */

/* The start of every decode: the body's bytes, the serial test (6.5: a body of another level than the current one is
   dropped without error) and the record half's context. */
static int open_body(const tv_req *r, tv_rec_s **rec, kpnp_span *in, const char **outcome)
{
	kpnp_level_serial level;
	kpnp_span rest;
	int st = tv_level_body_read(r, true, in, &level, &rest, outcome);

	if (st == TV_OK) {
		*rec = tv_rec_need(r->ctx);
		if (*rec == NULL) {
			st = tv_errf(outcome, "out of memory");
		}
	}
	return st;
}

/* One record that was read, under the output's prefix, which it clears. */
static int put_record(tv_rec_s *rec, tv_out *o, const kpnp_record *k, const kpnp_wval *row, const kpnp_wval *previous,
                      const char **outcome)
{
	int st = tv_rec_describe(rec, o, k, row, previous, outcome);

	tv_out_prefix_clear(o);
	return st;
}

/* The records of a body, under "<name>/<i>". A command starts from the one before, which row holds. */
static int decode_records(tv_rec_s *rec, kpnp_body_iter *it, next_fn next, const char *name, tv_out *o,
                          const char **outcome)
{
	kpnp_wval row[KPNP_CLASS_MAX_FIELDS];
	kpnp_wval previous[KPNP_CLASS_MAX_FIELDS];
	unsigned i = 0;

	memset(row, 0, sizeof row);
	for (;;) {
		kpnp_record k;
		kpnp_result res;
		int st;

		TV_INIT(&k);
		tv_rec_wire(rec, &k);
		memcpy(previous, row, sizeof previous);
		res = next(it, &rec->ctx, &k, row);
		if (res == KPNP_EMPTY) {
			return TV_OK;
		}
		if (res != KPNP_OK) {
			return tv_status(res, KPNP_AT_BODY, outcome);
		}
		st = tv_out_prefix(o, outcome, "%s/%u", name, i++);
		st = st == TV_OK ? put_record(rec, o, &k, row, previous, outcome) : st;
		if (st != TV_OK) {
			return st;
		}
	}
}

static int decode_snap(const tv_req *r, tv_out *o, const char **outcome)
{
	tv_rec_s *rec = NULL;
	kpnp_span in;
	kpnp_body_iter it;
	kpnp_snap_head h;
	kpnp_snap_num number;
	kpnp_snap_num base_back;
	int st = open_body(r, &rec, &in, outcome);
	kpnp_result res;

	if (st != TV_OK) {
		return st;
	}
	TV_INIT(&it);
	TV_INIT(&h);
	res = kpnp_snap_base(in, &number, &base_back);
	if (res != KPNP_OK) {
		return tv_status(res, KPNP_AT_BODY, outcome);
	}
	if (base_back.v != 0u && (base_back.v >= number.v || rec->nslots == 0u)) {
		/* 6.2, 8.3: a SNAP whose base the client does not hold is discarded and read no further, not an error: a base
		   that is not below the number names a snapshot that does not exist, and otherwise `start` gave no row of a
		   base */
		*outcome = "ignore";
		return TV_REJECT;
	}
	res = kpnp_snap_begin(&it, &h, in, tv_limit(r->ctx, "max_parts"));
	if (res != KPNP_OK) {
		return tv_status(res, KPNP_AT_BODY, outcome);
	}
	tv_put_uint(o, "level", h.level.v);
	tv_put_uint(o, "number", h.number.v);
	tv_put_uint(o, "base", h.base_back.v);
	tv_put_uint(o, "tick", h.tick.v);
	tv_put_uint(o, "pf", h.pf);
	if ((h.pf >> 1) == 0u) {
		kpnp_record k;
		kpnp_wval row[KPNP_CLASS_MAX_FIELDS];

		TV_INIT(&k);
		tv_rec_wire(rec, &k);
		res = kpnp_snap_player(&it, &rec->ctx, &h, &k, row);
		if (res != KPNP_OK) {
			return tv_status(res, KPNP_AT_BODY, outcome);
		}
		tv_put_uint(o, "input", h.input.v);
		tv_put_hex(o, "vis", h.vis);
		st = tv_out_prefix(o, outcome, "player");
		st = st == TV_OK ? put_record(rec, o, &k, row, NULL, outcome) : st;
		if (st != TV_OK) {
			return st;
		}
	}
	return decode_records(rec, &it, kpnp_snap_next, "entities", o, outcome);
}

/* EVENT and CEVENT: a level, a tick or "after", and records. */
static int decode_simple(const tv_req *r, tv_out *o, const char **outcome, bool event)
{
	tv_rec_s *rec = NULL;
	kpnp_span in;
	kpnp_body_iter it;
	kpnp_event_head eh;
	kpnp_cevent_head ch;
	int st = open_body(r, &rec, &in, outcome);
	kpnp_result res;

	if (st != TV_OK) {
		return st;
	}
	TV_INIT(&it);
	TV_INIT(&eh);
	TV_INIT(&ch);
	res = event ? kpnp_event_begin(&it, &eh, in) : kpnp_cevent_begin(&it, &ch, in);
	if (res != KPNP_OK) {
		return tv_status(res, KPNP_AT_BODY, outcome);
	}
	tv_put_uint(o, "level", event ? eh.level.v : ch.level.v);
	tv_put_uint(o, event ? "tick" : "after", event ? eh.tick.v : ch.after.v);
	return decode_records(rec, &it, event ? kpnp_event_next : kpnp_cevent_next, "records", o, outcome);
}

static int decode_event(const tv_req *r, tv_out *o, const char **outcome)
{
	return decode_simple(r, o, outcome, true);
}

static int decode_cevent(const tv_req *r, tv_out *o, const char **outcome)
{
	return decode_simple(r, o, outcome, false);
}

static int decode_input(const tv_req *r, tv_out *o, const char **outcome)
{
	tv_rec_s *rec = NULL;
	kpnp_span in;
	kpnp_body_iter it;
	kpnp_input_head h;
	int st = open_body(r, &rec, &in, outcome);
	kpnp_result res;

	if (st != TV_OK) {
		return st;
	}
	TV_INIT(&it);
	TV_INIT(&h);
	res = kpnp_input_begin(&it, &h, in);
	if (res != KPNP_OK) {
		return tv_status(res, KPNP_AT_BODY, outcome);
	}
	tv_put_uint(o, "level", h.level.v);
	tv_put_uint(o, "snap", h.snap.v);
	tv_put_uint(o, "newest", h.newest.v);
	tv_put_uint(o, "count", h.count);
	return decode_records(rec, &it, kpnp_input_next, "commands", o, outcome);
}

/* ---- encode ---- */

/* The request's paths that begin with "<prefix>/", in a request of their own with the prefix taken off; the paths
   are in *store, which the caller frees. False when there are none or there is no memory. */
static bool sub_of(const tv_req *r, tv_req *sub, tv_param **store, const char *prefix)
{
	size_t plen = strlen(prefix) + 1u;
	size_t n = 0;
	size_t i;

	if (!tv_has_prefix(r, prefix)) {
		return false;
	}
	*store = calloc(r->nparams, sizeof **store);
	if (*store == NULL) {
		return false;
	}
	for (i = 0; i < r->nparams; i++) {
		if (strncmp(r->params[i].path, prefix, plen - 1u) == 0 && r->params[i].path[plen - 1u] == '/') {
			(*store)[n] = r->params[i];
			(*store)[n].path += plen;
			n++;
		}
	}
	*sub = *r;
	sub->params = *store;
	sub->nparams = n;
	return true;
}

/* One record of the request, under "<prefix>", into the body. */
static int write_one(const tv_req *r, const char *prefix, uint32_t shape, kpnp_body_writer *w,
                     const kpnp_wval *previous, kpnp_wval *row, const char **outcome)
{
	tv_req sub;
	tv_param *store = NULL;
	int st;

	if (!sub_of(r, &sub, &store, prefix)) {
		return tv_errf(outcome, "%s is not a record", prefix);
	}
	st = tv_rec_body_write(&sub, shape, w, previous, row, outcome);
	free(store);
	return st;
}

/* The records "<name>/<i>/..." of the request, in a body of this shape: each is written after the one before, and
   the first error stops the body. For commands each starts from the one before. */
static int write_records(const tv_req *r, const char *name, uint32_t shape, kpnp_body_writer *w,
                         const char **outcome)
{
	kpnp_wval rows[2][KPNP_CLASS_MAX_FIELDS];
	unsigned i;

	for (i = 0;; i++) {
		char prefix[48];
		int st;

		(void)snprintf(prefix, sizeof prefix, "%s/%u", name, i);
		if (!tv_has_prefix(r, prefix)) {
			return TV_OK;
		}
		st = write_one(r, prefix, shape, w, i == 0u || shape != KPNP_SHAPE_COMMAND ? NULL : rows[(i - 1u) & 1u],
		               rows[i & 1u], outcome);
		if (st != TV_OK) {
			return st;
		}
	}
}

/* The body writer over the testee's scratch buffer. */
static kpnp_result writer_open(kpnp_body_writer *w, uint8_t **buf, size_t *cap)
{
	*buf = tv_scratch(cap);
	TV_INIT(w);
	return kpnp_body_writer_init(w, kpnp_mspan_of(*buf, *cap));
}

/* The answer of an encode: the bytes written, or the error that stopped it. */
static int writer_answer(kpnp_result res, const kpnp_body_writer *w, const uint8_t *buf, tv_out *o,
                         const char **outcome)
{
	size_t len = w->len;

	return tv_answer_bytes(res, buf, &len, o, outcome);
}

static int encode_snap(const tv_req *r, tv_out *o, const char **outcome)
{
	tv_rec_s *rec = tv_rec_need(r->ctx);
	kpnp_snap_head h;
	kpnp_body_writer w;
	kpnp_wval row[KPNP_CLASS_MAX_FIELDS];
	uint64_t pf;
	uint8_t *buf;
	size_t cap;
	kpnp_result res = writer_open(&w, &buf, &cap);
	int st = TV_OK;

	TV_INIT(&h);
	if (rec == NULL || !tv_get_u(r, "level", &h.level.v) || !tv_get_u(r, "number", &h.number.v) ||
	    !tv_get_u(r, "base", &h.base_back.v) || !tv_get_u(r, "tick", &h.tick.v) || !tv_get_u(r, "pf", &pf)) {
		return tv_errf(outcome, "a SNAP is level, number, base, tick and pf");
	}
	(void)tv_get_u(r, "input", &h.input.v);
	h.pf = pf & ~UINT64_C(1); /* the last part's bit is set after the part's records, as a server does */
	res = res == KPNP_OK ? kpnp_snap_write_head(&w, &h) : res;
	if (res == KPNP_OK && (pf >> 1) == 0u) {
		kpnp_span vis = kpnp_span_of(NULL, 0u);

		st = write_one(r, "player", KPNP_SHAPE_PLAYER, &w, NULL, row, outcome);
		(void)tv_get_bytes(r, "vis", &vis);
		res = st == TV_OK ? kpnp_snap_write_vis(&w, vis) : res;
	}
	if (res == KPNP_OK && st == TV_OK) {
		st = write_records(r, "entities", KPNP_SHAPE_ENTITY, &w, outcome);
	}
	if (st != TV_OK) {
		return st;
	}
	res = res == KPNP_OK && (pf & 1u) != 0u ? kpnp_snap_mark_last(&w) : res;
	return writer_answer(res, &w, buf, o, outcome);
}

/* EVENT and CEVENT: the head, then the records. */
static int encode_simple(const tv_req *r, tv_out *o, const char **outcome, bool event)
{
	tv_rec_s *rec = tv_rec_need(r->ctx);
	kpnp_event_head eh;
	kpnp_cevent_head ch;
	kpnp_body_writer w;
	uint8_t *buf;
	size_t cap;
	kpnp_result res = writer_open(&w, &buf, &cap);
	int st = TV_OK;

	TV_INIT(&eh);
	TV_INIT(&ch);
	if (rec == NULL || !tv_get_u(r, "level", &eh.level.v) ||
	    !tv_get_u(r, event ? "tick" : "after", event ? &eh.tick.v : &ch.after.v)) {
		return tv_errf(outcome, "an EVENT is level and tick, a CEVENT level and after");
	}
	ch.level = eh.level;
	if (res == KPNP_OK) {
		res = event ? kpnp_event_write_head(&w, &eh) : kpnp_cevent_write_head(&w, &ch);
	}
	if (res == KPNP_OK) {
		st = write_records(r, "records", event ? KPNP_SHAPE_EVENT : KPNP_SHAPE_CEVENT, &w, outcome);
	}
	return st != TV_OK ? st : writer_answer(res, &w, buf, o, outcome);
}

static int encode_event(const tv_req *r, tv_out *o, const char **outcome)
{
	return encode_simple(r, o, outcome, true);
}

static int encode_cevent(const tv_req *r, tv_out *o, const char **outcome)
{
	return encode_simple(r, o, outcome, false);
}

static int encode_input(const tv_req *r, tv_out *o, const char **outcome)
{
	tv_rec_s *rec = tv_rec_need(r->ctx);
	kpnp_input_head h;
	kpnp_body_writer w;
	uint8_t *buf;
	size_t cap;
	kpnp_result res = writer_open(&w, &buf, &cap);
	int st;

	TV_INIT(&h);
	if (rec == NULL || !tv_get_u(r, "level", &h.level.v) || !tv_get_u(r, "snap", &h.snap.v) ||
	    !tv_get_u(r, "newest", &h.newest.v)) {
		return tv_errf(outcome, "an INPUT is level, snap, newest and its commands");
	}
	for (;;) {
		char prefix[48];

		(void)snprintf(prefix, sizeof prefix, "commands/%u", (unsigned)h.count);
		if (!tv_has_prefix(r, prefix)) {
			break;
		}
		h.count++;
	}
	res = res == KPNP_OK ? kpnp_input_write_head(&w, &h) : res;
	st = res == KPNP_OK ? write_records(r, "commands", KPNP_SHAPE_COMMAND, &w, outcome) : TV_OK;
	return st != TV_OK ? st : writer_answer(res, &w, buf, o, outcome);
}

const tv_route tv_payload_routes[] = {
	{"body", "SNAP", decode_snap, encode_snap},
	{"body", "EVENT", decode_event, encode_event},
	{"body", "INPUT", decode_input, encode_input},
	{"body", "CEVENT", decode_cevent, encode_cevent},
	{NULL, NULL, NULL, NULL},
};
