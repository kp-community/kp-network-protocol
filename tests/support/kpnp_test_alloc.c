/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "kpnp_test_alloc.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FILL_NEW 0xA5
#define FILL_DEAD 0xDD
#define FILL_CANARY 0x5C
#define CANARY_BYTES 8u
/* the canaries, and room to move the block up by one byte and then to its alignment */
#define OVERHEAD (2u * CANARY_BYTES + KPNP_ALIGN_MAX)

_Static_assert(SIZE_MAX - KPNP_ALLOC_MAX >= OVERHEAD, "a request the port allows, with the canaries, fits a size_t");

static bool request_ok(size_t bytes, size_t align)
{
	return bytes >= 1u && align >= 1u && align <= KPNP_ALIGN_MAX && (align & (align - 1u)) == 0u;
}

/* A slot never used, else the one released longest ago; NULL when every slot is live. */
static kpnp_test_alloc_slot *take_slot(kpnp_test_alloc *a)
{
	kpnp_test_alloc_slot *oldest = NULL;
	size_t i;

	if (a->used_slots < KPNP_TEST_ALLOC_SLOTS) {
		return &a->slots[a->used_slots++];
	}
	for (i = 0; i < KPNP_TEST_ALLOC_SLOTS; i++) {
		kpnp_test_alloc_slot *s = &a->slots[i];

		if (!s->live && (oldest == NULL || s->released_at < oldest->released_at)) {
			oldest = s;
		}
	}
	return oldest;
}

static bool over_budget(const kpnp_test_alloc *a, size_t bytes)
{
	return a->budget != 0u && (bytes > a->budget || a->live_bytes > a->budget - bytes);
}

/* Whether this call fails without being misuse: injected, over the budget, or larger than any object. */
static bool refused(kpnp_test_alloc *a, size_t bytes)
{
	bool fail = (a->fail_at != 0u && a->calls == a->fail_at) || over_budget(a, bytes) || bytes > KPNP_ALLOC_MAX;

	if (fail) {
		a->failed++;
	}
	return fail;
}

/* The block of bytes at align inside raw, after the head canary and at least one byte off malloc's own alignment
   (so that it is never aligned by luck), with both canaries and the block filled. */
static uint8_t *place(uint8_t *raw, size_t bytes, size_t align)
{
	uint8_t *p = raw + CANARY_BYTES + 1u;

	p += (align - (size_t)((uintptr_t)p % align)) % align;
	memset(raw, FILL_CANARY, (size_t)(p - raw));
	memset(p, FILL_NEW, bytes);
	memset(p + bytes, FILL_CANARY, CANARY_BYTES);
	return p;
}

static void *ta_allocate(void *ctx, size_t bytes, size_t align)
{
	kpnp_test_alloc *a = (kpnp_test_alloc *)ctx;
	kpnp_test_alloc_slot *s;
	uint8_t *raw;

	a->calls++;
	if (!request_ok(bytes, align)) {
		a->misuse |= KPNP_TEST_MISUSE_REQUEST;
		return NULL;
	}
	if (refused(a, bytes)) {
		return NULL;
	}
	s = take_slot(a);
	if (s == NULL) {
		a->misuse |= KPNP_TEST_MISUSE_TABLE_FULL;
		a->failed++;
		return NULL;
	}
	/* the new memory first, so that it cannot have the address of the block quarantined in the slot */
	raw = (uint8_t *)malloc(bytes + OVERHEAD);
	if (raw == NULL) {
		a->failed++;
		return NULL;
	}
	free(s->raw);
	s->raw = raw;
	s->p = place(raw, bytes, align);
	s->bytes = bytes;
	s->live = true;
	a->live_blocks++;
	a->live_bytes += bytes;
	if (a->live_bytes > a->peak_bytes) {
		a->peak_bytes = a->live_bytes;
	}
	return s->p;
}

static bool all_canary(const uint8_t *p, size_t n)
{
	size_t i;

	for (i = 0; i < n; i++) {
		if (p[i] != (uint8_t)FILL_CANARY) {
			return false;
		}
	}
	return true;
}

/* The misuse bits of the canaries of a live slot: 0 when both are intact. */
static uint32_t canaries(const kpnp_test_alloc_slot *s)
{
	uint32_t bits = 0u;

	if (!all_canary(s->raw, (size_t)(s->p - s->raw))) {
		bits |= KPNP_TEST_MISUSE_UNDERRUN;
	}
	if (!all_canary(s->p + s->bytes, CANARY_BYTES)) {
		bits |= KPNP_TEST_MISUSE_OVERRUN;
	}
	return bits;
}

/* The slot that holds p, live or quarantined; NULL when none does. */
static kpnp_test_alloc_slot *find_slot(kpnp_test_alloc *a, const void *p)
{
	size_t i;

	for (i = 0; i < a->used_slots; i++) {
		if (a->slots[i].raw != NULL && a->slots[i].p == p) {
			return &a->slots[i];
		}
	}
	return NULL;
}

static void ta_release(void *ctx, void *p, size_t bytes)
{
	kpnp_test_alloc *a = (kpnp_test_alloc *)ctx;
	kpnp_test_alloc_slot *s;

	a->releases++;
	if (p == NULL) {
		a->misuse |= KPNP_TEST_MISUSE_NULL;
		return;
	}
	s = find_slot(a, p);
	if (s == NULL) {
		a->misuse |= KPNP_TEST_MISUSE_UNKNOWN;
		return;
	}
	if (!s->live) {
		a->misuse |= KPNP_TEST_MISUSE_TWICE;
		return;
	}
	if (bytes != s->bytes) {
		a->misuse |= KPNP_TEST_MISUSE_SIZE;
	}
	a->misuse |= canaries(s);
	memset(s->p, FILL_DEAD, s->bytes);
	s->live = false;
	s->released_at = a->releases;
	a->live_blocks--;
	a->live_bytes -= s->bytes;
}

/* Frees the memory of every slot; returns how many slots were live, and adds the misuse bits of their canaries
   when check is set. */
static size_t free_all(kpnp_test_alloc *a, bool check)
{
	size_t live = 0u;
	size_t i;

	for (i = 0; i < a->used_slots; i++) {
		kpnp_test_alloc_slot *s = &a->slots[i];

		if (s->live) {
			live++;
			if (check) {
				a->misuse |= canaries(s);
			}
		}
		free(s->raw);
		s->raw = NULL;
		s->live = false;
	}
	return live;
}

void kpnp_test_alloc_init(kpnp_test_alloc *a, size_t fail_at, size_t budget)
{
	(void)free_all(a, false);
	memset(a, 0, sizeof *a);
	a->port.size = (uint32_t)sizeof a->port;
	a->port.ctx = a;
	a->port.allocate = ta_allocate;
	a->port.release = ta_release;
	a->fail_at = fail_at;
	a->budget = budget;
}

void kpnp_test_alloc_fail_next(kpnp_test_alloc *a)
{
	a->fail_at = a->calls + 1u;
}

bool kpnp_test_alloc_clean(const kpnp_test_alloc *a)
{
	return a->live_blocks == 0u && a->live_bytes == 0u && a->misuse == 0u;
}

size_t kpnp_test_alloc_drain(kpnp_test_alloc *a)
{
	size_t leaked = free_all(a, true);

	a->used_slots = 0u;
	a->live_blocks = 0u;
	a->live_bytes = 0u;
	return leaked;
}

void kpnp_test_alloc_describe(const kpnp_test_alloc *a, char *out, size_t cap)
{
	(void)snprintf(out, cap, "calls %" PRIu64 ", failed %" PRIu64 ", live %" PRIu64 " blocks / %" PRIu64
		" bytes, misuse 0x%08" PRIx32, (uint64_t)a->calls, (uint64_t)a->failed, (uint64_t)a->live_blocks,
		(uint64_t)a->live_bytes, a->misuse);
}
