/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "k3_contract.h"

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#define GUARD 16u
#define MAX_SPAN 4096u
#define SEEDED_SLOTS 4u
#define SEEDED_STREAM 189u   /* the sum of the chunks of stream() */

static const size_t spans[] = { 1, 4, 16, 255, MAX_SPAN };
static const uint8_t patterns[] = { 0x00, 0xFF, 0xA5, 0x5A, 0x01, 0x80, 0x3C, 0xC3 };

#define N_SPANS (sizeof spans / sizeof spans[0])
#define N_PATTERNS (sizeof patterns / sizeof patterns[0])

/* Fills a span of n bytes inside a buffer whose guard bytes hold pattern; the span too starts as pattern. */
static kpnp_result draw(const kpnp_random *r, uint8_t *buf, size_t n, uint8_t pattern)
{
	memset(buf, pattern, n + 2u * GUARD);
	return r->fill(r->ctx, kpnp_mspan_of(buf + GUARD, n));
}

static bool guards_intact(const uint8_t *buf, size_t n, uint8_t pattern)
{
	size_t i;

	for (i = 0; i < GUARD; i++) {
		if (buf[i] != pattern || buf[GUARD + n + i] != pattern) {
			return false;
		}
	}
	return true;
}

/* Every byte of a span of n is written: a byte left as it was equals its pattern in every run. */
static void span_written(const kpnp_random *r, kpnp_test_check *c, size_t n)
{
	uint8_t buf[MAX_SPAN + 2u * GUARD];
	bool same[MAX_SPAN];
	bool written = true;
	size_t i;
	size_t p;

	for (i = 0; i < n; i++) {
		same[i] = true;
	}
	for (p = 0; p < N_PATTERNS; p++) {
		KPNP_TEST_CHECK(c, draw(r, buf, n, patterns[p]) == KPNP_OK);
		KPNP_TEST_CHECK(c, guards_intact(buf, n, patterns[p]));
		for (i = 0; i < n; i++) {
			same[i] = same[i] && buf[GUARD + i] == patterns[p];
		}
	}
	for (i = 0; i < n; i++) {
		written = written && !same[i];
	}
	KPNP_TEST_CHECK(c, written);
}

static void draws_differ(const kpnp_random *r, kpnp_test_check *c, size_t n)
{
	uint8_t first[MAX_SPAN + GUARD];   /* room for a source that writes past the span (span_written finds it) */
	uint8_t second[MAX_SPAN + GUARD];

	memset(first, 0, sizeof first);
	memset(second, 0, sizeof second);
	KPNP_TEST_CHECK(c, r->fill(r->ctx, kpnp_mspan_of(first, n)) == KPNP_OK);
	KPNP_TEST_CHECK(c, r->fill(r->ctx, kpnp_mspan_of(second, n)) == KPNP_OK);
	KPNP_TEST_CHECK(c, memcmp(first, second, n) != 0);
}

/* The bytes generator g gives for spans of several lengths, one after the other. */
static void stream(const kpnp_random *g, kpnp_test_check *c, uint8_t *out)
{
	static const size_t chunk[] = { 1, 7, 8, 9, 64, 100 };
	size_t used = 0u;
	size_t i;

	for (i = 0; i < sizeof chunk / sizeof chunk[0]; i++) {
		KPNP_TEST_CHECK(c, g->fill(g->ctx, kpnp_mspan_of(out + used, chunk[i])) == KPNP_OK);
		used += chunk[i];
	}
	KPNP_TEST_CHECK(c, used == SEEDED_STREAM);
}

static void seeded_checks(kpnp_test_check *c, const kpnp_k3_seeded *m)
{
	static const uint64_t seeds[SEEDED_SLOTS] = { 0x1234, 0x1234, 0x1235, 0 };
	kpnp_random g[SEEDED_SLOTS];
	uint8_t s[SEEDED_SLOTS][SEEDED_STREAM];
	bool started = true;
	unsigned i;

	KPNP_TEST_CHECK(c, m->start != NULL);
	if (m->start == NULL) {
		return;
	}
	memset(g, 0, sizeof g);
	memset(s, 0, sizeof s);
	for (i = 0; i < SEEDED_SLOTS; i++) {
		m->start(m->ctx, i, seeds[i], &g[i]);
		started = started && g[i].fill != NULL;
	}
	KPNP_TEST_CHECK(c, started);
	if (!started) {
		return;
	}
	for (i = 0; i < SEEDED_SLOTS; i++) {
		stream(&g[i], c, s[i]);
	}
	KPNP_TEST_CHECK(c, memcmp(s[0], s[1], SEEDED_STREAM) == 0);
	KPNP_TEST_CHECK(c, memcmp(s[0], s[2], SEEDED_STREAM) != 0);
	KPNP_TEST_CHECK(c, memcmp(s[0], s[3], SEEDED_STREAM) != 0);
	KPNP_TEST_CHECK(c, memcmp(s[2], s[3], SEEDED_STREAM) != 0);
}

static bool struct_ok(const kpnp_random *r, kpnp_test_check *c)
{
	KPNP_TEST_CHECK(c, r->size == (uint32_t)sizeof *r);
	KPNP_TEST_CHECK(c, r->pad == 0u);
	KPNP_TEST_CHECK(c, r->fill != NULL);
	return r->size == (uint32_t)sizeof *r && r->fill != NULL;
}

void kpnp_k3_contract(const kpnp_random *r, const kpnp_k3_seeded *seeded, kpnp_test_check *out)
{
	size_t i;

	kpnp_test_check_init(out);
	KPNP_TEST_CHECK(out, r != NULL);
	if (r == NULL || !struct_ok(r, out)) {
		return;
	}
	KPNP_TEST_CHECK(out, r->fill(r->ctx, kpnp_mspan_of(NULL, 0u)) == KPNP_OK);
	for (i = 0; i < N_SPANS; i++) {
		span_written(r, out, spans[i]);
	}
	draws_differ(r, out, 16u);
	draws_differ(r, out, MAX_SPAN);
	if (seeded != NULL) {
		seeded_checks(out, seeded);
	}
}
