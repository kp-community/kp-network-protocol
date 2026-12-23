/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.params: the HELLO, PARAM and extension state of a connection (sm/kpnp_params.h; 4.5, 4.6, 4.7, 12.4),
   white-box. The peer's bodies are built here byte by byte with the test's own varint writer (kpnp_test_body.h),
   so that a case does not rest on the code it tests; this side's bodies are read back with the HELLO and PARAM
   readers of kpnp/codec/control.h. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_count.h"
#include "base/kpnp_names.h"
#include "kpnp/codec/control.h"
#include "kpnp/diag.h"
#include "kpnp_test_arena.h"
#include "kpnp_test_body.h"
#include "sm/kpnp_params.h"

#define ARENA_BYTES (1u << 17)
#define U32_MAX UINT64_C(4294967295)
#define TICK UINT64_C(100000)
#define HASHFETCH "KP_DRAFT_HASHFETCH_1"
#define EXT_B "KP_DRAFT_BEE_1"
#define EXT_C "KP_DRAFT_SEA_1"
#define EXT_D "KP_DRAFT_DEE_1"
#define EXT_A "MYMOD_DRAFT_AYE_1"
#define NO_DIAG 0u

static uint8_t g_storage[ARENA_BYTES];
static kpnp_arena g_arena;
static kpnp_param_ext g_ext[KPNP_PARAMS_MAX_EXT + 1u];
static body g_urls;

/* ---- the peer's bodies ---- */

static size_t vlen(uint64_t v)
{
	size_t n = 1u;

	while (v >= 0x80u) {
		v >>= 7;
		n++;
	}
	return n;
}

static kpnp_span lit(const char *s)
{
	return kpnp_span_of(s, strlen(s));
}

static kpnp_span span_of_body(const body *o)
{
	return kpnp_span_of(o->b, o->n);
}

/* A parameter whose value is one varint. */
static void num(body *o, uint64_t id, uint64_t v)
{
	put_varint(o, id);
	put_varint(o, vlen(v));
	put_varint(o, v);
}

/* "offered" with the n versions v; none at all when n is 0. */
static void offered(body *o, const uint32_t *v, size_t n)
{
	size_t len = 0u;
	size_t i;

	if (n == 0u) {
		return;
	}
	for (i = 0u; i < n; i++) {
		len += vlen(v[i]);
	}
	put_varint(o, 1u);
	put_varint(o, len);
	for (i = 0u; i < n; i++) {
		put_varint(o, v[i]);
	}
}

static void offered_one(body *o, uint32_t v)
{
	offered(o, &v, 1u);
}

/* An "ext" parameter: base, name (n bytes of name), then bytes. */
static void ext_n(body *o, uint64_t base, const char *name, size_t n, kpnp_span bytes)
{
	put_varint(o, 10u);
	put_varint(o, vlen(base) + vlen(n) + n + bytes.n);
	put_varint(o, base);
	put_varint(o, n);
	put_bytes(o, name, n);
	put_bytes(o, bytes.p, bytes.n);
}

static void ext(body *o, uint64_t base, const char *name, kpnp_span bytes)
{
	ext_n(o, base, name, strlen(name), bytes);
}

/* 12.4: the bytes after the name of KP_DRAFT_HASHFETCH_1: count, then the n URLs given. */
static kpnp_span url_list(body *o, uint64_t count, const char *const *urls, size_t n)
{
	size_t i;

	memset(o, 0, sizeof *o);
	put_varint(o, count);
	for (i = 0u; i < n; i++) {
		put_text(o, urls[i]);
	}
	return span_of_body(o);
}

static kpnp_span one_url(const char *url)
{
	return url_list(&g_urls, 1u, &url, 1u);
}

/* ---- fixtures ---- */

static kpnp_arena *arena_of(kpnp_arena *a, uint8_t *storage, size_t bytes)
{
	kpnp_arena_config c = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(storage, bytes), NULL);

	kpnp_test_arena_start(a);
	TEST_ASSERT(kpnp_arena_init(a, &c) == KPNP_OK);
	return a;
}

static void arena_fresh(void)
{
	(void)arena_of(&g_arena, g_storage, sizeof g_storage);
}

/* 4.5: the defaults of the table, written out from the RFC. */
static kpnp_param_limits limits_default(void)
{
	kpnp_param_limits l;

	memset(&l, 0, sizeof l);
	l.mtu = 1200u;
	l.rate = kpnp_rate_of(25000u);
	l.window = 65536u;
	l.max_message = 65536u;
	l.max_table_bytes = 4194304u;
	l.max_manifest = 1048576u;
	l.ack_delay = kpnp_dur_of(25000u);
	l.max_entities = 2048u;
	l.max_classes = 256u;
	l.max_tables = 64u;
	l.max_table_entries = 65536u;
	l.history = 32u;
	l.max_parts = 32u;
	return l;
}

static kpnp_param_ext ext_of(const char *name, bool needs_block, kpnp_span bytes)
{
	kpnp_param_ext e;

	memset(&e, 0, sizeof e);
	TEST_ASSERT(kpnp_ext_name_parse(lit(name), &e.name) == KPNP_OK);
	e.needs_block = needs_block;
	e.bytes = bytes;
	return e;
}

static kpnp_params_config config(kpnp_reg_from side, uint32_t chosen)
{
	kpnp_params_config c;

	memset(&c, 0, sizeof c);
	c.side = side;
	c.own = limits_default();
	c.offered[0] = kpnp_proto_ver_of(chosen);
	c.offered_count = 1u;
	c.chosen = kpnp_proto_ver_of(chosen);
	return c;
}

static void versions(kpnp_params_config *c, const uint32_t *v, uint32_t n)
{
	uint32_t i;

	for (i = 0u; i < n; i++) {
		c->offered[i] = kpnp_proto_ver_of(v[i]);
	}
	c->offered_count = n;
}

static kpnp_params *make(const kpnp_params_config *c)
{
	kpnp_params *p = NULL;

	TEST_ASSERT(kpnp_params_create(&g_arena, c, &p) == KPNP_OK);
	TEST_ASSERT(p != NULL);
	return p;
}

/* A client that offers B (needs a block), D (needs a block) and KP_DRAFT_HASHFETCH_1, chosen version 1. */
static kpnp_params *client_bdh(void)
{
	kpnp_params_config c = config(KPNP_FROM_CLIENT, 1u);

	g_ext[0] = ext_of(EXT_B, true, kpnp_span_of(NULL, 0u));
	g_ext[1] = ext_of(EXT_D, true, kpnp_span_of(NULL, 0u));
	g_ext[2] = ext_of(HASHFETCH, false, kpnp_span_of(NULL, 0u));
	c.ext = g_ext;
	c.ext_count = 3u;
	return make(&c);
}

/* A server that has B, C (each needs a block) and KP_DRAFT_HASHFETCH_1 with one base URL, version 1. */
static kpnp_params *server_bch(void)
{
	kpnp_params_config c = config(KPNP_FROM_SERVER, 1u);

	g_ext[0] = ext_of(EXT_B, true, kpnp_span_of(NULL, 0u));
	g_ext[1] = ext_of(EXT_C, true, kpnp_span_of(NULL, 0u));
	g_ext[2] = ext_of(HASHFETCH, false, one_url("https://cdn.example/kp/"));
	c.ext = g_ext;
	c.ext_count = 3u;
	return make(&c);
}

static kpnp_result hello_in(kpnp_params *p, const body *o, uint32_t *diag)
{
	return kpnp_params_on_hello(p, &g_arena, span_of_body(o), diag);
}

/* The peer's HELLO with "offered" version 1 and nothing else: accepted. */
static void hello_plain(kpnp_params *p)
{
	body o;
	uint32_t diag = 99u;

	memset(&o, 0, sizeof o);
	offered_one(&o, 1u);
	TEST_ASSERT(hello_in(p, &o, &diag) == KPNP_OK && diag == NO_DIAG);
}

static kpnp_hello hello_back(kpnp_span b, kpnp_reg_from from)
{
	kpnp_hello h;

	memset(&h, 0, sizeof h);
	h.size = (uint32_t)sizeof h;
	TEST_ASSERT(kpnp_hello_read(b, from, &h) == KPNP_OK);
	return h;
}

static kpnp_ext_view ext_back(const kpnp_hello *h, size_t i)
{
	kpnp_ext_view e;

	memset(&e, 0, sizeof e);
	e.size = (uint32_t)sizeof e;
	TEST_ASSERT(kpnp_hello_ext(h, i, &e) == KPNP_OK);
	return e;
}

static bool span_is(kpnp_span s, const char *text)
{
	return kpnp_span_eq(s, lit(text));
}

/* ---- creation (4.5, 4.7, 12.4) ---- */

typedef enum bad_cfg {
	BAD_SIDE, BAD_NO_VERSION, BAD_NINE_VERSIONS, BAD_VERSION_0, BAD_VERSION_1000, BAD_CHOSEN, BAD_SERVER_REPEAT,
	BAD_ACK_DELAY, BAD_SOFTWARE_LONG, BAD_SOFTWARE_ZERO, BAD_RESERVED, BAD_EXT_COUNT, BAD_HASHFETCH_BLOCK,
	BAD_URLS_0, BAD_URLS_5, BAD_URL_FORM, BAD_URLS_NONE, BAD_NAME_TWICE, BAD_NAME_SYNTAX, BAD_NAME_EMPTY,
	BAD_NAME_LEN, BAD_MTU, BAD_RATE, BAD_HISTORY
} bad_cfg;

static const struct {
	const char *what;
	bad_cfg bad;
	kpnp_reg_from side;
} g_bad_cfg[] = {
	{"side neither", BAD_SIDE, KPNP_FROM_CLIENT},
	{"no version", BAD_NO_VERSION, KPNP_FROM_CLIENT},
	{"nine versions", BAD_NINE_VERSIONS, KPNP_FROM_CLIENT},
	{"version 0", BAD_VERSION_0, KPNP_FROM_SERVER},
	{"version 1000", BAD_VERSION_1000, KPNP_FROM_CLIENT},
	{"chosen not offered", BAD_CHOSEN, KPNP_FROM_CLIENT},
	{"server list repeats", BAD_SERVER_REPEAT, KPNP_FROM_SERVER},
	{"ack_delay not whole ms", BAD_ACK_DELAY, KPNP_FROM_SERVER},
	{"software 65 bytes", BAD_SOFTWARE_LONG, KPNP_FROM_CLIENT},
	{"software zero byte", BAD_SOFTWARE_ZERO, KPNP_FROM_SERVER},
	{"reserved id 28", BAD_RESERVED, KPNP_FROM_CLIENT},
	{"33 extensions", BAD_EXT_COUNT, KPNP_FROM_CLIENT},
	{"hashfetch needs a block", BAD_HASHFETCH_BLOCK, KPNP_FROM_CLIENT},
	{"hashfetch 0 urls", BAD_URLS_0, KPNP_FROM_SERVER},
	{"hashfetch 5 urls", BAD_URLS_5, KPNP_FROM_SERVER},
	{"hashfetch bad url", BAD_URL_FORM, KPNP_FROM_SERVER},
	{"hashfetch no bytes", BAD_URLS_NONE, KPNP_FROM_SERVER},
	{"name twice", BAD_NAME_TWICE, KPNP_FROM_SERVER},
	{"client name off the syntax", BAD_NAME_SYNTAX, KPNP_FROM_CLIENT},
	{"server name off the syntax", BAD_NAME_SYNTAX, KPNP_FROM_SERVER},
	{"client name empty", BAD_NAME_EMPTY, KPNP_FROM_CLIENT},
	{"name longer than its array", BAD_NAME_LEN, KPNP_FROM_CLIENT},
	{"mtu 575", BAD_MTU, KPNP_FROM_SERVER},
	{"rate over 2^32-1", BAD_RATE, KPNP_FROM_CLIENT},
	{"history 15", BAD_HISTORY, KPNP_FROM_CLIENT},
};

static void set_exts(kpnp_params_config *c, size_t n, const char *name, bool needs_block, kpnp_span bytes)
{
	g_ext[0] = ext_of(name, needs_block, bytes);
	c->ext = g_ext;
	c->ext_count = n;
}

/* A value of the configuration out of its range. */
static void spoil_value(kpnp_params_config *c, bad_cfg bad)
{
	static const uint32_t nine[] = {1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u};
	static const uint32_t repeat[] = {1u, 1u};
	static const uint8_t zero_text[] = {'a', 0u, 'b'};

	switch (bad) {
	case BAD_SIDE: c->side = KPNP_FROM_NONE; break;
	case BAD_NO_VERSION: c->offered_count = 0u; break;
	case BAD_NINE_VERSIONS: versions(c, nine, 8u); c->offered_count = 9u; break;
	case BAD_VERSION_0: c->offered[0] = kpnp_proto_ver_of(0u); c->chosen = c->offered[0]; break;
	case BAD_VERSION_1000: c->offered[0] = kpnp_proto_ver_of(1000u); c->chosen = c->offered[0]; break;
	case BAD_CHOSEN: c->chosen = kpnp_proto_ver_of(2u); break;
	case BAD_SERVER_REPEAT: versions(c, repeat, 2u); break;
	case BAD_ACK_DELAY: c->own.ack_delay = kpnp_dur_of(1500u); break;
	case BAD_SOFTWARE_LONG: c->software = lit("0123456789012345678901234567890123456789012345678901234567890123x"); break;
	case BAD_SOFTWARE_ZERO: c->software = kpnp_span_of(zero_text, sizeof zero_text); break;
	case BAD_RESERVED: c->reserved_id = 28u; break;
	case BAD_MTU: c->own.mtu = 575u; break;
	case BAD_RATE: c->own.rate = kpnp_rate_of(U32_MAX + 1u); break;
	case BAD_HISTORY: c->own.history = 15u; break;
	default: break;
	}
}

/* An extension list this side could not send. */
static void spoil_ext(kpnp_params_config *c, bad_cfg bad)
{
	static const char *const five[] = {"http://a/", "http://b/", "http://c/", "http://d/", "http://e/"};
	size_t i;

	switch (bad) {
	case BAD_EXT_COUNT:
		for (i = 0u; i < COUNT_OF(g_ext); i++) {
			g_ext[i] = ext_of(EXT_B, false, kpnp_span_of(NULL, 0u));
		}
		c->ext = g_ext;
		c->ext_count = COUNT_OF(g_ext);
		break;
	case BAD_HASHFETCH_BLOCK: set_exts(c, 1u, HASHFETCH, true, kpnp_span_of(NULL, 0u)); break;
	case BAD_URLS_0: set_exts(c, 1u, HASHFETCH, false, url_list(&g_urls, 0u, NULL, 0u)); break;
	case BAD_URLS_5: set_exts(c, 1u, HASHFETCH, false, url_list(&g_urls, 5u, five, 5u)); break;
	case BAD_URL_FORM: set_exts(c, 1u, HASHFETCH, false, one_url("ftp://h/")); break;
	case BAD_URLS_NONE: set_exts(c, 1u, HASHFETCH, false, kpnp_span_of(NULL, 0u)); break;
	case BAD_NAME_TWICE:
		set_exts(c, 2u, EXT_B, true, kpnp_span_of(NULL, 0u));
		g_ext[1] = g_ext[0];
		break;
	case BAD_NAME_SYNTAX:
		set_exts(c, 1u, EXT_B, false, kpnp_span_of(NULL, 0u));
		g_ext[0].name.text[0] = 'k';
		break;
	case BAD_NAME_EMPTY:
		set_exts(c, 1u, EXT_B, false, kpnp_span_of(NULL, 0u));
		g_ext[0].name.len = 0u;
		break;
	case BAD_NAME_LEN:
		set_exts(c, 1u, EXT_B, false, kpnp_span_of(NULL, 0u));
		g_ext[0].name.len = KPNP_EXT_NAME_MAX + 1u;
		break;
	default: spoil_value(c, bad); break;
	}
}

/* 4.5, 4.7, 12.4: a configuration this side could not send is refused, and the arena is left as it was. */
static void create_refuses_bad_config(void)
{
	size_t i;

	for (i = 0u; i < COUNT_OF(g_bad_cfg); i++) {
		kpnp_params_config c = config(g_bad_cfg[i].side, 1u);
		kpnp_params *p = NULL;
		size_t used;

		TEST_CASE(g_bad_cfg[i].what);
		arena_fresh();
		spoil_ext(&c, g_bad_cfg[i].bad);
		used = kpnp_arena_used(&g_arena);
		TEST_CHECK(kpnp_params_config_check(&c) == KPNP_E_INVALID);
		TEST_CHECK(kpnp_params_create(&g_arena, &c, &p) == KPNP_E_INVALID);
		TEST_CHECK(p == NULL);
		TEST_CHECK(kpnp_arena_used(&g_arena) == used);
	}
}

/* Both sides with every option: accepted; a client may repeat a version, as its word may. */
static void create_accepts_good_config(void)
{
	static const uint32_t list[] = {2u, 1u, 2u};
	kpnp_params_config c = config(KPNP_FROM_CLIENT, 1u);

	arena_fresh();
	versions(&c, list, 3u);
	c.software = lit("ck 1.23");
	c.reserved_id = 27u + 31u;
	TEST_CHECK(kpnp_params_config_check(&c) == KPNP_OK);
	(void)make(&c);
	(void)client_bdh();
	(void)server_bch();
	TEST_CHECK(kpnp_arena_used(&g_arena) > 0u);
}

/* 4.5: the check judges what the HELLO would be as a whole, without writing it: extensions whose bytes take the
   body past 4096 bytes are refused together, and each one alone is accepted. */
static void config_check_whole_hello(void)
{
	static uint8_t big[2100];
	kpnp_params_config c = config(KPNP_FROM_SERVER, 1u);
	kpnp_params *p = NULL;

	memset(big, 'x', sizeof big);
	g_ext[0] = ext_of(EXT_B, true, kpnp_span_of(big, sizeof big));
	g_ext[1] = ext_of(EXT_C, false, kpnp_span_of(big, sizeof big));
	c.ext = g_ext;
	c.ext_count = 1u;
	TEST_CHECK(kpnp_params_config_check(&c) == KPNP_OK);
	c.ext_count = 2u;
	TEST_CHECK(kpnp_params_config_check(&c) == KPNP_E_INVALID);
	arena_fresh();
	TEST_CHECK(kpnp_params_create(&g_arena, &c, &p) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_params_config_check(NULL) == KPNP_E_INVALID);
}

/* The most bytes of the second extension that a configuration of two extensions holds, from one side. */
static size_t config_ext_most(kpnp_reg_from side)
{
	static uint8_t big[4096];
	kpnp_params_config c = config(side, 1u);
	size_t n = 0u;

	memset(big, 'x', sizeof big);
	g_ext[0] = ext_of(EXT_B, true, kpnp_span_of(big, 1u));
	c.ext = g_ext;
	c.ext_count = 2u;
	for (;;) {
		g_ext[1] = ext_of(EXT_C, false, kpnp_span_of(big, n + 1u));
		if (kpnp_params_config_check(&c) != KPNP_OK) {
			return n;
		}
		n++;
	}
}

/* 4.5, REQ-HELLO-018, REQ-HELLO-027: a client's HELLO is refused past 4093 bytes, a server's past 4096: the room for extensions
   differs by the three bytes of a type and a two-byte length. */
static void config_check_client_bound(void)
{
	size_t client = config_ext_most(KPNP_FROM_CLIENT);
	size_t server = config_ext_most(KPNP_FROM_SERVER);

	TEST_CHECK(client > 1000u && server == client + 3u);
	TEST_MSG("client %u, server %u", (unsigned)client, (unsigned)server);
}

/* An arena too small for the state: KPNP_E_NOMEM, nothing kept. */
static void create_out_of_memory(void)
{
	kpnp_params_config c = config(KPNP_FROM_CLIENT, 1u);
	kpnp_params *p = NULL;

	(void)arena_of(&g_arena, g_storage, 256u);
	TEST_CHECK(kpnp_params_create(&g_arena, &c, &p) == KPNP_E_NOMEM);
	TEST_CHECK(p == NULL && kpnp_arena_used(&g_arena) == 0u);
}

/* 4.7: KPNP_PARAMS_MAX_EXT extensions, each named once, are accepted on either side (33 are refused above). */
static void create_32_extensions(void)
{
	static const kpnp_reg_from sides[] = {KPNP_FROM_CLIENT, KPNP_FROM_SERVER};
	char name[32];
	size_t i;
	size_t k;

	for (i = 0u; i < KPNP_PARAMS_MAX_EXT; i++) {
		(void)snprintf(name, sizeof name, "KP_DRAFT_X%02u_1", (unsigned)i);
		g_ext[i] = ext_of(name, i % 2u == 0u, kpnp_span_of(NULL, 0u));
	}
	for (k = 0u; k < COUNT_OF(sides); k++) {
		kpnp_params_config c = config(sides[k], 1u);

		TEST_CASE_("side %u", (unsigned)sides[k]);
		arena_fresh();
		c.ext = g_ext;
		c.ext_count = KPNP_PARAMS_MAX_EXT;
		TEST_CHECK(kpnp_params_config_check(&c) == KPNP_OK);
		(void)make(&c);
	}
}

/* 4.5: kpnp_params_need bounds what create and the peer's HELLO take: here a server with a software text and
   extension bytes, given a client's HELLO near 4096 bytes whose software and extension bytes it keeps; and SIZE_MAX
   for what it cannot read. */
static void params_need_bounds(void)
{
	static uint8_t mine[300];
	static uint8_t theirs[3900];
	kpnp_params_config c = config(KPNP_FROM_SERVER, 1u);
	kpnp_params *p;
	body o;
	uint32_t diag = 99u;
	size_t need;

	memset(mine, 'm', sizeof mine);
	memset(theirs, 't', sizeof theirs);
	c.software = lit("srv 1");
	g_ext[0] = ext_of(EXT_B, true, kpnp_span_of(mine, sizeof mine));
	c.ext = g_ext;
	c.ext_count = 1u;
	need = kpnp_params_need(&c);
	arena_fresh();
	p = make(&c);
	memset(&o, 0, sizeof o);
	offered_one(&o, 1u);
	put_varint(&o, 13u);
	put_text(&o, "0123456789012345678901234567890123456789012345678901234567890123");
	ext(&o, 0u, EXT_B, kpnp_span_of(theirs, sizeof theirs));
	TEST_ASSERT(o.n <= KPNP_HELLO_BODY_MAX);
	TEST_ASSERT(hello_in(p, &o, &diag) == KPNP_OK);
	TEST_CHECK_(kpnp_arena_used(&g_arena) <= need, "used %u, need %u", (unsigned)kpnp_arena_used(&g_arena),
		(unsigned)need);
	TEST_CHECK(kpnp_params_need(NULL) == SIZE_MAX);
	c.ext = NULL;
	TEST_CHECK(kpnp_params_need(&c) == SIZE_MAX);
	c.ext = g_ext;
	c.ext_count = KPNP_PARAMS_MAX_EXT + 1u;
	TEST_CHECK(kpnp_params_need(&c) == SIZE_MAX);
}

/* ---- this side's HELLO (4.5) ---- */

/* 4.5, REQ-HELLO-007: the client sends its connect word's versions as written, the values that differ from the
   defaults, its extensions with base 0, its software text and the reserved identifier last. */
static void client_hello_lists_its_offer(void)
{
	static const uint32_t list[] = {2u, 1u, 2u};
	kpnp_params_config c = config(KPNP_FROM_CLIENT, 1u);
	uint8_t buf[512];
	size_t len = 0u;
	kpnp_hello h;
	kpnp_param_iter it = {.size = (uint32_t)sizeof it};
	kpnp_param_view v = {.size = (uint32_t)sizeof v};
	uint64_t last = 0u;

	arena_fresh();
	versions(&c, list, 3u);
	c.own.mtu = 1392u;
	c.own.history = 64u;
	c.software = lit("ck 1.23");
	c.reserved_id = 27u;
	g_ext[0] = ext_of(EXT_B, true, kpnp_span_of(NULL, 0u));
	g_ext[1] = ext_of(HASHFETCH, false, kpnp_span_of(NULL, 0u));
	c.ext = g_ext;
	c.ext_count = 2u;
	TEST_ASSERT(kpnp_params_write_hello(make(&c), kpnp_mspan_of(buf, sizeof buf), &len) == KPNP_OK);
	h = hello_back(kpnp_span_of(buf, len), KPNP_FROM_CLIENT);
	TEST_CHECK(h.offered_count == 3u && h.offered[0].v == 2u && h.offered[1].v == 1u && h.offered[2].v == 2u);
	TEST_CHECK(h.present == ((UINT64_C(1) << 1) | (UINT64_C(1) << 2) | (UINT64_C(1) << 10) | (UINT64_C(1) << 13) |
	                         (UINT64_C(1) << 15)));
	TEST_CHECK(h.mtu == 1392u && h.history == 64u && span_is(h.software, "ck 1.23"));
	TEST_CHECK(h.ext_count == 2u);
	TEST_CHECK(ext_back(&h, 0u).base == 0u && span_is(ext_back(&h, 0u).name, EXT_B));
	TEST_CHECK(span_is(ext_back(&h, 1u).name, HASHFETCH) && ext_back(&h, 1u).bytes.n == 0u);
	TEST_ASSERT(kpnp_params_begin(&it, kpnp_span_of(buf, len)) == KPNP_OK);
	while (kpnp_params_next(&it, &v) == KPNP_OK) {
		last = v.id.v;
	}
	TEST_CHECK(last == 27u);
}

/* 4.5: the server answers only after the client's HELLO, with the version in use as its "offered". */
static void server_hello_follows_the_client(void)
{
	static const uint32_t list[] = {3u, 2u};
	kpnp_params_config c = config(KPNP_FROM_SERVER, 2u);
	kpnp_params *p;
	uint8_t buf[512];
	size_t len = 7u;
	body o;
	uint32_t diag = 99u;
	kpnp_hello h;

	arena_fresh();
	versions(&c, list, 2u);
	c.own.window = 131072u;
	c.own.max_entities = 7u; /* a value only a client sends: never sent by a server */
	p = make(&c);
	TEST_CHECK(kpnp_params_write_hello(p, kpnp_mspan_of(buf, sizeof buf), &len) == KPNP_E_STATE && len == 0u);
	memset(&o, 0, sizeof o);
	offered(&o, list, 2u);
	TEST_ASSERT(hello_in(p, &o, &diag) == KPNP_OK);
	TEST_ASSERT(kpnp_params_write_hello(p, kpnp_mspan_of(buf, sizeof buf), &len) == KPNP_OK);
	h = hello_back(kpnp_span_of(buf, len), KPNP_FROM_SERVER);
	TEST_CHECK(h.offered_count == 1u && h.offered[0].v == 2u);
	TEST_CHECK(h.present == ((UINT64_C(1) << 1) | (UINT64_C(1) << 4)) && h.window == 131072u && h.ext_count == 0u);
}

/* ---- the peer's HELLO (4.5) ---- */

static const struct {
	const char *what;
	kpnp_reg_from side;
	uint32_t chosen;
	uint32_t peer[3];
	size_t peer_n;
	kpnp_result want;
	uint32_t diag;
} g_offered[] = {
	{"server: same list", KPNP_FROM_SERVER, 1u, {1u, 2u}, 2u, KPNP_OK, NO_DIAG},
	{"server: other order", KPNP_FROM_SERVER, 1u, {2u, 1u}, 2u, KPNP_E_PROTOCOL, KPNP_DIAG_HELLO_OFFERED},
	{"server: repeat counted once", KPNP_FROM_SERVER, 1u, {1u, 2u, 1u}, 3u, KPNP_OK, NO_DIAG},
	{"server: repeat at once", KPNP_FROM_SERVER, 1u, {1u, 1u, 2u}, 3u, KPNP_OK, NO_DIAG},
	{"server: one missing", KPNP_FROM_SERVER, 1u, {1u}, 1u, KPNP_E_PROTOCOL, KPNP_DIAG_HELLO_OFFERED},
	{"server: one more", KPNP_FROM_SERVER, 1u, {1u, 2u, 3u}, 3u, KPNP_E_PROTOCOL, KPNP_DIAG_HELLO_OFFERED},
	{"server: absent", KPNP_FROM_SERVER, 1u, {0u}, 0u, KPNP_E_PROTOCOL, KPNP_DIAG_HELLO_OFFERED},
	{"server: version 0", KPNP_FROM_SERVER, 1u, {0u}, 1u, KPNP_E_PROTOCOL, KPNP_DIAG_HELLO_OFFERED},
	{"server: version 1000", KPNP_FROM_SERVER, 1u, {1000u}, 1u, KPNP_E_PROTOCOL, KPNP_DIAG_HELLO_OFFERED},
	{"client: the chosen version", KPNP_FROM_CLIENT, 2u, {2u}, 1u, KPNP_OK, NO_DIAG},
	{"client: another listed version", KPNP_FROM_CLIENT, 2u, {1u}, 1u, KPNP_E_PROTOCOL, KPNP_DIAG_HELLO_OFFERED},
	{"client: two versions", KPNP_FROM_CLIENT, 2u, {1u, 2u}, 2u, KPNP_E_PROTOCOL, KPNP_DIAG_HELLO_OFFERED},
	{"client: absent", KPNP_FROM_CLIENT, 2u, {0u}, 0u, KPNP_E_PROTOCOL, KPNP_DIAG_HELLO_OFFERED},
};

/* 4.5, REQ-HELLO-007, REQ-HELLO-023: the peer's "offered" is this side's list (a repeat counted once) or the chosen
   version; a version outside 1 to 999, or none at all, is refused from the HELLO alone. */
static void offered_must_match(void)
{
	static const uint32_t list[] = {1u, 2u};
	size_t i;

	for (i = 0u; i < COUNT_OF(g_offered); i++) {
		kpnp_params_config c = config(g_offered[i].side, g_offered[i].chosen);
		kpnp_params *p;
		body o;
		uint32_t diag = 99u;

		TEST_CASE(g_offered[i].what);
		arena_fresh();
		versions(&c, list, 2u);
		p = make(&c);
		memset(&o, 0, sizeof o);
		offered(&o, g_offered[i].peer, g_offered[i].peer_n);
		TEST_CHECK(hello_in(p, &o, &diag) == g_offered[i].want);
		TEST_CHECK(diag == g_offered[i].diag);
		TEST_CHECK((kpnp_params_peer_limits(p) != NULL) == (g_offered[i].want == KPNP_OK));
	}
}

static const struct {
	const char *what;
	bool present;
	uint64_t sent;
	kpnp_result want;
	uint64_t read;
} g_rate[] = {
	{"absent: the default", false, 0u, KPNP_OK, 25000u},
	{"0", true, 0u, KPNP_OK, 2500u},
	{"1", true, 1u, KPNP_OK, 2500u},
	{"2499", true, 2499u, KPNP_OK, 2500u},
	{"2500", true, 2500u, KPNP_OK, 2500u},
	{"2^32 - 1", true, U32_MAX, KPNP_OK, U32_MAX},
	{"2^32", true, U32_MAX + 1u, KPNP_E_PROTOCOL, 0u},
};


static kpnp_params *plain(kpnp_reg_from side)
{
	kpnp_params_config c = config(side, 1u);

	return make(&c);
}

/* 4.5, REQ-HELLO-015, REQ-HELLO-022: a "rate" below 2500 reads as 2500, and one above 4294967295 is refused. */
static void hello_rate_floor(void)
{
	size_t i;

	for (i = 0u; i < COUNT_OF(g_rate); i++) {
		kpnp_params *p;
		body o;
		uint32_t diag = 99u;
		kpnp_result r;

		TEST_CASE(g_rate[i].what);
		arena_fresh();
		p = plain(KPNP_FROM_SERVER);
		memset(&o, 0, sizeof o);
		offered_one(&o, 1u);
		if (g_rate[i].present) {
			num(&o, 3u, g_rate[i].sent);
		}
		r = hello_in(p, &o, &diag);
		TEST_CHECK(r == g_rate[i].want);
		if (r == KPNP_OK) {
			TEST_CHECK(kpnp_params_peer_limits(p)->rate.v == g_rate[i].read);
		} else {
			TEST_CHECK(diag == KPNP_DIAG_HELLO_BAD);
		}
	}
}

static const struct {
	const char *what;
	uint64_t id;
	uint64_t value;
	kpnp_result want;
} g_range[] = {
	{"mtu 575", 2u, 575u, KPNP_E_PROTOCOL},
	{"mtu 576", 2u, 576u, KPNP_OK},
	{"mtu 1392", 2u, 1392u, KPNP_OK},
	{"mtu 1393", 2u, 1393u, KPNP_E_PROTOCOL},
	{"window 4095", 4u, 4095u, KPNP_E_PROTOCOL},
	{"window 2^32 - 1", 4u, U32_MAX, KPNP_OK},
	{"window 2^32", 4u, U32_MAX + 1u, KPNP_E_PROTOCOL},
	{"max_message 4095", 5u, 4095u, KPNP_E_PROTOCOL},
	{"max_message 2^32", 5u, U32_MAX + 1u, KPNP_E_PROTOCOL},
	{"max_entities 0", 6u, 0u, KPNP_E_PROTOCOL},
	{"snap_usec 1000001", 12u, 1000001u, KPNP_E_PROTOCOL},
	{"history 15", 15u, 15u, KPNP_E_PROTOCOL},
	{"history 16", 15u, 16u, KPNP_OK},
	{"history 1025, read as 1024", 15u, 1025u, KPNP_OK},
	{"max_parts 255", 16u, 255u, KPNP_OK},
	{"max_parts 256, read as 255", 16u, 256u, KPNP_OK},
	{"max_classes 2^32, read as 2^32 - 1", 7u, U32_MAX + 1u, KPNP_OK},
	{"max_manifest 2^32, read as 2^32 - 1", 17u, U32_MAX + 1u, KPNP_OK},
	{"max_parts 0", 16u, 0u, KPNP_E_PROTOCOL},
	{"ack_delay 0", 18u, 0u, KPNP_OK},
	{"ack_delay 101", 18u, 101u, KPNP_E_PROTOCOL},
};

/* 4.5, REQ-HELLO-025: a client limit above its greatest is read as the greatest. */
static void hello_client_limit_clamped(void)
{
	kpnp_params *p;
	const kpnp_param_limits *l;
	body o;
	uint32_t diag = 99u;

	arena_fresh();
	p = plain(KPNP_FROM_SERVER);
	memset(&o, 0, sizeof o);
	offered_one(&o, 1u);
	num(&o, 15u, 1025u);
	num(&o, 16u, 4000u);
	num(&o, 7u, U32_MAX + 7u);
	num(&o, 17u, UINT64_C(1) << 40);
	TEST_CHECK(hello_in(p, &o, &diag) == KPNP_OK);
	l = kpnp_params_peer_limits(p);
	TEST_CHECK(l != NULL && l->history == 1024u && l->max_parts == 255u);
	TEST_CHECK(l != NULL && l->max_classes == U32_MAX && l->max_manifest == U32_MAX);
}

/* 4.5, REQ-HELLO-005, REQ-HELLO-022: a value outside its range closes the connection; one at a bound does not. */
static void hello_values_in_range(void)
{
	static const uint8_t not_shortest[] = {0x02u, 0x02u, 0x80u, 0x00u};
	kpnp_params *p;
	body o;
	uint32_t diag = 99u;
	size_t i;

	for (i = 0u; i < COUNT_OF(g_range); i++) {
		TEST_CASE(g_range[i].what);
		arena_fresh();
		p = plain(KPNP_FROM_SERVER);
		memset(&o, 0, sizeof o);
		offered_one(&o, 1u);
		num(&o, g_range[i].id, g_range[i].value);
		TEST_CHECK(hello_in(p, &o, &diag) == g_range[i].want);
		TEST_CHECK(diag == (g_range[i].want == KPNP_OK ? NO_DIAG : (uint32_t)KPNP_DIAG_HELLO_BAD));
	}
	TEST_CASE("a varint not in its shortest form");
	arena_fresh();
	p = plain(KPNP_FROM_SERVER);
	memset(&o, 0, sizeof o);
	offered_one(&o, 1u);
	put_bytes(&o, not_shortest, sizeof not_shortest);
	TEST_CHECK(hello_in(p, &o, &diag) == KPNP_E_PROTOCOL && diag == KPNP_DIAG_HELLO_BAD);
	TEST_CASE("a body over 4096 bytes");
	memset(&o, 0, sizeof o);
	offered_one(&o, 1u);
	put_varint(&o, 99u);
	put_varint(&o, 4100u);
	o.n += 4100u;
	TEST_CHECK(hello_in(p, &o, &diag) == KPNP_E_PROTOCOL && diag == KPNP_DIAG_HELLO_SIZE);
}

typedef enum fault_case {
	FC_OFFERED_TWICE, FC_EXT_CUT, FC_SOFTWARE_ZERO, FC_MTU, FC_BODY_CUT, FC_OVER_4096
} fault_case;

static const struct {
	const char *what;
	fault_case fc;
	uint32_t diag;
} g_fault[] = {
	{"offered twice", FC_OFFERED_TWICE, KPNP_DIAG_HELLO_OFFERED},
	{"an ext value cut short", FC_EXT_CUT, KPNP_DIAG_EXT_BAD},
	{"software with a zero byte", FC_SOFTWARE_ZERO, KPNP_DIAG_HELLO_BAD},
	{"mtu out of range", FC_MTU, KPNP_DIAG_HELLO_BAD},
	{"a body that ends inside a parameter", FC_BODY_CUT, KPNP_DIAG_HELLO_BAD},
	{"a body over 4096 bytes", FC_OVER_4096, KPNP_DIAG_HELLO_SIZE},
};

static void fault_body(body *o, fault_case fc)
{
	static const uint8_t zero_text[] = {13u, 3u, 'a', 0u, 'b'};
	static const uint8_t ext_cut[] = {10u, 2u, 0u, 5u};
	static const uint8_t cut[] = {2u, 3u, 0x90u};

	memset(o, 0, sizeof *o);
	offered_one(o, 1u);
	switch (fc) {
	case FC_OFFERED_TWICE: offered_one(o, 1u); break;
	case FC_EXT_CUT: put_bytes(o, ext_cut, sizeof ext_cut); break;
	case FC_SOFTWARE_ZERO: put_bytes(o, zero_text, sizeof zero_text); break;
	case FC_MTU: num(o, 2u, 575u); break;
	case FC_BODY_CUT: put_bytes(o, cut, sizeof cut); break;
	case FC_OVER_4096:
		put_varint(o, 99u);
		put_varint(o, 4100u);
		o->n += 4100u;
		break;
	}
}

/* 4.5, 4.7: a HELLO the reader refuses is reported by the parameter at fault: "offered" as KPNP_DIAG_HELLO_OFFERED,
   "ext" as KPNP_DIAG_EXT_BAD, any other, or a body that does not split into parameters, as KPNP_DIAG_HELLO_BAD; a
   body over 4096 bytes as KPNP_DIAG_HELLO_SIZE. Every one is a protocol error. */
static void hello_refusal_names_the_parameter(void)
{
	size_t i;

	for (i = 0u; i < COUNT_OF(g_fault); i++) {
		kpnp_params *p;
		body o;
		uint32_t diag = 99u;

		TEST_CASE(g_fault[i].what);
		arena_fresh();
		p = plain(KPNP_FROM_SERVER);
		fault_body(&o, g_fault[i].fc);
		TEST_CHECK(hello_in(p, &o, &diag) == KPNP_E_PROTOCOL);
		TEST_CHECK_(diag == g_fault[i].diag, "diag %u", (unsigned)diag);
		TEST_CHECK(kpnp_params_peer_limits(p) == NULL);
	}
}

/* 4.5: the peer's values as read, the milliseconds of "ack_delay" as microseconds, the software text copied, a
   value the peer's side does not send and every absent one at its default. */
static void peer_limits_as_read(void)
{
	kpnp_params *p;
	body o;
	uint32_t diag = 99u;
	const kpnp_param_limits *l;
	kpnp_param_limits d = limits_default();

	arena_fresh();
	p = plain(KPNP_FROM_CLIENT);
	TEST_CHECK(kpnp_params_peer_limits(p) == NULL);
	memset(&o, 0, sizeof o);
	offered_one(&o, 1u);
	num(&o, 2u, 1392u);
	num(&o, 4u, 100000u);
	num(&o, 5u, 8192u);
	num(&o, 6u, 5u);
	put_varint(&o, 13u);
	put_text(&o, "srv 2");
	num(&o, 18u, 100u);
	TEST_ASSERT(hello_in(p, &o, &diag) == KPNP_OK);
	memset(o.b, 'x', o.n);
	l = kpnp_params_peer_limits(p);
	TEST_ASSERT(l != NULL);
	TEST_CHECK(l->mtu == 1392u && l->window == 100000u && l->max_message == 8192u);
	TEST_CHECK(l->ack_delay.v == 100000u && l->rate.v == 25000u);
	TEST_CHECK(l->max_entities == d.max_entities && l->max_classes == d.max_classes && l->history == d.history);
	TEST_CHECK(l->max_table_bytes == d.max_table_bytes && l->max_manifest == d.max_manifest);
	TEST_CHECK(span_is(kpnp_params_peer_software(p), "srv 2"));
}

/* 4.5: a second HELLO is the caller's to refuse; the state answers KPNP_E_STATE. */
static void second_hello_refused(void)
{
	kpnp_params *p;
	body o;
	uint32_t diag = 99u;

	arena_fresh();
	p = plain(KPNP_FROM_CLIENT);
	hello_plain(p);
	memset(&o, 0, sizeof o);
	offered_one(&o, 1u);
	TEST_CHECK(hello_in(p, &o, &diag) == KPNP_E_STATE && diag == NO_DIAG);
}

/* An arena that cannot hold the peer's text: KPNP_E_NOMEM and nothing kept, so the HELLO can be read again. */
static void hello_out_of_memory(void)
{
	static uint8_t tiny[8];
	kpnp_arena tiny_arena;
	kpnp_params *p;
	body o;
	uint32_t diag = 99u;

	arena_fresh();
	p = plain(KPNP_FROM_CLIENT);
	memset(&o, 0, sizeof o);
	offered_one(&o, 1u);
	put_varint(&o, 13u);
	put_text(&o, "a software text that does not fit");
	TEST_CHECK(kpnp_params_on_hello(p, arena_of(&tiny_arena, tiny, sizeof tiny), span_of_body(&o), &diag) ==
	           KPNP_E_NOMEM);
	TEST_CHECK(kpnp_params_peer_limits(p) == NULL && kpnp_arena_used(&tiny_arena) == 0u);
	TEST_CHECK(hello_in(p, &o, &diag) == KPNP_OK);
}

/* ---- extensions (4.7) ---- */

static const kpnp_param_ext *active(const kpnp_params *p, size_t i)
{
	const kpnp_param_ext *e = kpnp_params_active_ext_at(p, i);

	TEST_ASSERT(e != NULL);
	return e;
}

static bool active_is(const kpnp_params *p, size_t i, const char *name, uint64_t base)
{
	const kpnp_param_ext *e = active(p, i);

	return kpnp_span_eq(kpnp_ext_name_span(&e->name), lit(name)) && e->base == base;
}

/* 4.5, 4.7, REQ-HELLO-008, REQ-EXT-005, REQ-EXT-008: the server keeps the extensions both have, in its own order,
   ignoring a client's name off the syntax and every client base; each that needs a block gets 64, 96, ..., and its
   HELLO lists those with its own bytes, while each active extension holds a copy of the client's bytes. */
static void server_intersects_extensions(void)
{
	kpnp_params *p;
	body o;
	uint32_t diag = 99u;
	uint8_t buf[512];
	size_t len = 0u;
	kpnp_hello h;

	arena_fresh();
	p = server_bch();
	memset(&o, 0, sizeof o);
	offered_one(&o, 1u);
	ext(&o, 0u, EXT_A, kpnp_span_of(NULL, 0u));
	ext(&o, 4242u, EXT_B, lit("client bytes"));
	ext(&o, 0u, "kp_bad", kpnp_span_of(NULL, 0u));
	ext(&o, 0u, HASHFETCH, kpnp_span_of(NULL, 0u));
	TEST_ASSERT(hello_in(p, &o, &diag) == KPNP_OK);
	memset(o.b, 'x', o.n);
	TEST_CHECK(kpnp_params_active_ext_count(p) == 2u);
	TEST_CHECK(active_is(p, 0u, EXT_B, 64u) && active(p, 0u)->needs_block);
	TEST_CHECK(span_is(active(p, 0u)->bytes, "client bytes"));
	TEST_CHECK(active_is(p, 1u, HASHFETCH, 0u) && !active(p, 1u)->needs_block && active(p, 1u)->bytes.n == 0u);
	TEST_CHECK(kpnp_params_active_ext_at(p, 2u) == NULL);
	TEST_ASSERT(kpnp_params_write_hello(p, kpnp_mspan_of(buf, sizeof buf), &len) == KPNP_OK);
	h = hello_back(kpnp_span_of(buf, len), KPNP_FROM_SERVER);
	TEST_ASSERT(h.ext_count == 2u);
	TEST_CHECK(span_is(ext_back(&h, 0u).name, EXT_B) && ext_back(&h, 0u).base == 64u);
	TEST_CHECK(ext_back(&h, 0u).bytes.n == 0u);
	TEST_CHECK(span_is(ext_back(&h, 1u).name, HASHFETCH) && ext_back(&h, 1u).base == 0u);
	TEST_CHECK(kpnp_span_eq(ext_back(&h, 1u).bytes, g_ext[2].bytes));

	TEST_CASE("two blocks, the server's order");
	arena_fresh();
	p = server_bch();
	memset(&o, 0, sizeof o);
	offered_one(&o, 1u);
	ext(&o, 0u, EXT_C, kpnp_span_of(NULL, 0u));
	ext(&o, 0u, EXT_B, kpnp_span_of(NULL, 0u));
	TEST_ASSERT(hello_in(p, &o, &diag) == KPNP_OK);
	TEST_CHECK(kpnp_params_active_ext_count(p) == 2u && active_is(p, 0u, EXT_B, 64u) && active_is(p, 1u, EXT_C, 96u));

	TEST_CASE("a client's name twice");
	arena_fresh();
	p = server_bch();
	ext(&o, 0u, EXT_B, kpnp_span_of(NULL, 0u));
	TEST_CHECK(hello_in(p, &o, &diag) == KPNP_E_PROTOCOL && diag == KPNP_DIAG_EXT_BAD);
	TEST_CHECK(kpnp_params_active_ext_count(p) == 0u);
}

static const struct {
	const char *what;
	const char *name[2];
	size_t name_len; /* of name[0] when it holds a zero byte; 0 for a C string */
	uint64_t base[2];
	size_t n;
	kpnp_result want;
	uint32_t diag;
} g_server_ext[] = {
	{"offered, with a block", {EXT_B}, 0u, {64u}, 1u, KPNP_OK, NO_DIAG},
	{"two blocks", {EXT_B, EXT_D}, 0u, {96u, 64u}, 2u, KPNP_OK, NO_DIAG},
	{"not offered", {EXT_A}, 0u, {64u}, 1u, KPNP_E_PROTOCOL, KPNP_DIAG_EXT_BAD},
	{"name off the syntax", {"kp_bad"}, 0u, {64u}, 1u, KPNP_E_PROTOCOL, KPNP_DIAG_EXT_BAD},
	{"zero byte in the name", {"KP_DRAFT_B\0E_1"}, 14u, {64u}, 1u, KPNP_E_PROTOCOL, KPNP_DIAG_EXT_BAD},
	{"base 0 for a block", {EXT_B}, 0u, {0u}, 1u, KPNP_E_PROTOCOL, KPNP_DIAG_EXT_BAD},
	{"same name twice", {EXT_B, EXT_B}, 0u, {64u, 96u}, 2u, KPNP_E_PROTOCOL, KPNP_DIAG_EXT_BAD},
	{"same base twice", {EXT_B, EXT_D}, 0u, {64u, 64u}, 2u, KPNP_E_PROTOCOL, KPNP_DIAG_EXT_BAD},
	{"base 48", {EXT_B}, 0u, {48u}, 1u, KPNP_E_PROTOCOL, KPNP_DIAG_EXT_BAD},
	{"base 32", {EXT_B}, 0u, {32u}, 1u, KPNP_E_PROTOCOL, KPNP_DIAG_EXT_BAD},
	{"no block: a valid base ignored", {HASHFETCH}, 0u, {64u}, 1u, KPNP_OK, NO_DIAG},
};

/* 4.7, REQ-EXT-006, -007, -009, -010, -011, REQ-HELLO-021: what the client accepts of the server's extensions. */
static void client_checks_server_extensions(void)
{
	size_t i;
	size_t k;

	for (i = 0u; i < COUNT_OF(g_server_ext); i++) {
		kpnp_params *p;
		body o;
		uint32_t diag = 99u;
		size_t used;
		kpnp_result r;

		TEST_CASE(g_server_ext[i].what);
		arena_fresh();
		p = client_bdh();
		memset(&o, 0, sizeof o);
		offered_one(&o, 1u);
		for (k = 0u; k < g_server_ext[i].n; k++) {
			const char *name = g_server_ext[i].name[k];
			size_t n = k == 0u && g_server_ext[i].name_len != 0u ? g_server_ext[i].name_len : strlen(name);
			kpnp_span bytes = strcmp(name, HASHFETCH) == 0 ? one_url("http://h/") : kpnp_span_of(NULL, 0u);

			ext_n(&o, g_server_ext[i].base[k], name, n, bytes);
		}
		used = kpnp_arena_used(&g_arena);
		r = hello_in(p, &o, &diag);
		TEST_CHECK(r == g_server_ext[i].want);
		TEST_CHECK(diag == g_server_ext[i].diag);
		if (r != KPNP_OK) {
			TEST_CHECK(kpnp_params_active_ext_count(p) == 0u && kpnp_arena_used(&g_arena) == used);
			continue;
		}
		TEST_CHECK(kpnp_params_active_ext_count(p) == g_server_ext[i].n);
		for (k = 0u; k < g_server_ext[i].n; k++) {
			uint64_t want = active(p, k)->needs_block ? g_server_ext[i].base[k] : 0u;

			TEST_CHECK(active_is(p, k, g_server_ext[i].name[k], want));
		}
	}
}

/* 4.7: a server whose arena holds the client's bytes of its first extension but not of its second: KPNP_E_NOMEM,
   nothing kept and the arena as it was; the same HELLO is then read whole, and the server's HELLO lists each
   extension with its own bytes, not the client's. */
static void server_hello_out_of_memory_part_way(void)
{
	static uint8_t room16[16];
	kpnp_params_config c = config(KPNP_FROM_SERVER, 1u);
	kpnp_arena room_arena;
	kpnp_params *p;
	body o;
	uint32_t diag = 99u;
	uint8_t buf[512];
	size_t len = 0u;
	kpnp_hello h;

	arena_fresh();
	g_ext[0] = ext_of(EXT_B, true, lit("own B"));
	g_ext[1] = ext_of(EXT_C, true, lit("own C"));
	c.ext = g_ext;
	c.ext_count = 2u;
	p = make(&c);
	memset(&o, 0, sizeof o);
	offered_one(&o, 1u);
	ext(&o, 0u, EXT_B, lit("client B 10"));
	ext(&o, 0u, EXT_C, lit("client C 10"));
	TEST_CHECK(kpnp_params_on_hello(p, arena_of(&room_arena, room16, sizeof room16), span_of_body(&o), &diag) ==
	           KPNP_E_NOMEM);
	TEST_CHECK(kpnp_arena_used(&room_arena) == 0u && diag == NO_DIAG);
	TEST_CHECK(kpnp_params_peer_limits(p) == NULL && kpnp_params_active_ext_count(p) == 0u);
	TEST_CHECK(kpnp_params_write_hello(p, kpnp_mspan_of(buf, sizeof buf), &len) == KPNP_E_STATE);

	TEST_ASSERT(hello_in(p, &o, &diag) == KPNP_OK);
	TEST_CHECK(kpnp_params_active_ext_count(p) == 2u && span_is(active(p, 1u)->bytes, "client C 10"));
	TEST_ASSERT(kpnp_params_write_hello(p, kpnp_mspan_of(buf, sizeof buf), &len) == KPNP_OK);
	h = hello_back(kpnp_span_of(buf, len), KPNP_FROM_SERVER);
	TEST_ASSERT(h.ext_count == 2u);
	TEST_CHECK(span_is(ext_back(&h, 0u).bytes, "own B") && ext_back(&h, 0u).base == 64u);
	TEST_CHECK(span_is(ext_back(&h, 1u).bytes, "own C") && ext_back(&h, 1u).base == 96u);
}

/* 4.7: a protocol error after an extension was accepted leaves none active, no URL, no peer limits and the arena as
   it was. */
static void failed_hello_keeps_nothing(void)
{
	kpnp_params *p;
	body o;
	uint32_t diag = 99u;
	size_t used;

	arena_fresh();
	p = client_bdh();
	memset(&o, 0, sizeof o);
	offered_one(&o, 1u);
	ext(&o, 64u, EXT_B, lit("some bytes"));
	ext(&o, 0u, HASHFETCH, one_url("http://h/"));
	ext(&o, 96u, EXT_A, kpnp_span_of(NULL, 0u));
	used = kpnp_arena_used(&g_arena);
	TEST_CHECK(hello_in(p, &o, &diag) == KPNP_E_PROTOCOL && diag == KPNP_DIAG_EXT_BAD);
	TEST_CHECK(kpnp_arena_used(&g_arena) == used);
	TEST_CHECK(kpnp_params_active_ext_count(p) == 0u && kpnp_params_http_url_count(p) == 0u);
	TEST_CHECK(kpnp_params_peer_limits(p) == NULL && !kpnp_params_ext_owns(p, 64u));
}

/* 4.7, REQ-EXT-002: a number belongs to an active extension only inside its block of 32. */
static void ext_owns_its_block(void)
{
	static const struct {
		uint64_t number;
		bool owned;
	} rows[] = {{0u, false}, {63u, false}, {64u, false}, {95u, false}, {96u, true}, {127u, true}, {128u, false}};
	kpnp_params *p;
	body o;
	uint32_t diag = 99u;
	size_t i;

	arena_fresh();
	p = client_bdh();
	TEST_CHECK(!kpnp_params_ext_owns(p, 96u));
	memset(&o, 0, sizeof o);
	offered_one(&o, 1u);
	ext(&o, 96u, EXT_B, kpnp_span_of(NULL, 0u));
	ext(&o, 0u, HASHFETCH, one_url("http://h/"));
	TEST_ASSERT(hello_in(p, &o, &diag) == KPNP_OK);
	for (i = 0u; i < COUNT_OF(rows); i++) {
		TEST_CHECK_(kpnp_params_ext_owns(p, rows[i].number) == rows[i].owned, "number %u",
			(unsigned)rows[i].number);
	}
}

/* 4.7, REQ-EXT-002: on a server with two extensions active, each owns its own block of 32 from the bases it gave. */
static void ext_owns_two_blocks_on_a_server(void)
{
	static const struct {
		uint64_t number;
		bool owned;
	} rows[] = {{63u, false}, {64u, true}, {95u, true}, {96u, true}, {127u, true}, {128u, false}};
	kpnp_params *p;
	body o;
	uint32_t diag = 99u;
	size_t i;

	arena_fresh();
	p = server_bch();
	memset(&o, 0, sizeof o);
	offered_one(&o, 1u);
	ext(&o, 0u, EXT_B, kpnp_span_of(NULL, 0u));
	ext(&o, 0u, EXT_C, kpnp_span_of(NULL, 0u));
	TEST_ASSERT(hello_in(p, &o, &diag) == KPNP_OK);
	for (i = 0u; i < COUNT_OF(rows); i++) {
		TEST_CHECK_(kpnp_params_ext_owns(p, rows[i].number) == rows[i].owned, "number %u",
			(unsigned)rows[i].number);
	}
}

/* ---- KP_DRAFT_HASHFETCH_1 (12.4) ---- */

static kpnp_result hashfetch_in(kpnp_params *p, kpnp_span bytes, uint32_t *diag)
{
	body o;

	memset(&o, 0, sizeof o);
	offered_one(&o, 1u);
	ext(&o, 0u, HASHFETCH, bytes);
	return hello_in(p, &o, diag);
}

typedef enum url_spoil { US_NONE, US_TRAILING, US_LONG, US_255, US_ZERO, US_EMPTY } url_spoil;

static const struct {
	const char *what;
	uint64_t count;
	size_t given;
	url_spoil spoil;
	kpnp_result want;
	size_t urls;
} g_url_count[] = {
	{"0 urls", 0u, 0u, US_NONE, KPNP_E_PROTOCOL, 0u},
	{"1 url", 1u, 1u, US_NONE, KPNP_OK, 1u},
	{"4 urls", 4u, 4u, US_NONE, KPNP_OK, 4u},
	{"5 urls", 5u, 5u, US_NONE, KPNP_E_PROTOCOL, 0u},
	{"count 2, one given", 2u, 1u, US_NONE, KPNP_E_PROTOCOL, 0u},
	{"a byte after the list", 1u, 1u, US_TRAILING, KPNP_E_PROTOCOL, 0u},
	{"a url of 256 bytes", 1u, 0u, US_LONG, KPNP_E_PROTOCOL, 0u},
	{"a url of 255 bytes", 1u, 0u, US_255, KPNP_OK, 1u},
	{"a url with a zero byte", 1u, 0u, US_ZERO, KPNP_E_PROTOCOL, 0u},
	{"no bytes", 0u, 0u, US_EMPTY, KPNP_E_PROTOCOL, 0u},
};

static void url_spoil_apply(body *o, url_spoil s)
{
	switch (s) {
	case US_NONE: break;
	case US_TRAILING: put_byte(o, 0u); break;
	case US_LONG:
		put_varint(o, 256u);
		memset(o->b + o->n, 'h', 256u);
		o->n += 256u;
		break;
	case US_255:
		put_varint(o, 255u);
		put_bytes(o, "http://h/", 9u);
		memset(o->b + o->n, 'a', 245u);
		o->n += 245u;
		put_byte(o, '/');
		break;
	case US_ZERO:
		put_varint(o, 10u);
		put_bytes(o, "http://h/", 9u);
		put_byte(o, 0u);
		break;
	case US_EMPTY: o->n = 0u; break;
	}
}

/* 12.4, REQ-HTTP-009 and REQ-HTTP-011: a count of base URLs outside 1 to 4, or bytes that do not hold the list
   (they end before the last URL does, or run on after it), close the connection. */
static void http_url_count(void)
{
	static const char *const five[] = {"http://a/", "http://b/", "http://c/", "http://d/", "http://e/"};
	size_t i;

	for (i = 0u; i < COUNT_OF(g_url_count); i++) {
		kpnp_params *p;
		uint32_t diag = 99u;

		TEST_CASE(g_url_count[i].what);
		arena_fresh();
		p = client_bdh();
		(void)url_list(&g_urls, g_url_count[i].count, five, g_url_count[i].given);
		url_spoil_apply(&g_urls, g_url_count[i].spoil);
		TEST_CHECK(hashfetch_in(p, span_of_body(&g_urls), &diag) == g_url_count[i].want);
		TEST_CHECK(diag == (g_url_count[i].want == KPNP_OK ? NO_DIAG : (uint32_t)KPNP_DIAG_HTTP_URLS));
		TEST_CHECK(kpnp_params_http_url_count(p) == g_url_count[i].urls);
		TEST_CHECK(g_url_count[i].want == KPNP_OK || kpnp_params_active_ext_count(p) == 0u);
	}
}

static const struct {
	const char *url;
	bool ok;
} g_url_form[] = {
	{"https://cdn.example/kp/", true}, {"http://h/", true}, {"http://h:8080/x/", true}, {"http://h/u@x/", true},
	{"http://", false}, {"http:///", false}, {"http://:80/", false}, {"http://u@h/", false},
	{"http://h/?q", false}, {"http://h/a?b/", false}, {"http://h/#f", false}, {"http://h/#f/", false},
	{"ftp://h/", false}, {"http://h", false}, {"HTTP://h/", false}, {"https:/h/", false},
};

/* 12.4, REQ-HTTP-001, REQ-HTTP-010: a base URL not of the form is ignored, by the test on its bytes; the others
   are kept in order. */
static void http_url_forms(void)
{
	static const char *const mixed[] = {"ftp://h/", "https://a/", "http://u@h/", "http://b/"};
	kpnp_params *p;
	uint32_t diag = 99u;
	size_t i;

	for (i = 0u; i < COUNT_OF(g_url_form); i++) {
		TEST_CASE(g_url_form[i].url);
		arena_fresh();
		p = client_bdh();
		TEST_CHECK(hashfetch_in(p, one_url(g_url_form[i].url), &diag) == KPNP_OK);
		TEST_CHECK(kpnp_params_http_url_count(p) == (g_url_form[i].ok ? 1u : 0u));
		TEST_CHECK(!g_url_form[i].ok || span_is(kpnp_params_http_url_at(p, 0u), g_url_form[i].url));
	}
	TEST_CASE("mixed list");
	arena_fresh();
	p = client_bdh();
	TEST_CHECK(hashfetch_in(p, url_list(&g_urls, 4u, mixed, 4u), &diag) == KPNP_OK);
	TEST_CHECK(kpnp_params_http_url_count(p) == 2u);
	TEST_CHECK(span_is(kpnp_params_http_url_at(p, 0u), "https://a/"));
	TEST_CHECK(span_is(kpnp_params_http_url_at(p, 1u), "http://b/"));
	TEST_CHECK(kpnp_params_http_url_at(p, 2u).n == 0u);
}

/* ---- PARAM (4.6) ---- */

static kpnp_result param_in(kpnp_params *p, const body *o, kpnp_param_update *u, uint32_t *diag)
{
	return kpnp_params_on_param(p, span_of_body(o), u, diag);
}

static const struct {
	uint64_t tick;
	uint64_t sent;
	kpnp_result want;
	uint64_t read;
} g_client_snap[] = {
	{0u, 50000u, KPNP_OK, 50000u},
	{TICK, 0u, KPNP_OK, TICK},
	{TICK, 1u, KPNP_OK, TICK},
	{TICK, TICK, KPNP_OK, TICK},
	{TICK, 150000u, KPNP_OK, 200000u},
	{TICK, 2000000u, KPNP_OK, 2000000u},
	{TICK, U32_MAX, KPNP_OK, UINT64_C(4295000000)},
	{TICK, U32_MAX + 1u, KPNP_E_PROTOCOL, 0u},
	{0u, U32_MAX + 1u, KPNP_E_PROTOCOL, 0u},
};

/* 4.6, REQ-PARAM-006, REQ-PARAM-009: the client reads the server's interval as whole ticks, the next above when it
   is zero or not whole, keeps it as sent before a LEVEL, and refuses one above 4294967295 as sent. */
static void client_reads_server_interval(void)
{
	size_t i;

	for (i = 0u; i < COUNT_OF(g_client_snap); i++) {
		kpnp_params *p;
		body o;
		uint32_t diag = 99u;
		kpnp_param_update u;
		kpnp_result r;

		TEST_CASE_("tick %u, sent %llu", (unsigned)g_client_snap[i].tick, (unsigned long long)g_client_snap[i].sent);
		arena_fresh();
		p = plain(KPNP_FROM_CLIENT);
		hello_plain(p);
		kpnp_params_on_level(p, kpnp_dur_of(g_client_snap[i].tick));
		memset(&o, 0, sizeof o);
		num(&o, 12u, g_client_snap[i].sent);
		r = param_in(p, &o, &u, &diag);
		TEST_CHECK(r == g_client_snap[i].want);
		if (r != KPNP_OK) {
			TEST_CHECK(diag == KPNP_DIAG_PARAM_BAD && !u.has_snap_interval);
			continue;
		}
		TEST_CHECK(u.has_snap_interval && !u.has_rate && u.snap_interval.v == g_client_snap[i].read);
		TEST_CHECK(kpnp_params_peer_limits(p)->snap_interval.v == g_client_snap[i].read);
	}
}

/* 4.6, REQ-PARAM-006: an interval kept as sent is rounded when a LEVEL gives the tick length, and again at the
   next level's. */
static void client_rounds_at_level(void)
{
	kpnp_params *p;
	body o;
	uint32_t diag = 99u;
	kpnp_param_update u;

	arena_fresh();
	p = plain(KPNP_FROM_CLIENT);
	hello_plain(p);
	memset(&o, 0, sizeof o);
	num(&o, 12u, 50000u);
	TEST_ASSERT(param_in(p, &o, &u, &diag) == KPNP_OK);
	TEST_CHECK(kpnp_params_peer_limits(p)->snap_interval.v == 50000u);
	kpnp_params_on_level(p, kpnp_dur_of(TICK));
	TEST_CHECK(kpnp_params_peer_limits(p)->snap_interval.v == TICK);
	kpnp_params_on_level(p, kpnp_dur_of(30000u));
	TEST_CHECK(kpnp_params_peer_limits(p)->snap_interval.v == 60000u);
	TEST_CHECK(!kpnp_params_snap_usec_due(p));
}

static const struct {
	kpnp_reg_from side;
	uint64_t sent;
	kpnp_result want;
	uint64_t read;
} g_param_rate[] = {
	{KPNP_FROM_CLIENT, 0u, KPNP_OK, 2500u},
	{KPNP_FROM_CLIENT, 2499u, KPNP_OK, 2500u},
	{KPNP_FROM_CLIENT, 50000u, KPNP_OK, 50000u},
	{KPNP_FROM_CLIENT, U32_MAX, KPNP_OK, U32_MAX},
	{KPNP_FROM_CLIENT, U32_MAX + 1u, KPNP_E_PROTOCOL, 0u},
	{KPNP_FROM_SERVER, 1u, KPNP_OK, 2500u},
	{KPNP_FROM_SERVER, U32_MAX + 1u, KPNP_E_PROTOCOL, 0u},
};

/* 4.6, 5.5, REQ-PARAM-010, REQ-RATE-010: a "rate" in a PARAM reads as in a HELLO and replaces the peer's rate. */
static void param_rate_replaces(void)
{
	size_t i;

	for (i = 0u; i < COUNT_OF(g_param_rate); i++) {
		kpnp_params *p;
		body o;
		uint32_t diag = 99u;
		kpnp_param_update u;
		kpnp_result r;

		TEST_CASE_("side %u, rate %llu", (unsigned)g_param_rate[i].side, (unsigned long long)g_param_rate[i].sent);
		arena_fresh();
		p = plain(g_param_rate[i].side);
		hello_plain(p);
		memset(&o, 0, sizeof o);
		num(&o, 3u, g_param_rate[i].sent);
		r = param_in(p, &o, &u, &diag);
		TEST_CHECK(r == g_param_rate[i].want);
		if (r == KPNP_OK) {
			TEST_CHECK(u.has_rate && u.rate.v == g_param_rate[i].read);
			TEST_CHECK(kpnp_params_peer_limits(p)->rate.v == g_param_rate[i].read);
		} else {
			TEST_CHECK(diag == KPNP_DIAG_PARAM_BAD && kpnp_params_peer_limits(p)->rate.v == 25000u);
		}
	}
}

typedef enum param_case {
	PC_UNKNOWN, PC_IGNORED, PC_RATE_TWICE, PC_UNKNOWN_TWICE, PC_4096, PC_4097, PC_SNAP_MAX, PC_SNAP_OVER,
	PC_NOT_SHORTEST, PC_CUT
} param_case;

static const struct {
	const char *what;
	param_case pc;
	kpnp_result want;
} g_param_body[] = {
	{"an unknown id", PC_UNKNOWN, KPNP_OK},
	{"ext and mtu ignored", PC_IGNORED, KPNP_OK},
	{"rate twice", PC_RATE_TWICE, KPNP_E_PROTOCOL},
	{"an unknown id twice", PC_UNKNOWN_TWICE, KPNP_E_PROTOCOL},
	{"4096 bytes", PC_4096, KPNP_OK},
	{"4097 bytes", PC_4097, KPNP_E_PROTOCOL},
	{"client snap_usec 1000000", PC_SNAP_MAX, KPNP_OK},
	{"client snap_usec 1000001", PC_SNAP_OVER, KPNP_E_PROTOCOL},
	{"a varint not shortest", PC_NOT_SHORTEST, KPNP_E_PROTOCOL},
	{"cut short", PC_CUT, KPNP_E_PROTOCOL},
};

/* An unknown parameter that makes a body of total bytes (id 1 byte, length 2 bytes). */
static void filler(body *o, size_t total)
{
	put_varint(o, 99u);
	put_varint(o, total - 3u);
	o->n += total - 3u;
}

static void param_body(body *o, param_case pc)
{
	static const uint8_t not_shortest[] = {0x03u, 0x02u, 0x80u, 0x00u};
	static const uint8_t cut[] = {0x03u, 0x03u, 0x01u};

	memset(o, 0, sizeof *o);
	switch (pc) {
	case PC_UNKNOWN: num(o, 99u, 1u); break;
	case PC_IGNORED: num(o, 10u, 0u); num(o, 2u, 1u); break;
	case PC_RATE_TWICE: num(o, 3u, 50000u); num(o, 3u, 50000u); break;
	case PC_UNKNOWN_TWICE: num(o, 99u, 1u); num(o, 99u, 2u); break;
	case PC_4096: filler(o, 4096u); break;
	case PC_4097: filler(o, 4097u); break;
	case PC_SNAP_MAX: num(o, 12u, 1000000u); break;
	case PC_SNAP_OVER: num(o, 12u, 1000001u); break;
	case PC_NOT_SHORTEST: put_bytes(o, not_shortest, sizeof not_shortest); break;
	case PC_CUT: put_bytes(o, cut, sizeof cut); break;
	}
}

/* 4.6, REQ-PARAM-002, REQ-PARAM-003, REQ-PARAM-008: other parameters are ignored, any id twice and a body over 4096
   bytes are refused, as is a client's "snap_usec" above one second. */
static void param_body_rules(void)
{
	kpnp_params *p;
	body o;
	uint32_t diag = 99u;
	kpnp_param_update u;
	size_t i;

	for (i = 0u; i < COUNT_OF(g_param_body); i++) {
		TEST_CASE(g_param_body[i].what);
		arena_fresh();
		p = plain(KPNP_FROM_SERVER);
		hello_plain(p);
		param_body(&o, g_param_body[i].pc);
		TEST_CHECK(param_in(p, &o, &u, &diag) == g_param_body[i].want);
		TEST_CHECK(diag == (g_param_body[i].want == KPNP_OK ? NO_DIAG : (uint32_t)KPNP_DIAG_PARAM_BAD));
		TEST_CHECK(!u.has_rate);
		TEST_CHECK(u.has_snap_interval == (g_param_body[i].pc == PC_SNAP_MAX));
	}
	TEST_CASE("before the peer's HELLO");
	arena_fresh();
	p = plain(KPNP_FROM_SERVER);
	param_body(&o, PC_SNAP_MAX);
	TEST_CHECK(param_in(p, &o, &u, &diag) == KPNP_E_STATE && diag == NO_DIAG);
}

/* A PARAM written by p: rate when rate_v is not NO_VALUE, snap_usec when snap_v is not. */
#define NO_VALUE UINT64_MAX

typedef struct param_buf {
	uint8_t b[64];
	size_t len;
} param_buf;

static kpnp_result param_out(kpnp_params *p, uint64_t rate_v, uint64_t snap_v, param_buf *out)
{
	kpnp_param_update u;

	memset(&u, 0, sizeof u);
	u.has_rate = rate_v != NO_VALUE;
	u.rate = kpnp_rate_of(rate_v);
	u.has_snap_interval = snap_v != NO_VALUE;
	u.snap_interval = kpnp_dur_of(snap_v);
	out->len = 7u;
	return kpnp_params_write_param(p, &u, kpnp_mspan_of(out->b, sizeof out->b), &out->len);
}

static const struct {
	uint64_t tick;
	uint64_t value;
	kpnp_result want;
} g_server_snap[] = {
	{0u, TICK, KPNP_E_STATE},
	{TICK, 0u, KPNP_E_INVALID},
	{TICK, 150000u, KPNP_E_INVALID},
	{TICK, 200000u, KPNP_OK},
	{TICK, 2000000u, KPNP_OK},
	{1u, U32_MAX, KPNP_OK},
	{1u, U32_MAX + 1u, KPNP_E_INVALID},
};

/* 4.6, REQ-PARAM-001: the server's interval is a whole number of ticks of the level, not zero, at most 4294967295,
   and only once a level gives the tick length. */
static void server_interval_whole_ticks(void)
{
	size_t i;

	for (i = 0u; i < COUNT_OF(g_server_snap); i++) {
		kpnp_params *p;
		param_buf buf;
		kpnp_param m;
		kpnp_result r;

		TEST_CASE_("tick %u, value %llu", (unsigned)g_server_snap[i].tick, (unsigned long long)g_server_snap[i].value);
		arena_fresh();
		p = plain(KPNP_FROM_SERVER);
		kpnp_params_on_level(p, kpnp_dur_of(g_server_snap[i].tick));
		r = param_out(p, NO_VALUE, g_server_snap[i].value, &buf);
		TEST_CHECK(r == g_server_snap[i].want);
		if (r != KPNP_OK) {
			TEST_CHECK(buf.len == 0u);
			continue;
		}
		memset(&m, 0, sizeof m);
		m.size = (uint32_t)sizeof m;
		TEST_CHECK(kpnp_param_read(kpnp_span_of(buf.b, buf.len), KPNP_FROM_SERVER, &m) == KPNP_OK);
		TEST_CHECK(m.present == (UINT64_C(1) << 12) && m.snap_usec == g_server_snap[i].value);
	}
}

/* 4.6, REQ-PARAM-001: the tick length is the one the latest level gave: after a level of 50 ms, 75 ms is refused and
   100 ms taken; after one of 100 ms, 50 ms is refused. */
static void server_interval_follows_the_level(void)
{
	kpnp_params *p;
	param_buf buf;

	arena_fresh();
	p = plain(KPNP_FROM_SERVER);
	kpnp_params_on_level(p, kpnp_dur_of(50000u));
	TEST_CHECK(param_out(p, NO_VALUE, 75000u, &buf) == KPNP_E_INVALID);
	TEST_CHECK(param_out(p, NO_VALUE, TICK, &buf) == KPNP_OK);
	kpnp_params_on_level(p, kpnp_dur_of(TICK));
	TEST_CHECK(param_out(p, NO_VALUE, 50000u, &buf) == KPNP_E_INVALID && buf.len == 0u);
	TEST_CHECK(param_out(p, NO_VALUE, 2u * TICK, &buf) == KPNP_OK);
}

/* 4.6, REQ-PARAM-004: the server's interval is due at its first level and when the tick length changes, and no
   longer once a PARAM with "snap_usec" is written; a client's never is. */
static void snap_due_tracking(void)
{
	kpnp_params *p;
	param_buf buf;

	arena_fresh();
	p = plain(KPNP_FROM_SERVER);
	TEST_CHECK(!kpnp_params_snap_usec_due(p));
	kpnp_params_on_level(p, kpnp_dur_of(0u));
	TEST_CHECK(!kpnp_params_snap_usec_due(p));
	kpnp_params_on_level(p, kpnp_dur_of(TICK));
	TEST_CHECK(kpnp_params_snap_usec_due(p));
	TEST_ASSERT(param_out(p, NO_VALUE, TICK, &buf) == KPNP_OK);
	TEST_CHECK(!kpnp_params_snap_usec_due(p));
	kpnp_params_on_level(p, kpnp_dur_of(TICK));
	TEST_CHECK(!kpnp_params_snap_usec_due(p));
	kpnp_params_on_level(p, kpnp_dur_of(50000u));
	TEST_CHECK(kpnp_params_snap_usec_due(p));
	TEST_ASSERT(param_out(p, 50000u, NO_VALUE, &buf) == KPNP_OK);
	TEST_CHECK(kpnp_params_snap_usec_due(p));
	TEST_ASSERT(param_out(p, NO_VALUE, TICK, &buf) == KPNP_OK);
	TEST_CHECK(!kpnp_params_snap_usec_due(p));

	p = plain(KPNP_FROM_CLIENT);
	kpnp_params_on_level(p, kpnp_dur_of(TICK));
	TEST_CHECK(!kpnp_params_snap_usec_due(p));
}

/* 4.6, A.2: the client's PARAM of rate 50000 and snap_usec 50000 is A.2's body, with no level needed; a change with
   nothing in it, or a value its reader would refuse, is not written. */
static void client_param_out(void)
{
	static const uint8_t a2_param[] = {0x03u, 0x03u, 0xD0u, 0x86u, 0x03u, 0x0Cu, 0x03u, 0xD0u, 0x86u, 0x03u};
	kpnp_params *p;
	param_buf buf;

	arena_fresh();
	p = plain(KPNP_FROM_CLIENT);
	TEST_ASSERT(param_out(p, 50000u, 50000u, &buf) == KPNP_OK);
	TEST_CHECK(buf.len == sizeof a2_param && memcmp(buf.b, a2_param, buf.len) == 0);
	TEST_CHECK(param_out(p, NO_VALUE, NO_VALUE, &buf) == KPNP_E_INVALID && buf.len == 0u);
	TEST_CHECK(param_out(p, NO_VALUE, 1000001u, &buf) == KPNP_E_INVALID);
	TEST_CHECK(param_out(p, U32_MAX + 1u, NO_VALUE, &buf) == KPNP_E_INVALID);
}

/* ---- arguments ---- */

static void null_arguments(void)
{
	kpnp_params_config c = config(KPNP_FROM_CLIENT, 1u);
	kpnp_params *p = NULL;
	kpnp_param_update u;
	uint8_t buf[8] = {0};
	size_t len;
	uint32_t diag;

	arena_fresh();
	memset(&u, 0, sizeof u);
	u.has_rate = true;
	TEST_CHECK(kpnp_params_create(NULL, &c, &p) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_params_create(&g_arena, NULL, &p) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_params_create(&g_arena, &c, NULL) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_params_write_hello(NULL, kpnp_mspan_of(buf, sizeof buf), &len) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_params_on_hello(NULL, &g_arena, kpnp_span_of(buf, 1u), &diag) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_params_on_param(NULL, kpnp_span_of(buf, 1u), &u, &diag) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_params_write_param(NULL, &u, kpnp_mspan_of(buf, sizeof buf), &len) == KPNP_E_INVALID);
	p = plain(KPNP_FROM_CLIENT);
	TEST_CHECK(kpnp_params_write_hello(p, kpnp_mspan_of(buf, sizeof buf), NULL) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_params_on_hello(p, NULL, kpnp_span_of(buf, 1u), &diag) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_params_on_hello(p, &g_arena, kpnp_span_of(NULL, 1u), &diag) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_params_on_hello(p, &g_arena, kpnp_span_of(buf, 1u), NULL) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_params_on_param(p, kpnp_span_of(buf, 1u), NULL, &diag) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_params_write_param(p, NULL, kpnp_mspan_of(buf, sizeof buf), &len) == KPNP_E_INVALID);
	kpnp_params_on_level(NULL, kpnp_dur_of(TICK));
	TEST_CHECK(kpnp_params_peer_limits(NULL) == NULL && kpnp_params_peer_software(NULL).n == 0u);
	TEST_CHECK(kpnp_params_active_ext_count(NULL) == 0u && kpnp_params_active_ext_at(NULL, 0u) == NULL);
	TEST_CHECK(!kpnp_params_ext_owns(NULL, 64u) && !kpnp_params_snap_usec_due(NULL));
	TEST_CHECK(kpnp_params_http_url_count(NULL) == 0u && kpnp_params_http_url_at(NULL, 0u).n == 0u);
}

TEST_LIST = {
	{"create_refuses_bad_config", create_refuses_bad_config},
	{"create_accepts_good_config", create_accepts_good_config},
	{"create_out_of_memory", create_out_of_memory},
	{"create_32_extensions", create_32_extensions},
	{"params_need_bounds", params_need_bounds},
	{"config_check_whole_hello", config_check_whole_hello},
	{"client_hello_lists_its_offer", client_hello_lists_its_offer},
	{"server_hello_follows_the_client", server_hello_follows_the_client},
	{"offered_must_match", offered_must_match},
	{"hello_rate_floor", hello_rate_floor},
	{"hello_values_in_range", hello_values_in_range},
	{"hello_client_limit_clamped", hello_client_limit_clamped},
	{"config_check_client_bound", config_check_client_bound},
	{"hello_refusal_names_the_parameter", hello_refusal_names_the_parameter},
	{"peer_limits_as_read", peer_limits_as_read},
	{"second_hello_refused", second_hello_refused},
	{"hello_out_of_memory", hello_out_of_memory},
	{"server_intersects_extensions", server_intersects_extensions},
	{"client_checks_server_extensions", client_checks_server_extensions},
	{"server_hello_out_of_memory_part_way", server_hello_out_of_memory_part_way},
	{"failed_hello_keeps_nothing", failed_hello_keeps_nothing},
	{"ext_owns_its_block", ext_owns_its_block},
	{"ext_owns_two_blocks_on_a_server", ext_owns_two_blocks_on_a_server},
	{"http_url_count", http_url_count},
	{"http_url_forms", http_url_forms},
	{"client_reads_server_interval", client_reads_server_interval},
	{"client_rounds_at_level", client_rounds_at_level},
	{"param_rate_replaces", param_rate_replaces},
	{"param_body_rules", param_body_rules},
	{"server_interval_whole_ticks", server_interval_whole_ticks},
	{"server_interval_follows_the_level", server_interval_follows_the_level},
	{"snap_due_tracking", snap_due_tracking},
	{"client_param_out", client_param_out},
	{"null_arguments", null_arguments},
	{NULL, NULL}
};
