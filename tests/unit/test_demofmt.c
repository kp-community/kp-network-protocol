/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.demofmt: the demo container of Section 13, through the public header kpnp/codec/demofmt.h. The demo of
   Appendix A.2 is built here from its parts and written and walked both ways. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_count.h"
#include "kpnp/codec/demofmt.h"
#include "kpnp_test_a2.h"

/* A.2: the client's HELLO body (45 bytes), the server's (52) and the LEVEL message, whose type 0B and length 21 come
   before its 33 body bytes (35 bytes in all). */
static const uint8_t client_hello[] = {
    0x01, 0x01, 0x01, 0x02, 0x02, 0xB0, 0x09, 0x03, 0x03, 0xA8, 0xC3, 0x01, 0x0A, 0x16, 0x00, 0x14, 0x4B, 0x50, 0x5F,
    0x44, 0x52, 0x41, 0x46, 0x54, 0x5F, 0x48, 0x41, 0x53, 0x48, 0x46, 0x45, 0x54, 0x43, 0x48, 0x5F, 0x31, 0x0D, 0x07,
    0x63, 0x6B, 0x20, 0x31, 0x2E, 0x32, 0x33};
static const uint8_t server_hello[] = {
    0x01, 0x01, 0x01, 0x0A, 0x2F, 0x00, 0x14, 0x4B, 0x50, 0x5F, 0x44, 0x52, 0x41, 0x46, 0x54, 0x5F, 0x48, 0x41, 0x53, 0x48,
    0x46, 0x45, 0x54, 0x43, 0x48, 0x5F, 0x31, 0x01, 0x17, 0x68, 0x74, 0x74, 0x70, 0x73, 0x3A, 0x2F, 0x2F, 0x63, 0x64, 0x6E, 0x2E,
    0x65, 0x78, 0x61, 0x6D, 0x70, 0x6C, 0x65, 0x2F, 0x6B, 0x70, 0x2F};

/* The LEVEL message of A.2: type 0B, the length and the body. */
static kpnp_span level_message(void)
{
	static uint8_t message[2u + 64u];
	kpnp_span body = kpnp_a2_level_body();

	TEST_ASSERT(body.n <= 64u);
	message[0] = 0x0B;
	message[1] = (uint8_t)body.n;
	memcpy(message + 2u, body.p, body.n);
	return kpnp_span_of(message, 2u + body.n);
}
static const uint8_t signature[KPNP_DEMO_SIGNATURE_LEN] = {0x4B, 0x50, 0x4E, 0x50, 0x0D, 0x0A, 0x1A, 0x0A};
static const uint8_t end_record[] = {0x05, 0xC0, 0x84, 0x3D, 0x00};

#define FILE_CAP 512u

/* The whole demo of A.2, in bytes; returns its length. The offsets at which its records end are in ends[]. */
typedef struct a2_demo {
	uint8_t b[FILE_CAP];
	size_t n;
	size_t ends[4]; /* the end of each of the four records */
} a2_demo;

static void append(a2_demo *d, const void *p, size_t n)
{
	TEST_ASSERT(d->n + n <= sizeof d->b);
	memcpy(d->b + d->n, p, n);
	d->n += n;
}

static void build_a2(a2_demo *d)
{
	static const uint8_t h1[] = {0x01, 0x00, 0x2D};
	static const uint8_t h2[] = {0x02, 0x00, 0x34};
	static const uint8_t h3[] = {0x03, 0x00, 0x23};

	d->n = 0u;
	append(d, signature, KPNP_DEMO_SIGNATURE_LEN);
	append(d, h1, sizeof h1);
	append(d, client_hello, sizeof client_hello);
	d->ends[0] = d->n;
	append(d, h2, sizeof h2);
	append(d, server_hello, sizeof server_hello);
	d->ends[1] = d->n;
	append(d, h3, sizeof h3);
	append(d, level_message().p, level_message().n);
	d->ends[2] = d->n;
	append(d, end_record, sizeof end_record);
	d->ends[3] = d->n;
}

static kpnp_demo_iter begin(const void *p, size_t n)
{
	kpnp_demo_iter it;

	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	it.end = 99u;
	it.count = 99u;
	TEST_ASSERT(kpnp_demo_begin(&it, kpnp_span_of(p, n)) == KPNP_OK);
	return it;
}

static kpnp_demo_record record_slot(void)
{
	kpnp_demo_record r;

	memset(&r, 0, sizeof r);
	r.size = (uint32_t)sizeof r;
	return r;
}

/* 13, REQ-COMPAT-013: the suffix is ".kpnp", and the signature is the eight bytes 13 gives. */
static void signature_and_suffix(void)
{
	uint8_t buf[16];
	size_t len = 0u;

	TEST_CHECK(strcmp(KPNP_DEMO_SUFFIX, ".kpnp") == 0);
	TEST_ASSERT(kpnp_demo_signature_write(kpnp_mspan_of(buf, sizeof buf), &len) == KPNP_OK);
	TEST_CHECK(len == 8u && memcmp(buf, signature, 8u) == 0);
	TEST_CHECK(memcmp(buf, "KPNP", 4u) == 0 && buf[4] == 0x0Du && buf[5] == 0x0Au && buf[6] == 0x1Au && buf[7] == 0x0Au);
	/* exactly 8 bytes of room is enough, 7 is not and nothing is written */
	memset(buf, 0xEE, sizeof buf);
	TEST_CHECK(kpnp_demo_signature_write(kpnp_mspan_of(buf, 7u), &len) == KPNP_E_BUFFER && buf[0] == 0xEEu);
	TEST_CHECK(kpnp_demo_signature_write(kpnp_mspan_of(buf, 8u), &len) == KPNP_OK && buf[8] == 0xEEu);
	TEST_CHECK(kpnp_demo_signature_write(kpnp_mspan_of(buf, 0u), &len) == KPNP_E_BUFFER);
}

/* A.2's demo both ways: the records written are the bytes of A.2, and walking those gives the records back. */
static void a2_demo_both_ways(void)
{
	static const uint64_t kinds[] = {1u, 2u, 3u, 5u};
	static const uint64_t times[] = {0u, 0u, 0u, 1000000u};
	const kpnp_span bodies[] = {kpnp_span_of(client_hello, sizeof client_hello),
	                            kpnp_span_of(server_hello, sizeof server_hello), level_message(),
	                            kpnp_span_of(end_record, 0u)};
	a2_demo d;
	a2_demo w;
	kpnp_demo_iter it;
	kpnp_demo_record r = record_slot();
	size_t i;
	size_t len = 0u;

	build_a2(&d);
	TEST_CHECK(d.ends[0] == 8u + 3u + 45u && d.ends[1] == d.ends[0] + 3u + 52u && d.ends[2] == d.ends[1] + 3u + 35u);

	/* written */
	w.n = 0u;
	TEST_ASSERT(kpnp_demo_signature_write(kpnp_mspan_of(w.b, sizeof w.b), &len) == KPNP_OK);
	w.n = len;
	for (i = 0u; i < 4u; i++) {
		kpnp_demo_record rec = record_slot();

		rec.kind = kinds[i];
		rec.time_us = times[i];
		rec.body = bodies[i];
		TEST_ASSERT(kpnp_demo_record_write(&rec, kpnp_mspan_of(w.b + w.n, sizeof w.b - w.n), &len) == KPNP_OK);
		w.n += len;
	}
	TEST_CHECK(w.n == d.n && memcmp(w.b, d.b, d.n) == 0);

	/* walked */
	it = begin(d.b, d.n);
	TEST_CHECK(it.end == KPNP_DEMO_RUNNING && it.count == 0u);
	for (i = 0u; i < 4u; i++) {
		TEST_ASSERT(kpnp_demo_next(&it, &r) == KPNP_OK);
		TEST_CHECK_(r.kind == kinds[i] && r.time_us == times[i] && r.body.n == bodies[i].n &&
		                (r.body.n == 0u || memcmp(r.body.p, bodies[i].p, r.body.n) == 0),
		            "record %u", (unsigned)i);
		TEST_CHECK(it.count == i + 1u && it.end == (uint32_t)(i == 3u ? KPNP_DEMO_EOF : KPNP_DEMO_RUNNING));
	}
	TEST_CHECK(kpnp_demo_next(&it, &r) == KPNP_EMPTY && it.end == KPNP_DEMO_EOF);
	TEST_CHECK(kpnp_demo_next(&it, &r) == KPNP_EMPTY && it.end == KPNP_DEMO_EOF);
}

/* 13, REQ-DEMO-003: a file cut at every byte is played up to its last whole record; records before the cut are
   kept, and the walk says EOF only after the record of kind 5 and CUT everywhere else, at a record's end too. */
static void cut_at_every_byte(void)
{
	a2_demo d;
	size_t m;

	build_a2(&d);
	for (m = 0u; m <= d.n; m++) {
		kpnp_demo_iter it;
		kpnp_demo_record r = record_slot();
		size_t whole = 0u;
		size_t records = 0u;
		bool on_boundary = false;
		size_t k;
		kpnp_result res;

		it.size = (uint32_t)sizeof it;
		if (m < 8u) {
			TEST_CHECK_(kpnp_demo_begin(&it, kpnp_span_of(d.b, m)) == KPNP_E_SHORT, "signature cut to %u", (unsigned)m);
			continue;
		}
		for (k = 0u; k < 4u; k++) {
			if (d.ends[k] <= m) {
				whole++;
			}
			on_boundary = on_boundary || (k == 3u && d.ends[k] == m); /* only kind 5 ends a file in order */
		}
		it = begin(d.b, m);
		while ((res = kpnp_demo_next(&it, &r)) == KPNP_OK) {
			records++;
		}
		TEST_CHECK_(res == KPNP_EMPTY && records == whole, "cut to %u: %u records, want %u", (unsigned)m,
		            (unsigned)records, (unsigned)whole);
		TEST_CHECK_(it.end == (uint32_t)(on_boundary ? KPNP_DEMO_EOF : KPNP_DEMO_CUT), "cut to %u: end %u", (unsigned)m,
		            (unsigned)it.end);
		TEST_CHECK(it.count == records);
	}
}

/* 13: a malformed varint in a record header ends the file like a cut one, with its own state; the records
   before it are kept. */
static void malformed_record_header(void)
{
	static const uint8_t bad_kind[] = {0x80, 0x00, 0x00, 0x00};
	static const uint8_t bad_time[] = {0x01, 0x80, 0x00, 0x00};
	static const uint8_t bad_len[] = {0x01, 0x00, 0x80, 0x00};
	static const uint8_t eleven[] = {0x01, 0x00, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x01};
	static const uint8_t last_02[] = {0x01, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x02};
	static const struct {
		const uint8_t *p;
		size_t n;
	} bad[] = {{bad_kind, 4u}, {bad_time, 4u}, {bad_len, 4u}, {eleven, 13u}, {last_02, 12u}};
	size_t i;

	for (i = 0u; i < COUNT_OF(bad); i++) {
		a2_demo d;
		kpnp_demo_iter it;
		kpnp_demo_record r = record_slot();
		static const uint8_t good[] = {0x01, 0x00, 0x01, 0xAA};

		/* alone, and after one good record (kind 1, time 0) */
		d.n = 0u;
		append(&d, signature, KPNP_DEMO_SIGNATURE_LEN);
		append(&d, bad[i].p, bad[i].n);
		it = begin(d.b, d.n);
		TEST_CHECK_(kpnp_demo_next(&it, &r) == KPNP_EMPTY && it.end == KPNP_DEMO_BROKEN && it.count == 0u, "alone %u",
		            (unsigned)i);
		TEST_CHECK(kpnp_demo_next(&it, &r) == KPNP_EMPTY && it.end == KPNP_DEMO_BROKEN);
		d.n = 0u;
		append(&d, signature, KPNP_DEMO_SIGNATURE_LEN);
		append(&d, good, sizeof good);
		append(&d, bad[i].p, bad[i].n);
		it = begin(d.b, d.n);
		TEST_ASSERT(kpnp_demo_next(&it, &r) == KPNP_OK);
		TEST_CHECK(r.kind == 1u && r.body.n == 1u && r.body.p[0] == 0xAAu);
		TEST_CHECK_(kpnp_demo_next(&it, &r) == KPNP_EMPTY && it.end == KPNP_DEMO_BROKEN && it.count == 1u,
		            "after one record %u", (unsigned)i);
	}
	/* a varint that is only cut is a cut file, not a broken one */
	{
		static const uint8_t cut[] = {0x01, 0x00, 0x80};
		a2_demo d;
		kpnp_demo_iter it;
		kpnp_demo_record r = record_slot();

		d.n = 0u;
		append(&d, signature, KPNP_DEMO_SIGNATURE_LEN);
		append(&d, cut, sizeof cut);
		it = begin(d.b, d.n);
		TEST_CHECK(kpnp_demo_next(&it, &r) == KPNP_EMPTY && it.end == KPNP_DEMO_CUT);
	}
	/* a length that runs past the end of the file is a cut file */
	{
		static const uint8_t over[] = {0x01, 0x00, 0xFF, 0x7F, 0xAA};
		a2_demo d;
		kpnp_demo_iter it;
		kpnp_demo_record r = record_slot();

		d.n = 0u;
		append(&d, signature, KPNP_DEMO_SIGNATURE_LEN);
		append(&d, over, sizeof over);
		it = begin(d.b, d.n);
		TEST_CHECK(kpnp_demo_next(&it, &r) == KPNP_EMPTY && it.end == KPNP_DEMO_CUT);
	}
}

/* 13, REQ-DEMO-005, REQ-DEMO-007, B.46: the signature, the first time (ignored), the kinds of the first two
   records, kind 5. */
static void demo_structure(void)
{
	a2_demo d;
	kpnp_demo_iter it;
	kpnp_demo_record r = record_slot();
	size_t i;

	/* a file under 8 bytes is short; 8 bytes that are not the signature are malformed, at every byte */
	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	TEST_CHECK(kpnp_demo_begin(&it, kpnp_span_of(signature, 7u)) == KPNP_E_SHORT);
	TEST_CHECK(kpnp_demo_begin(&it, kpnp_span_of(NULL, 0u)) == KPNP_E_SHORT);
	for (i = 0u; i < 8u; i++) {
		uint8_t sig[KPNP_DEMO_SIGNATURE_LEN];

		memcpy(sig, signature, 8u);
		sig[i] ^= 0x01u;
		TEST_CHECK_(kpnp_demo_begin(&it, kpnp_span_of(sig, 8u)) == KPNP_E_MALFORMED, "signature byte %u", (unsigned)i);
	}
	{
		static const uint8_t old_style[] = {0x20, 0x00, 0x00, 0x00, 0x01, 0x02, 0x03, 0x04}; /* not a KPNP file */

		TEST_CHECK(kpnp_demo_begin(&it, kpnp_span_of(old_style, 8u)) == KPNP_E_MALFORMED);
	}

	/* the first record's time is ignored: any value is read as it is (REQ-DEMO-007) */
	{
		static const uint8_t late[] = {0x01, 0x01, 0x00};
		static const uint8_t huge[] = {0x01, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01, 0x00};
		static const struct {
			const uint8_t *p;
			size_t n;
			uint64_t time;
		} rows[] = {{late, sizeof late, 1u}, {huge, sizeof huge, UINT64_MAX}};

		for (i = 0u; i < COUNT_OF(rows); i++) {
			d.n = 0u;
			append(&d, signature, KPNP_DEMO_SIGNATURE_LEN);
			append(&d, rows[i].p, rows[i].n);
			it = begin(d.b, d.n);
			TEST_CHECK_(kpnp_demo_next(&it, &r) == KPNP_OK && r.kind == 1u && r.time_us == rows[i].time &&
			                it.count == 1u && it.end == KPNP_DEMO_RUNNING,
			            "first time row %u", (unsigned)i);
		}
	}
}

/* 13, REQ-DEMO-003, REQ-DEMO-005: a record after the first two may have any time; a record of kind 5 ends play whatever
   its body and what follows it is ignored; a file with no kind 5, or a kind 5 that is cut, is a cut file. */
static void demo_later_records(void)
{
	a2_demo d;
	kpnp_demo_iter it;
	kpnp_demo_record r = record_slot();

	/* a later record may have any time */
	{
		static const uint8_t rec[] = {0x01, 0x00, 0x00, 0x02, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01, 0x00};

		d.n = 0u;
		append(&d, signature, KPNP_DEMO_SIGNATURE_LEN);
		append(&d, rec, sizeof rec);
		it = begin(d.b, d.n);
		TEST_ASSERT(kpnp_demo_next(&it, &r) == KPNP_OK);
		TEST_ASSERT(kpnp_demo_next(&it, &r) == KPNP_OK);
		TEST_CHECK(r.kind == 2u && r.time_us == UINT64_MAX && r.body.n == 0u);
		TEST_CHECK(kpnp_demo_next(&it, &r) == KPNP_EMPTY && it.end == KPNP_DEMO_CUT); /* no kind 5 */
	}
	/* kind 5's body is ignored (it is returned), and the records after it are ignored: the walk is over */
	{
		static const uint8_t after_end[] = {0x01, 0x00, 0x00, 0x02, 0x00, 0x00, 0x05, 0x07, 0x03, 0xAA, 0xBB, 0xCC,
		                                    0x01, 0x00, 0x00, 0x80, 0x00};

		d.n = 0u;
		append(&d, signature, KPNP_DEMO_SIGNATURE_LEN);
		append(&d, after_end, sizeof after_end);
		it = begin(d.b, d.n);
		TEST_ASSERT(kpnp_demo_next(&it, &r) == KPNP_OK && r.kind == 1u);
		TEST_ASSERT(kpnp_demo_next(&it, &r) == KPNP_OK && r.kind == 2u);
		TEST_ASSERT(kpnp_demo_next(&it, &r) == KPNP_OK);
		TEST_CHECK(r.kind == 5u && r.time_us == 7u && r.body.n == 3u);
		TEST_CHECK(kpnp_demo_next(&it, &r) == KPNP_EMPTY && it.end == KPNP_DEMO_EOF && it.count == 3u);
		TEST_CHECK(kpnp_demo_next(&it, &r) == KPNP_EMPTY && it.end == KPNP_DEMO_EOF);
	}
	/* a kind 5 that is itself cut is a cut file */
	{
		static const uint8_t cut_end[] = {0x01, 0x00, 0x00, 0x02, 0x00, 0x00, 0x05, 0x07, 0x03, 0xAA};

		d.n = 0u;
		append(&d, signature, KPNP_DEMO_SIGNATURE_LEN);
		append(&d, cut_end, sizeof cut_end);
		it = begin(d.b, d.n);
		TEST_ASSERT(kpnp_demo_next(&it, &r) == KPNP_OK);
		TEST_ASSERT(kpnp_demo_next(&it, &r) == KPNP_OK);
		TEST_CHECK(kpnp_demo_next(&it, &r) == KPNP_EMPTY && it.end == KPNP_DEMO_CUT);
	}
	/* only the signature: no record and no kind 5, a cut file */
	it = begin(signature, 8u);
	TEST_CHECK(kpnp_demo_next(&it, &r) == KPNP_EMPTY && it.end == KPNP_DEMO_CUT && it.count == 0u);
}

/* 13, REQ-DEMO-008, B.46: a whole first record that is not of kind 1, and a whole second record that is not of kind
   2, are refused
   with KPNP_E_RANGE; the walk stays where it was. A kind 5 in either place is refused too. */
static void demo_order_refused(void)
{
	a2_demo d;
	kpnp_demo_iter it;
	kpnp_demo_record r = record_slot();
	size_t i;

	{
		static const struct {
			const char *what;
			const char *p;
			size_t n;
			uint64_t ok_before; /* the records that read before the refusal */
		} rows[] = {
		    {"kind 2 first", "\x02\x00\x00", 3u, 0u},
		    {"unknown kind first", "\x09\x00\x01\xAA", 4u, 0u},
		    {"kind 0 first", "\x00\x00\x00", 3u, 0u},
		    {"kind 5 first", "\x05\x00\x00", 3u, 0u},
		    {"kind 1 then kind 1", "\x01\x00\x00\x01\x00\x00", 6u, 1u},
		    {"kind 1 then kind 3", "\x01\x00\x00\x03\x00\x00", 6u, 1u},
		    {"kind 1 then unknown", "\x01\x00\x00\x09\x00\x00", 6u, 1u},
		    {"kind 1 then kind 5", "\x01\x00\x00\x05\x00\x00", 6u, 1u},
		    {"kind 1 time 0 then kind 5 with a body", "\x01\x00\x00\x05\x00\x01\xAA", 7u, 1u},
		};

		for (i = 0u; i < COUNT_OF(rows); i++) {
			uint64_t k;

			d.n = 0u;
			append(&d, signature, KPNP_DEMO_SIGNATURE_LEN);
			append(&d, rows[i].p, rows[i].n);
			it = begin(d.b, d.n);
			for (k = 0u; k < rows[i].ok_before; k++) {
				TEST_ASSERT(kpnp_demo_next(&it, &r) == KPNP_OK);
			}
			TEST_CHECK_(kpnp_demo_next(&it, &r) == KPNP_E_RANGE && it.count == rows[i].ok_before &&
			                it.end == KPNP_DEMO_RUNNING,
			            "%s", rows[i].what);
			TEST_CHECK_(kpnp_demo_next(&it, &r) == KPNP_E_RANGE, "%s, again", rows[i].what);
		}
	}
}

/* 13, REQ-DEMO-008, B.46: a record that is cut is not tested, so a file cut inside its first record or its second is a cut file
   (REQ-DEMO-003), whatever kind or time were read. */
static void demo_cut_not_refused(void)
{
	a2_demo d;
	kpnp_demo_iter it;
	kpnp_demo_record r = record_slot();
	size_t i;

	{
		static const struct {
			const char *what;
			const char *p;
			size_t n;
			uint64_t ok_before;
		} cuts[] = {
		    {"kind 2 first, body cut", "\x02\x00\x03\x01", 4u, 0u},
		    {"time 1 first, body cut", "\x01\x01\x03\x01", 4u, 0u},
		    {"header cut after a time of 1", "\x01\x01", 2u, 0u},
		    {"header cut after a kind 2", "\x02\x00", 2u, 0u},
		    {"kind 1 then kind 1 cut", "\x01\x00\x00\x01\x00\x03\x01", 7u, 1u},
		    {"kind 1 then a header cut", "\x01\x00\x00\x01", 4u, 1u},
		};

		for (i = 0u; i < COUNT_OF(cuts); i++) {
			uint64_t k;

			d.n = 0u;
			append(&d, signature, KPNP_DEMO_SIGNATURE_LEN);
			append(&d, cuts[i].p, cuts[i].n);
			it = begin(d.b, d.n);
			for (k = 0u; k < cuts[i].ok_before; k++) {
				TEST_ASSERT(kpnp_demo_next(&it, &r) == KPNP_OK);
			}
			TEST_CHECK_(kpnp_demo_next(&it, &r) == KPNP_EMPTY && it.end == KPNP_DEMO_CUT, "%s", cuts[i].what);
		}
	}
}

/* 13, REQ-DEMO-001: a record of a kind this document does not define is returned, with its time and body, for the
   caller to skip; the time of a record that is skipped still counts, so the times of all the records add up. */
static void unknown_kinds_returned(void)
{
	static const uint8_t recs[] = {
	    0x01, 0x00, 0x01, 0x11,        /* kind 1, time 0, one byte */
	    0x02, 0x05, 0x02, 0x22, 0x33,  /* kind 2, time 5 */
	    0x2A, 0x0A, 0x00,              /* kind 42, time 10, empty */
	    0x80, 0x01, 0x03, 0x01, 0x44,  /* kind 128, time 3 */
	    0x05, 0x01, 0x00,              /* kind 5, time 1 */
	};
	static const uint64_t kinds[] = {1u, 2u, 42u, 128u, 5u};
	static const uint64_t times[] = {0u, 5u, 10u, 3u, 1u};
	a2_demo d;
	kpnp_demo_iter it;
	kpnp_demo_record r = record_slot();
	uint64_t total = 0u;
	size_t i;

	d.n = 0u;
	append(&d, signature, KPNP_DEMO_SIGNATURE_LEN);
	append(&d, recs, sizeof recs);
	it = begin(d.b, d.n);
	for (i = 0u; i < 5u; i++) {
		TEST_ASSERT(kpnp_demo_next(&it, &r) == KPNP_OK);
		TEST_CHECK_(r.kind == kinds[i] && r.time_us == times[i], "record %u", (unsigned)i);
		total += r.time_us;
	}
	TEST_CHECK(total == 19u);
	TEST_CHECK(kpnp_demo_next(&it, &r) == KPNP_EMPTY && it.end == KPNP_DEMO_EOF);
}

/* 13: the writer takes any kind and time, writes them as the shortest varints, and refuses an out too small without
   writing anything. */
static void record_write_edges(void)
{
	static const uint64_t values[] = {0u, 1u, 127u, 128u, 16383u, 16384u, UINT64_C(1) << 63, UINT64_MAX};
	uint8_t body[3] = {0xAA, 0xBB, 0xCC};
	size_t i;

	for (i = 0u; i < COUNT_OF(values); i++) {
		kpnp_demo_record rec = record_slot();
		kpnp_demo_record got = record_slot();
		kpnp_demo_iter it;
		uint8_t buf[64];
		uint8_t file[96];
		size_t len = 0u;
		size_t head = 0u;
		size_t m;

		/* the first two records, then the one under test as the third: any kind */
		memcpy(file, signature, 8u);
		rec.kind = 1u;
		TEST_ASSERT(kpnp_demo_record_write(&rec, kpnp_mspan_of(file + 8, 40u), &len) == KPNP_OK);
		head = 8u + len;
		rec.kind = 2u;
		TEST_ASSERT(kpnp_demo_record_write(&rec, kpnp_mspan_of(file + head, 40u), &len) == KPNP_OK);
		head += len;
		rec.kind = values[i];
		rec.time_us = 0u;
		rec.body = kpnp_span_of(body, sizeof body);
		TEST_ASSERT(kpnp_demo_record_write(&rec, kpnp_mspan_of(buf, sizeof buf), &len) == KPNP_OK);
		memcpy(file + head, buf, len);
		it = begin(file, head + len);
		TEST_ASSERT(kpnp_demo_next(&it, &got) == KPNP_OK);
		TEST_ASSERT(kpnp_demo_next(&it, &got) == KPNP_OK);
		TEST_ASSERT(kpnp_demo_next(&it, &got) == KPNP_OK);
		TEST_CHECK_(got.kind == values[i] && got.time_us == 0u && got.body.n == 3u && memcmp(got.body.p, body, 3u) == 0,
		            "kind %llu", (unsigned long long)values[i]);
		for (m = 0u; m < len; m++) {
			size_t l2 = 99u;
			uint8_t room[64];

			memset(room, 0xEE, sizeof room);
			TEST_CHECK_(kpnp_demo_record_write(&rec, kpnp_mspan_of(room, m), &l2) == KPNP_E_BUFFER && l2 == 99u &&
			                room[0] == 0xEEu,
			            "kind %llu in %u of %u bytes", (unsigned long long)values[i], (unsigned)m, (unsigned)len);
		}
		/* the time of a record after the first may be any value */
		rec.kind = 9u;
		rec.time_us = values[i];
		TEST_ASSERT(kpnp_demo_record_write(&rec, kpnp_mspan_of(buf, sizeof buf), &len) == KPNP_OK);
		memcpy(file + head, buf, len);
		it = begin(file, head + len);
		TEST_ASSERT(kpnp_demo_next(&it, &got) == KPNP_OK);
		TEST_ASSERT(kpnp_demo_next(&it, &got) == KPNP_OK);
		TEST_ASSERT(kpnp_demo_next(&it, &got) == KPNP_OK);
		TEST_CHECK(got.kind == 9u && got.time_us == values[i] && got.body.n == 3u);
	}
}

/* The argument checks of the five functions. */
static void demo_args(void)
{
	a2_demo d;
	kpnp_demo_iter it;
	kpnp_demo_record r = record_slot();
	uint8_t buf[16];
	size_t len = 0u;

	build_a2(&d);
	memset(&it, 0, sizeof it);
	TEST_CHECK(kpnp_demo_begin(&it, kpnp_span_of(d.b, d.n)) == KPNP_E_STRUCT_SIZE);
	it.size = (uint32_t)sizeof it + 1u;
	TEST_CHECK(kpnp_demo_begin(&it, kpnp_span_of(d.b, d.n)) == KPNP_E_STRUCT_SIZE);
	TEST_CHECK(kpnp_demo_begin(NULL, kpnp_span_of(d.b, d.n)) == KPNP_E_INVALID);
	it.size = (uint32_t)sizeof it;
	TEST_CHECK(kpnp_demo_begin(&it, kpnp_span_of(NULL, 1u)) == KPNP_E_INVALID);
	it = begin(d.b, d.n);
	TEST_CHECK(kpnp_demo_next(&it, NULL) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_demo_next(NULL, &r) == KPNP_E_INVALID);
	r.size = 0u;
	TEST_CHECK(kpnp_demo_next(&it, &r) == KPNP_E_STRUCT_SIZE);
	r = record_slot();
	it.size = 0u;
	TEST_CHECK(kpnp_demo_next(&it, &r) == KPNP_E_STRUCT_SIZE);
	it.size = (uint32_t)sizeof it;
	TEST_CHECK(kpnp_demo_next(&it, &r) == KPNP_OK && it.count == 1u);

	TEST_CHECK(kpnp_demo_signature_write(kpnp_mspan_of(buf, 8u), NULL) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_demo_signature_write(kpnp_mspan_of(NULL, 1u), &len) == KPNP_E_INVALID);
	r = record_slot();
	TEST_CHECK(kpnp_demo_record_write(NULL, kpnp_mspan_of(buf, 16u), &len) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_demo_record_write(&r, kpnp_mspan_of(buf, 16u), NULL) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_demo_record_write(&r, kpnp_mspan_of(NULL, 1u), &len) == KPNP_E_INVALID);
	r.pad = 1u;
	TEST_CHECK(kpnp_demo_record_write(&r, kpnp_mspan_of(buf, 16u), &len) == KPNP_E_INVALID);
	r.pad = 0u;
	r.body = kpnp_span_of(NULL, 1u);
	TEST_CHECK(kpnp_demo_record_write(&r, kpnp_mspan_of(buf, 16u), &len) == KPNP_E_INVALID);
	r.body = kpnp_span_of(NULL, 0u);
	r.size = 0u;
	TEST_CHECK(kpnp_demo_record_write(&r, kpnp_mspan_of(buf, 16u), &len) == KPNP_E_STRUCT_SIZE);
	r.size = (uint32_t)sizeof r;
	TEST_CHECK(kpnp_demo_record_write(&r, kpnp_mspan_of(buf, 16u), &len) == KPNP_OK && len == 3u);
}

/* 13: the header of the record at the start of some bytes: its three varints and their size, whatever follows;
   KPNP_E_SHORT when the bytes end inside the header (a cut or more to come, at every cut), KPNP_E_MALFORMED at a
   malformed varint, nothing set on a refusal. A length past the bytes is not the header's to judge. */
static void head_read_edges(void)
{
	static const uint8_t two_byte_length[] = {0x04, 0xC0, 0x84, 0x3D, 0x81, 0x01, 0xAA};
	static const uint8_t bad_len[] = {0x01, 0x00, 0x80, 0x00};
	kpnp_demo_head h;
	size_t used = 99u;
	size_t n;

	memset(&h, 0, sizeof h);
	h.size = (uint32_t)sizeof h;
	TEST_ASSERT(kpnp_demo_head_read(kpnp_span_of(two_byte_length, sizeof two_byte_length), &h, &used) == KPNP_OK);
	TEST_CHECK(h.kind == 4u && h.time_us == 1000000u && h.length == 129u && used == 6u);
	h.length = 0u;
	for (n = 0u; n < 6u; n++) {
		used = 99u;
		TEST_CHECK_(kpnp_demo_head_read(kpnp_span_of(two_byte_length, n), &h, &used) == KPNP_E_SHORT && used == 99u &&
		            h.length == 0u, "cut to %u", (unsigned)n);
	}
	TEST_CHECK(kpnp_demo_head_read(kpnp_span_of(bad_len, sizeof bad_len), &h, &used) == KPNP_E_MALFORMED &&
	           used == 99u);
	TEST_CHECK(kpnp_demo_head_read(kpnp_span_of(NULL, 0u), &h, &used) == KPNP_E_SHORT);
	TEST_CHECK(kpnp_demo_head_read(kpnp_span_of(NULL, 1u), &h, &used) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_demo_head_read(kpnp_span_of(two_byte_length, 6u), NULL, &used) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_demo_head_read(kpnp_span_of(two_byte_length, 6u), &h, NULL) == KPNP_E_INVALID);
	h.size = 0u;
	TEST_CHECK(kpnp_demo_head_read(kpnp_span_of(two_byte_length, 6u), &h, &used) == KPNP_E_STRUCT_SIZE);
}

/* 13: an empty body and an empty rest are the empty span, kpnp_span_of(NULL, 0). */
static void empty_spans_are_null(void)
{
	static const uint8_t file[] = {0x4B, 0x50, 0x4E, 0x50, 0x0D, 0x0A, 0x1A, 0x0A, 0x01, 0x00, 0x00, 0x02, 0x00, 0x00,
	                               0x05, 0x00, 0x00};
	kpnp_demo_iter it = begin(file, sizeof file);
	kpnp_demo_record r = record_slot();

	TEST_ASSERT(kpnp_demo_next(&it, &r) == KPNP_OK && r.kind == 1u);
	TEST_CHECK(r.body.p == NULL && r.body.n == 0u);
	TEST_CHECK(it.rest.p != NULL && it.rest.n == 6u);
	TEST_ASSERT(kpnp_demo_next(&it, &r) == KPNP_OK && r.kind == 2u);
	TEST_ASSERT(kpnp_demo_next(&it, &r) == KPNP_OK && r.kind == 5u);
	TEST_CHECK(r.body.p == NULL && r.body.n == 0u);
	/* the last record, not of kind 5, ends the bytes: nothing is left to point at */
	it = begin(file, sizeof file - 3u);
	TEST_ASSERT(kpnp_demo_next(&it, &r) == KPNP_OK && kpnp_demo_next(&it, &r) == KPNP_OK);
	TEST_CHECK(it.rest.p == NULL && it.rest.n == 0u);
}

TEST_LIST = {
	{"signature_and_suffix", signature_and_suffix},
	{"a2_demo_both_ways", a2_demo_both_ways},
	{"cut_at_every_byte", cut_at_every_byte},
	{"malformed_record_header", malformed_record_header},
	{"demo_structure", demo_structure},
	{"demo_later_records", demo_later_records},
	{"demo_order_refused", demo_order_refused},
	{"demo_cut_not_refused", demo_cut_not_refused},
	{"unknown_kinds_returned", unknown_kinds_returned},
	{"record_write_edges", record_write_edges},
	{"demo_args", demo_args},
	{"head_read_edges", head_read_edges},
	{"empty_spans_are_null", empty_spans_are_null},
	{NULL, NULL}
};
