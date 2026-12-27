/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The fuzz target of the files of the endpoints (kpnp/kpnp.h, 12): a real server and a real client joined in memory
   (KPNP_AF_LOCAL), the server's level given a manifest of one to eight files, and the file calls of both sides made
   in any order with any arguments: the client's answers, bytes, done and fail (over HTTP and resumed), the game's
   bytes and failure for what the server asks, a level change and the client's close.

   Input layout:
     byte 0: config, below 16 (bits 0..2: the files, 1 to 8; bit 3: the client states a window and a max_message
                     of 4096); an input whose first byte is 16 or more, or whose second is 64 or more, is none
     byte 1: bits 0..2: the seed of the sizes of the files; bits 3..4: the base URLs the server gives, 0 to 2; bit 5:
                     the client's max_manifest is 4096 and its level arena the floor, else 1 MiB and the library's
                     default
     byte 2: the files that have KPNP_MANIFEST_NEEDED (bit i: file i)
     byte 3: the files that have KPNP_MANIFEST_IN_BAND
     rest:   operations, one byte each with its arguments after it (the op table below).

   The datagrams between the two sides are neither lost nor changed, so the rules are the header's for a working
   pair, each from the call or event it names:
     - every result of a call is one the header lists for it [kpnp_client_file_answer, _bytes, _done, _fail,
       kpnp_server_file_bytes, _fail]; a call that refuses (not KPNP_OK or KPNP_DISCARDED) changes nothing, which the
       calls after it show: an answer to an entry answered already, to an entry the manifest does not have, from past
       the size, or for a serial that is not the level's is never KPNP_OK; bytes, done and fail of a fetch the
       caller was not given an event for are never KPNP_OK [KPNP_CEV_FILE_HTTP, KPNP_CEV_FILE_RESUME];
     - every event is as its entry in the manifest says: KPNP_CEV_FILE_WANT once for each entry, in order, with its
       size, flags, hash and path; FILE_DATA bytes are the file's bytes, within its size; KPNP_CEV_FILE_DONE only for a
       fetch that was not given a wrong or a short byte after its last start [12.5]; a server's KPNP_SEV_FILE_NEED
       names an entry of the manifest, an offset within its size and at most KPNP_FILEDATA_MAX bytes, never more than
       the file has left;
     - the answer of exactly max_bytes of the file to the latest KPNP_SEV_FILE_NEED, before the server was given
       another datagram or a level, is KPNP_OK, and one byte more is KPNP_E_BUFFER [kpnp_server_file_bytes];
     - a connection ends only by the client's close (reason 0, cause CALLER), or by the client's reason 5 (cause
       FILE) once an entry with KPNP_MANIFEST_NEEDED was skipped or failed [KPNP_CAUSE_FILE]; the server reads the
       client's close (cause PEER); no side gives a fault or a protocol error, however its calls were refused; the
       client's events are never dropped;
     - at the end both sides are destroyed, nothing is left allocated, and no block was released twice or with
       another size.

   The same entry point is linked into the libFuzzer binary fuzz_endfiles (clang-fuzz) and into the smoke test every
   preset runs (fuzz_smoke_main.c). A broken rule aborts, which the fuzzer reports as a crash. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define FUZZ_TARGET "fuzz_endfiles"
#include "base/kpnp_count.h"
#include "client_harness.h"
#include "exchange_harness.h"
#include "fuzz_check.h"
#include "kpnp/kpnp.h"
#include "kpnp_test_files.h"
#include "kpnp_test_wake_oracle.h"
#include "server_harness.h"
#include "sm/kpnp_params.h"

#define MAX_INPUT 2048u
#define MAX_OPS 64u
#define STEP_US UINT64_C(10000)
#define FILES_MAX 8u
#define SEED 5u
#define CHANGES 1u
#define BUF_BYTES 65536u

static const char *const g_url[2] = {"http://127.0.0.1/a/", "http://127.0.0.1/b/"};
static const uint64_t g_sizes[8] = {0u, 1u, 5u, 300u, 4096u, 16384u, 16385u, 40000u};

/* What the oracle knows of one file of the current level. */
typedef struct mfile {
	uint64_t size;
	uint64_t flags;
	bool answered;      /* an answer was taken (KPNP_OK) */
	bool held_wrong;    /* a byte the library may hash is wrong or missing since the fetch last began */
	uint64_t supplied;  /* the bytes given since the latest KPNP_CEV_FILE_HTTP or KPNP_CEV_FILE_RESUME event */
	bool failed;
	bool done;
} mfile;

typedef struct world {
	sh s;
	ch c;
	kpnp_addr from;
	kpnp_conn_id cid;
	uint8_t url_bytes[64];
	size_t urls;
	size_t n;                    /* the files */
	mfile f[FILES_MAX];
	kpnp_test_file tf[FILES_MAX];
	char text[FILES_MAX][KPNP_PATH_MAX + 1u];
	kpnp_manifest_entry ent[FILES_MAX];
	uint64_t serial;             /* the level the server has sent: 1 for the first */
	uint64_t level_taken;        /* the serial of the latest KPNP_CEV_LEVEL taken: 0 before the first */
	bool unsettled;              /* a level was sent and its LEVEL event is not taken yet */
	size_t want_next;            /* the entry the next KPNP_CEV_FILE_WANT must name */
	bool given;                  /* the caller was given a FILE_HTTP or FILE_RESUME event not yet ended by a call */
	kpnp_level_serial g_serial;
	kpnp_entry_ix g_entry;
	uint32_t g_urlno;            /* its url: the FILE_HTTP's, 1 to the base URLs given; 0 for a FILE_RESUME */
	bool lost_needed;            /* an entry with KPNP_MANIFEST_NEEDED was skipped or failed, in any level */
	bool c_closed;               /* the client's KPNP_CEV_CLOSED was taken */
	bool closing;                /* the client's close call was made */
	bool s_closed;
	bool has_need;
	kpnp_server_event need;
	uint64_t since_need;         /* datagrams the server was given since the need was taken, and levels begun */
	size_t changes;
	kpnp_result bad;             /* a result of the pump a working pair does not give */
} world;

static world g;
static uint8_t g_buf[BUF_BYTES];

typedef struct cursor {
	const uint8_t *p;
	size_t n;
	size_t at;
} cursor;

static bool cur_u8(cursor *c, uint8_t *out)
{
	if (c->at >= c->n) {
		return false;
	}
	*out = c->p[c->at++];
	return true;
}

static void note(kpnp_result r)
{
	if (g.bad == KPNP_OK && r != KPNP_OK && r != KPNP_DISCARDED && r != KPNP_EMPTY && r != KPNP_E_CLOSED) {
		g.bad = r;
	}
}

/* ---- the pair ---- */

static void server_events(void)
{
	while (sh_next(&g.s) == KPNP_OK) {
		const kpnp_server_event *e = &g.s.ev;

		if (e->kind == KPNP_SEV_FILE_NEED) {
			const kpnp_server_event *n = e;
			uint64_t entry = n->u.file_need.entry.v;

			CHECK(entry < g.n);
			CHECK(n->u.file_need.serial.v == g.serial || n->u.file_need.serial.v + 1u == g.serial);
			CHECK(n->u.file_need.offset.v <= g.f[entry].size);
			CHECK(n->u.file_need.max_bytes >= 1u && n->u.file_need.max_bytes <= KPNP_FILEDATA_MAX);
			CHECK(n->u.file_need.max_bytes <= g.f[entry].size - n->u.file_need.offset.v);
			g.need = *e;
			g.has_need = true;
			g.since_need = 0u;
		} else if (e->kind == KPNP_SEV_CLOSED) {
			g.s_closed = true;
			CHECK(e->u.closed.cause == KPNP_CAUSE_PEER);
		} else {
			CHECK(e->kind != KPNP_SEV_REPLACED);
		}
	}
}

static void pump(size_t rounds)
{
	size_t k;

	for (k = 0u; k < rounds; k++) {
		sh_out o;
		kpnp_result r;

		while ((r = ch_poll(&g.c, &o)) == KPNP_OK) {
			note(sh_dgram(&g.s, &g.from, kpnp_span_of(o.b, o.n)));
			g.since_need++;
		}
		note(r);
		while ((r = sh_poll(&g.s, g.cid, &o)) == KPNP_OK) {
			note(ch_dgram(&g.c, kpnp_span_of(o.b, o.n)));
		}
		note(r);
		server_events();
		ch_at(&g.c, STEP_US);
		sh_at(&g.s, STEP_US);
	}
}

/* The SHA-256 of file i at size number k, hashed once (the run is short, and hashing 40000 bytes is not). */
static const kpnp_sha256 *file_hash(size_t i, size_t k)
{
	static kpnp_sha256 hash[FILES_MAX][8];
	static bool set[FILES_MAX][8];

	if (!set[i][k]) {
		hash[i][k] = kpnp_test_file_hash(SEED, (uint32_t)i, g_sizes[k]);
		set[i][k] = true;
	}
	return &hash[i][k];
}

/* The files of the run: sizes from the seed, flags from the masks, the hash of each its bytes'. */
static void make_files(uint8_t seed, uint8_t needed, uint8_t in_band)
{
	size_t i;

	for (i = 0u; i < g.n; i++) {
		size_t k = ((size_t)(seed & 7u) + i * 3u) % 8u;
		uint64_t flags = ((needed >> i) & 1u) != 0u ? KPNP_MANIFEST_NEEDED : 0u;

		flags |= ((in_band >> i) & 1u) != 0u ? KPNP_MANIFEST_IN_BAND : 0u;
		memset(&g.tf[i], 0, sizeof g.tf[i]);
		g.tf[i].seed = SEED;
		g.tf[i].entry = (uint32_t)i;
		g.tf[i].size = g_sizes[k];
		g.tf[i].flags = flags;
		(void)snprintf(g.text[i], sizeof g.text[i], "files/s%u-e%u.dat", (unsigned)SEED, (unsigned)i);
		memset(&g.ent[i], 0, sizeof g.ent[i]);
		g.ent[i].size = (uint32_t)sizeof g.ent[i];
		g.ent[i].flags = flags;
		g.ent[i].file_size = g_sizes[k];
		g.ent[i].path = g.text[i];
		g.ent[i].hash = *file_hash(i, k);
	}
}

static void reset_level_model(void)
{
	size_t i;

	for (i = 0u; i < g.n; i++) {
		memset(&g.f[i], 0, sizeof g.f[i]);
		g.f[i].size = g.tf[i].size;
		g.f[i].flags = g.tf[i].flags;
	}
	g.want_next = 0u;
	g.given = false;
}

static void init_run(uint8_t cfg, uint8_t seed, uint8_t needed, uint8_t in_band)
{
	memset(&g, 0, sizeof g);
	g.n = 1u + (size_t)(cfg & 7u);
	g.urls = (size_t)((seed >> 3) & 3u) % 3u;
	sh_config(&g.s, 1u);
	ch_config(&g.c);
	g.s.lim.max_manifest = (uint64_t)1u << 20;
	g.c.lim.max_manifest = (uint64_t)1u << 20;
	g.s.cfg.level_arena_budget = 0u;
	if ((seed & 0x20u) != 0u) {
		g.c.lim.max_manifest = 4096u;
		g.c.cfg.level_arena_budget = 65536u + 4096u + 65536u; /* the floor and the snapshot pool's room */
	} else {
		g.c.cfg.level_arena_budget = 0u;
	}
	g.s.lim.window = g.s.lim.max_message = 20000u; /* a whole FILEDATA fits; a smaller run costs less */
	g.c.lim.window = g.c.lim.max_message = (cfg & 8u) != 0u ? 4096u : 20000u;
	if (g.urls != 0u) {
		size_t len = xh_url_list(g.url_bytes, g_url, g.urls < COUNT_OF(g_url) ? g.urls : COUNT_OF(g_url));

		g.s.ext[0].size = (uint32_t)sizeof g.s.ext[0];
		g.s.ext[0].name = KPNP_HASHFETCH_EXT;
		g.s.ext[0].bytes = kpnp_span_of(g.url_bytes, len);
		g.s.cfg.ext = g.s.ext;
		g.s.cfg.ext_count = 1u;
		g.c.ext[0].name = KPNP_HASHFETCH_EXT;
		g.c.cfg.ext = g.c.ext;
		g.c.cfg.ext_count = 1u;
	}
	g.from.size = (uint32_t)sizeof g.from;
	g.from.family = KPNP_AF_LOCAL;
	g.from.port = 27901u;
	CHECK(kpnp_server_create(&g.s.cfg, &g.s.s) == KPNP_OK);
	CHECK(sh_level(&g.s, KPNP_LEVEL_OPEN) == KPNP_OK);
	CHECK(sh_classes_min(&g.s) == KPNP_OK);
	CHECK(kpnp_client_create(&g.c.cfg, &g.c.c) == KPNP_OK);
	CHECK(ch_bind_min(&g.c) == KPNP_OK);
	CHECK(xh_connect(&g.s, &g.c, &g.from, &g.cid) == KPNP_OK);
	pump(4u);
	make_files(seed, needed, in_band);
	reset_level_model();
	CHECK(kpnp_server_manifest(g.s.s, g.ent, g.n) == KPNP_OK);
	CHECK(kpnp_server_level(g.s.s, g.cid, kpnp_entity_of(1u)) == KPNP_OK);
	g.serial = 1u;
	g.unsettled = true;
	pump(4u);
}

/* ---- the client's events ---- */

static void want_event(const kpnp_client_event *e)
{
	size_t i = e->u.file_want.entry.v;

	CHECK(i == g.want_next && i < g.n && e->u.file_want.serial.v == g.level_taken);
	g.want_next++;
	CHECK(e->u.file_want.file_size == g.f[i].size && e->u.file_want.flags == g.f[i].flags);
	CHECK(memcmp(e->u.file_want.hash.b, g.ent[i].hash.b, 32u) == 0);
	CHECK(e->u.file_want.path.len == strlen(g.text[i]) &&
	      memcmp(e->u.file_want.path.text, g.text[i], e->u.file_want.path.len) == 0);
}

static void http_event(const kpnp_client_event *e)
{
	size_t i = e->u.file_http.entry.v;
	bool known = false;
	size_t k;

	CHECK(i < g.n && g.urls != 0u && e->u.file_http.file_size == g.f[i].size);
	for (k = 0u; k < g.urls && k < COUNT_OF(g_url); k++) {
		known = known || (e->u.file_http.base_url.n == strlen(g_url[k]) &&
		                  memcmp(e->u.file_http.base_url.p, g_url[k], e->u.file_http.base_url.n) == 0);
	}
	CHECK(known);
	g.given = true;
	g.g_serial = e->u.file_http.serial;
	g.g_entry = e->u.file_http.entry;
	CHECK(e->u.file_http.url >= 1u && e->u.file_http.url <= g.urls);
	CHECK(e->u.file_http.base_url.n == strlen(g_url[e->u.file_http.url - 1u]) &&
	      memcmp(e->u.file_http.base_url.p, g_url[e->u.file_http.url - 1u], e->u.file_http.base_url.n) == 0);
	g.g_urlno = e->u.file_http.url;
	g.f[i].held_wrong = false;
	g.f[i].supplied = 0u;
}

static void resume_event(const kpnp_client_event *e)
{
	size_t i = e->u.file_resume.entry.v;

	CHECK(i < g.n && e->u.file_resume.from.v <= g.f[i].size);
	g.given = true;
	g.g_serial = e->u.file_resume.serial;
	g.g_entry = e->u.file_resume.entry;
	g.g_urlno = 0u;
	g.f[i].held_wrong = false;
	g.f[i].supplied = 0u;
}

static void data_event(const kpnp_client_event *e)
{
	size_t i = e->u.file_data.entry.v;
	uint64_t at = e->u.file_data.offset.v;
	size_t n = e->u.file_data.data.n;

	CHECK(i < g.n && n != 0u && n <= KPNP_FILEDATA_MAX && at + n <= g.f[i].size);
	kpnp_test_file_bytes(SEED, (uint32_t)i, at, g_buf, n);
	CHECK(memcmp(g_buf, e->u.file_data.data.p, n) == 0);
	if (at == 0u) {
		g.f[i].held_wrong = false;
	}
}

static void closed_event(const kpnp_client_event *e)
{
	uint32_t cause = e->u.closed.cause;

	g.c_closed = true;
	CHECK(cause == KPNP_CAUSE_CALLER || cause == KPNP_CAUSE_FILE);
	CHECK(cause != KPNP_CAUSE_CALLER || g.closing);
	CHECK(cause != KPNP_CAUSE_FILE || g.lost_needed);
	CHECK(cause != KPNP_CAUSE_FILE || e->u.closed.reason.v == KPNP_CLOSE_FILE);
}

static void on_event(const kpnp_client_event *e)
{
	size_t i;

	switch (e->kind) {
	case KPNP_CEV_LEVEL:
		g.level_taken = e->u.level.serial.v;
		CHECK(g.level_taken <= g.serial);
		reset_level_model(); /* what the events before it said is of the level before */
		if (g.level_taken == g.serial) {
			g.unsettled = false;
		}
		break;
	case KPNP_CEV_READY:
		(void)kpnp_client_enter(g.c.c, e->u.ready.serial); /* KPNP_E_STATE for a level that is not the latest */
		break;
	case KPNP_CEV_FILE_WANT:
		want_event(e);
		break;
	case KPNP_CEV_FILE_HTTP:
		http_event(e);
		break;
	case KPNP_CEV_FILE_RESUME:
		resume_event(e);
		break;
	case KPNP_CEV_FILE_DATA:
		data_event(e);
		break;
	case KPNP_CEV_FILE_DONE:
		i = e->u.file_done.entry.v;
		CHECK(i < g.n && !g.f[i].held_wrong);
		g.f[i].done = true;
		break;
	case KPNP_CEV_FILE_FAILED:
		i = e->u.file_failed.entry.v;
		CHECK(i < g.n && e->u.file_failed.why.n != 0u);
		g.f[i].failed = true;
		g.lost_needed = g.lost_needed || (g.f[i].flags & KPNP_MANIFEST_NEEDED) != 0u;
		break;
	case KPNP_CEV_CLOSED:
		closed_event(e);
		break;
	default:
		break;
	}
}

static void take_one(void)
{
	if (ch_next(&g.c) == KPNP_OK) {
		on_event(&g.c.ev);
	}
}

static void take_all(void)
{
	size_t k;

	for (k = 0u; k < 200u && ch_next(&g.c) == KPNP_OK; k++) {
		on_event(&g.c.ev);
	}
}

/* ---- the calls ---- */

static bool one_of(kpnp_result r, kpnp_result a, kpnp_result b, kpnp_result c, kpnp_result d)
{
	return r == a || r == b || r == c || r == d;
}

/* Whether an answer has to be refused (never KPNP_OK): a serial that is not a level's, an entry the manifest does
   not have, one answered already in a level that is settled, an offset past the size. */
static bool answer_must_refuse(const kpnp_file_answer *a, bool wrong_serial)
{
	size_t i = (size_t)a->entry.v;

	if (wrong_serial || i >= g.n) {
		return true;
	}
	if (!g.unsettled && g.f[i].answered) {
		return true;
	}
	return a->answer == KPNP_FILE_FETCH && a->from.v > g.f[i].size;
}

/* What an answer that was taken changes in the model. */
static void answer_taken(const kpnp_file_answer *a)
{
	size_t i = (size_t)a->entry.v;

	g.f[i].answered = true;
	g.lost_needed = g.lost_needed ||
	                (a->answer == KPNP_FILE_SKIP && (g.f[i].flags & KPNP_MANIFEST_NEEDED) != 0u);
}

/* An answer: entry e (a byte; 8 or more is past the manifest), kind (HAVE, FETCH, SKIP; 0 is HAVE and bit 7 a serial
   that is no level's), from as a part of the size. */
static void op_answer(cursor *cur)
{
	uint8_t e = 0u;
	uint8_t k = 0u;
	uint8_t f = 0u;
	kpnp_file_answer a;
	kpnp_result r;
	bool must_refuse;

	if (!cur_u8(cur, &e) || !cur_u8(cur, &k) || !cur_u8(cur, &f)) {
		return;
	}
	memset(&a, 0, sizeof a);
	a.size = (uint32_t)sizeof a;
	a.entry = kpnp_entry_ix_of(e);
	a.serial = kpnp_level_serial_of((k & 0x80u) != 0u ? 99u : g.level_taken != 0u ? g.level_taken : g.serial);
	a.answer = (k & 3u) == 0u ? KPNP_FILE_HAVE : (uint32_t)(k & 3u);
	if (a.answer == KPNP_FILE_FETCH && (size_t)e < g.n) {
		a.from = kpnp_file_off_of((uint64_t)f % (g.f[e].size + 2u));
	}
	must_refuse = answer_must_refuse(&a, (k & 0x80u) != 0u);
	r = kpnp_client_file_answer(g.c.c, &a);
	CHECK(r == KPNP_OK || one_of(r, KPNP_E_STATE, KPNP_E_INVALID, KPNP_E_BUFFER, KPNP_E_CLOSED));
	CHECK(r != KPNP_OK || !must_refuse);
	if (r == KPNP_OK) {
		answer_taken(&a);
	}
}

/* The chunk of file i that op_bytes gives, in g_buf: the next offset, right or wrong (bit 2 of m), the whole rest, a
   half, one more than it, or one byte (m & 3); its length. */
static uint64_t bytes_chunk(size_t i, uint8_t m, kpnp_file_chunk *ck)
{
	uint64_t left = g.f[i].size - g.f[i].supplied;
	uint64_t len = (m & 3u) == 0u ? left : (m & 3u) == 1u ? (left + 1u) / 2u : (m & 3u) == 2u ? left + 1u : 1u;

	len = len > BUF_BYTES ? BUF_BYTES : len;
	kpnp_test_file_bytes(SEED, (uint32_t)i, g.f[i].supplied, g_buf, (size_t)len);
	if ((m & 4u) != 0u && len != 0u) {
		g_buf[0] = (uint8_t)~g_buf[0];
	}
	ck->offset = kpnp_file_off_of(g.f[i].supplied);
	ck->data = kpnp_span_of(g_buf, (size_t)len);
	return len;
}

/* What a result of bytes changes in the model: the bytes are taken, or that source is over. */
static void bytes_result(kpnp_result r, size_t i, uint8_t m, uint64_t len)
{
	if (r == KPNP_OK) {
		g.f[i].supplied += len;
		g.f[i].held_wrong = g.f[i].held_wrong || ((m & 4u) != 0u && len != 0u);
	} else if (r == KPNP_DISCARDED) {
		g.given = false;
		g.f[i].supplied = 0u;
	}
}

/* The url a call gives: the open fetch's, or that of another GET. */
static uint32_t call_url(bool other)
{
	return g.g_urlno + (other ? 1u : 0u);
}

/* Bytes of the fetch the caller was given (bit 7 of m: another entry's; bit 6: the url of another GET). */
static void op_bytes(cursor *cur)
{
	uint8_t m = 0u;
	uint8_t e = 0u;
	kpnp_file_chunk ck;
	size_t i;
	uint64_t len;
	uint64_t left;
	kpnp_result r;
	bool other;

	if (!cur_u8(cur, &m) || !cur_u8(cur, &e)) {
		return;
	}
	other = (m & 0x40u) != 0u; /* bit 6: the url of another GET */
	i = (m & 0x80u) != 0u ? (size_t)e : (size_t)g.g_entry.v;
	memset(&ck, 0, sizeof ck);
	ck.size = (uint32_t)sizeof ck;
	ck.serial = g.g_serial;
	ck.url = call_url(other);
	ck.entry = kpnp_entry_ix_of((uint32_t)i);
	if (i >= g.n) {
		ck.data = kpnp_span_of(g_buf, 1u);
		r = kpnp_client_file_bytes(g.c.c, &ck);
		CHECK(r != KPNP_OK && r != KPNP_DISCARDED);
		return;
	}
	left = g.f[i].size - g.f[i].supplied;
	len = bytes_chunk(i, m, &ck);
	r = kpnp_client_file_bytes(g.c.c, &ck);
	if (other) {
		CHECK(r != KPNP_OK && r != KPNP_DISCARDED); /* a call for another url changes nothing */
		return;
	}
	CHECK(r == KPNP_OK || r == KPNP_DISCARDED || one_of(r, KPNP_E_STATE, KPNP_E_INVALID, KPNP_E_BUFFER, KPNP_E_CLOSED));
	/* taken only for the fetch the caller was given, in a settled level, and within the size */
	CHECK(r != KPNP_OK || g.unsettled || (g.given && kpnp_entry_ix_eq(g.g_entry, ck.entry) && len <= left));
	CHECK(r != KPNP_DISCARDED || len > left);
	bytes_result(r, i, m, len);
}

/* A call for another url than the open fetch's changes nothing; while a fetch is open it is refused as not that
   fetch. */
static void other_url_refused(kpnp_result r)
{
	CHECK(r != KPNP_OK && (!g.given || r == KPNP_E_STATE || r == KPNP_E_CLOSED));
}

/* Done (done true) or fail of the fetch the caller was given (bit 0 of a: another entry's, from the next byte; bit 7:
   the url of another GET). */
static void op_end(cursor *cur, bool done)
{
	uint8_t a = 0u;
	kpnp_file_ref ref;
	kpnp_result r;
	size_t i;
	bool allowed;

	if (!cur_u8(cur, &a)) {
		return;
	}
	i = (a & 1u) != 0u ? (size_t)(a >> 1) % FILES_MAX : (size_t)g.g_entry.v;
	memset(&ref, 0, sizeof ref);
	ref.size = (uint32_t)sizeof ref;
	ref.serial = g.g_serial;
	ref.entry = kpnp_entry_ix_of((uint32_t)i);
	ref.url = g.g_urlno + ((a & 0x80u) != 0u ? 1u : 0u); /* bit 7: the url of another GET */
	allowed = g.given && kpnp_entry_ix_eq(g.g_entry, ref.entry);
	r = done ? kpnp_client_file_done(g.c.c, &ref) : kpnp_client_file_fail(g.c.c, &ref);
	if (ref.url != g.g_urlno) {
		other_url_refused(r);
		return;
	}
	CHECK(one_of(r, KPNP_OK, KPNP_E_STATE, KPNP_E_BUFFER, KPNP_E_CLOSED) || r == KPNP_E_INVALID);
	CHECK(r != KPNP_OK || g.unsettled || allowed);
	if (r == KPNP_OK && i < g.n) {
		g.given = false;
		if (done && (g.f[i].supplied != g.f[i].size || g.f[i].held_wrong)) {
			g.f[i].held_wrong = true; /* a short or wrong GET: no DONE for it, the next source is another */
		}
		g.f[i].supplied = 0u;
	}
}

/* The length of the answer a (0: exactly max_bytes; else a part of it; bit 7: one more than it, when the file has
   it). */
static uint64_t serve_len(uint8_t a, bool *over)
{
	const kpnp_server_event *n = &g.need;
	uint64_t max = n->u.file_need.max_bytes;
	uint64_t left = g.f[n->u.file_need.entry.v].size - n->u.file_need.offset.v;

	*over = (a & 0x80u) != 0u && max < left;
	if (*over) {
		return max + 1u;
	}
	return (a & 0x7Fu) == 0u ? max : (uint64_t)((a & 0x7Fu) % max) + 1u;
}

/* The game's bytes for the latest need. */
static void op_serve(cursor *cur)
{
	uint8_t a = 0u;
	kpnp_file_chunk ck;
	const kpnp_server_event *n = &g.need;
	uint64_t len;
	bool fresh;
	bool over = false;
	kpnp_result r;

	if (!cur_u8(cur, &a) || !g.has_need) {
		return;
	}
	len = serve_len(a, &over);
	fresh = g.since_need == 0u && g.changes == 0u;
	kpnp_test_file_bytes(SEED, n->u.file_need.entry.v, n->u.file_need.offset.v, g_buf, (size_t)len);
	memset(&ck, 0, sizeof ck);
	ck.size = (uint32_t)sizeof ck;
	ck.serial = n->u.file_need.serial;
	ck.entry = n->u.file_need.entry;
	ck.offset = n->u.file_need.offset;
	ck.data = kpnp_span_of(g_buf, (size_t)len);
	r = kpnp_server_file_bytes(g.s.s, g.cid, &ck);
	CHECK(one_of(r, KPNP_OK, KPNP_E_STATE, KPNP_E_BUFFER, KPNP_E_CLOSED) || r == KPNP_E_INVALID);
	if (fresh && !g.closing && !g.lost_needed) {
		CHECK(over ? r == KPNP_E_BUFFER : r == KPNP_OK);
	}
	if (r == KPNP_OK) {
		g.has_need = false;
	}
}

static void op_serve_fail(void)
{
	kpnp_file_ref ref;
	kpnp_result r;

	if (!g.has_need) {
		return;
	}
	memset(&ref, 0, sizeof ref);
	ref.size = (uint32_t)sizeof ref;
	ref.serial = g.need.u.file_need.serial;
	ref.entry = g.need.u.file_need.entry;
	r = kpnp_server_file_fail(g.s.s, g.cid, &ref);
	CHECK(one_of(r, KPNP_OK, KPNP_E_STATE, KPNP_E_BUFFER, KPNP_E_CLOSED));
	if (r == KPNP_OK) {
		g.has_need = false;
	}
}

/* A second level, with the same files: begun, given its classes and manifest, sent. */
static void op_level(void)
{
	if (g.changes >= CHANGES || g.c_closed || g.closing || g.unsettled) {
		return;
	}
	CHECK(sh_level(&g.s, KPNP_LEVEL_OPEN) == KPNP_OK && sh_classes_min(&g.s) == KPNP_OK);
	CHECK(kpnp_server_manifest(g.s.s, g.ent, g.n) == KPNP_OK);
	g.changes++;
	g.since_need++;
	g.has_need = false;
	if (kpnp_server_level(g.s.s, g.cid, kpnp_entity_of(1u)) == KPNP_OK) {
		g.serial++;
		g.unsettled = true;
	}
}

static void op_close(void)
{
	if (g.closing || g.c_closed) {
		return;
	}
	if (kpnp_client_close(g.c.c, kpnp_close_reason_of(KPNP_CLOSE_FINISHED), "bye") == KPNP_OK) {
		g.closing = true;
	}
}

/* Take one event and answer an offer by a (HAVE, SKIP or FETCH from 0): the natural loop. */
static void op_natural(cursor *cur)
{
	uint8_t a = 0u;

	if (!cur_u8(cur, &a)) {
		return;
	}
	if (ch_next(&g.c) == KPNP_OK) {
		kpnp_client_event e = g.c.ev;

		on_event(&e);
		if (e.kind == KPNP_CEV_FILE_WANT && !g.closing && !g.c_closed) {
			kpnp_file_answer an;
			kpnp_result r;

			memset(&an, 0, sizeof an);
			an.size = (uint32_t)sizeof an;
			an.entry = e.u.file_want.entry;
			an.serial = e.u.file_want.serial;
			an.answer = (uint32_t)(a % 3u) + 1u;
			r = kpnp_client_file_answer(g.c.c, &an);
			CHECK(r == KPNP_OK || one_of(r, KPNP_E_STATE, KPNP_E_BUFFER, KPNP_E_CLOSED, KPNP_E_INVALID));
			if (r == KPNP_OK) {
				answer_taken(&an);
			}
		}
	}
}

/* The game's needs served in full while the pair runs a few rounds: the transfer goes on. */
static void op_run(void)
{
	size_t k;

	for (k = 0u; k < 4u; k++) {
		cursor c = {(const uint8_t *)"", 1u, 0u};

		pump(1u);
		take_all();
		op_serve(&c);
	}
}

/* Calls that no state makes good: a connection that is not the server's, and a serial that is not a level's. */
static void op_probe(void)
{
	kpnp_file_chunk ck;
	kpnp_file_ref ref;
	kpnp_result r;

	memset(&ck, 0, sizeof ck);
	ck.size = (uint32_t)sizeof ck;
	ck.serial = kpnp_level_serial_of(99u);
	ck.data = kpnp_span_of(g_buf, 1u);
	r = kpnp_server_file_bytes(g.s.s, kpnp_conn_id_of(g.cid.v ^ 0x5555u), &ck);
	CHECK(r == KPNP_E_CLOSED || r == KPNP_E_INVALID);
	r = kpnp_server_file_bytes(g.s.s, g.cid, &ck);
	CHECK(r != KPNP_OK);
	memset(&ref, 0, sizeof ref);
	ref.size = (uint32_t)sizeof ref;
	ref.serial = kpnp_level_serial_of(99u);
	r = kpnp_server_file_fail(g.s.s, g.cid, &ref);
	CHECK(r != KPNP_OK);
}

typedef void (*op_fn)(cursor *cur);

static void op_pump(cursor *cur)
{
	uint8_t n = 0u;

	if (cur_u8(cur, &n)) {
		pump((size_t)(n % 16u) + 1u);
	}
}

static void op_take_one(cursor *cur)
{
	(void)cur;
	take_one();
}

static void op_take_all(cursor *cur)
{
	(void)cur;
	take_all();
}

static void op_done(cursor *cur)
{
	op_end(cur, true);
}

static void op_fail(cursor *cur)
{
	op_end(cur, false);
}

static void op_serve_fail_fn(cursor *cur)
{
	(void)cur;
	op_serve_fail();
}

static void op_level_fn(cursor *cur)
{
	(void)cur;
	op_level();
}

static void op_close_fn(cursor *cur)
{
	(void)cur;
	op_close();
}

static void op_run_fn(cursor *cur)
{
	(void)cur;
	op_run();
}

static void op_probe_fn(cursor *cur)
{
	(void)cur;
	op_probe();
}

static void op_round(cursor *cur)
{
	(void)cur;
	pump(1u);
	take_all();
}

static const op_fn g_ops[16] = {
	op_pump, op_take_one, op_take_all, op_answer, op_bytes, op_done, op_fail, op_serve,
	op_serve_fail_fn, op_level_fn, op_close_fn, op_natural, op_run_fn, op_probe_fn, op_round, op_round,
};

/* The server's wake time and due list against a scan of every connection (kpnp_test_wake_oracle.h), at the server's
   time. */
static void check_wake(const kpnp_server *s, kpnp_time_us now)
{
	char why[160];
	bool same = kto_compare(s, now, why, sizeof why);

	if (!same) {
		(void)fprintf(stderr, "%s\n", why);
	}
	CHECK(same);
}

static void end_run(void)
{
	kpnp_conn_stats st;

	pump(5u);
	take_all();
	/* a needed entry lost closes the connection, unless a close came first */
	if (g.lost_needed && !g.closing && g.changes == 0u) {
		size_t k;

		for (k = 0u; k < 50u && !g.c_closed; k++) {
			pump(1u);
			take_all();
		}
		CHECK(g.c_closed);
	}
	if (!g.c_closed) {
		memset(&st, 0, sizeof st);
		st.size = (uint32_t)sizeof st;
		CHECK(kpnp_client_conn_stats(g.c.c, &st) == KPNP_OK);
		CHECK(st.events_dropped == 0u);
	}
	CHECK(g.bad == KPNP_OK);
	CHECK(ch_destroy(&g.c));
	CHECK(sh_destroy(&g.s));
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	cursor cur;
	uint8_t op;
	uint32_t ops = 0u;

	if (size < 4u || size > MAX_INPUT || data[0] >= 16u || data[1] >= 0x40u) {
		return 0;
	}
	cur.p = data;
	cur.n = size;
	cur.at = 4u;
	init_run(data[0], data[1], data[2], data[3]);
	while (ops < MAX_OPS && cur_u8(&cur, &op)) {
		ops++;
		g_ops[op & 0x0Fu](&cur);
		if (ops % (1u + data[0] % 3u) == 0u) { /* every operation, every second or every third, by the first byte */
			check_wake(g.s.s, g.s.now);
		}
	}
	end_run();
	return 0;
}
