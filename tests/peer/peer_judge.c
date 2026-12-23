/* SPDX-License-Identifier: GPL-2.0-or-later */
/* kpnp-peer's judge of a client's run against the world (peer.h): the judge keeps its own copy of the seeded world,
   steps it to the tick of each snapshot the client completes, and holds every row the client reads against the
   world's rows. The world's values lie on the steps their fields are sent at, so a row is equal to the world's or
   wrong; the one-tick "event" field is left out, since a snapshot that holds a record back drops it. No hash is
   kept.
   8.4: a server may hold entities back when room or credit is short. An entity held back is absent from the
   snapshot or shown with an older row (its base's, or the one from before it was sent), and an entity that has
   just come into view may wait for its turn. The judge accepts both while the entity is fresh within HOLD_SNAPS:
   every entity the world shows the client must be shown with its row of the snapshot's tick at least once in any
   HOLD_SNAPS snapshots in a row, and an older row must be one the world showed the client at a tick it still
   remembers (RING_TICKS). The player record is never held back and must be the tick's. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "peer_roles.h"

#define STEPS_MAX UINT64_C(1000000)
#define NO_SLOT PEER_SLOTS
/* A row is held to the stride the library is given: the greatest row of the classes, the player's. */
#define ROW_STRIDE (sizeof(gs_player) > sizeof(gs_entity) ? sizeof(gs_player) : sizeof(gs_entity))
/* kpnp/kpnp.h: an entity held back shows its base's row, and the base is a round trip old; it waits its turn by the
   snapshots it has waited. On every link of peer_links.c a round trip and the acknowledgement's delay are a few of
   the peer's 50 ms ticks, and a lost acknowledgement adds a few more; 40 snapshots (two seconds) is well beyond
   that, and short enough that an entity a server stops sending is found. */
#define HOLD_SNAPS 40u
#define RING_TICKS 128u /* the ticks of the world's rows the judge keeps, for the older rows a held entity shows */
#define NO_TICK UINT64_MAX

struct peer_judge {
	uint64_t seed;
	kc_world *world;
	kpnp_entity *ents;
	kpnp_class_id *cls;
	uint8_t *rows;
	gs_player player;
	uint32_t slot;
	uint32_t edicts;
	uint64_t judged;
	uint64_t past_tick[RING_TICKS]; /* the tick each place of the ring holds, NO_TICK for none */
	gs_entity *past;                /* RING_TICKS x edicts: the world's entity rows at those ticks */
	kpnp_class_id *past_cls;        /* the same: their classes */
	uint8_t *past_vis;              /* RING_TICKS x PEER_SLOTS x edicts: 1 when the world showed the slot's client */
	uint64_t *since;                /* edicts: the snapshot (by judged) from which an entity waits to be fresh */
	bool *was_visible;              /* edicts: shown to the client at the snapshot judged last */
	bool *seen;                     /* edicts: in the snapshot being judged */
	bool ok;
	char why[160];
};

static void fail(peer_judge *j, const char *what, uint64_t a, uint64_t b)
{
	if (j->ok) {
		(void)snprintf(j->why, sizeof j->why, "%s (%llu, %llu)", what, (unsigned long long)a,
			(unsigned long long)b);
		j->ok = false;
	}
}

/* ---- rows ---- */

static size_t ctype_size(uint32_t ct)
{
	if (ct == KPNP_CT_I8 || ct == KPNP_CT_U8) {
		return 1u;
	}
	if (ct == KPNP_CT_I16 || ct == KPNP_CT_U16) {
		return 2u;
	}
	if (ct == KPNP_CT_I64 || ct == KPNP_CT_U64) {
		return 8u;
	}
	return 4u;
}

static bool float_equal(const uint8_t *a, const uint8_t *b)
{
	float x;
	float y;

	memcpy(&x, a, sizeof x);
	memcpy(&y, b, sizeof y);
	return x == y;
}

static bool bytes_equal(const kc_field *f, const uint8_t *a, const uint8_t *b)
{
	uint32_t la;
	uint32_t lb;

	memcpy(&la, a, sizeof la);
	memcpy(&lb, b, sizeof lb);
	return la == lb && la <= f->capacity && memcmp(a + 4, b + 4, la) == 0;
}

static bool field_equal(const kc_field *f, const uint8_t *a, const uint8_t *b)
{
	a += f->offset;
	b += f->offset;
	if (f->ctype == KPNP_CT_BYTES) {
		return bytes_equal(f, a, b);
	}
	if (f->ctype == KPNP_CT_F32 || f->ctype == KPNP_CT_F32_DEG) {
		return float_equal(a, b);
	}
	return memcmp(a, b, ctype_size(f->ctype)) == 0;
}

/* The first field of class k (KC_ENTITY ...) in which the rows differ, or NULL. */
static const kc_field *row_differs(size_t k, const void *a, const void *b)
{
	size_t n;
	size_t i;
	const kc_field *f = kc_fields(k, &n);

	for (i = 0u; i < n; i++) {
		if (strcmp(f[i].name, "event") != 0 && !field_equal(&f[i], a, b)) {
			return &f[i];
		}
	}
	return NULL;
}

/* ---- the world and the ticks it remembers ---- */

static void past_clear(peer_judge *j)
{
	size_t k;

	for (k = 0u; k < RING_TICKS; k++) {
		j->past_tick[k] = NO_TICK;
	}
	memset(j->since, 0, j->edicts * sizeof j->since[0]);
	memset(j->was_visible, 0, j->edicts * sizeof j->was_visible[0]);
}

/* The place in past_vis of tick's view of the slot, at entity e. */
static size_t vis_at(const peer_judge *j, uint64_t tick, uint32_t slot, uint32_t e)
{
	return ((size_t)(tick % RING_TICKS) * PEER_SLOTS + slot) * j->edicts + e;
}

/* The world's tick in the ring's place tick % RING_TICKS: every entity row, its class, and what each slot sees. */
static void past_record(peer_judge *j)
{
	const kc_world *w = j->world;
	size_t k = (size_t)(w->tick % RING_TICKS);
	uint32_t e;
	uint32_t s;
	size_t i;

	j->past_tick[k] = w->tick;
	for (e = 0u; e < j->edicts; e++) {
		j->past[k * j->edicts + e] = w->stage[e].s;
		j->past_cls[k * j->edicts + e] = w->class_of[e];
	}
	memset(j->past_vis + vis_at(j, w->tick, 0u, 0u), 0, (size_t)PEER_SLOTS * j->edicts);
	for (s = 0u; s < PEER_SLOTS && s < w->cfg.clients; s++) {
		for (i = 0u; i < w->visible_count[s]; i++) {
			uint32_t v = w->visible[s][i].v;

			if (v < j->edicts) {
				j->past_vis[vis_at(j, w->tick, s, v)] = 1u;
			}
		}
	}
}

static bool world_to(peer_judge *j, uint64_t tick)
{
	kc_world_config cfg;

	if (j->world != NULL && j->world->tick > tick) {
		kc_world_destroy(j->world);
		j->world = NULL;
	}
	if (j->world == NULL) {
		memset(&cfg, 0, sizeof cfg);
		peer_world_config(j->seed, &cfg);
		j->world = kc_world_create(&cfg);
		if (j->world != NULL) {
			past_clear(j);
			past_record(j);
		}
	}
	if (j->world == NULL || tick - j->world->tick > STEPS_MAX) {
		return false;
	}
	while (j->world->tick < tick) {
		kc_world_step(j->world);
		past_record(j);
	}
	return true;
}

/* The slot whose player the row is: the one kept if it still is, else the first that matches. */
static uint32_t slot_of(const peer_judge *j)
{
	uint32_t i;

	if (j->slot != NO_SLOT && row_differs(KC_PLAYER, &j->player, &j->world->player[j->slot]) == NULL) {
		return j->slot;
	}
	for (i = 0u; i < PEER_SLOTS; i++) {
		if (row_differs(KC_PLAYER, &j->player, &j->world->player[i]) == NULL) {
			return i;
		}
	}
	return NO_SLOT;
}

/* Whether the world showed the slot's client entity e at tick t, with class cls and this row. */
static bool shown_at(const peer_judge *j, uint32_t e, uint64_t t, kpnp_class_id cls, const void *row)
{
	size_t at = (size_t)(t % RING_TICKS) * j->edicts + e;

	return j->past_tick[t % RING_TICKS] == t && j->past_vis[vis_at(j, t, j->slot, e)] != 0u &&
	       j->past_cls[at].v == cls.v && row_differs(KC_ENTITY, row, &j->past[at]) == NULL;
}

/* How many ticks before tick the world showed the client entity e with this row: 0 for the tick's own row, or
   RING_TICKS when no remembered tick did. */
static uint64_t row_age(const peer_judge *j, uint32_t e, uint64_t tick, kpnp_class_id cls, const void *row)
{
	uint64_t ago;

	for (ago = 0u; ago < RING_TICKS && ago <= tick; ago++) {
		if (shown_at(j, e, tick - ago, cls, row)) {
			return ago;
		}
	}
	return RING_TICKS;
}

/* ---- the entities ---- */

/* An entity the world shows the client whose row of the tick the snapshot does not hold: held back (8.4), which
   passes while it has waited at most HOLD_SNAPS snapshots. */
static void held(peer_judge *j, uint32_t e, const char *what)
{
	if (j->judged - j->since[e] > HOLD_SNAPS) {
		fail(j, what, e, j->judged - j->since[e]);
	}
}

/* Why a row the client read is none the world showed it: the entity's absence from the world or from the client's
   view, or the field that differs from the tick's row. */
static void row_wrong(peer_judge *j, uint32_t e, kpnp_class_id cls, const void *row)
{
	const kc_world *w = j->world;
	const kc_field *f;

	if (e == 0u || e >= j->edicts || w->class_of[e].v != cls.v) {
		fail(j, "an entity the world does not hold", e, cls.v);
		return;
	}
	f = row_differs(KC_ENTITY, row, &w->stage[e].s);
	if (f == NULL || j->past_vis[vis_at(j, w->tick, j->slot, e)] == 0u) {
		fail(j, "an entity the world does not show this client", e, j->slot);
		return;
	}
	(void)snprintf(j->why, sizeof j->why, "entity %u differs in %s at tick %llu", e, f->name,
		(unsigned long long)w->tick);
	j->ok = false;
}

/* Each entity the client read: the tick's row (fresh), or an older row the world showed it (held back). */
static void judge_seen(peer_judge *j, const kpnp_rows_out *out)
{
	size_t i;

	for (i = 0u; i < out->count && j->ok; i++) {
		uint32_t e = j->ents[i].v;
		const void *row = j->rows + i * ROW_STRIDE;
		uint64_t age = e != 0u && e < j->edicts ? row_age(j, e, j->world->tick, j->cls[i], row) : RING_TICKS;

		if (age == RING_TICKS) {
			row_wrong(j, e, j->cls[i], row);
			return;
		}
		j->seen[e] = true;
		if (age == 0u) {
			j->since[e] = j->judged;
		} else {
			held(j, e, "an entity shown with an older row past the bound");
		}
	}
}

/* Each entity the world shows the client: one that has just come into view begins its wait now, and one the
   snapshot left out is held back. */
static void judge_visible(peer_judge *j)
{
	const kc_world *w = j->world;
	uint32_t e;

	for (e = 1u; e < j->edicts && j->ok; e++) {
		bool now = j->past_vis[vis_at(j, w->tick, j->slot, e)] != 0u;

		if (now && !j->was_visible[e] && !j->seen[e]) {
			j->since[e] = j->judged;
		}
		if (now && !j->seen[e]) {
			held(j, e, "an entity left out past the bound");
		}
		j->was_visible[e] = now;
	}
}

static void judge_rows(peer_judge *j, const kpnp_rows_out *out, uint64_t tick)
{
	if (!world_to(j, tick)) {
		fail(j, "a tick the world cannot reach", tick, 0u);
		return;
	}
	j->slot = slot_of(j);
	if (j->slot == NO_SLOT) {
		fail(j, "a player row that no slot of the world has", tick, 0u);
		return;
	}
	memset(j->seen, 0, j->edicts * sizeof j->seen[0]);
	judge_seen(j, out);
	if (j->ok) {
		judge_visible(j);
	}
}

/* ---- the interface ---- */

/* The world's entity numbers, as peer_world_config gives them. */
static uint32_t judge_edicts(uint64_t seed)
{
	kc_world_config cfg;

	memset(&cfg, 0, sizeof cfg);
	peer_world_config(seed, &cfg);
	return cfg.edicts;
}

peer_judge *peer_judge_create(uint64_t seed)
{
	peer_judge *j = calloc(1u, sizeof *j);

	if (j == NULL) {
		return NULL;
	}
	j->seed = seed;
	j->ok = true;
	j->slot = NO_SLOT;
	j->edicts = judge_edicts(seed);
	j->ents = calloc(KC_MAX_EDICTS, sizeof *j->ents);
	j->cls = calloc(KC_MAX_EDICTS, sizeof *j->cls);
	j->rows = calloc(KC_MAX_EDICTS, ROW_STRIDE);
	j->past = calloc((size_t)RING_TICKS * j->edicts, sizeof *j->past);
	j->past_cls = calloc((size_t)RING_TICKS * j->edicts, sizeof *j->past_cls);
	j->past_vis = calloc((size_t)RING_TICKS * PEER_SLOTS, j->edicts);
	j->since = calloc(j->edicts, sizeof *j->since);
	j->was_visible = calloc(j->edicts, sizeof *j->was_visible);
	j->seen = calloc(j->edicts, sizeof *j->seen);
	if (j->ents == NULL || j->cls == NULL || j->rows == NULL || j->past == NULL || j->past_cls == NULL ||
	    j->past_vis == NULL || j->since == NULL || j->was_visible == NULL || j->seen == NULL) {
		peer_judge_destroy(j);
		return NULL;
	}
	return j;
}

void peer_judge_snapshot(peer_judge *j, const kpnp_client *c, kpnp_snap_num n, kpnp_tick tick)
{
	kpnp_rows_out out;
	kpnp_result r;

	if (j == NULL || !j->ok) {
		return;
	}
	memset(&out, 0, sizeof out);
	out.size = (uint32_t)sizeof out;
	out.player_row = &j->player;
	out.entities = j->ents;
	out.class_of = j->cls;
	out.rows = j->rows;
	out.row_stride = ROW_STRIDE;
	out.capacity = KC_MAX_EDICTS;
	r = kpnp_client_snapshot_read(c, n, &out);
	if (r != KPNP_OK) {
		fail(j, "a snapshot the client cannot read", n.v, (uint64_t)(int64_t)r);
		return;
	}
	judge_rows(j, &out, tick.v);
	j->judged++;
}

bool peer_judge_ok(const peer_judge *j, const char **why)
{
	if (j == NULL) {
		*why = "no judge";
		return false;
	}
	if (j->ok && j->judged == 0u) {
		*why = "no snapshot was judged";
		return false;
	}
	*why = j->ok ? "" : j->why;
	return j->ok;
}

void peer_judge_destroy(peer_judge *j)
{
	if (j == NULL) {
		return;
	}
	kc_world_destroy(j->world);
	free(j->ents);
	free(j->cls);
	free(j->rows);
	free(j->past);
	free(j->past_cls);
	free(j->past_vis);
	free(j->since);
	free(j->was_visible);
	free(j->seen);
	free(j);
}
