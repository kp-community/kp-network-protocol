/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.endpoint_files: the endpoints' files (12) on a real server and a real client joined in memory
   (KPNP_AF_LOCAL): the manifest the game gives, the client's answers and fetches (in-band, over HTTP, resumed), the
   game's bytes, the close for a lost entry, a level change, and the arena a level's manifest takes. The pair is made
   here, not by kpnp_test_repl.h: a test takes the client's events itself, since the ring and the order of its events
   are what several cases are about. The files area on its own is unit.session_files's; the results the calls give
   before there is a connection are unit.api_files's. */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "client_harness.h"
#include "base/kpnp_bytes.h"
#include "conn/kpnp_session_files.h"
#include "endpoint/kpnp_client_impl.h"
#include "endpoint/kpnp_endmem.h"
#include "endpoint/kpnp_endpump.h"
#include "endpoint/kpnp_server_impl.h"
#include "exchange_harness.h"
#include "kpnp/codec/payload.h"
#include "kpnp_test_alloc.h"
#include "kpnp_malloc_alloc.h"
#include "kpnp_test_files.h"
#include "server_harness.h"
#include "sm/kpnp_files.h"
#include "sm/kpnp_params.h"

#define STEP_US UINT64_C(10000)
#define MIB ((uint64_t)1u << 20)
#define MAX_FILES 320u
#define BUF_BYTES 131072u
#define SEED 7u
#define ORDER_MAX 512u

static const char *const URL_A = "http://127.0.0.1/a/";
static const char *const URL_B = "http://127.0.0.1/b/";

/* What a case changes in the pair it opens; 0 and false are the harnesses' own. */
typedef struct fp_opts {
	uint64_t s_manifest;     /* the server's max_manifest (1 MiB) */
	uint64_t c_manifest;     /* the client's (1 MiB) */
	uint32_t c_window;       /* the client's window */
	uint32_t c_max_message;  /* the client's max_message */
	size_t urls;             /* 1 or 2: both sides offer the hash-fetch extension, the server with this many base URLs */
	size_t s_conn_budget;    /* the server's conn_arena_budget (0, the default) */
} fp_opts;

/* The pair and what its pump saw. Events of the server are taken by the pump; the client's by the case. */
typedef struct fpair {
	sh s;
	ch c;
	kpnp_addr from;
	kpnp_conn_id cid;
	uint8_t url_bytes[64];
	size_t sev[16];                 /* the server's events taken, by kind */
	size_t cev[24];                 /* the client's events given to on_cevent, by kind */
	kpnp_server_event need;         /* the latest KPNP_SEV_FILE_NEED */
	bool has_need;
	size_t needs[MAX_FILES];        /* KPNP_SEV_FILE_NEED events, by entry */
	size_t max_bytes;               /* the greatest max_bytes of any */
	kpnp_ev_closed s_closed;        /* the server's KPNP_SEV_CLOSED */
	bool has_s_closed;
	kpnp_ev_closed c_closed;        /* the client's KPNP_CEV_CLOSED, its text kept in c_text */
	bool has_c_closed;
	uint8_t c_text[KPNP_CLOSE_TEXT_MAX + 1u];
	size_t c_text_n;
	uint32_t order[ORDER_MAX];      /* the kinds of the events on_cevent was given, in order */
	size_t order_n;
	kpnp_client_event http;         /* the latest KPNP_CEV_FILE_HTTP and KPNP_CEV_FILE_RESUME */
	kpnp_client_event resume;
	kpnp_level_serial level;        /* the client's latest LEVEL */
	uint32_t want_entry[8];         /* the entry and path of the first KPNP_CEV_FILE_WANT events */
	char want_text[8][KPNP_PATH_MAX + 1u];
	size_t want_n;
	size_t bad_answers;             /* calls the case made that did not give KPNP_OK */
	size_t serve_bad;               /* kpnp_server_file_bytes calls of serve_need that did not */
	size_t polls_skipped;           /* pump_due: the server's polls left out because its due list did not name it */
	size_t probe_bad;               /* ... of them, those whose probe gave a datagram or queued an event */
	kpnp_result first;              /* the first result a pump saw that a working pair does not give */
} fpair;

static fpair p;

/* The files the case lists, and what a client does with each event. */
static kpnp_test_file g_files[MAX_FILES];
static size_t g_file_n;
static char g_text[MAX_FILES][KPNP_PATH_MAX + 1u];
static kpnp_manifest_entry g_entry[MAX_FILES];

typedef struct plan {
	uint32_t answer;             /* KPNP_FILE_*; 0: leave it to the case */
	uint64_t from;
} plan;

enum { HTTP_HOLD = 0, HTTP_RIGHT, HTTP_WRONG, HTTP_FAIL };
enum { RESUME_HOLD = 0, RESUME_RIGHT, RESUME_WRONG, RESUME_FAIL };

static plan g_plan[MAX_FILES];
static int g_http_mode;
static int g_resume_mode;
static bool g_enter;                 /* enter the level at READY */
static uint8_t g_buf[BUF_BYTES];     /* the bytes of FILE_DATA events, by offset */
static uint64_t g_next;              /* the offset the next FILE_DATA must have */
static bool g_bad;                   /* a FILE_DATA that was not next, or whose bytes were not the file's */

static void note(kpnp_result r)
{
	if (p.first == KPNP_OK && r != KPNP_OK && r != KPNP_DISCARDED && r != KPNP_EMPTY && r != KPNP_E_CLOSED) {
		p.first = r;
	}
}

static void server_events(void)
{
	kpnp_result r;

	while ((r = sh_next(&p.s)) == KPNP_OK) {
		uint32_t k = p.s.ev.kind;

		p.sev[k < 16u ? k : 0u]++;
		if (k == KPNP_SEV_FILE_NEED) {
			p.need = p.s.ev;
			p.has_need = true;
			if (p.s.ev.u.file_need.entry.v < MAX_FILES) {
				p.needs[p.s.ev.u.file_need.entry.v]++;
			}
			if (p.s.ev.u.file_need.max_bytes > p.max_bytes) {
				p.max_bytes = p.s.ev.u.file_need.max_bytes;
			}
		} else if (k == KPNP_SEV_CLOSED) {
			p.s_closed = p.s.ev.u.closed;
			p.s_closed.text = kpnp_span_of(NULL, 0u);
			p.s_closed.summary = NULL;
			p.has_s_closed = true;
		}
	}
	note(r);
}

/* rounds steps of STEP_US: every datagram each side has goes to the other, then the server's events are taken. */
static void pump(size_t rounds)
{
	size_t k;

	for (k = 0u; k < rounds; k++) {
		sh_out o;
		kpnp_result r;

		while ((r = ch_poll(&p.c, &o)) == KPNP_OK) {
			note(sh_dgram(&p.s, &p.from, kpnp_span_of(o.b, o.n)));
		}
		note(r);
		while ((r = sh_poll(&p.s, p.cid, &o)) == KPNP_OK) {
			note(ch_dgram(&p.c, kpnp_span_of(o.b, o.n)));
		}
		note(r);
		server_events();
		ch_at(&p.c, STEP_US);
		sh_at(&p.s, STEP_US);
	}
}

static void pair_ext(const fp_opts *o)
{
	const char *const urls[2] = {URL_A, URL_B};
	size_t n;

	if (o->urls == 0u) {
		return;
	}
	n = xh_url_list(p.url_bytes, urls, o->urls);
	p.s.ext[0].size = (uint32_t)sizeof p.s.ext[0];
	p.s.ext[0].name = KPNP_HASHFETCH_EXT;
	p.s.ext[0].bytes = kpnp_span_of(p.url_bytes, n);
	p.s.cfg.ext = p.s.ext;
	p.s.cfg.ext_count = 1u;
	p.c.ext[0].name = KPNP_HASHFETCH_EXT;
	p.c.cfg.ext = p.c.ext;
	p.c.cfg.ext_count = 1u;
}

/* Both sides created and connected, the server's level begun with its classes, nothing sent yet but the HELLOs. */
static void fp_open(const fp_opts *o)
{
	memset(&p, 0, sizeof p);
	memset(g_plan, 0, sizeof g_plan);
	memset(g_files, 0, sizeof g_files);
	g_file_n = 0u;
	g_http_mode = HTTP_HOLD;
	g_resume_mode = RESUME_HOLD;
	g_enter = true;
	g_next = 0u;
	g_bad = false;
	sh_config(&p.s, 1u);
	ch_config(&p.c);
	p.s.lim.max_manifest = o->s_manifest != 0u ? o->s_manifest : MIB;
	p.c.lim.max_manifest = o->c_manifest != 0u ? o->c_manifest : MIB;
	p.s.cfg.level_arena_budget = 0u;
	p.c.cfg.level_arena_budget = 0u;
	p.s.cfg.conn_arena_budget = o->s_conn_budget;
	if (o->c_window != 0u) {
		p.c.lim.window = o->c_window;
	}
	if (o->c_max_message != 0u) {
		p.c.lim.max_message = o->c_max_message;
	}
	pair_ext(o);
	p.from.size = (uint32_t)sizeof p.from;
	p.from.family = KPNP_AF_LOCAL;
	p.from.port = 27901u;
	TEST_ASSERT(kpnp_server_create(&p.s.cfg, &p.s.s) == KPNP_OK);
	TEST_ASSERT(sh_level(&p.s, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_classes_min(&p.s) == KPNP_OK);
	TEST_ASSERT(kpnp_client_create(&p.c.cfg, &p.c.c) == KPNP_OK);
	TEST_ASSERT(ch_bind_min(&p.c) == KPNP_OK);
	TEST_ASSERT(xh_connect(&p.s, &p.c, &p.from, &p.cid) == KPNP_OK);
	pump(10u);
	TEST_ASSERT(p.first == KPNP_OK);
}

static void fp_close(void)
{
	TEST_CHECK(ch_destroy(&p.c));
	TEST_CHECK(sh_destroy(&p.s));
}

/* File i of the case: its seed and entry, size and flags; the path is the generated one unless path is given. */
static void file_set(size_t i, uint64_t size, uint64_t flags, const char *path)
{
	g_files[i].seed = SEED;
	g_files[i].entry = (uint32_t)i;
	g_files[i].size = size;
	g_files[i].flags = flags;
	g_files[i].path = path;
	if (i >= g_file_n) {
		g_file_n = i + 1u;
	}
}

/* The entries i to i + n of the case's files as the game gives them. */
static kpnp_result give_manifest(size_t i, size_t n)
{
	size_t k;

	for (k = i; k < i + n; k++) {
		TEST_ASSERT(kpnp_test_file_entry(&g_files[k], g_text[k], &g_entry[k]) == KPNP_OK);
	}
	return kpnp_server_manifest(p.s.s, &g_entry[i], n);
}

/* The level sent to the connection and the pump run for ten rounds. */
static kpnp_result send_level(void)
{
	kpnp_result r = kpnp_server_level(p.s.s, p.cid, kpnp_entity_of(1u));

	pump(10u);
	return r;
}

/* ---- what the client does with its events ---- */

static void note_order(uint32_t kind)
{
	if (p.order_n < ORDER_MAX) {
		p.order[p.order_n++] = kind;
	}
}

static const kpnp_test_file *file_of(kpnp_entry_ix e)
{
	return e.v < g_file_n ? &g_files[e.v] : NULL;
}

/* The bytes [from, to) of file f, in out (which holds them). */
static void file_bytes(const kpnp_test_file *f, uint64_t from, uint64_t to, uint8_t *out)
{
	kpnp_test_file_bytes(f->seed, f->entry, from, out, (size_t)(to - from));
}

static void answer_want(const kpnp_client_event *e)
{
	const plan *pl = e->u.file_want.entry.v < MAX_FILES ? &g_plan[e->u.file_want.entry.v] : NULL;
	kpnp_file_answer a;

	if (pl == NULL || pl->answer == 0u) {
		return;
	}
	memset(&a, 0, sizeof a);
	a.size = (uint32_t)sizeof a;
	a.entry = e->u.file_want.entry;
	a.serial = e->u.file_want.serial;
	a.answer = pl->answer;
	a.from = kpnp_file_off_of(pl->from);
	if (kpnp_client_file_answer(p.c.c, &a) != KPNP_OK) {
		p.bad_answers++;
	}
}

/* The bytes of file f from 0 to to over HTTP, wrong ones when wrong, in two calls; then done. */
static void give_http(const kpnp_client_event *e, bool wrong)
{
	const kpnp_test_file *f = file_of(e->u.file_http.entry);
	static uint8_t bytes[BUF_BYTES];
	kpnp_file_chunk ck;
	kpnp_file_ref ref;
	uint64_t half = f->size / 2u;

	memset(&ck, 0, sizeof ck);
	ck.size = (uint32_t)sizeof ck;
	ck.serial = e->u.file_http.serial;
	ck.entry = e->u.file_http.entry;
	ck.url = e->u.file_http.url;
	file_bytes(f, 0u, f->size, bytes);
	if (wrong) {
		memset(bytes, 0, (size_t)f->size);
	}
	ck.offset = kpnp_file_off_of(0u);
	ck.data = kpnp_span_of(bytes, (size_t)half);
	p.bad_answers += kpnp_client_file_bytes(p.c.c, &ck) == KPNP_OK ? 0u : 1u;
	ck.offset = kpnp_file_off_of(half);
	ck.data = kpnp_span_of(bytes + half, (size_t)(f->size - half));
	p.bad_answers += kpnp_client_file_bytes(p.c.c, &ck) == KPNP_OK ? 0u : 1u;
	memset(&ref, 0, sizeof ref);
	ref.size = (uint32_t)sizeof ref;
	ref.serial = e->u.file_http.serial;
	ref.entry = e->u.file_http.entry;
	ref.url = e->u.file_http.url;
	p.bad_answers += kpnp_client_file_done(p.c.c, &ref) == KPNP_OK ? 0u : 1u;
}

static void fail_http(const kpnp_client_event *e)
{
	kpnp_file_ref ref;

	memset(&ref, 0, sizeof ref);
	ref.size = (uint32_t)sizeof ref;
	ref.serial = e->u.file_http.serial;
	ref.entry = e->u.file_http.entry;
	ref.url = e->u.file_http.url;
	p.bad_answers += kpnp_client_file_fail(p.c.c, &ref) == KPNP_OK ? 0u : 1u;
}

static void http_event(const kpnp_client_event *e)
{
	p.http = *e;
	if (g_http_mode == HTTP_RIGHT || g_http_mode == HTTP_WRONG) {
		give_http(e, g_http_mode == HTTP_WRONG);
	} else if (g_http_mode == HTTP_FAIL) {
		fail_http(e);
	}
}

/* The held part of a resumed fetch (offsets 0 to from) given, wrong, or given up. */
static void resume_event(const kpnp_client_event *e)
{
	const kpnp_test_file *f = file_of(e->u.file_resume.entry);
	static uint8_t held[BUF_BYTES];
	kpnp_file_chunk ck;
	kpnp_file_ref ref;
	uint64_t from = e->u.file_resume.from.v;

	p.resume = *e;
	if (g_resume_mode == RESUME_HOLD) {
		return;
	}
	if (g_resume_mode == RESUME_FAIL) {
		memset(&ref, 0, sizeof ref);
		ref.size = (uint32_t)sizeof ref;
		ref.serial = e->u.file_resume.serial;
		ref.entry = e->u.file_resume.entry;
		p.bad_answers += kpnp_client_file_fail(p.c.c, &ref) == KPNP_OK ? 0u : 1u;
		return;
	}
	file_bytes(f, 0u, from, held);
	if (g_resume_mode == RESUME_WRONG) {
		held[0] = (uint8_t)~held[0];
	}
	memset(&ck, 0, sizeof ck);
	ck.size = (uint32_t)sizeof ck;
	ck.serial = e->u.file_resume.serial;
	ck.entry = e->u.file_resume.entry;
	ck.data = kpnp_span_of(held, (size_t)from);
	p.bad_answers += kpnp_client_file_bytes(p.c.c, &ck) == KPNP_OK ? 0u : 1u;
}

/* An in-band piece: the next one of the file, with the file's bytes. */
static void data_event(const kpnp_client_event *e)
{
	const kpnp_test_file *f = file_of(e->u.file_data.entry);
	uint64_t at = e->u.file_data.offset.v;
	size_t n = e->u.file_data.data.n;
	static uint8_t want[KPNP_FILEDATA_MAX];

	if (f == NULL || at != g_next || n == 0u || n > sizeof want || at + n > f->size) {
		g_bad = true;
		return;
	}
	file_bytes(f, at, at + n, want);
	if (memcmp(want, e->u.file_data.data.p, n) != 0) {
		g_bad = true;
	}
	if (at + n <= sizeof g_buf) {
		memcpy(g_buf + at, e->u.file_data.data.p, n);
	}
	g_next = at + n;
}

static void closed_event(const kpnp_client_event *e)
{
	p.c_closed = e->u.closed;
	p.c_text_n = e->u.closed.text.n < sizeof p.c_text ? e->u.closed.text.n : sizeof p.c_text;
	if (p.c_text_n != 0u) {
		memcpy(p.c_text, e->u.closed.text.p, p.c_text_n);
	}
	p.has_c_closed = true;
}

/* An event of the client: counted, and answered as the case's plan says. */
static void on_cevent(const kpnp_client_event *e)
{
	p.cev[e->kind < 24u ? e->kind : 0u]++;
	note_order(e->kind);
	switch (e->kind) {
	case KPNP_CEV_LEVEL:
		p.level = e->u.level.serial;
		break;
	case KPNP_CEV_READY:
		if (g_enter) {
			note(kpnp_client_enter(p.c.c, e->u.ready.serial));
		}
		break;
	case KPNP_CEV_FILE_WANT:
		if (p.want_n < 8u) {
			memcpy(p.want_text[p.want_n], e->u.file_want.path.text, (size_t)e->u.file_want.path.len + 1u);
			p.want_entry[p.want_n++] = e->u.file_want.entry.v;
		}
		answer_want(e);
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
	case KPNP_CEV_CLOSED:
		closed_event(e);
		break;
	default:
		break;
	}
}

/* Every event the client holds, to on_cevent; how many. */
static size_t take_all(void)
{
	size_t n = 0u;

	while (ch_next(&p.c) == KPNP_OK) {
		on_cevent(&p.c.ev);
		n++;
	}
	return n;
}

/* The game's answer to the latest KPNP_SEV_FILE_NEED: the bytes of its file, give of them (SIZE_MAX: all that
   max_bytes allows). The result of kpnp_server_file_bytes. */
static kpnp_result serve_need(size_t give)
{
	const kpnp_server_event *n = &p.need;
	const kpnp_test_file *f = file_of(n->u.file_need.entry);
	static uint8_t bytes[KPNP_FILEDATA_MAX];
	size_t len = give < n->u.file_need.max_bytes ? give : n->u.file_need.max_bytes;
	kpnp_file_chunk ck;
	kpnp_result r;

	TEST_ASSERT(f != NULL && len <= sizeof bytes);
	file_bytes(f, n->u.file_need.offset.v, n->u.file_need.offset.v + len, bytes);
	memset(&ck, 0, sizeof ck);
	ck.size = (uint32_t)sizeof ck;
	ck.serial = n->u.file_need.serial;
	ck.entry = n->u.file_need.entry;
	ck.offset = n->u.file_need.offset;
	ck.data = kpnp_span_of(bytes, len);
	p.has_need = false;
	r = kpnp_server_file_bytes(p.s.s, p.cid, &ck);
	p.serve_bad += r == KPNP_OK ? 0u : 1u;
	return r;
}

/* rounds rounds of: the client's events taken and answered by the plan, the game's needs served in full, the pump;
   it stops early when stop (a count of the client's events of kind) is reached; true when it was. */
static bool drive(size_t rounds, uint32_t kind, size_t stop)
{
	size_t k;

	for (k = 0u; k < rounds; k++) {
		(void)take_all();
		if (p.has_need) {
			(void)serve_need(SIZE_MAX);
		}
		if (kind != 0u && p.cev[kind] >= stop) {
			return true;
		}
		pump(1u);
	}
	return kind != 0u && p.cev[kind] >= stop;
}

/* The next event of the client, the pump run (up to rounds rounds) when none waits; KPNP_EMPTY otherwise. */
static kpnp_result cnext(size_t rounds)
{
	kpnp_result r = ch_next(&p.c);
	size_t k;

	for (k = 0u; r == KPNP_EMPTY && k < rounds; k++) {
		pump(1u);
		r = ch_next(&p.c);
	}
	return r;
}

/* The client's close: the call, then the pump until its CLOSED event is taken (the case's events go to
   on_cevent). */
static void client_close(void)
{
	TEST_CHECK(kpnp_client_close(p.c.c, kpnp_close_reason_of(KPNP_CLOSE_FINISHED), "bye") == KPNP_OK);
	drive(100u, KPNP_CEV_CLOSED, 1u);
}

static kpnp_level_serial serial_of(uint64_t v)
{
	return kpnp_level_serial_of(v);
}

/* The text of the client's CLOSED event holds s. */
static bool closed_text_has(const char *s)
{
	size_t n = strlen(s);
	size_t i;

	for (i = 0u; i + n <= p.c_text_n; i++) {
		if (memcmp(p.c_text + i, s, n) == 0) {
			return true;
		}
	}
	return false;
}

/* ---- the manifest ---- */

/* 12.1, REQ-MANIFEST-006: a manifest whose bodies pass the client's max_manifest is not sent: the connection closes
   with reason 2 and the client sees neither the level nor an entry. */
static void manifest_past_client_limit(void)
{
	fp_opts o = {0};
	size_t i;

	o.c_manifest = 4096u;
	fp_open(&o);
	for (i = 0u; i < 200u; i++) {
		file_set(i, 10u, KPNP_MANIFEST_IN_BAND, NULL);
	}
	TEST_CHECK(give_manifest(0u, 200u) == KPNP_OK); /* within the server's own max_manifest */
	TEST_CHECK(send_level() == KPNP_E_CLOSED);
	drive(30u, 0u, 0u);
	TEST_CHECK(p.has_s_closed && p.s_closed.reason.v == KPNP_CLOSE_LIMITS);
	TEST_CHECK(p.s_closed.cause == KPNP_CAUSE_CANNOT_HOLD);
	TEST_CHECK(p.has_c_closed && p.c_closed.reason.v == KPNP_CLOSE_LIMITS && p.c_closed.by_peer == 1u);
	TEST_CHECK(p.cev[KPNP_CEV_LEVEL] == 0u && p.cev[KPNP_CEV_FILE_WANT] == 0u);
	fp_close();
}

/* 12.1, REQ-MANIFEST-007: entries are numbered on from the calls before; a call with a folded repeat gives none of
   its entries, and its refusal does not move the numbering; the client is offered them in that order. */
static void manifest_numbered_in_order(void)
{
	fp_opts o = {0};
	kpnp_manifest_entry dup;
	static const char *const paths[3] = {"maps/a.bsp", "Pics/B.tga", "snd/c.wav"};
	size_t i;

	fp_open(&o);
	for (i = 0u; i < 3u; i++) {
		file_set(i, 10u + i, KPNP_MANIFEST_IN_BAND, paths[i]);
		g_plan[i].answer = KPNP_FILE_HAVE;
	}
	TEST_CHECK(give_manifest(0u, 2u) == KPNP_OK);
	TEST_CHECK(kpnp_test_file_entry(&g_files[2], g_text[2], &g_entry[2]) == KPNP_OK);
	dup = g_entry[1];
	dup.path = "PICS/b.TGA";
	g_entry[3] = g_entry[2];
	g_entry[4] = dup;
	TEST_CHECK(kpnp_server_manifest(p.s.s, &g_entry[3], 2u) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_server_manifest(p.s.s, &g_entry[2], 1u) == KPNP_OK);
	TEST_CHECK(kpnp_server_manifest(p.s.s, &g_entry[2], 1u) == KPNP_E_INVALID);
	TEST_CHECK(send_level() == KPNP_OK);
	drive(60u, KPNP_CEV_READY, 1u);
	TEST_CHECK(p.cev[KPNP_CEV_FILE_WANT] == 3u && p.want_n == 3u && p.bad_answers == 0u);
	for (i = 0u; i < p.want_n && i < 3u; i++) {
		TEST_CHECK_(p.want_entry[i] == i && strcmp(p.want_text[i], paths[i]) == 0, "entry %u: %s", (unsigned)i,
		            p.want_text[i]);
	}
	fp_close();
}

/* 12.1, kpnp/kpnp.h: the manifest goes with the level: refused once the level is sent to a connection, taken again
   for the next level, and the client holds only what its level's calls gave. */
static void manifest_after_level_sent_refused(void)
{
	fp_opts o = {0};

	fp_open(&o);
	file_set(0u, 10u, 0u, NULL);
	file_set(1u, 10u, 0u, NULL);
	file_set(2u, 10u, 0u, NULL);
	g_plan[0].answer = KPNP_FILE_SKIP;
	TEST_CHECK(give_manifest(0u, 1u) == KPNP_OK);
	TEST_CHECK(give_manifest(1u, 1u) == KPNP_OK); /* before the level is sent: more of the same level */
	TEST_CHECK(kpnp_test_file_entry(&g_files[2], g_text[2], &g_entry[2]) == KPNP_OK);
	TEST_CHECK(send_level() == KPNP_OK);
	TEST_CHECK(kpnp_server_manifest(p.s.s, &g_entry[2], 1u) == KPNP_E_STATE);
	TEST_CHECK(sh_level(&p.s, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_CHECK(kpnp_server_manifest(p.s.s, &g_entry[2], 1u) == KPNP_OK); /* the next level is another */
	drive(60u, KPNP_CEV_READY, 1u);
	TEST_CHECK(p.cev[KPNP_CEV_FILE_WANT] == 2u);
	fp_close();
}

/* ---- answers ---- */

/* 12.2, 12.5, REQ-CHECK-001, REQ-CHECK-010: HAVE of an entry whose path a client may not use fails it; for one with
   KPNP_MANIFEST_NEEDED the connection closes with reason 5, cause FILE, the text naming the path, after the event of
   the failure; one without it closes nothing. */
static void unsafe_path_needed_closes(void)
{
	fp_opts o = {0};
	size_t first_failed = 0u;
	size_t last_failed = 0u;
	size_t i;

	fp_open(&o);
	file_set(0u, 10u, KPNP_MANIFEST_NEEDED, "maps/ok.bsp");
	file_set(1u, 10u, 0u, "pics/AUX.tga");
	file_set(2u, 10u, KPNP_MANIFEST_NEEDED | KPNP_MANIFEST_IN_BAND, "../a.bsp");
	for (i = 0u; i < 3u; i++) {
		g_plan[i].answer = KPNP_FILE_HAVE;
	}
	TEST_CHECK(give_manifest(0u, 3u) == KPNP_OK);
	TEST_CHECK(send_level() == KPNP_OK);
	drive(80u, KPNP_CEV_CLOSED, 1u);
	TEST_CHECK(p.bad_answers == 0u && p.cev[KPNP_CEV_FILE_FAILED] == 2u);
	for (i = 0u; i < p.order_n; i++) {
		if (p.order[i] == KPNP_CEV_FILE_FAILED) {
			first_failed = first_failed == 0u ? i : first_failed;
			last_failed = i;
		}
	}
	TEST_CHECK(first_failed != 0u && last_failed > first_failed && p.order[p.order_n - 1u] == KPNP_CEV_CLOSED);
	TEST_CHECK(p.has_c_closed && p.c_closed.reason.v == KPNP_CLOSE_FILE && p.c_closed.cause == KPNP_CAUSE_FILE);
	TEST_CHECK(closed_text_has("../a.bsp") && !closed_text_has("AUX"));
	TEST_CHECK(p.has_s_closed && p.s_closed.reason.v == KPNP_CLOSE_FILE && p.s_closed.cause == KPNP_CAUSE_PEER);
	{
		kpnp_file_ref ref;

		memset(&ref, 0, sizeof ref);
		ref.size = (uint32_t)sizeof ref;
		ref.serial = serial_of(1u);
		TEST_CHECK(kpnp_client_file_done(p.c.c, &ref) == KPNP_E_CLOSED); /* the attempt is over */
	}
	fp_close();
}

/* 12.2-12.4, kpnp/kpnp.h: each answer's result: a serial other than the level's, an entry not offered yet or
   answered already, an entry the manifest does not have, an offset past the size, and a closed client. */
static void answer_results(void)
{
	fp_opts o = {0};
	kpnp_file_answer a;
	size_t i;

	fp_open(&o);
	for (i = 0u; i < 100u; i++) {
		file_set(i, 10u, 0u, NULL);
	}
	TEST_CHECK(give_manifest(0u, 100u) == KPNP_OK);
	TEST_CHECK(send_level() == KPNP_OK);
	memset(&a, 0, sizeof a);
	a.size = (uint32_t)sizeof a;
	a.serial = serial_of(1u);
	a.answer = KPNP_FILE_HAVE;
	a.entry = kpnp_entry_ix_of(0u);
	a.serial = serial_of(77u);
	TEST_CHECK(kpnp_client_file_answer(p.c.c, &a) == KPNP_E_STATE);
	a.serial = serial_of(1u);
	a.entry = kpnp_entry_ix_of(99u); /* the ring holds the first offers only */
	TEST_CHECK(kpnp_client_file_answer(p.c.c, &a) == KPNP_E_STATE);
	a.entry = kpnp_entry_ix_of(100000u);
	TEST_CHECK(kpnp_client_file_answer(p.c.c, &a) == KPNP_E_INVALID);
	a.entry = kpnp_entry_ix_of(0u);
	TEST_CHECK(kpnp_client_file_answer(p.c.c, &a) == KPNP_OK);
	TEST_CHECK(kpnp_client_file_answer(p.c.c, &a) == KPNP_E_STATE); /* answered already */
	a.entry = kpnp_entry_ix_of(1u);
	a.answer = KPNP_FILE_FETCH;
	a.from = kpnp_file_off_of(11u);
	TEST_CHECK(kpnp_client_file_answer(p.c.c, &a) == KPNP_E_INVALID); /* past the size of 10 */
	a.from = kpnp_file_off_of(0u);
	TEST_CHECK(kpnp_client_file_answer(p.c.c, &a) == KPNP_OK);
	TEST_CHECK(kpnp_client_close(p.c.c, kpnp_close_reason_of(KPNP_CLOSE_FINISHED), "bye") == KPNP_OK);
	a.entry = kpnp_entry_ix_of(2u);
	a.answer = KPNP_FILE_SKIP;
	TEST_CHECK(kpnp_client_file_answer(p.c.c, &a) == KPNP_E_CLOSED);
	fp_close();
}

/* 12.2, kpnp/kpnp.h: the natural loop (take an event, answer it, take the next) over 300 entries, some answered at
   once with a failure, always gets KPNP_OK. */
static void answer_loop_300(void)
{
	fp_opts o = {0};
	size_t wants = 0u;
	size_t bad = 0u;
	size_t guard;
	size_t i;

	fp_open(&o);
	for (i = 0u; i < 300u; i++) {
		file_set(i, 10u, 0u, NULL);
	}
	TEST_CHECK(give_manifest(0u, 300u) == KPNP_OK);
	TEST_CHECK(send_level() == KPNP_OK);
	for (guard = 0u; guard < 4000u && p.cev[KPNP_CEV_READY] == 0u; guard++) {
		kpnp_result r = cnext(5u);

		if (r != KPNP_OK) {
			continue;
		}
		p.cev[p.c.ev.kind < 24u ? p.c.ev.kind : 0u]++;
		if (p.c.ev.kind == KPNP_CEV_FILE_WANT) {
			kpnp_file_answer a;
			uint32_t e = p.c.ev.u.file_want.entry.v;

			memset(&a, 0, sizeof a);
			a.size = (uint32_t)sizeof a;
			a.serial = p.c.ev.u.file_want.serial;
			a.entry = p.c.ev.u.file_want.entry;
			a.answer = e % 3u == 0u ? KPNP_FILE_HAVE : (e % 3u == 1u ? KPNP_FILE_SKIP : KPNP_FILE_FETCH);
			bad += kpnp_client_file_answer(p.c.c, &a) == KPNP_OK ? 0u : 1u;
			wants++;
		}
	}
	TEST_CHECK(p.cev[KPNP_CEV_READY] == 1u);
	TEST_CHECK(wants == 300u && bad == 0u);
	(void)take_all();
	TEST_CHECK_(p.cev[KPNP_CEV_FILE_FAILED] == 100u, "failed %u", (unsigned)p.cev[KPNP_CEV_FILE_FAILED]);
	TEST_CHECK(p.first == KPNP_OK);
	fp_close();
}

/* kpnp/kpnp.h, the four file calls: while the client holds as many events as it can and the caller has taken none,
   an answer is KPNP_E_BUFFER and changes nothing; once events are taken the same answer passes. */
static void answer_buffer_when_events_left(void)
{
	fp_opts o = {0};
	kpnp_file_answer a;
	size_t i;
	size_t first = SIZE_MAX;

	fp_open(&o);
	for (i = 0u; i < 100u; i++) {
		file_set(i, 10u, 0u, NULL);
	}
	TEST_CHECK(give_manifest(0u, 100u) == KPNP_OK);
	TEST_CHECK(send_level() == KPNP_OK);
	memset(&a, 0, sizeof a);
	a.size = (uint32_t)sizeof a;
	a.serial = serial_of(1u);
	a.answer = KPNP_FILE_FETCH; /* no source: failed at once, an event */
	for (i = 0u; i < 60u && first == SIZE_MAX; i++) {
		kpnp_result r;

		a.entry = kpnp_entry_ix_of((uint32_t)i);
		r = kpnp_client_file_answer(p.c.c, &a);
		TEST_CHECK(r == KPNP_OK || r == KPNP_E_BUFFER);
		first = r == KPNP_E_BUFFER ? i : first;
	}
	TEST_ASSERT(first != SIZE_MAX && first > 0u);
	a.entry = kpnp_entry_ix_of((uint32_t)first);
	TEST_CHECK(kpnp_client_file_answer(p.c.c, &a) == KPNP_E_BUFFER); /* and nothing changed */
	for (i = 0u; i < 20u; i++) {
		TEST_CHECK(ch_next(&p.c) == KPNP_OK);
	}
	TEST_CHECK(kpnp_client_file_answer(p.c.c, &a) == KPNP_OK);
	TEST_CHECK(kpnp_client_file_answer(p.c.c, &a) == KPNP_E_STATE); /* answered now */
	fp_close();
}

/* ---- fetches ---- */

/* 12.4, REQ-HTTP-007: the bytes a GET gave are checked against the entry's size and SHA-256: wrong ones go on to the
   file in-band (the game is asked for it); right ones are done, and the game is asked for nothing. */
static void http_route(void)
{
	fp_opts o = {0};

	o.urls = 1u;
	fp_open(&o);
	file_set(0u, 3000u, KPNP_MANIFEST_IN_BAND, NULL);
	file_set(1u, 2000u, KPNP_MANIFEST_IN_BAND, NULL);
	g_plan[0].answer = g_plan[1].answer = KPNP_FILE_FETCH;
	TEST_CHECK(give_manifest(0u, 2u) == KPNP_OK);
	TEST_CHECK(send_level() == KPNP_OK);
	g_http_mode = HTTP_WRONG;
	drive(10u, KPNP_CEV_FILE_HTTP, 1u);
	TEST_CHECK(p.cev[KPNP_CEV_FILE_HTTP] == 1u);
	TEST_CHECK(p.http.u.file_http.base_url.n == strlen(URL_A) &&
	           memcmp(p.http.u.file_http.base_url.p, URL_A, strlen(URL_A)) == 0);
	TEST_CHECK(p.http.u.file_http.url == 1u); /* kpnp.h: the index in the server's list, plus 1 */
	TEST_CHECK(p.http.u.file_http.file_size == 3000u);
	TEST_CHECK(memcmp(p.http.u.file_http.hash.b, kpnp_test_file_hash(SEED, 0u, 3000u).b, 32u) == 0);
	g_http_mode = HTTP_RIGHT; /* the second entry's GET is a good one */
	drive(400u, KPNP_CEV_FILE_DONE, 2u);
	TEST_CHECK(p.cev[KPNP_CEV_FILE_DONE] == 2u && p.cev[KPNP_CEV_FILE_FAILED] == 0u);
	TEST_CHECK(p.needs[0] >= 1u && p.needs[1] == 0u);
	TEST_CHECK(!g_bad && p.bad_answers == 0u && p.serve_bad == 0u);
	TEST_CHECK(p.first == KPNP_OK);
	fp_close();
}

/* 12.4, kpnp/kpnp.h: a done or fail after the GET it names ended is KPNP_E_STATE, also when the next base URL's event
   has not been taken; the same call after that event is taken is for the GET of that URL. */
static void late_http_call_held_back(void)
{
	fp_opts o = {0};
	kpnp_file_ref ref;
	kpnp_file_chunk ck;
	static uint8_t over[200];

	o.urls = 2u;
	fp_open(&o);
	file_set(0u, 100u, KPNP_MANIFEST_IN_BAND, NULL);
	g_plan[0].answer = KPNP_FILE_FETCH;
	TEST_CHECK(give_manifest(0u, 1u) == KPNP_OK);
	TEST_CHECK(send_level() == KPNP_OK);
	drive(10u, KPNP_CEV_FILE_HTTP, 1u);
	TEST_ASSERT(p.cev[KPNP_CEV_FILE_HTTP] == 1u);
	memset(&ref, 0, sizeof ref);
	ref.size = (uint32_t)sizeof ref;
	ref.serial = p.http.u.file_http.serial;
	ref.entry = p.http.u.file_http.entry;
	ref.url = p.http.u.file_http.url;
	memset(&ck, 0, sizeof ck);
	ck.size = (uint32_t)sizeof ck;
	ck.serial = ref.serial;
	ck.entry = ref.entry;
	ck.url = ref.url;
	ck.data = kpnp_span_of(over, 101u); /* past the size */
	TEST_CHECK(kpnp_client_file_bytes(p.c.c, &ck) == KPNP_DISCARDED); /* that GET is over */
	TEST_CHECK(kpnp_client_file_done(p.c.c, &ref) == KPNP_E_STATE);   /* the next URL's event is not taken */
	TEST_CHECK(kpnp_client_file_fail(p.c.c, &ref) == KPNP_E_STATE);
	ck.data = kpnp_span_of(over, 10u);
	TEST_CHECK(kpnp_client_file_bytes(p.c.c, &ck) == KPNP_E_STATE);
	drive(10u, KPNP_CEV_FILE_HTTP, 2u);
	TEST_ASSERT(p.cev[KPNP_CEV_FILE_HTTP] == 2u);
	TEST_CHECK(memcmp(p.http.u.file_http.base_url.p, URL_B, strlen(URL_B)) == 0);
	TEST_CHECK(p.http.u.file_http.url == 2u);
	ref.url = 2u;
	TEST_CHECK(kpnp_client_file_fail(p.c.c, &ref) == KPNP_OK); /* the GET of the second URL */
	TEST_CHECK(kpnp_client_file_fail(p.c.c, &ref) == KPNP_E_STATE);
	drive(200u, KPNP_CEV_FILE_DONE, 1u); /* then in-band */
	TEST_CHECK(p.cev[KPNP_CEV_FILE_DONE] == 1u && !g_bad && p.needs[0] >= 1u);
	fp_close();
}

/* 12.3, 12.5: a resumed fetch gives FILE_RESUME with the part held: the bytes given make the whole file's hash, and
   the rest is asked of the game from there; failing the held part fetches from 0; wrong held bytes fail the entry. */
static void resume_event_cases(void)
{
	fp_opts o = {0};

	fp_open(&o);
	file_set(0u, 5000u, KPNP_MANIFEST_IN_BAND, NULL);
	g_plan[0].answer = KPNP_FILE_FETCH;
	g_plan[0].from = 2000u;
	g_resume_mode = RESUME_RIGHT;
	g_next = 2000u;
	TEST_CHECK(give_manifest(0u, 1u) == KPNP_OK);
	TEST_CHECK(send_level() == KPNP_OK);
	drive(300u, KPNP_CEV_FILE_DONE, 1u);
	TEST_CHECK(p.cev[KPNP_CEV_FILE_RESUME] == 1u && p.resume.u.file_resume.from.v == 2000u);
	TEST_CHECK(p.cev[KPNP_CEV_FILE_DONE] == 1u && !g_bad && g_next == 5000u && p.bad_answers == 0u);
	fp_close();

	fp_open(&o);
	file_set(0u, 5000u, KPNP_MANIFEST_IN_BAND, NULL);
	g_plan[0].answer = KPNP_FILE_FETCH;
	g_plan[0].from = 2000u;
	g_resume_mode = RESUME_FAIL;
	TEST_CHECK(give_manifest(0u, 1u) == KPNP_OK);
	TEST_CHECK(send_level() == KPNP_OK);
	drive(300u, KPNP_CEV_FILE_DONE, 1u);
	TEST_CHECK(p.cev[KPNP_CEV_FILE_DONE] == 1u && !g_bad && g_next == 5000u && p.bad_answers == 0u);
	fp_close();

	fp_open(&o);
	file_set(0u, 5000u, KPNP_MANIFEST_IN_BAND, NULL);
	g_plan[0].answer = KPNP_FILE_FETCH;
	g_plan[0].from = 2000u;
	g_resume_mode = RESUME_WRONG;
	g_next = 2000u;
	TEST_CHECK(give_manifest(0u, 1u) == KPNP_OK);
	TEST_CHECK(send_level() == KPNP_OK);
	drive(300u, KPNP_CEV_FILE_FAILED, 1u);
	TEST_CHECK(p.cev[KPNP_CEV_FILE_FAILED] == 1u && p.cev[KPNP_CEV_FILE_DONE] == 0u && !g_bad);
	fp_close();
}

/* 12.3, 4.5: a client with a window and a max_message of 4096 has a 100000-byte file in-band to its end: each ask is
   within what stream 1 takes, every answer of exactly max_bytes is taken, and nothing is a fault. */
static void small_window_big_file(void)
{
	fp_opts o = {0};

	o.c_window = 4096u;
	o.c_max_message = 4096u;
	fp_open(&o);
	file_set(0u, 100000u, KPNP_MANIFEST_IN_BAND, NULL);
	g_plan[0].answer = KPNP_FILE_FETCH;
	TEST_CHECK(give_manifest(0u, 1u) == KPNP_OK);
	TEST_CHECK(send_level() == KPNP_OK);
	drive(6000u, KPNP_CEV_FILE_DONE, 1u);
	TEST_CHECK(p.cev[KPNP_CEV_FILE_DONE] == 1u && !g_bad && g_next == 100000u);
	TEST_CHECK(p.serve_bad == 0u && p.bad_answers == 0u && p.first == KPNP_OK);
	TEST_CHECK(p.max_bytes > 0u && p.max_bytes <= 4096u);
	TEST_CHECK(p.sev[KPNP_SEV_CLOSED] == 0u && p.cev[KPNP_CEV_CLOSED] == 0u);
	fp_close();
}

/* 12.3: the client's ring and store full of FILE_DATA that the caller has not taken: the rest waits, none is
   dropped or counted dropped, the transfer ends whole when the events are taken. */
static void file_data_never_dropped(void)
{
	fp_opts o = {0};
	kpnp_conn_stats st;
	size_t k;

	fp_open(&o);
	file_set(0u, 100000u, KPNP_MANIFEST_IN_BAND, NULL);
	g_plan[0].answer = KPNP_FILE_FETCH;
	TEST_CHECK(give_manifest(0u, 1u) == KPNP_OK);
	TEST_CHECK(send_level() == KPNP_OK);
	drive(60u, KPNP_CEV_READY, 1u); /* the offer answered, READY taken: the fetch begins */
	for (k = 0u; k < 300u; k++) { /* the caller takes nothing, the game answers every ask with 1000 bytes */
		if (p.has_need) {
			(void)serve_need(1000u);
		}
		pump(1u);
	}
	memset(&st, 0, sizeof st);
	st.size = (uint32_t)sizeof st;
	TEST_CHECK(kpnp_client_conn_stats(p.c.c, &st) == KPNP_OK && st.events_dropped == 0u);
	drive(3000u, KPNP_CEV_FILE_DONE, 1u);
	TEST_CHECK(p.cev[KPNP_CEV_FILE_DONE] == 1u && !g_bad && g_next == 100000u);
	TEST_CHECK(kpnp_client_conn_stats(p.c.c, &st) == KPNP_OK && st.events_dropped == 0u);
	TEST_CHECK(p.max_bytes == KPNP_FILEDATA_MAX && p.serve_bad == 0u);
	TEST_CHECK(p.sev[KPNP_SEV_CLOSED] == 0u && p.cev[KPNP_CEV_CLOSED] == 0u && p.first == KPNP_OK);
	fp_close();
}

/* 12.3, 6.2: stream 1's send queue holds one whole FILEDATA, framed, at its greatest. */
static void s1_queue_holds_full_piece(void)
{
	kpnp_param_limits own;
	kpnp_delivery_limits d;
	kpnp_limits lim;
	kpnp_delivery_config cfg;
	size_t whole;

	memset(&lim, 0, sizeof lim);
	lim.size = (uint32_t)sizeof lim;
	lim.mtu = 1200u;
	lim.rate = kpnp_rate_of(1000000u);
	lim.window = 65536u;
	lim.max_message = 65536u;
	kpnp_endpump_own_limits(&lim, &own, &d);
	cfg = kpnp_endpump_delivery_config(KPNP_FROM_SERVER, kpnp_conn_id_of(1u), &d, 4096u, false);
	whole = kpnp_framed_size(kpnp_msg_type_of(KPNP_MSG_FILEDATA), (size_t)KPNP_FILES_DATA_HEAD_MAX + KPNP_FILEDATA_MAX);
	TEST_CHECK_(cfg.send_queue[1] >= whole, "queue %u, one piece %u", (unsigned)cfg.send_queue[1], (unsigned)whole);
}

/* ---- the pieces in flight (6.4, 12.3) ---- */

/* What kpnp_server.c gives a connection with a budget of 0 beyond its fixed part (S0_DEFAULT), and the least it
   accepts (S0_MIN): stream 0's send queue. */
#define S0_DEFAULT_BYTES ((size_t)262144u)
#define S0_MIN_BYTES ((size_t)34816u)
/* A file of about 24 pieces. */
#define FETCH_BYTES 390557u

/* One FILEDATA framed at its largest: what a server's stream 1 queue holds for each piece. */
static size_t piece_bytes(void)
{
	kpnp_param_limits own;
	kpnp_delivery_limits d;
	kpnp_delivery_config cfg;

	kpnp_endpump_own_limits(&p.s.lim, &own, &d);
	cfg = kpnp_endpump_delivery_config(KPNP_FROM_SERVER, kpnp_conn_id_of(1u), &d, 4096u, false);
	return cfg.send_queue[1];
}

/* The fixed part of the pair's server connection, at one piece: the default budget less stream 0's queue and the
   three pieces beyond the one. */
static size_t fixed_of_default(void)
{
	return p.s.s->conn_budget - p.s.s->s0_queue - 3u * piece_bytes();
}

/* File 0, in-band and size bytes, fetched: the level sent and the pump run until the game's first need. */
static void fetch_begin(uint64_t size)
{
	size_t k;

	file_set(0u, size, KPNP_MANIFEST_IN_BAND, NULL);
	g_plan[0].answer = KPNP_FILE_FETCH;
	TEST_ASSERT(give_manifest(0u, 1u) == KPNP_OK);
	TEST_ASSERT(send_level() == KPNP_OK);
	for (k = 0u; k < 200u && !p.has_need; k++) {
		(void)take_all();
		pump(1u);
	}
	TEST_ASSERT(p.has_need);
}

/* rounds rounds in which every need is served at once and the server's datagrams are polled and dropped: nothing
   reaches the client, so nothing of stream 1 is acknowledged. The needs served, and in *bytes the bytes given. */
static size_t serve_unacked(size_t rounds, uint64_t *bytes)
{
	size_t served = 0u;
	size_t k;

	*bytes = 0u;
	for (k = 0u; k < rounds; k++) {
		sh_out o;

		if (p.has_need) {
			size_t n = p.need.u.file_need.max_bytes;

			if (serve_need(SIZE_MAX) == KPNP_OK) {
				served++;
				*bytes += n;
			}
		}
		while (sh_poll(&p.s, p.cid, &o) == KPNP_OK) {
		}
		server_events();
		sh_at(&p.s, STEP_US);
		ch_at(&p.c, STEP_US);
	}
	return served;
}

/* The rest of the fetch begun, to the client's FILE_DONE; the rounds it took. */
static size_t fetch_finish(uint64_t size)
{
	size_t k = 0u;

	while (k < 6000u && !drive(1u, KPNP_CEV_FILE_DONE, 1u)) {
		k++;
	}
	TEST_CHECK(p.cev[KPNP_CEV_FILE_DONE] == 1u && !g_bad && g_next == size);
	TEST_CHECK(p.serve_bad == 0u && p.bad_answers == 0u && p.first == KPNP_OK);
	TEST_CHECK(p.sev[KPNP_SEV_CLOSED] == 0u && p.cev[KPNP_CEV_CLOSED] == 0u);
	return k;
}

/* 6.4, 12.3: with the default budget a server's stream 1 queue holds four pieces, and the budget grows by the three
   beyond the one, so stream 0's queue is the default's; the game is asked again before the first piece is
   acknowledged, four times within the client's window of 65536. */
static void four_pieces_in_flight(void)
{
	fp_opts o = {0};
	uint64_t bytes = 0u;

	fp_open(&o);
	TEST_CHECK(p.s.s->s1_queue == 4u * piece_bytes());
	TEST_CHECK(p.s.s->s0_queue == S0_DEFAULT_BYTES);
	fetch_begin(200000u);
	TEST_CHECK(serve_unacked(10u, &bytes) == 4u);
	TEST_CHECK_(bytes > 3u * KPNP_FILEDATA_MAX && bytes <= p.c.lim.window, "%u bytes in flight", (unsigned)bytes);
	(void)fetch_finish(200000u);
	fp_close();
}

/* kpnp/kpnp.h: a budget the caller set at the floor of one piece, the fixed part and the least stream 0 queue,
   still creates and still transfers a file, with one piece in flight (and the few bytes of the next that the queue
   has room for beside it); a byte less is KPNP_E_INVALID. */
static void floor_budget_one_piece(void)
{
	fp_opts o = {0};
	kpnp_server_config cfg;
	kpnp_server *s = NULL;
	uint64_t bytes = 0u;
	size_t served;
	size_t least;

	fp_open(&o);
	least = fixed_of_default() + S0_MIN_BYTES;
	fp_close();
	o.s_conn_budget = least;
	fp_open(&o);
	TEST_CHECK(p.s.s->s1_queue == piece_bytes() && p.s.s->s0_queue == S0_MIN_BYTES);
	cfg = p.s.cfg;
	cfg.conn_arena_budget = least - 1u;
	TEST_CHECK(kpnp_server_create(&cfg, &s) == KPNP_E_INVALID && s == NULL);
	fetch_begin(100000u);
	served = serve_unacked(10u, &bytes);
	TEST_CHECK_(served >= 1u && bytes >= KPNP_FILEDATA_MAX && bytes < piece_bytes(), "%u needs, %u bytes",
		(unsigned)served, (unsigned)bytes);
	(void)fetch_finish(100000u);
	fp_close();
}

/* An explicit budget well above the floor: one piece in flight, and stream 0's queue the budget less the fixed
   part. */
static void explicit_budget_one_piece(void)
{
	fp_opts o = {0};
	uint64_t bytes = 0u;
	size_t served;
	size_t fixed;

	fp_open(&o);
	fixed = fixed_of_default();
	o.s_conn_budget = p.s.s->conn_budget + MIB;
	fp_close();
	fp_open(&o);
	TEST_CHECK(p.s.s->s1_queue == piece_bytes());
	TEST_CHECK(p.s.s->s0_queue == o.s_conn_budget - fixed);
	fetch_begin(100000u);
	served = serve_unacked(10u, &bytes);
	TEST_CHECK_(served >= 1u && bytes >= KPNP_FILEDATA_MAX && bytes < piece_bytes(), "%u needs, %u bytes",
		(unsigned)served, (unsigned)bytes);
	(void)fetch_finish(100000u);
	fp_close();
}

/* 6.4: a client window below the queue bounds what is in flight: with a window of 20000 one whole piece and the part
   of a second the window leaves. */
static void window_bounds_pieces_in_flight(void)
{
	fp_opts o = {0};
	uint64_t bytes = 0u;
	size_t served;

	o.c_window = 20000u;
	fp_open(&o);
	fetch_begin(100000u);
	served = serve_unacked(10u, &bytes);
	TEST_CHECK_(served >= 2u && bytes > KPNP_FILEDATA_MAX && bytes < 20000u, "%u needs, %u bytes",
		(unsigned)served, (unsigned)bytes);
	(void)fetch_finish(100000u);
	fp_close();
}

/* Whether the server's due list names the connection at the harness time. */
static bool conn_due(void)
{
	kpnp_conn_id id;
	size_t n = 0u;

	return kpnp_server_due(p.s.s, p.s.now, &id, 1u, &n) == KPNP_OK && n == 1u && kpnp_conn_id_eq(id, p.cid);
}

/* pump with the server's connection polled only when its due list names it, as an engine that polls the list does.
   probe: a poll left out is made anyway, and must give no datagram and queue no event. */
static void pump_due(bool probe)
{
	sh_out o;
	kpnp_result r;
	size_t events;

	while ((r = ch_poll(&p.c, &o)) == KPNP_OK) {
		note(sh_dgram(&p.s, &p.from, kpnp_span_of(o.b, o.n)));
	}
	note(r);
	if (conn_due()) {
		while ((r = sh_poll(&p.s, p.cid, &o)) == KPNP_OK) {
			note(ch_dgram(&p.c, kpnp_span_of(o.b, o.n)));
		}
		note(r);
	} else {
		p.polls_skipped++;
		events = p.sev[KPNP_SEV_FILE_NEED];
		if (probe) {
			p.probe_bad += sh_poll(&p.s, p.cid, &o) == KPNP_EMPTY ? 0u : 1u;
			server_events();
			p.probe_bad += p.sev[KPNP_SEV_FILE_NEED] == events ? 0u : 1u;
		}
	}
	server_events();
	ch_at(&p.c, STEP_US);
	sh_at(&p.s, STEP_US);
}

/* The rest of the fetch begun, the server polled only when due (pump_due), each need served with at most give
   bytes (fewer than SIZE_MAX: and only every fourth round, as a slow game answers), to the client's FILE_DONE; the
   rounds. */
static size_t fetch_finish_due(uint64_t size, bool probe, size_t give)
{
	size_t k = 0u;

	while (k < 6000u) {
		(void)take_all();
		if (p.has_need && (give == SIZE_MAX || k % 4u == 0u)) {
			(void)serve_need(give);
		}
		if (p.cev[KPNP_CEV_FILE_DONE] != 0u) {
			break;
		}
		pump_due(probe);
		k++;
	}
	TEST_CHECK(p.cev[KPNP_CEV_FILE_DONE] == 1u && !g_bad && g_next == size);
	TEST_CHECK(p.serve_bad == 0u && p.first == KPNP_OK);
	return k;
}

/* 5.5, 12.3: a fetch of a file of many pieces with the server's connection polled only when its due list names it:
   each time stream 1 has room again (the client's acknowledgements, or an answer of fewer bytes than asked) and the
   game may be asked for more, the connection is due, and a poll it was not due for gives no datagram and asks for
   nothing; the fetch takes the rounds and needs that a server polled every round takes. */
static void fetch_polled_when_due(void)
{
	fp_opts o = {0};
	size_t every;
	size_t needs;
	size_t due;

	fp_open(&o);
	fetch_begin(FETCH_BYTES);
	every = fetch_finish(FETCH_BYTES);
	needs = p.needs[0];
	fp_close();
	fp_open(&o);
	fetch_begin(FETCH_BYTES);
	due = fetch_finish_due(FETCH_BYTES, true, SIZE_MAX);
	TEST_CHECK_(p.probe_bad == 0u, "%u of %u polls left out had work",
		(unsigned)p.probe_bad, (unsigned)p.polls_skipped);
	fp_close();
	fp_open(&o);
	fetch_begin(FETCH_BYTES);
	(void)fetch_finish_due(FETCH_BYTES, true, 1000u);
	TEST_CHECK_(p.probe_bad == 0u && p.polls_skipped != 0u, "answers of 1000 bytes: %u of %u polls left out had work",
		(unsigned)p.probe_bad, (unsigned)p.polls_skipped);
	fp_close();
	fp_open(&o);
	fetch_begin(FETCH_BYTES);
	due = fetch_finish_due(FETCH_BYTES, false, SIZE_MAX);
	TEST_CHECK_(due == every && p.needs[0] == needs, "%u rounds and %u needs polled when due, %u and %u polled "
		"every round", (unsigned)due, (unsigned)p.needs[0], (unsigned)every, (unsigned)needs);
	fp_close();
}

/* The rounds a fetch of FETCH_BYTES takes from the game's first need, with a server budget of budget (0: the
   default). */
static size_t fetch_rounds(size_t budget)
{
	fp_opts o = {0};
	size_t k;

	o.s_conn_budget = budget;
	fp_open(&o);
	fetch_begin(FETCH_BYTES);
	k = fetch_finish(FETCH_BYTES);
	fp_close();
	return k;
}

/* At the client's acknowledgement hold of 25 ms, four pieces in flight fetch a file in at most four tenths of the
   virtual time that one piece took (an explicit budget keeps one; two pieces would take about half). */
static void fetch_time_halves(void)
{
	fp_opts o = {0};
	size_t budget;
	size_t four;
	size_t one;

	fp_open(&o);
	TEST_ASSERT(p.c.lim.ack_delay.v == 25000u);
	budget = p.s.s->conn_budget;
	fp_close();
	four = fetch_rounds(0u);
	one = fetch_rounds(budget);
	TEST_MSG("%u bytes: %u ms with four pieces in flight, %u ms with one", FETCH_BYTES,
		(unsigned)(four * STEP_US / 1000u), (unsigned)(one * STEP_US / 1000u));
	TEST_CHECK_(four * 10u <= one * 4u, "four pieces %u rounds, one piece %u", (unsigned)four, (unsigned)one);
}

/* ---- the game's answers ---- */

/* A server and a connection played by hand, with a level sent: file 0 is in-band and 5000 bytes, file 1 is not,
   file 2 is in-band and 40000 bytes. */
static void hand_open(sh *g, sh_client *a)
{
	kpnp_manifest_entry e[3];
	char text[3][KPNP_PATH_MAX + 1u];
	kpnp_test_file f[3];

	sh_config(g, 1u);
	g->lim.max_manifest = 65536u;
	g->cfg.level_arena_budget = 0u;
	TEST_ASSERT(sh_create(g, KPNP_LEVEL_OPEN) == KPNP_OK && sh_classes_min(g) == KPNP_OK);
	TEST_ASSERT(sh_connected(g, a, 1u, 1000u) == KPNP_OK);
	memset(f, 0, sizeof f);
	f[0].seed = f[1].seed = f[2].seed = SEED;
	f[0].entry = 0u;
	f[1].entry = 1u;
	f[2].entry = 2u;
	f[0].size = 5000u;
	f[0].flags = KPNP_MANIFEST_IN_BAND;
	f[1].size = 10u; /* not in-band: a request for it is refused */
	f[2].size = 40000u;
	f[2].flags = KPNP_MANIFEST_IN_BAND;
	TEST_ASSERT(kpnp_test_file_entry(&f[0], text[0], &e[0]) == KPNP_OK);
	TEST_ASSERT(kpnp_test_file_entry(&f[1], text[1], &e[1]) == KPNP_OK);
	TEST_ASSERT(kpnp_test_file_entry(&f[2], text[2], &e[2]) == KPNP_OK);
	TEST_ASSERT(kpnp_server_manifest(g->s, e, 3u) == KPNP_OK);
	TEST_ASSERT(kpnp_server_level(g->s, a->cid, kpnp_entity_of(1u)) == KPNP_OK);
	(void)sh_poll_all(g, a->cid);
}

/* The client's FILEREQ for (serial 1, entry, from 0) sent, and the server polled. */
static void hand_request(sh *g, sh_client *a, uint64_t entry)
{
	uint8_t body[KPNP_FILES_REQ_MAX];
	size_t len = 0u;
	kpnp_filereq rq;

	memset(&rq, 0, sizeof rq);
	rq.size = (uint32_t)sizeof rq;
	rq.serial = serial_of(1u);
	rq.entry = entry;
	TEST_ASSERT(kpnp_filereq_write(&rq, kpnp_mspan_of(body, sizeof body), &len) == KPNP_OK);
	TEST_ASSERT(sh_send(g, a, KPNP_MSG_FILEREQ, body, len) == KPNP_OK);
	(void)sh_poll_all(g, a->cid);
}

/* 12.3: a connection played by hand asks for a file; each ask is answered with exactly max_bytes, which the
   server takes, also when a refusal for another request was queued between (the answer to the ask it replaced is
   KPNP_E_STATE, and the next ask is a whole one). */
static void need_exact_max_bytes(void)
{
	static sh g;
	static uint8_t bytes[KPNP_FILEDATA_MAX];
	sh_client a;
	kpnp_file_chunk ck;
	uint64_t given = 0u;
	size_t guard;

	hand_open(&g, &a);
	hand_request(&g, &a, 0u);
	TEST_ASSERT(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_FILE_NEED);
	memset(&ck, 0, sizeof ck);
	ck.size = (uint32_t)sizeof ck;
	ck.serial = g.ev.u.file_need.serial;
	ck.entry = g.ev.u.file_need.entry;
	ck.offset = g.ev.u.file_need.offset;
	ck.data = kpnp_span_of(bytes, g.ev.u.file_need.max_bytes);
	hand_request(&g, &a, 1u); /* the other entry replaces it, and its refusal is queued at the poll */
	TEST_CHECK(kpnp_server_file_bytes(g.s, a.cid, &ck) == KPNP_E_STATE);
	hand_request(&g, &a, 0u);
	for (guard = 0u; guard < 20u && given < 5000u; guard++) {
		size_t room;

		if (sh_next(&g) != KPNP_OK || g.ev.kind != KPNP_SEV_FILE_NEED) {
			break;
		}
		room = g.ev.u.file_need.max_bytes;
		TEST_CHECK(g.ev.u.file_need.offset.v == given && room > 0u && room <= 5000u - given);
		kpnp_test_file_bytes(SEED, 0u, given, bytes, room);
		ck.serial = g.ev.u.file_need.serial;
		ck.entry = g.ev.u.file_need.entry;
		ck.offset = g.ev.u.file_need.offset;
		ck.data = kpnp_span_of(bytes, room);
		TEST_CHECK(kpnp_server_file_bytes(g.s, a.cid, &ck) == KPNP_OK);
		given += room;
		(void)sh_poll_all(&g, a.cid);
	}
	TEST_CHECK(given == 5000u);
	ck.offset = kpnp_file_off_of(given);
	ck.data = kpnp_span_of(bytes, 1u);
	TEST_CHECK(kpnp_server_file_bytes(g.s, a.cid, &ck) == KPNP_E_STATE); /* nothing is asked any more */
	TEST_CHECK(sh_destroy(&g));
}

/* The game's answer to the latest need of g, n bytes of file 2 from the need's offset. */
static kpnp_result answer_need(sh *g, sh_client *a, size_t n)
{
	static uint8_t bytes[KPNP_FILEDATA_MAX + 1u];
	kpnp_file_chunk ck;

	TEST_ASSERT(n <= sizeof bytes);
	kpnp_test_file_bytes(SEED, 2u, g->ev.u.file_need.offset.v, bytes, n);
	memset(&ck, 0, sizeof ck);
	ck.size = (uint32_t)sizeof ck;
	ck.serial = g->ev.u.file_need.serial;
	ck.entry = g->ev.u.file_need.entry;
	ck.offset = g->ev.u.file_need.offset;
	ck.data = kpnp_span_of(bytes, n);
	return kpnp_server_file_bytes(g->s, a->cid, &ck);
}

/* 12.3, kpnp/kpnp.h, kpnp_server_file_bytes: one byte more than max_bytes is KPNP_E_BUFFER and nothing is sent,
   whether 16384 bounded the ask or stream 1's room did; then max_bytes is taken. No data is KPNP_E_INVALID. */
static void need_one_byte_more(void)
{
	static sh g;
	sh_client a;
	size_t max;

	hand_open(&g, &a);
	hand_request(&g, &a, 2u);
	TEST_ASSERT(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_FILE_NEED);
	max = g.ev.u.file_need.max_bytes;
	TEST_CHECK(max == KPNP_FILEDATA_MAX && g.ev.u.file_need.offset.v == 0u); /* stream 1 holds a whole piece */
	TEST_CHECK(answer_need(&g, &a, 0u) == KPNP_E_INVALID);
	TEST_CHECK(answer_need(&g, &a, max + 1u) == KPNP_E_BUFFER);
	TEST_CHECK(sh_poll_all(&g, a.cid) == 0u);
	TEST_CHECK(answer_need(&g, &a, max) == KPNP_OK);
	(void)sh_poll_all(&g, a.cid);
	/* the piece stays in stream 1's queue until the client acknowledges it, so the next ask is bounded by the room */
	TEST_ASSERT(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_FILE_NEED);
	max = g.ev.u.file_need.max_bytes;
	TEST_CHECK(g.ev.u.file_need.offset.v == KPNP_FILEDATA_MAX && max > 0u && max < 40000u - KPNP_FILEDATA_MAX);
	TEST_CHECK(answer_need(&g, &a, max + 1u) == KPNP_E_BUFFER);
	TEST_CHECK(sh_poll_all(&g, a.cid) == 0u);
	TEST_CHECK(answer_need(&g, &a, max) == KPNP_OK);
	TEST_CHECK(sh_destroy(&g));
}

/* 12.3: the game's calls for a connection whose HELLO is not read are KPNP_E_STATE (nothing has been asked). */
static void file_calls_before_hello(void)
{
	static sh g;
	sh_client a;
	kpnp_file_chunk ck;
	kpnp_file_ref ref;
	static const uint8_t byte = 1u;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK && sh_classes_min(&g) == KPNP_OK);
	TEST_ASSERT(sh_accept(&g, &a, 1u, 1000u) == KPNP_OK);
	memset(&ck, 0, sizeof ck);
	ck.size = (uint32_t)sizeof ck;
	ck.serial = serial_of(1u);
	ck.data = kpnp_span_of(&byte, 1u);
	memset(&ref, 0, sizeof ref);
	ref.size = (uint32_t)sizeof ref;
	ref.serial = serial_of(1u);
	(void)sh_poll_all(&g, a.cid); /* the poll's own step finds nothing to send before the HELLO */
	TEST_CHECK(kpnp_server_file_bytes(g.s, a.cid, &ck) == KPNP_E_STATE);
	TEST_CHECK(kpnp_server_file_fail(g.s, a.cid, &ref) == KPNP_E_STATE);
	TEST_CHECK(sh_destroy(&g));
}

/* 11.2, 12.3: a level begun ends the transfers: the answer to an ask of the level before is KPNP_E_STATE, also
   after the new level is sent, and the new level's transfers begin again. */
static void level_begin_drops_transfers(void)
{
	fp_opts o = {0};
	kpnp_file_ref ref;

	fp_open(&o);
	file_set(0u, 5000u, KPNP_MANIFEST_IN_BAND, NULL);
	g_plan[0].answer = KPNP_FILE_FETCH;
	TEST_CHECK(give_manifest(0u, 1u) == KPNP_OK);
	TEST_CHECK(send_level() == KPNP_OK);
	for (size_t k = 0u; k < 200u && !p.has_need; k++) {
		(void)take_all();
		pump(1u);
	}
	TEST_ASSERT(p.has_need);
	TEST_CHECK(sh_level(&p.s, KPNP_LEVEL_OPEN) == KPNP_OK && sh_classes_min(&p.s) == KPNP_OK);
	memset(&ref, 0, sizeof ref);
	ref.size = (uint32_t)sizeof ref;
	ref.serial = p.need.u.file_need.serial;
	ref.entry = p.need.u.file_need.entry;
	TEST_CHECK(serve_need(SIZE_MAX) == KPNP_E_STATE);
	TEST_CHECK(kpnp_server_file_fail(p.s.s, p.cid, &ref) == KPNP_E_STATE);
	p.has_need = false;
	TEST_CHECK(send_level() == KPNP_OK);
	TEST_CHECK(kpnp_server_file_fail(p.s.s, p.cid, &ref) == KPNP_E_STATE);
	fp_close();
}

/* kpnp.h, kpnp_client_file_bytes, _done and _fail: a call names the GET it is for by the url of its FILE_HTTP event,
   and 0 for a FILE_RESUME. One for an earlier URL of the entry, for a URL not yet given, or with 0 while a GET is
   open is KPNP_E_STATE and changes nothing: the call that names the open fetch is then taken. */
static void late_http_call_of_earlier_url(void)
{
	fp_opts o = {0};
	kpnp_file_ref ref;
	kpnp_file_chunk ck;
	static uint8_t over[16];

	o.urls = 2u;
	fp_open(&o);
	file_set(0u, 100u, KPNP_MANIFEST_IN_BAND, NULL);
	g_plan[0].answer = KPNP_FILE_FETCH;
	TEST_CHECK(give_manifest(0u, 1u) == KPNP_OK);
	TEST_CHECK(send_level() == KPNP_OK);
	drive(10u, KPNP_CEV_FILE_HTTP, 1u);
	TEST_ASSERT(p.cev[KPNP_CEV_FILE_HTTP] == 1u && p.http.u.file_http.url == 1u);
	memset(&ref, 0, sizeof ref);
	ref.size = (uint32_t)sizeof ref;
	ref.serial = p.http.u.file_http.serial;
	ref.entry = p.http.u.file_http.entry;
	memset(&ck, 0, sizeof ck);
	ck.size = (uint32_t)sizeof ck;
	ck.serial = ref.serial;
	ck.entry = ref.entry;
	ck.data = kpnp_span_of(over, 10u);
	TEST_CHECK(kpnp_client_file_bytes(p.c.c, &ck) == KPNP_E_STATE); /* url 0 while the GET of url 1 is open */
	TEST_CHECK(kpnp_client_file_done(p.c.c, &ref) == KPNP_E_STATE);
	ref.url = 2u;
	ck.url = 2u;
	TEST_CHECK(kpnp_client_file_bytes(p.c.c, &ck) == KPNP_E_STATE); /* a URL not yet given */
	TEST_CHECK(kpnp_client_file_fail(p.c.c, &ref) == KPNP_E_STATE);
	ref.url = 5u; /* past the four a server can give (kpnp.h: a url names a GET or is 0) */
	TEST_CHECK(kpnp_client_file_done(p.c.c, &ref) == KPNP_E_STATE);
	ref.url = UINT32_MAX;
	TEST_CHECK(kpnp_client_file_fail(p.c.c, &ref) == KPNP_E_STATE);
	ref.url = 1u;
	ck.url = 1u;
	TEST_CHECK(kpnp_client_file_bytes(p.c.c, &ck) == KPNP_OK); /* nothing was changed by those */
	TEST_CHECK(kpnp_client_file_fail(p.c.c, &ref) == KPNP_OK);
	drive(10u, KPNP_CEV_FILE_HTTP, 2u);
	TEST_ASSERT(p.cev[KPNP_CEV_FILE_HTTP] == 2u && p.http.u.file_http.url == 2u);
	ck.offset = kpnp_file_off_of(0u);
	TEST_CHECK(kpnp_client_file_bytes(p.c.c, &ck) == KPNP_E_STATE); /* the late call of url 1 */
	TEST_CHECK(kpnp_client_file_done(p.c.c, &ref) == KPNP_E_STATE);
	TEST_CHECK(kpnp_client_file_fail(p.c.c, &ref) == KPNP_E_STATE);
	ref.url = 2u;
	TEST_CHECK(kpnp_client_file_fail(p.c.c, &ref) == KPNP_OK);
	TEST_CHECK(p.first == KPNP_OK);
	fp_close();
}

/* As above, for the same entry of the next level: a call with a url of 1 to 4 after the FILE_RESUME of the entry is
   KPNP_E_STATE (a GET is not the resume); the call with url 0 is taken. */
static void late_http_call_after_resume(void)
{
	fp_opts o = {0};
	kpnp_file_ref ref;
	kpnp_file_chunk ck;
	static uint8_t held[100];
	uint32_t url;

	o.urls = 1u;
	fp_open(&o);
	file_set(0u, 5000u, KPNP_MANIFEST_IN_BAND, NULL);
	g_plan[0].answer = KPNP_FILE_FETCH;
	TEST_CHECK(give_manifest(0u, 1u) == KPNP_OK);
	TEST_CHECK(send_level() == KPNP_OK);
	drive(10u, KPNP_CEV_FILE_HTTP, 1u);
	TEST_ASSERT(p.cev[KPNP_CEV_FILE_HTTP] == 1u);
	TEST_ASSERT(sh_level(&p.s, KPNP_LEVEL_OPEN) == KPNP_OK && sh_classes_min(&p.s) == KPNP_OK);
	g_plan[0].from = 100u; /* the entry of the new level is resumed */
	TEST_CHECK(give_manifest(0u, 1u) == KPNP_OK);
	TEST_CHECK(send_level() == KPNP_OK);
	drive(20u, KPNP_CEV_FILE_RESUME, 1u);
	TEST_ASSERT(p.cev[KPNP_CEV_FILE_RESUME] == 1u);
	memset(&ref, 0, sizeof ref);
	ref.size = (uint32_t)sizeof ref;
	ref.serial = p.resume.u.file_resume.serial;
	ref.entry = p.resume.u.file_resume.entry;
	memset(&ck, 0, sizeof ck);
	ck.size = (uint32_t)sizeof ck;
	ck.serial = ref.serial;
	ck.entry = ref.entry;
	ck.data = kpnp_span_of(held, sizeof held);
	for (url = 1u; url <= 4u; url++) {
		ref.url = url;
		ck.url = url;
		TEST_CHECK(kpnp_client_file_bytes(p.c.c, &ck) == KPNP_E_STATE);
		TEST_CHECK(kpnp_client_file_done(p.c.c, &ref) == KPNP_E_STATE);
		TEST_CHECK(kpnp_client_file_fail(p.c.c, &ref) == KPNP_E_STATE);
	}
	ref.url = 0u;
	TEST_CHECK(kpnp_client_file_fail(p.c.c, &ref) == KPNP_OK); /* the resume's own call is taken */
	TEST_CHECK(p.first == KPNP_OK);
	fp_close();
}

/* kpnp.h, kpnp_file_ref and kpnp_file_chunk: a non-zero pad is KPNP_E_INVALID on a connected client and on a
   connected server, and a server's call with a url that is not 0 is KPNP_E_INVALID; the need stays open. */
static void file_call_pad_and_url(void)
{
	fp_opts o = {0};
	kpnp_file_ref ref;
	kpnp_file_chunk ck;
	static uint8_t bytes[100];
	size_t k;

	o.urls = 1u;
	fp_open(&o);
	file_set(0u, 100u, KPNP_MANIFEST_IN_BAND, NULL);
	g_plan[0].answer = KPNP_FILE_FETCH;
	TEST_CHECK(give_manifest(0u, 1u) == KPNP_OK);
	TEST_CHECK(send_level() == KPNP_OK);
	drive(10u, KPNP_CEV_FILE_HTTP, 1u);
	TEST_ASSERT(p.cev[KPNP_CEV_FILE_HTTP] == 1u);
	memset(&ref, 0, sizeof ref);
	ref.size = (uint32_t)sizeof ref;
	ref.serial = p.http.u.file_http.serial;
	ref.entry = p.http.u.file_http.entry;
	ref.url = p.http.u.file_http.url;
	memset(&ck, 0, sizeof ck);
	ck.size = (uint32_t)sizeof ck;
	ck.serial = ref.serial;
	ck.entry = ref.entry;
	ck.url = ref.url;
	ck.data = kpnp_span_of(bytes, 10u);
	ref.pad = 1u;
	ck.pad = 1u;
	TEST_CHECK(kpnp_client_file_bytes(p.c.c, &ck) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_client_file_done(p.c.c, &ref) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_client_file_fail(p.c.c, &ref) == KPNP_E_INVALID);
	ref.pad = 0u;
	ck.pad = 0u;
	TEST_CHECK(kpnp_client_file_fail(p.c.c, &ref) == KPNP_OK); /* the GET was left as it was; in-band next */
	for (k = 0u; k < 30u && !p.has_need; k++) {
		(void)take_all();
		pump(1u);
	}
	TEST_ASSERT(p.has_need);
	ck.serial = p.need.u.file_need.serial;
	ck.entry = p.need.u.file_need.entry;
	ck.offset = p.need.u.file_need.offset;
	ref.serial = ck.serial;
	ref.entry = ck.entry;
	ck.url = 1u;
	ref.url = 1u;
	TEST_CHECK(kpnp_server_file_bytes(p.s.s, p.cid, &ck) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_server_file_fail(p.s.s, p.cid, &ref) == KPNP_E_INVALID);
	ck.url = 0u;
	ref.url = 0u;
	ck.pad = 1u;
	ref.pad = 1u;
	TEST_CHECK(kpnp_server_file_bytes(p.s.s, p.cid, &ck) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_server_file_fail(p.s.s, p.cid, &ref) == KPNP_E_INVALID);
	TEST_CHECK(serve_need(SIZE_MAX) == KPNP_OK); /* the need is still open */
	drive(200u, KPNP_CEV_FILE_DONE, 1u);
	TEST_CHECK(p.cev[KPNP_CEV_FILE_DONE] == 1u && !g_bad && p.serve_bad == 0u);
	fp_close();
}

/* ---- a level change ---- */

/* 11.2, kpnp/kpnp.h: once a LEVEL has come, the bytes, done or fail of a fetch of the level before are KPNP_E_STATE,
   whether or not the caller has taken the LEVEL event. */
static void late_bytes_after_level(void)
{
	fp_opts o = {0};
	kpnp_file_ref ref;
	kpnp_file_chunk ck;
	static uint8_t bytes[100];

	o.urls = 1u;
	fp_open(&o);
	file_set(0u, 100u, KPNP_MANIFEST_IN_BAND, NULL);
	g_plan[0].answer = KPNP_FILE_FETCH;
	TEST_CHECK(give_manifest(0u, 1u) == KPNP_OK);
	TEST_CHECK(send_level() == KPNP_OK);
	drive(20u, KPNP_CEV_FILE_HTTP, 1u);
	TEST_ASSERT(p.cev[KPNP_CEV_FILE_HTTP] == 1u);
	memset(&ref, 0, sizeof ref);
	ref.size = (uint32_t)sizeof ref;
	ref.serial = p.http.u.file_http.serial;
	ref.entry = p.http.u.file_http.entry;
	ref.url = p.http.u.file_http.url;
	memset(&ck, 0, sizeof ck);
	ck.size = (uint32_t)sizeof ck;
	ck.serial = ref.serial;
	ck.entry = ref.entry;
	ck.url = ref.url;
	ck.data = kpnp_span_of(bytes, 10u);
	TEST_CHECK(kpnp_client_file_bytes(p.c.c, &ck) == KPNP_OK); /* the GET is going */
	TEST_ASSERT(sh_level(&p.s, KPNP_LEVEL_OPEN) == KPNP_OK && sh_classes_min(&p.s) == KPNP_OK);
	TEST_ASSERT(send_level() == KPNP_OK);
	ck.offset = kpnp_file_off_of(10u);
	TEST_CHECK(kpnp_client_file_bytes(p.c.c, &ck) == KPNP_E_STATE);
	TEST_CHECK(kpnp_client_file_done(p.c.c, &ref) == KPNP_E_STATE);
	TEST_CHECK(kpnp_client_file_fail(p.c.c, &ref) == KPNP_E_STATE);
	ref.serial = serial_of(2u); /* the new level's serial, the same entry number */
	TEST_CHECK(kpnp_client_file_done(p.c.c, &ref) == KPNP_E_STATE);
	fp_close();
}

/* 11.2, 12.3: FILEDATA queued before a LEVEL, which arrives after it, is counted (stale) and gives no event. */
static void stale_filedata_counted(void)
{
	fp_opts o = {0};
	sh_out d1[8];
	sh_out d2[8];
	size_t n1 = 0u;
	size_t n2 = 0u;
	const kpnp_conn_summary *sum;
	size_t before;
	size_t i;

	fp_open(&o);
	file_set(0u, 40000u, KPNP_MANIFEST_IN_BAND, NULL);
	g_plan[0].answer = KPNP_FILE_FETCH;
	TEST_CHECK(give_manifest(0u, 1u) == KPNP_OK);
	TEST_CHECK(send_level() == KPNP_OK);
	drive(400u, KPNP_CEV_FILE_DATA, 1u);
	TEST_ASSERT(p.cev[KPNP_CEV_FILE_DATA] >= 1u);
	for (i = 0u; i < 100u && !p.has_need; i++) {
		(void)take_all();
		pump(1u);
	}
	TEST_ASSERT(p.has_need);
	(void)take_all();
	TEST_CHECK(serve_need(SIZE_MAX) == KPNP_OK); /* queued on stream 1; not yet carried */
	while (n1 < 8u && sh_poll(&p.s, p.cid, &d1[n1]) == KPNP_OK) {
		n1++;
	}
	TEST_ASSERT(n1 > 0u);
	TEST_ASSERT(sh_level(&p.s, KPNP_LEVEL_OPEN) == KPNP_OK && sh_classes_min(&p.s) == KPNP_OK);
	TEST_ASSERT(kpnp_server_level(p.s.s, p.cid, kpnp_entity_of(1u)) == KPNP_OK);
	while (n2 < 8u && sh_poll(&p.s, p.cid, &d2[n2]) == KPNP_OK) {
		n2++;
	}
	TEST_ASSERT(n2 > 0u);
	before = p.cev[KPNP_CEV_FILE_DATA];
	for (i = 0u; i < n2; i++) {
		note(ch_dgram(&p.c, kpnp_span_of(d2[i].b, d2[i].n)));
	}
	for (i = 0u; i < n1; i++) {
		note(ch_dgram(&p.c, kpnp_span_of(d1[i].b, d1[i].n)));
	}
	g_next = UINT64_MAX; /* a FILE_DATA now would be out of order: the case must see none */
	drive(40u, 0u, 0u);
	TEST_CHECK(p.cev[KPNP_CEV_LEVEL] == 2u);
	TEST_CHECK(p.cev[KPNP_CEV_FILE_DATA] == before && !g_bad);
	client_close();
	sum = p.c_closed.summary;
	TEST_CHECK(p.has_c_closed && sum != NULL);
	TEST_CHECK(sum != NULL && sum->diag_counts[KPNP_DIAG_FILEDATA_STALE] == 1u);
	fp_close();
}

/* 12.2: the close for a lost entry sets this side's cause only when its own close took effect: one that a close
   of this side's before it prevented keeps that close's cause (CALLER); otherwise the cause is FILE. */
static void close_cause_only_when_close_took(void)
{
	fp_opts o = {0};
	kpnp_client *c;

	fp_open(&o);
	file_set(0u, 10u, KPNP_MANIFEST_NEEDED, NULL);
	TEST_CHECK(give_manifest(0u, 1u) == KPNP_OK);
	TEST_CHECK(send_level() == KPNP_OK);
	c = p.c.c;
	TEST_ASSERT(c->state == KPNP_CLI_KPNP);
	TEST_ASSERT(kpnp_delivery_close(c->conn.d, kpnp_close_reason_of(KPNP_CLOSE_FINISHED), kpnp_span_of(NULL, 0u),
	                                c->now) == KPNP_OK);
	TEST_ASSERT(kpnp_session_files_skip(c->conn.sess, serial_of(1u), kpnp_entry_ix_of(0u), c->now) == KPNP_OK);
	kpnp_cli_files_after(c);
	TEST_CHECK(c->files.lost_closed && c->close_cause == 0u);
	TEST_CHECK(drive(100u, KPNP_CEV_CLOSED, 1u));
	TEST_CHECK(p.has_c_closed && p.c_closed.cause == KPNP_CAUSE_CALLER);
	fp_close();

	fp_open(&o);
	file_set(0u, 10u, KPNP_MANIFEST_NEEDED, NULL);
	TEST_CHECK(give_manifest(0u, 1u) == KPNP_OK);
	TEST_CHECK(send_level() == KPNP_OK);
	c = p.c.c;
	TEST_ASSERT(kpnp_session_files_skip(c->conn.sess, serial_of(1u), kpnp_entry_ix_of(0u), c->now) == KPNP_OK);
	kpnp_cli_files_after(c);
	TEST_CHECK(c->files.lost_closed && c->close_cause == KPNP_CAUSE_FILE);
	TEST_CHECK(drive(100u, KPNP_CEV_CLOSED, 1u));
	TEST_CHECK(p.has_c_closed && p.c_closed.cause == KPNP_CAUSE_FILE && p.c_closed.reason.v == KPNP_CLOSE_FILE);
	fp_close();
}

/* 11.2, 12.2, kpnp/kpnp.h: a needed entry lost and a LEVEL read before the close for it is made: the LEVEL ends the
   entry's level, and with it the close; the connection stays open. */
static void lost_then_level_no_close(void)
{
	fp_opts o = {0};
	kpnp_client *c;
	sh_out d[8];
	size_t n = 0u;
	size_t i;

	fp_open(&o);
	file_set(0u, 10u, KPNP_MANIFEST_NEEDED, NULL);
	TEST_CHECK(give_manifest(0u, 1u) == KPNP_OK);
	TEST_CHECK(send_level() == KPNP_OK);
	c = p.c.c;
	TEST_ASSERT(c->state == KPNP_CLI_KPNP);
	TEST_ASSERT(kpnp_session_files_skip(c->conn.sess, serial_of(1u), kpnp_entry_ix_of(0u), c->now) == KPNP_OK);
	TEST_ASSERT(sh_level(&p.s, KPNP_LEVEL_OPEN) == KPNP_OK && sh_classes_min(&p.s) == KPNP_OK);
	TEST_ASSERT(kpnp_server_level(p.s.s, p.cid, kpnp_entity_of(1u)) == KPNP_OK);
	while (n < 8u && sh_poll(&p.s, p.cid, &d[n]) == KPNP_OK) {
		n++;
	}
	TEST_ASSERT(n > 0u);
	for (i = 0u; i < n; i++) {
		note(ch_dgram(&p.c, kpnp_span_of(d[i].b, d[i].n)));
	}
	kpnp_cli_files_after(c);
	TEST_CHECK(!c->files.lost_closed && c->close_cause == 0u && !kpnp_endpump_closing(&c->conn));
	TEST_CHECK(!kpnp_session_files_lost(c->conn.sess, NULL));
	fp_close();
}

/* ---- memory ---- */

/* A path of the n-th entry of a manifest: base 36, so that the entries are as short as they can be. */
static void dense_path(uint32_t n, kpnp_manifest_path *out)
{
	static const char digit[] = "0123456789abcdefghijklmnopqrstuvwxyz";
	char rev[8];
	size_t k = 0u;

	do {
		rev[k++] = digit[n % 36u];
		n /= 36u;
	} while (n != 0u);
	out->len = (uint8_t)k;
	for (n = 0u; n < k; n++) {
		out->text[n] = rev[k - 1u - n];
	}
	out->text[k] = '\0';
}

/* 12.1, kpnp/kpnp.h, memory: the default level arena budget holds a manifest of max_manifest bytes at its densest (a
   table that is full by its cap, never by the arena), with the tables and classes besides it, on this target's
   pointer size. */
static void level_budget_holds_full_manifest(void)
{
	static const uint64_t caps[] = {4096u, 65536u, 1048576u};
	size_t i;

	for (i = 0u; i < sizeof caps / sizeof caps[0]; i++) {
		kpnp_limits lim;
		kpnp_allocator al;
		kpnp_endmem m;
		kpnp_arena a;
		kpnp_files_table *t = NULL;
		kpnp_manifest_item item;
		size_t part;
		size_t count = 0u;
		kpnp_result r = KPNP_OK;
		uint32_t n;

		memset(&lim, 0, sizeof lim);
		lim.size = (uint32_t)sizeof lim;
		lim.max_table_bytes = 65536u;
		lim.max_manifest = caps[i];
		part = kpnp_endpump_level_budget(&lim, 0u, 0u, 0u) - (size_t)lim.max_table_bytes;
		TEST_CHECK(part > caps[i]);
		kpnp_malloc_alloc_init(&al);
		kpnp_endmem_init(&m, &al);
		TEST_ASSERT(kpnp_endmem_arena(&m, &a, part) == KPNP_OK);
		TEST_ASSERT(kpnp_files_table_create(&a, caps[i], &t) == KPNP_OK);
		memset(&item, 0, sizeof item);
		item.size = (uint32_t)sizeof item;
		for (n = 0u;; n++) {
			dense_path(n, &item.path);
			r = kpnp_files_table_add(t, &a, &item);
			if (r != KPNP_OK) {
				break;
			}
			count++;
		}
		TEST_CHECK_(r == KPNP_E_LIMIT, "cap %u: stopped by %d after %u entries", (unsigned)caps[i], (int)r,
		            (unsigned)count);
		TEST_CHECK(count > caps[i] / 48u);
		kpnp_arena_release(&a);
	}
}

TEST_LIST = {
	{"manifest_past_client_limit", manifest_past_client_limit},
	{"manifest_numbered_in_order", manifest_numbered_in_order},
	{"manifest_after_level_sent_refused", manifest_after_level_sent_refused},
	{"unsafe_path_needed_closes", unsafe_path_needed_closes},
	{"answer_results", answer_results},
	{"answer_loop_300", answer_loop_300},
	{"answer_buffer_when_events_left", answer_buffer_when_events_left},
	{"http_route", http_route},
	{"late_http_call_held_back", late_http_call_held_back},
	{"late_http_call_of_earlier_url", late_http_call_of_earlier_url},
	{"late_http_call_after_resume", late_http_call_after_resume},
	{"file_call_pad_and_url", file_call_pad_and_url},
	{"resume_event", resume_event_cases},
	{"small_window_big_file", small_window_big_file},
	{"file_data_never_dropped", file_data_never_dropped},
	{"s1_queue_holds_full_piece", s1_queue_holds_full_piece},
	{"four_pieces_in_flight", four_pieces_in_flight},
	{"floor_budget_one_piece", floor_budget_one_piece},
	{"explicit_budget_one_piece", explicit_budget_one_piece},
	{"window_bounds_pieces_in_flight", window_bounds_pieces_in_flight},
	{"fetch_time_halves", fetch_time_halves},
	{"fetch_polled_when_due", fetch_polled_when_due},
	{"need_exact_max_bytes", need_exact_max_bytes},
	{"need_one_byte_more", need_one_byte_more},
	{"file_calls_before_hello", file_calls_before_hello},
	{"level_begin_drops_transfers", level_begin_drops_transfers},
	{"late_bytes_after_level", late_bytes_after_level},
	{"stale_filedata_counted", stale_filedata_counted},
	{"close_cause_only_when_close_took", close_cause_only_when_close_took},
	{"lost_then_level_no_close", lost_then_level_no_close},
	{"level_budget_holds_full_manifest", level_budget_holds_full_manifest},
	{NULL, NULL}
};
