/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.api_files: the manifest and the file calls (12) through the public interface alone: kpnp_server_manifest,
   kpnp_server_file_bytes, kpnp_server_file_fail, kpnp_client_file_answer, kpnp_client_file_bytes,
   kpnp_client_file_done and kpnp_client_file_fail. The arguments each refuses before it looks at its object (NULL, an
   id or a serial of none, a value out of range, a size member, a pad) are checked on objects that are no objects; the
   results a call that passes those checks gives are checked on a real server and a real client, one scenario at a
   time, each with its want below. What the calls do with a connection is unit.endpoint_files's. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "api_test.h"
#include "kpnp/kpnp.h"
#include "kpnp/ports.h"

#define POOL_BYTES ((size_t)1u << 23)

/* The result of a call whose arguments pass every check, in each scenario. Each is the library's result for it; the
   stub's, API_PASSED, until the call does more. */
#define WANT_MANIFEST_NO_LEVEL API_PASSED         /* a server before kpnp_server_level_begin */
#define WANT_MANIFEST_LEVEL API_PASSED            /* a server whose level is begun */
#define WANT_SERVER_FILE_NO_CONN API_PASSED       /* a server's file call for a connection it does not have */
#define WANT_CLIENT_FILE_BEFORE_CONN API_PASSED   /* a client's file call before KPNP_CEV_CONNECTED */

/* With member `member` of obj set to `bad` the call gives `err`; the member is as it was afterwards, and the call is
   not made again (the object it is given need not be one). */
#define REFUSES(obj, member, bad, call, err)\
	do {\
		unsigned char keep_[sizeof((obj).member)];\
		memcpy(keep_, &(obj).member, sizeof keep_);\
		(obj).member = (bad);\
		TEST_CHECK_((call) == (err), "%s.%s = %s: %s", #obj, #member, #bad, #call);\
		memcpy(&(obj).member, keep_, sizeof keep_);\
	} while (0)

/* With the size of obj 0 and one more than it is, the call refuses it; the size is as it was afterwards. */
#define REFUSES_SIZE(obj, call)\
	do {\
		uint32_t keep_ = (obj).size;\
		(obj).size = 0u;\
		TEST_CHECK_((call) == KPNP_E_STRUCT_SIZE, "size 0 of %s: %s", #obj, #call);\
		(obj).size = keep_ + 1u;\
		TEST_CHECK_((call) == KPNP_E_STRUCT_SIZE, "size + 1 of %s: %s", #obj, #call);\
		(obj).size = keep_;\
	} while (0)

static const kpnp_conn_id C0 = {0u};
static const kpnp_conn_id C1 = {1u};

/* A pool the real objects take their memory from; it starts again with each object, and nothing is given back. */
static uint8_t g_pool[POOL_BYTES];
static size_t g_used;
static uint8_t g_draw;

static void *pool_take(void *ctx, size_t bytes, size_t align)
{
	uintptr_t base = (uintptr_t)g_pool;
	uintptr_t at = (base + g_used + (uintptr_t)align - 1u) & ~((uintptr_t)align - 1u);

	(void)ctx;
	if (bytes > POOL_BYTES || at - base > POOL_BYTES - bytes) {
		return NULL;
	}
	g_used = (size_t)(at - base) + bytes;
	return g_pool + (at - base);
}

static void pool_give(void *ctx, void *p, size_t bytes)
{
	(void)ctx;
	(void)p;
	(void)bytes;
}

static kpnp_result draw(void *ctx, kpnp_mspan out)
{
	size_t i;

	(void)ctx;
	for (i = 0u; i < out.n; i++) {
		out.p[i] = ++g_draw;
	}
	return KPNP_OK;
}

static kpnp_allocator g_alloc;
static kpnp_random g_rnd;
static kpnp_limits g_limits;
static kpnp_proto_ver g_ver;

static void init_ports(void)
{
	memset(&g_alloc, 0, sizeof g_alloc);
	g_alloc.size = SZ(g_alloc);
	g_alloc.allocate = pool_take;
	g_alloc.release = pool_give;
	memset(&g_rnd, 0, sizeof g_rnd);
	g_rnd.size = SZ(g_rnd);
	g_rnd.fill = draw;
	memset(&g_limits, 0, sizeof g_limits);
	g_limits.size = SZ(g_limits);
	g_limits.mtu = 1200u;
	g_limits.rate = kpnp_rate_of(25000u);
	g_limits.window = 65536u;
	g_limits.max_message = 65536u;
	g_limits.max_table_bytes = 65536u;
	g_limits.max_manifest = 4096u;
	g_limits.max_entities = 2048u;
	g_limits.max_classes = 256u;
	g_limits.max_tables = 64u;
	g_limits.max_table_entries = 65536u;
	g_limits.ack_delay = kpnp_dur_of_ms(25u);
	g_limits.history = 32u;
	g_limits.max_parts = 32u;
	g_ver = kpnp_proto_ver_of(1u);
	g_used = 0u;
}

/* A real server over the pool, with no level begun. A server states the limits both sides send and its own caps, not
   the ones that bound what a client holds. */
static kpnp_server *real_server(void)
{
	kpnp_server_config c;
	kpnp_server *s = NULL;

	init_ports();
	g_limits.max_entities = g_limits.max_classes = g_limits.max_tables = g_limits.max_table_entries = 0u;
	g_limits.history = g_limits.max_parts = 0u;
	memset(&c, 0, sizeof c);
	c.size = SZ(c);
	c.limits = &g_limits;
	c.alloc = &g_alloc;
	c.random = &g_rnd;
	c.max_connections = 1u;
	c.level_arena_budget = 1048576u;
	TEST_ASSERT(kpnp_server_create(&c, &s) == KPNP_OK);
	return s;
}

/* A real client over the pool, as created: no connect word given, no connection. */
static kpnp_client *real_client(void)
{
	kpnp_client_config c;
	kpnp_client *cl = NULL;

	init_ports();
	memset(&c, 0, sizeof c);
	c.size = SZ(c);
	c.limits = &g_limits;
	c.alloc = &g_alloc;
	c.random = &g_rnd;
	c.level_arena_budget = 1048576u;
	c.versions = &g_ver;
	c.version_count = 1u;
	TEST_ASSERT(kpnp_client_create(&c, &cl) == KPNP_OK);
	return cl;
}

static kpnp_level_desc level_desc(void)
{
	kpnp_level_desc d;

	memset(&d, 0, sizeof d);
	d.size = SZ(d);
	d.flags = KPNP_LEVEL_DEMO | KPNP_LEVEL_OPEN;
	d.tick_len = kpnp_dur_of(100000u);
	d.game = "main";
	d.map = "test";
	d.title = "Test";
	d.movement = "kp.pmove";
	return d;
}

/* The values the calls are given: two entries, a file reference, a chunk and an answer, each with its size member
   set and its serial that of the first level. */
typedef struct values {
	kpnp_manifest_entry mentry[2];
	kpnp_file_ref fref;
	kpnp_file_chunk chunk;
	kpnp_file_answer fans;
	uint8_t bytes[8];
} values;

static void init_values(values *v)
{
	size_t i;

	memset(v, 0, sizeof *v);
	for (i = 0u; i < 2u; i++) {
		v->mentry[i].size = SZ(v->mentry[i]);
		v->mentry[i].path = i == 0u ? "maps/test.bsp" : "pics/test.tga";
		v->mentry[i].flags = i == 0u ? KPNP_MANIFEST_NEEDED | KPNP_MANIFEST_IN_BAND : KPNP_MANIFEST_IN_BAND;
	}
	v->fref.size = SZ(v->fref);
	v->fref.serial = kpnp_level_serial_of(1u);
	v->chunk.size = SZ(v->chunk);
	v->chunk.serial = kpnp_level_serial_of(1u);
	v->chunk.data = kpnp_span_of(v->bytes, 4u);
	v->fans.size = SZ(v->fans);
	v->fans.serial = kpnp_level_serial_of(1u);
	v->fans.answer = KPNP_FILE_FETCH;
	v->fans.from = kpnp_file_off_of(100u);
}

/* kpnp/kpnp.h, Failure: an argument a call refuses is KPNP_E_INVALID or KPNP_E_STRUCT_SIZE before the object is read,
   so an object that is no object serves; the pads are the caller's to zero. */
static void arguments_refused_first(void)
{
	values v;
	kpnp_server *s = api_server();
	kpnp_client *c = api_client();
	const char *keep;

	init_values(&v);
	EXPECT(kpnp_server_manifest(NULL, v.mentry, 2u), KPNP_E_INVALID);
	EXPECT(kpnp_server_manifest(s, NULL, 1u), KPNP_E_INVALID);
	keep = v.mentry[1].path;
	v.mentry[1].path = NULL;
	EXPECT(kpnp_server_manifest(s, v.mentry, 2u), KPNP_E_INVALID);
	v.mentry[1].path = keep;
	REFUSES(v.mentry[1], pad, 1u, kpnp_server_manifest(s, v.mentry, 2u), KPNP_E_INVALID);
	REFUSES(v.mentry[1], pad_end, 1u, kpnp_server_manifest(s, v.mentry, 2u), KPNP_E_INVALID);
	REFUSES_SIZE(v.mentry[1], kpnp_server_manifest(s, v.mentry, 2u));
	EXPECT(kpnp_server_file_bytes(NULL, C1, &v.chunk), KPNP_E_INVALID);
	EXPECT(kpnp_server_file_bytes(s, C1, NULL), KPNP_E_INVALID);
	EXPECT(kpnp_server_file_bytes(s, C0, &v.chunk), KPNP_E_INVALID);
	REFUSES(v.chunk, serial, kpnp_level_serial_of(0u), kpnp_server_file_bytes(s, C1, &v.chunk), KPNP_E_INVALID);
	REFUSES_SIZE(v.chunk, kpnp_server_file_bytes(s, C1, &v.chunk));
	EXPECT(kpnp_server_file_fail(NULL, C1, &v.fref), KPNP_E_INVALID);
	EXPECT(kpnp_server_file_fail(s, C1, NULL), KPNP_E_INVALID);
	EXPECT(kpnp_server_file_fail(s, C0, &v.fref), KPNP_E_INVALID);
	REFUSES(v.fref, serial, kpnp_level_serial_of(0u), kpnp_server_file_fail(s, C1, &v.fref), KPNP_E_INVALID);
	REFUSES_SIZE(v.fref, kpnp_server_file_fail(s, C1, &v.fref));
	EXPECT(kpnp_client_file_answer(NULL, &v.fans), KPNP_E_INVALID);
	EXPECT(kpnp_client_file_answer(c, NULL), KPNP_E_INVALID);
	REFUSES(v.fans, answer, 0u, kpnp_client_file_answer(c, &v.fans), KPNP_E_INVALID);
	REFUSES(v.fans, answer, KPNP_FILE_SKIP + 1u, kpnp_client_file_answer(c, &v.fans), KPNP_E_INVALID);
	REFUSES(v.fans, answer, KPNP_FILE_HAVE, kpnp_client_file_answer(c, &v.fans), KPNP_E_INVALID); /* an offset with HAVE */
	REFUSES(v.fans, serial, kpnp_level_serial_of(0u), kpnp_client_file_answer(c, &v.fans), KPNP_E_INVALID);
	REFUSES(v.fans, pad, 1u, kpnp_client_file_answer(c, &v.fans), KPNP_E_INVALID);
	REFUSES_SIZE(v.fans, kpnp_client_file_answer(c, &v.fans));
	EXPECT(kpnp_client_file_bytes(NULL, &v.chunk), KPNP_E_INVALID);
	EXPECT(kpnp_client_file_bytes(c, NULL), KPNP_E_INVALID);
	REFUSES_SIZE(v.chunk, kpnp_client_file_bytes(c, &v.chunk));
	EXPECT(kpnp_client_file_done(NULL, &v.fref), KPNP_E_INVALID);
	EXPECT(kpnp_client_file_done(c, NULL), KPNP_E_INVALID);
	REFUSES(v.fref, serial, kpnp_level_serial_of(0u), kpnp_client_file_done(c, &v.fref), KPNP_E_INVALID);
	EXPECT(kpnp_client_file_fail(NULL, &v.fref), KPNP_E_INVALID);
	EXPECT(kpnp_client_file_fail(c, NULL), KPNP_E_INVALID);
}

/* 12.1, kpnp/kpnp.h, kpnp_server_manifest: on a real server, before a level is begun and after. The entries that
   pass the checks give the scenario's result, and a refused one leaves nothing behind that changes it. */
static void manifest_scenarios(void)
{
	values v;
	kpnp_level_desc d = level_desc();
	kpnp_server *s = real_server();

	init_values(&v);
	EXPECT(kpnp_server_manifest(s, v.mentry, 2u), WANT_MANIFEST_NO_LEVEL);
	EXPECT(kpnp_server_manifest(s, NULL, 0u), WANT_MANIFEST_NO_LEVEL);
	EXPECT(kpnp_server_level_begin(s, &d), KPNP_OK);
	EXPECT(kpnp_server_manifest(s, v.mentry, 2u), WANT_MANIFEST_LEVEL);
	EXPECT(kpnp_server_manifest(s, NULL, 0u), WANT_MANIFEST_LEVEL);
	BAD_VALUE_CHECK(v.mentry[1], path, NULL, kpnp_server_manifest(s, v.mentry, 2u), WANT_MANIFEST_LEVEL);
	BAD_VALUE_CHECK(v.mentry[1], pad, 1u, kpnp_server_manifest(s, v.mentry, 2u), WANT_MANIFEST_LEVEL);
	BAD_VALUE_CHECK(v.mentry[1], pad_end, 1u, kpnp_server_manifest(s, v.mentry, 2u), WANT_MANIFEST_LEVEL);
	SIZE_CHECK(v.mentry[1], kpnp_server_manifest(s, v.mentry, 2u), WANT_MANIFEST_LEVEL);
	kpnp_server_destroy(s);
}

/* 12.3: the server's file calls for a connection it does not have. */
static void server_file_calls_no_connection(void)
{
	values v;
	kpnp_server *s = real_server();

	init_values(&v);
	EXPECT(kpnp_server_file_bytes(s, C1, &v.chunk), WANT_SERVER_FILE_NO_CONN);
	EXPECT(kpnp_server_file_fail(s, C1, &v.fref), WANT_SERVER_FILE_NO_CONN);
	EXPECT(kpnp_server_file_bytes(s, C0, &v.chunk), KPNP_E_INVALID);
	EXPECT(kpnp_server_file_fail(s, C0, &v.fref), KPNP_E_INVALID);
	BAD_VALUE_CHECK(v.chunk, serial, kpnp_level_serial_of(0u), kpnp_server_file_bytes(s, C1, &v.chunk),
	                WANT_SERVER_FILE_NO_CONN);
	BAD_VALUE_CHECK(v.fref, serial, kpnp_level_serial_of(0u), kpnp_server_file_fail(s, C1, &v.fref),
	                WANT_SERVER_FILE_NO_CONN);
	SIZE_CHECK(v.chunk, kpnp_server_file_bytes(s, C1, &v.chunk), WANT_SERVER_FILE_NO_CONN);
	SIZE_CHECK(v.fref, kpnp_server_file_fail(s, C1, &v.fref), WANT_SERVER_FILE_NO_CONN);
	kpnp_server_destroy(s);
}

/* 12.2, 12.4: the client's file calls before it is connected: the answers of the list, an offset only with a fetch,
   and a serial. */
static void client_file_calls_before_connection(void)
{
	values v;
	kpnp_client *c = real_client();

	init_values(&v);
	v.fans.from = kpnp_file_off_of(0u);
	EXPECT(kpnp_client_file_answer(c, &v.fans), WANT_CLIENT_FILE_BEFORE_CONN); /* a fetch from the start */
	v.fans.answer = KPNP_FILE_SKIP;
	EXPECT(kpnp_client_file_answer(c, &v.fans), WANT_CLIENT_FILE_BEFORE_CONN);
	v.fans.answer = KPNP_FILE_HAVE;
	EXPECT(kpnp_client_file_answer(c, &v.fans), WANT_CLIENT_FILE_BEFORE_CONN);
	v.fans.answer = KPNP_FILE_FETCH;
	v.fans.from = kpnp_file_off_of(100u);
	EXPECT(kpnp_client_file_answer(c, &v.fans), WANT_CLIENT_FILE_BEFORE_CONN);
	BAD_VALUE_CHECK(v.fans, answer, 0u, kpnp_client_file_answer(c, &v.fans), WANT_CLIENT_FILE_BEFORE_CONN);
	BAD_VALUE_CHECK(v.fans, serial, kpnp_level_serial_of(0u), kpnp_client_file_answer(c, &v.fans),
	                WANT_CLIENT_FILE_BEFORE_CONN);
	BAD_VALUE_CHECK(v.fans, pad, 1u, kpnp_client_file_answer(c, &v.fans), WANT_CLIENT_FILE_BEFORE_CONN);
	SIZE_CHECK(v.fans, kpnp_client_file_answer(c, &v.fans), WANT_CLIENT_FILE_BEFORE_CONN);
	EXPECT(kpnp_client_file_bytes(c, &v.chunk), WANT_CLIENT_FILE_BEFORE_CONN);
	SIZE_CHECK(v.chunk, kpnp_client_file_bytes(c, &v.chunk), WANT_CLIENT_FILE_BEFORE_CONN);
	EXPECT(kpnp_client_file_done(c, &v.fref), WANT_CLIENT_FILE_BEFORE_CONN);
	BAD_VALUE_CHECK(v.fref, serial, kpnp_level_serial_of(0u), kpnp_client_file_done(c, &v.fref),
	                WANT_CLIENT_FILE_BEFORE_CONN);
	EXPECT(kpnp_client_file_fail(c, &v.fref), WANT_CLIENT_FILE_BEFORE_CONN);
	kpnp_client_destroy(c);
}

TEST_LIST = {
	{"arguments_refused_first", arguments_refused_first},
	{"manifest_scenarios", manifest_scenarios},
	{"server_file_calls_no_connection", server_file_calls_no_connection},
	{"client_file_calls_before_connection", client_file_calls_before_connection},
	{NULL, NULL}
};
