/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The engines of the synthetic world (esim_repl.h): setting it up and down, the levels, the server's engine at each
   tick (the world, the snapshots and the sound EVENTs), the clients' commands, the events each side takes, and the
   steps "link", "lateclass" and "latetable". */

#include "esim_repl.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

#include "endpoint/kpnp_server_impl.h"
#include "esim_lab.h"
#include "sm/kpnp_snapenc.h"
#include "sm/kpnp_tickstore.h"

#define SOUND_CLASS 3u           /* the profile's kp.sound */
#define LATE_EVERY 5u            /* every entity whose number is a multiple of this takes the late class */
#define TE_MESSAGE 4u            /* protocol 32's temporary entity message */
#define TE_EXPLOSION 5u          /* ... and its explosion effect */

static kc_profile g_profile;

/* ---- setting up ---- */

static void *zalloc(size_t n, size_t size, bool *ok)
{
	void *p = calloc(n == 0u ? 1u : n, size);

	*ok = *ok && p != NULL;
	return p;
}

static kpnp_test_alloc *alloc_new(bool *ok)
{
	kpnp_test_alloc *a = zalloc(1u, sizeof *a, ok);

	if (a != NULL) {
		kpnp_test_alloc_init(a, 0u, 0u);
	}
	return a;
}

/* The allocators of one side: the lab's counting one when it asks (esim_world.plain_alloc), else the test adapter. */
static void side_alloc(const esim_world *w, kpnp_test_alloc **test, lab_alloc **plain, bool *ok)
{
	if (!w->plain_alloc) {
		*test = alloc_new(ok);
		return;
	}
	*plain = zalloc(1u, sizeof **plain, ok);
	if (*plain != NULL) {
		lab_alloc_init(*plain);
	}
}

static const kpnp_allocator *side_port(kpnp_test_alloc *test, lab_alloc *plain)
{
	return plain != NULL ? &plain->port : &test->port;
}

void esim_repl_mem(const esim_world *w, uint32_t peer, size_t *live, size_t *peak)
{
	const esim_repl *r = w->repl;
	const kpnp_test_alloc *t = w->alloc;
	const lab_alloc *p = NULL;

	*live = 0u;
	*peak = 0u;
	if (r != NULL && peer == ESIM_LAB_SERVER) {
		t = r->salloc;
		p = r->splain;
	} else if (r != NULL && peer < w->sc->npeers) {
		t = r->peer[peer].alloc;
		p = r->peer[peer].plain;
	} else if (r != NULL) {
		return;
	}
	*live = p != NULL ? p->live_bytes : (t != NULL ? t->live_bytes : 0u);
	*peak = p != NULL ? p->peak_bytes : (t != NULL ? t->peak_bytes : 0u);
}

/* The bytes live in a side's allocator. */
static size_t live_of(const esim_world *w, uint32_t peer)
{
	size_t live;
	size_t peak;

	esim_repl_mem(w, peer, &live, &peak);
	return live;
}

/* The client's stated limits: the simulator's, with what its line gives. */
static void peer_limits(const esim_world *w, const esim_peer_cfg *c, kpnp_limits *l)
{
	*l = w->clim;
	l->history = c->history != 0u ? c->history : l->history;
	l->max_parts = c->max_parts != 0u ? c->max_parts : l->max_parts;
	l->mtu = c->mtu != 0u ? c->mtu : l->mtu;
	l->max_entities = c->max_entities != 0u ? c->max_entities : l->max_entities;
	l->rate = c->rate != 0u ? kpnp_rate_of(c->rate) : l->rate;
	l->snap_interval = c->snap_ticks != 0u ? kpnp_dur_of(c->snap_ticks * w->repl->tick_us) : l->snap_interval;
}

/* The slot's class and fresh-value arrays (the fresh values only where the entity class has fresh fields). */
static bool slot_fresh_create(const esim_repl *r, esim_vslot *v)
{
	bool ok = true;

	v->cls = zalloc(r->edicts, sizeof *v->cls, &ok);
	v->fval = r->nfresh != 0u ? zalloc((size_t)r->edicts * r->nfresh, sizeof *v->fval, &ok) : NULL;
	return ok;
}

static bool peer_create(esim_world *w, esim_repl *r, uint32_t i)
{
	esim_rpeer *rp = &r->peer[i];
	size_t bits = r->edicts / 8u + 1u;
	bool ok = true;
	uint32_t k;

	side_alloc(w, &rp->alloc, &rp->plain, &ok);
	peer_limits(w, &w->sc->peer[i], &rp->lim);
	rp->unrel_seen = zalloc((size_t)ESIM_REPL_RING * bits, 1u, &ok);
	rp->unrel_tick = zalloc(ESIM_REPL_RING, sizeof *rp->unrel_tick, &ok);
	rp->run = zalloc(r->edicts, sizeof *rp->run, &ok);
	rp->last_run = zalloc(r->edicts, sizeof *rp->last_run, &ok);
	rp->streak = zalloc(r->edicts, sizeof *rp->streak, &ok);
	rp->unset = zalloc(r->edicts, sizeof *rp->unset, &ok);
	rp->afs = zalloc(r->edicts, sizeof *rp->afs, &ok);
	rp->pres = zalloc((size_t)ESIM_REPL_PRES * 2u * bits, 1u, &ok);
	for (k = 0u; k < ESIM_REPL_SLOTS; k++) {
		rp->slot[k].ver = zalloc(r->edicts, sizeof *rp->slot[k].ver, &ok);
		rp->slot[k].dig = zalloc(r->edicts, sizeof *rp->slot[k].dig, &ok);
		ok = ok && slot_fresh_create(r, &rp->slot[k]);
	}
	for (k = 0u; k < ESIM_REPL_RING; k++) {
		rp->made[k].vis = zalloc(bits, 1u, &ok);
	}
	return ok;
}

/* The fresh fields of the entity class, which the judge leaves out of its digests and follows apart (esim_fresh.h),
   and what it keeps for them: false when the class has more than the judge follows or memory is short. */
static bool fresh_create(esim_repl *r)
{
	const kref_class *c = &r->profile->ref[KC_ENTITY];
	size_t cells;
	bool ok = true;
	uint32_t i;
	uint32_t k;

	for (i = 0u; i < c->field_count; i++) {
		if ((c->field[i].flags & KPNP_FIELD_FRESH) == 0u) {
			continue;
		}
		if (r->nfresh == ESIM_REPL_FRESH_MAX) {
			return false;
		}
		r->fresh_ix[r->nfresh++] = i;
	}
	cells = (size_t)r->edicts * r->nfresh;
	r->cn = zalloc(r->edicts, sizeof *r->cn, &ok);
	r->cb = zalloc(r->edicts, sizeof *r->cb, &ok);
	r->fvn = r->nfresh != 0u ? zalloc(cells, sizeof *r->fvn, &ok) : NULL;
	r->fvb = r->nfresh != 0u ? zalloc(cells, sizeof *r->fvb, &ok) : NULL;
	for (k = 0u; k < ESIM_REPL_RING; k++) {
		r->rec[k].fresh = r->nfresh != 0u ? zalloc(cells, sizeof *r->rec[k].fresh, &ok) : NULL;
	}
	return ok;
}

static bool oracle_create(esim_repl *r)
{
	size_t e = r->edicts;
	bool ok = true;
	uint32_t k;

	r->cls = zalloc(e, sizeof *r->cls, &ok);
	if (r->cfg->afresh != 0u) {
		r->mark = zalloc(e, 1u, &ok);
		r->prev_old = zalloc(e * 3u, sizeof *r->prev_old, &ok);
		r->prev_cls = zalloc(e, sizeof *r->prev_cls, &ok);
	}
	r->cut = zalloc(e, sizeof *r->cut, &ok);
	r->dn = zalloc(e, sizeof *r->dn, &ok);
	r->db = zalloc(e, sizeof *r->db, &ok);
	r->evn = zalloc(e, sizeof *r->evn, &ok);
	r->rb.rows = zalloc(e, ESIM_REPL_STRIDE, &ok);
	r->rb.ents = zalloc(e, sizeof *r->rb.ents, &ok);
	r->rb.cls = zalloc(e, sizeof *r->rb.cls, &ok);
	for (k = 0u; k < ESIM_REPL_RING; k++) {
		r->rec[k].digest = zalloc(e, sizeof *r->rec[k].digest, &ok);
		r->rec[k].event = zalloc(e, 1u, &ok);
		r->rec[k].late = zalloc(e, 1u, &ok);
	}
	ok = ok && fresh_create(r);
	r->map = kref_map_create(e, KC_MAX_FIELDS, e * 2u * GS_BYTES_CAP + 4096u);
	r->one = kref_map_create(e, KC_MAX_FIELDS, 4u * GS_BYTES_CAP + 4096u);
	return ok && r->map != NULL && r->one != NULL;
}

static bool world_create(esim_world *w, esim_repl *r)
{
	kc_world_config wc;

	memset(&wc, 0, sizeof wc);
	wc.seed = r->cfg->seed;
	wc.clients = w->sc->npeers;
	wc.present = r->cfg->present;
	wc.visible = r->cfg->visible;
	wc.edicts = r->cfg->edicts;
	wc.scene = r->cfg->scene;
	r->world = kc_world_create(&wc);
	return r->world != NULL;
}

/* The time of frame n (from 0) of a client engine at fps (4 to 1000) frames a second whose first frame was at
   frame0: n periods on, the remainder of a period carried, so that 60 frames a second are 60 and not 60.0024. */
static uint64_t frame_at(uint64_t frame0, uint64_t n, uint32_t fps)
{
	return frame0 + n * UINT64_C(1000000) / fps;
}

/* The first frame of each client engine that runs frames: after one period, and the clients' frames spread over it
   (separate programs do not draw together). */
static bool frames_start(esim_world *w)
{
	uint32_t i;
	bool ok = true;

	for (i = 0u; ok && i < w->sc->npeers; i++) {
		uint32_t fps = w->sc->peer[i].fps;

		if (fps != 0u) {
			uint64_t period = UINT64_C(1000000) / fps;
			esim_rpeer *rp = &w->repl->peer[i];

			rp->frame0 = period + period * i / w->sc->npeers;
			ok = sim_clock_push(&w->clock, rp->frame0, SIM_EV_APP, i + 1u, 0u);
		}
	}
	return ok;
}

/* The profile every world of the process plays: with the options of the world's keys, and the level stating its
   entity numbers as its capacity for "count tight". */
static void profile_init(const esim_world_cfg *c)
{
	kc_profile_init_opts(&g_profile, c->fresh != 0u ? KC_OPT_FRESH_OLD_ORIGIN : 0u);
	g_profile.level.entity_capacity = c->tight != 0u ? c->edicts : 0u;
}

bool esim_repl_create(esim_world *w)
{
	esim_repl *r;
	bool ok = true;
	uint32_t i;

	if (w->sc->world.on == 0u) {
		return true;
	}
	profile_init(&w->sc->world);
	r = zalloc(1u, sizeof *r, &ok);
	if (r == NULL) {
		return false;
	}
	w->repl = r;
	r->cfg = &w->sc->world;
	r->profile = &g_profile;
	r->edicts = r->cfg->edicts;
	r->clients = w->sc->npeers;
	r->tick_us = g_profile.level.tick_len.v;
	r->stop_at = w->sc->run_until > r->cfg->settle ? w->sc->run_until - r->cfg->settle : 0u;
	r->per_min = UINT64_MAX;
	side_alloc(w, &r->salloc, &r->splain, &ok);
	r->peer = zalloc(w->sc->npeers, sizeof *r->peer, &ok);
	ok = ok && world_create(w, r) && oracle_create(r);
	for (i = 0u; ok && i < w->sc->npeers; i++) {
		ok = w->sc->peer[i].kind == ESIM_PEER_KPNP && peer_create(w, r, i);
	}
	if (ok && r->cfg->dump != 0u && !w->due_only) { /* the run that keeps every probe writes the chain */
		esim_repl_dump_open(w);
	}
	return ok && sim_clock_push(&w->clock, r->tick_us, SIM_EV_APP, 0u, 0u) && frames_start(w);
}

static void plain_end(esim_world *w, lab_alloc *a, const char *whose)
{
	if (a != NULL && a->live_bytes != 0u) {
		esim_breach(w, "memory left at the end by %s: %llu bytes", whose, (unsigned long long)a->live_bytes);
	}
	free(a);
}

static void alloc_end(esim_world *w, kpnp_test_alloc *a, const char *whose)
{
	if (a == NULL) {
		return;
	}
	if (!kpnp_test_alloc_clean(a)) {
		char text[128];

		kpnp_test_alloc_describe(a, text, sizeof text);
		esim_breach(w, "memory left at the end by %s: %s", whose, text);
	}
	(void)kpnp_test_alloc_drain(a);
	free(a);
}

static void peer_free(esim_world *w, esim_rpeer *rp, const char *name)
{
	uint32_t k;

	alloc_end(w, rp->alloc, name);
	plain_end(w, rp->plain, name);
	free(rp->unrel_seen);
	free(rp->unrel_tick);
	free(rp->run);
	free(rp->last_run);
	free(rp->streak);
	free(rp->unset);
	free(rp->afs);
	free(rp->pres);
	for (k = 0u; k < ESIM_REPL_SLOTS; k++) {
		free(rp->slot[k].ver);
		free(rp->slot[k].dig);
		free(rp->slot[k].cls);
		free(rp->slot[k].fval);
	}
	for (k = 0u; k < ESIM_REPL_RING; k++) {
		free(rp->made[k].vis);
	}
}

static void oracle_free(esim_repl *r)
{
	uint32_t k;

	free(r->cls);
	free(r->mark);
	free(r->prev_old);
	free(r->prev_cls);
	free(r->cut);
	free(r->dn);
	free(r->db);
	free(r->evn);
	free(r->cn);
	free(r->cb);
	free(r->fvn);
	free(r->fvb);
	free(r->rb.rows);
	free(r->rb.ents);
	free(r->rb.cls);
	for (k = 0u; k < ESIM_REPL_RING; k++) {
		free(r->rec[k].digest);
		free(r->rec[k].event);
		free(r->rec[k].late);
		free(r->rec[k].fresh);
	}
	kref_map_destroy(r->map);
	kref_map_destroy(r->one);
}

void esim_repl_destroy(esim_world *w)
{
	esim_repl *r = w->repl;
	uint32_t i;

	if (r == NULL) {
		return;
	}
	esim_repl_dump_close(w);
	alloc_end(w, r->salloc, "the server");
	plain_end(w, r->splain, "the server");
	for (i = 0u; r->peer != NULL && i < w->sc->npeers; i++) {
		peer_free(w, &r->peer[i], w->sc->peer[i].name);
	}
	free(r->peer);
	oracle_free(r);
	kc_world_destroy(r->world);
	free(r);
	w->repl = NULL;
}

void esim_repl_server_config(esim_world *w, kpnp_server_config *cfg)
{
	if (w->repl != NULL) {
		cfg->alloc = side_port(w->repl->salloc, w->repl->splain);
		cfg->level_arena_budget = 0u; /* the library's default: the classic level's declarations */
		cfg->tick_store_budget = (size_t)w->repl->cfg->store;
	}
}

void esim_repl_client_config(esim_world *w, esim_peer *p, kpnp_client_config *cfg)
{
	if (w->repl != NULL) {
		esim_rpeer *rp = &w->repl->peer[p->index];

		cfg->alloc = side_port(rp->alloc, rp->plain);
		cfg->limits = &rp->lim;
		cfg->level_arena_budget = 0u; /* the library's default: the classic decoder at the stated history */
	}
}

kpnp_result esim_repl_client_bind(esim_world *w, esim_peer *p)
{
	return kc_client_bind(w->repl->profile, p->c);
}

kpnp_entity esim_repl_player(const esim_world *w, const esim_peer *p)
{
	return kpnp_entity_of(w->repl != NULL ? kc_player_entity(p->index) : 1u);
}

/* ---- levels ---- */

/* Entities 1 to "baselines" that the world holds now are given a baseline of their row (8.5). */
static void give_baselines(esim_world *w, esim_repl *r)
{
	uint32_t e;

	for (e = 1u; e <= r->cfg->baselines && e < r->edicts; e++) {
		kpnp_result res;

		if (r->world->class_of[e].v == 0u) {
			continue;
		}
		ESIM_TIMED(w, ESIM_PH_S_LEVEL, ESIM_LAB_SERVER,
			res = kpnp_server_baseline(w->s, kpnp_entity_of(e), kpnp_class_id_of(KC_ENTITY + 1u),
				&r->world->stage[e].s));
		if (res != KPNP_OK) {
			esim_breach(w, "kpnp_server_baseline of entity %u gave %d", (unsigned)e, (int)res);
			return;
		}
	}
}

/* The scene's table entries (7.5), after the tables are declared: the lab's "level" phase, one call each. */
static kpnp_result level_entries(esim_world *w, const esim_repl *r)
{
	uint8_t value[KC_ENTRY_MAX]; /* holds the longest entry a table can have */
	kpnp_table_id t;
	kpnp_table_ix ix;
	size_t len;
	uint32_t k;
	kpnp_result res = KPNP_OK;

	for (k = 0u; res == KPNP_OK && kc_scene_entry(r->world, k, &t, &ix, value, sizeof value, &len); k++) {
		ESIM_TIMED(w, ESIM_PH_S_LEVEL, ESIM_LAB_SERVER,
			res = kpnp_server_table_set(w->s, t, ix, kpnp_span_of(value, len)));
	}
	return res;
}

/* The level's begin and its tables, their entries and its classes: the lab's "level" phase, one call each. */
static kpnp_result level_declare(esim_world *w, const esim_repl *r, const kpnp_level_desc *d)
{
	kpnp_result res;

	ESIM_TIMED(w, ESIM_PH_S_LEVEL, ESIM_LAB_SERVER, res = kpnp_server_level_begin(w->s, d));
	if (res == KPNP_OK) {
		ESIM_TIMED(w, ESIM_PH_S_LEVEL, ESIM_LAB_SERVER,
			res = kpnp_server_tables(w->s, r->profile->table, KC_TABLES));
	}
	if (res == KPNP_OK) {
		res = level_entries(w, r);
	}
	if (res == KPNP_OK) {
		ESIM_TIMED(w, ESIM_PH_S_LEVEL, ESIM_LAB_SERVER,
			res = kpnp_server_classes(w->s, r->profile->cls, KC_CLASSES));
	}
	return res;
}

kpnp_result esim_repl_begin_level(esim_world *w)
{
	esim_repl *r = w->repl;
	kpnp_level_desc d = r->profile->level;
	kpnp_result res;
	uint32_t i;

	if (r->gen != 0u && r->cfg->next_tick != 0u) {
		d.tick_len = kpnp_dur_of(r->cfg->next_tick);
	}
	res = level_declare(w, r, &d);
	if (res != KPNP_OK) {
		return res;
	}
	w->levels_begun++;
	r->gen++;
	r->tick = 0u;
	r->tick_us = d.tick_len.v;
	r->late_on = false;
	if (r->prev_cls != NULL) {
		memset(r->prev_cls, 0, r->edicts * sizeof *r->prev_cls); /* a level begins with no mark kept */
	}
	for (i = 0u; i < w->sc->npeers; i++) {
		r->peer[i].entered = 0u;
		r->peer[i].last_tick = 0u;
	}
	give_baselines(w, r);
	if (r->gen == 1u) {
		r->server_fixed = live_of(w, ESIM_LAB_SERVER);
	}
	return KPNP_OK;
}

/* ---- the server's engine at a tick ---- */

bool esim_repl_reliable(const esim_repl *r, uint64_t t, uint32_t e)
{
	uint64_t h = (t * UINT64_C(0x9E3779B97F4A7C15)) ^ ((uint64_t)e * UINT64_C(0xC2B2AE3D27D4EB4F)) ^ r->cfg->seed;

	return r->cfg->unreliable == 0u && ((h >> 29) & 1u) != 0u;
}

/* The class array the server's engine gives: the world's, with the late class where it is declared. */
static void classes_of_tick(esim_repl *r)
{
	uint32_t e;

	for (e = 0u; e < r->edicts; e++) {
		bool late = r->late_on && e > r->clients && e % LATE_EVERY == 0u && r->world->class_of[e].v != 0u;

		r->cls[e] = late ? kpnp_class_id_of(ESIM_REPL_LATE) : r->world->class_of[e];
	}
}

/* The client's view, its visible list cut to its max_entities, with the newest command the engine applied. */
static void view_of(esim_repl *r, const esim_peer *p, kpnp_view *v)
{
	const esim_rpeer *rp = &r->peer[p->index];
	size_t k;
	size_t n = 0u;

	kc_world_view(r->world, p->index, v);
	for (k = 0u; k < v->visible_count; k++) {
		if (v->visible[k].v < rp->lim.max_entities) {
			r->cut[n++] = v->visible[k];
		}
	}
	v->visible = r->cut;
	v->visible_count = n;
	v->input_applied.v = rp->applied;
}

/* What the encoder did for one snapshot: its parts, the records it took and held back. */
static void snapshot_work(esim_repl *r, esim_peer *p, const kpnp_snapenc_stats *a, const kpnp_snapenc_stats *b)
{
	esim_rcount *n = &r->peer[p->index].n;
	uint64_t parts = b->parts - a->parts;
	uint64_t taken = b->records_written - a->records_written;
	uint64_t held = b->held - a->held;

	n->parts_max = parts > n->parts_max ? parts : n->parts_max;
	if (n->first_bytes == 0u) {
		n->first_bytes = b->bytes_copied - a->bytes_copied; /* the record bytes of the client's first snapshot */
	}
	if (held != 0u) {
		r->per_min = taken < r->per_min ? taken : r->per_min;
		r->cand_max = taken + held > r->cand_max ? taken + held : r->cand_max;
	}
	if (held != 0u && parts == KPNP_SNAPENC_BASE_PARTS) {
		n->cap4++;
		n->cap4_held += held;
	}
}

static void make_snapshot(esim_world *w, esim_peer *p)
{
	esim_repl *r = w->repl;
	kpnp_snapenc_stats a;
	kpnp_snapenc_stats b;
	kpnp_view v;
	kpnp_result res;

	view_of(r, p, &v);
	memset(&a, 0, sizeof a);
	memset(&b, 0, sizeof b);
	kpnp_snapenc_stats_get(w->s->enc, &a);
	ESIM_TIMED(w, ESIM_PH_S_SNAP, p->index, res = kpnp_server_snapshot(w->s, p->cid, &v));
	kpnp_snapenc_stats_get(w->s->enc, &b);
	esim_line(w, "s snap %s tick %" PRIu64 " r=%d parts %" PRIu64 " held %" PRIu64, p->cfg->name, r->tick, (int)res,
		b.parts - a.parts, b.held - a.held);
	if (res == KPNP_OK) {
		esim_rpeer *rp = &r->peer[p->index];

		/* kpnp.h: the PARAM that states the interval goes before the first snapshot, and before the first after a
		   level of another tick length; the events oracle counts it as the server's */
		if (rp->told_tick != r->tick_us) {
			rp->told_tick = r->tick_us;
			p->sent.sparam++;
			p->sent.last = w->now;
		}
		esim_lab_made(w, p->index, r->tick);
		esim_repl_record_made(w, p, &v);
		rp->made[r->tick % ESIM_REPL_RING].held = b.held - a.held;
		snapshot_work(r, p, &a, &b);
		esim_lab_snapshot(w, p->index, b.parts - a.parts, b.held - a.held, rp->lim.max_parts);
	} else if (res != KPNP_E_CLOSED) {
		esim_breach(w, "%s: kpnp_server_snapshot gave %d when a snapshot was due", p->cfg->name, (int)res);
	}
}

/* While the tick's "events" last (*sent counts the tries, refused ones too), the sound EVENT of entity e, reliable
   or not by the seeded rule (every one unreliable with "unreliable 1"). */
static void send_event(esim_world *w, esim_peer *p, uint32_t e, uint32_t *sent)
{
	esim_repl *r = w->repl;
	esim_rcount *n = &r->peer[p->index].n;
	const gs_entity *s = &r->world->stage[e].s;
	kpnp_event_out eo;
	gs_sound row;
	kpnp_result res;

	if (*sent >= r->cfg->events) {
		return;
	}
	(*sent)++;
	memset(&row, 0, sizeof row);
	row.index = (uint32_t)s->event;
	row.entity = e;
	memcpy(row.origin, s->origin, sizeof row.origin);
	row.volume = 1.0f;
	row.attenuation = 1.0f;
	memset(&eo, 0, sizeof eo);
	eo.size = (uint32_t)sizeof eo;
	eo.cls = kpnp_class_id_of(SOUND_CLASS);
	eo.tick = kpnp_tick_of(r->tick);
	eo.row = &row;
	eo.reliable = esim_repl_reliable(r, r->tick, e) ? 1u : 0u;
	ESIM_TIMED(w, ESIM_PH_S_EVENT_OUT, p->index, res = kpnp_server_send_event(w->s, p->cid, &eo));
	if (res == KPNP_E_BUFFER) {
		n->ev_refused++; /* no room now: the engine drops it */
		return;
	}
	if (res != KPNP_OK) {
		esim_breach(w, "%s: kpnp_server_send_event gave %d", p->cfg->name, (int)res);
		return;
	}
	n->rel_sent += eo.reliable;
	n->unrel_sent += 1u - eo.reliable;
}

/* While the tick's "units" last (*units counts them), a temporary-entity unit for entity e, unreliable: protocol
   32's message 4 with an explosion at the entity's origin (the effect, then x, y and z as 16-bit eighths of a unit,
   little-endian). One refused for want of room is dropped and counted as a refused event is. */
static void send_unit(esim_world *w, esim_peer *p, uint32_t e, uint32_t *units)
{
	esim_repl *r = w->repl;
	esim_rcount *n = &r->peer[p->index].n;
	const gs_entity *s = &r->world->stage[e].s;
	uint8_t unit[ESIM_REPL_UNIT_BYTES] = {TE_MESSAGE, TE_EXPLOSION};
	kpnp_game_bytes g;
	kpnp_result res;
	unsigned k;

	if (*units >= r->cfg->units) {
		return;
	}
	(*units)++;
	for (k = 0u; k < 3u; k++) {
		float f = s->origin[k] * 8.0f;
		int32_t v = !(f > -32768.0f) ? -32768 : (f >= 32767.0f ? 32767 : (int32_t)f); /* what 16 bits hold */
		uint16_t eighths = (uint16_t)(v & 0xffff);

		unit[2u + 2u * k] = (uint8_t)(eighths & 0xffu);
		unit[3u + 2u * k] = (uint8_t)(eighths >> 8);
	}
	memset(&g, 0, sizeof g);
	g.size = (uint32_t)sizeof g;
	g.kind = KPNP_GB_LEGACY;
	g.unit = kpnp_span_of(unit, sizeof unit);
	ESIM_TIMED(w, ESIM_PH_S_EVENT_OUT, p->index, res = kpnp_server_game_bytes(w->s, p->cid, &g));
	if (res == KPNP_E_BUFFER) {
		n->ev_refused++;
	} else if (res != KPNP_OK) {
		esim_breach(w, "%s: kpnp_server_game_bytes gave %d", p->cfg->name, (int)res);
	}
}

/* The entities in the client's view that fired an "event" this tick, in view order: each one's sound EVENT
   (send_event), then its unit (send_unit), each while the tick's own last, so that sounds and units alternate. */
static void send_events(esim_world *w, esim_peer *p)
{
	esim_repl *r = w->repl;
	kpnp_view v;
	uint32_t sent = 0u;
	uint32_t units = 0u;
	size_t k;

	view_of(r, p, &v);
	for (k = 0u; k < v.visible_count && (sent < r->cfg->events || units < r->cfg->units); k++) {
		uint32_t e = (uint32_t)v.visible[k].v;

		if (e < r->edicts && r->world->stage[e].s.event != 0) {
			send_event(w, p, e, &sent);
			send_unit(w, p, e, &units);
		}
	}
}

/* Whether a snapshot is due for the connection: the call is the lab's "due" phase. */
static bool snapshot_due(esim_world *w, const esim_peer *p)
{
	bool due = false;
	kpnp_result res;

	ESIM_TIMED(w, ESIM_PH_S_DUE, p->index,
		res = kpnp_server_snapshot_due(w->s, p->cid, &due));
	return res == KPNP_OK && due;
}

/* The server's engine for one connection: the snapshot when due, then the events of the tick. */
static void serve(esim_world *w, esim_peer *p)
{
	esim_rpeer *rp = &w->repl->peer[p->index];

	if (snapshot_due(w, p)) {
		make_snapshot(w, p);
	}
	if (rp->entered != 0u && rp->entered == p->sent.levels) {
		send_events(w, p);
	}
	if (p->srv_live) {
		kpnp_srv_slot *x = kpnp_srv_lookup(w->s, p->cid);

		if (x != NULL && x->conn.sess != NULL) {
			kpnp_session_snap_tx_counts(x->conn.sess, &rp->counts);
		}
	}
}

/* The client's call for one command: the lab's "command" phase, and the command's number noted when it was taken. */
static kpnp_result give_command(esim_world *w, const esim_peer *p, const gs_usercmd *cmd, kpnp_cmd_num *num)
{
	kpnp_result res;

	ESIM_TIMED(w, ESIM_PH_C_CMD, p->index, res = kpnp_client_command(p->c, cmd, kpnp_time_of(w->now), num));
	if (res == KPNP_OK) {
		esim_lab_command(w, p->index, num->v);
	}
	return res;
}

/* The milliseconds a command covers: a frame's, or the tick's for a client without frames. */
static uint8_t command_msec(const esim_world *w, const esim_peer *p)
{
	uint32_t fps = p->cfg->fps;

	return (uint8_t)(fps != 0u ? 1000u / fps : w->repl->tick_us / 1000u);
}

/* The client's engine: one command (a tick's, or a frame's at fps) once the level's classes are known (its READY
   taken). */
static void command(esim_world *w, esim_peer *p)
{
	esim_rpeer *rp = &w->repl->peer[p->index];
	gs_usercmd cmd;
	kpnp_cmd_num num;
	kpnp_result res;

	memset(&cmd, 0, sizeof cmd);
	cmd.msec = command_msec(w, p);
	cmd.forwardmove = (int16_t)(w->repl->tick % 400u);
	cmd.angles[1] = (int16_t)(p->index * 64u);
	num.v = 0u;
	res = give_command(w, p, &cmd, &num);
	if (res == KPNP_OK && rp->c_entered != 0u && rp->c_entered == rp->level) {
		rp->n.cmds_sent++;
	} else if (res != KPNP_OK && res != KPNP_E_BUFFER && res != KPNP_E_CLOSED) {
		esim_breach(w, "%s: kpnp_client_command gave %d", p->cfg->name, (int)res);
	}
}

/* Whether the client's engine gives commands: it has a level and its classes are known (its READY taken). */
static bool command_ready(const esim_world *w, const esim_peer *p)
{
	const esim_rpeer *rp = &w->repl->peer[p->index];

	return p->live && !p->over && rp->level != 0u && rp->ready == rp->level;
}

static void store_evictions(esim_world *w, esim_repl *r)
{
	kpnp_tickstore_stats st;

	if (w->s->ts == NULL) {
		return;
	}
	memset(&st, 0, sizeof st);
	kpnp_tickstore_stats_get(w->s->ts, &st);
	if (st.evictions != r->evictions) {
		r->evictions = st.evictions;
		r->evict_last = w->now;
	}
}

/* The two clocks at the start of a tick, read only when the lab is on; the lab is told at the tick's end. */
typedef struct tick_stamp {
	uint64_t wall, thread;
} tick_stamp;

static tick_stamp tick_begin(const esim_world *w)
{
	tick_stamp s = {0u, 0u};

	if (w->lab != NULL) {
		s.wall = lab_wall_ns();
		s.thread = lab_thread_ns();
	}
	return s;
}

/* The tick's rows as the server's engine gives them: every entity number, or with "count tight" the numbers up to
   the highest entity in use, plus one (a level that states its capacity takes any count up to it). */
static void tick_rows(const esim_repl *r, kpnp_rows *rows)
{
	kc_world_rows(r->world, rows);
	rows->class_of = r->cls;
	while (r->cfg->tight != 0u && rows->count > 1u && r->cls[rows->count - 1u].v == 0u) {
		rows->count--;
	}
}

/* "afresh 1": the tick's marks, as an engine marks a beam: a present row whose old origin differs from the entity's
   row of the tick before, or whose number had no row of that class then (an entity new at a number another held). */
static void tick_marks(esim_repl *r, kpnp_rows *rows)
{
	uint32_t e;

	if (r->mark == NULL) {
		return;
	}
	for (e = 0u; e < rows->count; e++) {
		const float *old = r->world->stage[e].s.old_origin;
		float *prev = r->prev_old + (size_t)e * 3u;
		bool present = e != 0u && r->cls[e].v != 0u; /* entity 0 is never marked (kpnp_rows.afresh) */
		bool moved = prev[0] != old[0] || prev[1] != old[1] || prev[2] != old[2]; /* the world has no NaN or -0 */

		r->mark[e] = (uint8_t)(present && (r->prev_cls[e] != r->cls[e].v || moved) ? 1u : 0u);
		memcpy(prev, old, 3u * sizeof *old);
		r->prev_cls[e] = r->cls[e].v;
	}
	for (; e < r->edicts; e++) {
		r->prev_cls[e] = r->cls[e].v;
	}
	rows->afresh = r->mark;
}

void esim_repl_tick(esim_world *w)
{
	esim_repl *r = w->repl;
	tick_stamp st = tick_begin(w);
	kpnp_rows rows;
	kpnp_result res;
	uint32_t i;

	if (r == NULL || w->now >= r->stop_at) {
		return;
	}
	if (!sim_clock_push(&w->clock, w->now + r->tick_us, SIM_EV_APP, 0u, 0u)) {
		esim_breach(w, "out of memory for the clock");
	}
	kc_world_step(r->world);
	r->tick++;
	classes_of_tick(r);
	tick_rows(r, &rows);
	tick_marks(r, &rows);
	ESIM_TIMED(w, ESIM_PH_S_TICK, ESIM_LAB_SERVER, res = kpnp_server_tick(w->s, kpnp_tick_of(r->tick), &rows));
	esim_line(w, "s tick %" PRIu64 " r=%d", r->tick, (int)res);
	if (res != KPNP_OK) {
		esim_breach(w, "kpnp_server_tick gave %d", (int)res);
		return;
	}
	esim_repl_record_tick(w);
	store_evictions(w, r);
	for (i = 0u; i < w->sc->npeers; i++) {
		esim_peer *p = &w->peer[i];

		if (p->srv_live && p->srv_connected) {
			serve(w, p);
		}
		if (p->cfg->fps == 0u && command_ready(w, p)) {
			command(w, p);
		}
	}
	esim_lab_tick(w, r->tick, st.wall, st.thread);
}

/* One snapshot the client's engine reads, in full, at the frame after its event, as the game reads it to draw. The
   library gives a snapshot up when the connection starves (8.3): the read then says KPNP_E_STATE, and the engine
   waits for the next snapshot event. */
static void frame_read_one(esim_world *w, esim_peer *p, kpnp_snap_num n, size_t entities)
{
	kpnp_rows_out out;
	kpnp_result res = esim_repl_read(w, p, n, &out, true);

	if (res == KPNP_E_STATE) {
		w->repl->peer[p->index].n.read_gone++;
		return;
	}
	if (res != KPNP_OK || out.count != entities) {
		esim_breach(w, "%s: the frame's read of snapshot %" PRIu64 " gave %d and %zu entities, the event %zu",
			p->cfg->name, n.v, (int)res, out.count, entities);
		return;
	}
	w->repl->peer[p->index].n.frame_reads++;
	esim_lab_read(w, p->index, &out);
}

/* The snapshots the client's events named since its last frame, each read once, oldest first. */
static void frame_read(esim_world *w, esim_peer *p)
{
	esim_rpeer *rp = &w->repl->peer[p->index];
	kpnp_snap_num n;
	size_t entities;

	rp->n.frames_multi += rp->reads.count >= 2u ? 1u : 0u;
	while (esim_rqueue_take(&rp->reads, &n, &entities)) {
		frame_read_one(w, p, n, entities);
	}
}

/* A KPNP_CEV_SNAPSHOT of a client with frames: its number waits for the next frame. The queue holds the client's
   history; a number that finds no room is counted gone, as a snapshot the library released unread. */
static void frame_queue(esim_rpeer *rp, const kpnp_client_event *ev)
{
	rp->n.snap_events++;
	if (!esim_rqueue_put(&rp->reads, rp->lim.history, ev->u.snapshot.number, ev->u.snapshot.entities)) {
		rp->n.read_gone++;
	}
}

/* One frame of a client's engine at its fps. The datagrams that arrived are in already (each at its own time), and
   the polls before and after belong to the simulator's turn; the frame gives the command and the full read. */
static void client_frame(esim_world *w, esim_peer *p)
{
	if (!p->live || p->over || p->res.c_closed != 0u) {
		return; /* not connected yet, or the connection is closed: the game has left the level */
	}
	esim_lab_frame(w, p->index);
	if (command_ready(w, p)) {
		command(w, p);
	}
	frame_read(w, p);
}

void esim_repl_app(esim_world *w, uint32_t side)
{
	esim_repl *r = w->repl;
	esim_peer *p;
	esim_rpeer *rp;

	if (side == 0u) {
		esim_repl_tick(w);
		return;
	}
	p = &w->peer[side - 1u];
	if (r == NULL || w->now >= r->stop_at || p->over || p->res.c_closed != 0u) {
		return; /* the run is settling, or the client has left for good: no more frames */
	}
	rp = &r->peer[side - 1u];
	rp->frames++;
	if (!sim_clock_push(&w->clock, frame_at(rp->frame0, rp->frames, p->cfg->fps), SIM_EV_APP, side, 0u)) {
		esim_breach(w, "out of memory for the clock");
	}
	client_frame(w, p);
}

uint64_t esim_repl_read_gone(const esim_world *w, uint32_t peer)
{
	return w->repl != NULL && peer < w->sc->npeers ? w->repl->peer[peer].n.read_gone : 0u;
}

/* ---- the events the engines take ---- */

void esim_repl_server_event(esim_world *w, esim_peer *p, const kpnp_server_event *ev)
{
	esim_rpeer *rp;

	if (w->repl == NULL) {
		return;
	}
	rp = &w->repl->peer[p->index];
	if (ev->kind == KPNP_SEV_ENTER) {
		rp->entered = ev->u.enter.serial.v;
	} else if (ev->kind == KPNP_SEV_INPUT) {
		if (ev->u.input.cmd.v <= rp->applied) {
			esim_breach(w, "%s: command %" PRIu64 " given after %" PRIu64 " (10: never twice, never out of order)",
				p->cfg->name, ev->u.input.cmd.v, rp->applied);
		}
		rp->applied = ev->u.input.cmd.v;
		rp->n.cmds_taken++;
	}
}

/* 9.1: a reliable EVENT once and in order, an unreliable one at most once. */
static void client_took_event(esim_world *w, esim_peer *p, const kpnp_client_event *ev)
{
	esim_repl *r = w->repl;
	esim_rpeer *rp = &r->peer[p->index];
	uint64_t t = ev->u.event.tick.v;
	size_t bits = r->edicts / 8u + 1u;
	gs_sound row;
	uint8_t *seen;

	memset(&row, 0, sizeof row);
	if (ev->u.event.cls.v != SOUND_CLASS || ev->u.event.row.p == NULL || ev->u.event.row.n < sizeof row ||
		ev->u.event.row.n == 0u) {
		esim_breach(w, "%s: an EVENT of class %u the engine did not send", p->cfg->name, (unsigned)ev->u.event.cls.v);
		return;
	}
	memcpy(&row, ev->u.event.row.p, sizeof row);
	if (row.entity >= r->edicts) {
		esim_breach(w, "%s: an EVENT of entity %u", p->cfg->name, (unsigned)row.entity);
		return;
	}
	if (esim_repl_reliable(r, t, row.entity)) {
		uint64_t key = (t << 16) | row.entity;

		if (key <= rp->last_rel) {
			esim_breach(w, "%s: a reliable EVENT twice or out of order (tick %" PRIu64 ")", p->cfg->name, t);
		}
		rp->last_rel = key;
		rp->n.rel_taken++;
		return;
	}
	seen = rp->unrel_seen + (size_t)(t % ESIM_REPL_RING) * bits;
	if (rp->unrel_tick[t % ESIM_REPL_RING] != t) {
		memset(seen, 0, bits);
		rp->unrel_tick[t % ESIM_REPL_RING] = t;
	}
	if ((seen[row.entity / 8u] & (1u << (row.entity % 8u))) != 0u) {
		esim_breach(w, "%s: an unreliable EVENT twice (tick %" PRIu64 ")", p->cfg->name, t);
	}
	seen[row.entity / 8u] = (uint8_t)(seen[row.entity / 8u] | (1u << (row.entity % 8u)));
	rp->n.unrel_taken++;
}

static void client_level(esim_world *w, esim_peer *p, const kpnp_client_event *ev)
{
	esim_rpeer *rp = &w->repl->peer[p->index];

	rp->level = ev->u.level.serial.v;
	rp->n.level_dropped += rp->reads.count;
	memset(&rp->reads, 0, sizeof rp->reads); /* the snapshots of the old level that no frame read are dropped unread */
	rp->last_rel = 0u;
	memset(rp->unrel_tick, 0, ESIM_REPL_RING * sizeof *rp->unrel_tick);
	esim_repl_client_level(w, p);
}

void esim_repl_client_event(esim_world *w, esim_peer *p, const kpnp_client_event *ev)
{
	esim_rpeer *rp;

	if (w->repl == NULL) {
		return;
	}
	rp = &w->repl->peer[p->index];
	switch (ev->kind) {
	case KPNP_CEV_LEVEL:
		client_level(w, p, ev);
		return;
	case KPNP_CEV_READY:
		rp->ready = ev->u.ready.serial.v;
		if (p->sent.enter != rp->enters_seen) {
			rp->enters_seen = p->sent.enter;
			rp->c_entered = ev->u.ready.serial.v;
		}
		return;
	case KPNP_CEV_TABLE:
		rp->late_table = rp->late_table || ev->u.table.id.v == ESIM_REPL_LATE_TABLE;
		return;
	case KPNP_CEV_TABLE_SET:
		rp->late_sets += ev->u.table_set.table.v == ESIM_REPL_LATE_TABLE ? 1u : 0u;
		return;
	case KPNP_CEV_CLASS:
		if (ev->u.cls.id.v == ESIM_REPL_LATE && !rp->late_class) {
			rp->late_class = true;
			rp->late_class_at = rp->n.judged;
			rp->late_class_t = w->now;
		}
		return;
	case KPNP_CEV_SNAPSHOT:
		if (p->cfg->fps != 0u) {
			frame_queue(rp, ev);
		}
		if (!w->judge_off) {
			esim_repl_judge(w, p, ev);
		}
		return;
	case KPNP_CEV_EVENT:
		client_took_event(w, p, ev);
		return;
	case KPNP_CEV_DIAGNOSTIC:
		esim_line(w, "%s diag %u code %d", p->cfg->name, ev->u.diagnostic.diag, (int)ev->u.diagnostic.code);
		return;
	default:
		return;
	}
}

void esim_repl_client_datagram(esim_world *w, esim_peer *p, const uint8_t *b, size_t n)
{
	if (w->repl != NULL && p->index == 0u && w->repl->dump.f != NULL) {
		esim_repl_dump_datagram(w, b, n);
	}
}

/* ---- steps ---- */

static void step_lateclass(esim_world *w, esim_repl *r)
{
	kpnp_class_desc c = r->profile->cls[KC_ENTITY];
	kpnp_result res;

	c.id = kpnp_class_id_of(ESIM_REPL_LATE);
	c.name = "MYMOD_late";
	res = kpnp_server_classes(w->s, &c, 1u);
	esim_line(w, "s lateclass r=%d", (int)res);
	if (res != KPNP_OK) {
		esim_breach(w, "the late class: kpnp_server_classes gave %d", (int)res);
		return;
	}
	r->late_on = true;
	r->late_at = w->now;
	esim_repl_dump_class(w, &c);
}

/* 7.5: a table declared once the clients have the level, then an entry of it set for every eighth index. */
static void step_latetable(esim_world *w, esim_repl *r)
{
	kpnp_table_desc t;
	kpnp_result res;
	uint32_t i;

	memset(&t, 0, sizeof t);
	t.size = (uint32_t)sizeof t;
	t.id = kpnp_table_id_of(ESIM_REPL_LATE_TABLE);
	t.entries = ESIM_REPL_LATE_ENTRIES;
	t.length = 32u;
	t.name = "MYMOD_late";
	res = kpnp_server_tables(w->s, &t, 1u);
	for (i = 0u; i < ESIM_REPL_LATE_ENTRIES && res == KPNP_OK; i += 8u) {
		res = kpnp_server_table_set(w->s, t.id, kpnp_table_ix_of(i), kpnp_span_of("models/late.md2", 15u));
	}
	esim_line(w, "s latetable r=%d", (int)res);
	if (res != KPNP_OK) {
		esim_breach(w, "the late table: the declare calls gave %d", (int)res);
		return;
	}
	r->late_table_on = true;
}

void esim_repl_step(esim_world *w, const esim_step *s)
{
	esim_repl *r = w->repl;
	uint32_t i;

	if (r == NULL) {
		esim_breach(w, "step %u needs a world", (unsigned)s->kind);
		return;
	}
	if (s->kind == ESIM_ST_LATECLASS) {
		step_lateclass(w, r);
		return;
	}
	if (s->kind == ESIM_ST_LATETABLE) {
		step_latetable(w, r);
		return;
	}
	for (i = 0u; i < w->sc->npeers; i++) {
		if (s->all != 0u || i == s->peer) {
			w->peer[i].link[s->dir].cfg.loss_pm = (uint32_t)s->arg;
		}
	}
	r->link_at = w->now;
	esim_line(w, "link %s %s loss %" PRIu64, s->all != 0u ? "all" : w->sc->peer[s->peer].name,
		s->dir == 0u ? "c>s" : "s>c", s->arg);
}
