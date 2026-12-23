/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.events: events and client events at level 2 (sm/kpnp_events.h), white-box, over the classes of Appendix A.2:
   where a record goes when it is joined (9.1), the records written and read back (a registered default left out
   and given back, "cmd"), the entity numbers a client could not read, the client's window at its boundaries
   (9.5), and the server's allowance with a repaired burst and at the largest rate. Bodies are built here byte by
   byte (kpnp_test_body.h). */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "kpnp/arena.h"
#include "kpnp_test_a2.h"
#include "kpnp_test_arena.h"
#include "kpnp_test_body.h"
#include "sm/kpnp_events.h"

#define MAX_ENTITIES 1024u
#define SOUND 3u   /* A.2's "kp.sound": index, entity, channel, volume, attenuation */
#define HELLO 5u   /* A.2's "MYMOD_hello", rate 2: MYMOD_version, MYMOD_data */
#define SEC KPNP_EVENTS_SECOND_US

static uint8_t g_mem[KPNP_A2_ARENA_BYTES];
static kpnp_arena g_arena;
static kpnp_a2 g_a2;
static kpnp_rec_ctx g_ctx;
static kpnp_wval g_row[KPNP_CLASS_MAX_FIELDS];
static body g_body;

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
	memset(g_row, 0, sizeof g_row);
	memset(&g_body, 0, sizeof g_body);
}

static kpnp_time_us at(uint64_t us)
{
	return kpnp_time_of(us);
}

/* ---- joining ---- */

/* 9.1, REQ-EVENT-002: a record of the body's tick joins while the body and it fit cap; one of another tick, or one
   past cap, needs a new body; one that an empty body of cap bytes cannot take goes alone. */
static void place_at_the_boundaries(void)
{
	kpnp_events_body b;

	memset(&b, 0, sizeof b);
	TEST_CHECK(kpnp_events_place_of(&b, kpnp_tick_of(5u), 2u, 10u, 12u) == KPNP_EVENTS_NEW);
	TEST_CHECK(kpnp_events_place_of(&b, kpnp_tick_of(5u), 2u, 11u, 12u) == KPNP_EVENTS_ALONE);
	b.len = 12u;
	b.tick = kpnp_tick_of(5u);
	TEST_CHECK(kpnp_events_place_of(&b, kpnp_tick_of(5u), 2u, 4u, 16u) == KPNP_EVENTS_JOIN);
	TEST_CHECK(kpnp_events_place_of(&b, kpnp_tick_of(5u), 2u, 5u, 16u) == KPNP_EVENTS_NEW);
	TEST_CHECK(kpnp_events_place_of(&b, kpnp_tick_of(6u), 2u, 1u, 16u) == KPNP_EVENTS_NEW);
	TEST_CHECK(kpnp_events_place_of(&b, kpnp_tick_of(6u), 2u, 15u, 16u) == KPNP_EVENTS_ALONE);
	TEST_CHECK(kpnp_events_place_of(&b, kpnp_tick_of(5u), 2u, 1u, 8u) == KPNP_EVENTS_NEW); /* cap below the body */
	TEST_CHECK(kpnp_events_place_of(&b, kpnp_tick_of(5u), SIZE_MAX, SIZE_MAX, SIZE_MAX) == KPNP_EVENTS_ALONE);
}

/* 9.1, 9.5: the heads, two varints each. */
static void heads_are_two_varints(void)
{
	uint8_t out[KPNP_EVENTS_HEAD_MAX];
	size_t len = 0u;

	TEST_CHECK(kpnp_events_head(kpnp_level_serial_of(1u), kpnp_tick_of(300u), kpnp_mspan_of(out, sizeof out), &len) ==
		KPNP_OK);
	TEST_CHECK(len == 3u && out[0] == 0x01u && out[1] == 0xACu && out[2] == 0x02u);
	TEST_CHECK(kpnp_events_chead(kpnp_level_serial_of(UINT64_MAX), kpnp_cmd_num_of(UINT64_MAX),
		kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK);
	TEST_CHECK(len == KPNP_EVENTS_HEAD_MAX);
	TEST_CHECK(kpnp_events_head(kpnp_level_serial_of(1u), kpnp_tick_of(300u), kpnp_mspan_of(out, 2u), &len) ==
		KPNP_E_BUFFER);
}

/* 7.4, 9.1, REQ-FNAME-019, REQ-FNAME-020: a record of "kp.sound" written from its class's default row leaves every
   field out (the default is not sent) and reads back as that row; a value away from a default is sent as its
   difference and read back as itself. */
static void defaults_left_out_and_given_back(void)
{
	static const uint8_t empty[] = {SOUND, 0x00u};
	kpnp_events_cursor c;
	kpnp_record rec;
	kpnp_span bytes;
	kpnp_wval dflt[KPNP_CLASS_MAX_FIELDS];
	uint8_t out[64];
	size_t len = 0u;

	setup();
	kpnp_events_cursor_records(&c, KPNP_SHAPE_EVENT, kpnp_span_of(empty, sizeof empty));
	TEST_ASSERT(kpnp_events_cursor_next(&c, &g_ctx, g_row, &rec, &bytes) == KPNP_OK);
	memcpy(dflt, g_row, sizeof dflt);
	TEST_CHECK(dflt[3].v != 0u && dflt[4].v != 0u); /* volume and attenuation have defaults (16) */
	TEST_CHECK(bytes.n == sizeof empty && !kpnp_events_has_cmd(&rec));
	TEST_CHECK(kpnp_events_record(g_a2.cls[SOUND], dflt, kpnp_cmd_num_of(0u), kpnp_mspan_of(out, sizeof out), &len) ==
		KPNP_OK);
	TEST_CHECK(len == sizeof empty && memcmp(out, empty, len) == 0);
	dflt[2].v = 4u; /* channel */
	dflt[3].v -= 1u; /* volume, one step below its default */
	TEST_CHECK(kpnp_events_record(g_a2.cls[SOUND], dflt, kpnp_cmd_num_of(9u), kpnp_mspan_of(out, sizeof out), &len) ==
		KPNP_OK);
	kpnp_events_cursor_records(&c, KPNP_SHAPE_EVENT, kpnp_span_of(out, len));
	memset(g_row, 0, sizeof g_row);
	TEST_ASSERT(kpnp_events_cursor_next(&c, &g_ctx, g_row, &rec, &bytes) == KPNP_OK);
	TEST_CHECK(kpnp_events_has_cmd(&rec) && rec.ref == 9u && rec.class_id.v == SOUND);
	TEST_CHECK(g_row[2].v == 4u && g_row[3].v == dflt[3].v && g_row[4].v == dflt[4].v);
	TEST_CHECK(kpnp_events_cursor_next(&c, &g_ctx, g_row, &rec, &bytes) == KPNP_EMPTY);
}

/* 9.5: a client event record starts from zero and carries no "cmd"; a class of another kind is refused. */
static void client_event_records(void)
{
	static const uint8_t data[] = {'h', 'i'};
	kpnp_events_cursor c;
	kpnp_record rec;
	kpnp_span bytes;
	uint8_t out[64];
	size_t len = 0u;

	setup();
	g_row[0].v = 7u;
	g_row[1].bytes = kpnp_span_of(data, sizeof data);
	TEST_CHECK(kpnp_events_record(g_a2.cls[HELLO], g_row, kpnp_cmd_num_of(0u), kpnp_mspan_of(out, sizeof out), &len) ==
		KPNP_OK);
	TEST_CHECK(len == 6u && out[0] == HELLO && out[1] == 0x0Cu && out[2] == 7u && out[3] == 2u);
	TEST_CHECK(kpnp_events_record(g_a2.cls[HELLO], g_row, kpnp_cmd_num_of(1u), kpnp_mspan_of(out, sizeof out), &len) ==
		KPNP_E_INVALID);
	TEST_CHECK(kpnp_events_record(g_a2.cls[1], g_row, kpnp_cmd_num_of(0u), kpnp_mspan_of(out, sizeof out), &len) ==
		KPNP_E_INVALID);
	TEST_CHECK(kpnp_events_record(g_a2.cls[HELLO], g_row, kpnp_cmd_num_of(0u), kpnp_mspan_of(out, 3u), &len) ==
		KPNP_E_BUFFER);
	put_varint(&g_body, 1u); /* "after" */
	TEST_CHECK(kpnp_events_record(g_a2.cls[HELLO], g_row, kpnp_cmd_num_of(0u), kpnp_mspan_of(out, sizeof out), &len) ==
		KPNP_OK);
	put_bytes(&g_body, out, len);
	put_bytes(&g_body, out, len);
	TEST_ASSERT(kpnp_events_cursor_begin(&c, KPNP_SHAPE_CEVENT, kpnp_span_of(g_body.b, g_body.n)) == KPNP_OK);
	TEST_CHECK(c.head == 1u);
	TEST_CHECK(kpnp_events_cursor_next(&c, &g_ctx, g_row, &rec, &bytes) == KPNP_OK && bytes.n == len);
	TEST_CHECK(kpnp_events_cursor_next(&c, &g_ctx, g_row, &rec, &bytes) == KPNP_OK && bytes.p == g_body.b + 1u + len);
	TEST_CHECK(kpnp_events_cursor_next(&c, &g_ctx, g_row, &rec, &bytes) == KPNP_EMPTY);
}

/* REQ-EVENT-004, -005, -006, REQ-CEVENT-005 to -007: the cursor gives the record reader's refusals. */
static void cursor_refusals(void)
{
	static const uint8_t undeclared[] = {9u, 0x00u};
	static const uint8_t wrong_kind[] = {HELLO, 0x00u};
	static const uint8_t bit0[] = {SOUND, 0x01u};
	static const uint8_t beyond[] = {SOUND, 0x80u, 0x01u};
	static const uint8_t cbit1[] = {HELLO, 0x02u, 0x01u};
	static const uint8_t cut[] = {SOUND, 0x04u};
	kpnp_events_cursor c;
	kpnp_record rec;
	kpnp_span bytes;

	setup();
	kpnp_events_cursor_records(&c, KPNP_SHAPE_EVENT, kpnp_span_of(undeclared, sizeof undeclared));
	TEST_CHECK(kpnp_events_cursor_next(&c, &g_ctx, g_row, &rec, &bytes) == KPNP_E_RANGE);
	kpnp_events_cursor_records(&c, KPNP_SHAPE_EVENT, kpnp_span_of(wrong_kind, sizeof wrong_kind));
	TEST_CHECK(kpnp_events_cursor_next(&c, &g_ctx, g_row, &rec, &bytes) == KPNP_E_RANGE);
	kpnp_events_cursor_records(&c, KPNP_SHAPE_EVENT, kpnp_span_of(bit0, sizeof bit0));
	TEST_CHECK(kpnp_events_cursor_next(&c, &g_ctx, g_row, &rec, &bytes) == KPNP_E_RANGE);
	kpnp_events_cursor_records(&c, KPNP_SHAPE_EVENT, kpnp_span_of(beyond, sizeof beyond));
	TEST_CHECK(kpnp_events_cursor_next(&c, &g_ctx, g_row, &rec, &bytes) != KPNP_OK);
	kpnp_events_cursor_records(&c, KPNP_SHAPE_CEVENT, kpnp_span_of(cbit1, sizeof cbit1));
	TEST_CHECK(kpnp_events_cursor_next(&c, &g_ctx, g_row, &rec, &bytes) == KPNP_E_RANGE);
	kpnp_events_cursor_records(&c, KPNP_SHAPE_EVENT, kpnp_span_of(cut, sizeof cut));
	TEST_CHECK(kpnp_events_cursor_next(&c, &g_ctx, g_row, &rec, &bytes) != KPNP_OK);
	TEST_CHECK(kpnp_events_cursor_begin(&c, KPNP_SHAPE_EVENT, kpnp_span_of("\x80", 1u)) != KPNP_OK);
}

/* 7.3: an entity number at or above the client's max_entities is one its reader refuses. */
static void entity_numbers_below_the_limit(void)
{
	setup();
	g_row[1].v = MAX_ENTITIES - 1u; /* "entity" */
	TEST_CHECK(kpnp_events_refs_ok(g_a2.cls[SOUND], g_row, MAX_ENTITIES));
	g_row[1].v = MAX_ENTITIES;
	TEST_CHECK(!kpnp_events_refs_ok(g_a2.cls[SOUND], g_row, MAX_ENTITIES));
	TEST_CHECK(kpnp_events_refs_ok(g_a2.cls[HELLO], g_row, 1u)); /* no entity field */
}

/* ---- the client's window ---- */

/* 9.5, REQ-CEVENT-003: rate records in a second, one more refused; the second ending at now no longer holds them
   once a second and one bucket have passed (a bucket the second only touches counts whole); a burst later in
   the second waits for that burst. */
static void window_at_its_boundary(void)
{
	kpnp_events_window w;
	uint64_t t0 = 10u * SEC + 3u;
	uint64_t i;

	memset(&w, 0, sizeof w);
	for (i = 0u; i < 3u; i++) {
		TEST_ASSERT(kpnp_events_window_allows(&w, 3u, at(t0)));
		kpnp_events_window_take(&w, at(t0));
	}
	TEST_CHECK(!kpnp_events_window_allows(&w, 3u, at(t0)));
	TEST_CHECK(!kpnp_events_window_allows(&w, 3u, at(t0 + SEC - 1u)));
	TEST_CHECK(!kpnp_events_window_allows(&w, 3u, at(t0 + SEC))); /* t0's bucket is still touched */
	TEST_CHECK(kpnp_events_window_allows(&w, 3u, at(t0 + SEC + KPNP_EVENTS_BUCKET_US)));
	TEST_CHECK(kpnp_events_window_allows(&w, 4u, at(t0)));
	/* never more than rate in a second: one at t0, two half a second later, then none until the first leaves */
	memset(&w, 0, sizeof w);
	kpnp_events_window_take(&w, at(t0));
	kpnp_events_window_take(&w, at(t0 + SEC / 2u));
	kpnp_events_window_take(&w, at(t0 + SEC / 2u));
	TEST_CHECK(!kpnp_events_window_allows(&w, 3u, at(t0 + SEC / 2u + 1u)));
	TEST_CHECK(kpnp_events_window_allows(&w, 3u, at(t0 + SEC + KPNP_EVENTS_BUCKET_US)));
	TEST_CHECK(!kpnp_events_window_allows(&w, 2u, at(t0 + SEC + KPNP_EVENTS_BUCKET_US)));
	/* a long gap empties every bucket */
	TEST_CHECK(kpnp_events_window_allows(&w, 1u, at(t0 + 100u * SEC)));
	kpnp_events_window_take(&w, at(t0 + 100u * SEC));
	TEST_CHECK(!kpnp_events_window_allows(&w, 1u, at(t0 + 100u * SEC)));
}

/* 9.5: the window keeps its memory at the largest rate and at the first microseconds of the clock. */
static void window_at_the_largest_rate(void)
{
	kpnp_events_window w;
	uint64_t i;

	memset(&w, 0, sizeof w);
	for (i = 0u; i < 1000u; i++) {
		TEST_ASSERT(kpnp_events_window_allows(&w, UINT64_MAX, at(i)));
		kpnp_events_window_take(&w, at(i));
	}
	TEST_CHECK(!kpnp_events_window_allows(&w, 1000u, at(999u)));
	TEST_CHECK(kpnp_events_window_allows(&w, 1001u, at(999u)));
	w.n[0] = UINT32_MAX;
	kpnp_events_window_take(&w, at(1u));
	TEST_CHECK(w.n[0] == UINT32_MAX); /* the count saturates */
	TEST_CHECK(kpnp_events_window_allows(&w, UINT64_MAX, at(UINT64_MAX)));
}

/* ---- the server's allowance ---- */

/* 9.5: full at the class's declaration, four seconds of records arriving together are kept, the next is not; the
   allowance grows by rate a second, and never above four seconds' worth. */
static void allowance_keeps_a_repaired_burst(void)
{
	kpnp_events_allowance a;
	uint64_t i;

	kpnp_events_allowance_full(&a, 2u, at(SEC));
	for (i = 0u; i < 2u * KPNP_EVENTS_ALLOWANCE_S; i++) {
		TEST_ASSERT(kpnp_events_allowance_take(&a, 2u, at(SEC)));
	}
	TEST_CHECK(!kpnp_events_allowance_take(&a, 2u, at(SEC)));
	TEST_CHECK(!kpnp_events_allowance_take(&a, 2u, at(SEC + SEC / 2u - 1u)));
	TEST_CHECK(kpnp_events_allowance_take(&a, 2u, at(SEC + SEC / 2u)));
	TEST_CHECK(!kpnp_events_allowance_take(&a, 2u, at(SEC + SEC / 2u)));
	/* a long silence fills it to four seconds' worth, no more */
	for (i = 0u; i < 2u * KPNP_EVENTS_ALLOWANCE_S; i++) {
		TEST_ASSERT(kpnp_events_allowance_take(&a, 2u, at(100u * SEC)));
	}
	TEST_CHECK(!kpnp_events_allowance_take(&a, 2u, at(100u * SEC)));
}

/* 9.5: at the largest rate the products saturate and every record is kept; a time before the latest changes
   nothing. */
static void allowance_at_the_largest_rate(void)
{
	kpnp_events_allowance a;
	uint64_t i;

	kpnp_events_allowance_full(&a, UINT64_MAX, at(0u));
	TEST_CHECK(a.units == UINT64_MAX);
	for (i = 0u; i < 1000u; i++) {
		TEST_ASSERT(kpnp_events_allowance_take(&a, UINT64_MAX, at(UINT64_MAX)));
	}
	kpnp_events_allowance_full(&a, 1u, at(5u * SEC));
	TEST_CHECK(a.units == KPNP_EVENTS_ALLOWANCE_S * KPNP_EVENTS_RECORD_COST);
	a.units = 0u;
	TEST_CHECK(!kpnp_events_allowance_take(&a, 1u, at(SEC)) && a.at.v == 5u * SEC);
}

TEST_LIST = {
	{"place_at_the_boundaries", place_at_the_boundaries},
	{"heads_are_two_varints", heads_are_two_varints},
	{"defaults_left_out_and_given_back", defaults_left_out_and_given_back},
	{"client_event_records", client_event_records},
	{"cursor_refusals", cursor_refusals},
	{"entity_numbers_below_the_limit", entity_numbers_below_the_limit},
	{"window_at_its_boundary", window_at_its_boundary},
	{"window_at_the_largest_rate", window_at_the_largest_rate},
	{"allowance_keeps_a_repaired_burst", allowance_keeps_a_repaired_burst},
	{"allowance_at_the_largest_rate", allowance_at_the_largest_rate},
	{NULL, NULL}
};
