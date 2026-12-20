/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The record half of the testee, shared by testee_rec_ctx.c (what the testee holds: classes, tables, baselines and
   start rows, and the callbacks that give them to the codecs), testee_record.c (the records on their own) and
   testee_decl_class.c (the declaration bodies). */

#ifndef KPNP_TESTEE_REC_H
#define KPNP_TESTEE_REC_H

#include "testee.h"

#define TV_MAX_CLASSES 512u
#define TV_MAX_TABLES 128u
#define TV_MAX_BASELINES 2048u

/* A class number with its compiled class. */
typedef struct tv_held_class {
	uint32_t id;
	const kpnp_class *cls;
} tv_held_class;

/* The row of one entity (entity 0 is the player) with its class: a baseline, or a row of the base. */
typedef struct tv_held_row {
	uint32_t entity;
	kpnp_class_id id;
	const kpnp_class *cls;
	kpnp_wval *row;
} tv_held_row;

struct tv_rec {
	kpnp_rec_ctx ctx;
	kpnp_table_env env;
	tv_held_class classes[TV_MAX_CLASSES];
	size_t nclasses;
	kpnp_tabledef tables[TV_MAX_TABLES];
	size_t ntables;
	tv_held_row baselines[TV_MAX_BASELINES]; /* one for each entity number (8.5) */
	size_t nbaselines;
	kpnp_arena start_arena; /* the rows of the base, emptied by every `start` */
	tv_held_row *slots;
	size_t nslots;
	bool one_active; /* a record read or written on its own: the base is the one row of its start block */
	bool one_held;
	tv_held_row one;
	kpnp_wval wire[KPNP_CLASS_MAX_FIELDS]; /* what the wire carried for the fields of the record just read */
};
typedef struct tv_rec tv_rec_s;

/* The record half's state, made when first needed; NULL when the arena is full. */
tv_rec_s *tv_rec_need(tv_ctx *c);

/* The class declared with this number, or NULL. */
const kpnp_class *tv_rec_class(const tv_rec_s *rec, uint64_t id);
/* The class of the input commands (kind 4), or NULL. */
const kpnp_class *tv_rec_input_class(const tv_rec_s *rec);
/* Some declared class of this kind, or NULL. */
const kpnp_class *tv_rec_class_of_kind(const tv_rec_s *rec, uint64_t kind);

/* ---- fields and values ---- */

size_t tv_class_fields(const kpnp_class *cls);
bool tv_field(const kpnp_class *cls, size_t i, kpnp_fielddef *fd);
/* The class number of a compiled class (0 for none). */
uint32_t tv_class_number(const kpnp_class *cls);
/* The name of a field as a C string. */
void tv_field_name(const kpnp_fielddef *fd, char out[KPNP_NAME_MAX + 1u]);
/* "<prefix>/<field>" with the value in the form the field has: signed for form 0 encodings 1 to 3, an f32 for form 1,
   bytes for form 2, unsigned otherwise. */
void tv_put_val(tv_out *o, const char *prefix, const kpnp_fielddef *fd, const kpnp_wval *w);
/* The value a literal gives a field; false when the literal is of another form than the field's. The bytes of a
   form 2 value are the literal's. */
bool tv_val_of(const tv_lit *l, const kpnp_fielddef *fd, kpnp_wval *w);
/* Overwrites the entries of row with the values the request gives at "<prefix>/<field>". TV_ERROR (with *outcome set)
   when a literal does not fit its field or a path names no field of the class. */
int tv_row_apply(const tv_req *r, const char *prefix, const kpnp_class *cls, kpnp_wval *row, const char **outcome);
/* Whether the request has a parameter that begins with this prefix and a slash. */
bool tv_has_prefix(const tv_req *r, const char *prefix);

/* A copy of row (its field_count entries, bytes copied) in a. */
kpnp_wval *tv_row_dup(kpnp_arena *a, const kpnp_class *cls, const kpnp_wval *row);

/* ---- records inside a body (testee_record.c) ---- */

/* Makes the record k (before it is read) report what the wire carried for each field, which tv_rec_describe then
   gives as "sent": the vectors say sent is what the wire carried, not what a writer would send for the row. */
static inline void tv_rec_wire(tv_rec_s *rec, kpnp_record *k)
{
	k->wire = rec->wire;
	k->wire_len = TV_COUNT(rec->wire);
}

/* The paths of a record that was read, by `put` rules of the table of values (step, head, entity, ref or cmd, class,
   start, row/ and sent/), with the output's prefix. previous is the row a command starts from. */
int tv_rec_describe(tv_rec_s *rec, tv_out *o, const kpnp_record *k, const kpnp_wval *row, const kpnp_wval *previous,
                    const char **outcome);
/* Writes the record that the request's paths (head, ref or cmd, step, class, row/<field>) describe, of this shape, in
   the body writer: an entity record's step is from the writer's last entity; a command starts from `previous` (NULL:
   zero). row receives the values written. */
int tv_rec_body_write(const tv_req *r, uint32_t shape, kpnp_body_writer *w, const kpnp_wval *previous, kpnp_wval *row,
                      const char **outcome);

/* ---- the declarations a setup reads ---- */

/* What one declaration body gave: a class, a table, or a baseline with its row. */
typedef struct tv_decl {
	const kpnp_class *cls;
	kpnp_tabledef table;
	kpnp_record baseline;
	kpnp_wval row[KPNP_CLASS_MAX_FIELDS];
} tv_decl;

/* The rule across messages that a declaration breaks against what the context holds (a class number or name declared
   twice, a second class of kind 4, a table number declared twice, a second baseline of an entity): its text, or NULL.
   These are the schema's rules, used when a setup is applied; the declaration codecs do not judge them. The limits of
   the testee's own tables are not protocol rules and are kept apart. */
const char *tv_rec_clash_class(const tv_rec_s *rec, const kpnp_classdef *d);
const char *tv_rec_clash_table(const tv_rec_s *rec, const kpnp_tabledef *t);
const char *tv_rec_clash_baseline(const tv_rec_s *rec, const kpnp_record *k);

#endif /* KPNP_TESTEE_REC_H */
