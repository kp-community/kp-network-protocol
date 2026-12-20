/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The fuzz target of the records (kpnp/codec/record.h; RFC 8.2, 8.5, 9.1, 9.5, 10) over the classes of Appendix A.2.
   The input is:

     b0  the shape, by b0 modulo 9: 0 an entity record, 1 a player record, 2 a player record when the base holds none,
         3 an event, 4 a client event, 5 the first command, 6 a command after one, 7 a baseline, 8 an entity record
         when the base holds none
     b1  the number of the entity before (low nibble) and, in bit 7, a client limit of 8 entities (else 2048)
     b2...  the bytes of the record

   The base holds the player record, entities 5 and 9 of class 1 and entity 7 of class 6; the baseline of entity 5 is
   A.2's; a command after one follows A.2's first command. Besides A.2's classes there is class 7, "MYMOD_evented", an
   entity class with the fields "event" (a difference) and "frame": the base holds entity 3 of it and entity 3 has a
   baseline of it, both with event 5 and frame 5. One record is read, and the result is one of SHORT,
   MALFORMED and RANGE when it is not KPNP_OK, with nothing used. A record that is read:
     - uses at least one byte and no more than the input holds;
     - is cut short by every proper prefix of the bytes it used;
     - written again from (start, row, head) is accepted, and gives the bytes it used for an event or a client event
       (whose fields have one form of bytes each); for the other shapes, where a value can be turned to its one form
       (an angle that is more than a half turn, a number that is not finite in a registered real), the bytes written
       read as the same record and the same row, and writing that gives the same bytes again;
     - of class 7, has "event" equal to what the wire carried for it, or 0 when it carried nothing, whatever its start
       holds (16: the start value of "event" is zero in every record).
   The same entry point is linked into the libFuzzer binary fuzz_record (clang-fuzz) and into the smoke test every
   preset runs (fuzz_smoke_main.c). */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define FUZZ_TARGET "fuzz_record"
#include "base/kpnp_bytes.h"
#include "base/kpnp_count.h"
#include "base/kpnp_names.h"
#include "codec/kpnp_layout.h"
#include "codec/kpnp_record.h"
#include "fuzz_check.h"
#include "fuzz_record_input.h"
#include "kpnp/codec/record.h"
#include "kpnp_test_a2.h"
#include "kpnp_test_row.h"
#include "kpnp_test_arena.h"

#define OUT_BYTES 1024u
#define EV_CLASS 7u    /* MYMOD_evented: field 0 "event" (form 0, encoding 2), field 1 "frame" (form 0, encoding 0) */
#define EV_ENTITY 3u   /* the entity the base and its baseline hold of class 7 */
#define EV_HELD 5u     /* its "event" and "frame" in both */

static kpnp_a2 g_a2;
static kpnp_arena g_arena;
static uint8_t g_block[KPNP_A2_ARENA_BYTES];
static bool g_ready;
static rec_env g_env;
static kpnp_arena g_ev_arena;
static uint8_t g_ev_block[4096];
static const kpnp_class *g_ev_class;
static kpnp_wval g_ev_row[2];

/* A.2's classes, and class 7. */
static const kpnp_class *fz_class_of(void *user, kpnp_class_id id)
{
	return id.v == EV_CLASS ? g_ev_class : kpnp_a2_class_of(user, id);
}

/* A.2's base and baseline, and the baseline of entity 3 of class 7. */
static kpnp_result fz_start_of(void *user, uint32_t start, kpnp_entity e, kpnp_class_id want, kpnp_class_id *cls,
                               const kpnp_wval **row)
{
	if (start == KPNP_START_BASELINE && e.v == EV_ENTITY && want.v == EV_CLASS) {
		*cls = want;
		*row = g_ev_row;
		return KPNP_OK;
	}
	return kpnp_a2_start_of(user, start, e, want, cls, row);
}

/* Class 7, compiled into its own arena. */
static void compile_ev_class(void)
{
	static const char *const names[] = {"event", "frame"};
	static const uint64_t encs[] = {2u, 0u};
	kpnp_arena_config cfg = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_ev_block, sizeof g_ev_block), NULL);
	kpnp_fielddef f[COUNT_OF(names)];
	kpnp_classdef d;
	size_t i;

	memset(f, 0, sizeof f);
	for (i = 0u; i < COUNT_OF(names); i++) {
		f[i].size = (uint32_t)sizeof f[i];
		f[i].enc = encs[i];
		CHECK(kpnp_name_from_cstr(names[i], &f[i].name) == KPNP_OK);
		g_ev_row[i] = kpnp_test_num(EV_HELD);
	}
	memset(&d, 0, sizeof d);
	d.size = (uint32_t)sizeof d;
	d.id = kpnp_class_id_of(EV_CLASS);
	d.kind = KPNP_KIND_ENTITY;
	d.fields = f;
	d.field_count = COUNT_OF(f);
	CHECK(kpnp_name_from_cstr("MYMOD_evented", &d.name) == KPNP_OK);
	kpnp_test_arena_start(&g_ev_arena);
	CHECK(kpnp_arena_init(&g_ev_arena, &cfg) == KPNP_OK);
	CHECK(kpnp_class_compile(&d, &g_a2.env, &g_ev_arena, &g_ev_class) == KPNP_OK);
}

static void ready(void)
{
	kpnp_arena_config cfg = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_block, sizeof g_block), NULL);

	if (g_ready) {
		return;
	}
	kpnp_a2_init(&g_a2);
	kpnp_test_arena_start(&g_arena);
	CHECK(kpnp_arena_init(&g_arena, &cfg) == KPNP_OK);
	CHECK(kpnp_a2_compile(&g_a2, &g_arena) == KPNP_OK);
	rec_env_init(&g_env, &g_a2);
	compile_ev_class();
	g_env.ctx.class_of = fz_class_of;
	g_env.ctx.start_of = fz_start_of;
	g_ready = true;
}

/* The row a record that was read starts from: what the reader was given for it. */
static const kpnp_wval *start_row(const kpnp_record *rec)
{
	const kpnp_wval *row;

	CHECK(kpnp_rec_start_row(&g_env.ctx, rec, g_env.command, &row) == KPNP_OK);
	return row;
}

/* The bytes cut to k are short, and nothing is used. */
static void check_short_at(const shape_pick *p, uint32_t prev, const uint8_t *b, size_t k)
{
	kpnp_record rec;
	kpnp_wval row[KPNP_CLASS_MAX_FIELDS];
	size_t u = 5u;

	CHECK(rec_read(&g_env, p, prev, kpnp_span_of(b, k), &rec, row, &u) == KPNP_E_SHORT && u == 0u);
}

/* Every proper prefix of the bytes a record used is short (all of a short record, a spread and the last of a long). */
static void check_prefixes(const shape_pick *p, uint32_t prev, const uint8_t *b, size_t used)
{
	size_t step = used > 64u ? used / 32u : 1u;
	size_t k;

	for (k = 0u; k < used; k += step) {
		check_short_at(p, prev, b, k);
	}
	check_short_at(p, prev, b, used - 1u);
}

/* The record written again from (start, row, head): the same bytes for an event and a client event; for the others a
   fixed point, which reads as the same record and the same row. */
static void check_rewrite(const shape_pick *p, uint32_t prev, const uint8_t *b, size_t used, const kpnp_record *rec,
                          const kpnp_wval *row)
{
	const kpnp_class *cls = rec->class_id.v != 0u ? fz_class_of(&g_a2, rec->class_id) : g_a2.cls[1];
	uint8_t out[OUT_BYTES];
	uint8_t again[OUT_BYTES];
	kpnp_record rec2;
	kpnp_wval row2[KPNP_CLASS_MAX_FIELDS];
	size_t len;
	size_t len2;
	size_t u;

	CHECK(cls != NULL);
	CHECK(kpnp_record_write(rec, cls, start_row(rec), row, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK);
	if (rec->shape == KPNP_SHAPE_EVENT || rec->shape == KPNP_SHAPE_CEVENT) {
		CHECK(len == used && memcmp(out, b, used) == 0);
		return;
	}
	CHECK(rec_read(&g_env, p, prev, kpnp_span_of(out, len), &rec2, row2, &u) == KPNP_OK && u == len);
	CHECK(rec_same(rec, &rec2));
	CHECK(rec->class_id.v == 0u || kpnp_test_rows_equal(cls, row, row2));
	CHECK(kpnp_record_write(&rec2, cls, start_row(&rec2), row2, kpnp_mspan_of(again, sizeof again), &len2) == KPNP_OK);
	CHECK(len2 == len && memcmp(out, again, len) == 0);
}

/* 16, the oracle of "event": read again with the wire's values, a record of class 7 has as "event" what the wire
   carried (a difference added to the start value 0) when head bit 2 is set, and 0 when it is not. */
static void check_event(const shape_pick *p, uint32_t prev, const uint8_t *b, size_t used, const kpnp_record *rec,
                        const kpnp_wval *row)
{
	kpnp_wval wire[KPNP_CLASS_MAX_FIELDS];
	kpnp_wval row2[KPNP_CLASS_MAX_FIELDS];
	kpnp_record rec2;
	size_t u;

	if (rec->class_id.v != EV_CLASS || rec->shape != KPNP_SHAPE_ENTITY) {
		return;
	}
	memset(&rec2, 0, sizeof rec2);
	rec2.size = (uint32_t)sizeof rec2;
	rec2.shape = p->shape;
	rec2.entity = kpnp_entity_of(prev);
	rec2.wire = wire;
	rec2.wire_len = COUNT_OF(wire);
	CHECK(kpnp_record_read(kpnp_span_of(b, used), &g_env.ctx, &rec2, row2, &u) == KPNP_OK && u == used);
	CHECK(row[0].v == (kpnp_bits_test(&rec->head, 2u) ? wire[0].v : 0u));
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	shape_pick p;
	kpnp_record rec;
	kpnp_wval row[KPNP_CLASS_MAX_FIELDS];
	kpnp_result res;
	size_t used;
	uint32_t prev;

	if (size < REC_MIN_INPUT || size > REC_MAX_INPUT) {
		return 0;
	}
	ready();
	p = pick_shape(data[0]);
	rec_hold_base(&g_a2, p.base_held);
	if (p.base_held) {
		kpnp_a2_hold(&g_a2, EV_ENTITY, EV_CLASS, COUNT_OF(g_ev_row), (const uint64_t[]){EV_HELD, EV_HELD});
	}
	g_env.ctx.max_entities = (data[1] & 0x80u) != 0u ? REC_SMALL_LIMIT : REC_LARGE_LIMIT;
	prev = data[1] & 15u;
	res = rec_read(&g_env, &p, prev, kpnp_span_of(data + 2, size - 2u), &rec, row, &used);
	CHECK(res == KPNP_OK || res == KPNP_E_SHORT || res == KPNP_E_MALFORMED || res == KPNP_E_RANGE);
	if (res != KPNP_OK) {
		CHECK(used == 0u);
		return 0;
	}
	CHECK(used >= 1u && used <= size - 2u);
	CHECK(rec.shape != KPNP_SHAPE_ENTITY || (rec.entity.v == prev + rec.step && rec.entity.v < g_env.ctx.max_entities));
	CHECK(rec.shape != KPNP_SHAPE_BASELINE || (rec.entity.v >= 1u && rec.entity.v < g_env.ctx.max_entities));
	check_prefixes(&p, prev, data + 2, used);
	check_rewrite(&p, prev, data + 2, used, &rec, row);
	check_event(&p, prev, data + 2, used, &rec, row);
	return 0;
}
