/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A level declared as Community Kingpin's server is to declare it once it adopts fresh fields and "kp.beam" (KP-RFC
   0003, 8.2 and 16), as test data: the five classes with the field names, forms, encodings and parameters that
   server gives them, its eleven tables, and rows of the classic world (kpnp_test_classic.h) in the shapes those
   declarations hold, so that a peer can serve a client of that engine and bind the same classes itself.

   The declarations. They equal the classic profile's but for what a client of that engine binds:
     - old_origin.x, .y and .z of "kp.entity" are fresh fields (KPNP_FIELD_FRESH, 8.2): a record from the base leaves
       them out. "kp.beam" (class 5, kind 1) has the same fields and rows with its old origin not fresh, as the
       other end of an entity drawn as a beam changes while the entity stays; it is declared after "kp.entity";
     - the BYTES fields have the greatest lengths of its runs: "parts" KK_PARTS_MAX (a part count for an entity, a
       part mask, and up to eight parts as protocol 32 writes model parts against empty ones), "lighting"
       KK_LIGHTING_MAX (the light bits, little-endian, or nothing for no lights);
     - the classes are numbered as it numbers them (kp.usercmd 1, kp.player 2, kp.entity 3, kp.sound 4) and declared
       in that order, and the player's fields after "viewangles.z" come in its order;
     - the tables are numbered as it numbers them, with the entries of its configuration string ranges, and
       "kp.level" (table 11) of 32 entries holds the status bar's longest value, KK_LEVEL_LENGTH bytes.
   The level is the classic profile's (movement "kp.pmove").

   The rows. kk_entity and kk_player hold the classic world's rows (gs_entity, gs_player) with the runs in members of
   their own; the classic rows' own "parts" and "lighting" are not bound. kk_entity_of and kk_player_of make the runs
   from the classic rows' bytes, so the same world gives the same rows on every compiler: no run where the classic row
   has no bytes, else a part run (an entity's with a count of one to eight; a player's with no count, and none for an
   empty part mask, as such a run is written) and a light run of one to three light indexes. Not part of the
   library. A row of either entity class has the same shape. */

#ifndef KPNP_TEST_KPCLASSES_H
#define KPNP_TEST_KPCLASSES_H

#include <stddef.h>
#include <stdint.h>

#include "game_shapes.h"
#include "kpnp/kpnp.h"
#include "kpnp_test_classic.h"

#define KK_TABLES 11u
#define KK_PARTS_MAX 98u     /* a count, a part mask and eight parts of at most twelve bytes */
#define KK_LIGHTING_MAX 4u   /* three light indexes of ten bits, little-endian */
#define KK_LEVEL_LENGTH 1407u /* 22 configuration strings of 64 bytes, less the last byte */

/* The class numbers, by the classic profile's index (KC_ENTITY ...). */
#define KK_CLASS_ENTITY 3u
#define KK_CLASS_PLAYER 2u
#define KK_CLASS_BEAM 5u

/* The classes by index: the classic profile's four (KC_ENTITY ...), then the beam. */
enum { KK_BEAM = KC_CLASSES, KK_CLASSES = KC_CLASSES + 1 };

/* A part run and a light run, as a BYTES binding has them: the length, then the bytes. */
typedef struct kk_parts {
	uint32_t len;
	uint8_t data[KK_PARTS_MAX];
} kk_parts;

typedef struct kk_lighting {
	uint32_t len;
	uint8_t data[KK_LIGHTING_MAX];
} kk_lighting;

/* kp.entity and kp.player: the classic row, then the runs. */
typedef struct kk_entity {
	gs_entity s;
	kk_parts parts;
	kk_lighting lighting;
} kk_entity;

typedef struct kk_player {
	gs_player p;
	kk_parts parts;
} kk_player;

/* The profile: the server's declarations and the client's bindings. Large: keep it in static storage. */
typedef struct kk_profile {
	kpnp_field_bind bind[KK_CLASSES][KC_MAX_FIELDS];
	kpnp_field_desc desc[KK_CLASSES][KC_MAX_FIELDS];
	/* in the order they are declared: kp.usercmd, kp.player, kp.entity, kp.beam, kp.sound */
	kpnp_class_desc cls[KK_CLASSES];
	kpnp_class_bind cbind[KK_CLASSES]; /* by index (KC_ENTITY ..., KK_BEAM) */
	kpnp_table_desc table[KK_TABLES];
	kpnp_level_desc level;
} kk_profile;

/* The fields of class k (KC_ENTITY ..., KK_BEAM) in declaration order, and their number. */
const kc_field *kk_fields(size_t k, size_t *count);

/* Fills the profile. */
void kk_profile_init(kk_profile *p);

/* The classic world's rows in this profile's shapes. */
void kk_entity_of(const gs_entity *s, kk_entity *out);
void kk_player_of(const gs_player *p, kk_player *out);

#endif /* KPNP_TEST_KPCLASSES_H */
