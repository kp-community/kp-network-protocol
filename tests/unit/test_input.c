/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.input: movement commands at level 2 (sm/kpnp_input.h), white-box, over the classes of Appendix A.2: the
   server's cursor against the INPUT body of A.2 and against bodies that break 10's rules; a command given alone
   from zero; the client's numbers, ring and writer against A.2's bytes. Every INPUT body the writer makes here is
   also written to KPNP_INPUT_DUMP_DIR for the second codec. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "acutest.h"
#include "kpnp/arena.h"
#include "kpnp_test_a2.h"
#include "kpnp_test_arena.h"
#include "kpnp_test_body.h"
#include "sm/kpnp_input.h"

#define FIELDS 4u      /* kp.usercmd of A.2: msec, buttons, angles.y, forwardmove */
#define MAX_ENTITIES 1024u

static uint8_t g_mem[KPNP_A2_ARENA_BYTES];
static kpnp_arena g_arena;
static kpnp_a2 g_a2;
static kpnp_rec_ctx g_ctx;
static uint64_t g_dumped;

/* A.2: an INPUT body, level 1, snap 3, newest 12, commands 10 to 12; and one that only acknowledges snapshot 3. */
static const uint8_t a2_input[] = {0x01, 0x03, 0x0C, 0x03, 0x2C, 0x32, 0x01, 0xC8, 0x01, 0x10, 0x80, 0x01, 0x18,
	0x00, 0x80, 0x01};
static const uint8_t a2_ack[] = {0x01, 0x03, 0x0C, 0x00};
/* Its commands' values, field by field. */
static const uint64_t a2_rows[3][FIELDS] = {{50u, 1u, 0u, 100u}, {50u, 1u, 64u, 100u}, {50u, 0u, 128u, 100u}};

static void setup(void)
{
	kpnp_arena_config cfg = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_mem, sizeof g_mem), NULL);

	kpnp_test_arena_start(&g_arena);
	TEST_ASSERT(kpnp_arena_init(&g_arena, &cfg) == KPNP_OK);
	kpnp_a2_init(&g_a2);
	TEST_ASSERT(kpnp_a2_compile(&g_a2, &g_arena) == KPNP_OK);
	memset(&g_ctx, 0, sizeof g_ctx);
	g_ctx.size = (uint32_t)sizeof g_ctx;
	g_ctx.max_entities = MAX_ENTITIES;
	g_ctx.user = &g_a2;
	g_ctx.class_of = kpnp_a2_class_of;
	g_ctx.start_of = kpnp_a2_start_of;
	g_ctx.input_class = g_a2.cls[4];
}

static const kpnp_class *usercmd(void)
{
	return g_a2.cls[4];
}

/* The body after its serial (one byte in every body here). */
static kpnp_span after_serial(const uint8_t *b, size_t n)
{
	return kpnp_span_of(b + 1u, n - 1u);
}

static void row_of(const uint64_t *v, kpnp_wval *row)
{
	size_t i;

	memset(row, 0, FIELDS * sizeof *row);
	for (i = 0u; i < FIELDS; i++) {
		row[i].v = v[i];
	}
}

static bool row_is(const kpnp_wval *row, const uint64_t *v)
{
	size_t i;

	for (i = 0u; i < FIELDS; i++) {
		if (row[i].v != v[i]) {
			return false;
		}
	}
	return true;
}

/* The body written to the dump folder for the second codec's tests. */
static void dump(kpnp_span b)
{
	char path[1024];
	FILE *f;
	int len = snprintf(path, sizeof path, "%s/input-%llu.bin", KPNP_INPUT_DUMP_DIR, (unsigned long long)g_dumped++);

	TEST_ASSERT(len > 0 && (size_t)len < sizeof path);
	f = fopen(path, "wb");
	TEST_CHECK(f != NULL);
	if (f == NULL) {
		return;
	}
	TEST_CHECK(fwrite(b.p, 1u, b.n, f) == b.n);
	TEST_CHECK(fclose(f) == 0);
}

/* 10, A.2: the cursor reads the head and then each command from the one before, numbered newest - count + 1 on. */
static void cursor_reads_the_a2_input(void)
{
	kpnp_input_cursor c;
	kpnp_wval row[FIELDS];
	kpnp_cmd_num num = kpnp_cmd_num_of(0u);
	size_t i;

	setup();
	TEST_ASSERT(kpnp_input_cursor_begin(&c, after_serial(a2_input, sizeof a2_input)) == KPNP_OK);
	TEST_CHECK(c.snap.v == 3u && c.newest.v == 12u && c.count == 3u && c.next.v == 10u);
	memset(row, 0, sizeof row);
	for (i = 0u; i < 3u; i++) {
		TEST_CHECK(kpnp_input_cursor_next(&c, &g_ctx, row, &num) == KPNP_OK);
		TEST_CHECK(num.v == 10u + i && row_is(row, a2_rows[i]));
		TEST_MSG("command %u", (unsigned)i);
	}
	TEST_CHECK(kpnp_input_cursor_next(&c, &g_ctx, row, &num) == KPNP_EMPTY);
	TEST_CHECK(kpnp_input_check(&c, after_serial(a2_input, sizeof a2_input), &g_ctx, row) == KPNP_OK);
	TEST_CHECK(kpnp_input_check(&c, after_serial(a2_ack, sizeof a2_ack), &g_ctx, row) == KPNP_OK);
	TEST_CHECK(c.count == 0u && c.newest.v == 12u && c.snap.v == 3u);
}

/* One body after its serial and what kpnp_input_check gives for it. */
typedef struct bad_case {
	const char *what;
	uint8_t b[24];
	size_t n;
	kpnp_result want;
} bad_case;

/* 10, REQ-INPUT-009 to -012: the bodies an INPUT must not be. */
static const bad_case bad_cases[] = {
	{"empty", {0}, 0u, KPNP_E_SHORT},
	{"ends in the head", {0x03, 0x0C}, 2u, KPNP_E_SHORT},
	{"count 33", {0x00, 0x40, 0x21}, 3u, KPNP_E_RANGE},
	{"count above newest", {0x00, 0x01, 0x02, 0x00, 0x00}, 5u, KPNP_E_RANGE},
	{"a byte after count 0", {0x03, 0x0C, 0x00, 0x00}, 4u, KPNP_E_TRAILING},
	{"a byte after the last command", {0x03, 0x01, 0x01, 0x00, 0x00}, 5u, KPNP_E_TRAILING},
	{"one command short", {0x03, 0x02, 0x02, 0x00}, 4u, KPNP_E_SHORT},
	{"head bit 0", {0x03, 0x01, 0x01, 0x01}, 4u, KPNP_E_RANGE},
	{"head bit 1", {0x03, 0x01, 0x01, 0x02}, 4u, KPNP_E_RANGE},
	{"a head bit beyond the fields", {0x03, 0x01, 0x01, 0x40}, 4u, KPNP_E_RANGE},
};

static void check_refuses_bad_bodies(void)
{
	kpnp_input_cursor c;
	kpnp_wval row[FIELDS];
	size_t i;

	setup();
	for (i = 0u; i < sizeof bad_cases / sizeof bad_cases[0]; i++) {
		const bad_case *k = &bad_cases[i];
		kpnp_result r = kpnp_input_check(&c, kpnp_span_of(k->b, k->n), &g_ctx, row);

		TEST_CHECK_(r == k->want, "%s: %d", k->what, (int)r);
	}
}

/* 10: a command given alone starts from zero: read from zero it gives the command's values, whatever it was sent
   against. */
static void alone_reads_from_zero(void)
{
	kpnp_input_cursor c;
	kpnp_wval row[FIELDS];
	kpnp_wval back[FIELDS];
	kpnp_cmd_num num;
	uint8_t out[64];
	size_t i;

	setup();
	TEST_ASSERT(kpnp_input_cursor_begin(&c, after_serial(a2_input, sizeof a2_input)) == KPNP_OK);
	memset(row, 0, sizeof row);
	for (i = 0u; i < 3u; i++) {
		kpnp_record rec;
		size_t len = 0u;
		size_t used = 0u;

		TEST_ASSERT(kpnp_input_cursor_next(&c, &g_ctx, row, &num) == KPNP_OK);
		TEST_ASSERT(kpnp_input_alone(usercmd(), row, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK);
		memset(&rec, 0, sizeof rec);
		rec.size = (uint32_t)sizeof rec;
		rec.shape = KPNP_SHAPE_COMMAND;
		rec.start = KPNP_START_ZERO;
		memset(back, 0xA5, sizeof back);
		TEST_CHECK(kpnp_record_read(kpnp_span_of(out, len), &g_ctx, &rec, back, &used) == KPNP_OK);
		TEST_CHECK(used == len && row_is(back, a2_rows[i]));
		TEST_MSG("command %u", (unsigned)i);
	}
	/* the last command from zero: msec, angles.y and forwardmove present */
	TEST_CHECK(out[0] == 0x34u);
	TEST_CHECK(kpnp_input_alone(usercmd(), row, kpnp_mspan_of(out, 2u), &i) == KPNP_E_BUFFER);
}

/* A ring of kp.usercmd over mem. */
static void ring_on(kpnp_input_ring *r, void *mem, size_t cap)
{
	TEST_ASSERT(kpnp_input_ring_need(usercmd()) <= cap);
	memset(r, 0, sizeof *r);
	kpnp_input_ring_level(r, usercmd(), mem);
}

/* The ring at command 11, with commands 10 and 11 of A.2 kept: commands 1 to 9 are zero. */
static void ring_at_11(kpnp_input_ring *r)
{
	kpnp_wval row[FIELDS];
	size_t i;

	memset(row, 0, sizeof row);
	for (i = 1u; i <= 9u; i++) {
		TEST_ASSERT(kpnp_input_ring_put(r, row) == KPNP_OK);
	}
	row_of(a2_rows[0], row);
	TEST_ASSERT(kpnp_input_ring_put(r, row) == KPNP_OK);
	row_of(a2_rows[1], row);
	TEST_ASSERT(kpnp_input_ring_put(r, row) == KPNP_OK);
	TEST_CHECK(r->last.v == 11u && r->n == KPNP_INPUT_REPEAT && kpnp_input_ring_next(r).v == 12u);
}

static kpnp_wval g_ring_mem[256]; /* aligned as a kpnp_wval */

/* 10, REQ-INPUT-002, A.2: the newest command with the two before it gives A.2's INPUT body; with no command, A.2's
   body that only acknowledges. */
static void writer_gives_the_a2_bodies(void)
{
	kpnp_input_ring r;
	kpnp_wval row[FIELDS];
	uint8_t out[256];
	size_t len = 0u;

	setup();
	ring_on(&r, g_ring_mem, sizeof g_ring_mem);
	ring_at_11(&r);
	row_of(a2_rows[2], row);
	TEST_CHECK(kpnp_input_write(&r, kpnp_level_serial_of(1u), kpnp_snap_num_of(3u), row,
		kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK);
	TEST_CHECK(len == sizeof a2_input && memcmp(out, a2_input, len) == 0);
	dump(kpnp_span_of(out, len));
	TEST_CHECK(r.last.v == 11u); /* writing changes nothing */
	TEST_CHECK(kpnp_input_write(&r, kpnp_level_serial_of(1u), kpnp_snap_num_of(3u), NULL,
		kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK);
	TEST_CHECK(len == sizeof a2_ack && memcmp(out, a2_ack, len) == 0);
	dump(kpnp_span_of(out, len));
}

/* 10: a body that out cannot hold drops its oldest repeats, and the newest command alone that does not fit is
   KPNP_E_LIMIT; the body read back gives the commands it kept. */
static void writer_drops_repeats_to_fit(void)
{
	kpnp_input_ring r;
	kpnp_input_cursor c;
	kpnp_wval row[FIELDS];
	kpnp_wval back[FIELDS];
	kpnp_cmd_num num;
	uint8_t out[256];
	size_t len = 0u;

	setup();
	ring_on(&r, g_ring_mem, sizeof g_ring_mem);
	ring_at_11(&r);
	row_of(a2_rows[2], row);
	TEST_CHECK(kpnp_input_write(&r, kpnp_level_serial_of(1u), kpnp_snap_num_of(3u), row,
		kpnp_mspan_of(out, sizeof a2_input - 1u), &len) == KPNP_OK);
	TEST_CHECK(len < sizeof a2_input);
	dump(kpnp_span_of(out, len));
	TEST_ASSERT(kpnp_input_cursor_begin(&c, after_serial(out, len)) == KPNP_OK);
	TEST_CHECK(c.count == 2u && c.newest.v == 12u && c.next.v == 11u);
	memset(back, 0, sizeof back);
	TEST_CHECK(kpnp_input_cursor_next(&c, &g_ctx, back, &num) == KPNP_OK && num.v == 11u && row_is(back, a2_rows[1]));
	TEST_CHECK(kpnp_input_cursor_next(&c, &g_ctx, back, &num) == KPNP_OK && num.v == 12u && row_is(back, a2_rows[2]));
	TEST_CHECK(kpnp_input_cursor_next(&c, &g_ctx, back, &num) == KPNP_EMPTY);
	TEST_CHECK(kpnp_input_write(&r, kpnp_level_serial_of(1u), kpnp_snap_num_of(3u), row, kpnp_mspan_of(out, 6u),
		&len) == KPNP_E_LIMIT);
	TEST_CHECK(kpnp_input_write(&r, kpnp_level_serial_of(1u), kpnp_snap_num_of(3u), NULL, kpnp_mspan_of(out, 3u),
		&len) == KPNP_E_BUFFER);
}

/* 10: numbers from 1, one a command, across levels; a new level keeps no command, and one created with no row
   (before ENTER) drops those kept, so that the kept ones are always those just before the next. */
static void numbers_go_on_across_levels(void)
{
	kpnp_input_ring r;
	kpnp_wval row[FIELDS];
	kpnp_input_cursor c;
	uint8_t out[256];
	size_t len = 0u;

	setup();
	memset(&r, 0, sizeof r);
	kpnp_input_ring_level(&r, NULL, NULL);
	TEST_CHECK(kpnp_input_ring_next(&r).v == 1u);
	TEST_CHECK(kpnp_input_ring_put(&r, NULL) == KPNP_OK && kpnp_input_ring_put(&r, NULL) == KPNP_OK);
	row_of(a2_rows[0], row);
	TEST_CHECK(kpnp_input_write(&r, kpnp_level_serial_of(1u), kpnp_snap_num_of(0u), row, kpnp_mspan_of(out, 64u),
		&len) == KPNP_E_INVALID); /* a row and no class */
	kpnp_input_ring_level(&r, usercmd(), g_ring_mem);
	TEST_CHECK(kpnp_input_ring_next(&r).v == 3u && r.n == 0u);
	TEST_CHECK(kpnp_input_ring_put(&r, row) == KPNP_OK && kpnp_input_ring_put(&r, row) == KPNP_OK && r.n == 2u);
	TEST_CHECK(kpnp_input_ring_put(&r, NULL) == KPNP_OK && r.n == 0u && r.last.v == 5u);
	TEST_CHECK(kpnp_input_ring_put(&r, row) == KPNP_OK && r.n == 1u);
	kpnp_input_ring_level(&r, usercmd(), g_ring_mem);
	TEST_CHECK(r.n == 0u && r.last.v == 6u);
	TEST_CHECK(kpnp_input_write(&r, kpnp_level_serial_of(2u), kpnp_snap_num_of(0u), row, kpnp_mspan_of(out, 64u),
		&len) == KPNP_OK);
	dump(kpnp_span_of(out, len));
	TEST_ASSERT(kpnp_input_cursor_begin(&c, after_serial(out, len)) == KPNP_OK);
	TEST_CHECK(c.count == 1u && c.newest.v == 7u);
	r.last = kpnp_cmd_num_of(UINT64_MAX);
	TEST_CHECK(kpnp_input_ring_put(&r, row) == KPNP_E_RANGE && r.n == 0u);
	TEST_CHECK(kpnp_input_write(&r, kpnp_level_serial_of(2u), kpnp_snap_num_of(0u), row, kpnp_mspan_of(out, 64u),
		&len) == KPNP_E_RANGE);
}

/* 10: a ring that has kept more than KPNP_INPUT_REPEAT commands keeps the newest three, in order. */
static void ring_keeps_the_newest_three(void)
{
	kpnp_input_ring r;
	kpnp_input_cursor c;
	kpnp_wval row[FIELDS];
	kpnp_wval back[FIELDS];
	kpnp_cmd_num num;
	uint8_t out[256];
	size_t len = 0u;
	uint64_t v[FIELDS] = {0u, 0u, 0u, 0u};
	uint64_t i;

	setup();
	ring_on(&r, g_ring_mem, sizeof g_ring_mem);
	for (i = 1u; i <= 7u; i++) {
		v[0] = i;
		row_of(v, row);
		TEST_ASSERT(kpnp_input_ring_put(&r, row) == KPNP_OK);
	}
	v[0] = 8u;
	row_of(v, row);
	TEST_ASSERT(kpnp_input_write(&r, kpnp_level_serial_of(1u), kpnp_snap_num_of(0u), row,
		kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK);
	dump(kpnp_span_of(out, len));
	TEST_ASSERT(kpnp_input_cursor_begin(&c, after_serial(out, len)) == KPNP_OK);
	TEST_CHECK(c.count == 3u && c.next.v == 6u);
	memset(back, 0, sizeof back);
	for (i = 6u; i <= 8u; i++) {
		TEST_CHECK(kpnp_input_cursor_next(&c, &g_ctx, back, &num) == KPNP_OK && num.v == i && back[0].v == i);
	}
}

TEST_LIST = {
	{"cursor_reads_the_a2_input", cursor_reads_the_a2_input},
	{"check_refuses_bad_bodies", check_refuses_bad_bodies},
	{"alone_reads_from_zero", alone_reads_from_zero},
	{"writer_gives_the_a2_bodies", writer_gives_the_a2_bodies},
	{"writer_drops_repeats_to_fit", writer_drops_repeats_to_fit},
	{"numbers_go_on_across_levels", numbers_go_on_across_levels},
	{"ring_keeps_the_newest_three", ring_keeps_the_newest_three},
	{NULL, NULL}
};
