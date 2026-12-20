/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The context of the vectors of RFC Appendix A.2 as test fixtures, shared by the tests and the fuzz targets of the
   codecs: six classes, two tables, the baseline of entity 5, and the callbacks that hand them to a record context.
   Classes 1, 2 and 5 are A.2's bytes; class 6 is the class of A.2's last example; classes 3 ("kp.sound") and 4
   ("kp.usercmd") and table 2 ("kp.sounds") are written by hand from what A.2 describes. The bytes of every
   declaration are kept beside its values (the same ones the test vectors give). Not part of the library. */

#ifndef KPNP_TEST_A2_H
#define KPNP_TEST_A2_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "kpnp/codec/class.h"
#include "kpnp/codec/record.h"

#define KPNP_A2_CLASSES 6u        /* class numbers 1 to 6 */
#define KPNP_A2_TABLES 2u         /* table numbers 1 and 2 */
#define KPNP_A2_MAX_FIELDS 8u     /* the most fields of one of the classes */
#define KPNP_A2_ARENA_BYTES 16384u /* room for the compiled classes, with space to spare */
#define KPNP_A2_BASE_ENTITIES 32u  /* the entity numbers a base can hold, 0 (the player record) to 31 */

/* One field of a declaration, as a test writes it. */
typedef struct kpnp_a2_field {
	const char *name;
	uint64_t form;
	uint64_t enc;
	uint64_t param;
	uint64_t flags;
} kpnp_a2_field;

/* The fixture: every member is filled by kpnp_a2_init. The arrays are indexed by number, so entry 0 is unused. */
typedef struct kpnp_a2 {
	kpnp_fielddef fields[KPNP_A2_CLASSES + 1u][KPNP_A2_MAX_FIELDS];
	kpnp_classdef def[KPNP_A2_CLASSES + 1u];
	kpnp_tabledef table[KPNP_A2_TABLES + 1u];
	kpnp_table_env env;                        /* table_of answers from table[]; user is the fixture */
	const kpnp_class *cls[KPNP_A2_CLASSES + 1u]; /* NULL until kpnp_a2_compile */
	kpnp_wval baseline[KPNP_CLASS_MAX_FIELDS];   /* the baseline of entity 5: origin 800, 40, 96, modelindex 1 */
	/* the base of a snapshot, as a test holds it: an entity (0 is the player record) with its class and the first
	   fields of its row; nothing is held until kpnp_a2_hold */
	bool base_held[KPNP_A2_BASE_ENTITIES];
	kpnp_class_id base_cls[KPNP_A2_BASE_ENTITIES];
	kpnp_wval base_row[KPNP_A2_BASE_ENTITIES][KPNP_A2_MAX_FIELDS];
} kpnp_a2;

/* Fills the declarations, the tables, the environment and the baseline; nothing is compiled. */
void kpnp_a2_init(kpnp_a2 *a);

/* The base holds entity e (0: the player record) as class cls, with the n values given (the other fields zero). */
void kpnp_a2_hold(kpnp_a2 *a, uint32_t e, uint32_t cls, size_t n, const uint64_t *values);
/* The base no longer holds entity e. */
void kpnp_a2_drop(kpnp_a2 *a, uint32_t e);
/* The base holds A.2's snapshot 1: the player record (class 2), entity 5 (class 1) and entity 9 (class 1). */
void kpnp_a2_hold_snapshot1(kpnp_a2 *a);
/* The base holds nothing. */
void kpnp_a2_hold_nothing(kpnp_a2 *a);
/* The row the base holds for entity e (held), as the start callback gives it. */
const kpnp_wval *kpnp_a2_base_row(const kpnp_a2 *a, uint32_t e);

/* Compiles the five classes into arena (kpnp_a2_init first); the first result that is not KPNP_OK, else KPNP_OK. */
kpnp_result kpnp_a2_compile(kpnp_a2 *a, kpnp_arena *arena);

/* The bytes of the CLASSDEF body of class 1 to 6; an empty span for any other number. */
kpnp_span kpnp_a2_classdef_body(uint32_t class_number);

/* The bytes of the TABLEDEF body of table 1 or 2; an empty span for any other number. */
kpnp_span kpnp_a2_tabledef_body(uint32_t table_number);

/* The bytes of A.2's TABLESET body (index 1 of table 1 set to "models/ak.md3") and BASELINE body (entity 5, class 1,
   origin 800, 40 and 96, modelindex 1). */
kpnp_span kpnp_a2_tableset_body(void);
kpnp_span kpnp_a2_baseline_body(void);

/* The bytes of the LEVEL body of A.2 (serial 1, 33 bytes) and of its MANIFEST body (one entry, 50 bytes). */
kpnp_span kpnp_a2_level_body(void);
kpnp_span kpnp_a2_manifest_body(void);

/* The callbacks of kpnp_table_env and kpnp_rec_ctx over a fixture that has been compiled; user is the kpnp_a2. */
kpnp_result kpnp_a2_table_of(void *user, kpnp_table_id id, kpnp_tabledef *out);
const kpnp_class *kpnp_a2_class_of(void *user, kpnp_class_id id);
/* 8.3: a record with an odd "ref" starts from the baseline of entity 5 of class 1; a record with no "ref" from
   what the base holds (kpnp_a2_hold); no other start is held. */
kpnp_result kpnp_a2_start_of(void *user, uint32_t start, kpnp_entity e, kpnp_class_id want, kpnp_class_id *cls,
                             const kpnp_wval **row);

#endif /* KPNP_TEST_A2_H */
