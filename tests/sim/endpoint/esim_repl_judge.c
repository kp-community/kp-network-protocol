/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The property of the synthetic world (esim_repl.h): the digests of the world's ticks and of the rows a client
   holds, the snapshots the server made, and the judgement of each snapshot a client completes. */

#include <inttypes.h>
#include <string.h>

#include "codec/kpnp_rowpack.h"
#include "conn/kpnp_session_decl.h"
#include "conn/kpnp_session_snap_rx.h"
#include "endpoint/kpnp_client_impl.h"
#include "endpoint/kpnp_server_impl.h"
#include "esim_fresh.h"
#include "esim_lab.h"
#include "esim_repl.h"
#include "sm/kpnp_snapenc.h"
#include "sm/kpnp_tickstore.h"

#define FNV_BASIS UINT64_C(0xCBF29CE484222325)
#define FNV_PRIME UINT64_C(0x100000001B3)
#define KEPT_LOOK 64u /* the numbers below a snapshot looked at for the snapshots a client holds */

/* ---- digests ---- */

static uint64_t mix(uint64_t h, const uint8_t *p, size_t n)
{
	size_t i;

	for (i = 0u; i < n; i++) {
		h = (h ^ p[i]) * FNV_PRIME;
	}
	return h;
}

static uint64_t mix_le(uint64_t h, uint64_t v, size_t n)
{
	uint8_t b[8];
	size_t i;

	for (i = 0u; i < n; i++) {
		b[i] = (uint8_t)(v >> (8u * i));
	}
	return mix(h, b, n);
}

/* One value as fixed-width bytes: form 0 eight (an angle modulo 2^bits), form 1 four (not finite: zero), form 2
   its length and bytes. */
static uint64_t mix_value(uint64_t h, const kref_field *f, uint64_t v, const uint8_t *bytes, size_t len)
{
	if (f->form == 2u) {
		h = mix_le(h, len, 4u);
		return len != 0u && bytes != NULL ? mix(h, bytes, len) : h;
	}
	if (f->form == 1u) {
		uint32_t bits = (uint32_t)v;

		return mix_le(h, ((bits >> 23) & 0xFFu) == 0xFFu ? 0u : bits, 4u);
	}
	if (f->enc == 3u && f->param < 64u) {
		v &= (UINT64_C(1) << f->param) - 1u;
	}
	return mix_le(h, v, 8u);
}

/* A field the digests leave out: "event" (not state) and a fresh field (flags bit 1), which the fresh rule follows
   apart (esim_fresh.h). */
static bool left_out(const kref_field *f)
{
	return strcmp(f->name, "event") == 0 || (f->flags & KPNP_FIELD_FRESH) != 0u;
}

uint64_t esim_repl_digest_wvals(const kref_class *c, uint32_t cls, const kpnp_wval *v)
{
	uint64_t h = mix_le(FNV_BASIS, cls, 4u);
	uint32_t i;

	for (i = 0u; i < c->field_count; i++) {
		if (!left_out(&c->field[i])) {
			h = mix_value(h, &c->field[i], v[i].v, v[i].bytes.p, v[i].bytes.n);
		}
	}
	return h != 0u ? h : 1u;
}

uint64_t esim_repl_digest_map(const kref_class *c, uint32_t cls, const kref_map *m, uint32_t e)
{
	uint64_t h = mix_le(FNV_BASIS, cls, 4u);
	uint32_t i;

	for (i = 0u; i < c->field_count; i++) {
		const kref_val *v = kref_map_get(m, e, i);
		kref_bytes b;

		if (v == NULL || left_out(&c->field[i])) {
			continue;
		}
		b = c->field[i].form == 2u ? kref_map_bytes(m, v) : (kref_bytes){NULL, 0u};
		h = mix_value(h, &c->field[i], v->v, b.p, b.n);
	}
	return h != 0u ? h : 1u;
}

/* The digests of the fresh values of entity e in the tick's wire values (r->map), a field after another; 0 for an
   entity not present. */
static void record_fresh(const esim_repl *r, esim_tickrec *t, uint32_t e, bool present)
{
	const kref_class *c = &r->profile->ref[KC_ENTITY];
	uint32_t k;

	for (k = 0u; k < r->nfresh; k++) {
		const kref_field *f = &c->field[r->fresh_ix[k]];
		const kref_val *v = present ? kref_map_get(r->map, e, r->fresh_ix[k]) : NULL;
		kref_bytes b = v != NULL && f->form == 2u ? kref_map_bytes(r->map, v) : (kref_bytes){NULL, 0u};

		t->fresh[(size_t)e * r->nfresh + k] = v != NULL ? mix_value(FNV_BASIS, f, v->v, b.p, b.n) : 0u;
	}
}

/* The digest of one row the game keeps (an entity's or a player's), through the reference model. */
static uint64_t digest_row(esim_repl *r, size_t k, uint32_t cls, const void *row)
{
	kref_map_clear(r->one);
	if (kref_map_set_row(r->one, 0u, &r->profile->ref[k], r->profile->member[k], row) != KREF_OK) {
		return 0u;
	}
	return esim_repl_digest_map(&r->profile->ref[k], cls, r->one, 0u);
}

static bool bit_of(const uint8_t *set, uint32_t e)
{
	return (set[e / 8u] & (1u << (e % 8u))) != 0u;
}

/* ---- the records ---- */

static const esim_tickrec *rec_of(const esim_repl *r, uint64_t gen, uint64_t tick)
{
	const esim_tickrec *t = &r->rec[tick % ESIM_REPL_RING];

	return tick != 0u && t->tick == tick && t->gen == gen ? t : NULL;
}

void esim_repl_record_tick(esim_world *w)
{
	esim_repl *r = w->repl;
	esim_tickrec *t = &r->rec[r->tick % ESIM_REPL_RING];
	uint32_t e;

	if (w->judge_off && !esim_lab_records(w)) {
		return; /* nothing reads the records: the judge is off, and no results file counts the scene's changes */
	}
	t->gen = r->gen;
	t->tick = r->tick;
	if (kc_world_wire(r->world, r->profile, r->map) != KREF_OK) {
		esim_breach(w, "the reference model has no wire values for tick %" PRIu64, r->tick);
	}
	for (e = 0u; e < r->edicts; e++) {
		uint32_t cls = (uint32_t)r->cls[e].v;

		t->digest[e] = cls != 0u ? esim_repl_digest_map(&r->profile->ref[KC_ENTITY], cls, r->map, e) : 0u;
		t->event[e] = (uint8_t)(cls != 0u ? r->world->stage[e].s.event : 0);
		t->late[e] = cls == ESIM_REPL_LATE ? 1u : 0u;
		record_fresh(r, t, e, cls != 0u);
	}
}

/* The set of the entities held (held false), or held back as the base's row (held true), by the snapshot of number n
   made for a client. */
static uint8_t *pres_set(const esim_repl *r, const esim_rpeer *rp, uint64_t n, bool held)
{
	return rp->pres + ((size_t)(n % ESIM_REPL_PRES) * 2u + (held ? 1u : 0u)) * (r->edicts / 8u + 1u);
}

static void set_bit(uint8_t *set, uint32_t e)
{
	set[e / 8u] = (uint8_t)(set[e / 8u] | (1u << (e % 8u)));
}

/* The snapshot just made for the peer, as the tick store keeps it (white-box): the entities its entries hold, and of
   those the ones whose entry is not the newest tick's row, which the base's row stands for (8.4). */
static void made_sets(esim_world *w, esim_peer *p, esim_rpeer *rp)
{
	const kpnp_srv_slot *x = kpnp_srv_find(w->s, p->cid);
	const kpnp_tickstore *ts = kpnp_srv_ticks(w->s);
	kpnp_session_snap_counts made;
	kpnp_tickstore_snap s;
	uint64_t n;
	size_t i;

	if (x == NULL || x->conn.sess == NULL || ts == NULL) {
		return;
	}
	kpnp_session_snap_tx_counts(x->conn.sess, &made);
	n = made.made;
	if (kpnp_tickstore_get(ts, (size_t)(x - w->s->slot), kpnp_snap_num_of(n), &s) != KPNP_OK) {
		return;
	}
	memset(pres_set(w->repl, rp, n, false), 0, 2u * (w->repl->edicts / 8u + 1u));
	rp->pnum[n % ESIM_REPL_PRES] = n;
	for (i = 0u; i < s.count; i++) {
		kpnp_tickstore_ref row;
		uint32_t e = s.entries[i].e.v;

		if (e == 0u || e >= w->repl->edicts) {
			continue;
		}
		set_bit(pres_set(w->repl, rp, n, false), e);
		if (kpnp_tickstore_row_of(ts, s.entries[i].e, &row) != KPNP_OK || !kpnp_tickstore_ref_eq(s.entries[i].ref, row)) {
			set_bit(pres_set(w->repl, rp, n, true), e);
		}
	}
}

/* Whether the snapshot just made had its parts full: a record held back, at as many parts as the client's max_parts or
   a snapshot with a base allow (the encoder's counts since the snapshot before). It cannot see the room left in the
   last part, so a snapshot that held a record at its most parts is full whether or not a removal would have fitted. */
static bool made_full(esim_world *w, const esim_rpeer *rp)
{
	esim_repl *r = w->repl;
	kpnp_snapenc_stats st;
	uint64_t cap = rp->lim.max_parts < KPNP_SNAPENC_BASE_PARTS ? rp->lim.max_parts : KPNP_SNAPENC_BASE_PARTS;
	bool full;

	if (w->s->enc == NULL) {
		return false;
	}
	memset(&st, 0, sizeof st);
	kpnp_snapenc_stats_get(w->s->enc, &st);
	full = st.held != r->enc_held && st.parts - r->enc_parts >= cap;
	r->enc_parts = st.parts;
	r->enc_held = st.held;
	return full;
}

/* What the snapshot just made leaves of the encoder and the store: whether its parts were full, and the entities its
   entries hold. */
static void made_note(esim_world *w, esim_peer *p, esim_rpeer *rp, esim_made *m)
{
	m->held = 0u;
	m->full = made_full(w, rp);
	made_sets(w, p, rp);
}

void esim_repl_record_made(esim_world *w, esim_peer *p, const kpnp_view *v)
{
	esim_repl *r = w->repl;
	esim_rpeer *rp = &r->peer[p->index];
	esim_made *m = &rp->made[r->tick % ESIM_REPL_RING];
	size_t k;

	if (w->judge_off) {
		return; /* only the judge reads the made views */
	}
	m->serial = p->sent.levels;
	m->gen = r->gen;
	m->tick = r->tick;
	m->prev_tick = rp->last_tick;
	m->player = digest_row(r, KC_PLAYER, KC_PLAYER + 1u, v->player_row);
	m->input = v->input_applied.v;
	made_note(w, p, rp, m);
	memset(m->vis, 0, r->edicts / 8u + 1u);
	for (k = 0u; k < v->visible_count; k++) {
		uint32_t e = (uint32_t)v->visible[k].v;

		m->vis[e / 8u] = (uint8_t)(m->vis[e / 8u] | (1u << (e % 8u)));
	}
	rp->last_tick = r->tick;
}

static const esim_made *made_of(const esim_rpeer *rp, uint64_t serial, uint64_t tick)
{
	const esim_made *m = &rp->made[tick % ESIM_REPL_RING];

	return m->serial == serial && m->tick == tick ? m : NULL;
}

void esim_repl_client_level(esim_world *w, esim_peer *p)
{
	esim_repl *r = w->repl;
	esim_rpeer *rp = &r->peer[p->index];
	uint32_t k;

	for (k = 0u; k < ESIM_REPL_SLOTS; k++) {
		rp->slot[k].num = 0u;
	}
	rp->prev_num = 0u;
	rp->late_class = false;
	rp->late_shown = false;
	rp->late_table = false;
	rp->late_sets = 0u;
	memset(rp->run, 0, r->edicts * sizeof *rp->run);
	memset(rp->last_run, 0, r->edicts * sizeof *rp->last_run);
	memset(rp->streak, 0, r->edicts * sizeof *rp->streak);
	memset(rp->unset, 0, r->edicts * sizeof *rp->unset);
}

/* ---- a held snapshot's rows ---- */

/* The class of entity e in a held snapshot's row (class cls, unpacked into v) and the digests of its fresh values,
   into the base's arrays or the judged snapshot's. */
static void note_row(esim_repl *r, bool base, uint32_t e, uint32_t cls, const kpnp_wval *v)
{
	const kref_class *c = &r->profile->ref[KC_ENTITY];
	uint64_t *f = base ? r->fvb : r->fvn;
	uint32_t k;

	(base ? r->cb : r->cn)[e] = cls;
	for (k = 0u; k < r->nfresh; k++) {
		const uint32_t ix = r->fresh_ix[k];

		f[(size_t)e * r->nfresh + k] = mix_value(FNV_BASIS, &c->field[ix], v[ix].v, v[ix].bytes.p, v[ix].bytes.n);
	}
}

/* The digests of held snapshot s: a base's into r->db, the judged snapshot's into r->dn with its "event"s into
   r->evn and its player's into r->dplayer. False (a breach recorded) when a row cannot be read. */
static bool held_digests(esim_world *w, esim_peer *p, const kpnp_snapdec_snap *s, bool base)
{
	esim_repl *r = w->repl;
	const kpnp_rec_ctx *ctx = kpnp_session_decl_rec_ctx(p->c->conn.sess);
	kpnp_wval v[KPNP_CLASS_MAX_FIELDS];
	uint64_t *d = base ? r->db : r->dn;
	size_t i;

	memset(d, 0, r->edicts * sizeof *d);
	for (i = 0u; i <= s->count; i++) {
		kpnp_snapdec_row row;
		const kpnp_class *c;
		uint32_t e;

		if (kpnp_snapdec_row_at(s, i, &row) != KPNP_OK) {
			esim_breach(w, "%s: snapshot %" PRIu64 ": a row that cannot be read", p->cfg->name, s->number.v);
			return false;
		}
		c = ctx->class_of(ctx->user, row.cls);
		e = (uint32_t)row.entity.v;
		if (c == NULL || kpnp_rowpack_unpack(c, row.packed, v) != KPNP_OK || (e != 0u && e >= r->edicts)) {
			esim_breach(w, "%s: snapshot %" PRIu64 ": entity %u cannot be judged", p->cfg->name, s->number.v,
				(unsigned)e);
			return false;
		}
		if (e == 0u) {
			r->dplayer = base ? r->dplayer : esim_repl_digest_wvals(&r->profile->ref[KC_PLAYER], (uint32_t)row.cls.v, v);
			continue;
		}
		d[e] = esim_repl_digest_wvals(&r->profile->ref[KC_ENTITY], (uint32_t)row.cls.v, v);
		note_row(r, base, e, (uint32_t)row.cls.v, v);
		r->evn[e] = base ? r->evn[e] : row.event;
	}
	return true;
}

/* ---- the judgement ---- */

typedef struct judge {
	esim_world *w;
	esim_repl *r;
	esim_peer *p;
	esim_rpeer *rp;
	const esim_made *m;
	const esim_tickrec *t;
	uint64_t n;
	uint64_t b;
	const uint32_t *vb;        /* versions of the base; NULL: none kept */
	const esim_vslot *bslot;   /* the base's slot, whose digests are those its rows had when it was judged */
	const uint32_t *vprev;     /* of the snapshot completed before; NULL: none */
	const uint64_t *dprev;     /* the digests of its rows; NULL: none */
	uint32_t *vn;
	uint64_t fresh;
	uint64_t held;
	bool steady;               /* the lab's steady window is open */
} judge;

static const esim_vslot *slot_of(const esim_rpeer *rp, uint64_t num)
{
	const esim_vslot *v = &rp->slot[num % ESIM_REPL_SLOTS];

	return num != 0u && v->num == num ? v : NULL;
}

/* 16: the greatest "event" of e in the ticks after prev up to the snapshot's tick (prev 0: that tick only), 0 when it
   had none, and in *newest the event of the latest of those ticks that had one; *whole is false when a tick of the
   range is no longer kept. */
static uint64_t event_due(const judge *j, uint32_t e, bool *whole, uint64_t *newest)
{
	uint64_t prev = j->m->prev_tick != 0u ? j->m->prev_tick : j->m->tick - 1u;
	uint64_t greatest = 0u;
	uint64_t k;

	*whole = true;
	*newest = 0u;
	for (k = j->m->tick; k > prev; k--) {
		const esim_tickrec *t = rec_of(j->r, j->m->gen, k);

		if (t == NULL) {
			*whole = false;
			return 0u;
		}
		*newest = *newest == 0u ? t->event[e] : *newest;
		greatest = t->event[e] > greatest ? t->event[e] : greatest;
	}
	return greatest;
}

static void judge_event(judge *j, uint32_t e, bool visible)
{
	uint64_t carried = j->r->evn[e];
	bool whole = true;
	uint64_t newest = 0u;
	uint64_t due = event_due(j, e, &whole, &newest);

	if (!whole) {
		return;
	}
	if (carried != 0u && carried != due) {
		esim_breach(j->w, "%s: snapshot %" PRIu64 " entity %u carries event %" PRIu64 ", the greatest due is %" PRIu64,
			j->p->cfg->name, j->n, (unsigned)e, carried, due);
	}
	if (due != 0u && visible && j->t->late[e] == 0u) {
		j->rp->n.ev_arrived += carried == due ? 1u : 0u;
		j->rp->n.ev_lost += carried == due ? 0u : 1u;
		j->rp->n.ev_greater += carried == due && newest != due ? 1u : 0u;
	}
}

/* Whether e steps back in n against the snapshot completed before: an older version, and a row shown that differs
   (a held entity whose base shows the row the snapshot before showed does not step back). */
static bool steps_back(const judge *j, uint32_t e)
{
	return j->vprev != NULL && j->dprev != NULL && j->vprev[e] != 0u && j->vn[e] != 0u && j->vn[e] < j->vprev[e] &&
		j->dprev[e] != j->r->dn[e];
}

/* A step-back of e (header comment): its depth, and the run of fresh snapshots before it against g. */
static void judge_stepback(judge *j, uint32_t e)
{
	esim_rcount *n = &j->rp->n;
	uint64_t depth;
	uint64_t g = j->n - j->b;
	uint32_t run = j->rp->run[e] != 0u ? j->rp->run[e] : j->rp->last_run[e];
	bool released = j->b != 0u && run >= g;
	bool deep;

	if (!steps_back(j, e)) {
		return;
	}
	depth = j->vprev[e] - j->vn[e];
	deep = released && depth + 1u > g;
	n->stepbacks++;
	n->deep += deep ? 1u : 0u;
	n->protected_ += released ? 0u : 1u;
	if (deep) {
		esim_line(j->w, "%s back %" PRIu64 " entity %u depth %" PRIu64 " run %u g %" PRIu64, j->p->cfg->name, j->n,
			(unsigned)e, depth, (unsigned)run, g);
	}
}

/* The unsettled count of e (header comment), once e is judged fresh or held and its run is counted: a hold-back
   opens it; a snapshot that carries a record of e (fresh, and not as its base shows it), the first snapshot of a run
   of g fresh ones, or one that shows it absent as the tick has it closes it. A snapshot whose base already shows its
   newest row neither opens nor closes it. An entity of the late class is left out until it is shown with it. */
static void judge_unsettled(judge *j, uint32_t e, bool fresh)
{
	esim_rpeer *rp = j->rp;
	uint64_t idx = rp->n.judged + 1u;
	uint64_t g = j->b != 0u ? j->n - j->b : 1u;
	bool shown = j->r->dn[e] != 0u;
	bool taken = fresh && shown && j->r->dn[e] != j->r->db[e];
	uint64_t start;

	if (j->t->late[e] != 0u && !rp->late_shown) {
		rp->unset[e] = 0u;
		return;
	}
	if (!fresh && rp->unset[e] == 0u) {
		rp->unset[e] = idx;
	}
	if (rp->unset[e] == 0u) {
		return;
	}
	start = !fresh ? idx + 1u : (taken || !shown ? idx : idx + 1u - rp->run[e]);
	rp->n.unsettled = start - rp->unset[e] > rp->n.unsettled ? start - rp->unset[e] : rp->n.unsettled;
	if (fresh && (taken || !shown || rp->run[e] >= g)) {
		rp->unset[e] = 0u;
	}
}

/* The wait of an entity, the streak of snapshots it was held, ends with a snapshot that shows it fresh: counted by its
   length (the last place holds the longer ones). */
static void end_wait(esim_rpeer *rp, uint32_t e)
{
	uint32_t w = rp->streak[e];

	if (w != 0u) {
		rp->n.wait_hist[w < ESIM_REPL_WAITS ? w : ESIM_REPL_WAITS - 1u]++;
	}
	rp->streak[e] = 0u;
}

/* The run of fresh snapshots and the streak of held ones, once e is judged fresh or held. */
static void judge_runs(judge *j, uint32_t e, bool fresh)
{
	esim_rpeer *rp = j->rp;

	if (fresh && j->r->dn[e] != 0u) {
		rp->run[e]++;
	} else if (rp->run[e] != 0u) {
		rp->last_run[e] = rp->run[e];
		rp->run[e] = 0u;
	}
	if (fresh) {
		end_wait(rp, e);
	} else if (j->b != 0u && (j->t->late[e] == 0u || rp->late_shown)) {
		rp->streak[e]++; /* the bound counts snapshots with a base: one without leaves out the same entities */
	}
	rp->n.streak_max = rp->streak[e] > rp->n.streak_max ? rp->streak[e] : rp->n.streak_max;
}

/* The afresh counts of entity e (esim_fresh.h), in a world that marks rows: a record started afresh is counted, and
   so is each snapshot that defers one, with the entity's streak of deferrals. */
static void judge_afresh(judge *j, uint32_t e, const esim_fresh_entry *en)
{
	esim_rpeer *rp = j->rp;

	rp->n.afresh_taken += esim_fresh_taken(en) ? 1u : 0u;
	if (!esim_fresh_deferred(en)) {
		rp->afs[e] = 0u;
		return;
	}
	rp->n.afresh_deferred++;
	rp->afs[e]++;
	rp->n.afresh_streak = rp->afs[e] > rp->n.afresh_streak ? rp->afs[e] : rp->n.afresh_streak;
}

/* Whether a snapshot made for the client after the base, numbered below the one judged, did not hold entity e: the
   entity returned (8.2). A number the oracle no longer has is not counted. */
static bool returned_since(const judge *j, uint32_t e)
{
	uint64_t k;

	for (k = j->b + 1u; k < j->n && k - j->b <= ESIM_REPL_PRES; k++) {
		if (j->rp->pnum[k % ESIM_REPL_PRES] == k && !bit_of(pres_set(j->r, j->rp, k, false), e)) {
			return true;
		}
	}
	return false;
}

/* Whether the snapshot judged holds entity e as its base's row: the record was held back (8.4). */
static bool held_back(const judge *j, uint32_t e)
{
	return j->rp->pnum[j->n % ESIM_REPL_PRES] == j->n && bit_of(pres_set(j->r, j->rp, j->n, true), e);
}

/* Whether the snapshot judged shows entity e as its base's row, though the client's snapshot before did not show it:
   the client had removed (or never had) the entity, and a row older than any it has had since shows it again. */
static bool shown_again(const judge *j, uint32_t e)
{
	return held_back(j, e) && j->dprev != NULL && j->dprev[e] == 0u;
}

/* Whether the fresh values the snapshot judged shows for entity e are not the world's at the tick of its base: the
   row the server stored for the base holds newer ones. False when the oracle no longer has that tick. */
static bool older_than_base(const judge *j, uint32_t e)
{
	const esim_tickrec *t = j->bslot != NULL ? rec_of(j->r, j->bslot->gen, j->bslot->tick) : NULL;
	size_t at = (size_t)e * j->r->nfresh;
	uint32_t k;

	for (k = 0u; t != NULL && t->fresh != NULL && k < j->r->nfresh; k++) {
		if (j->r->fvn[at + k] != t->fresh[at + k]) {
			return true;
		}
	}
	return false;
}

/* The start of entity e at the client, which the snapshot judged shows (en): new to it, or shown again from the base's
   row after the client's snapshot before did not show it (stale where the world has fresh fields and the values
   shown are older than the base's row). */
static void judge_start(const judge *j, uint32_t e, const esim_fresh_entry *en)
{
	esim_rcount *n = &j->rp->n;

	n->new_entries += esim_fresh_new(en) ? 1u : 0u;
	n->steady_new += j->steady && esim_fresh_new(en) ? 1u : 0u;
	if (!shown_again(j, e)) {
		return;
	}
	n->removal_starts++;
	n->removal_stale += j->r->nfresh != 0u && older_than_base(j, e) ? 1u : 0u;
	n->removal_full += j->m->full ? 1u : 0u;
	n->removal_open += j->m->full ? 0u : 1u;
}

/* The records of an entity that returned (8.2) counted: sent, stale, or held back (where not even the removal fitted),
   and a held one that starts the entity at the client from fresh values that are not the tick's. */
static void count_returned(esim_rcount *n, const esim_fresh_entry *en, bool held, bool start)
{
	n->returned_held += held ? 1u : 0u;
	n->held_starts += held && start && !esim_fresh_current(en) ? 1u : 0u;
	n->returned_taken += held ? 0u : 1u;
	n->returned_stale += !held && esim_fresh_stale(en) ? 1u : 0u;
}

/* The entity that returned (8.2): en->returned, and for it as_base is the server's own fact (held back: where not
   even its removal fitted). An entity the tick does not hold (want 0) has no record to send: the snapshot that holds
   it holds its removal back (8.4), and it has not returned. The records sent and held back are counted, and the
   entities shown that the client's snapshot before did not show with fresh values that are not the tick's, a held
   return apart, which has its own count (held_starts). */
static void judge_returned(judge *j, uint32_t e, uint64_t want, esim_fresh_entry *en)
{
	bool held = held_back(j, e);
	bool start = j->dprev == NULL || j->dprev[e] == 0u;

	en->returned = !esim_fresh_new(en) && want != 0u && returned_since(j, e);
	en->as_base = en->returned ? held : en->as_base;
	if (en->returned) {
		count_returned(&j->rp->n, en, held, start);
	}
	j->rp->n.stale_starts += start && !held && !esim_fresh_current(en) ? 1u : 0u;
}

/* Whether entity e, which the snapshot's base holds and the world shows the client, is not in the snapshot because
   a snapshot made for the client after the base did not hold it and its record was left out: the server removed it
   (8.2, whatever the class). */
static bool removed_return(const judge *j, uint32_t e)
{
	return j->r->db[e] != 0u && returned_since(j, e);
}

/* An entity the tick holds that the snapshot removed, counted; and counted again when the client's snapshot before
   showed it: sent, and gone. */
static void count_removed(const judge *j, uint32_t e)
{
	esim_rcount *n = &j->rp->n;

	n->returned_removed++;
	n->shown_removed += j->dprev != NULL && j->dprev[e] != 0u ? 1u : 0u;
}

/* An entity neither the snapshot (dn) nor the tick (want) nor the base holds is judged by nothing: its run and wait
   close. One the tick holds and the base holds that the snapshot does not, when it returned (8.2), was removed, its
   record being left out (counted, in any world): it waits as a held entity does, its streak and its unsettled count running on, so
   that the bound applies to it. Anything else is for judge_entity to judge. */
static bool judge_unseen(judge *j, uint32_t e, uint64_t dn, uint64_t want)
{
	esim_rpeer *rp = j->rp;

	if (dn == 0u && want != 0u && removed_return(j, e)) {
		count_removed(j, e);
		judge_runs(j, e, false);
		judge_unsettled(j, e, false);
		return true;
	}
	if (want != 0u || dn != 0u || j->r->db[e] != 0u) {
		return false;
	}
	rp->run[e] = rp->last_run[e] = rp->streak[e] = 0u;
	rp->unset[e] = 0u;
	return true;
}

/* What a wrong fresh value of the entity en is compared with, for the breach. */
static const char *fresh_against(const esim_fresh_entry *en)
{
	if (esim_fresh_new(en)) {
		return "the world";
	}
	return esim_fresh_afresh(en) ? "the row shown" : "its base";
}

/* The fresh rule (esim_fresh.h) on entity e of the snapshot judged, whose row of the tick has the digest want: the
   entities new to the client are counted, and where the class has fresh fields each fresh value must be the world's
   at the snapshot's tick for a new one; for one that stays, the base's, or in a world that marks rows afresh, the
   values of the tick of the row shown. A wrong value is a breach naming the entity and the field. */
static void judge_fresh(judge *j, uint32_t e, uint64_t want)
{
	const esim_repl *r = j->r;
	const size_t at = (size_t)e * r->nfresh;
	esim_fresh_entry en;
	uint32_t wrong;

	if (r->dn[e] == 0u) {
		return;
	}
	memset(&en, 0, sizeof en);
	en.nfresh = r->nfresh;
	en.in_base = r->db[e] != 0u;
	en.cls = r->cn[e];
	en.base_cls = r->cb[e];
	en.marked = r->mark != NULL;
	en.as_base = r->dn[e] == r->db[e];
	en.as_tick = r->dn[e] == want;
	judge_start(j, e, &en);
	if (r->nfresh == 0u) {
		return;
	}
	en.held = r->fvn + at;
	en.base = r->fvb + at;
	en.world = j->t->fresh + at;
	judge_returned(j, e, want, &en);
	j->rp->n.fresh_entries += esim_fresh_new(&en) ? 1u : 0u;
	if (en.marked) {
		judge_afresh(j, e, &en);
	}
	wrong = esim_fresh_wrong(&en);
	if (wrong != ESIM_FRESH_NONE) {
		esim_breach(j->w, "%s: snapshot %" PRIu64 " entity %u: fresh field %s is not %s's", j->p->cfg->name, j->n,
			(unsigned)e, r->profile->ref[KC_ENTITY].field[r->fresh_ix[wrong]].name,
			fresh_against(&en));
	}
}

/* Fresh, held or a breach; then the versions, the run, the streak and "event". */
static void judge_entity(judge *j, uint32_t e)
{
	esim_rpeer *rp = j->rp;
	bool visible = bit_of(j->m->vis, e);
	uint64_t want = visible ? j->t->digest[e] : 0u;
	uint64_t dn = j->r->dn[e];
	bool fresh = dn == want;

	j->vn[e] = 0u;
	if (judge_unseen(j, e, dn, want)) {
		return;
	}
	if (!fresh && dn != j->r->db[e]) {
		esim_breach(j->w, "%s: snapshot %" PRIu64 " entity %u is neither the tick's (%s) nor its base's (%s)",
			j->p->cfg->name, j->n, (unsigned)e, visible ? "visible" : "not visible", j->r->db[e] != 0u ? "held" : "absent");
		rp->run[e] = rp->streak[e] = 0u;
		rp->unset[e] = 0u;
		return;
	}
	if (dn != 0u) {
		j->vn[e] = fresh ? (uint32_t)j->n : (j->vb != NULL ? j->vb[e] : 0u);
	}
	j->fresh += fresh ? 1u : 0u;
	j->held += fresh ? 0u : 1u;
	judge_fresh(j, e, want);
	judge_stepback(j, e);
	judge_runs(j, e, fresh);
	judge_unsettled(j, e, fresh);
	if (dn != 0u) {
		judge_event(j, e, visible);
	}
}

/* Measure 2: the first snapshot after the client's CLASS event of the late class that shows every entity of the
   class in the made view with it, fresh. */
static void judge_late(judge *j)
{
	esim_rpeer *rp = j->rp;
	uint32_t late = 0u;
	uint32_t e;

	if (!rp->late_class || rp->late_shown) {
		return;
	}
	for (e = 1u; e < j->r->edicts; e++) {
		if (j->t->late[e] != 0u && bit_of(j->m->vis, e)) {
			late++;
			if (j->r->dn[e] != j->t->digest[e]) {
				return;
			}
		}
	}
	if (late != 0u) {
		rp->late_shown = true;
		rp->n.late_after = rp->n.judged - rp->late_class_at;
		esim_line(j->w, "%s late class shown %" PRIu64 " snapshots after its CLASS event, which came %" PRIu64
			" us after the declaring call", j->p->cfg->name, rp->n.late_after, rp->late_class_t - j->r->late_at);
	}
}

/* ---- around the judgement ---- */

/* The snapshots the client holds at once, looked at below n (8.3: history above 32 is kept at 32). */
static void judge_kept(esim_peer *p, esim_rpeer *rp, uint64_t n)
{
	kpnp_snapdec_snap s;
	uint64_t held = 0u;
	uint64_t k;

	if (rp->lim.history <= ESIM_REPL_SLOTS) {
		return;
	}
	for (k = n > KEPT_LOOK ? n - KEPT_LOOK : 1u; k <= n; k++) {
		held += kpnp_session_snap_rx_get(p->c->conn.sess, kpnp_snap_num_of(k), &s) == KPNP_OK ? 1u : 0u;
	}
	rp->n.kept_max = held > rp->n.kept_max ? held : rp->n.kept_max;
}

kpnp_result esim_repl_read(esim_world *w, const esim_peer *p, kpnp_snap_num n, kpnp_rows_out *out, bool timed)
{
	esim_repl *r = w->repl;
	kpnp_result res;

	memset(out, 0, sizeof *out);
	out->size = (uint32_t)sizeof *out;
	out->player_row = &r->rb.player;
	out->entities = r->rb.ents;
	out->class_of = r->rb.cls;
	out->rows = r->rb.rows;
	out->row_stride = ESIM_REPL_STRIDE;
	out->capacity = r->edicts;
	if (!timed) {
		return kpnp_client_snapshot_read(p->c, n, out);
	}
	ESIM_TIMED(w, ESIM_PH_C_READ, p->index, res = kpnp_client_snapshot_read(p->c, n, out));
	return res;
}

/* The public read: as many entities as the event gave; where "read" names the client, the same digests as the
   rows it holds. */
static void judge_read(esim_world *w, esim_peer *p, const kpnp_client_event *ev)
{
	esim_repl *r = w->repl;
	kpnp_rows_out out;
	kpnp_result res = esim_repl_read(w, p, ev->u.snapshot.number, &out, p->cfg->fps == 0u);
	size_t i;

	if (res != KPNP_OK || out.count != ev->u.snapshot.entities) {
		esim_breach(w, "%s: the read of snapshot %" PRIu64 " gave %d and %zu entities, the event %zu", p->cfg->name,
			ev->u.snapshot.number.v, (int)res, out.count, ev->u.snapshot.entities);
		return;
	}
	if (p->index >= r->cfg->read) {
		return;
	}
	r->peer[p->index].n.read++;
	if (digest_row(r, KC_PLAYER, (uint32_t)out.player_class.v, &r->rb.player) != r->dplayer) {
		esim_breach(w, "%s: snapshot %" PRIu64 ": the player read is not the player held", p->cfg->name,
			ev->u.snapshot.number.v);
	}
	for (i = 0u; i < out.count; i++) {
		uint32_t e = (uint32_t)r->rb.ents[i].v;

		if (r->rb.cls[i].v == KC_ENTITY + 1u && (e >= r->edicts ||
			digest_row(r, KC_ENTITY, KC_ENTITY + 1u, r->rb.rows + i * ESIM_REPL_STRIDE) != r->dn[e])) {
			esim_breach(w, "%s: snapshot %" PRIu64 ": entity %u read is not the row held", p->cfg->name,
				ev->u.snapshot.number.v, (unsigned)e);
			return;
		}
	}
}

/* What the snapshot's base and number say: g, a first snapshot of a level with a base, numbers that fall. */
static void judge_numbers(judge *j)
{
	esim_rcount *n = &j->rp->n;

	if (j->b != 0u && j->n - j->b > n->g_max) {
		n->g_max = j->n - j->b;
	}
	if (j->rp->prev_num == 0u && j->rp->level > 1u && j->b != 0u) {
		n->first_based++;
	}
	if (j->n <= j->rp->last_num) {
		esim_breach(j->w, "%s: snapshot %" PRIu64 " after %" PRIu64 ": the numbers do not rise", j->p->cfg->name, j->n,
			j->rp->last_num);
	}
	if (j->b == 0u && j->r->link_at != 0u && j->rp->prev_num != 0u) {
		if (j->rp->nobase_link != j->r->link_at) {
			j->rp->nobase_link = j->r->link_at;
			n->nobase_after = 0u;
		}
		n->nobase_after++;
	}
}

/* The made view, the tick's record and the slots the judgement needs: false (a breach recorded) when the made view
   or the tick is missing. */
static bool judge_open(judge *j, const kpnp_snapdec_snap *sn)
{
	esim_vslot *vs = &j->rp->slot[j->n % ESIM_REPL_SLOTS];
	const esim_vslot *prev = slot_of(j->rp, j->rp->prev_num);
	const esim_vslot *base = slot_of(j->rp, j->b);

	j->m = made_of(j->rp, j->rp->level, sn->tick.v);
	j->t = j->m != NULL ? rec_of(j->r, j->m->gen, j->m->tick) : NULL;
	if (j->t == NULL) {
		esim_breach(j->w, "%s: snapshot %" PRIu64 " of tick %" PRIu64 ": no record of the view made", j->p->cfg->name,
			j->n, sn->tick.v);
		return false;
	}
	j->vb = base != NULL ? base->ver : NULL;
	j->bslot = base;
	j->rp->n.nover += j->b != 0u && base == NULL ? 1u : 0u;
	j->vprev = prev != NULL ? prev->ver : NULL;
	j->dprev = prev != NULL ? prev->dig : NULL;
	j->vn = vs->ver;
	vs->num = 0u; /* the slot is rewritten; a base or the snapshot before is never in it (SLOTS above 33) */
	if (j->r->tick >= sn->tick.v && j->r->gen == j->m->gen && j->r->tick - sn->tick.v + 1u > j->r->ring_max) {
		j->r->ring_max = j->r->tick - sn->tick.v + 1u;
	}
	return true;
}

/* The base's digests, classes and fresh values: those the oracle kept when it judged the base, else those of the base
   the session holds. False (a breach recorded) when it is held by neither. */
static bool judge_base(judge *j, const kpnp_snapdec_snap *sn)
{
	esim_repl *r = j->r;
	kpnp_snapdec_snap sb;

	memset(r->db, 0, r->edicts * sizeof *r->db);
	if (j->bslot != NULL) {
		memcpy(r->db, j->bslot->dig, r->edicts * sizeof *r->db);
		memcpy(r->cb, j->bslot->cls, r->edicts * sizeof *r->cb);
		if (r->nfresh != 0u) {
			memcpy(r->fvb, j->bslot->fval, (size_t)r->edicts * r->nfresh * sizeof *r->fvb);
		}
	} else if (j->b != 0u && (kpnp_session_snap_rx_get(j->p->c->conn.sess, sn->base, &sb) != KPNP_OK ||
		!held_digests(j->w, j->p, &sb, true))) {
		esim_breach(j->w, "%s: snapshot %" PRIu64 ": its base %" PRIu64 " is not held", j->p->cfg->name, j->n, j->b);
		return false;
	}
	return true;
}

static bool judge_rows(judge *j, const kpnp_snapdec_snap *sn)
{
	uint32_t e;

	if (!held_digests(j->w, j->p, sn, false) || !judge_base(j, sn)) {
		return false;
	}
	if (j->r->dplayer != j->m->player) {
		esim_breach(j->w, "%s: snapshot %" PRIu64 ": the player is not the tick's (8.4: never held back)",
			j->p->cfg->name, j->n);
	}
	for (e = (uint32_t)j->rp->lim.max_entities; e < j->r->edicts; e++) {
		j->rp->n.above_max += j->r->dn[e] != 0u ? 1u : 0u;
	}
	return true;
}

/* What the server made n of (white-box: the engine's command and the encoder's count): its "input" is the newest
   command applied when it was made (10), and it shows no more entities as its base has them than were held back
   (8.4: a snapshot of which a part is missing is never shown). */
static void judge_made(judge *j, const kpnp_snapdec_snap *sn)
{
	if (sn->input.v != j->m->input) {
		esim_breach(j->w, "%s: snapshot %" PRIu64 " gives input %" PRIu64 ", the engine had applied %" PRIu64 " (10)",
			j->p->cfg->name, j->n, sn->input.v, j->m->input);
	}
	if (j->held > j->m->held) {
		esim_breach(j->w, "%s: snapshot %" PRIu64 " shows %" PRIu64 " entities as its base has them, %" PRIu64
			" held back (8.4)", j->p->cfg->name, j->n, j->held, j->m->held);
	}
}

/* The slot of the snapshot judged: its digests, classes and fresh values. */
static void slot_save(const esim_repl *r, esim_vslot *vs)
{
	memcpy(vs->dig, r->dn, r->edicts * sizeof *vs->dig);
	memcpy(vs->cls, r->cn, r->edicts * sizeof *vs->cls);
	if (r->nfresh != 0u) {
		memcpy(vs->fval, r->fvn, (size_t)r->edicts * r->nfresh * sizeof *vs->fval);
	}
}

/* What the snapshot judged adds to the counts: its entities fresh and held, and the entities it lacks that its base
   holds (the most in one snapshot). */
static void judge_tally(const judge *j)
{
	esim_rcount *n = &j->rp->n;
	uint64_t gone = 0u;
	uint32_t e;

	n->judged++;
	n->steady_judged += j->steady ? 1u : 0u;
	n->fresh += j->fresh;
	n->held += j->held;
	for (e = 1u; e < j->r->edicts; e++) {
		gone += j->r->dn[e] == 0u && j->r->db[e] != 0u ? 1u : 0u;
	}
	n->gone_max = gone > n->gone_max ? gone : n->gone_max;
}

static void judge_close(judge *j, const kpnp_snapdec_snap *sn)
{
	esim_rpeer *rp = j->rp;
	esim_vslot *vs = &rp->slot[j->n % ESIM_REPL_SLOTS];

	vs->num = j->n;
	slot_save(j->r, vs);
	vs->gen = j->m->gen;
	vs->tick = sn->tick.v;
	judge_tally(j);
	rp->prev_num = j->n;
	rp->last_num = j->n;
	esim_line(j->w, "%s judged %" PRIu64 " base %" PRIu64 " level %" PRIu64 " fresh %" PRIu64 " held %" PRIu64
		" back %" PRIu64 " streak %" PRIu64 " ev %" PRIu64 "/%" PRIu64, j->p->cfg->name, j->n, j->b, rp->level,
		j->fresh, j->held, rp->n.stepbacks, rp->n.streak_max, rp->n.ev_arrived, rp->n.ev_lost);
}

void esim_repl_judge(esim_world *w, esim_peer *p, const kpnp_client_event *ev)
{
	judge j;
	kpnp_snapdec_snap sn;
	uint32_t e;

	memset(&j, 0, sizeof j);
	j.w = w;
	j.r = w->repl;
	j.p = p;
	j.rp = &w->repl->peer[p->index];
	j.n = ev->u.snapshot.number.v;
	j.steady = esim_lab_steady(w);
	if (kpnp_session_snap_rx_get(p->c->conn.sess, ev->u.snapshot.number, &sn) != KPNP_OK) {
		esim_breach(w, "%s: snapshot %" PRIu64 " of its event is not held", p->cfg->name, j.n);
		return;
	}
	j.b = sn.base.v;
	if (!judge_open(&j, &sn) || !judge_rows(&j, &sn)) {
		return;
	}
	judge_read(w, p, ev);
	judge_numbers(&j);
	for (e = 1u; e < j.r->edicts; e++) {
		judge_entity(&j, e);
	}
	judge_late(&j);
	judge_made(&j, &sn);
	judge_kept(p, j.rp, j.n);
	judge_close(&j, &sn);
	if (p->index == 0u) {
		esim_repl_dump_snap(w, p, j.n, j.b);
	}
}
