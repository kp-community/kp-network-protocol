/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The area record: one record on its own, of the shapes entity, player, event, cevent, command and baseline (Sections
   8.2, 8.5, 9.1, 9.5 and 10). The classes, tables and baselines come from the setup; what a record without a "ref" is
   read against comes from the vector's start block: prev, start_class (a class number, or none) and start/<field>. */

#include "kpnp/registry.h"
#include "testee_rec.h"

typedef struct shape_name {
	const char *type;
	uint32_t shape;
} shape_name;

static const shape_name shapes[] = {
	{"entity", KPNP_SHAPE_ENTITY},   {"player", KPNP_SHAPE_PLAYER},   {"event", KPNP_SHAPE_EVENT},
	{"cevent", KPNP_SHAPE_CEVENT},   {"command", KPNP_SHAPE_COMMAND}, {"baseline", KPNP_SHAPE_BASELINE},
};

static uint32_t shape_of(const tv_req *r)
{
	size_t i;

	for (i = 0; r->type != NULL && i < TV_COUNT(shapes); i++) {
		if (strcmp(shapes[i].type, r->type) == 0) {
			return shapes[i].shape;
		}
	}
	return 0u;
}

/* The head bits: 0 is the removal, 1 the "ref" (the "cmd" of an event), the fields follow. */
#define BIT_REMOVE 0u
#define BIT_REF 1u
#define BIT_FIRST_FIELD 2u

/* ---- the base of a record on its own ---- */

/* The one row that a record's start block says the base holds: start_class is a class number (with the values
   start/<field>), or none, or absent (the base holds nothing). */
static int one_base(tv_rec_s *rec, const tv_req *r, const char **outcome)
{
	const tv_param *p = tv_find(r, "start_class");
	const kpnp_class *cls;
	kpnp_wval row[KPNP_CLASS_MAX_FIELDS];
	int st;

	rec->one_active = true;
	rec->one_held = false;
	if (p == NULL || p->lit.form == TV_NONE) {
		return tv_has_prefix(r, "start") ? tv_errf(outcome, "start/<field> without a start_class") : TV_OK;
	}
	if (p->lit.form != TV_UINT) {
		return tv_errf(outcome, "start_class is a class number or none");
	}
	cls = tv_rec_class(rec, p->lit.u);
	if (cls == NULL) {
		return tv_errf(outcome, "start_class names a class that is not declared");
	}
	memset(row, 0, sizeof row);
	st = tv_row_apply(r, "start", cls, row, outcome);
	if (st != TV_OK) {
		return st;
	}
	rec->one.entity = 0;
	rec->one.id = kpnp_class_id_of((uint32_t)p->lit.u);
	rec->one.cls = cls;
	rec->one.row = tv_row_dup(&rec->start_arena, cls, row);
	rec->one_held = rec->one.row != NULL;
	return rec->one_held ? TV_OK : tv_errf(outcome, "out of memory");
}

/* The default row of an event class: what an event with an empty head reads as. */
static kpnp_result default_row(tv_rec_s *rec, const kpnp_class *cls, kpnp_wval *row)
{
	uint8_t buf[16];
	size_t len = 0;
	size_t used = 0;
	kpnp_record k;
	kpnp_result res = kpnp_varint_encode(tv_class_number(cls), kpnp_mspan_of(buf, sizeof buf), &len);

	if (res != KPNP_OK) {
		return res;
	}
	buf[len++] = 0u;
	TV_INIT(&k);
	k.shape = KPNP_SHAPE_EVENT;
	return kpnp_record_read(kpnp_span_of(buf, len), &rec->ctx, &k, row, &used);
}

/* A command's row before it is read or written: zero, or the values the start block gives (the command before). */
static int command_start(tv_rec_s *rec, const tv_req *r, kpnp_record *k, kpnp_wval *row, const char **outcome)
{
	const kpnp_class *cls = tv_rec_input_class(rec);

	memset(row, 0, KPNP_CLASS_MAX_FIELDS * sizeof *row);
	k->start = KPNP_START_ZERO;
	if (!tv_has_prefix(r, "start")) {
		return TV_OK;
	}
	if (cls == NULL) {
		return tv_errf(outcome, "no input class is declared");
	}
	k->start = KPNP_START_PREVIOUS;
	return tv_row_apply(r, "start", cls, row, outcome);
}

/* ---- decode ---- */

static const char *start_word(uint32_t start)
{
	switch (start) {
	case KPNP_START_BASE:
		return "base";
	case KPNP_START_BASELINE:
		return "baseline";
	case KPNP_START_PREVIOUS:
		return "previous";
	case KPNP_START_DEFAULT:
		return "default";
	default:
		return "zero";
	}
}

/* 15: a field of an encoding the reader does not know is stepped over and not stored, so it is in neither list. */
static bool stored(const kpnp_fielddef *fd)
{
	return kpnp_reg_encoding_find(fd->form, fd->enc) != NULL;
}

/* The fields that differ from the start, and for the fields that were sent what the wire carried (k->wire, which the
   caller set before the read). */
static int put_values(tv_out *o, const kpnp_class *cls, const kpnp_record *k, const kpnp_wval *start,
                      const kpnp_wval *row, const char **outcome)
{
	kpnp_bits changed;
	size_t n = tv_class_fields(cls);
	size_t i;
	kpnp_result res = kpnp_record_diff(k, cls, start, row, &changed);

	if (k->wire == NULL) {
		return tv_errf(outcome, "a record is described only when it was read with its wire values");
	}
	if (res != KPNP_OK) {
		return tv_enc_status(res, outcome);
	}
	for (i = 0; i < n; i++) {
		kpnp_fielddef fd;

		if (!tv_field(cls, i, &fd)) {
			return tv_errf(outcome, "a field is unreadable");
		}
		if (!stored(&fd)) {
			continue;
		}
		if (tv_bit(&changed, BIT_FIRST_FIELD + i)) {
			tv_put_val(o, "row", &fd, &row[i]);
		}
		if (tv_bit(&k->head, BIT_FIRST_FIELD + i)) {
			tv_put_val(o, "sent", &fd, &k->wire[i]);
		}
	}
	return TV_OK;
}

int tv_rec_describe(tv_rec_s *rec, tv_out *o, const kpnp_record *k, const kpnp_wval *row, const kpnp_wval *previous,
                    const char **outcome)
{
	const kpnp_class *cls;
	const kpnp_wval *held = NULL;
	bool ref_or_cmd = tv_bit(&k->head, BIT_REF);

	if (k->shape == KPNP_SHAPE_ENTITY) {
		tv_put_uint(o, "step", k->step);
	}
	tv_put_set(o, "head", &k->head);
	if (k->shape == KPNP_SHAPE_ENTITY || k->shape == KPNP_SHAPE_BASELINE) {
		tv_put_uint(o, "entity", k->entity.v);
	}
	if (k->shape == KPNP_SHAPE_ENTITY && tv_bit(&k->head, BIT_REMOVE)) {
		return TV_OK;
	}
	if (ref_or_cmd && (k->shape == KPNP_SHAPE_ENTITY || k->shape == KPNP_SHAPE_PLAYER)) {
		tv_put_uint(o, "ref", k->ref);
	}
	if (ref_or_cmd && k->shape == KPNP_SHAPE_EVENT) {
		tv_put_uint(o, "cmd", k->ref);
	}
	tv_put_uint(o, "class", k->class_id.v);
	cls = k->shape == KPNP_SHAPE_COMMAND ? tv_rec_input_class(rec) : tv_rec_class(rec, k->class_id.v);
	if (cls == NULL || kpnp_record_start_row(&rec->ctx, k, previous, &held) != KPNP_OK) {
		return tv_errf(outcome, "the class or the start of the record is not held");
	}
	tv_put_sym(o, "start", start_word(k->start));
	return put_values(o, cls, k, held, row, outcome);
}

static int decode_record(const tv_req *r, tv_out *o, const char **outcome)
{
	tv_rec_s *rec = tv_rec_need(r->ctx);
	uint32_t shape = shape_of(r);
	kpnp_span in;
	kpnp_record k;
	kpnp_wval row[KPNP_CLASS_MAX_FIELDS];
	kpnp_wval previous[KPNP_CLASS_MAX_FIELDS];
	uint64_t prev = 0;
	size_t used = 0;
	kpnp_arena_mark mark;
	kpnp_result res;
	int st;

	if (rec == NULL || shape == 0u) {
		return tv_errf(outcome, "no record of type %s", r->type != NULL ? r->type : "");
	}
	st = tv_need_bytes(r, &in, outcome);
	if (st != TV_OK) {
		return st;
	}
	if (tv_get_u(r, "prev", &prev) && prev > UINT32_MAX) {
		return tv_errf(outcome, "prev is a number of an entity");
	}
	TV_INIT(&k);
	tv_rec_wire(rec, &k);
	k.shape = shape;
	k.entity = kpnp_entity_of((uint32_t)prev);
	memset(row, 0, sizeof row);
	mark = kpnp_arena_mark_now(&rec->start_arena);
	st = shape == KPNP_SHAPE_COMMAND ? command_start(rec, r, &k, row, outcome) : one_base(rec, r, outcome);
	memcpy(previous, row, sizeof previous);
	if (st == TV_OK) {
		res = kpnp_record_read(in, &rec->ctx, &k, row, &used);
		if (res == KPNP_OK && used != in.n) {
			res = KPNP_E_TRAILING;
		}
		st = res == KPNP_OK ? tv_rec_describe(rec, o, &k, row, previous, outcome) : tv_status(res, KPNP_AT_BODY, outcome);
	}
	rec->one_active = false;
	(void)kpnp_arena_rewind(&rec->start_arena, mark);
	return st;
}

/* ---- encode ---- */

/* The class of the record to write: a command has the input class; a removal none; a record with a "ref" the class it
   names; an entity or player record without one the class the base holds; an event or a client event the "class" of
   the request. */
static const kpnp_class *record_class(tv_rec_s *rec, const tv_req *r, const kpnp_record *k)
{
	uint64_t id;
	kpnp_class_id held;
	const kpnp_wval *row;

	if (k->shape == KPNP_SHAPE_COMMAND) {
		return tv_rec_input_class(rec);
	}
	if (k->shape == KPNP_SHAPE_ENTITY && tv_bit(&k->head, BIT_REMOVE)) {
		return NULL;
	}
	if (k->shape != KPNP_SHAPE_ENTITY && k->shape != KPNP_SHAPE_PLAYER) {
		return tv_get_u(r, "class", &id) ? tv_rec_class(rec, id) : NULL;
	}
	if (tv_bit(&k->head, BIT_REF)) {
		return tv_rec_class(rec, k->ref >> 1);
	}
	if (rec->ctx.start_of(rec->ctx.user, KPNP_START_BASE, k->entity, kpnp_class_id_of(0u), &held, &row) != KPNP_OK) {
		return NULL;
	}
	return tv_rec_class(rec, held.v);
}

/* What the record starts from, as the writer needs it: the kind of start. */
static uint32_t write_start_kind(const kpnp_record *k)
{
	switch (k->shape) {
	case KPNP_SHAPE_ENTITY:
	case KPNP_SHAPE_PLAYER:
		if (!tv_bit(&k->head, BIT_REF)) {
			return KPNP_START_BASE;
		}
		return (k->ref & 1u) != 0u ? KPNP_START_BASELINE : KPNP_START_ZERO;
	case KPNP_SHAPE_EVENT:
		return KPNP_START_DEFAULT;
	default:
		return KPNP_START_ZERO;
	}
}

/* The head bits, "ref" or "cmd", "step" and "entity" of the request into k; an entity record's number is prev + step. */
static int record_inputs(const tv_req *r, kpnp_record *k, uint64_t prev, const char **outcome)
{
	const tv_param *head = tv_find(r, "head");
	uint64_t v = 0;

	if (head == NULL || head->lit.form != TV_SET) {
		return tv_errf(outcome, "a record has a head");
	}
	k->head = head->lit.bits;
	if (tv_get_u(r, "ref", &v) || tv_get_u(r, "cmd", &v)) {
		k->ref = v;
	}
	if (tv_get_u(r, "step", &v)) {
		k->step = v;
	}
	if (k->shape == KPNP_SHAPE_ENTITY && (prev > UINT32_MAX || k->step > UINT32_MAX - prev)) {
		return tv_errf(outcome, "prev and step are not the number of an entity");
	}
	k->entity = kpnp_entity_of((uint32_t)(k->shape == KPNP_SHAPE_ENTITY ? prev + k->step : 0u));
	if (k->shape == KPNP_SHAPE_BASELINE) {
		if (!tv_get_u(r, "entity", &v) || v > UINT32_MAX) {
			return tv_errf(outcome, "a baseline has an entity");
		}
		k->entity = kpnp_entity_of((uint32_t)v);
	}
	return TV_OK;
}

/* What a record to write is made of: the shape, the entity before it, and the command before it (NULL for the first
   command and for every other shape); then k holds its heads, entity, start and class, cls is the class (NULL for a
   removal) and held the row it starts from. */
typedef struct write_spec {
	uint32_t shape;
	uint64_t prev;
	const kpnp_wval *previous;
	kpnp_record k;
	const kpnp_class *cls;
	const kpnp_wval *held;
} write_spec;

/* The record the request describes: its shape, heads, entity, start and class. The base of the record is in the
   context. */
static int record_to_write(tv_rec_s *rec, const tv_req *r, write_spec *w, const char **outcome)
{
	kpnp_record *k = &w->k;
	int st;

	TV_INIT(k);
	k->shape = w->shape;
	st = record_inputs(r, k, w->prev, outcome);
	if (st != TV_OK) {
		return st;
	}
	k->start = w->shape == KPNP_SHAPE_COMMAND ? (w->previous != NULL ? KPNP_START_PREVIOUS : KPNP_START_ZERO)
	                                          : write_start_kind(k);
	w->cls = record_class(rec, r, k);
	if (w->cls == NULL && !(w->shape == KPNP_SHAPE_ENTITY && tv_bit(&k->head, BIT_REMOVE))) {
		return tv_errf(outcome, "the class of the record is not held");
	}
	k->class_id = kpnp_class_id_of(w->cls == NULL || w->shape == KPNP_SHAPE_COMMAND ? 0u : tv_class_number(w->cls));
	return TV_OK;
}

/* The row the writer is given: the start (an event's default row when it has no other) with the request's row/ values. */
static int write_rows(tv_rec_s *rec, const tv_req *r, const kpnp_class *cls, const kpnp_wval *held, kpnp_wval *row,
                      const char **outcome)
{
	kpnp_classdef d;

	TV_INIT(&d);
	if (kpnp_class_info(cls, &d) != KPNP_OK) {
		return tv_errf(outcome, "the class is unreadable");
	}
	if (held != NULL) {
		memcpy(row, held, d.field_count * sizeof *row);
	} else if (d.kind == KPNP_KIND_EVENT && default_row(rec, cls, row) != KPNP_OK) {
		return tv_errf(outcome, "the default row of the class is not readable");
	}
	return tv_row_apply(r, "row", cls, row, outcome);
}

/* The start row the writer is given (w->held) and the row of values it writes (row), settled for the record. */
static int settle(tv_rec_s *rec, const tv_req *r, write_spec *w, kpnp_wval *row, const char **outcome)
{
	w->held = NULL;
	memset(row, 0, KPNP_CLASS_MAX_FIELDS * sizeof *row);
	if (w->cls == NULL) {
		return TV_OK;
	}
	if (kpnp_record_start_row(&rec->ctx, &w->k, w->previous, &w->held) != KPNP_OK) {
		return tv_errf(outcome, "the start of the record is not held");
	}
	return write_rows(rec, r, w->cls, w->held, row, outcome);
}

static int encode_record(const tv_req *r, tv_out *o, const char **outcome)
{
	tv_rec_s *rec = tv_rec_need(r->ctx);
	write_spec w;
	kpnp_record command;
	kpnp_wval previous[KPNP_CLASS_MAX_FIELDS];
	kpnp_wval row[KPNP_CLASS_MAX_FIELDS];
	size_t cap;
	uint8_t *buf = tv_scratch(&cap);
	size_t len = 0;
	kpnp_arena_mark mark;
	int st;

	memset(&w, 0, sizeof w);
	w.shape = shape_of(r);
	if (rec == NULL || w.shape == 0u) {
		return tv_errf(outcome, "no record of type %s", r->type != NULL ? r->type : "");
	}
	(void)tv_get_u(r, "prev", &w.prev);
	mark = kpnp_arena_mark_now(&rec->start_arena);
	memset(previous, 0, sizeof previous);
	TV_INIT(&command);
	st = w.shape == KPNP_SHAPE_COMMAND ? command_start(rec, r, &command, previous, outcome) : one_base(rec, r, outcome);
	w.previous = command.start == KPNP_START_PREVIOUS ? previous : NULL;
	if (st == TV_OK) {
		st = record_to_write(rec, r, &w, outcome);
	}
	if (st == TV_OK) {
		st = settle(rec, r, &w, row, outcome);
	}
	if (st == TV_OK) {
		st = tv_answer_bytes(kpnp_record_write(&w.k, w.cls, w.held, row, kpnp_mspan_of(buf, cap), &len), buf, &len, o,
		                     outcome);
	}
	rec->one_active = false;
	(void)kpnp_arena_rewind(&rec->start_arena, mark);
	return st;
}

/* The record of a body, by the body writer. r holds the record's own paths (head, ref or cmd, step, class, row/...);
   previous is the command before (NULL for the first); row receives the values written, as the next command's
   start. */
int tv_rec_body_write(const tv_req *r, uint32_t shape, kpnp_body_writer *bw, const kpnp_wval *previous, kpnp_wval *row,
                      const char **outcome)
{
	tv_rec_s *rec = tv_rec_need(r->ctx);
	write_spec w;
	int st;

	if (rec == NULL) {
		return tv_errf(outcome, "out of memory");
	}
	memset(&w, 0, sizeof w);
	w.shape = shape;
	w.prev = bw->prev.v;
	w.previous = previous;
	st = record_to_write(rec, r, &w, outcome);
	if (st == TV_OK) {
		st = settle(rec, r, &w, row, outcome);
	}
	if (st != TV_OK) {
		return st;
	}
	return tv_enc_status(shape == KPNP_SHAPE_PLAYER ? kpnp_snap_write_player(bw, &w.k, w.cls, w.held, row)
	                                                 : kpnp_body_write_record(bw, &w.k, w.cls, w.held, row),
	                     outcome);
}

const tv_route tv_record_routes[] = {
	{"record", NULL, decode_record, encode_record},
	{NULL, NULL, NULL, NULL},
};
