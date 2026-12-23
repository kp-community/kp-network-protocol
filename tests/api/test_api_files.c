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
#include <stdio.h>
#include <string.h>

#include "acutest.h"
#include "api_test.h"
#include "kpnp/kpnp.h"
#include "kpnp/ports.h"

#define POOL_BYTES ((size_t)1u << 23)

/* The result of a call whose arguments pass every check, in each scenario. */
#define WANT_MANIFEST_NO_LEVEL KPNP_E_STATE        /* a server before kpnp_server_level_begin */
#define WANT_MANIFEST_LEVEL KPNP_OK                /* a server whose level is begun, entries not yet given */
#define WANT_SERVER_FILE_NO_CONN KPNP_E_CLOSED     /* a server's file call for a connection it does not have */
#define WANT_CLIENT_FILE_BEFORE_CONN KPNP_E_STATE  /* a client's file call before KPNP_CEV_CONNECTED */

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

/* A real server over the pool, with no level begun, its level arena budget (0: max_table_bytes + max_manifest, as
   given, and 8192, a little above the room of the table values of tables of a few bytes, kpnp/kpnp.h). A server
   states the limits both sides send and its own caps, not the ones that bound what a client holds. */
static kpnp_server *server_with(size_t level_budget, uint64_t max_table_bytes, uint64_t max_manifest)
{
	kpnp_server_config c;
	kpnp_server *s = NULL;

	init_ports();
	g_limits.max_entities = g_limits.max_classes = g_limits.max_tables = g_limits.max_table_entries = 0u;
	g_limits.history = g_limits.max_parts = 0u;
	g_limits.max_table_bytes = max_table_bytes;
	g_limits.max_manifest = max_manifest;
	memset(&c, 0, sizeof c);
	c.size = SZ(c);
	c.limits = &g_limits;
	c.alloc = &g_alloc;
	c.random = &g_rnd;
	c.max_connections = 1u;
	c.level_arena_budget = level_budget != 0u ? level_budget : (size_t)(max_table_bytes + max_manifest) + 8192u;
	TEST_ASSERT(kpnp_server_create(&c, &s) == KPNP_OK);
	return s;
}

static kpnp_server *real_server(void)
{
	return server_with((size_t)16u << 20, 65536u, 4096u);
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
	REFUSES(v.chunk, pad, 1u, kpnp_server_file_bytes(s, C1, &v.chunk), KPNP_E_INVALID);
	REFUSES(v.chunk, url, 1u, kpnp_server_file_bytes(s, C1, &v.chunk), KPNP_E_INVALID); /* a server serves no GET */
	REFUSES_SIZE(v.chunk, kpnp_server_file_bytes(s, C1, &v.chunk));
	EXPECT(kpnp_server_file_fail(NULL, C1, &v.fref), KPNP_E_INVALID);
	EXPECT(kpnp_server_file_fail(s, C1, NULL), KPNP_E_INVALID);
	EXPECT(kpnp_server_file_fail(s, C0, &v.fref), KPNP_E_INVALID);
	REFUSES(v.fref, serial, kpnp_level_serial_of(0u), kpnp_server_file_fail(s, C1, &v.fref), KPNP_E_INVALID);
	REFUSES(v.fref, pad, 1u, kpnp_server_file_fail(s, C1, &v.fref), KPNP_E_INVALID);
	REFUSES(v.fref, url, 1u, kpnp_server_file_fail(s, C1, &v.fref), KPNP_E_INVALID);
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
	REFUSES(v.chunk, pad, 1u, kpnp_client_file_bytes(c, &v.chunk), KPNP_E_INVALID);
	REFUSES_SIZE(v.chunk, kpnp_client_file_bytes(c, &v.chunk));
	EXPECT(kpnp_client_file_done(NULL, &v.fref), KPNP_E_INVALID);
	EXPECT(kpnp_client_file_done(c, NULL), KPNP_E_INVALID);
	REFUSES(v.fref, serial, kpnp_level_serial_of(0u), kpnp_client_file_done(c, &v.fref), KPNP_E_INVALID);
	REFUSES(v.fref, pad, 1u, kpnp_client_file_done(c, &v.fref), KPNP_E_INVALID);
	EXPECT(kpnp_client_file_fail(NULL, &v.fref), KPNP_E_INVALID);
	EXPECT(kpnp_client_file_fail(c, NULL), KPNP_E_INVALID);
	REFUSES(v.fref, pad, 1u, kpnp_client_file_fail(c, &v.fref), KPNP_E_INVALID);
}

/* A real server whose level is begun. */
static kpnp_server *level_server(void)
{
	kpnp_level_desc d = level_desc();
	kpnp_server *s = real_server();

	TEST_ASSERT(kpnp_server_level_begin(s, &d) == KPNP_OK);
	return s;
}

/* 12.1, kpnp/kpnp.h, kpnp_server_manifest: on a real server, before a level is begun and after. The entries that
   pass the checks are taken; each value a check refuses is tried on a server of its own, where the call with the
   value as it was is then taken, so that a refused call left nothing behind. */
static void manifest_scenarios(void)
{
	values v;
	kpnp_server *s = real_server();

	init_values(&v);
	EXPECT(kpnp_server_manifest(s, v.mentry, 2u), WANT_MANIFEST_NO_LEVEL);
	EXPECT(kpnp_server_manifest(s, NULL, 0u), WANT_MANIFEST_NO_LEVEL);
	kpnp_server_destroy(s);
	s = level_server();
	EXPECT(kpnp_server_manifest(s, NULL, 0u), WANT_MANIFEST_LEVEL);
	EXPECT(kpnp_server_manifest(s, v.mentry, 2u), WANT_MANIFEST_LEVEL);
	kpnp_server_destroy(s);
	s = level_server();
	BAD_VALUE_CHECK(v.mentry[1], path, NULL, kpnp_server_manifest(s, v.mentry, 2u), WANT_MANIFEST_LEVEL);
	kpnp_server_destroy(s);
	s = level_server();
	BAD_VALUE_CHECK(v.mentry[1], pad, 1u, kpnp_server_manifest(s, v.mentry, 2u), WANT_MANIFEST_LEVEL);
	kpnp_server_destroy(s);
	s = level_server();
	BAD_VALUE_CHECK(v.mentry[1], pad_end, 1u, kpnp_server_manifest(s, v.mentry, 2u), WANT_MANIFEST_LEVEL);
	kpnp_server_destroy(s);
	s = level_server();
	SIZE_CHECK(v.mentry[1], kpnp_server_manifest(s, v.mentry, 2u), WANT_MANIFEST_LEVEL);
	kpnp_server_destroy(s);
}

/* 12.1, REQ-MANIFEST-007: a path equal to another entry's when ASCII letter case is ignored, in this call or an
   earlier one, is KPNP_E_INVALID and none of the call's entries is taken: the call that follows without it is taken,
   and an entry taken is not taken twice. */
static void manifest_repeated_path(void)
{
	values v;
	kpnp_manifest_entry fresh[2];
	kpnp_server *s = level_server();

	init_values(&v);
	fresh[0] = v.mentry[0];
	fresh[1] = v.mentry[1];
	fresh[0].path = "maps/other.bsp";
	fresh[1].path = "MAPS/TEST.BSP"; /* the first entry of v, folded */
	EXPECT(kpnp_server_manifest(s, v.mentry, 2u), KPNP_OK);
	EXPECT(kpnp_server_manifest(s, fresh, 2u), KPNP_E_INVALID);  /* the second repeats an earlier call's */
	EXPECT(kpnp_server_manifest(s, fresh, 1u), KPNP_OK);         /* so the first was not taken */
	EXPECT(kpnp_server_manifest(s, fresh, 1u), KPNP_E_INVALID);  /* and is now */
	fresh[0].path = "pics/same.tga";
	fresh[1].path = "Pics/SAME.tga";
	EXPECT(kpnp_server_manifest(s, fresh, 2u), KPNP_E_INVALID);  /* a repeat within the call */
	EXPECT(kpnp_server_manifest(s, fresh, 1u), KPNP_OK);
	kpnp_server_destroy(s);
}

/* 12.1, kpnp/kpnp.h, kpnp_server_manifest: flag bits the manifest does not define are KPNP_E_INVALID, and entries
   that would take more than the server's max_manifest are KPNP_E_LIMIT; neither takes any entry of its call. */
static void manifest_refusals(void)
{
	values v;
	kpnp_manifest_entry many[200];
	char text[200][16];
	size_t i;
	kpnp_server *s = level_server();

	init_values(&v);
	v.mentry[0].flags = 4u;
	EXPECT(kpnp_server_manifest(s, v.mentry, 2u), KPNP_E_INVALID);
	v.mentry[0].flags = KPNP_MANIFEST_NEEDED;
	EXPECT(kpnp_server_manifest(s, v.mentry, 2u), KPNP_OK); /* nothing of the refused call was kept */
	for (i = 0u; i < 200u; i++) {
		many[i] = v.mentry[1];
		(void)snprintf(text[i], sizeof text[i], "files/%03u", (unsigned)i);
		many[i].path = text[i];
	}
	EXPECT(kpnp_server_manifest(s, many, 200u), KPNP_E_LIMIT); /* 200 entries of 44 bytes: more than 4096 */
	EXPECT(kpnp_server_manifest(s, many, 50u), KPNP_OK);        /* and not one of them was kept */
	kpnp_server_destroy(s);
}

#define DENSE_N 1600u

/* Calls of one entry each, from e[0] on, while they are taken: how many were, and the refusal (KPNP_OK if none). */
static size_t one_by_one(kpnp_server *s, const kpnp_manifest_entry *e, size_t n, kpnp_result *r)
{
	size_t i;

	*r = KPNP_OK;
	for (i = 0u; i < n; i++) {
		*r = kpnp_server_manifest(s, &e[i], 1u);
		if (*r != KPNP_OK) {
			break;
		}
	}
	return i;
}

/* 12.1, kpnp/kpnp.h, kpnp_server_manifest: entries level_arena_budget cannot hold are KPNP_E_NOMEM, and none of the
   call is kept: a server whose level arena budget is a little above the floor (max_table_bytes + max_manifest and
   the room for the table values, which 16 bytes of tables make small), refused a call of short distinct paths
   within max_manifest, then takes entries one by one as far as a server never refused. */
static void manifest_nomem_keeps_none(void)
{
	static kpnp_manifest_entry dense[DENSE_N];
	static char text[DENSE_N][8];
	values v;
	kpnp_server *s;
	kpnp_level_desc d = level_desc();
	kpnp_result r;
	size_t held;
	size_t i;

	init_values(&v);
	for (i = 0u; i < DENSE_N; i++) {
		dense[i] = v.mentry[1];
		(void)snprintf(text[i], sizeof text[i], "%x", (unsigned)i);
		dense[i].path = text[i];
	}
	s = server_with(0u, 16u, 65536u);
	TEST_ASSERT(kpnp_server_level_begin(s, &d) == KPNP_OK);
	held = one_by_one(s, dense, DENSE_N, &r);
	TEST_CHECK_(r == KPNP_E_NOMEM && held > 2u, "%d after %u entries", (int)r, (unsigned)held);
	kpnp_server_destroy(s);
	s = server_with(0u, 16u, 65536u);
	TEST_ASSERT(kpnp_server_level_begin(s, &d) == KPNP_OK);
	EXPECT(kpnp_server_manifest(s, dense, DENSE_N), KPNP_E_NOMEM); /* not KPNP_E_LIMIT: within max_manifest */
	EXPECT(kpnp_server_manifest(s, dense, held / 2u), KPNP_OK);
	TEST_CHECK(held / 2u + one_by_one(s, dense + held / 2u, DENSE_N - held / 2u, &r) == held && r == KPNP_E_NOMEM);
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
	{"manifest_repeated_path", manifest_repeated_path},
	{"manifest_refusals", manifest_refusals},
	{"manifest_nomem_keeps_none", manifest_nomem_keeps_none},
	{"server_file_calls_no_connection", server_file_calls_no_connection},
	{"client_file_calls_before_connection", client_file_calls_before_connection},
	{NULL, NULL}
};
