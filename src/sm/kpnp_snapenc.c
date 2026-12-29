/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The snapshot encoder (kpnp_snapenc.h): the base, the walk over visible and the base in rising entity order, the
   records of the tick remembered for every client (kpnp_snapenc_memo.c keeps them), and the faults. Parts are
   kpnp_snapenc_parts.c's. */

#include "sm/kpnp_snapenc.h"

#include <string.h>

#include "base/kpnp_arith.h"
#include "base/kpnp_bytes.h"
#include "codec/kpnp_layout.h"
#include "codec/kpnp_record.h"
#include "codec/kpnp_rowpack.h"
#include "sm/kpnp_snapenc_impl.h"
#include "sm/kpnp_snapenc_memo.h"

#define SIZE_CAP ((size_t)1 << 31)
#define ALIGN 8u

/* A removal's record after "step": a head of bit 0 alone (8.2, 6.1). */
static const uint8_t REMOVAL[1] = {0x01u};

/* An encoder's memory after the memo: with entities above 0 the work array (entities x KPNP_SNAPENC_WORK_ENTRY) and
   the staging buffer (KPNP_SNAPENC_STAGE_BYTES) of hold-back with a base; NULL when not taken. */
typedef struct se_mem {
	kpnp_snapenc_note *work;
	uint8_t *stage;
} se_mem;

struct kpnp_snapenc {
	size_t entities; /* the configuration's */
	kpnp_snapenc_memo memo;
	se_mem mem;
	kpnp_level_serial level;
	kpnp_tick tick;
	const kpnp_class *ev_cls; /* the class whose "event" index ev_ix is */
	size_t ev_ix;
	kpnp_wval row_new[KPNP_CLASS_MAX_FIELDS];
	kpnp_wval row_base[KPNP_CLASS_MAX_FIELDS];
	uint8_t scratch[KPNP_SNAPENC_RECORD_MAX];
	kpnp_snapenc_stats st;
};

/* One record as the walk sees it: its bytes after "step" (valid until the next record), the greatest entity field
   value it sends, none when there is nothing to send, and whether it starts from a baseline. */
typedef struct se_rec {
	kpnp_span bytes;
	uint64_t ent_max;
	bool none;
	bool baseline;
} se_rec;

/* An entity of the walk with what the walk has read of it: the base's row b and the newest tick's row n, as
   references and, when the newest tick shows the entity, as kept (rn; its class is the one the entity is judged by). */
typedef struct se_ent {
	kpnp_entity e;
	kpnp_tickstore_ref b;
	kpnp_tickstore_ref n;
	kpnp_tickstore_row rn;
} se_ent;

/* The counts a snapshot changes as it places records: into out when the snapshot ends, and into the statistics
   when it is kept. */
typedef struct se_tally {
	size_t records;
	size_t held;
	size_t events;
	uint64_t bytes_copied;
	uint64_t from_baseline;
	uint64_t events_lost;
	uint64_t direct; /* records written straight into parts by the direct path */
} se_tally;

/* What placing records changes: the parts and the tally, saved and restored whole by the direct path. */
typedef struct se_put {
	kpnp_snapenc_parts parts;
	se_tally tally;
} se_put;

/* The state of one kpnp_snapenc_make. */
typedef struct se_walk {
	kpnp_snapenc *enc;
	kpnp_tickstore *ts;
	const kpnp_snapenc_in *in;
	kpnp_snapenc_out *out;
	se_put put;
	kpnp_tickstore_snap base; /* valid until kpnp_tickstore_snap_end */
	bool has_base;
	kpnp_tickstore_absence absence; /* kpnp_tickstore_absent_after for the client and the base; read only with a base */
	kpnp_tick newest;
	size_t count;               /* the entries the snapshot may add (scan_visible) */
	kpnp_snapenc_note *notes;   /* hold-back with a base: the work array; NULL: the rule with no base */
	size_t noted;
	uint16_t *ages;             /* the client's states (runs and waits), in its block */
	bool unranked;              /* with a base, made by the rule with no base */
	uint64_t staged;
	bool direct;                /* the direct path is on: each candidate noted is placed at once */
	uint64_t budget;            /* the parts' budget for the records of a snapshot with a base */
	kpnp_snapenc_load taken;    /* the direct path's in-part bounds so far */
	kpnp_snapenc_load owed;     /* the removals of the candidates not to be held (no_hold): the ranked pass holds */
	                            /* them in the budget, so that each fits when its record does not */
	se_put mark;                /* put after part 0, before the walk: what direct_undo restores */
} se_walk;

static size_t round_up(size_t n)
{
	return (n + (ALIGN - 1u)) & ~(size_t)(ALIGN - 1u);
}

size_t kpnp_snapenc_ages_bytes(size_t entities)
{
	size_t n = kpnp_size_mul(entities, sizeof(uint16_t));

	return n != SIZE_MAX ? n : 0u; /* 0 for 0 entities too */
}

/* The work array and the staging buffer of entities entity numbers (at most KPNP_TICKSTORE_ENTITIES_MAX); 0 for
   none. */
static size_t work_bytes(size_t entities)
{
	if (entities == 0u) {
		return 0u;
	}
	return kpnp_size_add(kpnp_size_mul(entities, KPNP_SNAPENC_WORK_ENTRY), KPNP_SNAPENC_STAGE_BYTES);
}

size_t kpnp_snapenc_bytes(const kpnp_snapenc_config *cfg)
{
	size_t n;

	if (cfg == NULL || cfg->slots < KPNP_SNAPENC_SLOTS_MIN || cfg->slots > SIZE_CAP ||
	    (cfg->slots & (cfg->slots - 1u)) != 0u || cfg->pool_bytes > SIZE_CAP ||
	    cfg->entities > KPNP_TICKSTORE_ENTITIES_MAX) {
		return 0u;
	}
	n = kpnp_size_add(round_up(sizeof(kpnp_snapenc)), kpnp_snapenc_memo_slots_bytes(cfg->slots));
	n = kpnp_size_add(kpnp_size_add(n, round_up(cfg->pool_bytes)), work_bytes(cfg->entities));
	return n != SIZE_MAX ? n : 0u;
}

/* The memory after the memo into *m (se_mem): the work array and the staging buffer, each when cfg asks for it.
   KPNP_E_NOMEM when a holds them not. */
static kpnp_result after_memo_alloc(kpnp_arena *a, const kpnp_snapenc_config *cfg, se_mem *m)
{
	void *work = NULL;
	void *stage = NULL;

	if (cfg->entities != 0u &&
	    (kpnp_arena_alloc_array(a, cfg->entities, KPNP_SNAPENC_WORK_ENTRY, ALIGN, &work) != KPNP_OK ||
	     kpnp_arena_alloc(a, KPNP_SNAPENC_STAGE_BYTES, ALIGN, &stage) != KPNP_OK)) {
		return KPNP_E_NOMEM;
	}
	m->work = (kpnp_snapenc_note *)work;
	m->stage = (uint8_t *)stage;
	return KPNP_OK;
}

kpnp_result kpnp_snapenc_create(kpnp_arena *a, const kpnp_snapenc_config *cfg, kpnp_snapenc **out)
{
	kpnp_arena_mark m;
	void *mem = NULL;
	kpnp_snapenc_memo memo;
	se_mem after = {NULL, NULL};
	kpnp_snapenc *enc;

	if (a == NULL || out == NULL || kpnp_snapenc_bytes(cfg) == 0u) {
		return KPNP_E_INVALID;
	}
	m = kpnp_arena_mark_now(a);
	if (kpnp_arena_alloc(a, sizeof *enc, ALIGN, &mem) != KPNP_OK ||
	    kpnp_snapenc_memo_alloc(&memo, a, cfg->slots, cfg->pool_bytes) != KPNP_OK ||
	    after_memo_alloc(a, cfg, &after) != KPNP_OK) {
		(void)kpnp_arena_rewind(a, m);
		return KPNP_E_NOMEM;
	}
	enc = (kpnp_snapenc *)mem;
	enc->memo = memo;
	enc->mem = after;
	enc->entities = cfg->entities;
	enc->ev_ix = KPNP_ROWPACK_NONE;
	*out = enc;
	return KPNP_OK;
}

void kpnp_snapenc_level(kpnp_snapenc *enc)
{
	if (enc != NULL) {
		kpnp_snapenc_memo_forget(&enc->memo);
		enc->memo.have_tick = false;
		enc->ev_cls = NULL; /* a class of the new level may lie where one of the old did */
		enc->ev_ix = KPNP_ROWPACK_NONE;
	}
}

void kpnp_snapenc_stats_get(const kpnp_snapenc *enc, kpnp_snapenc_stats *out)
{
	if (enc != NULL && out != NULL) {
		*out = enc->st;
	}
}

size_t kpnp_snapenc_entities(const kpnp_snapenc *enc)
{
	return enc != NULL ? enc->entities : 0u;
}

/* ---- the records of the tick ---- */

/* The index of "event" in class c (16), worked out once a class. */
static size_t event_index(kpnp_snapenc *enc, const kpnp_class *c)
{
	if (enc->ev_cls != c) {
		enc->ev_cls = c;
		enc->ev_ix = kpnp_rowpack_kept_out(c);
	}
	return enc->ev_ix;
}

/* Whether the head sends field i, an integer of encoding 5 (an entity number). */
static bool sends_entity(const kpnp_lfield *f, const kpnp_bits *head, size_t i)
{
	return kpnp_lfield_is_entity(f) && kpnp_bits_test(head, KPNP_REC_BIT_FIRST_FIELD + i);
}

/* The greatest value of an entity field (7.3, encoding 5) the head sends; 0 when it sends none. */
static uint64_t entity_field_max(const kpnp_class *c, const kpnp_bits *head, const kpnp_wval *row)
{
	uint64_t most = 0u;
	size_t i;

	for (i = 0u; i < c->field_count; i++) {
		const kpnp_lfield *f = &c->fields[i];

		if (sends_entity(f, head, i) && row[i].v > most) {
			most = row[i].v;
		}
	}
	return most;
}

static void fault(se_walk *w, uint32_t what, kpnp_entity e, kpnp_class_id cls)
{
	w->out->fault.what = what;
	w->out->fault.entity = e;
	w->out->fault.cls = cls;
}

/* Writes the record into the scratch: its bytes from *at. A record larger than the scratch is a fault. */
static kpnp_result write_scratch(se_walk *w, const kpnp_record *rec, const kpnp_class *cls, const kpnp_wval *start,
                                 const kpnp_wval *row, size_t *len)
{
	kpnp_writer t;
	kpnp_result r;

	kpnp_writer_init(&t, kpnp_mspan_of(w->enc->scratch, sizeof w->enc->scratch));
	kpnp_rec_write(&t, rec, cls, start, row);
	r = kpnp_writer_finish(&t, len);
	if (r == KPNP_E_BUFFER) {
		fault(w, KPNP_SNAPENC_FAULT_RECORD, rec->entity, cls->id);
		w->out->fault.bytes = (size_t)KPNP_SNAPENC_RECORD_MAX + 1u;
		w->out->fault.limit = w->in->send.direct_max;
		return KPNP_E_LIMIT;
	}
	return r;
}

/* The row a record that does not start from the base starts from: zero (NULL) or the entity's baseline, fetched
   through start_of (counted in baseline_rows). KPNP_EMPTY when the entity has no baseline of class cls: no
   baseline, one of another class, or any other answer of start_of. */
static kpnp_result fresh_row(se_walk *w, const kpnp_snapenc_memo_key *k, const kpnp_class *cls, const kpnp_wval **start)
{
	const kpnp_rec_ctx *ctx = w->in->ctx;
	kpnp_class_id got = {0u};

	*start = NULL;
	if (k->start != KPNP_START_BASELINE) {
		return KPNP_OK;
	}
	if (ctx->start_of == NULL) {
		return KPNP_EMPTY;
	}
	w->enc->st.baseline_rows++;
	if (ctx->start_of(ctx->user, KPNP_START_BASELINE, kpnp_entity_of(k->e), cls->id, &got, start) != KPNP_OK ||
	    *start == NULL || got.v != cls->id.v) {
		*start = NULL;
		return KPNP_EMPTY;
	}
	return KPNP_OK;
}

/* The start of the record and its head before the fields: from the base's row b, or fresh (head bit 1). */
static kpnp_result record_start(se_walk *w, const kpnp_snapenc_memo_key *k, const kpnp_class *cls, kpnp_record *rec,
                                const kpnp_wval **start)
{
	kpnp_tickstore_ref b = {k->b};
	kpnp_tickstore_row rb;

	if (k->start != KPNP_START_BASE) {
		kpnp_bits_set(&rec->head, KPNP_REC_BIT_REF);
		rec->ref = (uint64_t)cls->id.v * 2u + (k->start == KPNP_START_BASELINE ? 1u : 0u);
		return fresh_row(w, k, cls, start);
	}
	if (kpnp_tickstore_row_get(w->ts, b, &rb) != KPNP_OK ||
	    kpnp_rowpack_unpack(cls, rb.packed, w->enc->row_base) != KPNP_OK) {
		return KPNP_E_INVALID;
	}
	w->enc->st.rows_unpacked++;
	*start = w->enc->row_base;
	return KPNP_OK;
}

/* 8.2: a record from the base sends no fresh field of class c, even one whose value changed: the head bit of each
   fresh field is cleared from head, the record's head bits as kpnp_record_diff found them. */
static void leave_fresh(const kpnp_class *c, kpnp_bits *head)
{
	size_t i;

	if (!c->has_fresh) {
		return;
	}
	for (i = 0u; i < c->field_count; i++) {
		if (c->fields[i].fresh) {
			kpnp_bits_clear(head, KPNP_REC_BIT_FIRST_FIELD + i);
		}
	}
}

/* Computes the record of k for entity rows b (the base's) and n (the newest tick's) of class cls. */
static kpnp_result encode(se_walk *w, const kpnp_snapenc_memo_key *k, const kpnp_class *cls, se_rec *out)
{
	kpnp_snapenc *enc = w->enc;
	kpnp_tickstore_ref n = {k->n};
	kpnp_tickstore_row rn;
	kpnp_record rec;
	const kpnp_wval *start = NULL;
	kpnp_bits found;
	size_t len = 0u;
	kpnp_result r;

	if (kpnp_tickstore_row_get(w->ts, n, &rn) != KPNP_OK || kpnp_rowpack_unpack(cls, rn.packed, enc->row_new) != KPNP_OK) {
		return KPNP_E_INVALID;
	}
	enc->st.rows_unpacked++;
	if (k->ev != 0u) {
		enc->row_new[event_index(enc, cls)].v = k->ev;
	}
	memset(&found, 0, sizeof found);
	memset(&rec, 0, sizeof rec);
	rec.size = (uint32_t)sizeof rec;
	rec.shape = KPNP_SHAPE_ENTITY;
	rec.step = 1u; /* one byte: the record's own bytes follow it */
	rec.entity = kpnp_entity_of(k->e);
	rec.class_id = cls->id;
	r = record_start(w, k, cls, &rec, &start);
	if (r == KPNP_OK) {
		r = kpnp_record_diff(&rec, cls, start, enc->row_new, &found);
	}
	if (r != KPNP_OK) {
		return r;
	}
	if (k->start == KPNP_START_BASE) {
		leave_fresh(cls, &found);
		if (kpnp_bits_highest(&found) == 0u) {
			out->none = true;
			return KPNP_OK;
		}
	} else {
		kpnp_bits_set(&found, KPNP_REC_BIT_REF);
	}
	rec.head = found;
	out->ent_max = entity_field_max(cls, &found, enc->row_new);
	r = write_scratch(w, &rec, cls, start, enc->row_new, &len);
	if (r == KPNP_OK) {
		enc->st.records_encoded++;
		out->bytes = kpnp_span_of(enc->scratch + 1u, len - 1u);
	}
	return r;
}

/* The record of k: remembered, else computed (and remembered). Rows of the base that the store holds as the same
   bytes give none without a decode. A record from a baseline the entity does not have (fresh_row, KPNP_EMPTY)
   gives none, and is remembered as an empty record, which a later lookup of k gives as none too. differ: the
   caller has found the two rows of k different, so they are not compared again. */
static kpnp_result entity_record(se_walk *w, const kpnp_snapenc_memo_key *k, const kpnp_class *cls, se_rec *out,
                                 bool differ)
{
	kpnp_tickstore_ref b = {k->b};
	kpnp_tickstore_ref n = {k->n};
	kpnp_snapenc *enc = w->enc;
	kpnp_snapenc_memo_slot *s = kpnp_snapenc_memo_find(&enc->memo, k);
	kpnp_result r = KPNP_OK;

	memset(out, 0, sizeof *out);
	if (kpnp_snapenc_memo_hit(&enc->memo, s, &out->bytes, &out->ent_max)) {
		enc->st.records_remembered++;
		out->none = out->bytes.n == 0u;
		return KPNP_OK;
	}
	if (k->start == KPNP_START_BASE && k->ev == 0u && !differ && kpnp_tickstore_same(w->ts, b, n)) {
		out->none = true;
	} else {
		r = encode(w, k, cls, out);
	}
	if (r == KPNP_EMPTY) {
		out->none = true;
		r = KPNP_OK;
	}
	if (r == KPNP_OK && !kpnp_snapenc_memo_put(&enc->memo, s, k, out->bytes, out->ent_max)) {
		enc->st.not_remembered++;
	}
	return r;
}

/* The record of k, whose start the baseline policy gave (kpnp_snapenc_fresh_start; 8.5). With KPNP_START_BASELINE:
   with no baseline of the entity's class the record starts from zero; else both records are computed, each
   remembered under its own key, and the baseline's is used only when it is shorter (a tie goes to zero), computed
   again when the zero record overwrote it in the scratch. k->start is the start used. Any other start is
   entity_record's. differ: as entity_record's. */
static kpnp_result fresh_record(se_walk *w, kpnp_snapenc_memo_key *k, const kpnp_class *cls, se_rec *out,
                                bool differ)
{
	const uint8_t *scratch = w->enc->scratch + 1u;
	kpnp_snapenc_memo_key zk = *k;
	se_rec zero;
	kpnp_result r;

	zk.start = KPNP_START_ZERO;
	memset(&zero, 0, sizeof zero);
	if (k->start != KPNP_START_BASELINE) {
		return entity_record(w, k, cls, out, differ);
	}
	r = entity_record(w, k, cls, out, false); /* a baseline start: "differ" is of a base only */
	if (r == KPNP_OK && out->none) {
		*k = zk; /* no baseline of the class: from zero (not a fault) */
		return entity_record(w, k, cls, out, false);
	}
	r = r == KPNP_OK ? entity_record(w, &zk, cls, &zero, false) : r;
	if (r != KPNP_OK) {
		return r;
	}
	if (zero.bytes.n <= out->bytes.n) {
		*k = zk;
		*out = zero;
		return KPNP_OK;
	}
	if (out->bytes.p == scratch && zero.bytes.p == scratch) {
		r = entity_record(w, k, cls, out, false); /* the baseline's bytes were overwritten */
	}
	out->baseline = r == KPNP_OK;
	return r;
}

/* ---- the walk ---- */

static bool class_acked(const kpnp_snapenc_in *in, kpnp_class_id id)
{
	uint32_t d;

	if (in->decl_of == NULL) {
		return true;
	}
	if (id.v >= in->decl_count) {
		return false;
	}
	d = in->decl_of[id.v];
	return d != 0u && d <= in->decl_acked;
}

/* 16: the "event" entity e carries in the client's snapshot, as the tick store gives it (kpnp_tickstore_event_due);
   0 for none, and for a class without "event". */
static uint64_t due_event(se_walk *w, kpnp_entity e, const kpnp_class *cls)
{
	uint64_t v = 0u;
	const kpnp_tick *last = w->in->has_last ? &w->in->last_tick : NULL;

	if (event_index(w->enc, cls) == KPNP_ROWPACK_NONE ||
	    kpnp_tickstore_event_due(w->ts, w->in->client, e, last, &v) != KPNP_OK) {
		return 0u;
	}
	return v;
}

/* The base's entry k of the walk (entries[0] is the player), or none past the end. */
static bool base_entry(const se_walk *w, size_t k, kpnp_tickstore_entry *out)
{
	if (!w->has_base || k >= w->base.count) {
		return false;
	}
	*out = w->base.entries[k];
	return true;
}

/* A record left out (8.4): the client keeps what the base holds. */
static kpnp_result hold(se_walk *w, kpnp_entity e, kpnp_tickstore_ref b)
{
	w->put.tally.held++;
	return b.h != 0u ? kpnp_tickstore_snap_add(w->ts, e, b) : KPNP_OK;
}

/* Puts a record into the parts and counts it; false, with nothing counted, when it does not fit. */
static bool put_record(se_walk *w, kpnp_entity e, const se_rec *rec)
{
	size_t copied = 0u;

	if (!kpnp_snapenc_parts_put(&w->put.parts, e, rec->bytes, &copied)) {
		return false;
	}
	w->put.tally.records++;
	w->put.tally.bytes_copied += copied;
	w->put.tally.from_baseline += rec->baseline ? 1u : 0u;
	return true;
}

/* The snapshot holds row n for e (none for a removal). */
static kpnp_result keep_row(se_walk *w, kpnp_entity e, kpnp_tickstore_ref n)
{
	return n.h == 0u ? KPNP_OK : kpnp_tickstore_snap_add(w->ts, e, n);
}

/* Places a record; the snapshot then holds row n for e (none for a removal), or, when it is left out, what the base
   holds. */
static kpnp_result place(se_walk *w, kpnp_entity e, const se_rec *rec, kpnp_tickstore_ref b, kpnp_tickstore_ref n)
{
	return put_record(w, e, rec) ? keep_row(w, e, n) : hold(w, e, b);
}

/* The faults of a record before it is placed (7.6, 8.4). */
static kpnp_result record_faults(se_walk *w, kpnp_entity e, const kpnp_class *cls, const se_rec *rec)
{
	size_t alone = kpnp_snapenc_parts_alone(&w->put.parts, e, rec->bytes.n);

	if (rec->ent_max >= w->in->ctx->max_entities) {
		fault(w, KPNP_SNAPENC_FAULT_FIELD, e, cls->id);
		w->out->fault.value = rec->ent_max;
		w->out->fault.limit = (size_t)w->in->ctx->max_entities;
		return KPNP_E_LIMIT;
	}
	if (alone > w->in->send.direct_max) {
		fault(w, KPNP_SNAPENC_FAULT_RECORD, e, cls->id);
		w->out->fault.bytes = alone;
		w->out->fault.limit = w->in->send.direct_max;
		return KPNP_E_LIMIT;
	}
	return KPNP_OK;
}

/* 8.2, 8.4: whether entity e, which the base holds as row b, was missing from a snapshot kept for the client above
   the base: the client may have shown it absent since, so a snapshot that sends no record of its own for e removes it
   rather than holding it as the base has it, which would show it again. Sound and conservative
   (kpnp_tickstore_absent_after): never false where e was missing; true also where the store cannot tell (a base more
   than 255 snapshots back, snapshot numbers that skip), and for an entity sent again since its absence, until the
   base passes the absence: one left out then is removed, not shown at the base's row. */
static bool missed(const se_walk *w, kpnp_entity e, kpnp_tickstore_ref b)
{
	return b.h != 0u && kpnp_tickstore_absence_missed(&w->absence, e);
}

/* 8.2: an entity of class cls that the client missed (miss, from missed) after the base: with a fresh field, the
   fresh fields the client holds for it can be older than the base's row. */
static bool returned(const kpnp_class *cls, bool miss)
{
	return cls->has_fresh && miss;
}

/* Whether the base holds a row of entity x, of class cls (read into *rb), that the entity was not marked afresh after
   (8.2, kpnp_tickstore_afresh_after). */
static bool base_row(const se_walk *w, const se_ent *x, const kpnp_class *cls, kpnp_tickstore_row *rb)
{
	return x->b.h != 0u && kpnp_tickstore_row_get(w->ts, x->b, rb) == KPNP_OK && rb->cls.v == cls->id.v &&
	       !kpnp_tickstore_afresh_after(w->ts, x->e, rb->tick);
}

/* Whether the record of entity x starts from the base's row (read into *rb): base_row holds and the entity did not
   return (returned: miss is missed for it); else it starts afresh. */
static bool from_base(const se_walk *w, const se_ent *x, const kpnp_class *cls, bool miss, kpnp_tickstore_row *rb)
{
	return base_row(w, x, cls, rb) && !returned(cls, miss);
}

/* An entity the snapshot does not show that the base holds as row b: removed, or held as the base has it when the
   removal does not fit. */
static kpnp_result removed(se_walk *w, kpnp_entity e, kpnp_tickstore_ref b)
{
	se_rec rec;

	memset(&rec, 0, sizeof rec);
	rec.bytes = kpnp_span_of(REMOVAL, sizeof REMOVAL);
	return place(w, e, &rec, b, (kpnp_tickstore_ref){0u});
}

/* The removal of an entity that is not to be held (missed), tried even when a record before it filled the parts: a
   removal is a byte or two, and nothing is written above it, so the rising order holds. The parts stay full after
   it. */
static kpnp_result remove_past_full(se_walk *w, kpnp_entity e, kpnp_tickstore_ref b)
{
	bool full = w->put.parts.full;
	kpnp_result r;

	w->put.parts.full = false;
	r = removed(w, e, b);
	w->put.parts.full = full || w->put.parts.full;
	return r;
}

/* The record of an entity that is not to be held, placed, or its removal when the record does not fit
   (remove_past_full). */
static kpnp_result place_or_remove(se_walk *w, const se_ent *x, const se_rec *rec)
{
	if (!put_record(w, x->e, rec)) {
		return remove_past_full(w, x->e, x->b);
	}
	return keep_row(w, x->e, x->n);
}

/* An entity the newest tick holds as row n of class cls, the base holding row b of it or not. */
static kpnp_result shown(se_walk *w, const se_ent *x, const kpnp_class *cls)
{
	kpnp_entity e = x->e;
	kpnp_snapenc_memo_key k = {e.v, 0u, x->n.h, 0u, due_event(w, e, cls)};
	kpnp_tickstore_row rb;
	const bool no_hold = missed(w, e, x->b);
	const bool base = from_base(w, x, cls, no_hold, &rb);
	se_rec rec;
	kpnp_result r;

	if (base) {
		if (k.ev == 0u && kpnp_tickstore_ref_eq(x->b, x->n)) {
			return kpnp_tickstore_snap_add(w->ts, e, x->n);
		}
		k.b = x->b.h;
		k.start = KPNP_START_BASE;
	} else {
		k.start = kpnp_snapenc_fresh_start(w->in, e);
	}
	if (w->put.parts.full) {
		/* nothing more is sent: no record is computed or judged (a fault closes only for what would be sent) */
		bool same = k.start == KPNP_START_BASE && k.ev == 0u && kpnp_tickstore_same_rows(w->ts, &rb, &x->rn);

		if (same) {
			return kpnp_tickstore_snap_add(w->ts, e, x->n);
		}
		return no_hold ? remove_past_full(w, e, x->b) : hold(w, e, x->b);
	}
	r = fresh_record(w, &k, cls, &rec, false);
	if (r != KPNP_OK) {
		return r;
	}
	if (rec.none) {
		return kpnp_tickstore_snap_add(w->ts, e, x->n);
	}
	r = record_faults(w, e, cls, &rec);
	if (r == KPNP_OK) {
		size_t before = w->put.tally.records;

		r = no_hold ? place_or_remove(w, x, &rec) : place(w, e, &rec, x->b, x->n);
		if (k.ev != 0u && w->put.tally.records != before) {
			w->put.tally.events++;
		}
	}
	return r;
}

/* Whether candidate t is known to differ from its base: note_entity found its rows different when it started from
   the base with no "event". */
static bool note_differs(const kpnp_snapenc_note *t)
{
	return t->start == KPNP_START_BASE && (t->key & KPNP_SNAPENC_KEY_EVENT) == 0u;
}

/* Candidate t's record, when it is none (nothing to send after all), makes t KPNP_SNAPENC_NOTE_SAME, and no removal is
   owed for it. */
static void note_none(se_walk *w, kpnp_snapenc_note *t, bool none)
{
	if (none) {
		w->owed.sum -= kpnp_snapenc_removal_bound(t);
		t->no_hold = false;
		t->what = KPNP_SNAPENC_NOTE_SAME;
	}
}

/* Candidate t's record, "event" ev (0: none): fresh_record's from the start noted for it, or with cls NULL a
   removal's; judged as every record is (record_faults). t->start becomes the start used, and nothing to send after
   all makes t KPNP_SNAPENC_NOTE_SAME (rec->none). */
static kpnp_result note_record(se_walk *w, kpnp_snapenc_note *t, const kpnp_class *cls, uint64_t ev, se_rec *rec)
{
	kpnp_snapenc_memo_key k = {t->e.v, t->start == KPNP_START_BASE ? t->b.h : 0u, t->n.h, t->start, ev};
	kpnp_result r = KPNP_OK;

	memset(rec, 0, sizeof *rec);
	rec->bytes = kpnp_span_of(REMOVAL, sizeof REMOVAL);
	if (cls != NULL) {
		r = fresh_record(w, &k, cls, rec, note_differs(t));
		r = r == KPNP_OK && !rec->none ? record_faults(w, t->e, cls, rec) : r;
		t->start = (uint8_t)k.start;
		note_none(w, t, rec->none);
	}
	return r;
}

/* The direct path ends: the parts and the tally as the mark holds them (part 0 alone, and no part's end written), and
   every candidate taken a candidate again, with no record staged, as the selection's rising pass finds them. */
static void direct_undo(se_walk *w)
{
	size_t i;

	w->put = w->mark;
	memset(w->out->part_end, 0, w->put.parts.cap * sizeof w->out->part_end[0]);
	for (i = 0u; i < w->noted; i++) {
		if (w->notes[i].what == KPNP_SNAPENC_NOTE_TAKEN) {
			w->notes[i].what = KPNP_SNAPENC_NOTE_CAND;
		}
	}
	w->direct = false;
}

/* The direct path: candidate t just noted (cls NULL for a removal, ev its "event" due or 0) gets its record, judged
   (record_faults), and while every candidate so far fits the budget as the selection's rising pass judges them
   (kpnp_snapenc_fits), goes into its part at once, taken. The first that does not fit the budget ends the direct
   path (direct_undo): the selection ranks. A record within the budget always fits its part, so a put that fails
   cannot happen; were it to, it ends the direct path the same way, and the selection judges every candidate
   again. */
static kpnp_result take_direct(se_walk *w, kpnp_snapenc_note *t, const kpnp_class *cls, uint64_t ev)
{
	se_tally *n = &w->put.tally;
	size_t copied = 0u;
	size_t bound;
	se_rec rec;
	kpnp_result r;

	if (!w->direct || t->what != KPNP_SNAPENC_NOTE_CAND) {
		return KPNP_OK;
	}
	r = note_record(w, t, cls, ev, &rec);
	if (r != KPNP_OK || rec.none) {
		return r;
	}
	bound = kpnp_varint_size(t->e.v) + rec.bytes.n;
	if (!kpnp_snapenc_load_fits(&w->taken, w->budget, w->put.parts.cap, bound, 0u)) {
		direct_undo(w);
		return KPNP_OK;
	}
	kpnp_snapenc_load_add(&w->taken, bound, 0u);
	if (!kpnp_snapenc_parts_put(&w->put.parts, t->e, rec.bytes, &copied)) {
		direct_undo(w);
		return KPNP_OK;
	}
	t->what = KPNP_SNAPENC_NOTE_TAKEN;
	n->records++;
	n->direct++;
	n->events += ev != 0u ? 1u : 0u;
	n->bytes_copied += copied;
	n->from_baseline += t->start == KPNP_START_BASELINE ? 1u : 0u;
	return KPNP_OK;
}

/* How candidate t of class cls starts (t->start; nothing to send, when the base holds its row), given whether the
   client missed the entity after the base (miss); its "event" due. */
static uint64_t note_start(se_walk *w, const se_ent *x, const kpnp_class *cls, bool miss, kpnp_snapenc_note *t)
{
	uint64_t ev = due_event(w, x->e, cls);
	kpnp_tickstore_row rb;

	if (from_base(w, x, cls, miss, &rb)) {
		t->start = KPNP_START_BASE;
		t->what = ev == 0u && kpnp_tickstore_same_rows(w->ts, &rb, &x->rn) ? KPNP_SNAPENC_NOTE_SAME : t->what;
	} else {
		t->start = (uint8_t)kpnp_snapenc_fresh_start(w->in, x->e);
	}
	return ev;
}

/* The kind of candidate t for entity x (class cls, NULL when it has none): held (no class, and a row n the client may
   still hold), a candidate, or nothing to send; and whether it is not to be held as the base has it (no_hold), which
   only a candidate can be, its removal then owed. The entity's "event" due, 0 for none. */
static uint64_t note_kind(se_walk *w, const se_ent *x, const kpnp_class *cls, kpnp_snapenc_note *t)
{
	const bool miss = missed(w, x->e, x->b);
	uint64_t ev = 0u;

	t->what = cls == NULL && x->n.h != 0u ? KPNP_SNAPENC_NOTE_HELD : KPNP_SNAPENC_NOTE_CAND;
	if (cls != NULL) {
		ev = note_start(w, x, cls, miss, t);
	} else if (miss) {
		t->n.h = 0u;
		t->what = KPNP_SNAPENC_NOTE_CAND;
	}
	t->no_hold = t->what == KPNP_SNAPENC_NOTE_CAND && miss;
	if (t->no_hold) {
		kpnp_snapenc_load_add(&w->owed, kpnp_snapenc_removal_bound(t), 0u);
	}
	return ev;
}

/* Notes entity e for hold-back with a base: nothing to send (row n kept), held (cls NULL with a row n: its class
   not acknowledged, and the client not having missed it after the base), or a candidate with its rank key (a removal
   when n is none, or when the client missed the entity after the base and it has no record of its own: it is not held
   as the base has it, 8.4). A candidate the client missed (missed) has its removal held in the budget, and is
   removed, not held, when its record is not taken. No record is encoded: rows the
   store holds as other bytes have one (canonical packing), unless their only change from the base is in fresh
   fields (8.2), which a record from the base leaves out; such a candidate is found to have nothing to send when its
   record is computed (KPNP_SNAPENC_NOTE_SAME), and until then, held, it ages as any other. The direct path computes
   it at once (take_direct). An entity past the work array ends the notes. */
static kpnp_result note_entity(se_walk *w, const se_ent *x, const kpnp_class *cls)
{
	kpnp_entity e = x->e;
	kpnp_snapenc_note *t = &w->notes[w->noted];
	uint64_t ev;

	if (e.v >= w->enc->entities) {
		w->unranked = true;
		return KPNP_E_RANGE;
	}
	memset(t, 0, sizeof *t);
	t->e = e;
	t->b = x->b;
	t->n = x->n;
	ev = note_kind(w, x, cls, t);
	t->key = kpnp_snapenc_key(ev != 0u, w->ages[e.v], w->in->number.v - w->base.num.v, e);
	w->noted++;
	return take_direct(w, t, cls, ev);
}

/* An entity the snapshot sends no record of its own for (not in the view or with no row; its class not acknowledged),
   which the base holds as row b or not, with no hold-back: removed when the client missed it after the base (8.4: not
   held as the base has it, even when the parts are full), else removed when it has no row, else held. */
static kpnp_result unshown(se_walk *w, const se_ent *x)
{
	if (missed(w, x->e, x->b)) {
		return remove_past_full(w, x->e, x->b);
	}
	return x->n.h == 0u ? removed(w, x->e, x->b) : hold(w, x->e, x->b);
}

/* Entity e of the walk: in visible or not, held by the base as row b or not; noted instead with notes. */
static kpnp_result one_entity(se_walk *w, kpnp_entity e, bool in_visible, kpnp_tickstore_ref b)
{
	se_ent x = {e, b, {0u}, {{0u}, {0u}, {NULL, 0u}}};
	const kpnp_class *cls;
	const kpnp_rec_ctx *ctx = w->in->ctx;

	if (!in_visible || kpnp_tickstore_row_of(w->ts, e, &x.n) != KPNP_OK) {
		x.n.h = 0u;
		return b.h == 0u ? KPNP_OK : (w->notes != NULL ? note_entity(w, &x, NULL) : unshown(w, &x));
	}
	if (kpnp_tickstore_row_get(w->ts, x.n, &x.rn) != KPNP_OK) {
		return KPNP_E_INVALID;
	}
	cls = ctx->class_of(ctx->user, x.rn.cls);
	if (cls == NULL || cls->kind != KPNP_KIND_ENTITY || !class_acked(w->in, x.rn.cls)) {
		return w->notes != NULL ? note_entity(w, &x, NULL) : unshown(w, &x);
	}
	return w->notes != NULL ? note_entity(w, &x, cls) : shown(w, &x, cls);
}

/* Every entity of visible and of the base, in rising order. */
static kpnp_result walk(se_walk *w)
{
	const kpnp_snapenc_in *in = w->in;
	size_t i = 0u;
	size_t k = 1u;
	kpnp_result r = KPNP_OK;

	while (r == KPNP_OK) {
		kpnp_tickstore_entry be = {{0u}, {0u}};
		bool have_b = base_entry(w, k, &be);
		uint32_t ev = i < in->visible_count ? in->visible[i].v : UINT32_MAX;
		uint32_t eb = have_b ? be.e.v : UINT32_MAX;
		uint32_t e = ev < eb ? ev : eb;

		if (e == UINT32_MAX) {
			break;
		}
		r = one_entity(w, kpnp_entity_of(e), ev == e, eb == e ? be.ref : (kpnp_tickstore_ref){0u});
		i += ev == e ? 1u : 0u;
		k += eb == e ? 1u : 0u;
	}
	return r;
}

/* ---- hold-back with a base ---- */

/* kpnp_snapenc_stage_fn: candidate t's record (note_record) into room. */
static kpnp_result stage_record(void *user, kpnp_snapenc_note *t, kpnp_mspan room, size_t *len)
{
	se_walk *w = (se_walk *)user;
	const kpnp_class *cls = NULL;
	kpnp_tickstore_row rn;
	se_rec rec;
	kpnp_result r;

	if (t->n.h != 0u && kpnp_tickstore_row_get(w->ts, t->n, &rn) == KPNP_OK) {
		cls = w->in->ctx->class_of(w->in->ctx->user, rn.cls);
	}
	if (cls == NULL && t->n.h != 0u) {
		return KPNP_E_INVALID;
	}
	r = note_record(w, t, cls, cls != NULL && (t->key & KPNP_SNAPENC_KEY_EVENT) != 0u ? due_event(w, t->e, cls) : 0u,
	                &rec);
	if (r != KPNP_OK || rec.none) {
		return r;
	}
	if (rec.bytes.n > room.n) {
		return KPNP_E_BUFFER;
	}
	memcpy(room.p, rec.bytes.p, rec.bytes.n); /* NOLINT: room holds rec.bytes.n bytes, checked above */
	*len = rec.bytes.n;
	return KPNP_OK;
}

/* Note t placed: its staged record when it was taken and its part has room (place), else held as the base has it
   (a held record loses its "event", 16), or removed when it is not to be held (no_hold) and its record is not sent. A
   record taken fits its part (the selection holds the removals of the entities not to be held in the budget), so place
   does not hold such an entity here. */
static kpnp_result place_note(se_walk *w, kpnp_snapenc_note *t)
{
	bool due = (t->key & KPNP_SNAPENC_KEY_EVENT) != 0u;
	size_t before = w->put.tally.records;
	se_rec rec;
	kpnp_result r;

	if (t->what == KPNP_SNAPENC_NOTE_SAME) {
		return kpnp_tickstore_snap_add(w->ts, t->e, t->n);
	}
	if (t->what != KPNP_SNAPENC_NOTE_TAKEN) {
		w->put.tally.events_lost += due && t->what == KPNP_SNAPENC_NOTE_CAND ? 1u : 0u;
		return t->no_hold ? removed(w, t->e, t->b) : hold(w, t->e, t->b);
	}
	memset(&rec, 0, sizeof rec);
	rec.bytes = kpnp_span_of(w->enc->mem.stage + t->at, t->len);
	rec.baseline = t->start == KPNP_START_BASELINE;
	r = place(w, t->e, &rec, t->b, t->n);
	t->what = w->put.tally.records != before ? t->what : (uint8_t)KPNP_SNAPENC_NOTE_CAND; /* held: it ages */
	w->put.tally.events += due && t->what == KPNP_SNAPENC_NOTE_TAKEN ? 1u : 0u;
	w->put.tally.events_lost += due && t->what == KPNP_SNAPENC_NOTE_CAND ? 1u : 0u;
	return r;
}

/* Hold-back with a base (8.4), every entity noted: the candidates selected within the parts' budget, each record
   encoded once into the staging buffer (kpnp_snapenc_select), then everything placed in rising order. */
static kpnp_result ranked(se_walk *w)
{
	kpnp_snapenc_sel s;
	size_t i;
	kpnp_result r;

	memset(&s, 0, sizeof s);
	s.notes = w->notes;
	s.count = w->noted;
	s.stage = kpnp_mspan_of(w->enc->mem.stage, KPNP_SNAPENC_STAGE_BYTES);
	s.budget = w->budget;
	s.reserve = w->owed;
	s.cap = w->put.parts.cap;
	s.stage_fn = stage_record;
	s.user = w;
	r = kpnp_snapenc_select(&s);
	w->staged = s.staged;
	for (i = 0u; i < w->noted && r == KPNP_OK; i++) {
		r = place_note(w, &w->notes[i]);
	}
	return r;
}

/* Whether hold-back with a base can rank, else the rule with no base (unranked): a work entry for each entity
   number the walk may meet and the states in the client's block. */
static bool notes_ready(se_walk *w)
{
	size_t entities = w->enc->entities;
	void *ages = kpnp_tickstore_client_block(w->ts, w->in->client);

	if (entities == 0u || w->count > entities || ages == NULL ||
	    kpnp_tickstore_client_block_bytes(w->ts) < kpnp_snapenc_ages_bytes(entities)) {
		w->unranked = true;
		return false;
	}
	w->notes = w->enc->mem.work;
	w->ages = (uint16_t *)ages;
	return true;
}

/* ---- one snapshot ---- */

/* The members of in that kpnp_snapenc_make reads before anything else. */
static bool in_present(const kpnp_snapenc_in *in)
{
	return in->ctx != NULL && in->ctx->class_of != NULL && in->player.cls != NULL && in->player.row != NULL &&
	       (in->visible != NULL || in->visible_count == 0u) && kpnp_span_valid(in->vis) && in->out.p != NULL &&
	       (in->decl_of != NULL || in->decl_count == 0u) && (in->baseline_decl != NULL || in->baseline_count == 0u) &&
	       (in->baseline_most != NULL || in->baseline_most_count == 0u);
}

static kpnp_result check_in(const kpnp_snapenc_in *in, const kpnp_snapenc_out *out)
{
	if (in == NULL || out == NULL || !in_present(in)) {
		return KPNP_E_INVALID;
	}
	if (in->number.v == 0u || in->max_parts == 0u || in->max_parts > KPNP_MAX_PARTS_MAX || in->send.direct_max == 0u) {
		return KPNP_E_INVALID;
	}
	return in->player.cls->kind == KPNP_KIND_PLAYER ? KPNP_OK : KPNP_E_INVALID;
}

/* The client's base, if it may be one (8.3): acknowledged, at most "history" below this snapshot, still kept. */
static bool base_of(const se_walk *w, kpnp_tickstore_snap *out)
{
	const kpnp_snapenc_in *in = w->in;

	return in->acked.v != 0u && in->acked.v < in->number.v && in->number.v - in->acked.v <= in->history &&
	       kpnp_tickstore_get(w->ts, in->client, in->acked, out) == KPNP_OK;
}

/* Visible against the client's limit and in rising order (7.6, 8.2), and the entries the snapshot may add: every
   entity of visible the newest tick holds and every entity the base holds, each once. */
static kpnp_result scan_visible(se_walk *w, size_t *count)
{
	const kpnp_snapenc_in *in = w->in;
	kpnp_tickstore_snap peek = {{0u}, {0u}, NULL, 0u};
	size_t k = 1u;
	size_t i;

	if (!base_of(w, &peek)) {
		peek.count = 0u; /* no base: nothing of it to count */
	}
	*count = 0u;
	for (i = 0u; i < in->visible_count; i++) {
		kpnp_entity e = in->visible[i];
		kpnp_tickstore_ref n;
		bool in_base;

		if (e.v >= in->ctx->max_entities) {
			fault(w, KPNP_SNAPENC_FAULT_ENTITY, e, kpnp_class_id_of(0u));
			w->out->fault.limit = (size_t)in->ctx->max_entities;
			return KPNP_E_LIMIT;
		}
		if (e.v == 0u || (i > 0u && e.v <= in->visible[i - 1u].v)) {
			return KPNP_E_INVALID;
		}
		for (; k < peek.count && peek.entries[k].e.v < e.v; k++) {
			(*count)++;
		}
		in_base = k < peek.count && peek.entries[k].e.v == e.v;
		*count += in_base || kpnp_tickstore_row_of(w->ts, e, &n) == KPNP_OK ? 1u : 0u;
		k += in_base ? 1u : 0u;
	}
	*count += k < peek.count ? peek.count - k : 0u;
	return KPNP_OK;
}

/* 8.2: the player record, never held back: from the base's player row when it is of the same class, else fresh. */
static kpnp_result player_record(se_walk *w, kpnp_span *bytes)
{
	const kpnp_snapenc_in *in = w->in;
	const kpnp_class *cls = in->player.cls;
	kpnp_tickstore_ref now = kpnp_tickstore_snap_player(w->ts);
	const kpnp_wval *start = NULL;
	kpnp_tickstore_row rb;
	kpnp_record rec;
	size_t len = 0u;
	uint64_t most;
	kpnp_result r = KPNP_OK;

	memset(&rec, 0, sizeof rec);
	rec.size = (uint32_t)sizeof rec;
	rec.shape = KPNP_SHAPE_PLAYER;
	rec.class_id = cls->id;
	if (w->has_base && w->base.count > 0u && kpnp_tickstore_row_get(w->ts, w->base.entries[0].ref, &rb) == KPNP_OK &&
	    rb.cls.v == cls->id.v) {
		start = in->player.row; /* the same rows: no field is sent */
		if (!kpnp_tickstore_same(w->ts, now, w->base.entries[0].ref)) {
			r = kpnp_rowpack_unpack(cls, rb.packed, w->enc->row_base);
			w->enc->st.player_rows_unpacked++;
			start = w->enc->row_base;
			r = r == KPNP_OK ? kpnp_record_diff(&rec, cls, start, in->player.row, &rec.head) : r;
			leave_fresh(cls, &rec.head);
		}
	} else {
		kpnp_bits_set(&rec.head, KPNP_REC_BIT_REF);
		rec.ref = (uint64_t)cls->id.v * 2u;
		r = kpnp_record_diff(&rec, cls, NULL, in->player.row, &rec.head);
		kpnp_bits_set(&rec.head, KPNP_REC_BIT_REF);
	}
	if (r != KPNP_OK) {
		return r;
	}
	most = entity_field_max(cls, &rec.head, in->player.row);
	if (most >= in->ctx->max_entities) {
		fault(w, KPNP_SNAPENC_FAULT_FIELD, kpnp_entity_of(0u), cls->id);
		w->out->fault.value = most;
		w->out->fault.limit = (size_t)in->ctx->max_entities;
		return KPNP_E_LIMIT;
	}
	r = write_scratch(w, &rec, cls, start, in->player.row, &len);
	*bytes = kpnp_span_of(w->enc->scratch, len);
	return r;
}

/* Part 0 with the player record and "vis"; the parts' limits. */
static kpnp_result open_parts(se_walk *w)
{
	const kpnp_snapenc_in *in = w->in;
	kpnp_snapenc_parts *p = &w->put.parts;
	kpnp_span player;
	size_t need = 0u;
	kpnp_result r = player_record(w, &player);

	if (r != KPNP_OK) {
		return r;
	}
	memset(p, 0, sizeof *p);
	p->head.size = (uint32_t)sizeof p->head;
	p->head.level = in->level;
	p->head.number = in->number;
	p->head.base_back = kpnp_snap_num_of(w->has_base ? in->number.v - in->acked.v : 0u);
	p->head.tick = w->newest;
	p->head.input = in->input;
	p->send = in->send;
	p->out = in->out;
	p->cap = kpnp_snapenc_parts_cap(in, w->has_base);
	p->part_end = w->out->part_end;
	r = kpnp_snapenc_parts_open(p, player, in->vis, &need);
	if (r == KPNP_E_LIMIT) {
		fault(w, KPNP_SNAPENC_FAULT_RECORD, kpnp_entity_of(0u), in->player.cls->id);
		w->out->fault.bytes = need;
		w->out->fault.limit = in->send.direct_max;
	}
	return r;
}

/* A direct snapshot's notes into the snapshot being built, in rising order: a record taken or nothing to send holds
   the newest row (a removal none), any other is held as the base has it (a due "event" held back is lost, 16). */
static kpnp_result commit_notes(se_walk *w)
{
	size_t i;
	kpnp_result r = KPNP_OK;

	for (i = 0u; i < w->noted && r == KPNP_OK; i++) {
		const kpnp_snapenc_note *t = &w->notes[i];

		if (t->what == KPNP_SNAPENC_NOTE_SAME || t->what == KPNP_SNAPENC_NOTE_TAKEN) {
			r = t->n.h != 0u ? kpnp_tickstore_snap_add(w->ts, t->e, t->n) : KPNP_OK;
		} else {
			r = hold(w, t->e, t->b); /* HELD: while the direct path runs, every candidate is taken */
		}
	}
	return r;
}

/* Hold-back with a base, the notes ready (notes_ready): the walk takes each candidate straight into its part while
   all fit (take_direct), and the snapshot is those notes; else the walk notes, and ranked places. When the walk
   meets an entity past the work array, the rule with no base. A walk that fails leaves the parts and the tally as
   they were after part 0. */
static kpnp_result build_with_base(se_walk *w)
{
	kpnp_result r;

	w->budget = kpnp_snapenc_parts_budget(&w->put.parts);
	w->mark = w->put;
	w->direct = true;
	r = walk(w);
	if (w->direct && (r != KPNP_OK || w->unranked)) {
		direct_undo(w);
	}
	if (w->unranked) {
		w->notes = NULL;
		return walk(w);
	}
	if (r != KPNP_OK) {
		return r;
	}
	return w->direct ? commit_notes(w) : ranked(w);
}

/* Between snap_begin and snap_end: the base, part 0 and the walk (with a base and the notes ready,
   build_with_base); the tally into out. */
static kpnp_result build(se_walk *w)
{
	kpnp_result r;

	w->has_base = base_of(w, &w->base);
	if (w->has_base) {
		w->absence = kpnp_tickstore_absence_of(w->ts, w->in->client, w->base.num);
	}
	r = open_parts(w);
	if (r == KPNP_OK && w->has_base && notes_ready(w)) {
		r = build_with_base(w);
	} else if (r == KPNP_OK) {
		r = walk(w);
	}
	w->out->records = w->put.tally.records;
	w->out->held = w->put.tally.held;
	w->out->events = w->put.tally.events;
	return r;
}

/* The tally of a snapshot kept into the statistics. */
static void count_tally(kpnp_snapenc_stats *st, const se_tally *n)
{
	st->records_written += n->records;
	st->held += n->held;
	st->events += n->events;
	st->bytes_copied += n->bytes_copied;
	st->from_baseline += n->from_baseline;
	st->events_lost += n->events_lost;
	st->records_direct += n->direct;
}

/* The counts of a snapshot kept (kpnp_snapenc_stats), and when it was ranked, the client's ages. */
static void count_kept(kpnp_snapenc *enc, const kpnp_snapenc_out *out, const se_walk *w)
{
	if (w->notes != NULL) {
		kpnp_snapenc_ages_write(w->ages, enc->entities, w->notes, w->noted);
	}
	enc->st.snapshots++; /* counted for a snapshot kept, not for one that faults */
	enc->st.parts += out->parts;
	count_tally(&enc->st, &w->put.tally);
	enc->st.unranked += w->unranked ? 1u : 0u;
	enc->st.records_staged += w->staged;
}

kpnp_result kpnp_snapenc_make(kpnp_snapenc *enc, kpnp_tickstore *ts, const kpnp_snapenc_in *in, kpnp_snapenc_out *out)
{
	se_walk w;
	kpnp_result r = check_in(in, out);

	if (enc == NULL || ts == NULL || r != KPNP_OK) {
		return KPNP_E_INVALID;
	}
	memset(out, 0, sizeof *out);
	memset(&w, 0, sizeof w);
	w.enc = enc;
	w.ts = ts;
	w.in = in;
	w.out = out;
	if (kpnp_tickstore_newest(ts, &w.newest) != KPNP_OK || !class_acked(in, in->player.cls->id)) {
		return KPNP_E_STATE;
	}
	if (!enc->memo.have_tick || enc->level.v != in->level.v) {
		kpnp_snapenc_level(enc); /* a level the encoder was not told of: nothing of the one before is used */
	}
	if (!enc->memo.have_tick || enc->tick.v != w.newest.v) {
		kpnp_snapenc_memo_forget(&enc->memo);
		enc->memo.have_tick = true;
		enc->level = in->level;
		enc->tick = w.newest;
	}
	r = scan_visible(&w, &w.count);
	if (r == KPNP_OK) {
		r = kpnp_tickstore_snap_begin(ts, in->client, in->number, in->player, w.count);
	}
	if (r != KPNP_OK) {
		return r;
	}
	r = build(&w);
	(void)kpnp_tickstore_snap_end(ts, r == KPNP_OK);
	if (r != KPNP_OK) {
		return r;
	}
	out->parts = kpnp_snapenc_parts_close(&w.put.parts);
	out->base = kpnp_snap_num_of(w.has_base ? in->acked.v : 0u);
	out->tick = w.newest;
	count_kept(enc, out, &w);
	return KPNP_OK;
}
