/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.snapdec: the client's snapshot decoder (sm/kpnp_snapdec.h). The snapshots of RFC Appendix A.2, their parts
   in either order, and every protocol error of 8.2 and 8.4 in bodies written by hand, each judged by the reference
   model (written from the RFC alone) as well; the SNAPs discarded without error (another level, a base not held, a
   part of an older snapshot) and that they change nothing; the incomplete snapshot a newer one gives up; the window
   of held snapshots (8.3); rows shared with the base and given back; a snapshot the pool has no room for; a seeded
   classic world written into parts with the codec's writers, delivered shuffled and with loss, against the model's
   maps; and an allocation sweep. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_bytes.h"
#include "codec/kpnp_bind.h"
#include "codec/kpnp_rowpack.h"
#include "fuzz_snapdec_oracle.h"
#include "kpnp/codec/decl.h"
#include "kpnp/codec/payload.h"
#include "kpnp/diag.h"
#include "kpnp_alloc_source.h"
#include "kpnp_test_a2.h"
#include "kpnp_test_alloc.h"
#include "kpnp_test_arena.h"
#include "kpnp_test_classic.h"
#include "kpnp_test_rand.h"
#include "kpnp_test_refmodel.h"
#include "kpnp_test_result.h"
#include "sm/kpnp_snapdec.h"

#define A2_ENTITIES KPNP_A2_BASE_ENTITIES
#define DEC_BLOCK ((size_t)1 << 20)
#define MAPS 16u
#define WHY 160u
#define BODY 4096u

#define SPAN(a) kpnp_span_of((a), sizeof(a))

static kpnp_a2 g_a2;
static uint8_t g_class_block[KPNP_A2_ARENA_BYTES];
static kpnp_arena g_class_arena;
static kpnp_rec_ctx g_ctx;
static uint8_t g_dec_block[DEC_BLOCK];
static kpnp_arena g_arena;
static kpnp_snapdec *g_d;
static kref_model *g_model;
static kref_map *g_maps[MAPS];

/* ---- Appendix A.2 ---- */

static const uint8_t snap1[] = {0x01, 0x01, 0x00, 0x64, 0x01, 0x00, 0x7E, 0x04, 0xC0, 0x0C, 0x50, 0xC0, 0x01,
                                0x80, 0x80, 0x02, 0x5A, 0x02, 0x03, 0x00, 0x05, 0x86, 0x01, 0x03, 0x08, 0x1F,
                                0x04, 0xCE, 0x02, 0x02, 0x80, 0x19, 0xA0, 0x01, 0x02, 0x00, 0x00, 0xC0, 0x3F};
static const uint8_t snap2[] = {0x01, 0x02, 0x01, 0x69, 0x01, 0x01, 0x04, 0x10, 0x00,
                                0x05, 0x01, 0x07, 0xC6, 0x01, 0x02, 0x30, 0x03, 0x01};
static const uint8_t snap3a[] = {0x01, 0x03, 0x01, 0x6E, 0x00, 0x02, 0x00, 0x00, 0x09, 0x20, 0x80, 0x01};
static const uint8_t snap3b[] = {0x01, 0x03, 0x01, 0x6E, 0x03, 0x14, 0x46, 0x02, 0x10, 0x01};

/* The A.2 classes, a decoder in a fixed arena and the model with the same declarations and baseline. */
static void a2_open(uint32_t history, uint32_t max_parts, size_t budget, size_t chunk)
{
	kpnp_arena_config cc = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_class_block, sizeof g_class_block), NULL);
	kpnp_arena_config dc = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_dec_block, sizeof g_dec_block), NULL);
	kpnp_snapdec_config cfg;
	uint32_t i;

	kpnp_a2_init(&g_a2);
	kpnp_test_arena_start(&g_class_arena);
	TEST_ASSERT(kpnp_arena_init(&g_class_arena, &cc) == KPNP_OK);
	TEST_ASSERT(kpnp_a2_compile(&g_a2, &g_class_arena) == KPNP_OK);
	memset(&g_ctx, 0, sizeof g_ctx);
	g_ctx.size = (uint32_t)sizeof g_ctx;
	g_ctx.max_entities = A2_ENTITIES;
	g_ctx.user = &g_a2;
	g_ctx.class_of = kpnp_a2_class_of;
	g_ctx.start_of = kpnp_a2_start_of;
	kpnp_test_arena_start(&g_arena);
	TEST_ASSERT(kpnp_arena_init(&g_arena, &dc) == KPNP_OK);
	memset(&cfg, 0, sizeof cfg);
	cfg.level = kpnp_level_serial_of(1u);
	cfg.max_entities = A2_ENTITIES;
	cfg.history = history;
	cfg.max_parts = max_parts;
	cfg.budget = budget;
	cfg.chunk_bytes = chunk;
	CHECK_R(kpnp_snapdec_create(&g_arena, &cfg, &g_d), KPNP_OK);
	TEST_ASSERT(g_d != NULL);
	g_model = kref_model_create(A2_ENTITIES, KPNP_A2_MAX_FIELDS);
	TEST_ASSERT(g_model != NULL);
	kref_level(g_model, 1u);
	for (i = 1u; i <= KPNP_A2_TABLES; i++) {
		kpnp_span b = kpnp_a2_tabledef_body(i);
		kref_bytes kb = {b.p, b.n};

		TEST_ASSERT(kref_tabledef(g_model, kb) == KREF_OK);
	}
	for (i = 1u; i <= KPNP_A2_CLASSES; i++) {
		kpnp_span b = kpnp_a2_classdef_body(i);
		kref_bytes kb = {b.p, b.n};

		TEST_ASSERT(kref_classdef(g_model, kb) == KREF_OK);
	}
	{
		kpnp_span b = kpnp_a2_baseline_body();
		kref_bytes kb = {b.p, b.n};

		TEST_ASSERT(kref_baseline(g_model, kb) == KREF_OK);
	}
	for (i = 0u; i < MAPS; i++) {
		g_maps[i] = kref_map_create(A2_ENTITIES, KPNP_A2_MAX_FIELDS, 4096u);
		TEST_ASSERT(g_maps[i] != NULL);
	}
}

static void a2_close(void)
{
	size_t i;

	for (i = 0u; i < MAPS; i++) {
		kref_map_destroy(g_maps[i]);
		g_maps[i] = NULL;
	}
	kref_model_destroy(g_model);
	g_model = NULL;
	kpnp_arena_release(&g_arena);
	kpnp_arena_release(&g_class_arena);
	g_d = NULL;
}

static kpnp_result feed(kpnp_span body, kpnp_snapdec_out *out)
{
	return kpnp_snapdec_part(g_d, &g_ctx, body, out);
}

/* The model's reading of parts over its map of snapshot base (0: none), into the map of snapshot number. */
static kref_result model_apply(uint64_t base, const kpnp_span *parts, size_t n, uint64_t number)
{
	kref_bytes kb[8];
	size_t i;

	TEST_ASSERT(n <= 8u);
	for (i = 0u; i < n; i++) {
		kb[i].p = parts[i].p;
		kb[i].n = parts[i].n;
	}
	return kref_snap_apply(g_model, base != 0u ? g_maps[base % MAPS] : NULL, kb, n, g_maps[number % MAPS]);
}

/* Held snapshot number against the model's map of it. */
static void check_held(uint64_t number)
{
	kpnp_snapdec_snap s;
	char why[WHY] = "";

	CHECK_R(kpnp_snapdec_get(g_d, kpnp_snap_num_of(number), &s), KPNP_OK);
	TEST_CHECK_(sdo_snap_matches(&s, &g_ctx, g_maps[number % MAPS], why, sizeof why), "snapshot %u: %s",
	            (unsigned)number, why);
}

static bool held(uint64_t number)
{
	kpnp_snapdec_snap s;

	return kpnp_snapdec_get(g_d, kpnp_snap_num_of(number), &s) == KPNP_OK;
}

/* A.2's snapshot 1, taken and judged by the model. */
static void take_snap1(void)
{
	kpnp_snapdec_out out;
	kpnp_span p = SPAN(snap1);

	CHECK_R(feed(p, &out), KPNP_OK);
	TEST_CHECK(out.complete && out.diag == 0u && out.number.v == 1u);
	TEST_ASSERT(model_apply(0u, &p, 1u, 1u) == KREF_OK);
	check_held(1u);
}

static void create_refusals(void)
{
	kpnp_snapdec_config cfg;
	kpnp_snapdec *d = NULL;
	uint8_t tiny[256];
	kpnp_arena a;
	kpnp_arena_config ac = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(tiny, sizeof tiny), NULL);
	size_t used;

	kpnp_test_arena_start(&a);
	TEST_ASSERT(kpnp_arena_init(&a, &ac) == KPNP_OK);
	memset(&cfg, 0, sizeof cfg);
	cfg.level = kpnp_level_serial_of(1u);
	cfg.max_entities = 64u;
	cfg.history = 16u;
	cfg.max_parts = 8u;
	CHECK_R(kpnp_snapdec_create(NULL, &cfg, &d), KPNP_E_INVALID);
	CHECK_R(kpnp_snapdec_create(&a, NULL, &d), KPNP_E_INVALID);
	CHECK_R(kpnp_snapdec_create(&a, &cfg, NULL), KPNP_E_INVALID);
	cfg.level = kpnp_level_serial_of(0u);
	CHECK_R(kpnp_snapdec_create(&a, &cfg, &d), KPNP_E_INVALID);
	cfg.level = kpnp_level_serial_of(1u);
	cfg.max_entities = 0u;
	CHECK_R(kpnp_snapdec_create(&a, &cfg, &d), KPNP_E_INVALID);
	cfg.max_entities = 64u;
	cfg.history = KPNP_HISTORY_MAX + 1u;
	CHECK_R(kpnp_snapdec_create(&a, &cfg, &d), KPNP_E_INVALID);
	cfg.history = 16u;
	cfg.max_parts = KPNP_MAX_PARTS_MAX + 1u;
	CHECK_R(kpnp_snapdec_create(&a, &cfg, &d), KPNP_E_INVALID);
	cfg.max_parts = 8u;
	cfg.chunk_bytes = 100u;
	CHECK_R(kpnp_snapdec_create(&a, &cfg, &d), KPNP_E_INVALID);
	cfg.chunk_bytes = 0u;
	used = kpnp_arena_used(&a);
	CHECK_R(kpnp_snapdec_create(&a, &cfg, &d), KPNP_E_NOMEM); /* the fixed part does not fit 256 bytes */
	TEST_CHECK(d == NULL && kpnp_arena_used(&a) == used);
	kpnp_arena_release(&a);
}

/* A.2: snapshots 1 and 2, then 3 in two parts in either order; after one part, 2 is the newest held. */
static void a2_snapshots_match_the_reference(void)
{
	kpnp_span three[2] = {SPAN(snap3a), SPAN(snap3b)};
	unsigned order;

	for (order = 0u; order < 2u; order++) {
		kpnp_snapdec_out out;
		kpnp_snapdec_snap s;
		kpnp_snapdec_row row;
		kpnp_snap_num newest;
		kpnp_wval w[KPNP_A2_MAX_FIELDS];
		kpnp_span p2 = SPAN(snap2);

		a2_open(16u, 8u, 0u, 0u);
		take_snap1();
		CHECK_R(kpnp_snapdec_get(g_d, kpnp_snap_num_of(1u), &s), KPNP_OK);
		TEST_CHECK(s.count == 2u && s.vis.n == 2u && !s.vis_all && s.tick.v == 100u);
		CHECK_R(kpnp_snapdec_row_at(&s, 1u, &row), KPNP_OK);
		TEST_CHECK(row.entity.v == 5u && row.cls.v == 1u);
		CHECK_R(kpnp_rowpack_unpack(g_a2.cls[1], row.packed, w), KPNP_OK);
		TEST_CHECK(w[0].v == 804u && w[1].v == 40u && w[5].v == 31u); /* from its baseline */
		CHECK_R(kpnp_snapdec_row_at(&s, 3u, &row), KPNP_E_INVALID);
		CHECK_R(feed(p2, &out), KPNP_OK);
		TEST_CHECK(out.complete);
		TEST_ASSERT(model_apply(1u, &p2, 1u, 2u) == KREF_OK);
		check_held(2u);
		CHECK_R(kpnp_snapdec_get(g_d, kpnp_snap_num_of(2u), &s), KPNP_OK);
		TEST_CHECK(s.base.v == 1u && s.vis.n == 2u && s.input.v == 1u); /* the area bits of the base */
		CHECK_R(feed(three[1u - order], &out), KPNP_OK);
		TEST_CHECK(!out.complete && out.diag == 0u);
		TEST_CHECK(kpnp_snapdec_newest(g_d, &newest) && newest.v == 2u && !held(3u));
		CHECK_R(feed(three[order], &out), KPNP_OK);
		TEST_CHECK(out.complete);
		TEST_ASSERT(model_apply(2u, three, 2u, 3u) == KREF_OK);
		check_held(3u);
		TEST_CHECK(kpnp_snapdec_newest(g_d, &newest) && newest.v == 3u);
		a2_close();
	}
}

/* ---- protocol errors (8.2, 8.4) ---- */

typedef struct bad_case {
	const char *name;
	uint8_t bytes[24];
	size_t n;
} bad_case;

/* Each on top of snapshot 1; the prefix 01 02 01 69 01 01 00 00 is snapshot 2 against 1, one part, input 1, the
   player as the base has it and the area bits of the base. */
static const bad_case record_cases[] = {
	{"removal with another bit", {1, 2, 1, 0x69, 1, 1, 0, 0, 5, 3}, 10u},
	{"player head bit 0", {1, 2, 1, 0x69, 1, 1, 1, 0}, 8u},
	{"a head bit beyond the class", {1, 2, 1, 0x69, 1, 1, 0, 0, 9, 0x80, 0x08, 0}, 12u},
	{"a class not declared", {1, 2, 1, 0x69, 1, 1, 0, 0, 12, 2, 0x12}, 11u},
	{"a class of the wrong kind", {1, 2, 1, 0x69, 1, 1, 0, 0, 12, 2, 4}, 11u},
	{"a baseline not held", {1, 2, 1, 0x69, 1, 1, 0, 0, 12, 2, 3}, 11u},
	{"a player ref to a baseline", {1, 2, 1, 0x69, 1, 1, 2, 5, 0}, 9u},
	{"a step of zero", {1, 2, 1, 0x69, 1, 1, 0, 0, 0, 2, 2}, 11u},
	{"from a base that does not hold it", {1, 2, 1, 0x69, 1, 1, 0, 0, 12, 4, 8}, 11u},
	{"a removal the base does not hold", {1, 2, 1, 0x69, 1, 1, 0, 0, 12, 1}, 10u},
	{"a player without ref and no base", {1, 2, 0, 0x69, 1, 0, 0, 0}, 8u},
	{"an entity at max_entities", {1, 2, 1, 0x69, 1, 1, 0, 0, 32, 2, 2}, 11u},
	{"a record cut short", {1, 2, 1, 0x69, 1, 1, 0, 0, 9}, 9u},
	{"snapshot number 0", {1, 0, 0, 0x64, 1, 0, 2, 4, 0}, 9u},
	{"a head with no player record", {1, 2, 1, 0x69, 1}, 5u},
};

static void record_errors_refused_with_the_reference(void)
{
	size_t i;

	for (i = 0u; i < sizeof record_cases / sizeof record_cases[0]; i++) {
		const bad_case *c = &record_cases[i];
		kpnp_span p = kpnp_span_of(c->bytes, c->n);
		kpnp_snapdec_out out;

		TEST_CASE(c->name);
		a2_open(16u, 8u, 0u, 0u);
		take_snap1();
		CHECK_R(feed(p, &out), KPNP_E_PROTOCOL);
		TEST_CHECK_(out.diag == KPNP_DIAG_SNAP_BAD, "diag %u", (unsigned)out.diag);
		TEST_CHECK_(model_apply(1u, &p, 1u, 2u) == KREF_PROTOCOL, "the model takes it");
		CHECK_R(feed(SPAN(snap2), &out), KPNP_E_STATE); /* refused once, the decoder takes nothing more */
		a2_close();
	}
}

/* Snapshot 2 against 1 in parts: part 0 turns entity 9, part 1 (the last) creates entity 20. */
static const uint8_t part0[] = {1, 2, 1, 0x69, 0, 1, 0, 0, 9, 0x20, 0x80, 0x01};
static const uint8_t part1_last[] = {1, 2, 1, 0x69, 3, 0x14, 0x46, 2, 0x10, 1};
static const uint8_t part1_tick[] = {1, 2, 1, 0x6A, 3, 0x14, 0x46, 2, 0x10, 1};
static const uint8_t part1_nobase[] = {1, 2, 0, 0x69, 3, 0x14, 0x46, 2, 0x10, 1};
static const uint8_t part2[] = {1, 2, 1, 0x69, 4};
static const uint8_t part1_low[] = {1, 2, 1, 0x69, 3, 5, 0x20, 0x80, 0x01};
static const uint8_t part4_last[] = {1, 2, 1, 0x69, 9};

typedef struct parts_case {
	const char *name;
	const uint8_t *part[3];
	size_t n[3];
	size_t count;
	bool model; /* the model can judge it (it knows no max_parts) */
} parts_case;

static void part_errors_refused_with_the_reference(void)
{
	static const parts_case cases[] = {
		{"a tick that differs", {part0, part1_tick}, {sizeof part0, sizeof part1_tick}, 2u, true},
		{"a base that differs", {part0, part1_nobase}, {sizeof part0, sizeof part1_nobase}, 2u, true},
		{"one part twice", {part0, part0}, {sizeof part0, sizeof part0}, 2u, true},
		{"a part above the last", {part1_last, part2}, {sizeof part1_last, sizeof part2}, 2u, true},
		{"the last below a part come", {part2, part1_last}, {sizeof part2, sizeof part1_last}, 2u, true},
		{"again after complete", {part0, part1_last, part1_last},
		 {sizeof part0, sizeof part1_last, sizeof part1_last}, 3u, true},
		{"entities out of part order", {part0, part1_low}, {sizeof part0, sizeof part1_low}, 2u, true},
		{"entities out of part order, later first", {part1_low, part0}, {sizeof part1_low, sizeof part0}, 2u,
		 true},
		{"a part at max_parts", {part4_last}, {sizeof part4_last}, 1u, false},
	};
	size_t i;

	for (i = 0u; i < sizeof cases / sizeof cases[0]; i++) {
		const parts_case *c = &cases[i];
		kpnp_span parts[3];
		kpnp_snapdec_out out;
		size_t k;

		memset(&out, 0, sizeof out);

		TEST_CASE(c->name);
		a2_open(16u, 4u, 0u, 0u);
		take_snap1();
		for (k = 0u; k < c->count; k++) {
			parts[k] = kpnp_span_of(c->part[k], c->n[k]);
			CHECK_R(feed(parts[k], &out), k + 1u < c->count ? KPNP_OK : KPNP_E_PROTOCOL);
		}
		TEST_CHECK_(out.diag == KPNP_DIAG_SNAP_PARTS, "diag %u", (unsigned)out.diag);
		TEST_CHECK_(!c->model || model_apply(1u, parts, c->count, 2u) == KREF_PROTOCOL, "the model takes them");
		a2_close();
	}
}

/* ---- discards (6.5, 8.3, 8.4) ---- */

static void discards_have_no_effect(void)
{
	static const uint8_t other_level[] = {2, 2, 1, 0x69, 1, 0xFF};
	static const uint8_t base_above[] = {1, 2, 5, 0x69, 1, 0xFF, 0xFF};
	static const uint8_t base_missing[] = {1, 4, 1, 0x6E, 0, 0xFF};
	static const uint8_t three_p0[] = {1, 3, 2, 0x6E, 0, 2, 0, 0, 9, 0x20, 0x80, 0x01};
	static const uint8_t three_p1[] = {1, 3, 2, 0x6E, 3, 0x14, 0x46, 2, 0x10, 1};
	static const uint8_t five_missing[] = {1, 5, 1, 0x70, 0, 0xFF};
	static const uint8_t older[] = {1, 2, 1, 0x69, 1, 0xFF};
	kpnp_span p = SPAN(other_level);
	kpnp_span three[2] = {SPAN(three_p0), SPAN(three_p1)};
	kpnp_snapdec_out out;
	kpnp_snap_num newest;

	a2_open(16u, 8u, 0u, 0u);
	take_snap1();
	CHECK_R(feed(p, &out), KPNP_OK);
	TEST_CHECK(out.diag == KPNP_DIAG_STALE_LEVEL && !out.complete);
	TEST_CHECK(model_apply(1u, &p, 1u, 2u) == KREF_NOT_HELD);
	p = SPAN(base_above);
	CHECK_R(feed(p, &out), KPNP_OK); /* not read beyond its base: the bytes after it are no error */
	TEST_CHECK(out.diag == KPNP_DIAG_SNAP_NO_BASE && out.number.v == 2u);
	TEST_CHECK(model_apply(1u, &p, 1u, 2u) == KREF_NOT_HELD);
	CHECK_R(feed(SPAN(base_missing), &out), KPNP_OK);
	TEST_CHECK(out.diag == KPNP_DIAG_SNAP_NO_BASE);
	CHECK_R(feed(three[0], &out), KPNP_OK);
	TEST_CHECK(out.diag == 0u && !out.complete && !out.gave_up);
	CHECK_R(feed(SPAN(five_missing), &out), KPNP_OK); /* no other effect: snapshot 3's part stays */
	TEST_CHECK(out.diag == KPNP_DIAG_SNAP_NO_BASE && !out.gave_up);
	CHECK_R(feed(three[1], &out), KPNP_OK);
	TEST_CHECK(out.complete && out.diag == 0u);
	TEST_ASSERT(model_apply(1u, three, 2u, 3u) == KREF_OK);
	check_held(3u);
	CHECK_R(feed(SPAN(older), &out), KPNP_OK);
	TEST_CHECK(out.diag == KPNP_DIAG_SNAP_DROPPED && !held(2u));
	TEST_CHECK(kpnp_snapdec_newest(g_d, &newest) && newest.v == 3u && held(1u));
	a2_close();
}

/* 8.4: a part of a higher number gives up the parts of the incomplete snapshot; the rest of that one is then
   discarded. */
static void newer_part_gives_up_incomplete(void)
{
	static const uint8_t three_whole[] = {1, 3, 2, 0x6E, 1, 2, 0, 0};
	kpnp_snapdec_out out;
	kpnp_snapdec_stats st;
	kpnp_snap_num newest;

	a2_open(16u, 8u, 0u, 0u);
	take_snap1();
	CHECK_R(feed(SPAN(part0), &out), KPNP_OK);
	TEST_CHECK(!out.complete && !out.gave_up);
	CHECK_R(feed(SPAN(three_whole), &out), KPNP_OK);
	TEST_CHECK(out.complete && out.gave_up && out.number.v == 3u);
	CHECK_R(feed(SPAN(part1_last), &out), KPNP_OK);
	TEST_CHECK(out.diag == KPNP_DIAG_SNAP_DROPPED && !out.complete);
	TEST_CHECK(!held(2u) && kpnp_snapdec_newest(g_d, &newest) && newest.v == 3u);
	kpnp_snapdec_stats_get(g_d, &st);
	/* snapshot 1: player, 5, 9; snapshot 3: its player and the base's 5 and 9; part 0's row of 9 went */
	TEST_CHECK_(st.rows_live == 4u && st.snaps_held == 2u, "rows %u", (unsigned)st.rows_live);
	a2_close();
}

/* One part against the snapshot back below it (0: none), the player as the base has it, no record. */
static kpnp_span chain(uint8_t *buf, uint8_t number, uint8_t back, uint8_t pf)
{
	buf[0] = 1u;
	buf[1] = number;
	buf[2] = back;
	buf[3] = (uint8_t)(0x40u + number);
	buf[4] = pf;
	if ((pf >> 1) != 0u) {
		return kpnp_span_of(buf, 5u);
	}
	buf[5] = number;
	buf[6] = 0u;
	buf[7] = 0u;
	return kpnp_span_of(buf, 8u);
}

/* 8.3: a snapshot is kept until a part numbered more than "history" above it has been taken; a SNAP discarded for
   its base does not count; the base of an incomplete snapshot stays until it is complete. */
static void history_window(void)
{
	uint8_t buf[8];
	kpnp_snapdec_out out;
	uint8_t n;
	uint8_t k;

	a2_open(2u, 8u, 0u, 0u);
	take_snap1();
	for (n = 2u; n <= 6u; n++) {
		CHECK_R(feed(chain(buf, n, 1u, 1u), &out), KPNP_OK);
		TEST_CHECK(out.complete);
		for (k = 1u; k <= n; k++) {
			TEST_CHECK_(held(k) == ((unsigned)n - (unsigned)k <= 2u), "snapshot %u after %u", (unsigned)k, (unsigned)n);
		}
	}
	CHECK_R(feed(chain(buf, 20u, 1u, 1u), &out), KPNP_OK);
	TEST_CHECK(out.diag == KPNP_DIAG_SNAP_NO_BASE && held(4u));
	CHECK_R(feed(chain(buf, 9u, 3u, 0u), &out), KPNP_OK); /* part 0 of 9 against 6 */
	TEST_CHECK(!out.complete && held(6u) && !held(4u) && !held(5u));
	CHECK_R(feed(chain(buf, 9u, 3u, 3u), &out), KPNP_OK);
	TEST_CHECK(out.complete && held(9u) && !held(6u));
	a2_close();
}

/* Rows of entities without a record are the base's; they go when the last snapshot naming them goes, and the pool's
   chunks are used again. */
static void pool_shares_and_releases(void)
{
	uint8_t buf[8];
	kpnp_snapdec_out out;
	kpnp_snapdec_stats st;
	size_t chunks = 0u;
	unsigned n;

	a2_open(1u, 8u, 0u, 256u);
	take_snap1();
	CHECK_R(feed(SPAN(snap2), &out), KPNP_OK);
	kpnp_snapdec_stats_get(g_d, &st);
	TEST_CHECK_(st.rows_live == 5u && st.rows_shared == 1u && st.rows_made == 5u, "rows %u shared %u",
	            (unsigned)st.rows_live, (unsigned)st.rows_shared);
	for (n = 3u; n < 60u; n++) { /* one-byte varints: ticks below 0x80 */
		CHECK_R(feed(chain(buf, (uint8_t)n, 1u, 1u), &out), KPNP_OK);
		TEST_CHECK(out.complete);
		kpnp_snapdec_stats_get(g_d, &st);
		if (n == 10u) {
			chunks = st.chunks;
		}
	}
	kpnp_snapdec_stats_get(g_d, &st);
	/* two snapshots held, each a fresh player row, sharing entities 9 and 12 */
	TEST_CHECK_(st.snaps_held == 2u && st.rows_live == 4u, "held %u rows %u", (unsigned)st.snaps_held,
	            (unsigned)st.rows_live);
	TEST_CHECK_(st.chunks == chunks, "chunks %u, %u at snapshot 10", (unsigned)st.chunks, (unsigned)chunks);
	a2_close();
}

/* Snapshot number against 1 (back 1) or none (back 0), creating entities 10 to 29 each with 64 bytes of
   "parts". */
static size_t big_snapshot(uint8_t *buf, uint8_t number, uint8_t back)
{
	size_t n = 0u;
	uint8_t e;

	buf[n++] = 1u;
	buf[n++] = number;
	buf[n++] = back;
	buf[n++] = 0x70u;
	buf[n++] = 1u;
	buf[n++] = 0u;
	if (back != 0u) {
		buf[n++] = 0u;
	} else {
		buf[n++] = 2u;
		buf[n++] = 4u;
	}
	buf[n++] = 0u;
	for (e = 10u; e < 30u; e++) {
		buf[n++] = e == 10u ? 10u : 1u;
		buf[n++] = 0x82u; /* head bits 1 and 9: "ref" and "parts" */
		buf[n++] = 0x04u;
		buf[n++] = 2u;
		buf[n++] = 64u;
		memset(&buf[n], e, 64u);
		n += 64u;
	}
	return n;
}

/* 8.3: a snapshot the pool has no room for is dropped as if lost and its later parts discarded; one with no base
   when nothing is held is a fault. */
static void no_room_drops_as_lost(void)
{
	static uint8_t big[BODY];
	kpnp_snapdec_out out;
	kpnp_snapdec_stats st;
	kpnp_snap_num newest;
	size_t n;
	size_t taken;

	a2_open(16u, 8u, 0u, 1024u);
	take_snap1();
	kpnp_snapdec_stats_get(g_d, &st);
	taken = st.chunk_bytes;
	a2_close();
	a2_open(16u, 8u, taken, 1024u);
	take_snap1();
	n = big_snapshot(big, 2u, 1u);
	CHECK_R(feed(kpnp_span_of(big, n), &out), KPNP_OK);
	TEST_CHECK(out.diag == KPNP_DIAG_SNAP_NO_ROOM && !out.complete);
	TEST_CHECK(kpnp_snapdec_newest(g_d, &newest) && newest.v == 1u && !held(2u));
	CHECK_R(feed(SPAN(part1_last), &out), KPNP_OK);
	TEST_CHECK(out.diag == KPNP_DIAG_SNAP_DROPPED);
	n = big_snapshot(big, 3u, 0u);
	CHECK_R(feed(kpnp_span_of(big, n), &out), KPNP_OK); /* no base, but snapshot 1 is held */
	TEST_CHECK(out.diag == KPNP_DIAG_SNAP_NO_ROOM);
	check_held(1u);
	a2_close();
	a2_open(16u, 8u, 512u, 256u);
	n = big_snapshot(big, 1u, 0u);
	CHECK_R(feed(kpnp_span_of(big, n), &out), KPNP_E_CANNOT_HOLD);
	TEST_CHECK(out.diag == KPNP_DIAG_SNAP_NO_ROOM);
	CHECK_R(feed(SPAN(snap1), &out), KPNP_E_STATE);
	a2_close();
}

/* 6.2, 8.4: a body that ends after "number" is refused, even for a snapshot older than the highest seen: the
   number is read with the base, and a body that ends before a field the receiver needs is a protocol error. */
static void older_snapshot_cut_after_number(void)
{
	static const uint8_t cut[] = {1, 2};
	kpnp_span p = SPAN(cut);
	kpnp_snapdec_out out;
	uint8_t buf[8];

	a2_open(16u, 8u, 0u, 0u);
	take_snap1();
	CHECK_R(feed(chain(buf, 3u, 2u, 1u), &out), KPNP_OK);
	TEST_CHECK(out.complete);
	CHECK_R(feed(p, &out), KPNP_E_PROTOCOL);
	TEST_CHECK(out.diag == KPNP_DIAG_SNAP_BAD);
	TEST_CHECK(model_apply(1u, &p, 1u, 2u) == KREF_PROTOCOL);
	a2_close();
}

/* 8.3, 8.4: a part that comes again after its snapshot is complete, once the base it names is no longer held, is
   discarded for its base before its part number is read. */
static void repeat_after_base_released_is_no_base(void)
{
	uint8_t buf[8];
	kpnp_snapdec_out out;

	a2_open(2u, 8u, 0u, 0u);
	take_snap1();
	CHECK_R(feed(chain(buf, 2u, 1u, 1u), &out), KPNP_OK);
	CHECK_R(feed(chain(buf, 3u, 1u, 1u), &out), KPNP_OK);
	CHECK_R(feed(chain(buf, 4u, 3u, 0u), &out), KPNP_OK); /* against 1, three back: pinned while 4 is built */
	TEST_CHECK(!out.complete && held(1u));
	CHECK_R(feed(chain(buf, 4u, 3u, 3u), &out), KPNP_OK);
	TEST_CHECK(out.complete && held(4u) && !held(1u));
	CHECK_R(feed(chain(buf, 4u, 3u, 3u), &out), KPNP_OK);
	TEST_CHECK(out.diag == KPNP_DIAG_SNAP_NO_BASE);
	CHECK_R(feed(chain(buf, 4u, 1u, 3u), &out), KPNP_E_PROTOCOL); /* with its base held, the same part twice */
	TEST_CHECK(out.diag == KPNP_DIAG_SNAP_PARTS);
	a2_close();
}

/* 8.4: a part with no records between two others, the three in reverse order. */
static void empty_part_between_two(void)
{
	static const uint8_t mid[] = {1, 2, 1, 0x69, 2};
	static const uint8_t last[] = {1, 2, 1, 0x69, 5, 0x14, 0x46, 2, 0x10, 1};
	kpnp_span parts[3] = {SPAN(part0), SPAN(mid), SPAN(last)};
	kpnp_snapdec_out out;
	kpnp_snapdec_snap s;

	a2_open(16u, 8u, 0u, 0u);
	take_snap1();
	CHECK_R(feed(parts[2], &out), KPNP_OK);
	CHECK_R(feed(parts[1], &out), KPNP_OK);
	TEST_CHECK(!out.complete);
	CHECK_R(feed(parts[0], &out), KPNP_OK);
	TEST_CHECK(out.complete);
	TEST_ASSERT(model_apply(1u, parts, 3u, 2u) == KREF_OK);
	check_held(2u);
	CHECK_R(kpnp_snapdec_get(g_d, kpnp_snap_num_of(2u), &s), KPNP_OK);
	TEST_CHECK(s.count == 3u); /* 5 and 9 of the base, 20 */
	a2_close();
}

/* 8.3: a snapshot that begins frees the held snapshots it moves out of the window before its records take room:
   here one that fits only once snapshot 1 is given up. */
static void window_released_before_records(void)
{
	static uint8_t big[BODY];
	static const uint8_t small2[] = {1, 2, 0, 0x41, 1, 0, 2, 4, 0};
	kpnp_snapdec_out out;
	kpnp_snapdec_stats st;
	size_t n;
	size_t taken;

	a2_open(1u, 8u, 0u, 1024u);
	n = big_snapshot(big, 1u, 0u);
	CHECK_R(feed(kpnp_span_of(big, n), &out), KPNP_OK);
	CHECK_R(feed(SPAN(small2), &out), KPNP_OK);
	TEST_CHECK(out.complete && held(1u) && held(2u));
	kpnp_snapdec_stats_get(g_d, &st);
	taken = st.chunk_bytes;
	a2_close();
	a2_open(1u, 8u, taken + 2048u, 1024u);
	n = big_snapshot(big, 1u, 0u);
	CHECK_R(feed(kpnp_span_of(big, n), &out), KPNP_OK);
	CHECK_R(feed(SPAN(small2), &out), KPNP_OK);
	n = big_snapshot(big, 3u, 1u); /* against 2; snapshot 1 leaves the window */
	CHECK_R(feed(kpnp_span_of(big, n), &out), KPNP_OK);
	TEST_CHECK_(out.complete && out.diag == 0u, "diag %u", (unsigned)out.diag);
	TEST_CHECK(held(3u) && !held(1u));
	a2_close();
}

/* 7.4: a form 1 value that is not finite is read as zero in a registered real field that is not exact ("scale",
   "fov"), and kept as sent in an exact one ("pm.origin.x" with the exact flag); the model, which keeps the bits,
   agrees through the oracle's reading of 7.4. */
static const uint8_t class7[] = {7, 2, 12, 'M', 'Y', 'M', 'O', 'D', '_', 'p', 'l', 'a', 'y', 'e', 'r', 0, 2,
                                 11, 'p', 'm', '.', 'o', 'r', 'i', 'g', 'i', 'n', '.', 'x', 1, 0, 0, 1,
                                 3, 'f', 'o', 'v', 1, 0, 0, 0};
static const kpnp_class *g_cls7;

static const kpnp_class *class7_of(void *user, kpnp_class_id id)
{
	return id.v == 7u ? g_cls7 : kpnp_a2_class_of(user, id);
}

static void non_finite_values(void)
{
	static const uint8_t body[] = {1, 1, 0, 0x64, 1, 0, 0x0E, 0x0E, 0, 0, 0xC0, 0x7F, 0, 0, 0xC0, 0x7F, 0,
	                               9, 0x82, 0x02, 2, 0, 0, 0xC0, 0x7F};
	kpnp_span p = SPAN(body);
	kref_bytes kb = {class7, sizeof class7};
	kpnp_snapdec_out out;
	kpnp_snapdec_snap s;
	kpnp_snapdec_row row;
	kpnp_wval w[KPNP_A2_MAX_FIELDS];

	a2_open(16u, 8u, 0u, 0u);
	CHECK_R(kpnp_classdef_read(SPAN(class7), &g_a2.env, &g_class_arena, &g_cls7), KPNP_OK);
	TEST_ASSERT(g_cls7 != NULL);
	g_ctx.class_of = class7_of;
	TEST_ASSERT(kref_classdef(g_model, kb) == KREF_OK);
	CHECK_R(feed(p, &out), KPNP_OK);
	TEST_CHECK(out.complete);
	TEST_ASSERT(model_apply(0u, &p, 1u, 1u) == KREF_OK);
	check_held(1u);
	CHECK_R(kpnp_snapdec_get(g_d, kpnp_snap_num_of(1u), &s), KPNP_OK);
	CHECK_R(kpnp_snapdec_row_at(&s, 0u, &row), KPNP_OK);
	CHECK_R(kpnp_rowpack_unpack(g_cls7, row.packed, w), KPNP_OK);
	TEST_CHECK_(w[0].v == 0x7FC00000u && w[1].v == 0u, "pm.origin.x 0x%llx, fov 0x%llx",
	            (unsigned long long)w[0].v, (unsigned long long)w[1].v);
	CHECK_R(kpnp_snapdec_row_at(&s, 1u, &row), KPNP_OK);
	CHECK_R(kpnp_rowpack_unpack(g_a2.cls[1], row.packed, w), KPNP_OK);
	TEST_CHECK(row.entity.v == 9u && w[6].v == 0u);
	a2_close();
}


/* ---- a classic world ---- */

#define W_EDICTS 256u
#define W_HISTORY 4u
#define W_MAPS (W_HISTORY + 3u)
#define W_PARTS 16u
#define W_PER_PART 8u
#define W_RECORDS (2u * W_EDICTS)

typedef struct wrec {
	kpnp_record rec;
	const kpnp_class *cls;
	const kpnp_wval *start;
	kpnp_wval row[KC_MAX_FIELDS];
} wrec;

typedef struct wparts {
	uint8_t bytes[W_PARTS][BODY];
	kpnp_span part[W_PARTS];
	size_t count;
} wparts;

static uint8_t g_kblock[262144];
static kpnp_arena g_karena;
static kc_profile g_profile;
static const kpnp_class *g_kcls[KC_CLASSES];
static const kpnp_binding *g_kbind[KC_CLASSES];
static kpnp_rec_ctx g_kctx;
static wrec g_rec[W_RECORDS];
static wrec g_player;
static kpnp_wval g_base_rows[W_EDICTS][KC_MAX_FIELDS];
static wparts g_parts;
static kpnp_test_alloc g_alloc;
static kpnp_alloc_source g_src;

static const kpnp_class *kc_class_of(void *user, kpnp_class_id id)
{
	(void)user;
	return id.v >= 1u && id.v <= KC_CLASSES ? g_kcls[id.v - 1u] : NULL;
}

static kpnp_result kc_start_of(void *user, uint32_t start, kpnp_entity e, kpnp_class_id want, kpnp_class_id *cls,
                               const kpnp_wval **row)
{
	(void)user;
	(void)start;
	(void)e;
	(void)want;
	(void)cls;
	(void)row;
	return KPNP_EMPTY; /* the world sends no baselines */
}

/* The classic classes and a binding of the entity and player classes over the game's rows. */
static void kc_open(void)
{
	kpnp_arena_config cfg = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_kblock, sizeof g_kblock), NULL);
	size_t k;

	kpnp_test_arena_start(&g_karena);
	TEST_ASSERT(kpnp_arena_init(&g_karena, &cfg) == KPNP_OK);
	kc_profile_init(&g_profile);
	for (k = 0u; k < KC_CLASSES; k++) {
		kpnp_bind_elem el[KC_MAX_FIELDS];
		kpnp_bind_src src;
		size_t count;
		const kc_field *f = kc_fields(k, &count);
		size_t i;

		CHECK_R(kpnp_class_compile(&g_profile.def[k], &g_profile.env, &g_karena, &g_kcls[k]), KPNP_OK);
		memset(el, 0, sizeof el);
		for (i = 0u; i < count; i++) {
			el[i].ctype = f[i].ctype;
			el[i].scale = f[i].scale;
			el[i].offset = f[i].offset;
			el[i].capacity = f[i].capacity;
			el[i].name = g_profile.fdef[k][i].name;
		}
		memset(&src, 0, sizeof src);
		src.elems = el;
		src.count = count;
		src.row_size = g_profile.cls[k].row_size;
		CHECK_R(kpnp_bind_compile(g_kcls[k], &src, &g_karena, &g_kbind[k]), KPNP_OK);
	}
	memset(&g_kctx, 0, sizeof g_kctx);
	g_kctx.size = (uint32_t)sizeof g_kctx;
	g_kctx.max_entities = W_EDICTS;
	g_kctx.class_of = kc_class_of;
	g_kctx.start_of = kc_start_of;
}

/* A record of entity e (0: the player) of class c with row as it is now, against start (NULL: from zero, with a
   "ref"); false when there is nothing to send. */
static bool wrec_make(wrec *r, uint32_t e, const kpnp_class *c, const kpnp_wval *start)
{
	kpnp_bits head;

	memset(&r->rec, 0, sizeof r->rec);
	r->rec.size = (uint32_t)sizeof r->rec;
	r->rec.shape = e == 0u ? KPNP_SHAPE_PLAYER : KPNP_SHAPE_ENTITY;
	r->rec.entity = kpnp_entity_of(e);
	r->cls = c;
	r->start = start;
	if (start == NULL) {
		kpnp_bits_set(&r->rec.head, 1u);
		r->rec.ref = 2u * c->id.v;
	}
	CHECK_R(kpnp_record_diff(&r->rec, c, start, r->row, &head), KPNP_OK);
	if (start != NULL && kpnp_bits_highest(&head) == 0u) {
		return false;
	}
	if (start == NULL) {
		kpnp_bits_set(&head, 1u);
	}
	r->rec.head = head;
	return true;
}

/* The base's rows (snapshot bs) unpacked into g_base_rows; entity e of the base is held when cls_of[e] != 0. */
static void base_rows(const kpnp_snapdec_snap *bs, uint32_t *cls_of)
{
	size_t i;

	memset(cls_of, 0, W_EDICTS * sizeof cls_of[0]);
	for (i = 0u; bs != NULL && i <= bs->count; i++) {
		kpnp_snapdec_row row;

		CHECK_R(kpnp_snapdec_row_at(bs, i, &row), KPNP_OK);
		CHECK_R(kpnp_rowpack_unpack(kc_class_of(NULL, row.cls), row.packed, g_base_rows[row.entity.v]), KPNP_OK);
		cls_of[row.entity.v] = row.cls.v;
	}
}

/* The records of client 0's view of the world against the base bs (NULL: none), in rising entity order. */
static size_t world_records(const kc_world *w, const kpnp_snapdec_snap *bs)
{
	static uint32_t cls_of[W_EDICTS];
	kpnp_rows rows;
	kpnp_view view;
	size_t n = 0u;
	size_t k = 0u;
	uint32_t e;

	kc_world_rows(w, &rows);
	kc_world_view(w, 0u, &view);
	base_rows(bs, cls_of);
	CHECK_R(kpnp_bind_from_row(g_kbind[KC_PLAYER], view.player_row, g_player.row), KPNP_OK);
	(void)wrec_make(&g_player, 0u, g_kcls[KC_PLAYER], bs != NULL ? g_base_rows[0] : NULL); /* sent even unchanged */
	for (e = 1u; e < W_EDICTS; e++) {
		bool seen = k < view.visible_count && view.visible[k].v == e;
		wrec *r = &g_rec[n];

		k += seen ? 1u : 0u;
		if (seen) {
			CHECK_R(kpnp_bind_from_row(g_kbind[KC_ENTITY], (const uint8_t *)rows.base + e * rows.stride, r->row),
			        KPNP_OK);
			n += wrec_make(r, e, g_kcls[KC_ENTITY], cls_of[e] != 0u ? g_base_rows[e] : NULL) ? 1u : 0u;
		} else if (cls_of[e] != 0u) {
			memset(&r->rec, 0, sizeof r->rec);
			r->rec.size = (uint32_t)sizeof r->rec;
			r->rec.shape = KPNP_SHAPE_ENTITY;
			r->rec.entity = kpnp_entity_of(e);
			kpnp_bits_set(&r->rec.head, 0u);
			r->cls = NULL;
			r->start = NULL;
			n++;
		}
	}
	return n;
}

/* The snapshot written in parts of W_PER_PART records, part 0 with the player and the area bits (none when they are
   the base's). */
static void world_parts(const kc_world *w, const kpnp_snapdec_snap *bs, uint64_t number, size_t nrec)
{
	kpnp_view view;
	size_t p;

	kc_world_view(w, 0u, &view);
	g_parts.count = nrec == 0u ? 1u : (nrec + W_PER_PART - 1u) / W_PER_PART;
	TEST_ASSERT(g_parts.count <= W_PARTS);
	for (p = 0u; p < g_parts.count; p++) {
		kpnp_body_writer bw;
		kpnp_snap_head h;
		size_t i;
		bool same_vis = bs != NULL && bs->vis.n == view.vis.n && memcmp(bs->vis.p, view.vis.p, view.vis.n) == 0;

		memset(&h, 0, sizeof h);
		h.size = (uint32_t)sizeof h;
		h.level = kpnp_level_serial_of(1u);
		h.number = kpnp_snap_num_of(number);
		h.base_back = kpnp_snap_num_of(bs != NULL ? number - bs->number.v : 0u);
		h.tick = kpnp_tick_of(w->tick);
		h.pf = 2u * p;
		h.input = p == 0u ? view.input_applied : kpnp_cmd_num_of(0u);
		bw.size = (uint32_t)sizeof bw;
		CHECK_R(kpnp_body_writer_init(&bw, kpnp_mspan_of(g_parts.bytes[p], BODY)), KPNP_OK);
		CHECK_R(kpnp_snap_write_head(&bw, &h), KPNP_OK);
		if (p == 0u) {
			CHECK_R(kpnp_snap_write_player(&bw, &g_player.rec, g_player.cls, g_player.start, g_player.row), KPNP_OK);
			CHECK_R(kpnp_snap_write_vis(&bw, same_vis ? kpnp_span_of(NULL, 0u) : view.vis), KPNP_OK);
		}
		for (i = p * W_PER_PART; i < nrec && i < (p + 1u) * W_PER_PART; i++) {
			CHECK_R(kpnp_body_write_record(&bw, &g_rec[i].rec, g_rec[i].cls, g_rec[i].start, g_rec[i].row), KPNP_OK);
		}
		if (p + 1u == g_parts.count) {
			CHECK_R(kpnp_snap_mark_last(&bw), KPNP_OK);
		}
		g_parts.part[p] = kpnp_span_of(g_parts.bytes[p], bw.len);
	}
}

/* The decoder of the world's client in an arena over a counting allocator that fails its fail_at-th call. */
static kpnp_result world_decoder(size_t fail_at, kpnp_snapdec **d)
{
	kpnp_arena_config ac;
	kpnp_snapdec_config cfg;

	kpnp_test_alloc_init(&g_alloc, fail_at, 0u);
	kpnp_alloc_source_init(&g_src, &g_alloc.port);
	ac = kpnp_test_arena_config((size_t)8 << 20, 0u, kpnp_mspan_of(NULL, 0u), &g_src.source);
	kpnp_test_arena_start(&g_arena);
	TEST_ASSERT(kpnp_arena_init(&g_arena, &ac) == KPNP_OK);
	memset(&cfg, 0, sizeof cfg);
	cfg.level = kpnp_level_serial_of(1u);
	cfg.max_entities = W_EDICTS;
	cfg.history = W_HISTORY;
	cfg.max_parts = W_PARTS;
	cfg.chunk_bytes = 4096u;
	return kpnp_snapdec_create(&g_arena, &cfg, d);
}

/* What a world run compares, when it does: the model and its maps by snapshot number. */
typedef struct wcheck {
	kref_model *model;
	kref_map *maps[W_MAPS];
	kref_map *wire;
} wcheck;

static void world_compare(wcheck *c, const kc_world *w, uint64_t number, uint64_t base)
{
	kref_bytes kb[W_PARTS];
	kpnp_snapdec_snap s;
	char why[WHY] = "";
	kref_map *out = c->maps[number % W_MAPS];
	size_t i;

	for (i = 0u; i < g_parts.count; i++) {
		kb[i].p = g_parts.part[i].p;
		kb[i].n = g_parts.part[i].n;
	}
	TEST_ASSERT(kref_snap_apply(c->model, base != 0u ? c->maps[base % W_MAPS] : NULL, kb, g_parts.count, out) ==
	            KREF_OK);
	CHECK_R(kpnp_snapdec_get(g_d, kpnp_snap_num_of(number), &s), KPNP_OK);
	TEST_CHECK_(sdo_snap_matches(&s, &g_kctx, out, why, sizeof why), "snapshot %u: %s", (unsigned)number, why);
	TEST_ASSERT(kc_client_wire(w, &g_profile, 0u, c->wire) == KREF_OK);
	c->wire->number = number;
	TEST_CHECK_(sdo_snap_matches(&s, &g_kctx, c->wire, why, sizeof why), "snapshot %u from the world: %s",
	            (unsigned)number, why);
}

/* Delivers the parts shuffled, losing one now and then; KPNP_OK or the first other result. */
static kpnp_result world_deliver(kpnp_test_rand *rng, bool *complete)
{
	size_t order[W_PARTS];
	size_t i;
	bool lose = (kpnp_test_rand_next(rng) % 8u) == 0u;
	size_t lost = (size_t)(kpnp_test_rand_next(rng) % g_parts.count);

	memset(order, 0, sizeof order);
	for (i = 0u; i < g_parts.count && i < W_PARTS; i++) {
		order[i] = i;
	}
	for (i = g_parts.count; i > 1u; i--) {
		size_t j = (size_t)(kpnp_test_rand_next(rng) % i);
		size_t t = order[i - 1u];

		order[i - 1u] = order[j];
		order[j] = t;
	}
	*complete = false;
	for (i = 0u; i < g_parts.count; i++) {
		kpnp_snapdec_out out;
		kpnp_result r;

		if (lose && order[i] == lost) {
			continue;
		}
		r = kpnp_snapdec_part(g_d, &g_kctx, g_parts.part[order[i]], &out);
		if (r != KPNP_OK) {
			return r;
		}
		*complete = *complete || out.complete;
	}
	TEST_CHECK(*complete == !lose || g_alloc.fail_at != 0u);
	return KPNP_OK;
}

/* snaps snapshots of a seeded world, each against the newest held (none every tenth); compared with the model
   when c is given. KPNP_OK, or the first other result of the decoder. */
static kpnp_result world_run(size_t fail_at, unsigned snaps, wcheck *c)
{
	kc_world_config wc = {0x5EED0505u, 1u, 90u, 60u, W_EDICTS, {0}};
	kc_world *w = kc_world_create(&wc);
	kpnp_test_rand rng = kpnp_test_rand_seed(0xB0A7u);
	kpnp_result r;
	unsigned n;

	TEST_ASSERT(w != NULL);
	r = world_decoder(fail_at, &g_d);
	for (n = 1u; r == KPNP_OK && n <= snaps; n++) {
		kpnp_snapdec_snap bs;
		kpnp_snap_num newest = kpnp_snap_num_of(0u);
		bool has_base = n % 10u != 1u && kpnp_snapdec_newest(g_d, &newest) && n - newest.v <= W_HISTORY;
		bool complete;
		size_t nrec;

		kc_world_step(w);
		if (has_base) {
			CHECK_R(kpnp_snapdec_get(g_d, newest, &bs), KPNP_OK);
		}
		nrec = world_records(w, has_base ? &bs : NULL);
		world_parts(w, has_base ? &bs : NULL, n, nrec);
		r = world_deliver(&rng, &complete);
		if (r == KPNP_OK && complete && c != NULL) {
			world_compare(c, w, n, has_base ? bs.number.v : 0u);
		}
	}
	kc_world_destroy(w);
	return r;
}

static void world_close(void)
{
	kpnp_arena_release(&g_arena);
	TEST_CHECK_(g_alloc.live_blocks == 0u && g_alloc.misuse == 0u, "live %u, misuse 0x%x",
	            (unsigned)g_alloc.live_blocks, (unsigned)g_alloc.misuse);
	(void)kpnp_test_alloc_drain(&g_alloc);
	g_d = NULL;
}

/* A seeded classic world, written into parts by the codec's writers, delivered shuffled with loss: every snapshot
   made complete is the model's reading of the same parts and the model's view of the world. */
static void classic_world_against_the_reference(void)
{
	wcheck c;
	size_t i;

	kc_open();
	c.model = kref_model_create(W_EDICTS, KC_MAX_FIELDS);
	c.wire = kref_map_create(W_EDICTS, KC_MAX_FIELDS, W_EDICTS * 2u * GS_BYTES_CAP + 64u);
	TEST_ASSERT(c.model != NULL && c.wire != NULL);
	TEST_ASSERT(kc_ref_level(&g_profile, c.model, 1u) == KREF_OK);
	for (i = 0u; i < W_MAPS; i++) {
		c.maps[i] = kref_map_create(W_EDICTS, KC_MAX_FIELDS, W_EDICTS * 2u * GS_BYTES_CAP + 64u);
		TEST_ASSERT(c.maps[i] != NULL);
	}
	CHECK_R(world_run(0u, 60u, &c), KPNP_OK);
	world_close();
	for (i = 0u; i < W_MAPS; i++) {
		kref_map_destroy(c.maps[i]);
	}
	kref_map_destroy(c.wire);
	kref_model_destroy(c.model);
	kpnp_arena_release(&g_karena);
}

/* Every allocation of a world run fails in turn: the decoder is refused at create, or gives a snapshot up for
   room, or ends with KPNP_E_CANNOT_HOLD; nothing leaks and nothing is misused. */
static void allocation_sweep(void)
{
	size_t calls;
	size_t fail_at;

	kc_open();
	CHECK_R(world_run(0u, 15u, NULL), KPNP_OK);
	calls = g_alloc.calls;
	world_close();
	for (fail_at = 1u; fail_at <= calls + 1u; fail_at++) {
		kpnp_result r = world_run(fail_at, 15u, NULL);

		TEST_CHECK_(r == KPNP_OK || r == KPNP_E_NOMEM || r == KPNP_E_CANNOT_HOLD, "fail at %u: %s",
		            (unsigned)fail_at, kpnp_result_name(r));
		world_close();
	}
	kpnp_arena_release(&g_karena);
}

TEST_LIST = {
	{"create_refusals", create_refusals},
	{"a2_snapshots_match_the_reference", a2_snapshots_match_the_reference},
	{"record_errors_refused_with_the_reference", record_errors_refused_with_the_reference},
	{"part_errors_refused_with_the_reference", part_errors_refused_with_the_reference},
	{"discards_have_no_effect", discards_have_no_effect},
	{"newer_part_gives_up_incomplete", newer_part_gives_up_incomplete},
	{"history_window", history_window},
	{"pool_shares_and_releases", pool_shares_and_releases},
	{"no_room_drops_as_lost", no_room_drops_as_lost},
	{"older_snapshot_cut_after_number", older_snapshot_cut_after_number},
	{"repeat_after_base_released_is_no_base", repeat_after_base_released_is_no_base},
	{"empty_part_between_two", empty_part_between_two},
	{"window_released_before_records", window_released_before_records},
	{"non_finite_values", non_finite_values},
	{"classic_world_against_the_reference", classic_world_against_the_reference},
	{"allocation_sweep", allocation_sweep},
	{NULL, NULL}
};
