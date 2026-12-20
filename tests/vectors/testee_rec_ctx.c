/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The record half of the testee's context: the classes, tables and baselines that `declare` applies, the start rows
   that `start` gives, and the callbacks (kpnp_rec_ctx, kpnp_table_env) that hand them to the codecs. The state lives
   in the context's arena, so a `reset` forgets it with the arena. A declaration is read by the codec of its body;
   where that answers "not implemented", testee_decl_class.c reads it. */

#include <stdlib.h>

#include "testee_rec.h"

/* The room for the rows of a base: a snapshot of many entities with all their fields. */
#define START_BYTES (4u << 20)

static uint8_t start_block[START_BYTES];

/* ---- fields and values ---- */

size_t tv_class_fields(const kpnp_class *cls)
{
	kpnp_classdef d;

	TV_INIT(&d);
	return kpnp_class_info(cls, &d) == KPNP_OK ? d.field_count : 0u;
}

uint32_t tv_class_number(const kpnp_class *cls)
{
	kpnp_classdef d;

	TV_INIT(&d);
	return kpnp_class_info(cls, &d) == KPNP_OK ? d.id.v : 0u;
}

bool tv_field(const kpnp_class *cls, size_t i, kpnp_fielddef *fd)
{
	TV_INIT(fd);
	return kpnp_class_field(cls, i, fd) == KPNP_OK;
}

void tv_field_name(const kpnp_fielddef *fd, char out[KPNP_NAME_MAX + 1u])
{
	memcpy(out, fd->name.text, fd->name.len);
	out[fd->name.len] = '\0';
}

static bool is_signed(const kpnp_fielddef *fd)
{
	return fd->form == 0u && fd->enc >= 1u && fd->enc <= 3u;
}

void tv_put_val(tv_out *o, const char *prefix, const kpnp_fielddef *fd, const kpnp_wval *w)
{
	char name[KPNP_NAME_MAX + 1u];

	tv_field_name(fd, name);
	if (fd->form == 1u) {
		tv_put_f32f(o, (uint32_t)w->v, "%s/%s", prefix, name);
	} else if (fd->form == 2u) {
		tv_put_hexf(o, w->bytes, "%s/%s", prefix, name);
	} else if (is_signed(fd)) {
		tv_put_sintf(o, (int64_t)w->v, "%s/%s", prefix, name);
	} else {
		tv_put_uintf(o, w->v, "%s/%s", prefix, name);
	}
}

bool tv_val_of(const tv_lit *l, const kpnp_fielddef *fd, kpnp_wval *w)
{
	memset(w, 0, sizeof *w);
	switch (l->form) {
	case TV_UINT:
		w->v = l->u;
		return fd->form == 0u;
	case TV_SINT:
		w->v = (uint64_t)l->s;
		return fd->form == 0u;
	case TV_F32:
		w->v = l->u;
		return fd->form == 1u;
	case TV_HEX:
	case TV_STR:
		w->bytes = kpnp_span_of(l->bytes, l->n);
		return fd->form == 2u;
	default:
		return false;
	}
}

bool tv_has_prefix(const tv_req *r, const char *prefix)
{
	size_t n = strlen(prefix);
	size_t i;

	for (i = 0; i < r->nparams; i++) {
		if (strncmp(r->params[i].path, prefix, n) == 0 && r->params[i].path[n] == '/') {
			return true;
		}
	}
	return false;
}

/* The index of the field of this name, or the field count. */
static size_t field_index(const kpnp_class *cls, const char *name)
{
	size_t n = tv_class_fields(cls);
	size_t i;

	for (i = 0; i < n; i++) {
		kpnp_fielddef fd;
		char fname[KPNP_NAME_MAX + 1u];

		if (tv_field(cls, i, &fd)) {
			tv_field_name(&fd, fname);
			if (strcmp(fname, name) == 0) {
				return i;
			}
		}
	}
	return n;
}

int tv_row_apply(const tv_req *r, const char *prefix, const kpnp_class *cls, kpnp_wval *row, const char **outcome)
{
	size_t plen = strlen(prefix);
	size_t n = tv_class_fields(cls);
	size_t i;

	for (i = 0; i < r->nparams; i++) {
		const char *path = r->params[i].path;
		size_t f;
		kpnp_fielddef fd;

		if (strncmp(path, prefix, plen) != 0 || path[plen] != '/') {
			continue;
		}
		f = field_index(cls, path + plen + 1u);
		if (f == n) {
			return tv_errf(outcome, "%s names no field of the class", path);
		}
		if (!tv_field(cls, f, &fd) || !tv_val_of(&r->params[i].lit, &fd, &row[f])) {
			return tv_errf(outcome, "%s is not a value of the field", path);
		}
	}
	return TV_OK;
}

kpnp_wval *tv_row_dup(kpnp_arena *a, const kpnp_class *cls, const kpnp_wval *row)
{
	size_t n = tv_class_fields(cls);
	void *mem = NULL;
	kpnp_wval *copy;
	size_t i;

	if (kpnp_arena_alloc_array(a, n == 0u ? 1u : n, sizeof *copy, _Alignof(kpnp_wval), &mem) != KPNP_OK) {
		return NULL;
	}
	copy = mem;
	for (i = 0; i < n; i++) {
		copy[i] = row[i];
		if (row[i].bytes.n > 0u) {
			void *b = NULL;

			if (kpnp_arena_alloc(a, row[i].bytes.n, 1u, &b) != KPNP_OK) {
				return NULL;
			}
			memcpy(b, row[i].bytes.p, row[i].bytes.n);
			copy[i].bytes = kpnp_span_of(b, row[i].bytes.n);
		}
	}
	return copy;
}

/* ---- what is held ---- */

static size_t find_class(const tv_rec_s *rec, uint64_t id)
{
	size_t i;

	for (i = 0; i < rec->nclasses && rec->classes[i].id != id; i++) {
	}
	return i;
}

static size_t find_table(const tv_rec_s *rec, uint32_t id)
{
	size_t i;

	for (i = 0; i < rec->ntables && rec->tables[i].id.v != id; i++) {
	}
	return i;
}

static size_t find_baseline(const tv_rec_s *rec, uint32_t entity)
{
	size_t i;

	for (i = 0; i < rec->nbaselines && rec->baselines[i].entity != entity; i++) {
	}
	return i;
}

const kpnp_class *tv_rec_class(const tv_rec_s *rec, uint64_t id)
{
	size_t i = find_class(rec, id);

	return i < rec->nclasses ? rec->classes[i].cls : NULL;
}

const kpnp_class *tv_rec_input_class(const tv_rec_s *rec)
{
	return rec->ctx.input_class;
}

const kpnp_class *tv_rec_class_of_kind(const tv_rec_s *rec, uint64_t kind)
{
	size_t i;

	for (i = 0; i < rec->nclasses; i++) {
		kpnp_classdef d;

		TV_INIT(&d);
		if (kpnp_class_info(rec->classes[i].cls, &d) == KPNP_OK && d.kind == kind) {
			return rec->classes[i].cls;
		}
	}
	return NULL;
}

static const kpnp_class *cb_class_of(void *user, kpnp_class_id id)
{
	return tv_rec_class(user, id.v);
}

static kpnp_result cb_table_of(void *user, kpnp_table_id id, kpnp_tabledef *out)
{
	const tv_rec_s *rec = user;
	size_t i = find_table(rec, id.v);

	if (i == rec->ntables) {
		return KPNP_EMPTY;
	}
	*out = rec->tables[i];
	return KPNP_OK;
}

static kpnp_result give(const tv_held_row *h, kpnp_class_id *cls, const kpnp_wval **row)
{
	*cls = h->id;
	*row = h->row;
	return KPNP_OK;
}

/* What the base holds for an entity (0: the player): the one row of a record read on its own, or a row `start` gave. */
static kpnp_result base_of(const tv_rec_s *rec, kpnp_entity e, kpnp_class_id *cls, const kpnp_wval **row)
{
	size_t i;

	if (rec->one_active) {
		return rec->one_held ? give(&rec->one, cls, row) : KPNP_EMPTY;
	}
	for (i = 0; i < rec->nslots; i++) {
		if (rec->slots[i].entity == e.v) {
			return give(&rec->slots[i], cls, row);
		}
	}
	return KPNP_EMPTY;
}

/* The baseline of an entity, with the class it was declared in: the library compares it with the "ref" (8.5 gives an
   entity one baseline). */
static kpnp_result cb_start_of(void *user, uint32_t start, kpnp_entity e, kpnp_class_id want, kpnp_class_id *cls,
                               const kpnp_wval **row)
{
	const tv_rec_s *rec = user;
	size_t i;

	(void)want;
	if (start == KPNP_START_BASE) {
		return base_of(rec, e, cls, row);
	}
	if (start == KPNP_START_BASELINE) {
		i = find_baseline(rec, e.v);
		return i < rec->nbaselines ? give(&rec->baselines[i], cls, row) : KPNP_EMPTY;
	}
	return KPNP_EMPTY;
}

tv_rec_s *tv_rec_need(tv_ctx *c)
{
	tv_rec_s *rec = tv_rec(c);
	void *mem = NULL;
	kpnp_arena_config cfg;

	if (rec == NULL) {
		if (kpnp_arena_alloc(tv_arena(c), sizeof *rec, _Alignof(tv_rec_s), &mem) != KPNP_OK) {
			return NULL;
		}
		rec = mem;
		TV_INIT(&rec->ctx);
		rec->ctx.user = rec;
		rec->ctx.class_of = cb_class_of;
		rec->ctx.start_of = cb_start_of;
		TV_INIT(&rec->env);
		rec->env.user = rec;
		rec->env.table_of = cb_table_of;
		TV_INIT(&cfg);
		cfg.first = kpnp_mspan_of(start_block, sizeof start_block);
		TV_INIT(&rec->start_arena);
		if (kpnp_arena_init(&rec->start_arena, &cfg) != KPNP_OK) {
			return NULL;
		}
		tv_rec_set(c, rec);
	}
	rec->ctx.max_entities = tv_limit(c, "max_entities");
	return rec;
}

const kpnp_rec_ctx *tv_rec_ctx(tv_ctx *c)
{
	tv_rec_s *rec = tv_rec_need(c);

	return rec == NULL ? NULL : &rec->ctx;
}

const kpnp_table_env *tv_class_env(tv_ctx *c)
{
	tv_rec_s *rec = tv_rec_need(c);

	return rec == NULL ? NULL : &rec->env;
}

/* ---- declare ---- */

/* The rules across messages that the schema keeps (7.2, 7.5, 8.5): the text of the rule that a declaration breaks
   against what the context holds, or NULL. */
const char *tv_rec_clash_class(const tv_rec_s *rec, const kpnp_classdef *d)
{
	size_t i;

	if (find_class(rec, d->id.v) != rec->nclasses) {
		return "a class number is declared twice in a level";
	}
	for (i = 0; i < rec->nclasses; i++) {
		kpnp_classdef held;

		TV_INIT(&held);
		if (kpnp_class_info(rec->classes[i].cls, &held) == KPNP_OK && held.name.len == d->name.len &&
		    memcmp(held.name.text, d->name.text, d->name.len) == 0) {
			return "two classes have one name in a level";
		}
	}
	if (d->kind == KPNP_KIND_INPUT && rec->ctx.input_class != NULL) {
		return "a second class of kind 4 in a level";
	}
	return NULL;
}

const char *tv_rec_clash_table(const tv_rec_s *rec, const kpnp_tabledef *t)
{
	return find_table(rec, t->id.v) != rec->ntables ? "a table number is declared twice in a level" : NULL;
}

/* One baseline for each entity (8.5). */
const char *tv_rec_clash_baseline(const tv_rec_s *rec, const kpnp_record *k)
{
	return find_baseline(rec, k->entity.v) != rec->nbaselines ? "a second baseline for an entity number" : NULL;
}

static int keep_class(tv_rec_s *rec, const kpnp_class *cls, const char **outcome)
{
	const char *why;
	kpnp_classdef d;

	TV_INIT(&d);
	if (kpnp_class_info(cls, &d) != KPNP_OK) {
		return tv_errf(outcome, "the class is unreadable");
	}
	why = tv_rec_clash_class(rec, &d);
	if (why != NULL) {
		return tv_errf(outcome, "%s", why);
	}
	if (rec->nclasses == TV_MAX_CLASSES) {
		return tv_errf(outcome, "too many classes");
	}
	rec->classes[rec->nclasses].id = d.id.v;
	rec->classes[rec->nclasses].cls = cls;
	rec->nclasses++;
	if (d.kind == KPNP_KIND_INPUT) {
		rec->ctx.input_class = cls;
	}
	return TV_OK;
}

static int keep_table(tv_rec_s *rec, const kpnp_tabledef *t, const char **outcome)
{
	const char *why = tv_rec_clash_table(rec, t);

	if (why != NULL) {
		return tv_errf(outcome, "%s", why);
	}
	if (rec->ntables == TV_MAX_TABLES) {
		return tv_errf(outcome, "too many tables");
	}
	rec->tables[rec->ntables++] = *t;
	return TV_OK;
}

static int keep_baseline(tv_ctx *c, tv_rec_s *rec, const kpnp_record *k, const kpnp_wval *row, const char **outcome)
{
	const kpnp_class *cls = tv_rec_class(rec, k->class_id.v);
	const char *why = tv_rec_clash_baseline(rec, k);
	tv_held_row *h;

	if (cls == NULL) {
		return tv_errf(outcome, "the baseline's class is not declared");
	}
	if (why != NULL) {
		return tv_errf(outcome, "%s", why);
	}
	if (rec->nbaselines == TV_MAX_BASELINES) {
		return tv_errf(outcome, "too many baselines");
	}
	h = &rec->baselines[rec->nbaselines];
	h->entity = k->entity.v;
	h->id = k->class_id;
	h->cls = cls;
	h->row = tv_row_dup(tv_arena(c), cls, row);
	if (h->row == NULL) {
		return tv_errf(outcome, "out of memory");
	}
	rec->nbaselines++;
	return TV_OK;
}

/* The body of a CLASSDEF, TABLEDEF or BASELINE, by the codec of that body. */
static kpnp_result read_decl(tv_ctx *c, tv_rec_s *rec, const char *type, kpnp_span body, tv_decl *d)
{
	memset(d, 0, sizeof *d);
	TV_INIT(&d->table);
	TV_INIT(&d->baseline);
	if (strcmp(type, "CLASSDEF") == 0) {
		return kpnp_classdef_read(body, &rec->env, tv_arena(c), &d->cls);
	}
	if (strcmp(type, "TABLEDEF") == 0) {
		return kpnp_tabledef_read(body, tv_limit(c, "max_table_entries"), &d->table);
	}
	return kpnp_baseline_read(body, &rec->ctx, &d->baseline, d->row);
}

static int declare_body(tv_ctx *c, tv_rec_s *rec, const char *type, kpnp_span body, const char **outcome)
{
	tv_decl d;
	kpnp_result res = read_decl(c, rec, type, body, &d);

	if (res != KPNP_OK) {
		return tv_status(res, KPNP_AT_BODY, outcome);
	}
	if (strcmp(type, "CLASSDEF") == 0) {
		return keep_class(rec, d.cls, outcome);
	}
	if (strcmp(type, "TABLEDEF") == 0) {
		return keep_table(rec, &d.table, outcome);
	}
	return keep_baseline(c, rec, &d.baseline, d.row, outcome);
}

/* A TABLESET changes no class, and the testee keeps no table values: the body is read and judged. */
static int declare_tableset(tv_rec_s *rec, kpnp_span body, const char **outcome)
{
	kpnp_tableset m;

	TV_INIT(&m);
	return tv_status(kpnp_tableset_read(body, &rec->env, &m), KPNP_AT_BODY, outcome);
}

int tv_ctx_declare(tv_ctx *c, const tv_req *r, tv_out *o, const char **outcome)
{
	tv_rec_s *rec = tv_rec_need(c);
	kpnp_span body;
	int st;

	(void)o;
	if (rec == NULL) {
		return tv_errf(outcome, "declare: out of memory");
	}
	st = tv_need_bytes(r, &body, outcome);
	if (st != TV_OK) {
		return st;
	}
	if (r->kind == NULL) {
		return tv_errf(outcome, "declare: no type");
	}
	if (strcmp(r->kind, "TABLESET") == 0) {
		return declare_tableset(rec, body, outcome);
	}
	if (strcmp(r->kind, "CLASSDEF") == 0 || strcmp(r->kind, "TABLEDEF") == 0 || strcmp(r->kind, "BASELINE") == 0) {
		return declare_body(c, rec, r->kind, body, outcome);
	}
	return tv_errf(outcome, "declare: %s is not a declaration", r->kind);
}

/* ---- start ---- */

/* "entity/<n>/<field>" or "player/<field>": the entity number (0 for the player) and the rest of the path, or false. */
static bool start_path(const char *path, uint32_t *entity, const char **field)
{
	char *end;
	unsigned long n;

	if (strncmp(path, "player/", 7) == 0) {
		*entity = 0u;
		*field = path + 7;
		return true;
	}
	if (strncmp(path, "entity/", 7) != 0) {
		return false;
	}
	n = strtoul(path + 7, &end, 10);
	if (end == path + 7 || *end != '/' || n == 0u || n > UINT32_MAX) {
		return false;
	}
	*entity = (uint32_t)n;
	*field = end + 1;
	return true;
}

static tv_held_row *slot_of(tv_rec_s *rec, uint32_t entity)
{
	size_t i;

	for (i = 0; i < rec->nslots; i++) {
		if (rec->slots[i].entity == entity) {
			return &rec->slots[i];
		}
	}
	return NULL;
}

/* One slot, with a zero row, for the class a "class" parameter names. */
static int start_slot(tv_rec_s *rec, const tv_param *p, uint32_t entity, const char **outcome)
{
	tv_held_row *h = &rec->slots[rec->nslots];
	kpnp_wval zero[KPNP_CLASS_MAX_FIELDS];

	if (p->lit.form != TV_UINT || p->lit.u > UINT32_MAX || slot_of(rec, entity) != NULL) {
		return tv_errf(outcome, "start: %s is not one class number", p->path);
	}
	h->entity = entity;
	h->id = kpnp_class_id_of((uint32_t)p->lit.u);
	h->cls = tv_rec_class(rec, p->lit.u);
	if (h->cls == NULL) {
		return tv_errf(outcome, "start: %s names a class that is not declared", p->path);
	}
	memset(zero, 0, sizeof zero);
	h->row = tv_row_dup(&rec->start_arena, h->cls, zero);
	if (h->row == NULL) {
		return tv_errf(outcome, "start: out of memory");
	}
	rec->nslots++;
	return TV_OK;
}

/* The slots: one for each "class" the request gives. */
static int start_slots(tv_rec_s *rec, const tv_req *r, const char **outcome)
{
	size_t i;
	void *mem = NULL;
	size_t count = 0;

	for (i = 0; i < r->nparams; i++) {
		uint32_t e;
		const char *field;

		if (start_path(r->params[i].path, &e, &field) && strcmp(field, "class") == 0) {
			count++;
		}
	}
	if (count == 0u) {
		return TV_OK;
	}
	if (kpnp_arena_alloc_array(&rec->start_arena, count, sizeof *rec->slots, _Alignof(tv_held_row), &mem) != KPNP_OK) {
		return tv_errf(outcome, "start: out of memory");
	}
	rec->slots = mem;
	for (i = 0; i < r->nparams; i++) {
		uint32_t e;
		const char *field;

		if (start_path(r->params[i].path, &e, &field) && strcmp(field, "class") == 0) {
			int st = start_slot(rec, &r->params[i], e, outcome);

			if (st != TV_OK) {
				return st;
			}
		}
	}
	return TV_OK;
}

/* One field value of a slot: the literal, with its bytes copied into the start arena. */
static int start_value(tv_rec_s *rec, const tv_param *p, tv_held_row *h, const char *field, const char **outcome)
{
	size_t f = field_index(h->cls, field);
	kpnp_fielddef fd;
	void *b = NULL;

	if (f == tv_class_fields(h->cls) || !tv_field(h->cls, f, &fd)) {
		return tv_errf(outcome, "start: %s is not a field of its class", p->path);
	}
	if (!tv_val_of(&p->lit, &fd, &h->row[f])) {
		return tv_errf(outcome, "start: %s is not a value of the field", p->path);
	}
	if (h->row[f].bytes.n > 0u) {
		if (kpnp_arena_alloc(&rec->start_arena, h->row[f].bytes.n, 1u, &b) != KPNP_OK) {
			return tv_errf(outcome, "start: out of memory");
		}
		memcpy(b, h->row[f].bytes.p, h->row[f].bytes.n);
		h->row[f].bytes = kpnp_span_of(b, h->row[f].bytes.n);
	}
	return TV_OK;
}

static int start_values(tv_rec_s *rec, const tv_req *r, const char **outcome)
{
	size_t i;

	for (i = 0; i < r->nparams; i++) {
		uint32_t e;
		const char *field;
		tv_held_row *h;
		int st;

		if (!start_path(r->params[i].path, &e, &field) || strcmp(field, "class") == 0) {
			continue;
		}
		h = slot_of(rec, e);
		if (h == NULL) {
			return tv_errf(outcome, "start: %s has no class", r->params[i].path);
		}
		st = start_value(rec, &r->params[i], h, field, outcome);
		if (st != TV_OK) {
			return st;
		}
	}
	return TV_OK;
}

int tv_ctx_start(tv_ctx *c, const tv_req *r, tv_out *o, const char **outcome)
{
	tv_rec_s *rec = tv_rec_need(c);
	int st;

	(void)o;
	if (rec == NULL) {
		return tv_errf(outcome, "start: out of memory");
	}
	kpnp_arena_reset(&rec->start_arena);
	rec->slots = NULL;
	rec->nslots = 0;
	st = start_slots(rec, r, outcome);
	return st != TV_OK ? st : start_values(rec, r, outcome);
}
