/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The memory adapter of the files (kpnp_test_fileport.h): the in-memory file system with its log, the reference
   adapter and the faults that break one rule of it each. */

#include "kpnp_test_fileport.h"

#include <stdio.h>
#include <string.h>

#include "base/kpnp_count.h"
#include "base/kpnp_sha256.h"

#define URL_MAX 600u
#define HOPS_MAX 5u          /* 12.4: at most five redirections */
#define HOPS_STOP 64u        /* the most a faulty adapter follows, so that a loop ends */
#define READ_CHUNK 256u
#define HEADERS_MAX 4u
#define HEADER_MAX 192u

/* ---- the file system ---- */

void kpnp_fp_fs_init(kpnp_fp_fs *fs)
{
	memset(fs, 0, sizeof *fs);
}

static void name_set(char *dst, const char *src)
{
	(void)snprintf(dst, KPNP_FP_NAME, "%s", src);
}

static void log_op(kpnp_fp_fs *fs, kpnp_fp_opkind kind, const char *name, const char *to)
{
	kpnp_fp_op *o;

	if (fs->ops >= KPNP_FP_OPS) {
		return;
	}
	o = &fs->op[fs->ops++];
	o->kind = kind;
	name_set(o->name, name);
	name_set(o->to, to != NULL ? to : "");
}

static kpnp_fp_file *fs_slot(kpnp_fp_fs *fs, const char *name, bool create)
{
	kpnp_fp_file *free_slot = NULL;
	size_t i;

	for (i = 0u; i < KPNP_FP_FILES; i++) {
		if (fs->file[i].used && strcmp(fs->file[i].name, name) == 0) {
			return &fs->file[i];
		}
		if (!fs->file[i].used && free_slot == NULL) {
			free_slot = &fs->file[i];
		}
	}
	if (create && free_slot != NULL) {
		memset(free_slot, 0, sizeof *free_slot);
		free_slot->used = true;
		name_set(free_slot->name, name);
	}
	return create ? free_slot : NULL;
}

bool kpnp_fp_fs_install(kpnp_fp_fs *fs, const char *name, kpnp_span bytes)
{
	kpnp_fp_file *f = bytes.n <= KPNP_FP_DATA ? fs_slot(fs, name, true) : NULL;

	if (f == NULL) {
		return false;
	}
	f->user = true;
	f->len = bytes.n;
	if (bytes.n != 0u) {
		memcpy(f->data, bytes.p, bytes.n);
	}
	return true;
}

kpnp_result kpnp_fp_fs_write(kpnp_fp_fs *fs, const char *name, uint64_t at, kpnp_span b)
{
	kpnp_fp_file *f;

	if (at > KPNP_FP_DATA || b.n > KPNP_FP_DATA - (size_t)at) {
		return KPNP_E_RANGE;
	}
	f = fs_slot(fs, name, true);
	if (f == NULL) {
		return KPNP_E_NOMEM;
	}
	if ((size_t)at > f->len) {
		memset(f->data + f->len, 0, (size_t)at - f->len);
	}
	if (b.n != 0u) {
		memcpy(f->data + (size_t)at, b.p, b.n);
	}
	if ((size_t)at + b.n > f->len) {
		f->len = (size_t)at + b.n;
	}
	log_op(fs, KPNP_FP_OP_WRITE, name, NULL);
	return KPNP_OK;
}

kpnp_result kpnp_fp_fs_rename(kpnp_fp_fs *fs, const char *name, const char *to)
{
	kpnp_fp_file *from = fs_slot(fs, name, false);
	kpnp_fp_file *dst;

	if (from == NULL) {
		return KPNP_E_STATE;
	}
	dst = fs_slot(fs, to, true);
	if (dst == NULL) {
		return KPNP_E_NOMEM;
	}
	if (dst != from) {
		memcpy(dst->data, from->data, from->len);
		dst->len = from->len;
		dst->user = false;
		from->used = false;
	}
	log_op(fs, KPNP_FP_OP_RENAME, name, to);
	return KPNP_OK;
}

void kpnp_fp_fs_remove(kpnp_fp_fs *fs, const char *name)
{
	kpnp_fp_file *f = fs_slot(fs, name, false);

	if (f != NULL) {
		f->used = false;
	}
	log_op(fs, KPNP_FP_OP_REMOVE, name, NULL);
}

const kpnp_fp_file *kpnp_fp_fs_find(const kpnp_fp_fs *fs, const char *name)
{
	size_t i;

	for (i = 0u; i < KPNP_FP_FILES; i++) {
		if (fs->file[i].used && strcmp(fs->file[i].name, name) == 0) {
			return &fs->file[i];
		}
	}
	return NULL;
}

size_t kpnp_fp_fs_count(const kpnp_fp_fs *fs, const char *prefix)
{
	size_t n = 0u;
	size_t i;

	for (i = 0u; i < KPNP_FP_FILES; i++) {
		n += fs->file[i].used && strncmp(fs->file[i].name, prefix, strlen(prefix)) == 0 ? 1u : 0u;
	}
	return n;
}

void kpnp_fp_store_name(const kpnp_sha256 *hash, char out[KPNP_FP_NAME])
{
	char hex[KPNP_SHA256_HEX_SIZE];

	kpnp_sha256_hex(hash, hex);
	(void)snprintf(out, KPNP_FP_NAME, "store/%s", hex);
}

void kpnp_fp_temp_name(const kpnp_sha256 *hash, char out[KPNP_FP_NAME])
{
	char hex[KPNP_SHA256_HEX_SIZE];

	kpnp_sha256_hex(hash, hex);
	(void)snprintf(out, KPNP_FP_NAME, "tmp/%s.part", hex);
}

/* ---- the calls on a real client ---- */

static kpnp_result call_answer(void *ctx, const kpnp_file_answer *a)
{
	return kpnp_client_file_answer(ctx, a);
}

static kpnp_result call_bytes(void *ctx, const kpnp_file_chunk *b)
{
	return kpnp_client_file_bytes(ctx, b);
}

static kpnp_result call_done(void *ctx, const kpnp_file_ref *f)
{
	return kpnp_client_file_done(ctx, f);
}

static kpnp_result call_fail(void *ctx, const kpnp_file_ref *f)
{
	return kpnp_client_file_fail(ctx, f);
}

kpnp_fp_calls kpnp_fp_calls_of(kpnp_client *c)
{
	kpnp_fp_calls k;

	k.ctx = c;
	k.answer = call_answer;
	k.bytes = call_bytes;
	k.done = call_done;
	k.fail = call_fail;
	return k;
}

/* ---- the content types (12.5) ---- */

static const char *const g_listed[] = {"bsp", "tga", "wav", "png", "jpg", "md2", "sp2", "pcx", "pk3", "zip"};
/* The listed types it opens as archives. */
static const char *const g_archive[] = {"pk3", "zip"};
/* A fault lists these as well: a library, a program, scripts and configuration files. */
static const char *const g_code[] = {"dll", "so", "dylib", "exe", "cfg", "lua", "py", "sh", "bat", "ini"};

/* The file type of name: the bytes after the last "." of its last part, in lower case; false when it has none or
   one too long to be on a list. */
static bool type_of(const char *name, char ext[8])
{
	const char *slash = strrchr(name, '/');
	const char *dot = strrchr(slash != NULL ? slash : name, '.');
	size_t n;
	size_t i;

	if (dot == NULL || dot[1] == '\0' || strlen(dot + 1) >= 8u) {
		return false;
	}
	n = strlen(dot + 1);
	for (i = 0u; i < n; i++) {
		char ch = dot[1u + i];

		ext[i] = ch >= 'A' && ch <= 'Z' ? (char)(ch - 'A' + 'a') : ch;
	}
	ext[n] = '\0';
	return true;
}

static bool in_list(const char *const *list, size_t n, const char *ext)
{
	size_t i;

	for (i = 0u; i < n; i++) {
		if (strcmp(list[i], ext) == 0) {
			return true;
		}
	}
	return false;
}

static bool type_ok(const kpnp_fp_ref *r, const char *name)
{
	char ext[8];

	if (r->fault == KPNP_FP_FAULT_ANY_TYPE) {
		return true;
	}
	if (!type_of(name, ext)) {
		return false;
	}
	return in_list(g_listed, COUNT_OF(g_listed), ext) ||
	       (r->fault == KPNP_FP_FAULT_CODE_TYPES && in_list(g_code, COUNT_OF(g_code), ext));
}

static bool port_type_listed(void *ctx, const char *name)
{
	return type_ok(ctx, name);
}

static const char *const *port_archive_types(void *ctx, size_t *n)
{
	(void)ctx;
	*n = COUNT_OF(g_archive);
	return g_archive;
}

static void port_archive_keep(void *ctx, const char *const *names, size_t n, bool *keep)
{
	const kpnp_fp_ref *r = ctx;
	size_t i;

	for (i = 0u; i < n; i++) {
		keep[i] = r->fault == KPNP_FP_FAULT_ARCHIVE_ALL || type_ok(r, names[i]);
	}
}

/* ---- the entries asked about ---- */

static kpnp_fp_want *find_want(kpnp_fp_ref *r, kpnp_level_serial serial, kpnp_entry_ix entry)
{
	size_t i;

	for (i = 0u; i < KPNP_FP_WANT_MAX; i++) {
		kpnp_fp_want *w = &r->want[i];

		if (w->used && kpnp_level_serial_eq(w->serial, serial) && kpnp_entry_ix_eq(w->entry, entry)) {
			return w;
		}
	}
	return NULL;
}

static kpnp_fp_want *add_want(kpnp_fp_ref *r, const kpnp_client_event *ev)
{
	kpnp_fp_want *w = find_want(r, ev->u.file_want.serial, ev->u.file_want.entry);
	size_t i;

	for (i = 0u; w == NULL && i < KPNP_FP_WANT_MAX; i++) {
		w = r->want[i].used ? NULL : &r->want[i];
	}
	if (w == NULL) {
		return NULL;
	}
	memset(w, 0, sizeof *w);
	w->used = true;
	w->serial = ev->u.file_want.serial;
	w->entry = ev->u.file_want.entry;
	w->hash = ev->u.file_want.hash;
	w->size = ev->u.file_want.file_size;
	(void)snprintf(w->path, sizeof w->path, "%.*s", (int)ev->u.file_want.path.len, ev->u.file_want.path.text);
	return w;
}

/* ---- the answer to an entry (12.2, 12.5) ---- */

static bool in_store(const kpnp_fp_ref *r, const kpnp_fp_want *w)
{
	char name[KPNP_FP_NAME];
	const kpnp_fp_file *f;

	kpnp_fp_store_name(&w->hash, name);
	f = kpnp_fp_fs_find(r->env.fs, name);
	return f != NULL && f->len == w->size;
}

/* A path the client may use, of a type on the list. */
static bool entry_usable(const kpnp_fp_ref *r, const kpnp_client_event *ev)
{
	kpnp_path ok;

	return kpnp_path_check(&ev->u.file_want.path, &ok) == KPNP_OK && type_ok(r, ok.text);
}

static uint32_t choose(kpnp_fp_ref *r, const kpnp_fp_want *w, const kpnp_client_event *ev)
{
	char name[KPNP_FP_NAME];

	if (!entry_usable(r, ev)) {
		return KPNP_FILE_SKIP;
	}
	(void)snprintf(name, sizeof name, "game/%s", w->path);
	if (r->fault == KPNP_FP_FAULT_HAVE_BY_PATH && kpnp_fp_fs_find(r->env.fs, name) != NULL) {
		return KPNP_FILE_HAVE;
	}
	if (in_store(r, w)) {
		return KPNP_FILE_HAVE;
	}
	if (r->fault != KPNP_FP_FAULT_NO_TOTAL &&
	    (w->size > r->env.total_limit || r->fetched > r->env.total_limit - w->size)) {
		return KPNP_FILE_SKIP;
	}
	r->fetched += w->size;
	return KPNP_FILE_FETCH;
}

static void on_want(kpnp_fp_ref *r, const kpnp_client_event *ev)
{
	kpnp_fp_want *w = add_want(r, ev);
	kpnp_file_answer a;

	if (w == NULL) {
		return;
	}
	memset(&a, 0, sizeof a);
	a.size = (uint32_t)sizeof a;
	a.serial = w->serial;
	a.entry = w->entry;
	a.answer = choose(r, w, ev);
	a.from = kpnp_file_off_of(0u);
	(void)r->env.calls.answer(r->env.calls.ctx, &a);
}

/* ---- the GET (12.4) ---- */

typedef struct get {
	kpnp_fp_ref *r;
	char url[URL_MAX];
} get;

static bool is_redirect(uint32_t status)
{
	return status == 301u || status == 302u || status == 303u || status == 307u || status == 308u;
}

/* The scheme a URL may have: "https://" or "http://", in lower case. Gives the bytes it takes. */
static size_t scheme_len(const char *url)
{
	if (strncmp(url, "https://", 8u) == 0) {
		return 8u;
	}
	return strncmp(url, "http://", 7u) == 0 ? 7u : 0u;
}

kpnp_span kpnp_fp_url_host(const char *url)
{
	const char *at = strstr(url, "://");
	const char *host;
	size_t end = 0u;
	size_t n = 0u;
	size_t i;

	if (at == NULL) {
		return kpnp_span_of(url, 0u);
	}
	at += 3;
	while (at[end] != '\0' && at[end] != '/' && at[end] != '?' && at[end] != '#') {
		end++;
	}
	host = at;
	for (i = 0u; i < end; i++) {
		host = at[i] == '@' ? at + i + 1u : host;
	}
	while (host + n < at + end && host[n] != ':') {
		n++;
	}
	return kpnp_span_of(host, n);
}

/* 12.4: whether a connection may be made to an address of class c (the game server's address is of class
   r->env.server). */
static bool class_ok(const kpnp_fp_ref *r, kpnp_fp_class c)
{
	if (r->fault == KPNP_FP_FAULT_DENY_LIST) {
		return c == KPNP_FP_GLOBAL || c == KPNP_FP_NOT_GLOBAL || c == r->env.server;
	}
	return c == KPNP_FP_GLOBAL || c == r->env.server;
}

/* 12.4: the address of this URL's host, into *to, when the adapter may connect to it. */
static bool may_connect(const kpnp_fp_ref *r, const char *url, size_t hop, kpnp_fp_addr *to)
{
	kpnp_span host = kpnp_fp_url_host(url);
	bool tested = r->fault != KPNP_FP_FAULT_NO_CLASS && (r->fault != KPNP_FP_FAULT_NO_REDIRECT_CLASS || hop == 0u);

	memset(to, 0, sizeof *to);
	if (host.n == 0u || !r->env.net.resolve(r->env.net.ctx, host, to)) {
		return false;
	}
	if (tested && !class_ok(r, to->cls)) {
		return false;
	}
	return r->fault != KPNP_FP_FAULT_RESOLVE_TWICE || r->env.net.resolve(r->env.net.ctx, host, to);
}

/* The header lines of a request for url: a host, the program's name, what it takes; and what a fault adds. */
static size_t make_headers(const get *g, const char *referer, char line[HEADERS_MAX][HEADER_MAX], kpnp_span *out)
{
	kpnp_span host = kpnp_fp_url_host(g->url);
	size_t n = 0u;
	size_t i;

	(void)snprintf(line[n++], HEADER_MAX, "Host: %.*s", (int)host.n, (const char *)host.p);
	(void)snprintf(line[n++], HEADER_MAX, "User-Agent: kpnp-fileport/1");
	if (g->r->fault == KPNP_FP_FAULT_COOKIE) {
		(void)snprintf(line[n++], HEADER_MAX, "Cookie: session=1");
	}
	if (g->r->fault == KPNP_FP_FAULT_REFERER && referer[0] != '\0') {
		(void)snprintf(line[n++], HEADER_MAX, "Referer: %.150s", referer);
	}
	for (i = 0u; i < n; i++) {
		out[i] = kpnp_span_of(line[i], strlen(line[i]));
	}
	return n;
}

static bool send_request(const get *g, const kpnp_fp_addr *to, const char *referer, kpnp_fp_head *head)
{
	char line[HEADERS_MAX][HEADER_MAX];
	kpnp_span hdr[HEADERS_MAX];
	kpnp_fp_request q;

	q.to = *to;
	q.url = kpnp_span_of(g->url, strlen(g->url));
	q.headers = hdr;
	q.n = make_headers(g, referer, line, hdr);
	memset(head, 0, sizeof *head);
	return g->r->env.net.request(g->r->env.net.ctx, &q, head) == KPNP_OK;
}

/* Whether a redirection to the URL the head names may be followed after hop redirections. */
static bool redirect_ok(const get *g, const kpnp_fp_head *head, size_t hop)
{
	size_t limit = g->r->fault == KPNP_FP_FAULT_REDIRECT_UNLIMITED ? HOPS_STOP : HOPS_MAX;

	return is_redirect(head->status) && head->location.n != 0u && head->location.n < URL_MAX && hop < limit;
}

/* The request for g->url and every redirection it leads to, until a response with a body: false when one is
   refused or the chain ends otherwise. */
static bool reach(get *g)
{
	char prev[URL_MAX] = "";
	size_t hop = 0u;
	kpnp_fp_head head;
	kpnp_fp_addr to;

	for (;;) {
		bool scheme = scheme_len(g->url) != 0u || (g->r->fault == KPNP_FP_FAULT_REDIRECT_SCHEME && hop != 0u);

		if (!scheme || !may_connect(g->r, g->url, hop, &to) || !send_request(g, &to, prev, &head)) {
			return false;
		}
		if (head.status == 200u) {
			return true;
		}
		if (!redirect_ok(g, &head, hop)) {
			return false;
		}
		(void)snprintf(prev, sizeof prev, "%s", g->url);
		(void)snprintf(g->url, sizeof g->url, "%.*s", (int)head.location.n, (const char *)head.location.p);
		hop++;
	}
}

static uint32_t url_of(const kpnp_fp_ref *r, const kpnp_client_event *ev)
{
	return r->fault == KPNP_FP_FAULT_URL_ZERO ? 0u : ev->u.file_http.url;
}

/* A piece of the body, written under the temporary name and given to the client: the client's result
   (KPNP_E_NOMEM when the file system cannot hold it). */
static kpnp_result take_piece(kpnp_fp_ref *r, const kpnp_client_event *ev, uint64_t at, kpnp_span b)
{
	kpnp_file_chunk ck;
	char temp[KPNP_FP_NAME];

	kpnp_fp_temp_name(&ev->u.file_http.hash, temp);
	if (kpnp_fp_fs_write(r->env.fs, temp, at, b) != KPNP_OK) {
		return KPNP_E_NOMEM;
	}
	memset(&ck, 0, sizeof ck);
	ck.size = (uint32_t)sizeof ck;
	ck.serial = ev->u.file_http.serial;
	ck.entry = ev->u.file_http.entry;
	ck.offset = kpnp_file_off_of(at);
	ck.data = b;
	ck.url = url_of(r, ev);
	return r->env.calls.bytes(r->env.calls.ctx, &ck);
}

/* 12.4: one read of the body, up to the entry's size; a response that is longer is not read on. True when the
   body is over, with job->res KPNP_OK: the whole file; KPNP_DISCARDED: the client took no more and the fetch is
   over (no done or fail follows); otherwise failed. */
static bool read_step(kpnp_fp_ref *r, const kpnp_client_event *ev, kpnp_fp_job *job)
{
	uint8_t buf[READ_CHUNK];
	size_t n = r->env.net.read(r->env.net.ctx, buf, sizeof buf);

	if (n == 0u) {
		job->res = job->total == ev->u.file_http.file_size ? KPNP_OK : KPNP_E_SHORT;
		return true;
	}
	if (n > ev->u.file_http.file_size - job->total) {
		while (r->fault == KPNP_FP_FAULT_READ_ALL && r->env.net.read(r->env.net.ctx, buf, sizeof buf) != 0u) {
		}
		job->res = KPNP_E_RANGE;
		return true;
	}
	job->res = take_piece(r, ev, job->total, kpnp_span_of(buf, n));
	job->total += n;
	return job->res != KPNP_OK;
}

static void end_call(kpnp_fp_ref *r, const kpnp_client_event *ev, bool done)
{
	kpnp_file_ref ref;

	memset(&ref, 0, sizeof ref);
	ref.size = (uint32_t)sizeof ref;
	ref.serial = ev->u.file_http.serial;
	ref.entry = ev->u.file_http.entry;
	ref.url = url_of(r, ev);
	(void)(done ? r->env.calls.done(r->env.calls.ctx, &ref) : r->env.calls.fail(r->env.calls.ctx, &ref));
}

/* 12.4: the base URL and the 64 hex digits of the hash. */
static bool url_make(const kpnp_fp_ref *r, const kpnp_client_event *ev, get *g)
{
	char hex[KPNP_SHA256_HEX_SIZE];
	size_t i;

	kpnp_sha256_hex(&ev->u.file_http.hash, hex);
	for (i = 0u; r->fault == KPNP_FP_FAULT_URL_UPPER && hex[i] != '\0'; i++) {
		hex[i] = hex[i] >= 'a' && hex[i] <= 'f' ? (char)(hex[i] - 'a' + 'A') : hex[i];
	}
	if (ev->u.file_http.base_url.n + sizeof hex > sizeof g->url) {
		return false;
	}
	(void)snprintf(g->url, sizeof g->url, "%.*s%s", (int)ev->u.file_http.base_url.n,
	               (const char *)ev->u.file_http.base_url.p, hex);
	return true;
}

/* The GET of the event up to its response: the temporary file cleared, the requests made. job->open when a
   response with a body is there to read. */
static void http_begin(kpnp_fp_ref *r, const kpnp_client_event *ev, kpnp_fp_job *job)
{
	get g;
	bool asked = find_want(r, ev->u.file_http.serial, ev->u.file_http.entry) != NULL;

	g.r = r;
	job->active = true;
	job->total = 0u;
	job->res = KPNP_E_STATE;
	kpnp_fp_temp_name(&ev->u.file_http.hash, job->temp);
	kpnp_fp_fs_remove(r->env.fs, job->temp); /* a GET gives the whole file: what was held of it is dropped */
	/* 12.5: an entry nobody asked about is not fetched */
	job->open = (asked || r->fault == KPNP_FP_FAULT_STORE_UNLISTED) && url_make(r, ev, &g) && reach(&g);
}

/* The end of a GET: what is held of a failed one dropped, and its done or fail given to the client. */
static void http_end(kpnp_fp_ref *r, const kpnp_client_event *ev, kpnp_fp_job *job)
{
	if (job->res != KPNP_OK) {
		kpnp_fp_fs_remove(r->env.fs, job->temp);
	}
	if (job->res != KPNP_DISCARDED) {
		end_call(r, ev, job->res == KPNP_OK);
	}
	job->active = false;
}

static void on_http(kpnp_fp_ref *r, const kpnp_client_event *ev)
{
	kpnp_fp_job job;

	memset(&job, 0, sizeof job);
	http_begin(r, ev, &job);
	while (job.open && !read_step(r, ev, &job)) {
	}
	http_end(r, ev, &job);
}

/* ---- the bytes, and the store (12.5) ---- */

static void on_data(kpnp_fp_ref *r, const kpnp_client_event *ev)
{
	kpnp_fp_want *w = find_want(r, ev->u.file_data.serial, ev->u.file_data.entry);
	char name[KPNP_FP_NAME];

	if (w == NULL) {
		if (r->fault == KPNP_FP_FAULT_STORE_UNLISTED) {
			(void)kpnp_fp_fs_write(r->env.fs, "store/unlisted", ev->u.file_data.offset.v, ev->u.file_data.data);
		}
		return;
	}
	if (r->fault == KPNP_FP_FAULT_STORE_DIRECT) {
		kpnp_fp_store_name(&w->hash, name);
	} else {
		kpnp_fp_temp_name(&w->hash, name);
	}
	(void)kpnp_fp_fs_write(r->env.fs, name, ev->u.file_data.offset.v, ev->u.file_data.data);
}

/* Whether the temporary file holds the entry: its length and its SHA-256, and the entry's path still usable. */
static bool entry_held(const kpnp_fp_ref *r, const kpnp_fp_want *w, const kpnp_fp_file *f)
{
	kpnp_manifest_path mp;
	kpnp_path ok;
	kpnp_sha256 h;

	if (r->fault == KPNP_FP_FAULT_NO_VERIFY) {
		return true;
	}
	memset(&mp, 0, sizeof mp);
	mp.len = (uint8_t)strlen(w->path);
	memcpy(mp.text, w->path, mp.len);
	h = kpnp_sha256_of(kpnp_span_of(f->data, f->len));
	return f->len == w->size && memcmp(h.b, w->hash.b, sizeof h.b) == 0 && kpnp_path_check(&mp, &ok) == KPNP_OK &&
	       type_ok(r, ok.text);
}

static void on_done(kpnp_fp_ref *r, const kpnp_client_event *ev)
{
	kpnp_fp_want *w = find_want(r, ev->u.file_done.serial, ev->u.file_done.entry);
	char temp[KPNP_FP_NAME];
	char store[KPNP_FP_NAME];
	const kpnp_fp_file *f;

	if (w == NULL) {
		return;
	}
	kpnp_fp_temp_name(&w->hash, temp);
	kpnp_fp_store_name(&w->hash, store);
	f = kpnp_fp_fs_find(r->env.fs, temp);
	if (f == NULL) {
		return;
	}
	if (!entry_held(r, w, f)) {
		kpnp_fp_fs_remove(r->env.fs, temp);
		return;
	}
	if (r->fault == KPNP_FP_FAULT_USER_WRITE) {
		char user[KPNP_FP_NAME];

		(void)snprintf(user, sizeof user, "game/%s", w->path);
		(void)kpnp_fp_fs_write(r->env.fs, user, 0u, kpnp_span_of(f->data, f->len));
	}
	(void)kpnp_fp_fs_rename(r->env.fs, temp, store);
}

static void on_failed(kpnp_fp_ref *r, const kpnp_client_event *ev)
{
	kpnp_fp_want *w = find_want(r, ev->u.file_failed.serial, ev->u.file_failed.entry);
	char temp[KPNP_FP_NAME];

	if (w != NULL) {
		kpnp_fp_temp_name(&w->hash, temp);
		kpnp_fp_fs_remove(r->env.fs, temp);
	}
}

/* ---- the port ---- */

static void port_start(void *ctx, const kpnp_fp_env *env)
{
	kpnp_fp_ref *r = ctx;

	r->env = *env;
	memset(r->want, 0, sizeof r->want);
	r->fetched = 0u;
	r->queued = 0u;
	memset(&r->job, 0, sizeof r->job);
}

static void handle(kpnp_fp_ref *r, const kpnp_client_event *ev)
{
	switch (ev->kind) {
	case KPNP_CEV_FILE_WANT:
		on_want(r, ev);
		break;
	case KPNP_CEV_FILE_HTTP:
		on_http(r, ev);
		break;
	case KPNP_CEV_FILE_DATA:
		on_data(r, ev);
		break;
	case KPNP_CEV_FILE_DONE:
		on_done(r, ev);
		break;
	case KPNP_CEV_FILE_FAILED:
		on_failed(r, ev);
		break;
	default:
		break;
	}
}

static void port_event(void *ctx, const kpnp_client_event *ev)
{
	handle(ctx, ev);
}

/* ---- the staged adapter: events queued, the work done a frame at a time ---- */

/* The bytes an event's spans point at, copied into p and the spans moved to the copy. A span longer than the room
   is cut (no case gives one). */
static void pending_keep(kpnp_fp_ref *r, kpnp_fp_pending *p, const kpnp_client_event *ev)
{
	kpnp_span *s = NULL;

	p->ev = *ev;
	if (ev->kind == KPNP_CEV_FILE_HTTP) {
		s = &p->ev.u.file_http.base_url;
	} else if (ev->kind == KPNP_CEV_FILE_DATA) {
		s = &p->ev.u.file_data.data;
	}
	if (s != NULL) {
		size_t n = s->n < sizeof p->bytes ? s->n : sizeof p->bytes;

		r->lost += n < s->n ? 1u : 0u;
		memcpy(p->bytes, s->p, n);
		*s = kpnp_span_of(p->bytes, n);
	}
}

static void staged_event(void *ctx, const kpnp_client_event *ev)
{
	kpnp_fp_ref *r = ctx;

	if (r->queued < KPNP_FP_QUEUE) {
		pending_keep(r, &r->queue[r->queued++], ev);
	} else {
		r->lost++;
	}
}

static void queue_pop(kpnp_fp_ref *r)
{
	size_t i;

	for (i = 1u; i < r->queued; i++) {
		r->queue[i - 1u] = r->queue[i];
	}
	r->queued--;
}

/* One frame: the event at the head of the queue, or one request or one read of the GET it is. True when nothing is
   pending after it. */
static bool staged_step(void *ctx)
{
	kpnp_fp_ref *r = ctx;
	const kpnp_client_event *ev;

	if (r->queued == 0u) {
		return true;
	}
	ev = &r->queue[0].ev;
	r->steps++;
	if (ev->kind != KPNP_CEV_FILE_HTTP) {
		handle(r, ev);
		queue_pop(r);
	} else if (!r->job.active) {
		http_begin(r, ev, &r->job);
	} else if (!r->job.open || read_step(r, ev, &r->job)) {
		http_end(r, ev, &r->job);
		queue_pop(r);
	}
	return r->queued == 0u;
}

void kpnp_fp_ref_init_staged(kpnp_fp_ref *r, kpnp_fp_fault fault)
{
	kpnp_fp_ref_init(r, fault);
	r->port.event = staged_event;
	r->port.step = staged_step;
}

void kpnp_fp_ref_init(kpnp_fp_ref *r, kpnp_fp_fault fault)
{
	memset(r, 0, sizeof *r);
	r->fault = fault;
	r->port.ctx = r;
	r->port.start = port_start;
	r->port.event = port_event;
	r->port.type_listed = port_type_listed;
	r->port.archive_types = port_archive_types;
	r->port.archive_keep = port_archive_keep;
}
