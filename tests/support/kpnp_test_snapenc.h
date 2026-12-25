/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The fixture of the snapshot encoder's tests (sm/kpnp_snapenc.h): the classes of a classic level (RFC 14.3) and two
   of the tests' own (a second entity class, and one with an entity field), compiled for the library and declared to
   the reference model; a tick store over a counting allocator and an encoder; the rows of a seeded world stored as
   kpnp_server_tick stores them; the snapshot's parts applied by the reference model; and the dump of bodies for the
   second codec (tests/xcodec/xcodec_repl.py). Not part of the library. */

#ifndef KPNP_TEST_SNAPENC_H
#define KPNP_TEST_SNAPENC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "codec/kpnp_bind.h"
#include "kpnp_test_classic.h"
#include "kpnp_test_refmodel.h"
#include "kpnp/arena.h"
#include "sm/kpnp_snapdec.h"
#include "sm/kpnp_snapenc.h"
#include "sm/kpnp_tickstore.h"

#define KTS_CLASS_ENTITY2 5u /* a second entity class, the fields of kp.entity */
#define KTS_CLASS_OWNER 6u   /* an entity class of two fields: "frame" (encoding 1) and "owner" (encoding 5) */
#define KTS_CLASS_SWAP 7u    /* left to a test, which compiles a class of its own there */
#define KTS_CLASSES 8u       /* class ids 1 to 7 */
#define KTS_SERIAL 3u
#define KTS_OUT_BYTES 65536u
#define KTS_BASELINES KC_MAX_EDICTS /* the most baselines the fixture keeps: one for every entity number */
#define KTS_BASELINE_POOL (KC_MAX_EDICTS * 1024u) /* their BASELINE bodies and BYTES values, 1 KiB each */

typedef struct kts_config {
	size_t budget;
	size_t clients;
	size_t entities;
	uint64_t max_entities;
	size_t slots;
	size_t pool_bytes;
} kts_config;

/* A baseline the fixture keeps (kts_baseline): its class, its values (BYTES values in the pool, "event" 0, as a
   packed row keeps it), and its BASELINE body in the pool. */
typedef struct kts_base {
	kpnp_class_id cls;
	kpnp_wval row[KC_MAX_FIELDS];
	size_t body_at;
	size_t body_len;
} kts_base;

typedef struct kts {
	kc_profile profile;
	const kpnp_class *cls[KTS_CLASSES];          /* by class id */
	const kpnp_binding *bind[KC_CLASSES];        /* the classic classes' bindings */
	kpnp_rec_ctx ctx;
	kpnp_tickstore *ts;
	kpnp_snapenc *enc;
	kref_model *model;
	uint8_t out[KTS_OUT_BYTES];
	kpnp_wval player[KC_MAX_FIELDS];             /* a player row */
	kpnp_wval row[KC_MAX_FIELDS];                /* scratch for entity rows */
	size_t faults;                               /* calls of the fixture that failed */
	uint32_t baseline_decl[KC_MAX_EDICTS];       /* by entity: its baseline's declaration number (0: none); kts_in */
	uint32_t decl_acked;                         /* kts_in's decl_acked: 0 unless a test sets it */
	uint16_t baseline_ix[KC_MAX_EDICTS];         /* by entity: 1 + its index in baseline, 0: none */
	kts_base baseline[KTS_BASELINES];
	size_t baselines;
	uint8_t pool[KTS_BASELINE_POOL];
	size_t pool_used;
} kts;

/* The fixture (static storage, one at a time); false when anything could not be made. kts_close is true when the
   store's allocator holds nothing and no call of the fixture failed (faults). */
bool kts_open(kts **out, const kts_config *cfg);
/* kts_open with the encoder's entities (kpnp_snapenc_config) set to entities_work; above 0, the store's client
   block holds the ages of its entity numbers (kpnp_snapenc_ages_bytes of cfg->entities). kts_open is 0. */
bool kts_open_work(kts **out, const kts_config *cfg, size_t entities_work);
/* kts_open_work with the classic classes declared with the options opts (KC_OPT_*, kc_profile_init_opts); the
   second entity class takes kp.entity's declaration with them. kts_open_work is opts 0. */
bool kts_open_opts(kts **out, const kts_config *cfg, size_t entities_work, uint32_t opts);
bool kts_close(void);

/* A snapshot's input with the fixture's defaults: level KTS_SERIAL, history 32, max_parts 255, a player of
   KC_PLAYER with t->player, the room of a large credit and queue at direct_max 1200, out = t->out, ctx = &t->ctx,
   baseline_decl = t->baseline_decl (KC_MAX_EDICTS entries), decl_acked = t->decl_acked, every class acknowledged. */
kpnp_snapenc_in kts_in(kts *t, size_t client, uint64_t number, uint64_t acked);

/* The world's rows as tick w->tick + 1, through the bindings. */
void kts_world_tick(kts *t, const kc_world *w);
/* Client i's player row of the world into t->player; its visible list and vis into in. */
void kts_world_view(kts *t, const kc_world *w, uint32_t i, kpnp_snapenc_in *in);

/* A tick of entities 1 to count of class cls (1, 5 or 6), frame = salt + e, "event" ev on entity ev_e (0: none);
   none of entity skip. */
void kts_tick(kts *t, uint64_t tick, const kpnp_class *cls, size_t count, uint64_t salt);
void kts_tick_ev(kts *t, uint64_t tick, size_t count, uint64_t salt, uint32_t ev_e, uint64_t ev);

/* 8.5: the baseline of entity e, of class cls (kind 1), with the values of row, declared as number decl: kept for
   start_of (t->ctx answers KPNP_START_BASELINE from it, KPNP_EMPTY for an entity without one), its number set in
   t->baseline_decl, its BASELINE body given to the reference model and kept for kts_dump_open (call it before).
   False, and nothing kept, for entity 0, an entity at or above KC_MAX_EDICTS, a second baseline of e, a class the
   fixture does not have or not of kind 1, no room, or a body the reference model refuses. */
bool kts_baseline(kts *t, kpnp_entity e, kpnp_class_id cls, const kpnp_wval *row, uint32_t decl);

/* The snapshot's parts applied over base (NULL: none) by the reference model. */
kref_result kts_apply(kts *t, const kpnp_snapenc_out *o, const kref_map *base, kref_map *into);

/* 8.2: what the client is to be shown of fresh fields. want holds the world's values; each entity that base (the map
   the snapshot was applied over; NULL: none) holds with the same class, the player at entity 0 too, gets a record
   that starts from the base, and so takes base's value of every fresh field of its class (bit 1 in a class of kind 1
   or 2, but "event" of kind 1): the value the client held before. Any other entity has a record with head bit 1 and
   keeps the world's. An entity of a class with no fresh field is left as it is. False when want's pool has no room
   for a value of form 2. */
bool kts_fresh_want(const kts *t, const kref_map *base, kref_map *want);

/* A file of the second codec's dump (NULL when it cannot be opened): the level, the client's limits, every TABLEDEF
   and CLASSDEF body, and every BASELINE body kept (kts_baseline); then kts_dump_snap for each snapshot and the map
   the reference model gave it. */
FILE *kts_dump_open(kts *t, const char *name);
void kts_dump_snap(kts *t, FILE *f, const kpnp_snapenc_in *in, const kpnp_snapenc_out *o, const kref_map *m);

/* The limits the tests' clients state: an mtu of 1200, a rate of 1,000,000, windows and messages of 65536, 4096 of
   manifest, 256 classes, 64 tables of 65536 entries, and the entities, history and parts given. */
kpnp_limits kts_client_limits(uint32_t max_entities, uint32_t history, uint32_t max_parts);

/* A client's snapshot decoder as a client endpoint makes it: its arena of the level arena's budget for the limits
   (kpnp_endpump_level_budget, the library's default), and its pool budget that budget less what the level arena holds
   when the level's first SNAP comes (the classic classes compiled, measured; the most the tables may take,
   max_table_bytes + max_manifest; the decoder's fixed part) and less the reserve for later declarations
   (kpnp_session_snap_rx_budget). The caller gives the arena (released with kts_decoder_close). */
typedef struct kts_decoder {
	kpnp_arena *arena;  /* in: the arena to make */
	kpnp_snapdec *d;    /* the decoder, NULL until made */
	size_t level;       /* the level arena's budget */
	size_t schema;      /* the bytes the classic classes take compiled */
	size_t budget;      /* the decoder's pool budget */
	bool arena_on;      /* the arena was made */
} kts_decoder;

/* k->arena made over source and the decoder of the level KTS_SERIAL, the limits' entities, history and parts, in it;
   false when anything could not be made (k->arena_on says whether the arena must still be released). */
bool kts_decoder_open(kts *t, const kpnp_limits *l, const kpnp_chunk_source *source, kts_decoder *k);
/* The arena released, when it was made. */
void kts_decoder_close(kts_decoder *k);

#endif /* KPNP_TEST_SNAPENC_H */
