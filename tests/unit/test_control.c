/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.control: the bodies of HELLO, PARAM, CLOSE, STREAM, COMMAND and USERINFO (4.5, 4.6, 5.6, 6.4, 10) through the
   public codec header kpnp/codec/control.h. Bodies are built here byte by byte, with a varint writer of the test's
   own, so that a case does not rest on the code it tests. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_count.h"
#include "codec/kpnp_control.h"
#include "kpnp/codec/control.h"
#include "kpnp_test_body.h"
#include "kpnp_test_rand.h"

#define BODY_CAP KPNP_TEST_BODY_CAP
#define U32_MAX UINT64_C(4294967295)

/* ---- a body under construction (kpnp_test_body.h) ---- */

/* A parameter: id, length, value bytes. */
static void put_param(body *o, uint64_t id, const void *value, size_t n)
{
	put_varint(o, id);
	put_varint(o, n);
	put_bytes(o, value, n);
}

/* A parameter whose value is one varint. */
static void put_param_varint(body *o, uint64_t id, uint64_t v)
{
	body inner;

	memset(&inner, 0, sizeof inner);
	put_varint(&inner, v);
	put_param(o, id, inner.b, inner.n);
}

static void put_offered(body *o)
{
	static const uint8_t one[] = {0x01};

	put_param(o, 1u, one, sizeof one);
}

static kpnp_span lit(const char *s)
{
	return kpnp_span_of(s, strlen(s));
}

static kpnp_span none(void)
{
	return kpnp_span_of(NULL, 0u);
}

/* An "ext" parameter: base, name, bytes. */
static void put_ext(body *o, uint64_t base, kpnp_span name, kpnp_span bytes)
{
	body inner;

	memset(&inner, 0, sizeof inner);
	put_varint(&inner, base);
	put_varint(&inner, name.n);
	put_bytes(&inner, name.p, name.n);
	put_bytes(&inner, bytes.p, bytes.n);
	put_param(o, 10u, inner.b, inner.n);
}

static kpnp_span as_span(const body *o)
{
	return kpnp_span_of(o->b, o->n);
}

static bool same(kpnp_span a, const void *p, size_t n)
{
	return a.n == n && (n == 0u || memcmp(a.p, p, n) == 0);
}

/* ---- calls ---- */

static kpnp_hello fresh_hello(void)
{
	kpnp_hello h;

	memset(&h, 0, sizeof h);
	h.size = (uint32_t)sizeof h;
	h.offered_count = 1u;
	h.offered[0] = kpnp_proto_ver_of(1u);
	return h;
}

static kpnp_result hello_read(kpnp_span b, kpnp_reg_from from, kpnp_hello *h)
{
	memset(h, 0, sizeof *h);
	h->size = (uint32_t)sizeof *h;
	return kpnp_hello_read(b, from, h);
}

static kpnp_result hello_read_body(const body *o, kpnp_reg_from from, kpnp_hello *h)
{
	return hello_read(as_span(o), from, h);
}

static kpnp_result param_read(kpnp_span b, kpnp_reg_from from, kpnp_param *p)
{
	memset(p, 0, sizeof *p);
	p->size = (uint32_t)sizeof *p;
	return kpnp_param_read(b, from, p);
}

static kpnp_result stream_read(kpnp_span b, kpnp_reg_from from, kpnp_stream *m)
{
	memset(m, 0, sizeof *m);
	m->size = (uint32_t)sizeof *m;
	return kpnp_stream_read(b, from, m);
}

static kpnp_result close_read(kpnp_span b, kpnp_close *m)
{
	memset(m, 0, sizeof *m);
	m->size = (uint32_t)sizeof *m;
	return kpnp_close_read(b, m);
}

static kpnp_result command_read(kpnp_span b, kpnp_command *m)
{
	memset(m, 0, sizeof *m);
	m->size = (uint32_t)sizeof *m;
	return kpnp_command_read(b, m);
}

static kpnp_ext_view ext_out(void)
{
	kpnp_ext_view e;

	memset(&e, 0, sizeof e);
	e.size = (uint32_t)sizeof e;
	return e;
}

static kpnp_ext_view ext_in(uint64_t base, const char *name, kpnp_span bytes)
{
	kpnp_ext_view e = ext_out();

	e.name_ok = 1u;
	e.base = base;
	e.name = kpnp_span_of(name, strlen(name));
	e.bytes = bytes;
	return e;
}

/* ---- A.2 ---- */

static const uint8_t a2_client_hello[] = {
	0x01, 0x01, 0x01, 0x02, 0x02, 0xB0, 0x09, 0x03, 0x03, 0xA8, 0xC3, 0x01, 0x0A, 0x16, 0x00, 0x14, 'K', 'P',
	'_', 'D', 'R', 'A', 'F', 'T', '_', 'H', 'A', 'S', 'H', 'F', 'E', 'T', 'C', 'H', '_', '1', 0x0D, 0x07, 'c', 'k',
	' ', '1', '.', '2', '3'};
static const uint8_t a2_server_hello[] = {
	0x01, 0x01, 0x01, 0x0A, 0x2F, 0x00, 0x14, 'K', 'P', '_', 'D', 'R', 'A', 'F', 'T', '_', 'H', 'A', 'S', 'H',
	'F', 'E', 'T', 'C', 'H', '_', '1', 0x01, 0x17, 'h', 't', 't', 'p', 's', ':', '/', '/', 'c', 'd', 'n', '.', 'e',
	'x', 'a', 'm', 'p', 'l', 'e', '/', 'k', 'p', '/'};
static const uint8_t a2_param[] = {0x03, 0x03, 0xD0, 0x86, 0x03, 0x0C, 0x03, 0xD0, 0x86, 0x03};
static const uint8_t a2_close[] = {0x06, 'm', 'a', 'p', ' ', 'c', 'h', 'a', 'n', 'g', 'e'};
static const char a2_ext_name[] = "KP_DRAFT_HASHFETCH_1";
static const char a2_url[] = "https://cdn.example/kp/";
static const uint8_t a2_url_bytes[] = {0x01, 0x17, 'h', 't', 't', 'p', 's', ':', '/', '/', 'c', 'd', 'n', '.', 'e',
                                       'x', 'a', 'm', 'p', 'l', 'e', '/', 'k', 'p', '/'};

/* 4.5, REQ-HELLO-002 to -006, -009, -010, REQ-EXT-007, A.2: the client's HELLO reads, and written again it is the same
   bytes. */
static void a2_hello_client(void)
{
	kpnp_hello h;
	kpnp_ext_view e = ext_out();
	kpnp_ext_view want;
	uint8_t out[64];
	size_t len = 0u;
	uint64_t present = (1u << 1) | (1u << 2) | (1u << 3) | (1u << 10) | (1u << 13);

	TEST_CHECK(hello_read(kpnp_span_of(a2_client_hello, sizeof a2_client_hello), KPNP_FROM_CLIENT, &h) == KPNP_OK);
	TEST_CHECK(h.present == present);
	TEST_CHECK(h.offered_count == 1u && h.offered[0].v == 1u);
	TEST_CHECK(h.mtu == 1200u && h.rate.v == 25000u);
	TEST_CHECK(h.window == 65536u && h.max_message == 65536u && h.ack_delay == 25u && h.max_entities == 2048u);
	TEST_CHECK(same(h.software, "ck 1.23", 7u));
	TEST_CHECK(h.ext_count == 1u);
	TEST_CHECK(kpnp_hello_ext(&h, 0u, &e) == KPNP_OK);
	TEST_CHECK(e.base == 0u && e.name_ok == 1u && same(e.name, a2_ext_name, 20u) && e.bytes.n == 0u);

	h = fresh_hello();
	h.present = (1u << 2) | (1u << 3) | (1u << 13);
	h.mtu = 1200u;
	h.rate.v = 25000u;
	h.software = kpnp_span_of("ck 1.23", 7u);
	want = ext_in(0u, a2_ext_name, kpnp_span_of(NULL, 0u));
	h.ext = &want;
	h.ext_count = 1u;
	TEST_CHECK(kpnp_hello_write(&h, KPNP_FROM_CLIENT, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK);
	TEST_CHECK(len == sizeof a2_client_hello && memcmp(out, a2_client_hello, len) == 0);
}

/* 4.5, A.2: the server's HELLO, its extension with bytes. */
static void a2_hello_server(void)
{
	kpnp_hello h;
	kpnp_ext_view e = ext_out();
	kpnp_ext_view want;
	uint8_t out[64];
	size_t len = 0u;

	TEST_CHECK(hello_read(kpnp_span_of(a2_server_hello, sizeof a2_server_hello), KPNP_FROM_SERVER, &h) == KPNP_OK);
	TEST_CHECK(h.present == ((1u << 1) | (1u << 10)));
	TEST_CHECK(h.offered_count == 1u && h.offered[0].v == 1u && h.mtu == 1200u && h.rate.v == 25000u);
	TEST_CHECK(h.software.n == 0u && h.ext_count == 1u);
	TEST_CHECK(kpnp_hello_ext(&h, 0u, &e) == KPNP_OK);
	TEST_CHECK(e.base == 0u && e.name_ok == 1u && same(e.name, a2_ext_name, 20u));
	TEST_CHECK(same(e.bytes, a2_url_bytes, sizeof a2_url_bytes));
	TEST_CHECK(memcmp(e.bytes.p + 2, a2_url, 23u) == 0);

	h = fresh_hello();
	want = ext_in(0u, a2_ext_name, kpnp_span_of(a2_url_bytes, sizeof a2_url_bytes));
	h.ext = &want;
	h.ext_count = 1u;
	TEST_CHECK(kpnp_hello_write(&h, KPNP_FROM_SERVER, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK);
	TEST_CHECK(len == sizeof a2_server_hello && memcmp(out, a2_server_hello, len) == 0);
}

/* 4.6, REQ-PARAM-002, A.2: a PARAM from either side, and written again. */
static void a2_param_both_ways(void)
{
	kpnp_param p;
	kpnp_param w;
	uint8_t out[16];
	size_t len = 0u;
	kpnp_reg_from sides[2] = {KPNP_FROM_CLIENT, KPNP_FROM_SERVER};
	size_t i;

	for (i = 0u; i < 2u; i++) {
		TEST_CHECK(param_read(kpnp_span_of(a2_param, sizeof a2_param), sides[i], &p) == KPNP_OK);
		TEST_CHECK(p.present == ((1u << 3) | (1u << 12)) && p.rate.v == 50000u && p.snap_usec == 50000u);
		memset(&w, 0, sizeof w);
		w.size = (uint32_t)sizeof w;
		w.present = p.present;
		w.rate.v = 50000u;
		w.snap_usec = 50000u;
		TEST_CHECK(kpnp_param_write(&w, sides[i], kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK);
		TEST_CHECK(len == sizeof a2_param && memcmp(out, a2_param, len) == 0);
	}
}

/* 5.6, REQ-CLOSE-003, A.2: a CLOSE body, both ways. */
static void a2_close_both_ways(void)
{
	kpnp_close m;
	kpnp_close w;
	uint8_t out[32];
	size_t len = 0u;

	TEST_CHECK(close_read(kpnp_span_of(a2_close, sizeof a2_close), &m) == KPNP_OK);
	TEST_CHECK(m.reason.v == 6u && same(m.text, "map change", 10u));
	TEST_CHECK(same(kpnp_close_text_shown(m.text), "map change", 10u));
	memset(&w, 0, sizeof w);
	w.size = (uint32_t)sizeof w;
	w.reason = kpnp_close_reason_of(6u);
	w.text = kpnp_span_of("map change", 10u);
	TEST_CHECK(kpnp_close_write(&w, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK);
	TEST_CHECK(len == sizeof a2_close && memcmp(out, a2_close, len) == 0);
}

/* ---- the parameters of 4.5, one by one ---- */

typedef struct range_row {
	const char *name;
	uint32_t id;
	uint32_t from;     /* who sends it in a HELLO */
	size_t offset;     /* where the struct keeps it */
	uint64_t def;
	uint64_t min;
	bool has_max;
	uint64_t max;
} range_row;

#define BOTH KPNP_FROM_EITHER
#define CLIENT_ONLY KPNP_FROM_CLIENT

static const range_row g_rows[] = {
	{"mtu", 2u, BOTH, offsetof(kpnp_hello, mtu), 1200u, 576u, true, 1392u},
	{"window", 4u, BOTH, offsetof(kpnp_hello, window), 65536u, 4096u, true, U32_MAX},
	{"max_message", 5u, BOTH, offsetof(kpnp_hello, max_message), 65536u, 4096u, true, U32_MAX},
	{"max_entities", 6u, CLIENT_ONLY, offsetof(kpnp_hello, max_entities), 2048u, 1u, true, U32_MAX},
	{"max_classes", 7u, CLIENT_ONLY, offsetof(kpnp_hello, max_classes), 256u, 1u, true, U32_MAX},
	{"max_table_bytes", 8u, CLIENT_ONLY, offsetof(kpnp_hello, max_table_bytes), 4194304u, 1u, true, U32_MAX},
	{"max_table_entries", 9u, CLIENT_ONLY, offsetof(kpnp_hello, max_table_entries), 65536u, 1u, true, U32_MAX},
	{"snap_usec", 12u, CLIENT_ONLY, offsetof(kpnp_hello, snap_usec), 0u, 0u, true, 1000000u},
	{"max_tables", 14u, CLIENT_ONLY, offsetof(kpnp_hello, max_tables), 64u, 1u, true, U32_MAX},
	{"history", 15u, CLIENT_ONLY, offsetof(kpnp_hello, history), 32u, 16u, true, 1024u},
	{"max_parts", 16u, CLIENT_ONLY, offsetof(kpnp_hello, max_parts), 32u, 1u, true, 255u},
	{"max_manifest", 17u, CLIENT_ONLY, offsetof(kpnp_hello, max_manifest), 1048576u, 1u, true, U32_MAX},
	{"ack_delay", 18u, BOTH, offsetof(kpnp_hello, ack_delay), 25u, 0u, true, 100u},
	{"rate", 3u, BOTH, offsetof(kpnp_hello, rate), 25000u, 0u, true, U32_MAX},
};

static uint64_t member_of(const kpnp_hello *h, const range_row *r)
{
	uint64_t v;

	memcpy(&v, (const char *)h + r->offset, sizeof v);
	return v;
}

static void member_set(kpnp_hello *h, const range_row *r, uint64_t v)
{
	memcpy((char *)h + r->offset, &v, sizeof v);
}

static bool in_range(const range_row *r, uint64_t v)
{
	return v >= r->min && (!r->has_max || v <= r->max);
}

/* 4.5, REQ-HELLO-025: the eight limits a client states, which a server reads at the greatest when above it. */
static bool clamps_above(const range_row *r)
{
	return r->id == 6u || r->id == 7u || r->id == 8u || r->id == 9u || (r->id >= 14u && r->id <= 17u);
}

/* One value of one parameter, read from one side. A parameter its sender sends is read, in range or RANGE; one that
   is the other side's is ignored whatever the value (REQ-HELLO-002). */
static void check_value(const range_row *r, kpnp_reg_from side, uint64_t v)
{
	body o;
	kpnp_hello h;
	kpnp_result got;
	bool sent = (r->from & (uint32_t)side) != 0u;

	memset(&o, 0, sizeof o);
	put_offered(&o);
	put_param_varint(&o, r->id, v);
	got = hello_read_body(&o, side, &h);
	if (!sent) {
		TEST_CHECK_(got == KPNP_OK && member_of(&h, r) == r->def && ((h.present >> r->id) & 1u) == 0u,
		            "%s = %llu from side %d is ignored", r->name, (unsigned long long)v, (int)side);
	} else if (in_range(r, v)) {
		TEST_CHECK_(got == KPNP_OK && member_of(&h, r) == v && ((h.present >> r->id) & 1u) == 1u,
		            "%s = %llu from side %d is read", r->name, (unsigned long long)v, (int)side);
	} else if (clamps_above(r) && side == KPNP_FROM_CLIENT && v > r->max) {
		TEST_CHECK_(got == KPNP_OK && member_of(&h, r) == r->max && ((h.present >> r->id) & 1u) == 1u, "%s = %llu from side %d is read as %llu", r->name,
		            (unsigned long long)v, (int)side, (unsigned long long)r->max);
	} else {
		TEST_CHECK_(got == KPNP_E_RANGE, "%s = %llu from side %d is a range error, got %d", r->name,
		            (unsigned long long)v, (int)side, (int)got);
	}
}

/* 4.5, REQ-HELLO-005: every parameter of the table at min - 1, min, max and max + 1, from each side. */
static void hello_param_ranges(void)
{
	size_t i;
	size_t s;
	const kpnp_reg_from sides[2] = {KPNP_FROM_CLIENT, KPNP_FROM_SERVER};

	for (i = 0u; i < COUNT_OF(g_rows); i++) {
		const range_row *r = &g_rows[i];

		for (s = 0u; s < 2u; s++) {
			if (r->min > 0u) {
				check_value(r, sides[s], r->min - 1u);
			}
			check_value(r, sides[s], r->min);
			if (r->has_max) {
				check_value(r, sides[s], r->max);
				check_value(r, sides[s], r->max + 1u);
			}
			if (r->has_max) {
				check_value(r, sides[s], UINT64_MAX);
			}
		}
	}
}

/* 4.5, REQ-HELLO-022 (B.42): "rate", "window" and "max_message" are at most 4294967295 from either side: 2^32 - 1
   is read, 2^32 and the largest varint are range errors. */
static void hello_limit_bounds(void)
{
	static const uint32_t ids[3] = {3u, 4u, 5u};
	static const uint64_t values[3] = {U32_MAX, U32_MAX + 1u, UINT64_MAX};
	const kpnp_reg_from sides[2] = {KPNP_FROM_CLIENT, KPNP_FROM_SERVER};
	size_t i;
	size_t k;
	size_t s;

	for (i = 0u; i < COUNT_OF(g_rows); i++) {
		for (k = 0u; k < COUNT_OF(ids); k++) {
			if (g_rows[i].id != ids[k]) {
				continue;
			}
			TEST_CHECK_(g_rows[i].has_max && g_rows[i].max == U32_MAX, "%s has the bound", g_rows[i].name);
			for (s = 0u; s < 2u; s++) {
				size_t v;

				for (v = 0u; v < COUNT_OF(values); v++) {
					check_value(&g_rows[i], sides[s], values[v]);
				}
			}
		}
	}
}

/* 4.5, REQ-HELLO-015, REQ-PARAM-010: "rate" up to its bound is read as the wire carries it, in a HELLO and in a
   PARAM; a floor is for the session. Above the bound it is a range error in both. */
static void hello_rate_raw(void)
{
	static const uint64_t values[] = {0u, 1u, 2499u, 2500u, 25000u, U32_MAX};
	static const uint64_t above[] = {U32_MAX + 1u, UINT64_MAX};
	size_t i;

	for (i = 0u; i < COUNT_OF(values); i++) {
		body o;
		kpnp_hello h;
		kpnp_param p;

		memset(&o, 0, sizeof o);
		put_offered(&o);
		put_param_varint(&o, 3u, values[i]);
		TEST_CHECK(hello_read_body(&o, KPNP_FROM_CLIENT, &h) == KPNP_OK && h.rate.v == values[i]);
		memset(&o, 0, sizeof o);
		put_param_varint(&o, 3u, values[i]);
		TEST_CHECK(param_read(as_span(&o), KPNP_FROM_SERVER, &p) == KPNP_OK && p.rate.v == values[i]);
	}
	for (i = 0u; i < COUNT_OF(above); i++) {
		body o;
		kpnp_hello h;
		kpnp_param p;

		memset(&o, 0, sizeof o);
		put_offered(&o);
		put_param_varint(&o, 3u, above[i]);
		TEST_CHECK(hello_read_body(&o, KPNP_FROM_CLIENT, &h) == KPNP_E_RANGE);
		memset(&o, 0, sizeof o);
		put_param_varint(&o, 3u, above[i]);
		TEST_CHECK(param_read(as_span(&o), KPNP_FROM_SERVER, &p) == KPNP_E_RANGE);
		memset(&o, 0, sizeof o);
		put_param_varint(&o, 3u, above[i]);
		TEST_CHECK(param_read(as_span(&o), KPNP_FROM_CLIENT, &p) == KPNP_E_RANGE);
	}
}

/* 4.5, REQ-HELLO-002, REQ-HELLO-020: the parameters the receiver ignores are not
   looked at: a client-only one from a server with a value that is not a varint, an unknown id, a retired id, a
   reserved id. */
static void ignored_param_unchecked(void)
{
	static const uint8_t junk[] = {0xFF, 0xFF, 0xFF};
	static const uint64_t ids[] = {0u, 11u, 19u, 20u, 27u, 58u, 1000u};
	size_t i;
	body o;
	kpnp_hello h;

	for (i = 0u; i < COUNT_OF(ids); i++) {
		memset(&o, 0, sizeof o);
		put_offered(&o);
		put_param(&o, ids[i], junk, sizeof junk);
		TEST_CHECK_(hello_read_body(&o, KPNP_FROM_CLIENT, &h) == KPNP_OK && h.present == (1u << 1), "id %u",
		            (unsigned)ids[i]);
	}
	memset(&o, 0, sizeof o);
	put_offered(&o);
	put_param(&o, 6u, junk, sizeof junk);
	put_param(&o, 12u, junk, 0u);
	put_param(&o, 18u, junk, 0u);
	TEST_CHECK(hello_read_body(&o, KPNP_FROM_SERVER, &h) == KPNP_E_MALFORMED);
	memset(&o, 0, sizeof o);
	put_offered(&o);
	put_param(&o, 6u, junk, sizeof junk);
	put_param(&o, 12u, junk, 0u);
	TEST_CHECK(hello_read_body(&o, KPNP_FROM_SERVER, &h) == KPNP_OK && h.present == (1u << 1) && h.max_entities == 2048u);
	/* an ignored parameter may be any length, down to the end of the body */
	memset(&o, 0, sizeof o);
	put_offered(&o);
	put_param(&o, 20u, NULL, 0u);
	TEST_CHECK(hello_read_body(&o, KPNP_FROM_CLIENT, &h) == KPNP_OK);
}

/* 4.5, REQ-HELLO-004: a "varint" value is exactly one varint. */
static void hello_varint_values(void)
{
	static const uint8_t extra[] = {0xB0, 0x09, 0x00};
	static const uint8_t overlong[] = {0x80, 0x00};
	static const uint8_t cut[] = {0xB0};
	static const uint8_t two[] = {0x05, 0x05};
	static const uint8_t eleven[] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01};
	const struct {
		const uint8_t *p;
		size_t n;
	} cases[] = {{extra, sizeof extra}, {overlong, sizeof overlong}, {cut, sizeof cut}, {two, sizeof two},
	             {eleven, sizeof eleven}, {NULL, 0u}};
	size_t i;

	for (i = 0u; i < COUNT_OF(cases); i++) {
		body o;
		kpnp_hello h;

		memset(&o, 0, sizeof o);
		put_offered(&o);
		put_param(&o, 2u, cases[i].p, cases[i].n);
		TEST_CHECK_(hello_read_body(&o, KPNP_FROM_CLIENT, &h) == KPNP_E_MALFORMED, "case %u", (unsigned)i);
	}
}

/* 4.5, REQ-HELLO-006, REQ-HELLO-007, REQ-HELLO-023: the versions offered. */
static void hello_offered(void)
{
	body o;
	kpnp_hello h;
	static const uint8_t two_byte[] = {0xE7, 0x07, 0x01, 0x02};
	static const uint8_t zero[] = {0x00};
	static const uint8_t too_big[] = {0xE8, 0x07};
	static const uint8_t huge[] = {0x81, 0x80, 0x80, 0x80, 0x10};
	static const uint8_t nine[] = {1, 2, 3, 4, 5, 6, 7, 8, 9};
	static const uint8_t eight[] = {1, 2, 3, 4, 5, 6, 7, 8};
	static const uint8_t broken[] = {0x01, 0x80, 0x00};
	static const uint8_t cut[] = {0x01, 0x80};
	size_t i;

	memset(&o, 0, sizeof o);
	TEST_CHECK(hello_read_body(&o, KPNP_FROM_CLIENT, &h) == KPNP_E_RANGE);
	TEST_CHECK(hello_read_body(&o, KPNP_FROM_SERVER, &h) == KPNP_E_RANGE);
	put_param(&o, 13u, "x", 1u);
	TEST_CHECK(hello_read_body(&o, KPNP_FROM_CLIENT, &h) == KPNP_E_RANGE);

	memset(&o, 0, sizeof o);
	put_param(&o, 1u, NULL, 0u);
	TEST_CHECK(hello_read_body(&o, KPNP_FROM_CLIENT, &h) == KPNP_E_RANGE);

	memset(&o, 0, sizeof o);
	put_param(&o, 1u, two_byte, sizeof two_byte);
	TEST_CHECK(hello_read_body(&o, KPNP_FROM_CLIENT, &h) == KPNP_OK && h.offered_count == 3u);
	TEST_CHECK(h.offered[0].v == 999u && h.offered[1].v == 1u && h.offered[2].v == 2u);

	memset(&o, 0, sizeof o);
	put_param(&o, 1u, eight, sizeof eight);
	TEST_CHECK(hello_read_body(&o, KPNP_FROM_CLIENT, &h) == KPNP_OK && h.offered_count == 8u);
	for (i = 0u; i < 8u; i++) {
		TEST_CHECK(h.offered[i].v == eight[i]);
	}
	memset(&o, 0, sizeof o);
	put_param(&o, 1u, nine, sizeof nine);
	TEST_CHECK(hello_read_body(&o, KPNP_FROM_CLIENT, &h) == KPNP_E_RANGE);
	memset(&o, 0, sizeof o);
	put_param(&o, 1u, zero, sizeof zero);
	TEST_CHECK(hello_read_body(&o, KPNP_FROM_CLIENT, &h) == KPNP_E_RANGE);
	memset(&o, 0, sizeof o);
	put_param(&o, 1u, too_big, sizeof too_big);
	TEST_CHECK(hello_read_body(&o, KPNP_FROM_CLIENT, &h) == KPNP_E_RANGE);
	memset(&o, 0, sizeof o);
	put_param(&o, 1u, huge, sizeof huge);
	TEST_CHECK(hello_read_body(&o, KPNP_FROM_CLIENT, &h) == KPNP_E_RANGE);
	memset(&o, 0, sizeof o);
	put_param(&o, 1u, broken, sizeof broken);
	TEST_CHECK(hello_read_body(&o, KPNP_FROM_CLIENT, &h) == KPNP_E_MALFORMED);
	memset(&o, 0, sizeof o);
	put_param(&o, 1u, cut, sizeof cut);
	TEST_CHECK(hello_read_body(&o, KPNP_FROM_CLIENT, &h) == KPNP_E_MALFORMED);
}

/* 4.5, REQ-HELLO-006, REQ-HELLO-007, REQ-HELLO-023: a server's "offered" is the one version in use, so a list of more
   than one (a repeat included) is an error, which a client's list of up to eight is not; from either side a version
   is from 1 to 999, which the HELLO alone shows. */
static void hello_offered_server(void)
{
	static const uint8_t two[] = {0x01, 0x02};
	static const uint8_t same_two[] = {1, 1};
	static const uint8_t one_version[] = {1};
	static const uint8_t zero[] = {0x00};
	static const uint8_t too_big[] = {0xE8, 0x07};
	static const uint8_t eight[] = {1, 2, 3, 4, 5, 6, 7, 8};
	static const uint8_t *const bad[] = {two, same_two, zero, too_big, eight};
	static const size_t bad_len[] = {sizeof two, sizeof same_two, sizeof zero, sizeof too_big, sizeof eight};
	body o;
	kpnp_hello h;
	size_t i;

	for (i = 0u; i < COUNT_OF(bad); i++) {
		memset(&o, 0, sizeof o);
		put_param(&o, 1u, bad[i], bad_len[i]);
		TEST_CHECK_(hello_read_body(&o, KPNP_FROM_SERVER, &h) == KPNP_E_RANGE, "server offered %u", (unsigned)i);
	}
	memset(&o, 0, sizeof o);
	put_param(&o, 1u, same_two, sizeof same_two);
	TEST_CHECK(hello_read_body(&o, KPNP_FROM_CLIENT, &h) == KPNP_OK && h.offered_count == 2u);
	memset(&o, 0, sizeof o);
	put_param(&o, 1u, one_version, sizeof one_version);
	TEST_CHECK(hello_read_body(&o, KPNP_FROM_SERVER, &h) == KPNP_OK && h.offered_count == 1u && h.offered[0].v == 1u);
}

/* 4.5, 6.1, REQ-HELLO-009, REQ-INT-003: "software" is text: up to 64 bytes, and a zero byte is malformed. */
static void software_text(void)
{
	uint8_t text[65];
	size_t n;
	body o;
	kpnp_hello h;

	memset(text, 'x', sizeof text);
	for (n = 0u; n <= 65u; n += (n == 0u ? 64u : 1u)) {
		memset(&o, 0, sizeof o);
		put_offered(&o);
		put_param(&o, 13u, text, n);
		if (n <= 64u) {
			TEST_CHECK_(hello_read_body(&o, KPNP_FROM_CLIENT, &h) == KPNP_OK && same(h.software, text, n) &&
			                ((h.present >> 13) & 1u) == 1u, "software of %u bytes", (unsigned)n);
		} else {
			TEST_CHECK(hello_read_body(&o, KPNP_FROM_CLIENT, &h) == KPNP_E_RANGE);
		}
	}
	text[3] = 0u;
	memset(&o, 0, sizeof o);
	put_offered(&o);
	put_param(&o, 13u, text, 64u);
	TEST_CHECK(hello_read_body(&o, KPNP_FROM_SERVER, &h) == KPNP_E_MALFORMED);
	TEST_CHECK(hello_read_body(&o, KPNP_FROM_CLIENT, &h) == KPNP_E_MALFORMED);
	memset(&o, 0, sizeof o);
	put_offered(&o);
	put_param(&o, 13u, NULL, 0u);
	TEST_CHECK(hello_read_body(&o, KPNP_FROM_SERVER, &h) == KPNP_OK && h.software.n == 0u && ((h.present >> 13) & 1u) == 1u);
}

/* 4.5, REQ-HELLO-018: a body of 4096 bytes reads, 4097 is a limit error whatever it holds. */
static void hello_body_bound(void)
{
	static uint8_t filler[4100];
	body o;
	kpnp_hello h;

	memset(filler, 0xAB, sizeof filler);
	memset(&o, 0, sizeof o);
	put_offered(&o);
	put_param(&o, 20u, filler, 4090u);
	TEST_CHECK(o.n == 4096u && hello_read_body(&o, KPNP_FROM_CLIENT, &h) == KPNP_OK);
	memset(&o, 0, sizeof o);
	put_offered(&o);
	put_param(&o, 20u, filler, 4091u);
	TEST_CHECK(o.n == 4097u && hello_read_body(&o, KPNP_FROM_CLIENT, &h) == KPNP_E_LIMIT);
	/* garbage past the limit is a limit error before it is anything else */
	memset(filler, 0xFF, sizeof filler);
	TEST_CHECK(hello_read(kpnp_span_of(filler, 4097u), KPNP_FROM_SERVER, &h) == KPNP_E_LIMIT);
}

static kpnp_result hello_fault_of(const body *o, kpnp_reg_from from, uint64_t *fault)
{
	kpnp_hello h;

	memset(&h, 0, sizeof h);
	h.size = (uint32_t)sizeof h;
	*fault = 99u;
	return kpnp_hello_read_fault(as_span(o), from, &h, fault);
}

/* 4.5: the reader names the parameter a refusal is for: one whose value is out of range, one given twice, a bad
   "ext", and "offered" when it is absent or lists too many versions for the side; 0 when the body is read, when it
   does not split into parameters, and when it is refused before it is read. */
static void hello_read_fault_names_the_parameter(void)
{
	static uint8_t filler[4100];
	static const uint8_t bad_id[] = {0x80, 0x00, 0x00};
	static const uint8_t two[] = {1, 2};
	uint64_t fault = 99u;
	body o;

	memset(&o, 0, sizeof o);
	put_bytes(&o, a2_client_hello, sizeof a2_client_hello);
	TEST_CHECK(hello_fault_of(&o, KPNP_FROM_CLIENT, &fault) == KPNP_OK && fault == 0u);

	TEST_CASE("a value out of range");
	memset(&o, 0, sizeof o);
	put_offered(&o);
	put_param_varint(&o, KPNP_PID_MTU, 1u);
	TEST_CHECK(hello_fault_of(&o, KPNP_FROM_CLIENT, &fault) == KPNP_E_RANGE && fault == KPNP_PID_MTU);

	TEST_CASE("a parameter twice");
	memset(&o, 0, sizeof o);
	put_offered(&o);
	put_param_varint(&o, KPNP_PID_RATE, 30000u);
	put_param_varint(&o, KPNP_PID_RATE, 30000u);
	TEST_CHECK(hello_fault_of(&o, KPNP_FROM_CLIENT, &fault) == KPNP_E_RANGE && fault == KPNP_PID_RATE);

	TEST_CASE("a server's ext off the syntax");
	memset(&o, 0, sizeof o);
	put_offered(&o);
	put_ext(&o, 0u, lit("kp_bad"), none());
	TEST_CHECK(hello_fault_of(&o, KPNP_FROM_SERVER, &fault) == KPNP_E_RANGE && fault == KPNP_PID_EXT);

	TEST_CASE("offered absent, and two versions from a server");
	memset(&o, 0, sizeof o);
	put_param_varint(&o, KPNP_PID_MTU, 1200u);
	TEST_CHECK(hello_fault_of(&o, KPNP_FROM_CLIENT, &fault) == KPNP_E_RANGE && fault == KPNP_PID_OFFERED);
	memset(&o, 0, sizeof o);
	put_param(&o, KPNP_PID_OFFERED, two, sizeof two);
	TEST_CHECK(hello_fault_of(&o, KPNP_FROM_SERVER, &fault) == KPNP_E_RANGE && fault == KPNP_PID_OFFERED);

	TEST_CASE("no parameter at fault");
	memset(&o, 0, sizeof o);
	put_offered(&o);
	put_bytes(&o, bad_id, sizeof bad_id);
	TEST_CHECK(hello_fault_of(&o, KPNP_FROM_CLIENT, &fault) == KPNP_E_MALFORMED && fault == 0u);
	memset(filler, 0xFF, sizeof filler);
	memset(&o, 0, sizeof o);
	put_bytes(&o, filler, 4097u);
	TEST_CHECK(hello_fault_of(&o, KPNP_FROM_CLIENT, &fault) == KPNP_E_LIMIT && fault == 0u);
	fault = 99u;
	TEST_CHECK(kpnp_hello_read_fault(as_span(&o), KPNP_FROM_CLIENT, NULL, &fault) == KPNP_E_INVALID && fault == 0u);
}

/* 4.5, REQ-FRAME-010: a body cut anywhere is short or complete, a length that is not in its shortest form is
   malformed. */
static void hello_cut_and_malformed(void)
{
	kpnp_hello h;
	size_t n;
	body o;
	static const uint8_t bad_id[] = {0x80, 0x00, 0x00};
	static const uint8_t bad_len[] = {0x14, 0x80, 0x00};

	for (n = 0u; n < sizeof a2_client_hello; n++) {
		kpnp_result r = hello_read(kpnp_span_of(a2_client_hello, n), KPNP_FROM_CLIENT, &h);

		TEST_CHECK_(r == KPNP_E_SHORT || r == KPNP_E_RANGE || r == KPNP_OK, "cut at %u gives %d", (unsigned)n, (int)r);
		if (n == 3u || n == 7u || n == 12u || n == 36u || n == 0u) {
			TEST_CHECK_(r == (n == 0u ? KPNP_E_RANGE : KPNP_OK), "cut at a parameter boundary %u gives %d", (unsigned)n, (int)r);
		} else {
			TEST_CHECK_(r == KPNP_E_SHORT, "cut at %u gives %d", (unsigned)n, (int)r);
		}
	}
	memset(&o, 0, sizeof o);
	put_offered(&o);
	put_bytes(&o, bad_id, sizeof bad_id);
	TEST_CHECK(hello_read_body(&o, KPNP_FROM_CLIENT, &h) == KPNP_E_MALFORMED);
	memset(&o, 0, sizeof o);
	put_offered(&o);
	put_bytes(&o, bad_len, sizeof bad_len);
	TEST_CHECK(hello_read_body(&o, KPNP_FROM_CLIENT, &h) == KPNP_E_MALFORMED);
}

/* 4.5, REQ-HELLO-003, REQ-HELLO-020: a second parameter with an id is refused whether the receiver
   reads it or not, and its value is not checked: a known one, an unknown one, a reserved one, a retired one, one of the other side. Only 10 may
   repeat. */
static void duplicate_scope(void)
{
	static const uint64_t ids[] = {1u, 2u, 3u, 13u, 6u, 18u, 11u, 19u, 20u, 27u, 58u, 1000u, 0u};
	size_t i;
	body o;
	kpnp_hello h;
	const uint8_t one[] = {0x01};

	for (i = 0u; i < COUNT_OF(ids); i++) {
		memset(&o, 0, sizeof o);
		put_offered(&o);
		put_param(&o, ids[i], one, sizeof one);
		put_param(&o, ids[i], one, sizeof one);
		TEST_CHECK_(hello_read_body(&o, KPNP_FROM_SERVER, &h) == KPNP_E_RANGE, "client side id %u twice", (unsigned)ids[i]);
		TEST_CHECK_(hello_read_body(&o, KPNP_FROM_CLIENT, &h) == KPNP_E_RANGE, "id %u twice", (unsigned)ids[i]);
	}
	/* not next to each other */
	memset(&o, 0, sizeof o);
	put_offered(&o);
	put_param(&o, 20u, one, sizeof one);
	put_param(&o, 21u, one, sizeof one);
	put_param(&o, 20u, one, sizeof one);
	TEST_CHECK(hello_read_body(&o, KPNP_FROM_CLIENT, &h) == KPNP_E_RANGE);
	/* the order of the faults: the first one found */
	memset(&o, 0, sizeof o);
	put_offered(&o);
	put_param(&o, 20u, one, sizeof one);
	put_param(&o, 20u, one, sizeof one);
	put_param(&o, 2u, NULL, 0u);
	TEST_CHECK(hello_read_body(&o, KPNP_FROM_CLIENT, &h) == KPNP_E_RANGE);
	/* 10 repeats, with different names */
	memset(&o, 0, sizeof o);
	put_offered(&o);
	put_ext(&o, 0u, lit("KP_A_V1"), none());
	put_ext(&o, 0u, lit("KP_B_V1"), none());
	put_ext(&o, 0u, lit("KP_C_V1"), none());
	TEST_CHECK(hello_read_body(&o, KPNP_FROM_SERVER, &h) == KPNP_OK && h.ext_count == 3u);
}

/* An extension to put in a HELLO under test: base, name, the bytes after the name. */
typedef struct ext_spec {
	uint64_t base;
	kpnp_span name;
	kpnp_span data;
} ext_spec;

static ext_spec spec(uint64_t base, kpnp_span name, kpnp_span data)
{
	ext_spec e;

	e.base = base;
	e.name = name;
	e.data = data;
	return e;
}

/* A HELLO of "offered" and the extensions a and b (b is left out when it has no name), read from `from`. */
static kpnp_result read_pair(kpnp_reg_from from, kpnp_hello *h, ext_spec a, ext_spec b)
{
	static body o; /* the HELLO read points into the body, which hello_ext reads again: it outlives the call */

	memset(&o, 0, sizeof o);
	put_offered(&o);
	put_ext(&o, a.base, a.name, a.data);
	if (b.name.p != NULL) {
		put_ext(&o, b.base, b.name, b.data);
	}
	return hello_read_body(&o, from, h);
}

static kpnp_result read_one(kpnp_reg_from from, kpnp_hello *h, ext_spec a)
{
	return read_pair(from, h, a, spec(0u, none(), none()));
}

/* 4.7, REQ-EXT-009: a server's base is 0, or a multiple of 32 from 64; from a client the base is ignored. */
static void ext_bases(void)
{
	static const uint64_t ok_bases[] = {0u, 64u, 96u, 128u, 4096u};
	static const uint64_t bad_bases[] = {32u, 1u, 63u, 65u, 95u, 33u, 100u};
	size_t i;
	body o;
	kpnp_hello h;
	kpnp_ext_view e = ext_out();

	for (i = 0u; i < COUNT_OF(ok_bases); i++) {
		TEST_CHECK_(read_one(KPNP_FROM_SERVER, &h, spec(ok_bases[i], lit("KP_A_V1"), lit("ab"))) == KPNP_OK, "server base %u",
		            (unsigned)ok_bases[i]);
		TEST_CHECK(kpnp_hello_ext(&h, 0u, &e) == KPNP_OK && e.base == ok_bases[i] && same(e.bytes, "ab", 2u));
	}
	for (i = 0u; i < COUNT_OF(bad_bases); i++) {
		TEST_CHECK_(read_one(KPNP_FROM_SERVER, &h, spec(bad_bases[i], lit("KP_A_V1"), none())) == KPNP_E_RANGE,
		            "server base %u", (unsigned)bad_bases[i]);
	}
	/* a base other than 0 given twice; 0 any number of times */
	TEST_CHECK(read_pair(KPNP_FROM_SERVER, &h, spec(64u, lit("KP_A_V1"), none()), spec(64u, lit("KP_B_V1"), none())) == KPNP_E_RANGE);
	memset(&o, 0, sizeof o);
	put_offered(&o);
	put_ext(&o, 64u, lit("KP_A_V1"), none());
	put_ext(&o, 96u, lit("KP_B_V1"), none());
	put_ext(&o, 0u, lit("KP_C_V1"), none());
	put_ext(&o, 0u, lit("KP_D_V1"), none());
	TEST_CHECK(hello_read_body(&o, KPNP_FROM_SERVER, &h) == KPNP_OK);
	TEST_CHECK(h.ext_count == 4u && kpnp_hello_ext(&h, 3u, &e) == KPNP_OK && same(e.name, "KP_D_V1", 7u) && e.base == 0u);
	TEST_CHECK(kpnp_hello_ext(&h, 4u, &e) == KPNP_E_INVALID);
}

/* 4.5, 4.7, REQ-HELLO-008, REQ-EXT-010: from a client the base is ignored, so any base is read, the same one twice
   included. */
static void base_without_block(void)
{
	static const uint64_t bases[] = {1u, 32u, 33u, 63u, 64u, 100u};
	kpnp_hello h;
	size_t i;

	for (i = 0u; i < COUNT_OF(bases); i++) {
		TEST_CHECK_(read_one(KPNP_FROM_CLIENT, &h, spec(bases[i], lit("KP_A_V1"), none())) == KPNP_OK, "client base %u",
		            (unsigned)bases[i]);
	}
	TEST_CHECK(read_pair(KPNP_FROM_CLIENT, &h, spec(64u, lit("KP_A_V1"), none()), spec(64u, lit("KP_B_V1"), none())) == KPNP_OK);
}

/* 4.7, REQ-EXT-007: a name twice, from either side, whatever the bases and the bytes. */
static void ext_name_twice(void)
{
	kpnp_hello h;

	TEST_CHECK(read_pair(KPNP_FROM_SERVER, &h, spec(0u, lit("KP_A_V1"), none()), spec(0u, lit("KP_A_V1"), lit("x"))) == KPNP_E_RANGE);
	TEST_CHECK(read_pair(KPNP_FROM_CLIENT, &h, spec(0u, lit("KP_A_V1"), none()), spec(0u, lit("KP_A_V1"), lit("x"))) == KPNP_E_RANGE);
	TEST_CHECK(read_pair(KPNP_FROM_SERVER, &h, spec(64u, lit("KP_A_V1"), none()), spec(96u, lit("KP_A_V1"), none())) == KPNP_E_RANGE);
	TEST_CHECK(read_pair(KPNP_FROM_CLIENT, &h, spec(0u, lit("KP_A_V1"), none()), spec(0u, lit("KP_B_V1"), none())) == KPNP_OK);
}

/* A name of n bytes: "KP_", then A's, and "_V1" at the end when final is true. */
static void make_name(uint8_t *dst, size_t n, bool final)
{
	size_t i;

	for (i = 0u; i < n; i++) {
		dst[i] = 'A';
	}
	dst[0] = 'K';
	dst[1] = 'P';
	dst[2] = '_';
	if (final) {
		dst[n - 3u] = '_';
		dst[n - 2u] = 'V';
		dst[n - 1u] = '1';
	}
}

/* 4.5, REQ-HELLO-008: a name that is not 4.7's, from a client, is kept with name_ok 0; one that is, is name_ok 1. */
static void ext_name_syntax(void)
{
	static const char *const bad[] = {"kp_a_v1", "KP_A", "A_B_V1", "KP__V1", "KP_A_V01", "KP_A_V0", ""};
	uint8_t name[64];
	kpnp_hello h;
	kpnp_ext_view e = ext_out();
	size_t i;

	for (i = 0u; i < COUNT_OF(bad); i++) {
		TEST_CHECK_(read_one(KPNP_FROM_CLIENT, &h, spec(0u, lit(bad[i]), none())) == KPNP_OK && h.ext_count == 1u,
		            "name [%s]", bad[i]);
		TEST_CHECK_(kpnp_hello_ext(&h, 0u, &e) == KPNP_OK && e.name_ok == 0u, "name [%s] is not ok", bad[i]);
	}
	make_name(name, 64u, true);
	TEST_CHECK(read_one(KPNP_FROM_CLIENT, &h, spec(0u, kpnp_span_of(name, 64u), none())) == KPNP_OK);
	TEST_CHECK(kpnp_hello_ext(&h, 0u, &e) == KPNP_OK && e.name_ok == 0u && e.name.n == 64u);
	make_name(name, 63u, false);
	TEST_CHECK(read_one(KPNP_FROM_CLIENT, &h, spec(0u, kpnp_span_of(name, 63u), none())) == KPNP_OK);
	TEST_CHECK(kpnp_hello_ext(&h, 0u, &e) == KPNP_OK && e.name_ok == 0u);
	make_name(name, 63u, true);
	TEST_CHECK(read_one(KPNP_FROM_CLIENT, &h, spec(0u, kpnp_span_of(name, 63u), none())) == KPNP_OK);
	TEST_CHECK(kpnp_hello_ext(&h, 0u, &e) == KPNP_OK && e.name_ok == 1u && e.name.n == 63u);
	/* 4.7, REQ-EXT-011: from a server a name off the syntax, or over 63 bytes, is a protocol error */
	for (i = 0u; i < COUNT_OF(bad); i++) {
		TEST_CHECK_(read_one(KPNP_FROM_SERVER, &h, spec(0u, lit(bad[i]), none())) == KPNP_E_RANGE, "server name [%s]", bad[i]);
	}
	make_name(name, 64u, true);
	TEST_CHECK(read_one(KPNP_FROM_SERVER, &h, spec(0u, kpnp_span_of(name, 64u), none())) == KPNP_E_RANGE);
	make_name(name, 63u, false);
	TEST_CHECK(read_one(KPNP_FROM_SERVER, &h, spec(0u, kpnp_span_of(name, 63u), none())) == KPNP_E_RANGE);
	make_name(name, 63u, true);
	TEST_CHECK(read_one(KPNP_FROM_SERVER, &h, spec(0u, kpnp_span_of(name, 63u), none())) == KPNP_OK);
	TEST_CHECK(kpnp_hello_ext(&h, 0u, &e) == KPNP_OK && e.name_ok == 1u && e.name.n == 63u);
}

/* 4.5, 6.1, REQ-HELLO-021, REQ-INT-003, REQ-INT-006: a zero byte in an extension's name is malformed, from either
   side, before the name's syntax is considered. */
static void ext_name_zero_byte(void)
{
	static const uint8_t zero_name[] = {'K', 'P', '_', 'A', 0x00, '_', 'V', '1'};
	kpnp_hello h;

	TEST_CHECK(read_one(KPNP_FROM_CLIENT, &h, spec(0u, kpnp_span_of(zero_name, sizeof zero_name), none())) == KPNP_E_MALFORMED);
	TEST_CHECK(read_one(KPNP_FROM_SERVER, &h, spec(0u, kpnp_span_of(zero_name, sizeof zero_name), none())) == KPNP_E_MALFORMED);
}

/* 4.5, REQ-FRAME-010: a value too short for its parts is short. */
static void ext_malformed(void)
{
	static const uint8_t no_name[] = {0x00, 0x05, 'a', 'b'};
	kpnp_hello h;
	body o;

	memset(&o, 0, sizeof o);
	put_offered(&o);
	put_param(&o, 10u, NULL, 0u);
	TEST_CHECK(hello_read_body(&o, KPNP_FROM_CLIENT, &h) == KPNP_E_SHORT);
	memset(&o, 0, sizeof o);
	put_offered(&o);
	put_param(&o, 10u, no_name, sizeof no_name);
	TEST_CHECK(hello_read_body(&o, KPNP_FROM_CLIENT, &h) == KPNP_E_SHORT);
}

/* 4.5, REQ-HELLO-014: a reserved identifier, with any value, is ignored. */
static void hello_reserved_ids(void)
{
	size_t i;

	for (i = 0u; i < 40u; i++) {
		body o;
		kpnp_hello h;
		kpnp_param_id id = kpnp_reserved_param_id(i * 7919u);

		memset(&o, 0, sizeof o);
		put_offered(&o);
		put_param(&o, id.v, "garbage", 7u);
		TEST_CHECK_(hello_read_body(&o, KPNP_FROM_CLIENT, &h) == KPNP_OK && h.present == (1u << 1), "reserved %llu",
		            (unsigned long long)id.v);
	}
}

/* ---- the HELLO writer ---- */

static kpnp_result hello_write(const kpnp_hello *h, kpnp_reg_from from, body *o)
{
	size_t len = 0u;
	kpnp_result r = kpnp_hello_write(h, from, kpnp_mspan_of(o->b, sizeof o->b), &len);

	o->n = len;
	return r;
}

/* 4.5, REQ-HELLO-006, REQ-HELLO-014: "offered" always, the table's order, reserved id last, "ext" at 10's place. */
static void hello_write_order(void)
{
	kpnp_hello h = fresh_hello();
	kpnp_ext_view e[2];
	body o;
	body want;
	static const uint8_t tail[] = {0xB6, 0x01, 0x00};

	h.offered_count = 3u;
	h.offered[0] = kpnp_proto_ver_of(999u);
	h.offered[1] = kpnp_proto_ver_of(1u);
	h.offered[2] = kpnp_proto_ver_of(2u);
	h.present = (1u << 18) | (1u << 2) | (1u << 13) | (1u << 12) | (1u << 4);
	h.ack_delay = 100u;
	h.mtu = 1392u;
	h.software = kpnp_span_of("hi", 2u);
	h.snap_usec = 1000000u;
	h.window = 4096u;
	e[0] = ext_in(0u, "KP_A_V1", kpnp_span_of("z", 1u));
	e[1] = ext_in(0u, "KP_B_V1", kpnp_span_of(NULL, 0u));
	h.ext = e;
	h.ext_count = 2u;
	h.reserved_id = kpnp_reserved_param_id(5u).v;
	TEST_CHECK(hello_write(&h, KPNP_FROM_CLIENT, &o) == KPNP_OK);

	memset(&want, 0, sizeof want);
	put_param(&want, 1u, "\xE7\x07\x01\x02", 4u);
	put_param_varint(&want, 2u, 1392u);
	put_param_varint(&want, 4u, 4096u);
	put_ext(&want, 0u, lit("KP_A_V1"), lit("z"));
	put_ext(&want, 0u, lit("KP_B_V1"), none());
	put_param_varint(&want, 12u, 1000000u);
	put_param(&want, 13u, "hi", 2u);
	put_param_varint(&want, 18u, 100u);
	put_bytes(&want, tail, sizeof tail);
	TEST_CHECK(o.n == want.n && memcmp(o.b, want.b, o.n) == 0);
}

/* 4.5, REQ-HELLO-005: the writer refuses a value its sender's reader would refuse, and a parameter that the table
   gives to the other side only. */
static void write_range_refusals(void)
{
	static const kpnp_reg_from sides[2] = {KPNP_FROM_CLIENT, KPNP_FROM_SERVER};
	kpnp_hello h;
	body o;
	size_t i;
	size_t s;

	for (i = 0u; i < COUNT_OF(g_rows); i++) {
		const range_row *r = &g_rows[i];

		for (s = 0u; s < 2u; s++) {
			bool sent = (r->from & (uint32_t)sides[s]) != 0u;
			uint64_t probes[2] = {r->min == 0u ? 0u : r->min - 1u, r->has_max ? r->max + 1u : r->min};

			kpnp_result in = sent ? KPNP_OK : KPNP_E_INVALID;

			h = fresh_hello();
			h.present = UINT64_C(1) << r->id;
			member_set(&h, r, probes[0]);
			TEST_CHECK_(hello_write(&h, sides[s], &o) == ((!sent || r->min != 0u) ? KPNP_E_INVALID : KPNP_OK),
			            "%s below its range from side %d", r->name, (int)sides[s]);
			member_set(&h, r, probes[1]);
			TEST_CHECK_(hello_write(&h, sides[s], &o) == ((!sent || r->has_max) ? KPNP_E_INVALID : KPNP_OK),
			            "%s above its range from side %d", r->name, (int)sides[s]);
			member_set(&h, r, r->min);
			TEST_CHECK_(hello_write(&h, sides[s], &o) == in, "%s at min from side %d", r->name, (int)sides[s]);
			member_set(&h, r, r->has_max ? r->max : UINT64_MAX);
			TEST_CHECK_(hello_write(&h, sides[s], &o) == in, "%s at max from side %d", r->name, (int)sides[s]);
		}
	}
}

/* 4.5, REQ-HELLO-006, REQ-HELLO-007: "offered" is written from offered_count whatever bit 1 says, and its versions are
   1 to 999; a bit of present that names no parameter is refused. */
static void write_offered_refusals(void)
{
	kpnp_hello h = fresh_hello();
	body o;

	h.offered_count = 0u;
	TEST_CHECK(hello_write(&h, KPNP_FROM_CLIENT, &o) == KPNP_E_INVALID);
	h.offered_count = 9u;
	TEST_CHECK(hello_write(&h, KPNP_FROM_CLIENT, &o) == KPNP_E_INVALID);
	h = fresh_hello();
	h.offered[0] = kpnp_proto_ver_of(0u);
	TEST_CHECK(hello_write(&h, KPNP_FROM_SERVER, &o) == KPNP_E_INVALID);
	h.offered[0] = kpnp_proto_ver_of(1000u);
	TEST_CHECK(hello_write(&h, KPNP_FROM_SERVER, &o) == KPNP_E_INVALID);
	h.offered[0] = kpnp_proto_ver_of(999u);
	TEST_CHECK(hello_write(&h, KPNP_FROM_SERVER, &o) == KPNP_OK);
	/* a server's "offered" is the one version in use (4.5) */
	h.offered_count = 2u;
	h.offered[1] = kpnp_proto_ver_of(1u);
	TEST_CHECK(hello_write(&h, KPNP_FROM_SERVER, &o) == KPNP_E_INVALID);
	TEST_CHECK(hello_write(&h, KPNP_FROM_CLIENT, &o) == KPNP_OK);
	h = fresh_hello();
	h.present = UINT64_C(1) << 1;
	TEST_CHECK(hello_write(&h, KPNP_FROM_CLIENT, &o) == KPNP_OK && o.n == 3u);
	h.present = UINT64_C(1) << 11;
	TEST_CHECK(hello_write(&h, KPNP_FROM_CLIENT, &o) == KPNP_E_INVALID);
	h.present = UINT64_C(1) << 19;
	TEST_CHECK(hello_write(&h, KPNP_FROM_CLIENT, &o) == KPNP_E_INVALID);
	h.present = UINT64_C(1) << 63;
	TEST_CHECK(hello_write(&h, KPNP_FROM_CLIENT, &o) == KPNP_E_INVALID);
	h.present = UINT64_C(1) << 10;
	TEST_CHECK(hello_write(&h, KPNP_FROM_CLIENT, &o) == KPNP_E_INVALID);
}

/* 4.5, REQ-HELLO-009, REQ-HELLO-014: "software" up to 64 bytes (not looked at while bit 13 is clear), and a reserved
   identifier that is one. */
static void write_text_refusals(void)
{
	static uint8_t big[65];
	kpnp_hello h = fresh_hello();
	body o;

	memset(big, 'x', sizeof big);
	h.present = UINT64_C(1) << 13;
	h.software = kpnp_span_of(big, 64u);
	TEST_CHECK(hello_write(&h, KPNP_FROM_CLIENT, &o) == KPNP_OK);
	h.software = kpnp_span_of(big, 65u);
	TEST_CHECK(hello_write(&h, KPNP_FROM_CLIENT, &o) == KPNP_E_INVALID);
	big[7] = 0u;
	h.software = kpnp_span_of(big, 10u);
	TEST_CHECK(hello_write(&h, KPNP_FROM_CLIENT, &o) == KPNP_E_INVALID);
	h.present = 0u;
	TEST_CHECK(hello_write(&h, KPNP_FROM_CLIENT, &o) == KPNP_OK);
	h = fresh_hello();
	h.reserved_id = 28u;
	TEST_CHECK(hello_write(&h, KPNP_FROM_CLIENT, &o) == KPNP_E_INVALID);
	h.reserved_id = 27u;
	TEST_CHECK(hello_write(&h, KPNP_FROM_CLIENT, &o) == KPNP_OK && o.n == 3u + 2u);
}

/* 4.5, REQ-EXT-007, REQ-EXT-009: extensions that repeat a name or break the rules of a base are refused. */
static void write_ext_refusals(void)
{
	kpnp_hello h = fresh_hello();
	kpnp_ext_view e[2];
	body o;

	e[0] = ext_in(0u, "KP_A_V1", kpnp_span_of(NULL, 0u));
	e[1] = ext_in(0u, "KP_A_V1", kpnp_span_of(NULL, 0u));
	h.ext = e;
	h.ext_count = 2u;
	TEST_CHECK(hello_write(&h, KPNP_FROM_CLIENT, &o) == KPNP_E_INVALID);
	e[1] = ext_in(0u, "KP_B_V1", kpnp_span_of(NULL, 0u));
	TEST_CHECK(hello_write(&h, KPNP_FROM_SERVER, &o) == KPNP_OK);
	e[0].base = 64u;
	e[1].base = 64u;
	TEST_CHECK(hello_write(&h, KPNP_FROM_SERVER, &o) == KPNP_E_INVALID);
	TEST_CHECK(hello_write(&h, KPNP_FROM_CLIENT, &o) == KPNP_OK);
	e[1].base = 96u;
	TEST_CHECK(hello_write(&h, KPNP_FROM_SERVER, &o) == KPNP_OK);
	e[1].base = 95u;
	TEST_CHECK(hello_write(&h, KPNP_FROM_SERVER, &o) == KPNP_E_INVALID);
	e[1] = ext_in(0u, "KP_B_V1", kpnp_span_of(NULL, 0u));
	e[1].name = kpnp_span_of("KP_B\0V1", 7u);
	TEST_CHECK(hello_write(&h, KPNP_FROM_CLIENT, &o) == KPNP_E_INVALID);
	/* 4.7, REQ-EXT-011: a server's name off the syntax is refused, a client's is written */
	e[1] = ext_in(0u, "kp_b_v1", kpnp_span_of(NULL, 0u));
	e[1].name_ok = 0u;
	TEST_CHECK(hello_write(&h, KPNP_FROM_CLIENT, &o) == KPNP_OK);
	TEST_CHECK(hello_write(&h, KPNP_FROM_SERVER, &o) == KPNP_E_INVALID);
}

/* 4.5, REQ-HELLO-027: a client's body stops at 4093 bytes. */
static void write_body_bound(void)
{
	static uint8_t big[4096];
	kpnp_hello h = fresh_hello();
	kpnp_ext_view e;
	body o;

	memset(big, 'x', sizeof big);
	e = ext_in(0u, "KP_A_V1", kpnp_span_of(big, 4096u - 15u));
	h.ext = &e;
	h.ext_count = 1u;
	TEST_CHECK(hello_write(&h, KPNP_FROM_CLIENT, &o) == KPNP_E_INVALID);
	e.bytes.n -= 3u;
	TEST_CHECK(hello_write(&h, KPNP_FROM_CLIENT, &o) == KPNP_OK && o.n == 4093u);
	e.bytes.n++;
	TEST_CHECK(hello_write(&h, KPNP_FROM_CLIENT, &o) == KPNP_E_INVALID);
}

/* 4.5: a buffer that is too small is KPNP_E_BUFFER with *len 0; one of exactly the size is enough. */
static void write_buffers(void)
{
	kpnp_hello h = fresh_hello();
	kpnp_ext_view e = ext_in(0u, a2_ext_name, kpnp_span_of(NULL, 0u));
	kpnp_close c;
	uint8_t out[64];
	size_t len = 99u;
	size_t n;

	h.present = (1u << 2) | (1u << 3) | (1u << 13);
	h.mtu = 1200u;
	h.rate.v = 25000u;
	h.software = kpnp_span_of("ck 1.23", 7u);
	h.ext = &e;
	h.ext_count = 1u;
	for (n = 0u; n < sizeof a2_client_hello; n++) {
		len = 99u;
		TEST_CHECK_(kpnp_hello_write(&h, KPNP_FROM_CLIENT, kpnp_mspan_of(out, n), &len) == KPNP_E_BUFFER && len == 0u,
		            "room %u", (unsigned)n);
	}
	TEST_CHECK(kpnp_hello_write(&h, KPNP_FROM_CLIENT, kpnp_mspan_of(out, n), &len) == KPNP_OK && len == n);
	len = 99u;
	memset(&c, 0, sizeof c);
	c.size = (uint32_t)sizeof c;
	c.reason = kpnp_close_reason_of(6u);
	c.text = kpnp_span_of("map change", 10u);
	TEST_CHECK(kpnp_close_write(&c, kpnp_mspan_of(out, 10u), &len) == KPNP_E_BUFFER && len == 0u);
}

/* ---- round trip over random HELLOs ---- */

static uint64_t draw(kpnp_test_rand *r)
{
	return kpnp_test_rand_next(r);
}

/* A value of the row's range; for a parameter with no upper bound, something below 2^40. */
static uint64_t draw_value(kpnp_test_rand *r, const range_row *row)
{
	uint64_t span;
	uint64_t x = draw(r);

	span = row->has_max ? row->max - row->min + 1u : UINT64_C(1) << 40;
	return row->min + x % span;
}

typedef struct random_hello {
	kpnp_hello h;
	kpnp_ext_view e[3];
	uint8_t software[64];
	uint8_t ext_bytes[3][6];
} random_hello;

static void make_random(kpnp_test_rand *r, kpnp_reg_from side, random_hello *g)
{
	size_t i;
	size_t n;
	static const char *const names[3] = {"KP_E0_V1", "KP_E1_V1", "KP_E2_V1"};

	memset(g, 0, sizeof *g);
	g->h = fresh_hello();
	g->h.offered_count = 1u + (uint32_t)(draw(r) % 8u);
	if (side == KPNP_FROM_SERVER) {
		g->h.offered_count = 1u; /* 4.5: a server's "offered" is the one version in use */
	}
	for (i = 0u; i < g->h.offered_count; i++) {
		g->h.offered[i] = kpnp_proto_ver_of(1u + (uint32_t)(draw(r) % 999u));
	}
	for (i = 0u; i < COUNT_OF(g_rows); i++) {
		if ((g_rows[i].from & (uint32_t)side) != 0u && (draw(r) & 1u) != 0u) {
			g->h.present |= UINT64_C(1) << g_rows[i].id;
			member_set(&g->h, &g_rows[i], draw_value(r, &g_rows[i]));
		}
	}
	if ((draw(r) & 1u) != 0u) {
		n = (size_t)(draw(r) % 65u);
		for (i = 0u; i < n; i++) {
			g->software[i] = (uint8_t)(1u + draw(r) % 255u); /* a text holds no zero byte */
		}
		g->h.present |= UINT64_C(1) << 13;
		g->h.software = kpnp_span_of(g->software, n);
	}
	n = (size_t)(draw(r) % 4u);
	for (i = 0u; i < n; i++) {
		size_t blen = (size_t)(draw(r) % 7u);
		size_t k;
		uint64_t base = (side == KPNP_FROM_SERVER && (draw(r) & 1u) != 0u) ? 64u + 32u * i : 0u;

		for (k = 0u; k < blen; k++) {
			g->ext_bytes[i][k] = (uint8_t)draw(r);
		}
		g->e[i] = ext_in(base, names[i], kpnp_span_of(g->ext_bytes[i], blen));
	}
	g->h.ext = g->e;
	g->h.ext_count = n;
	if ((draw(r) & 1u) != 0u) {
		g->h.reserved_id = kpnp_reserved_param_id(draw(r) % 1000u).v;
	}
}

/* Whether what was read holds what was written: the parameters of the other side stay at their defaults. */
static bool fields_match(const random_hello *g, const kpnp_hello *got)
{
	uint64_t expect = g->h.present | (UINT64_C(1) << 1) | (g->h.ext_count != 0u ? UINT64_C(1) << 10 : 0u);
	bool ok = got->offered_count == g->h.offered_count && got->ext_count == g->h.ext_count &&
	          got->software.n == g->h.software.n && got->present == expect && got->reserved_id == 0u;
	size_t i;

	for (i = 0u; i < g->h.offered_count; i++) {
		ok = ok && got->offered[i].v == g->h.offered[i].v;
	}
	for (i = 0u; i < COUNT_OF(g_rows); i++) {
		bool sent = ((g->h.present >> g_rows[i].id) & 1u) != 0u;

		ok = ok && member_of(got, &g_rows[i]) == (sent ? member_of(&g->h, &g_rows[i]) : g_rows[i].def);
	}
	return ok;
}

/* 4.5: write, read, and write what was read: the same fields and the same bytes. */
static void hello_round_trip(void)
{
	kpnp_test_rand r = kpnp_test_rand_seed(UINT64_C(0x48454C4C4F));
	size_t c;

	for (c = 0u; c < 400u; c++) {
		random_hello g;
		kpnp_reg_from side = (c & 1u) != 0u ? KPNP_FROM_SERVER : KPNP_FROM_CLIENT;
		body first;
		body second;
		kpnp_hello got;
		kpnp_ext_view back[3];
		kpnp_hello again;
		size_t i;

		make_random(&r, side, &g);
		TEST_ASSERT(hello_write(&g.h, side, &first) == KPNP_OK);
		TEST_ASSERT(hello_read(kpnp_span_of(first.b, first.n), side, &got) == KPNP_OK);
		TEST_CHECK_(fields_match(&g, &got), "case %u: the fields read are the fields written", (unsigned)c);
		if (got.software.n != 0u) {
			TEST_CHECK(memcmp(got.software.p, g.software, got.software.n) == 0);
		}
		again = got;
		again.reserved_id = g.h.reserved_id;
		again.ext = back;
		for (i = 0u; i < got.ext_count; i++) {
			back[i] = ext_out();
			TEST_ASSERT(kpnp_hello_ext(&got, i, &back[i]) == KPNP_OK);
			TEST_CHECK(back[i].name_ok == 1u && same(back[i].name, g.e[i].name.p, g.e[i].name.n));
		}
		again.present &= ~((UINT64_C(1) << 1) | (UINT64_C(1) << 10));
		TEST_ASSERT(hello_write(&again, side, &second) == KPNP_OK);
		TEST_CHECK_(first.n == second.n && memcmp(first.b, second.b, first.n) == 0, "case %u: the same bytes", (unsigned)c);
	}
}

/* ---- the walk over parameters ---- */

static void params_walk(void)
{
	kpnp_param_iter it;
	kpnp_param_view p;
	kpnp_span rest;
	size_t n = 0u;
	kpnp_result r;
	static const uint8_t cut_id[] = {0x80};
	static const uint8_t cut_len[] = {0x02, 0x80};
	static const uint8_t cut_value[] = {0x02, 0x03, 0x01, 0x02};
	static const uint8_t bad_len[] = {0x02, 0x80, 0x00};

	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	memset(&p, 0, sizeof p);
	p.size = (uint32_t)sizeof p;
	TEST_CHECK(kpnp_params_begin(&it, kpnp_span_of(a2_param, sizeof a2_param)) == KPNP_OK);
	while ((r = kpnp_params_next(&it, &p)) == KPNP_OK) {
		TEST_CHECK(p.pad == 0u && p.value.n == 3u && p.value.p == a2_param + 2u + n * 5u);
		TEST_CHECK(p.id.v == (n == 0u ? 3u : 12u));
		n++;
	}
	TEST_CHECK(r == KPNP_EMPTY && n == 2u && it.rest.n == 0u);
	TEST_CHECK(kpnp_params_next(&it, &p) == KPNP_EMPTY);

	TEST_CHECK(kpnp_params_begin(&it, kpnp_span_of(cut_id, sizeof cut_id)) == KPNP_OK);
	TEST_CHECK(kpnp_params_next(&it, &p) == KPNP_E_SHORT && it.rest.n == sizeof cut_id);
	TEST_CHECK(kpnp_params_begin(&it, kpnp_span_of(cut_len, sizeof cut_len)) == KPNP_OK);
	TEST_CHECK(kpnp_params_next(&it, &p) == KPNP_E_SHORT);
	TEST_CHECK(kpnp_params_begin(&it, kpnp_span_of(cut_value, sizeof cut_value)) == KPNP_OK);
	TEST_CHECK(kpnp_params_next(&it, &p) == KPNP_E_SHORT);
	TEST_CHECK(kpnp_params_begin(&it, kpnp_span_of(bad_len, sizeof bad_len)) == KPNP_OK);
	TEST_CHECK(kpnp_params_next(&it, &p) == KPNP_E_MALFORMED);
	rest = it.rest;
	TEST_CHECK(rest.n == sizeof bad_len);
	/* a parameter with an empty value is a parameter */
	TEST_CHECK(kpnp_params_begin(&it, kpnp_span_of(a2_param, 2u)) == KPNP_OK);
	TEST_CHECK(kpnp_params_next(&it, &p) == KPNP_E_SHORT);
	{
		static const uint8_t empty[] = {0x07, 0x00};

		TEST_CHECK(kpnp_params_begin(&it, kpnp_span_of(empty, sizeof empty)) == KPNP_OK);
		TEST_CHECK(kpnp_params_next(&it, &p) == KPNP_OK && p.id.v == 7u && p.value.n == 0u);
		TEST_CHECK(kpnp_params_next(&it, &p) == KPNP_EMPTY);
	}
}

/* ---- PARAM ---- */

/* 4.6 (B.44), REQ-PARAM-002: "snap_usec" from a client is 0 to 1000000; from a server it is 0 to 4294967295 as sent (the
   client rounds it to its own ticks; REQ-PARAM-009). */
static void param_snap_usec_by_side(void)
{
	static const uint64_t ok[] = {0u, 1u, 999999u, 1000000u};
	static const uint64_t server_only[] = {1000001u, 2000000u, U32_MAX};
	static const uint64_t over[] = {U32_MAX + 1u, UINT64_MAX};
	size_t i;
	body o;
	kpnp_param p;

	for (i = 0u; i < COUNT_OF(ok); i++) {
		memset(&o, 0, sizeof o);
		put_param_varint(&o, 12u, ok[i]);
		TEST_CHECK(param_read(as_span(&o), KPNP_FROM_CLIENT, &p) == KPNP_OK && p.snap_usec == ok[i] && p.present == (1u << 12));
		TEST_CHECK(param_read(as_span(&o), KPNP_FROM_SERVER, &p) == KPNP_OK && p.snap_usec == ok[i]);
	}
	for (i = 0u; i < COUNT_OF(server_only); i++) {
		memset(&o, 0, sizeof o);
		put_param_varint(&o, 12u, server_only[i]);
		TEST_CHECK_(param_read(as_span(&o), KPNP_FROM_CLIENT, &p) == KPNP_E_RANGE, "client %u", (unsigned)i);
		TEST_CHECK_(param_read(as_span(&o), KPNP_FROM_SERVER, &p) == KPNP_OK && p.snap_usec == server_only[i] &&
		            p.present == (1u << 12), "server %u", (unsigned)i);
	}
	for (i = 0u; i < COUNT_OF(over); i++) {
		memset(&o, 0, sizeof o);
		put_param_varint(&o, 12u, over[i]);
		TEST_CHECK_(param_read(as_span(&o), KPNP_FROM_CLIENT, &p) == KPNP_E_RANGE, "client over %u", (unsigned)i);
		TEST_CHECK_(param_read(as_span(&o), KPNP_FROM_SERVER, &p) == KPNP_E_RANGE, "server over %u", (unsigned)i);
	}
}

/* 4.6, REQ-PARAM-002, REQ-PARAM-003: every id twice is refused, only 3 and 12 are read, "rate" below 2500 as sent. */
static void param_rules(void)
{
	body o;
	kpnp_param p;
	size_t i;
	static const uint64_t dup_ids[] = {3u, 12u, 10u, 1u, 2u, 11u, 20u, 27u, 63u, 64u, 1000u};
	static const uint8_t junk[] = {0xFF, 0xFF};
	static const uint8_t one[] = {0x01};
	static const uint8_t two[] = {0x01, 0x01};

	for (i = 0u; i < COUNT_OF(dup_ids); i++) {
		memset(&o, 0, sizeof o);
		put_param(&o, dup_ids[i], one, sizeof one);
		put_param(&o, dup_ids[i], one, sizeof one);
		TEST_CHECK_(param_read(as_span(&o), KPNP_FROM_CLIENT, &p) == KPNP_E_RANGE, "id %u twice", (unsigned)dup_ids[i]);
	}
	/* other parameters are ignored, with whatever value they have */
	memset(&o, 0, sizeof o);
	put_param(&o, 2u, junk, sizeof junk);
	put_param(&o, 10u, junk, sizeof junk);
	put_param(&o, 13u, NULL, 0u);
	put_param(&o, 27u, junk, sizeof junk);
	put_param(&o, 1u, NULL, 0u);
	TEST_CHECK(param_read(as_span(&o), KPNP_FROM_SERVER, &p) == KPNP_OK && p.present == 0u && p.rate.v == 0u && p.snap_usec == 0u);
	/* the id 10 may not repeat in a PARAM either */
	memset(&o, 0, sizeof o);
	put_ext(&o, 0u, lit("KP_A_V1"), none());
	put_ext(&o, 0u, lit("KP_B_V1"), none());
	TEST_CHECK(param_read(as_span(&o), KPNP_FROM_SERVER, &p) == KPNP_E_RANGE);
	/* a body with nothing in it */
	TEST_CHECK(param_read(kpnp_span_of(NULL, 0u), KPNP_FROM_CLIENT, &p) == KPNP_OK && p.present == 0u);
	/* rate and snap_usec only as one varint */
	memset(&o, 0, sizeof o);
	put_param(&o, 3u, two, sizeof two);
	TEST_CHECK(param_read(as_span(&o), KPNP_FROM_CLIENT, &p) == KPNP_E_MALFORMED);
	memset(&o, 0, sizeof o);
	put_param(&o, 12u, NULL, 0u);
	TEST_CHECK(param_read(as_span(&o), KPNP_FROM_CLIENT, &p) == KPNP_E_MALFORMED);
	/* the body is cut */
	TEST_CHECK(param_read(kpnp_span_of(a2_param, 9u), KPNP_FROM_CLIENT, &p) == KPNP_E_SHORT);
	TEST_CHECK(param_read(kpnp_span_of(a2_param, 5u), KPNP_FROM_CLIENT, &p) == KPNP_OK && p.present == (1u << 3));
	/* a struct that failed is left as it was */
	memset(&p, 0, sizeof p);
	p.size = (uint32_t)sizeof p;
	p.rate.v = 77u;
	TEST_CHECK(kpnp_param_read(kpnp_span_of(a2_param, 9u), KPNP_FROM_CLIENT, &p) == KPNP_E_SHORT && p.rate.v == 77u);
}

/* ids parameters from `first`, each with an empty value; ids 3 and 12 are skipped, since they are read. */
static void put_ignored_ids(body *o, uint64_t first, uint64_t ids)
{
	uint64_t id;

	for (id = first; id < first + ids; id++) {
		if (id != 3u && id != 12u) {
			put_param(o, id, NULL, 0u);
		}
	}
}

/* 4.6 (B.43), REQ-PARAM-008: a body of 4096 bytes is read, one of 4097 is KPNP_E_LIMIT, before anything else of it is
   looked at. */
static void param_body_bound(void)
{
	static uint8_t filler[4100];
	body o;
	kpnp_param p;

	memset(filler, 0xAB, sizeof filler);
	memset(&o, 0, sizeof o);
	put_param(&o, 20u, filler, 4093u);
	TEST_CHECK(o.n == 4096u && param_read(as_span(&o), KPNP_FROM_CLIENT, &p) == KPNP_OK);
	TEST_CHECK(param_read(as_span(&o), KPNP_FROM_SERVER, &p) == KPNP_OK);
	memset(&o, 0, sizeof o);
	put_param(&o, 20u, filler, 4094u);
	TEST_CHECK(o.n == 4097u && param_read(as_span(&o), KPNP_FROM_CLIENT, &p) == KPNP_E_LIMIT);
	TEST_CHECK(param_read(as_span(&o), KPNP_FROM_SERVER, &p) == KPNP_E_LIMIT);
	/* garbage past the limit is a limit error before it is anything else */
	memset(filler, 0xFF, sizeof filler);
	TEST_CHECK(param_read(kpnp_span_of(filler, 4097u), KPNP_FROM_SERVER, &p) == KPNP_E_LIMIT);
}

/* 4.6 (B.43), REQ-PARAM-003: every identifier is tested for a repeat, with no cap on how many distinct ones a body
   holds: a thousand distinct high ids are read, a repeat among them is KPNP_E_RANGE, and "ext" (10) twice is too. */
static void param_many_ids(void)
{
	static const uint8_t one[] = {0x01};
	body o;
	kpnp_param p;

	memset(&o, 0, sizeof o);
	put_ignored_ids(&o, 1000u, 1000u);
	TEST_CHECK(o.n <= 4096u && param_read(as_span(&o), KPNP_FROM_CLIENT, &p) == KPNP_OK && p.present == 0u);
	put_param(&o, 1500u, NULL, 0u);
	TEST_CHECK(o.n <= 4096u && param_read(as_span(&o), KPNP_FROM_CLIENT, &p) == KPNP_E_RANGE);
	o.n -= 3u;
	put_param(&o, 1000u, NULL, 0u);
	TEST_CHECK(param_read(as_span(&o), KPNP_FROM_SERVER, &p) == KPNP_E_RANGE);
	/* ids below 64 and above together */
	memset(&o, 0, sizeof o);
	put_ignored_ids(&o, 0u, 64u);
	put_ignored_ids(&o, 64u, 200u);
	TEST_CHECK(param_read(as_span(&o), KPNP_FROM_CLIENT, &p) == KPNP_OK);
	put_param(&o, 63u, NULL, 0u);
	TEST_CHECK(param_read(as_span(&o), KPNP_FROM_CLIENT, &p) == KPNP_E_RANGE);
	/* "ext" is not exempt from the repeat rule in a PARAM, as it is in a HELLO */
	memset(&o, 0, sizeof o);
	put_param(&o, 10u, one, sizeof one);
	put_param(&o, 10u, one, sizeof one);
	TEST_CHECK(param_read(as_span(&o), KPNP_FROM_SERVER, &p) == KPNP_E_RANGE);
}

/* 4.6: the PARAM writer. */
static void param_write(void)
{
	kpnp_param p;
	uint8_t out[32];
	size_t len = 0u;

	memset(&p, 0, sizeof p);
	p.size = (uint32_t)sizeof p;
	TEST_CHECK(kpnp_param_write(&p, KPNP_FROM_CLIENT, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK && len == 0u);
	p.present = UINT64_C(1) << 12;
	p.snap_usec = 1000000u;
	TEST_CHECK(kpnp_param_write(&p, KPNP_FROM_SERVER, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK && len == 5u);
	TEST_CHECK(memcmp(out, "\x0C\x03\xC0\x84\x3D", 5u) == 0);
	p.snap_usec = 1000001u;
	TEST_CHECK(kpnp_param_write(&p, KPNP_FROM_CLIENT, kpnp_mspan_of(out, sizeof out), &len) == KPNP_E_INVALID && len == 0u);
	/* B.44: a server's interval is at most 4294967295 */
	TEST_CHECK(kpnp_param_write(&p, KPNP_FROM_SERVER, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK && len == 5u);
	TEST_CHECK(memcmp(out, "\x0C\x03\xC1\x84\x3D", 5u) == 0);
	p.snap_usec = U32_MAX;
	TEST_CHECK(kpnp_param_write(&p, KPNP_FROM_SERVER, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK);
	p.snap_usec = U32_MAX + 1u;
	TEST_CHECK(kpnp_param_write(&p, KPNP_FROM_SERVER, kpnp_mspan_of(out, sizeof out), &len) == KPNP_E_INVALID && len == 0u);
	p.snap_usec = 0u;
	p.present = UINT64_C(1) << 10;
	TEST_CHECK(kpnp_param_write(&p, KPNP_FROM_CLIENT, kpnp_mspan_of(out, sizeof out), &len) == KPNP_E_INVALID);
	p.present = UINT64_C(1) << 2;
	TEST_CHECK(kpnp_param_write(&p, KPNP_FROM_CLIENT, kpnp_mspan_of(out, sizeof out), &len) == KPNP_E_INVALID);
	p.present = UINT64_C(1) << 3;
	p.rate.v = U32_MAX; /* B.42: "rate" is at most 4294967295 */
	TEST_CHECK(kpnp_param_write(&p, KPNP_FROM_CLIENT, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK && len == 7u);
	TEST_CHECK(kpnp_param_write(&p, KPNP_FROM_CLIENT, kpnp_mspan_of(out, 6u), &len) == KPNP_E_BUFFER && len == 0u);
	p.rate.v = U32_MAX + 1u;
	TEST_CHECK(kpnp_param_write(&p, KPNP_FROM_CLIENT, kpnp_mspan_of(out, sizeof out), &len) == KPNP_E_INVALID && len == 0u);
}

/* ---- STREAM ---- */

typedef struct stream_row {
	kpnp_reg_from from;
	uint64_t stream;
	uint64_t offset;
	size_t data;
	kpnp_result want;
} stream_row;

/* 6.4, REQ-STREAM-010, REQ-STREAM-011, B.33: stream 0 from either side, stream 1 from the server only, every
   other stream refused. */
static void stream_policy(void)
{
	static const stream_row rows[] = {
		{KPNP_FROM_CLIENT, 0u, 0u, 0u, KPNP_OK},
		{KPNP_FROM_SERVER, 0u, 0u, 0u, KPNP_OK},
		{KPNP_FROM_SERVER, 1u, 0u, 4u, KPNP_OK},
		{KPNP_FROM_CLIENT, 1u, 0u, 4u, KPNP_E_RANGE},
		{KPNP_FROM_CLIENT, 1u, 0u, 0u, KPNP_E_RANGE},
		{KPNP_FROM_SERVER, 2u, 0u, 4u, KPNP_E_RANGE},
		{KPNP_FROM_CLIENT, 2u, 0u, 4u, KPNP_E_RANGE},
		{KPNP_FROM_CLIENT, 127u, 5u, 4u, KPNP_E_RANGE},
		{KPNP_FROM_SERVER, UINT64_C(1) << 32, 0u, 1u, KPNP_E_RANGE},
		{KPNP_FROM_CLIENT, UINT64_C(1) << 32, 0u, 1u, KPNP_E_RANGE},
		{KPNP_FROM_SERVER, UINT64_MAX, 0u, 1u, KPNP_E_RANGE},
		{KPNP_FROM_CLIENT, 0u, 4096u, 1000u, KPNP_OK},
		{KPNP_FROM_SERVER, 0u, UINT64_C(1) << 40, 7u, KPNP_OK},
	};
	size_t i;

	for (i = 0u; i < COUNT_OF(rows); i++) {
		body o;
		kpnp_stream m;
		uint8_t data[1000];
		kpnp_result got;

		memset(data, 0x5A, sizeof data);
		memset(&o, 0, sizeof o);
		put_varint(&o, rows[i].stream);
		put_varint(&o, rows[i].offset);
		put_bytes(&o, data, rows[i].data);
		got = stream_read(as_span(&o), rows[i].from, &m);
		TEST_CHECK_(got == rows[i].want, "row %u: got %d", (unsigned)i, (int)got);
		if (got == KPNP_OK) {
			TEST_CHECK(m.stream.v == rows[i].stream && m.offset.v == rows[i].offset && m.data.n == rows[i].data);
			TEST_CHECK(m.data.n == 0u || m.data.p == o.b + o.n - m.data.n);
		}
	}
}

/* 6.4, REQ-STREAM-013: the end of the data, offset plus length, is at most 2^64 - 1, and an empty STREAM is read at
   any offset. */
static void stream_offset_end(void)
{
	static const stream_row rows[] = {
		{KPNP_FROM_CLIENT, 0u, UINT64_MAX, 1u, KPNP_E_RANGE},
		{KPNP_FROM_SERVER, 0u, UINT64_MAX, 1u, KPNP_E_RANGE},
		{KPNP_FROM_SERVER, 1u, UINT64_MAX, 1u, KPNP_E_RANGE},
		{KPNP_FROM_CLIENT, 0u, UINT64_MAX, 0u, KPNP_OK},
		{KPNP_FROM_CLIENT, 0u, UINT64_MAX - 1u, 1u, KPNP_OK},
		{KPNP_FROM_CLIENT, 0u, UINT64_MAX - 1u, 2u, KPNP_E_RANGE},
	};
	size_t i;

	for (i = 0u; i < COUNT_OF(rows); i++) {
		body o;
		kpnp_stream m;
		uint8_t data[2] = {1u, 2u};

		memset(&o, 0, sizeof o);
		put_varint(&o, rows[i].stream);
		put_varint(&o, rows[i].offset);
		put_bytes(&o, data, rows[i].data);
		TEST_CHECK_(stream_read(as_span(&o), rows[i].from, &m) == rows[i].want, "row %u", (unsigned)i);
	}
}

/* 6.4: a STREAM body cut short, malformed, and written. */
static void stream_cut_and_write(void)
{
	static const uint8_t body_bytes[] = {0x01, 0x80, 0x01, 'a', 'b'};
	kpnp_stream m;
	kpnp_stream w;
	uint8_t out[16];
	size_t len = 0u;
	size_t n;
	static const uint8_t bad[] = {0x00, 0x80, 0x00};

	TEST_CHECK(stream_read(kpnp_span_of(body_bytes, sizeof body_bytes), KPNP_FROM_SERVER, &m) == KPNP_OK);
	TEST_CHECK(m.stream.v == 1u && m.offset.v == 128u && same(m.data, "ab", 2u));
	for (n = 0u; n < 3u; n++) {
		TEST_CHECK_(stream_read(kpnp_span_of(body_bytes, n), KPNP_FROM_SERVER, &m) == KPNP_E_SHORT, "cut at %u", (unsigned)n);
	}
	TEST_CHECK(stream_read(kpnp_span_of(bad, sizeof bad), KPNP_FROM_SERVER, &m) == KPNP_E_MALFORMED);

	memset(&w, 0, sizeof w);
	w.size = (uint32_t)sizeof w;
	w.stream = kpnp_stream_id_of(1u);
	w.offset.v = 128u;
	w.data = kpnp_span_of("ab", 2u);
	TEST_CHECK(kpnp_stream_write(&w, KPNP_FROM_SERVER, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK);
	TEST_CHECK(len == sizeof body_bytes && memcmp(out, body_bytes, len) == 0);
	TEST_CHECK(kpnp_stream_write(&w, KPNP_FROM_CLIENT, kpnp_mspan_of(out, sizeof out), &len) == KPNP_E_INVALID && len == 0u);
	w.stream = kpnp_stream_id_of(2u);
	TEST_CHECK(kpnp_stream_write(&w, KPNP_FROM_SERVER, kpnp_mspan_of(out, sizeof out), &len) == KPNP_E_INVALID && len == 0u);
	w.stream = kpnp_stream_id_of(0u);
	w.offset.v = UINT64_MAX;
	TEST_CHECK(kpnp_stream_write(&w, KPNP_FROM_CLIENT, kpnp_mspan_of(out, sizeof out), &len) == KPNP_E_INVALID);
	w.data = kpnp_span_of(NULL, 0u);
	TEST_CHECK(kpnp_stream_write(&w, KPNP_FROM_CLIENT, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK && len == 11u);
	TEST_CHECK(kpnp_stream_write(&w, KPNP_FROM_CLIENT, kpnp_mspan_of(out, 10u), &len) == KPNP_E_BUFFER && len == 0u);
}

/* ---- CLOSE, COMMAND, USERINFO ---- */

/* 5.6, REQ-CLOSE-003: a CLOSE body. */
static void close_cases(void)
{
	static const uint8_t big_reason[] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01};
	static const uint8_t reason_only[] = {0x01};
	kpnp_close m;
	kpnp_close w;
	body o;
	uint8_t text[300];
	uint8_t out[400];
	size_t len = 0u;
	size_t n;

	TEST_CHECK(close_read(kpnp_span_of(big_reason, sizeof big_reason), &m) == KPNP_OK && m.reason.v == UINT64_MAX);
	TEST_CHECK(close_read(kpnp_span_of(reason_only, sizeof reason_only), &m) == KPNP_OK && m.reason.v == 1u && m.text.n == 0u);
	memset(text, 'x', sizeof text);
	for (n = 0u; n <= sizeof text; n += 100u) {
		memset(&o, 0, sizeof o);
		put_varint(&o, 7u);
		put_bytes(&o, text, n);
		TEST_CHECK_(close_read(as_span(&o), &m) == KPNP_OK && m.text.n == n, "text of %u bytes is read", (unsigned)n);
	}
	memset(&o, 0, sizeof o);
	put_varint(&o, 7u);
	put_bytes(&o, text, 300u);
	TEST_CHECK(close_read(as_span(&o), &m) == KPNP_OK && m.text.n == 300u);
	TEST_CHECK(kpnp_close_text_shown(kpnp_span_of(text, 300u)).n == 255u);
	TEST_CHECK(kpnp_close_text_shown(kpnp_span_of(text, 255u)).n == 255u);
	TEST_CHECK(kpnp_close_text_shown(kpnp_span_of(text, 254u)).n == 254u);

	memset(&w, 0, sizeof w);
	w.size = (uint32_t)sizeof w;
	w.reason = kpnp_close_reason_of(1u);
	w.text = kpnp_span_of(text, 255u);
	TEST_CHECK(kpnp_close_write(&w, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK && len == 256u);
	w.text = kpnp_span_of(text, 256u);
	TEST_CHECK(kpnp_close_write(&w, kpnp_mspan_of(out, sizeof out), &len) == KPNP_E_INVALID && len == 0u);
	w.reason = kpnp_close_reason_of(UINT64_MAX);
	w.text = kpnp_span_of(NULL, 0u);
	TEST_CHECK(kpnp_close_write(&w, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK && len == 10u);
	TEST_CHECK(close_read(kpnp_span_of(out, len), &m) == KPNP_OK && m.reason.v == UINT64_MAX);
}

/* 5.6, REQ-CLOSE-012: a body with no well-formed reason (empty, a cut varint, a varint not in its shortest form, one
   that runs past 64 bits) is read as reason 1 with no text, and is no error. A well-formed reason keeps the number
   the wire carries, however large, and the text after it. */
static void close_bad_reason(void)
{
	static const uint8_t cut[] = {0x80};
	static const uint8_t cut_more[] = {0xFF, 0xFF, 0xFF};
	static const uint8_t overlong[] = {0x80, 0x00, 'x'};
	static const uint8_t past_64[] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01, 'x'};
	static const uint8_t above_32[] = {0x80, 0x80, 0x80, 0x80, 0x10, 'x'};
	static const kpnp_span bad[] = {
		{NULL, 0u}, {cut, sizeof cut}, {cut_more, sizeof cut_more}, {overlong, sizeof overlong},
		{past_64, sizeof past_64},
	};
	kpnp_close m;
	size_t i;

	for (i = 0u; i < COUNT_OF(bad); i++) {
		TEST_CHECK_(close_read(bad[i], &m) == KPNP_OK && m.reason.v == 1u && m.text.n == 0u && m.pad == 0u,
		            "bad reason %u reads as reason 1", (unsigned)i);
	}
	TEST_CHECK(close_read(kpnp_span_of(above_32, sizeof above_32), &m) == KPNP_OK && m.reason.v == UINT64_C(1) << 32 &&
	           m.text.n == 1u);
}

/* 5.6, REQ-CLOSE-011 (reason 7, "the client cannot hold what the level declares"): it is read as 7, with its text,
   and written like any other reason. Sending it is up to the client. */
static void close_reason_seven(void)
{
	static const uint8_t seven[] = {0x07, 'n', 'o'};
	uint8_t out[8];
	kpnp_close m;
	kpnp_close w;
	size_t len = 0u;

	TEST_CHECK(close_read(kpnp_span_of(seven, sizeof seven), &m) == KPNP_OK && m.reason.v == KPNP_CLOSE_CANNOT_HOLD &&
	           m.text.n == 2u);
	memset(&w, 0, sizeof w);
	w.size = (uint32_t)sizeof w;
	w.reason = kpnp_close_reason_of(KPNP_CLOSE_CANNOT_HOLD);
	w.text = kpnp_span_of("no", 2u);
	TEST_CHECK(kpnp_close_write(&w, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK && len == 3u &&
	           memcmp(out, seven, sizeof seven) == 0);
}

/* 5.6, REQ-CLOSE-003, REQ-INT-006 (CLOSE is the one text that may hold a zero byte): a zero byte in the text of a
   CLOSE is read, shown up to the zero byte, and not written. */
static void close_zero_byte(void)
{
	uint8_t text[300];
	uint8_t out[400];
	kpnp_close m;
	kpnp_close w;
	body o;
	size_t len = 0u;

	memset(text, 'x', sizeof text);
	text[100] = 0u;
	memset(&o, 0, sizeof o);
	put_varint(&o, 7u);
	put_bytes(&o, text, sizeof text);
	TEST_CHECK(close_read(as_span(&o), &m) == KPNP_OK && m.text.n == 300u);
	TEST_CHECK(kpnp_close_text_shown(m.text).n == 100u);
	memset(&w, 0, sizeof w);
	w.size = (uint32_t)sizeof w;
	w.reason = kpnp_close_reason_of(1u);
	w.text = kpnp_span_of(text, 20u);
	TEST_CHECK(kpnp_close_write(&w, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK);
	w.text = kpnp_span_of(text, 101u);
	TEST_CHECK(kpnp_close_write(&w, kpnp_mspan_of(out, sizeof out), &len) == KPNP_E_INVALID && len == 0u);
}

/* 10, 6.1, REQ-INPUT-005, REQ-INT-003: COMMAND up to 1023 bytes, USERINFO up to 511, both texts, so a zero byte in
   either is malformed. */
static void command_and_userinfo(void)
{
	static uint8_t text[1100];
	kpnp_command m;
	kpnp_command w;
	kpnp_span u;
	body o;
	static uint8_t out[1200];
	size_t len = 0u;
	static const uint8_t cut_after[] = {0x80};

	memset(text, 'q', sizeof text);
	memset(&o, 0, sizeof o);
	put_varint(&o, 300u);
	put_bytes(&o, text, 1023u);
	TEST_CHECK(command_read(as_span(&o), &m) == KPNP_OK && m.after.v == 300u && m.text.n == 1023u && m.text.p == o.b + 2u);
	memset(&o, 0, sizeof o);
	put_varint(&o, 300u);
	put_bytes(&o, text, 1024u);
	TEST_CHECK(command_read(as_span(&o), &m) == KPNP_E_RANGE);
	memset(&o, 0, sizeof o);
	put_varint(&o, 0u);
	TEST_CHECK(command_read(as_span(&o), &m) == KPNP_OK && m.after.v == 0u && m.text.n == 0u);
	TEST_CHECK(command_read(kpnp_span_of(NULL, 0u), &m) == KPNP_E_SHORT);
	TEST_CHECK(command_read(kpnp_span_of(cut_after, sizeof cut_after), &m) != KPNP_OK);
	TEST_CHECK(command_read(kpnp_span_of("\x80\x00", 2u), &m) == KPNP_E_MALFORMED);

	memset(&w, 0, sizeof w);
	w.size = (uint32_t)sizeof w;
	w.after.v = 12u;
	w.text = kpnp_span_of("say hi", 6u);
	TEST_CHECK(kpnp_command_write(&w, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK);
	TEST_CHECK(len == 7u && memcmp(out, "\x0Csay hi", 7u) == 0);
	w.text = kpnp_span_of(text, 1023u);
	TEST_CHECK(kpnp_command_write(&w, kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK && len == 1024u);
	w.text = kpnp_span_of(text, 1024u);
	TEST_CHECK(kpnp_command_write(&w, kpnp_mspan_of(out, sizeof out), &len) == KPNP_E_INVALID && len == 0u);

	TEST_CHECK(kpnp_userinfo_read(kpnp_span_of(text, 511u), &u) == KPNP_OK && u.n == 511u && u.p == text);
	TEST_CHECK(kpnp_userinfo_read(kpnp_span_of(text, 512u), &u) == KPNP_E_RANGE);
	TEST_CHECK(kpnp_userinfo_read(kpnp_span_of(NULL, 0u), &u) == KPNP_OK && u.n == 0u);
	TEST_CHECK(kpnp_userinfo_write(kpnp_span_of(text, 511u), kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK && len == 511u);
	TEST_CHECK(memcmp(out, text, 511u) == 0);
	TEST_CHECK(kpnp_userinfo_write(kpnp_span_of(text, 512u), kpnp_mspan_of(out, sizeof out), &len) == KPNP_E_INVALID && len == 0u);
	TEST_CHECK(kpnp_userinfo_write(kpnp_span_of(text, 511u), kpnp_mspan_of(out, 510u), &len) == KPNP_E_BUFFER && len == 0u);
}

/* 6.1, REQ-INT-003: a zero byte in a command or a user information string is malformed, and not written. */
static void text_zero_byte(void)
{
	uint8_t text[10] = {'q', 'q', 'q', 'q', 'q', 0u, 'q', 'q', 'q', 'q'};
	uint8_t out[32];
	kpnp_command m;
	kpnp_command w;
	kpnp_span u;
	body o;
	size_t len = 0u;

	memset(&w, 0, sizeof w);
	w.size = (uint32_t)sizeof w;
	memset(&o, 0, sizeof o);
	put_varint(&o, 1u);
	put_bytes(&o, text, 10u);
	TEST_CHECK(command_read(as_span(&o), &m) == KPNP_E_MALFORMED);
	TEST_CHECK(kpnp_userinfo_read(kpnp_span_of(text, 10u), &u) == KPNP_E_MALFORMED);
	w.text = kpnp_span_of(text, 10u);
	TEST_CHECK(kpnp_command_write(&w, kpnp_mspan_of(out, sizeof out), &len) == KPNP_E_INVALID && len == 0u);
	TEST_CHECK(kpnp_userinfo_write(kpnp_span_of(text, 10u), kpnp_mspan_of(out, sizeof out), &len) == KPNP_E_INVALID);
}

/* A HELLO with everything its side sends: every parameter at the top of its range, the software text, three
   extensions and the reserved identifier. */
static void full_hello(kpnp_hello *h, kpnp_reg_from side, kpnp_ext_view *ext, kpnp_span big)
{
	static const char *const names[] = {"KP_DRAFT_BEE_1", "KP_DRAFT_SEA_1", "MYMOD_DRAFT_AYE_1"};
	size_t i;

	*h = fresh_hello();
	for (i = 0u; i < COUNT_OF(g_rows); i++) {
		if ((g_rows[i].from & (uint32_t)side) != 0u) {
			member_set(h, &g_rows[i], g_rows[i].max);
			h->present |= UINT64_C(1) << g_rows[i].id;
		}
	}
	if (side == KPNP_FROM_CLIENT) {
		h->offered_count = 3u;
		h->offered[1] = kpnp_proto_ver_of(999u);
		h->offered[2] = kpnp_proto_ver_of(2u);
	}
	h->present |= UINT64_C(1) << 13;
	h->software = kpnp_span_of("0123456789012345678901234567890123456789012345678901234567890123", 64u);
	h->reserved_id = 27u + 31u * 1000u;
	for (i = 0u; i < 3u; i++) {
		ext[i] = ext_in(side == KPNP_FROM_SERVER && i < 2u ? 64u + 32u * i : 0u, names[i], i == 2u ? big :
			kpnp_span_of("abc", 3u));
	}
	h->ext = ext;
	h->ext_count = 3u;
}

/* 4.5: the HELLO check measures what the writer writes, to the byte, and both refuse a body past 4096 bytes. */
static void hello_check_matches_write(void)
{
	static uint8_t big[4096];
	static uint8_t out[8192];
	static const kpnp_reg_from sides[] = {KPNP_FROM_CLIENT, KPNP_FROM_SERVER};
	size_t i;

	memset(big, 'x', sizeof big);
	for (i = 0u; i < COUNT_OF(sides); i++) {
		kpnp_ext_view ext[3];
		kpnp_hello h;
		size_t need = 0u;
		size_t len = 0u;

		full_hello(&h, sides[i], ext, kpnp_span_of(big, 100u));
		TEST_CHECK(kpnp_hello_check(&h, sides[i], &need) == KPNP_OK);
		TEST_CHECK(kpnp_hello_write(&h, sides[i], kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK);
		TEST_CHECK(need == len && len > 200u);
		TEST_MSG("side %d: check %u, write %u", (int)sides[i], (unsigned)need, (unsigned)len);
		full_hello(&h, sides[i], ext, kpnp_span_of(big, sizeof big));
		TEST_CHECK(kpnp_hello_check(&h, sides[i], &need) == KPNP_E_INVALID && need == 0u);
		TEST_CHECK(kpnp_hello_write(&h, sides[i], kpnp_mspan_of(out, sizeof out), &len) == KPNP_E_INVALID);
	}
}

/* 4.5, REQ-HELLO-018, REQ-HELLO-027: the most a body is written at: 4096 bytes from a server, 4093 from a client, one more refused. */
static void write_body_bound_by_side(void)
{
	static uint8_t big[4096];
	static uint8_t out[8192];
	static const kpnp_reg_from sides[] = {KPNP_FROM_SERVER, KPNP_FROM_CLIENT};
	static const size_t most[] = {4096u, 4093u};
	size_t i;

	memset(big, 'x', sizeof big);
	for (i = 0u; i < COUNT_OF(sides); i++) {
		kpnp_ext_view ext[3];
		kpnp_hello h;
		size_t need = 0u;
		size_t len = 0u;

		full_hello(&h, sides[i], ext, kpnp_span_of(big, 3000u));
		TEST_CHECK(kpnp_hello_check(&h, sides[i], &need) == KPNP_OK && need < most[i]);
		ext[2].bytes.n += most[i] - need; /* the length varints stay at two bytes from here to the bound */
		TEST_CHECK(kpnp_hello_write(&h, sides[i], kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK && len == most[i]);
		ext[2].bytes.n++;
		TEST_CHECK(kpnp_hello_write(&h, sides[i], kpnp_mspan_of(out, sizeof out), &len) == KPNP_E_INVALID);
	}
}

TEST_LIST = {
	{"a2_hello_client", a2_hello_client},
	{"a2_hello_server", a2_hello_server},
	{"a2_param_both_ways", a2_param_both_ways},
	{"a2_close_both_ways", a2_close_both_ways},
	{"hello_param_ranges", hello_param_ranges},
	{"hello_limit_bounds", hello_limit_bounds},
	{"hello_check_matches_write", hello_check_matches_write},
	{"write_body_bound_by_side", write_body_bound_by_side},
	{"hello_rate_raw", hello_rate_raw},
	{"ignored_param_unchecked", ignored_param_unchecked},
	{"hello_varint_values", hello_varint_values},
	{"hello_offered", hello_offered},
	{"hello_offered_server", hello_offered_server},
	{"software_text", software_text},
	{"hello_body_bound", hello_body_bound},
	{"hello_read_fault_names_the_parameter", hello_read_fault_names_the_parameter},
	{"hello_cut_and_malformed", hello_cut_and_malformed},
	{"duplicate_scope", duplicate_scope},
	{"ext_bases", ext_bases},
	{"base_without_block", base_without_block},
	{"ext_name_twice", ext_name_twice},
	{"ext_name_syntax", ext_name_syntax},
	{"ext_name_zero_byte", ext_name_zero_byte},
	{"ext_malformed", ext_malformed},
	{"hello_reserved_ids", hello_reserved_ids},
	{"hello_write_order", hello_write_order},
	{"write_range_refusals", write_range_refusals},
	{"write_offered_refusals", write_offered_refusals},
	{"write_text_refusals", write_text_refusals},
	{"write_ext_refusals", write_ext_refusals},
	{"write_body_bound", write_body_bound},
	{"write_buffers", write_buffers},
	{"hello_round_trip", hello_round_trip},
	{"params_walk", params_walk},
	{"param_snap_usec_by_side", param_snap_usec_by_side},
	{"param_rules", param_rules},
	{"param_body_bound", param_body_bound},
	{"param_many_ids", param_many_ids},
	{"param_write", param_write},
	{"stream_policy", stream_policy},
	{"stream_offset_end", stream_offset_end},
	{"stream_cut_and_write", stream_cut_and_write},
	{"close_cases", close_cases},
	{"close_bad_reason", close_bad_reason},
	{"close_reason_seven", close_reason_seven},
	{"close_zero_byte", close_zero_byte},
	{"command_and_userinfo", command_and_userinfo},
	{"text_zero_byte", text_zero_byte},
	{NULL, NULL}
};
