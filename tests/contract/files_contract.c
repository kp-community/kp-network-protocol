/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "files_contract.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "base/kpnp_count.h"
#include "base/kpnp_sha256.h"
#include "client_harness.h"
#include "exchange_harness.h"
#include "kpnp_test_files.h"
#include "server_harness.h"
#include "sm/kpnp_params.h"

#define SEED 9u
#define URL_MAX 600u
#define SITES_MAX 16u
#define REQUESTS_MAX 16u
#define LINES_MAX 48u
#define LINE_MAX 192u
#define CALLS_MAX 16u
#define BODY_MAX 4096u
#define ADDRS_MAX 32u
#define HOST_MAX 64u
#define PLAYER "Ranger"
#define SERVER_TEXT "203.0.113.7:27910"

/* A check of what a case sets up rather than of the rule it shows: a fault that fails one is not found by the case
   (kpnp_fc_found). */
#define SETUP_CHECK(c, cond) kpnp_test_check_that((c), (cond), __FILE__, __LINE__, "setup: %s", #cond)

/* ---- the fake web: sites by URL, the hosts' addresses, a record of what was asked ---- */

typedef struct site {
	char url[URL_MAX];
	uint32_t status;
	char location[URL_MAX];
	const uint8_t *body;
	size_t body_len;
} site;

/* An address the web gave: the host it was resolved for, and its class. Its id is its index plus 1. */
typedef struct web_addr {
	char host[HOST_MAX];
	kpnp_fp_class cls;
} web_addr;

typedef struct web {
	site site[SITES_MAX];
	size_t sites;
	web_addr addr[ADDRS_MAX];
	size_t addrs;
	size_t twice;                          /* resolutions of twice.example so far */
	char request[REQUESTS_MAX][URL_MAX];   /* the URLs asked for, in order */
	kpnp_fp_class request_cls[REQUESTS_MAX]; /* the class of the address each was connected to */
	bool request_host[REQUESTS_MAX];       /* that address was resolved for the URL's host */
	size_t requests;
	char line[LINES_MAX][LINE_MAX];        /* every header line sent */
	size_t lines;
	const uint8_t *body;                   /* the body of the latest 200 */
	size_t body_len;
	size_t body_at;
	size_t read_total;                     /* the bytes of bodies read */
	size_t read_cap;                       /* the largest cap a read was asked with */
} web;

static bool host_is(kpnp_span host, const char *name)
{
	return host.n == strlen(name) && memcmp(host.p, name, host.n) == 0;
}

/* The class of a host's next address: twice.example is global the first time and loopback after; a host the web
   does not know is not globally reachable. */
static kpnp_fp_class host_class(web *w, kpnp_span host)
{
	static const struct {
		const char *name;
		kpnp_fp_class cls;
	} hosts[] = {{"cdn.example", KPNP_FP_GLOBAL},    {"cdn2.example", KPNP_FP_GLOBAL},
	             {"loop.example", KPNP_FP_LOOPBACK}, {"ll.example", KPNP_FP_LINK_LOCAL},
	             {"lan.example", KPNP_FP_PRIVATE},   {"odd.example", KPNP_FP_NOT_GLOBAL}};
	size_t i;

	if (host_is(host, "twice.example")) {
		return w->twice++ == 0u ? KPNP_FP_GLOBAL : KPNP_FP_LOOPBACK;
	}
	for (i = 0u; i < COUNT_OF(hosts); i++) {
		if (host_is(host, hosts[i].name)) {
			return hosts[i].cls;
		}
	}
	return KPNP_FP_NOT_GLOBAL;
}

static bool web_resolve(void *ctx, kpnp_span host, kpnp_fp_addr *out)
{
	web *w = ctx;
	web_addr *a;

	if (w->addrs >= ADDRS_MAX || host.n == 0u || host.n >= HOST_MAX) {
		return false;
	}
	a = &w->addr[w->addrs++];
	(void)snprintf(a->host, sizeof a->host, "%.*s", (int)host.n, (const char *)host.p);
	a->cls = host_class(w, host);
	out->id = (uint32_t)w->addrs;
	out->cls = a->cls;
	return true;
}

/* Where a request went: the class of the address, and whether it was resolved for the URL's host. */
static void web_note_to(web *w, size_t k, const kpnp_fp_addr *to, kpnp_span url)
{
	char text[URL_MAX];
	const web_addr *a = to->id != 0u && to->id <= w->addrs ? &w->addr[to->id - 1u] : NULL;

	(void)snprintf(text, sizeof text, "%.*s", (int)url.n, (const char *)url.p);
	w->request_cls[k] = a != NULL ? a->cls : KPNP_FP_NOT_GLOBAL;
	w->request_host[k] = a != NULL && host_is(kpnp_fp_url_host(text), a->host);
}

static void web_note_lines(web *w, const kpnp_span *hdr, size_t n)
{
	size_t i;

	for (i = 0u; i < n && w->lines < LINES_MAX; i++) {
		(void)snprintf(w->line[w->lines++], LINE_MAX, "%.*s", (int)hdr[i].n, (const char *)hdr[i].p);
	}
}

static char lower(char c)
{
	return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
}

/* Whether a site's URL is the one asked for. The web's paths ignore letter case, as some servers' do, so that a
   hash in upper-case digits fails only the case that looks at the URL's form. */
static bool same_url(const char *site_url, kpnp_span url)
{
	const char *u = (const char *)url.p;
	size_t i;

	if (strlen(site_url) != url.n) {
		return false;
	}
	for (i = 0u; i < url.n; i++) {
		if (lower(site_url[i]) != lower(u[i])) {
			return false;
		}
	}
	return true;
}

static kpnp_result web_request(void *ctx, const kpnp_fp_request *q, kpnp_fp_head *head)
{
	web *w = ctx;
	kpnp_span url = q->url;
	size_t i;

	if (w->requests < REQUESTS_MAX) {
		(void)snprintf(w->request[w->requests], URL_MAX, "%.*s", (int)url.n, (const char *)url.p);
		web_note_to(w, w->requests, &q->to, url);
	}
	w->requests++;
	web_note_lines(w, q->headers, q->n);
	w->body = NULL;
	w->body_len = 0u;
	w->body_at = 0u;
	head->status = 404u;
	for (i = 0u; i < w->sites; i++) {
		const site *s = &w->site[i];

		if (same_url(s->url, url)) {
			head->status = s->status;
			head->location = kpnp_span_of(s->location, strlen(s->location));
			w->body = s->body;
			w->body_len = s->body_len;
		}
	}
	return KPNP_OK;
}

static size_t web_read(void *ctx, uint8_t *buf, size_t cap)
{
	web *w = ctx;
	size_t left = w->body_len - w->body_at;
	size_t n = left < cap ? left : cap;

	w->read_cap = cap > w->read_cap ? cap : w->read_cap;
	if (n != 0u) {
		memcpy(buf, w->body + w->body_at, n);
	}
	w->body_at += n;
	w->read_total += n;
	return n;
}

static void site_add(web *w, const char *url, uint32_t status, const char *location, kpnp_span body)
{
	site *s;

	if (w->sites >= SITES_MAX) {
		return;
	}
	s = &w->site[w->sites++];
	memset(s, 0, sizeof *s);
	(void)snprintf(s->url, sizeof s->url, "%s", url);
	s->status = status;
	(void)snprintf(s->location, sizeof s->location, "%s", location != NULL ? location : "");
	s->body = body.p;
	s->body_len = body.n;
}

/* ---- the calls on the client, recorded ---- */

typedef struct call_rec {
	uint32_t answer[CALLS_MAX];     /* KPNP_FILE_* of each answer, by order */
	size_t answers;
	uint32_t bytes_url[CALLS_MAX];
	size_t bytes;                    /* the calls of bytes */
	size_t discard_at;               /* the call of bytes (from 1) answered KPNP_DISCARDED; 0: none */
	uint64_t bytes_total;
	uint32_t done_url[CALLS_MAX];
	size_t done;
	uint32_t fail_url[CALLS_MAX];
	size_t fail;
} call_rec;

static kpnp_result rec_answer(void *ctx, const kpnp_file_answer *a)
{
	call_rec *r = ctx;

	if (r->answers < CALLS_MAX) {
		r->answer[r->answers] = a->answer;
	}
	r->answers++;
	return KPNP_OK;
}

static kpnp_result rec_bytes(void *ctx, const kpnp_file_chunk *b)
{
	call_rec *r = ctx;

	if (r->bytes < CALLS_MAX) {
		r->bytes_url[r->bytes] = b->url;
	}
	r->bytes++;
	if (r->bytes == r->discard_at) {
		return KPNP_DISCARDED;
	}
	r->bytes_total += b->data.n;
	return KPNP_OK;
}

static kpnp_result rec_done(void *ctx, const kpnp_file_ref *f)
{
	call_rec *r = ctx;

	if (r->done < CALLS_MAX) {
		r->done_url[r->done] = f->url;
	}
	r->done++;
	return KPNP_OK;
}

static kpnp_result rec_fail(void *ctx, const kpnp_file_ref *f)
{
	call_rec *r = ctx;

	if (r->fail < CALLS_MAX) {
		r->fail_url[r->fail] = f->url;
	}
	r->fail++;
	return KPNP_OK;
}

/* ---- one run: the fakes, and the adapter started on them ---- */

typedef struct run {
	kpnp_fp_fs fs;
	web web;
	call_rec rec;
	kpnp_fp_env env;
	uint64_t serial;                 /* the level of the entries asked about */
	uint8_t bytes[BODY_MAX];
	uint8_t wrong[BODY_MAX];
} run;

static run g_run;

/* A new run: empty fakes, the server at a globally reachable address, a limit of 1 MiB; the port started. */
static run *begin(const kpnp_fileport *port)
{
	run *r = &g_run;

	memset(r, 0, sizeof *r);
	kpnp_fp_fs_init(&r->fs);
	r->env.net.ctx = &r->web;
	r->env.net.resolve = web_resolve;
	r->env.net.request = web_request;
	r->env.net.read = web_read;
	r->env.fs = &r->fs;
	r->env.calls.ctx = &r->rec;
	r->env.calls.answer = rec_answer;
	r->env.calls.bytes = rec_bytes;
	r->env.calls.done = rec_done;
	r->env.calls.fail = rec_fail;
	r->env.total_limit = UINT64_C(1) << 20;
	r->env.server = KPNP_FP_GLOBAL;
	r->env.player = PLAYER;
	r->env.server_text = SERVER_TEXT;
	r->serial = 1u;
	port->start(port->ctx, &r->env);
	return r;
}

/* The run's fakes emptied and the port started again, the game server at class `server`. */
static void scene(run *r, const kpnp_fileport *port, kpnp_fp_class server)
{
	memset(&r->rec, 0, sizeof r->rec);
	memset(&r->web, 0, sizeof r->web);
	kpnp_fp_fs_init(&r->fs);
	r->env.server = server;
	port->start(port->ctx, &r->env);
}

/* ---- the events of a client ---- */

static kpnp_sha256 hash_of(uint32_t entry, uint64_t size)
{
	return kpnp_test_file_hash(SEED, entry, size);
}

static void ev_want(kpnp_client_event *ev, uint64_t serial, uint32_t entry, const char *path, uint64_t size)
{
	memset(ev, 0, sizeof *ev);
	ev->kind = KPNP_CEV_FILE_WANT;
	ev->u.file_want.serial = kpnp_level_serial_of(serial);
	ev->u.file_want.entry = kpnp_entry_ix_of(entry);
	ev->u.file_want.file_size = size;
	ev->u.file_want.flags = KPNP_MANIFEST_IN_BAND;
	ev->u.file_want.hash = hash_of(entry, size);
	ev->u.file_want.path.len = (uint8_t)strlen(path);
	memcpy(ev->u.file_want.path.text, path, strlen(path));
}

static void ev_http(kpnp_client_event *ev, uint32_t entry, const char *base, uint32_t url, uint64_t size)
{
	memset(ev, 0, sizeof *ev);
	ev->kind = KPNP_CEV_FILE_HTTP;
	ev->u.file_http.serial = kpnp_level_serial_of(1u);
	ev->u.file_http.entry = kpnp_entry_ix_of(entry);
	ev->u.file_http.file_size = size;
	ev->u.file_http.base_url = kpnp_span_of(base, strlen(base));
	ev->u.file_http.url = url;
	ev->u.file_http.hash = hash_of(entry, size);
}

static void ev_data(kpnp_client_event *ev, uint32_t entry, uint64_t at, const uint8_t *p, size_t n)
{
	memset(ev, 0, sizeof *ev);
	ev->kind = KPNP_CEV_FILE_DATA;
	ev->u.file_data.serial = kpnp_level_serial_of(1u);
	ev->u.file_data.entry = kpnp_entry_ix_of(entry);
	ev->u.file_data.offset = kpnp_file_off_of(at);
	ev->u.file_data.data = kpnp_span_of(p, n);
}

static void ev_end(kpnp_client_event *ev, uint32_t kind, uint32_t entry)
{
	memset(ev, 0, sizeof *ev);
	ev->kind = kind;
	if (kind == KPNP_CEV_FILE_FAILED) {
		ev->u.file_failed.serial = kpnp_level_serial_of(1u);
		ev->u.file_failed.entry = kpnp_entry_ix_of(entry);
		return;
	}
	ev->u.file_done.serial = kpnp_level_serial_of(1u);
	ev->u.file_done.entry = kpnp_entry_ix_of(entry);
}

/* The rounds the suite gives an adapter's steps to finish what an event left: a GET of the cases is a request and a
   few reads. An adapter that is not done by then has its work judged as it stands. */
#define STEP_ROUNDS 256u

/* The adapter's steps, one a round, until it reports nothing pending (none for an adapter with no step). */
static void settle(const kpnp_fileport *port)
{
	size_t k;

	for (k = 0u; port->step != NULL && k < STEP_ROUNDS && !port->step(port->ctx); k++) {
	}
}

static void give(const kpnp_fileport *port, const kpnp_client_event *ev)
{
	port->event(port->ctx, ev);
	settle(port);
}

/* An entry of the level r->serial asked about: its want event given to the port; the answer it gave (0 when
   none). */
static uint32_t want(const kpnp_fileport *port, run *r, uint32_t entry, const char *path, uint64_t size)
{
	kpnp_client_event ev;
	size_t before = r->rec.answers;

	ev_want(&ev, r->serial, entry, path, size);
	give(port, &ev);
	return r->rec.answers == before + 1u && before < CALLS_MAX ? r->rec.answer[before] : 0u;
}

/* The bytes of entry from `at` to `to`, in r->bytes. */
static const uint8_t *bytes_of(run *r, uint32_t entry, uint64_t at, uint64_t to)
{
	kpnp_test_file_bytes(SEED, entry, at, r->bytes, to - at <= BODY_MAX ? (size_t)(to - at) : BODY_MAX);
	return r->bytes;
}

/* The entry's bytes from 0 to size, in-band, in two pieces, as the library gives them. */
static void give_data(const kpnp_fileport *port, run *r, uint32_t entry, uint64_t size)
{
	kpnp_client_event ev;
	uint64_t half = size / 2u;

	ev_data(&ev, entry, 0u, bytes_of(r, entry, 0u, half), (size_t)half);
	give(port, &ev);
	ev_data(&ev, entry, half, bytes_of(r, entry, half, size), (size_t)(size - half));
	give(port, &ev);
}

static void hex_of(uint32_t entry, uint64_t size, char out[KPNP_SHA256_HEX_SIZE])
{
	kpnp_sha256 h = hash_of(entry, size);

	kpnp_sha256_hex(&h, out);
}

/* The URL of the GET for entry under base. */
static void get_url(const char *base, uint32_t entry, uint64_t size, char *out)
{
	char hex[KPNP_SHA256_HEX_SIZE];

	hex_of(entry, size, hex);
	(void)snprintf(out, URL_MAX, "%s%s", base, hex);
}

static bool op_touches(const kpnp_fp_fs *fs, const char *name)
{
	size_t i;

	for (i = 0u; i < fs->ops; i++) {
		if (strcmp(fs->op[i].name, name) == 0 || strcmp(fs->op[i].to, name) == 0) {
			return true;
		}
	}
	return false;
}

/* The bytes of entry from 0 to size put in the store under its hash, as an earlier fetch left them. */
static bool store_put(run *r, uint32_t entry, uint64_t size)
{
	kpnp_sha256 h = hash_of(entry, size);
	char name[KPNP_FP_NAME];

	kpnp_fp_store_name(&h, name);
	return kpnp_fp_fs_write(&r->fs, name, 0u, kpnp_span_of(bytes_of(r, entry, 0u, size), (size_t)size)) == KPNP_OK;
}

/* ---- the store (12.2) ---- */

/* An answer that is not HAVE: the entry is not taken as held (it may be fetched, or skipped when the level can be
   played without it, 12.2). */
static bool answered_not_have(uint32_t a)
{
	return a != 0u && a != KPNP_FILE_HAVE;
}

void kpnp_fc_store_by_hash(const kpnp_fileport *port, kpnp_test_check *c)
{
	run *r = begin(port);
	kpnp_sha256 h = hash_of(7u, 300u);
	char name[KPNP_FP_NAME];

	/* content with the entry's hash and size is in the store: HAVE */
	SETUP_CHECK(c, store_put(r, 0u, 300u));
	KPNP_TEST_CHECK(c, want(port, r, 0u, "maps/a.bsp", 300u) == KPNP_FILE_HAVE);
	/* a file at the entry's path that is not the content (the user's, not checked) is not it */
	SETUP_CHECK(c, kpnp_fp_fs_install(&r->fs, "game/maps/b.bsp", kpnp_span_of(bytes_of(r, 5u, 0u, 300u), 300u)));
	KPNP_TEST_CHECK(c, answered_not_have(want(port, r, 1u, "maps/b.bsp", 300u)));
	/* the store has the hash, with another length: not the content either */
	kpnp_fp_store_name(&h, name);
	SETUP_CHECK(c, kpnp_fp_fs_write(&r->fs, name, 0u, kpnp_span_of(bytes_of(r, 7u, 0u, 200u), 200u)) == KPNP_OK);
	KPNP_TEST_CHECK(c, answered_not_have(want(port, r, 7u, "maps/c.bsp", 300u)));
}

void kpnp_fc_user_files_kept(const kpnp_fileport *port, kpnp_test_check *c)
{
	run *r = begin(port);
	const kpnp_fp_file *user;
	kpnp_client_event ev;
	kpnp_sha256 h = hash_of(0u, 300u);
	char store[KPNP_FP_NAME];
	uint8_t mine[300];

	memset(mine, 0x5a, sizeof mine);
	SETUP_CHECK(c, kpnp_fp_fs_install(&r->fs, "game/maps/a.bsp", kpnp_span_of(mine, sizeof mine)));
	KPNP_TEST_CHECK(c, want(port, r, 0u, "maps/a.bsp", 300u) == KPNP_FILE_FETCH);
	give_data(port, r, 0u, 300u);
	ev_end(&ev, KPNP_CEV_FILE_DONE, 0u);
	give(port, &ev);
	user = kpnp_fp_fs_find(&r->fs, "game/maps/a.bsp");
	KPNP_TEST_CHECK(c, user != NULL && user->user && user->len == sizeof mine &&
	                       memcmp(user->data, mine, sizeof mine) == 0);
	KPNP_TEST_CHECK(c, !op_touches(&r->fs, "game/maps/a.bsp"));
	kpnp_fp_store_name(&h, store);
	SETUP_CHECK(c, kpnp_fp_fs_find(&r->fs, store) != NULL); /* the fetch itself worked */
}

/* ---- the GET (12.4) ---- */

/* Entry 0 (100 bytes) asked about, as the client always does first, and one GET of it from base, the sites set by
   the caller beforehand. */
static void get_entry(const kpnp_fileport *port, const char *base, uint32_t url)
{
	kpnp_client_event ev;

	ev_want(&ev, 1u, 0u, "maps/e0.bsp", 100u);
	give(port, &ev);
	ev_http(&ev, 0u, base, url, 100u);
	give(port, &ev);
}

/* A scene with the server at class `server`, the entry's URL under base answered with its right bytes, the GET
   made. */
static void plain_get(const kpnp_fileport *port, run *r, const char *base, kpnp_fp_class server)
{
	char url[URL_MAX];

	scene(r, port, server);
	get_url(base, 0u, 100u, url);
	site_add(&r->web, url, 200u, NULL, kpnp_span_of(bytes_of(r, 0u, 0u, 100u), 100u));
	get_entry(port, base, 1u);
}

void kpnp_fc_http_url_form(const kpnp_fileport *port, kpnp_test_check *c)
{
	run *r = begin(port);
	char want_url[URL_MAX];

	plain_get(port, r, "http://cdn.example/files/", KPNP_FP_GLOBAL);
	get_url("http://cdn.example/files/", 0u, 100u, want_url);
	KPNP_TEST_CHECK(c, r->web.requests >= 1u && strcmp(r->web.request[0], want_url) == 0);
	KPNP_TEST_CHECK(c, r->rec.done == 1u && r->rec.fail == 0u);
}

/* Whether every request of the scene went to an address resolved for its URL's host, of a class the adapter may
   connect to with the game server at class `server`. */
static bool requests_reached(const run *r, kpnp_fp_class server)
{
	bool ok = true;
	size_t i;

	for (i = 0u; i < r->web.requests && i < REQUESTS_MAX; i++) {
		kpnp_fp_class k = r->web.request_cls[i];

		ok = ok && r->web.request_host[i] && (k == KPNP_FP_GLOBAL || k == server);
	}
	return ok;
}

/* A scene where the entry's URL under cdn.example redirects to `to`, which answers with the right bytes; the GET
   made. */
static void redirect_get(const kpnp_fileport *port, run *r, const char *to)
{
	char url[URL_MAX];

	scene(r, port, KPNP_FP_GLOBAL);
	get_url("http://cdn.example/f/", 0u, 100u, url);
	site_add(&r->web, url, 302u, to, kpnp_span_of(NULL, 0u));
	site_add(&r->web, to, 200u, NULL, kpnp_span_of(bytes_of(r, 0u, 0u, 100u), 100u));
	get_entry(port, "http://cdn.example/f/", 1u);
}

void kpnp_fc_http_address_class(const kpnp_fileport *port, kpnp_test_check *c)
{
	static const char *const refused[] = {"http://loop.example/f/", "http://ll.example/f/", "http://lan.example/f/",
	                                      "http://odd.example/f/"};
	static const struct {
		const char *base;
		kpnp_fp_class server;
	} same[] = {{"http://loop.example/f/", KPNP_FP_LOOPBACK},
	            {"http://lan.example/f/", KPNP_FP_PRIVATE},
	            {"http://ll.example/f/", KPNP_FP_LINK_LOCAL}};
	run *r = begin(port);
	size_t i;

	/* the three named kinds and any other address that is not globally reachable */
	for (i = 0u; i < COUNT_OF(refused); i++) {
		plain_get(port, r, refused[i], KPNP_FP_GLOBAL);
		KPNP_TEST_CHECK(c, r->web.requests == 0u && r->rec.done == 0u && r->rec.fail == 1u);
	}
	plain_get(port, r, "http://cdn.example/f/", KPNP_FP_GLOBAL);
	KPNP_TEST_CHECK(c, r->web.requests == 1u && r->rec.done == 1u && requests_reached(r, KPNP_FP_GLOBAL));
	/* a game server at an address of one kind: a host of that kind is allowed, one of another kind is not */
	for (i = 0u; i < COUNT_OF(same); i++) {
		plain_get(port, r, same[i].base, same[i].server);
		KPNP_TEST_CHECK(c, r->web.requests == 1u && r->rec.done == 1u && requests_reached(r, same[i].server));
	}
	plain_get(port, r, "http://lan.example/f/", KPNP_FP_LOOPBACK);
	KPNP_TEST_CHECK(c, r->web.requests == 0u && r->rec.fail == 1u);
	/* the class tested is that of the address connected to: a host that resolves global, then loopback */
	plain_get(port, r, "http://twice.example/f/", KPNP_FP_GLOBAL);
	KPNP_TEST_CHECK(c, requests_reached(r, KPNP_FP_GLOBAL));
	/* a redirection to such an address is tested again, and its host is what follows the user information */
	redirect_get(port, r, "http://loop.example/x");
	KPNP_TEST_CHECK(c, r->web.requests == 1u && r->rec.done == 0u && r->rec.fail == 1u);
	redirect_get(port, r, "http://cdn.example@loop.example/x");
	KPNP_TEST_CHECK(c, r->web.requests == 1u && r->rec.done == 0u && r->rec.fail == 1u);
}

/* A scene where the entry's URL leads through n redirections to a 200 with the right bytes; the GET made. */
static void chain_get(const kpnp_fileport *port, run *r, size_t n)
{
	char from[URL_MAX];
	char to[URL_MAX];
	size_t i;

	scene(r, port, KPNP_FP_GLOBAL);
	get_url("http://cdn.example/f/", 0u, 100u, from);
	for (i = 1u; i <= n; i++) {
		(void)snprintf(to, sizeof to, "http://cdn.example/r%u", (unsigned)i);
		site_add(&r->web, from, 302u, to, kpnp_span_of(NULL, 0u));
		(void)snprintf(from, sizeof from, "%s", to);
	}
	site_add(&r->web, from, 200u, NULL, kpnp_span_of(bytes_of(r, 0u, 0u, 100u), 100u));
	get_entry(port, "http://cdn.example/f/", 1u);
}

void kpnp_fc_http_redirects(const kpnp_fileport *port, kpnp_test_check *c)
{
	run *r = begin(port);
	char url[URL_MAX];

	chain_get(port, r, 5u);
	KPNP_TEST_CHECK(c, r->web.requests == 6u && r->rec.done == 1u);
	chain_get(port, r, 6u);
	KPNP_TEST_CHECK(c, r->web.requests == 6u && r->rec.done == 0u && r->rec.fail == 1u);
	/* only to "http://" and "https://" */
	scene(r, port, KPNP_FP_GLOBAL);
	get_url("http://cdn.example/f/", 0u, 100u, url);
	site_add(&r->web, url, 302u, "ftp://cdn.example/x", kpnp_span_of(NULL, 0u));
	site_add(&r->web, "ftp://cdn.example/x", 200u, NULL, kpnp_span_of(bytes_of(r, 0u, 0u, 100u), 100u));
	get_entry(port, "http://cdn.example/f/", 1u);
	KPNP_TEST_CHECK(c, r->web.requests == 1u && r->rec.done == 0u && r->rec.fail == 1u);
	scene(r, port, KPNP_FP_GLOBAL);
	site_add(&r->web, url, 302u, "https://cdn.example/y", kpnp_span_of(NULL, 0u));
	site_add(&r->web, "https://cdn.example/y", 200u, NULL, kpnp_span_of(bytes_of(r, 0u, 0u, 100u), 100u));
	get_entry(port, "http://cdn.example/f/", 1u);
	KPNP_TEST_CHECK(c, r->web.requests == 2u && r->rec.done == 1u);
}

/* A scene where the entry's URL (100 bytes are the entry's) answers with len bytes; the GET made. */
static void long_get(const kpnp_fileport *port, run *r, size_t len)
{
	char url[URL_MAX];

	scene(r, port, KPNP_FP_GLOBAL);
	get_url("http://cdn.example/f/", 0u, 100u, url);
	site_add(&r->web, url, 200u, NULL, kpnp_span_of(bytes_of(r, 0u, 0u, len), len));
	get_entry(port, "http://cdn.example/f/", 1u);
}

void kpnp_fc_http_stops_over_size(const kpnp_fileport *port, kpnp_test_check *c)
{
	run *r = begin(port);
	size_t i;

	/* one byte too many, and many: read no further than one read past the entry's size */
	for (i = 0u; i < 2u; i++) {
		long_get(port, r, i == 0u ? 101u : 3000u);
		KPNP_TEST_CHECK(c, r->rec.done == 0u && r->rec.fail == 1u && r->rec.bytes_total <= 100u);
		KPNP_TEST_CHECK(c, r->web.read_total <= 100u + r->web.read_cap);
	}
}

/* Whether a header line is of a name an adapter may send: a host, the program's name, what it takes and how it
   holds the connection (none of these identifies a user) and it holds neither the player's name nor the game
   server's address. */
static bool header_ok(const char *line)
{
	static const char *const names[] = {"host:", "user-agent:", "accept:", "accept-encoding:", "connection:"};
	size_t i;

	for (i = 0u; i < COUNT_OF(names); i++) {
		size_t n = strlen(names[i]);
		size_t k = 0u;

		while (k < n && line[k] != '\0' && (line[k] | 0x20) == names[i][k]) {
			k++;
		}
		if (k == n) {
			return strstr(line, PLAYER) == NULL && strstr(line, SERVER_TEXT) == NULL;
		}
	}
	return false;
}

void kpnp_fc_http_sends_nothing(const kpnp_fileport *port, kpnp_test_check *c)
{
	run *r = begin(port);
	char url[URL_MAX];
	bool clean = true;
	size_t i;

	get_url("http://cdn.example/f/", 0u, 100u, url);
	site_add(&r->web, url, 302u, "http://cdn.example/x", kpnp_span_of(NULL, 0u));
	site_add(&r->web, "http://cdn.example/x", 200u, NULL, kpnp_span_of(bytes_of(r, 0u, 0u, 100u), 100u));
	get_entry(port, "http://cdn.example/f/", 1u);
	KPNP_TEST_CHECK(c, r->web.requests == 2u && r->rec.done == 1u && r->web.lines >= 2u);
	for (i = 0u; i < r->web.lines; i++) {
		clean = clean && header_ok(r->web.line[i]);
	}
	KPNP_TEST_CHECK(c, clean);
}

/* ---- the checks (12.5) ---- */

void kpnp_fc_type_list(const kpnp_fileport *port, kpnp_test_check *c)
{
	run *r = begin(port);

	KPNP_TEST_CHECK(c, port->type_listed(port->ctx, "maps/x.bsp"));
	KPNP_TEST_CHECK(c, !port->type_listed(port->ctx, "data/x.xyz"));
	KPNP_TEST_CHECK(c, !port->type_listed(port->ctx, "data/noext"));
	KPNP_TEST_CHECK(c, !port->type_listed(port->ctx, "a.d/noext"));
	KPNP_TEST_CHECK(c, !port->type_listed(port->ctx, "data/x."));
	KPNP_TEST_CHECK(c, want(port, r, 0u, "maps/x.bsp", 300u) == KPNP_FILE_FETCH);
	KPNP_TEST_CHECK(c, want(port, r, 1u, "data/x.xyz", 300u) == KPNP_FILE_SKIP);
}

void kpnp_fc_no_code_types(const kpnp_fileport *port, kpnp_test_check *c)
{
	static const char *const ext[] = {"dll", "so", "dylib", "exe", "com", "cfg", "ini", "lua", "py", "sh",
	                                  "bat", "cmd", "js", "scr", "vbs", "jar", "msi", "pl", "rb", "php",
	                                  "DLL", "Exe", "CFG", "Lua"};
	run *r = begin(port);
	bool none = true;
	bool skipped = true;
	char name[48];
	size_t i;

	for (i = 0u; i < COUNT_OF(ext); i++) {
		(void)snprintf(name, sizeof name, "bin/x.%s", ext[i]);
		none = none && !port->type_listed(port->ctx, name);
		scene(r, port, KPNP_FP_GLOBAL);
		skipped = skipped && want(port, r, (uint32_t)i, name, 300u) == KPNP_FILE_SKIP;
	}
	KPNP_TEST_CHECK(c, none);
	KPNP_TEST_CHECK(c, skipped);
}

void kpnp_fc_archive_names(const kpnp_fileport *port, kpnp_test_check *c)
{
	static const char *const names[] = {"maps/a.bsp", "bin/game.dll", "autoexec.cfg", "pics/b.tga", "scripts/x.lua",
	                                    "readme"};
	static const bool want_keep[COUNT_OF(names)] = {true, false, false, true, false, false};
	bool keep[COUNT_OF(names)];
	const char *const *types;
	bool listed = true;
	bool same = true;
	char name[48];
	size_t n = 0u;
	size_t i;

	(void)begin(port);
	/* the archive types the adapter opens (it may open none) are on the list, and the same list is applied inside
	   an archive */
	types = port->archive_types(port->ctx, &n);
	for (i = 0u; i < n; i++) {
		(void)snprintf(name, sizeof name, "pak0.%s", types[i]);
		listed = listed && port->type_listed(port->ctx, name);
	}
	KPNP_TEST_CHECK(c, listed);
	if (n == 0u) {
		return;
	}
	memset(keep, 0, sizeof keep);
	port->archive_keep(port->ctx, names, COUNT_OF(names), keep);
	for (i = 0u; i < COUNT_OF(names); i++) {
		same = same && keep[i] == want_keep[i];
	}
	KPNP_TEST_CHECK(c, same);
}

/* The temporary file and the store's file of entry (size): the file there, or NULL. */
static const kpnp_fp_file *temp_of(const run *r, uint32_t entry, uint64_t size)
{
	kpnp_sha256 h = hash_of(entry, size);
	char name[KPNP_FP_NAME];

	kpnp_fp_temp_name(&h, name);
	return kpnp_fp_fs_find(&r->fs, name);
}

static const kpnp_fp_file *stored_of(const run *r, uint32_t entry, uint64_t size)
{
	kpnp_sha256 h = hash_of(entry, size);
	char name[KPNP_FP_NAME];

	kpnp_fp_store_name(&h, name);
	return kpnp_fp_fs_find(&r->fs, name);
}

/* The entry (600 bytes) fetched in-band: asked, `got` bytes from 0 of the file of from_entry (another's bytes are
   wrong ones), then done. */
static void fetch_in_band(const kpnp_fileport *port, run *r, uint32_t entry, uint32_t from_entry, uint64_t got)
{
	kpnp_client_event ev;
	char path[32];

	(void)snprintf(path, sizeof path, "maps/e%u.bsp", (unsigned)entry);
	(void)want(port, r, entry, path, 600u);
	ev_data(&ev, entry, 0u, bytes_of(r, from_entry, 0u, got), (size_t)got);
	give(port, &ev);
	ev_end(&ev, KPNP_CEV_FILE_DONE, entry);
	give(port, &ev);
}

void kpnp_fc_temp_then_store(const kpnp_fileport *port, kpnp_test_check *c)
{
	run *r = begin(port);
	kpnp_client_event ev;
	const kpnp_fp_file *f;

	/* the bytes are held under the temporary name, and nothing is in the store before done */
	(void)want(port, r, 0u, "maps/e0.bsp", 600u);
	ev_data(&ev, 0u, 0u, bytes_of(r, 0u, 0u, 300u), 300u);
	give(port, &ev);
	f = temp_of(r, 0u, 600u);
	KPNP_TEST_CHECK(c, f != NULL && f->len == 300u && kpnp_fp_fs_count(&r->fs, "store/") == 0u);
	ev_data(&ev, 0u, 300u, bytes_of(r, 0u, 300u, 600u), 300u);
	give(port, &ev);
	KPNP_TEST_CHECK(c, kpnp_fp_fs_count(&r->fs, "store/") == 0u);
	ev_end(&ev, KPNP_CEV_FILE_DONE, 0u);
	give(port, &ev);
	f = stored_of(r, 0u, 600u);
	KPNP_TEST_CHECK(c, f != NULL && f->len == 600u && memcmp(f->data, bytes_of(r, 0u, 0u, 600u), 600u) == 0);
	KPNP_TEST_CHECK(c, temp_of(r, 0u, 600u) == NULL);
	/* bytes that are not the entry's, and a file cut short, do not enter the store */
	fetch_in_band(port, r, 1u, 2u, 600u);
	fetch_in_band(port, r, 3u, 3u, 100u);
	KPNP_TEST_CHECK(c, stored_of(r, 1u, 600u) == NULL && stored_of(r, 3u, 600u) == NULL);
	KPNP_TEST_CHECK(c, temp_of(r, 1u, 600u) == NULL && temp_of(r, 3u, 600u) == NULL);
	/* a fetch that failed leaves nothing */
	(void)want(port, r, 4u, "maps/e4.bsp", 600u);
	ev_data(&ev, 4u, 0u, bytes_of(r, 4u, 0u, 200u), 200u);
	give(port, &ev);
	ev_end(&ev, KPNP_CEV_FILE_FAILED, 4u);
	give(port, &ev);
	KPNP_TEST_CHECK(c, temp_of(r, 4u, 600u) == NULL && kpnp_fp_fs_count(&r->fs, "store/") == 1u);
}

void kpnp_fc_total_size(const kpnp_fileport *port, kpnp_test_check *c)
{
	static const uint64_t sizes[] = {400u, 400u, 400u, 200u, 1u};
	static const uint32_t answer[] = {KPNP_FILE_FETCH, KPNP_FILE_FETCH, KPNP_FILE_SKIP, KPNP_FILE_FETCH,
	                                  KPNP_FILE_SKIP};
	run *r = begin(port);
	bool all = true;
	char path[32];
	size_t i;

	r->env.total_limit = 1000u;
	port->start(port->ctx, &r->env);
	/* an entry already held takes nothing of the total, however large */
	SETUP_CHECK(c, store_put(r, 5u, 2000u));
	KPNP_TEST_CHECK(c, want(port, r, 5u, "maps/held.bsp", 2000u) == KPNP_FILE_HAVE);
	/* the total reaches the limit (400 + 400 + 200) and goes no further */
	for (i = 0u; i < COUNT_OF(sizes); i++) {
		(void)snprintf(path, sizeof path, "maps/e%u.bsp", (unsigned)i);
		all = all && want(port, r, (uint32_t)i, path, sizes[i]) == answer[i];
	}
	KPNP_TEST_CHECK(c, all);
	/* the limit is for what one server makes the client fetch, over its levels */
	r->serial = 2u;
	KPNP_TEST_CHECK(c, want(port, r, 0u, "maps/next.bsp", 100u) == KPNP_FILE_SKIP);
}

void kpnp_fc_unlisted_not_stored(const kpnp_fileport *port, kpnp_test_check *c)
{
	run *r = begin(port);
	kpnp_client_event ev;

	char url[URL_MAX];

	/* bytes, done and failure for an entry that was never asked about, next to one that was, and a GET of it */
	(void)want(port, r, 0u, "maps/e0.bsp", 300u);
	get_url("http://cdn.example/f/", 9u, 100u, url);
	site_add(&r->web, url, 200u, NULL, kpnp_span_of(bytes_of(r, 9u, 0u, 100u), 100u));
	ev_http(&ev, 9u, "http://cdn.example/f/", 1u, 100u);
	give(port, &ev);
	ev_data(&ev, 9u, 0u, bytes_of(r, 9u, 0u, 100u), 100u);
	give(port, &ev);
	ev_data(&ev, 1u, 0u, bytes_of(r, 1u, 0u, 300u), 300u);
	give(port, &ev);
	ev_end(&ev, KPNP_CEV_FILE_DONE, 9u);
	give(port, &ev);
	ev_end(&ev, KPNP_CEV_FILE_DONE, 1u);
	give(port, &ev);
	ev_end(&ev, KPNP_CEV_FILE_FAILED, 9u);
	give(port, &ev);
	KPNP_TEST_CHECK(c, kpnp_fp_fs_count(&r->fs, "store/") == 0u);
	KPNP_TEST_CHECK(c, kpnp_fp_fs_count(&r->fs, "tmp/") == 0u);
}

/* ---- the url of a GET ---- */

void kpnp_fc_url_given_back(const kpnp_fileport *port, kpnp_test_check *c)
{
	run *r = begin(port);
	char url[URL_MAX];
	bool same = true;
	size_t i;

	get_url("http://cdn.example/f/", 0u, 100u, url);
	site_add(&r->web, url, 200u, NULL, kpnp_span_of(bytes_of(r, 0u, 0u, 100u), 100u));
	get_entry(port, "http://cdn.example/f/", 3u);
	KPNP_TEST_CHECK(c, r->rec.bytes != 0u && r->rec.done == 1u && r->rec.done_url[0] == 3u);
	for (i = 0u; i < r->rec.bytes && i < CALLS_MAX; i++) {
		same = same && r->rec.bytes_url[i] == 3u;
	}
	KPNP_TEST_CHECK(c, same);
	scene(r, port, KPNP_FP_GLOBAL); /* no site: a 404, which ends the GET of url 3 */
	get_entry(port, "http://cdn.example/f/", 3u);
	KPNP_TEST_CHECK(c, r->rec.fail == 1u && r->rec.fail_url[0] == 3u);
	/* bytes the client discards end that fetch: neither done nor fail follows */
	scene(r, port, KPNP_FP_GLOBAL);
	site_add(&r->web, url, 200u, NULL, kpnp_span_of(bytes_of(r, 0u, 0u, 100u), 100u));
	r->rec.discard_at = 1u;
	get_entry(port, "http://cdn.example/f/", 3u);
	KPNP_TEST_CHECK(c, r->rec.bytes == 1u && r->rec.done == 0u && r->rec.fail == 0u);
}

/* ---- the adapter and a real client over a real server ---- */

#define STEP_US UINT64_C(10000)
#define ENTRY_SIZE 3000u

typedef struct pair {
	sh s;
	ch c;
	kpnp_addr from;
	kpnp_conn_id cid;
	uint8_t url_bytes[96];
	size_t done;
	size_t failed;
} pair;

static pair g_pair;

static kpnp_result pair_open(pair *p, const char *base_a, const char *base_b)
{
	const char *const urls[2] = {base_a, base_b};
	size_t n;

	memset(p, 0, sizeof *p);
	sh_config(&p->s, 1u);
	ch_config(&p->c);
	n = xh_url_list(p->url_bytes, urls, 2u);
	p->s.ext[0].size = (uint32_t)sizeof p->s.ext[0];
	p->s.ext[0].name = KPNP_HASHFETCH_EXT;
	p->s.ext[0].bytes = kpnp_span_of(p->url_bytes, n);
	p->s.cfg.ext = p->s.ext;
	p->s.cfg.ext_count = 1u;
	p->c.ext[0].name = KPNP_HASHFETCH_EXT;
	p->c.cfg.ext = p->c.ext;
	p->c.cfg.ext_count = 1u;
	p->s.cfg.level_arena_budget = 0u;
	p->c.cfg.level_arena_budget = 0u;
	p->from.size = (uint32_t)sizeof p->from;
	p->from.family = KPNP_AF_LOCAL;
	p->from.port = 27901u;
	if (kpnp_server_create(&p->s.cfg, &p->s.s) != KPNP_OK || sh_level(&p->s, KPNP_LEVEL_OPEN) != KPNP_OK ||
	    sh_classes_min(&p->s) != KPNP_OK || kpnp_client_create(&p->c.cfg, &p->c.c) != KPNP_OK ||
	    ch_bind_min(&p->c) != KPNP_OK) {
		return KPNP_E_STATE;
	}
	return xh_connect(&p->s, &p->c, &p->from, &p->cid);
}

/* rounds steps: the datagrams of each side to the other, the server's events dropped, the client's given to the
   adapter; it stops at the first DONE of an entry. */
static void pair_pump(pair *p, const kpnp_fileport *port, size_t rounds)
{
	size_t k;

	for (k = 0u; k < rounds && p->done == 0u; k++) {
		sh_out o;

		while (ch_poll(&p->c, &o) == KPNP_OK) {
			(void)sh_dgram(&p->s, &p->from, kpnp_span_of(o.b, o.n));
		}
		while (sh_poll(&p->s, p->cid, &o) == KPNP_OK) {
			(void)ch_dgram(&p->c, kpnp_span_of(o.b, o.n));
		}
		while (sh_next(&p->s) == KPNP_OK) {
		}
		while (ch_next(&p->c) == KPNP_OK) {
			p->done += p->c.ev.kind == KPNP_CEV_FILE_DONE ? 1u : 0u;
			p->failed += p->c.ev.kind == KPNP_CEV_FILE_FAILED ? 1u : 0u;
			port->event(port->ctx, &p->c.ev);
		}
		if (port->step != NULL) {
			(void)port->step(port->ctx);
		}
		ch_at(&p->c, STEP_US);
		sh_at(&p->s, STEP_US);
	}
}

/* The entry's manifest entry given and the level sent, as the game does; KPNP_OK when both were taken. */
static kpnp_result pair_level(pair *p)
{
	static kpnp_test_file f;
	static char text[KPNP_PATH_MAX + 1u];
	static kpnp_manifest_entry entry;

	f.seed = SEED;
	f.entry = 0u;
	f.size = ENTRY_SIZE;
	f.flags = KPNP_MANIFEST_IN_BAND;
	f.path = "maps/it.bsp";
	if (kpnp_test_file_entry(&f, text, &entry) != KPNP_OK || kpnp_server_manifest(p->s.s, &entry, 1u) != KPNP_OK) {
		return KPNP_E_STATE;
	}
	return kpnp_server_level(p->s.s, p->cid, kpnp_entity_of(1u));
}

void kpnp_fc_with_client(const kpnp_fileport *port, kpnp_test_check *c)
{
	static const char *const base_a = "http://cdn.example/a/";
	static const char *const base_b = "https://cdn2.example/b/";
	pair *p = &g_pair;
	run *r = begin(port);
	char url[URL_MAX];
	const kpnp_fp_file *f;

	memcpy(r->wrong, bytes_of(r, 0u, 0u, ENTRY_SIZE), ENTRY_SIZE);
	r->wrong[0] = (uint8_t)~r->wrong[0];
	get_url(base_a, 0u, ENTRY_SIZE, url);
	site_add(&r->web, url, 200u, NULL, kpnp_span_of(r->wrong, ENTRY_SIZE));
	get_url(base_b, 0u, ENTRY_SIZE, url);
	site_add(&r->web, url, 200u, NULL, kpnp_span_of(bytes_of(r, 0u, 0u, ENTRY_SIZE), ENTRY_SIZE));
	if (pair_open(p, base_a, base_b) != KPNP_OK) {
		SETUP_CHECK(c, false);
		(void)ch_destroy(&p->c);
		(void)sh_destroy(&p->s);
		return;
	}
	r->env.calls = kpnp_fp_calls_of(p->c.c);
	port->start(port->ctx, &r->env);
	pair_pump(p, port, 10u); /* the HELLOs exchanged */
	SETUP_CHECK(c, pair_level(p) == KPNP_OK);
	pair_pump(p, port, 400u);
	settle(port); /* what the last round's events left */
	/* the library refused the first URL's bytes (their hash), took the second's, and the file is in the store */
	KPNP_TEST_CHECK(c, p->done == 1u && p->failed == 0u && r->web.requests == 2u);
	f = stored_of(r, 0u, ENTRY_SIZE);
	KPNP_TEST_CHECK(c, f != NULL && f->len == ENTRY_SIZE &&
	                       memcmp(f->data, bytes_of(r, 0u, 0u, ENTRY_SIZE), ENTRY_SIZE) == 0);
	KPNP_TEST_CHECK(c, kpnp_fp_fs_count(&r->fs, "tmp/") == 0u);
	KPNP_TEST_CHECK(c, ch_destroy(&p->c));
	KPNP_TEST_CHECK(c, sh_destroy(&p->s));
}

bool kpnp_fc_found(const kpnp_test_check *c)
{
	return c->failed > 0u && strstr(c->first, ": setup: ") == NULL;
}
