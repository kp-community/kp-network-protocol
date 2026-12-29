/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The server's tick store (8.1, 8.3, 16): the ticks of a level as packed rows (codec/kpnp_rowpack.h) that every
   client shares, the newest "event" of each entity, and for each client the snapshots it may yet use as a delta
   base and the greatest "event" of each entity since its last snapshot. Level 2. It converts nothing: the caller
   gives each row as wire values, and reads rows back as packed bytes.

   Ticks. A tick is built row by row and then kept or dropped whole (kpnp_tickstore_tick_begin, _tick_row or
   _tick_same, _tick_end): a tick that is refused leaves the newest as it was. Only the newest tick can be read by
   entity number; an older tick lives on only through the history entries that refer to its rows, and is given up
   when none does.
   The field "event" (16) is kept out of the row: the store keeps, for each entity, the value and tick of its newest
   non-zero "event" of the level, and for each client slot with a snapshot kept in the level, the greatest "event" of
   each entity at the ticks kept since that slot's last snapshot (kpnp_tickstore_event_due), cleared at each
   snapshot kept for the slot.

   Histories (8.3). For each client slot, its snapshots by number, at most min(history, KPNP_TICKSTORE_HISTORY_MAX)
   of them: each is its player row (entity 0, packed into the newest tick) and a list of (entity, row reference) in
   rising entity order, where the reference names the newest tick's row of the entity or a row an older snapshot
   holds (an entity held back, 8.4). An acknowledgement of n drops the client's snapshots below n
   (kpnp_tickstore_drop_below); a new snapshot beyond the history drops the oldest when it is kept. Neither is an
   eviction. A row reference is good while the newest tick or a kept snapshot holds the row (or the snapshot being
   built, which takes it at kpnp_tickstore_snap_add); once neither does, it may name another row or none, so a
   reference is read again from a snapshot or the newest tick, never kept across calls that drop.

   Presence (8.2). With kpnp_tickstore_config.presence, the store also keeps for each client slot and entity number
   two bytes saying which of the slot's newest kept snapshots held the entity: the low byte of the number of the
   newest that did, and the run of consecutive kept snapshots up to it that did (255 for 255 or more). Each snapshot
   kept for the slot updates the entries it holds, so the work is the snapshot's entries and never grows with the
   entity numbers; nothing is cleared per snapshot. kpnp_tickstore_absent_after reads it in constant time. Eviction,
   an acknowledgement and the history's limit leave it; kpnp_tickstore_client_reset forgets the slot's, and a reset
   of the level everyone's.

   Memory. Everything comes from one arena, the caller's, whose budget is tick_store_budget, and which the store
   owns from kpnp_tickstore_create on: the fixed part first, then pages of one size taken as they are needed and
   kept on a free list (the arena does not free). Rows go into pages one after the other, tick after tick, never
   across a page's end; a page goes back to the free list when no tick that wrote into it is kept. A snapshot's
   entries lie in one page of its client's own pages; a page goes back when no snapshot in it is kept.
   The fixed part grows by C x E x 2 bytes with presence, and counts against the budget as the rest of it does.

   Eviction (8.3, REQ-BASE-001). When no page or tick slot can be had, the store gives up the oldest tick kept that
   is not the newest: in slot order, every snapshot that refers to it is dropped, and this repeats until the
   allocation succeeds. Whether a client has a base is answered by kpnp_tickstore_get on the number of its last
   acknowledgement: KPNP_EMPTY means the base is lost (never made, beyond the history, or evicted) and the next
   snapshot goes with no base. The mark only says why, for KPNP_DIAG_BASE_EVICTED: it is set when eviction drops the
   client's base, read and cleared by kpnp_tickstore_take_mark, and cleared too when a later acknowledgement names a
   snapshot the store still keeps. Only what an empty store cannot hold is refused: a tick, KPNP_E_NOMEM at
   kpnp_tickstore_tick_row; a snapshot, KPNP_E_NOMEM at kpnp_tickstore_snap_begin.

   The budget. kpnp_tickstore_default_budget gives each client slot KPNP_TICKSTORE_CLIENT_BUDGET and its kept events
   (E x 8 + KPNP_TICKSTORE_EVENT_HEAD bytes, in the fixed part), and each entity number KPNP_TICKSTORE_TICKS_HELD rows
   of KPNP_TICKSTORE_ROW_BUDGET bytes and KPNP_TICKSTORE_AFRESH_BYTES for its afresh mark, at least
   KPNP_TICKSTORE_BUDGET_MIN in all (a store given that floor has fewer pages beside its kept events). It does not
   include presence, which is C x E x 2 bytes more of the fixed part (the caller adds the growth of
   kpnp_tickstore_fixed_bytes when it sets presence and takes the default): with no
   eviction it holds acknowledgements up to 4 ticks late at intervals up to 3 ticks with entries held back up to 8
   ticks (and three snapshots lost in a row), every entity number present at rows of up to 304 bytes stored, and a
   client of up to 256 KiB (K below: V up to 682 visible with a history of 32 and the default page). More,
   larger rows, or a budget set lower reach the ceiling: the store evicts as above, and only then refuses.

   The byte formula. For a level whose entity rows pack to R bytes (kpnp_rowpack_size) and whose player rows to Rp,
   with P entities present, C client slots each seeing V entities, a history H = min(history, 32), E entity numbers,
   a page of G bytes (KPNP_TICKSTORE_PAGE_MIN, at least (E + 1) x 8) and a level block of B bytes a client:
     a stored row          r  = KPNP_TICKSTORE_ROW_HEAD + R             (player rows likewise, rp = 16 + Rp)
     a tick                T  = P x r, in pages of G that lose less than one row at their end
     a history entry           KPNP_TICKSTORE_ENTRY_BYTES (8)
     a snapshot's entries  s  = 8 x (V + 1), at most floor(G / s) snapshots in one of its client's pages
     one client, n held    K  = B + (ceil(n / floor(G / s)) + 1) x G + n x rp, n up to H + 1 (the one built)
     the fixed part        F  = kpnp_tickstore_fixed_bytes: the store, the page directory, 32 x E for the newest
                                and the building tick's indexes and the events, 9 x E for the tick of each
                                entity's newest afresh mark and the mark being built, E / 8 (rounded up) for
                                whether each entity's "event" compares signed, a tick slot of 32 bytes for each
                                of C x 32 + 2 ticks, and C x (B + the client slot + E x 8 for its kept
                                events), the client slot holding the list of KPNP_TICKSTORE_EVENT_HEAD bytes,
                                and C x E x 2 for the slots' presence when cfg.presence
     in all                F + (ticks kept) x T + C x K, each page with its arena chunk's head.
   A tick is kept while a snapshot refers to it: with acknowledgements d ticks late at a snapshot interval i, and
   entries held back up to h ticks, about d + 2 x i + h ticks; with none, up to 32 x i ticks, and then the budget
   evicts. "Beyond the shared ticks" a client costs K, the per-client figure of kpnp_tickstore_stats; K grows with V
   (entries) and with Rp, and passes 256 KiB from V = 683 at n = 33, B = 17408, rp = 632 and G = 16392. */

#ifndef KPNP_TICKSTORE_H
#define KPNP_TICKSTORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "codec/kpnp_layout.h"
#include "kpnp/arena.h"
#include "kpnp/types.h"

#define KPNP_TICKSTORE_HISTORY_MAX 32u      /* the most snapshots kept for one client (8.3 bounds it from above) */
#define KPNP_TICKSTORE_PAGE_MIN 16384u       /* the least page size */
#define KPNP_TICKSTORE_ROW_HEAD 16u          /* the bytes a stored row takes before its packed bytes */
#define KPNP_TICKSTORE_ENTRY_BYTES 8u        /* one history entry */
#define KPNP_TICKSTORE_CLIENT_BUDGET 262144u /* the default budget gives this much to each client slot */
#define KPNP_TICKSTORE_TICKS_HELD 28u        /* and this many ticks of each entity number */
#define KPNP_TICKSTORE_AFRESH_BYTES 9u       /* an entity number's afresh mark in the fixed part: a tick, a byte */
#define KPNP_TICKSTORE_ROW_BUDGET 320u       /* at this many bytes a row, its head and a page's end included */
#define KPNP_TICKSTORE_BUDGET_MIN 4194304u   /* and never less than this in all */
#define KPNP_TICKSTORE_PAGE_MAX ((size_t)1u << 24) /* the largest page_bytes */
#define KPNP_TICKSTORE_PAGE_UNIT 8u          /* a page is a multiple of this */
#define KPNP_TICKSTORE_ENTITIES_MAX ((size_t)2097151u) /* the most entities: (E + 1) x 8 fits the largest page */
#define KPNP_TICKSTORE_EVENT_LIST 64u        /* entity numbers a client slot lists whose kept event is not zero */
#define KPNP_TICKSTORE_EVENT_HEAD 264u       /* that list, its count and marks: 64 x 4 + 8 bytes a client slot */

typedef struct kpnp_tickstore kpnp_tickstore; /* lives in its arena */

/* A row the store keeps: 0 names none. A value type of the store, compared with kpnp_tickstore_ref_eq. */
typedef struct kpnp_tickstore_ref {
	uint32_t h;
} kpnp_tickstore_ref;

static inline bool kpnp_tickstore_ref_eq(kpnp_tickstore_ref a, kpnp_tickstore_ref b)
{
	return a.h == b.h;
}

/* One entity of a snapshot: entity 0 is the player row. */
typedef struct kpnp_tickstore_entry {
	kpnp_entity e;
	kpnp_tickstore_ref ref;
} kpnp_tickstore_entry;

/* A row as kept: its class, the tick it was given at, and its packed bytes (valid while the row is kept). */
typedef struct kpnp_tickstore_row {
	kpnp_class_id cls;
	kpnp_tick tick;
	kpnp_span packed;
} kpnp_tickstore_row;

/* A row given as wire values: its class, and a row of kpnp_wval for every field of it. */
typedef struct kpnp_tickstore_wire {
	const kpnp_class *cls;
	const kpnp_wval *row;
} kpnp_tickstore_wire;

/* A snapshot as kept: the newest tick when it was made, and its entries (player first, then rising entity numbers),
   valid until the next call that can drop it (any call that takes memory, drops or resets). */
typedef struct kpnp_tickstore_snap {
	kpnp_snap_num num;
	kpnp_tick tick;
	const kpnp_tickstore_entry *entries;
	size_t count;
} kpnp_tickstore_snap;

typedef struct kpnp_tickstore_config {
	size_t budget;       /* the arena's budget: the store sizes its page directory from it */
	size_t clients;      /* client slots, 0 to clients - 1 */
	size_t entities;     /* entity numbers 0 to entities - 1 a tick may hold */
	size_t client_block; /* bytes of each client's level block (kpnp_tickstore_client_block); may be 0 */
	size_t page_bytes;   /* 0: the default, max(KPNP_TICKSTORE_PAGE_MIN, (entities + 1) x 8), to a multiple of 8 */
	bool presence;       /* keep, for each client slot and entity number, which of the slot's newest kept snapshots held
	                        the entity, in the fixed part (what kpnp_tickstore_absent_after reads); false: it answers
	                        from snapshot numbers alone */
} kpnp_tickstore_config;

/* What the store holds now, and counts since it was created. Bytes are of pages and the fixed part, not of the
   arena's chunk heads (the arena's held bytes are those plus the heads). */
typedef struct kpnp_tickstore_stats {
	size_t fixed_bytes;       /* the fixed part: kpnp_tickstore_fixed_bytes */
	size_t page_bytes;        /* G */
	size_t pages;             /* pages taken from the arena (in use or free) */
	size_t row_bytes;         /* pages holding rows, in bytes */
	size_t history_bytes;     /* pages holding history entries, in bytes */
	size_t ticks_kept;        /* the newest included */
	size_t ticks_peak;
	size_t snaps_kept;        /* over every client */
	size_t client_peak;       /* the most one client has held: its level block, entry pages and player rows */
	uint64_t evictions;       /* snapshots dropped at the budget */
	uint64_t rows_packed;     /* rows packed, player rows included */
	uint64_t rows_copied;     /* rows copied from the newest tick (kpnp_tickstore_tick_same) */
	uint64_t row_bytes_packed; /* bytes of the rows packed: rows copied (rows_copied) are not in it */
	uint64_t bytes_compared;  /* by kpnp_tickstore_same and _same_rows */
	uint64_t rows_read;       /* rows kpnp_tickstore_row_get found, kpnp_tickstore_same's two included */
	uint64_t entries_written; /* history entries, player rows included */
	uint64_t event_lists_full; /* snapshots kept whose slot's list of kept events was full: the whole array cleared */
	uint64_t presence_written; /* presence entries written (kpnp_tickstore_config.presence): one for each entity of a
	                              snapshot kept */
} kpnp_tickstore_stats;

/* The default tick_store_budget for max_connections client slots and entities entity numbers ("The budget" above):
   max_connections x (KPNP_TICKSTORE_CLIENT_BUDGET + entities x 8 + KPNP_TICKSTORE_EVENT_HEAD) + entities x
   KPNP_TICKSTORE_TICKS_HELD x KPNP_TICKSTORE_ROW_BUDGET + entities x KPNP_TICKSTORE_AFRESH_BYTES, at least
   KPNP_TICKSTORE_BUDGET_MIN; the largest size_t when that passes it. */
size_t kpnp_tickstore_default_budget(size_t max_connections, size_t entities);

/* The page size and the fixed part a configuration gives (the formula above); 0 for a configuration create would
   refuse. */
size_t kpnp_tickstore_page_bytes(const kpnp_tickstore_config *cfg);
size_t kpnp_tickstore_fixed_bytes(const kpnp_tickstore_config *cfg);

/* The bytes the slots' presence takes in the store's fixed part for cfg: two for each client slot and entity number,
   rounded as each part of the fixed part is; whatever cfg->presence says; from cfg->clients and cfg->entities alone
   (not the budget or the page). 0 for a NULL cfg, for a configuration with no client slot or more than the store's
   most, fewer than 2 entity numbers or more than the store's most, and for one whose bytes, rounded, pass the
   largest size_t (a 32-bit build only: the store's bounds keep the product below 2^49). */
size_t kpnp_tickstore_presence_bytes(const kpnp_tickstore_config *cfg);

/* A store in a, which must be initialised, empty, with cfg->budget as its budget, and used by nothing else until it
   is reset. KPNP_E_INVALID: a NULL argument, no client slot, fewer than 2 entity numbers or more than 2^31, or a
   page_bytes below the default's floor or past 2^24, or a fixed part past the largest size_t. KPNP_E_NOMEM: the fixed part does not fit, or the budget
   holds fewer than two pages beside it; the arena is then as it was. entities is at most 2^21 - 1 (2097151) on 32-bit
   and 64-bit builds alike, so that a snapshot of every entity, (E + 1) x 8 bytes, fits the largest page (2^24); the
   wire sets no ceiling (entity numbers are varints), so a map of more entities than a classic level is held as long
   as the fixed part (about 32 bytes an entity number, beside the level blocks) and the pages fit the budget, every
   size checked against the largest size_t. */
kpnp_result kpnp_tickstore_create(kpnp_arena *a, const kpnp_tickstore_config *cfg, kpnp_tickstore **out);

/* 7.1: a new level. Every tick, event and snapshot goes, every client slot is cleared (kpnp_tickstore_client_reset
   begins it again) and its level block zeroed, and every page goes back to the arena. The counts of
   kpnp_tickstore_stats stay. */
void kpnp_tickstore_reset(kpnp_tickstore *ts);

/* ---- ticks ---- */

/* Starts building tick t. KPNP_E_INVALID: t is not above the newest; KPNP_E_STATE: a tick or a snapshot is being
   built. */
kpnp_result kpnp_tickstore_tick_begin(kpnp_tickstore *ts, kpnp_tick t);

/* Entity e of the tick being built: its class and its wire values (a row of kpnp_wval for every field of c). The
   row is packed without "event"; a non-zero "event" becomes e's newest when the tick is kept, and is kept for the
   client slots (kpnp_tickstore_event_due), compared as c holds it. KPNP_E_INVALID: e is 0, at or past the configured
   entities, or given twice in this tick, or the row is refused by kpnp_rowpack_size; KPNP_E_RANGE: a form 2 value
   too long to pack; KPNP_E_STATE: no tick is being built; KPNP_E_NOMEM: the row is larger than a page, or the store
   holds nothing else and still has no room. After any refusal the tick being built can still be kept or dropped. */
kpnp_result kpnp_tickstore_tick_row(kpnp_tickstore *ts, kpnp_entity e, const kpnp_class *c, const kpnp_wval *row);

/* Entity e of the tick being built holds the newest tick's row of e: its packed bytes are copied into the tick being
   built, under a head that names the tick being built as kpnp_tickstore_tick_row's does, so the row is kept, evicted
   and given up as a packed row is. No "event" is recorded for e (the newest "event" of e stays as it is), and
   nothing is packed. KPNP_E_INVALID: e is 0, at or past the configured entities, given twice in this tick, or not
   held by the newest tick (or there is none); KPNP_E_STATE: no tick is being built; KPNP_E_NOMEM: as
   kpnp_tickstore_tick_row. After any refusal the tick being built can still be kept or dropped. Counted in
   rows_copied. */
kpnp_result kpnp_tickstore_tick_same(kpnp_tickstore *ts, kpnp_entity e);

/* 8.2: entity e's row in the tick being built is marked afresh (kpnp_rows.afresh): a record of e whose base holds a
   row of e of an earlier tick starts afresh. The mark is kept with the tick (it becomes e's newest mark) and dropped
   with a tick that is refused. KPNP_E_INVALID for entity 0 or one at or past the configured count; KPNP_E_STATE with
   no tick being built. */
kpnp_result kpnp_tickstore_mark_afresh(kpnp_tickstore *ts, kpnp_entity e);

/* Whether entity e was marked afresh at a tick the store kept after row_tick, the tick of the row of e the client
   holds. */
bool kpnp_tickstore_afresh_after(const kpnp_tickstore *ts, kpnp_entity e, kpnp_tick row_tick);

/* Keeps the tick being built as the newest (keep), with its afresh marks, or drops it and every row and mark given
   for it. KPNP_E_STATE: no tick is being built. */
kpnp_result kpnp_tickstore_tick_end(kpnp_tickstore *ts, bool keep);

/* The newest tick: KPNP_EMPTY when none is kept in this level. */
kpnp_result kpnp_tickstore_newest(const kpnp_tickstore *ts, kpnp_tick *t);

/* The newest tick's row of entity e: KPNP_EMPTY when that tick does not hold e (or there is none). */
kpnp_result kpnp_tickstore_row_of(const kpnp_tickstore *ts, kpnp_entity e, kpnp_tickstore_ref *out);

/* The row ref names, if it is kept (counted in rows_read): KPNP_E_INVALID otherwise. */
kpnp_result kpnp_tickstore_row_get(kpnp_tickstore *ts, kpnp_tickstore_ref ref, kpnp_tickstore_row *out);

/* Whether two kept rows hold the same values: the same reference, else the same class and packed bytes (counted in
   bytes_compared). A reference that names no kept row is the same as no other. */
bool kpnp_tickstore_same(kpnp_tickstore *ts, kpnp_tickstore_ref a, kpnp_tickstore_ref b);

/* The same for two rows as kpnp_tickstore_row_get gave them: the same row when their packed bytes are the same
   storage, else the same class and packed bytes (counted in bytes_compared). A row with no packed bytes (one
   kpnp_tickstore_row_get did not fill) is the same as no other. */
bool kpnp_tickstore_same_rows(kpnp_tickstore *ts, const kpnp_tickstore_row *a, const kpnp_tickstore_row *b);

/* 16: entity e's newest non-zero "event" of the level and the tick it was given at; KPNP_EMPTY when it had none. */
kpnp_result kpnp_tickstore_event(const kpnp_tickstore *ts, kpnp_entity e, uint64_t *value, kpnp_tick *t);

/* 16: the event entity e's record carries in the client's snapshot: the greatest event entity e had since the
   client's snapshot before. last is NULL for the client's first snapshot of the level (the event of the newest
   tick); otherwise *last is the tick of the snapshot the store last kept for the client. KPNP_OK with *value 0 for
   none; KPNP_E_INVALID for no such slot or an entity number at or past the configured count. An entity number freed
   and given again between two snapshots carries the old entity's kept event if it is greater, as protocol 32 keeps
   events by entity number. */
kpnp_result kpnp_tickstore_event_due(const kpnp_tickstore *ts, size_t client, kpnp_entity e, const kpnp_tick *last,
                                     uint64_t *value);

/* ---- histories ---- */

/* A client slot begins (a connection takes it, or its level begins): its snapshots go, its mark is cleared, its
   level block zeroed, its kept events cleared (kept again only from its next snapshot kept), and it keeps at most
   min(history, KPNP_TICKSTORE_HISTORY_MAX) snapshots. KPNP_E_INVALID: no such slot, or a history of 0; KPNP_E_STATE:
   a snapshot is being built. */
kpnp_result kpnp_tickstore_client_reset(kpnp_tickstore *ts, size_t client, uint32_t history);

/* The client's level block (cfg.client_block bytes, zeroed by the resets), or NULL for no such slot or no block. */
void *kpnp_tickstore_client_block(kpnp_tickstore *ts, size_t client);

/* The bytes of each client's level block, as configured (cfg.client_block); 0 for NULL. */
size_t kpnp_tickstore_client_block_bytes(const kpnp_tickstore *ts);

/* Starts the client's snapshot n of the newest tick, with its player row, and room for count entities after it: the
   number of entities this snapshot will add with kpnp_tickstore_snap_add (the client's visible entities the newest
   tick holds, at most entities - 1); its entries are reserved in one page. A client already holding its history
   drops its oldest snapshot when this one is kept (kpnp_tickstore_snap_end), so the base stays while it is built.
   KPNP_E_INVALID: no such slot, a slot not begun, n not above the client's newest snapshot, count at or past the
   configured entities, or a player row kpnp_rowpack_size refuses; KPNP_E_STATE: no tick is kept, or a tick or
   snapshot is being built; KPNP_E_NOMEM: the store holds nothing else and has still no room. Eviction may drop this
   client's own snapshots: read the base only after this call. */
kpnp_result kpnp_tickstore_snap_begin(kpnp_tickstore *ts, size_t client, kpnp_snap_num n, kpnp_tickstore_wire player,
                                      size_t count);

/* The player row of the snapshot being built, to compare with the base's (kpnp_tickstore_same) before
   kpnp_tickstore_snap_end; none (0) when no snapshot is being built. */
kpnp_tickstore_ref kpnp_tickstore_snap_player(const kpnp_tickstore *ts);

/* The next entity of the snapshot being built and the row the client will hold for it: the newest tick's row
   (kpnp_tickstore_row_of) or a row an older snapshot holds. Takes no memory. KPNP_E_INVALID: e is not above the
   entity before (or is 0), the room given at begin is full, or ref names no kept row; KPNP_E_STATE: no snapshot is
   being built. */
kpnp_result kpnp_tickstore_snap_add(kpnp_tickstore *ts, kpnp_entity e, kpnp_tickstore_ref ref);

/* Keeps the snapshot being built (keep), or drops it. KPNP_E_STATE: none is being built. A snapshot kept clears the
   client's kept events (kpnp_tickstore_event_due), and from then on the slot keeps the greatest of each entity's
   events at the ticks kept after it: the window starts at the snapshot the store last kept, even one whose parts
   never reached the wire (to the client, a lost datagram), and an entity held back or not in the snapshot loses its
   kept event (REQ-REG-021). A snapshot dropped clears nothing: its window joins the next. */
kpnp_result kpnp_tickstore_snap_end(kpnp_tickstore *ts, bool keep);

/* The client's snapshot n: KPNP_EMPTY when it is not kept (never made, dropped, evicted); KPNP_E_INVALID for no
   such slot. */
kpnp_result kpnp_tickstore_get(const kpnp_tickstore *ts, size_t client, kpnp_snap_num n, kpnp_tickstore_snap *out);

/* 8.3: the client acknowledged n: its snapshots below n go, and n becomes its base; when the store keeps snapshot
   n, the client's mark is cleared. An n at or below its base before changes nothing. KPNP_E_INVALID: no such slot; KPNP_E_STATE: a snapshot is being built. */
kpnp_result kpnp_tickstore_drop_below(kpnp_tickstore *ts, size_t client, kpnp_snap_num n);

/* Whether eviction dropped the client's base since the last call or the last acknowledgement of a kept snapshot,
   for KPNP_DIAG_BASE_EVICTED; the mark is cleared. False for no such slot. The test for a base is
   kpnp_tickstore_get. */
bool kpnp_tickstore_take_mark(kpnp_tickstore *ts, size_t client);

/* 8.2: whether entity e was missing from a snapshot the store kept for client slot client, numbered above base and at
   most the slot's newest kept snapshot: the record of e on that base then starts afresh. base names a snapshot kept
   for the slot since its reset that holds e; read it only for such a base, before the snapshot being built is kept.
   True for no such slot and for a slot not begun since the level's reset. Otherwise false when base is at or above
   the slot's newest kept snapshot. The answer is never false where e was missing from such a snapshot, for any
   snapshot numbers and any base that holds e; it is false wherever every such snapshot held e when the slot's numbers
   rise by one, as a connection's do, and base is at most 255 below the newest. Without presence (kpnp_tickstore_config.presence),
   or for an entity number at or past the configured count, it is true whenever the slot kept a snapshot above base.
   Every kept snapshot counts, whether it reached the client or not, and after its eviction or acknowledgement too;
   a reset of the slot or of the level forgets them. */
bool kpnp_tickstore_absent_after(const kpnp_tickstore *ts, size_t client, kpnp_entity e, kpnp_snap_num base);

/* What one client slot's snapshots kept say of one entity number: num, the low 8 bits of the number of the newest
   snapshot kept for the slot that held the entity; run, how many consecutive kept snapshots, ending there, held it,
   saturating at 255; run 0: none did since the slot's reset. Two bytes for each slot and entity number. */
typedef struct kpnp_tickstore_run {
	uint8_t num;
	uint8_t run;
} kpnp_tickstore_run;

_Static_assert(sizeof(kpnp_tickstore_run) == 2u, "two bytes a slot and entity number");

/* What kpnp_tickstore_absence_of asks of its row. */
typedef enum kpnp_absence_answer {
	KPNP_ABSENCE_ROW,   /* the row says */
	KPNP_ABSENCE_TRUE,  /* every entity was missing from a snapshot above the base */
	KPNP_ABSENCE_FALSE  /* none was: no snapshot was kept above the base */
} kpnp_absence_answer;

/* The answer of kpnp_tickstore_absent_after for one client slot and one base, for any entity number, looked up once:
   a walk over the entities of a snapshot asks each with kpnp_tickstore_absence_missed, which is
   kpnp_tickstore_absent_after for that slot, base and entity. The store does not change while it is used: it is
   valid until a snapshot is kept for the slot, or the slot or the level is reset. The zero value is the row's
   answer with no row and no entity numbers: true for every entity, the safe side. */
typedef struct kpnp_tickstore_absence {
	const kpnp_tickstore_run *row; /* the slot's presence, one for each entity number */
	size_t entities;               /* the entity numbers the row holds */
	uint64_t span;                 /* the newest snapshot kept for the slot less the base */
	uint8_t last;                  /* the low byte of the newest snapshot kept */
	kpnp_absence_answer answer;
} kpnp_tickstore_absence;

kpnp_tickstore_absence kpnp_tickstore_absence_of(const kpnp_tickstore *ts, size_t client, kpnp_snap_num base);

/* Whether entity e was missing from a snapshot kept above the base the absence was made for. */
static inline bool kpnp_tickstore_absence_missed(const kpnp_tickstore_absence *a, kpnp_entity e)
{
	const kpnp_tickstore_run *p;

	if (a->answer != KPNP_ABSENCE_ROW) {
		return a->answer == KPNP_ABSENCE_TRUE;
	}
	if (e.v >= a->entities) {
		return true;
	}
	p = a->row + e.v;
	return p->run == 0u || p->num != a->last || p->run < a->span;
}

/* What the store holds and counts; the bytes one client holds now (kpnp_tickstore_client_bytes). */
void kpnp_tickstore_stats_get(const kpnp_tickstore *ts, kpnp_tickstore_stats *out);
size_t kpnp_tickstore_client_bytes(const kpnp_tickstore *ts, size_t client);

#endif /* KPNP_TICKSTORE_H */
