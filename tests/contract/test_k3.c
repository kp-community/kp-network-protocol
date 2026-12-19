/* SPDX-License-Identifier: GPL-2.0-or-later */
/* contract.k3: the contract of port K3 (k3_contract.h) on the seeded test generator and on the operating system's
   source, the test generator's own behaviour (the splitmix64 stream, failing the Nth call), and that the suite
   finds a source that breaks the contract. */

#include <inttypes.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "k3_contract.h"
#include "kpnp_os_random.h"
#include "kpnp_test_random.h"

#define MAKER_SLOTS 4u

static kpnp_test_random gens[MAKER_SLOTS];

static void make(void *ctx, unsigned slot, uint64_t seed, kpnp_random *out)
{
	(void)ctx;
	kpnp_test_random_init(&gens[slot], seed, 0u);
	*out = gens[slot].port;
}

static const kpnp_k3_seeded maker = { NULL, make };

static void check_contract(const kpnp_random *r, const kpnp_k3_seeded *seeded)
{
	kpnp_test_check c;

	kpnp_k3_contract(r, seeded, &c);
	TEST_CHECK(c.checks > 20u);
	TEST_CHECK_(c.failed == 0u, "contract failed %" PRIu64 " of %" PRIu64 " checks, the first: %s",
		(uint64_t)c.failed, (uint64_t)c.checks, c.first);
}

static void seeded_generator(void)
{
	kpnp_test_random r;

	kpnp_test_random_init(&r, UINT64_C(0xC0FFEE), 0u);
	check_contract(&r.port, &maker);
	TEST_CHECK(r.calls > 20u);
}

static void os_random(void)
{
	kpnp_random r;

	kpnp_os_random_init(&r);
	check_contract(&r, NULL);
}

/* The first values of splitmix64 from seed 0 (a published sequence), written least significant byte first. */
static void stream_bytes(void)
{
	static const uint8_t want[24] = {
		0xAF, 0xCD, 0x1D, 0x7B, 0x39, 0xA8, 0x20, 0xE2,
		0xF4, 0x65, 0xB9, 0xA1, 0x6A, 0x9E, 0x78, 0x6E,
		0x4F, 0x45, 0x09, 0x80, 0x18, 0x5D, 0xC4, 0x06
	};
	uint8_t got[24];
	kpnp_test_random r;

	kpnp_test_random_init(&r, 0u, 0u);
	TEST_CHECK(r.port.size == (uint32_t)sizeof r.port && r.port.pad == 0u && r.port.ctx == &r);
	TEST_CHECK(r.port.fill(r.port.ctx, kpnp_mspan_of(got, sizeof got)) == KPNP_OK);
	TEST_CHECK(memcmp(got, want, sizeof want) == 0);
}

/* Each call takes one draw for each 8 bytes it asks for: a span of 4 uses a whole draw, the rest is dropped. */
static void draws_per_call(void)
{
	uint8_t one[16];
	uint8_t parts[16];
	kpnp_test_random a;
	kpnp_test_random b;

	kpnp_test_random_init(&a, 7u, 0u);
	kpnp_test_random_init(&b, 7u, 0u);
	TEST_CHECK(a.port.fill(a.port.ctx, kpnp_mspan_of(one, 16u)) == KPNP_OK);
	TEST_CHECK(b.port.fill(b.port.ctx, kpnp_mspan_of(parts, 4u)) == KPNP_OK);
	TEST_CHECK(b.port.fill(b.port.ctx, kpnp_mspan_of(parts + 8, 8u)) == KPNP_OK);
	TEST_CHECK(memcmp(one, parts, 4u) == 0 && memcmp(one + 8, parts + 8, 8u) == 0);
	TEST_CHECK(a.calls == 1u && b.calls == 2u);
}

static void fail_nth(void)
{
	size_t n;

	for (n = 1u; n <= 20u; n++) {
		uint8_t buf[8];
		size_t i;

		kpnp_test_random r;

		kpnp_test_random_init(&r, 99u, n);
		for (i = 1u; i <= 25u; i++) {
			kpnp_result res;

			memset(buf, 0xEE, sizeof buf);
			res = r.port.fill(r.port.ctx, kpnp_mspan_of(buf, sizeof buf));
			if (i == n) {
				TEST_CHECK_(res == KPNP_E_RANDOM, "call %" PRIu64 " of fail_at %" PRIu64, (uint64_t)i, (uint64_t)n);
				TEST_CHECK(buf[0] == 0xEE && buf[7] == 0xEE);
			} else {
				TEST_CHECK_(res == KPNP_OK, "call %" PRIu64 " of fail_at %" PRIu64, (uint64_t)i, (uint64_t)n);
			}
		}
		TEST_CHECK(r.calls == 25u);
	}
}

static void empty_and_null_spans(void)
{
	kpnp_test_random r;
	kpnp_random os;

	kpnp_test_random_init(&r, 1u, 0u);
	kpnp_os_random_init(&os);
	TEST_CHECK(r.port.fill(r.port.ctx, kpnp_mspan_of(NULL, 0u)) == KPNP_OK);
	TEST_CHECK(os.fill(os.ctx, kpnp_mspan_of(NULL, 0u)) == KPNP_OK);
	TEST_CHECK(r.port.fill(r.port.ctx, kpnp_mspan_of(NULL, 4u)) == KPNP_E_INVALID);
	TEST_CHECK(os.fill(os.ctx, kpnp_mspan_of(NULL, 4u)) == KPNP_E_INVALID);
}

/* Sources that break the contract. */
static kpnp_result fill_zero(void *ctx, kpnp_mspan out)
{
	(void)ctx;
	if (out.n != 0u) {
		memset(out.p, 0, out.n);
	}
	return KPNP_OK;
}

static kpnp_result fill_half(void *ctx, kpnp_mspan out)
{
	kpnp_random *src = (kpnp_random *)ctx;

	return src->fill(src->ctx, kpnp_mspan_of(out.p, out.n / 2u));
}

static kpnp_result fill_too_far(void *ctx, kpnp_mspan out)
{
	kpnp_random *src = (kpnp_random *)ctx;

	return src->fill(src->ctx, kpnp_mspan_of(out.p, out.n + 1u));
}

static kpnp_result fill_fails(void *ctx, kpnp_mspan out)
{
	(void)ctx;
	(void)out;
	return KPNP_E_RANDOM;
}

static void make_deaf(void *ctx, unsigned slot, uint64_t seed, kpnp_random *out)
{
	(void)seed;
	make(ctx, slot, UINT64_C(77), out);
}

static kpnp_test_check run_on(const kpnp_random *r, const kpnp_k3_seeded *seeded)
{
	kpnp_test_check c;

	kpnp_k3_contract(r, seeded, &c);
	return c;
}

static void suite_finds_faults(void)
{
	static const kpnp_k3_seeded deaf = { NULL, make_deaf };
	kpnp_test_random good;
	kpnp_random bad;
	kpnp_test_check c;

	kpnp_test_random_init(&good, 5u, 0u);
	memset(&bad, 0, sizeof bad);
	bad.size = (uint32_t)sizeof bad;
	bad.fill = fill_zero;
	c = run_on(&bad, NULL);
	TEST_CHECK(c.failed > 0u && c.first[0] != '\0');

	bad.ctx = &good.port;
	bad.fill = fill_half;
	TEST_CHECK(run_on(&bad, NULL).failed > 0u);

	/* one byte too many is written past the span: into the guard the suite keeps there */
	bad.fill = fill_too_far;
	TEST_CHECK(run_on(&bad, NULL).failed > 0u);

	bad.fill = fill_fails;
	TEST_CHECK(run_on(&bad, NULL).failed > 0u);

	bad.fill = good.port.fill;
	bad.ctx = good.port.ctx;
	bad.pad = 1u;
	TEST_CHECK(run_on(&bad, NULL).failed > 0u);

	/* a seeded maker that ignores its seed gives one stream for every seed */
	TEST_CHECK(run_on(&good.port, &deaf).failed > 0u);
	TEST_CHECK(run_on(&good.port, &maker).failed == 0u);
}

/* What the suite cannot find: a counter (one count for each 8 bytes, least significant byte first) is as
   predictable as a source can be, and passes. */
static uint64_t counter;

static kpnp_result fill_counter(void *ctx, kpnp_mspan out)
{
	size_t i;

	(void)ctx;
	for (i = 0; i < out.n; i++) {
		if (i % 8u == 0u) {
			counter++;
		}
		out.p[i] = (uint8_t)(counter >> (8u * (i % 8u)));
	}
	return KPNP_OK;
}

static void counter_passes(void)
{
	kpnp_random r;

	memset(&r, 0, sizeof r);
	r.size = (uint32_t)sizeof r;
	r.fill = fill_counter;
	TEST_CHECK(run_on(&r, NULL).failed == 0u);
}

TEST_LIST = {
	{ "seeded_generator", seeded_generator },
	{ "os_random", os_random },
	{ "stream_bytes", stream_bytes },
	{ "draws_per_call", draws_per_call },
	{ "fail_nth", fail_nth },
	{ "empty_and_null_spans", empty_and_null_spans },
	{ "suite_finds_faults", suite_finds_faults },
	{ "counter_passes", counter_passes },
	{ NULL, NULL }
};
