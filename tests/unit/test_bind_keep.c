/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.bind_keep: the bytes a binding reads of the caller's row (kpnp_bind.h): how many (kpnp_bind_member_bytes),
   and whether a row still holds the bytes a copy kept (kpnp_bind_compare_update), for a member of every C type, a
   BYTES member's length and the room behind it, and a float member's sign of zero. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_ctype.h"
#include "base/kpnp_names.h"
#include "codec/kpnp_bind.h"
#include "kpnp_test_a2.h"
#include "kpnp_test_result.h"

#define ARENA_BYTES 65536u
#define ROW_BYTES 256u
#define SLOT 16u       /* the bytes between two members' offsets */
#define BYTES_ROOM 8u
#define FILL 0x5Au
#define FIELDS 11u

static uint8_t g_block[ARENA_BYTES];
static kpnp_arena g_arena;
static kpnp_a2 g_a2;
static kpnp_fielddef g_fields[FIELDS];
static const kpnp_class *g_cls;
static const kpnp_binding *g_bind;
static uint8_t g_row[ROW_BYTES];
static uint8_t g_last[ROW_BYTES];

/* The members, one for each field: every C type, in the order of kpnp_ct, and a BYTES member last. */
static const uint32_t g_ctype[FIELDS] = {KPNP_CT_I8,  KPNP_CT_U8,  KPNP_CT_I16, KPNP_CT_U16,
                                         KPNP_CT_I32, KPNP_CT_U32, KPNP_CT_I64, KPNP_CT_U64,
                                         KPNP_CT_F32, KPNP_CT_F32_DEG, KPNP_CT_BYTES};
static const size_t g_size[FIELDS] = {1u, 1u, 2u, 2u, 4u, 4u, 8u, 8u, 4u, 4u, 4u + BYTES_ROOM};

static size_t offset_of(size_t i)
{
	return SLOT * (i + 1u);
}

static void field_def(size_t i)
{
	static const char *const names[FIELDS] = {"a0", "a1", "a2", "a3", "a4", "a5", "a6", "a7", "a8", "a9", "b0"};
	kpnp_fielddef *f = &g_fields[i];

	memset(f, 0, sizeof *f);
	f->size = (uint32_t)sizeof *f;
	f->param = 1u;
	if (g_ctype[i] == KPNP_CT_F32) {
		f->form = 1u;
		f->param = 0u;
	} else if (g_ctype[i] == KPNP_CT_F32_DEG) {
		f->enc = 3u;
		f->param = 16u;
	} else if (g_ctype[i] == KPNP_CT_BYTES) {
		f->form = 2u;
		f->param = BYTES_ROOM;
	}
	TEST_ASSERT(kpnp_name_from_cstr(names[i], &f->name) == KPNP_OK);
}

/* Binds fields 0 to n - 1 of the class, but field skip (a field with no member is not held; SIZE_MAX: none). */
static void bind_class(size_t n, size_t skip)
{
	kpnp_arena_config cfg;
	kpnp_classdef d;
	kpnp_bind_elem e[FIELDS];
	kpnp_bind_src src;
	size_t i;
	size_t m = 0u;

	kpnp_a2_init(&g_a2);
	memset(&g_arena, 0, sizeof g_arena);
	g_arena.size = (uint32_t)sizeof g_arena;
	memset(&cfg, 0, sizeof cfg);
	cfg.size = (uint32_t)sizeof cfg;
	cfg.first = kpnp_mspan_of(g_block, sizeof g_block);
	TEST_ASSERT(kpnp_arena_init(&g_arena, &cfg) == KPNP_OK);
	for (i = 0u; i < FIELDS; i++) {
		field_def(i);
	}
	memset(&d, 0, sizeof d);
	d.size = (uint32_t)sizeof d;
	d.id = kpnp_class_id_of(1u);
	d.kind = KPNP_KIND_ENTITY;
	d.fields = g_fields;
	d.field_count = n;
	TEST_ASSERT(kpnp_name_from_cstr("kp.keep", &d.name) == KPNP_OK);
	TEST_ASSERT(kpnp_class_compile(&d, &g_a2.env, &g_arena, &g_cls) == KPNP_OK);
	memset(e, 0, sizeof e);
	for (i = 0u; i < n; i++) {
		if (i == skip) {
			continue;
		}
		e[m].ctype = g_ctype[i];
		e[m].offset = offset_of(i);
		e[m].capacity = g_ctype[i] == KPNP_CT_BYTES ? BYTES_ROOM : 0u;
		e[m].name = g_fields[i].name;
		m++;
	}
	memset(&src, 0, sizeof src);
	src.elems = e;
	src.count = m;
	src.row_size = ROW_BYTES;
	src.max_entities = 1000u;
	g_bind = NULL;
	CHECK_R(kpnp_bind_compile(g_cls, &src, &g_arena, &g_bind), KPNP_OK);
}

static size_t total_size(size_t n, size_t skip)
{
	size_t sum = 0u;
	size_t i;

	for (i = 0u; i < n; i++) {
		sum += i == skip ? 0u : g_size[i];
	}
	return sum;
}

static void rows_reset(void)
{
	memset(g_row, FILL, sizeof g_row);
	memset(g_last, 0, sizeof g_last);
}

/* The bytes the members hold in the row, one after the other, as kpnp_bind_compare_update keeps them. */
static size_t gather(size_t n, size_t skip, uint8_t *out)
{
	size_t at = 0u;
	size_t i;

	for (i = 0u; i < n; i++) {
		if (i != skip) {
			memcpy(out + at, g_row + offset_of(i), g_size[i]);
			at += g_size[i];
		}
	}
	return at;
}

/* The bytes of the members a binding reads, with and without a BYTES member, and with a field no member names. */
static void member_bytes_counts(void)
{
	bind_class(10u, SIZE_MAX);
	TEST_CHECK(kpnp_bind_member_bytes(g_bind) == total_size(10u, SIZE_MAX));
	TEST_CHECK(total_size(10u, SIZE_MAX) == 1u + 1u + 2u + 2u + 4u + 4u + 8u + 8u + 4u + 4u);
	bind_class(11u, SIZE_MAX);
	TEST_CHECK(kpnp_bind_member_bytes(g_bind) == total_size(10u, SIZE_MAX) + 4u + BYTES_ROOM);
	bind_class(11u, 4u); /* the I32 member is not bound: not held, not counted */
	TEST_CHECK(kpnp_bind_member_bytes(g_bind) == total_size(11u, 4u));
	bind_class(1u, 0u);
	TEST_CHECK(kpnp_bind_member_bytes(g_bind) == 0u);
	TEST_CHECK(kpnp_bind_member_bytes(NULL) == 0u);
}

/* For each member: the first row differs from zeroes and is kept, the same row is then equal, and a change of any
   one byte of the member is a change that is kept in turn. */
static void compare_update_every_c_type(void)
{
	size_t m;

	for (m = 0u; m < 10u; m++) {
		size_t b;

		bind_class(10u, SIZE_MAX);
		rows_reset();
		TEST_CHECK_(!kpnp_bind_compare_update(g_bind, g_row, g_last), "first row, member %u", (unsigned)m);
		for (b = 0u; b < g_size[m]; b++) {
			uint8_t want[ROW_BYTES];
			uint8_t before[ROW_BYTES];
			size_t len = gather(10u, SIZE_MAX, want);

			TEST_CHECK(kpnp_bind_compare_update(g_bind, g_row, g_last));
			TEST_CHECK(memcmp(g_last, want, len) == 0);
			memcpy(before, g_last, len);
			g_row[offset_of(m) + b] ^= 0x01u;
			TEST_CHECK_(!kpnp_bind_compare_update(g_bind, g_row, g_last), "member %u byte %u", (unsigned)m,
			            (unsigned)b);
			TEST_CHECK(memcmp(g_last, before, len) != 0);
			len = gather(10u, SIZE_MAX, want);
			TEST_CHECK(memcmp(g_last, want, len) == 0);
		}
	}
}

/* A row's bytes outside every member are no change; a field no member names is not read. */
static void compare_update_reads_only_members(void)
{
	size_t i;

	bind_class(10u, 3u);
	rows_reset();
	TEST_CHECK(!kpnp_bind_compare_update(g_bind, g_row, g_last));
	TEST_CHECK(kpnp_bind_compare_update(g_bind, g_row, g_last));
	for (i = 0u; i < ROW_BYTES; i++) {
		size_t m;
		bool inside = false;

		for (m = 0u; m < 10u; m++) {
			inside = inside || (m != 3u && i >= offset_of(m) && i < offset_of(m) + g_size[m]);
		}
		g_row[i] ^= 0xFFu;
		TEST_CHECK_(kpnp_bind_compare_update(g_bind, g_row, g_last) == !inside, "byte %u (%s)", (unsigned)i,
		            inside ? "in a member" : "outside");
		g_row[i] ^= 0xFFu;
		(void)kpnp_bind_compare_update(g_bind, g_row, g_last); /* keeps the row again */
	}
}

/* A BYTES member: the length word, the bytes it counts and the room behind them are each held. */
static void compare_update_bytes_member(void)
{
	size_t at;
	uint32_t len = 3u;
	size_t b;

	bind_class(11u, SIZE_MAX);
	at = offset_of(10u);
	rows_reset();
	memset(g_row + at, 0, 4u + BYTES_ROOM);
	memcpy(g_row + at, &len, sizeof len);
	g_row[at + 4u] = 1u;
	g_row[at + 5u] = 2u;
	g_row[at + 6u] = 3u;
	TEST_CHECK(!kpnp_bind_compare_update(g_bind, g_row, g_last));
	TEST_CHECK(kpnp_bind_compare_update(g_bind, g_row, g_last));
	len = 2u; /* the length alone */
	memcpy(g_row + at, &len, sizeof len);
	TEST_CHECK(!kpnp_bind_compare_update(g_bind, g_row, g_last));
	TEST_CHECK(kpnp_bind_compare_update(g_bind, g_row, g_last));
	for (b = 0u; b < BYTES_ROOM; b++) { /* a byte the length counts, and one behind it */
		g_row[at + 4u + b] ^= 0x10u;
		TEST_CHECK_(!kpnp_bind_compare_update(g_bind, g_row, g_last), "byte %u", (unsigned)b);
		TEST_CHECK(kpnp_bind_compare_update(g_bind, g_row, g_last));
	}
}

/* Minus zero is not zero: the bits differ, so the row is changed and takes the full path. */
static void compare_update_minus_zero(void)
{
	float zero = 0.0f;
	float minus = -0.0f;
	size_t at;

	bind_class(10u, SIZE_MAX);
	at = offset_of(8u); /* the F32 member */
	rows_reset();
	memcpy(g_row + at, &zero, sizeof zero);
	TEST_CHECK(!kpnp_bind_compare_update(g_bind, g_row, g_last));
	TEST_CHECK(kpnp_bind_compare_update(g_bind, g_row, g_last));
	memcpy(g_row + at, &minus, sizeof minus);
	TEST_CHECK(!kpnp_bind_compare_update(g_bind, g_row, g_last));
	TEST_CHECK(kpnp_bind_compare_update(g_bind, g_row, g_last));
	memcpy(g_row + at, &zero, sizeof zero);
	TEST_CHECK(!kpnp_bind_compare_update(g_bind, g_row, g_last));
}

/* A NULL argument is a change, and writes nothing. */
static void compare_update_null_arguments(void)
{
	uint8_t last[ROW_BYTES];

	bind_class(10u, SIZE_MAX);
	rows_reset();
	memset(last, 0x77, sizeof last);
	TEST_CHECK(!kpnp_bind_compare_update(NULL, g_row, last));
	TEST_CHECK(!kpnp_bind_compare_update(g_bind, NULL, last));
	TEST_CHECK(!kpnp_bind_compare_update(g_bind, g_row, NULL));
	TEST_CHECK(last[0] == 0x77u && last[ROW_BYTES - 1u] == 0x77u);
}

/* The contract the server relies on: when a row's held bytes equal those kept, the judge gives the wire row it gave
   for the row they were kept from, whatever the other bytes of the row are. Random rows with random changes. */
static void equal_rows_judge_alike(void)
{
	uint32_t seed = 0x9E3779B9u;
	size_t round;
	size_t equal = 0u;

	bind_class(11u, SIZE_MAX);
	for (round = 0u; round < 4000u; round++) {
		uint8_t a[ROW_BYTES];
		uint8_t b[ROW_BYTES];
		kpnp_wval wa[FIELDS];
		kpnp_wval wb[FIELDS];
		kpnp_result ra;
		kpnp_result rb;
		size_t k;
		size_t i;

		for (i = 0u; i < ROW_BYTES; i++) {
			seed ^= seed << 13;
			seed ^= seed >> 17;
			seed ^= seed << 5;
			a[i] = (uint8_t)(round % 3u == 0u ? seed : (seed & 0x07u)); /* small values judge more often */
		}
		memcpy(b, a, sizeof b);
		for (k = 0u; k < 1u + round % 4u; k++) {
			seed ^= seed << 13;
			seed ^= seed >> 17;
			seed ^= seed << 5;
			b[seed % ROW_BYTES] = (uint8_t)(seed >> 16);
		}
		memset(g_last, 0, sizeof g_last);
		(void)kpnp_bind_compare_update(g_bind, a, g_last);
		if (!kpnp_bind_compare_update(g_bind, b, g_last)) {
			continue;
		}
		equal++;
		memset(wa, 0, sizeof wa);
		memset(wb, 0, sizeof wb);
		ra = kpnp_bind_from_row(g_bind, a, wa);
		rb = kpnp_bind_from_row(g_bind, b, wb);
		TEST_CHECK_(ra == rb, "round %u: results %d and %d", (unsigned)round, (int)ra, (int)rb);
		for (i = 0u; i < FIELDS && ra == KPNP_OK && rb == KPNP_OK; i++) {
			TEST_CHECK_(wa[i].v == wb[i].v && wa[i].bytes.n == wb[i].bytes.n &&
			            (wa[i].bytes.n == 0u || memcmp(wa[i].bytes.p, wb[i].bytes.p, wa[i].bytes.n) == 0),
			            "round %u field %u", (unsigned)round, (unsigned)i);
		}
	}
	TEST_CHECK_(equal > 200u, "%u equal pairs", (unsigned)equal);
}

TEST_LIST = {
	{"member_bytes_counts", member_bytes_counts},
	{"compare_update_every_c_type", compare_update_every_c_type},
	{"compare_update_reads_only_members", compare_update_reads_only_members},
	{"compare_update_bytes_member", compare_update_bytes_member},
	{"compare_update_minus_zero", compare_update_minus_zero},
	{"compare_update_null_arguments", compare_update_null_arguments},
	{"equal_rows_judge_alike", equal_rows_judge_alike},
	{NULL, NULL}
};
