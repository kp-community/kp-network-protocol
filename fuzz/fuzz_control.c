/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The fuzz target of the control bodies (kpnp/codec/control.h, RFC 4.5, 4.6, 5.6, 6.4, 10). The input is

     k | bytes

   where k (the first byte) picks the body kind, k mod 9: HELLO from a client, HELLO from a server, PARAM from a
   client, PARAM from a server, CLOSE, STREAM from a client, STREAM from a server, COMMAND, USERINFO; the bytes are
   the body. Each result is checked against a contract worked out apart from the code:
     - a read gives OK or one of the errors a codec gives for a body (SHORT, MALFORMED, RANGE, LIMIT);
     - a parameter walk over any bytes ends in KPNP_EMPTY or an error, never leaves the body, and the values it gives
       are those bytes in order;
     - a HELLO that was accepted holds 1 to 8 versions of 1 to 999, a "software" of at most 64 bytes, only parameters
       of the table, each in the range 4.5 gives, extensions that the other side's reader would take (a server's base
       is 0 or a multiple of 32 from 64); it is written again (the extensions as hello_ext gives them) and the bytes
       read back to the same fields, and writing those gives the same bytes once more; every prefix of a short one
       is accepted, cut (SHORT), or lacks "offered" (RANGE);
     - a PARAM body of over 4096 bytes is LIMIT; a client's "snap_usec" is at most 1000000, a server's at most 4294967295;
     - a CLOSE is never refused: a body with no well-formed reason (found by a scan here) reads as reason 1 and no
       text;
     - a PARAM, CLOSE, STREAM, COMMAND or USERINFO that was accepted is written again: STREAM, COMMAND, USERINFO and
       a CLOSE of at most 255 bytes without a zero byte give the bytes of the input, a longer CLOSE text or one with a
       zero byte is refused by the writer, a PARAM reads back to the same fields.
   A broken rule aborts, which the fuzzer reports as a crash. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define FUZZ_TARGET "fuzz_control"
#include "base/kpnp_count.h"
#include "fuzz_check.h"
#include "kpnp/codec/control.h"

#define MAX_BODY 8192u
#define KINDS 9u
#define SHORT_BODY 128u

static bool memchr_zero(kpnp_span s)
{
	return s.n != 0u && memchr(s.p, 0, s.n) != NULL;
}

static bool codec_error(kpnp_result r)
{
	return r == KPNP_E_SHORT || r == KPNP_E_MALFORMED || r == KPNP_E_RANGE || r == KPNP_E_LIMIT;
}

/* 4.5: what each varint parameter's value may be, as the RFC's table gives it. */
typedef struct model_row {
	uint32_t id;
	uint32_t sender; /* 1 client, 2 server, 3 both */
	uint64_t min;
	uint64_t max;
	size_t offset;
} model_row;

static const model_row g_model[] = {
	{2u, 3u, KPNP_MTU_MIN, KPNP_MTU_MAX, offsetof(kpnp_hello, mtu)},
	{3u, 3u, 0u, UINT64_MAX, offsetof(kpnp_hello, rate)},
	{4u, 3u, KPNP_WINDOW_MIN, UINT64_MAX, offsetof(kpnp_hello, window)},
	{5u, 3u, KPNP_MAX_MESSAGE_MIN, UINT64_MAX, offsetof(kpnp_hello, max_message)},
	{6u, 1u, 1u, KPNP_CLIENT_LIMIT_MAX, offsetof(kpnp_hello, max_entities)},
	{7u, 1u, 1u, KPNP_CLIENT_LIMIT_MAX, offsetof(kpnp_hello, max_classes)},
	{8u, 1u, 1u, KPNP_CLIENT_LIMIT_MAX, offsetof(kpnp_hello, max_table_bytes)},
	{9u, 1u, 1u, KPNP_CLIENT_LIMIT_MAX, offsetof(kpnp_hello, max_table_entries)},
	{12u, 1u, 0u, KPNP_SNAP_USEC_MAX, offsetof(kpnp_hello, snap_usec)},
	{14u, 1u, 1u, KPNP_CLIENT_LIMIT_MAX, offsetof(kpnp_hello, max_tables)},
	{15u, 1u, KPNP_HISTORY_MIN, KPNP_HISTORY_MAX, offsetof(kpnp_hello, history)},
	{16u, 1u, 1u, KPNP_MAX_PARTS_MAX, offsetof(kpnp_hello, max_parts)},
	{17u, 1u, 1u, KPNP_CLIENT_LIMIT_MAX, offsetof(kpnp_hello, max_manifest)},
	{18u, 3u, 0u, KPNP_ACK_DELAY_PARAM_MAX, offsetof(kpnp_hello, ack_delay)},
};

static uint64_t member(const kpnp_hello *h, const model_row *r)
{
	uint64_t v;

	memcpy(&v, (const char *)h + r->offset, sizeof v);
	return v;
}

/* The walk: every parameter lies inside the body, in order, and the walk ends. */
static void check_walk(kpnp_span body)
{
	kpnp_param_iter it;
	kpnp_param_view p;
	size_t before;
	kpnp_result r;

	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	memset(&p, 0, sizeof p);
	p.size = (uint32_t)sizeof p;
	CHECK(kpnp_params_begin(&it, body) == KPNP_OK);
	for (;;) {
		before = it.rest.n;
		r = kpnp_params_next(&it, &p);
		if (r != KPNP_OK) {
			CHECK(r == KPNP_EMPTY || codec_error(r));
			CHECK(it.rest.n == before);
			CHECK((r == KPNP_EMPTY) == (before == 0u));
			return;
		}
		CHECK(it.rest.n < before);
		CHECK(p.value.n <= before - it.rest.n);
		CHECK(p.value.n == 0u || (p.value.p >= body.p && p.value.p + p.value.n <= body.p + body.n));
		CHECK(it.rest.p + it.rest.n == body.p + body.n);
	}
}

/* No identifier repeats in an accepted body, except 10 in a HELLO. */
static void check_no_repeats(kpnp_span body, bool ext_may_repeat)
{
	kpnp_param_iter it = {.size = (uint32_t)sizeof it};
	kpnp_param_view p = {.size = (uint32_t)sizeof p};
	kpnp_param_iter inner;
	kpnp_param_view q = {.size = (uint32_t)sizeof q};
	size_t count = 0u;
	size_t i;

	CHECK(kpnp_params_begin(&it, body) == KPNP_OK);
	while (kpnp_params_next(&it, &p) == KPNP_OK) {
		inner = (kpnp_param_iter){.size = (uint32_t)sizeof inner};
		CHECK(kpnp_params_begin(&inner, body) == KPNP_OK);
		for (i = 0u; i < count; i++) {
			CHECK(kpnp_params_next(&inner, &q) == KPNP_OK);
			CHECK(q.id.v != p.id.v || (ext_may_repeat && p.id.v == 10u));
		}
		count++;
	}
}

/* An accepted HELLO satisfies the table. */
static void check_hello_fields(const kpnp_hello *h, kpnp_reg_from side)
{
	size_t i;
	uint32_t k;

	CHECK(h->offered_count >= 1u && h->offered_count <= KPNP_CONNECT_VERSIONS_MAX);
	CHECK(side != KPNP_FROM_SERVER || h->offered_count == 1u); /* 4.5: a server's "offered" is the one version in use */
	for (k = 0u; k < h->offered_count; k++) {
		CHECK(h->offered[k].v >= 1u && h->offered[k].v <= 999u);
	}
	CHECK(((h->present >> 1) & 1u) == 1u);
	CHECK(h->software.n <= KPNP_SOFTWARE_MAX && !memchr_zero(h->software));
	CHECK(h->body.n <= KPNP_HELLO_BODY_MAX);
	CHECK(h->reserved_id == 0u);
	for (i = 0u; i < COUNT_OF(g_model); i++) {
		const model_row *r = &g_model[i];
		bool sent = (r->sender & (uint32_t)side) != 0u;
		uint64_t v = member(h, r);

		if (sent && ((h->present >> r->id) & 1u) != 0u) {
			CHECK(v >= r->min && v <= r->max);
		} else {
			CHECK(((h->present >> r->id) & 1u) == 0u);
		}
	}
	CHECK((h->present & ~((UINT64_C(1) << 19) - 1u)) == 0u);
	CHECK(((h->present >> 0) & 1u) == 0u && ((h->present >> 11) & 1u) == 0u);
	CHECK((((h->present >> 10) & 1u) == 1u) == (h->ext_count != 0u));
}

/* The same fields on both sides of a write and a read. */
static bool same_fields(const kpnp_hello *a, const kpnp_hello *b)
{
	size_t i;

	if (a->offered_count != b->offered_count || a->present != b->present || a->ext_count != b->ext_count ||
	    a->software.n != b->software.n) {
		return false;
	}
	for (i = 0u; i < a->offered_count; i++) {
		if (a->offered[i].v != b->offered[i].v) {
			return false;
		}
	}
	for (i = 0u; i < COUNT_OF(g_model); i++) {
		if (member(a, &g_model[i]) != member(b, &g_model[i])) {
			return false;
		}
	}
	return a->software.n == 0u || memcmp(a->software.p, b->software.p, a->software.n) == 0;
}

/* Writes what h holds, with its extensions as hello_ext gives them. */
static kpnp_result write_back(const kpnp_hello *h, kpnp_reg_from side, kpnp_ext_view *ext, uint8_t *out,
                              size_t *len)
{
	kpnp_hello w = *h;
	size_t i;

	CHECK(h->ext_count <= MAX_BODY / 4u);
	for (i = 0u; i < h->ext_count; i++) {
		ext[i].size = (uint32_t)sizeof ext[i];
		CHECK(kpnp_hello_ext(h, i, &ext[i]) == KPNP_OK);
		CHECK(ext[i].name_ok <= 1u && ext[i].name.n <= KPNP_HELLO_BODY_MAX && !memchr_zero(ext[i].name));
		CHECK(side == KPNP_FROM_CLIENT || (ext[i].base == 0u || (ext[i].base >= 64u && ext[i].base % 32u == 0u)));
	}
	w.ext = ext;
	return kpnp_hello_write(&w, side, kpnp_mspan_of(out, MAX_BODY), len);
}

static void fuzz_hello(kpnp_span body, kpnp_reg_from side)
{
	static kpnp_ext_view ext[MAX_BODY / 4u];
	static uint8_t first[MAX_BODY];
	static uint8_t second[MAX_BODY];
	kpnp_hello h;
	kpnp_hello again;
	kpnp_result r;
	size_t len1 = 0u;
	size_t len2 = 0u;
	size_t n;

	memset(&h, 0, sizeof h);
	h.size = (uint32_t)sizeof h;
	r = kpnp_hello_read(body, side, &h);
	CHECK(r == KPNP_OK || codec_error(r));
	CHECK((r == KPNP_E_LIMIT) == (body.n > KPNP_HELLO_BODY_MAX));
	if (r != KPNP_OK) {
		return;
	}
	check_hello_fields(&h, side);
	if (body.n <= SHORT_BODY) {
		check_no_repeats(body, true);
	}
	r = write_back(&h, side, ext, first, &len1);
	if (side == KPNP_FROM_CLIENT && body.n > 4093u) {
		CHECK(r == KPNP_OK || r == KPNP_E_INVALID); /* 4.5: a client's HELLO body is written up to 4093 bytes */
		if (r != KPNP_OK) {
			return;
		}
	}
	CHECK(r == KPNP_OK);
	CHECK(len1 <= body.n && len1 >= 3u);
	memset(&again, 0, sizeof again);
	again.size = (uint32_t)sizeof again;
	CHECK(kpnp_hello_read(kpnp_span_of(first, len1), side, &again) == KPNP_OK);
	CHECK(same_fields(&h, &again));
	CHECK(write_back(&again, side, ext, second, &len2) == KPNP_OK);
	CHECK(len1 == len2 && memcmp(first, second, len1) == 0);
	if (body.n <= SHORT_BODY) {
		for (n = 0u; n < body.n; n++) {
			r = kpnp_hello_read(kpnp_span_of(body.p, n), side, &again);
			CHECK(r == KPNP_OK || r == KPNP_E_SHORT || r == KPNP_E_RANGE);
		}
	}
}

static void fuzz_param(kpnp_span body, kpnp_reg_from side)
{
	kpnp_param p;
	kpnp_param q;
	uint8_t out[64];
	size_t len = 0u;
	kpnp_result r;

	memset(&p, 0, sizeof p);
	p.size = (uint32_t)sizeof p;
	r = kpnp_param_read(body, side, &p);
	CHECK(r == KPNP_OK || codec_error(r));
	CHECK((r == KPNP_E_LIMIT) == (body.n > KPNP_HELLO_BODY_MAX)); /* 4.6: a PARAM body is bounded as a HELLO's is */
	if (r != KPNP_OK) {
		return;
	}
	if (body.n <= SHORT_BODY) {
		check_no_repeats(body, false);
	}
	CHECK((p.present & ~((UINT64_C(1) << 3) | (UINT64_C(1) << 12))) == 0u);
	/* 4.6 (B.44): a client's "snap_usec" is at most 1000000; a server's at most 4294967295 */
	CHECK(((p.present >> 12) & 1u) == 0u || p.snap_usec <= (side == KPNP_FROM_SERVER ? UINT64_C(4294967295) : KPNP_SNAP_USEC_MAX));
	CHECK(((p.present >> 3) & 1u) != 0u || p.rate.v == 0u);
	CHECK(((p.present >> 12) & 1u) != 0u || p.snap_usec == 0u);
	CHECK(kpnp_param_write(&p, side, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK);
	memset(&q, 0, sizeof q);
	q.size = (uint32_t)sizeof q;
	CHECK(kpnp_param_read(kpnp_span_of(out, len), side, &q) == KPNP_OK);
	CHECK(q.present == p.present && q.rate.v == p.rate.v && q.snap_usec == p.snap_usec);
}

/* 5.6: the leading varint of body, scanned by hand: its value and its length, or false when the bytes do not begin
   with one whole varint in its shortest form (empty, cut, a last byte of 0 after another byte, past 64 bits). */
static bool scan_varint(kpnp_span body, uint64_t *value, size_t *used)
{
	uint64_t v = 0u;
	size_t i;

	for (i = 0u; i < body.n && i < 10u; i++) {
		uint8_t b = body.p[i];

		if (i == 9u && b > 1u) {
			return false;
		}
		v |= (uint64_t)(b & 0x7Fu) << (7u * (unsigned)i);
		if ((b & 0x80u) == 0u) {
			if (i != 0u && b == 0u) {
				return false;
			}
			*value = v;
			*used = i + 1u;
			return true;
		}
	}
	return false;
}

static void fuzz_close(kpnp_span body)
{
	static uint8_t out[MAX_BODY];
	kpnp_close m;
	size_t len = 0u;
	kpnp_result r;
	bool writable;
	kpnp_span shown;
	uint64_t reason = 0u;
	size_t used = 0u;

	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	r = kpnp_close_read(body, &m);
	CHECK(r == KPNP_OK); /* 5.6: no body is an error, and a CLOSE has no limit */
	if (!scan_varint(body, &reason, &used)) {
		CHECK(m.reason.v == 1u && m.text.n == 0u); /* no well-formed reason: reason 1, no text */
		return;
	}
	CHECK(m.reason.v == reason && m.text.n == body.n - used);
	CHECK(m.text.n < body.n && (m.text.n == 0u || m.text.p + m.text.n == body.p + body.n));
	shown = kpnp_close_text_shown(m.text);
	CHECK(shown.n <= KPNP_CLOSE_TEXT_MAX && shown.n <= m.text.n && (shown.n == 0u || shown.p == m.text.p));
	CHECK(shown.n == m.text.n || shown.n == KPNP_CLOSE_TEXT_MAX || m.text.p[shown.n] == 0u);
	writable = m.text.n <= KPNP_CLOSE_TEXT_MAX && !memchr_zero(m.text);
	r = kpnp_close_write(&m, kpnp_mspan_of(out, sizeof out), &len);
	if (writable) {
		CHECK(r == KPNP_OK && len == body.n && memcmp(out, body.p, len) == 0);
	} else {
		CHECK(r == KPNP_E_INVALID);
	}
}

static void fuzz_stream(kpnp_span body, kpnp_reg_from side)
{
	static uint8_t out[MAX_BODY];
	kpnp_stream m;
	size_t len = 0u;
	kpnp_result r;

	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	r = kpnp_stream_read(body, side, &m);
	CHECK(r == KPNP_OK || codec_error(r));
	CHECK(r != KPNP_E_LIMIT);
	if (r != KPNP_OK) {
		return;
	}
	CHECK(m.stream.v == 0u || (m.stream.v == 1u && side == KPNP_FROM_SERVER));
	CHECK(m.data.n <= UINT64_MAX - m.offset.v);
	CHECK(kpnp_stream_write(&m, side, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK);
	CHECK(len == body.n && memcmp(out, body.p, len) == 0);
}

static void fuzz_command(kpnp_span body)
{
	static uint8_t out[MAX_BODY];
	kpnp_command m;
	size_t len = 0u;
	kpnp_result r;

	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	r = kpnp_command_read(body, &m);
	CHECK(r == KPNP_OK || codec_error(r));
	CHECK(r != KPNP_E_LIMIT);
	if (r != KPNP_OK) {
		return;
	}
	CHECK(m.text.n <= KPNP_COMMAND_TEXT_MAX && !memchr_zero(m.text));
	CHECK(kpnp_command_write(&m, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK);
	CHECK(len == body.n && memcmp(out, body.p, len) == 0);
}

static void fuzz_userinfo(kpnp_span body)
{
	static uint8_t out[MAX_BODY];
	kpnp_span text;
	size_t len = 0u;
	kpnp_result r = kpnp_userinfo_read(body, &text);

	CHECK((r == KPNP_OK) == (body.n <= KPNP_USERINFO_MAX && !memchr_zero(body)));
	CHECK(r == KPNP_OK || r == KPNP_E_RANGE || r == KPNP_E_MALFORMED);
	if (r != KPNP_OK) {
		return;
	}
	CHECK(text.n == body.n && text.p == body.p && !memchr_zero(text));
	CHECK(kpnp_userinfo_write(text, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK);
	CHECK(len == body.n && (len == 0u || memcmp(out, body.p, len) == 0));
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	kpnp_span body;
	unsigned kind;

	if (size == 0u || size - 1u > MAX_BODY) {
		return 0;
	}
	kind = data[0] % KINDS;
	body = kpnp_span_of(data + 1, size - 1u);
	check_walk(body);
	switch (kind) {
	case 0u:
		fuzz_hello(body, KPNP_FROM_CLIENT);
		break;
	case 1u:
		fuzz_hello(body, KPNP_FROM_SERVER);
		break;
	case 2u:
		fuzz_param(body, KPNP_FROM_CLIENT);
		break;
	case 3u:
		fuzz_param(body, KPNP_FROM_SERVER);
		break;
	case 4u:
		fuzz_close(body);
		break;
	case 5u:
		fuzz_stream(body, KPNP_FROM_CLIENT);
		break;
	case 6u:
		fuzz_stream(body, KPNP_FROM_SERVER);
		break;
	case 7u:
		fuzz_command(body);
		break;
	default:
		fuzz_userinfo(body);
		break;
	}
	return 0;
}
