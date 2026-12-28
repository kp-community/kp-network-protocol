/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The fixture of the snapshot encoder's tests (kpnp_test_snapenc.h). */

#include "kpnp_test_snapenc.h"

#include <stdlib.h>
#include <string.h>

#include "codec/kpnp_rowpack.h"
#include "conn/kpnp_session_snap_rx.h"
#include "endpoint/kpnp_endpump.h"
#include "kpnp/codec/decl.h"
#include "kpnp_alloc_source.h"
#include "kpnp_test_alloc.h"
#include "kpnp_test_arena.h"

#define CLASS_ARENA 524288u
#define ENC_ARENA ((size_t)8 << 20)

/* A call of the fixture that must succeed: a failure is counted, for kts_close. */
#define MUST(t, call) \
	do { \
		if ((call) != KPNP_OK) { \
			(t)->faults++; \
		} \
	} while (0)

static kts g_t;
static uint8_t g_class_block[CLASS_ARENA];
static kpnp_arena g_class_arena;
static uint8_t *g_enc_block;
static kpnp_arena g_enc_arena;
static kpnp_test_alloc g_alloc;
static kpnp_alloc_source g_src;
static kpnp_arena g_store_arena;
static kpnp_fielddef g_fdef_owner[2];
static kpnp_classdef g_def_extra[2];
static kref_class g_ref_extra[2];

static const kpnp_class *class_of(void *user, kpnp_class_id id)
{
	const kts *t = (const kts *)user;

	return id.v < KTS_CLASSES ? t->cls[id.v] : NULL;
}

/* The baselines of kts_baseline: KPNP_START_BASELINE answers e's, of its own class whatever want is (as a server
   answers); every other start, and an entity without one, KPNP_EMPTY. */
static kpnp_result start_baseline(void *user, uint32_t start, kpnp_entity e, kpnp_class_id want, kpnp_class_id *cls,
                                  const kpnp_wval **row)
{
	const kts *t = (const kts *)user;
	const kts_base *b;

	(void)want;
	if (start != KPNP_START_BASELINE || e.v >= KC_MAX_EDICTS || t->baseline_ix[e.v] == 0u || cls == NULL ||
	    row == NULL) {
		return KPNP_EMPTY;
	}
	b = &t->baseline[t->baseline_ix[e.v] - 1u];
	*cls = b->cls;
	*row = b->row;
	return KPNP_OK;
}

/* A name into a kref text of KREF_NAME_MAX + 1 bytes. */
static void set_text(char *dst, const char *s)
{
	size_t n = strlen(s);

	memcpy(dst, s, n + 1u);
}

static kpnp_name name_of(const char *s)
{
	kpnp_name n;

	memset(&n, 0, sizeof n);
	n.len = (uint8_t)strlen(s);
	memcpy(n.text, s, n.len);
	return n;
}

/* The classic classes, compiled and bound. */
static bool classic_classes(kts *t)
{
	size_t k;

	for (k = 0u; k < KC_CLASSES; k++) {
		kpnp_bind_elem el[KC_MAX_FIELDS];
		kpnp_bind_src src;
		size_t count;
		const kc_field *f = kc_fields(k, &count);
		size_t i;

		if (kpnp_class_compile(&t->profile.def[k], &t->profile.env, &g_class_arena, &t->cls[k + 1u]) != KPNP_OK) {
			return false;
		}
		memset(el, 0, sizeof el);
		for (i = 0u; i < count; i++) {
			el[i].ctype = f[i].ctype;
			el[i].scale = f[i].scale;
			el[i].offset = f[i].offset;
			el[i].capacity = f[i].capacity;
			el[i].name = t->profile.fdef[k][i].name;
		}
		memset(&src, 0, sizeof src);
		src.elems = el;
		src.count = count;
		src.row_size = t->profile.cls[k].row_size;
		if (kpnp_bind_compile(t->cls[k + 1u], &src, &g_class_arena, &t->bind[k]) != KPNP_OK) {
			return false;
		}
	}
	return true;
}

/* The tests' own classes 5 and 6, for the library and the reference model. */
static bool extra_classes(kts *t)
{
	kref_class *r6 = &g_ref_extra[1];

	g_def_extra[0] = t->profile.def[KC_ENTITY];
	g_def_extra[0].id = kpnp_class_id_of(KTS_CLASS_ENTITY2);
	g_def_extra[0].name = name_of("test.entity2");
	g_ref_extra[0] = t->profile.ref[KC_ENTITY];
	g_ref_extra[0].number = KTS_CLASS_ENTITY2;
	set_text(g_ref_extra[0].name, "test.entity2");
	memset(g_fdef_owner, 0, sizeof g_fdef_owner);
	g_fdef_owner[0].size = (uint32_t)sizeof g_fdef_owner[0];
	g_fdef_owner[0].enc = 1u;
	g_fdef_owner[0].name = name_of("frame");
	g_fdef_owner[1].size = (uint32_t)sizeof g_fdef_owner[1];
	g_fdef_owner[1].enc = 5u;
	g_fdef_owner[1].name = name_of("test.owner");
	memset(&g_def_extra[1], 0, sizeof g_def_extra[1]);
	g_def_extra[1].size = (uint32_t)sizeof g_def_extra[1];
	g_def_extra[1].id = kpnp_class_id_of(KTS_CLASS_OWNER);
	g_def_extra[1].kind = KPNP_KIND_ENTITY;
	g_def_extra[1].fields = g_fdef_owner;
	g_def_extra[1].field_count = 2u;
	g_def_extra[1].name = name_of("test.owned");
	memset(r6, 0, sizeof *r6);
	r6->number = KTS_CLASS_OWNER;
	r6->field_count = 2u;
	r6->kind = KPNP_KIND_ENTITY;
	set_text(r6->name, "test.owned");
	set_text(r6->field[0].name, "frame");
	r6->field[0].enc = 1u;
	set_text(r6->field[1].name, "test.owner");
	r6->field[1].enc = 5u;
	return kpnp_class_compile(&g_def_extra[0], &t->profile.env, &g_class_arena, &t->cls[KTS_CLASS_ENTITY2]) == KPNP_OK &&
	       kpnp_class_compile(&g_def_extra[1], &t->profile.env, &g_class_arena, &t->cls[KTS_CLASS_OWNER]) == KPNP_OK;
}

static bool open_classes(kts *t, uint32_t opts)
{
	kpnp_arena_config cfg = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_class_block, sizeof g_class_block), NULL);

	kpnp_test_arena_start(&g_class_arena);
	if (kpnp_arena_init(&g_class_arena, &cfg) != KPNP_OK) {
		return false;
	}
	kc_profile_init_opts(&t->profile, opts);
	return classic_classes(t) && extra_classes(t);
}

static bool open_model(kts *t, uint64_t max_entities)
{
	t->model = kref_model_create(max_entities, KC_MAX_FIELDS);
	return t->model != NULL && kc_ref_level(&t->profile, t->model, KTS_SERIAL) == KREF_OK &&
	       kref_class_add(t->model, &g_ref_extra[0]) == KREF_OK && kref_class_add(t->model, &g_ref_extra[1]) == KREF_OK;
}

static bool open_store(kts *t, const kts_config *c, size_t work, uint32_t opts)
{
	kpnp_arena_config ac;
	kpnp_tickstore_config sc;

	kpnp_test_alloc_init(&g_alloc, 0u, 0u);
	kpnp_alloc_source_init(&g_src, &g_alloc.port);
	ac = kpnp_test_arena_config(c->budget, 0u, kpnp_mspan_of(NULL, 0u), &g_src.source);
	kpnp_test_arena_start(&g_store_arena);
	if (kpnp_arena_init(&g_store_arena, &ac) != KPNP_OK) {
		return false;
	}
	memset(&sc, 0, sizeof sc);
	sc.budget = c->budget;
	sc.clients = c->clients;
	sc.entities = c->entities;
	sc.client_block = work != 0u ? kpnp_snapenc_ages_bytes(c->entities) : 0u;
	sc.presence = (opts & KC_OPT_FRESH_OLD_ORIGIN) != 0u; /* a level whose classes have a fresh field keeps presence */
	return kpnp_tickstore_create(&g_store_arena, &sc, &t->ts) == KPNP_OK;
}

static bool open_encoder(kts *t, const kts_config *c, size_t work)
{
	kpnp_snapenc_config ec;
	kpnp_arena_config ac;

	memset(&ec, 0, sizeof ec);
	ec.slots = c->slots;
	ec.pool_bytes = c->pool_bytes;
	ec.entities = work;
	g_enc_block = (uint8_t *)malloc(ENC_ARENA);
	if (g_enc_block == NULL) {
		return false;
	}
	ac = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_enc_block, ENC_ARENA), NULL);
	kpnp_test_arena_start(&g_enc_arena);
	return kpnp_arena_init(&g_enc_arena, &ac) == KPNP_OK && kpnp_snapenc_create(&g_enc_arena, &ec, &t->enc) == KPNP_OK;
}

bool kts_open(kts **out, const kts_config *cfg)
{
	return kts_open_work(out, cfg, 0u);
}

bool kts_open_work(kts **out, const kts_config *cfg, size_t entities_work)
{
	return kts_open_opts(out, cfg, entities_work, 0u);
}

bool kts_open_opts(kts **out, const kts_config *cfg, size_t entities_work, uint32_t opts)
{
	kts *t = &g_t;
	size_t c;
	bool ok;

	memset(t, 0, sizeof *t);
	t->ctx.size = (uint32_t)sizeof t->ctx;
	t->ctx.max_entities = cfg->max_entities;
	t->ctx.user = t;
	t->ctx.class_of = class_of;
	t->ctx.start_of = start_baseline;
	ok = open_classes(t, opts) && open_model(t, cfg->max_entities) && open_store(t, cfg, entities_work, opts) &&
	     open_encoder(t, cfg, entities_work);
	for (c = 0u; ok && c < cfg->clients; c++) {
		ok = kpnp_tickstore_client_reset(t->ts, c, KPNP_TICKSTORE_HISTORY_MAX) == KPNP_OK;
	}
	*out = t;
	return ok;
}

bool kts_close(void)
{
	bool clean;

	kref_model_destroy(g_t.model);
	g_t.model = NULL;
	kpnp_arena_release(&g_store_arena);
	clean = g_alloc.live_blocks == 0u && g_alloc.misuse == 0u && g_t.faults == 0u;
	(void)kpnp_test_alloc_drain(&g_alloc);
	kpnp_arena_release(&g_enc_arena);
	kpnp_arena_release(&g_class_arena);
	free(g_enc_block);
	g_enc_block = NULL;
	return clean;
}

kpnp_snapenc_in kts_in(kts *t, size_t client, uint64_t number, uint64_t acked)
{
	kpnp_snapenc_in in;

	memset(&in, 0, sizeof in);
	in.client = client;
	in.level = kpnp_level_serial_of(KTS_SERIAL);
	in.number = kpnp_snap_num_of(number);
	in.acked = kpnp_snap_num_of(acked);
	in.history = KPNP_TICKSTORE_HISTORY_MAX;
	in.max_parts = KPNP_MAX_PARTS_MAX;
	in.player.cls = t->cls[KC_PLAYER + 1u];
	in.player.row = t->player;
	in.vis = kpnp_span_of(NULL, 0u);
	in.ctx = &t->ctx;
	in.send.credit = UINT64_C(1) << 30;
	in.send.room = UINT64_C(1) << 30;
	in.send.direct_max = 1200u;
	in.send.header = 14u;
	in.send.entry = 32u;
	in.out = kpnp_mspan_of(t->out, sizeof t->out);
	in.baseline_decl = t->baseline_decl;
	in.baseline_count = KC_MAX_EDICTS;
	in.decl_acked = t->decl_acked;
	return in;
}

void kts_world_tick(kts *t, const kc_world *w)
{
	kpnp_rows rows;
	size_t e;

	kc_world_rows(w, &rows);
	MUST(t, kpnp_tickstore_tick_begin(t->ts, kpnp_tick_of(w->tick + 1u)));
	for (e = 1u; e < rows.count; e++) {
		const uint8_t *row = (const uint8_t *)rows.base + e * rows.stride;

		if (rows.class_of[e].v == 0u) {
			continue;
		}
		memset(t->row, 0, sizeof t->row);
		MUST(t, kpnp_bind_from_row(t->bind[KC_ENTITY], row, t->row));
		MUST(t, kpnp_tickstore_tick_row(t->ts, kpnp_entity_of((uint32_t)e), t->cls[KC_ENTITY + 1u], t->row));
	}
	MUST(t, kpnp_tickstore_tick_end(t->ts, true));
}

void kts_world_view(kts *t, const kc_world *w, uint32_t i, kpnp_snapenc_in *in)
{
	kpnp_view v;

	kc_world_view(w, i, &v);
	memset(t->player, 0, sizeof t->player);
	MUST(t, kpnp_bind_from_row(t->bind[KC_PLAYER], v.player_row, t->player));
	in->visible = v.visible;
	in->visible_count = v.visible_count;
	in->vis = v.vis;
	in->input = v.input_applied;
}

static void tick_rows(kts *t, uint64_t tick, const kpnp_class *cls, size_t count, uint64_t salt, uint32_t ev_e,
                      uint64_t ev)
{
	size_t ev_ix = kpnp_rowpack_kept_out(cls);
	size_t e;

	MUST(t, kpnp_tickstore_tick_begin(t->ts, kpnp_tick_of(tick)));
	for (e = 1u; e <= count; e++) {
		t->row[0].v = salt + e;
		if (ev_ix != KPNP_ROWPACK_NONE) {
			t->row[ev_ix].v = e == ev_e ? ev : 0u;
		}
		MUST(t, kpnp_tickstore_tick_row(t->ts, kpnp_entity_of((uint32_t)e), cls, t->row));
	}
	MUST(t, kpnp_tickstore_tick_end(t->ts, true));
}

void kts_tick(kts *t, uint64_t tick, const kpnp_class *cls, size_t count, uint64_t salt)
{
	tick_rows(t, tick, cls, count, salt, 0u, 0u);
}

void kts_tick_ev(kts *t, uint64_t tick, size_t count, uint64_t salt, uint32_t ev_e, uint64_t ev)
{
	tick_rows(t, tick, t->cls[KC_ENTITY + 1u], count, salt, ev_e, ev);
}

/* The values of row into b->row: "event" 0 (a packed row keeps it out), BYTES values copied into the pool. */
static bool baseline_copy(kts *t, kts_base *b, const kpnp_class *c, const kpnp_wval *row)
{
	size_t ev = kpnp_rowpack_kept_out(c);
	size_t i;

	for (i = 0u; i < c->field_count && i < KC_MAX_FIELDS; i++) {
		size_t n = row[i].bytes.n;

		b->row[i] = row[i];
		if (c->fields[i].form != 2u || n == 0u) {
			continue;
		}
		if (n > sizeof t->pool - t->pool_used || row[i].bytes.p == NULL) {
			return false;
		}
		memcpy(t->pool + t->pool_used, row[i].bytes.p, n); /* NOLINT: n is checked against the pool's room above */
		b->row[i].bytes = kpnp_span_of(t->pool + t->pool_used, n);
		t->pool_used += n;
	}
	if (ev != KPNP_ROWPACK_NONE) {
		b->row[ev].v = 0u;
	}
	return true;
}

/* b's BASELINE body into the pool, given to the reference model. */
static bool baseline_body(kts *t, kts_base *b, kpnp_entity e, const kpnp_class *c)
{
	kpnp_mspan room = kpnp_mspan_of(t->pool + t->pool_used, sizeof t->pool - t->pool_used);
	kpnp_record rec;
	kref_bytes body;

	memset(&rec, 0, sizeof rec);
	rec.size = (uint32_t)sizeof rec;
	rec.shape = KPNP_SHAPE_BASELINE;
	rec.start = KPNP_START_ZERO;
	rec.entity = e;
	if (kpnp_record_diff(&rec, c, NULL, b->row, &rec.head) != KPNP_OK ||
	    kpnp_baseline_write(&rec, c, b->row, room, &b->body_len) != KPNP_OK) {
		return false;
	}
	b->body_at = t->pool_used;
	body.p = t->pool + b->body_at;
	body.n = b->body_len;
	if (kref_baseline(t->model, body) != KREF_OK) {
		return false;
	}
	t->pool_used += b->body_len;
	return true;
}

bool kts_baseline(kts *t, kpnp_entity e, kpnp_class_id cls, const kpnp_wval *row, uint32_t decl)
{
	const kpnp_class *c = cls.v < KTS_CLASSES ? t->cls[cls.v] : NULL;
	size_t used = t->pool_used;
	kts_base *b;

	if (e.v == 0u || e.v >= KC_MAX_EDICTS || t->baseline_ix[e.v] != 0u || t->baselines >= KTS_BASELINES ||
	    c == NULL || c->kind != KPNP_KIND_ENTITY || row == NULL) {
		return false;
	}
	b = &t->baseline[t->baselines];
	memset(b, 0, sizeof *b);
	b->cls = cls;
	if (!baseline_copy(t, b, c, row) || !baseline_body(t, b, e, c)) {
		t->pool_used = used;
		return false;
	}
	t->baselines++;
	t->baseline_ix[e.v] = (uint16_t)t->baselines;
	t->baseline_decl[e.v] = decl;
	return true;
}

kref_result kts_apply(kts *t, const kpnp_snapenc_out *o, const kref_map *base, kref_map *into)
{
	kref_bytes parts[KREF_MAX_PARTS];
	size_t at = 0u;
	size_t i;

	if (o->parts > KREF_MAX_PARTS) {
		return KREF_ROOM;
	}
	for (i = 0u; i < o->parts; i++) {
		parts[i].p = t->out + at;
		parts[i].n = o->part_end[i] - at;
		at = o->part_end[i];
	}
	return kref_snap_apply(t->model, base, parts, o->parts, into);
}

/* 8.2: whether field f of the reference model's class c is fresh. */
static bool ref_fresh(const kref_class *c, size_t f)
{
	const kref_field *x = &c->field[f];

	if (c->kind != KPNP_KIND_ENTITY && c->kind != KPNP_KIND_PLAYER) {
		return false;
	}
	return (x->flags & KPNP_FIELD_FRESH) != 0u && !(c->kind == KPNP_KIND_ENTITY && strcmp(x->name, "event") == 0);
}

/* want's field f of entity e takes base's value: its bytes copied into want's pool for form 2. */
static bool fresh_from(const kref_class *c, size_t f, const kref_map *base, kref_map *want, uint32_t e)
{
	const kref_val *from = &base->val[(size_t)e * base->max_fields + f];
	kref_val *to = &want->val[(size_t)e * want->max_fields + f];

	*to = *from;
	if (c->field[f].form != 2u) {
		return true;
	}
	if (from->len > want->pool_cap - want->pool_used) {
		return false;
	}
	if (from->len != 0u) {
		/* NOLINTNEXTLINE: want's pool has from->len bytes free, checked above */
		memcpy(want->pool + want->pool_used, base->pool + from->off, from->len);
	}
	to->off = (uint32_t)want->pool_used; /* a map's pool is below 4 GiB: its offsets are uint32_t */
	want->pool_used += from->len;
	return true;
}

bool kts_fresh_want(const kts *t, const kref_map *base, kref_map *want)
{
	uint32_t e;
	bool ok = true;

	for (e = 0u; base != NULL && e < want->max_entities && e < base->max_entities; e++) {
		const kref_class *c = want->held[e] ? kref_class_of(t->model, want->cls[e]) : NULL;
		size_t f;

		if (c == NULL || !base->held[e] || base->cls[e] != want->cls[e]) {
			continue;
		}
		for (f = 0u; f < c->field_count && f < want->max_fields && f < base->max_fields; f++) {
			ok = ok && (!ref_fresh(c, f) || fresh_from(c, f, base, want, e));
		}
	}
	return ok;
}

/* ---- the second codec's dump ---- */

static void put_hex(FILE *f, const uint8_t *p, size_t n)
{
	size_t i;

	if (n == 0u) {
		fputc('-', f);
	}
	for (i = 0u; i < n; i++) {
		fprintf(f, "%02x", (unsigned)p[i]);
	}
}

#ifdef KPNP_SNAPENC_DUMP_DIR
static void put_decl(FILE *f, const char *what, const uint8_t *body, size_t n)
{
	fprintf(f, "%s ", what);
	put_hex(f, body, n);
	fputc('\n', f);
}
#endif

#ifdef KPNP_SNAPENC_DUMP_DIR
/* The CLASSDEF bodies, then the BASELINE bodies kept (kts_baseline). */
static void put_decls(kts *t, FILE *f, uint8_t *body, size_t room)
{
	size_t len = 0u;
	size_t i;

	for (i = 0u; i < KC_CLASSES + 2u; i++) {
		const kpnp_classdef *d = i < KC_CLASSES ? &t->profile.def[i] : &g_def_extra[i - KC_CLASSES];

		if (kpnp_classdef_write(d, kpnp_mspan_of(body, room), &len) == KPNP_OK) {
			put_decl(f, "classdef", body, len);
		}
	}
	for (i = 0u; i < t->baselines; i++) {
		put_decl(f, "baseline", t->pool + t->baseline[i].body_at, t->baseline[i].body_len);
	}
}
#endif

FILE *kts_dump_open(kts *t, const char *name)
{
#ifdef KPNP_SNAPENC_DUMP_DIR
	char path[512];
	uint8_t body[4096];
	size_t len = 0u;
	size_t i;
	FILE *f;

	(void)snprintf(path, sizeof path, "%s/snapenc-%s.txt", KPNP_SNAPENC_DUMP_DIR, name);
	f = fopen(path, "w");
	if (f == NULL) {
		return NULL;
	}
	fprintf(f, "level %u\nlimits %llu %u\n", (unsigned)KTS_SERIAL, (unsigned long long)t->ctx.max_entities,
	        (unsigned)KPNP_MAX_PARTS_MAX);
	for (i = 0u; i < KC_TABLES; i++) {
		if (kpnp_tabledef_write(&t->profile.tdef[i], kpnp_mspan_of(body, sizeof body), &len) == KPNP_OK) {
			put_decl(f, "tabledef", body, len);
		}
	}
	put_decls(t, f, body, sizeof body);
	return f;
#else
	(void)t;
	(void)name;
	return NULL;
#endif
}

/* One entity of the map: "expect <number> <entity> <class>" and each field's value. */
static void put_entity(kts *t, FILE *f, const kref_map *m, uint32_t e)
{
	const kref_class *c = kref_class_of(t->model, m->cls[e]);
	uint32_t i;

	if (c == NULL) {
		return;
	}
	fprintf(f, "expect %llu %u %u", (unsigned long long)m->number, (unsigned)e, (unsigned)m->cls[e]);
	for (i = 0u; i < c->field_count; i++) {
		const kref_val *v = kref_map_get(m, e, i);

		fputc(' ', f);
		if (v == NULL) {
			fputc('?', f);
		} else if (c->field[i].form == 2u) {
			kref_bytes b = kref_map_bytes(m, v);

			put_hex(f, b.p, b.n);
		} else {
			fprintf(f, "%llu", (unsigned long long)v->v);
		}
	}
	fputc('\n', f);
}

void kts_dump_snap(kts *t, FILE *f, const kpnp_snapenc_in *in, const kpnp_snapenc_out *o, const kref_map *m)
{
	size_t at = 0u;
	size_t i;
	uint32_t e;

	if (f == NULL) {
		return;
	}
	fprintf(f, "snap %llu %llu", (unsigned long long)in->number.v, (unsigned long long)o->base.v);
	for (i = 0u; i < o->parts; i++) {
		fputc(' ', f);
		put_hex(f, t->out + at, o->part_end[i] - at);
		at = o->part_end[i];
	}
	fputc('\n', f);
	for (e = 0u; e < m->max_entities; e++) {
		if (m->held[e]) {
			put_entity(t, f, m, e);
		}
	}
}

/* ---- a client's decoder ---- */

#define SCHEMA_BLOCK 524288u /* room to compile the classic classes in, to measure them */

kpnp_limits kts_client_limits(uint32_t max_entities, uint32_t history, uint32_t max_parts)
{
	kpnp_limits l;

	memset(&l, 0, sizeof l);
	l.size = (uint32_t)sizeof l;
	l.mtu = 1200u;
	l.rate = kpnp_rate_of(1000000u);
	l.window = 65536u;
	l.max_message = 65536u;
	l.max_table_bytes = 65536u;
	l.max_manifest = 4096u;
	l.max_entities = max_entities;
	l.max_classes = 256u;
	l.max_tables = 64u;
	l.max_table_entries = 65536u;
	l.history = history;
	l.max_parts = max_parts;
	return l;
}

/* The bytes the classic classes take compiled, measured in an arena of their own; 0 when they cannot be. */
static size_t classic_schema_bytes(kts *t)
{
	uint8_t *block = malloc(SCHEMA_BLOCK);
	kpnp_arena_config cfg;
	kpnp_arena a;
	size_t used = 0u;
	size_t k;
	bool ok;

	if (block == NULL) {
		return 0u;
	}
	cfg = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(block, SCHEMA_BLOCK), NULL);
	kpnp_test_arena_start(&a);
	ok = kpnp_arena_init(&a, &cfg) == KPNP_OK;
	for (k = 0u; ok && k < KC_CLASSES; k++) {
		const kpnp_class *c = NULL;

		ok = kpnp_class_compile(&t->profile.def[k], &t->profile.env, &a, &c) == KPNP_OK;
	}
	if (ok) {
		used = kpnp_arena_used(&a);
		kpnp_arena_release(&a);
	}
	free(block);
	return used;
}

bool kts_decoder_open(kts *t, const kpnp_limits *l, const kpnp_chunk_source *source, kts_decoder *k)
{
	kpnp_arena_config ac;
	kpnp_snapdec_config dc;
	size_t held;

	k->d = NULL;
	k->arena_on = false;
	k->level = kpnp_endpump_level_budget(l, l->max_classes, kpnp_endpump_arena_room(l, KPNP_ROOM_CLIENT), 0u);
	k->schema = classic_schema_bytes(t);
	if (k->schema == 0u) {
		return false;
	}
	held = k->schema + (size_t)(l->max_table_bytes + l->max_manifest) + kpnp_snapdec_fixed_need(l->history);
	k->budget = kpnp_session_snap_rx_budget(k->level, held);
	ac = kpnp_test_arena_config(k->level, 0u, kpnp_mspan_of(NULL, 0u), source);
	kpnp_test_arena_start(k->arena);
	if (kpnp_arena_init(k->arena, &ac) != KPNP_OK) {
		return false;
	}
	k->arena_on = true;
	memset(&dc, 0, sizeof dc);
	dc.level = kpnp_level_serial_of(KTS_SERIAL);
	dc.max_entities = l->max_entities;
	dc.history = l->history;
	dc.max_parts = l->max_parts;
	dc.budget = k->budget;
	return kpnp_snapdec_create(k->arena, &dc, &k->d) == KPNP_OK && k->d != NULL;
}

void kts_decoder_close(kts_decoder *k)
{
	if (k->arena_on) {
		kpnp_arena_release(k->arena);
		k->arena_on = false;
	}
	k->d = NULL;
}
