/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.wide: the arithmetic under the bindings (kpnp_wide.h, kpnp_ctype.h, and the float arithmetic of
   kpnp_f32.h): products in 128 bits, the members' ranges, angles, a binary32 times a scale, and the registered range
   a member holds. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_count.h"
#include "base/kpnp_ctype.h"
#include "base/kpnp_f32.h"
#include "base/kpnp_wide.h"
#include "kpnp/registry.h"

typedef struct muldiv_case {
	uint64_t a, b, d;
	bool ok;
	uint64_t q;
} muldiv_case;

/* The product is formed in 128 bits: no wrap, a quotient past 64 bits is refused, and the quotient is floored. */
static void mul_div_wide(void)
{
	const uint64_t max = UINT64_MAX;
	const muldiv_case cases[] = {
		{max, max, max, true, max},
		{max, max, (uint64_t)1 << 63, false, 0u},
		{max, max, max - 1u, false, 0u},
		{max - 1u, max, max, true, max - 1u},
		{max, 255u, 255u, true, max},
		{max, 2u, 3u, true, UINT64_C(0xAAAAAAAAAAAAAAAA)},
		{(uint64_t)1 << 63, (uint64_t)1 << 63, (uint64_t)1 << 63, true, (uint64_t)1 << 63},
		{(uint64_t)1 << 63, (uint64_t)1 << 63, (uint64_t)1 << 62, false, 0u},
		{(uint64_t)1 << 32, (uint64_t)1 << 32, (uint64_t)1 << 32, true, (uint64_t)1 << 32},
		{3u, 5u, 2u, true, 7u},
		{0u, max, 1u, true, 0u},
		{max, 0u, 1u, true, 0u},
		{max, max, 1u, false, 0u},
		{max, 1u, max, true, 1u},
		{1u, 1u, max, true, 0u},
		{UINT64_C(0x123456789ABCDEF0), UINT64_C(0xFEDCBA9876543210), UINT64_C(0xFFFFFFFFFFFFFFC5), true,
		 UINT64_C(0x121FA00AD77D7426)},
		{5u, 5u, 0u, false, 0u},
	};
	size_t i;

	for (i = 0u; i < COUNT_OF(cases); i++) {
		uint64_t q = 12345u;
		bool ok = kpnp_mul_div_u64(cases[i].a, cases[i].b, cases[i].d, &q);

		TEST_CHECK_(ok == cases[i].ok, "case %u: ok %d", (unsigned)i, (int)ok);
		if (ok) {
			TEST_CHECK_(q == cases[i].q, "case %u: %llx", (unsigned)i, (unsigned long long)q);
		} else {
			TEST_CHECK_(q == 12345u, "case %u: q kept", (unsigned)i);
		}
	}
}

/* A number against the members it fits, at the edges of each. */
static void member_edges(void)
{
	static const struct {
		uint32_t ct;
		bool neg;
		uint64_t mag;
		bool fits;
	} cases[] = {
		{KPNP_CT_I8, false, 127u, true},          {KPNP_CT_I8, false, 128u, false},
		{KPNP_CT_I8, true, 128u, true},           {KPNP_CT_I8, true, 129u, false},
		{KPNP_CT_U8, false, 255u, true},          {KPNP_CT_U8, false, 256u, false},
		{KPNP_CT_U8, true, 1u, false},            {KPNP_CT_I16, true, 32768u, true},
		{KPNP_CT_I16, false, 32768u, false},      {KPNP_CT_U16, false, 65535u, true},
		{KPNP_CT_I32, false, 2147483647u, true},  {KPNP_CT_I32, true, 2147483648u, true},
		{KPNP_CT_I32, true, 2147483649u, false},  {KPNP_CT_U32, false, 4294967295u, true},
		{KPNP_CT_U32, false, 4294967296u, false}, {KPNP_CT_I64, true, (uint64_t)1 << 63, true},
		{KPNP_CT_I64, false, (uint64_t)1 << 63, false}, {KPNP_CT_U64, false, UINT64_MAX, true},
		{KPNP_CT_U64, true, 1u, false},
	};
	size_t i;

	for (i = 0u; i < COUNT_OF(cases); i++) {
		kpnp_sm v;
		uint8_t buf[8];

		v.neg = cases[i].neg;
		v.mag = cases[i].mag;
		TEST_CHECK_(kpnp_sm_fits(v, cases[i].ct) == cases[i].fits, "case %u", (unsigned)i);
		if (cases[i].fits) {
			kpnp_sm back;

			kpnp_sm_store(buf, cases[i].ct, kpnp_sm_pattern(v));
			back = kpnp_sm_load(buf, cases[i].ct);
			TEST_CHECK_(back.neg == v.neg && back.mag == v.mag, "case %u: store and load", (unsigned)i);
		}
	}
	TEST_CHECK(kpnp_ct_size(KPNP_CT_BYTES, 5u) == 9u && kpnp_ct_size(KPNP_CT_F32_DEG, 0u) == 4u);
	TEST_CHECK(kpnp_ct_size(KPNP_CT_BYTES, SIZE_MAX) == 0u);
}

/* A form 1 value times a scale, and an integer over a scale, rounded as the header says. */
static void float_scaling(void)
{
	static const struct {
		uint32_t bits;
		uint64_t s;
		bool ok;
		bool neg;
		uint64_t mag;
	} times[] = {
		{0x3F800000u, 255u, true, false, 255u},          /* 1.0 */
		{0x3F000000u, 3u, true, false, 1u},              /* 0.5 * 3 = 1.5 */
		{0xC0200000u, 2u, true, true, 5u},               /* -2.5 * 2 */
		{0xBF000000u, 1u, true, false, 0u},              /* -0.5, toward zero: 0, not -0 */
		{0x00000001u, UINT64_MAX, true, false, 0u},      /* the smallest subnormal */
		{0x5F000000u, 1u, true, false, (uint64_t)1 << 63}, /* 2^63 */
		{0x5F800000u, 1u, false, false, 0u},             /* 2^64 */
		{0x5F000000u, 2u, false, false, 0u},
		{0x5F7FFFFFu, 1u, true, false, UINT64_C(0xFFFFFF0000000000)}, /* the greatest below 2^64 */
		{0x7F800000u, 7u, true, false, 0u},              /* infinity: read as zero (7.3) */
		{0x7FC00000u, 7u, true, false, 0u},              /* a NaN */
		{0x80000000u, 7u, true, false, 0u},              /* -0 */
		{0x3F800000u, 0u, true, false, 0u},
	};
	size_t i;

	for (i = 0u; i < COUNT_OF(times); i++) {
		kpnp_sm v;
		bool ok = kpnp_f32_times(times[i].bits, times[i].s, &v);

		TEST_CHECK_(ok == times[i].ok, "times %u: ok", (unsigned)i);
		if (ok) {
			TEST_CHECK_(v.neg == times[i].neg && v.mag == times[i].mag, "times %u: %llx", (unsigned)i,
			            (unsigned long long)v.mag);
		}
	}
	{
		kpnp_sm ten = {false, 10u};
		kpnp_sm minus = {true, 1u};
		kpnp_sm zero = {false, 0u};

		TEST_CHECK(kpnp_f32_over(ten, 4u) == 0x40200000u);    /* 2.5 */
		TEST_CHECK(kpnp_f32_over(minus, 8u) == 0xBE000000u);  /* -0.125 */
		TEST_CHECK(kpnp_f32_over(zero, 8u) == 0u);
		TEST_CHECK(kpnp_f32_over(ten, 3u) == 0x40555555u);    /* 3.3333333 to the nearest binary32 */
	}
}

/* An angle moves between scales by dropping or adding low bits, and a member holds it as the header says. */
static void angle_moves(void)
{
	TEST_CHECK(kpnp_angle_move(0xFFFFu, 16u, 16u) == 0xFFFFu);
	TEST_CHECK(kpnp_angle_move(0x1FFFFu, 16u, 16u) == 0xFFFFu); /* modulo 2^bits */
	TEST_CHECK(kpnp_angle_move(0x8000u, 16u, 8u) == 0x80u);
	TEST_CHECK(kpnp_angle_move(0x80u, 8u, 16u) == 0x8000u);
	TEST_CHECK(kpnp_angle_move(UINT64_MAX, 64u, 8u) == 0xFFu);
	TEST_CHECK(kpnp_angle_move(0xFFu, 8u, 64u) == UINT64_C(0xFF00000000000000));
	TEST_CHECK(kpnp_angle_member(0x80u, 8u, KPNP_CT_I16) == UINT64_C(0xFFFFFFFFFFFFFF80));
	TEST_CHECK(kpnp_angle_member(0x80u, 8u, KPNP_CT_U16) == 0x80u);
	TEST_CHECK(kpnp_angle_member(0x7Fu, 8u, KPNP_CT_I16) == 0x7Fu);
	TEST_CHECK(kpnp_angle_member(UINT64_MAX, 64u, KPNP_CT_I64) == UINT64_MAX);
}

/* 7.4, 16: a registered range is held when each end it states, at the scale, fits the member; an entry with only a
   min or only a max binds that end. */
static void range_ends(void)
{
	kpnp_reg_name both;
	kpnp_reg_name only_min;
	kpnp_reg_name only_max;
	kpnp_reg_name none;

	memset(&both, 0, sizeof both);
	both.has_min = 1u;
	both.has_max = 1u;
	both.min = -3;
	both.max = 100;
	only_min = both;
	only_min.has_max = 0u;
	only_max = both;
	only_max.has_min = 0u;
	memset(&none, 0, sizeof none);
	TEST_CHECK(kpnp_range_holds(&both, 1u, KPNP_CT_I8));
	TEST_CHECK(!kpnp_range_holds(&both, 1u, KPNP_CT_U8));    /* -3 */
	TEST_CHECK(!kpnp_range_holds(&both, 2u, KPNP_CT_I8));    /* 200 */
	TEST_CHECK(kpnp_range_holds(&both, 2u, KPNP_CT_I16));
	TEST_CHECK(kpnp_range_holds(&both, 0u, KPNP_CT_I8));     /* scale 0 read as 1 */
	TEST_CHECK(!kpnp_range_holds(&only_min, 1u, KPNP_CT_U8));
	TEST_CHECK(kpnp_range_holds(&only_min, 100u, KPNP_CT_I16)); /* the max is not stated: -300 only */
	TEST_CHECK(!kpnp_range_holds(&only_min, 100u, KPNP_CT_I8));
	TEST_CHECK(kpnp_range_holds(&only_max, 1u, KPNP_CT_U8));    /* the min is not stated */
	TEST_CHECK(!kpnp_range_holds(&only_max, 3u, KPNP_CT_U8));   /* 300 */
	TEST_CHECK(kpnp_range_holds(&none, UINT64_MAX, KPNP_CT_I8));
	TEST_CHECK(!kpnp_range_holds(&both, UINT64_MAX, KPNP_CT_I64)); /* past 64 bits */
}

TEST_LIST = {
	{"mul_div_wide", mul_div_wide},
	{"member_edges", member_edges},
	{"float_scaling", float_scaling},
	{"angle_moves", angle_moves},
	{"range_ends", range_ends},
	{NULL, NULL}};
