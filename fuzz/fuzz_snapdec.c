/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The fuzz target of the client's snapshot decoder (sm/kpnp_snapdec.h; RFC 8.1 to 8.4) over the classes and the
   baseline of Appendix A.2, judged by the reference model (kpnp_test_refmodel.h), written from the RFC alone. The
   input is:

     b0     bits 0 and 1: the client's "history" less one (1 to 4); bits 2 to 4: its "max_parts" less one (1 to 8);
            bits 5 and 6, when not both zero: a pool of 768 bytes shifted left by them (1536 to 6144), in chunks of
            256 bytes when bit 7 is set and of 512 when it is clear, so that snapshots are dropped for room and a
            snapshot with no base can be one the decoder cannot hold
     then SNAP bodies, each a length byte and that many bytes (a length past the input takes what is left)

   The decoder reads the bodies in turn, for level 1 and 32 entity numbers, until it refuses one. For the bodies of
   each snapshot number that the decoder takes or refuses:
     - a snapshot it makes complete is the model's reading of the same bodies over the model's map of the same base
       (kref_snap_apply gives KREF_OK), entity by entity and field by field (fuzz_snapdec_oracle.h).
   Refusals are not judged here: the model leaves the registry's ranges (7.4) aside, so a value the decoder refuses
   by its range the model takes; unit.snapdec judges each protocol error of 8.2 and 8.4 against the model.
   The same entry point is linked into the libFuzzer binary fuzz_snapdec (clang-fuzz) and into the smoke test every
   preset runs (fuzz_smoke_main.c). */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define FUZZ_TARGET "fuzz_snapdec"
#include "fuzz_check.h"
#include "fuzz_snapdec_oracle.h"
#include "kpnp_test_a2.h"
#include "kpnp_test_arena.h"
#include "kpnp_test_refmodel.h"
#include "sm/kpnp_snapdec.h"

#define ENTITIES KPNP_A2_BASE_ENTITIES
#define MAX_INPUT 4096u
#define MAPS 16u
#define KEPT 16u
#define DEC_BLOCK ((size_t)1 << 18)

static kpnp_a2 g_a2;
static uint8_t g_class_block[KPNP_A2_ARENA_BYTES];
static kpnp_arena g_class_arena;
static uint8_t g_dec_block[DEC_BLOCK];
static bool g_ready;
static kpnp_rec_ctx g_ctx;
static kref_model *g_model;
static kref_map *g_maps[MAPS];

/* The bodies of the snapshot number being read. */
typedef struct kept {
	uint64_t number;
	size_t n;
	bool overflow;
	kref_bytes body[KEPT];
} kept;

static void ready(void)
{
	kpnp_arena_config cc = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_class_block, sizeof g_class_block), NULL);
	kpnp_span b;
	kref_bytes kb;
	uint32_t i;

	kpnp_a2_init(&g_a2);
	kpnp_test_arena_start(&g_class_arena);
	CHECK(kpnp_arena_init(&g_class_arena, &cc) == KPNP_OK);
	CHECK(kpnp_a2_compile(&g_a2, &g_class_arena) == KPNP_OK);
	memset(&g_ctx, 0, sizeof g_ctx);
	g_ctx.size = (uint32_t)sizeof g_ctx;
	g_ctx.max_entities = ENTITIES;
	g_ctx.user = &g_a2;
	g_ctx.class_of = kpnp_a2_class_of;
	g_ctx.start_of = kpnp_a2_start_of;
	g_model = kref_model_create(ENTITIES, KPNP_A2_MAX_FIELDS);
	CHECK(g_model != NULL);
	kref_level(g_model, 1u);
	for (i = 1u; i <= KPNP_A2_TABLES; i++) {
		b = kpnp_a2_tabledef_body(i);
		kb.p = b.p;
		kb.n = b.n;
		CHECK(kref_tabledef(g_model, kb) == KREF_OK);
	}
	for (i = 1u; i <= KPNP_A2_CLASSES; i++) {
		b = kpnp_a2_classdef_body(i);
		kb.p = b.p;
		kb.n = b.n;
		CHECK(kref_classdef(g_model, kb) == KREF_OK);
	}
	b = kpnp_a2_baseline_body();
	kb.p = b.p;
	kb.n = b.n;
	CHECK(kref_baseline(g_model, kb) == KREF_OK);
	for (i = 0u; i < MAPS; i++) {
		g_maps[i] = kref_map_create(ENTITIES, KPNP_A2_MAX_FIELDS, 8192u);
		CHECK(g_maps[i] != NULL);
	}
	g_ready = true;
}

/* The model's map of snapshot n, when it holds one. */
static const kref_map *map_of(uint64_t n)
{
	const kref_map *m = g_maps[n % MAPS];

	return n != 0u && m->number == n ? m : NULL;
}

/* Keeps body among those of its number. */
static void keep(kept *k, uint64_t number, kpnp_span body)
{
	if (number != k->number) {
		k->number = number;
		k->n = 0u;
		k->overflow = false;
	}
	if (k->n == KEPT) {
		k->overflow = true;
		return;
	}
	k->body[k->n].p = body.p;
	k->body[k->n].n = body.n;
	k->n++;
}

/* The model's reading of the kept bodies over its map of base, into a scratch map (the one of the number). */
static kref_result model_read(const kept *k, uint64_t base, kref_map *out)
{
	const kref_map *bm = map_of(base);

	if (k->overflow || (base != 0u && bm == NULL)) {
		return KREF_NOT_HELD;
	}
	return kref_snap_apply(g_model, bm, k->body, k->n, out);
}

/* A snapshot the decoder made complete against the model's reading of the same bodies. */
static void judge(const kpnp_snapdec *d, const kept *k, kpnp_snap_num number)
{
	kref_map *m = g_maps[number.v % MAPS];
	kpnp_snapdec_snap s;
	char why[160];
	kref_result mr;

	CHECK(kpnp_snapdec_get(d, number, &s) == KPNP_OK);
	mr = model_read(k, s.base.v, m);
	if (mr == KREF_NOT_HELD || mr == KREF_ROOM) {
		m->number = 0u; /* no judgement, and no map for a later base */
		return;
	}
	CHECK(mr == KREF_OK);
	CHECK(sdo_snap_matches(&s, &g_ctx, m, why, sizeof why));
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	kpnp_arena arena;
	kpnp_arena_config dc = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_dec_block, sizeof g_dec_block), NULL);
	kpnp_snapdec_config cfg;
	kpnp_snapdec *d = NULL;
	kept k;
	size_t at = 1u;
	size_t i;

	if (size < 2u || size > MAX_INPUT) {
		return 0;
	}
	if (!g_ready) {
		ready();
	}
	for (i = 0u; i < MAPS; i++) {
		kref_map_clear(g_maps[i]);
	}
	memset(&k, 0, sizeof k);
	kpnp_test_arena_start(&arena);
	CHECK(kpnp_arena_init(&arena, &dc) == KPNP_OK);
	memset(&cfg, 0, sizeof cfg);
	cfg.level = kpnp_level_serial_of(1u);
	cfg.max_entities = ENTITIES;
	cfg.history = (uint32_t)(data[0] & 3u) + 1u;
	cfg.max_parts = (uint32_t)((data[0] >> 2) & 7u) + 1u;
	if ((data[0] & 0x60u) != 0u) {
		cfg.budget = (size_t)768u << ((data[0] >> 5) & 3u);
		cfg.chunk_bytes = (data[0] & 0x80u) != 0u ? 256u : 512u;
	}
	CHECK(kpnp_snapdec_create(&arena, &cfg, &d) == KPNP_OK);
	while (at < size) {
		size_t n = data[at++];
		kpnp_span body;
		kpnp_snapdec_out out;
		kpnp_result r;

		n = n < size - at ? n : size - at;
		body = kpnp_span_of(data + at, n);
		at += n;
		r = kpnp_snapdec_part(d, &g_ctx, body, &out);
		CHECK(r == KPNP_OK || r == KPNP_E_PROTOCOL || r == KPNP_E_CANNOT_HOLD);
		if (r == KPNP_OK && out.diag == 0u) {
			keep(&k, out.number.v, body);
		}
		if (r == KPNP_OK && out.complete) {
			judge(d, &k, out.number);
		}
		if (r != KPNP_OK) {
			break;
		}
	}
	kpnp_arena_release(&arena);
	return 0;
}
