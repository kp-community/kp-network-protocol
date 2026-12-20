/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.conv: a field's wire value to and from a float member (codec/kpnp_conv.h; kpnp/kpnp.h, "Float members").
   Cases named open_* test a rule the RFC does not state: the rounding from float to fixed point and to an angle. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_count.h"
#include "base/kpnp_f32.h"
#include "codec/kpnp_conv.h"
#include "kpnp_test_rand.h"
#include "kpnp_test_result.h"

#define SIGN64 (UINT64_C(1) << 63)
#define DIV_BIG (UINT64_C(1) << 32)

/* A form 0 field of encoding enc and param. */
static kpnp_lfield field(uint64_t enc, uint64_t param)
{
	kpnp_lfield f;

	memset(&f, 0, sizeof f);
	f.known = true;
	f.enc = enc;
	f.param = param;
	return f;
}

/* The member of the field: degrees for an angle, else a plain float one. */
static uint32_t ctype_of(kpnp_lfield f)
{
	return f.enc == 3u ? KPNP_CT_F32_DEG : KPNP_CT_F32;
}

static void to_is(kpnp_lfield f, uint64_t wire, float expect)
{
	float out = -1.0f;

	TEST_ASSERT(kpnp_conv_to_f32(&f, wire, ctype_of(f), &out) == KPNP_OK);
	TEST_CHECK(kpnp_f32_bits(out) == kpnp_f32_bits(expect));
	TEST_MSG("enc %llu param %llu wire %llu: %.9g, expected %.9g", (unsigned long long)f.enc,
	         (unsigned long long)f.param, (unsigned long long)wire, (double)out, (double)expect);
}

static void from_is(kpnp_lfield f, float v, uint64_t expect)
{
	uint64_t out = 12345u;

	TEST_ASSERT(kpnp_conv_from_f32(&f, v, ctype_of(f), &out) == KPNP_OK);
	TEST_CHECK(out == expect);
	TEST_MSG("enc %llu param %llu value %.9g: %llu, expected %llu", (unsigned long long)f.enc,
	         (unsigned long long)f.param, (double)v, (unsigned long long)out, (unsigned long long)expect);
}

static void from_range(kpnp_lfield f, float v)
{
	uint64_t out = 12345u;

	TEST_CHECK(kpnp_conv_from_f32(&f, v, ctype_of(f), &out) == KPNP_E_RANGE);
	TEST_MSG("enc %llu value %.9g", (unsigned long long)f.enc, (double)v);
}

static void to_divisors(void)
{
	to_is(field(0u, 8u), 12u, 1.5f);
	to_is(field(0u, 8u), 0u, 0.0f);
	to_is(field(0u, 0u), 7u, 7.0f);
	to_is(field(0u, 1u), 7u, 7.0f);
	to_is(field(0u, 255u), 1u, (float)(1.0 / 255.0));
	to_is(field(0u, 255u), 255u * 1000u, 1000.0f);
	to_is(field(0u, DIV_BIG), 3u * DIV_BIG, 3.0f);
	to_is(field(0u, DIV_BIG), 1u, 0x1p-32f);
	to_is(field(0u, 1u), UINT64_MAX, 0x1p64f);
	to_is(field(0u, 8u), 12u, 1.5f);
}

static void to_signed(void)
{
	to_is(field(1u, 8u), (uint64_t)-16, -2.0f);
	to_is(field(1u, 0u), (uint64_t)-1, -1.0f);
	to_is(field(1u, 1u), SIGN64, -0x1p63f);
	to_is(field(1u, DIV_BIG), (uint64_t)-3 * DIV_BIG, -3.0f);
	to_is(field(2u, 4u), (uint64_t)-2, -0.5f);
	to_is(field(2u, 4u), 10u, 2.5f);
	to_is(field(0u, 1u), SIGN64, 0x1p63f);
}

static void to_angles(void)
{
	to_is(field(3u, 8u), 64u, 90.0f);
	to_is(field(3u, 8u), 255u, 358.59375f);
	to_is(field(3u, 8u), 256u, 0.0f);
	to_is(field(3u, 8u), (uint64_t)-64, 270.0f);
	to_is(field(3u, 16u), 16384u, 90.0f);
	to_is(field(3u, 16u), 0xFFFFu, (float)(65535.0 * 360.0 / 65536.0));
	to_is(field(3u, 32u), UINT64_C(0x80000000), 180.0f);
	to_is(field(3u, 32u), UINT64_C(0xFFFFFFFF), 360.0f);
	/* the upper half turn is a number like any other (no RANGE) */
	to_is(field(3u, 16u), 49152u, 270.0f);
	to_is(field(3u, 32u), UINT64_C(0xC0000000), 270.0f);
	to_is(field(3u, 32u), UINT64_C(0xFFFFFFFF) + 1u, 0.0f);
}

static void from_fixed(void)
{
	from_is(field(0u, 8u), 1.5f, 12u);
	from_is(field(0u, 8u), 0.0f, 0u);
	from_is(field(0u, 0u), 7.0f, 7u);
	from_is(field(0u, 255u), 1000.0f, 255000u);
	from_is(field(0u, DIV_BIG), 3.0f, 3u * DIV_BIG);
	from_is(field(1u, 8u), -2.0f, (uint64_t)-16);
	from_is(field(2u, 4u), -0.5f, (uint64_t)-2);
	from_is(field(0u, 1u), 0x1p63f, SIGN64);
	from_is(field(1u, 1u), -0x1p63f, SIGN64);
	from_is(field(0u, 1u), 0x1.fffffep63f, UINT64_C(0xFFFFFF) << 40);
}

/* The rounding to a fixed-point integer is cut toward zero: the library's rule, which the RFC does not state. */
static void open_float_to_fixed_truncates(void)
{
	from_is(field(0u, 1u), 1.5f, 1u);
	from_is(field(0u, 1u), 2.5f, 2u);
	from_is(field(0u, 1u), 1.9999999f, 1u);
	from_is(field(1u, 1u), -1.5f, (uint64_t)-1);
	from_is(field(1u, 1u), -2.5f, (uint64_t)-2);
	from_is(field(1u, 1u), -0.9f, 0u);
	from_is(field(0u, 8u), 0.99f, 7u);
	from_is(field(0u, 8u), 0.124f, 0u);
	from_is(field(1u, 8u), -0.124f, 0u);
	from_is(field(1u, 8u), -0.13f, (uint64_t)-1);
	from_is(field(0u, 4u), -0.2f, 0u);
}

/* An angle: v times 2^bits / 360 cut toward zero, then modulo 2^bits. */
static void open_float_to_angle_truncates(void)
{
	kpnp_lfield a8 = field(3u, 8u);

	from_is(a8, 90.0f, 64u);
	from_is(a8, 180.0f, 128u);
	from_is(a8, 360.0f, 0u);
	from_is(a8, 359.0f, 255u);
	from_is(a8, 0.5f, 0u);
	from_is(a8, -0.5f, 0u);
	from_is(a8, -1.0f, 0u);
	from_is(a8, -2.0f, 255u);
	from_is(a8, -90.0f, 192u);
	from_is(a8, 450.0f, 64u);
	from_is(field(3u, 16u), 90.0f, 16384u);
	from_is(field(3u, 16u), -90.0f, 49152u);
	from_is(field(3u, 32u), 1.0f, 11930464u);
	from_is(field(3u, 32u), -1.0f, DIV_BIG - 11930464u);
	from_is(field(3u, 16u), 270.0f, 49152u);
	from_is(field(3u, 32u), 270.0f, UINT64_C(0xC0000000));
}

static void from_nonfinite_and_range(void)
{
	kpnp_lfield u = field(0u, 1u);
	kpnp_lfield s = field(1u, 1u);
	kpnp_lfield a = field(3u, 16u);
	const uint32_t bad[] = {0x7FC00000u, 0xFFC00000u, 0x7F800001u, 0x7F800000u, 0xFF800000u};
	size_t i;

	for (i = 0u; i < COUNT_OF(bad); i++) {
		from_range(u, kpnp_f32_from_bits(bad[i]));
		from_range(s, kpnp_f32_from_bits(bad[i]));
		from_range(a, kpnp_f32_from_bits(bad[i]));
			}
	from_is(u, -0.0f, 0u);
	from_is(field(0u, 4u), -0.2f, 0u); /* the truncated integer is 0, not below it */
	from_is(s, -0.0f, 0u);
	from_is(a, -0.0f, 0u);
	from_range(u, -1.0f);
	from_range(u, -1000.0f);
	from_range(u, 0x1p64f);
	from_range(u, 0x1p100f);
	from_range(s, 0x1p63f);
	from_range(s, -0x1.000002p63f);
	from_range(field(0u, DIV_BIG), 0x1p32f);
	from_range(field(1u, DIV_BIG), 0x1p31f);
	from_range(field(1u, DIV_BIG), 3.4e38f);
	from_range(a, 0x1p63f);
	from_range(field(3u, 32u), 1e38f);
	from_is(field(1u, DIV_BIG), -0x1p30f, (uint64_t)(-(INT64_C(1) << 62)));
}

static void invalid_arguments(void)
{
	kpnp_lfield f = field(0u, 8u);
	kpnp_lfield g;
	float out;
	uint64_t w;
	const uint32_t ctypes[] = {0u, KPNP_CT_I8, KPNP_CT_U64, KPNP_CT_BYTES, 99u};
	uint64_t enc;
	uint64_t bits;
	size_t i;

	TEST_CHECK(kpnp_conv_to_f32(NULL, 1u, KPNP_CT_F32, &out) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_conv_to_f32(&f, 1u, KPNP_CT_F32, NULL) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_conv_from_f32(NULL, 1.0f, KPNP_CT_F32, &w) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_conv_from_f32(&f, 1.0f, KPNP_CT_F32, NULL) == KPNP_E_INVALID);
	/* a real field is held as it is by either float member; an angle needs the degree one */
	TEST_CHECK(kpnp_conv_to_f32(&f, 12u, KPNP_CT_F32_DEG, &out) == KPNP_OK && out == 1.5f);
	TEST_CHECK(kpnp_conv_from_f32(&f, 1.5f, KPNP_CT_F32_DEG, &w) == KPNP_OK && w == 12u);
	g = field(3u, 8u);
	TEST_CHECK(kpnp_conv_to_f32(&g, 1u, KPNP_CT_F32, &out) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_conv_from_f32(&g, 1.0f, KPNP_CT_F32, &w) == KPNP_E_INVALID);
	for (i = 0u; i < COUNT_OF(ctypes); i++) {
		TEST_CHECK(kpnp_conv_to_f32(&f, 1u, ctypes[i], &out) == KPNP_E_INVALID);
		TEST_CHECK(kpnp_conv_from_f32(&f, 1.0f, ctypes[i], &w) == KPNP_E_INVALID);
	}
	/* an angle has 8 to 32 bits */
	for (bits = 0u; bits <= 65u; bits++) {
		g = field(3u, bits);
		TEST_CHECK((kpnp_conv_to_f32(&g, 1u, KPNP_CT_F32_DEG, &out) == KPNP_OK) == (bits >= 8u && bits <= 32u));
		TEST_CHECK((kpnp_conv_from_f32(&g, 1.0f, KPNP_CT_F32_DEG, &w) == KPNP_OK) == (bits >= 8u && bits <= 32u));
	}
	/* form 1, form 2 and encodings 4 and 5 are not converted here */
	for (enc = 4u; enc <= 5u; enc++) {
		g = field(enc, 8u);
		TEST_CHECK(kpnp_conv_to_f32(&g, 1u, KPNP_CT_F32, &out) == KPNP_E_INVALID);
		TEST_CHECK(kpnp_conv_from_f32(&g, 1.0f, KPNP_CT_F32, &w) == KPNP_E_INVALID);
	}
	for (enc = 1u; enc <= 2u; enc++) {
		g = field(0u, 8u);
		g.form = enc;
		TEST_CHECK(kpnp_conv_to_f32(&g, 1u, KPNP_CT_F32, &out) == KPNP_E_INVALID);
		TEST_CHECK(kpnp_conv_from_f32(&g, 1.0f, KPNP_CT_F32, &w) == KPNP_E_INVALID);
	}
}

/* A wire value that a binary32 holds exactly goes to a float and back unchanged: an integer of 24 bits at a
   power-of-two divisor, and an angle of few enough bits that its degrees are exact. */
static void property_round_trip(void)
{
	kpnp_test_rand r = kpnp_test_rand_seed(0x2D6C0A7Bu);
	int i;

	for (i = 0; i < 2000; i++) {
		uint64_t div = UINT64_C(1) << (kpnp_test_rand_next(&r) % 12u);
		uint64_t enc = kpnp_test_rand_next(&r) % 3u;
		uint64_t mag = kpnp_test_rand_next(&r) % (UINT64_C(1) << 23);
		uint64_t wire = enc != 0u && (kpnp_test_rand_next(&r) & 1u) != 0u ? (uint64_t)0 - mag : mag;
		kpnp_lfield f = field(enc, div);
		float x;
		uint64_t back;

		TEST_ASSERT(kpnp_conv_to_f32(&f, wire, KPNP_CT_F32, &x) == KPNP_OK);
		TEST_ASSERT(kpnp_conv_from_f32(&f, x, KPNP_CT_F32, &back) == KPNP_OK);
		TEST_CHECK(back == wire);
	}
	for (i = 0; i < 2000; i++) {
		uint64_t bits = 8u + kpnp_test_rand_next(&r) % 5u;
		uint64_t wire = kpnp_test_rand_next(&r) & ((UINT64_C(1) << bits) - 1u);
		kpnp_lfield f = field(3u, bits);
		float x;
		uint64_t back;

		TEST_ASSERT(kpnp_conv_to_f32(&f, wire, KPNP_CT_F32_DEG, &x) == KPNP_OK);
		TEST_ASSERT(kpnp_conv_from_f32(&f, x, KPNP_CT_F32_DEG, &back) == KPNP_OK);
		TEST_CHECK(back == wire);
	}
}

TEST_LIST = {
	{"to_divisors", to_divisors},
	{"to_signed", to_signed},
	{"to_angles", to_angles},
		{"from_fixed", from_fixed},
	{"open_float_to_fixed_truncates", open_float_to_fixed_truncates},
	{"open_float_to_angle_truncates", open_float_to_angle_truncates},
	{"from_nonfinite_and_range", from_nonfinite_and_range},
		{"invalid_arguments", invalid_arguments},
	{"property_round_trip", property_round_trip},
	{NULL, NULL}
};
