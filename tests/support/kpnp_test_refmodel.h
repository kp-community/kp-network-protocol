/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A reference model of KP-RFC 0003 for tests: written from the specification's text alone, it shares no code with
   the library. It includes no header of include/ or src/, calls no library function, and its CMake target links
   nothing, so a test that compares the library with it compares two readings of the text. It is an oracle for
   tests and fuzz targets, not part of the library.

   What it implements, by section of the RFC:
     6.1        reading varints, zigzag integers, bit strings, byte runs and names (malformed ones refused);
     7.1        a level discards the classes, tables and baselines of the level before;
     7.2, 7.3   CLASSDEF: the structural checks (class number, kind 5 rate, field count, duplicate names, forms, the
                bits of encoding 3, a table named by encoding 4 that is not declared, a second class of kind 4);
     7.5        TABLEDEF: the table number, declared once;
     8.1        a SNAP part: level, number, base, tick, pf, and in part 0 the input, the player record and "vis";
     8.2        entity and player records, with every protocol error the section lists;
     8.3        the base a SNAP names, held or not ("history" is the caller's: kref_must_keep);
     8.4        the parts of one snapshot given together, in any order, and the checks between them;
     8.5        BASELINE, and records that start from a baseline; bytes after its record are a protocol error
                (6.2: a body that ends in records is read to its end);
     16         the entity field "event", which is not state;
     7.3, 14.3  the wire value of a member of a game's row (kref_map_set_row): see there for what is the RFC's
                and what is this model's own choice.
   Order of reading a SNAP (6.2, 6.5, 8.3): each part is read as far as its level, and a part of another level is
   discarded there; then its number and base, and a part whose base is not held is discarded there, with no other
   effect; only then are its tick and part number read and the parts compared with one another.

   This model's own readings, which the RFC does not state as protocol errors and which wait for a ruling: a
   BASELINE whose head has bit 0 or 1 set is refused (8.5 describes the head with both bits zero and lists no
   error for one that has them).
   Not covered: the types and ranges the registry gives names (7.4), events, inputs and client events (9.1, 10,
   9.5), the client limits other than max_entities (7.6), acknowledgement and arrival (5, 8.3, 8.4).

   Wire values. A map holds, for each entity number, whether the entity is held, its class, and the value of each
   field as the wire defines it: form 0 as 64 bits (encodings 1 and 2 as two's complement), an angle of encoding 3
   as the integer from 0 to 2^bits - 1 that 7.3 holds it as, form 1 as the 32 bits sent, and form 2 as its bytes.
   A value of an encoding the model does not know is the integer of its form 0 varint, or the bytes of its form.
   Entity number 0 holds the player record (entity number 0 is not used in an entity record, 8.2). */

#ifndef KPNP_TEST_REFMODEL_H
#define KPNP_TEST_REFMODEL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define KREF_MAX_FIELDS 255u  /* 7.6 */
#define KREF_NAME_MAX 63u     /* 6.1 */
#define KREF_MAX_CLASSES 32u  /* the model's own limit on the classes of a level */
#define KREF_MAX_TABLES 32u   /* the model's own limit on the tables of a level */
#define KREF_MAX_PARTS 64u    /* the model's own limit on the parts of a snapshot */

/* The outcome of a step of the model. */
typedef enum kref_result {
	KREF_OK = 0,
	KREF_PROTOCOL = 1,   /* the input is a protocol error; why says which rule */
	KREF_NOT_HELD = 2,   /* 8.3: the SNAP's base is not the map given, or it is of another level: discarded */
	KREF_INCOMPLETE = 3, /* 8.4: a part of the snapshot is missing; the snapshot cannot be used */
	KREF_RANGE = 4,      /* a row's value has no wire value (14.3: not a finite number, too large) */
	KREF_ROOM = 5,       /* the model's own limits, or a pairing of member and field it does not convert */
	KREF_BASE_CLASS = 6  /* the base map holds an entity of a class the model has not declared: the caller's error */
} kref_result;

/* 7.2, 7.3: one field of a class. */
typedef struct kref_field {
	char name[KREF_NAME_MAX + 1u];
	uint64_t form;
	uint64_t enc;
	uint64_t param;
	uint64_t flags;
} kref_field;

/* 7.2: a class. */
typedef struct kref_class {
	uint32_t number;
	uint32_t field_count;
	uint64_t kind;
	uint64_t rate;
	char name[KREF_NAME_MAX + 1u];
	kref_field field[KREF_MAX_FIELDS];
} kref_class;

/* 7.5: a table. */
typedef struct kref_table {
	uint32_t number;
	uint64_t entries;
	uint64_t length;
	char name[KREF_NAME_MAX + 1u];
} kref_table;

/* One wire value; its bytes, for form 2, are off and len in the pool of the map that holds it. */
typedef struct kref_val {
	uint64_t v;
	uint32_t off;
	uint32_t len;
} kref_val;

/* An entity map: what a client holds of one snapshot, or the baselines of a level. Every array is owned by the
   map (kref_map_create, kref_map_destroy). */
typedef struct kref_map {
	uint64_t level;
	uint64_t number;    /* the snapshot number; 0 for a map that is no snapshot */
	uint64_t base;      /* the number of the snapshot it was applied over; 0: none */
	uint64_t tick;
	uint64_t input;     /* 8.1: the newest command applied */
	size_t max_entities;
	size_t max_fields;
	bool *held;         /* [max_entities] */
	uint32_t *cls;      /* [max_entities]: the class number of a held entity */
	kref_val *val;      /* [max_entities * max_fields] */
	uint8_t *pool;      /* the bytes of form 2 values and of vis */
	size_t pool_cap;
	size_t pool_used;
	uint32_t vis_off;
	uint32_t vis_len;
	bool vis_all;       /* 8.1: no base and an empty "vis": every area is visible */
} kref_map;

/* The declarations of the current level. */
typedef struct kref_model {
	uint64_t level;         /* 7.1: the current serial, 0 before the first LEVEL */
	uint64_t max_entities;  /* 7.6, the client's limit */
	size_t class_count;
	size_t table_count;
	kref_class cls[KREF_MAX_CLASSES];
	kref_table table[KREF_MAX_TABLES];
	kref_map *baselines;    /* 8.5 */
	const char *why;        /* the rule the last refusal names; a static text */
} kref_model;

/* A byte string the caller holds. */
typedef struct kref_bytes {
	const uint8_t *p;
	size_t n;
} kref_bytes;

/* ---- maps ---- */

/* A map for entity numbers 0 to max_entities - 1, each with at most max_fields fields, and pool_bytes bytes for
   form 2 values and vis; NULL when memory is short. */
kref_map *kref_map_create(size_t max_entities, size_t max_fields, size_t pool_bytes);
void kref_map_destroy(kref_map *m);
/* Holds nothing; the level, number, tick and input become 0. */
void kref_map_clear(kref_map *m);
/* dst holds what src holds (the same dimensions); KREF_ROOM when dst's pool is too small. */
kref_result kref_map_copy(kref_map *dst, const kref_map *src);
/* The value of field f of entity e, or NULL when the map does not hold e or f is beyond its dimensions. */
const kref_val *kref_map_get(const kref_map *m, uint32_t e, uint32_t f);
/* The bytes of a form 2 value of m, and m's vis. */
kref_bytes kref_map_bytes(const kref_map *m, const kref_val *v);
kref_bytes kref_map_vis(const kref_map *m);
/* Whether a and b hold the same entities, classes and values (the fields of each entity's class of model), and the
   same vis; on a difference, a line saying where in why (when cap is not 0). */
bool kref_map_equal(const kref_model *model, const kref_map *a, const kref_map *b, char *why, size_t cap);
/* FNV-1a over what the map holds, continued from h. */
uint64_t kref_map_hash(const kref_model *model, const kref_map *m, uint64_t h);

/* ---- declarations ---- */

/* A model for a client whose max_entities is given, with room for baselines of up to max_fields fields; NULL when
   memory is short. */
kref_model *kref_model_create(uint64_t max_entities, size_t max_fields);
void kref_model_destroy(kref_model *m);
/* 7.1: the level with this serial begins; the classes, tables and baselines of the one before are discarded. */
void kref_level(kref_model *m, uint64_t serial);
/* 7.2, 7.3: declares a class, after the checks of the header comment. */
kref_result kref_class_add(kref_model *m, const kref_class *c);
/* 7.5: declares a table. */
kref_result kref_table_add(kref_model *m, uint32_t number, const char *name, uint64_t entries, uint64_t length);
/* The class or table declared with this number, or NULL. */
const kref_class *kref_class_of(const kref_model *m, uint64_t number);
const kref_table *kref_table_of(const kref_model *m, uint64_t number);
/* The bodies of CLASSDEF (7.2), TABLEDEF (7.5) and BASELINE (8.5), read and declared. */
kref_result kref_classdef(kref_model *m, kref_bytes body);
kref_result kref_tabledef(kref_model *m, kref_bytes body);
kref_result kref_baseline(kref_model *m, kref_bytes body);

/* ---- snapshots ---- */

/* 8.1 to 8.5: the snapshot whose n parts are given (in any order) applied over base (NULL: the client holds no
   map to offer), written to out (which must not be base). KREF_OK: out holds the snapshot, with its level, number,
   base, tick and input. KREF_NOT_HELD: a part names a base other than the one given, or is not of the model's
   level. KREF_INCOMPLETE: a part is missing; the parts given were read only as far as their heads, so this says
   nothing about faults in their records. out is unchanged after either. KREF_PROTOCOL: out is left in no
   particular state. */
kref_result kref_snap_apply(kref_model *m, const kref_map *base, const kref_bytes *parts, size_t n, kref_map *out);

/* 8.3: whether a client must still keep the complete snapshot numbered held, once it has seen a SNAP of the
   current level numbered newest_seen. */
bool kref_must_keep(uint64_t held, uint64_t newest_seen, uint64_t history);

/* ---- the wire values of a game's rows ---- */

/* The C type of a member of a game's row. */
typedef enum kref_ctype {
	KREF_CT_I8 = 1,
	KREF_CT_U8,
	KREF_CT_I16,
	KREF_CT_U16,
	KREF_CT_I32,
	KREF_CT_U32,
	KREF_CT_I64,
	KREF_CT_U64,
	KREF_CT_F32,     /* a real number */
	KREF_CT_F32_DEG, /* an angle in degrees */
	KREF_CT_BYTES    /* a uint32_t length, then the bytes */
} kref_ctype;

/* Where field f of a class lives in a row: its C type, its offset, and for an integer member the step it holds
   the field at (a divisor, or the bits of a turn; 0 and 1 both mean the plain integer). */
typedef struct kref_member {
	kref_ctype ctype;
	uint32_t scale;
	size_t offset;
} kref_member;

/* Entity e of map (0: the player record) becomes held as class c with the wire values of row, member i giving
   field i. From the RFC: a form 1 float is its 32 bits (7.3); an integer member held at the field's own step is
   its value (an angle modulo 2^bits, 7.3); a scaled float is cut toward zero (14.3, a SHOULD: REQ-COMPAT-019).
   This model's own, provisional choices, which the RFC does not state: the scaled value is computed in binary64,
   as v * divisor for a fixed-point field and (v * 2^bits) / 360 for an angle in degrees (then modulo 2^bits);
   KREF_RANGE for a value that is not a finite number, that does not fit 64 bits, or that is negative in an
   unsigned encoding, and for bytes longer than the field's greatest length. A world whose values lie on their
   steps converts the same under any of these choices. KREF_ROOM: a member held at another step than its field's
   (the model does not convert), or no room in the map. */
kref_result kref_map_set_row(kref_map *map, uint32_t e, const kref_class *c, const kref_member *members,
                             const void *row);
/* Sets map's vis to these bytes; KREF_ROOM when the pool is full. */
kref_result kref_map_set_vis(kref_map *map, kref_bytes vis);

#endif /* KPNP_TEST_REFMODEL_H */
