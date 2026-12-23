/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.refmodel: the reference model of kpnp_test_refmodel.h. Applied to the declarations, the baseline and the
   snapshots of RFC Appendix A.2 it gives the maps the appendix describes; it refuses each protocol error of
   Sections 7.2, 7.3, 8.1, 8.2, 8.4 and 8.5 that a hand-made body breaks; it discards a SNAP whose base it is not
   given and a snapshot with a part missing; it keeps "event" out of an entity's state (16); and it gives the wire
   value of a row's member by the steps of 14.3. The bytes are the appendix's, copied from the RFC text, or written
   by hand from the sections named; nothing here comes from the library. */

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "acutest.h"
#include "kpnp_test_count.h"
#include "kpnp_test_hex.h"
#include "kpnp_test_refmodel.h"

#define MAX_ENTITIES 32u
#define MAX_FIELDS 16u
#define POOL 4096u
#define HEX_ROOM 256u

/* Hex with spaces as bytes; each call has a buffer of its own among eight, so a test can hold several at once. */
static kref_bytes hx(const char *text)
{
	static uint8_t buf[8][HEX_ROOM];
	static unsigned next;
	uint8_t *out = buf[next++ % 8u];
	kref_bytes b = {out, 0u};
	size_t i;

	for (i = 0u; text[i] != '\0'; i++) {
		int hi;
		int lo;

		if (text[i] == ' ') {
			continue;
		}
		hi = kpnp_test_hex_value((unsigned char)text[i]);
		lo = kpnp_test_hex_value((unsigned char)text[i + 1u]);
		TEST_ASSERT_(hi >= 0 && lo >= 0 && b.n < HEX_ROOM, "hex at %u", (unsigned)i);
		out[b.n++] = (uint8_t)(hi * 16 + lo);
		i++;
	}
	return b;
}

/* ---- A.2 ---- */

static const char *const a2_classdef[] = {
	"01 01 09 6B 70 2E 65 6E 74 69 74 79 00 08"
	"08 6F 72 69 67 69 6E 2E 78 00 02 08 00"
	"08 6F 72 69 67 69 6E 2E 79 00 02 08 00"
	"08 6F 72 69 67 69 6E 2E 7A 00 02 08 00"
	"08 61 6E 67 6C 65 73 2E 79 00 03 10 00"
	"0A 6D 6F 64 65 6C 69 6E 64 65 78 00 04 01 00"
	"05 66 72 61 6D 65 00 00 00 00"
	"05 73 63 61 6C 65 01 00 00 00"
	"05 70 61 72 74 73 02 00 40 00",
	"02 02 09 6B 70 2E 70 6C 61 79 65 72 00 05"
	"0B 70 6D 2E 6F 72 69 67 69 6E 2E 78 00 02 08 01"
	"0B 70 6D 2E 6F 72 69 67 69 6E 2E 79 00 02 08 01"
	"0B 70 6D 2E 6F 72 69 67 69 6E 2E 7A 00 02 08 01"
	"0C 76 69 65 77 61 6E 67 6C 65 73 2E 79 00 03 10 00"
	"03 66 6F 76 00 00 00 00",
	"03 03 08 6B 70 2E 73 6F 75 6E 64 00 05"
	"05 69 6E 64 65 78 00 04 02 00"
	"06 65 6E 74 69 74 79 00 05 00 00"
	"07 63 68 61 6E 6E 65 6C 00 00 00 00"
	"06 76 6F 6C 75 6D 65 00 01 FF 01 00"
	"0B 61 74 74 65 6E 75 61 74 69 6F 6E 00 01 40 00",
	"04 04 0A 6B 70 2E 75 73 65 72 63 6D 64 00 04"
	"04 6D 73 65 63 00 00 00 01"
	"07 62 75 74 74 6F 6E 73 00 00 00 01"
	"08 61 6E 67 6C 65 73 2E 79 00 03 10 01"
	"0B 66 6F 72 77 61 72 64 6D 6F 76 65 00 01 00 01",
	"05 05 0B 4D 59 4D 4F 44 5F 68 65 6C 6C 6F 02 02"
	"0D 4D 59 4D 4F 44 5F 76 65 72 73 69 6F 6E 00 00 00 00"
	"0A 4D 59 4D 4F 44 5F 64 61 74 61 02 00 10 00",
	"06 01 0C 4D 59 4D 4F 44 5F 65 6E 74 69 74 79 00 07"
	"08 6F 72 69 67 69 6E 2E 78 00 02 08 00"
	"08 6F 72 69 67 69 6E 2E 79 00 02 08 00"
	"08 6F 72 69 67 69 6E 2E 7A 00 02 08 00"
	"08 61 6E 67 6C 65 73 2E 79 00 03 10 00"
	"0A 6D 6F 64 65 6C 69 6E 64 65 78 00 04 01 00"
	"05 73 63 61 6C 65 01 00 00 00"
	"05 66 72 61 6D 65 00 00 00 00",
};

#define A2_TABLEDEF1 "01 09 6B 70 2E 6D 6F 64 65 6C 73 08 3F"
#define A2_TABLEDEF2 "02 09 6B 70 2E 73 6F 75 6E 64 73 08 3F"
#define A2_BASELINE "05 01 5C C0 0C 50 C0 01 01"
#define A2_SNAP1 \
	"01 01 00 64 01  00  7E 04 C0 0C 50 C0 01 80 80 02 5A  02 03 00" \
	"05 86 01 03 08 1F" \
	"04 CE 02 02 80 19 A0 01 02 00 00 C0 3F"
#define A2_SNAP2 "01 02 01 69 01  01  04 10  00  05 01  07 C6 01 02 30 03 01"
#define A2_SNAP3_PART0 "01 03 01 6E 00  02  00  00  09 20 80 01"
#define A2_SNAP3_PART1 "01 03 01 6E 03  14 46 02 10 01"

static kref_model *g_m;
static kref_map *g_map[4];

/* A model at level 1 with A.2's tables, classes 1 to 6 and baseline; four empty maps. */
static void a2_setup(void)
{
	size_t i;

	g_m = kref_model_create(MAX_ENTITIES, MAX_FIELDS);
	TEST_ASSERT(g_m != NULL);
	kref_level(g_m, 1u);
	TEST_ASSERT(kref_tabledef(g_m, hx(A2_TABLEDEF1)) == KREF_OK);
	TEST_ASSERT(kref_tabledef(g_m, hx(A2_TABLEDEF2)) == KREF_OK);
	for (i = 0u; i < COUNT_OF(a2_classdef); i++) {
		TEST_ASSERT_(kref_classdef(g_m, hx(a2_classdef[i])) == KREF_OK, "class %u: %s", (unsigned)i + 1u,
		             g_m->why);
	}
	TEST_ASSERT_(kref_baseline(g_m, hx(A2_BASELINE)) == KREF_OK, "%s", g_m->why);
	for (i = 0u; i < COUNT_OF(g_map); i++) {
		g_map[i] = kref_map_create(MAX_ENTITIES, MAX_FIELDS, POOL);
		TEST_ASSERT(g_map[i] != NULL);
	}
}

static void a2_teardown(void)
{
	size_t i;

	for (i = 0u; i < COUNT_OF(g_map); i++) {
		kref_map_destroy(g_map[i]);
		g_map[i] = NULL;
	}
	kref_model_destroy(g_m);
	g_m = NULL;
}

static kref_result apply1(const kref_map *base, const char *body, kref_map *out)
{
	kref_bytes b = hx(body);

	return kref_snap_apply(g_m, base, &b, 1u, out);
}

/* The entity e of map m is held as class cls with the n values given (the other fields zero, no bytes). */
static void expect_row(const kref_map *m, uint32_t e, uint32_t cls, const uint64_t *v, size_t n)
{
	const kref_class *c = kref_class_of(g_m, cls);
	uint32_t f;

	TEST_ASSERT_(kref_map_get(m, e, 0u) != NULL && m->cls[e] == cls, "entity %u held as class %u", (unsigned)e,
	             (unsigned)cls);
	TEST_ASSERT(c != NULL);
	for (f = 0u; f < c->field_count; f++) {
		const kref_val *x = kref_map_get(m, e, f);
		uint64_t want = f < n ? v[f] : 0u;

		TEST_CHECK_(x->v == want && x->len == 0u, "entity %u field %u: %llu, want %llu", (unsigned)e, (unsigned)f,
		            (unsigned long long)x->v, (unsigned long long)want);
	}
}

static void expect_vis(const kref_map *m, const char *hex)
{
	kref_bytes want = hx(hex);
	kref_bytes got = kref_map_vis(m);

	TEST_CHECK(!m->vis_all && got.n == want.n && memcmp(got.p, want.p, want.n) == 0);
}

/* A.2's player record of snapshots 2 and 3: origin 808, 40, 96, viewangles.y a quarter turn, fov 90. */
static const uint64_t player_later[] = {808u, 40u, 96u, 16384u, 90u};
/* entity 9 of snapshot 1: origin.x 1600, origin.y 80, modelindex 2, scale 1.5 (binary32 3FC00000) */
static const uint64_t entity9[] = {1600u, 80u, 0u, 0u, 2u, 0u, 0x3FC00000u};
/* entity 12 of snapshot 2: origin.x 24, modelindex 3, frame 1 */
static const uint64_t entity12[] = {24u, 0u, 0u, 0u, 3u, 1u};

/* A.2: the declarations, then snapshot 1 with no base: the player from zero, entity 5 from its baseline, entity 9
   from zero. */
static void a2_snapshot1(void)
{
	static const uint64_t player[] = {800u, 40u, 96u, 16384u, 90u};
	static const uint64_t entity5[] = {804u, 40u, 96u, 0u, 1u, 31u};
	kref_bytes b;

	a2_setup();
	b = hx(A2_SNAP1);
	TEST_ASSERT_(kref_snap_apply(g_m, NULL, &b, 1u, g_map[0]) == KREF_OK, "%s", g_m->why);
	TEST_CHECK(g_map[0]->level == 1u && g_map[0]->number == 1u && g_map[0]->base == 0u && g_map[0]->tick == 100u &&
	           g_map[0]->input == 0u);
	expect_row(g_map[0], 0u, 2u, player, COUNT_OF(player));
	expect_row(g_map[0], 5u, 1u, entity5, COUNT_OF(entity5));
	expect_row(g_map[0], 9u, 1u, entity9, COUNT_OF(entity9));
	TEST_CHECK(kref_map_get(g_map[0], 12u, 0u) == NULL && kref_map_get(g_map[0], 1u, 0u) == NULL);
	expect_vis(g_map[0], "03 00");
	a2_teardown();
}

/* A.2: snapshot 2 over snapshot 1: the player moved, the area bits of the base, entity 5 removed, entity 12
   created, entity 9 as the base has it. */
static void a2_snapshot2(void)
{
	a2_setup();
	TEST_ASSERT(apply1(NULL, A2_SNAP1, g_map[0]) == KREF_OK);
	TEST_ASSERT_(apply1(g_map[0], A2_SNAP2, g_map[1]) == KREF_OK, "%s", g_m->why);
	TEST_CHECK(g_map[1]->number == 2u && g_map[1]->base == 1u && g_map[1]->tick == 105u && g_map[1]->input == 1u);
	expect_row(g_map[1], 0u, 2u, player_later, COUNT_OF(player_later));
	TEST_CHECK(kref_map_get(g_map[1], 5u, 0u) == NULL);
	expect_row(g_map[1], 9u, 1u, entity9, COUNT_OF(entity9));
	expect_row(g_map[1], 12u, 1u, entity12, COUNT_OF(entity12));
	expect_vis(g_map[1], "03 00");
	a2_teardown();
}

static void expect_snapshot3(const kref_map *m)
{
	static const uint64_t e9[] = {1600u, 80u, 0u, 64u, 2u, 0u, 0x3FC00000u};
	static const uint64_t e20[] = {8u, 0u, 0u, 0u, 1u};

	TEST_CHECK(m->number == 3u && m->tick == 110u && m->input == 2u);
	expect_row(m, 0u, 2u, player_later, COUNT_OF(player_later));
	expect_row(m, 9u, 1u, e9, COUNT_OF(e9));
	expect_row(m, 12u, 1u, entity12, COUNT_OF(entity12));
	expect_row(m, 20u, 1u, e20, COUNT_OF(e20));
	expect_vis(m, "03 00");
}

/* A.2: snapshot 3 in two parts over snapshot 2: complete in either order; one part alone is not a snapshot. */
static void a2_snapshot3_parts(void)
{
	kref_bytes p[2];
	kref_bytes q[2];

	a2_setup();
	TEST_ASSERT(apply1(NULL, A2_SNAP1, g_map[0]) == KREF_OK);
	TEST_ASSERT(apply1(g_map[0], A2_SNAP2, g_map[1]) == KREF_OK);
	p[0] = hx(A2_SNAP3_PART0);
	p[1] = hx(A2_SNAP3_PART1);
	q[0] = p[1];
	q[1] = p[0];
	TEST_ASSERT_(kref_snap_apply(g_m, g_map[1], p, 2u, g_map[2]) == KREF_OK, "%s", g_m->why);
	expect_snapshot3(g_map[2]);
	TEST_ASSERT_(kref_snap_apply(g_m, g_map[1], q, 2u, g_map[3]) == KREF_OK, "%s", g_m->why);
	expect_snapshot3(g_map[3]);
	TEST_CHECK(kref_map_equal(g_m, g_map[2], g_map[3], NULL, 0u));
	TEST_CHECK(kref_snap_apply(g_m, g_map[1], &p[0], 1u, g_map[2]) == KREF_INCOMPLETE);
	TEST_CHECK(kref_snap_apply(g_m, g_map[1], &p[1], 1u, g_map[2]) == KREF_INCOMPLETE);
	a2_teardown();
}

/* A.2's entity record on its own: entity 7 of class 6, after a record for entity 5, moved 1.5 units along x and at
   frame 31. The base is a snapshot with no base that creates entities 5 and 7 of class 6 from zero. */
static void a2_record_class6(void)
{
	static const uint64_t e7[] = {12u, 0u, 0u, 0u, 0u, 0u, 31u};

	a2_setup();
	TEST_ASSERT_(apply1(NULL, "01 0A 00 6E 01  00  02 04  00  05 02 0C  02 02 0C", g_map[0]) == KREF_OK, "%s",
	             g_m->why);
	TEST_CHECK(g_map[0]->vis_all);
	TEST_ASSERT_(apply1(g_map[0], "01 0B 01 6F 01  00  00  00  05 00  02 84 02 18 1F", g_map[1]) == KREF_OK, "%s",
	             g_m->why);
	expect_row(g_map[1], 5u, 6u, NULL, 0u);
	expect_row(g_map[1], 7u, 6u, e7, COUNT_OF(e7));
	TEST_CHECK(g_map[1]->vis_all);
	a2_teardown();
}

/* ---- protocol errors ---- */

typedef struct bad {
	const char *what;
	const char *section; /* the section the model names for the rule */
	bool over_snapshot1; /* applied over A.2's snapshot 1, else with no base */
	const char *body;
} bad;

/* 8.2's list, each broken once; 8.1's SNAP numbered 0 and 7.6's entity number at or above max_entities (32). */
static const bad bad_records[] = {
	{"head bit 0 together with another bit", "8.2:", true, "01 02 01 69 01 01 00 00 05 05"},
	{"head bit 0 in a player record", "8.2:", true, "01 02 01 69 01 01 01 00"},
	{"a head bit beyond the fields of the class", "8.2:", true, "01 02 01 69 01 01 80 01"},
	{"an entity record of a player class", "8.2:", false, "01 01 00 64 01 00 02 04 00 05 02 04"},
	{"an entity record of a class not declared", "8.2:", false, "01 01 00 64 01 00 02 04 00 05 02 12"},
	{"a ref to a baseline not held for that entity", "8.2:", false, "01 01 00 64 01 00 02 04 00 09 02 03"},
	{"a ref to a baseline not held for that class", "8.2:", false, "01 01 00 64 01 00 02 04 00 05 02 0D"},
	{"a player record's ref to a baseline", "8.2:", false, "01 01 00 64 01 00 02 05 00"},
	{"a step of zero first", "8.2:", false, "01 01 00 64 01 00 02 04 00 00 02 02"},
	{"a step of zero later", "8.2:", false, "01 01 00 64 01 00 02 04 00 05 02 02 00 02 02"},
	{"a record without head bit 1 for an entity the base does not hold", "8.2:", true,
	 "01 02 01 69 01 01 00 00 07 00"},
	{"a removal for an entity the base does not hold", "8.2:", true, "01 02 01 69 01 01 00 00 07 01"},
	{"a removal in a snapshot with no base", "8.2:", false, "01 01 00 64 01 00 02 04 00 05 01"},
	{"a player record without head bit 1 and no base", "8.2:", false, "01 01 00 64 01 00 00 00"},
	{"a SNAP numbered 0", "8.1:", false, "01 00 00 64 01 00 02 04 00"},
	{"an entity number at max_entities", "7.6:", false, "01 01 00 64 01 00 02 04 00 20 02 02"},
	{"an index at the table's entries", "7.3:", false, "01 01 00 64 01 00 02 04 00 05 42 02 08"},
	{"a record cut short", "6.1:", false, "01 01 00 64 01 00 02 04 00 05 06 02"},
	{"a varint that is not the shortest", "6.1:", false, "01 01 00 64 01 00 02 04 00 85 00 02 02"},
};

/* 7.3: entity 5 created from zero with "parts" (field 7, greatest length 64) of n zero bytes. */
static kref_result long_parts(uint8_t n)
{
	uint8_t body[HEX_ROOM];
	kref_bytes head = hx("01 01 00 64 01 00 02 04 00 05 82 04 02");
	kref_bytes b = {body, head.n + 1u + n};

	memcpy(body, head.p, head.n);
	body[head.n] = n;
	memset(body + head.n + 1u, 0, n);
	return kref_snap_apply(g_m, NULL, &b, 1u, g_map[1]);
}

static void record_errors(void)
{
	size_t i;

	a2_setup();
	TEST_ASSERT(apply1(NULL, A2_SNAP1, g_map[0]) == KREF_OK);
	for (i = 0u; i < COUNT_OF(bad_records); i++) {
		const bad *b = &bad_records[i];
		kref_result r = apply1(b->over_snapshot1 ? g_map[0] : NULL, b->body, g_map[1]);

		TEST_CHECK_(r == KREF_PROTOCOL && strncmp(g_m->why, b->section, strlen(b->section)) == 0, "%s: %d", b->what,
		            (int)r);
		TEST_MSG("model: %s", g_m->why);
	}
	TEST_CHECK(long_parts(65u) == KREF_PROTOCOL);
	TEST_CHECK(long_parts(64u) == KREF_OK);
	a2_teardown();
}

/* 8.3: a SNAP whose base is not the map given is discarded, and so is one of another level; 8.4: parts that do not
   belong together are a protocol error. */
static void base_and_parts(void)
{
	kref_bytes p[3];

	a2_setup();
	TEST_ASSERT(apply1(NULL, A2_SNAP1, g_map[0]) == KREF_OK);
	TEST_CHECK(apply1(NULL, A2_SNAP2, g_map[1]) == KREF_NOT_HELD);
	TEST_CHECK(apply1(g_map[0], "01 02 02 69 01 01 00 00", g_map[1]) == KREF_NOT_HELD);
	TEST_CHECK(apply1(g_map[0], "01 03 01 69 01 01 00 00", g_map[1]) == KREF_NOT_HELD);
	TEST_CHECK(apply1(g_map[0], "02 02 01 69 01 01 00 00", g_map[1]) == KREF_NOT_HELD);
	/* 6.5: a SNAP of another level is not read beyond its serial: a number 0, or a body cut after the number */
	TEST_CHECK(apply1(g_map[0], "02 00 00 69 01 01 00 00", g_map[1]) == KREF_NOT_HELD);
	TEST_CHECK(apply1(g_map[0], "02 02", g_map[1]) == KREF_NOT_HELD);
	TEST_ASSERT(apply1(g_map[0], A2_SNAP2, g_map[1]) == KREF_OK);
	/* 8.3: two parts with one part number, over a base not held, are discarded before they are compared; over the
	   base they name, they are judged */
	p[0] = hx(A2_SNAP3_PART0);
	p[1] = p[0];
	TEST_CHECK(kref_snap_apply(g_m, g_map[0], p, 2u, g_map[2]) == KREF_NOT_HELD);
	TEST_CHECK(kref_snap_apply(g_m, NULL, p, 2u, g_map[2]) == KREF_NOT_HELD);
	TEST_CHECK(kref_snap_apply(g_m, g_map[1], p, 2u, g_map[2]) == KREF_PROTOCOL);
	p[1] = hx("01 03 01 6F 03  14 46 02 10 01");
	TEST_CHECK(kref_snap_apply(g_m, g_map[1], p, 2u, g_map[2]) == KREF_PROTOCOL);
	p[1] = hx(A2_SNAP3_PART1);
	p[2] = hx("01 03 01 6E 04  15 46 02 10 01");
	TEST_CHECK(kref_snap_apply(g_m, g_map[1], p, 3u, g_map[2]) == KREF_PROTOCOL);
	p[1] = hx("01 03 01 6E 03  08 46 02 10 01");
	TEST_CHECK(kref_snap_apply(g_m, g_map[1], p, 2u, g_map[2]) == KREF_PROTOCOL);
	a2_teardown();
}

/* 7.2, 7.3, 7.5, 8.5: declarations and baselines that break a rule. */
static void declaration_errors(void)
{
	static const char *const bad_classdefs[] = {
		"01 01 03 61 62 63 00 00",          /* class number declared twice */
		"07 01 09 6B 70 2E 65 6E 74 69 74 79 00 00", /* name declared twice */
		"07 04 01 71 00 00",                /* a second class of kind 4 */
		"07 05 01 71 00 00",                /* kind 5 with rate 0 */
		"00 01 01 71 00 00",                /* class number 0 */
		"07 01 01 71 00 01 01 61 00 03 07 00", /* bits 7 */
		"07 01 01 71 00 01 01 61 00 04 09 00", /* a table not declared */
		"07 01 01 71 00 01 01 61 03 00 00 00", /* form 3 */
		"07 01 01 71 00 02 01 61 00 00 00 00 01 61 00 00 00 00", /* two fields named a */
		"07 01 01 71 00 80 02",             /* 256 fields */
		"07 01 01 31 00 00",                /* a name that begins with a digit */
	};
	static const char *const bad_baselines[] = {
		"05 01 00",       /* a second baseline for entity 5 */
		"00 01 00",       /* entity 0 */
		"20 01 00",       /* entity 32, at max_entities */
		"06 02 00",       /* a class of kind 2 */
		"06 01 02 02",    /* head bit 1 */
		"06 01 00 00",    /* 6.2: a byte after the record */
	};
	size_t i;

	a2_setup();
	for (i = 0u; i < COUNT_OF(bad_classdefs); i++) {
		TEST_CHECK_(kref_classdef(g_m, hx(bad_classdefs[i])) == KREF_PROTOCOL, "classdef %u", (unsigned)i);
	}
	TEST_CHECK(kref_tabledef(g_m, hx(A2_TABLEDEF1)) == KREF_PROTOCOL);
	TEST_CHECK(kref_tabledef(g_m, hx("00 01 71 01 01")) == KREF_PROTOCOL);
	for (i = 0u; i < COUNT_OF(bad_baselines); i++) {
		TEST_CHECK_(kref_baseline(g_m, hx(bad_baselines[i])) == KREF_PROTOCOL, "baseline %u", (unsigned)i);
	}
	TEST_CHECK(g_m->class_count == COUNT_OF(a2_classdef) && g_m->table_count == 2u && !g_m->baselines->held[6]);
	kref_level(g_m, 2u);
	TEST_CHECK(g_m->class_count == 0u && g_m->table_count == 0u && !g_m->baselines->held[5]);
	a2_teardown();
}

/* 16: "event" of an entity class has the start value zero in every record, and zero in an entity without a record;
   in a player class the name is not registered and its value is state. */
static void event_not_state(void)
{
	kref_class c;

	a2_setup();
	memset(&c, 0, sizeof c);
	c.number = 7u;
	c.kind = 1u;
	c.field_count = 2u;
	(void)snprintf(c.name, sizeof c.name, "MYMOD_thing");
	(void)snprintf(c.field[0].name, sizeof c.field[0].name, "frame");
	(void)snprintf(c.field[1].name, sizeof c.field[1].name, "event");
	TEST_ASSERT(kref_class_add(g_m, &c) == KREF_OK);
	c.number = 8u;
	c.kind = 2u;
	(void)snprintf(c.name, sizeof c.name, "MYMOD_view");
	TEST_ASSERT(kref_class_add(g_m, &c) == KREF_OK);
	/* no base: the player (class 8) and entities 3 and 4 (class 7), each with frame 1 and event 5 */
	TEST_ASSERT_(apply1(NULL, "01 0A 00 01 01 00 0E 10 01 05 00 03 0E 0E 01 05 01 0E 0E 01 05", g_map[0]) ==
	                 KREF_OK,
	             "%s", g_m->why);
	TEST_CHECK(kref_map_get(g_map[0], 3u, 1u)->v == 5u && kref_map_get(g_map[0], 0u, 1u)->v == 5u);
	/* over it: entity 3's frame changes, entity 4 has no record, the player has nothing */
	TEST_ASSERT_(apply1(g_map[0], "01 0B 01 02 01 00 00 00 03 04 02", g_map[1]) == KREF_OK, "%s", g_m->why);
	TEST_CHECK(kref_map_get(g_map[1], 3u, 0u)->v == 2u && kref_map_get(g_map[1], 3u, 1u)->v == 0u);
	TEST_CHECK(kref_map_get(g_map[1], 4u, 0u)->v == 1u && kref_map_get(g_map[1], 4u, 1u)->v == 0u);
	TEST_CHECK(kref_map_get(g_map[1], 0u, 1u)->v == 5u);
	a2_teardown();
}

/* A chain of 100 snapshots, each over the one before, each changing the 64 bytes of entity 5's "parts": a map's pool
   holds what the map holds, not what the chain has sent (64 * 100 bytes would not fit its 4096). */
static void chain_pool(void)
{
	uint8_t body[HEX_ROOM];
	kref_bytes b = {body, 0u};
	kref_bytes head;
	uint8_t n;

	a2_setup();
	head = hx("01 01 00 64 01 00 02 04 00 05 82 04 02 40");
	memcpy(body, head.p, head.n);
	memset(body + head.n, 0xAB, 64u);
	b.n = head.n + 64u;
	TEST_ASSERT_(kref_snap_apply(g_m, NULL, &b, 1u, g_map[0]) == KREF_OK, "%s", g_m->why);
	for (n = 2u; n <= 101u; n++) {
		kref_bytes rec = hx("01 00 01 64 01 00 00 00 05 80 04 40");

		memcpy(body, rec.p, rec.n);
		body[1] = n;
		memset(body + rec.n, n, 64u);
		b.n = rec.n + 64u;
		TEST_ASSERT_(kref_snap_apply(g_m, g_map[n % 2u], &b, 1u, g_map[(n + 1u) % 2u]) == KREF_OK, "%u: %s",
		             (unsigned)n, g_m->why);
	}
	b = kref_map_bytes(g_map[0], kref_map_get(g_map[0], 5u, 7u));
	TEST_CHECK(g_map[0]->number == 101u && b.n == 64u && b.p[0] == 101u && b.p[63] == 101u);
	TEST_CHECK(g_map[0]->pool_used < 4u * 64u);
	a2_teardown();
}

/* An entity map of A.2's classes with one record, entity 5 created from zero: head, ref 02 and values in hex. */
static kref_result one_record(const char *head_and_values)
{
	uint8_t body[HEX_ROOM];
	kref_bytes pre = hx("01 01 00 64 01 00 02 04 00 05");
	kref_bytes rec = hx(head_and_values);
	kref_bytes b = {body, pre.n + rec.n};

	memcpy(body, pre.p, pre.n);
	memcpy(body + pre.n, rec.p, rec.n);
	return kref_snap_apply(g_m, NULL, &b, 1u, g_map[1]);
}

/* In hex, a head of groups + 2 bytes: 82, groups bytes 80, then 40, so bits 1 and 7 * (groups + 1) + 6; then ref 02. */
static void head_of(char *out, size_t groups)
{
	size_t i;

	memcpy(out, "82", 3u);
	for (i = 0u; i < groups; i++) {
		memcpy(out + 2u + 2u * i, "80", 3u);
	}
	memcpy(out + 2u + 2u * groups, "40 02", 6u);
}

static bool why_is(const char *section)
{
	return g_m->why != NULL && strncmp(g_m->why, section, strlen(section)) == 0;
}

/* 6.1, 7.3, 8.2 at their edges: a varint of ten bytes, a head of 37 and 38 bytes, a half turn, a text with a zero
   byte, encodings the model does not know stepped over. */
static void record_boundaries(void)
{
	char head37[200];
	char head38[200];
	kref_class c;

	a2_setup();
	/* frame (field 5, encoding 0) = 2^63 in ten bytes; a tenth byte of 2 is malformed */
	TEST_CHECK(one_record("82 01 02 80 80 80 80 80 80 80 80 80 01") == KREF_OK);
	TEST_CHECK(kref_map_get(g_map[1], 5u, 5u)->v == UINT64_C(0x8000000000000000));
	TEST_CHECK(one_record("82 01 02 80 80 80 80 80 80 80 80 80 02") == KREF_PROTOCOL && why_is("6.1:"));
	/* a head of 37 bytes (bit 258) is well formed and beyond the class; one of 38 bytes is malformed */
	head_of(head37, 35u);
	head_of(head38, 36u);
	TEST_CHECK(one_record(head37) == KREF_PROTOCOL && why_is("8.2:"));
	TEST_CHECK(one_record(head38) == KREF_PROTOCOL && why_is("6.1:"));
	/* angles.y (16 bits) from zero by -32768, a half turn: 32768 */
	TEST_CHECK(one_record("22 02 FF FF 03") == KREF_OK && kref_map_get(g_map[1], 5u, 3u)->v == 32768u);
	/* class 7: a text of up to 8 bytes, a form 0 and a form 2 field of encodings not defined, then frame */
	memset(&c, 0, sizeof c);
	c.number = 7u;
	c.kind = 1u;
	c.field_count = 4u;
	(void)snprintf(c.name, sizeof c.name, "MYMOD_t");
	(void)snprintf(c.field[0].name, sizeof c.field[0].name, "MYMOD_text");
	c.field[0].form = 2u;
	c.field[0].enc = 1u;
	c.field[0].param = 8u;
	(void)snprintf(c.field[1].name, sizeof c.field[1].name, "MYMOD_a");
	c.field[1].enc = 9u;
	(void)snprintf(c.field[2].name, sizeof c.field[2].name, "MYMOD_b");
	c.field[2].form = 2u;
	c.field[2].enc = 7u;
	c.field[2].param = 0u;
	(void)snprintf(c.field[3].name, sizeof c.field[3].name, "frame");
	TEST_ASSERT(kref_class_add(g_m, &c) == KREF_OK);
	TEST_CHECK(one_record("06 0E 02 61 00") == KREF_PROTOCOL && why_is("7.3:"));
	TEST_CHECK(one_record("3A 0E 2C 03 78 79 7A 05") == KREF_OK);
	TEST_CHECK(kref_map_get(g_map[1], 5u, 1u)->v == 44u && kref_map_get(g_map[1], 5u, 2u)->len == 3u &&
	           kref_map_get(g_map[1], 5u, 3u)->v == 5u);
	a2_teardown();
}

/* A CLASSDEF body: class number (hex), name of n letters a, no field. */
static kref_result classdef_named(const char *number, size_t n)
{
	uint8_t body[HEX_ROOM];
	kref_bytes num = hx(number);
	size_t at = num.n;

	memcpy(body, num.p, num.n);
	body[at++] = 1u;          /* kind 1 */
	body[at++] = (uint8_t)n;  /* the name */
	memset(body + at, 'a', n);
	at += n;
	body[at++] = 0u;          /* rate */
	body[at++] = 0u;          /* no field */
	return kref_classdef(g_m, (kref_bytes){body, at});
}

/* 6.1, 7.2, 7.3 at their edges: names of 63 and 64 bytes, class numbers 65535 and 65536, 255 fields, bits 8, 32
   and 33. */
static void declaration_boundaries(void)
{
	kref_class *c = calloc(1u, sizeof *c);
	uint32_t i;

	a2_setup();
	TEST_ASSERT(c != NULL);
	TEST_CHECK(classdef_named("80 80 04", 3u) == KREF_PROTOCOL);
	TEST_CHECK(classdef_named("FF FF 03", 63u) == KREF_OK);
	TEST_CHECK(classdef_named("08", 64u) == KREF_PROTOCOL);
	c->number = 9u;
	c->kind = 1u;
	c->field_count = KREF_MAX_FIELDS;
	(void)snprintf(c->name, sizeof c->name, "MYMOD_wide");
	for (i = 0u; i < KREF_MAX_FIELDS; i++) {
		(void)snprintf(c->field[i].name, sizeof c->field[i].name, "MYMOD_f%u", (unsigned)i);
		c->field[i].enc = 3u;
		c->field[i].param = i % 2u == 0u ? 8u : 32u;
	}
	TEST_CHECK(kref_class_add(g_m, c) == KREF_OK);
	c->number = 10u;
	(void)snprintf(c->name, sizeof c->name, "MYMOD_wider");
	c->field[7].param = 33u;
	TEST_CHECK(kref_class_add(g_m, c) == KREF_PROTOCOL && why_is("7.3:"));
	free(c);
	a2_teardown();
}

/* 8.3: a complete snapshot is kept until a SNAP numbered more than "history" above it has been seen. */
static void history_keep(void)
{
	TEST_CHECK(kref_must_keep(10u, 10u, 32u));
	TEST_CHECK(kref_must_keep(10u, 42u, 32u));
	TEST_CHECK(!kref_must_keep(10u, 43u, 32u));
	TEST_CHECK(kref_must_keep(10u, 5u, 0u));
	TEST_CHECK(!kref_must_keep(10u, 11u, 0u));
}

/* ---- wire values of a row (7.3, 14.3) ---- */

typedef struct row {
	float origin;
	float angle;
	int16_t pm_origin;
	int16_t delta;
	float viewoffset;
	float scale;
	uint8_t level;
	uint32_t parts_len;
	uint8_t parts[8];
} row;

static void row_class(kref_class *c, kref_member *m)
{
	static const struct {
		const char *name;
		uint64_t form, enc, param;
		kref_ctype ct;
		uint32_t scale;
		size_t off;
	} f[] = {
		{"origin.x", 0u, 2u, 8u, KREF_CT_F32, 0u, offsetof(row, origin)},
		{"angles.y", 0u, 3u, 8u, KREF_CT_F32_DEG, 0u, offsetof(row, angle)},
		{"pm.origin.x", 0u, 2u, 8u, KREF_CT_I16, 8u, offsetof(row, pm_origin)},
		{"pm.delta_angles.y", 0u, 3u, 16u, KREF_CT_I16, 16u, offsetof(row, delta)},
		{"viewoffset.z", 0u, 1u, 8192u, KREF_CT_F32, 0u, offsetof(row, viewoffset)},
		{"scale", 1u, 0u, 0u, KREF_CT_F32, 0u, offsetof(row, scale)},
		{"stats.0", 0u, 1u, 0u, KREF_CT_U8, 0u, offsetof(row, level)},
		{"parts", 2u, 0u, 4u, KREF_CT_BYTES, 0u, offsetof(row, parts_len)},
	};
	size_t i;

	memset(c, 0, sizeof *c);
	c->number = 9u;
	c->kind = 1u;
	c->field_count = (uint32_t)COUNT_OF(f);
	for (i = 0u; i < COUNT_OF(f); i++) {
		(void)snprintf(c->field[i].name, sizeof c->field[i].name, "%s", f[i].name);
		c->field[i].form = f[i].form;
		c->field[i].enc = f[i].enc;
		c->field[i].param = f[i].param;
		m[i].ctype = f[i].ct;
		m[i].scale = f[i].scale;
		m[i].offset = f[i].off;
	}
}

static uint64_t wire(const kref_map *m, uint32_t f)
{
	return kref_map_get(m, 1u, f)->v;
}

/* 14.3: cut toward zero at the field's step; an angle as a fraction of a turn modulo 2^bits; a form 1 float as its
   bits; an integer held at the field's step as it is. */
static void row_wire_values(void)
{
	kref_class c;
	kref_member m[8];
	kref_map *map = kref_map_create(4u, 8u, 64u);
	row r;

	TEST_ASSERT(map != NULL);
	row_class(&c, m);
	memset(&r, 0, sizeof r);
	r.origin = 100.125f;
	r.angle = 90.0f;
	r.pm_origin = -5;
	r.delta = -1;
	r.viewoffset = 22.5f;
	r.scale = 1.5f;
	r.level = 200u;
	r.parts_len = 3u;
	memcpy(r.parts, "abc", 3u);
	TEST_ASSERT(kref_map_set_row(map, 1u, &c, m, &r) == KREF_OK);
	TEST_CHECK(wire(map, 0u) == 801u && wire(map, 1u) == 64u && wire(map, 2u) == (uint64_t)-5);
	TEST_CHECK(wire(map, 3u) == 65535u && wire(map, 4u) == 184320u && wire(map, 5u) == 0x3FC00000u);
	TEST_CHECK(wire(map, 6u) == 200u && kref_map_bytes(map, kref_map_get(map, 1u, 7u)).n == 3u);
	r.origin = -0.0625f; /* -0.5 eighths, cut toward zero */
	r.angle = 359.0f;    /* 255.28 */
	TEST_ASSERT(kref_map_set_row(map, 1u, &c, m, &r) == KREF_OK);
	TEST_CHECK(wire(map, 0u) == 0u && wire(map, 1u) == 255u);
	r.angle = -1.40625f; /* -1, modulo 256 */
	TEST_ASSERT(kref_map_set_row(map, 1u, &c, m, &r) == KREF_OK);
	TEST_CHECK(wire(map, 1u) == 255u);
	r.origin = (float)NAN;
	TEST_CHECK(kref_map_set_row(map, 1u, &c, m, &r) == KREF_RANGE);
	r.origin = 0.0f;
	r.parts_len = 5u;
	TEST_CHECK(kref_map_set_row(map, 1u, &c, m, &r) == KREF_RANGE);
	r.parts_len = 0u;
	r.angle = 720.0f; /* two turns */
	TEST_ASSERT(kref_map_set_row(map, 1u, &c, m, &r) == KREF_OK);
	TEST_CHECK(wire(map, 1u) == 0u);
	r.angle = 450.0f;
	TEST_ASSERT(kref_map_set_row(map, 1u, &c, m, &r) == KREF_OK);
	TEST_CHECK(wire(map, 1u) == 64u);
	c.field[1].param = 16u; /* a float angle of 16 bits */
	r.angle = 90.0f;
	TEST_ASSERT(kref_map_set_row(map, 1u, &c, m, &r) == KREF_OK);
	TEST_CHECK(wire(map, 1u) == 16384u);
	r.origin = -1152921504606846976.0f; /* -2^60, times 8 is -2^63: fits */
	TEST_ASSERT(kref_map_set_row(map, 1u, &c, m, &r) == KREF_OK);
	TEST_CHECK(wire(map, 0u) == UINT64_C(0x8000000000000000));
	r.origin = 1152921504606846976.0f; /* 2^63: does not */
	TEST_CHECK(kref_map_set_row(map, 1u, &c, m, &r) == KREF_RANGE);
	r.origin = 0.0f;
	m[2].scale = 4u;
	TEST_CHECK(kref_map_set_row(map, 1u, &c, m, &r) == KREF_ROOM);
	kref_map_destroy(map);
}

TEST_LIST = {
	{"a2_snapshot1", a2_snapshot1},
	{"a2_snapshot2", a2_snapshot2},
	{"a2_snapshot3_parts", a2_snapshot3_parts},
	{"a2_record_class6", a2_record_class6},
	{"record_errors", record_errors},
	{"base_and_parts", base_and_parts},
	{"declaration_errors", declaration_errors},
	{"record_boundaries", record_boundaries},
	{"declaration_boundaries", declaration_boundaries},
	{"event_not_state", event_not_state},
	{"chain_pool", chain_pool},
	{"history_keep", history_keep},
	{"row_wire_values", row_wire_values},
	{NULL, NULL}
};
