/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The fuzz target of the demo container (kpnp/codec/demofmt.h): the input is the bytes of a file. A file the signature
   refuses is refused with KPNP_E_SHORT (under 8 bytes) or KPNP_E_MALFORMED. Otherwise the walk is checked against
   rules worked out apart from the reader:
     - every body lies in the file, and the walk ends with KPNP_EMPTY and one of the three end states, or with
       KPNP_E_RANGE (and then it holds at most the first record);
     - the order rule (13, B.46) is stated by a local walk of the record headers: the walk ends with KPNP_E_RANGE
       exactly when the first record, whole, is not of kind 1 or has a time other than 0, or the second, whole, is not
       of kind 2; a record that is cut or has a malformed header is never refused for its kind or time;
     - nothing after a kind 5 is read;
     - the records written again, one after another behind the signature, are the bytes that were read (the reader
       accepts only the one form of a varint), and the writer refuses one byte less room and writes nothing;
     - a file cut at a byte chosen from the input gives the records of the whole file that end before the cut, and
       nothing else.

   The same entry point is linked into the libFuzzer binary fuzz_demo (clang-fuzz) and into the smoke test every
   preset runs (fuzz_smoke_main.c). A broken rule aborts, which the fuzzer reports as a crash. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FUZZ_TARGET "fuzz_demo"
#include "fuzz_check.h"
#include "kpnp/codec/demofmt.h"

#define MAX_INPUT 4096u
#define MAX_RECORDS 256u

typedef struct walk {
	kpnp_demo_record rec[MAX_RECORDS];
	size_t count;
	kpnp_result last; /* the result that stopped the walk */
	uint32_t end;
} walk;

/* The varint of 6.1 in its one form, read from p[*pos] up to n: 0 for a whole one, 1 when the bytes end inside it, 2 when
   it is not in its one form. */
static int model_varint(const uint8_t *p, size_t n, size_t *pos, uint64_t *v)
{
	uint64_t x = 0u;
	unsigned i;

	for (i = 0u; i < 10u; i++) {
		uint8_t b;

		if (*pos + i >= n) {
			return 1;
		}
		b = p[*pos + i];
		if (i == 9u && b > 1u) {
			return 2;
		}
		x |= (uint64_t)(b & 0x7Fu) << (7u * i);
		if ((b & 0x80u) == 0u) {
			if (i > 0u && b == 0u) {
				return 2;
			}
			*pos += i + 1u;
			*v = x;
			return 0;
		}
	}
	return 2;
}

/* 13, B.46: the index (0 or 1) of the first or second record of the file when that record is whole and refused for
   its kind or time, or 2 when no record is. A record is whole when its header is in the one form and its body is in
   the file; the walk stops at a record that is not, and after a record of kind 5. */
static size_t model_refused(kpnp_span file)
{
	size_t pos = KPNP_DEMO_SIGNATURE_LEN;
	size_t idx;

	for (idx = 0u; idx < 2u; idx++) {
		uint64_t kind = 0u;
		uint64_t time = 0u;
		uint64_t len = 0u;

		if (model_varint(file.p, file.n, &pos, &kind) != 0 || model_varint(file.p, file.n, &pos, &time) != 0 ||
		    model_varint(file.p, file.n, &pos, &len) != 0 || len > file.n - pos) {
			return 2u;
		}
		pos += (size_t)len;
		if (idx == 0u ? (kind != 1u || time != 0u) : kind != 2u) {
			return idx;
		}
	}
	return 2u;
}

/* How the walk stopped: at the end of the records in one of the three end states, which then stay; or at KPNP_E_RANGE
   with the iterator still running; or at the cap. */
static void check_stop(const walk *w, kpnp_demo_iter *it)
{
	if (w->last == KPNP_EMPTY) {
		kpnp_demo_record again;

		CHECK(it->end == KPNP_DEMO_EOF || it->end == KPNP_DEMO_CUT || it->end == KPNP_DEMO_BROKEN);
		memset(&again, 0, sizeof again);
		again.size = (uint32_t)sizeof again;
		CHECK(kpnp_demo_next(it, &again) == KPNP_EMPTY && it->end == w->end);
	} else if (w->last == KPNP_E_RANGE) {
		CHECK(w->count <= 1u && it->end == KPNP_DEMO_RUNNING);
	} else {
		CHECK(w->count == MAX_RECORDS);
	}
}

/* The order rule against the local walk of the headers: KPNP_E_RANGE exactly where the model refuses. */
static void check_order(kpnp_span file, const walk *w)
{
	size_t refused = model_refused(file);

	CHECK((w->last == KPNP_E_RANGE) == (refused < 2u));
	CHECK(refused > 1u || w->count == refused);
}

/* Walks a file and keeps its records. */
static kpnp_result walk_file(kpnp_span file, walk *w)
{
	kpnp_demo_iter it;
	kpnp_result r;

	memset(w, 0, sizeof *w);
	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	r = kpnp_demo_begin(&it, file);
	if (r != KPNP_OK) {
		w->last = r;
		return r;
	}
	CHECK(it.end == KPNP_DEMO_RUNNING && it.count == 0u && it.rest.n == file.n - KPNP_DEMO_SIGNATURE_LEN);
	while (w->count < MAX_RECORDS) {
		kpnp_demo_record rec;

		memset(&rec, 0, sizeof rec);
		rec.size = (uint32_t)sizeof rec;
		r = kpnp_demo_next(&it, &rec);
		if (r != KPNP_OK) {
			w->last = r;
			break;
		}
		CHECK(rec.pad == 0u);
		CHECK(rec.body.n == 0u || (rec.body.p >= file.p && rec.body.p + rec.body.n <= file.p + file.n));
		CHECK(w->count == 0u || w->rec[w->count - 1u].kind != KPNP_DEMO_KIND_END);
		w->rec[w->count++] = rec;
		CHECK(it.count == w->count);
	}
	w->end = it.end;
	check_stop(w, &it);
	check_order(file, w);
	return KPNP_OK;
}

/* The records written again behind the signature are the bytes read; ends[i] is the offset where record i ends. */
static void check_rewrite(kpnp_span file, const walk *w, size_t *ends)
{
	uint8_t out[MAX_INPUT + 64u];
	size_t pos;
	size_t i;
	size_t len = 0u;

	CHECK(kpnp_demo_signature_write(kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK && len == KPNP_DEMO_SIGNATURE_LEN);
	pos = len;
	for (i = 0u; i < w->count; i++) {
		kpnp_demo_record rec = w->rec[i];
		size_t l2 = 0u;
		uint8_t save;

		CHECK(kpnp_demo_record_write(&rec, kpnp_mspan_of(out + pos, sizeof out - pos), &len) == KPNP_OK);
		/* one byte less room: refused, nothing written */
		save = out[pos];
		CHECK(kpnp_demo_record_write(&rec, kpnp_mspan_of(out + pos, len - 1u), &l2) == KPNP_E_BUFFER);
		CHECK(out[pos] == save);
		pos += len;
		ends[i] = pos;
	}
	CHECK(pos <= file.n && memcmp(out, file.p, pos) == 0);
}

/* The first want records of a prefix are those of the whole file, bodies included; the walk ended in order. */
static void check_same_records(const walk *part, const walk *whole, size_t want)
{
	size_t i;

	CHECK(part->last == KPNP_EMPTY && part->count == want);
	for (i = 0u; i < want; i++) {
		CHECK(part->rec[i].kind == whole->rec[i].kind && part->rec[i].time_us == whole->rec[i].time_us);
		CHECK(part->rec[i].body.n == whole->rec[i].body.n &&
		      (part->rec[i].body.n == 0u || memcmp(part->rec[i].body.p, whole->rec[i].body.p, part->rec[i].body.n) == 0));
	}
}

/* A file cut at m bytes gives exactly the records of the whole that end by m, and the walk ends as the whole's
   records say: EOF after a kind 5, a cut file otherwise (a broken header of the whole is a cut or a broken one). */
static void check_prefix(kpnp_span file, const walk *whole, const size_t *ends, size_t m)
{
	walk part;
	size_t want = 0u;

	if (walk_file(kpnp_span_of(file.p, m), &part) != KPNP_OK) {
		CHECK(m < KPNP_DEMO_SIGNATURE_LEN);
		return;
	}
	while (want < whole->count && ends[want] <= m) {
		want++;
	}
	if (whole->last == KPNP_E_RANGE) {
		CHECK(part.count <= whole->count && (part.last == KPNP_EMPTY || part.last == KPNP_E_RANGE));
		return;
	}
	check_same_records(&part, whole, want);
	if (want > 0u && part.rec[want - 1u].kind == KPNP_DEMO_KIND_END) {
		CHECK(part.end == KPNP_DEMO_EOF);
	} else {
		CHECK(part.end == KPNP_DEMO_CUT || (part.end == KPNP_DEMO_BROKEN && whole->end == KPNP_DEMO_BROKEN));
	}
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	walk whole;
	size_t ends[MAX_RECORDS];
	kpnp_span file;
	kpnp_result r;
	size_t i;
	size_t sum = 0u;
	size_t cut;

	if (size > MAX_INPUT) {
		return 0;
	}
	file = kpnp_span_of(data, size);
	r = walk_file(file, &whole);
	if (size < KPNP_DEMO_SIGNATURE_LEN) {
		CHECK(r == KPNP_E_SHORT);
		return 0;
	}
	if (r != KPNP_OK) {
		CHECK(r == KPNP_E_MALFORMED);
		return 0;
	}
	if (whole.count < MAX_RECORDS) {
		check_rewrite(file, &whole, ends);
	}
	for (i = 0u; i < size; i++) {
		sum += data[i];
	}
	cut = KPNP_DEMO_SIGNATURE_LEN + sum % (size - KPNP_DEMO_SIGNATURE_LEN + 1u);
	if (whole.count < MAX_RECORDS) {
		check_prefix(file, &whole, ends, cut);
	}
	return 0;
}
