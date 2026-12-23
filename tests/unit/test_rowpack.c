/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.rowpack: the packed row (codec/kpnp_rowpack.h) on the four classes of a classic level (RFC 14.3, 16): the
   layout, the property that packing then unpacking is the identity and that equal values give equal bytes, and
   the field "event", which is never packed (16: it is not state). */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "codec/kpnp_rowpack.h"
#include "kpnp_test_arena.h"
#include "kpnp_test_classic.h"
#include "kpnp_test_rand.h"
#include "kpnp_test_result.h"

#define ARENA_BYTES 262144u
#define ROW_CAP 8192u
#define ROUNDS 200u

static uint8_t g_block[ARENA_BYTES];
static kpnp_arena g_arena;
static kc_profile g_profile;
static const kpnp_class *g_cls[KC_CLASSES];
static uint8_t g_bytes[2][KC_MAX_FIELDS][GS_BYTES_CAP];

static void setup(void)
{
	kpnp_arena_config cfg = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_block, sizeof g_block), NULL);
	size_t k;

	kpnp_test_arena_start(&g_arena);
	TEST_ASSERT(kpnp_arena_init(&g_arena, &cfg) == KPNP_OK);
	kc_profile_init(&g_profile);
	for (k = 0u; k < KC_CLASSES; k++) {
		CHECK_R(kpnp_class_compile(&g_profile.def[k], &g_profile.env, &g_arena, &g_cls[k]), KPNP_OK);
		TEST_ASSERT(g_cls[k] != NULL);
	}
}

/* A row of class k with random values of each field's form; form 2 bytes go into g_bytes[set]. The member a form
   does not use is left zero, as a codec gives it. */
static void random_row(kpnp_test_rand *rng, size_t k, size_t set, kpnp_wval *row)
{
	size_t count;
	const kc_field *f = kc_fields(k, &count);
	size_t i;

	memset(row, 0, count * sizeof row[0]);
	for (i = 0u; i < count; i++) {
		uint64_t draw = kpnp_test_rand_next(rng);

		if (f[i].form == 0u) {
			row[i].v = draw;
		} else if (f[i].form == 1u) {
			row[i].v = draw & UINT32_MAX;
		} else {
			size_t n = (size_t)(draw % (GS_BYTES_CAP + 1u));
			size_t b;

			for (b = 0u; b < n; b++) {
				g_bytes[set][i][b] = (uint8_t)kpnp_test_rand_next(rng);
			}
			row[i].bytes = kpnp_span_of(n != 0u ? g_bytes[set][i] : NULL, n);
		}
	}
}

static size_t pack(size_t k, const kpnp_wval *row, uint8_t *out)
{
	size_t len = 0u;

	CHECK_R(kpnp_rowpack_pack(g_cls[k], row, kpnp_mspan_of(out, ROW_CAP), &len), KPNP_OK);
	return len;
}

/* The fixed part of each class: 8 bytes a form 0 field, 4 a form 1 field, 8 a form 2 field; "event" left out. */
static void layout_of_the_classic_classes(void)
{
	static const size_t fixed[KC_CLASSES] = {17u * 8u + 4u + 2u * 8u, 68u * 8u + 8u, 10u * 8u, 10u * 8u};
	size_t k;

	setup();
	for (k = 0u; k < KC_CLASSES; k++) {
		size_t count;
		const kc_field *f = kc_fields(k, &count);
		size_t i;
		size_t at = 0u;

		TEST_CHECK_(kpnp_rowpack_fixed(g_cls[k]) == fixed[k], "class %u", (unsigned)k);
		for (i = 0u; i < count; i++) {
			bool event = k == KC_ENTITY && strcmp(f[i].name, "event") == 0;

			TEST_CHECK(kpnp_rowpack_has_slot(g_cls[k], i) == !event);
			TEST_CHECK(kpnp_rowpack_offset(g_cls[k], i) == (event ? KPNP_ROWPACK_NONE : at));
			at += event ? 0u : (f[i].form == 1u ? 4u : 8u);
		}
		TEST_CHECK(!kpnp_rowpack_has_slot(g_cls[k], count));
		TEST_CHECK(kpnp_rowpack_offset(g_cls[k], count) == KPNP_ROWPACK_NONE);
	}
	TEST_CHECK(kpnp_rowpack_kept_out(g_cls[KC_ENTITY]) == 13u);
	TEST_CHECK(kpnp_rowpack_kept_out(g_cls[KC_PLAYER]) == KPNP_ROWPACK_NONE);
	TEST_CHECK(kpnp_rowpack_kept_out(NULL) == KPNP_ROWPACK_NONE);
}

/* Each value unpacked is the one packed (the field kept out comes back as its start, 0). */
static void check_identity(size_t k, const kpnp_wval *row, const kpnp_wval *back)
{
	size_t count;
	const kc_field *f = kc_fields(k, &count);
	size_t i;

	for (i = 0u; i < count; i++) {
		if (!kpnp_rowpack_has_slot(g_cls[k], i)) {
			TEST_CHECK(back[i].v == 0u && back[i].bytes.n == 0u);
			continue;
		}
		TEST_CHECK_(back[i].v == row[i].v, "class %u field %s", (unsigned)k, f[i].name);
		TEST_CHECK(back[i].bytes.n == row[i].bytes.n);
		TEST_CHECK(row[i].bytes.n == 0u || memcmp(back[i].bytes.p, row[i].bytes.p, row[i].bytes.n) == 0);
	}
}

/* Property: unpack(pack(row)) is row, and pack(unpack(pack(row))) the same bytes. */
static void pack_unpack_identity(void)
{
	static uint8_t a[ROW_CAP];
	static uint8_t b[ROW_CAP];
	kpnp_test_rand rng = kpnp_test_rand_seed(0x5EED0001u);
	kpnp_wval row[KC_MAX_FIELDS];
	kpnp_wval back[KC_MAX_FIELDS];
	unsigned round;

	setup();
	for (round = 0u; round < ROUNDS; round++) {
		size_t k = round % KC_CLASSES;
		size_t len = 0u;
		size_t len2;

		random_row(&rng, k, 0u, row);
		len = pack(k, row, a);
		TEST_CHECK(len % KPNP_ROWPACK_ALIGN == 0u && len >= kpnp_rowpack_fixed(g_cls[k]));
		CHECK_R(kpnp_rowpack_unpack(g_cls[k], kpnp_span_of(a, len), back), KPNP_OK);
		check_identity(k, row, back);
		len2 = pack(k, back, b);
		TEST_CHECK(kpnp_rowpack_equal(kpnp_span_of(a, len), kpnp_span_of(b, len2)));
	}
}

/* A row of the same values as row: its bytes copied into g_bytes[1], and other bits in the members a form does
   not use. */
static void twin_of(size_t k, const kpnp_wval *row, kpnp_wval *twin)
{
	size_t count;
	const kc_field *f = kc_fields(k, &count);
	size_t i;

	memcpy(twin, row, count * sizeof row[0]);
	for (i = 0u; i < count; i++) {
		if (f[i].form == 1u) {
			twin[i].v |= UINT64_C(0xABCD) << 32;
		}
		if (f[i].form != 2u) {
			continue;
		}
		if (row[i].bytes.n != 0u) {
			memcpy(g_bytes[1][i], row[i].bytes.p, row[i].bytes.n);
		}
		twin[i].bytes.p = row[i].bytes.n != 0u ? g_bytes[1][i] : NULL;
		twin[i].v = 0xFFu;
	}
}

/* Property: rows of equal values whose spans point elsewhere, and whose unused members hold other bits, pack to
   equal bytes; the padding is zero whatever the buffer held. */
static void equal_values_equal_bytes(void)
{
	static uint8_t a[ROW_CAP];
	static uint8_t b[ROW_CAP];
	kpnp_test_rand rng = kpnp_test_rand_seed(0x5EED0002u);
	kpnp_wval row[KC_MAX_FIELDS];
	kpnp_wval twin[KC_MAX_FIELDS];
	unsigned round;

	setup();
	for (round = 0u; round < ROUNDS; round++) {
		size_t k = round % KC_CLASSES;
		size_t la;
		size_t lb;

		random_row(&rng, k, 0u, row);
		twin_of(k, row, twin);
		memset(a, 0xAA, sizeof a);
		memset(b, 0x55, sizeof b);
		la = pack(k, row, a);
		lb = pack(k, twin, b);
		TEST_CHECK(kpnp_rowpack_equal(kpnp_span_of(a, la), kpnp_span_of(b, lb)));
		TEST_CHECK(a[la] == 0xAAu && b[lb] == 0x55u);
	}
}

/* 16: "event" is not state: a row that differs only in it packs to the same bytes. */
static void event_never_packed(void)
{
	static uint8_t a[ROW_CAP];
	static uint8_t b[ROW_CAP];
	kpnp_test_rand rng = kpnp_test_rand_seed(0x5EED0003u);
	kpnp_wval row[KC_MAX_FIELDS];
	kpnp_wval back[KC_MAX_FIELDS];
	size_t ev;
	size_t la;
	size_t lb;

	setup();
	ev = kpnp_rowpack_kept_out(g_cls[KC_ENTITY]);
	TEST_ASSERT(ev != KPNP_ROWPACK_NONE);
	random_row(&rng, KC_ENTITY, 0u, row);
	row[ev].v = 0u;
	la = pack(KC_ENTITY, row, a);
	row[ev].v = 7u;
	lb = pack(KC_ENTITY, row, b);
	TEST_CHECK(kpnp_rowpack_equal(kpnp_span_of(a, la), kpnp_span_of(b, lb)));
	CHECK_R(kpnp_rowpack_unpack(g_cls[KC_ENTITY], kpnp_span_of(b, lb), back), KPNP_OK);
	TEST_CHECK(back[ev].v == 0u);
}

/* The sizes: the fixed part, the bytes, the padding. */
static void sizes(void)
{
	kpnp_wval row[KC_MAX_FIELDS];
	size_t count;
	const kc_field *f = kc_fields(KC_ENTITY, &count);
	size_t i;
	size_t n = 0u;
	size_t fixed;

	setup();
	memset(row, 0, sizeof row);
	fixed = kpnp_rowpack_fixed(g_cls[KC_ENTITY]);
	CHECK_R(kpnp_rowpack_size(g_cls[KC_ENTITY], row, &n), KPNP_OK);
	TEST_CHECK(n == (fixed + 7u) / 8u * 8u);
	for (i = 0u; i < count; i++) {
		if (f[i].form == 2u) {
			row[i].bytes = kpnp_span_of(g_bytes[0][i], 3u);
		}
	}
	CHECK_R(kpnp_rowpack_size(g_cls[KC_ENTITY], row, &n), KPNP_OK);
	TEST_CHECK(n == (fixed + 6u + 7u) / 8u * 8u);
	TEST_CHECK(kpnp_rowpack_fixed(NULL) == 0u);
}

static void refusals(void)
{
	static uint8_t a[ROW_CAP];
	kpnp_wval row[KC_MAX_FIELDS];
	kpnp_wval back[KC_MAX_FIELDS];
	size_t n = 0u;
	size_t at;

	setup();
	memset(row, 0, sizeof row);
	CHECK_R(kpnp_rowpack_size(NULL, row, &n), KPNP_E_INVALID);
	CHECK_R(kpnp_rowpack_size(g_cls[KC_ENTITY], NULL, &n), KPNP_E_INVALID);
	CHECK_R(kpnp_rowpack_size(g_cls[KC_ENTITY], row, NULL), KPNP_E_INVALID);
	CHECK_R(kpnp_rowpack_pack(g_cls[KC_ENTITY], row, kpnp_mspan_of(a, sizeof a), NULL), KPNP_E_INVALID);
	n = kpnp_rowpack_fixed(g_cls[KC_ENTITY]);
	memset(a, 0xEE, sizeof a);
	CHECK_R(kpnp_rowpack_pack(g_cls[KC_ENTITY], row, kpnp_mspan_of(a, n - 1u), &n), KPNP_E_BUFFER);
	TEST_CHECK(a[0] == 0xEEu);
	row[11].bytes = kpnp_span_of(NULL, 2u); /* "lighting" */
	CHECK_R(kpnp_rowpack_size(g_cls[KC_ENTITY], row, &n), KPNP_E_INVALID);
	row[11].bytes = kpnp_span_of(a, UINT32_MAX); /* with the fixed part, past a 32-bit offset; never read */
	CHECK_R(kpnp_rowpack_size(g_cls[KC_ENTITY], row, &n), KPNP_E_RANGE);
	memset(row, 0, sizeof row);
	n = pack(KC_ENTITY, row, a);
	CHECK_R(kpnp_rowpack_unpack(g_cls[KC_ENTITY], kpnp_span_of(a, n - 8u), back), KPNP_E_INVALID);
	CHECK_R(kpnp_rowpack_unpack(NULL, kpnp_span_of(a, n), back), KPNP_E_INVALID);
	CHECK_R(kpnp_rowpack_unpack(g_cls[KC_ENTITY], kpnp_span_of(a, n), NULL), KPNP_E_INVALID);
	at = kpnp_rowpack_offset(g_cls[KC_ENTITY], 11u);
	a[at + 4u] = 0xFFu; /* a length past the row */
	CHECK_R(kpnp_rowpack_unpack(g_cls[KC_ENTITY], kpnp_span_of(a, n), back), KPNP_E_INVALID);
	TEST_CHECK(!kpnp_rowpack_equal(kpnp_span_of(a, n), kpnp_span_of(a, n - 8u)));
	TEST_CHECK(kpnp_rowpack_equal(kpnp_span_of(NULL, 0u), kpnp_span_of(a, 0u)));
}

TEST_LIST = {
	{"layout_of_the_classic_classes", layout_of_the_classic_classes},
	{"pack_unpack_identity", pack_unpack_identity},
	{"equal_values_equal_bytes", equal_values_equal_bytes},
	{"event_never_packed", event_never_packed},
	{"sizes", sizes},
	{"refusals", refusals},
	{NULL, NULL}
};
