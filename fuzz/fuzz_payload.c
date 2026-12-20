/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The fuzz target of the bodies of SNAP, EVENT, INPUT and CEVENT (kpnp/codec/payload.h; RFC 8.1, 9.1, 9.5, 10) over
   the classes of Appendix A.2. The input is:

     b0  the body, by the low two bits: 0 SNAP, 1 EVENT, 2 INPUT, 3 CEVENT; bit 6 the context declares no input
         class; bit 7 a client limit of 8 entities (else 2048)
     b1...  the bytes of the body

   The base holds A.2's snapshot 1: the player record, entities 5 and 9 of class 1 and entity 7 of class 6; the
   baseline of entity 5 is A.2's. The body is walked from its head to the first result that is not KPNP_OK, which is
   one of KPNP_EMPTY (the end of a whole body) or KPNP_E_SHORT, KPNP_E_MALFORMED, KPNP_E_RANGE, and KPNP_E_TRAILING
   for an INPUT. Each step uses at least one byte of what is left, which stays inside the body. A body that is walked
   whole:
     - is whole at no other cut than the ends of its records: every other proper prefix is cut short (for an INPUT,
       every proper prefix);
     - has entity numbers that rise and equal the running sum of the steps (SNAP), and as many commands as the head
       counts (INPUT);
     - is written again from its heads and rows: the walk of what was written gives the same heads, records and rows,
       and writing that gives the same bytes. The bytes written are the bytes read only for an EVENT or a CEVENT, whose
       fields have one form of bytes each; a SNAP or INPUT field can send one value in several ways (an angle past a
       half turn, a real that is not finite), and the writer sends the one it chooses.
   The same entry point is linked into the libFuzzer binary fuzz_payload (clang-fuzz) and into the smoke test every
   preset runs (fuzz_smoke_main.c). */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define FUZZ_TARGET "fuzz_payload"
#include "codec/kpnp_layout.h"
#include "fuzz_check.h"
#include "kpnp/codec/payload.h"
#include "kpnp_test_a2.h"
#include "kpnp_test_row.h"
#include "kpnp_test_arena.h"

#define MIN_INPUT 2u
#define MAX_INPUT 700u
#define OUT_BYTES 2048u
#define MAX_STORE 48u
#define SMALL_LIMIT 8u
#define LARGE_LIMIT 2048u
#define ROW_FIELDS KPNP_A2_MAX_FIELDS

enum { BODY_SNAP, BODY_EVENT, BODY_INPUT, BODY_CEVENT };

typedef struct drec {
	kpnp_record rec;
	kpnp_wval row[ROW_FIELDS];
} drec;

/* What a walk of a body found. */
typedef struct parsed {
	unsigned kind;
	kpnp_snap_head snap;
	kpnp_event_head event;
	kpnp_input_head input;
	kpnp_cevent_head cevent;
	bool part0;
	drec player;
	size_t n;                    /* records stored */
	bool overflow;               /* more records than are stored */
	drec rec[MAX_STORE];
	size_t ends[MAX_STORE + 2u]; /* the lengths at which the body is whole */
	size_t nends;
	kpnp_result res;             /* KPNP_EMPTY for a body walked whole, else the first result that is not KPNP_OK */
} parsed;

static kpnp_a2 g_a2;
static kpnp_arena g_arena;
static uint8_t g_block[KPNP_A2_ARENA_BYTES];
static bool g_ready;
static kpnp_rec_ctx g_ctx;
static parsed g_whole;
static parsed g_prefix;
static parsed g_again;

static void ready(void)
{
	kpnp_arena_config cfg = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_block, sizeof g_block), NULL);

	if (g_ready) {
		return;
	}
	kpnp_a2_init(&g_a2);
	kpnp_test_arena_start(&g_arena);
	CHECK(kpnp_arena_init(&g_arena, &cfg) == KPNP_OK);
	CHECK(kpnp_a2_compile(&g_a2, &g_arena) == KPNP_OK);
	kpnp_a2_hold_snapshot1(&g_a2);
	kpnp_a2_hold(&g_a2, 7u, 6u, 0u, NULL);
	g_ctx.size = (uint32_t)sizeof g_ctx;
	g_ctx.user = &g_a2;
	g_ctx.class_of = kpnp_a2_class_of;
	g_ctx.start_of = kpnp_a2_start_of;
	g_ready = true;
}

/* ---- walking ---- */

typedef kpnp_result (*next_fn)(kpnp_body_iter *, const kpnp_rec_ctx *, kpnp_record *, kpnp_wval *);

static bool is_walk_error(kpnp_result r)
{
	return r == KPNP_E_SHORT || r == KPNP_E_MALFORMED || r == KPNP_E_RANGE || r == KPNP_E_TRAILING;
}

/* What is left of the body lies inside it, and is shorter than before a step. */
static void check_rest(const kpnp_body_iter *it, kpnp_span body, size_t before)
{
	CHECK(it->rest.n <= before);
	CHECK(it->rest.n == 0u || (it->rest.p >= body.p && it->rest.p + it->rest.n == body.p + body.n));
}

/* Reads the records of a body that runs to its end (or to the commands that the head counts), storing the first
   MAX_STORE; the lengths at which the body would be whole are noted. */
static void walk_records(parsed *p, kpnp_body_iter *it, next_fn next, kpnp_span body)
{
	static kpnp_wval scratch[KPNP_CLASS_MAX_FIELDS];
	size_t before = it->rest.n;
	uint64_t entity = 0u; /* the running sum of the steps of this part */

	memset(scratch, 0, sizeof scratch);
	for (;;) {
		drec tmp;
		drec *r = p->n < MAX_STORE ? &p->rec[p->n] : &tmp;
		kpnp_result res;

		memset(r, 0, sizeof *r);
		r->rec.size = (uint32_t)sizeof r->rec;
		res = next(it, &g_ctx, &r->rec, scratch);
		if (res != KPNP_OK) {
			CHECK(res == KPNP_EMPTY || is_walk_error(res));
			p->res = res;
			return;
		}
		CHECK(it->rest.n < before);
		check_rest(it, body, before);
		before = it->rest.n;
		memcpy(r->row, scratch, sizeof r->row);
		if (p->kind == BODY_SNAP) {
			CHECK(r->rec.step >= 1u && r->rec.entity.v == entity + r->rec.step); /* rising: step is 1 or more */
			entity = r->rec.entity.v;
		}
		if (p->n < MAX_STORE) {
			p->n++;
			if (p->kind != BODY_INPUT) {
				p->ends[p->nends++] = body.n - it->rest.n;
			}
		} else {
			p->overflow = true;
		}
	}
}

#define SNAP_MAX_PARTS 32u /* the default "max_parts" */

static kpnp_result walk_snap(parsed *p, kpnp_span body, kpnp_body_iter *it)
{
	static kpnp_wval scratch[KPNP_CLASS_MAX_FIELDS];
	kpnp_result res;

	p->snap.size = (uint32_t)sizeof p->snap;
	res = kpnp_snap_begin(it, &p->snap, body, SNAP_MAX_PARTS);
	if (res != KPNP_OK) {
		return res;
	}
	p->part0 = (p->snap.pf >> 1) == 0u;
	if (p->part0) {
		memset(scratch, 0, sizeof scratch);
		p->player.rec.size = (uint32_t)sizeof p->player.rec;
		res = kpnp_snap_player(it, &g_ctx, &p->snap, &p->player.rec, scratch);
		if (res != KPNP_OK) {
			return res;
		}
		memcpy(p->player.row, scratch, sizeof p->player.row);
	}
	p->ends[p->nends++] = body.n - it->rest.n;
	return KPNP_OK;
}

static kpnp_result walk_head(parsed *p, kpnp_span body, kpnp_body_iter *it)
{
	kpnp_result res;

	switch (p->kind) {
	case BODY_SNAP:
		return walk_snap(p, body, it);
	case BODY_EVENT:
		p->event.size = (uint32_t)sizeof p->event;
		res = kpnp_event_begin(it, &p->event, body);
		break;
	case BODY_INPUT:
		p->input.size = (uint32_t)sizeof p->input;
		res = kpnp_input_begin(it, &p->input, body);
		break;
	default:
		p->cevent.size = (uint32_t)sizeof p->cevent;
		res = kpnp_cevent_begin(it, &p->cevent, body);
		break;
	}
	if (res == KPNP_OK && p->kind != BODY_INPUT) {
		p->ends[p->nends++] = body.n - it->rest.n;
	}
	return res;
}

/* The whole walk of a body of the kind: its parsed form. */
static void walk(unsigned kind, kpnp_span body, parsed *p)
{
	static next_fn const nexts[] = {kpnp_snap_next, kpnp_event_next, kpnp_input_next, kpnp_cevent_next};
	kpnp_body_iter it;
	kpnp_result res;

	memset(p, 0, sizeof *p);
	p->kind = kind;
	it.size = (uint32_t)sizeof it;
	it.pad = 0u;
	res = walk_head(p, body, &it);
	if (res != KPNP_OK) {
		CHECK(res == KPNP_E_SHORT || res == KPNP_E_MALFORMED || res == KPNP_E_RANGE);
		p->res = res;
		return;
	}
	check_rest(&it, body, body.n);
	walk_records(p, &it, nexts[kind], body);
	if (kind == BODY_INPUT && p->res == KPNP_EMPTY) {
		CHECK(p->n == p->input.count); /* as many commands as the head counts */
		p->ends[p->nends++] = body.n;
	}
}

/* ---- writing ---- */

static const kpnp_class *class_of_rec(const parsed *p, const kpnp_record *rec)
{
	if (p->kind == BODY_INPUT) {
		return g_ctx.input_class;
	}
	return rec->class_id.v == 0u ? NULL : kpnp_a2_class_of(&g_a2, rec->class_id);
}

static const kpnp_wval *start_row(const kpnp_record *rec, const kpnp_wval *previous)
{
	const kpnp_wval *row = NULL;

	CHECK(kpnp_record_start_row(&g_ctx, rec, previous, &row) == KPNP_OK);
	return row;
}

static kpnp_result write_snap_body(const parsed *p, kpnp_body_writer *w)
{
	kpnp_snap_head h = p->snap;
	kpnp_result res;
	size_t i;

	h.pf &= ~UINT64_C(1);
	res = kpnp_snap_write_head(w, &h);
	if (res == KPNP_OK && p->part0) {
		res = kpnp_snap_write_player(w, &p->player.rec, class_of_rec(p, &p->player.rec),
		                             start_row(&p->player.rec, NULL), p->player.row);
		res = res == KPNP_OK ? kpnp_snap_write_vis(w, p->snap.vis) : res;
	}
	for (i = 0u; res == KPNP_OK && i < p->n; i++) {
		res = kpnp_body_write_record(w, &p->rec[i].rec, class_of_rec(p, &p->rec[i].rec),
		                             start_row(&p->rec[i].rec, NULL), p->rec[i].row);
	}
	return res == KPNP_OK && (p->snap.pf & 1u) != 0u ? kpnp_snap_mark_last(w) : res;
}

static kpnp_result write_other_body(const parsed *p, kpnp_body_writer *w)
{
	kpnp_result res;
	size_t i;

	if (p->kind == BODY_EVENT) {
		res = kpnp_event_write_head(w, &p->event);
	} else if (p->kind == BODY_INPUT) {
		res = kpnp_input_write_head(w, &p->input);
	} else {
		res = kpnp_cevent_write_head(w, &p->cevent);
	}
	for (i = 0u; res == KPNP_OK && i < p->n; i++) {
		const kpnp_wval *start = p->kind == BODY_INPUT && i > 0u ? p->rec[i - 1u].row : NULL;

		res = kpnp_body_write_record(w, &p->rec[i].rec, class_of_rec(p, &p->rec[i].rec), start, p->rec[i].row);
	}
	return res;
}

static size_t write_body(const parsed *p, uint8_t *out)
{
	kpnp_body_writer w;

	w.size = (uint32_t)sizeof w;
	CHECK(kpnp_body_writer_init(&w, kpnp_mspan_of(out, OUT_BYTES)) == KPNP_OK);
	CHECK((p->kind == BODY_SNAP ? write_snap_body(p, &w) : write_other_body(p, &w)) == KPNP_OK);
	return w.len;
}

/* ---- comparing ---- */

static bool same_record(const parsed *p, const drec *a, const drec *b)
{
	const kpnp_class *cls = class_of_rec(p, &a->rec);

	if (a->rec.shape != b->rec.shape || a->rec.step != b->rec.step || a->rec.ref != b->rec.ref ||
	    a->rec.entity.v != b->rec.entity.v || a->rec.class_id.v != b->rec.class_id.v || a->rec.start != b->rec.start ||
	    memcmp(&a->rec.head, &b->rec.head, sizeof a->rec.head) != 0) {
		return false;
	}
	return cls == NULL || kpnp_test_rows_equal(cls, a->row, b->row);
}

static bool same_head(const parsed *a, const parsed *b)
{
	switch (a->kind) {
	case BODY_SNAP:
		return a->snap.level.v == b->snap.level.v && a->snap.number.v == b->snap.number.v &&
		       a->snap.base_back.v == b->snap.base_back.v && a->snap.tick.v == b->snap.tick.v && a->snap.pf == b->snap.pf &&
		       a->snap.input.v == b->snap.input.v && kpnp_span_eq(a->snap.vis, b->snap.vis) &&
		       (!a->part0 || same_record(a, &a->player, &b->player));
	case BODY_EVENT:
		return a->event.level.v == b->event.level.v && a->event.tick.v == b->event.tick.v;
	case BODY_INPUT:
		return a->input.level.v == b->input.level.v && a->input.snap.v == b->input.snap.v &&
		       a->input.newest.v == b->input.newest.v && a->input.count == b->input.count;
	default:
		return a->cevent.level.v == b->cevent.level.v && a->cevent.after.v == b->cevent.after.v;
	}
}

static bool same_parsed(const parsed *a, const parsed *b)
{
	size_t i;

	if (a->res != b->res || a->n != b->n || !same_head(a, b)) {
		return false;
	}
	for (i = 0u; i < a->n; i++) {
		if (!same_record(a, &a->rec[i], &b->rec[i])) {
			return false;
		}
	}
	return true;
}

/* A body walked whole is written again: the same heads and records come back, and the bytes are a fixed point. */
static void check_rewrite(const uint8_t *body, size_t n)
{
	uint8_t out[OUT_BYTES];
	uint8_t out2[OUT_BYTES];
	size_t len;
	size_t len2;

	len = write_body(&g_whole, out);
	walk(g_whole.kind, kpnp_span_of(out, len), &g_again);
	CHECK(same_parsed(&g_whole, &g_again));
	len2 = write_body(&g_again, out2);
	CHECK(len2 == len && memcmp(out, out2, len) == 0);
	if (g_whole.kind == BODY_EVENT || g_whole.kind == BODY_CEVENT) {
		CHECK(len == n && memcmp(out, body, n) == 0);
	}
}

/* Every proper prefix is cut short, but at the lengths where the body is whole. */
static void check_prefixes(const uint8_t *body, size_t n)
{
	size_t step = n > 96u ? n / 48u : 1u;
	size_t k;

	for (k = 0u; k < n; k += step) {
		bool whole = false;
		size_t i;

		walk(g_whole.kind, kpnp_span_of(body, k), &g_prefix);
		for (i = 0u; i < g_whole.nends; i++) {
			whole = whole || g_whole.ends[i] == k;
		}
		CHECK(g_prefix.res == (whole ? KPNP_EMPTY : KPNP_E_SHORT));
	}
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	kpnp_span body;

	if (size < MIN_INPUT || size > MAX_INPUT) {
		return 0;
	}
	ready();
	g_ctx.max_entities = (data[0] & 0x80u) != 0u ? SMALL_LIMIT : LARGE_LIMIT;
	g_ctx.input_class = (data[0] & 0x40u) != 0u ? NULL : g_a2.cls[4];
	body = kpnp_span_of(data + 1, size - 1u);
	walk(data[0] & 3u, body, &g_whole);
	if (g_whole.res != KPNP_EMPTY || g_whole.overflow) {
		return 0;
	}
	check_prefixes(body.p, body.n);
	check_rewrite(body.p, body.n);
	return 0;
}
