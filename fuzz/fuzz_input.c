/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The fuzz target of movement commands (sm/kpnp_input.h). The input is an INPUT body after its serial, read with
   A.2's "kp.usercmd" (msec and buttons of encoding 0, angles.y of encoding 3 with 16 bits, forwardmove of encoding
   1). A model of Section 10 written here from the RFC alone (varints and bit strings of 6.1, the encodings of 7.3)
   decides whether the body is valid and what its commands hold; then:

     - kpnp_input_check accepts the body when the model does, and only then;
     - the cursor gives the model's commands, numbered newest - count + 1 to newest, and then KPNP_EMPTY;
     - each command given alone (kpnp_input_alone) reads back from zero as the same values, by the library's
       reader and by the model;
     - the client's writer, its ring holding the commands before the last, writes a body the model reads as the
       newest of them (at most KPNP_INPUT_REPEAT) with the same "snap" and "newest".

   The same entry point is linked into the libFuzzer binary fuzz_input (clang-fuzz) and into the smoke test every
   preset runs (fuzz_smoke_main.c). A broken rule aborts, which the fuzzer reports as a crash. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define FUZZ_TARGET "fuzz_input"
#include "fuzz_check.h"
#include "kpnp/arena.h"
#include "kpnp_test_a2.h"
#include "kpnp_test_arena.h"
#include "sm/kpnp_input.h"

#define MAX_INPUT 4096u
#define FIELDS 4u
#define ANGLE_M UINT64_C(65536)

/* ---- the model ---- */

typedef struct model_reader {
	const uint8_t *p;
	size_t n;
	size_t at;
} model_reader;

/* 6.1: a varint; false when malformed or cut short. */
static bool model_varint(model_reader *r, uint64_t *v)
{
	uint64_t x = 0u;
	size_t i;

	for (i = 0u; i < 10u; i++) {
		uint8_t b;

		if (r->at >= r->n) {
			return false;
		}
		b = r->p[r->at++];
		if (i == 9u && b > 1u) {
			return false;
		}
		x |= (uint64_t)(b & 0x7Fu) << (7u * i);
		if ((b & 0x80u) == 0u) {
			if (i > 0u && b == 0u) {
				return false;
			}
			*v = x;
			return true;
		}
	}
	return false;
}

/* 6.1: a bit string of which only bits 0 to 63 can be set here; *beyond when a later bit is. */
static bool model_bits(model_reader *r, uint64_t *bits, bool *beyond)
{
	size_t i;

	*bits = 0u;
	*beyond = false;
	for (i = 0u; i < 37u; i++) {
		uint8_t b;

		if (r->at >= r->n) {
			return false;
		}
		b = r->p[r->at++];
		if (i < 9u) {
			*bits |= (uint64_t)(b & 0x7Fu) << (7u * i);
		} else if ((b & 0x7Fu) != 0u) {
			*beyond = true;
		}
		if ((b & 0x80u) == 0u) {
			return i == 0u || b != 0u;
		}
	}
	return false;
}

/* 7.3: one field of kp.usercmd from its start. */
static uint64_t model_value(size_t f, uint64_t start, uint64_t sent)
{
	uint64_t z = (sent >> 1) ^ (0u - (sent & 1u)); /* zigzag back to two's complement */

	switch (f) {
	case 2u:
		return (start + z) % ANGLE_M;
	case 3u:
		return z;
	default:
		return sent;
	}
}

typedef struct model_input {
	uint64_t snap;
	uint64_t newest;
	uint64_t count;
	uint64_t rows[KPNP_INPUT_COUNT_MAX][FIELDS];
} model_input;

/* 10: a command from the one before (prev, NULL for zero). */
static bool model_command(model_reader *r, const uint64_t *prev, uint64_t *row)
{
	uint64_t bits;
	bool beyond;
	size_t f;

	if (!model_bits(r, &bits, &beyond) || beyond || (bits & 3u) != 0u || (bits >> (2u + FIELDS)) != 0u) {
		return false;
	}
	for (f = 0u; f < FIELDS; f++) {
		uint64_t start = prev != NULL ? prev[f] : 0u;
		uint64_t sent = 0u;

		row[f] = start;
		if (((bits >> (2u + f)) & 1u) != 0u) {
			if (!model_varint(r, &sent)) {
				return false;
			}
			row[f] = model_value(f, start, sent);
		}
	}
	return true;
}

/* 10: the body after the serial; false when it breaks a rule. */
static bool model_read(kpnp_span body, model_input *m)
{
	model_reader r = {body.p, body.n, 0u};
	uint64_t i;

	if (!model_varint(&r, &m->snap) || !model_varint(&r, &m->newest) || !model_varint(&r, &m->count)) {
		return false;
	}
	if (m->count > KPNP_INPUT_COUNT_MAX || m->count > m->newest) {
		return false;
	}
	for (i = 0u; i < m->count; i++) {
		if (!model_command(&r, i == 0u ? NULL : m->rows[i - 1u], m->rows[i])) {
			return false;
		}
	}
	return r.at == r.n;
}

/* ---- the library ---- */

static uint8_t g_mem[KPNP_A2_ARENA_BYTES];
static kpnp_arena g_arena;
static kpnp_a2 g_a2;
static kpnp_rec_ctx g_ctx;
static bool g_ready;

static void ready(void)
{
	kpnp_arena_config cfg = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_mem, sizeof g_mem), NULL);

	if (g_ready) {
		return;
	}
	kpnp_test_arena_start(&g_arena);
	CHECK(kpnp_arena_init(&g_arena, &cfg) == KPNP_OK);
	kpnp_a2_init(&g_a2);
	CHECK(kpnp_a2_compile(&g_a2, &g_arena) == KPNP_OK);
	memset(&g_ctx, 0, sizeof g_ctx);
	g_ctx.size = (uint32_t)sizeof g_ctx;
	g_ctx.max_entities = 1024u;
	g_ctx.user = &g_a2;
	g_ctx.class_of = kpnp_a2_class_of;
	g_ctx.start_of = kpnp_a2_start_of;
	g_ctx.input_class = g_a2.cls[4];
	g_ready = true;
}

static bool same_row(const kpnp_wval *row, const uint64_t *want)
{
	size_t f;

	for (f = 0u; f < FIELDS; f++) {
		if (row[f].v != want[f]) {
			return false;
		}
	}
	return true;
}

/* The command alone, read back from zero. */
static void check_alone(const kpnp_wval *row, const uint64_t *want)
{
	uint8_t out[64];
	kpnp_wval back[FIELDS];
	kpnp_record rec;
	model_reader m;
	uint64_t row_m[FIELDS];
	size_t len = 0u;
	size_t used = 0u;

	CHECK(kpnp_input_alone(g_a2.cls[4], row, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK);
	memset(&rec, 0, sizeof rec);
	rec.size = (uint32_t)sizeof rec;
	rec.shape = KPNP_SHAPE_COMMAND;
	rec.start = KPNP_START_ZERO;
	CHECK(kpnp_record_read(kpnp_span_of(out, len), &g_ctx, &rec, back, &used) == KPNP_OK && used == len);
	CHECK(same_row(back, want));
	/* and by the model, as the first command of a body */
	m.p = out;
	m.n = len;
	m.at = 0u;
	CHECK(model_command(&m, NULL, row_m) && m.at == len && memcmp(row_m, want, sizeof row_m) == 0);
}

/* The cursor gives the model's commands, and each alone reads back. */
static void check_cursor(kpnp_span body, const model_input *m)
{
	kpnp_input_cursor c;
	kpnp_wval row[FIELDS];
	kpnp_cmd_num num;
	uint64_t i;

	CHECK(kpnp_input_cursor_begin(&c, body) == KPNP_OK);
	CHECK(c.snap.v == m->snap && c.newest.v == m->newest && c.count == m->count);
	memset(row, 0, sizeof row);
	for (i = 0u; i < m->count; i++) {
		CHECK(kpnp_input_cursor_next(&c, &g_ctx, row, &num) == KPNP_OK);
		CHECK(num.v == m->newest - m->count + 1u + i && same_row(row, m->rows[i]));
		check_alone(row, m->rows[i]);
	}
	CHECK(kpnp_input_cursor_next(&c, &g_ctx, row, &num) == KPNP_EMPTY);
}

static void row_of(const uint64_t *v, kpnp_wval *row)
{
	size_t f;

	memset(row, 0, FIELDS * sizeof *row);
	for (f = 0u; f < FIELDS; f++) {
		row[f].v = v[f];
	}
}

/* The writer, its ring holding the commands before the last, gives a body the model reads as their newest. */
static void check_writer(const model_input *m)
{
	static kpnp_wval mem[256];
	kpnp_input_ring ring;
	kpnp_wval row[FIELDS];
	model_input back;
	uint8_t out[512];
	uint64_t kept;
	uint64_t i;
	size_t len = 0u;

	CHECK(kpnp_input_ring_need(g_a2.cls[4]) <= sizeof mem);
	memset(&ring, 0, sizeof ring);
	ring.last = kpnp_cmd_num_of(m->newest - m->count);
	kpnp_input_ring_level(&ring, g_a2.cls[4], mem);
	for (i = 0u; i + 1u < m->count; i++) {
		row_of(m->rows[i], row);
		CHECK(kpnp_input_ring_put(&ring, row) == KPNP_OK);
	}
	row_of(m->rows[m->count - 1u], row);
	CHECK(kpnp_input_write(&ring, kpnp_level_serial_of(1u), kpnp_snap_num_of(m->snap), row,
		kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK);
	CHECK(len > 1u && out[0] == 0x01u);
	CHECK(model_read(kpnp_span_of(out + 1u, len - 1u), &back));
	kept = m->count < KPNP_INPUT_REPEAT ? m->count : KPNP_INPUT_REPEAT;
	CHECK(back.snap == m->snap && back.newest == m->newest && back.count == kept);
	for (i = 0u; i < kept; i++) {
		CHECK(memcmp(back.rows[i], m->rows[m->count - kept + i], sizeof back.rows[i]) == 0);
	}
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	static model_input m;
	kpnp_input_cursor c;
	kpnp_wval row[FIELDS];
	kpnp_span body;
	bool valid;

	if (size > MAX_INPUT) {
		return 0;
	}
	ready();
	body = kpnp_span_of(size != 0u ? data : NULL, size);
	memset(&m, 0, sizeof m);
	valid = model_read(body, &m);
	CHECK((kpnp_input_check(&c, body, &g_ctx, row) == KPNP_OK) == valid);
	if (!valid) {
		return 0;
	}
	check_cursor(body, &m);
	if (m.count > 0u) {
		check_writer(&m);
	}
	return 0;
}
