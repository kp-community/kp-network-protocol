/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The area decl-class: bodies of CLASSDEF, TABLEDEF, TABLESET and BASELINE (Sections 7.2, 7.5 and 8.5). A setup applies
   them with `declare` (testee_rec_ctx.c), which uses the same codecs; a vector that is decoded here leaves the context
   as it was (a class it compiles is dropped from the arena again). The rules across messages are the library's
   schema's, which this file reaches beside the public headers. */

#include "kpnp/registry.h"
#include "sm/kpnp_schema.h"
#include "testee_rec.h"

/* ---- names ---- */

/* A name made from the bytes of a parameter: false when it is longer than a name can be. */
static bool name_from(kpnp_span s, kpnp_name *n)
{
	if (s.n > KPNP_NAME_MAX) {
		return false;
	}
	memset(n, 0, sizeof *n);
	n->len = (uint8_t)s.n;
	if (s.n > 0u) {
		memcpy(n->text, s.p, s.n);
	}
	return true;
}

static bool name_of(const tv_req *r, const char *path, kpnp_name *n)
{
	kpnp_span s = {NULL, 0};

	return tv_get_bytes(r, path, &s) && name_from(s, n);
}

static bool name_ofi(const tv_req *r, unsigned i, kpnp_name *n)
{
	kpnp_span s = {NULL, 0};

	return tv_get_bytesf(r, &s, "fields/%u/name", i) && name_from(s, n);
}

/* ---- the rules across messages, judged by the library's schema ---- */

/* A body that the codec read and that breaks a rule across messages against the context (a number or name declared
   twice, a second kind 4 class, a repeated table, a second baseline: Sections 7.2, 7.5 and 8.5) is a protocol error.
   The verdict is the schema's (sm/kpnp_schema.h, the one a client keeps): the context is declared into a schema made
   for the request, and the body's declaration is added after it. The limits are the largest, so only the rules judge;
   the context's own bookkeeping (tv_rec_clash_*) is not consulted here. */

#define TV_SCHEMA_BYTES (1u << 22)

static uint64_t g_schema_mem[TV_SCHEMA_BYTES / sizeof(uint64_t)];
static kpnp_fielddef g_schema_fields[KPNP_CLASS_MAX_FIELDS];

/* The declaration of a compiled class, its fields in g_schema_fields. */
static kpnp_classdef def_of(const kpnp_class *cls)
{
	kpnp_classdef d;
	size_t i;

	TV_INIT(&d);
	(void)kpnp_class_info(cls, &d);
	for (i = 0; i < d.field_count; i++) {
		TV_INIT(&g_schema_fields[i]);
		(void)kpnp_class_field(cls, i, &g_schema_fields[i]);
	}
	d.fields = d.field_count != 0u ? g_schema_fields : NULL;
	return d;
}

static kpnp_result add_class(kpnp_schema *sc, const kpnp_class *cls)
{
	kpnp_classdef d = def_of(cls);
	kpnp_schema_class_in in;
	kpnp_schema_class_out out;

	in.d = &d;
	in.decl = 1u;
	in.bind = NULL;
	return kpnp_schema_class_add(sc, &in, &out);
}

/* A schema in arena a holding what the context declared: its tables, classes and baselines. NULL when one of them
   does not go in (the context is the testee's own, built with the same rules, so that is a testee error). */
static kpnp_schema *schema_of(const tv_req *r, const tv_rec_s *rec, kpnp_arena *a)
{
	kpnp_arena_config cfg;
	kpnp_schema_limits lim;
	kpnp_schema *sc = NULL;
	kpnp_result res;
	size_t i;

	memset(&cfg, 0, sizeof cfg);
	cfg.size = (uint32_t)sizeof cfg;
	cfg.first = kpnp_mspan_of(g_schema_mem, sizeof g_schema_mem);
	memset(a, 0, sizeof *a);
	a->size = (uint32_t)sizeof *a;
	lim.max_entities = tv_limit(r->ctx, "max_entities");
	lim.max_classes = KPNP_CLIENT_LIMIT_MAX;
	lim.max_tables = KPNP_CLIENT_LIMIT_MAX;
	lim.max_table_entries = KPNP_CLIENT_LIMIT_MAX;
	lim.max_table_bytes = KPNP_CLIENT_LIMIT_MAX;
	res = kpnp_arena_init(a, &cfg);
	res = res == KPNP_OK ? kpnp_schema_create(a, &lim, &sc) : res;
	for (i = 0; res == KPNP_OK && i < rec->ntables; i++) {
		res = kpnp_schema_table_add(sc, &rec->tables[i], 1u);
	}
	for (i = 0; res == KPNP_OK && i < rec->nclasses; i++) {
		res = add_class(sc, rec->classes[i].cls);
	}
	for (i = 0; res == KPNP_OK && i < rec->nbaselines; i++) {
		const tv_held_row *h = &rec->baselines[i];

		res = kpnp_schema_baseline_add(sc, kpnp_entity_of(h->entity), h->id, h->row, 1u);
	}
	return res == KPNP_OK ? sc : NULL;
}

/* The schema's verdict r on the body's declaration: KPNP_OK, a protocol error, or an error of the testee. */
static int across_messages(kpnp_result r, const char **outcome)
{
	if (r == KPNP_OK) {
		return TV_OK;
	}
	if (r == KPNP_E_PROTOCOL) {
		*outcome = "close 1";
		return TV_REJECT;
	}
	return tv_errf(outcome, "the schema refused the declaration with %d", (int)r);
}

/* ---- CLASSDEF ---- */

/* The bytes a varint of v takes (Section 6.1). */
static uint64_t varint_bytes(uint64_t v)
{
	uint64_t n = 1u;

	for (; v >= 0x80u; v >>= 7) {
		n++;
	}
	return n;
}

/* Section 9.1: the most a field of the class adds to a record, as a 64-bit sum: ten for a form 0, four for a form 1,
   a form 2 field of encoding 0 or 1 its greatest length and the varint of that length. A form 2 field of an
   encoding the reader does not know has no bound: false. */
static bool field_bound(const kpnp_fielddef *f, uint64_t *sum)
{
	if (f->form == 0u) {
		*sum += 10u;
	} else if (f->form == 1u) {
		*sum += 4u;
	} else if (kpnp_reg_encoding_find(f->form, f->enc) == NULL) {
		return false;
	} else {
		*sum += f->param + varint_bytes(f->param);
	}
	return true;
}

/* Sections 9.1 and 9.5: the three bytes of the class number, 37 of head and, for kind 3, ten of "cmd", then the
   fields. `max_record = none` where a field has no bound. The sum is made here in 64 bits, so that a 32-bit build
   prints what a 64-bit one prints. */
static void put_max_record(tv_out *o, const kpnp_class *cls, const kpnp_classdef *d)
{
	uint64_t sum = d->kind == KPNP_KIND_EVENT ? 50u : 40u;
	size_t i;

	for (i = 0; i < d->field_count; i++) {
		kpnp_fielddef f;

		TV_INIT(&f);
		(void)kpnp_class_field(cls, i, &f);
		if (!field_bound(&f, &sum)) {
			tv_put_none(o, "max_record");
			return;
		}
	}
	tv_put_uint(o, "max_record", sum);
}

static void put_class(tv_out *o, const kpnp_class *cls)
{
	kpnp_classdef d;
	size_t i;

	TV_INIT(&d);
	(void)kpnp_class_info(cls, &d);
	tv_put_uint(o, "class", d.id.v);
	tv_put_uint(o, "kind", d.kind);
	tv_put_str(o, "name", kpnp_name_span(&d.name));
	tv_put_uint(o, "rate", d.rate);
	for (i = 0; i < d.field_count; i++) {
		kpnp_fielddef f;

		TV_INIT(&f);
		(void)kpnp_class_field(cls, i, &f);
		tv_put_strf(o, kpnp_name_span(&f.name), "fields/%u/name", (unsigned)i);
		tv_put_uintf(o, f.form, "fields/%u/form", (unsigned)i);
		tv_put_uintf(o, f.enc, "fields/%u/enc", (unsigned)i);
		tv_put_uintf(o, f.param, "fields/%u/param", (unsigned)i);
		tv_put_uintf(o, f.flags, "fields/%u/flags", (unsigned)i);
	}
	if (d.kind == KPNP_KIND_EVENT || d.kind == KPNP_KIND_CLIENT_EVENT) {
		put_max_record(o, cls, &d);
	}
}

static int decode_classdef(const tv_req *r, tv_out *o, const char **outcome)
{
	tv_rec_s *rec = tv_rec_need(r->ctx);
	const kpnp_table_env *env = tv_class_env(r->ctx);
	kpnp_arena *a = tv_arena(r->ctx);
	kpnp_arena_mark mark;
	const kpnp_class *cls = NULL;
	kpnp_span in;
	kpnp_result res;
	int st = tv_need_bytes(r, &in, outcome);

	if (st != TV_OK) {
		return st;
	}
	if (env == NULL || rec == NULL) {
		return tv_errf(outcome, "out of memory");
	}
	mark = kpnp_arena_mark_now(a);
	res = kpnp_classdef_read(in, env, a, &cls);
	if (res != KPNP_OK) {
		st = tv_status(res, KPNP_AT_BODY, outcome);
	} else {
		kpnp_arena sa;
		kpnp_schema *sc = schema_of(r, rec, &sa);

		st = sc != NULL ? across_messages(add_class(sc, cls), outcome) : tv_errf(outcome, "the context's schema");
		if (st == TV_OK) {
			put_class(o, cls);
		}
	}
	(void)kpnp_arena_rewind(a, mark);
	return st;
}

/* The numbers of a class as the request gives them. */
static bool class_numbers(const tv_req *r, kpnp_classdef *d)
{
	uint64_t id;

	if (!tv_get_u(r, "class", &id) || id > UINT32_MAX || !tv_get_u(r, "kind", &d->kind) ||
	    !tv_get_u(r, "rate", &d->rate)) {
		return false;
	}
	d->id = kpnp_class_id_of((uint32_t)id);
	return true;
}

static bool field_of(const tv_req *r, unsigned i, kpnp_fielddef *f)
{
	TV_INIT(f);
	return name_ofi(r, i, &f->name) && tv_get_uf(r, &f->form, "fields/%u/form", i) &&
	       tv_get_uf(r, &f->enc, "fields/%u/enc", i) && tv_get_uf(r, &f->param, "fields/%u/param", i) &&
	       tv_get_uf(r, &f->flags, "fields/%u/flags", i);
}

static int encode_classdef(const tv_req *r, tv_out *o, const char **outcome)
{
	static kpnp_fielddef fields[KPNP_CLASS_MAX_FIELDS];
	kpnp_classdef d;
	size_t cap;
	uint8_t *buf = tv_scratch(&cap);
	size_t len = 0;
	unsigned n;

	TV_INIT(&d);
	if (!class_numbers(r, &d) || !name_of(r, "name", &d.name)) {
		return tv_errf(outcome, "a CLASSDEF is class, kind, name, rate and fields/<i>/name, form, enc, param, flags");
	}
	for (n = 0; n < KPNP_CLASS_MAX_FIELDS && tv_findf(r, "fields/%u/name", n) != NULL; n++) {
		if (!field_of(r, n, &fields[n])) {
			return tv_errf(outcome, "fields/%u is a name, a form, an enc, a param and flags", n);
		}
	}
	d.fields = fields;
	d.field_count = n;
	return tv_answer_bytes(kpnp_classdef_write(&d, kpnp_mspan_of(buf, cap), &len), buf, &len, o, outcome);
}

/* ---- TABLEDEF ---- */

static int decode_tabledef(const tv_req *r, tv_out *o, const char **outcome)
{
	tv_rec_s *rec = tv_rec_need(r->ctx);
	kpnp_span in;
	kpnp_tabledef t;
	kpnp_result res;
	int st = tv_need_bytes(r, &in, outcome);

	if (st != TV_OK) {
		return st;
	}
	if (rec == NULL) {
		return tv_errf(outcome, "out of memory");
	}
	TV_INIT(&t);
	res = kpnp_tabledef_read(in, tv_limit(r->ctx, "max_table_entries"), &t);
	if (res != KPNP_OK) {
		return tv_status(res, KPNP_AT_BODY, outcome);
	}
	{
		kpnp_arena sa;
		kpnp_schema *sc = schema_of(r, rec, &sa);

		st = sc != NULL ? across_messages(kpnp_schema_table_add(sc, &t, 2u), outcome) :
				  tv_errf(outcome, "the context's schema");
	}
	if (st != TV_OK) {
		return st;
	}
	tv_put_uint(o, "table", t.id.v);
	tv_put_str(o, "name", kpnp_name_span(&t.name));
	tv_put_uint(o, "entries", t.entries);
	tv_put_uint(o, "length", t.length);
	return TV_OK;
}

static int encode_tabledef(const tv_req *r, tv_out *o, const char **outcome)
{
	kpnp_tabledef t;
	uint64_t id;
	size_t cap;
	uint8_t *buf = tv_scratch(&cap);
	size_t len = 0;

	TV_INIT(&t);
	if (!tv_get_u(r, "table", &id) || id > UINT32_MAX || !name_of(r, "name", &t.name) ||
	    !tv_get_u(r, "entries", &t.entries) || !tv_get_u(r, "length", &t.length)) {
		return tv_errf(outcome, "a TABLEDEF is table, name, entries, length");
	}
	t.id = kpnp_table_id_of((uint32_t)id);
	return tv_answer_bytes(kpnp_tabledef_write(&t, kpnp_mspan_of(buf, cap), &len), buf, &len, o, outcome);
}

/* ---- TABLESET ---- */

static int decode_tableset(const tv_req *r, tv_out *o, const char **outcome)
{
	const kpnp_table_env *env = tv_class_env(r->ctx);
	kpnp_span in;
	kpnp_tableset m;
	kpnp_result res;
	int st = tv_need_bytes(r, &in, outcome);

	if (st != TV_OK) {
		return st;
	}
	if (env == NULL) {
		return tv_errf(outcome, "out of memory");
	}
	TV_INIT(&m);
	res = kpnp_tableset_read(in, env, &m);
	if (res != KPNP_OK) {
		return tv_status(res, KPNP_AT_BODY, outcome);
	}
	tv_put_uint(o, "table", m.table.v);
	tv_put_uint(o, "index", m.index);
	tv_put_str(o, "value", m.value);
	return TV_OK;
}

static int encode_tableset(const tv_req *r, tv_out *o, const char **outcome)
{
	kpnp_tableset m;
	uint64_t id;
	size_t cap;
	uint8_t *buf = tv_scratch(&cap);
	size_t len = 0;

	TV_INIT(&m);
	if (!tv_get_u(r, "table", &id) || id > UINT32_MAX || !tv_get_u(r, "index", &m.index) ||
	    !tv_get_bytes(r, "value", &m.value)) {
		return tv_errf(outcome, "a TABLESET is table, index, value");
	}
	m.table = kpnp_table_id_of((uint32_t)id);
	return tv_answer_bytes(kpnp_tableset_write(&m, kpnp_mspan_of(buf, cap), &len), buf, &len, o, outcome);
}

/* ---- BASELINE ---- */

/* The body is judged by kpnp_baseline_read; what a good one means (the head, the values against zero, what was sent)
   is described by the record handler, which reads it again as a record of the baseline shape. */
static int decode_baseline(const tv_req *r, tv_out *o, const char **outcome)
{
	tv_rec_s *rec = tv_rec_need(r->ctx);
	kpnp_span in;
	kpnp_record k;
	kpnp_wval row[KPNP_CLASS_MAX_FIELDS];
	kpnp_result res;
	tv_req as_record = *r;
	int st = tv_need_bytes(r, &in, outcome);

	if (st != TV_OK) {
		return st;
	}
	if (rec == NULL) {
		return tv_errf(outcome, "out of memory");
	}
	TV_INIT(&k);
	res = kpnp_baseline_read(in, &rec->ctx, &k, row);
	if (res != KPNP_OK) {
		return tv_status(res, KPNP_AT_BODY, outcome);
	}
	{
		kpnp_arena sa;
		kpnp_schema *sc = schema_of(r, rec, &sa);

		st = sc != NULL ? across_messages(kpnp_schema_baseline_add(sc, k.entity, k.class_id, row, 2u), outcome) :
				  tv_errf(outcome, "the context's schema");
	}
	if (st != TV_OK) {
		return st;
	}
	as_record.type = "baseline";
	return tv_route_find("record", "baseline")->decode(&as_record, o, outcome);
}

static int encode_baseline(const tv_req *r, tv_out *o, const char **outcome)
{
	tv_rec_s *rec = tv_rec_need(r->ctx);
	const tv_param *head = tv_find(r, "head");
	const kpnp_class *cls;
	kpnp_record k;
	kpnp_wval row[KPNP_CLASS_MAX_FIELDS];
	uint64_t entity;
	uint64_t id;
	size_t cap;
	uint8_t *buf = tv_scratch(&cap);
	size_t len = 0;
	int st;

	if (rec == NULL) {
		return tv_errf(outcome, "out of memory");
	}
	if (head == NULL || head->lit.form != TV_SET || !tv_get_u(r, "entity", &entity) || entity > UINT32_MAX ||
	    !tv_get_u(r, "class", &id)) {
		return tv_errf(outcome, "a BASELINE is entity, class, head and row/<field>");
	}
	cls = tv_rec_class(rec, id);
	if (cls == NULL) {
		return tv_errf(outcome, "the class of the baseline is not held");
	}
	TV_INIT(&k);
	k.head = head->lit.bits;
	k.entity = kpnp_entity_of((uint32_t)entity);
	k.class_id = kpnp_class_id_of((uint32_t)id);
	memset(row, 0, sizeof row);
	st = tv_row_apply(r, "row", cls, row, outcome);
	if (st != TV_OK) {
		return st;
	}
	return tv_answer_bytes(kpnp_baseline_write(&k, cls, row, kpnp_mspan_of(buf, cap), &len), buf, &len, o, outcome);
}

const tv_route tv_decl_class_routes[] = {
	{"body", "CLASSDEF", decode_classdef, encode_classdef},
	{"body", "TABLEDEF", decode_tabledef, encode_tabledef},
	{"body", "TABLESET", decode_tableset, encode_tableset},
	{"body", "BASELINE", decode_baseline, encode_baseline},
	{NULL, NULL, NULL, NULL},
};
