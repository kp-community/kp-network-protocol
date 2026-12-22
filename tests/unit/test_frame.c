/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.frame: the framing of Section 6.2 and the rules of Sections 6.3 and 6.5 (kpnp/codec/frame.h). The messages
   are those of Appendix A.2, which are the RFC's own text read back: they show agreement with it, not an independent
   check. The rule table is typed here from the table of 6.5, apart from the library's registry. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_count.h"
#include "base/kpnp_registry.h"
#include "codec/kpnp_frame.h"
#include "kpnp/codec.h"
#include "kpnp/codec/frame.h"
#include "kpnp/codec/header.h"
#include "kpnp/diag.h"
#include "kpnp/registry.h"
#include "kpnp_test_guard.h"
#include "kpnp_test_rand.h"

/* A.2: the client's HELLO body, 45 bytes (offered 1, mtu 1200, rate 25000, the extension "KP_DRAFT_HASHFETCH_1",
   software "ck 1.23") */
static const uint8_t g_hello_body[45] = {
	0x01, 0x01, 0x01, 0x02, 0x02, 0xB0, 0x09, 0x03, 0x03, 0xA8, 0xC3, 0x01,
	0x0A, 0x16, 0x00, 0x14, 0x4B, 0x50, 0x5F, 0x44, 0x52, 0x41, 0x46, 0x54, 0x5F, 0x48, 0x41, 0x53, 0x48, 0x46, 0x45,
	0x54, 0x43, 0x48, 0x5F, 0x31,
	0x0D, 0x07, 0x63, 0x6B, 0x20, 0x31, 0x2E, 0x32, 0x33,
};

/* A.2: a CLOSE message, reason 6, text "map change" */
static const uint8_t g_close[13] = { 0x07, 0x0B, 0x06, 0x6D, 0x61, 0x70, 0x20, 0x63, 0x68, 0x61, 0x6E, 0x67, 0x65 };

/* A.2: the client's first datagram: a 7-byte header, then the STREAM message (type 1, 49 bytes: stream 0, offset 0,
   and the HELLO message 09 2D and its body). Built here from the pieces. */
#define FIRST_LEN (7u + 2u + 49u)
static void first_datagram(uint8_t *d)
{
	static const uint8_t head[] = { 0x40, 0xA7, 0xC2, 0x01, 0x5E, 0x00, 0x00, 0x01, 0x31, 0x00, 0x00, 0x09, 0x2D };

	memcpy(d, head, sizeof head);
	memcpy(d + sizeof head, g_hello_body, sizeof g_hello_body);
}

static kpnp_msg_view fresh_view(void)
{
	kpnp_msg_view m;

	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	return m;
}

static kpnp_frame_iter fresh_iter(void)
{
	kpnp_frame_iter it;

	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	return it;
}

/* ---- datagrams ---- */

/* 6.2, REQ-FRAME-002, A.2: the first datagram holds one STREAM message of 49 bytes, whose body holds the HELLO
   message; the header-only datagram holds none; the CLOSE message is type 7 with 11 bytes */
static void a2_messages(void)
{
	uint8_t d[FIRST_LEN];
	size_t count = 99u;
	kpnp_frame_iter it = fresh_iter();
	kpnp_msg_view m = fresh_view();
	kpnp_span stream_bytes;

	first_datagram(d);
	TEST_CHECK(kpnp_frame_check(kpnp_span_of(d + 7, FIRST_LEN - 7u), &count) == KPNP_OK && count == 1u);
	TEST_CHECK(kpnp_frame_begin(&it, kpnp_span_of(d + 7, FIRST_LEN - 7u)) == KPNP_OK);
	TEST_CHECK(kpnp_frame_next(&it, &m) == KPNP_OK && m.type.v == 1u && m.body.n == 49u && m.body.p == d + 9);
	stream_bytes = kpnp_span_of(m.body.p + 2, m.body.n - 2u);
	TEST_CHECK(kpnp_frame_next(&it, &m) == KPNP_EMPTY);

	TEST_CHECK(kpnp_frame_check(stream_bytes, &count) == KPNP_OK && count == 1u);
	TEST_CHECK(kpnp_frame_begin(&it, stream_bytes) == KPNP_OK && kpnp_frame_next(&it, &m) == KPNP_OK);
	TEST_CHECK(m.type.v == 9u && m.body.n == 45u && memcmp(m.body.p, g_hello_body, 45u) == 0);
}

/* 6.2, REQ-FRAME-002, A.2: a header-only datagram holds no message; the CLOSE message is type 7 with 11 bytes */
static void a2_close(void)
{
	size_t count = 99u;
	kpnp_frame_iter it = fresh_iter();
	kpnp_msg_view m = fresh_view();

	TEST_CHECK(kpnp_frame_check(kpnp_span_of(NULL, 0u), &count) == KPNP_OK && count == 0u);
	TEST_CHECK(kpnp_frame_check(kpnp_span_of(g_close, sizeof g_close), &count) == KPNP_OK && count == 1u);
	TEST_CHECK(kpnp_frame_begin(&it, kpnp_span_of(g_close, sizeof g_close)) == KPNP_OK &&
		kpnp_frame_next(&it, &m) == KPNP_OK);
	TEST_CHECK(m.type.v == 7u && m.body.n == 11u && m.body.p == g_close + 2);
}

/* 5.1, 6.2, REQ-HDR-005, REQ-HDR-009, REQ-HDR-010, REQ-INT-004, REQ-FRAME-002: the first datagram of A.2 cut at
   every byte: a cut in the header or in the message is cut short, and the datagram is discarded (no effect, as
   5.1 says); only the cut at the end of the header, which is a datagram with no message, and the whole one, pass */
static void datagram_cut_every_byte(void)
{
	uint8_t d[FIRST_LEN];
	size_t cut;

	first_datagram(d);
	for (cut = 0; cut <= FIRST_LEN; cut++) {
		kpnp_header h = { (uint32_t)sizeof h, 0u, { 0u }, 0u, 0u, { 0u }, { 0u } };
		size_t hlen = 0u;
		size_t count = 99u;
		kpnp_result r = kpnp_header_decode(kpnp_span_of(d, cut), false, &h, &hlen);

		if (r == KPNP_OK) {
			r = kpnp_frame_check(kpnp_span_of(d + hlen, cut - hlen), &count);
		}
		if (cut == 7u || cut == FIRST_LEN) {
			TEST_CHECK_(r == KPNP_OK && count == (cut == 7u ? 0u : 1u), "cut at %u", (unsigned)cut);
		} else {
			TEST_CHECK_(r == KPNP_E_SHORT && kpnp_codec_outcome(r, KPNP_AT_DATAGRAM) == KPNP_DISCARDED,
				"cut at %u", (unsigned)cut);
		}
	}
}

typedef struct bad_run {
	size_t n;
	uint8_t b[16];
	kpnp_result err;
} bad_run;

/* 6.1, 6.2, REQ-INT-004, REQ-FRAME-002: a malformed type or length is MALFORMED, a cut one SHORT; either discards
   the datagram. The check gives a count of 0 and a walk meets the same error where it is, whatever came before. */
static void datagram_malformed(void)
{
	static const bad_run runs[] = {
		{ 3, { 0x80, 0x00, 0x00 }, KPNP_E_MALFORMED },
		{ 3, { 0x01, 0x80, 0x00 }, KPNP_E_MALFORMED },
		{ 12, { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01, 0x00 }, KPNP_E_MALFORMED },
		{ 11, { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x02, 0x00 }, KPNP_E_MALFORMED },
		{ 11, { 0x01, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x02 }, KPNP_E_MALFORMED },
		{ 4, { 0x00, 0x00, 0x80, 0x00 }, KPNP_E_MALFORMED },
		{ 4, { 0x00, 0x00, 0x80, 0x80 }, KPNP_E_SHORT },
		{ 2, { 0x01, 0x80 }, KPNP_E_SHORT },
		{ 1, { 0x01 }, KPNP_E_SHORT },
		{ 1, { 0x80 }, KPNP_E_SHORT },
		{ 2, { 0x01, 0x01 }, KPNP_E_SHORT },
		{ 5, { 0x00, 0x00, 0x02, 0x03, 0xAA }, KPNP_E_SHORT },
	};
	size_t i;

	for (i = 0; i < COUNT_OF(runs); i++) {
		size_t count = 99u;
		kpnp_frame_iter it = fresh_iter();
		kpnp_msg_view m = fresh_view();
		kpnp_result walk = KPNP_OK;
		kpnp_result r = kpnp_frame_check(kpnp_span_of(runs[i].b, runs[i].n), &count);

		TEST_CHECK_(r == runs[i].err && count == 0u, "run %u", (unsigned)i);
		TEST_CHECK_(kpnp_codec_outcome(r, KPNP_AT_DATAGRAM) == KPNP_DISCARDED, "outcome of run %u", (unsigned)i);
		TEST_CHECK(kpnp_frame_begin(&it, kpnp_span_of(runs[i].b, runs[i].n)) == KPNP_OK);
		while (walk == KPNP_OK) {
			walk = kpnp_frame_next(&it, &m);
		}
		TEST_CHECK_(walk == runs[i].err, "walk of run %u ends in the same error", (unsigned)i);
		TEST_CHECK_(kpnp_frame_next(&it, &m) == runs[i].err, "walk of run %u stays where it was", (unsigned)i);
	}
}

/* 6.2, 6.5, REQ-MSG-003: PAD is a message of type 0 with a body of any length; a datagram of PADs and nothing else
   is a whole datagram */
static void pad_messages(void)
{
	static const uint8_t pads[] = { 0x00, 0x05, 1, 2, 3, 4, 5, 0x00, 0x00, 0x00, 0x01, 0xFF };
	size_t count = 0u;
	kpnp_frame_iter it = fresh_iter();
	kpnp_msg_view m = fresh_view();

	TEST_CHECK(kpnp_frame_check(kpnp_span_of(pads, sizeof pads), &count) == KPNP_OK && count == 3u);
	TEST_CHECK(kpnp_frame_begin(&it, kpnp_span_of(pads, sizeof pads)) == KPNP_OK);
	TEST_CHECK(kpnp_frame_next(&it, &m) == KPNP_OK && m.type.v == 0u && m.body.n == 5u && m.body.p == pads + 2);
	TEST_CHECK(kpnp_frame_next(&it, &m) == KPNP_OK && m.type.v == 0u && m.body.n == 0u);
	TEST_CHECK(kpnp_frame_next(&it, &m) == KPNP_OK && m.type.v == 0u && m.body.n == 1u && m.body.p == pads + 11);
	TEST_CHECK(kpnp_frame_next(&it, &m) == KPNP_EMPTY && kpnp_frame_next(&it, &m) == KPNP_EMPTY);
}

/* 6.3, REQ-UNKNOWN-001, REQ-UNKNOWN-005: messages of types the library does not know frame like any other: the
   length skips the body; the reserved types 48 to 62 and the largest types are among them */
static void unknown_types_frame(void)
{
	static const uint8_t run[] = { 0x30, 0x02, 0xAA, 0xBB, 0x3E, 0x00, 0x31, 0x01, 0x00, 0x40, 0x03, 1, 2, 3,
		0xFE, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01, 0x00 };
	static const uint64_t types[] = { 48u, 62u, 49u, 64u, UINT64_MAX - 1u };
	size_t count = 0u;
	kpnp_frame_iter it = fresh_iter();
	kpnp_msg_view m = fresh_view();
	size_t i;

	TEST_CHECK(kpnp_frame_check(kpnp_span_of(run, sizeof run), &count) == KPNP_OK && count == 5u);
	TEST_CHECK(kpnp_frame_begin(&it, kpnp_span_of(run, sizeof run)) == KPNP_OK);
	for (i = 0; i < COUNT_OF(types); i++) {
		TEST_CHECK_(kpnp_frame_next(&it, &m) == KPNP_OK && m.type.v == types[i], "message %u", (unsigned)i);
	}
	TEST_CHECK(kpnp_frame_next(&it, &m) == KPNP_EMPTY);
}

/* The walk's checks: begin and next check the size and pad the caller set, and a view's pad is the library's. */
static void walk_checks(void)
{
	static const uint8_t run[] = { 0x00, 0x00 };
	kpnp_frame_iter it = fresh_iter();
	kpnp_msg_view m = fresh_view();

	it.size = 0u;
	TEST_CHECK(kpnp_frame_begin(&it, kpnp_span_of(run, sizeof run)) == KPNP_E_STRUCT_SIZE);
	it = fresh_iter();
	it.pad = 1u;
	TEST_CHECK(kpnp_frame_begin(&it, kpnp_span_of(run, sizeof run)) == KPNP_E_INVALID);
	it = fresh_iter();
	TEST_CHECK(kpnp_frame_begin(&it, kpnp_span_of(run, sizeof run)) == KPNP_OK);
	m.size = 0u;
	TEST_CHECK(kpnp_frame_next(&it, &m) == KPNP_E_STRUCT_SIZE);
	m.size = (uint32_t)sizeof m;
	m.pad = 7u;
	TEST_CHECK(kpnp_frame_next(&it, &m) == KPNP_OK && m.pad == 0u);
	TEST_CHECK(kpnp_frame_next(&it, &m) == KPNP_EMPTY);
}

/* ---- writing ---- */

/* 6.2, A.2: the CLOSE message and the HELLO message are written as the vectors give them */
static void write_a2(void)
{
	uint8_t out[64];
	size_t len = 99u;

	TEST_CHECK(kpnp_frame_write(kpnp_msg_type_of(KPNP_MSG_CLOSE), kpnp_span_of(g_close + 2, 11u), kpnp_mspan_of(out, sizeof out),
		&len) == KPNP_OK && len == 13u && memcmp(out, g_close, 13u) == 0);
	TEST_CHECK(kpnp_frame_write(kpnp_msg_type_of(KPNP_MSG_HELLO), kpnp_span_of(g_hello_body, 45u),
		kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK && len == 47u && out[0] == 0x09u && out[1] == 0x2Du &&
		memcmp(out + 2, g_hello_body, 45u) == 0);
}

/* 6.2: a message of len bytes needs exactly that room; with a byte less nothing is written and *len is 0. */
static bool write_needs_exact_room(kpnp_msg_type type, kpnp_span body, size_t len)
{
	uint8_t out[80];
	size_t wrote = 99u;

	memset(out, KPNP_TEST_GUARD, sizeof out);
	if (kpnp_frame_write(type, body, kpnp_mspan_of(out, len - 1u), &wrote) != KPNP_E_BUFFER || wrote != 0u) {
		return false;
	}
	if (out[0] != KPNP_TEST_GUARD || out[len - 2u] != KPNP_TEST_GUARD) {
		return false;
	}
	return kpnp_frame_write(type, body, kpnp_mspan_of(out, len), &wrote) == KPNP_OK && wrote == len &&
		out[len] == KPNP_TEST_GUARD;
}

/* One seeded message of any type and a body of 0 to 48 bytes: written, checked, read from a stream run, and sized. */
static bool write_case(kpnp_test_rand *rng)
{
	uint8_t body[48];
	uint8_t out[80];
	uint64_t draw = kpnp_test_rand_next(rng);
	uint64_t type = kpnp_test_rand_next(rng) >> (draw % 64u);
	size_t n = (size_t)(draw >> 8) % (sizeof body + 1u);
	size_t k;
	size_t len = 0u;
	size_t count = 0u;
	size_t used = 0u;
	kpnp_msg_view m = fresh_view();

	for (k = 0; k < n; k++) {
		body[k] = (uint8_t)kpnp_test_rand_next(rng);
	}
	if (kpnp_frame_write(kpnp_msg_type_of(type), kpnp_span_of(body, n), kpnp_mspan_of(out, sizeof out), &len) !=
	    KPNP_OK) {
		return false;
	}
	if (kpnp_frame_check(kpnp_span_of(out, len), &count) != KPNP_OK || count != 1u) {
		return false;
	}
	if (kpnp_frame_stream_next(kpnp_span_of(out, len), UINT64_MAX, &m, &used) != KPNP_OK || used != len) {
		return false;
	}
	if (m.type.v != type || m.body.n != n || (n != 0u && memcmp(m.body.p, body, n) != 0)) {
		return false;
	}
	return write_needs_exact_room(kpnp_msg_type_of(type), kpnp_span_of(body, n), len);
}

/* 6.2, REQ-FRAME-001: 5000 seeded messages, of any type (the writer writes any), come back whole. */
static void write_roundtrip(void)
{
	kpnp_test_rand rng = kpnp_test_rand_seed(UINT64_C(0x5EED2105));
	uint32_t i;

	for (i = 0; i < 5000u; i++) {
		if (!TEST_CHECK_(write_case(&rng), "case %u", (unsigned)i)) {
			break;
		}
	}
}

/* ---- streams ---- */

/* 6.1, 6.2, REQ-INT-004, REQ-FRAME-002: the HELLO message of A.2 (47 bytes) cut at every byte is cut short and the
   stream waits; whole it is read with the bytes it took, and bytes after it are left */
static void stream_cut_every_byte(void)
{
	uint8_t msg[49];
	size_t cut;

	msg[0] = 0x09u;
	msg[1] = 0x2Du;
	memcpy(msg + 2, g_hello_body, 45u);
	msg[47] = 0x55u;
	msg[48] = 0x66u;
	for (cut = 0; cut <= sizeof msg; cut++) {
		kpnp_msg_view m = fresh_view();
		size_t used = 99u;
		kpnp_result r = kpnp_frame_stream_next(kpnp_span_of(msg, cut), 4096u, &m, &used);

		if (cut < 47u) {
			TEST_CHECK_(r == KPNP_E_SHORT && used == 0u && kpnp_codec_outcome(r, KPNP_AT_STREAM) == KPNP_WAIT,
				"cut at %u", (unsigned)cut);
		} else {
			TEST_CHECK_(r == KPNP_OK && used == 47u && m.type.v == 9u && m.body.n == 45u && m.body.p == msg + 2,
				"cut at %u", (unsigned)cut);
		}
	}
}

/* 6.2, REQ-FRAME-004: a length past max_message is a limit error as soon as the length is read, with no body
   there; a length of max_message waits for its body (or is read); the error is a protocol error in a stream */
static void stream_limit(void)
{
	static const uint8_t over[] = { 0x09, 0x2E };
	static const uint8_t at[] = { 0x09, 0x2D };
	static const uint8_t zero_over[] = { 0x01, 0x01, 0xAA };
	static const uint8_t zero_at[] = { 0x01, 0x00, 0xAA };
	kpnp_msg_view m = fresh_view();
	size_t used = 99u;
	kpnp_result r;

	r = kpnp_frame_stream_next(kpnp_span_of(over, sizeof over), 45u, &m, &used);
	TEST_CHECK(r == KPNP_E_LIMIT && used == 0u && kpnp_codec_outcome(r, KPNP_AT_STREAM) == KPNP_E_PROTOCOL);
	r = kpnp_frame_stream_next(kpnp_span_of(at, sizeof at), 45u, &m, &used);
	TEST_CHECK(r == KPNP_E_SHORT && kpnp_codec_outcome(r, KPNP_AT_STREAM) == KPNP_WAIT);
	r = kpnp_frame_stream_next(kpnp_span_of(zero_over, sizeof zero_over), 0u, &m, &used);
	TEST_CHECK(r == KPNP_E_LIMIT && used == 0u);
	r = kpnp_frame_stream_next(kpnp_span_of(zero_at, sizeof zero_at), 0u, &m, &used);
	TEST_CHECK(r == KPNP_OK && used == 2u && m.type.v == 1u && m.body.n == 0u);
	r = kpnp_frame_stream_next(kpnp_span_of(over, sizeof over), UINT64_MAX, &m, &used);
	TEST_CHECK(r == KPNP_E_SHORT);
}

/* 6.1, REQ-INT-005, REQ-INT-004: in a stream a malformed type or length is a protocol error; a cut one waits */
static void stream_malformed(void)
{
	static const bad_run runs[] = {
		{ 3, { 0x80, 0x00, 0x00 }, KPNP_E_MALFORMED },
		{ 3, { 0x01, 0x80, 0x00 }, KPNP_E_MALFORMED },
		{ 11, { 0x01, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x02 }, KPNP_E_MALFORMED },
		{ 1, { 0x80 }, KPNP_E_SHORT },
		{ 2, { 0x01, 0x80 }, KPNP_E_SHORT },
		{ 0, { 0 }, KPNP_E_SHORT },
	};
	size_t i;

	for (i = 0; i < COUNT_OF(runs); i++) {
		kpnp_msg_view m = fresh_view();
		size_t used = 99u;
		kpnp_result r = kpnp_frame_stream_next(kpnp_span_of(runs[i].b, runs[i].n), 4096u, &m, &used);

		TEST_CHECK_(r == runs[i].err && used == 0u, "run %u", (unsigned)i);
		TEST_CHECK_(kpnp_codec_outcome(r, KPNP_AT_STREAM) == (r == KPNP_E_SHORT ? KPNP_WAIT : KPNP_E_PROTOCOL),
			"outcome of run %u", (unsigned)i);
	}
}

/* The view's size is checked, its pad is written by the library. */
static void stream_view(void)
{
	static const uint8_t msg[] = { 0x00, 0x01, 0xAA };
	kpnp_msg_view m = fresh_view();
	size_t used = 99u;

	m.size = 0u;
	TEST_CHECK(kpnp_frame_stream_next(kpnp_span_of(msg, sizeof msg), 16u, &m, &used) == KPNP_E_STRUCT_SIZE);
	m.size = (uint32_t)sizeof m;
	m.pad = 7u;
	TEST_CHECK(kpnp_frame_stream_next(kpnp_span_of(msg, sizeof msg), 16u, &m, &used) == KPNP_OK && used == 3u &&
		m.pad == 0u);
}

/* ---- rules ---- */

typedef struct rule_row {
	uint64_t type;
	uint32_t from;
	uint32_t places;
} rule_row;

/* The table of 6.5: type, From and In (D = 1, S0 = 2, S1 = 4; client = 1, server = 2). */
static const rule_row g_core[] = {
	{ 0, 3, 1 }, { 1, 3, 1 }, { 2, 2, 3 }, { 3, 2, 1 }, { 5, 1, 1 }, { 7, 3, 1 }, { 9, 3, 2 }, { 11, 2, 2 },
	{ 13, 2, 2 }, { 15, 2, 2 }, { 17, 2, 2 }, { 19, 2, 2 }, { 21, 2, 2 }, { 23, 2, 2 }, { 25, 1, 2 }, { 27, 2, 3 },
	{ 29, 1, 2 }, { 31, 1, 2 }, { 33, 1, 2 }, { 35, 2, 4 }, { 37, 3, 2 }, { 39, 2, 3 }, { 41, 1, 3 },
};

/* What 6.3 and 6.5 make of the type in the place from the side, from the table above and the lowest bit alone. */
static uint32_t expected_rule(uint64_t type, uint32_t place, uint32_t from)
{
	size_t i;

	for (i = 0; i < COUNT_OF(g_core); i++) {
		if (g_core[i].type == type) {
			return (g_core[i].from & from) != 0u && (g_core[i].places & place) != 0u ? KPNP_MSG_READ :
				KPNP_MSG_REFUSE;
		}
	}
	return (type & 1u) == 0u ? KPNP_MSG_SKIP : KPNP_MSG_REFUSE;
}

/* 6.3, 6.5, REQ-UNKNOWN-001, -002, -004, -005, REQ-MSG-003 to -005: every type from 0 to 127 and the largest, in every place from
   every side, against the table of 6.5; a type that is not in it is skipped when its lowest bit is zero (the
   reserved 48 to 62 among them) and refused when it is one */
static void rule_table(void)
{
	static const uint64_t extra[] = { 128u, 255u, 256u, UINT64_C(1) << 32, UINT64_C(1) << 63, UINT64_MAX - 1u,
		UINT64_MAX };
	static const uint32_t places[] = { KPNP_PLACE_D, KPNP_PLACE_S0, KPNP_PLACE_S1 };
	static const uint32_t sides[] = { KPNP_FROM_CLIENT, KPNP_FROM_SERVER };
	size_t i;
	size_t p;
	size_t s;

	for (i = 0; i < 128u + COUNT_OF(extra); i++) {
		uint64_t type = i < 128u ? i : extra[i - 128u];

		for (p = 0; p < COUNT_OF(places); p++) {
			for (s = 0; s < COUNT_OF(sides); s++) {
				uint32_t rule = 99u;
				kpnp_result r = kpnp_frame_rule(kpnp_msg_type_of(type), (kpnp_reg_place)places[p],
					(kpnp_reg_from)sides[s], &rule);

				TEST_CHECK_(r == KPNP_OK && rule == expected_rule(type, places[p], sides[s]),
					"type %llu place %u side %u: rule %u", (unsigned long long)type, (unsigned)places[p],
					(unsigned)sides[s], (unsigned)rule);
			}
		}
	}
}

/* The diagnostic 6.3 and 6.5 give a refused type, from the table above: not in it, from the wrong side, else in
   the wrong place. */
static uint32_t expected_refusal(uint64_t type, uint32_t from)
{
	size_t i;

	for (i = 0; i < COUNT_OF(g_core); i++) {
		if (g_core[i].type == type) {
			return (g_core[i].from & from) == 0u ? KPNP_DIAG_WRONG_SIDE : KPNP_DIAG_WRONG_PLACE;
		}
	}
	return KPNP_DIAG_UNKNOWN_TYPE;
}

/* 6.3, 6.5, REQ-MSG-004, -005, REQ-UNKNOWN-002: every type the rule refuses, in every place from every side, is
   refused for the reason the table of 6.5 gives; and the side that sent what a side receives is the other one */
static void refusal_diag_table(void)
{
	static const uint32_t places[] = { KPNP_PLACE_D, KPNP_PLACE_S0, KPNP_PLACE_S1 };
	static const uint32_t sides[] = { KPNP_FROM_CLIENT, KPNP_FROM_SERVER };
	size_t refused = 0u;
	uint64_t type;
	size_t p;
	size_t s;

	TEST_CHECK(kpnp_reg_peer_of(KPNP_FROM_CLIENT) == KPNP_FROM_SERVER);
	TEST_CHECK(kpnp_reg_peer_of(KPNP_FROM_SERVER) == KPNP_FROM_CLIENT);
	for (type = 0u; type < 130u; type++) {
		for (p = 0; p < COUNT_OF(places); p++) {
			for (s = 0; s < COUNT_OF(sides); s++) {
				uint32_t diag;

				if (expected_rule(type, places[p], sides[s]) != KPNP_MSG_REFUSE) {
					continue;
				}
				refused++;
				diag = kpnp_frame_refusal_diag(kpnp_msg_type_of(type), (kpnp_reg_from)sides[s]);
				TEST_CHECK_(diag == expected_refusal(type, sides[s]), "type %llu place %u side %u: diag %u",
					(unsigned long long)type, (unsigned)places[p], (unsigned)sides[s], (unsigned)diag);
			}
		}
	}
	TEST_CHECK(refused > 0u);
	TEST_CHECK(kpnp_frame_refusal_diag(kpnp_msg_type_of(KPNP_MSG_INPUT), KPNP_FROM_SERVER) == KPNP_DIAG_WRONG_SIDE);
	TEST_CHECK(kpnp_frame_refusal_diag(kpnp_msg_type_of(KPNP_MSG_SNAP), KPNP_FROM_SERVER) == KPNP_DIAG_WRONG_PLACE);
	TEST_CHECK(kpnp_frame_refusal_diag(kpnp_msg_type_of(65u), KPNP_FROM_CLIENT) == KPNP_DIAG_UNKNOWN_TYPE);
}

/* 6.5: the registry holds exactly the 23 core types of the table, and what 6.5 says for each: its sender, its
   places, and the kind of body */
static void core_types_table(void)
{
	static const struct {
		uint64_t type;
		uint32_t body;
	} kinds[] = {
		{ 0, KPNP_BODY_NONE }, { 1, KPNP_BODY_REST }, { 2, KPNP_BODY_RUN }, { 3, KPNP_BODY_RUN },
		{ 5, KPNP_BODY_RUN }, { 7, KPNP_BODY_REST }, { 9, KPNP_BODY_PARAMS }, { 11, KPNP_BODY_FIXED },
		{ 13, KPNP_BODY_COUNTED }, { 15, KPNP_BODY_FIXED }, { 17, KPNP_BODY_REST }, { 19, KPNP_BODY_RUN },
		{ 21, KPNP_BODY_COUNTED }, { 23, KPNP_BODY_FIXED }, { 25, KPNP_BODY_FIXED }, { 27, KPNP_BODY_RUN },
		{ 29, KPNP_BODY_REST }, { 31, KPNP_BODY_REST }, { 33, KPNP_BODY_FIXED }, { 35, KPNP_BODY_REST },
		{ 37, KPNP_BODY_PARAMS }, { 39, KPNP_BODY_RUN }, { 41, KPNP_BODY_RUN },
	};
	size_t i;

	TEST_CHECK(kpnp_reg_msg_count() == COUNT_OF(g_core) && COUNT_OF(kinds) == COUNT_OF(g_core));
	for (i = 0; i < COUNT_OF(kinds); i++) {
		const kpnp_reg_msg *row = kpnp_reg_msg_find(kpnp_msg_type_of(kinds[i].type));

		if (row == NULL) {
			TEST_CHECK_(false, "type %u is a core type", (unsigned)kinds[i].type);
			continue;
		}
		TEST_CHECK_(row->body == kinds[i].body, "type %u: body kind %u", (unsigned)kinds[i].type,
			(unsigned)row->body);
		TEST_CHECK_(row->from == g_core[i].from && row->places == g_core[i].places, "type %u: side and place",
			(unsigned)kinds[i].type);
	}
}

/* The arguments: a place of the three, a side of the two, and a rule to write. */
static void rule_arguments(void)
{
	uint32_t rule = 99u;

	TEST_CHECK(kpnp_frame_rule(kpnp_msg_type_of(KPNP_MSG_STREAM), KPNP_PLACE_D, KPNP_FROM_EITHER, &rule) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_frame_rule(kpnp_msg_type_of(KPNP_MSG_STREAM), KPNP_PLACE_D, KPNP_FROM_NONE, &rule) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_frame_rule(kpnp_msg_type_of(KPNP_MSG_STREAM), KPNP_PLACE_D, KPNP_FROM_CLIENT, NULL) == KPNP_E_INVALID);
	TEST_CHECK(rule == 99u);
}

TEST_LIST = {
	{ "a2_messages", a2_messages },
	{ "a2_close", a2_close },
	{ "datagram_cut_every_byte", datagram_cut_every_byte },
	{ "datagram_malformed", datagram_malformed },
	{ "pad_messages", pad_messages },
	{ "unknown_types_frame", unknown_types_frame },
	{ "walk_checks", walk_checks },
	{ "write_a2", write_a2 },
	{ "write_roundtrip", write_roundtrip },
	{ "stream_cut_every_byte", stream_cut_every_byte },
	{ "stream_limit", stream_limit },
	{ "stream_malformed", stream_malformed },
	{ "stream_view", stream_view },
	{ "rule_table", rule_table },
	{ "core_types_table", core_types_table },
	{ "rule_arguments", rule_arguments },
	{ "refusal_diag_table", refusal_diag_table },
	{ NULL, NULL }
};
