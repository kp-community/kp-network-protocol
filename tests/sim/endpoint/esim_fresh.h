/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The rule of fresh fields that this library keeps (KP-RFC 0003 8.2), as the synthetic world's judge checks it
   (esim_repl.h): a fresh value is sent only for an entity that is new to the client, so a snapshot holds, for an
   entity its base holds with the same class, the value its base holds, and for any other entity the world's value at
   the snapshot's tick.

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
	uint32_t cls;           /* its class in the snapshot */
	uint32_t base_cls;      /* and in the base, when in_base */
	const uint64_t *held;   /* [nfresh] its values in the snapshot */
	const uint64_t *base;   /* [nfresh] its values in the base; read when it stays */
	const uint64_t *world;  /* [nfresh] the world's at the snapshot's tick; read when it is new */
} esim_fresh_entry;

/* Whether the entity is new to the client: not in the base, or in it with another class. */
bool esim_fresh_new(const esim_fresh_entry *e);

/* The index of the first fresh field whose value in the snapshot is not what the rule gives (the base's for an entity
   that stays, the world's for one that is new), or ESIM_FRESH_NONE. */
uint32_t esim_fresh_wrong(const esim_fresh_entry *e);

#endif /* ESIM_FRESH_H */
