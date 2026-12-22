/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The fuzz target of the datagram: its header (5.1) and the framing of its messages (6.2). The input is a datagram.

   The header is decoded with sealing off and with sealing on. Each result is one of KPNP_OK, KPNP_E_SHORT and
   KPNP_E_MALFORMED, and each of the last two is a discarded datagram (kpnp_codec_outcome). A header that decodes is
   at most 14 bytes, 14 exactly when bit 0 is set, and writes back as the bytes it was read from. Sealing on gives
   the answer of sealing off except for bit 5, which it accepts and sealing off refuses.

   The rest of the datagram is checked (kpnp_frame_check) and walked (kpnp_frame_begin and kpnp_frame_next): the
   check's result is one of KPNP_OK, KPNP_E_SHORT and KPNP_E_MALFORMED; when it is KPNP_OK the walk gives exactly
   the counted messages and then KPNP_EMPTY, each body lies inside the datagram, the views follow one another and
   fill it, and the messages written again from the views are the bytes of the datagram (a datagram a receiver
   accepts is the one framing of its messages); when it is not, the walk meets the same error after fewer messages
   than the datagram could hold. The rule of each message (kpnp_frame_rule) is, in every place from every side, one
   of the three, and for a type the registry lists it is KPNP_MSG_SKIP never; for one it does not list, KPNP_MSG_SKIP
   exactly when the lowest bit is zero.

   The same entry point is linked into the libFuzzer binary fuzz_datagram (clang-fuzz) and into the smoke test
   every preset runs (fuzz_smoke_main.c). A broken rule aborts, which the fuzzer reports as a crash. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FUZZ_TARGET "fuzz_datagram"
#include "base/kpnp_count.h"
#include "fuzz_check.h"
#include "kpnp/codec.h"
#include "kpnp/codec/frame.h"
#include "kpnp/codec/header.h"
#include "kpnp/registry.h"

#define MAX_INPUT 4096u
#define SEALED_BIT 0x20u /* the model's own literals: it does not share the codec's names */

/* The only results the header and the framing give a datagram (3.1), each with its outcome for a datagram. */
static void check_result(kpnp_result r)
{
	CHECK(r == KPNP_OK || r == KPNP_E_SHORT || r == KPNP_E_MALFORMED);
	CHECK(kpnp_codec_outcome(r, KPNP_AT_DATAGRAM) == (r == KPNP_OK ? KPNP_OK : KPNP_DISCARDED));
}

/* 5.1: what the header decoder must say, worked out from the text apart from it: the first byte is judged as soon
   as it is there (bit 6 one, bit 7 zero, bit 5 only when sealing is on), then the length it asks for. */
static kpnp_result header_model(const uint8_t *data, size_t size, bool sealing)
{
	if (size == 0u) {
		return KPNP_E_SHORT;
	}
	if ((data[0] & 0xC0u) != 0x40u || ((data[0] & SEALED_BIT) != 0u && !sealing)) {
		return KPNP_E_MALFORMED;
	}
	return size >= ((data[0] & KPNP_HEADER_ACK) != 0u ? KPNP_HEADER_WITH_ACK : KPNP_HEADER_MIN) ? KPNP_OK : KPNP_E_SHORT;
}

static void check_header_model(const uint8_t *data, size_t size, kpnp_result off, kpnp_result on)
{
	CHECK(off == header_model(data, size, false));
	CHECK(on == header_model(data, size, true));
}

/* 5.2 test 3: the peek finds an identifier only with bits 6 and 7 right and seven bytes or more, and it is the one
   the decoder reads whenever the decoder reads one. */
static void check_peek(const uint8_t *data, size_t size, kpnp_result off, const kpnp_header *h)
{
	kpnp_conn_id c = kpnp_conn_id_of(0u);
	kpnp_result r = kpnp_header_peek(kpnp_span_of(data, size), &c);

	CHECK(r == KPNP_OK || r == KPNP_E_SHORT || r == KPNP_E_MALFORMED);
	CHECK((r == KPNP_OK) == (size >= KPNP_HEADER_MIN && (data[0] & 0xC0u) == 0x40u));
	CHECK(off != KPNP_OK || (r == KPNP_OK && kpnp_conn_id_eq(c, h->conn)));
}

/* 5.1: the header, with sealing off and on; returns its length, or 0 when the datagram is discarded. */
static size_t check_header(const uint8_t *data, size_t size)
{
	kpnp_header off;
	kpnp_header on;
	size_t off_len = 77u;
	size_t on_len = 77u;
	uint8_t back[KPNP_HEADER_WITH_ACK];
	size_t back_len = 0u;
	kpnp_result roff;
	kpnp_result ron;

	memset(&off, 0, sizeof off);
	memset(&on, 0, sizeof on);
	off.size = (uint32_t)sizeof off;
	on.size = (uint32_t)sizeof on;
	roff = kpnp_header_decode(kpnp_span_of(data, size), false, &off, &off_len);
	ron = kpnp_header_decode(kpnp_span_of(data, size), true, &on, &on_len);
	check_result(roff);
	check_result(ron);
	check_header_model(data, size, roff, ron);
	check_peek(data, size, roff, &off);
	if (roff != KPNP_OK) {
		CHECK(off_len == 0u);
		return 0u;
	}
	CHECK(ron == KPNP_OK && on_len == off_len && on.flags == off.flags);
	CHECK(off_len == ((off.flags & KPNP_HEADER_ACK) != 0u ? KPNP_HEADER_WITH_ACK : KPNP_HEADER_MIN));
	CHECK(off_len <= size && data[0] == off.flags);
	CHECK(kpnp_header_encode(&off, kpnp_mspan_of(back, sizeof back), &back_len) == KPNP_OK && back_len == off_len &&
		memcmp(back, data, off_len) == 0);
	return off_len;
}

/* 6.3, 6.5: a message's rule in every place from every side. */
static void check_rules(kpnp_msg_type type)
{
	static const kpnp_reg_place places[] = { KPNP_PLACE_D, KPNP_PLACE_S0, KPNP_PLACE_S1 };
	static const kpnp_reg_from sides[] = { KPNP_FROM_CLIENT, KPNP_FROM_SERVER };
	bool core = kpnp_reg_msg_find(type) != NULL;
	size_t p;
	size_t s;

	for (p = 0u; p < COUNT_OF(places); p++) {
		for (s = 0u; s < COUNT_OF(sides); s++) {
			uint32_t rule = 0u;

			CHECK(kpnp_frame_rule(type, places[p], sides[s], &rule) == KPNP_OK);
			CHECK(rule == KPNP_MSG_READ || rule == KPNP_MSG_SKIP || rule == KPNP_MSG_REFUSE);
			CHECK(!core || rule != KPNP_MSG_SKIP);
			CHECK(core || (rule == KPNP_MSG_SKIP) == ((type.v & 1u) == 0u));
		}
	}
}

/* 6.2: the walk of a run that the check accepted, and the run written again from its views. */
static void check_walk_whole(const uint8_t *run, size_t size, size_t count)
{
	kpnp_frame_iter it;
	kpnp_msg_view m;
	uint8_t again[MAX_INPUT + 64u];
	size_t at = 0u;
	size_t seen = 0u;
	kpnp_result r;

	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	m.size = (uint32_t)sizeof m;
	CHECK(kpnp_frame_begin(&it, kpnp_span_of(run, size)) == KPNP_OK);
	while ((r = kpnp_frame_next(&it, &m)) == KPNP_OK) {
		size_t wrote = 0u;

		CHECK(m.pad == 0u && m.body.n <= size - at);
		CHECK(kpnp_frame_write(m.type, m.body, kpnp_mspan_of(again + at, sizeof again - at), &wrote) == KPNP_OK);
		CHECK(wrote > m.body.n && at + wrote <= size);
		CHECK(m.body.n == 0u || m.body.p == run + at + (wrote - m.body.n));
		at += wrote;
		seen++;
		CHECK(seen <= count);
		check_rules(m.type);
	}
	CHECK(r == KPNP_EMPTY && seen == count && at == size && (size == 0u || memcmp(again, run, size) == 0));
}

/* 6.2: the walk of a run that the check refused meets the same error, after fewer messages than the bytes could hold. */
static void check_walk_refused(const uint8_t *run, size_t size, kpnp_result want)
{
	kpnp_frame_iter it;
	kpnp_msg_view m;
	size_t seen = 0u;
	kpnp_result r;

	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	m.size = (uint32_t)sizeof m;
	CHECK(kpnp_frame_begin(&it, kpnp_span_of(run, size)) == KPNP_OK);
	while ((r = kpnp_frame_next(&it, &m)) == KPNP_OK) {
		seen++;
		CHECK(seen <= size);
	}
	CHECK(r == want);
	CHECK(kpnp_frame_next(&it, &m) == want);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	static const uint8_t none[1] = { 0u };
	size_t hlen;
	size_t count = 77u;
	kpnp_result r;

	if (size > MAX_INPUT) {
		return 0;
	}
	if (data == NULL) {
		data = none; /* an empty input may come with no pointer; the library is given a pointer all the same */
	}
	hlen = check_header(data, size);
	/* the messages of a header-less input are checked as well: the framing does not depend on the header */
	r = kpnp_frame_check(kpnp_span_of(data + hlen, size - hlen), &count);
	check_result(r);
	if (r == KPNP_OK) {
		CHECK(count <= size - hlen);
		check_walk_whole(data + hlen, size - hlen, count);
	} else {
		CHECK(count == 0u);
		check_walk_refused(data + hlen, size - hlen, r);
	}
	return 0;
}
