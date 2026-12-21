/* SPDX-License-Identifier: GPL-2.0-or-later */
/* HELLO, PARAM and extension negotiation state (4.5, 4.6, 4.7, 12.4). The control codecs read and write the HELLO
   and PARAM bodies; this file keeps what a connection holds of them: this side's values, the peer's, the active
   extensions with their blocks, the hash-fetch base URLs and the snapshot interval. */

#include "sm/kpnp_params.h"

#include <string.h>

#include "base/kpnp_bytes.h"
#include "codec/kpnp_control.h"
#include "kpnp/codec/control.h"
#include "kpnp/diag.h"

#define EXT_BASE_FIRST 64u /* 4.7: the least base a server gives */
#define EXT_BLOCK 32u      /* 4.7: the numbers of one block */
#define URL_MAX 255u       /* 12.4: the longest base URL */
#define US_PER_MS 1000u    /* "ack_delay" travels in milliseconds */

struct kpnp_params {
	kpnp_reg_from side;
	uint32_t offered_count;
	kpnp_proto_ver offered[KPNP_CONNECT_VERSIONS_MAX];
	kpnp_proto_ver chosen;
	kpnp_param_limits own; /* a server's snap_interval is the interval it last sent */
	kpnp_span software;
	uint64_t reserved_id;
	size_t own_count;
	kpnp_param_ext own_ext[KPNP_PARAMS_MAX_EXT];
	size_t out_count; /* the extensions this side's HELLO lists */
	kpnp_ext_view out_ext[KPNP_PARAMS_MAX_EXT];
	bool peer_seen;
	kpnp_param_limits peer; /* a client's snap_interval is the server's, rounded to whole ticks once it can be */
	kpnp_span peer_software;
	size_t active_count;
	kpnp_param_ext active[KPNP_PARAMS_MAX_EXT];
	size_t url_count;
	kpnp_span urls[KPNP_HASHFETCH_URLS_MAX];
	kpnp_dur_us tick_len;    /* the current level's; zero before the first */
	uint64_t peer_snap_sent; /* client: the server's "snap_usec" as sent */
	bool peer_snap_known;    /* client: a server's "snap_usec" was read */
	bool snap_due;           /* server: REQ-PARAM-004 */
};

static kpnp_reg_from peer_of(kpnp_reg_from side)
{
	return side == KPNP_FROM_CLIENT ? KPNP_FROM_SERVER : KPNP_FROM_CLIENT;
}

static kpnp_result protocol(uint32_t *diag, uint32_t code)
{
	*diag = code;
	return KPNP_E_PROTOCOL;
}

/* s copied into a; an empty span takes no block. */
static kpnp_result span_copy(kpnp_arena *a, kpnp_span s, kpnp_span *out)
{
	void *block = NULL;
	kpnp_result r;

	if (s.n == 0u) {
		*out = kpnp_span_of(NULL, 0u);
		return KPNP_OK;
	}
	r = kpnp_arena_alloc(a, s.n, 1u, &block);
	if (r == KPNP_OK) {
		memcpy(block, s.p, s.n);
		*out = kpnp_span_of(block, s.n);
	}
	return r;
}

static bool version_before(const kpnp_proto_ver *list, uint32_t i)
{
	uint32_t j;

	for (j = 0u; j < i; j++) {
		if (kpnp_proto_ver_eq(list[j], list[i])) {
			return true;
		}
	}
	return false;
}

/* ---- 12.4: the hash-fetch base URLs ---- */

static bool is_hashfetch(kpnp_span name)
{
	return kpnp_span_eq(name, kpnp_span_of(KPNP_HASHFETCH_EXT, sizeof KPNP_HASHFETCH_EXT - 1u));
}

/* The length of the scheme a base URL begins with, "https://" or "http://" in lower case; 0 for any other. */
static size_t url_scheme(kpnp_span url)
{
	static const char *const schemes[] = {"https://", "http://"};
	size_t i;

	for (i = 0u; i < sizeof schemes / sizeof schemes[0]; i++) {
		size_t n = strlen(schemes[i]);

		if (url.n >= n && memcmp(url.p, schemes[i], n) == 0) {
			return n;
		}
	}
	return 0u;
}

/* 12.4, REQ-HTTP-001, REQ-HTTP-010: the test on the bytes. The host is empty when no byte follows the scheme or
   that byte is "/" or ":"; user information is an "@" before the first "/" after the scheme; a query or a fragment
   is any "?" or "#". */
static bool url_ok(kpnp_span url)
{
	size_t s = url_scheme(url);
	const uint8_t *host;
	const uint8_t *slash;

	if (s == 0u || url.n == s || url.p[s] == '/' || url.p[s] == ':' || url.p[url.n - 1u] != '/') {
		return false;
	}
	if (memchr(url.p, '?', url.n) != NULL || memchr(url.p, '#', url.n) != NULL) {
		return false;
	}
	host = url.p + s;
	slash = memchr(host, '/', url.n - s);
	return memchr(host, '@', (size_t)(slash - host)) == NULL;
}

/* 12.4, REQ-HTTP-009: the bytes after the name of KPNP_HASHFETCH_EXT: a count of 1 to 4 (KPNP_E_RANGE otherwise)
   and as many strings of at most 255 bytes, nothing after them. The well-formed URLs go to urls when it is not
   NULL; *valid is their number and *count the number listed. */
static kpnp_result urls_read(kpnp_span bytes, kpnp_span *urls, size_t *valid, size_t *count)
{
	kpnp_reader r;
	uint64_t n;
	uint64_t i;

	*valid = 0u;
	*count = 0u;
	kpnp_reader_init(&r, bytes);
	n = kpnp_read_varint(&r);
	if (kpnp_reader_result(&r) == KPNP_OK && (n < 1u || n > KPNP_HASHFETCH_URLS_MAX)) {
		return KPNP_E_RANGE;
	}
	for (i = 0u; i < n && kpnp_reader_result(&r) == KPNP_OK; i++) {
		kpnp_span url = kpnp_read_string_max(&r, URL_MAX);

		if (kpnp_reader_result(&r) == KPNP_OK && url_ok(url)) {
			if (urls != NULL) {
				urls[*valid] = url;
			}
			(*valid)++;
		}
	}
	if (kpnp_reader_result(&r) != KPNP_OK) {
		return kpnp_reader_result(&r);
	}
	*count = (size_t)n;
	return kpnp_reader_at_end(&r) ? KPNP_OK : KPNP_E_TRAILING;
}

/* ---- this side's HELLO ---- */

/* 4.5: parameter id is sent when this side sends it in a HELLO and v is not its default. */
static void send_if_set(kpnp_hello *h, kpnp_reg_from side, uint32_t id, uint64_t v)
{
	const kpnp_reg_param *reg = kpnp_reg_param_find(kpnp_param_id_of(id));

	if (reg != NULL && (reg->from & (uint32_t)side) != 0u && (reg->has_def == 0u || reg->def != v)) {
		h->present |= kpnp_pid_bit(id);
	}
}

static void hello_limits(kpnp_hello *h, const kpnp_param_limits *l)
{
	h->mtu = l->mtu;
	h->rate = l->rate;
	h->window = l->window;
	h->max_message = l->max_message;
	h->max_entities = l->max_entities;
	h->max_classes = l->max_classes;
	h->max_table_bytes = l->max_table_bytes;
	h->max_table_entries = l->max_table_entries;
	h->snap_usec = l->snap_interval.v;
	h->max_tables = l->max_tables;
	h->history = l->history;
	h->max_parts = l->max_parts;
	h->max_manifest = l->max_manifest;
	h->ack_delay = l->ack_delay.v / US_PER_MS;
}

static void hello_present(kpnp_hello *h, kpnp_reg_from side)
{
	send_if_set(h, side, KPNP_PID_MTU, h->mtu);
	send_if_set(h, side, KPNP_PID_RATE, h->rate.v);
	send_if_set(h, side, KPNP_PID_WINDOW, h->window);
	send_if_set(h, side, KPNP_PID_MAX_MESSAGE, h->max_message);
	send_if_set(h, side, KPNP_PID_MAX_ENTITIES, h->max_entities);
	send_if_set(h, side, KPNP_PID_MAX_CLASSES, h->max_classes);
	send_if_set(h, side, KPNP_PID_MAX_TABLE_BYTES, h->max_table_bytes);
	send_if_set(h, side, KPNP_PID_MAX_TABLE_ENTRIES, h->max_table_entries);
	send_if_set(h, side, KPNP_PID_SNAP_USEC, h->snap_usec);
	send_if_set(h, side, KPNP_PID_MAX_TABLES, h->max_tables);
	send_if_set(h, side, KPNP_PID_HISTORY, h->history);
	send_if_set(h, side, KPNP_PID_MAX_PARTS, h->max_parts);
	send_if_set(h, side, KPNP_PID_MAX_MANIFEST, h->max_manifest);
	send_if_set(h, side, KPNP_PID_ACK_DELAY, h->ack_delay);
}

/* 4.5, REQ-HELLO-007: the client sends the versions of its connect word as written, the server the one in use. */
static void hello_build(const kpnp_params *p, kpnp_hello *h)
{
	memset(h, 0, sizeof *h);
	h->size = (uint32_t)sizeof *h;
	if (p->side == KPNP_FROM_CLIENT) {
		h->offered_count = p->offered_count;
		memcpy(h->offered, p->offered, sizeof h->offered);
	} else {
		h->offered_count = 1u;
		h->offered[0] = p->chosen;
	}
	hello_limits(h, &p->own);
	hello_present(h, p->side);
	if (p->software.n != 0u) {
		h->present |= kpnp_pid_bit(KPNP_PID_SOFTWARE);
		h->software = p->software;
	}
	h->reserved_id = p->reserved_id;
	h->ext = p->out_ext;
	h->ext_count = p->out_count;
}

/* ---- the extensions ---- */

static void out_ext_set(kpnp_params *p, size_t i, const kpnp_param_ext *e)
{
	kpnp_ext_view *v = &p->out_ext[i];

	memset(v, 0, sizeof *v);
	v->size = (uint32_t)sizeof *v;
	v->name_ok = 1u;
	v->base = e->base;
	v->name = kpnp_ext_name_span(&e->name);
	v->bytes = e->bytes;
}

/* The index of this side's extension named name; own_count when there is none. */
static size_t own_find(const kpnp_params *p, kpnp_span name)
{
	size_t i;

	for (i = 0u; i < p->own_count; i++) {
		if (kpnp_span_eq(kpnp_ext_name_span(&p->own_ext[i].name), name)) {
			break;
		}
	}
	return i;
}

static uint32_t mask_first(size_t n)
{
	return n >= 32u ? UINT32_MAX : (UINT32_C(1) << n) - 1u;
}

/* 4.7, REQ-EXT-005, REQ-EXT-008: the server's extensions in mask become active, in the order of its list; each that
   needs a block gets the next of 64, 96, 128 and so on, every other base 0. Its HELLO lists them. */
static void server_activate(kpnp_params *p, uint32_t mask)
{
	size_t blocks = 0u;
	size_t n = 0u;
	size_t i;

	for (i = 0u; i < p->own_count; i++) {
		kpnp_param_ext *e = &p->active[n];

		if ((mask & (UINT32_C(1) << i)) == 0u) {
			continue;
		}
		*e = p->own_ext[i];
		e->base = e->needs_block ? EXT_BASE_FIRST + EXT_BLOCK * (uint64_t)blocks++ : 0u;
		out_ext_set(p, n, e);
		n++;
	}
	p->active_count = n;
	p->out_count = n;
}

/* 4.5, REQ-HELLO-008: the extensions of the client's HELLO the server also has, as a mask of its list. A name off
   the syntax of 4.7 is ignored, and so is every base the client gives. */
static kpnp_result server_take_exts(kpnp_params *p, const kpnp_hello *h)
{
	uint32_t mask = 0u;
	size_t i;

	for (i = 0u; i < h->ext_count; i++) {
		kpnp_ext_view e = {.size = (uint32_t)sizeof e};
		kpnp_result r = kpnp_hello_ext(h, i, &e);
		size_t j;

		if (r != KPNP_OK) {
			return r;
		}
		j = own_find(p, e.name);
		if (e.name_ok != 0u && j < p->own_count) {
			mask |= UINT32_C(1) << j;
		}
	}
	server_activate(p, mask);
	return KPNP_OK;
}

/* 12.4, REQ-HTTP-001, REQ-HTTP-009: the server's base URLs: a count outside 1 to 4, or bytes that do not hold the
   list, close the connection; a URL not of the form is ignored. */
static kpnp_result urls_take(kpnp_params *p, kpnp_span bytes, uint32_t *diag)
{
	size_t valid;
	size_t count;

	if (urls_read(bytes, p->urls, &valid, &count) != KPNP_OK) {
		return protocol(diag, (uint32_t)KPNP_DIAG_HTTP_URLS);
	}
	p->url_count = valid;
	return KPNP_OK;
}

/* 4.7, REQ-EXT-006, REQ-EXT-010: one extension of the server's HELLO. The client must have offered it; a base of 0
   for one that needs a block is a protocol error, and the base of one that needs none is ignored. */
static kpnp_result client_take_ext(kpnp_params *p, kpnp_arena *a, const kpnp_ext_view *e, uint32_t *diag)
{
	size_t j = own_find(p, e->name);
	kpnp_param_ext *act;
	kpnp_result r;

	if (j == p->own_count || p->active_count == KPNP_PARAMS_MAX_EXT ||
	    (p->own_ext[j].needs_block && e->base == 0u)) {
		return protocol(diag, (uint32_t)KPNP_DIAG_EXT_BAD);
	}
	act = &p->active[p->active_count];
	*act = p->own_ext[j];
	act->base = act->needs_block ? e->base : 0u;
	r = span_copy(a, e->bytes, &act->bytes);
	if (r == KPNP_OK && is_hashfetch(e->name)) {
		r = urls_take(p, act->bytes, diag);
	}
	if (r == KPNP_OK) {
		p->active_count++;
	}
	return r;
}

static kpnp_result client_take_exts(kpnp_params *p, kpnp_arena *a, const kpnp_hello *h, uint32_t *diag)
{
	kpnp_result r = KPNP_OK;
	size_t i;

	for (i = 0u; i < h->ext_count && r == KPNP_OK; i++) {
		kpnp_ext_view e = {.size = (uint32_t)sizeof e};

		r = kpnp_hello_ext(h, i, &e);
		if (r == KPNP_OK) {
			r = client_take_ext(p, a, &e, diag);
		}
	}
	return r;
}

/* ---- the peer's HELLO ---- */

/* 4.5, REQ-HELLO-015: a "rate" below the registry's floor is read as the floor. */
static kpnp_rate rate_read(kpnp_rate v)
{
	const kpnp_reg_param *reg = kpnp_reg_param_find(kpnp_param_id_of(KPNP_PID_RATE));

	if (reg != NULL && reg->has_read_floor != 0u && v.v < reg->read_floor) {
		return kpnp_rate_of(reg->read_floor);
	}
	return v;
}

/* 4.5: the reader has checked each value against its range, so each fits its member. */
static void limits_from_hello(kpnp_param_limits *l, const kpnp_hello *h)
{
	l->mtu = (uint32_t)h->mtu;
	l->rate = rate_read(h->rate);
	l->window = h->window;
	l->max_message = h->max_message;
	l->max_table_bytes = h->max_table_bytes;
	l->max_manifest = h->max_manifest;
	l->snap_interval = kpnp_dur_of(h->snap_usec);
	l->ack_delay = kpnp_dur_of(h->ack_delay * US_PER_MS);
	l->max_entities = (uint32_t)h->max_entities;
	l->max_classes = (uint32_t)h->max_classes;
	l->max_tables = (uint32_t)h->max_tables;
	l->max_table_entries = (uint32_t)h->max_table_entries;
	l->history = (uint32_t)h->history;
	l->max_parts = (uint32_t)h->max_parts;
}

/* 4.5: whether list, a repeated version counted once at its first place, is the list want. */
static bool versions_once_equal(const kpnp_proto_ver *list, uint32_t n, const kpnp_proto_ver *want, uint32_t want_n)
{
	uint32_t k = 0u;
	uint32_t i;

	for (i = 0u; i < n; i++) {
		if (version_before(list, i)) {
			continue;
		}
		if (k == want_n || !kpnp_proto_ver_eq(list[i], want[k])) {
			return false;
		}
		k++;
	}
	return k == want_n;
}

/* 4.5, REQ-HELLO-007: the server's "offered" is the version its answer accepted; the client's is the list of its
   connect word as the server read it. */
static bool offered_matches(const kpnp_params *p, const kpnp_hello *h)
{
	if (p->side == KPNP_FROM_CLIENT) {
		return h->offered_count == 1u && kpnp_proto_ver_eq(h->offered[0], p->chosen);
	}
	return versions_once_equal(h->offered, h->offered_count, p->offered, p->offered_count);
}

static void forget_peer(kpnp_params *p)
{
	p->active_count = 0u;
	p->url_count = 0u;
	if (p->side == KPNP_FROM_SERVER) {
		p->out_count = 0u;
	}
}

kpnp_result kpnp_params_on_hello(kpnp_params *p, kpnp_arena *a, kpnp_span body, uint32_t *diag)
{
	kpnp_hello h;
	kpnp_result r;

	if (p == NULL || a == NULL || diag == NULL || !kpnp_span_valid(body)) {
		return KPNP_E_INVALID;
	}
	*diag = 0u;
	if (p->peer_seen) {
		return KPNP_E_STATE;
	}
	memset(&h, 0, sizeof h);
	h.size = (uint32_t)sizeof h;
	r = kpnp_hello_read(body, peer_of(p->side), &h);
	if (r != KPNP_OK) {
		return protocol(diag, (uint32_t)(r == KPNP_E_LIMIT ? KPNP_DIAG_HELLO_SIZE : KPNP_DIAG_HELLO_BAD));
	}
	if (!offered_matches(p, &h)) {
		return protocol(diag, (uint32_t)KPNP_DIAG_HELLO_OFFERED);
	}
	r = p->side == KPNP_FROM_SERVER ? server_take_exts(p, &h) : client_take_exts(p, a, &h, diag);
	if (r == KPNP_OK) {
		r = span_copy(a, h.software, &p->peer_software);
	}
	if (r != KPNP_OK) {
		forget_peer(p);
		return r;
	}
	limits_from_hello(&p->peer, &h);
	p->peer_seen = true;
	return KPNP_OK;
}

/* ---- creation ---- */

/* 4.1, 4.2: one to eight versions, each 1 to 999 (a server's list as read holds no repeat), chosen among them. */
static bool versions_ok(const kpnp_params_config *cfg)
{
	bool chosen_in = false;
	uint32_t i;

	if (cfg->offered_count < 1u || cfg->offered_count > KPNP_CONNECT_VERSIONS_MAX) {
		return false;
	}
	for (i = 0u; i < cfg->offered_count; i++) {
		uint32_t v = cfg->offered[i].v;

		if (v < 1u || v > KPNP_PROTO_VER_MAX || (cfg->side == KPNP_FROM_SERVER && version_before(cfg->offered, i))) {
			return false;
		}
		chosen_in = chosen_in || kpnp_proto_ver_eq(cfg->offered[i], cfg->chosen);
	}
	return chosen_in;
}

/* 12.4: a server's KPNP_HASHFETCH_EXT gives 1 to 4 base URLs, each well formed. */
static bool hashfetch_bytes_ok(kpnp_span bytes)
{
	size_t valid;
	size_t count;

	return urls_read(bytes, NULL, &valid, &count) == KPNP_OK && valid == count;
}

/* 4.7, 12.4: KPNP_HASHFETCH_EXT numbers nothing. Names twice are the HELLO writer's to refuse. */
static bool exts_ok(const kpnp_params_config *cfg)
{
	size_t i;

	if (cfg->ext_count > KPNP_PARAMS_MAX_EXT || (cfg->ext == NULL && cfg->ext_count != 0u)) {
		return false;
	}
	for (i = 0u; i < cfg->ext_count; i++) {
		const kpnp_param_ext *e = &cfg->ext[i];

		if (!kpnp_span_valid(e->bytes)) {
			return false;
		}
		if (is_hashfetch(kpnp_ext_name_span(&e->name)) &&
		    (e->needs_block || (cfg->side == KPNP_FROM_SERVER && !hashfetch_bytes_ok(e->bytes)))) {
			return false;
		}
	}
	return true;
}

static kpnp_result config_check(const kpnp_params_config *cfg)
{
	if (cfg->side != KPNP_FROM_CLIENT && cfg->side != KPNP_FROM_SERVER) {
		return KPNP_E_INVALID;
	}
	if (!versions_ok(cfg) || cfg->own.ack_delay.v % US_PER_MS != 0u || !kpnp_span_valid(cfg->software) ||
	    !exts_ok(cfg)) {
		return KPNP_E_INVALID;
	}
	return KPNP_OK;
}

static kpnp_result params_fill(kpnp_params *p, kpnp_arena *a, const kpnp_params_config *cfg)
{
	kpnp_result r;
	size_t i;

	p->side = cfg->side;
	p->offered_count = cfg->offered_count;
	memcpy(p->offered, cfg->offered, sizeof p->offered);
	p->chosen = cfg->chosen;
	p->own = cfg->own;
	p->reserved_id = cfg->reserved_id;
	p->own_count = cfg->ext_count;
	r = span_copy(a, cfg->software, &p->software);
	for (i = 0u; i < cfg->ext_count && r == KPNP_OK; i++) {
		p->own_ext[i] = cfg->ext[i];
		p->own_ext[i].base = 0u;
		r = span_copy(a, cfg->ext[i].bytes, &p->own_ext[i].bytes);
		if (p->side == KPNP_FROM_CLIENT) {
			out_ext_set(p, i, &p->own_ext[i]);
		}
	}
	if (p->side == KPNP_FROM_CLIENT) {
		p->out_count = cfg->ext_count;
	}
	return r;
}

/* What this side would send is checked by the HELLO writer, so that a configuration is judged once: a server's with
   every extension it has active, which bounds any subset a client can choose. */
static kpnp_result hello_check(kpnp_params *p)
{
	uint8_t buf[KPNP_HELLO_BODY_MAX];
	kpnp_hello h;
	size_t len = 0u;
	kpnp_result r;

	if (p->side == KPNP_FROM_SERVER) {
		server_activate(p, mask_first(p->own_count));
	}
	hello_build(p, &h);
	r = kpnp_hello_write(&h, p->side, kpnp_mspan_of(buf, sizeof buf), &len);
	forget_peer(p);
	return r == KPNP_E_BUFFER ? KPNP_E_INVALID : r;
}

kpnp_result kpnp_params_create(kpnp_arena *a, const kpnp_params_config *cfg, kpnp_params **out)
{
	kpnp_arena_mark start;
	void *block = NULL;
	kpnp_result r;

	if (a == NULL || cfg == NULL || out == NULL) {
		return KPNP_E_INVALID;
	}
	*out = NULL;
	r = config_check(cfg);
	if (r != KPNP_OK) {
		return r;
	}
	start = kpnp_arena_mark_now(a);
	r = kpnp_arena_alloc(a, sizeof(kpnp_params), _Alignof(kpnp_params), &block);
	if (r == KPNP_OK) {
		r = params_fill(block, a, cfg);
	}
	if (r == KPNP_OK) {
		r = hello_check(block);
	}
	if (r != KPNP_OK) {
		(void)kpnp_arena_rewind(a, start);
		return r;
	}
	*out = block;
	return KPNP_OK;
}

/* A sum that stays at SIZE_MAX once past it. */
static size_t add_sat(size_t a, size_t b)
{
	return a > SIZE_MAX - b ? SIZE_MAX : a + b;
}

/* The struct, its padding, the copies of this side's texts, and those of the peer's: every copy is a part of the
   peer's HELLO body, which is at most KPNP_HELLO_BODY_MAX bytes. */
size_t kpnp_params_need(const kpnp_params_config *cfg)
{
	size_t n = sizeof(kpnp_params) + _Alignof(kpnp_params) - 1u + KPNP_HELLO_BODY_MAX;
	size_t i;

	if (cfg == NULL || cfg->ext_count > KPNP_PARAMS_MAX_EXT || (cfg->ext_count != 0u && cfg->ext == NULL)) {
		return SIZE_MAX;
	}
	n = add_sat(n, cfg->software.n);
	for (i = 0u; i < cfg->ext_count; i++) {
		n = add_sat(n, cfg->ext[i].bytes.n);
	}
	return n;
}

kpnp_result kpnp_params_write_hello(const kpnp_params *p, kpnp_mspan out, size_t *len)
{
	kpnp_hello h;

	if (p == NULL || len == NULL || !kpnp_mspan_valid(out)) {
		return KPNP_E_INVALID;
	}
	*len = 0u;
	if (p->side == KPNP_FROM_SERVER && !p->peer_seen) {
		return KPNP_E_STATE;
	}
	hello_build(p, &h);
	return kpnp_hello_write(&h, p->side, out, len);
}

/* ---- PARAM (4.6) ---- */

/* 4.6, REQ-PARAM-006: v as a whole number of ticks, the next one above it when it is zero or not whole. */
static uint64_t whole_ticks(uint64_t v, uint64_t tick)
{
	uint64_t n = v / tick + (v % tick != 0u ? 1u : 0u);

	return (n == 0u ? 1u : n) * tick;
}

/* 4.6: a client keeps the server's interval as sent until it has a tick length to apply. */
static void peer_snap(kpnp_params *p, uint64_t v, kpnp_dur_us tick_len)
{
	if (p->side == KPNP_FROM_SERVER) {
		p->peer.snap_interval = kpnp_dur_of(v);
		return;
	}
	p->peer_snap_sent = v;
	p->peer_snap_known = true;
	p->peer.snap_interval = kpnp_dur_of(tick_len.v == 0u ? v : whole_ticks(v, tick_len.v));
}

/* 4.6, REQ-PARAM-002, -003, -008, -009, -010, REQ-RATE-010 */
kpnp_result kpnp_params_on_param(kpnp_params *p, kpnp_span body, kpnp_dur_us tick_len, kpnp_param_update *out,
	uint32_t *diag)
{
	kpnp_param m;

	if (p == NULL || out == NULL || diag == NULL || !kpnp_span_valid(body)) {
		return KPNP_E_INVALID;
	}
	*diag = 0u;
	memset(out, 0, sizeof *out);
	if (!p->peer_seen) {
		return KPNP_E_STATE;
	}
	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	if (kpnp_param_read(body, peer_of(p->side), &m) != KPNP_OK) {
		return protocol(diag, (uint32_t)KPNP_DIAG_PARAM_BAD);
	}
	if ((m.present & kpnp_pid_bit(KPNP_PID_RATE)) != 0u) {
		p->peer.rate = rate_read(m.rate);
		out->has_rate = true;
		out->rate = p->peer.rate;
	}
	if ((m.present & kpnp_pid_bit(KPNP_PID_SNAP_USEC)) != 0u) {
		peer_snap(p, m.snap_usec, tick_len);
		out->has_snap_interval = true;
		out->snap_interval = p->peer.snap_interval;
	}
	return KPNP_OK;
}

/* 4.6, REQ-PARAM-001: the PARAM for a change; a server's interval is a whole number of ticks of the level. */
static kpnp_result param_out(const kpnp_params *p, const kpnp_param_update *in, kpnp_dur_us tick_len, kpnp_param *m)
{
	memset(m, 0, sizeof *m);
	m->size = (uint32_t)sizeof *m;
	if (!in->has_rate && !in->has_snap_interval) {
		return KPNP_E_INVALID;
	}
	if (in->has_rate) {
		m->present |= kpnp_pid_bit(KPNP_PID_RATE);
		m->rate = in->rate;
	}
	if (!in->has_snap_interval) {
		return KPNP_OK;
	}
	if (p->side == KPNP_FROM_SERVER && tick_len.v == 0u) {
		return KPNP_E_STATE;
	}
	if (p->side == KPNP_FROM_SERVER && (in->snap_interval.v == 0u || in->snap_interval.v % tick_len.v != 0u)) {
		return KPNP_E_INVALID;
	}
	m->present |= kpnp_pid_bit(KPNP_PID_SNAP_USEC);
	m->snap_usec = in->snap_interval.v;
	return KPNP_OK;
}

kpnp_result kpnp_params_write_param(kpnp_params *p, const kpnp_param_update *in, kpnp_dur_us tick_len,
	kpnp_mspan out, size_t *len)
{
	kpnp_param m;
	kpnp_result r;

	if (p == NULL || in == NULL || len == NULL || !kpnp_mspan_valid(out)) {
		return KPNP_E_INVALID;
	}
	*len = 0u;
	r = param_out(p, in, tick_len, &m);
	if (r == KPNP_OK) {
		r = kpnp_param_write(&m, p->side, out, len);
	}
	if (r != KPNP_OK) {
		return r;
	}
	if (in->has_rate) {
		p->own.rate = in->rate;
	}
	if (in->has_snap_interval) {
		p->own.snap_interval = in->snap_interval;
		p->snap_due = false;
	}
	return KPNP_OK;
}

/* 4.6, REQ-PARAM-004, REQ-PARAM-006 */
void kpnp_params_on_level(kpnp_params *p, kpnp_dur_us tick_len)
{
	if (p == NULL || tick_len.v == 0u) {
		return;
	}
	if (p->side == KPNP_FROM_SERVER && tick_len.v != p->tick_len.v) {
		p->snap_due = true;
	}
	if (p->side == KPNP_FROM_CLIENT && p->peer_snap_known) {
		p->peer.snap_interval = kpnp_dur_of(whole_ticks(p->peer_snap_sent, tick_len.v));
	}
	p->tick_len = tick_len;
}

/* ---- queries ---- */

const kpnp_param_limits *kpnp_params_peer_limits(const kpnp_params *p)
{
	return p != NULL && p->peer_seen ? &p->peer : NULL;
}

kpnp_span kpnp_params_peer_software(const kpnp_params *p)
{
	return p != NULL ? p->peer_software : kpnp_span_of(NULL, 0u);
}

size_t kpnp_params_active_ext_count(const kpnp_params *p)
{
	return p != NULL ? p->active_count : 0u;
}

const kpnp_param_ext *kpnp_params_active_ext_at(const kpnp_params *p, size_t i)
{
	return p != NULL && i < p->active_count ? &p->active[i] : NULL;
}

/* 4.7, REQ-EXT-002 */
bool kpnp_params_ext_owns(const kpnp_params *p, uint64_t number)
{
	size_t i;

	if (p == NULL) {
		return false;
	}
	for (i = 0u; i < p->active_count; i++) {
		uint64_t base = p->active[i].base;

		if (base != 0u && number >= base && number - base < EXT_BLOCK) {
			return true;
		}
	}
	return false;
}

bool kpnp_params_snap_usec_due(const kpnp_params *p)
{
	return p != NULL && p->side == KPNP_FROM_SERVER && p->snap_due;
}

size_t kpnp_params_http_url_count(const kpnp_params *p)
{
	return p != NULL ? p->url_count : 0u;
}

kpnp_span kpnp_params_http_url_at(const kpnp_params *p, size_t i)
{
	return p != NULL && i < p->url_count ? p->urls[i] : kpnp_span_of(NULL, 0u);
}
