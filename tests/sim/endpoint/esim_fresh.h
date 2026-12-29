/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The rule of fresh fields that this library keeps (KP-RFC 0003 8.2, 16), as the synthetic world's judge checks it
   (esim_repl.h).

   With no row marked afresh, a fresh value is sent only for an entity that is new to the client, so a snapshot
   holds, for an entity its base holds with the same class, the value its base holds, and for any other entity the
   world's value at the snapshot's tick.

   With rows marked afresh (kpnp_rows.afresh) wherever an entity's fresh values change, a record of an entity whose
   base holds a row older than its newest mark starts afresh, so the client always shows the fresh values of the
   tick of the row it holds: the world's at the snapshot's tick for a row of that tick, the base's for the row of the
   base (a record held back, 8.4). A row of the base with the tick's fresh values, or a row of the tick with the
   base's (an ordinary record sent after a mark), is wrong. Where the row shown is the same in both, the base's
   values are taken as a deferral, which a hold-back ends within its bound: a deferral that never ends is the fault
   of a record sent without its fresh fields, and the judge's streak of deferrals shows it.

   An entity that returned is judged as one marked: its base holds it, and a snapshot made for the client after the
   base, numbered below the one judged, did not (8.2). Its record starts afresh, so the snapshot shows the world's
   values at its tick; but where the store's entry for it is the base's row (as_base, which for such an entity is the
   server's own fact, not a comparison of digests: a record that was left out, 8.4), the base's, which is a held
   return. A record sent from the base that leaves the fresh values as the base has them, though they differ from
   the world's, is wrong.

   This is a rule of this library's server, not of the protocol: 8.2 lets a server send a fresh value in a record
   with head bit 1 at other times too, so a snapshot of another server may differ from the base's value for an entity
   that stays and still be right. Never use it to judge another server.

   Not part of the library. */

#ifndef ESIM_FRESH_H
#define ESIM_FRESH_H

#include <stdbool.h>
#include <stdint.h>

#define ESIM_FRESH_NONE UINT32_MAX

/* One entity of a snapshot judged, as the judge holds it. The values are one 64-bit digest for each fresh field of
   the entity class, in declaration order. */
typedef struct esim_fresh_entry {
	uint32_t nfresh;        /* the fresh fields of the entity class */
	bool in_base;           /* the snapshot's base holds the entity */
	bool marked;            /* the world marks its rows afresh where their fresh values change */
	bool returned;          /* it returned: a snapshot made for the client after the base did not hold it (8.2) */
	bool as_base;           /* the snapshot shows the base's row of it (by the digests of its other fields; for an
	                           entity that returned, its record was held back) */
	bool as_tick;           /* and the row of the snapshot's tick: both when the two are the same */
	uint32_t cls;           /* its class in the snapshot */
	uint32_t base_cls;      /* and in the base, when in_base */
	const uint64_t *held;   /* [nfresh] its values in the snapshot */
	const uint64_t *base;   /* [nfresh] its values in the base; read when it stays */
	const uint64_t *world;  /* [nfresh] the world's at the snapshot's tick */
} esim_fresh_entry;

/* Whether the entity is new to the client: not in the base, or in it with another class. */
bool esim_fresh_new(const esim_fresh_entry *e);

/* Whether a record of the entity starts afresh: its row is marked, or it returned. */
bool esim_fresh_afresh(const esim_fresh_entry *e);

/* The index of the first fresh field whose value in the snapshot is not what the rule gives, or ESIM_FRESH_NONE. */
uint32_t esim_fresh_wrong(const esim_fresh_entry *e);

/* Marked: an entity that stays shows the world's values, and they are not its base's (a record started afresh). */
bool esim_fresh_taken(const esim_fresh_entry *e);

/* Marked: an entity that stays shows the base's row with the base's values, which are not the world's (deferred). */
bool esim_fresh_deferred(const esim_fresh_entry *e);

/* Whether the snapshot's fresh values are the world's. */
bool esim_fresh_current(const esim_fresh_entry *e);

/* Whether the base's fresh values are not the world's: a record from the base would have left them stale. */
bool esim_fresh_stale(const esim_fresh_entry *e);

#endif /* ESIM_FRESH_H */
