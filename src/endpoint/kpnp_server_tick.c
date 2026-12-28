/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The server's tick (8.1): the world at one tick, shared by every client. Each present row is judged and turned
   into wire values once (kpnp_bind_from_row, the one judge of a value no client could be sent) and packed into the
   tick store (sm/kpnp_tickstore.h); no pointer into the caller's rows is kept.

   The count. kpnp_rows.count is the number of rows a tick gives; every entity number from it on is absent, as a
   row of class 0 is (kpnp/kpnp.h). The capacity is the limit of the caller's entity array, the same for the whole
   level. A level that states entity_capacity has it from the start: a count above it is KPNP_E_INVALID, judged
   before anything is stored, and a count below it is a tick whose rows from the count on are absent (a count of
   0 is a tick with no entities). Otherwise the level's first stored tick fixes the capacity at its count: a
   present row at or beyond it in a later tick of the level is KPNP_E_INVALID. Until a tick of the level is
   stored, each call's count stands.

   The store. It lives in an arena of its own over the server's allocator, made at the first tick and made again
   at the first tick of a level that it cannot hold: more entity numbers than it was made for (the level's
   capacity, else the first count, at least TICK_ENTITIES_LEAST) or a row of the level's entity and player
   classes larger than its page. Any other level's first tick resets it. A server states no max_entities of its
   own (4.5: that is a client's limit), so the capacity sizes the store, and a tick of fewer rows than a stated
   capacity does not make it smaller. A capacity past KPNP_TICKSTORE_ENTITIES_MAX, or a class declared after the
   first tick whose rows are larger than the page, has no room: such a row is KPNP_E_NOMEM.

   The budget. tick_store_budget holds the store and the connections' level blocks (kpnp_server_impl.h), two a
   connection: each block takes at most a quarter of a connection's share of the budget, and at most
   KPNP_SRV_LEVEL_BLOCK, and the store takes the rest, at least half. A budget of 0 gives each block
   KPNP_SRV_LEVEL_BLOCK and the store kpnp_tickstore_default_budget for the connections and the entity numbers it
   is made for. The level blocks are arenas of their own over the allocator, counted against the budget here.
   A level with an entity class that has a fresh field (8.2) has the store keep presence (kpnp_tickstore.h): two
   bytes for each client slot, which is max_connections plus max_pending, and entity number the store is made for.
   A default budget grows by what that adds to the store's fixed part, so that its pages are as many as without it but
   for the page directory's entries, which follow the budget;
   a budget set by the caller is not raised, and holds presence inside it. A class declared after the level's first
   tick is stored is not seen until the next level: the store has no presence for it, and the encoder sends the
   record of an entity of that class whole whenever the client's base is not its newest snapshot.

   The encoder (sm/kpnp_snapenc.h) and the part buffer of the snapshots (kpnp_server_snap.c) live in the store's
   arena and come out of its share: they are taken first, so that a reset of the store, which gives back what was
   taken after its fixed part, leaves them, and the store is given the rest. The buffer holds the parts of one
   snapshot, SNAP_OUT_BYTES: the direct queue takes no more at once (8 x (KPNP_MTU_MAX + 32) bytes with the queue
   entries). The encoder remembers the records of a tick in slots, the power of two at or above four for each
   entity number the store is made for, and ENC_POOL_PER_SLOT bytes of records each; it takes at most an
   ENC_SHARE-th of the store's share, fewer slots when that is less (a record it cannot remember is computed again
   for each client). A new level's encoder forgets its records when the store is reset.

   Hold-back with a base. Its memory is taken whole or not at all: the encoder's work entry for each entity number
   the store is made for, with its staging buffer, and the ages (kpnp_snapenc_ages_bytes) in each client's level
   block of the store. It is taken when the encoder's least configuration with the work array fits that
   ENC_SHARE-th, and the store's fixed part with the blocks, three pages, that ENC_SHARE-th and the part buffer fit
   the share; so a budget that holds the store without it is never refused for it. Otherwise neither is taken, and
   a snapshot with a base is made by the rule with no base.

   The shadow. A row that equals the row of the tick before is neither judged nor packed again: the store copies the
   newest tick's packed row (kpnp_tickstore_tick_same). For that the server keeps, for each entity number the store
   is made for, the bytes of the caller's row that its binding reads (kpnp_bind_member_bytes, at most shadow_row of
   them, the greatest of the level's entity classes) and the class they were read under. It is taken in an arena of
   its own over the allocator, outside the store's share, so the store holds as many pages, and evicts as often, as
   it would without it; it is taken only when tick_store_budget is 0 (a configured budget is a ceiling for the store
   and the blocks, and leaves no room beside it) and when it is at most an ENC_SHARE-th of the store's share (entity
   numbers x (shadow_row + 5) bytes, the rest's byte included: at 2048 entity numbers and 96-byte rows about
   200 KB). Otherwise, or when the allocator cannot give it, there is none and every row is judged and packed; a
   store made without one gets one when it is made again for a level that has room for it. A row is copied only when
   all of these hold: the shadow holds bytes for the entity under the row's class, the row's bytes equal them, the
   newest tick recorded no "event" for the entity (a repeated "event" is recorded at every tick it is given), and
   the store holds the entity in the newest tick (kpnp_tickstore_tick_same refuses a row beyond a smaller count than
   the tick before gave); any doubt judges and packs the row. A class whose members do not fit shadow_row is judged
   every tick. The shadow holds only rows of the newest kept tick: it is forgotten whole when a tick that walked
   rows is not kept (a tick refused before its first row walked nothing and keeps it), when the store is reset for a
   new level, and with the store when that is made again (a level whose rows need a larger shadow row). A present
   row of class 0 forgets its entity's, and so does an entity number that the last tick walked and this tick's
   count leaves out: a row that returns after the count fell short of it is judged and packed, never copied.

   The rest. Comparing a row that changes costs work and saves none, and in a fight nearly every row changes each
   tick. So an entity whose row changed on SHADOW_CHANGES ticks in a row (compared under the same class, its bytes
   differing; a class change begins the count again) rests: for the next SHADOW_REST ticks its row is judged and
   packed with no compare, as with no shadow, and its shadow holds nothing. The tick after the rest keeps its bytes
   again (it is packed: the shadow held none) and leaves one change short of a rest, so an entity that still moves
   rests again at the next tick, and one that has stopped is copied from the tick after on. A moving entity thus
   pays a compare on 2 ticks of every SHADOW_REST + 2; an entity that stops is packed for at most SHADOW_REST + 1
   ticks more (the rest and the tick after it), which costs what every row cost before the shadow. Three changes in
   a row, so that an "event" given and cleared (two changes) or a row that changes once (a door that starts, an item
   taken) keeps its copies; 32 ticks, a few seconds at the rates servers run, so that a moving entity is compared on
   one tick in 17. One pattern does worse than a shadow with no rest, though never worse than no shadow: bursts of
   change of three ticks or more with stills shorter than about a rest (a door or a lift that moves and waits, a
   player who steps and stands). An entity that rests at a burst and keeps its bytes again just before the next one
   rests again at it, and so loses most of its copies; at worst, three changes and 31 still ticks over and over, it
   is packed at all 34 ticks of each and compared at 2, where a shadow with no rest packs 3 and compares 34, and no
   shadow packs 34. One byte for each entity number holds this, after the shadow's rows (shadow_rest): below
   SHADOW_CHANGES the changes in a row, above it the ticks of rest left plus SHADOW_CHANGES. It is forgotten with
   the shadow. Whether a row is copied or packed never changes the bytes of the tick. */

#include <string.h>

#include "base/kpnp_arith.h"
#include "codec/kpnp_bind.h"
#include "codec/kpnp_layout.h"
#include "codec/kpnp_rowpack.h"
#include "endpoint/kpnp_server_impl.h"
#include "sm/kpnp_snapenc.h"
#include "sm/kpnp_tickstore.h"

/* The least entity numbers a store is made for: the default "max_entities" of a client (4.5). */
#define TICK_ENTITIES_LEAST ((size_t)2048u)
/* The part buffer of one snapshot, and the encoder's memory (the header comment). */
#define SNAP_OUT_BYTES ((size_t)8u * KPNP_MTU_MAX)
#define ENC_POOL_PER_SLOT ((size_t)32u)
#define ENC_SHARE ((size_t)8u)
/* What the shadow's arena may take beyond the shadow itself: its chunk's head and alignment. */
#define SHADOW_HEAD ((size_t)256u)
/* The rest (the header comment): the changed ticks in a row that begin it, and its ticks. */
#define SHADOW_CHANGES 3u
#define SHADOW_REST 32u
_Static_assert(SHADOW_CHANGES >= 1u && SHADOW_CHANGES + SHADOW_REST <= 255u, "the rest fits a byte");

/* ---- the budget ---- */

size_t kpnp_srv_level_block(size_t tick_store_budget, size_t max_connections)
{
	size_t share;

	if (tick_store_budget == 0u || max_connections == 0u) {
		return KPNP_SRV_LEVEL_BLOCK; /* the default; max_connections 0 is refused before */
	}
	share = tick_store_budget / kpnp_size_mul(4u, max_connections);
	/* a budget too small to share holds a block of no use, not a refusal: kpnp_server_config refuses no
	   tick_store_budget, and a level whose areas then cannot take their state closes only that connection */
	if (share == 0u) {
		return 1u;
	}
	return share < KPNP_SRV_LEVEL_BLOCK ? share : KPNP_SRV_LEVEL_BLOCK;
}

/* The bytes presence adds to the store's fixed part for cfg: none without cfg->presence. */
static size_t presence_growth(const kpnp_tickstore_config *cfg)
{
	kpnp_tickstore_config without = *cfg;
	size_t with = kpnp_tickstore_fixed_bytes(cfg);
	size_t base;

	without.presence = false;
	base = kpnp_tickstore_fixed_bytes(&without);
	return with > base ? with - base : 0u;
}

/* What the store may hold: the budget less the level blocks, or the default for cfg's entity numbers and what
   its presence adds to the fixed part. */
static size_t store_budget(const kpnp_server *s, const kpnp_tickstore_config *cfg)
{
	size_t blocks = kpnp_size_mul(kpnp_size_mul(2u, s->max_conn), s->block_budget);

	if (s->tick_budget == 0u) {
		return kpnp_size_add(kpnp_tickstore_default_budget(s->max_conn, cfg->entities), presence_growth(cfg));
	}
	return s->tick_budget > blocks ? s->tick_budget - blocks : 0u;
}

/* ---- the store's shape ---- */

/* The entity numbers a store is made for, given a level's capacity. */
static size_t entities_for(size_t capacity)
{
	if (capacity < TICK_ENTITIES_LEAST) {
		return TICK_ENTITIES_LEAST;
	}
	return capacity < KPNP_TICKSTORE_ENTITIES_MAX ? capacity : KPNP_TICKSTORE_ENTITIES_MAX;
}

/* The most bytes a packed row of the class takes: its slots and the greatest length of each form 2 value it
   keeps. */
static size_t class_row_most(const kpnp_class *c)
{
	size_t n = kpnp_rowpack_fixed(c);
	size_t i;

	for (i = 0u; i < c->field_count; i++) {
		const kpnp_lfield *f = kpnp_class_lfield(c, i);

		if (f->form == 2u && kpnp_rowpack_has_slot(c, i)) {
			n = kpnp_size_add(n, f->param < SIZE_MAX ? (size_t)f->param : SIZE_MAX);
		}
	}
	return n;
}

/* The page a store needs for the rows of the current level's entity and player classes, given the store's default
   page least: 0 (that default) when it holds them, else the largest row with its head, at most
   KPNP_TICKSTORE_PAGE_MAX (a larger row is refused when it is given). */
static size_t page_for(const kpnp_server *s, size_t least)
{
	size_t need = 0u;
	const kpnp_srv_class *k;

	for (k = s->first; k != NULL; k = k->next) {
		if (k->cls->kind == KPNP_KIND_ENTITY || k->cls->kind == KPNP_KIND_PLAYER) {
			size_t n = kpnp_size_add(class_row_most(k->cls), KPNP_TICKSTORE_ROW_HEAD);

			need = n > need ? n : need;
		}
	}
	if (need <= least) {
		return 0u;
	}
	if (need >= KPNP_TICKSTORE_PAGE_MAX) {
		return KPNP_TICKSTORE_PAGE_MAX;
	}
	return (need + KPNP_TICKSTORE_PAGE_UNIT - 1u) / KPNP_TICKSTORE_PAGE_UNIT * KPNP_TICKSTORE_PAGE_UNIT;
}

void kpnp_srv_tick_release(kpnp_server *s)
{
	if (s->tick_on) {
		kpnp_arena_release(&s->tick_arena);
	}
	s->tick_on = false;
	s->ts = NULL;
	s->enc = NULL;
	s->snap_out = kpnp_mspan_of(NULL, 0u);
	if (s->shadow_on) {
		kpnp_arena_release(&s->shadow_arena);
	}
	s->shadow_on = false;
	s->shadow = NULL;
	s->shadow_cls = NULL;
	s->shadow_row = 0u;
	s->shadow_rest = NULL;
	s->ts_level = 0u;
	s->ts_entities = 0u;
	s->ts_presence = false;
	s->ts_page = 0u;
	s->ts_fixed = false;
	s->ts_count = 0u;
	s->ts_walked = 0u;
}

/* The least encoder for a store whose share is budget: the fewest slots, with a work entry for each of work entity
   numbers when that fits an ENC_SHARE-th of budget, else none (the header comment). */
static kpnp_snapenc_config enc_least(size_t work, size_t budget)
{
	kpnp_snapenc_config c;
	size_t bytes;

	memset(&c, 0, sizeof c);
	c.slots = KPNP_SNAPENC_SLOTS_MIN;
	c.pool_bytes = kpnp_size_mul(c.slots, ENC_POOL_PER_SLOT);
	c.entities = work;
	bytes = kpnp_snapenc_bytes(&c);
	if (bytes == 0u || bytes > budget / ENC_SHARE) {
		c.entities = 0u;
	}
	return c;
}

/* The encoder for a store of entities entity numbers whose share is budget, with a work entry for each of work
   (0: none; the header comment). */
static kpnp_snapenc_config enc_config(size_t entities, size_t work, size_t budget)
{
	size_t want = kpnp_size_mul(4u, entities);
	kpnp_snapenc_config c = enc_least(work, budget);
	kpnp_snapenc_config next = c;

	while (c.slots < want) {
		size_t bytes;

		next.slots = kpnp_size_mul(c.slots, 2u);
		next.pool_bytes = kpnp_size_mul(next.slots, ENC_POOL_PER_SLOT);
		bytes = kpnp_snapenc_bytes(&next);
		if (bytes == 0u || bytes > budget / ENC_SHARE) {
			break;
		}
		c = next;
	}
	return c;
}

/* The encoder and the part buffer, first in the store's arena; the bytes they leave the store: *left less the
   chunks the arena took for them (alignment and chunk heads included). KPNP_E_NOMEM when they do not fit. */
static kpnp_result enc_make(kpnp_server *s, const kpnp_snapenc_config *ec, size_t *left)
{
	size_t before = kpnp_arena_held(&s->tick_arena);
	size_t took;
	void *p = NULL;

	if (kpnp_snapenc_create(&s->tick_arena, ec, &s->enc) != KPNP_OK ||
	    kpnp_arena_alloc(&s->tick_arena, SNAP_OUT_BYTES, 8u, &p) != KPNP_OK) {
		return KPNP_E_NOMEM; /* the configuration is the library's own: only room can fail it */
	}
	took = kpnp_arena_held(&s->tick_arena) - before;
	if (*left <= took) {
		return KPNP_E_NOMEM;
	}
	s->snap_out = kpnp_mspan_of(p, SNAP_OUT_BYTES);
	*left -= took;
	return KPNP_OK;
}

/* Whether the store whose share is budget takes the memory of hold-back with a base, both parts or neither: the
   ages in each client's level block (cfg->client_block, set here, else 0) and the encoder's work array. Both only
   when the encoder's least configuration with the work array fits an ENC_SHARE-th of budget, and the store's fixed
   part with the blocks, three pages (the two the store needs, and one for the arena's chunk heads and alignment),
   that ENC_SHARE-th and the part buffer fit budget. */
static bool hold_back_fits(kpnp_tickstore_config *cfg, size_t budget)
{
	kpnp_snapenc_config least = enc_least(cfg->entities, budget);
	size_t fixed;
	size_t need;

	cfg->client_block = kpnp_snapenc_ages_bytes(cfg->entities);
	fixed = kpnp_tickstore_fixed_bytes(cfg);
	need = kpnp_size_add(fixed, kpnp_size_mul(3u, kpnp_tickstore_page_bytes(cfg)));
	need = kpnp_size_add(kpnp_size_add(need, budget / ENC_SHARE), SNAP_OUT_BYTES);
	if (least.entities == 0u || cfg->client_block == 0u || fixed == 0u || need > budget) {
		cfg->client_block = 0u;
		return false;
	}
	return true;
}

/* The bytes of a shadow of row bytes a row for each of entities entity numbers: the class, the row and the rest's
   byte of each. */
static size_t shadow_bytes(size_t entities, size_t row)
{
	return kpnp_size_mul(entities, kpnp_size_add(kpnp_size_add(row, sizeof(kpnp_class_id)), 1u));
}

/* The bytes of one shadow row for the classes of the current level: the most any entity class binding reads,
   to a multiple of 8, at least 8. */
static size_t shadow_row_for(const kpnp_server *s)
{
	size_t most = 1u;
	const kpnp_srv_class *k;

	for (k = s->first; k != NULL; k = k->next) {
		if (k->cls->kind == KPNP_KIND_ENTITY && k->binding != NULL) {
			size_t n = kpnp_bind_member_bytes(k->binding);

			most = n > most ? n : most;
		}
	}
	return kpnp_size_mul((kpnp_size_add(most, 7u)) / 8u, 8u);
}

/* Whether a shadow of row bytes a row for each of entities entity numbers has room: the budget is the library's
   default, and the shadow is at most an ENC_SHARE-th of the store's share (the header comment). */
static bool shadow_room(const kpnp_server *s, const kpnp_tickstore_config *cfg, size_t row)
{
	size_t bytes = shadow_bytes(cfg->entities, row);

	return s->tick_budget == 0u && bytes <= store_budget(s, cfg) / ENC_SHARE;
}

/* The shadow in an arena of its own when it has room; none when it has not or the allocator fails. */
static void shadow_make(kpnp_server *s, const kpnp_tickstore_config *cfg)
{
	size_t entities = cfg->entities;
	size_t row = shadow_row_for(s);
	size_t bytes = shadow_bytes(entities, row);
	void *p = NULL;

	if (!shadow_room(s, cfg, row) ||
	    kpnp_endmem_arena(&s->mem, &s->shadow_arena, kpnp_size_add(bytes, SHADOW_HEAD)) != KPNP_OK) {
		return;
	}
	if (kpnp_arena_alloc(&s->shadow_arena, bytes, 8u, &p) != KPNP_OK) {
		kpnp_arena_release(&s->shadow_arena);
		return;
	}
	s->shadow_on = true;
	s->shadow_cls = p;
	s->shadow = (uint8_t *)p + entities * sizeof(kpnp_class_id);
	s->shadow_row = row;
	s->shadow_rest = s->shadow + entities * row;
}

/* The shadow holds no bytes for entity i, which does not rest (an entity number past the store's has none). */
static void shadow_clear(kpnp_server *s, size_t i)
{
	if (s->shadow_cls != NULL && i < s->ts_entities) {
		s->shadow_cls[i].v = 0u;
		s->shadow_rest[i] = 0u;
	}
}

/* The shadow holds nothing, and no entity rests. */
static void shadow_forget(kpnp_server *s)
{
	if (s->shadow_cls != NULL) {
		memset(s->shadow_cls, 0, s->ts_entities * sizeof s->shadow_cls[0]);
		memset(s->shadow_rest, 0, s->ts_entities);
	}
	s->ts_walked = 0u;
}

/* The encoder, the part buffer and the store, in that order, in the store's arena of share budget. */
static kpnp_result store_parts(kpnp_server *s, kpnp_tickstore_config *cfg, size_t budget)
{
	kpnp_snapenc_config ec = enc_config(cfg->entities, hold_back_fits(cfg, budget) ? cfg->entities : 0u, budget);
	kpnp_result r;

	cfg->budget = budget;
	r = enc_make(s, &ec, &cfg->budget);
	return r == KPNP_OK ? kpnp_tickstore_create(&s->tick_arena, cfg, &s->ts) : r;
}

/* Makes the store for the current level as cfg gives it, its budget set here, with the encoder and the part buffer,
   and the shadow when it has room. KPNP_E_NOMEM when the budget or the allocator cannot hold the encoder, the part
   buffer, the store's fixed part and two pages. */
static kpnp_result store_make(kpnp_server *s, kpnp_tickstore_config *cfg)
{
	size_t budget;

	kpnp_srv_tick_release(s);
	budget = store_budget(s, cfg);
	if (budget == 0u || kpnp_endmem_arena(&s->mem, &s->tick_arena, budget) != KPNP_OK) {
		return KPNP_E_NOMEM;
	}
	s->tick_on = true;
	if (store_parts(s, cfg, budget) != KPNP_OK) {
		kpnp_srv_tick_release(s);
		return KPNP_E_NOMEM; /* the configuration is the library's own: only room can fail it */
	}
	s->ts_level = s->level_gen;
	s->ts_entities = cfg->entities;
	s->ts_presence = cfg->presence;
	s->ts_page = kpnp_tickstore_page_bytes(cfg);
	shadow_make(s, cfg);
	return KPNP_OK;
}

/* Whether the store, made for the level before, holds the current level: its entity numbers and page for cfg, its
   presence as cfg has it, and its shadow's row the current classes' (or it has none and a remade store would have no
   room for one). */
static bool store_holds(const kpnp_server *s, const kpnp_tickstore_config *cfg)
{
	return s->ts != NULL && cfg->entities <= s->ts_entities && kpnp_tickstore_page_bytes(cfg) <= s->ts_page &&
	       s->ts_presence == cfg->presence &&
	       (s->shadow != NULL ? shadow_row_for(s) <= s->shadow_row : !shadow_room(s, cfg, shadow_row_for(s)));
}

/* The store begins the current level: its ticks, the encoder's records and the shadow go. */
static void store_reset(kpnp_server *s)
{
	kpnp_tickstore_reset(s->ts);
	kpnp_snapenc_level(s->enc); /* the records of the level before go with its ticks */
	shadow_forget(s);
	s->ts_level = s->level_gen;
	s->ts_fixed = false;
}

/* Whether a class of the current level has a fresh field (8.2): its store keeps presence. */
static bool level_has_fresh(const kpnp_server *s)
{
	const kpnp_srv_class *k;

	for (k = s->first; k != NULL; k = k->next) {
		if (k->cls->kind == KPNP_KIND_ENTITY && k->cls->has_fresh) {
			return true;
		}
	}
	return false;
}

/* Whether a tick of the current level is stored: the store then stands as it is. */
static bool store_fixed(const kpnp_server *s)
{
	return s->ts != NULL && s->ts_level == s->level_gen && s->ts_fixed;
}

/* Whether the store made for the current level, with no tick stored yet, holds the entity numbers up to capacity and
   has presence as the level needs it (fresh). */
static bool store_stands(const kpnp_server *s, size_t capacity, bool fresh)
{
	return s->ts != NULL && s->ts_level == s->level_gen && entities_for(capacity) <= s->ts_entities &&
	       s->ts_presence == fresh;
}

/* The store, holding the ticks of the current level for entity numbers up to capacity: kept while it stands, else
   reset, or made again when it cannot hold the level's rows. A class declared after the first tick is stored is not
   seen until the next level. */
static kpnp_result store_for_level(kpnp_server *s, size_t capacity)
{
	kpnp_tickstore_config cfg;
	bool fresh;

	if (store_fixed(s)) {
		return KPNP_OK;
	}
	fresh = level_has_fresh(s);
	if (store_stands(s, capacity, fresh)) {
		return KPNP_OK;
	}
	memset(&cfg, 0, sizeof cfg);
	cfg.presence = fresh;
	cfg.clients = s->n_slots;
	cfg.entities = entities_for(capacity);
	cfg.page_bytes = page_for(s, kpnp_tickstore_page_bytes(&cfg));
	if (store_holds(s, &cfg)) {
		store_reset(s);
		return KPNP_OK;
	}
	return store_make(s, &cfg);
}

kpnp_tickstore *kpnp_srv_ticks(kpnp_server *s)
{
	return s->ts != NULL && s->have_level && s->ts_level == s->level_gen ? s->ts : NULL;
}

kpnp_result kpnp_srv_tick_client(kpnp_server *s, const kpnp_srv_slot *x, uint32_t history)
{
	kpnp_tickstore *ts = kpnp_srv_ticks(s);

	if (ts == NULL) {
		return KPNP_E_STATE;
	}
	return kpnp_tickstore_client_reset(ts, (size_t)(x - s->slot), history);
}

/* ---- the tick ---- */

/* Entity e of the tick being built: the row of class k at row, judged and turned into wire values over the
   class's start row (a field the binding does not hold goes as it starts a record), then packed. */
static kpnp_result row_put(kpnp_server *s, const kpnp_srv_class *k, kpnp_entity e, const void *row)
{
	kpnp_result r;

	kpnp_class_start_row(k->cls, s->wire);
	r = kpnp_bind_from_row(k->binding, row, s->wire);
	return r == KPNP_OK ? kpnp_tickstore_tick_row(s->ts, e, k->cls, s->wire) : r;
}

/* The rows being taken: the class of the row before (NULL: none yet) and whether its members fit the shadow's
   row, and the newest tick when the store holds one. */
typedef struct walk_state {
	const kpnp_srv_class *k;
	bool shadowed;
	bool have_newest;
	kpnp_tick newest;
} walk_state;

/* Whether the newest tick recorded an "event" for e: a row that repeats one is judged and packed, so that its
   "event" is recorded at the tick being built too. */
static bool event_at_newest(const kpnp_server *s, const walk_state *ws, kpnp_entity e)
{
	uint64_t value;
	kpnp_tick t;

	return kpnp_tickstore_event(s->ts, e, &value, &t) == KPNP_OK && t.v == ws->newest.v;
}

/* Entity i, which rests: judged and packed with no compare, one tick of its rest gone; after the last its shadow
   is kept again and counts as one change (the header comment). */
static kpnp_result row_rest(kpnp_server *s, const walk_state *ws, size_t i, const void *row)
{
	uint8_t left = (uint8_t)(s->shadow_rest[i] - 1u);

	s->shadow_rest[i] = left > SHADOW_CHANGES ? left : (uint8_t)(SHADOW_CHANGES - 1u);
	s->shadow_skipped++;
	return row_put(s, ws->k, kpnp_entity_of((uint32_t)i), row);
}

/* Entity i of the tick being built, row of class ws->k at row, not copied: judged and packed. The shadow keeps its
   bytes (they are in it already) under the class, and when it held them under this class the changes in a row
   count this one if changed (else, or under another class, they begin again); or the entity rests when they reach
   SHADOW_CHANGES, and the shadow holds none (the header comment). */
static kpnp_result row_keep(kpnp_server *s, const walk_state *ws, size_t i, const void *row, bool changed)
{
	uint8_t *rest = &s->shadow_rest[i];
	bool same_class = s->shadow_cls[i].v == ws->k->cls->id.v;
	kpnp_result r = row_put(s, ws->k, kpnp_entity_of((uint32_t)i), row);

	if (same_class) {
		*rest = changed ? (uint8_t)(*rest + 1u) : 0u;
	} else if (s->shadow_cls[i].v != 0u) {
		*rest = 0u; /* a class change begins the count again; after a rest the shadow holds no class */
	}
	if (r != KPNP_OK || *rest == SHADOW_CHANGES) {
		*rest = r == KPNP_OK ? (uint8_t)(SHADOW_CHANGES + SHADOW_REST) : 0u;
		s->shadow_cls[i].v = 0u;
		return r;
	}
	s->shadow_cls[i] = ws->k->cls->id;
	return r;
}

/* Entity i of the tick being built, row of class ws->k at row: packed with no compare while it rests, else copied
   from the newest tick when the shadow holds this row's bytes under this class (the header comment), else judged
   and packed (row_keep). */
static kpnp_result row_take(kpnp_server *s, const walk_state *ws, size_t i, const void *row)
{
	kpnp_entity e = kpnp_entity_of((uint32_t)i);
	kpnp_result r;
	bool same_class;
	bool equal;

	if (!ws->shadowed) {
		shadow_clear(s, i);
		return row_put(s, ws->k, e, row);
	}
	if (s->shadow_rest[i] > SHADOW_CHANGES) {
		return row_rest(s, ws, i, row);
	}
	same_class = s->shadow_cls[i].v == ws->k->cls->id.v;
	equal = kpnp_bind_compare_update(ws->k->binding, row, s->shadow + i * s->shadow_row);
	s->shadow_compared++;
	if (equal && same_class && ws->have_newest && !event_at_newest(s, ws, e)) {
		r = kpnp_tickstore_tick_same(s->ts, e);
		if (r != KPNP_E_INVALID) {
			s->shadow_rest[i] = 0u;
			return r; /* copied, or the store has no room */
		}
	}
	return row_keep(s, ws, i, row, same_class && !equal);
}

/* The class of id for the walk: KPNP_E_INVALID for a class the level does not declare or not of kind 1. */
static kpnp_result walk_class(const kpnp_server *s, walk_state *ws, kpnp_class_id id)
{
	const kpnp_srv_class *k = kpnp_srv_class_of(s, id);

	if (k == NULL || k->cls->kind != KPNP_KIND_ENTITY || k->binding == NULL) {
		return KPNP_E_INVALID;
	}
	ws->k = k;
	ws->shadowed = s->shadow != NULL && kpnp_bind_member_bytes(k->binding) <= s->shadow_row;
	return KPNP_OK;
}

/* Entity i, a row taken: its byte of afresh (NULL: none) marks the entity afresh in the tick being built when it is 1;
   KPNP_E_INVALID for a byte above 1. */
static kpnp_result row_mark(kpnp_server *s, const uint8_t *afresh, size_t i)
{
	if (afresh == NULL || afresh[i] == 0u) {
		return KPNP_OK;
	}
	return afresh[i] == 1u ? kpnp_tickstore_mark_afresh(s->ts, kpnp_entity_of((uint32_t)i)) : KPNP_E_INVALID;
}

/* Every present row but row 0, in entity order. A present row at or beyond limit (the level's capacity), or of a
   class the level does not declare or not of kind 1, or whose afresh byte is above 1, is KPNP_E_INVALID; an entity
   number past what the store was made for, KPNP_E_NOMEM. The bytes of afresh are read for present rows only. */
static kpnp_result rows_walk(kpnp_server *s, const kpnp_rows *w, const uint8_t *afresh, size_t limit)
{
	walk_state ws;
	size_t i;

	memset(&ws, 0, sizeof ws);
	ws.have_newest = kpnp_tickstore_newest(s->ts, &ws.newest) == KPNP_OK;
	for (i = 1u; i < w->count; i++) {
		kpnp_class_id id = w->class_of[i];
		kpnp_result r;

		if (id.v == 0u) {
			shadow_clear(s, i);
			continue;
		}
		if (i >= limit) {
			return KPNP_E_INVALID;
		}
		r = ws.k == NULL || ws.k->cls->id.v != id.v ? walk_class(s, &ws, id) : KPNP_OK;
		if (r == KPNP_OK && i >= s->ts_entities) {
			r = KPNP_E_NOMEM;
		}
		if (r == KPNP_OK) {
			r = row_take(s, &ws, i, (const uint8_t *)w->base + i * w->stride);
			r = r == KPNP_OK ? row_mark(s, afresh, i) : r;
		}
		if (r != KPNP_OK) {
			return r;
		}
	}
	return KPNP_OK;
}

/* The entity numbers from count up to those the tick before walked are absent now: the shadow holds nothing for
   them, as for a row of class 0; the walk reaches count. */
static void forget_past(kpnp_server *s, size_t count)
{
	size_t i;

	for (i = count; i < s->ts_walked; i++) {
		shadow_clear(s, i);
	}
	s->ts_walked = count;
}

/* The rows of the tick being built (rows_walk); a walk that fails leaves the shadow unusable, since the tick is
   dropped. */
static kpnp_result rows_put(kpnp_server *s, const kpnp_rows *w, const uint8_t *afresh, size_t limit)
{
	kpnp_result r = rows_walk(s, w, afresh, limit);

	if (r != KPNP_OK) {
		shadow_forget(s);
	} else {
		forget_past(s, w->count);
	}
	return r;
}

/* The capacity of the entity array the tick is for: the level's when it states one, else the count (the first
   stored tick's fixes it). */
static size_t tick_capacity(const kpnp_server *s, const kpnp_rows *w)
{
	return s->entity_capacity != 0u ? s->entity_capacity : w->count;
}

/* 8.1 */
kpnp_result kpnp_server_tick(kpnp_server *s, kpnp_tick t, const kpnp_rows *world)
{
	const uint8_t *afresh;
	kpnp_result kept;
	kpnp_result r;

	if (s == NULL || world == NULL) {
		return KPNP_E_INVALID;
	}
	r = kpnp_srv_check_rows(world, &afresh);
	if (r != KPNP_OK) {
		return r;
	}
	kpnp_srv_settle(s);
	if (!s->have_level) {
		return KPNP_E_STATE;
	}
	if (s->entity_capacity != 0u && world->count > s->entity_capacity) {
		return KPNP_E_INVALID;
	}
	r = store_for_level(s, tick_capacity(s, world));
	if (r == KPNP_OK) {
		r = kpnp_tickstore_tick_begin(s->ts, t);
	}
	if (r != KPNP_OK) {
		return r;
	}
	r = rows_put(s, world, afresh, s->ts_fixed ? s->ts_count : world->count);
	/* a tick refused is dropped whole and leaves the newest as it was */
	kept = kpnp_tickstore_tick_end(s->ts, r == KPNP_OK);
	r = r == KPNP_OK ? kept : r;
	if (r == KPNP_OK && !s->ts_fixed) {
		s->ts_fixed = true;
		s->ts_count = tick_capacity(s, world);
	}
	return r;
}
