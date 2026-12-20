/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.prim: the primitives of Section 6.1 as the public functions of kpnp/codec/prim.h give them (the private bit
   helpers of base/kpnp_bytes.h build and test the bit strings). The vectors are
   those of Appendix A.2, which are the RFC's own text read back: they show agreement with it, not an independent
   check. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_bytes.h"
#include "base/kpnp_count.h"
#include "kpnp/codec/prim.h"
#include "kpnp_test_guard.h"
#include "kpnp_test_rand.h"

/* The varint of v written into out (16 bytes or more); returns the result and the length. */
static kpnp_result put_varint(uint64_t v, uint8_t *out, size_t *len)
{
	return kpnp_varint_encode(v, kpnp_mspan_of(out, 16u), len);
}

/* ---- varint ---- */

typedef struct varint_vec {
	uint64_t v;
	size_t n;
	uint8_t b[KPNP_VARINT_MAX_BYTES];
} varint_vec;

static const varint_vec g_varints[] = {
	{ 0u, 1, { 0x00 } },
	{ 1u, 1, { 0x01 } },
	{ 127u, 1, { 0x7F } },
	{ 128u, 2, { 0x80, 0x01 } },
	{ 300u, 2, { 0xAC, 0x02 } },
	{ 16383u, 2, { 0xFF, 0x7F } },
	{ 16384u, 3, { 0x80, 0x80, 0x01 } },
	{ UINT64_C(4294967295), 5, { 0xFF, 0xFF, 0xFF, 0xFF, 0x0F } },
	{ UINT64_C(1) << 63, 10, { 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x01 } },
	{ UINT64_MAX, 10, { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01 } },
};

/* 6.1, REQ-INT-001, A.2 Varints: encode gives the bytes, decode the value, and a trailing byte is not consumed */
static void varint_a2(void)
{
	size_t i;

	for (i = 0; i < COUNT_OF(g_varints); i++) {
		const varint_vec *vec = &g_varints[i];
		uint8_t out[16];
		uint8_t in[16];
		uint64_t v = 99u;
		size_t len = 99u;
		size_t used = 99u;

		TEST_CHECK_(put_varint(vec->v, out, &len) == KPNP_OK && len == vec->n && memcmp(out, vec->b, vec->n) == 0,
			"encode of %llu", (unsigned long long)vec->v);
		memcpy(in, vec->b, vec->n);
		in[vec->n] = 0x55u;
		TEST_CHECK_(kpnp_varint_decode(kpnp_span_of(in, vec->n + 1u), &v, &used) == KPNP_OK && v == vec->v &&
			used == vec->n, "decode of %llu", (unsigned long long)vec->v);
	}
}

typedef struct reject_vec {
	size_t n;
	uint8_t b[12];
	kpnp_result err;
} reject_vec;

/* 6.1, REQ-INT-004, REQ-INT-005: the malformed varints of A.2 are MALFORMED, a cut one is SHORT; the value and the
   length are 0 whichever it is */
static void varint_reject(void)
{
	static const reject_vec vec[] = {
		{ 2, { 0x80, 0x00 }, KPNP_E_MALFORMED },
		{ 11, { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01 }, KPNP_E_MALFORMED },
		{ 10, { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x02 }, KPNP_E_MALFORMED },
		{ 3, { 0xFF, 0xFF, 0x00 }, KPNP_E_MALFORMED },
		{ 1, { 0x80 }, KPNP_E_SHORT },
		{ 9, { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF }, KPNP_E_SHORT },
		{ 0, { 0 }, KPNP_E_SHORT },
	};
	size_t i;

	for (i = 0; i < COUNT_OF(vec); i++) {
		uint64_t v = 99u;
		size_t used = 99u;
		int64_t z = 99;

		TEST_CHECK_(kpnp_varint_decode(kpnp_span_of(vec[i].b, vec[i].n), &v, &used) == vec[i].err && v == 0u &&
			used == 0u, "varint reject vector %u", (unsigned)i);
		used = 99u;
		TEST_CHECK_(kpnp_zigzag_decode(kpnp_span_of(vec[i].b, vec[i].n), &z, &used) == vec[i].err && z == 0 &&
			used == 0u, "zigzag reject vector %u", (unsigned)i);
	}
}

/* 6.1: every proper prefix of a varint is cut short, never another value */
static void varint_prefix_short(void)
{
	size_t i;
	size_t k;

	for (i = 0; i < COUNT_OF(g_varints); i++) {
		for (k = 0; k < g_varints[i].n; k++) {
			uint64_t v = 99u;
			size_t used = 99u;

			TEST_CHECK_(kpnp_varint_decode(kpnp_span_of(g_varints[i].b, k), &v, &used) == KPNP_E_SHORT &&
				v == 0u && used == 0u, "vector %u cut at %u", (unsigned)i, (unsigned)k);
		}
	}
}

/* 6.1: a buffer one byte short is KPNP_E_BUFFER, *len is 0 and the buffer is not touched; an exact one is enough */
static void varint_buffer(void)
{
	size_t i;

	for (i = 0; i < COUNT_OF(g_varints); i++) {
		uint8_t out[16];
		size_t len = 99u;

		memset(out, KPNP_TEST_GUARD, sizeof out);
		TEST_CHECK_(kpnp_varint_encode(g_varints[i].v, kpnp_mspan_of(out, g_varints[i].n - 1u), &len) ==
			KPNP_E_BUFFER && len == 0u && out[0] == KPNP_TEST_GUARD, "vector %u in one byte too few", (unsigned)i);
		TEST_CHECK_(kpnp_varint_encode(g_varints[i].v, kpnp_mspan_of(out, g_varints[i].n), &len) == KPNP_OK &&
			len == g_varints[i].n, "vector %u in the exact room", (unsigned)i);
		TEST_CHECK_(out[g_varints[i].n] == KPNP_TEST_GUARD, "vector %u wrote past its length", (unsigned)i);
	}
}

/* 6.1, REQ-INT-001: 20000 seeded values of every bit length come back, in the fewest bytes */
static void varint_roundtrip(void)
{
	kpnp_test_rand rng = kpnp_test_rand_seed(UINT64_C(0x5EED2101));
	uint32_t i;

	for (i = 0; i < 20000u; i++) {
		uint64_t length = kpnp_test_rand_next(&rng) % 64u + 1u;
		uint64_t draw = kpnp_test_rand_next(&rng);
		uint64_t v = draw >> (64u - length);
		uint8_t out[16];
		uint64_t back = 0u;
		size_t len = 0u;
		size_t used = 0u;

		if (!TEST_CHECK_(put_varint(v, out, &len) == KPNP_OK &&
			kpnp_varint_decode(kpnp_span_of(out, len), &back, &used) == KPNP_OK && back == v && used == len &&
			(len == 1u || out[len - 1u] != 0u), "value %llu", (unsigned long long)v)) {
			break;
		}
	}
}

/* ---- zigzag ---- */

typedef struct zigzag_vec {
	int64_t v;
	size_t n;
	uint8_t b[KPNP_VARINT_MAX_BYTES];
} zigzag_vec;

/* 6.1, REQ-INT-001, A.2 Zigzag integers, both ways */
static void zigzag_a2(void)
{
	static const zigzag_vec vec[] = {
		{ 0, 1, { 0x00 } },
		{ -1, 1, { 0x01 } },
		{ 1, 1, { 0x02 } },
		{ -2, 1, { 0x03 } },
		{ 12, 1, { 0x18 } },
		{ -12, 1, { 0x17 } },
		{ INT64_MAX, 10, { 0xFE, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01 } },
		{ INT64_MIN, 10, { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01 } },
	};
	size_t i;

	for (i = 0; i < COUNT_OF(vec); i++) {
		uint8_t out[16];
		int64_t v = 99;
		size_t len = 99u;
		size_t used = 99u;

		TEST_CHECK_(kpnp_zigzag_encode(vec[i].v, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK &&
			len == vec[i].n && memcmp(out, vec[i].b, vec[i].n) == 0, "encode of vector %u", (unsigned)i);
		TEST_CHECK_(kpnp_zigzag_decode(kpnp_span_of(vec[i].b, vec[i].n), &v, &used) == KPNP_OK && v == vec[i].v &&
			used == vec[i].n, "decode of vector %u", (unsigned)i);
		TEST_CHECK_(kpnp_zigzag_encode(vec[i].v, kpnp_mspan_of(out, vec[i].n - 1u), &len) == KPNP_E_BUFFER &&
			len == 0u, "vector %u in one byte too few", (unsigned)i);
	}
}

/* 6.1: 20000 seeded signed values come back */
static void zigzag_roundtrip(void)
{
	kpnp_test_rand rng = kpnp_test_rand_seed(UINT64_C(0x5EED2102));
	uint32_t i;

	for (i = 0; i < 20000u; i++) {
		uint64_t length = kpnp_test_rand_next(&rng) % 63u + 1u;
		uint64_t draw = kpnp_test_rand_next(&rng);
		int64_t mag = (int64_t)(draw >> (64u - length));
		int64_t v = (draw & 1u) != 0u ? mag : -mag - 1;
		uint8_t out[16];
		int64_t back = 0;
		size_t len = 0u;
		size_t used = 0u;

		if (!TEST_CHECK_(kpnp_zigzag_encode(v, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK &&
			kpnp_zigzag_decode(kpnp_span_of(out, len), &back, &used) == KPNP_OK && back == v && used == len,
			"value %lld", (long long)v)) {
			break;
		}
	}
}

/* ---- bit strings ---- */

/* The bit string with the given bits set. */
static kpnp_bits bits_with(const size_t *at, size_t n)
{
	kpnp_bits b;
	size_t i;

	memset(&b, 0, sizeof b);
	for (i = 0; i < n; i++) {
		kpnp_bits_set(&b, at[i]);
	}
	return b;
}

/* Encodes the bits with the given positions, expecting the bytes; decodes the bytes, expecting the bits. */
static bool bits_both_ways(const size_t *at, size_t n, const uint8_t *bytes, size_t len)
{
	kpnp_bits want = bits_with(at, n);
	kpnp_bits got;
	uint8_t out[KPNP_BITSTR_MAX_BYTES + 3];
	size_t wrote = 99u;
	size_t used = 99u;

	memset(&got, 0xFF, sizeof got);
	if (kpnp_bits_encode(&want, kpnp_mspan_of(out, sizeof out), &wrote) != KPNP_OK || wrote != len ||
	    memcmp(out, bytes, len) != 0) {
		return false;
	}
	if (kpnp_bits_decode(kpnp_span_of(bytes, len), &got, &used) != KPNP_OK || used != len) {
		return false;
	}
	return memcmp(&got, &want, sizeof got) == 0;
}

/* 6.1, REQ-INT-002, A.2 Bit strings, both ways, and the fewest bytes */
static void bits_a2(void)
{
	static const size_t bit0[] = { 0 };
	static const size_t bit6[] = { 6 };
	static const size_t bit7[] = { 7 };
	static const size_t bits_2_8[] = { 2, 8 };
	static const size_t bit258[] = { 258 };
	static const uint8_t b_none[] = { 0x00 };
	static const uint8_t b_0[] = { 0x01 };
	static const uint8_t b_6[] = { 0x40 };
	static const uint8_t b_7[] = { 0x80, 0x01 };
	static const uint8_t b_2_8[] = { 0x84, 0x02 };
	uint8_t b_258[KPNP_BITSTR_MAX_BYTES];

	TEST_CHECK(bits_both_ways(NULL, 0u, b_none, sizeof b_none));
	TEST_CHECK(bits_both_ways(bit0, 1u, b_0, sizeof b_0));
	TEST_CHECK(bits_both_ways(bit6, 1u, b_6, sizeof b_6));
	TEST_CHECK(bits_both_ways(bit7, 1u, b_7, sizeof b_7));
	TEST_CHECK(bits_both_ways(bits_2_8, 2u, b_2_8, sizeof b_2_8));
	memset(b_258, 0x80, 36u);
	b_258[36] = 0x40;
	TEST_CHECK(bits_both_ways(bit258, 1u, b_258, sizeof b_258));
}

/* 6.1, REQ-INT-004, REQ-INT-005: 38 bytes, a last byte of zero after the first, and a 38th byte needed are
   MALFORMED; a cut one is SHORT; the 37 bytes of the largest class are accepted */
static void bits_reject(void)
{
	static const uint8_t zero_end[] = { 0x80, 0x00 };
	static const uint8_t cut[] = { 0x80 };
	uint8_t buf[40];
	kpnp_bits b;
	size_t used = 99u;
	size_t i;

	memset(buf, 0x80, 37u);
	buf[37] = 0x01;
	TEST_CHECK(kpnp_bits_decode(kpnp_span_of(buf, 38u), &b, &used) == KPNP_E_MALFORMED && used == 0u &&
		kpnp_bits_highest(&b) == 0u);
	buf[36] = 0x01;
	TEST_CHECK(kpnp_bits_decode(kpnp_span_of(buf, 38u), &b, &used) == KPNP_OK && used == 37u &&
		kpnp_bits_highest(&b) == 253u);
	buf[36] = 0x00;
	TEST_CHECK(kpnp_bits_decode(kpnp_span_of(buf, 37u), &b, &used) == KPNP_E_MALFORMED && used == 0u);
	TEST_CHECK(kpnp_bits_decode(kpnp_span_of(zero_end, sizeof zero_end), &b, &used) == KPNP_E_MALFORMED &&
		used == 0u);
	TEST_CHECK(kpnp_bits_decode(kpnp_span_of(cut, sizeof cut), &b, &used) == KPNP_E_SHORT && used == 0u);
	TEST_CHECK(kpnp_bits_decode(kpnp_span_of(NULL, 0u), &b, &used) == KPNP_E_SHORT && used == 0u);
	for (i = 0; i < 37u; i++) {
		memset(buf, 0x80, 37u);
		TEST_CHECK_(kpnp_bits_decode(kpnp_span_of(buf, i), &b, &used) == KPNP_E_SHORT, "a cut of %u bytes",
			(unsigned)i);
	}
}

/* 6.1: a bit at or above 259 set directly in the words cannot be written: KPNP_E_INVALID, nothing written; a
   buffer one byte short is KPNP_E_BUFFER */
static void bits_encode_refusals(void)
{
	kpnp_bits b;
	uint8_t out[40];
	size_t len = 99u;

	memset(&b, 0, sizeof b);
	b.w[KPNP_BITS_WORDS - 1u] = UINT64_C(1) << 63;
	memset(out, KPNP_TEST_GUARD, sizeof out);
	TEST_CHECK(kpnp_bits_encode(&b, kpnp_mspan_of(out, sizeof out), &len) == KPNP_E_INVALID && len == 0u &&
		out[0] == KPNP_TEST_GUARD);
	memset(&b, 0, sizeof b);
	kpnp_bits_set(&b, 258u);
	TEST_CHECK(kpnp_bits_encode(&b, kpnp_mspan_of(out, 36u), &len) == KPNP_E_BUFFER && len == 0u && out[0] == KPNP_TEST_GUARD);
	TEST_CHECK(kpnp_bits_encode(&b, kpnp_mspan_of(out, 37u), &len) == KPNP_OK && len == 37u);
}

/* 6.1, REQ-INT-002: 20000 seeded bit strings come back in the fewest bytes (no last byte of zero after the first) */
static void bits_roundtrip(void)
{
	kpnp_test_rand rng = kpnp_test_rand_seed(UINT64_C(0x5EED2103));
	uint32_t i;

	for (i = 0; i < 20000u; i++) {
		kpnp_bits b;
		kpnp_bits back;
		uint8_t out[KPNP_BITSTR_MAX_BYTES + 3];
		size_t len = 0u;
		size_t used = 0u;
		size_t top = (size_t)(kpnp_test_rand_next(&rng) % KPNP_BITSTR_MAX_BITS);
		size_t high;
		size_t k;

		memset(&b, 0, sizeof b);
		for (k = 0; k < 6u; k++) {
			uint64_t draw = kpnp_test_rand_next(&rng);

			kpnp_bits_set(&b, (size_t)(draw % (top + 1u)));
		}
		high = kpnp_bits_highest(&b);
		if (!TEST_CHECK_(kpnp_bits_encode(&b, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK &&
			kpnp_bits_decode(kpnp_span_of(out, len), &back, &used) == KPNP_OK && used == len &&
			memcmp(&back, &b, sizeof b) == 0 && (len == 1u || out[len - 1u] != 0u) &&
			len == (high == 0u ? 1u : (high + 6u) / 7u), "case %u", (unsigned)i)) {
			break;
		}
	}
}

/* ---- runs and strings ---- */

/* 6.1, A.2: the string "abc" is 03 61 62 63; a string has no terminating byte */
static void string_a2(void)
{
	static const uint8_t abc[] = { 0x03, 0x61, 0x62, 0x63 };
	static const uint8_t empty[] = { 0x00 };
	uint8_t out[16];
	kpnp_span s;
	size_t len = 99u;
	size_t used = 99u;

	TEST_CHECK(kpnp_string_encode(kpnp_span_of("abc", 3u), kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK &&
		len == 4u && memcmp(out, abc, 4u) == 0);
	TEST_CHECK(kpnp_string_decode(kpnp_span_of(abc, sizeof abc), &s, &used) == KPNP_OK && used == 4u && s.n == 3u &&
		memcmp(s.p, "abc", 3u) == 0);
	TEST_CHECK(kpnp_string_decode(kpnp_span_of(empty, 1u), &s, &used) == KPNP_OK && used == 1u && s.n == 0u);
	TEST_CHECK(kpnp_string_encode(kpnp_span_of(NULL, 0u), kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK &&
		len == 1u && out[0] == 0u);
}

/* 6.1, A.2: a run of "abc" has the string's bytes; a run holds any byte */
static void run_a2(void)
{
	static const uint8_t abc[] = { 0x03, 0x61, 0x62, 0x63 };
	static const uint8_t binary[] = { 0x04, 0x00, 0xFF, 0x00, 0x7F };
	uint8_t out[16];
	kpnp_span s;
	size_t len = 99u;
	size_t used = 99u;

	TEST_CHECK(kpnp_run_encode(kpnp_span_of("abc", 3u), kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK &&
		len == 4u && memcmp(out, abc, 4u) == 0);
	TEST_CHECK(kpnp_run_decode(kpnp_span_of(abc, sizeof abc), &s, &used) == KPNP_OK && used == 4u && s.n == 3u &&
		s.p == abc + 1);
	TEST_CHECK(kpnp_run_decode(kpnp_span_of(binary, sizeof binary), &s, &used) == KPNP_OK && used == 5u &&
		s.n == 4u && memcmp(s.p, binary + 1, 4u) == 0);
	TEST_CHECK(kpnp_run_encode(kpnp_span_of(binary + 1, 4u), kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK &&
		len == 5u && memcmp(out, binary, 5u) == 0);
}

/* 6.1, REQ-INT-003: a zero byte in a string is MALFORMED on reading and INVALID on writing, and a run takes it;
   a length past the end is SHORT; a short buffer is KPNP_E_BUFFER */
static void string_reject(void)
{
	static const uint8_t zero_in[] = { 0x03, 0x61, 0x00, 0x63 };
	static const uint8_t past_end[] = { 0x04, 0x61, 0x62, 0x63 };
	uint8_t out[16];
	kpnp_span s;
	size_t len = 99u;
	size_t used = 99u;

	memset(out, KPNP_TEST_GUARD, sizeof out);
	TEST_CHECK(kpnp_string_decode(kpnp_span_of(zero_in, sizeof zero_in), &s, &used) == KPNP_E_MALFORMED &&
		used == 0u && s.n == 0u);
	TEST_CHECK(kpnp_run_decode(kpnp_span_of(zero_in, sizeof zero_in), &s, &used) == KPNP_OK && used == 4u &&
		s.n == 3u);
	TEST_CHECK(kpnp_string_encode(kpnp_span_of(zero_in + 1, 3u), kpnp_mspan_of(out, sizeof out), &len) ==
		KPNP_E_INVALID && len == 0u && out[0] == KPNP_TEST_GUARD);
	TEST_CHECK(kpnp_string_decode(kpnp_span_of(past_end, sizeof past_end), &s, &used) == KPNP_E_SHORT && used == 0u);
	TEST_CHECK(kpnp_string_encode(kpnp_span_of("abc", 3u), kpnp_mspan_of(out, 3u), &len) == KPNP_E_BUFFER &&
		len == 0u && out[0] == KPNP_TEST_GUARD);
}

/* 6.1, REQ-INT-005: a run whose length passes the end is SHORT, a malformed length is MALFORMED, a prefix of a
   run is cut short, and a short buffer is KPNP_E_BUFFER */
static void run_reject(void)
{
	static const uint8_t zero_in[] = { 0x03, 0x61, 0x00, 0x63 };
	static const uint8_t past_end[] = { 0x04, 0x61, 0x62, 0x63 };
	static const uint8_t bad_length[] = { 0x80, 0x00, 0x61 };
	uint8_t out[16];
	kpnp_span s;
	size_t len = 99u;
	size_t used = 99u;
	size_t k;

	memset(out, KPNP_TEST_GUARD, sizeof out);
	TEST_CHECK(kpnp_run_decode(kpnp_span_of(past_end, sizeof past_end), &s, &used) == KPNP_E_SHORT && used == 0u);
	TEST_CHECK(kpnp_run_decode(kpnp_span_of(bad_length, sizeof bad_length), &s, &used) == KPNP_E_MALFORMED &&
		used == 0u);
	for (k = 0; k < 4u; k++) {
		TEST_CHECK_(kpnp_run_decode(kpnp_span_of(zero_in, k), &s, &used) == KPNP_E_SHORT && used == 0u,
			"a cut at %u", (unsigned)k);
	}
	TEST_CHECK(kpnp_run_encode(kpnp_span_of("abc", 3u), kpnp_mspan_of(out, 3u), &len) == KPNP_E_BUFFER && len == 0u &&
		out[0] == KPNP_TEST_GUARD);
}

/* ---- names ---- */

/* A name's bytes with their length run in front, as the wire has them (the length is under 128). */
static size_t name_wire(const char *text, size_t n, uint8_t *out)
{
	out[0] = (uint8_t)n;
	memcpy(out + 1, text, n);
	return n + 1u;
}

/* 6.1: a name is 1 to 63 bytes, a letter first, then letters, digits, "_" and "."; a length outside the range is
   RANGE and a byte the grammar refuses MALFORMED (a zero byte included); *used is 0 on a failure */
static void name_decode_table(void)
{
	static const struct {
		const char *text;
		size_t n;
		kpnp_result want;
	} rows[] = {
		{ "a", 1u, KPNP_OK },
		{ "kp.entity", 9u, KPNP_OK },
		{ "MYMOD_hello", 11u, KPNP_OK },
		{ "origin.x", 8u, KPNP_OK },
		{ "", 0u, KPNP_E_RANGE },
		{ "1abc", 4u, KPNP_E_MALFORMED },
		{ "_abc", 4u, KPNP_E_MALFORMED },
		{ ".abc", 4u, KPNP_E_MALFORMED },
		{ "ab-c", 4u, KPNP_E_MALFORMED },
		{ "ab c", 4u, KPNP_E_MALFORMED },
		{ "ab\xC3\xA9", 4u, KPNP_E_MALFORMED },
		{ "ab\0c", 4u, KPNP_E_MALFORMED },
	};
	size_t i;
	uint8_t wire[80];
	char sixty_three[64];
	char sixty_four[65];
	kpnp_name n;
	size_t used;

	for (i = 0; i < COUNT_OF(rows); i++) {
		size_t len = name_wire(rows[i].text, rows[i].n, wire);

		used = 99u;
		TEST_CHECK_(kpnp_name_decode(kpnp_span_of(wire, len), &n, &used) == rows[i].want &&
			used == (rows[i].want == KPNP_OK ? len : 0u), "name row %u", (unsigned)i);
		if (rows[i].want == KPNP_OK) {
			TEST_CHECK_(n.len == rows[i].n && memcmp(n.text, rows[i].text, rows[i].n) == 0, "name row %u text",
				(unsigned)i);
		}
	}
	memset(sixty_three, 'n', sizeof sixty_three);
	memset(sixty_four, 'n', sizeof sixty_four);
	used = 99u;
	TEST_CHECK(kpnp_name_decode(kpnp_span_of(wire, name_wire(sixty_three, 63u, wire)), &n, &used) == KPNP_OK &&
		used == 64u && n.len == 63u);
	used = 99u;
	TEST_CHECK(kpnp_name_decode(kpnp_span_of(wire, name_wire(sixty_four, 64u, wire)), &n, &used) == KPNP_E_RANGE &&
		used == 0u);
}

/* 6.1: a name cut short, with a length past the end or a malformed length, takes the string's error, not the name's */
static void name_decode_framing(void)
{
	static const uint8_t cut[] = { 0x05, 'a', 'b' };
	static const uint8_t bad_length[] = { 0x80, 0x00, 'a' };
	kpnp_name n;
	size_t used = 99u;

	TEST_CHECK(kpnp_name_decode(kpnp_span_of(NULL, 0u), &n, &used) == KPNP_E_SHORT && used == 0u);
	TEST_CHECK(kpnp_name_decode(kpnp_span_of(cut, sizeof cut), &n, &used) == KPNP_E_SHORT && used == 0u);
	TEST_CHECK(kpnp_name_decode(kpnp_span_of(bad_length, sizeof bad_length), &n, &used) == KPNP_E_MALFORMED &&
		used == 0u);
}

TEST_LIST = {
	{ "varint_a2", varint_a2 },
	{ "varint_reject", varint_reject },
	{ "varint_prefix_short", varint_prefix_short },
	{ "varint_buffer", varint_buffer },
	{ "varint_roundtrip", varint_roundtrip },
	{ "zigzag_a2", zigzag_a2 },
	{ "zigzag_roundtrip", zigzag_roundtrip },
	{ "bits_a2", bits_a2 },
	{ "bits_reject", bits_reject },
	{ "bits_encode_refusals", bits_encode_refusals },
	{ "bits_roundtrip", bits_roundtrip },
	{ "string_a2", string_a2 },
	{ "run_a2", run_a2 },
	{ "string_reject", string_reject },
	{ "run_reject", run_reject },
	{ "name_decode_table", name_decode_table },
	{ "name_decode_framing", name_decode_framing },
	{ NULL, NULL }
};
