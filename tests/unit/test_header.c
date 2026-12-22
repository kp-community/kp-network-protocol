/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.header: the datagram header of Section 5.1 (kpnp/codec/header.h). The two datagrams are those of Appendix
   A.2, which are the RFC's own text read back: they show agreement with it, not an independent check. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "kpnp/codec.h"
#include "kpnp/codec/header.h"
#include "kpnp_test_guard.h"
#include "kpnp_test_rand.h"

#define FLAGS_BIT7 0x80u

/* A.2: the client's first datagram begins with this header: connection 5e01c2a7, sequence 0, no acknowledgement */
static const uint8_t g_first[] = { 0x40, 0xA7, 0xC2, 0x01, 0x5E, 0x00, 0x00 };

/* A.2: a datagram with no message, sequence 7, ack 4, ack bits 0000000D, ack delay 3 */
static const uint8_t g_ack[] = { 0x41, 0xA7, 0xC2, 0x01, 0x5E, 0x07, 0x00, 0x04, 0x00, 0x0D, 0x00, 0x00, 0x00, 0x03 };

static kpnp_header fresh(void)
{
	kpnp_header h;

	memset(&h, 0, sizeof h);
	h.size = (uint32_t)sizeof h;
	return h;
}

/* 5.1, REQ-HDR-011: the first datagram's header of A.2, both ways; the bytes A7 C2 01 5E are the
   connection identifier 5e01c2a7 */
static void a2_first(void)
{
	kpnp_header h = fresh();
	size_t len = 99u;
	uint8_t out[16];

	TEST_CHECK(kpnp_header_decode(kpnp_span_of(g_first, sizeof g_first), false, &h, &len) == KPNP_OK && len == 7u);
	TEST_CHECK(h.flags == 0x40u && h.conn.v == UINT32_C(0x5E01C2A7) && h.seq.v == 0u);
	TEST_CHECK(h.ack.v == 0u && h.ack_bits == 0u && h.ack_delay_ms == 0u);
	TEST_CHECK(kpnp_header_encode(&h, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK && len == 7u &&
		memcmp(out, g_first, 7u) == 0);
}

/* 5.1, 5.3, REQ-HDR-011: the datagram with acknowledgement fields of A.2, both ways */
static void a2_ack(void)
{
	kpnp_header h = fresh();
	size_t len = 99u;
	uint8_t out[16];

	TEST_CHECK(kpnp_header_decode(kpnp_span_of(g_ack, sizeof g_ack), false, &h, &len) == KPNP_OK && len == 14u);
	TEST_CHECK(h.flags == 0x41u && h.conn.v == UINT32_C(0x5E01C2A7) && h.seq.v == 7u);
	TEST_CHECK(h.ack.v == 4u && h.ack_bits == 0x0Du && h.ack_delay_ms == 3u);
	TEST_CHECK(kpnp_header_encode(&h, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK && len == 14u &&
		memcmp(out, g_ack, 14u) == 0);
}

/* 5.1, REQ-HDR-005: a datagram shorter than its header is cut short, whatever its length, with and without bit 0,
   and its outcome is a discard. That a discarded datagram has no effect (REQ-HDR-010) is only partly shown here: the
   outcome is what the codec decides, the rest is the connection's. */
static void header_lengths(void)
{
	size_t n;

	for (n = 0; n <= 15u; n++) {
		size_t with_ack = n >= KPNP_HEADER_WITH_ACK ? KPNP_HEADER_WITH_ACK : 0u;
		size_t without = n >= KPNP_HEADER_MIN ? KPNP_HEADER_MIN : 0u;
		kpnp_header h = fresh();
		size_t len = 99u;
		kpnp_result r;
		uint8_t d[16];

		memcpy(d, g_ack, 14u);
		d[14] = 0x77u;
		r = kpnp_header_decode(kpnp_span_of(d, n), false, &h, &len);
		TEST_CHECK_(r == (with_ack != 0u ? KPNP_OK : KPNP_E_SHORT) && len == with_ack, "ack header in %u bytes",
			(unsigned)n);
		if (r != KPNP_OK) {
			TEST_CHECK_(kpnp_codec_outcome(r, KPNP_AT_DATAGRAM) == KPNP_DISCARDED, "outcome in %u bytes",
				(unsigned)n);
			TEST_CHECK_(h.flags == 0u && h.conn.v == 0u, "h untouched in %u bytes", (unsigned)n);
		}
		memcpy(d, g_first, 7u);
		memset(d + 7, 0x55, 9u);
		h = fresh();
		r = kpnp_header_decode(kpnp_span_of(d, n), false, &h, &len);
		TEST_CHECK_(r == (without != 0u ? KPNP_OK : KPNP_E_SHORT) && len == without, "plain header in %u bytes",
			(unsigned)n);
	}
}

/* 5.1, REQ-HDR-001 to -003, -006, -007: all 256 values of the first byte, with the seal off and on. Bit 6 must be
   one and bit 7 zero; bit 5 only when sealing is active; bits 1 to 4 are ignored and kept; bit 0 gives the 14-byte
   header. A refused byte is MALFORMED, whatever follows, and is a discarded datagram. */
static void first_byte_all(void)
{
	unsigned b;
	unsigned sealing;

	for (sealing = 0; sealing < 2u; sealing++) {
		for (b = 0; b < 256u; b++) {
			uint8_t d[KPNP_HEADER_WITH_ACK];
			kpnp_header h = fresh();
			size_t len = 99u;
			bool high_ok = (b & 0x80u) == 0u && (b & 0x40u) != 0u;
			bool seal_ok = (b & KPNP_HEADER_SEALED) == 0u || sealing != 0u;
			kpnp_result r;

			memset(d, 0x11, sizeof d);
			d[0] = (uint8_t)b;
			r = kpnp_header_decode(kpnp_span_of(d, sizeof d), sealing != 0u, &h, &len);
			if (high_ok && seal_ok) {
				TEST_CHECK_(r == KPNP_OK && h.flags == b && len == ((b & KPNP_HEADER_ACK) != 0u ? 14u : 7u),
					"byte %02X, sealing %u", b, sealing);
				TEST_CHECK_(h.conn.v == UINT32_C(0x11111111) && h.seq.v == 0x1111u, "byte %02X fields", b);
			} else {
				TEST_CHECK_(r == KPNP_E_MALFORMED && len == 0u && h.flags == 0u, "byte %02X, sealing %u", b,
					sealing);
				TEST_CHECK_(kpnp_codec_outcome(r, KPNP_AT_DATAGRAM) == KPNP_DISCARDED, "outcome of byte %02X", b);
			}
		}
	}
}

/* 5.1: the first byte is judged as soon as it is there, before the length is; an empty datagram is cut short */
static void bad_byte_before_length(void)
{
	kpnp_header h = fresh();
	size_t len = 99u;
	uint8_t one[1] = { 0xFFu };

	TEST_CHECK(kpnp_header_decode(kpnp_span_of(one, 1u), false, &h, &len) == KPNP_E_MALFORMED);
	one[0] = 0x00u;
	TEST_CHECK(kpnp_header_decode(kpnp_span_of(one, 1u), false, &h, &len) == KPNP_E_MALFORMED);
	one[0] = 0x40u;
	TEST_CHECK(kpnp_header_decode(kpnp_span_of(one, 1u), false, &h, &len) == KPNP_E_SHORT);
	TEST_CHECK(kpnp_header_decode(kpnp_span_of(NULL, 0u), false, &h, &len) == KPNP_E_SHORT && len == 0u);
}

/* 5.1, 5.3: an acknowledgement delay of 255 is read and written as it is; a header with bit 0 clear gives zero
   ack fields even though the bytes after it hold something */
static void ack_fields(void)
{
	kpnp_header h = fresh();
	size_t len = 0u;
	uint8_t d[KPNP_HEADER_WITH_ACK];
	uint8_t out[KPNP_HEADER_WITH_ACK];

	memcpy(d, g_ack, sizeof d);
	d[13] = 0xFFu;
	TEST_CHECK(kpnp_header_decode(kpnp_span_of(d, sizeof d), false, &h, &len) == KPNP_OK && h.ack_delay_ms == 255u);
	TEST_CHECK(kpnp_header_encode(&h, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK && len == 14u &&
		memcmp(out, d, sizeof d) == 0);
	d[0] = 0x40u;
	h = fresh();
	h.ack.v = 9u;
	TEST_CHECK(kpnp_header_decode(kpnp_span_of(d, sizeof d), false, &h, &len) == KPNP_OK && len == 7u && h.ack.v == 0u &&
		h.ack_bits == 0u && h.ack_delay_ms == 0u);
}

/* 5.1, REQ-HDR-011: 20000 seeded headers of the sender's form (bit 6 one; bits 5 and 7 zero; bits 1 to 4 zero)
   come back as they were, in 7 or 14 bytes, and need exactly that room */
static kpnp_header random_header(kpnp_test_rand *rng)
{
	kpnp_header h = fresh();
	uint64_t draw = kpnp_test_rand_next(rng);
	bool ack = (draw & 1u) != 0u;

	h.flags = KPNP_HEADER_FIXED | (ack ? KPNP_HEADER_ACK : 0u);
	h.conn = kpnp_conn_id_of((uint32_t)(draw >> 8));
	h.seq = kpnp_seq16_of((uint16_t)(draw >> 40));
	if (ack) {
		draw = kpnp_test_rand_next(rng);
		h.ack = kpnp_seq16_of((uint16_t)draw);
		h.ack_bits = (uint32_t)(draw >> 16);
		h.ack_delay_ms = (uint32_t)(draw >> 48) % (KPNP_ACK_DELAY_MAX + 1u);
	}
	return h;
}

/* Whether h written in exactly its room reads back as it was, and a byte less is refused. */
static bool roundtrips(const kpnp_header *h)
{
	kpnp_header back = fresh();
	uint8_t out[KPNP_HEADER_WITH_ACK + 1u];
	size_t len = 0u;
	size_t used = 0u;
	size_t want = (h->flags & KPNP_HEADER_ACK) != 0u ? KPNP_HEADER_WITH_ACK : KPNP_HEADER_MIN;

	memset(out, KPNP_TEST_GUARD, sizeof out);
	if (kpnp_header_encode(h, kpnp_mspan_of(out, want), &len) != KPNP_OK || len != want || out[want] != KPNP_TEST_GUARD) {
		return false;
	}
	if (kpnp_header_decode(kpnp_span_of(out, len), false, &back, &used) != KPNP_OK || used != len) {
		return false;
	}
	if (back.flags != h->flags || back.conn.v != h->conn.v || back.seq.v != h->seq.v) {
		return false;
	}
	if (back.ack.v != h->ack.v || back.ack_bits != h->ack_bits || back.ack_delay_ms != h->ack_delay_ms) {
		return false;
	}
	return kpnp_header_encode(h, kpnp_mspan_of(out, want - 1u), &len) == KPNP_E_BUFFER && len == 0u;
}

static void header_roundtrip(void)
{
	kpnp_test_rand rng = kpnp_test_rand_seed(UINT64_C(0x5EED2104));
	uint32_t i;

	for (i = 0; i < 20000u; i++) {
		kpnp_header h = random_header(&rng);

		if (!TEST_CHECK_(roundtrips(&h), "case %u", (unsigned)i)) {
			break;
		}
	}
}

/* 5.1: the encoder refuses acknowledgement fields while bit 0 is clear, a delay over 255 and flags over one byte
   (INVALID); it writes any other flags, so that a tool can make a datagram a receiver must discard; a short buffer
   is KPNP_E_BUFFER and is not written */
static void encode_rules(void)
{
	kpnp_header h = fresh();
	uint8_t out[KPNP_HEADER_WITH_ACK];
	uint8_t bad[1];
	size_t len = 99u;
	size_t back = 0u;

	h.flags = KPNP_HEADER_FIXED;
	h.ack = kpnp_seq16_of(1u);
	TEST_CHECK(kpnp_header_encode(&h, kpnp_mspan_of(out, sizeof out), &len) == KPNP_E_INVALID);
	h.ack = kpnp_seq16_of(0u);
	h.ack_bits = 1u;
	TEST_CHECK(kpnp_header_encode(&h, kpnp_mspan_of(out, sizeof out), &len) == KPNP_E_INVALID);
	h.ack_bits = 0u;
	h.ack_delay_ms = 1u;
	TEST_CHECK(kpnp_header_encode(&h, kpnp_mspan_of(out, sizeof out), &len) == KPNP_E_INVALID);
	h.ack_delay_ms = 0u;
	h.flags = KPNP_HEADER_FIXED | KPNP_HEADER_ACK;
	h.ack_delay_ms = KPNP_ACK_DELAY_MAX + 1u;
	TEST_CHECK(kpnp_header_encode(&h, kpnp_mspan_of(out, sizeof out), &len) == KPNP_E_INVALID);
	h.ack_delay_ms = KPNP_ACK_DELAY_MAX;
	TEST_CHECK(kpnp_header_encode(&h, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK && len == 14u);
	h.flags = 0x100u | KPNP_HEADER_ACK;
	TEST_CHECK(kpnp_header_encode(&h, kpnp_mspan_of(out, sizeof out), &len) == KPNP_E_INVALID);

	h = fresh();
	h.flags = FLAGS_BIT7;
	TEST_CHECK(kpnp_header_encode(&h, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK && len == 7u && out[0] == 0x80u);
	TEST_CHECK(kpnp_header_decode(kpnp_span_of(out, len), false, &h, &len) == KPNP_E_MALFORMED);
	h = fresh();
	h.flags = KPNP_HEADER_FIXED | KPNP_HEADER_SEALED;
	TEST_CHECK(kpnp_header_encode(&h, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK && out[0] == 0x60u);
	TEST_CHECK(kpnp_header_decode(kpnp_span_of(out, len), false, &h, &back) == KPNP_E_MALFORMED);
	TEST_CHECK(kpnp_header_decode(kpnp_span_of(out, len), true, &h, &back) == KPNP_OK && back == 7u);

	h = fresh();
	h.flags = KPNP_HEADER_FIXED;
	bad[0] = KPNP_TEST_GUARD;
	TEST_CHECK(kpnp_header_encode(&h, kpnp_mspan_of(bad, 1u), &len) == KPNP_E_BUFFER && len == 0u && bad[0] == KPNP_TEST_GUARD);
	TEST_CHECK(kpnp_header_encode(&h, kpnp_mspan_of(NULL, 0u), &len) == KPNP_E_BUFFER && len == 0u);
}

/* The size member is checked by both functions. */
static void size_checks(void)
{
	kpnp_header h = fresh();
	size_t len = 99u;
	uint8_t out[KPNP_HEADER_WITH_ACK];

	h.flags = KPNP_HEADER_FIXED;
	h.size = 0u;
	TEST_CHECK(kpnp_header_encode(&h, kpnp_mspan_of(out, sizeof out), &len) == KPNP_E_STRUCT_SIZE);
	TEST_CHECK(kpnp_header_decode(kpnp_span_of(g_first, sizeof g_first), false, &h, &len) == KPNP_E_STRUCT_SIZE);
	h.size = (uint32_t)sizeof h + 1u;
	TEST_CHECK(kpnp_header_encode(&h, kpnp_mspan_of(out, sizeof out), &len) == KPNP_E_STRUCT_SIZE);
	TEST_CHECK(kpnp_header_decode(kpnp_span_of(g_first, sizeof g_first), false, &h, &len) == KPNP_E_STRUCT_SIZE);
}

/* 5.2 test 3: the identifier of a datagram with the header's shape is read from bytes 1 to 4 whatever follows;
   bits 6 and 7 not as 5.1 gives them, and fewer than seven bytes, give none, and bit 5 is not looked at. */
static void peek_conn(void)
{
	uint8_t d[sizeof g_ack];
	kpnp_conn_id c = kpnp_conn_id_of(7u);
	size_t n;

	memcpy(d, g_ack, sizeof d);
	TEST_CHECK(kpnp_header_peek(kpnp_span_of(g_first, sizeof g_first), &c) == KPNP_OK && c.v == 0x5E01C2A7u);
	c = kpnp_conn_id_of(7u);
	d[0] = (uint8_t)(KPNP_HEADER_FIXED | KPNP_HEADER_SEALED | 0x1Eu);
	TEST_CHECK(kpnp_header_peek(kpnp_span_of(d, sizeof d), &c) == KPNP_OK && c.v == 0x5E01C2A7u);
	for (n = 0u; n < KPNP_HEADER_MIN; n++) {
		c = kpnp_conn_id_of(7u);
		TEST_CHECK(kpnp_header_peek(kpnp_span_of(g_first, n), &c) == KPNP_E_SHORT && c.v == 7u);
		TEST_MSG("length %u", (unsigned)n);
	}
	d[0] = (uint8_t)(KPNP_HEADER_FIXED | FLAGS_BIT7);
	TEST_CHECK(kpnp_header_peek(kpnp_span_of(d, sizeof d), &c) == KPNP_E_MALFORMED && c.v == 7u);
	d[0] = 0x00u;
	TEST_CHECK(kpnp_header_peek(kpnp_span_of(d, 1u), &c) == KPNP_E_MALFORMED && c.v == 7u);
	d[0] = 0xFFu;
	TEST_CHECK(kpnp_header_peek(kpnp_span_of(d, sizeof d), &c) == KPNP_E_MALFORMED && c.v == 7u);
	TEST_CHECK(kpnp_header_peek(kpnp_span_of(g_first, sizeof g_first), NULL) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_header_peek(kpnp_span_of(NULL, 1u), &c) == KPNP_E_INVALID && c.v == 7u);
}

TEST_LIST = {
	{ "a2_first", a2_first },
	{ "a2_ack", a2_ack },
	{ "header_lengths", header_lengths },
	{ "first_byte_all", first_byte_all },
	{ "bad_byte_before_length", bad_byte_before_length },
	{ "ack_fields", ack_fields },
	{ "header_roundtrip", header_roundtrip },
	{ "encode_rules", encode_rules },
	{ "size_checks", size_checks },
	{ "peek_conn", peek_conn },
	{ NULL, NULL }
};
