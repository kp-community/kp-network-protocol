/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.snapenc_sweep: the snapshot encoder (sm/kpnp_snapenc.h) over seeded worlds, one SHA-256 a configuration of
   everything a snapshot leaves: after every snapshot its result, every member of its out struct, every part body,
   the client's whole block of ages, the entries the store keeps for the snapshot (each row's class, tick and packed
   bytes) and the events lost so far. Each configuration's hash is pinned, so that a change of the encoder that keeps
   what it sends, keeps and ranks keeps every hash.

   The configurations: mtu 576, 1200 and 1392; max_parts 1, 4 and 32; bases 1, 2 and 3 snapshots back, none, and a
   lag that changes every tick; two or three clients a tick, each with a budget of its own that changes every
   snapshot (credit, room or out the binding one, from every record fitting to a third of them), on the encoder's
   shared memo, and one memo too small for a tick; worlds with "event" due, removals, class changes, a class
   declared late, baselines, and an entity number past the encoder's work array; faults: a record whose entity field
   passes max_entities low enough that every snapshot reaches it, one high enough that a ranked snapshot never does,
   and a record larger than direct_max, each followed by good snapshots, and the field faults with an entity past
   the work array too; a credit below what part 0 costs. Five configurations declare the old origin of both entity
   classes fresh (8.2), each row's the origin of the tick before: bases 1 to 3 back, none, and changing, budgets that
   rank, class changes, baselines and field faults; the others carry no old origin and keep their hashes. In those
   five every snapshot is applied by the reference model over the client's map of its base: an entity the base holds
   in the same class shows the base's old origin, unless a snapshot made for the client between the base and this
   one did not hold it and its record is sent, when it shows the world's, and when it is not, the entity is not
   shown (removed); any other entity the world's; any other record held back shows the base's. Each case occurs
   (the first in the runs with bases), the first also where the world's value has changed, and entities that
   returned, with an old origin that differs from the base's, in the runs that rank, and some of them removed. A
   returned entity is never held as the base has it where the budget leaves room for its removal: a case of its own
   gives one client's records a budget from none up, a byte at a time, and the entity is held, then removed, then
   sent whole.

   In every configuration, of any class, no snapshot shows an entity as its base holds it (its record left out, or the
   entity not in the client's view) after a snapshot made for the client between the base and it lacked the entity,
   which the client may have removed: such an entity is removed, and held as the base has it only where not even its
   removal fits. The test finds that from the snapshot's parts and what the credit, the room and the buffer leave:
   those entities are counted apart (removal_full), and none where a removal fitted is allowed (removal_held). */

#include <stdio.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_bytes.h"
#include "base/kpnp_sha256.h"
#include "codec/kpnp_rowpack.h"
#include "kpnp_test_result.h"
#include "kpnp_test_snapenc.h"
#include "sm/kpnp_snapenc_impl.h"

#define BUDGET ((size_t)32 << 20)
#define ENTITIES 256u     /* the store's entity numbers, and the clients' max_entities */
#define PRESENT 112u      /* entities 1 to PRESENT - 1 come and go */
#define HIGH 200u         /* an entity number past a work array of WORK_SHORT */
#define WORK_SHORT 128u
#define TICKS 40u
#define CLIENTS 3u
#define HEADER 14u
#define ENTRY 32u
#define LAG_CYCLE 9u      /* a lag of (tick + client) mod 4 */
#define DECL_LATE 9u      /* class KTS_CLASS_OWNER's declaration, acknowledged late */
#define FAULT_LOW 2u      /* the entity of the early field fault: of class KTS_CLASS_OWNER */
#define FAULT_HIGH 107u   /* the entity of the late field fault */
#define FAULT_BIG 4u      /* the entity of the record larger than direct_max */
#define OLD_ORIGIN_Y 8u   /* old_origin.y of kp.entity and of the second class, beside origin.y at field 2 */
#define RING 4u           /* the maps a client of a fresh run keeps: its base is at most three snapshots back */

enum { SW_FAULT_NONE = 0, SW_FAULT_FIELD = 1, SW_FAULT_SIZE = 2 };

/* What a fresh run sees of the entities that return to a client's view: none; some, each sent whole; some, with
   some of them removed and some sent whole with an old origin that is not the base's. */
enum { SW_RETURNS_NONE = 0, SW_RETURNS_SENT = 1, SW_RETURNS_REMOVED = 2 };

typedef struct sw_config {
	const char *name;
	size_t direct_max;
	uint64_t max_parts;
	uint32_t lag[CLIENTS]; /* the base this many snapshots back (0: none, LAG_CYCLE: changing) */
	size_t clients;
	size_t work;           /* the encoder's work entries */
	size_t slots;
	size_t pool;
	uint32_t fault;
	uint64_t seed;
	const char *want;      /* the pinned hash */
	bool credit_low;       /* the budget's mode 5 gives a credit below part 0's cost (else every record fits) */
	uint32_t opts;         /* the classic options (KC_OPT_*): with KC_OPT_FRESH_OLD_ORIGIN the rows carry an old
	                          origin, fresh */
	uint32_t returns;      /* of a fresh run, what the reference model sees of the entities that return (SW_RETURNS_*) */
} sw_config;

/* An entity of the world. */
typedef struct sw_ent {
	bool present;
	uint32_t cls;
	uint64_t frame;
	uint64_t angle;
	uint64_t origin;
	uint64_t old_origin;  /* the origin of the tick before */
	uint64_t effects;
	size_t light;
	uint64_t owner;
	uint64_t ev;
} sw_ent;

/* A client of the run. */
typedef struct sw_client {
	uint64_t number;    /* the snapshot made last */
	bool has_last;
	uint64_t last_tick;
	kpnp_entity vis[ENTITIES];
	size_t vis_count;
} sw_client;

/* What a run saw, for the coverage checks. */
typedef struct sw_seen {
	size_t snapshots;
	size_t faults;
	size_t field_faults;
	size_t size_faults;
	size_t good_after_fault;
	size_t based_all_fit;
	size_t based_held;
	size_t third;       /* based snapshots that sent at most two fifths of their records */
	size_t late_survived; /* the late fault's entity present, its snapshot ranked and kept */
} sw_seen;

/* What the reference model showed of the fresh old origin in a fresh run's snapshots (fresh_entity). */
typedef struct sw_fresh {
	size_t kept;         /* entities the base held in the same class */
	size_t kept_changed; /* of those, the world's old origin no longer the base's */
	size_t afresh;       /* entities the base did not hold, or held in another class */
	size_t wrong;        /* entities whose old origin was not what 8.2 gives */
	size_t returned;     /* of those kept, entities a snapshot of the client above the base did not hold */
	size_t returned_stale; /* of those, shown with the world's old origin, which differs from the base's */
	size_t returned_held;  /* of those, held back, the entity still in the world in the class its base has: shown as
	                          the base holds them, which a removal that fits replaces (8.2, 8.4) */
	size_t returned_removed; /* entities of the base that returned and are not shown: removed, their record left out */
} sw_fresh;

/* The entities a run's snapshots show as their base holds them after a snapshot between lacked them: those whose
   removal would have fitted the snapshot, and those whose would not (the parts, the credit, the room or the buffer
   left no place for it). */
typedef struct sw_removal {
	size_t held;
	size_t full;
} sw_removal;

static kts *g;
static sw_removal g_rm;
static bool g_lack[ENTITIES]; /* the entities a snapshot between the one just made and its base did not hold */
static sw_ent g_world[ENTITIES];
static sw_client g_cli[CLIENTS];
static uint64_t g_rand;
static uint8_t g_light[GS_BYTES_CAP];
static uint8_t g_vis_bytes[16];
static kpnp_wval g_row[KC_MAX_FIELDS];
static uint32_t g_decl[KTS_CLASSES] = {0u, 1u, 2u, 3u, 4u, 5u, DECL_LATE, 7u};
static kpnp_snapenc_out g_out;
static bool g_fresh; /* the run's rows carry the old origin (KC_OPT_FRESH_OLD_ORIGIN) */
static kref_map *g_maps[CLIENTS][RING]; /* a fresh run's maps of each client, by snapshot number modulo RING */
static sw_fresh g_fc;

static const size_t WANTS[6] = {40u, 90u, 160u, 260u, 420u, 700u};

static uint64_t draw(uint64_t n)
{
	uint64_t z = (g_rand += UINT64_C(0x9E3779B97F4A7C15));

	z = (z ^ (z >> 30)) * UINT64_C(0xBF58476D1CE4E5B9);
	z = (z ^ (z >> 27)) * UINT64_C(0x94D049BB133111EB);
	return (z ^ (z >> 31)) % n;
}

static void put_u64(kpnp_sha256_ctx *h, uint64_t v)
{
	uint8_t b[8];
	size_t i;

	for (i = 0u; i < 8u; i++) {
		b[i] = (uint8_t)(v >> (8u * i));
	}
	kpnp_sha256_update(h, kpnp_span_of(b, sizeof b));
}

/* ---- the world ---- */

static uint32_t first_class(const sw_config *c, uint32_t e)
{
	if (c->fault == SW_FAULT_FIELD && (e == FAULT_LOW || e == FAULT_HIGH)) {
		return KTS_CLASS_OWNER;
	}
	return e % 17u == 0u ? KTS_CLASS_OWNER : (uint32_t)(KC_ENTITY + 1u);
}

/* Baselines: every eleventh entity of kp.entity (acknowledged from the start), every thirteenth of the second class
   (declared with the late class). */
static bool baselines(const sw_config *c)
{
	uint32_t e;
	bool ok = true;

	for (e = 1u; e < PRESENT && ok; e++) {
		bool b1 = e % 11u == 0u && first_class(c, e) != KTS_CLASS_OWNER;
		bool b5 = e % 13u == 0u && !b1 && first_class(c, e) != KTS_CLASS_OWNER;

		memset(g_row, 0, sizeof g_row);
		g_row[0].v = e;
		g_row[1].v = e % 200u;
		if (b1 || b5) {
			ok = kts_baseline(g, kpnp_entity_of(e), kpnp_class_id_of(b1 ? KC_ENTITY + 1u : KTS_CLASS_ENTITY2), g_row,
			                  b1 ? 8u : DECL_LATE);
		}
	}
	return ok;
}

static void world_start(const sw_config *c)
{
	uint32_t e;

	memset(g_world, 0, sizeof g_world);
	memset(g_cli, 0, sizeof g_cli);
	memset(g_light, 0x5A, sizeof g_light);
	g_rand = c->seed;
	for (e = 1u; e < PRESENT; e++) {
		g_world[e].present = draw(8u) != 0u;
		g_world[e].cls = first_class(c, e);
		g_world[e].frame = e;
		g_world[e].owner = e;
	}
}

/* The changes of one entity at tick t, of chance in ten. */
static void change(sw_ent *x, uint64_t t, uint64_t chance)
{
	if (draw(10u) < chance) {
		x->frame += 1u + draw(300u);
		x->angle = draw(2u) != 0u ? draw(256u) : x->angle;
		x->origin = draw(3u) == 0u ? draw(4000u) : x->origin;
		x->effects = draw(9u) == 0u ? draw(1000000u) : x->effects;
		x->light = draw(6u) == 0u ? (size_t)draw(GS_BYTES_CAP / 3u) : x->light;
		x->owner = draw(4u) == 0u ? draw(ENTITIES) : x->owner;
	}
	x->ev = draw(15u) == 0u ? 1u + draw(5u) + t : 0u;
}

/* The faults of a configuration at tick t, set after the changes. */
static void faults(const sw_config *c, uint64_t t)
{
	sw_ent *low = &g_world[FAULT_LOW];
	sw_ent *high = &g_world[FAULT_HIGH];

	if (c->fault == SW_FAULT_FIELD) {
		low->present = true;
		low->frame += 1u;
		low->owner = t == 20u || t == 21u || t == 33u ? ENTITIES + 7u : t % ENTITIES;
		high->present = true;
		if (t > 24u && t < 36u) {
			high->frame = 5000u; /* unchanged: taken once, then a run its base carries */
			high->owner = 1u;
		} else if (t >= 36u) {
			high->frame = 5000u + t;
			high->owner = t == 36u ? ENTITIES + 9u : 2u;
		}
	} else if (c->fault == SW_FAULT_SIZE) {
		g_world[FAULT_BIG].present = true;
		g_world[FAULT_BIG].cls = KC_ENTITY + 1u;
		g_world[FAULT_BIG].frame += 1u;
		g_world[FAULT_BIG].light = t == 15u || t == 16u ? GS_BYTES_CAP : 1u;
	}
}

static void world_step(const sw_config *c, uint64_t t)
{
	uint64_t chance = 1u + 2u * (t % 5u); /* 1 to 9 in ten */
	uint32_t e;

	for (e = 1u; e < PRESENT; e++) {
		sw_ent *x = &g_world[e];

		x->old_origin = x->origin;
		x->present = draw(20u) == 0u ? !x->present : x->present;
		if (x->cls != KTS_CLASS_OWNER && draw(40u) == 0u) {
			x->cls = x->cls == KTS_CLASS_ENTITY2 ? (uint32_t)(KC_ENTITY + 1u) : KTS_CLASS_ENTITY2;
		}
		change(x, t, chance);
	}
	g_world[HIGH].present = c->work == WORK_SHORT && t % 4u == 1u;
	g_world[HIGH].cls = KC_ENTITY + 1u;
	g_world[HIGH].frame = t;
	faults(c, t);
}

/* Entity e's row of the world into g_row. */
static const kpnp_class *row_of(uint32_t e)
{
	const sw_ent *x = &g_world[e];
	const kpnp_class *cls = g->cls[x->cls];
	size_t ev = kpnp_rowpack_kept_out(cls);
	size_t f;

	memset(g_row, 0, sizeof g_row);
	g_row[0].v = x->frame;
	if (x->cls == KTS_CLASS_OWNER) {
		g_row[1].v = x->owner;
		return cls;
	}
	g_row[1].v = x->angle;
	g_row[2].v = x->origin;
	g_row[4].v = x->effects;
	g_row[OLD_ORIGIN_Y].v = g_fresh ? x->old_origin : 0u;
	for (f = 0u; f < cls->field_count; f++) {
		if (cls->fields[f].form == 2u) {
			g_row[f].bytes = kpnp_span_of(g_light, x->light);
			if (x->light < GS_BYTES_CAP) {
				break; /* "lighting" only, unless at its most: then "parts" too */
			}
		}
	}
	if (ev != KPNP_ROWPACK_NONE) {
		g_row[ev].v = x->ev;
	}
	return cls;
}

static void world_tick(uint64_t t)
{
	uint32_t e;

	CHECK_R(kpnp_tickstore_tick_begin(g->ts, kpnp_tick_of(t)), KPNP_OK);
	for (e = 1u; e < ENTITIES; e++) {
		if (g_world[e].present) {
			const kpnp_class *cls = row_of(e);

			CHECK_R(kpnp_tickstore_tick_row(g->ts, kpnp_entity_of(e), cls, g_row), KPNP_OK);
		}
	}
	CHECK_R(kpnp_tickstore_tick_end(g->ts, true), KPNP_OK);
}

/* Client i's visible entities: most of 1 to PRESENT - 1, a pattern of its own, and for client 0 entity HIGH. */
static void visible(size_t i)
{
	sw_client *k = &g_cli[i];
	uint32_t e;

	k->vis_count = 0u;
	for (e = 1u; e < PRESENT; e++) {
		if (e % (uint32_t)(i + 5u) != 3u) {
			k->vis[k->vis_count++] = kpnp_entity_of(e);
		}
	}
	if (i == 0u) {
		k->vis[k->vis_count++] = kpnp_entity_of(HIGH);
	}
}

/* ---- one snapshot ---- */

static uint64_t lag_of(const sw_config *c, size_t i, uint64_t t)
{
	return c->lag[i] == LAG_CYCLE ? (t + i) % 4u : c->lag[i];
}

/* The budget of client i's snapshot at tick t: every record fits, or credit, room or out (or credit and room)
   binds, at a size drawn from WANTS. The late fault's snapshot of client 0 is tight, client 1's loose. */
static void budget(const sw_config *c, size_t i, uint64_t t, kpnp_snapenc_in *in)
{
	uint64_t mode = (t * 3u + i * 5u + draw(3u)) % 7u;
	size_t want = WANTS[draw(6u)];

	if (c->fault == SW_FAULT_FIELD && t == 36u) {
		mode = i == 0u ? 6u : 0u;
		want = WANTS[1];
	}
	if (c->credit_low && mode == 5u) {
		in->send.credit = 1u;
	}
	if (mode == 1u || mode == 4u || mode == 6u) {
		in->send.credit = HEADER + 4u + 60u + (mode == 6u ? WANTS[0] : want);
	}
	if (mode == 2u || mode == 4u) {
		in->send.room = ENTRY + 60u + want;
	}
	if (mode == 3u) {
		in->out = kpnp_mspan_of(g->out, 150u + want);
	}
}

static kpnp_snapenc_in input(const sw_config *c, size_t i, uint64_t t)
{
	sw_client *k = &g_cli[i];
	uint64_t lag = lag_of(c, i, t);
	uint64_t n = k->number + 1u;
	kpnp_snapenc_in in = kts_in(g, i, n, lag != 0u && n > lag ? n - lag : 0u);

	in.max_parts = c->max_parts;
	in.send.direct_max = c->direct_max;
	in.send.header = HEADER;
	in.send.entry = ENTRY;
	in.has_last = k->has_last;
	in.last_tick = kpnp_tick_of(k->last_tick);
	in.visible = k->vis;
	in.visible_count = k->vis_count;
	in.vis = kpnp_span_of(g_vis_bytes, (size_t)((t * 7u + i) % sizeof g_vis_bytes));
	in.decl_of = g_decl;
	in.decl_count = KTS_CLASSES;
	in.decl_acked = t >= 12u + 6u * i ? DECL_LATE : 8u;
	budget(c, i, t, &in);
	return in;
}

static void hash_out(kpnp_sha256_ctx *h, kpnp_result r, const kpnp_snapenc_out *o)
{
	size_t p;

	put_u64(h, (uint64_t)(int64_t)r);
	put_u64(h, o->parts);
	for (p = 0u; p < KPNP_MAX_PARTS_MAX; p++) {
		put_u64(h, o->part_end[p]);
	}
	put_u64(h, o->base.v);
	put_u64(h, o->tick.v);
	put_u64(h, o->records);
	put_u64(h, o->held);
	put_u64(h, o->events);
	put_u64(h, o->fault.what);
	put_u64(h, o->fault.entity.v);
	put_u64(h, o->fault.cls.v);
	put_u64(h, o->fault.value);
	put_u64(h, o->fault.bytes);
	put_u64(h, o->fault.limit);
	if (r == KPNP_OK && o->parts != 0u) {
		kpnp_sha256_update(h, kpnp_span_of(g->out, o->part_end[o->parts - 1u]));
	}
}

/* The snapshot the store keeps as client i's number n: each entry's entity, reference, and row. */
static void hash_kept(kpnp_sha256_ctx *h, size_t i, uint64_t n)
{
	kpnp_tickstore_snap s;
	size_t k;

	memset(&s, 0, sizeof s);
	CHECK_R(kpnp_tickstore_get(g->ts, i, kpnp_snap_num_of(n), &s), KPNP_OK);
	put_u64(h, s.num.v);
	put_u64(h, s.tick.v);
	put_u64(h, s.count);
	for (k = 0u; k < s.count; k++) {
		kpnp_tickstore_row row;

		memset(&row, 0, sizeof row);
		put_u64(h, s.entries[k].e.v);
		put_u64(h, s.entries[k].ref.h);
		CHECK_R(kpnp_tickstore_row_get(g->ts, s.entries[k].ref, &row), KPNP_OK);
		put_u64(h, row.cls.v);
		put_u64(h, row.tick.v);
		put_u64(h, row.packed.n);
		kpnp_sha256_update(h, row.packed);
	}
}

static void hash_ages(kpnp_sha256_ctx *h, size_t i)
{
	const uint8_t *block = (const uint8_t *)kpnp_tickstore_client_block(g->ts, i);
	size_t bytes = kpnp_tickstore_client_block_bytes(g->ts);
	size_t k;

	put_u64(h, block != NULL ? bytes : 0u);
	for (k = 0u; block != NULL && k + 1u < bytes; k += 2u) {
		uint16_t v;

		memcpy(&v, block + k, sizeof v);
		put_u64(h, v);
	}
}

/* What the snapshot shows of the coverage. */
static void note_seen(sw_seen *s, kpnp_result r, const kpnp_snapenc_in *in, bool after_fault)
{
	const kpnp_snapenc_out *o = &g_out;

	s->snapshots++;
	if (r != KPNP_OK) {
		s->faults++;
		s->field_faults += o->fault.what == KPNP_SNAPENC_FAULT_FIELD ? 1u : 0u;
		s->size_faults += o->fault.what == KPNP_SNAPENC_FAULT_RECORD ? 1u : 0u;
		return;
	}
	s->good_after_fault += after_fault ? 1u : 0u;
	if (o->base.v == 0u) {
		return;
	}
	s->based_all_fit += o->held == 0u && o->records >= 2u ? 1u : 0u;
	s->based_held += o->held != 0u ? 1u : 0u;
	s->third += o->held != 0u && o->records * 5u <= (o->records + o->held) * 2u ? 1u : 0u;
	s->late_survived += in->client == 0u && g_world[FAULT_HIGH].owner >= ENTITIES && o->held != 0u ? 1u : 0u;
}

/* Whether client i's snapshot n holds entity e as the newest tick's row (its record was sent) and not as its base
   holds it (the record was held back, 8.4). */
static bool shows_newest(size_t i, uint64_t n, uint32_t e)
{
	kpnp_tickstore_snap s;
	kpnp_tickstore_ref newest;
	size_t k;

	if (kpnp_tickstore_get(g->ts, i, kpnp_snap_num_of(n), &s) != KPNP_OK ||
	    kpnp_tickstore_row_of(g->ts, kpnp_entity_of(e), &newest) != KPNP_OK) {
		return false;
	}
	for (k = 0u; k < s.count; k++) {
		if (s.entries[k].e.v == e) {
			return kpnp_tickstore_ref_eq(s.entries[k].ref, newest);
		}
	}
	return false;
}

/* The entries of client i's snapshot n as the store keeps them, by entity (a ref of none for an entity without one);
   false when the store does not hold the snapshot. */
static bool kept_refs(size_t i, uint64_t n, kpnp_tickstore_ref *refs)
{
	kpnp_tickstore_snap s;
	size_t k;

	memset(refs, 0, ENTITIES * sizeof *refs);
	memset(&s, 0, sizeof s);
	if (kpnp_tickstore_get(g->ts, i, kpnp_snap_num_of(n), &s) != KPNP_OK) {
		return false;
	}
	for (k = 0u; k < s.count; k++) {
		if (s.entries[k].e.v < ENTITIES) {
			refs[s.entries[k].e.v] = s.entries[k].ref;
		}
	}
	return true;
}

/* The entities that a snapshot of client i numbered above from and below n, which the store still holds, did not
   hold: the one place this file asks whether a snapshot between lacked an entity (the store's answer is the one the
   library reads). */
static void lacking_between(size_t i, uint64_t from, uint64_t n, bool *lack)
{
	kpnp_tickstore_ref refs[ENTITIES];
	uint64_t k;
	uint32_t e;

	memset(lack, 0, ENTITIES * sizeof *lack);
	for (k = from + 1u; k < n; k++) {
		if (!kept_refs(i, k, refs)) {
			continue;
		}
		for (e = 0u; e < ENTITIES; e++) {
			lack[e] = lack[e] || refs[e].h == 0u;
		}
	}
}

/* Whether the removal of entity e (its number's varint and one byte) would have fitted the snapshot just made into
   g_out: in its last part, or in a part of its own while the parts are below their cap, as the credit (the header and
   the framed body of each part), the room (the entry and the body of each), out and direct_max leave. */
static bool removal_fits(const kpnp_snapenc_in *in, uint32_t e)
{
	const kpnp_msg_type snap = kpnp_msg_type_of(KPNP_MSG_SNAP);
	size_t rem = kpnp_varint_size(e) + 1u;
	size_t last = g_out.part_end[g_out.parts - 1u] - (g_out.parts > 1u ? g_out.part_end[g_out.parts - 2u] : 0u);
	size_t head = kpnp_varint_size(in->level.v) + kpnp_varint_size(in->number.v) +
	              kpnp_varint_size(in->number.v - g_out.base.v) + kpnp_varint_size(g_out.tick.v) +
	              kpnp_varint_size((uint64_t)g_out.parts * 2u);
	uint64_t credit = 0u;
	uint64_t room = 0u;
	size_t k;

	for (k = 0u; k < g_out.parts; k++) {
		size_t body = g_out.part_end[k] - (k > 0u ? g_out.part_end[k - 1u] : 0u);

		credit += (uint64_t)in->send.header + kpnp_framed_size(snap, body);
		room += (uint64_t)in->send.entry + body;
	}
	if (last + rem <= in->send.direct_max && g_out.part_end[g_out.parts - 1u] + rem <= in->out.n &&
	    credit - kpnp_framed_size(snap, last) + kpnp_framed_size(snap, last + rem) <= in->send.credit &&
	    room + rem <= in->send.room) {
		return true;
	}
	return g_out.parts < kpnp_snapenc_parts_cap(in, g_out.base.v != 0u) && head + rem <= in->send.direct_max &&
	       g_out.part_end[g_out.parts - 1u] + head + rem <= in->out.n &&
	       credit + in->send.header + kpnp_framed_size(snap, head + rem) <= in->send.credit &&
	       room + in->send.entry + head + rem <= in->send.room;
}

/* The entities client i's snapshot n holds as its base (a snapshot of the client numbered base) holds them, not as the
   newest tick's row, though a snapshot of the client between the two did not hold them: those whose removal would have
   fitted the snapshot (g_rm.held) and those whose would not (g_rm.full). */
static void removal_count(const kpnp_snapenc_in *in, size_t i, uint64_t n, uint64_t base)
{
	kpnp_tickstore_ref now[ENTITIES];
	kpnp_tickstore_ref was[ENTITIES];
	kpnp_tickstore_ref newest;
	uint32_t e;

	if (!kept_refs(i, n, now) || !kept_refs(i, base, was)) {
		TEST_CHECK_(false, "client %llu: snapshot %llu and its base %llu are in the store", (unsigned long long)i,
		            (unsigned long long)n, (unsigned long long)base);
		return;
	}
	for (e = 1u; e < ENTITIES; e++) {
		bool older = kpnp_tickstore_row_of(g->ts, kpnp_entity_of(e), &newest) != KPNP_OK ||
		             !kpnp_tickstore_ref_eq(now[e], newest);

		if (now[e].h != 0u && kpnp_tickstore_ref_eq(now[e], was[e]) && older && g_lack[e]) {
			g_rm.held += removal_fits(in, e) ? 1u : 0u;
			g_rm.full += removal_fits(in, e) ? 0u : 1u;
		}
	}
}

/* Client i's snapshot n, just made into g_out from in: its entities shown again from the base after the client may have
   removed them, counted by whether a removal would have fitted. */
static void removal_check(const kpnp_snapenc_in *in, size_t i, uint64_t n)
{
	if (g_out.base.v != 0u) {
		removal_count(in, i, n, g_out.base.v);
	}
}

/* How client i's snapshot n shows entity e, which its base holds in the same class. */
typedef enum kept_how {
	KEPT_BASE,          /* no snapshot of the client above the base lacked e */
	KEPT_RETURNED_SENT, /* one did (e returned), and the record was sent */
	KEPT_RETURNED_HELD  /* one did, and the snapshot shows e as the base holds it */
} kept_how;

static kept_how kept_how_of(size_t i, uint64_t n, uint32_t e)
{
	if (!g_lack[e]) {
		return KEPT_BASE;
	}
	return shows_newest(i, n, e) ? KEPT_RETURNED_SENT : KEPT_RETURNED_HELD;
}

/* The old origin 8.2 gives an entity the base holds in the same class with old origin "was": the world's when a
   snapshot of the client above the base did not hold it and its record was sent, else the base's (a record held back
   leaves the client the base's). */
static uint64_t kept_want(kept_how how, uint64_t was, uint32_t e)
{
	return how == KEPT_RETURNED_SENT ? g_world[e].old_origin : was;
}

/* Whether entity e is in client i's visible list. */
static bool is_visible(size_t i, uint32_t e)
{
	size_t k;

	for (k = 0u; k < g_cli[i].vis_count; k++) {
		if (g_cli[i].vis[k].v == e) {
			return true;
		}
	}
	return false;
}

/* Whether the old origin of class id is fresh. */
static bool old_origin_fresh(uint32_t id)
{
	const kref_class *c = kref_class_of(g->model, id);

	return c != NULL && c->field_count > OLD_ORIGIN_Y && (c->field[OLD_ORIGIN_Y].flags & KPNP_FIELD_FRESH) != 0u;
}

/* 8.2: entity e of client i's snapshot n, map m, applied over base (NULL: none): an entity that the base holds in the
   class the newest tick gives it, with a fresh old origin, visible, and not in the snapshot, was removed: its
   record was left out, and no snapshot holds it as the base has it. Only an entity that returned is removed: a
   snapshot of the client between the base and this one lacked it. */
static void fresh_removed(const kref_map *base, const kref_map *m, uint32_t e, size_t i, uint64_t n)
{
	if (base != NULL && base->held[e] && !m->held[e] && g_world[e].present && base->cls[e] == g_world[e].cls &&
	    old_origin_fresh(base->cls[e]) && is_visible(i, e)) {
		TEST_CHECK_(g_lack[e], "client %llu snapshot %llu: entity %u removed, though it "
		            "did not return", (unsigned long long)i, (unsigned long long)n, (unsigned)e);
		g_fc.returned_removed++;
	}
}

/* The counts of entity e, which the snapshot shows as how says with old origin v, and whose base holds the old origin
   "was" in the class it has. */
static void fresh_count_kept(const kref_map *base, uint32_t e, kept_how how, uint64_t was, uint64_t v)
{
	g_fc.kept++;
	g_fc.kept_changed += v != g_world[e].old_origin ? 1u : 0u;
	g_fc.wrong += v != kept_want(how, was, e) ? 1u : 0u;
	g_fc.returned += how != KEPT_BASE ? 1u : 0u;
	g_fc.returned_stale += how == KEPT_RETURNED_SENT && was != g_world[e].old_origin ? 1u : 0u;
	g_fc.returned_held += how == KEPT_RETURNED_HELD && g_world[e].present && g_world[e].cls == base->cls[e] ? 1u : 0u;
}

/* 8.2: entity e of client i's snapshot n, map m, applied over base (NULL: none). */
static void fresh_entity(const kref_map *base, const kref_map *m, uint32_t e, size_t i, uint64_t n)
{
	const kref_class *c = m->held[e] ? kref_class_of(g->model, m->cls[e]) : NULL;
	size_t at = (size_t)e * m->max_fields + OLD_ORIGIN_Y;
	uint64_t v;

	if (c == NULL || c->field_count <= OLD_ORIGIN_Y || (c->field[OLD_ORIGIN_Y].flags & KPNP_FIELD_FRESH) == 0u) {
		return;
	}
	v = m->val[at].v;
	if (base != NULL && base->held[e] && base->cls[e] == m->cls[e]) {
		fresh_count_kept(base, e, kept_how_of(i, n, e), base->val[(size_t)e * base->max_fields + OLD_ORIGIN_Y].v, v);
	} else {
		g_fc.afresh++;
		g_fc.wrong += v != g_world[e].old_origin ? 1u : 0u;
	}
}

/* Client i's snapshot of a fresh run, just made into g_out as number n, applied over the client's map of its
   base, and each entity judged by 8.2. */
static void fresh_check(const sw_config *c, size_t i, uint64_t n)
{
	kref_map *base = g_out.base.v != 0u ? g_maps[i][g_out.base.v % RING] : NULL;
	kref_map *m = g_maps[i][n % RING];
	kref_result r;
	uint32_t e;

	TEST_CHECK_(base == NULL || base->number == g_out.base.v, "%s: client %llu holds base %llu", c->name,
	            (unsigned long long)i, (unsigned long long)g_out.base.v);
	r = kts_apply(g, &g_out, base, m);
	TEST_CHECK_(r == KREF_OK, "%s: snapshot %llu of client %llu applied: %d (%s)", c->name, (unsigned long long)n,
	            (unsigned long long)i, (int)r, g->model->why != NULL ? g->model->why : "-");
	for (e = 1u; r == KREF_OK && e < ENTITIES; e++) {
		fresh_entity(base, m, e, i, n);
		fresh_removed(base, m, e, i, n);
	}
}

/* What the snapshot just made is judged by (8.2 in a fresh run; in every run, no entity shown again from its base). */
static void check_kept(const sw_config *c, const kpnp_snapenc_in *in, size_t i, uint64_t n)
{
	if (g_out.base.v != 0u) {
		lacking_between(i, g_out.base.v, n, g_lack);
	} else {
		memset(g_lack, 0, sizeof g_lack);
	}
	if (g_fresh) {
		fresh_check(c, i, n);
	}
	removal_check(in, i, n);
}

static void one_snapshot(kpnp_sha256_ctx *h, const sw_config *c, size_t i, uint64_t t, sw_seen *s)
{
	sw_client *k = &g_cli[i];
	kpnp_snapenc_in in = input(c, i, t);
	kpnp_snapenc_stats st;
	kpnp_result r;
	bool after_fault = s->faults != 0u;

	if (in.acked.v != 0u) {
		CHECK_R(kpnp_tickstore_drop_below(g->ts, i, in.acked), KPNP_OK);
	}
	r = kpnp_snapenc_make(g->enc, g->ts, &in, &g_out);
	hash_out(h, r, &g_out);
	if (r == KPNP_OK) {
		hash_kept(h, i, in.number.v);
		check_kept(c, &in, i, in.number.v);
		k->has_last = true;
		k->last_tick = t;
	}
	hash_ages(h, i);
	memset(&st, 0, sizeof st);
	kpnp_snapenc_stats_get(g->enc, &st);
	put_u64(h, st.events_lost);
	k->number = in.number.v;
	note_seen(s, r, &in, after_fault);
}

/* ---- the configurations ---- */

#define WORK ENTITIES
#define SLOTS 4096u
#define POOL ((size_t)1 << 18)

static const sw_config CONFIGS[] = {
	{"mtu576_parts1_ages123", 558u, 1u, {1u, 2u, 3u}, 3u, WORK, SLOTS, POOL, SW_FAULT_NONE, 11u,
	 "08ba1a448b9b99daf66a0c7ed1b8cc05162a8104ac36c4e5d2d22c9ce2127057", false, 0u, SW_RETURNS_NONE},
	{"mtu1200_parts4_ages12_none", 1182u, 4u, {1u, 2u, 0u}, 3u, WORK, SLOTS, POOL, SW_FAULT_NONE, 12u,
	 "4ddae953067b4a69d6e49a7f903a3f237d16b29915859b8e20248bcb3951853a", false, 0u, SW_RETURNS_NONE},
	{"mtu1392_parts32_ages31_none", 1374u, 32u, {3u, 1u, 0u}, 3u, WORK, SLOTS, POOL, SW_FAULT_NONE, 13u,
	 "16dd90078c5ef39050c699a81bcd521345b36ccd036fa2f80bf078700d0d4022", false, 0u, SW_RETURNS_NONE},
	{"mtu576_parts32_lag_changing", 558u, 32u, {LAG_CYCLE, LAG_CYCLE, LAG_CYCLE}, 3u, WORK, SLOTS, POOL,
	 SW_FAULT_NONE, 14u,
	 "80c607459663b9cfd92e4150df97cb9e268e83b220f24fd46ce639bd76365fee", false, 0u, SW_RETURNS_NONE},
	{"mtu1200_parts1_no_base", 1182u, 1u, {0u, 0u, 0u}, 2u, WORK, SLOTS, POOL, SW_FAULT_NONE, 15u,
	 "fa725a01ac8fbf6b1fd234c3522bb584e989ac5f10ba0d48b95b285cb6cf83f0", false, 0u, SW_RETURNS_NONE},
	{"mtu1392_parts4_lag_changing", 1374u, 4u, {LAG_CYCLE, LAG_CYCLE, 0u}, 3u, WORK, SLOTS, POOL, SW_FAULT_NONE,
	 16u,
	 "a681295c1364a1aa14ba4f99f75b270b062a604ed58d7d456641b2d69a7ccaab", false, 0u, SW_RETURNS_NONE},
	{"mtu576_parts4_ages2", 558u, 4u, {2u, 2u, 2u}, 3u, WORK, SLOTS, POOL, SW_FAULT_NONE, 17u,
	 "d992af0aaba0e8bc1664e7ccf4b396ee902874413c8195c1536fa46d4a05d0f8", false, 0u, SW_RETURNS_NONE},
	{"memo_too_small", 1182u, 4u, {1u, 2u, 3u}, 3u, WORK, KPNP_SNAPENC_SLOTS_MIN, 512u, SW_FAULT_NONE, 18u,
	 "4a04e845616dff6affeb23d3a808f34d0665a9bb1da8b2f3c92b9578689662de", false, 0u, SW_RETURNS_NONE},
	{"past_the_work_array", 1182u, 4u, {1u, 2u, 0u}, 3u, WORK_SHORT, SLOTS, POOL, SW_FAULT_NONE, 19u,
	 "3d9360d098e2bdfc01748ba2365a15520a78b72a93c6f0fcf64163674816ea57", false, 0u, SW_RETURNS_NONE},
	{"field_faults", 1182u, 4u, {1u, 1u, 0u}, 3u, WORK, SLOTS, POOL, SW_FAULT_FIELD, 20u,
	 "4077ee68a2bbbff1c62ac3bc85d66d8d7a028bdb90125dbcfac56b88fa16b4bd", false, 0u, SW_RETURNS_NONE},
	{"record_larger_than_direct_max", 120u, 4u, {1u, 2u, 0u}, 3u, WORK, SLOTS, POOL, SW_FAULT_SIZE, 21u,
	 "9ecd3d1f975ef08dcd3f2fc0aa748c55afdd884d1a3efb9500faacb3bc24bf2b", false, 0u, SW_RETURNS_NONE},
	{"field_faults_past_the_work_array", 1182u, 4u, {1u, 1u, 0u}, 3u, WORK_SHORT, SLOTS, POOL, SW_FAULT_FIELD, 22u,
	 "9bb82c90414dd3148be241a206df18c1e6555667d4fc8d0518bba3c00ffd053c", false, 0u, SW_RETURNS_NONE},
	{"credit_below_part_0", 1182u, 4u, {1u, 2u, 3u}, 3u, WORK, SLOTS, POOL, SW_FAULT_NONE, 23u,
	 "cb4e849d9699d56ebc9d44eba08dbeaff6925c53c9510c682d8596eb1c774fa5", true, 0u, SW_RETURNS_NONE},
	/* The first three fresh runs have entities that return to a client's view (8.2): a snapshot of the client above the
	   base did not hold the entity, so its record starts afresh and is longer than a record from the base; where it
	   is not taken (8.4) the entity is removed, so that the snapshot's entries and bytes lack it where they would hold
	   the base's row of it. The first two remove some (255 and 81 records) and send others whole with an old origin
	   that is not the base's; the third removes none. The last two have no such entity (no base; faults that stop the
	   snapshots first). */
	{"fresh_mtu1200_parts4_ages123", 1182u, 4u, {1u, 2u, 3u}, 3u, WORK, SLOTS, POOL, SW_FAULT_NONE, 24u,
	 "3fbf31f88a79deca545c68b003b42659bffed77f57aa5539cf86254a2245c371", false, KC_OPT_FRESH_OLD_ORIGIN,
	 SW_RETURNS_REMOVED},
	{"fresh_mtu576_parts32_ages13_none", 558u, 32u, {1u, 3u, 0u}, 3u, WORK, SLOTS, POOL, SW_FAULT_NONE, 25u,
	 "c18a5ded775587a3e99ebad09a4768accad5d6e39ec4e4f7069d688572574fc6", false, KC_OPT_FRESH_OLD_ORIGIN,
	 SW_RETURNS_REMOVED},
	{"fresh_mtu1392_parts4_lag_changing", 1374u, 4u, {LAG_CYCLE, LAG_CYCLE, LAG_CYCLE}, 3u, WORK, SLOTS, POOL,
	 SW_FAULT_NONE, 26u,
	 "5a1ee3d31f8762e85cddff70153b99355da852b6b05c578fc61878654a3d1aaf", false, KC_OPT_FRESH_OLD_ORIGIN, SW_RETURNS_SENT},
	{"fresh_mtu1200_parts1_no_base", 1182u, 1u, {0u, 0u, 0u}, 2u, WORK, SLOTS, POOL, SW_FAULT_NONE, 27u,
	 "34e7ad2e1fda889717f76d2e0dceecaa04a9b00beb5de65a09dcedc79b99daf4", false, KC_OPT_FRESH_OLD_ORIGIN, SW_RETURNS_NONE},
	{"fresh_field_faults", 1182u, 4u, {1u, 1u, 0u}, 3u, WORK, SLOTS, POOL, SW_FAULT_FIELD, 28u,
	 "6928bc167ebfd7a2afd85bc369654cd777fa80b8679a49900b1b3d7e81c89898", false, KC_OPT_FRESH_OLD_ORIGIN, SW_RETURNS_NONE},
};

static void check_seen(const sw_config *c, const sw_seen *s)
{
	printf("%s: %llu snapshots, %llu faults (%llu field, %llu size), %llu good after one, based: %llu all fit, "
	       "%llu held, %llu a third or less, late fault passed %llu\n",
	       c->name, (unsigned long long)s->snapshots, (unsigned long long)s->faults,
	       (unsigned long long)s->field_faults, (unsigned long long)s->size_faults,
	       (unsigned long long)s->good_after_fault, (unsigned long long)s->based_all_fit,
	       (unsigned long long)s->based_held, (unsigned long long)s->third, (unsigned long long)s->late_survived);
	if (c->fault == SW_FAULT_NONE) {
		TEST_CHECK_(s->faults == 0u, "%s: no fault", c->name);
	} else {
		TEST_CHECK_(s->faults != 0u && s->good_after_fault != 0u, "%s: faults, then good snapshots", c->name);
		TEST_CHECK(c->fault != SW_FAULT_FIELD || (s->field_faults == s->faults && s->late_survived != 0u));
		TEST_CHECK(c->fault != SW_FAULT_SIZE || s->size_faults == s->faults);
	}
	if (c->lag[0] != 0u) {
		TEST_CHECK_(s->based_all_fit != 0u && s->based_held != 0u && s->third != 0u, "%s: budgets", c->name);
	}
}

/* The encoder's counts at the end of a run: the fallback to the rule without a base taken past the work array
   only, the memo full only where it is too small, and with a base records both written straight into parts and
   staged for a rank. */
static void check_counts(const sw_config *c)
{
	kpnp_snapenc_stats st;

	memset(&st, 0, sizeof st);
	kpnp_snapenc_stats_get(g->enc, &st);
	printf("%s: unranked %llu, not remembered %llu, staged %llu, direct %llu\n", c->name,
	       (unsigned long long)st.unranked, (unsigned long long)st.not_remembered,
	       (unsigned long long)st.records_staged, (unsigned long long)st.records_direct);
	TEST_CHECK_((st.unranked != 0u) == (c->work == WORK_SHORT), "%s: unranked %llu", c->name,
	            (unsigned long long)st.unranked);
	TEST_CHECK_((st.not_remembered != 0u) == (c->slots == KPNP_SNAPENC_SLOTS_MIN), "%s: not remembered %llu",
	            c->name, (unsigned long long)st.not_remembered);
	TEST_CHECK_(c->lag[0] == 0u || (st.records_direct != 0u && st.records_staged != 0u), "%s: direct and staged",
	            c->name);
}

/* A fresh run's maps made (else none), and the counts cleared. */
static bool fresh_open(void)
{
	size_t i;
	size_t k;
	bool ok = true;

	memset(&g_fc, 0, sizeof g_fc);
	for (i = 0u; i < CLIENTS; i++) {
		for (k = 0u; k < RING; k++) {
			g_maps[i][k] = g_fresh ? kref_map_create(ENTITIES, KC_MAX_FIELDS, (size_t)ENTITIES * 2u * GS_BYTES_CAP)
			                       : NULL;
			ok = ok && (!g_fresh || g_maps[i][k] != NULL);
		}
	}
	return ok;
}

/* Whether a client of the configuration takes bases. */
static bool has_bases(const sw_config *c)
{
	size_t i;

	for (i = 0u; i < c->clients; i++) {
		if (c->lag[i] != 0u) {
			return true;
		}
	}
	return false;
}

/* 8.2 held in every snapshot of a fresh run, each case seen (an entity kept from the base only in a run with
   bases); the maps released. */
static void fresh_close(const sw_config *c)
{
	size_t i;
	size_t k;

	if (g_fresh) {
		printf("%s: fresh old origins kept %llu (changed in the world %llu), afresh %llu, returned %llu (stale %llu, "
		       "held back %llu), removed %llu, wrong %llu\n", c->name, (unsigned long long)g_fc.kept,
		       (unsigned long long)g_fc.kept_changed, (unsigned long long)g_fc.afresh,
		       (unsigned long long)g_fc.returned, (unsigned long long)g_fc.returned_stale,
		       (unsigned long long)g_fc.returned_held, (unsigned long long)g_fc.returned_removed,
		       (unsigned long long)g_fc.wrong);
		TEST_CHECK_(g_fc.wrong == 0u && (g_fc.kept_changed != 0u) == has_bases(c) && g_fc.afresh != 0u,
		            "%s: 8.2 held, each case seen", c->name);
		TEST_CHECK_(g_fc.returned_held == 0u, "%s: %llu returned entities held as the base has them, none removed",
		            c->name, (unsigned long long)g_fc.returned_held);
		TEST_CHECK_((g_fc.returned != 0u) == (c->returns != SW_RETURNS_NONE) &&
		            (g_fc.returned_removed != 0u) == (c->returns == SW_RETURNS_REMOVED) &&
		            (c->returns != SW_RETURNS_REMOVED || g_fc.returned_stale != 0u),
		            "%s: entities that returned %llu (stale %llu), removed %llu, as the run has them (%u)", c->name,
		            (unsigned long long)g_fc.returned, (unsigned long long)g_fc.returned_stale,
		            (unsigned long long)g_fc.returned_removed, (unsigned)c->returns);
	}
	for (i = 0u; i < CLIENTS; i++) {
		for (k = 0u; k < RING; k++) {
			kref_map_destroy(g_maps[i][k]);
			g_maps[i][k] = NULL;
		}
	}
}

/* The entities shown again from the base after the client may have removed them: none where a removal would have
   fitted. */
static void removal_close(const sw_config *c)
{
	printf("%s: shown again from the base after a snapshot between lacked them: %llu where a removal fitted "
	       "(removal_held), %llu where none did (removal_full)\n", c->name, (unsigned long long)g_rm.held,
	       (unsigned long long)g_rm.full);
	TEST_CHECK_(g_rm.held == 0u, "%s: %llu entities shown as the base has them after a snapshot between lacked them, "
	            "though their removal fitted", c->name, (unsigned long long)g_rm.held);
}

static void run(const sw_config *c)
{
	kts_config kc = {BUDGET, CLIENTS, ENTITIES, ENTITIES, c->slots, c->pool};
	kpnp_sha256_ctx h;
	kpnp_sha256 d;
	char hex[KPNP_SHA256_HEX_SIZE];
	sw_seen seen;
	bool ok = kts_open_opts(&g, &kc, c->work, c->opts);
	uint64_t t;
	size_t i;

	TEST_CHECK_(ok, "%s: the fixture opens", c->name);
	g_fresh = (c->opts & KC_OPT_FRESH_OLD_ORIGIN) != 0u;
	ok = fresh_open() && ok;
	TEST_CHECK_(ok, "%s: the maps are made", c->name);
	memset(&seen, 0, sizeof seen);
	memset(&g_rm, 0, sizeof g_rm);
	kpnp_sha256_init(&h);
	world_start(c);
	ok = ok && baselines(c);
	for (i = 0u; i < c->clients; i++) {
		visible(i);
	}
	for (t = 1u; ok && t <= TICKS; t++) {
		world_step(c, t);
		world_tick(t);
		for (i = 0u; i < c->clients; i++) {
			one_snapshot(&h, c, i, t, &seen);
		}
	}
	d = kpnp_sha256_final(&h);
	kpnp_sha256_hex(&d, hex);
	TEST_CHECK_(ok && strcmp(hex, c->want) == 0, "%s: hash %s, pinned %s", c->name, hex, c->want);
	check_seen(c, &seen);
	check_counts(c);
	fresh_close(c);
	removal_close(c);
	TEST_CHECK(kts_close());
}

static void sweep(void)
{
	size_t k;

	for (k = 0u; k < sizeof CONFIGS / sizeof CONFIGS[0]; k++) {
		run(&CONFIGS[k]);
	}
}

/* How a snapshot of client 0 shows entity 1. */
typedef enum shown_how { SHOWN_HELD, SHOWN_REMOVED, SHOWN_WHOLE } shown_how;

static shown_how shown_as(uint64_t n)
{
	kpnp_tickstore_snap s;
	kpnp_tickstore_ref newest;
	size_t k;

	memset(&s, 0, sizeof s);
	CHECK_R(kpnp_tickstore_get(g->ts, 0u, kpnp_snap_num_of(n), &s), KPNP_OK);
	CHECK_R(kpnp_tickstore_row_of(g->ts, kpnp_entity_of(1u), &newest), KPNP_OK);
	for (k = 0u; k < s.count; k++) {
		if (s.entries[k].e.v == 1u) {
			return kpnp_tickstore_ref_eq(s.entries[k].ref, newest) ? SHOWN_WHOLE : SHOWN_HELD;
		}
	}
	return SHOWN_REMOVED;
}

/* 8.2, 8.4: an entity of a class with a fresh field that returned to a client's view (its base holds it, the snapshot
   after did not) and whose whole record does not fit is removed, so that no later record leaves the client with the
   fresh values it missed; only when the removal does not fit either is it held as the base has it. Snapshots of
   one client on one base, the records' budget rising one byte at a time from none: held, then removed, then the
   record whole. */
static void returned_removal_or_hold(void)
{
	kts_config kc = {BUDGET, CLIENTS, ENTITIES, ENTITIES, SLOTS, POOL};
	const kpnp_class *cls;
	kpnp_entity vis = kpnp_entity_of(1u);
	size_t over;
	size_t part0 = 0u;
	size_t seen[3] = {0u, 0u, 0u};
	shown_how last = SHOWN_HELD;
	size_t b;

	TEST_ASSERT(kts_open_opts(&g, &kc, WORK, KC_OPT_FRESH_OLD_ORIGIN));
	cls = g->cls[KC_ENTITY + 1u];
	over = HEADER + (kpnp_framed_size(kpnp_msg_type_of(KPNP_MSG_SNAP), 1200u) - 1200u);
	for (b = 1u; b <= 3u; b++) {
		kpnp_snapenc_in in = kts_in(g, 0u, b, b >= 2u ? 1u : 0u);

		kts_tick(g, b, cls, 1u, 100u * b);
		in.visible = b == 2u ? NULL : &vis; /* snapshot 2 does not show the entity */
		in.visible_count = b == 2u ? 0u : 1u;
		in.max_parts = 1u;
		in.send.credit = b == 3u ? 0u : UINT64_C(1) << 30;
		CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
		part0 = g_out.part_end[0];
	}
	TEST_CHECK_(shown_as(3u) == SHOWN_HELD, "no room: the entity is held");
	seen[SHOWN_HELD]++;
	for (b = 1u; b <= 28u && last != SHOWN_WHOLE; b++) {
		uint64_t n = 3u + b;
		kpnp_snapenc_in in = kts_in(g, 0u, n, 1u);
		shown_how how;

		in.visible = &vis;
		in.visible_count = 1u;
		in.max_parts = 1u;
		in.send.credit = over + part0 + b;
		CHECK_R(kpnp_snapenc_make(g->enc, g->ts, &in, &g_out), KPNP_OK);
		how = shown_as(n);
		TEST_CHECK_(how >= last, "snapshot %llu, %llu bytes: shown as %u after %u", (unsigned long long)n,
		            (unsigned long long)b, (unsigned)how, (unsigned)last);
		TEST_CHECK_(how != SHOWN_HELD || g_out.held == 1u, "held: the snapshot counts it");
		TEST_CHECK_(how != SHOWN_REMOVED || (g_out.held == 0u && g_out.records == 1u), "removed: one record, none held");
		if (how > last) {
			last = how;
		}
		seen[how]++;
	}
	TEST_CHECK_(seen[SHOWN_HELD] != 0u && seen[SHOWN_REMOVED] != 0u && last == SHOWN_WHOLE,
	            "held %llu, removed %llu, whole %d", (unsigned long long)seen[SHOWN_HELD],
	            (unsigned long long)seen[SHOWN_REMOVED], last == SHOWN_WHOLE);
	TEST_CHECK(kts_close());
}

TEST_LIST = {
	{"sweep", sweep},
	{"returned_removal_or_hold", returned_removal_or_hold},
	{NULL, NULL}
};
