/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The synthetic world of the endpoint simulator ("world:" in a scenario, esim_scenario.h): a seeded classic world
   (kpnp_test_classic.h) that the server's engine replicates to every client, and the property every snapshot a
   client completes is judged by.

   The engines. Without "world" the server declares two minimal classes and nothing is replicated, as before. With
   it the server begins each level as a classic module does (the profile's tables and classes, then the
   baselines), the server and each client get an allocator of their own, and a client binds the profile's classes
   with the library's default level arena. Every tick of the level the server's engine steps the world, gives it to
   kpnp_server_tick (ticks counted from 1 at each level), makes the snapshot of each entered connection that
   kpnp_server_snapshot_due names (the client's view cut to its max_entities, with the newest command the engine
   applied), and sends sound EVENTs of the entities that fired an "event" in that client's view, reliable or not
   by a seeded rule (all unreliable in a world of "unreliable 1"), each entity's sound followed by its
   temporary-entity unit (LEGACY, unreliable) while the tick's "units" last; it takes KPNP_SEV_INPUT. Each
   client's engine gives one command a tick once it has a level, reads each KPNP_CEV_SNAPSHOT and takes each
   KPNP_CEV_EVENT and KPNP_CEV_GAME_BYTES. The engines stop "settle" before the end, so that what they sent can
   arrive.

   The property, written from the RFC (8.1 to 8.5, 9.1, 10, 16) and kpnp/kpnp.h, never from the code under test.
     digests   once a tick every present entity's wire values (the reference model's, kc_world_wire) are reduced
               to a 64-bit digest over its class and its state fields in declaration order, each as fixed-width
               bytes (form 0 eight bytes, an angle modulo 2^bits; form 1 the four bytes, a value that is not
               finite as zero; form 2 its length and bytes), never "event" and never a fresh field (flags bit 1);
               a held row of a client is reduced the same way. The digests of a tick are kept while a snapshot made
               of it can be in flight.
     made      when kpnp_server_snapshot returns KPNP_OK for a client, the tick, the client's visible list as made
               and its player's digest are recorded, keyed by the connection's level serial and the tick (ticks
               begin again at a level).
     judged    at a client's KPNP_CEV_SNAPSHOT n (white-box: the snapshot the session holds, and its base b), each
               entity of the made view, of n or of b is fresh when n shows it as the made view has it (present
               with that digest, or absent), else held when n shows it as b does, else a breach. The player is
               always fresh (8.4: never held back). No record of the made view for n's tick is a breach, never a
               judgement skipped. The public read gives as many entities as the event, and where "read" names the
               client its rows reduce to the same digests as the held rows.
     versions  an entity's version in n is n when fresh, and its version in b when held. A step-back is an
               entity present in n and in the snapshot the client completed before (n') whose version in n is the
               lower and whose row shown differs from the one n' showed; its depth is the difference. One after a
               run of r fresh snapshots of at least g = n - b is deep when its depth passes g - 1, one after a run
               below g is protected (printed only); the run is the one in progress at n', else the latest that
               ended (a held entity takes its version from its base, and with g above 1 consecutive snapshots have
               different bases). A connection whose records were never held back (white-box: the server's count)
               has no step-back.
     streaks   an entity's streak is its consecutive held snapshots; the largest is gated against "bound:" when
               the scenario gives one. An entity of the late class is left out until it is shown with it.
     unsettled a hold-back unsettles an entity; a snapshot that carries a record of it settles it again, and so
               does a run of g fresh snapshots (from its first) or a snapshot that shows it absent as the tick has
               it. A snapshot whose base already shows its newest row does neither. Its unsettled count is the
               snapshots the client judged from the hold-back to the one that settles it (or past the last judged,
               for one still unsettled at the end). An entity that has stopped changing is taken within the bound
               and g - 1 snapshots of the hold-back (8.4); one that alternates between its newest row and an
               older one without being taken again is never settled.
     input     the "input" of n is the newest command the server's engine had applied when it made n (10).
     parts     n shows no more entities as its base has them than the server held back when it made n (8.4: a
               snapshot of which a part is missing is never shown).
     fresh     where the entity class has fresh fields (the profile's, "fresh 1"), this library's rule for them (not
               the protocol's: 8.2 lets a server send them in a record with head bit 1 at other times): for an entity
               n shows that its base showed with the same class, each fresh value is the base's; for an entity new
               to the client (not in the base, a class change, or n has no base) it is the world's at n's tick. In a
               world of "afresh 1" an entity that stays shows the fresh values of the tick of the row n shows: the
               world's at n's tick, or the base's with the base's row (a record deferred, 8.4), counted with the
               streak of deferrals (esim_fresh.h). A value that is not is a breach naming the entity and the field.
               Entities judged new to the client are counted with or without fresh fields (new_entries).
     "event"   the "event" a row of n carries is 0 or the greatest "event" of that entity in the ticks after the tick
               of the snapshot the server made for this client before n, up to n's tick (16; with no snapshot before,
               that tick's own); one that was due and is not carried is lost, else arrived.
     events    each reliable EVENT is taken once and in the order sent, an unreliable one at most once; at the end
               the reliable ones sent are those taken plus at most the client's events_dropped.
     commands  the server's KPNP_SEV_INPUT numbers rise on each connection.
   A breach is recorded as the other oracles' are (esim_world.h). Each judged snapshot is a line of the trace.

   Facts an "expect world" line names (sums over the clients unless said): judged, judged_min (the fewest of a client),
   fresh_min, held (the server's records held back, over the connections), stepbacks, deep, protected, streak (the
   largest), unsettled (the largest), g_max, ev_arrived, ev_lost, events_lost (the encoder's), rel_sent, rel_missing
   (reliable EVENTs sent and not taken nor counted dropped), unrel_sent, unrel_taken, unrel_missing (unreliable EVENTs
   sent and not taken), cmds_sent, cmds_taken, cmds_missing (commands sent after the client's ENTER, neither taken by
   the server nor counted dropped in its events_dropped), s_events_dropped (the server's), evictions (the tick store's),
   evicted and no_base (the connections' counts), evicted_min (the fewest of a connection), evict_last (when the store
   last evicted, 0: never), nobase_after (the most snapshots without a base a client completed after the last link
   step), late_shown (the most snapshots from a client's CLASS event of the late class to the first that shows its
   entities with it), late_unshown (clients that never showed them), late_table_missing (clients open at the end
   that did not get the late table's TABLE event and every TABLE_SET of it), enc_entities, unranked, from_baseline,
   client_peak
   (the store's most for one client), c_diag (the clients' diagnostics), no_room (KPNP_DIAG_SNAP_NO_ROOM on the clients
   still open), server_over (the server allocator's peak above its fixed part, the default tick_store_budget, the
   bytes the store's presence takes for the server's client slots and entity numbers
   (kpnp_tickstore_presence_bytes, which the default leaves out) and each connection's arena and two level blocks;
   0 within), c_closed, incomplete, direct_dropped, events_dropped (the
   clients'), first_based (first snapshots of a level after the first that had a base), cap4 (snapshots made at four
   parts with a base), parts_max, kept_max (the most snapshots a client held at once), above_max (entities at or above a
   client's max_entities in a held snapshot), read (snapshots whose public read was compared), new_entries (entities
   judged that the snapshot's base did not hold, or held with another class) and fresh_entries (of them, those whose
   fresh values were checked, in a world with fresh fields), steady_judged and steady_new (the snapshots judged in the
   steady window of a lab run, and their entities new to the client), ev_greater (of ev_arrived, the events whose
   window between two snapshots held a newer event that was smaller: where the greatest and the newest differ),
   afresh_taken, afresh_deferred and afresh_streak (in a world of "afresh 1": the records of entities that stay that
   started afresh, the snapshots that deferred one, and the most consecutive deferrals of one entity, esim_fresh.h),
   returned_taken, returned_stale, returned_held, returned_removed, held_starts and stale_starts (in a world with
   fresh fields: the entities that returned to a client's view, a snapshot made for it after the base not holding
   them, whose record was sent; of those, the ones whose base's fresh values were not the world's; the ones whose
   record was left out and that were removed; the ones held back, 8.4, where not even the removal fitted; and of
   those, the ones the client's snapshot before did not show, with fresh values that are not the tick's; and the
   entities shown that the client's snapshot before did not show, with fresh values that are not the tick's, a held
   return apart: zero where the rule holds). removal_starts, removal_stale, removal_full and removal_open (in every
   world: the entities a snapshot shows as its base's row, its record held back, that the client's snapshot before
   did not show, whether or not the tick holds them: the client shows again, from a row older than any it has had
   since, an entity it had removed; of those, with fresh values (a world with fresh fields) that are not the world's
   at the base's tick; those in a snapshot whose parts were full, which the judge takes to be one made with a record
   held back at as many parts as min(max_parts, 4), as cap4 has it (it cannot see the room left in the last part, so
   removal_full is an upper bound of the starts that the removal not fitting excuses, and removal_open, the rest, is
   the strict figure)), and
   shown_removed (the entities the tick holds that a snapshot removed and the client's snapshot before showed: shown
   once and gone), waits (the runs of snapshots that an entity was held, ended by a snapshot that shows it fresh),
   wait_median and wait_p95 (the median and the 95th percentile of their lengths; streak is the longest run, ended
   or not) and gone_max (the most entities one snapshot lacks that its base holds). The line "expect <client> <fact>"
   gives the fact of one client. */

#ifndef ESIM_REPL_H
#define ESIM_REPL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "conn/kpnp_session_snap_tx.h"
#include "esim_rqueue.h"
#include "esim_world.h"
#include "kpnp_test_classic.h"
#include "lab_alloc.h"

#define ESIM_REPL_RING 64u   /* ticks and made views kept: 6.4 s at the classic tick */
#define ESIM_REPL_PRES 64u   /* the newest snapshots made for a client whose entities are kept (esim_rpeer.pres) */
#define ESIM_REPL_SLOTS 34u  /* version slots: a base is at most 32 below a snapshot (history kept at 32) */
#define ESIM_REPL_LATE 9u    /* the class number of the late class */
#define ESIM_REPL_LATE_TABLE 40u /* the table number of the table declared after READY */
#define ESIM_REPL_LATE_ENTRIES 64u
#define ESIM_REPL_PARTS 64u  /* the parts of a snapshot the dump keeps */
#define ESIM_REPL_UNIT_BYTES 8u /* a unit the server's engine sends: protocol 32's temporary entity, an explosion */
#define ESIM_REPL_FRESH_MAX 16u /* the fresh fields of the entity class that the judge follows */
#define ESIM_REPL_WAITS 64u     /* the waits counted by length: a longer one is counted in the last */

/* One tick of the world as the oracle keeps it. tick 0: unused. */
typedef struct esim_tickrec {
	uint64_t gen;     /* the server's level: levels begun */
	uint64_t tick;
	uint64_t *digest; /* [edicts]: 0 for an entity not present */
	uint8_t *event;   /* [edicts]: its "event" at this tick */
	uint8_t *late;    /* [edicts]: 1 for an entity of the late class */
	uint64_t *fresh;  /* [edicts x nfresh]: the digests of an entity's fresh values; NULL without fresh fields */
} esim_tickrec;

/* A snapshot the server made for a client. serial 0: unused. */
typedef struct esim_made {
	uint64_t serial;    /* the connection's level serial */
	uint64_t gen;
	uint64_t tick;
	uint64_t prev_tick; /* of the snapshot made before in the level; 0: none */
	uint64_t player;    /* the player's digest */
	uint64_t input;     /* the newest command applied, as the view gave it */
	uint64_t held;      /* the records the server held back (white-box: the encoder's count) */
	bool full;          /* its parts were full: a record held back, at as many parts as the limits allow */
	uint8_t *vis;       /* [edicts / 8 + 1]: the visible list as a bit set */
} esim_made;

/* The versions of a snapshot a client holds. num 0: unused. */
typedef struct esim_vslot {
	uint64_t num;
	uint64_t gen;
	uint64_t tick;
	uint32_t *ver; /* [edicts]: 0 for an entity not shown */
	uint64_t *dig; /* [edicts]: the digests of its rows (a held snapshot does not change) */
	uint32_t *cls; /* [edicts]: the class of each row shown */
	uint64_t *fval; /* [edicts x nfresh]: the digests of the fresh values of each row shown; NULL without them */
} esim_vslot;

/* What the property counts for one client. */
typedef struct esim_rcount {
	uint64_t judged, fresh, held, stepbacks, deep, protected_, streak_max, unsettled, g_max;
	uint64_t ev_arrived, ev_lost, rel_sent, rel_taken, unrel_sent, unrel_taken;
	uint64_t ev_refused;      /* events, and units, the server's engine dropped for want of room (KPNP_E_BUFFER) */
	uint64_t cmds_sent, cmds_taken, nobase_after, read, kept_max, above_max, first_based, nover;
	uint64_t parts_max, cap4, cap4_held, late_after, first_bytes;
	uint64_t read_gone; /* frame reads that found their snapshot given up (8.3: KPNP_E_STATE), and events that found
	                       no room in the queue */
	uint64_t snap_events, frame_reads, frames_multi; /* a frame client's snapshot events, the snapshots its frames
	                                                    read, and the frames that read two or more */
	uint64_t level_dropped; /* snapshot events a LEVEL event dropped before a frame read them */
	uint64_t new_entries;   /* entities judged that the snapshot's base did not hold, or held with another class */
	uint64_t fresh_entries; /* of them, in a world with fresh fields, those whose fresh values were checked */
	uint64_t steady_judged, steady_new; /* the snapshots judged, and the new entities of them, in the steady window */
	uint64_t ev_greater;    /* events that arrived whose window held a newer, smaller event (16: the greatest) */
	uint64_t afresh_taken;  /* "afresh 1": entities that stay whose record started afresh (esim_fresh_taken) */
	uint64_t afresh_deferred; /* and the snapshots that showed one deferred (esim_fresh_deferred) */
	uint64_t afresh_streak; /* the most consecutive snapshots one entity was deferred in */
	uint64_t returned_taken; /* entities that returned (8.2) whose record was sent: shown with the world's values */
	uint64_t returned_stale; /* of those, the ones whose base's fresh values were not the world's */
	uint64_t returned_held;  /* entities that returned whose record was held back (8.4): shown as the base has them,
	                            which is only where not even their removal fitted */
	uint64_t returned_removed; /* entities that returned whose record was left out and that the snapshot removed: not
	                              shown, the world's values to come with the record */
	uint64_t held_starts;    /* of returned_held, those the client's snapshot before did not show, with fresh values that
	                            are not the tick's: the client starts from stale values */
	uint64_t stale_starts;   /* entities not in the client's snapshot before, shown with fresh values that are not the
	                            tick's, and not held back: the rule failing */
	uint64_t removal_starts; /* entities shown as the base's row (held back) that the client's snapshot before did not
	                            show: an entity the client had removed, shown again from an older row */
	uint64_t removal_stale;  /* of those, with fresh values that are not the world's at the base's tick */
	uint64_t removal_full;   /* of those, in a snapshot whose parts were full (esim_made.full) */
	uint64_t removal_open;   /* and the rest: removal_starts less removal_full */
	uint64_t shown_removed;  /* entities the tick holds that the snapshot removed and the client's snapshot before
	                            showed */
	uint64_t gone_max;       /* the most entities a snapshot lacks that its base holds */
	uint64_t waits;          /* the waits ended (wait_hist's sum), and their median and 95th percentile */
	uint64_t wait_median, wait_p95;
	uint64_t wait_hist[ESIM_REPL_WAITS]; /* the waits ended by length in snapshots (streak): the last holds the longer */
} esim_rcount;

/* One peer's side of the world: the server's engine's and the client's engine's. */
typedef struct esim_rpeer {
	kpnp_test_alloc *alloc;    /* the test adapter; NULL when the lab gives this side a counting allocator */
	lab_alloc *plain;          /* the lab's counting allocator (esim_world.plain_alloc), else NULL */
	kpnp_limits lim;
	/* the server's engine */
	uint64_t entered;          /* the level serial whose ENTER the server took; 0: none */
	uint64_t last_tick;        /* the tick of the newest snapshot made in this level; 0: none */
	uint64_t applied;          /* the newest command taken */
	uint64_t told_tick;        /* the tick length of the interval the client was told (kpnp_server_snapshot's
	                              PARAM); 0: none */
	kpnp_session_snap_counts counts; /* the connection's, as last read (white-box) */
	esim_made made[ESIM_REPL_RING];
	uint8_t *pres;             /* [ESIM_REPL_PRES][2][edicts / 8 + 1]: for each of the newest snapshots made, by number
	                              modulo ESIM_REPL_PRES, the entities its entries hold, and of those the ones that
	                              are the base's row (held back); filled from the store's entries (white-box) */
	uint64_t pnum[ESIM_REPL_PRES]; /* the number each of them is of; 0: none */
	/* the client's engine */
	uint64_t level;            /* the serial of its newest LEVEL */
	esim_rqueue reads;         /* the snapshot events its next frame reads (a client with frames) */
	uint64_t frame0;           /* the time of its engine's first frame (fps clients) */
	uint64_t frames;           /* the frames its engine has run */
	uint64_t ready;            /* the serial of its newest READY: its classes are known */
	uint64_t c_entered;        /* the serial it sent ENTER for */
	uint64_t enters_seen;
	uint64_t last_rel;         /* the newest reliable EVENT taken, as tick x 2^16 + entity */
	uint8_t *unrel_seen;       /* [RING][edicts / 8 + 1]: unreliable EVENTs taken, by tick */
	uint64_t *unrel_tick;      /* [RING]: the tick each row of unrel_seen is of */
	uint64_t prev_num;         /* the snapshot it completed before in this level; 0: none */
	uint64_t last_num;         /* the newest snapshot it completed, in any level */
	uint64_t nobase_link;      /* the link step nobase_after counts from */
	esim_vslot slot[ESIM_REPL_SLOTS];
	uint32_t *run;             /* [edicts]: consecutive fresh snapshots */
	uint32_t *last_run;        /* [edicts]: the length of the run before, once it ended */
	uint32_t *streak;          /* [edicts]: consecutive held snapshots */
	uint64_t *unset;           /* [edicts]: the judged snapshot whose hold-back unsettled it; 0: settled */
	uint32_t *afs;             /* [edicts]: consecutive snapshots that deferred its record afresh ("afresh 1") */
	uint64_t late_class_at;    /* judged snapshots when its CLASS event of the late class came */
	uint64_t late_class_t;     /* and when */
	bool late_class;
	bool late_shown;
	bool late_table;           /* its TABLE event of the late table came */
	uint32_t late_sets;        /* and the TABLE_SET events of that table */
	esim_rcount n;
} esim_rpeer;

/* The rows a client's public read writes, for one client at a time. */
#define ESIM_REPL_STRIDE (sizeof(gs_player) > sizeof(gs_entity) ? sizeof(gs_player) : sizeof(gs_entity))
typedef struct esim_readbuf {
	uint8_t *rows;             /* [edicts], strided by ESIM_REPL_STRIDE (the player's row is held to the stride) */
	kpnp_entity *ents;
	kpnp_class_id *cls;
	gs_player player;
} esim_readbuf;

/* client 0's chain for the second codec. */
#define ESIM_REPL_DUMP_KEPT 8u
typedef struct esim_dump {
	FILE *f;
	uint64_t serial;           /* the level dumped */
	uint64_t num[ESIM_REPL_DUMP_KEPT]; /* the snapshots whose parts are kept, by number modulo the count */
	uint8_t *part[ESIM_REPL_DUMP_KEPT][ESIM_REPL_PARTS];
	size_t len[ESIM_REPL_DUMP_KEPT][ESIM_REPL_PARTS];
	size_t count[ESIM_REPL_DUMP_KEPT]; /* the parts up to the last; 0: the last not yet seen */
	bool based;                /* the baselines are written */
	bool done;                 /* the level dumped is over */
} esim_dump;

/* What the end of the run read of the endpoints, for the facts (every member a uint64_t). */
typedef struct esim_rend {
	uint64_t held, evicted, no_base, rel_missing, c_diag, c_closed, incomplete, events_dropped, direct_dropped;
	uint64_t late_unshown, unranked, from_baseline, events_lost, evictions, enc_entities, client_peak, evict_last;
	uint64_t no_room, server_peak, server_over, server_bound, cmds_missing, s_events_dropped, unrel_missing;
	uint64_t enc_held, not_remembered, store_bytes, tick_held, evicted_min, late_table_missing;
} esim_rend;

typedef struct esim_repl {
	const esim_world_cfg *cfg;
	kc_profile *profile;
	kc_world *world;
	kpnp_class_id *cls;        /* [edicts]: the class of each entity as the server's engine gives it */
	uint8_t *mark;             /* [edicts]: the tick's afresh marks ("afresh 1"); NULL without */
	float *prev_old;           /* [edicts x 3]: each entity's old origin at the tick before, for the marks */
	uint32_t *prev_cls;        /* [edicts]: its class then; 0: no row (and at a level's first tick) */
	kpnp_entity *cut;          /* [edicts]: a client's visible list cut to its max_entities */
	uint64_t *dn;              /* [edicts]: the digests of the snapshot judged, 0 for an entity not shown */
	uint64_t *db;              /* [edicts]: and of its base */
	uint64_t *evn;             /* [edicts]: the "event" each row of the snapshot judged carries */
	uint32_t *cn;              /* [edicts]: the class of each row of the snapshot judged, and of its base (cb) */
	uint32_t *cb;
	uint64_t *fvn;             /* [edicts x nfresh]: the digests of its rows' fresh values, and of its base's (fvb) */
	uint64_t *fvb;
	uint32_t nfresh;           /* the fresh fields of the entity class, at most ESIM_REPL_FRESH_MAX */
	uint32_t fresh_ix[ESIM_REPL_FRESH_MAX]; /* their indexes among the class's fields */
	uint64_t dplayer;          /* the player's digest in the snapshot judged */
	kref_map *map;             /* the world's wire values of a tick */
	kref_map *one;             /* one row's wire values */
	esim_tickrec rec[ESIM_REPL_RING];
	uint32_t edicts;
	uint32_t clients;
	uint64_t gen;              /* levels begun */
	uint64_t tick;             /* the level's newest tick; 0: none */
	uint64_t tick_us;          /* the level's tick length */
	uint64_t stop_at;          /* the engines stop here */
	kpnp_test_alloc *salloc;   /* the server's: as the peers' alloc and plain */
	lab_alloc *splain;
	esim_rpeer *peer;          /* [npeers] */
	esim_readbuf rb;
	bool late_on;
	bool late_table_on;        /* the late table was declared */
	uint64_t late_at;          /* when the late class was declared */
	uint64_t link_at;          /* the newest link step */
	uint64_t evictions;
	uint64_t evict_last;
	size_t server_fixed;       /* the server allocator's live bytes once the first level was begun */
	uint64_t per_min;          /* the fewest records a ranked snapshot took; UINT64_MAX: none */
	uint64_t cand_max;         /* the most candidates of a ranked snapshot */
	uint64_t enc_parts;        /* the encoder's parts and held records counted when the last snapshot was recorded */
	uint64_t enc_held;
	uint64_t ring_max;         /* the most ticks kept at once that a made view still names */
	esim_rend end;
	esim_dump dump;
} esim_repl;

/* ---- esim_repl.c: the engines (called by the world's files) ---- */

/* With "world": the world and the oracle, the allocators, and the first tick scheduled; true without one. */
bool esim_repl_create(esim_world *w);
/* After the endpoints are destroyed: each allocator has nothing left; everything is freed. */
void esim_repl_destroy(esim_world *w);
/* The configuration of the server and of a client under "world". */
void esim_repl_server_config(esim_world *w, kpnp_server_config *cfg);
void esim_repl_client_config(esim_world *w, esim_peer *p, kpnp_client_config *cfg);
/* The next level, as a classic module begins it, with its baselines. */
kpnp_result esim_repl_begin_level(esim_world *w);
/* The client's bindings: the profile's. */
kpnp_result esim_repl_client_bind(esim_world *w, esim_peer *p);
/* The player of the peer's client. */
kpnp_entity esim_repl_player(const esim_world *w, const esim_peer *p);
/* Whether the EVENT of entity e at tick t goes reliably: never in a world of "unreliable 1", else by a seeded rule;
   both engines know it. */
bool esim_repl_reliable(const esim_repl *r, uint64_t t, uint32_t e);
/* The tick the clock gave: the world steps and the engines act. */
void esim_repl_tick(esim_world *w);
/* An event of the application kind: side 0 is the tick, side n a frame of client n - 1 at its fps, which gives the
   frame's command and reads, in full and in order, each snapshot its events named since its last frame (an
   engine reads at the event: KPNP_E_STATE is counted, not a breach), and queues the next frame. */
void esim_repl_app(esim_world *w, uint32_t side);
/* The bytes live and the most live of a side's allocator, whichever kind it is: the server's (ESIM_LAB_SERVER) or a
   client's, and without "world" the one adapter every side shares. Zero for a peer there is none of. */
void esim_repl_mem(const esim_world *w, uint32_t peer, size_t *live, size_t *peak);
/* The events the engines take. */
void esim_repl_server_event(esim_world *w, esim_peer *p, const kpnp_server_event *ev);
void esim_repl_client_event(esim_world *w, esim_peer *p, const kpnp_client_event *ev);
/* A datagram reaches the client's engine (before the library has it). */
void esim_repl_client_datagram(esim_world *w, esim_peer *p, const uint8_t *b, size_t n);
/* "link" and "lateclass". */
void esim_repl_step(esim_world *w, const esim_step *s);

/* ---- esim_repl_judge.c: the property ---- */

/* The world's tick into the oracle's records. */
void esim_repl_record_tick(esim_world *w);
/* A snapshot the server made for p's client, recorded at kpnp_server_snapshot's KPNP_OK. */
void esim_repl_record_made(esim_world *w, esim_peer *p, const kpnp_view *v);
/* The client's KPNP_CEV_SNAPSHOT. */
void esim_repl_judge(esim_world *w, esim_peer *p, const kpnp_client_event *ev);
/* The client's LEVEL: what it holds is gone. */
void esim_repl_client_level(esim_world *w, esim_peer *p);
/* The public read of snapshot n into the read buffer: the library's result, and out as it gave it. The engine's read
   of each frame and the judge's both go through it; timed, it is the lab's "read" phase. The frame's read is timed;
   the judge's only for a client without frames (fps 0), whose engine reads nothing else, so that the phase holds one
   kind of read. */
kpnp_result esim_repl_read(esim_world *w, const esim_peer *p, kpnp_snap_num n, kpnp_rows_out *out, bool timed);
/* The frame reads of client peer that found the snapshot given up (8.3's history passed with nothing complete: the
   engine has nothing to draw), and the snapshot events that found no room to wait for a frame; 0 for a peer without
   frames or outside the world. */
uint64_t esim_repl_read_gone(const esim_world *w, uint32_t peer);
/* The 64-bit digest of one row of class cls (its wire values, by the profile's declaration). */
uint64_t esim_repl_digest_wvals(const kref_class *c, uint32_t cls, const kpnp_wval *v);
uint64_t esim_repl_digest_map(const kref_class *c, uint32_t cls, const kref_map *m, uint32_t e);

/* ---- esim_repl_end.c: the end of the run ---- */

/* The end lines of the trace, the checks of the end and the three measures. */
void esim_repl_end(esim_world *w);
/* A fact an "expect world" line names: true and its value, or false for no such fact. */
bool esim_repl_fact(const esim_world *w, const char *fact, uint64_t *out);
/* The count fact of one client, as an "expect <client> <fact>" line names it (the counts esim_repl_fact sums or takes
   over all of them): false when there is no such count or no such client. */
bool esim_repl_peer_fact(const esim_world *w, uint32_t peer, const char *fact, uint64_t *out);

/* The count fact of one client (the counts esim_repl_fact sums or takes over all of them): false when there is no such
   count or no such client. */
bool esim_repl_peer_fact(const esim_world *w, uint32_t peer, const char *fact, uint64_t *out);

/* ---- esim_repl_dump.c: client 0's chain for the second codec ---- */

void esim_repl_dump_open(esim_world *w);
/* The late class's CLASSDEF, when it is declared. */
void esim_repl_dump_class(esim_world *w, const kpnp_class_desc *c);
void esim_repl_dump_datagram(esim_world *w, const uint8_t *b, size_t n);
void esim_repl_dump_snap(esim_world *w, esim_peer *p, uint64_t num, uint64_t base);
void esim_repl_dump_close(esim_world *w);

#endif /* ESIM_REPL_H */
