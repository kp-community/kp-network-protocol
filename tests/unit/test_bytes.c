/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.bytes: the bounded reader and writer and the primitives of Section 6.1 (private header kpnp_bytes.h). The
   vectors are those of Appendix A.2; they are the RFC's own text read back, so they show agreement with it, not an
   independent check. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_bytes.h"
#include "base/kpnp_count.h"
#include "kpnp_test_rand.h"

/* ---- helpers ---- */

/* Reads one varint from p[0..n) and returns the reader's result; *v and *used tell what it gave. */
static kpnp_result decode_varint(const uint8_t *p, size_t n, uint64_t *v, size_t *used)
{
	kpnp_reader r;

	kpnp_reader_init(&r, kpnp_span_of(p, n));
	*v = kpnp_read_varint(&r);
	*used = kpnp_reader_pos(&r);
	return kpnp_reader_result(&r);
}

/* Writes v as a varint into out (at least 16 bytes) and returns the length, or 0 on an error. */
static size_t encode_varint(uint64_t v, uint8_t *out)
{
	kpnp_writer w;

	kpnp_writer_init(&w, kpnp_mspan_of(out, 16));
	kpnp_write_varint(&w, v);
	if (kpnp_writer_result(&w) != KPNP_OK) {
		return 0;
	}
	return kpnp_writer_written(&w).n;
}

/* The 64-bit integer of the same bits as u, without a conversion the language leaves to the implementation. */
static int64_t signed_of(uint64_t u)
{
	if (u <= (uint64_t)INT64_MAX) {
		return (int64_t)u;
	}
	return -(int64_t)(~u) - 1;
}

/* ---- varint ---- */

typedef struct varint_vec {
	uint64_t v;
	size_t n;
	uint8_t b[KPNP_VARINT_MAX_BYTES];
} varint_vec;

/* A.2, Varints: encode gives the bytes, decode gives the value and consumes all (REQ-INT-001) */
static void varint_accept_a2(void)
{
	static const varint_vec vec[] = {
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
	size_t i;

	for (i = 0; i < COUNT_OF(vec); i++) {
		uint8_t out[16];
		uint64_t v = 99;
		size_t used = 0;
		size_t len = encode_varint(vec[i].v, out);

		TEST_CHECK_(len == vec[i].n && memcmp(out, vec[i].b, vec[i].n) == 0, "encode of %llu",
			(unsigned long long)vec[i].v);
		TEST_CHECK_(decode_varint(vec[i].b, vec[i].n, &v, &used) == KPNP_OK && v == vec[i].v && used == vec[i].n,
			"decode of %llu", (unsigned long long)vec[i].v);
	}
}

typedef struct reject_vec {
	size_t n;
	uint8_t b[12];
	kpnp_result err;
} reject_vec;

/* 6.1: a malformed varint is refused for its form, a cut one is SHORT; what each means for a datagram or a stream
   is the codec's. Nothing is consumed and the value is 0. */
static void varint_reject(void)
{
	static const reject_vec vec[] = {
		{ 2, { 0x80, 0x00 }, KPNP_E_MALFORMED },
		{ 11, { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01 }, KPNP_E_MALFORMED },
		{ 10, { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x02 }, KPNP_E_MALFORMED },
		{ 3, { 0xFF, 0xFF, 0x00 }, KPNP_E_MALFORMED },
		{ 10, { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF }, KPNP_E_MALFORMED },
		{ 10, { 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x00 }, KPNP_E_MALFORMED },
		{ 10, { 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x7F }, KPNP_E_MALFORMED },
		{ 1, { 0x80 }, KPNP_E_SHORT },
		{ 9, { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF }, KPNP_E_SHORT },
		{ 0, { 0 }, KPNP_E_SHORT },
	};
	size_t i;

	for (i = 0; i < COUNT_OF(vec); i++) {
		uint64_t v = 99;
		size_t used = 99;

		TEST_CHECK_(decode_varint(vec[i].b, vec[i].n, &v, &used) == vec[i].err && v == 0 && used == 0,
			"reject vector %u", (unsigned)i);
	}
}

/* 6.1: the byte counts at which a value needs one more byte, and the size function agrees with the writer */
static void varint_size_matches(void)
{
	uint8_t out[16];
	size_t k;

	TEST_CHECK(kpnp_varint_size(0) == 1 && encode_varint(0, out) == 1);
	TEST_CHECK(kpnp_varint_size(UINT64_MAX) == 10 && encode_varint(UINT64_MAX, out) == 10);
	for (k = 1; k < KPNP_VARINT_MAX_BYTES; k++) {
		uint64_t first_longer = UINT64_C(1) << (7u * k);

		TEST_CHECK_(kpnp_varint_size(first_longer - 1u) == k && encode_varint(first_longer - 1u, out) == k,
			"largest of %u bytes", (unsigned)k);
		TEST_CHECK_(kpnp_varint_size(first_longer) == k + 1u && encode_varint(first_longer, out) == k + 1u,
			"smallest of %u bytes", (unsigned)(k + 1u));
	}
}

/* 6.1: the zigzag size is the length the writer gives, at the edges and at the 1-byte and 2-byte boundaries */
static void zigzag_size_matches(void)
{
	static const int64_t values[] = {0, -1, 1, -63, 63, -64, 64, -8192, 8191, -8193, 8192, INT64_MIN, INT64_MAX};
	size_t i;

	for (i = 0; i < COUNT_OF(values); i++) {
		uint8_t buf[16];
		kpnp_writer w;

		kpnp_writer_init(&w, kpnp_mspan_of(buf, sizeof buf));
		kpnp_write_zigzag(&w, values[i]);
		TEST_CHECK_(kpnp_zigzag_size(values[i]) == kpnp_writer_written(&w).n, "zigzag size of %lld", (long long)values[i]);
	}
	TEST_CHECK(kpnp_zigzag_size(0) == 1 && kpnp_zigzag_size(-1) == 1 && kpnp_zigzag_size(63) == 1 &&
	           kpnp_zigzag_size(-64) == 1 && kpnp_zigzag_size(64) == 2 && kpnp_zigzag_size(-65) == 2);
	TEST_CHECK(kpnp_zigzag_size(INT64_MIN) == KPNP_VARINT_MAX_BYTES && kpnp_zigzag_size(INT64_MAX) == KPNP_VARINT_MAX_BYTES);
}

/* 200000 seeded values of every bit length: they come back, in the fewest bytes (REQ-INT-001) */
static void varint_roundtrip(void)
{
	kpnp_test_rand rng = kpnp_test_rand_seed(UINT64_C(0x5EED0011));
	uint32_t i;

	for (i = 0; i < 200000u; i++) {
		uint64_t length = kpnp_test_rand_next(&rng) % 64u + 1u;
		uint64_t draw = kpnp_test_rand_next(&rng);
		uint64_t v = draw >> (64u - length);
		uint8_t out[16];
		uint64_t back = 0;
		size_t used = 0;
		size_t len = encode_varint(v, out);
		kpnp_result res = decode_varint(out, len, &back, &used);

		if (!TEST_CHECK_(res == KPNP_OK && back == v && used == len && len == kpnp_varint_size(v) &&
			(len == 1 || out[len - 1] != 0), "value %llu", (unsigned long long)v)) {
			break;
		}
	}
}

/* One byte of a seeded string of the given shape: 0 any byte; 1 a continuation byte; 2 mostly continuation
   bytes, sometimes a last byte of 0 or 1; 3 one of 80, 00 and 81; otherwise continuation bytes before `end` and
   a last byte at it. */
static uint8_t random_group_byte(uint64_t shape, uint64_t draw, size_t i, size_t end)
{
	uint8_t b = (uint8_t)draw;

	switch (shape) {
	case 0:
		return b;
	case 1:
		return (uint8_t)(b | 0x80u);
	case 2:
		return (uint8_t)((draw >> 8) % 3u == 0 ? (b & 1u) : (b | 0x80u));
	case 3:
		return (uint8_t)((draw >> 8) % 2u != 0 ? 0x80u : ((draw >> 9) % 2u != 0 ? 0x00u : 0x81u));
	default:
		if (i < end) {
			return (uint8_t)(b | 0x80u);
		}
		return (uint8_t)(i == end ? (b & 0x7Fu) : b);
	}
}

/* Fills p with n bytes that often form a varint or bit string, often a cut or malformed one. */
static void random_groups(kpnp_test_rand *rng, uint8_t *p, size_t n)
{
	uint64_t shape = kpnp_test_rand_next(rng) % 8u;
	size_t end = (size_t)(kpnp_test_rand_next(rng) % (n + 1u));
	size_t i;

	for (i = 0; i < n; i++) {
		uint64_t draw = kpnp_test_rand_next(rng);

		p[i] = random_group_byte(shape, draw, i, end);
	}
}

/* The reference, written from the text of 6.1 apart from the library: seven bits a byte, a set top bit when
   another byte follows; a varint has at most ten bytes and its tenth is at most 1; a bit string has at most 37
   bytes; the last byte is not zero unless it is the only one. Input that ends while a byte is due is SHORT. */
static kpnp_result ref_classify(const uint8_t *p, size_t n, bool varint, size_t *len)
{
	size_t max_bytes = varint ? KPNP_VARINT_MAX_BYTES : KPNP_BITSTR_MAX_BYTES;
	size_t k;

	for (k = 0; k < max_bytes; k++) {
		if (k >= n) {
			return KPNP_E_SHORT;
		}
		if (varint && k + 1u == KPNP_VARINT_MAX_BYTES && p[k] > 1) {
			return KPNP_E_MALFORMED;
		}
		if ((p[k] & 0x80) == 0) {
			*len = k + 1;
			return (k > 0 && p[k] == 0) ? KPNP_E_MALFORMED : KPNP_OK;
		}
	}
	return KPNP_E_MALFORMED;
}

/* Reads a varint or a bit string from p[0..n); the reader's result, the bytes consumed and the value read. */
static kpnp_result read_groups(const uint8_t *p, size_t n, bool varint, size_t *used, kpnp_bits *value)
{
	kpnp_reader r;

	memset(value, 0, sizeof *value);
	kpnp_reader_init(&r, kpnp_span_of(p, n));
	if (varint) {
		value->w[0] = kpnp_read_varint(&r);
	} else {
		kpnp_read_bits(&r, value);
	}
	*used = kpnp_reader_pos(&r);
	return kpnp_reader_result(&r);
}

/* One seeded string read as a varint or a bit string: the library classifies it as the reference does and
   consumes what the reference says; every proper prefix of an accepted encoding is SHORT; bytes after it do not
   change the value. */
static bool groups_agree(const uint8_t *in, size_t n, bool varint)
{
	size_t want_len = 0;
	kpnp_result want = ref_classify(in, n, varint, &want_len);
	size_t used = 0;
	kpnp_bits value;
	kpnp_bits alone;
	size_t k;

	if (read_groups(in, n, varint, &used, &value) != want) {
		return false;
	}
	if (want != KPNP_OK) {
		return used == 0 && kpnp_bits_highest(&value) == 0;
	}
	for (k = 0; k < want_len; k++) {
		if (read_groups(in, k, varint, &used, &alone) != KPNP_E_SHORT) {
			return false;
		}
	}
	return read_groups(in, want_len, varint, &used, &alone) == KPNP_OK && used == want_len &&
		memcmp(&alone, &value, sizeof value) == 0;
}

/* 6.1: 200000 seeded strings of 0 to 41 bytes, each read as a varint and as a bit string, against the
   reference: OK, SHORT and MALFORMED as it says, the prefixes SHORT, trailing bytes ignored */
static void groups_classify(void)
{
	kpnp_test_rand rng = kpnp_test_rand_seed(UINT64_C(0x5EED0016));
	uint32_t i;

	for (i = 0; i < 200000u; i++) {
		uint8_t in[41];
		size_t n = (size_t)(kpnp_test_rand_next(&rng) % 42u);

		random_groups(&rng, in, n);
		if (!TEST_CHECK_(groups_agree(in, n, true), "string %u as a varint", (unsigned)i) ||
			!TEST_CHECK_(groups_agree(in, n, false), "string %u as a bit string", (unsigned)i)) {
			break;
		}
	}
}

/* 6.1: 200000 seeded byte strings of 0 to 12 bytes: when decode accepts, the value's one encoding is the bytes it
   consumed (REQ-INT-001); when it refuses, it consumed nothing */
static void varint_canonical(void)
{
	kpnp_test_rand rng = kpnp_test_rand_seed(UINT64_C(0x5EED0013));
	uint32_t accepted = 0;
	uint32_t i;

	for (i = 0; i < 200000u; i++) {
		uint8_t in[12];
		uint8_t out[16];
		uint64_t v = 0;
		size_t used = 0;
		size_t n = (size_t)(kpnp_test_rand_next(&rng) % 13u);
		kpnp_result res;

		random_groups(&rng, in, n);
		res = decode_varint(in, n, &v, &used);
		if (res != KPNP_OK) {
			if (!TEST_CHECK_(v == 0 && used == 0, "refused string %u consumed something", (unsigned)i)) {
				break;
			}
			continue;
		}
		accepted++;
		if (!TEST_CHECK_(used <= n && encode_varint(v, out) == used && memcmp(out, in, used) == 0,
			"accepted string %u is not canonical", (unsigned)i)) {
			break;
		}
	}
	TEST_CHECK_(accepted > 20000u, "only %u strings were accepted", (unsigned)accepted);
}

/* ---- zigzag ---- */

typedef struct zigzag_vec {
	int64_t v;
	size_t n;
	uint8_t b[KPNP_VARINT_MAX_BYTES];
} zigzag_vec;

/* A.2, Zigzag integers (6.1) */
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
		kpnp_writer w;
		kpnp_reader r;
		uint8_t out[16];

		kpnp_writer_init(&w, kpnp_mspan_of(out, sizeof out));
		kpnp_write_zigzag(&w, vec[i].v);
		TEST_CHECK_(kpnp_writer_result(&w) == KPNP_OK && kpnp_writer_written(&w).n == vec[i].n &&
			memcmp(out, vec[i].b, vec[i].n) == 0, "encode of vector %u", (unsigned)i);
		kpnp_reader_init(&r, kpnp_span_of(vec[i].b, vec[i].n));
		TEST_CHECK_(kpnp_read_zigzag(&r) == vec[i].v && kpnp_reader_at_end(&r) && kpnp_reader_result(&r) == KPNP_OK,
			"decode of vector %u", (unsigned)i);
	}
}

/* True when v encodes to the bytes of (n << 1) ^ (n >> 63) as a varint, and decodes back. */
static bool zigzag_holds(int64_t v)
{
	uint64_t sign = (v < 0) ? UINT64_MAX : 0u;
	uint64_t u = ((uint64_t)v << 1) ^ sign;
	uint8_t want[16];
	uint8_t got[16];
	kpnp_writer w;
	kpnp_reader r;
	size_t want_len = encode_varint(u, want);

	kpnp_writer_init(&w, kpnp_mspan_of(got, sizeof got));
	kpnp_write_zigzag(&w, v);
	kpnp_reader_init(&r, kpnp_writer_written(&w));
	return kpnp_writer_written(&w).n == want_len && memcmp(got, want, want_len) == 0 && kpnp_read_zigzag(&r) == v &&
		kpnp_reader_at_end(&r) && kpnp_reader_result(&r) == KPNP_OK;
}

/* the edges, then seeded values of every magnitude and both signs */
static void zigzag_roundtrip(void)
{
	static const int64_t edge[] = { 0, 1, -1, 2, -2, 63, -64, 64, -65, INT64_MAX, INT64_MIN, INT64_MAX - 1,
		INT64_MIN + 1 };
	kpnp_test_rand rng = kpnp_test_rand_seed(UINT64_C(0x5EED0012));
	size_t i;
	uint32_t k;

	for (i = 0; i < COUNT_OF(edge); i++) {
		TEST_CHECK_(zigzag_holds(edge[i]), "edge %u", (unsigned)i);
	}
	for (k = 0; k < 100000u; k++) {
		uint64_t draw = kpnp_test_rand_next(&rng);
		uint64_t shift = kpnp_test_rand_next(&rng) % 64u;
		int64_t positive = signed_of(draw >> shift);
		int64_t negative = signed_of(~(draw >> shift));

		if (!TEST_CHECK_(zigzag_holds(positive) && zigzag_holds(negative), "value %lld", (long long)positive)) {
			break;
		}
	}
}

/* ---- bit strings ---- */

/* The bit string with the bits listed set. */
static kpnp_bits bits_with(const size_t *idx, size_t count)
{
	kpnp_bits b;
	size_t i;

	memset(&b, 0, sizeof b);
	for (i = 0; i < count; i++) {
		kpnp_bits_set(&b, idx[i]);
	}
	return b;
}

static bool bits_equal(const kpnp_bits *a, const kpnp_bits *b)
{
	return memcmp(a->w, b->w, sizeof a->w) == 0;
}

/* Encode gives want, decode of want gives the bits and consumes all (6.1, REQ-INT-002). */
static bool bits_both_ways(const size_t *idx, size_t count, const uint8_t *want, size_t want_len)
{
	kpnp_bits b = bits_with(idx, count);
	kpnp_bits back;
	uint8_t out[64];
	kpnp_writer w;
	kpnp_reader r;

	kpnp_writer_init(&w, kpnp_mspan_of(out, sizeof out));
	kpnp_write_bits(&w, &b);
	kpnp_reader_init(&r, kpnp_span_of(want, want_len));
	kpnp_read_bits(&r, &back);
	return kpnp_writer_result(&w) == KPNP_OK && kpnp_writer_written(&w).n == want_len &&
		memcmp(out, want, want_len) == 0 && kpnp_reader_result(&r) == KPNP_OK && kpnp_reader_at_end(&r) &&
		bits_equal(&b, &back);
}

/* A.2, Bit strings */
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

	TEST_CHECK(bits_both_ways(NULL, 0, b_none, sizeof b_none));
	TEST_CHECK(bits_both_ways(bit0, 1, b_0, sizeof b_0));
	TEST_CHECK(bits_both_ways(bit6, 1, b_6, sizeof b_6));
	TEST_CHECK(bits_both_ways(bit7, 1, b_7, sizeof b_7));
	TEST_CHECK(bits_both_ways(bits_2_8, 2, b_2_8, sizeof b_2_8));
	memset(b_258, 0x80, 36);
	b_258[36] = 0x40;
	TEST_CHECK(bits_both_ways(bit258, 1, b_258, sizeof b_258));
}

/* 6.1: more than 37 bytes, a last byte of zero after the first, or a 38th byte needed: MALFORMED; cut: SHORT.
   The longest string, 37 bytes, is accepted. */
static void bits_reject(void)
{
	uint8_t buf[40];
	kpnp_bits b;
	kpnp_reader r;
	static const uint8_t zero_end[] = { 0x80, 0x00 };
	static const uint8_t cut[] = { 0x80 };

	memset(buf, 0x80, 37);
	buf[37] = 0x01;
	kpnp_reader_init(&r, kpnp_span_of(buf, 38));
	kpnp_read_bits(&r, &b);
	TEST_CHECK(kpnp_reader_result(&r) == KPNP_E_MALFORMED && kpnp_reader_pos(&r) == 0 && kpnp_bits_highest(&b) == 0);

	kpnp_reader_init(&r, kpnp_span_of(buf, 37));
	kpnp_read_bits(&r, &b);
	TEST_CHECK(kpnp_reader_result(&r) == KPNP_E_MALFORMED);

	kpnp_reader_init(&r, kpnp_span_of(zero_end, sizeof zero_end));
	kpnp_read_bits(&r, &b);
	TEST_CHECK(kpnp_reader_result(&r) == KPNP_E_MALFORMED && kpnp_reader_pos(&r) == 0);

	kpnp_reader_init(&r, kpnp_span_of(cut, sizeof cut));
	kpnp_read_bits(&r, &b);
	TEST_CHECK(kpnp_reader_result(&r) == KPNP_E_SHORT && kpnp_reader_pos(&r) == 0);

	kpnp_reader_init(&r, kpnp_span_of(NULL, 0));
	kpnp_read_bits(&r, &b);
	TEST_CHECK(kpnp_reader_result(&r) == KPNP_E_SHORT);

	/* a 37th byte of 0x7F holds bits 252 to 258; a 37th byte of zero is not the shortest form */
	buf[36] = 0x7F;
	kpnp_reader_init(&r, kpnp_span_of(buf, 37));
	kpnp_read_bits(&r, &b);
	TEST_CHECK(kpnp_reader_result(&r) == KPNP_OK && kpnp_bits_highest(&b) == KPNP_BITSTR_MAX_BITS);
	buf[36] = 0x00;
	kpnp_reader_init(&r, kpnp_span_of(buf, 37));
	kpnp_read_bits(&r, &b);
	TEST_CHECK(kpnp_reader_result(&r) == KPNP_E_MALFORMED);
}

/* the accessors, and what lies past the last bit the wire can carry */
static void bits_helpers(void)
{
	kpnp_bits b;
	kpnp_writer w;
	uint8_t out[48];

	memset(&b, 0, sizeof b);
	TEST_CHECK(kpnp_bits_highest(&b) == 0 && !kpnp_bits_test(&b, 0));
	kpnp_bits_set(&b, 63);
	TEST_CHECK(kpnp_bits_test(&b, 63) && !kpnp_bits_test(&b, 62) && !kpnp_bits_test(&b, 64));
	TEST_CHECK(kpnp_bits_highest(&b) == 64);
	kpnp_bits_set(&b, 64);
	TEST_CHECK(kpnp_bits_highest(&b) == 65 && kpnp_bits_test(&b, 64));
	kpnp_bits_set(&b, KPNP_BITSTR_MAX_BITS - 1u);
	TEST_CHECK(kpnp_bits_highest(&b) == KPNP_BITSTR_MAX_BITS);
	kpnp_bits_set(&b, KPNP_BITSTR_MAX_BITS);
	kpnp_bits_set(&b, 100000);
	TEST_CHECK(kpnp_bits_highest(&b) == KPNP_BITSTR_MAX_BITS);
	TEST_CHECK(!kpnp_bits_test(&b, KPNP_BITSTR_MAX_BITS) && !kpnp_bits_test(&b, 100000));

	/* bit 259, written straight into the spare bits of the last word: read as clear, not counted, and refused
	   by the writer */
	b.w[KPNP_BITS_WORDS - 1u] |= UINT64_C(1) << (KPNP_BITSTR_MAX_BITS % KPNP_BITS_WORD_BITS);
	TEST_CHECK(!kpnp_bits_test(&b, KPNP_BITSTR_MAX_BITS) && kpnp_bits_highest(&b) == KPNP_BITSTR_MAX_BITS);
	kpnp_writer_init(&w, kpnp_mspan_of(out, sizeof out));
	kpnp_write_bits(&w, &b);
	TEST_CHECK(kpnp_writer_result(&w) == KPNP_E_INVALID && kpnp_writer_written(&w).n == 0);
}

/* One seeded set of bits, encoded in the fewest bytes and read back. */
static bool bits_set_roundtrips(kpnp_test_rand *rng)
{
	kpnp_bits b;
	kpnp_bits back;
	kpnp_writer w;
	kpnp_reader r;
	uint8_t out[48];
	size_t count = (size_t)(kpnp_test_rand_next(rng) % 12u);
	size_t k;
	size_t n;

	memset(&b, 0, sizeof b);
	for (k = 0; k < count; k++) {
		kpnp_bits_set(&b, (size_t)(kpnp_test_rand_next(rng) % KPNP_BITSTR_MAX_BITS));
	}
	kpnp_writer_init(&w, kpnp_mspan_of(out, sizeof out));
	kpnp_write_bits(&w, &b);
	n = kpnp_writer_written(&w).n;
	kpnp_reader_init(&r, kpnp_writer_written(&w));
	kpnp_read_bits(&r, &back);
	return kpnp_writer_result(&w) == KPNP_OK && n >= 1 && (n == 1 || out[n - 1] != 0) &&
		kpnp_reader_result(&r) == KPNP_OK && kpnp_reader_at_end(&r) && bits_equal(&b, &back);
}

/* One seeded byte string: refused and nothing consumed, or accepted and re-encoded to the bytes consumed. */
static bool bits_string_canonical(kpnp_test_rand *rng)
{
	uint8_t in[40];
	uint8_t out[48];
	size_t n = (size_t)(kpnp_test_rand_next(rng) % 41u);
	kpnp_bits b;
	kpnp_writer w;
	kpnp_reader r;

	random_groups(rng, in, n);
	kpnp_reader_init(&r, kpnp_span_of(in, n));
	kpnp_read_bits(&r, &b);
	if (kpnp_reader_result(&r) != KPNP_OK) {
		return kpnp_reader_pos(&r) == 0 && kpnp_bits_highest(&b) == 0;
	}
	kpnp_writer_init(&w, kpnp_mspan_of(out, sizeof out));
	kpnp_write_bits(&w, &b);
	return kpnp_writer_written(&w).n == kpnp_reader_pos(&r) && memcmp(out, in, kpnp_reader_pos(&r)) == 0;
}

/* 20000 seeded sets of bits come back in the fewest bytes (REQ-INT-002) */
static void bits_roundtrip(void)
{
	kpnp_test_rand rng = kpnp_test_rand_seed(UINT64_C(0x5EED0014));
	uint32_t i;

	for (i = 0; i < 20000u; i++) {
		if (!TEST_CHECK_(bits_set_roundtrips(&rng), "bit set %u", (unsigned)i)) {
			break;
		}
	}
}

/* 200000 seeded byte strings: what decode accepts re-encodes to the bytes it consumed (REQ-INT-002) */
static void bits_canonical(void)
{
	kpnp_test_rand rng = kpnp_test_rand_seed(UINT64_C(0x5EED0015));
	uint32_t i;

	for (i = 0; i < 200000u; i++) {
		if (!TEST_CHECK_(bits_string_canonical(&rng), "string %u", (unsigned)i)) {
			break;
		}
	}
}

/* ---- strings and byte runs ---- */

/* A.2: the string "abc" is 03 61 62 63 (6.1) */
static void string_a2(void)
{
	static const uint8_t wire[] = { 0x03, 0x61, 0x62, 0x63 };
	static const uint8_t empty_wire[] = { 0x00 };
	uint8_t out[8];
	kpnp_reader r;
	kpnp_writer w;
	kpnp_span s;

	kpnp_reader_init(&r, kpnp_span_of(wire, sizeof wire));
	s = kpnp_read_string(&r);
	TEST_CHECK(kpnp_reader_result(&r) == KPNP_OK && kpnp_reader_at_end(&r) && s.n == 3 && memcmp(s.p, "abc", 3) == 0);
	TEST_CHECK(s.p == wire + 1);

	kpnp_writer_init(&w, kpnp_mspan_of(out, sizeof out));
	kpnp_write_string(&w, kpnp_span_of("abc", 3));
	TEST_CHECK(kpnp_writer_result(&w) == KPNP_OK && kpnp_writer_written(&w).n == 4 &&
		memcmp(out, wire, sizeof wire) == 0);

	/* the empty string is one zero byte of length; refusing it as a name is the names component's work */
	kpnp_reader_init(&r, kpnp_span_of(empty_wire, sizeof empty_wire));
	s = kpnp_read_string(&r);
	TEST_CHECK(kpnp_reader_result(&r) == KPNP_OK && kpnp_reader_at_end(&r) && s.n == 0);
	kpnp_writer_init(&w, kpnp_mspan_of(out, sizeof out));
	kpnp_write_string(&w, kpnp_span_of(NULL, 0));
	TEST_CHECK(kpnp_writer_result(&w) == KPNP_OK && kpnp_writer_written(&w).n == 1 && out[0] == 0);
}

/* 6.1: a zero byte in a string is refused, read or written, wherever it is; the position does not move */
static void string_zero_byte(void)
{
	static const uint8_t middle[] = { 0x03, 0x61, 0x00, 0x63 };
	static const uint8_t first[] = { 0x01, 0x00 };
	static const uint8_t last[] = { 0x02, 0x61, 0x00 };
	static const uint8_t *const wire[] = { middle, first, last };
	static const size_t wire_len[] = { sizeof middle, sizeof first, sizeof last };
	uint8_t out[8];
	size_t i;

	for (i = 0; i < COUNT_OF(wire); i++) {
		kpnp_reader r;
		kpnp_writer w;
		kpnp_span s;

		kpnp_reader_init(&r, kpnp_span_of(wire[i], wire_len[i]));
		s = kpnp_read_string(&r);
		TEST_CHECK_(kpnp_reader_result(&r) == KPNP_E_MALFORMED && kpnp_reader_pos(&r) == 0 && s.n == 0,
			"read vector %u", (unsigned)i);

		memset(out, 0xA5, sizeof out);
		kpnp_writer_init(&w, kpnp_mspan_of(out, sizeof out));
		kpnp_write_string(&w, kpnp_span_of(wire[i] + 1, wire_len[i] - 1u));
		TEST_CHECK_(kpnp_writer_result(&w) == KPNP_E_INVALID && kpnp_writer_written(&w).n == 0 && out[0] == 0xA5,
			"write vector %u", (unsigned)i);
	}
}

/* 6.1: a byte run holds any byte, zero included, and reads and writes back alike */
static void run_any_bytes(void)
{
	static const uint8_t wire[] = { 0x03, 0x61, 0x00, 0x63 };
	uint8_t long_in[202];
	uint8_t out[210];
	kpnp_reader r;
	kpnp_writer w;
	kpnp_span s;
	size_t i;

	kpnp_reader_init(&r, kpnp_span_of(wire, sizeof wire));
	s = kpnp_read_run(&r);
	TEST_CHECK(kpnp_reader_result(&r) == KPNP_OK && kpnp_reader_at_end(&r) && s.n == 3 && s.p == wire + 1);
	kpnp_writer_init(&w, kpnp_mspan_of(out, sizeof out));
	kpnp_write_run(&w, s);
	TEST_CHECK(kpnp_writer_result(&w) == KPNP_OK && kpnp_writer_written(&w).n == 4 && memcmp(out, wire, 4) == 0);

	/* a run of 200 bytes has a two-byte length (C8 01) */
	long_in[0] = 0xC8;
	long_in[1] = 0x01;
	for (i = 0; i < 200; i++) {
		long_in[2 + i] = (uint8_t)i;
	}
	kpnp_reader_init(&r, kpnp_span_of(long_in, sizeof long_in));
	s = kpnp_read_run(&r);
	TEST_CHECK(kpnp_reader_result(&r) == KPNP_OK && s.n == 200 && s.p == long_in + 2);
	kpnp_writer_init(&w, kpnp_mspan_of(out, sizeof out));
	kpnp_write_run(&w, s);
	TEST_CHECK(kpnp_writer_written(&w).n == sizeof long_in && memcmp(out, long_in, sizeof long_in) == 0);

	/* an empty run is the one byte 00; a NULL span of length 0 is empty */
	kpnp_writer_init(&w, kpnp_mspan_of(out, sizeof out));
	kpnp_write_run(&w, kpnp_span_of(NULL, 0));
	TEST_CHECK(kpnp_writer_result(&w) == KPNP_OK && kpnp_writer_written(&w).n == 1 && out[0] == 0);
}

/* 6.1: a length past the end is SHORT (a stream waits), a malformed length is MALFORMED; the position stays */
static void run_past_end(void)
{
	static const uint8_t cut[] = { 0x05, 0x61, 0x62 };
	static const uint8_t huge[] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01, 0x61 };
	static const uint8_t long_len[] = { 0x83, 0x80, 0x80, 0x80, 0x10, 0x61, 0x62, 0x63 };
	static const uint8_t bad_len[] = { 0x80, 0x00, 0x61 };
	static const uint8_t cut_len[] = { 0x80 };
	kpnp_reader r;
	kpnp_span s;

	kpnp_reader_init(&r, kpnp_span_of(cut, sizeof cut));
	s = kpnp_read_run(&r);
	TEST_CHECK(kpnp_reader_result(&r) == KPNP_E_SHORT && kpnp_reader_pos(&r) == 0 && s.n == 0);

	kpnp_reader_init(&r, kpnp_span_of(huge, sizeof huge));
	s = kpnp_read_run(&r);
	TEST_CHECK(kpnp_reader_result(&r) == KPNP_E_SHORT && kpnp_reader_pos(&r) == 0 && s.n == 0);

	/* a length of 2^32 + 3 is not taken as 3 where size_t has 32 bits */
	kpnp_reader_init(&r, kpnp_span_of(long_len, sizeof long_len));
	s = kpnp_read_run(&r);
	TEST_CHECK(kpnp_reader_result(&r) == KPNP_E_SHORT && kpnp_reader_pos(&r) == 0 && s.n == 0);

	kpnp_reader_init(&r, kpnp_span_of(bad_len, sizeof bad_len));
	s = kpnp_read_run(&r);
	TEST_CHECK(kpnp_reader_result(&r) == KPNP_E_MALFORMED && kpnp_reader_pos(&r) == 0 && s.n == 0);

	kpnp_reader_init(&r, kpnp_span_of(cut_len, sizeof cut_len));
	s = kpnp_read_string(&r);
	TEST_CHECK(kpnp_reader_result(&r) == KPNP_E_SHORT && kpnp_reader_pos(&r) == 0 && s.n == 0);

	kpnp_reader_init(&r, kpnp_span_of(cut, sizeof cut));
	s = kpnp_read_string(&r);
	TEST_CHECK(kpnp_reader_result(&r) == KPNP_E_SHORT && kpnp_reader_pos(&r) == 0 && s.n == 0);
}

/* A run read with a bound, from the start of p[0..n); the result, and the length of the span. */
static kpnp_result run_with_max(const uint8_t *p, size_t n, uint64_t max, size_t *len)
{
	kpnp_reader r;

	kpnp_reader_init(&r, kpnp_span_of(p, n));
	*len = kpnp_read_run_max(&r, max).n;
	if (kpnp_reader_result(&r) != KPNP_OK && kpnp_reader_pos(&r) != 0) {
		return KPNP_E_INVALID;
	}
	return kpnp_reader_result(&r);
}

/* 6.2, 7.6: a length past the stated bound is KPNP_E_LIMIT, found before the bytes are looked for, so that a
   stream does not wait for them; the bound itself is accepted; a length of 2^32 + 3 is compared whole on a
   32-bit build. The position stays. */
static void run_max_limit(void)
{
	static const uint8_t abc[] = { 0x03, 0x61, 0x62, 0x63 };
	static const uint8_t cut[] = { 0x05, 0x61 };
	static const uint8_t long_len[] = { 0x83, 0x80, 0x80, 0x80, 0x10, 0x61, 0x62, 0x63 };
	const uint64_t long_value = (UINT64_C(1) << 32) + 3u;
	size_t len = 99;

	TEST_CHECK(run_with_max(abc, sizeof abc, 3, &len) == KPNP_OK && len == 3);
	TEST_CHECK(run_with_max(abc, sizeof abc, 2, &len) == KPNP_E_LIMIT && len == 0);
	TEST_CHECK(run_with_max(abc, sizeof abc, 0, &len) == KPNP_E_LIMIT && len == 0);
	TEST_CHECK(run_with_max(cut, sizeof cut, 4, &len) == KPNP_E_LIMIT);
	TEST_CHECK(run_with_max(cut, sizeof cut, 5, &len) == KPNP_E_SHORT);
	TEST_CHECK(run_with_max(long_len, sizeof long_len, long_value, &len) == KPNP_E_SHORT);
	TEST_CHECK(run_with_max(long_len, sizeof long_len, long_value - 1u, &len) == KPNP_E_LIMIT);
	TEST_CHECK(run_with_max(long_len, sizeof long_len, 3, &len) == KPNP_E_LIMIT);
	TEST_CHECK(run_with_max(long_len, sizeof long_len, UINT32_MAX, &len) == KPNP_E_LIMIT);
}

/* 6.1, 7.3: a string with a bound: the length is held first, a zero byte after it, and the position stays. */
static void string_max_limit(void)
{
	static const uint8_t abc[] = { 0x03, 0x61, 0x62, 0x63 };
	static const uint8_t zero[] = { 0x03, 0x61, 0x00, 0x63 };
	static const uint8_t cut[] = { 0x05, 0x61 };
	kpnp_reader r;
	kpnp_span s;

	kpnp_reader_init(&r, kpnp_span_of(abc, sizeof abc));
	s = kpnp_read_string_max(&r, 3);
	TEST_CHECK(kpnp_reader_result(&r) == KPNP_OK && s.n == 3 && s.p == abc + 1 && kpnp_reader_at_end(&r));
	kpnp_reader_init(&r, kpnp_span_of(abc, sizeof abc));
	s = kpnp_read_string_max(&r, 2);
	TEST_CHECK(kpnp_reader_result(&r) == KPNP_E_LIMIT && kpnp_reader_pos(&r) == 0 && s.n == 0);
	kpnp_reader_init(&r, kpnp_span_of(zero, sizeof zero));
	s = kpnp_read_string_max(&r, 3);
	TEST_CHECK(kpnp_reader_result(&r) == KPNP_E_MALFORMED && kpnp_reader_pos(&r) == 0 && s.n == 0);
	kpnp_reader_init(&r, kpnp_span_of(zero, sizeof zero));
	s = kpnp_read_string_max(&r, 2);
	TEST_CHECK(kpnp_reader_result(&r) == KPNP_E_LIMIT && kpnp_reader_pos(&r) == 0);
	kpnp_reader_init(&r, kpnp_span_of(cut, sizeof cut));
	s = kpnp_read_string_max(&r, 5);
	TEST_CHECK(kpnp_reader_result(&r) == KPNP_E_SHORT && kpnp_reader_pos(&r) == 0 && s.n == 0);
}

/* 6.1: the zero test every codec asks, so that none scans a string twice */
static void span_has_zero(void)
{
	static const uint8_t plain[] = { 0x61, 0x62, 0x63 };
	static const uint8_t first[] = { 0x00, 0x62, 0x63 };
	static const uint8_t middle[] = { 0x61, 0x00, 0x63 };
	static const uint8_t last[] = { 0x61, 0x62, 0x00 };
	static const uint8_t high[] = { 0xFF, 0x80, 0x01 };

	TEST_CHECK(!kpnp_span_has_zero(kpnp_span_of(NULL, 0)));
	TEST_CHECK(!kpnp_span_has_zero(kpnp_span_of(plain, 0)));
	TEST_CHECK(!kpnp_span_has_zero(kpnp_span_of(plain, sizeof plain)));
	TEST_CHECK(!kpnp_span_has_zero(kpnp_span_of(high, sizeof high)));
	TEST_CHECK(kpnp_span_has_zero(kpnp_span_of(first, sizeof first)));
	TEST_CHECK(kpnp_span_has_zero(kpnp_span_of(middle, sizeof middle)));
	TEST_CHECK(kpnp_span_has_zero(kpnp_span_of(last, sizeof last)));
	TEST_CHECK(kpnp_span_has_zero(kpnp_span_of(last + 2, 1)));
	TEST_CHECK(!kpnp_span_has_zero(kpnp_span_of(last, 2)));
}

/* ---- the header's little-endian fields (5.1) ---- */

/* Reads the fields of a datagram header (5.1) from p[0..n): flags, identifier, sequence, ack, ack bits, delay. */
static kpnp_result read_header(const uint8_t *p, size_t n, uint32_t *id)
{
	kpnp_reader r;

	kpnp_reader_init(&r, kpnp_span_of(p, n));
	(void)kpnp_read_u8(&r);
	*id = kpnp_read_u32le(&r);
	(void)kpnp_read_u16le(&r);
	(void)kpnp_read_u16le(&r);
	(void)kpnp_read_u32le(&r);
	(void)kpnp_read_u8(&r);
	return kpnp_reader_result(&r);
}

/* 5.1: the identifier and the other fields read little-endian; a datagram shorter than its header is SHORT at
   every length (the discard itself is the codec's) */
static void header_le(void)
{
	static const uint8_t id_wire[] = { 0xA7, 0xC2, 0x01, 0x5E };
	static const uint8_t seq_wire[] = { 0x07, 0x00 };
	/* A.2: a datagram with no message: flags 41, id 5e01c2a7, sequence 7, ack 4, ack bits 0000000D, delay 3 */
	static const uint8_t datagram[] = { 0x41, 0xA7, 0xC2, 0x01, 0x5E, 0x07, 0x00, 0x04, 0x00, 0x0D, 0x00, 0x00, 0x00,
		0x03 };
	kpnp_reader r;
	kpnp_writer w;
	uint8_t out[16];
	uint32_t id = 0;
	size_t cut;

	TEST_CHECK(read_header(datagram, sizeof datagram, &id) == KPNP_OK && id == UINT32_C(0x5E01C2A7));
	for (cut = 0; cut < sizeof datagram; cut++) {
		TEST_CHECK_(read_header(datagram, cut, &id) == KPNP_E_SHORT, "header of %u bytes", (unsigned)cut);
	}

	kpnp_reader_init(&r, kpnp_span_of(id_wire, sizeof id_wire));
	TEST_CHECK(kpnp_read_u32le(&r) == UINT32_C(0x5E01C2A7) && kpnp_reader_at_end(&r));
	kpnp_reader_init(&r, kpnp_span_of(seq_wire, sizeof seq_wire));
	TEST_CHECK(kpnp_read_u16le(&r) == 7u && kpnp_reader_at_end(&r));

	kpnp_reader_init(&r, kpnp_span_of(datagram, sizeof datagram));
	TEST_CHECK(kpnp_read_u8(&r) == 0x41u);
	TEST_CHECK(kpnp_read_u32le(&r) == UINT32_C(0x5E01C2A7));
	TEST_CHECK(kpnp_read_u16le(&r) == 7u);
	TEST_CHECK(kpnp_read_u16le(&r) == 4u);
	TEST_CHECK(kpnp_read_u32le(&r) == 0x0Du);
	TEST_CHECK(kpnp_read_u8(&r) == 3u);
	TEST_CHECK(kpnp_reader_at_end(&r) && kpnp_reader_result(&r) == KPNP_OK);

	kpnp_writer_init(&w, kpnp_mspan_of(out, sizeof out));
	kpnp_write_u8(&w, 0x41u);
	kpnp_write_u32le(&w, UINT32_C(0x5E01C2A7));
	kpnp_write_u16le(&w, 7u);
	kpnp_write_u16le(&w, 4u);
	kpnp_write_u32le(&w, 0x0Du);
	kpnp_write_u8(&w, 3u);
	TEST_CHECK(kpnp_writer_result(&w) == KPNP_OK && kpnp_writer_written(&w).n == sizeof datagram &&
		memcmp(out, datagram, sizeof datagram) == 0);

	/* the extremes, so that no byte order or sign slip hides */
	kpnp_writer_init(&w, kpnp_mspan_of(out, sizeof out));
	kpnp_write_u16le(&w, 0xFF01u);
	kpnp_write_u32le(&w, UINT32_C(0x80FF0102));
	TEST_CHECK(kpnp_writer_written(&w).n == 6 && out[0] == 0x01 && out[1] == 0xFF && out[2] == 0x02 &&
		out[3] == 0x01 && out[4] == 0xFF && out[5] == 0x80);
	kpnp_reader_init(&r, kpnp_writer_written(&w));
	TEST_CHECK(kpnp_read_u16le(&r) == 0xFF01u && kpnp_read_u32le(&r) == UINT32_C(0x80FF0102));
}

/* ---- reader and writer ---- */

/* The read functions, as one call each that says whether it returned a value that is not zero or empty. */
static bool rd_u8(kpnp_reader *r)
{
	return kpnp_read_u8(r) != 0;
}

static bool rd_u16(kpnp_reader *r)
{
	return kpnp_read_u16le(r) != 0;
}

static bool rd_u32(kpnp_reader *r)
{
	return kpnp_read_u32le(r) != 0;
}

static bool rd_varint(kpnp_reader *r)
{
	return kpnp_read_varint(r) != 0;
}

static bool rd_zigzag(kpnp_reader *r)
{
	return kpnp_read_zigzag(r) != 0;
}

static bool rd_bits(kpnp_reader *r)
{
	kpnp_bits b;

	kpnp_read_bits(r, &b);
	return kpnp_bits_highest(&b) != 0;
}

static bool rd_run(kpnp_reader *r)
{
	return kpnp_read_run(r).n != 0;
}

static bool rd_run_max(kpnp_reader *r)
{
	return kpnp_read_run_max(r, 32).n != 0;
}

static bool rd_string(kpnp_reader *r)
{
	return kpnp_read_string(r).n != 0;
}

static bool rd_bytes(kpnp_reader *r)
{
	return kpnp_read_bytes(r, 2).n != 0;
}

static bool rd_rest(kpnp_reader *r)
{
	return kpnp_read_rest(r).n != 0;
}

/* After the first error every read returns 0 or empty, the position and the first error stay (for each read
   function); the first error is the one kept. Every byte of the input is 01, so each read would succeed. */
static void sticky_error(void)
{
	static bool (*const fn[])(kpnp_reader *) = { rd_u8, rd_u16, rd_u32, rd_varint, rd_zigzag, rd_bits,
		rd_run, rd_run_max, rd_string, rd_bytes, rd_rest };
	uint8_t in[32];
	size_t i;

	memset(in, 0x01, sizeof in);
	for (i = 0; i < COUNT_OF(fn); i++) {
		kpnp_reader r;

		/* the read works on this input */
		kpnp_reader_init(&r, kpnp_span_of(in, sizeof in));
		TEST_CHECK_(fn[i](&r) && kpnp_reader_result(&r) == KPNP_OK, "function %u reads", (unsigned)i);

		/* a first error of SHORT, then the function: nothing moves, the error stays */
		kpnp_reader_init(&r, kpnp_span_of(in, sizeof in));
		TEST_CHECK(kpnp_read_bytes(&r, sizeof in + 1u).n == 0 && kpnp_reader_result(&r) == KPNP_E_SHORT);
		TEST_CHECK_(!fn[i](&r) && kpnp_reader_pos(&r) == 0 && kpnp_reader_result(&r) == KPNP_E_SHORT,
			"function %u after SHORT", (unsigned)i);
		TEST_CHECK(kpnp_reader_left(&r) == sizeof in && !kpnp_reader_at_end(&r));

		/* a first error of MALFORMED (a string with a zero byte): a later SHORT does not replace it */
		in[1] = 0x02;
		in[2] = 0x00;
		kpnp_reader_init(&r, kpnp_span_of(in, sizeof in));
		(void)kpnp_read_u8(&r);
		TEST_CHECK(kpnp_read_string(&r).n == 0 && kpnp_reader_result(&r) == KPNP_E_MALFORMED &&
			kpnp_reader_pos(&r) == 1);
		TEST_CHECK_(!fn[i](&r) && kpnp_reader_pos(&r) == 1 && kpnp_reader_result(&r) == KPNP_E_MALFORMED,
			"function %u after MALFORMED", (unsigned)i);
		TEST_CHECK(kpnp_read_bytes(&r, sizeof in + 1u).n == 0 && kpnp_reader_result(&r) == KPNP_E_MALFORMED);
		in[1] = 0x01;
		in[2] = 0x01;
	}
}

/* what is left, the end, and the plain byte reads */
static void read_bytes_rest(void)
{
	static const uint8_t in[] = { 1, 2, 3, 4, 5 };
	kpnp_reader r;
	kpnp_span s;

	kpnp_reader_init(&r, kpnp_span_of(in, sizeof in));
	TEST_CHECK(kpnp_reader_left(&r) == 5 && !kpnp_reader_at_end(&r) && kpnp_reader_result(&r) == KPNP_OK);
	s = kpnp_read_bytes(&r, 2);
	TEST_CHECK(s.n == 2 && s.p == in && kpnp_reader_left(&r) == 3);
	s = kpnp_read_bytes(&r, 0);
	TEST_CHECK(s.n == 0 && kpnp_reader_result(&r) == KPNP_OK && kpnp_reader_left(&r) == 3);
	s = kpnp_read_rest(&r);
	TEST_CHECK(s.n == 3 && s.p == in + 2 && kpnp_reader_at_end(&r) && kpnp_reader_result(&r) == KPNP_OK);
	s = kpnp_read_rest(&r);
	TEST_CHECK(s.n == 0 && kpnp_reader_result(&r) == KPNP_OK);
	s = kpnp_read_bytes(&r, 0);
	TEST_CHECK(s.n == 0 && kpnp_reader_result(&r) == KPNP_OK);
	TEST_CHECK(kpnp_read_u8(&r) == 0 && kpnp_reader_result(&r) == KPNP_E_SHORT && kpnp_reader_at_end(&r));
}

/* Reads a record of a varint and a run from r into *count and *body; the reader's result. */
static kpnp_result read_record(kpnp_reader *r, uint64_t *count, kpnp_span *body)
{
	*count = kpnp_read_varint(r);
	*body = kpnp_read_run(r);
	return kpnp_reader_result(r);
}

/* A stream whose bytes arrive one at a time: until the record is whole each attempt is SHORT; the stream keeps
   the offset at which the record began and reads it again from there with a new reader once more bytes have
   arrived, and the last attempt gives the record */
static void read_retry(void)
{
	static const uint8_t stream[] = { 0x07, 0xAC, 0x02, 0x03, 0x61, 0x62, 0x63 };
	kpnp_reader r;
	uint64_t count = 0;
	kpnp_span body;
	size_t begin;
	size_t arrived;

	kpnp_reader_init(&r, kpnp_span_of(stream, 1));
	TEST_CHECK(kpnp_read_u8(&r) == 7u);
	begin = kpnp_reader_pos(&r);
	for (arrived = begin; arrived < sizeof stream; arrived++) {
		kpnp_reader_init(&r, kpnp_span_of(stream + begin, arrived - begin));
		TEST_CHECK_(read_record(&r, &count, &body) == KPNP_E_SHORT, "%u bytes arrived", (unsigned)arrived);
	}
	kpnp_reader_init(&r, kpnp_span_of(stream + begin, sizeof stream - begin));
	TEST_CHECK(read_record(&r, &count, &body) == KPNP_OK && count == 300u && body.n == 3 &&
		body.p == stream + 4 && kpnp_reader_at_end(&r));
}

/* a span with a length and no pointer is a misuse the reader and writer name at init */
static void init_invalid(void)
{
	kpnp_reader r;
	kpnp_writer w;
	uint8_t out[4];

	kpnp_reader_init(&r, kpnp_span_of(NULL, 5));
	TEST_CHECK(kpnp_reader_result(&r) == KPNP_E_INVALID && kpnp_reader_left(&r) == 0 && kpnp_read_u8(&r) == 0 &&
		kpnp_reader_result(&r) == KPNP_E_INVALID);
	kpnp_writer_init(&w, kpnp_mspan_of(NULL, 5));
	kpnp_write_u8(&w, 1);
	TEST_CHECK(kpnp_writer_result(&w) == KPNP_E_INVALID && kpnp_writer_written(&w).n == 0);

	/* a source span of that kind is refused by a write, and nothing is written */
	memset(out, 0xA5, sizeof out);
	kpnp_writer_init(&w, kpnp_mspan_of(out, sizeof out));
	kpnp_write_bytes(&w, kpnp_span_of(NULL, 2));
	TEST_CHECK(kpnp_writer_result(&w) == KPNP_E_INVALID && out[0] == 0xA5);
	kpnp_writer_init(&w, kpnp_mspan_of(out, sizeof out));
	kpnp_write_run(&w, kpnp_span_of(NULL, 2));
	TEST_CHECK(kpnp_writer_result(&w) == KPNP_E_INVALID && out[0] == 0xA5);
	kpnp_writer_init(&w, kpnp_mspan_of(NULL, 0));
	kpnp_write_bytes(&w, kpnp_span_of(NULL, 0));
	TEST_CHECK(kpnp_writer_result(&w) == KPNP_OK && kpnp_writer_written(&w).n == 0);
}

/* a reader made from a span with a length and no pointer: every read gives 0 or an empty span, the error stays
   KPNP_E_INVALID and the position stays 0 */
static void reader_invalid_reads(void)
{
	kpnp_reader r;
	kpnp_bits b;
	kpnp_span s;

	kpnp_reader_init(&r, kpnp_span_of(NULL, 1));
	TEST_CHECK(kpnp_reader_result(&r) == KPNP_E_INVALID && kpnp_reader_left(&r) == 0 && kpnp_reader_at_end(&r));
	TEST_CHECK(kpnp_read_u8(&r) == 0 && kpnp_read_u16le(&r) == 0 && kpnp_read_u32le(&r) == 0);
	TEST_CHECK(kpnp_read_varint(&r) == 0 && kpnp_read_zigzag(&r) == 0);
	memset(&b, 0xA5, sizeof b);
	kpnp_read_bits(&r, &b);
	TEST_CHECK(kpnp_bits_highest(&b) == 0 && b.w[0] == 0);
	s = kpnp_read_run(&r);
	TEST_CHECK(s.p == NULL && s.n == 0);
	s = kpnp_read_run_max(&r, 0);
	TEST_CHECK(s.p == NULL && s.n == 0);
	s = kpnp_read_string(&r);
	TEST_CHECK(s.p == NULL && s.n == 0);
	s = kpnp_read_bytes(&r, 0);
	TEST_CHECK(s.p == NULL && s.n == 0);
	s = kpnp_read_rest(&r);
	TEST_CHECK(s.p == NULL && s.n == 0);
	TEST_CHECK(kpnp_reader_result(&r) == KPNP_E_INVALID && kpnp_reader_pos(&r) == 0);
}

/* Each kind of write, as one call. */
typedef void (*write_fn)(kpnp_writer *w);

static void wr_u8(kpnp_writer *w)
{
	kpnp_write_u8(w, 7);
}

static void wr_u16(kpnp_writer *w)
{
	kpnp_write_u16le(w, 0x0102u);
}

static void wr_u32(kpnp_writer *w)
{
	kpnp_write_u32le(w, UINT32_C(0x01020304));
}

static void wr_varint(kpnp_writer *w)
{
	kpnp_write_varint(w, 300u);
}

static void wr_zigzag(kpnp_writer *w)
{
	kpnp_write_zigzag(w, -300);
}

static void wr_bits(kpnp_writer *w)
{
	kpnp_bits b;

	memset(&b, 0, sizeof b);
	kpnp_bits_set(&b, 8);
	kpnp_write_bits(w, &b);
}

static void wr_run(kpnp_writer *w)
{
	kpnp_write_run(w, kpnp_span_of("ab", 2));
}

static void wr_bytes(kpnp_writer *w)
{
	kpnp_write_bytes(w, kpnp_span_of("ab", 2));
}

static void wr_string(kpnp_writer *w)
{
	kpnp_write_string(w, kpnp_span_of("ab", 2));
}

/* True when every byte of p[from..to) is the canary. */
static bool all_canary(const uint8_t *p, size_t from, size_t to)
{
	size_t i;

	for (i = from; i < to; i++) {
		if (p[i] != 0xA5) {
			return false;
		}
	}
	return true;
}

/* A write and the bytes it needs. */
typedef struct sized_write {
	write_fn fn;
	size_t need;
} sized_write;

/* Each write fits a writer of just the room it needs, and with every room short of it (need - 1 bytes, down
   to none) is KPNP_E_BUFFER and writes nothing, not even the part that would fit; the error is sticky, so a later
   write that would fit is refused; canary bytes past `cap` are never touched. */
static void writer_overflow(void)
{
	static const sized_write fn[] = { { wr_u8, 1 }, { wr_u16, 2 }, { wr_u32, 4 }, { wr_varint, 2 },
		{ wr_zigzag, 2 }, { wr_bits, 2 }, { wr_run, 3 }, { wr_bytes, 2 }, { wr_string, 3 } };
	size_t i;
	size_t cap;

	for (i = 0; i < COUNT_OF(fn); i++) {
		uint8_t mem[32];
		kpnp_writer w;

		memset(mem, 0xA5, sizeof mem);
		kpnp_writer_init(&w, kpnp_mspan_of(mem, fn[i].need));
		fn[i].fn(&w);
		TEST_CHECK_(kpnp_writer_result(&w) == KPNP_OK && kpnp_writer_written(&w).n == fn[i].need &&
			kpnp_writer_left(&w) == 0 && all_canary(mem, fn[i].need, sizeof mem), "function %u fits",
			(unsigned)i);
		for (cap = 0; cap < fn[i].need; cap++) {
			memset(mem, 0xA5, sizeof mem);
			kpnp_writer_init(&w, kpnp_mspan_of(mem, cap));
			fn[i].fn(&w);
			TEST_CHECK_(kpnp_writer_result(&w) == KPNP_E_BUFFER && kpnp_writer_written(&w).n == 0 &&
				all_canary(mem, 0, sizeof mem), "function %u, room %u", (unsigned)i, (unsigned)cap);
			wr_u8(&w);
			TEST_CHECK_(kpnp_writer_result(&w) == KPNP_E_BUFFER && kpnp_writer_written(&w).n == 0 &&
				all_canary(mem, 0, sizeof mem), "function %u then u8", (unsigned)i);
		}
	}
	{
		uint8_t mem[8];
		kpnp_writer w;

		memset(mem, 0xA5, sizeof mem);
		kpnp_writer_init(&w, kpnp_mspan_of(mem, 1));
		/* the first error stays when another follows */
		wr_u16(&w);
		kpnp_write_string(&w, kpnp_span_of("a\0b", 3));
		TEST_CHECK(kpnp_writer_result(&w) == KPNP_E_BUFFER && all_canary(mem, 0, sizeof mem));
	}
	{
		/* a run whose length would overflow a sum of sizes: the count of bytes alone does not fit */
		uint8_t mem[8];
		kpnp_writer w;

		memset(mem, 0xA5, sizeof mem);
		kpnp_writer_init(&w, kpnp_mspan_of(mem, sizeof mem));
		kpnp_write_run(&w, kpnp_span_of(mem, SIZE_MAX));
		TEST_CHECK(kpnp_writer_result(&w) == KPNP_E_BUFFER && all_canary(mem, 0, sizeof mem));
	}
}

/* A writer goes back to a mark after KPNP_E_BUFFER and writes on from there; a mark past the position is
   KPNP_E_INVALID; an error other than KPNP_E_BUFFER is not cleared */
static void writer_rewind(void)
{
	uint8_t mem[8];
	kpnp_writer w;
	kpnp_writer_mark before;
	kpnp_writer_mark later;
	kpnp_bits spare;

	memset(mem, 0xA5, sizeof mem);
	kpnp_writer_init(&w, kpnp_mspan_of(mem, 4));
	kpnp_write_u16le(&w, 0x0201u);
	before = kpnp_writer_save(&w);
	kpnp_write_u32le(&w, UINT32_C(0x06050403));
	TEST_CHECK(kpnp_writer_result(&w) == KPNP_E_BUFFER && kpnp_writer_left(&w) == 2);
	kpnp_writer_rewind(&w, before);
	TEST_CHECK(kpnp_writer_result(&w) == KPNP_OK && kpnp_writer_written(&w).n == 2);
	kpnp_write_u16le(&w, 0x0403u);
	TEST_CHECK(kpnp_writer_result(&w) == KPNP_OK && kpnp_writer_written(&w).n == 4 && mem[0] == 1 && mem[3] == 4 &&
		all_canary(mem, 4, sizeof mem));

	/* back to the first mark, then forward to the later one: refused */
	later = kpnp_writer_save(&w);
	kpnp_writer_rewind(&w, before);
	TEST_CHECK(kpnp_writer_result(&w) == KPNP_OK && kpnp_writer_written(&w).n == 2);
	kpnp_writer_rewind(&w, later);
	TEST_CHECK(kpnp_writer_result(&w) == KPNP_E_INVALID && kpnp_writer_written(&w).n == 2);

	/* an error that is not KPNP_E_BUFFER stays */
	memset(&spare, 0, sizeof spare);
	spare.w[KPNP_BITS_WORDS - 1u] = UINT64_MAX;
	kpnp_writer_init(&w, kpnp_mspan_of(mem, sizeof mem));
	kpnp_write_u8(&w, 1);
	before = kpnp_writer_save(&w);
	kpnp_write_bits(&w, &spare);
	kpnp_writer_rewind(&w, before);
	TEST_CHECK(kpnp_writer_result(&w) == KPNP_E_INVALID && kpnp_writer_written(&w).n == 1);
}

/* kpnp_writer_finish: the bytes written after a write that fits, 0 after KPNP_E_BUFFER; the writer's result. */
static void writer_finish(void)
{
	uint8_t mem[2];
	kpnp_writer w;
	size_t len = 99u;

	kpnp_writer_init(&w, kpnp_mspan_of(mem, sizeof mem));
	kpnp_write_u16le(&w, 0x0201u);
	TEST_CHECK(kpnp_writer_finish(&w, &len) == KPNP_OK && len == 2u);

	len = 99u;
	kpnp_writer_init(&w, kpnp_mspan_of(mem, sizeof mem));
	kpnp_write_u8(&w, 1u);
	kpnp_write_u16le(&w, 0x0302u);
	TEST_CHECK(kpnp_writer_finish(&w, &len) == KPNP_E_BUFFER && len == 0u);
}

static void fits_room(void)
{
	TEST_CHECK(kpnp_fits_room(0u, 0u, 0u));
	TEST_CHECK(kpnp_fits_room(2u, 3u, 5u));
	TEST_CHECK(!kpnp_fits_room(2u, 4u, 5u));
	TEST_CHECK(!kpnp_fits_room(6u, 0u, 5u));
	TEST_CHECK(!kpnp_fits_room(0u, 6u, 5u));
	TEST_CHECK(kpnp_fits_room(5u, 0u, 5u));
	/* an operand near SIZE_MAX does not wrap the sum into a fit */
	TEST_CHECK(!kpnp_fits_room(SIZE_MAX, 2u, 10u));
	TEST_CHECK(!kpnp_fits_room(2u, SIZE_MAX, 10u));
	TEST_CHECK(!kpnp_fits_room(SIZE_MAX, SIZE_MAX, SIZE_MAX));
	TEST_CHECK(kpnp_fits_room(SIZE_MAX - 1u, 1u, SIZE_MAX));
	TEST_CHECK(!kpnp_fits_room(SIZE_MAX - 1u, 2u, SIZE_MAX));
}

/* Writes a type byte and then body[0..n) as a run through a sub-writer into out[0..cap); the result and the
   bytes written. */
static kpnp_result body_through_tail(const uint8_t *body, size_t n, uint8_t *out, size_t cap, size_t *written)
{
	kpnp_writer w;
	kpnp_writer sub;

	kpnp_writer_init(&w, kpnp_mspan_of(out, cap));
	kpnp_write_u8(&w, 0x42u);
	kpnp_writer_init_tail(&sub, &w);
	kpnp_write_bytes(&sub, kpnp_span_of(body, n));
	kpnp_write_run_from(&w, &sub);
	*written = kpnp_writer_written(&w).n;
	return kpnp_writer_result(&w);
}

/* 6.2: a body of a size not known in advance, written through a sub-writer, comes out as kpnp_write_run writes
   it, also where its length grows from one byte to two (127 to 128); it needs the room of the run, no more; a
   full writer and a body that fits only without its length are KPNP_E_BUFFER; a sub-writer that is not over the
   writer's free room is KPNP_E_INVALID; the sub-writer's own error passes to the writer */
static void run_from_tail(void)
{
	static const size_t sizes[] = { 0, 1, 127, 128, 300 };
	uint8_t body[300];
	uint8_t want[310];
	uint8_t out[320];
	size_t i;
	size_t written = 0;
	kpnp_writer w;
	kpnp_writer sub;

	for (i = 0; i < sizeof body; i++) {
		body[i] = (uint8_t)(i * 7u + 1u);
	}
	for (i = 0; i < COUNT_OF(sizes); i++) {
		size_t n = sizes[i];
		size_t room = 1u + kpnp_varint_size(n) + n;

		kpnp_writer_init(&w, kpnp_mspan_of(want, sizeof want));
		kpnp_write_u8(&w, 0x42u);
		kpnp_write_run(&w, kpnp_span_of(body, n));
		memset(out, 0xA5, sizeof out);
		TEST_CHECK_(body_through_tail(body, n, out, room, &written) == KPNP_OK && written == room &&
			memcmp(out, want, room) == 0 && all_canary(out, room, sizeof out), "body of %u", (unsigned)n);
		memset(out, 0xA5, sizeof out);
		TEST_CHECK_(body_through_tail(body, n, out, room - 1u, &written) == KPNP_E_BUFFER && written == 1 &&
			out[0] == 0x42u && all_canary(out, room - 1u, sizeof out), "body of %u, one byte short",
			(unsigned)n);
	}

	/* 128 bytes fit the sub-writer, but not with their two-byte length */
	memset(out, 0xA5, sizeof out);
	TEST_CHECK(body_through_tail(body, 128, out, 1u + 128u, &written) == KPNP_E_BUFFER && written == 1 &&
		all_canary(out, 129, sizeof out));

	/* a full writer: the sub-writer has no room, and an empty body still needs its length */
	TEST_CHECK(body_through_tail(body, 1, out, 1, &written) == KPNP_E_BUFFER && written == 1);
	TEST_CHECK(body_through_tail(body, 0, out, 1, &written) == KPNP_E_BUFFER && written == 1);

	/* the writer moved after the sub-writer was made */
	kpnp_writer_init(&w, kpnp_mspan_of(out, sizeof out));
	kpnp_writer_init_tail(&sub, &w);
	kpnp_write_u8(&sub, 1);
	kpnp_write_u8(&w, 2);
	kpnp_write_run_from(&w, &sub);
	TEST_CHECK(kpnp_writer_result(&w) == KPNP_E_INVALID && kpnp_writer_written(&w).n == 1);

	/* the sub-writer's error: a string with a zero byte */
	kpnp_writer_init(&w, kpnp_mspan_of(out, sizeof out));
	kpnp_writer_init_tail(&sub, &w);
	kpnp_write_string(&sub, kpnp_span_of("a\0b", 3));
	kpnp_write_run_from(&w, &sub);
	TEST_CHECK(kpnp_writer_result(&w) == KPNP_E_INVALID && kpnp_writer_written(&w).n == 0);

	/* a writer that already failed gives a sub-writer that writes nothing */
	kpnp_writer_init(&w, kpnp_mspan_of(out, 1));
	kpnp_write_u16le(&w, 1);
	kpnp_writer_init_tail(&sub, &w);
	kpnp_write_u8(&sub, 1);
	TEST_CHECK(kpnp_writer_result(&sub) == KPNP_E_BUFFER && kpnp_writer_written(&sub).n == 0);
}

/* clearing a bit leaves its neighbours, clearing a clear bit changes nothing, and a bit past the last the wire can
   carry is not touched */
static void bits_clear(void)
{
	kpnp_bits b;
	kpnp_bits before;

	memset(&b, 0, sizeof b);
	kpnp_bits_set(&b, 2);
	kpnp_bits_set(&b, 3);
	kpnp_bits_set(&b, 64);
	kpnp_bits_clear(&b, 3);
	TEST_CHECK(kpnp_bits_test(&b, 2) && !kpnp_bits_test(&b, 3) && kpnp_bits_test(&b, 64));
	kpnp_bits_clear(&b, 64);
	TEST_CHECK(kpnp_bits_highest(&b) == 3);
	kpnp_bits_clear(&b, 64);
	kpnp_bits_clear(&b, 0);
	TEST_CHECK(kpnp_bits_highest(&b) == 3 && kpnp_bits_test(&b, 2));
	kpnp_bits_set(&b, KPNP_BITSTR_MAX_BITS - 1u);
	kpnp_bits_clear(&b, KPNP_BITSTR_MAX_BITS - 1u);
	TEST_CHECK(kpnp_bits_highest(&b) == 3);

	/* a spare bit of the last word, set straight in the words: clearing bit 259 or a bit far past it leaves every
	   word as it was */
	b.w[KPNP_BITS_WORDS - 1u] |= UINT64_C(1) << (KPNP_BITSTR_MAX_BITS % KPNP_BITS_WORD_BITS);
	before = b;
	kpnp_bits_clear(&b, KPNP_BITSTR_MAX_BITS);
	kpnp_bits_clear(&b, 100000);
	TEST_CHECK(memcmp(&b, &before, sizeof b) == 0);
	kpnp_bits_clear(&b, 2);
	TEST_CHECK(kpnp_bits_highest(&b) == 0);
}

TEST_LIST = {
	{ "varint_accept_a2", varint_accept_a2 },
	{ "varint_reject", varint_reject },
	{ "varint_size_matches", varint_size_matches },
	{ "zigzag_size_matches", zigzag_size_matches },
	{ "varint_roundtrip", varint_roundtrip },
	{ "varint_canonical", varint_canonical },
	{ "groups_classify", groups_classify },
	{ "zigzag_a2", zigzag_a2 },
	{ "zigzag_roundtrip", zigzag_roundtrip },
	{ "bits_a2", bits_a2 },
	{ "bits_reject", bits_reject },
	{ "bits_helpers", bits_helpers },
	{ "bits_clear", bits_clear },
	{ "bits_roundtrip", bits_roundtrip },
	{ "bits_canonical", bits_canonical },
	{ "string_a2", string_a2 },
	{ "string_zero_byte", string_zero_byte },
	{ "run_any_bytes", run_any_bytes },
	{ "run_past_end", run_past_end },
	{ "run_max_limit", run_max_limit },
	{ "string_max_limit", string_max_limit },
	{ "span_has_zero", span_has_zero },
	{ "header_le", header_le },
	{ "sticky_error", sticky_error },
	{ "read_bytes_rest", read_bytes_rest },
	{ "read_retry", read_retry },
	{ "init_invalid", init_invalid },
	{ "reader_invalid_reads", reader_invalid_reads },
	{ "writer_overflow", writer_overflow },
	{ "writer_rewind", writer_rewind },
	{ "writer_finish", writer_finish },
	{ "fits_room", fits_room },
	{ "run_from_tail", run_from_tail },
	{ NULL, NULL }
};
