/* SPDX-License-Identifier: GPL-2.0-or-later */
/* kpnp-peer's judge of a client's run against the world (peer.h): the judge keeps its own copy of the seeded world,
   steps it to the tick of each snapshot the client completes, and holds every row the client reads against the
   world's rows. The world's values lie on the steps their fields are sent at, so a row is equal to the world's or
   wrong; the one-tick "event" field is left out, since a snapshot that holds a record back drops it. No hash is
   kept.
   8.4: a server may hold entities back when room or credit is short. An entity held back is shown as the
   snapshot's base has it (the client's event gives the base's number): with the row the base showed, or absent
   when the base held none. The judge keeps what each snapshot showed of each entity, and holds a held entity
   to that of the snapshot's base; with no base nothing can be shown older, so a held entity is absent. It also
   holds an entity to its turn: one that is visible and not shown fresh waits at most hold_limit snapshots,
   which is one turn for every entity that waits, each as long as the base is behind (a server sends an entity
   again until the client has acknowledged it, and the snapshot's distance from its base is the snapshots that
   takes). That bound is this judge's own liveness check for the library's server, not 8.4's: 8.4 gives no number,
   and the library does not promise that a snapshot sends an entity at all. A snapshot with no base does not count
   towards a wait (the same entities are left out each time). An entity that has just come into view may wait for
   its turn too. The player record is never held back and must be the tick's.
   The world's rows are held in the shapes of the run's class profile (peer_classes), and a client that states
   fewer entities than the world numbers is shown only those below its max_entities: the server cuts its view, so
   the judge expects nothing at or above that number.
   Fresh fields (8.2). When the profile declares old_origin of its entity class fresh (not its beam class's, whose old
   origin is the beam's other end and is judged in every snapshot like any field), the judge holds that field to the
   rule this library's server follows: the value changes only when the entity is new to the client (not in the
   snapshot's base, or of another class there, or one that returned to the client's view: a snapshot the client
   completed between the base and this one did not hold it), and then equals the world's; for an entity the base holds
   the value is the base's. An entity the base holds that a snapshot completed between did not hold has the world's
   value when the snapshot shows the tick's row of it (its record was sent), and the base's when it shows an older
   row (the record was held back, 8.4), or the entity is not in the snapshot at all (the record was left out and the
   entity removed); when the client missed a number between, and every snapshot it completed
   held the entity, either value stands, since the missed snapshot may have lacked it. 8.2 allows a server to
   exceed that rule (to set head bit 1 and send the value again, so that it equals the world's), and a run against
   such a server fails here: the check is this library's rule, no rule for other servers.
   An entity the client's snapshot before did not show is not shown again from the base's row (8.4): the client had
   removed it, or never had it, and a row older than any it has had since would start it again. That fails, naming
   the entity and the snapshot, for every class. A run whose clients state a rate or a number of parts may hold
   records back where not even a removal fits, and the judge cannot see a snapshot's parts: there the shown-again
   entities are counted apart and do not fail. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "peer_roles.h"

#define STEPS_MAX UINT64_C(1000000)
#define NO_SLOT PEER_SLOTS
/* A row is held to the stride the library is given: the greatest row of the classes of either profile. */
#define ROW_STRIDE sizeof(peer_row)
#define SNAP_RING 256u /* the snapshots whose view of each entity the judge keeps, for the base's */
#define RING_TICKS 128u /* the ticks of the world's rows the judge keeps, for the older rows a held entity shows */
#define NO_TICK UINT64_MAX

struct peer_judge {
	uint64_t seed;
	const peer_classes *pc;
	kc_world *world;
	kpnp_entity *ents;
	kpnp_class_id *cls;
	uint8_t *rows;
	peer_row player;
	peer_row want;                  /* a slot's player row in the profile's shape, for slot_of */
	uint32_t slot;
	uint32_t edicts;
	uint32_t max_entities;          /* the client's stated limit: the world shows it only the entities below */
	uint64_t judged;
	uint64_t past_tick[RING_TICKS]; /* the tick each place of the ring holds, NO_TICK for none */
	uint8_t *past;                  /* RING_TICKS x edicts rows of pc->entity_size: the world's at those ticks */
	kpnp_class_id *past_cls;        /* the same: their classes */
	float *fresh_val;               /* SNAP_RING x edicts x 3: the old origin each snapshot showed of each entity */
	kpnp_class_id *shown_cls;       /* SNAP_RING x edicts: the class each snapshot showed it in, zero for none */
	uint8_t *past_vis;              /* RING_TICKS x PEER_SLOTS x edicts: 1 when the world showed the slot's client */
	uint64_t snap_no[SNAP_RING];    /* the snapshot number each place of the snapshot ring holds, 0 for none */
	uint64_t *shown;                /* SNAP_RING x edicts: the tick of the row each snapshot showed, NO_TICK for none */
	size_t ring;                    /* the place of the snapshot being judged in the snapshot ring */
	uint32_t shift;                 /* snapshots each base is read too old: a run that must fail (peer.h) */
	uint64_t base;                  /* the base of the snapshot judged: 0 for none */
	uint64_t number;                /* its number */
	uint64_t held;                  /* the entities held to a base, over the snapshots judged */
	uint64_t fresh_base;            /* fresh old origins held to the base's value */
	uint64_t fresh_world;           /* fresh old origins held to the world's, an entity new to the client or returned */
	uint64_t fresh_class;           /* of those, an entity the base holds in another class */
	uint64_t fresh_returned;        /* of those, an entity that returned to the client's view with the tick's row */
	uint64_t last;                  /* the snapshot judged before the one being judged: 0 for none */
	uint64_t again;                 /* entities shown from the base's row that the snapshot before did not show */
	bool limited;                   /* the clients state a rate or a number of parts: the judge cannot tell a full part */
	uint64_t beam_rows;             /* rows read in the beam class */
	uint64_t wait_most;             /* the longest wait of a visible entity, in snapshots */
	uint64_t dist_most;             /* the greatest distance seen */
	uint64_t *since;                /* edicts: the snapshot (by judged) from which an entity waits to be fresh */
	bool *was_visible;              /* edicts: shown to the client at the snapshot judged last */
	bool *seen;                     /* edicts: in the snapshot being judged */
	bool *fresh;                    /* edicts: in it with the tick's row */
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

/* Whether field f of an entity in class cls is fresh: the profile's old origin, but a beam's. */
static bool is_fresh(const peer_judge *j, kpnp_class_id cls, const kc_field *f)
{
	return j->pc->fresh_old_origin && cls.v != j->pc->beam_class.v && strncmp(f->name, "old_origin.", 11u) == 0;
}

/* The first field of class k (KC_ENTITY ...) in which the rows differ, or NULL. The fresh fields of an entity in class
   cls are left out (fresh_judge holds them). */
static const kc_field *row_differs(const peer_judge *j, size_t k, kpnp_class_id cls, const void *a, const void *b)
{
	size_t n;
	size_t i;
	const kc_field *f = j->pc->fields(k, &n);

	for (i = 0u; i < n; i++) {
		if (strcmp(f[i].name, "event") != 0 && !(k == KC_ENTITY && is_fresh(j, cls, &f[i])) &&
		    !field_equal(&f[i], a, b)) {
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
	memset(j->snap_no, 0, sizeof j->snap_no);
	j->dist_most = 0u;
	memset(j->since, 0, j->edicts * sizeof j->since[0]);
	memset(j->was_visible, 0, j->edicts * sizeof j->was_visible[0]);
}

/* The world's row of entity e in the ring's place k (k = tick % RING_TICKS). */
static uint8_t *past_row(const peer_judge *j, size_t k, uint32_t e)
{
	return j->past + (k * j->edicts + e) * j->pc->entity_size;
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
		j->pc->entity_row(&w->stage[e].s, past_row(j, k, e));
		j->past_cls[k * j->edicts + e] = peer_entity_class(j->pc, w, e);
	}
	memset(j->past_vis + vis_at(j, w->tick, 0u, 0u), 0, (size_t)PEER_SLOTS * j->edicts);
	for (s = 0u; s < PEER_SLOTS && s < w->cfg.clients; s++) {
		for (i = 0u; i < w->visible_count[s]; i++) {
			uint32_t v = w->visible[s][i].v;

			if (v < j->edicts && v < j->max_entities) {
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

/* Whether the row read is the world's player row of slot i. */
static bool player_is(peer_judge *j, uint32_t i)
{
	j->pc->player_row(&j->world->player[i], &j->want);
	return row_differs(j, KC_PLAYER, kpnp_class_id_of(0u), &j->player, &j->want) == NULL;
}

/* The slot whose player the row is: the one kept if it still is, else the first that matches. */
static uint32_t slot_of(peer_judge *j)
{
	uint32_t i;

	if (j->slot != NO_SLOT && player_is(j, j->slot)) {
		return j->slot;
	}
	for (i = 0u; i < PEER_SLOTS; i++) {
		if (player_is(j, i)) {
			return i;
		}
	}
	return NO_SLOT;
}

/* Whether the world showed the slot's client entity e at tick t, with class cls and this row. */
static bool shown_at(const peer_judge *j, uint32_t e, uint64_t t, kpnp_class_id cls, const void *row)
{
	size_t k = (size_t)(t % RING_TICKS);

	return j->past_tick[k] == t && j->past_vis[vis_at(j, t, j->slot, e)] != 0u &&
	       j->past_cls[k * j->edicts + e].v == cls.v && row_differs(j, KC_ENTITY, cls, row, past_row(j, k, e)) == NULL;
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

/* The snapshots an entity waits at most when `waiting` entities, itself among them, are visible and not shown
   fresh: a turn each (the judge's figure: it takes a snapshot to send one), and a turn lasts the snapshots the base
   is behind. No more than the ticks the judge remembers, past which a held row is no longer found. */
static uint64_t hold_limit(const peer_judge *j, uint32_t waiting)
{
	uint64_t limit = ((uint64_t)waiting + 1u) * (j->dist_most + 1u);

	return limit < RING_TICKS - 1u ? limit : RING_TICKS - 1u;
}

/* The tick of the row the snapshot the judge holds as number n showed of entity e: NO_TICK for none; *known is
   false when the judge does not hold that snapshot. */
static uint64_t shown_of(const peer_judge *j, uint64_t n, uint32_t e, bool *known)
{
	size_t at = (size_t)(n % SNAP_RING);

	*known = n != 0u && j->snap_no[at] == n;
	return *known ? j->shown[at * j->edicts + e] : NO_TICK;
}

/* An entity held back and shown with an older row (8.4): the row is the base's. */
static void held_shown(peer_judge *j, uint32_t e, kpnp_class_id cls, const void *row)
{
	bool known;
	uint64_t t;

	if (j->base == 0u) {
		fail(j, "an older row in a snapshot with no base", e, 0u);
		return;
	}
	t = shown_of(j, j->base, e, &known);
	if (known && (t == NO_TICK || !shown_at(j, e, t, cls, row))) {
		fail(j, "an older row that is not the base's", e, j->base);
	}
}

/* An entity shown with the base's row that the snapshot the client completed before did not show: it had removed the
   entity (or never had it), and the base's row shows it again. A failure naming the entity and the snapshot, except in a
   run that states limits (the judge cannot tell whether the snapshot's parts were full): counted apart. */
static void held_again(peer_judge *j, uint32_t e)
{
	bool known;
	uint64_t t = shown_of(j, j->last, e, &known);

	if (!known || j->last <= j->base || t != NO_TICK) {
		return;
	}
	j->again++;
	if (!j->limited) {
		fail(j, "an entity shown again from the base after the client removed it", e, j->number);
	}
}

/* An entity held back and shown with an older row: the base's, and not one the client had removed. */
static void held_older(peer_judge *j, uint32_t e, kpnp_class_id cls, const void *row)
{
	held_shown(j, e, cls, row);
	held_again(j, e);
}

/* An entity the world shows the client that has waited too many snapshots for its turn. */
static void held_wait(peer_judge *j, uint32_t e, uint32_t waiting, const char *what)
{
	if (j->base == 0u) {
		j->since[e]++; /* a snapshot with no base does not count */
		return;
	}
	j->held++;
	j->wait_most = j->judged - j->since[e] > j->wait_most ? j->judged - j->since[e] : j->wait_most;
	if (j->judged - j->since[e] > hold_limit(j, waiting)) {
		fail(j, what, e, j->judged - j->since[e]);
	}
}

/* Why a row the client read is none the world showed it: the entity's absence from the world or from the client's
   view, or the field that differs from the tick's row. */
static void row_wrong(peer_judge *j, uint32_t e, kpnp_class_id cls, const void *row)
{
	const kc_world *w = j->world;
	size_t k = (size_t)(w->tick % RING_TICKS);
	const kc_field *f;

	if (e == 0u || e >= j->edicts || j->past_cls[k * j->edicts + e].v != cls.v) {
		fail(j, "an entity the world does not hold", e, cls.v);
		return;
	}
	f = row_differs(j, KC_ENTITY, cls, row, past_row(j, k, e));
	if (f == NULL || j->past_vis[vis_at(j, w->tick, j->slot, e)] == 0u) {
		fail(j, "an entity the world does not show this client", e, j->slot);
		return;
	}
	(void)snprintf(j->why, sizeof j->why, "entity %u differs in %s at tick %llu", e, f->name,
		(unsigned long long)w->tick);
	j->ok = false;
}

/* The old origin of a row of the kingpin profile's entity classes. */
static const float *old_origin_of(const void *row)
{
	return ((const kk_entity *)row)->s.old_origin;
}

/* Whether the three floats are equal as numbers. */
static bool triple_equal(const float *a, const float *b)
{
	return a[0] == b[0] && a[1] == b[1] && a[2] == b[2];
}

/* How the snapshots the client completed after the base, numbered below the one judged, stand to entity e: every
   one held it (GAP_HELD), one did not (GAP_LACKS), or none lacked it and the client missed a number (GAP_MISSED). */
typedef enum gap { GAP_HELD, GAP_LACKS, GAP_MISSED } gap;

static gap base_gap(const peer_judge *j, uint32_t e)
{
	gap g = GAP_HELD;
	uint64_t k;

	for (k = j->base + 1u; k < j->number && k - j->base < SNAP_RING; k++) {
		size_t slot = (size_t)(k % SNAP_RING);

		if (j->snap_no[slot] != k) {
			g = GAP_MISSED;
		} else if (j->shown_cls[slot * j->edicts + e].v == 0u) {
			return GAP_LACKS;
		}
	}
	return g;
}

/* Whether the judge holds the snapshot that is the base of the one judged (what it showed, kept in the ring). */
static bool holds_base(const peer_judge *j)
{
	return j->base != 0u && (size_t)(j->base % SNAP_RING) != j->ring && j->snap_no[j->base % SNAP_RING] == j->base;
}

/* Whether the entity e, which the judge's base holds in a class with a fresh old origin, may be left out of the
   snapshot because it returned to the client's view: a snapshot the client completed between the base and this one did
   not hold it, so that a record from the base would not give it the old origin it missed (8.2, 8.4). An entity that
   returned and has its record taken is shown and not asked about. */
static bool removed_return(const peer_judge *j, uint32_t e)
{
	kpnp_class_id cls;

	if (!j->pc->fresh_old_origin || j->fresh_val == NULL || j->shown_cls == NULL || !holds_base(j)) {
		return false;
	}
	cls = j->shown_cls[(size_t)(j->base % SNAP_RING) * j->edicts + e];
	return cls.v != 0u && cls.v != j->pc->beam_class.v && base_gap(j, e) == GAP_LACKS;
}

/* An entity held back and left out: the base holds none of it, or it returned and its record is left out (removed). */
static void held_absent(peer_judge *j, uint32_t e)
{
	bool known;

	if (j->base != 0u && shown_of(j, j->base, e, &known) != NO_TICK && !removed_return(j, e)) {
		fail(j, "an entity of the base left out", e, j->base);
	}
}

/* What judges an entity's fresh old origin: how the entity stands to the client. */
typedef enum fresh_kind {
	FRESH_UNJUDGED,
	FRESH_BASE,      /* the base's value */
	FRESH_NEW,       /* the world's, for an entity new to the client */
	FRESH_NEW_CLASS, /* the same, the base holding it in another class */
	FRESH_RETURNED   /* the world's, for an entity that returned to the client's view */
} fresh_kind;

/* The old origins the rule allows for a fresh old origin: the one it gives, a second it allows, what the entity is
   (for the failure's name) and how it stands. */
typedef struct fresh_want {
	const float *want;
	const float *other;
	const char *what;
	fresh_kind kind;
} fresh_want;

/* The old origin the client's row of entity e in class cls (read from the world's tick - age) may have (8.2): the
   base's when the base holds it in that class and every snapshot after it held it, or when the row shown is an
   older one (the record was held back); the world's for an entity new to the client and for one that returned to its
   view with the tick's row, with the base's too when the client missed a number. Nothing is judged when the judge
   does not hold the base. */
static fresh_want fresh_want_of(const peer_judge *j, uint32_t e, kpnp_class_id cls, uint64_t age)
{
	size_t slot = (size_t)(j->base % SNAP_RING);
	size_t from = slot * j->edicts + e;
	bool known = holds_base(j);
	fresh_want x = {NULL, NULL, "a fresh field that is not the world's for an entity new to the client", FRESH_UNJUDGED};
	const float *world = old_origin_of(past_row(j, (size_t)((j->world->tick - age) % RING_TICKS), e));
	gap g;

	if (!known || j->shown_cls[from].v != cls.v) {
		if (known || j->base == 0u) {
			x.want = world;
			x.kind = known && j->shown_cls[from].v != 0u ? FRESH_NEW_CLASS : FRESH_NEW;
		}
		return x;
	}
	g = base_gap(j, e);
	if (g == GAP_HELD || age != 0u) {
		x.want = j->fresh_val + from * 3u;
		x.what = "a fresh field changed for an entity the base holds";
		x.kind = FRESH_BASE;
	} else {
		x.want = world;
		x.other = g == GAP_MISSED ? j->fresh_val + from * 3u : NULL;
		x.what = "a fresh field that is not the world's for an entity that returned to the client's view";
		x.kind = FRESH_RETURNED;
	}
	return x;
}

/* A fresh old origin (8.2): the client read `row` for entity e in class cls, from the world's tick - age; what
   fresh_want_of allows. What the snapshot shows is kept for the snapshots that have it as their base. */
static void fresh_judge(peer_judge *j, uint32_t e, kpnp_class_id cls, const void *row, uint64_t age)
{
	size_t at = j->ring * j->edicts + e;
	fresh_want x;

	if (!j->pc->fresh_old_origin || j->fresh_val == NULL || j->shown_cls == NULL) {
		return;
	}
	if (cls.v == j->pc->beam_class.v) {
		j->beam_rows++;
	} else {
		x = fresh_want_of(j, e, cls, age);
		j->fresh_base += x.kind == FRESH_BASE ? 1u : 0u;
		j->fresh_world += x.kind == FRESH_BASE || x.kind == FRESH_UNJUDGED ? 0u : 1u;
		j->fresh_class += x.kind == FRESH_NEW_CLASS ? 1u : 0u;
		j->fresh_returned += x.kind == FRESH_RETURNED ? 1u : 0u;
		if (x.want != NULL && !triple_equal(old_origin_of(row), x.want) &&
		    (x.other == NULL || !triple_equal(old_origin_of(row), x.other))) {
			fail(j, x.what, e, j->base);
		}
	}
	memcpy(j->fresh_val + at * 3u, old_origin_of(row), 3u * sizeof(float));
	j->shown_cls[at] = cls;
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
		j->fresh[e] = age == 0u;
		j->shown[j->ring * j->edicts + e] = j->world->tick - age;
		fresh_judge(j, e, j->cls[i], row, age);
		if (age == 0u) {
			j->since[e] = j->judged;
		} else {
			held_older(j, e, j->cls[i], row);
		}
	}
}

/* Each entity the world shows the client: one that has just come into view begins its wait now, and one the
   snapshot left out is held back. */
static void judge_visible(peer_judge *j)
{
	const kc_world *w = j->world;
	uint32_t waiting = 0u;
	uint32_t e;

	for (e = 1u; e < j->edicts; e++) {
		waiting += j->past_vis[vis_at(j, w->tick, j->slot, e)] != 0u && !j->fresh[e] ? 1u : 0u;
	}
	for (e = 1u; e < j->edicts && j->ok; e++) {
		bool now = j->past_vis[vis_at(j, w->tick, j->slot, e)] != 0u;

		if (now && !j->was_visible[e] && !j->fresh[e]) {
			j->since[e] = j->judged;
		}
		if (now && !j->seen[e]) {
			held_absent(j, e);
		}
		if (now && !j->fresh[e]) {
			held_wait(j, e, waiting, "an entity held back past its turn");
		}
		j->was_visible[e] = now;
	}
}

static void judge_rows(peer_judge *j, const kpnp_rows_out *out, uint64_t tick)
{
	uint32_t e;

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
	memset(j->fresh, 0, j->edicts * sizeof j->fresh[0]);
	for (e = 0u; e < j->edicts; e++) {
		j->shown[j->ring * j->edicts + e] = NO_TICK;
		j->shown_cls[j->ring * j->edicts + e] = kpnp_class_id_of(0u);
	}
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

/* Whether the clients state a rate or a number of parts, so that a snapshot's parts may be full. */
static bool states_limits(const peer_opts *o)
{
	return o->rate != 0u || o->max_parts != 0u;
}

peer_judge *peer_judge_create(const peer_opts *o)
{
	peer_judge *j = calloc(1u, sizeof *j);

	if (j == NULL) {
		return NULL;
	}
	j->seed = o->judge_seed;
	j->shift = o->judge_shift;
	j->pc = peer_classes_of(o->classes);
	j->max_entities = o->max_entities;
	j->limited = states_limits(o);
	j->ok = true;
	j->slot = NO_SLOT;
	j->edicts = judge_edicts(j->seed);
	j->ents = calloc(KC_MAX_EDICTS, sizeof *j->ents);
	j->cls = calloc(KC_MAX_EDICTS, sizeof *j->cls);
	j->rows = calloc(KC_MAX_EDICTS, ROW_STRIDE);
	j->past = calloc((size_t)RING_TICKS * j->edicts, j->pc->entity_size);
	j->past_cls = calloc((size_t)RING_TICKS * j->edicts, sizeof *j->past_cls);
	j->past_vis = calloc((size_t)RING_TICKS * PEER_SLOTS, j->edicts);
	j->shown = calloc((size_t)SNAP_RING * j->edicts, sizeof *j->shown);
	j->fresh_val = calloc((size_t)SNAP_RING * j->edicts, 3u * sizeof *j->fresh_val);
	j->shown_cls = calloc((size_t)SNAP_RING * j->edicts, sizeof *j->shown_cls);
	j->since = calloc(j->edicts, sizeof *j->since);
	j->was_visible = calloc(j->edicts, sizeof *j->was_visible);
	j->seen = calloc(j->edicts, sizeof *j->seen);
	j->fresh = calloc(j->edicts, sizeof *j->fresh);
	if (j->ents == NULL || j->cls == NULL || j->rows == NULL || j->past == NULL || j->past_cls == NULL ||
	    j->past_vis == NULL || j->shown == NULL || j->fresh_val == NULL || j->shown_cls == NULL ||
	    j->since == NULL || j->was_visible == NULL || j->seen == NULL ||
	    j->fresh == NULL) {
		peer_judge_destroy(j);
		return NULL;
	}
	return j;
}

void peer_judge_snapshot(peer_judge *j, const kpnp_client *c, kpnp_snap_num n, kpnp_snap_num base,
	kpnp_tick tick)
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
	j->base = base.v > j->shift ? base.v - j->shift : base.v; /* a shifted view reads an older snapshot's rows */
	if (base.v != 0u && n.v > base.v && n.v - base.v > j->dist_most) {
		j->dist_most = n.v - base.v;
	}
	j->ring = (size_t)(n.v % SNAP_RING);
	j->number = n.v;
	judge_rows(j, &out, tick.v);
	j->last = n.v;
	j->snap_no[j->ring] = n.v;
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

void peer_judge_stats(const peer_judge *j, uint64_t *held, uint64_t *wait_most, uint64_t *again)
{
	*again = j != NULL ? j->again : 0u;
	*held = j != NULL ? j->held : 0u;
	*wait_most = j != NULL ? j->wait_most : 0u;
}

void peer_judge_fresh_stats(const peer_judge *j, uint64_t out[5])
{
	out[0] = j != NULL ? j->fresh_base : 0u;
	out[1] = j != NULL ? j->fresh_world : 0u;
	out[2] = j != NULL ? j->fresh_class : 0u;
	out[3] = j != NULL ? j->beam_rows : 0u;
	out[4] = j != NULL ? j->fresh_returned : 0u;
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
	free(j->shown);
	free(j->fresh_val);
	free(j->shown_cls);
	free(j->since);
	free(j->was_visible);
	free(j->seen);
	free(j->fresh);
	free(j);
}
