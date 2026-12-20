/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The input of the two fuzz targets that read one record (fuzz_record.c and fuzz_bind_rec.c):

     b0  the shape, by b0 modulo 9: 0 an entity record, 1 a player record, 2 a player record when the base holds none,
         3 an event, 4 a client event, 5 the first command, 6 a command after one, 7 a baseline, 8 an entity record
         when the base holds none
     b1  the number of the entity before (low nibble) and, in bit 7, a client limit of 8 entities (else 2048)
     b2...  the bytes of the record

   and the base and the context they read it with. */

#ifndef KPNP_FUZZ_RECORD_INPUT_H
#define KPNP_FUZZ_RECORD_INPUT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "base/kpnp_count.h"
#include "codec/kpnp_record.h"
#include "kpnp_test_a2.h"
#include "kpnp_test_row.h"
#include "kpnp/codec/record.h"

#define REC_MIN_INPUT 3u
#define REC_MAX_INPUT 600u
#define REC_SHAPES 9u
#define REC_SMALL_LIMIT 8u
#define REC_LARGE_LIMIT 2048u

typedef struct shape_pick {
	uint32_t shape;
	uint32_t start; /* a command's, in */
	bool base_held;
} shape_pick;

static inline shape_pick pick_shape(uint8_t b)
{
	static const shape_pick picks[REC_SHAPES] = {
		{KPNP_SHAPE_ENTITY, 0u, true},          {KPNP_SHAPE_PLAYER, 0u, true},
		{KPNP_SHAPE_PLAYER, 0u, false},         {KPNP_SHAPE_EVENT, 0u, true},
		{KPNP_SHAPE_CEVENT, 0u, true},          {KPNP_SHAPE_COMMAND, KPNP_START_ZERO, true},
		{KPNP_SHAPE_COMMAND, KPNP_START_PREVIOUS, true}, {KPNP_SHAPE_BASELINE, 0u, true},
		{KPNP_SHAPE_ENTITY, 0u, false}};

	return picks[b % REC_SHAPES];
}

/* What a read needs besides the bytes: the context, and the command before (a command after one starts from it). */
typedef struct rec_env {
	kpnp_rec_ctx ctx;
	kpnp_wval command[KPNP_A2_MAX_FIELDS];
} rec_env;

/* The base holds the player record, entities 5 and 9 of class 1 and entity 7 of class 6 (A.2's snapshot 1 with the
   lone record's entity), or nothing. */
static inline void rec_hold_base(kpnp_a2 *a2, bool held)
{
	kpnp_a2_hold_nothing(a2);
	if (held) {
		kpnp_a2_hold_snapshot1(a2);
		kpnp_a2_hold(a2, 7u, 6u, 0u, NULL);
	}
}

/* The context over a compiled a2, and A.2's first command as the command before. */
static inline void rec_env_init(rec_env *env, kpnp_a2 *a2)
{
	static const uint64_t cmd[] = {50u, 1u, 0u, 100u};
	size_t i;

	memset(env, 0, sizeof *env);
	for (i = 0u; i < COUNT_OF(cmd); i++) {
		env->command[i] = kpnp_test_num(cmd[i]);
	}
	env->ctx.size = (uint32_t)sizeof env->ctx;
	env->ctx.user = a2;
	env->ctx.class_of = kpnp_a2_class_of;
	env->ctx.start_of = kpnp_a2_start_of;
	env->ctx.input_class = a2->cls[4];
}

/* One read of the bytes of a record: its result, and the record and the row. */
static inline kpnp_result rec_read(const rec_env *env, const shape_pick *p, uint32_t prev, kpnp_span in,
                                   kpnp_record *rec, kpnp_wval *row, size_t *used)
{
	memset(rec, 0, sizeof *rec);
	rec->size = (uint32_t)sizeof *rec;
	rec->shape = p->shape;
	rec->start = p->start;
	rec->entity = kpnp_entity_of(p->shape == KPNP_SHAPE_ENTITY ? prev : 0u);
	memset(row, 0, KPNP_CLASS_MAX_FIELDS * sizeof *row);
	if (p->start == KPNP_START_PREVIOUS) {
		memcpy(row, env->command, sizeof env->command);
	}
	return kpnp_record_read(in, &env->ctx, rec, row, used);
}

static inline bool rec_same(const kpnp_record *a, const kpnp_record *b)
{
	return a->shape == b->shape && a->step == b->step && a->ref == b->ref && a->entity.v == b->entity.v &&
	       a->class_id.v == b->class_id.v && a->start == b->start &&
	       memcmp(&a->head, &b->head, sizeof a->head) == 0;
}

#endif /* KPNP_FUZZ_RECORD_INPUT_H */
