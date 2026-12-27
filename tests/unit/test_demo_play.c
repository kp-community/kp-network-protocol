/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.demo_play: the demo player (kpnp/kpnp.h, 13) over demos written by hand from the RFC with
   support/kpnp_test_demo.h: the order of the first two records, the records it skips, the ends of a file and what
   each is reported as, the checks a client makes, the first serial of a reader, the limits and extensions of the
   record of kind 1 and the limits the player holds lower, the progress of feed, the time of each event and its peek,
   the bytes of the game's units as they were recorded, and the player's message figure. Every scenario ends with
   exactly one KPNP_CEV_CLOSED. Public interface and test support only. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "kpnp/codec/control.h"
#include "kpnp/codec/decl.h"
#include "kpnp/codec/demofmt.h"
#include "kpnp/diag.h"
#include "kpnp/kpnp.h"
#include "kpnp_test_alloc.h"
#include "kpnp_test_demo.h"

#define FILE_CAP (1u << 20)
#define POOL_CAP 8192u
#define MAX_EVENTS 2048u
#define SMALL 65536u

static kpnp_test_alloc g_alloc;
static uint8_t g_file[FILE_CAP];
static uint8_t g_pool[POOL_CAP];
static size_t g_pool_n;

/* ---- message bodies, built byte by byte ---- */

static uint8_t *pool_take(size_t n)
{
	uint8_t *at = g_pool + g_pool_n;

	TEST_ASSERT(n <= POOL_CAP - g_pool_n);
	g_pool_n += n;
	return at;
}

static size_t put_var(uint8_t *out, uint64_t v)
{
	size_t n = 0u;

	while (v >= 0x80u) {
		out[n++] = (uint8_t)(0x80u | (v & 0x7Fu));
		v >>= 7;
	}
	out[n++] = (uint8_t)v;
	return n;
}

static size_t put_text(uint8_t *out, const char *s)
{
	size_t n = put_var(out, strlen(s));

	memcpy(out + n, s, strlen(s));
	return n + strlen(s);
}

/* 7.1 LEVEL: serial, flags 0, tick, player 0, game, map, title, movement, an empty move_id. */
static kpnp_span level_body(uint64_t serial, const char *game)
{
	uint8_t *o = pool_take(128u);
	size_t n = put_var(o, serial);

	n += put_var(o + n, 0u);
	n += put_var(o + n, 100000u);
	n += put_var(o + n, 0u);
	n += put_text(o + n, game);
	n += put_text(o + n, "m1");
	n += put_text(o + n, "Level");
	n += put_text(o + n, "kp.pmove");
	n += put_var(o + n, 0u);
	return kpnp_span_of(o, n);
}

/* 7.2 CLASSDEF without fields. */
static kpnp_span class_body(uint64_t id, uint64_t kind, const char *name)
{
	uint8_t *o = pool_take(64u);
	size_t n = put_var(o, id);

	n += put_var(o + n, kind);
	n += put_text(o + n, name);
	n += put_var(o + n, 0u);
	n += put_var(o + n, 0u);
	return kpnp_span_of(o, n);
}

static kpnp_span serial_body(uint64_t serial)
{
	uint8_t *o = pool_take(10u);

	return kpnp_span_of(o, put_var(o, serial));
}

/* 12.1 MANIFEST of one entry: the path, a size of 0, a zero hash and no flags. */
static kpnp_span manifest_body(const char *path)
{
	uint8_t *o = pool_take(128u);
	size_t n = put_var(o, 1u);

	n += put_text(o + n, path);
	n += put_var(o + n, 0u);
	memset(o + n, 0, 32u);
	n += 32u;
	n += put_var(o + n, 0u);
	return kpnp_span_of(o, n);
}

/* 4.6 PARAM carrying "rate". */
static kpnp_span param_body(uint64_t rate)
{
	uint8_t *o = pool_take(32u);
	kpnp_param p;
	size_t n = 0u;

	memset(&p, 0, sizeof p);
	p.size = (uint32_t)sizeof p;
	p.present = UINT64_C(1) << 3;
	p.rate = kpnp_rate_of(rate);
	TEST_ASSERT(kpnp_param_write(&p, KPNP_FROM_SERVER, kpnp_mspan_of(o, 32u), &n) == KPNP_OK);
	return kpnp_span_of(o, n);
}

/* 5.6 CLOSE: a reason and a text. */
static kpnp_span close_body(uint64_t reason, const char *text)
{
	uint8_t *o = pool_take(300u);
	kpnp_close c;
	size_t n = 0u;

	memset(&c, 0, sizeof c);
	c.size = (uint32_t)sizeof c;
	c.reason = kpnp_close_reason_of(reason);
	c.text = kpnp_span_of((const uint8_t *)text, strlen(text));
	TEST_ASSERT(kpnp_close_write(&c, kpnp_mspan_of(o, 300u), &n) == KPNP_OK);
	return kpnp_span_of(o, n);
}

/* 9.3 GAMEDATA of the level serial: the serial and a unit of n bytes, each from seed, written at o. */
static kpnp_span gamedata_body(uint8_t *o, uint64_t serial, size_t n, uint8_t seed)
{
	size_t k = put_var(o, serial);
	size_t i;

	for (i = 0u; i < n; i++) {
		o[k + i] = (uint8_t)(seed + (uint8_t)(i * 7u));
	}
	return kpnp_span_of(o, k + n);
}

/* FNV-1a over a game unit, to compare what was played with what was recorded. */
static uint32_t unit_hash(kpnp_span b)
{
	uint32_t h = 2166136261u;
	size_t i;

	for (i = 0u; i < b.n; i++) {
		h = (h ^ b.p[i]) * 16777619u;
	}
	return h;
}

#define MSG(t, b) {kpnp_msg_type_of(t), (b)}

/* ---- the two HELLO records ---- */

/* 4.5: a client's HELLO stating the limits these tests' player holds: its tables and manifest within SMALL. */
static kpnp_hello client_hello(void)
{
	kpnp_hello h;

	memset(&h, 0, sizeof h);
	h.size = (uint32_t)sizeof h;
	h.offered_count = 1u;
	h.offered[0] = kpnp_proto_ver_of(1u);
	h.present = (UINT64_C(1) << 8) | (UINT64_C(1) << 17);
	h.max_table_bytes = SMALL;
	h.max_manifest = SMALL;
	return h;
}

static kpnp_hello server_hello(void)
{
	kpnp_hello h;

	memset(&h, 0, sizeof h);
	h.size = (uint32_t)sizeof h;
	h.offered_count = 1u;
	h.offered[0] = kpnp_proto_ver_of(1u);
	return h;
}

/* A file that starts with the signature and the two HELLO records. */
static void start(kpnp_test_demo *d)
{
	const kpnp_hello c = client_hello();
	const kpnp_hello s = server_hello();

	g_pool_n = 0u;
	kpnp_test_demo_init(d, g_file, sizeof g_file);
	kpnp_test_demo_hellos(d, &c, &s);
}

/* The start of a level as a server's stream 0 gives it: LEVEL, the two classes READY needs, READY. */
static void level_one(kpnp_test_demo *d, uint64_t serial, uint64_t time_us)
{
	const kpnp_test_msg m[] = {MSG(KPNP_MSG_LEVEL, level_body(serial, "main")),
	                           MSG(KPNP_MSG_CLASSDEF, class_body(1u, 2u, "kp.player")),
	                           MSG(KPNP_MSG_CLASSDEF, class_body(2u, 4u, "kp.input")),
	                           MSG(KPNP_MSG_READY, serial_body(serial))};

	kpnp_test_demo_msgs(d, 3u, time_us, m, sizeof m / sizeof m[0]);
}

/* ---- running a file through a player ---- */

typedef struct evrec {
	uint32_t kind;
	uint64_t time;
	uint32_t cause;
	uint32_t by_peer;
	uint64_t reason;
	uint32_t close_diag;
	uint64_t close_diag_count; /* the summary's count of close_diag */
	uint64_t diagnostics;      /* the summary's stats.diagnostics */
	uint32_t diag;
	kpnp_result code;
	size_t text_n;      /* a close's text, its first bytes */
	char text[32];
	size_t unit_n;      /* a game unit's length and hash */
	uint32_t unit_hash;
	uint32_t row_value; /* an event's row, one 32-bit field */
} evrec;

/* An extension's message event: its extension's name, offset, place and the first bytes of its body. */
typedef struct extrec {
	char name[24];
	uint32_t offset;
	uint32_t place;
	size_t body_n;
	uint8_t body[8];
} extrec;

#define EXT_RECS 8u

static extrec g_ext_recs[EXT_RECS]; /* the first of the run, which begin and begin_listing clear */
static size_t g_ext_recs_n;

#define KINDS 24u

typedef struct run {
	kpnp_demo_player *p;
	kpnp_limits lim;
	kpnp_demo_player_config cfg;
	evrec ev[MAX_EVENTS]; /* the first events, and the diagnostic and the close that end play */
	size_t n;
	size_t total[KINDS]; /* the events taken, by kind */
	size_t closed; /* the KPNP_CEV_CLOSED events taken */
	size_t fed;    /* the bytes of the file taken */
	kpnp_result first_error; /* the first result of feed that is not KPNP_OK */
	bool stuck;    /* a feed took nothing while no event waited */
	uint64_t dropped; /* events_dropped as the KPNP_CEV_CLOSED event's summary gives it */
	size_t ext_n;     /* the last CONNECTED event's active extensions, and the base and name of its first */
	uint64_t ext_base;
	char ext_name[KPNP_EXT_NAME_MAX + 1u];
} run;

static void config(run *r)
{
	memset(&r->lim, 0, sizeof r->lim);
	r->lim.size = (uint32_t)sizeof r->lim;
	r->lim.max_table_bytes = SMALL;
	r->lim.max_manifest = SMALL;
	r->lim.max_entities = 2048u;
	r->lim.max_classes = 256u;
	r->lim.max_tables = 64u;
	r->lim.max_table_entries = 65536u;
	r->lim.history = 32u;
	r->lim.max_parts = 32u;
	memset(&r->cfg, 0, sizeof r->cfg);
	r->cfg.size = (uint32_t)sizeof r->cfg;
	r->cfg.limits = &r->lim;
	r->cfg.alloc = &g_alloc.port;
}

static void begin(run *r)
{
	memset(r, 0, sizeof *r);
	g_ext_recs_n = 0u;
	kpnp_test_alloc_init(&g_alloc, 0u, 0u);
	config(r);
	TEST_ASSERT(kpnp_demo_player_create(&r->cfg, &r->p) == KPNP_OK && r->p != NULL);
}

/* An extension's message event kept in g_ext_recs. */
static void ext_rec(const kpnp_client_event *ev)
{
	const kpnp_ext_name *name = ev->u.ext_message.ext;
	extrec *e;
	size_t body;

	if (g_ext_recs_n >= EXT_RECS) {
		return;
	}
	e = &g_ext_recs[g_ext_recs_n++];
	body = ev->u.ext_message.body.n < sizeof e->body ? ev->u.ext_message.body.n : sizeof e->body;
	memset(e, 0, sizeof *e);
	e->offset = ev->u.ext_message.offset;
	e->place = ev->u.ext_message.place;
	e->body_n = ev->u.ext_message.body.n;
	memcpy(e->name, name->text, name->len < sizeof e->name - 1u ? name->len : sizeof e->name - 1u);
	memcpy(e->body, ev->u.ext_message.body.p, body);
}

/* The events the player gives now, at most most of them, until none or the end. */
static size_t drain_some(run *r, size_t most)
{
	size_t got = 0u;

	while (got < most) {
		kpnp_client_event ev;
		evrec *e;

		memset(&ev, 0, sizeof ev);
		ev.size = (uint32_t)sizeof ev;
		if (kpnp_demo_player_next_event(r->p, &ev) != KPNP_OK) {
			return got;
		}
		got++;
		TEST_ASSERT(ev.kind < KINDS);
		r->total[ev.kind]++;
		if (r->n + 3u >= MAX_EVENTS && ev.kind != KPNP_CEV_CLOSED && ev.kind != KPNP_CEV_DIAGNOSTIC) {
			continue;
		}
		TEST_ASSERT(r->n < MAX_EVENTS);
		e = &r->ev[r->n++];
		memset(e, 0, sizeof *e);
		e->kind = ev.kind;
		e->time = ev.demo_time.v;
		if (ev.kind == KPNP_CEV_CLOSED) {
			e->cause = ev.u.closed.cause;
			e->by_peer = ev.u.closed.by_peer;
			e->reason = ev.u.closed.reason.v;
			e->close_diag = ev.u.closed.summary->close_diag;
			e->close_diag_count = e->close_diag < ev.u.closed.summary->diag_code_count
				? ev.u.closed.summary->diag_counts[e->close_diag] : 0u;
			e->diagnostics = ev.u.closed.summary->stats->diagnostics;
			e->text_n = ev.u.closed.text.n < sizeof e->text ? ev.u.closed.text.n : sizeof e->text;
			if (e->text_n != 0u) {
				memcpy(e->text, ev.u.closed.text.p, e->text_n);
			}
			r->dropped = ev.u.closed.summary->stats->events_dropped;
			r->closed++;
		} else if (ev.kind == KPNP_CEV_DIAGNOSTIC) {
			e->diag = ev.u.diagnostic.diag;
			e->code = ev.u.diagnostic.code;
		} else if (ev.kind == KPNP_CEV_GAME_BYTES) {
			e->unit_n = ev.u.game_bytes.unit.n;
			e->unit_hash = unit_hash(ev.u.game_bytes.unit);
		} else if (ev.kind == KPNP_CEV_EXT_MESSAGE) {
			ext_rec(&ev);
		} else if (ev.kind == KPNP_CEV_EVENT && ev.u.event.row.n == sizeof e->row_value) {
			memcpy(&e->row_value, ev.u.event.row.p, sizeof e->row_value);
		} else if (ev.kind == KPNP_CEV_CONNECTED && ev.u.connected.ext_count != 0u) {
			const kpnp_ext_info *x = (const kpnp_ext_info *)kpnp_strided_at(ev.u.connected.ext, 0u);

			r->ext_n = ev.u.connected.ext_count;
			r->ext_base = x->base;
			memcpy(r->ext_name, x->name.text, x->name.len);
		}
	}
	return got;
}

/* Every event the player gives now, until none or the end. */
static size_t drain(run *r)
{
	return drain_some(r, SIZE_MAX);
}

/* The file's bytes in pieces of chunk, the events taken after each; then its end. */
static void play(run *r, size_t n, size_t chunk, bool finish)
{
	size_t at = 0u;

	while (at < n) {
		size_t taken = 12345u;
		size_t give = n - at < chunk ? n - at : chunk;
		kpnp_result res = kpnp_demo_player_feed(r->p, kpnp_span_of(g_file + at, give), &taken);
		size_t got;

		TEST_ASSERT(taken <= give);
		if (res != KPNP_OK && r->first_error == KPNP_OK) {
			r->first_error = res;
		}
		if (res == KPNP_E_CLOSED || res == KPNP_E_STATE) {
			break;
		}
		at += taken;
		got = drain(r);
		if (taken == 0u && got == 0u) {
			r->stuck = true;
			break;
		}
	}
	r->fed = at;
	if (finish && kpnp_demo_player_finish(r->p) != KPNP_E_CLOSED) {
		(void)drain(r);
	}
}

static void play_all(run *r, const kpnp_test_demo *d)
{
	play(r, d->len, d->len, true);
}

static void end_run(run *r)
{
	kpnp_demo_player_destroy(r->p);
	TEST_CHECK(kpnp_test_alloc_clean(&g_alloc));
}

static size_t count_kind(const run *r, uint32_t kind)
{
	return r->total[kind];
}

static const evrec *last(const run *r)
{
	TEST_ASSERT(r->n != 0u);
	return &r->ev[r->n - 1u];
}

/* Exactly one KPNP_CEV_CLOSED, the last event, as cause with close_diag; a diagnostic event for it, but for a kind
   5 record's end, comes just before it. */
static void check_closed(const run *r, uint32_t cause, uint32_t diag)
{
	const evrec *e;

	TEST_CHECK(r->closed == 1u);
	if (r->n == 0u) {
		TEST_CHECK(false);
		return;
	}
	e = last(r);
	TEST_CHECK(e->kind == KPNP_CEV_CLOSED);
	TEST_CHECK_(e->cause == cause, "cause %u, want %u", (unsigned)e->cause, (unsigned)cause);
	TEST_CHECK_(e->close_diag == diag, "close_diag %u, want %u", (unsigned)e->close_diag, (unsigned)diag);
	if (diag != 0u && r->n >= 2u) {
		TEST_CHECK(r->ev[r->n - 2u].kind == KPNP_CEV_DIAGNOSTIC && r->ev[r->n - 2u].diag == diag);
	}
	if (diag != 0u) { /* kpnp/kpnp.h: diag_counts[d], how often code d was found, the ending one included */
		TEST_CHECK_(e->close_diag_count == 1u && e->diagnostics >= 1u, "diag_counts[%u] %u, diagnostics %u",
			(unsigned)diag, (unsigned)e->close_diag_count, (unsigned)e->diagnostics);
	}
	TEST_CHECK(!r->stuck);
}

static void check_demo_end(const run *r, uint32_t diag)
{
	check_closed(r, KPNP_CAUSE_DEMO, diag);
	TEST_CHECK(last(r)->by_peer == 0u && last(r)->reason == 0u);
}

/* Exactly one KPNP_CEV_CLOSED, the last event, cause PROTOCOL with close_diag KPNP_DIAG_DEMO_ORDER counted once in
   its summary, and the diagnostic event for it just before. */
static void check_order_end(const run *r)
{
	TEST_CHECK(r->closed == 1u && r->n >= 2u);
	if (r->n < 2u) {
		return;
	}
	TEST_CHECK(last(r)->kind == KPNP_CEV_CLOSED && last(r)->cause == KPNP_CAUSE_PROTOCOL);
	TEST_CHECK_(last(r)->close_diag == KPNP_DIAG_DEMO_ORDER, "close_diag %u", (unsigned)last(r)->close_diag);
	TEST_CHECK_(last(r)->close_diag_count == 1u && last(r)->diagnostics >= 1u, "diag_counts[74] %u, diagnostics %u",
		(unsigned)last(r)->close_diag_count, (unsigned)last(r)->diagnostics);
	TEST_CHECK(r->ev[r->n - 2u].kind == KPNP_CEV_DIAGNOSTIC && r->ev[r->n - 2u].diag == KPNP_DIAG_DEMO_ORDER);
	TEST_CHECK(r->ev[r->n - 2u].code == KPNP_E_PROTOCOL && !r->stuck);
}

/* After the end every call says so. */
static void check_after_end(run *r)
{
	kpnp_client_event ev;
	size_t taken = 7u;

	memset(&ev, 0, sizeof ev);
	ev.size = (uint32_t)sizeof ev;
	TEST_CHECK(kpnp_demo_player_next_event(r->p, &ev) == KPNP_E_CLOSED);
	TEST_CHECK(kpnp_demo_player_feed(r->p, kpnp_span_of(g_file, 1u), &taken) == KPNP_E_CLOSED && taken == 0u);
	TEST_CHECK(kpnp_demo_player_finish(r->p) == KPNP_E_CLOSED);
}

/* ---- the signature and the first two records ---- */

/* 13, REQ-DEMO-011: a file that does not begin with the signature, or ends before it, is refused. */
static void refuses_signature(void)
{
	static const uint8_t wrong[] = {'K', 'P', 'N', 'P', 0x0Du, 0x0Au, 0x1Au, 0x0Bu, 1u, 0u, 0u};
	run r;
	size_t taken = 9u;

	begin(&r);
	memcpy(g_file, wrong, sizeof wrong);
	TEST_CHECK(kpnp_demo_player_feed(r.p, kpnp_span_of(g_file, sizeof wrong), &taken) == KPNP_E_PROTOCOL);
	TEST_CHECK(taken == sizeof wrong);
	(void)drain(&r);
	check_closed(&r, KPNP_CAUSE_PROTOCOL, KPNP_DIAG_DEMO_REFUSED);
	check_after_end(&r);
	end_run(&r);

	begin(&r);
	memcpy(g_file, wrong, 5u);
	play(&r, 5u, 5u, true);
	check_closed(&r, KPNP_CAUSE_PROTOCOL, KPNP_DIAG_DEMO_REFUSED);
	end_run(&r);

	begin(&r);
	play(&r, 0u, 1u, true);
	check_closed(&r, KPNP_CAUSE_PROTOCOL, KPNP_DIAG_DEMO_REFUSED);
	end_run(&r);
}

/* 13, REQ-DEMO-008, REQ-DEMO-011: the first whole record must be of kind 1 and the second of kind 2, also when it is
   of kind 5, of a kind the reader does not know, or longer than a HELLO record can be; play ends with
   KPNP_DIAG_DEMO_ORDER. A file cut before the record that would be tested is a cut file. */
static void first_two_records(void)
{
	static const struct {
		uint64_t first;
		uint64_t second;
	} bad[] = {{2u, 2u}, {5u, 2u}, {9u, 2u}, {1u, 1u}, {1u, 5u}, {1u, 9u}, {1u, 3u}, {1u, 4u}};
	const kpnp_hello c = client_hello();
	const kpnp_hello s = server_hello();
	uint8_t cb[256];
	uint8_t sb[256];
	size_t cn = 0u;
	size_t sn = 0u;
	size_t i;
	run r;

	TEST_ASSERT(kpnp_hello_write(&c, KPNP_FROM_CLIENT, kpnp_mspan_of(cb, sizeof cb), &cn) == KPNP_OK);
	TEST_ASSERT(kpnp_hello_write(&s, KPNP_FROM_SERVER, kpnp_mspan_of(sb, sizeof sb), &sn) == KPNP_OK);
	for (i = 0u; i < sizeof bad / sizeof bad[0]; i++) {
		kpnp_test_demo d;

		kpnp_test_demo_init(&d, g_file, sizeof g_file);
		kpnp_test_demo_record(&d, bad[i].first, 0u, kpnp_span_of(cb, cn));
		kpnp_test_demo_record(&d, bad[i].second, 0u, kpnp_span_of(sb, sn));
		kpnp_test_demo_end(&d, 0u);
		begin(&r);
		play_all(&r, &d);
		TEST_CHECK_(r.first_error == KPNP_E_PROTOCOL, "kinds %u, %u: %d", (unsigned)bad[i].first,
		            (unsigned)bad[i].second, (int)r.first_error);
		check_order_end(&r);
		TEST_CHECK(count_kind(&r, KPNP_CEV_CONNECTED) == 0u);
		end_run(&r);
	}
	{
		static uint8_t big[KPNP_HELLO_BODY_MAX + 1u];
		kpnp_test_demo d;

		kpnp_test_demo_init(&d, g_file, sizeof g_file);
		kpnp_test_demo_record(&d, 3u, 0u, kpnp_span_of(big, sizeof big)); /* skipped by its length, then judged */
		kpnp_test_demo_record(&d, 2u, 0u, kpnp_span_of(sb, sn));
		begin(&r);
		play_all(&r, &d);
		TEST_CHECK(r.first_error == KPNP_E_PROTOCOL);
		check_order_end(&r);
		end_run(&r);
	}
	{
		kpnp_test_demo d;

		kpnp_test_demo_init(&d, g_file, sizeof g_file);
		begin(&r);
		play_all(&r, &d); /* the signature alone: a cut file */
		check_demo_end(&r, KPNP_DIAG_DEMO_CUT);
		end_run(&r);
		kpnp_test_demo_record(&d, 1u, 0u, kpnp_span_of(cb, cn));
		begin(&r);
		play_all(&r, &d); /* the second record is not there */
		check_demo_end(&r, KPNP_DIAG_DEMO_CUT);
		TEST_CHECK(count_kind(&r, KPNP_CEV_CONNECTED) == 0u);
		end_run(&r);
	}
}

/* A file that starts with the signature, a record of kind 1 at time t1 and a record of kind 2 at time t2. */
static void start_timed(kpnp_test_demo *d, uint64_t t1, uint64_t t2)
{
	const kpnp_hello c = client_hello();
	const kpnp_hello s = server_hello();
	uint8_t cb[256];
	uint8_t sb[256];
	size_t cn = 0u;
	size_t sn = 0u;

	TEST_ASSERT(kpnp_hello_write(&c, KPNP_FROM_CLIENT, kpnp_mspan_of(cb, sizeof cb), &cn) == KPNP_OK);
	TEST_ASSERT(kpnp_hello_write(&s, KPNP_FROM_SERVER, kpnp_mspan_of(sb, sizeof sb), &sn) == KPNP_OK);
	g_pool_n = 0u;
	kpnp_test_demo_init(d, g_file, sizeof g_file);
	kpnp_test_demo_record(d, 1u, t1, kpnp_span_of(cb, cn));
	kpnp_test_demo_record(d, 2u, t2, kpnp_span_of(sb, sn));
}

/* 13, REQ-DEMO-007: the time of the first record is ignored, and that of the second counts. */
static void first_time_ignored(void)
{
	kpnp_test_demo d;
	run r;

	start_timed(&d, 9000000u, 30u);
	level_one(&d, 1u, 10u);
	kpnp_test_demo_end(&d, 2u);
	begin(&r);
	play_all(&r, &d);
	TEST_CHECK(count_kind(&r, KPNP_CEV_LEVEL) == 1u);
	TEST_CHECK(r.ev[1].kind == KPNP_CEV_LEVEL && r.ev[1].time == 40u);
	check_demo_end(&r, 0u);
	TEST_CHECK(last(&r)->time == 42u);
	end_run(&r);
}

/* ---- records of other kinds, and the end ---- */

/* 13, REQ-DEMO-001: a record of a kind the reader does not know is skipped, whatever its body, and its time is added
   to the next record's; one is skipped by its length when it is longer than the player holds. */
static void unknown_kind_skipped_time_added(void)
{
	static uint8_t body[SMALL * 4u];
	kpnp_test_demo d;
	run r;

	start(&d);
	kpnp_test_demo_record(&d, 9u, 500u, kpnp_span_of(body, 3u));
	kpnp_test_demo_record(&d, 77u, 250u, kpnp_span_of(body, sizeof body));
	level_one(&d, 1u, 100u);
	kpnp_test_demo_end(&d, 0u);
	begin(&r);
	play_all(&r, &d);
	TEST_CHECK(count_kind(&r, KPNP_CEV_LEVEL) == 1u && count_kind(&r, KPNP_CEV_READY) == 1u);
	TEST_CHECK(r.ev[1].kind == KPNP_CEV_LEVEL && r.ev[1].time == 850u);
	check_demo_end(&r, 0u);
	end_run(&r);
}

/* 13, REQ-DEMO-005: a record of kind 5 ends play whatever its body, and what follows it is ignored. */
static void kind5_ends_whatever_body(void)
{
	static const uint8_t junk[] = {1u, 2u, 3u};
	kpnp_test_demo d;
	run r;
	size_t taken = 0u;

	start(&d);
	kpnp_test_demo_record(&d, KPNP_DEMO_KIND_END, 7u, kpnp_span_of(junk, sizeof junk));
	level_one(&d, 1u, 0u); /* ignored */
	begin(&r);
	TEST_CHECK(kpnp_demo_player_feed(r.p, kpnp_span_of(g_file, d.len), &taken) == KPNP_OK && taken == d.len);
	(void)drain(&r);
	TEST_CHECK(count_kind(&r, KPNP_CEV_LEVEL) == 0u && count_kind(&r, KPNP_CEV_CONNECTED) == 1u);
	check_demo_end(&r, 0u);
	TEST_CHECK(last(&r)->time == 7u);
	check_after_end(&r);
	end_run(&r);
}

/* 13, REQ-DEMO-003: a file that ends without a record of kind 5, or inside a record, is played up to its last whole
   record: cut at every byte after the signature, play ends as a cut file with the events of the whole records. */
static void cut_inside_record(void)
{
	kpnp_test_demo d;
	kpnp_demo_iter it;
	kpnp_demo_record rec;
	size_t whole[16];
	size_t nrec = 0u;
	size_t cut;
	run r;

	start(&d);
	level_one(&d, 1u, 10u);
	{
		const kpnp_test_msg m[] = {MSG(KPNP_MSG_PARAM, param_body(30000u))};

		kpnp_test_demo_msgs(&d, 3u, 20u, m, 1u);
	}
	kpnp_test_demo_end(&d, 30u);
	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	memset(&rec, 0, sizeof rec);
	rec.size = (uint32_t)sizeof rec;
	TEST_ASSERT(kpnp_demo_begin(&it, kpnp_span_of(g_file, d.len)) == KPNP_OK);
	while (kpnp_demo_next(&it, &rec) == KPNP_OK && nrec < 16u) {
		whole[nrec++] = d.len - it.rest.n;
	}
	for (cut = KPNP_DEMO_SIGNATURE_LEN; cut < d.len; cut++) {
		size_t records = 0u;
		size_t i;

		for (i = 0u; i < nrec; i++) {
			records += whole[i] <= cut ? 1u : 0u;
		}
		begin(&r);
		play(&r, cut, 7u, true);
		check_demo_end(&r, KPNP_DIAG_DEMO_CUT);
		TEST_CHECK_(count_kind(&r, KPNP_CEV_CONNECTED) == (records >= 2u ? 1u : 0u), "cut %u", (unsigned)cut);
		TEST_CHECK_(count_kind(&r, KPNP_CEV_READY) == (records >= 3u ? 1u : 0u), "cut %u", (unsigned)cut);
		TEST_CHECK_(count_kind(&r, KPNP_CEV_PARAM) == (records >= 4u ? 1u : 0u), "cut %u", (unsigned)cut);
		end_run(&r);
	}
	begin(&r);
	play_all(&r, &d);
	check_demo_end(&r, 0u);
	TEST_CHECK(count_kind(&r, KPNP_CEV_PARAM) == 1u);
	end_run(&r);
}

/* 13, REQ-DEMO-003, REQ-DEMO-008: a record header with a malformed varint ends the file as a cut one does, and is
   reported apart, in the first record too. */
static void broken_header(void)
{
	static const uint8_t bad[] = {0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0x01u};
	kpnp_test_demo d;
	run r;

	start(&d);
	level_one(&d, 1u, 0u);
	memcpy(g_file + d.len, bad, sizeof bad);
	begin(&r);
	play(&r, d.len + sizeof bad, 64u, true);
	check_demo_end(&r, KPNP_DIAG_DEMO_BROKEN);
	TEST_CHECK(count_kind(&r, KPNP_CEV_READY) == 1u);
	end_run(&r);

	kpnp_test_demo_init(&d, g_file, sizeof g_file);
	memcpy(g_file + d.len, bad, sizeof bad);
	begin(&r);
	play(&r, d.len + sizeof bad, 64u, true);
	check_demo_end(&r, KPNP_DIAG_DEMO_BROKEN);
	end_run(&r);
}

/* ---- where a message may be ---- */

/* 13, REQ-DEMO-002, REQ-DEMO-006, 6.5: a message in a place it may not travel is a protocol error that ends play
   there: a SNAP in stream 0, a LEVEL in a datagram, STREAM and PAD in either. */
static void wrong_place_protocol(void)
{
	static const struct {
		uint64_t kind;
		uint64_t type;
		uint32_t diag;
	} cases[] = {{3u, KPNP_MSG_SNAP, KPNP_DIAG_WRONG_PLACE},   {4u, KPNP_MSG_LEVEL, KPNP_DIAG_WRONG_PLACE},
	             {3u, KPNP_MSG_STREAM, KPNP_DIAG_WRONG_PLACE}, {4u, KPNP_MSG_STREAM, KPNP_DIAG_WRONG_PLACE},
	             {3u, KPNP_MSG_PAD, KPNP_DIAG_WRONG_PLACE},    {4u, KPNP_MSG_PAD, KPNP_DIAG_WRONG_PLACE},
	             {3u, KPNP_MSG_CLOSE, KPNP_DIAG_WRONG_PLACE}};
	size_t i;

	for (i = 0u; i < sizeof cases / sizeof cases[0]; i++) {
		kpnp_test_demo d;
		kpnp_test_msg m;
		run r;

		start(&d);
		g_pool_n = 0u;
		m.type = kpnp_msg_type_of(cases[i].type);
		m.body = serial_body(1u);
		kpnp_test_demo_msgs(&d, cases[i].kind, 5u, &m, 1u);
		level_one(&d, 1u, 0u); /* never played */
		begin(&r);
		play_all(&r, &d);
		TEST_CHECK_(r.first_error == KPNP_E_PROTOCOL, "case %u: %d", (unsigned)i, (int)r.first_error);
		check_closed(&r, KPNP_CAUSE_PROTOCOL, cases[i].diag);
		TEST_CHECK(count_kind(&r, KPNP_CEV_LEVEL) == 0u && count_kind(&r, KPNP_CEV_CONNECTED) == 1u);
		end_run(&r);
	}
}

/* 13, REQ-DEMO-002, REQ-DEMO-006: every check of a client applies: a CLASSDEF the client refuses ends play, with
   the diagnostic its connection would give, after the events before it. */
static void client_checks_apply(void)
{
	kpnp_test_demo d;
	kpnp_test_msg m[2];
	run r;

	start(&d);
	m[0].type = kpnp_msg_type_of(KPNP_MSG_LEVEL);
	m[0].body = level_body(1u, "main");
	m[1].type = kpnp_msg_type_of(KPNP_MSG_CLASSDEF);
	m[1].body = class_body(0u, 2u, "kp.player"); /* class number 0 */
	kpnp_test_demo_msgs(&d, 3u, 0u, m, 2u);
	kpnp_test_demo_end(&d, 0u);
	begin(&r);
	play_all(&r, &d);
	TEST_CHECK(r.first_error == KPNP_E_PROTOCOL);
	check_closed(&r, KPNP_CAUSE_PROTOCOL, KPNP_DIAG_CLASS_BAD);
	TEST_CHECK(count_kind(&r, KPNP_CEV_LEVEL) == 1u);
	end_run(&r);
}

/* 13, 6.5: a CLOSE in a record of kind 4 ends play as a peer's close: cause PEER, its reason and its text. */
static void close_in_kind4(void)
{
	kpnp_test_demo d;
	kpnp_test_msg m;
	run r;
	size_t taken = 0u;

	start(&d);
	level_one(&d, 1u, 0u);
	m.type = kpnp_msg_type_of(KPNP_MSG_CLOSE);
	m.body = close_body(6u, "see you");
	kpnp_test_demo_msgs(&d, 4u, 3u, &m, 1u);
	level_one(&d, 2u, 0u); /* ignored */
	begin(&r);
	TEST_CHECK(kpnp_demo_player_feed(r.p, kpnp_span_of(g_file, d.len), &taken) == KPNP_OK);
	(void)drain(&r);
	check_closed(&r, KPNP_CAUSE_PEER, 0u);
	TEST_CHECK(last(&r)->by_peer == 1u && last(&r)->reason == 6u);
	TEST_CHECK(last(&r)->text_n == 7u && memcmp(last(&r)->text, "see you", 7u) == 0);
	TEST_CHECK(count_kind(&r, KPNP_CEV_LEVEL) == 1u && count_kind(&r, KPNP_CEV_DIAGNOSTIC) == 0u);
	end_run(&r);
}

/* 13, 6.2: a record of kind 4 whose messages are not whole is refused as a datagram of malformed framing would be. */
static void kind4_malformed_framing(void)
{
	static const uint8_t bad[] = {(uint8_t)KPNP_MSG_PARAM, 9u, 1u};
	kpnp_test_demo d;
	run r;

	start(&d);
	kpnp_test_demo_record(&d, 4u, 0u, kpnp_span_of(bad, sizeof bad));
	begin(&r);
	play_all(&r, &d);
	TEST_CHECK(r.first_error == KPNP_E_PROTOCOL);
	check_closed(&r, KPNP_CAUSE_PROTOCOL, KPNP_DIAG_STREAM_MALFORMED);
	end_run(&r);
}

/* ---- the reader's first serial and the level ---- */

/* 13, 7.1: the first LEVEL's serial is taken as it stands, whatever it is other than zero; the next follows by one,
   and one that does not is refused. */
static void first_serial_as_it_stands(void)
{
	kpnp_test_demo d;
	run r;

	start(&d);
	level_one(&d, 7u, 0u);
	level_one(&d, 8u, 0u);
	kpnp_test_demo_end(&d, 0u);
	begin(&r);
	play_all(&r, &d);
	TEST_CHECK(count_kind(&r, KPNP_CEV_LEVEL) == 2u && count_kind(&r, KPNP_CEV_READY) == 2u);
	check_demo_end(&r, 0u);
	end_run(&r);

	start(&d);
	level_one(&d, 7u, 0u);
	level_one(&d, 10u, 0u);
	begin(&r);
	play_all(&r, &d);
	TEST_CHECK(count_kind(&r, KPNP_CEV_LEVEL) == 1u);
	check_closed(&r, KPNP_CAUSE_PROTOCOL, KPNP_DIAG_LEVEL_SERIAL);
	end_run(&r);

	start(&d);
	level_one(&d, 0u, 0u); /* no level has serial 0 */
	begin(&r);
	play_all(&r, &d);
	TEST_CHECK(count_kind(&r, KPNP_CEV_LEVEL) == 0u && r.first_error == KPNP_E_PROTOCOL);
	end_run(&r);
}

/* 13, REQ-DEMO-004: a demo plays without the movement code its LEVEL names. */
static void no_movement_needed(void)
{
	kpnp_test_demo d;
	run r;

	start(&d);
	level_one(&d, 1u, 0u); /* its LEVEL names "kp.pmove", which nothing here registers */
	kpnp_test_demo_end(&d, 0u);
	begin(&r);
	play_all(&r, &d);
	TEST_CHECK(count_kind(&r, KPNP_CEV_READY) == 1u && count_kind(&r, KPNP_CEV_DIAGNOSTIC) == 0u);
	check_demo_end(&r, 0u);
	end_run(&r);
}

/* 13, 12.1: a recorded MANIFEST gives each entry as KPNP_CEV_FILE_WANT, for information: nothing is fetched, and
   the play is not closed for a file. */
static void manifest_for_information(void)
{
	kpnp_test_demo d;
	kpnp_test_msg m;
	run r;

	start(&d);
	m.type = kpnp_msg_type_of(KPNP_MSG_LEVEL);
	m.body = level_body(1u, "main");
	kpnp_test_demo_msgs(&d, 3u, 0u, &m, 1u);
	m.type = kpnp_msg_type_of(KPNP_MSG_MANIFEST);
	m.body = manifest_body("maps/m1.bsp");
	kpnp_test_demo_msgs(&d, 3u, 1u, &m, 1u);
	kpnp_test_demo_end(&d, 1u);
	begin(&r);
	play_all(&r, &d);
	TEST_CHECK(count_kind(&r, KPNP_CEV_FILE_WANT) == 1u);
	TEST_CHECK(count_kind(&r, KPNP_CEV_FILE_HTTP) == 0u && count_kind(&r, KPNP_CEV_FILE_DATA) == 0u);
	check_demo_end(&r, 0u);
	end_run(&r);
}

/* ---- the record of kind 1 and 2 ---- */

/* 4.5: the limit of parameter bit in h, set one above what the player holds. */
static void limit_above(kpnp_hello *h, unsigned bit)
{
	h->present |= UINT64_C(1) << bit;
	switch (bit) {
	case 5u:
		h->max_message = SMALL + 1u;
		break;
	case 6u:
		h->max_entities = 2049u;
		break;
	case 7u:
		h->max_classes = 257u;
		break;
	case 8u:
		h->max_table_bytes = SMALL + 1u;
		break;
	case 9u:
		h->max_table_entries = 65537u;
		break;
	case 14u:
		h->max_tables = 65u;
		break;
	case 15u:
		h->history = 33u;
		break;
	case 16u:
		h->max_parts = 33u;
		break;
	default:
		h->max_manifest = SMALL + 1u;
		break;
	}
}

/* 13, 4.5, REQ-DEMO-029: a record of kind 1 that states a limit above the player's, whichever it is and by one: a
   limit the player cannot play under ("max_entities", "history", "max_parts", "max_manifest") refuses the file
   there, with KPNP_E_LIMIT and the diagnostic for it; one it holds lower ("max_message", "max_classes",
   "max_table_bytes", "max_table_entries", "max_tables") plays a file whose content fits the player's to its end. */
static void kind1_limit_above_config(void)
{
	static const unsigned bits[] = {5u, 6u, 7u, 8u, 9u, 14u, 15u, 16u, 17u};
	const kpnp_hello s = server_hello();
	size_t i;

	for (i = 0u; i < sizeof bits / sizeof bits[0]; i++) {
		bool lowered = bits[i] == 5u || bits[i] == 7u || bits[i] == 8u || bits[i] == 9u || bits[i] == 14u;
		kpnp_hello c = client_hello();
		kpnp_test_demo d;
		run r;

		limit_above(&c, bits[i]);
		g_pool_n = 0u;
		kpnp_test_demo_init(&d, g_file, sizeof g_file);
		kpnp_test_demo_hellos(&d, &c, &s);
		level_one(&d, 1u, 0u);
		kpnp_test_demo_end(&d, 0u);
		begin(&r);
		play_all(&r, &d);
		if (lowered) {
			TEST_CHECK_(r.first_error == KPNP_OK, "limit %u: %d", bits[i], (int)r.first_error);
			TEST_CHECK(count_kind(&r, KPNP_CEV_READY) == 1u);
			check_demo_end(&r, 0u);
		} else {
			TEST_CHECK_(r.first_error == KPNP_E_LIMIT, "limit %u: %d", bits[i], (int)r.first_error);
			check_demo_end(&r, KPNP_DIAG_DEMO_LIMIT);
			TEST_CHECK(r.ev[r.n - 2u].code == KPNP_E_LIMIT);
			TEST_CHECK(count_kind(&r, KPNP_CEV_CONNECTED) == 0u);
		}
		end_run(&r);
	}
}

/* 13, 4.7: a record of kind 2 that activates an extension the library lacks ends play: feed says so at the next
   call, with the diagnostic for it. */
static void extension_lacking(void)
{
	static const char name[] = "KP_DRAFT_LACKING_1";
	kpnp_ext_view v;
	kpnp_hello s = server_hello();
	const kpnp_hello c = client_hello();
	kpnp_test_demo d;
	size_t taken = 0u;
	run r;

	memset(&v, 0, sizeof v);
	v.size = (uint32_t)sizeof v;
	v.name_ok = 1u;
	v.base = 64u;
	v.name = kpnp_span_of((const uint8_t *)name, sizeof name - 1u);
	s.ext = &v;
	s.ext_count = 1u;
	s.present |= UINT64_C(1) << 10;
	kpnp_test_demo_init(&d, g_file, sizeof g_file);
	kpnp_test_demo_hellos(&d, &c, &s);
	TEST_ASSERT(!d.failed);
	g_pool_n = 0u;
	level_one(&d, 1u, 0u);
	begin(&r);
	TEST_CHECK(kpnp_demo_player_feed(r.p, kpnp_span_of(g_file, d.len), &taken) == KPNP_OK && taken == d.len);
	(void)drain(&r);
	check_demo_end(&r, KPNP_DIAG_DEMO_EXT);
	TEST_CHECK(count_kind(&r, KPNP_CEV_CONNECTED) == 0u);
	TEST_CHECK(kpnp_demo_player_feed(r.p, kpnp_span_of(g_file, 1u), &taken) == KPNP_E_CLOSED);
	end_run(&r);
}

/* An "ext" parameter of a HELLO: name at base, the name the syntax of 4.7 accepts. */
static kpnp_ext_view ext_of(const char *name, uint64_t base)
{
	kpnp_ext_view v;

	memset(&v, 0, sizeof v);
	v.size = (uint32_t)sizeof v;
	v.name_ok = 1u;
	v.base = base;
	v.name = kpnp_span_of((const uint8_t *)name, strlen(name));
	return v;
}

/* The HELLO lists the n extensions of v; with none it has no "ext" parameter. */
static void hello_exts(kpnp_hello *h, const kpnp_ext_view *v, size_t n)
{
	h->ext = v;
	h->ext_count = n;
	if (n != 0u) {
		h->present |= UINT64_C(1) << 10;
	}
}

/* A file whose two HELLO records list the extensions given, with one level and a record of kind 5, played whole. */
static void play_with_exts(run *r, const kpnp_ext_view *cv, size_t cn, const kpnp_ext_view *sv, size_t sn)
{
	kpnp_hello c = client_hello();
	kpnp_hello s = server_hello();
	kpnp_test_demo d;

	hello_exts(&c, cv, cn);
	hello_exts(&s, sv, sn);
	kpnp_test_demo_init(&d, g_file, sizeof g_file);
	kpnp_test_demo_hellos(&d, &c, &s);
	g_pool_n = 0u;
	level_one(&d, 1u, 0u);
	kpnp_test_demo_end(&d, 0u);
	TEST_ASSERT(!d.failed);
	begin(r);
	play_all(r, &d);
}

/* What a file that activates one extension at base 0 plays: one CONNECTED that lists it, the level, a clean end. */
static void check_plays_ext(const run *r, const char *name)
{
	TEST_CHECK_(r->first_error == KPNP_OK, "feed %d", (int)r->first_error);
	TEST_CHECK(count_kind(r, KPNP_CEV_CONNECTED) == 1u && count_kind(r, KPNP_CEV_LEVEL) == 1u);
	check_demo_end(r, 0u);
	TEST_CHECK(r->ext_n == 1u && r->ext_base == 0u);
	TEST_CHECK_(strcmp(r->ext_name, name) == 0, "active %s, want %s", r->ext_name, name);
}

/* 13, 4.7: an extension the library lacks that the server's HELLO lists with a base of 0 numbers nothing, so it has
   no message the player could fail to skip: the file plays. */
static void extension_lacking_base_zero(void)
{
	static const char name[] = "KP_DRAFT_LACKING_1";
	const kpnp_ext_view v = ext_of(name, 0u);
	run r;

	play_with_exts(&r, &v, 1u, &v, 1u);
	check_plays_ext(&r, name);
	end_run(&r);
}

/* 13, 4.7, REQ-EXT-006: a server's HELLO that lists a name, at base 0, the recorded client did not list breaks a
   rule a client applies: the file is refused. */
static void extension_not_offered_refused(void)
{
	const kpnp_ext_view v = ext_of("KP_DRAFT_LACKING_1", 0u);
	run r;

	play_with_exts(&r, NULL, 0u, &v, 1u);
	TEST_CHECK_(r.first_error == KPNP_E_PROTOCOL, "feed %d", (int)r.first_error);
	check_closed(&r, KPNP_CAUSE_PROTOCOL, KPNP_DIAG_EXT_BAD);
	TEST_CHECK(count_kind(&r, KPNP_CEV_LEVEL) == 0u);
	end_run(&r);
}

/* 13, 4.7: a recorded client that listed more extensions than a connection tracks: the one the server activated, at
   base 0, is the last the client listed, and the file still plays. */
static void extension_offer_past_room(void)
{
	enum { NAMES = 40 };
	static char names[NAMES][16];
	kpnp_ext_view cv[NAMES];
	kpnp_ext_view sv;
	size_t i;
	run r;

	for (i = 0u; i < (size_t)NAMES; i++) {
		memcpy(names[i], "KP_DRAFT_X00_1", 15u);
		names[i][10] = (char)('0' + i / 10u);
		names[i][11] = (char)('0' + i % 10u);
		cv[i] = ext_of(names[i], 0u);
	}
	sv = ext_of(names[NAMES - 1], 0u);
	play_with_exts(&r, cv, (size_t)NAMES, &sv, 1u);
	check_plays_ext(&r, names[NAMES - 1]);
	end_run(&r);
}

/* ---- an extension's messages ---- */

#define EXT_NAME "KP_SEA_V1"

/* The player's list of one extension, needs_block as given. */
static kpnp_ext_offer g_list[2];

static void begin_listing(run *r, uint32_t needs_block)
{
	memset(r, 0, sizeof *r);
	g_ext_recs_n = 0u;
	kpnp_test_alloc_init(&g_alloc, 0u, 0u);
	config(r);
	memset(g_list, 0, sizeof g_list);
	g_list[0].size = (uint32_t)sizeof g_list[0];
	g_list[0].name = EXT_NAME;
	g_list[0].needs_block = needs_block;
	r->cfg.ext = g_list;
	r->cfg.ext_count = 1u;
	TEST_ASSERT(kpnp_demo_player_create(&r->cfg, &r->p) == KPNP_OK && r->p != NULL);
}

/* A file whose recorded client offered EXT_NAME and whose server's HELLO gave it base, with one level, a message of
   stream 0 (type tag0, when not 0), a direct one (type tag4, when not 0), and a record of kind 5. */
static void ext_file(kpnp_test_demo *d, uint64_t base, uint64_t tag0, uint64_t tag4)
{
	const kpnp_ext_view v = ext_of(EXT_NAME, base);
	const kpnp_ext_view offered = ext_of(EXT_NAME, 0u);
	kpnp_hello c = client_hello();
	kpnp_hello s = server_hello();

	hello_exts(&c, &offered, 1u);
	hello_exts(&s, &v, 1u);
	kpnp_test_demo_init(d, g_file, sizeof g_file);
	kpnp_test_demo_hellos(d, &c, &s);
	g_pool_n = 0u;
	level_one(d, 1u, 0u);
	if (tag0 != 0u) {
		const kpnp_test_msg m[] = {MSG(tag0, kpnp_span_of("zero", 4u))};

		kpnp_test_demo_msgs(d, 3u, 5u, m, 1u);
	}
	if (tag4 != 0u) {
		const kpnp_test_msg m[] = {MSG(tag4, kpnp_span_of("dir", 3u))};

		kpnp_test_demo_msgs(d, 4u, 5u, m, 1u);
	}
	kpnp_test_demo_end(d, 5u);
	TEST_ASSERT(!d->failed);
}

/* 13, 4.7, REQ-FRAME-015: a file whose server activated an extension with a block that the player's list names with
   a block plays: the messages of the block, inside stream 0 and direct, reach the caller as extension events with the
   extension's name, odd or even. */
static void extension_listed_plays(void)
{
	kpnp_test_demo d;
	run r;
	size_t i;
	size_t seen = 0u;

	ext_file(&d, 64u, 66u, 65u);
	begin_listing(&r, 1u);
	play_all(&r, &d);
	TEST_CHECK_(r.first_error == KPNP_OK, "feed %d", (int)r.first_error);
	check_demo_end(&r, 0u);
	TEST_CHECK(count_kind(&r, KPNP_CEV_CONNECTED) == 1u && count_kind(&r, KPNP_CEV_EXT_MESSAGE) == 2u);
	for (i = 0u; i < g_ext_recs_n; i++) {
		const extrec *e = &g_ext_recs[i];

		TEST_CHECK(strcmp(e->name, EXT_NAME) == 0);
		if (seen == 0u) {
			TEST_CHECK(e->offset == 2u && e->place == KPNP_EXT_STREAM0 && e->body_n == 4u &&
			           memcmp(e->body, "zero", 4u) == 0);
		} else {
			TEST_CHECK(e->offset == 1u && e->place == KPNP_EXT_DIRECT && e->body_n == 3u &&
			           memcmp(e->body, "dir", 3u) == 0);
		}
		seen++;
	}
	TEST_CHECK(seen == 2u && r.ext_n == 1u && r.ext_base == 64u);
	end_run(&r);
}

/* 13, 4.7: a type in no block of the file, in a file whose block extension plays: even is skipped, odd is a protocol
   error, as 6.3 says. */
static void extension_listed_other_types(void)
{
	kpnp_test_demo d;
	run r;

	ext_file(&d, 64u, 96u, 100u);
	begin_listing(&r, 1u);
	play_all(&r, &d);
	check_demo_end(&r, 0u);
	TEST_CHECK(count_kind(&r, KPNP_CEV_EXT_MESSAGE) == 0u);
	end_run(&r);
	ext_file(&d, 64u, 97u, 0u);
	begin_listing(&r, 1u);
	play_all(&r, &d);
	check_closed(&r, KPNP_CAUSE_PROTOCOL, KPNP_DIAG_UNKNOWN_TYPE);
	TEST_CHECK(count_kind(&r, KPNP_CEV_EXT_MESSAGE) == 0u);
	end_run(&r);
}

/* 13, 4.7: a list that does not name the extension, or names it with no block, ends play where the server's HELLO
   activates it, as it does for an extension the library lacks. */
static void extension_not_listed_ends(void)
{
	kpnp_test_demo d;
	run r;

	ext_file(&d, 64u, 66u, 65u);
	begin(&r);
	play_all(&r, &d);
	check_demo_end(&r, KPNP_DIAG_DEMO_EXT);
	TEST_CHECK(count_kind(&r, KPNP_CEV_CONNECTED) == 0u && count_kind(&r, KPNP_CEV_EXT_MESSAGE) == 0u);
	end_run(&r);
	begin_listing(&r, 0u);
	play_all(&r, &d);
	check_demo_end(&r, KPNP_DIAG_DEMO_EXT);
	TEST_CHECK(count_kind(&r, KPNP_CEV_CONNECTED) == 0u);
	end_run(&r);
}

/* 13, 4.7: a list that names the extension with a block does not change a file whose server gave it no block: base 0
   numbers nothing, and the file plays. */
static void extension_listed_base_zero(void)
{
	kpnp_test_demo d;
	run r;

	ext_file(&d, 0u, 0u, 0u);
	begin_listing(&r, 1u);
	play_all(&r, &d);
	check_demo_end(&r, 0u);
	TEST_CHECK(count_kind(&r, KPNP_CEV_CONNECTED) == 1u && r.ext_n == 1u && r.ext_base == 0u);
	end_run(&r);
}

/* 13, 4.7: the list is judged as a client's offers are: a name off the syntax, a needs_block other than 0 or 1 and
   a name twice are KPNP_E_INVALID; the first size of the configuration lists none. */
static void extension_list_refused(void)
{
	run r;
	kpnp_demo_player *p = NULL;
	size_t first;

	memset(&r, 0, sizeof r);
	kpnp_test_alloc_init(&g_alloc, 0u, 0u);
	config(&r);
	r.cfg.ext = g_list;
	r.cfg.ext_count = 1u;
	memset(g_list, 0, sizeof g_list);
	g_list[0].size = g_list[1].size = (uint32_t)sizeof g_list[0];
	g_list[0].name = "not an extension";
	g_list[0].needs_block = 1u;
	TEST_CHECK(kpnp_demo_player_create(&r.cfg, &p) == KPNP_E_INVALID && p == NULL);
	g_list[0].name = EXT_NAME;
	g_list[0].needs_block = 2u;
	TEST_CHECK(kpnp_demo_player_create(&r.cfg, &p) == KPNP_E_INVALID && p == NULL);
	g_list[0].needs_block = 1u;
	g_list[1].name = EXT_NAME;
	r.cfg.ext_count = 2u;
	TEST_CHECK(kpnp_demo_player_create(&r.cfg, &p) == KPNP_E_INVALID && p == NULL);
	g_list[1].name = "KP_SEB_V1";
	TEST_CHECK(kpnp_demo_player_create(&r.cfg, &p) == KPNP_OK && p != NULL);
	kpnp_demo_player_destroy(p);
	first = offsetof(kpnp_demo_player_config, ext);
	r.cfg.size = (uint32_t)first;
	TEST_CHECK(kpnp_demo_player_create(&r.cfg, &p) == KPNP_OK && p != NULL); /* the first size lists none */
	kpnp_demo_player_destroy(p);
	TEST_CHECK(kpnp_test_alloc_clean(&g_alloc));
}

/* ---- feed ---- */

/* 13: a file of many events, longer than the player holds, fed whole: feed takes less than it is given, play goes on
   as the events are taken, and every one is played. */
static void feed_takes_what_fits(void)
{
	enum { PARAMS = 20000 };
	kpnp_test_demo d;
	kpnp_result res;
	run r;
	size_t i;
	size_t at = 0u;
	size_t short_takes = 0u;

	start(&d);
	for (i = 0u; i < PARAMS; i++) {
		kpnp_test_msg m;

		g_pool_n = 0u;
		m.type = kpnp_msg_type_of(KPNP_MSG_PARAM);
		m.body = param_body(25000u + (uint64_t)(i % 1000u));
		kpnp_test_demo_msgs(&d, 3u, 1u, &m, 1u);
	}
	kpnp_test_demo_end(&d, 0u);
	TEST_ASSERT(!d.failed && d.len > 150000u);
	begin(&r);
	while (at < d.len) {
		size_t taken = 0u;
		kpnp_result fed = kpnp_demo_player_feed(r.p, kpnp_span_of(g_file + at, d.len - at), &taken);

		TEST_ASSERT(fed == KPNP_OK);
		short_takes += taken < d.len - at ? 1u : 0u;
		at += taken;
		if (drain(&r) == 0u && taken == 0u) {
			TEST_CHECK(false); /* nothing taken and no event waiting: stuck */
			break;
		}
	}
	res = kpnp_demo_player_finish(r.p); /* the record of kind 5 may have ended play already */
	TEST_CHECK(res == KPNP_OK || res == KPNP_E_CLOSED);
	(void)drain(&r);
	TEST_CHECK(count_kind(&r, KPNP_CEV_PARAM) == (size_t)PARAMS);
	TEST_CHECK(short_takes != 0u);
	check_demo_end(&r, 0u);
	end_run(&r);
}

/* 13: a record of kind 3 longer than the player holds plays message by message as its bytes arrive, whatever the
   pieces they come in; the message after it is played too. */
static void kind3_longer_than_buffer(void)
{
	static uint8_t big[SMALL];
	static kpnp_test_msg msgs[5];
	kpnp_test_demo d;
	size_t i;
	size_t chunk;
	run r;

	start(&d);
	memset(big, 0, sizeof big);
	for (i = 0u; i < 4u; i++) {
		msgs[i].type = kpnp_msg_type_of(50u); /* a type nothing defines and a receiver skips (6.3) */
		msgs[i].body = kpnp_span_of(big, SMALL - 16u);
	}
	msgs[4].type = kpnp_msg_type_of(KPNP_MSG_PARAM);
	msgs[4].body = param_body(31000u);
	kpnp_test_demo_msgs(&d, 3u, 0u, msgs, 5u);
	kpnp_test_demo_end(&d, 0u);
	TEST_ASSERT(!d.failed);
	for (chunk = 1u; chunk <= 1u << 17; chunk <<= 8) {
		begin(&r);
		play(&r, d.len, chunk == 1u ? 7919u : chunk, true);
		TEST_CHECK(count_kind(&r, KPNP_CEV_PARAM) == 1u);
		check_demo_end(&r, 0u);
		end_run(&r);
	}
}

/* 13, 5.5: a record of kind 4 longer than a datagram can be is refused when it is whole; one that is cut is a cut
   file. */
static void kind4_over_65535(void)
{
	static uint8_t body[70000];
	kpnp_test_demo d;
	run r;

	start(&d);
	kpnp_test_demo_record(&d, 4u, 0u, kpnp_span_of(body, sizeof body));
	kpnp_test_demo_end(&d, 0u);
	begin(&r);
	play(&r, d.len, 4096u, true);
	TEST_CHECK(r.first_error == KPNP_E_PROTOCOL);
	check_closed(&r, KPNP_CAUSE_PROTOCOL, KPNP_DIAG_DEMO_DGRAM);
	end_run(&r);

	begin(&r);
	play(&r, d.len - 100u, 4096u, true);
	check_demo_end(&r, KPNP_DIAG_DEMO_CUT);
	end_run(&r);
}

/* 13: a record of kind 1 that states a length of a gibibyte is never buffered: every piece of the file is taken, and
   the file's end is a cut file; a HELLO record that is whole but past its maximum is refused. */
static void kind1_length_1gib(void)
{
	static uint8_t piece[SMALL];
	kpnp_test_demo d;
	size_t head;
	size_t i;
	run r;

	kpnp_test_demo_init(&d, g_file, sizeof g_file);
	head = d.len;
	head += put_var(g_file + head, 1u);
	head += put_var(g_file + head, 0u);
	head += put_var(g_file + head, UINT64_C(1) << 30);
	begin(&r);
	for (i = 0u; i < 48u; i++) {
		size_t taken = 0u;
		kpnp_span in = i == 0u ? kpnp_span_of(g_file, head) : kpnp_span_of(piece, sizeof piece);

		TEST_ASSERT(kpnp_demo_player_feed(r.p, in, &taken) == KPNP_OK);
		TEST_CHECK_(taken == in.n, "piece %u: %u of %u", (unsigned)i, (unsigned)taken, (unsigned)in.n);
	}
	TEST_CHECK(drain(&r) == 0u);
	TEST_CHECK(kpnp_demo_player_finish(r.p) == KPNP_OK);
	(void)drain(&r);
	check_demo_end(&r, KPNP_DIAG_DEMO_CUT);
	end_run(&r);

	kpnp_test_demo_init(&d, g_file, sizeof g_file);
	kpnp_test_demo_record(&d, 1u, 0u, kpnp_span_of(piece, KPNP_HELLO_BODY_MAX + 1u));
	begin(&r);
	play_all(&r, &d);
	TEST_CHECK(r.first_error == KPNP_E_PROTOCOL);
	check_closed(&r, KPNP_CAUSE_PROTOCOL, KPNP_DIAG_DEMO_REFUSED);
	end_run(&r);
}

/* 13: feed sets *taken on every return, whatever it returns. */
static void taken_every_return(void)
{
	kpnp_test_demo d;
	run r;
	size_t taken;
	kpnp_demo_player *none = NULL;

	start(&d);
	taken = 777u;
	TEST_CHECK(kpnp_demo_player_feed(none, kpnp_span_of(g_file, 1u), &taken) == KPNP_E_INVALID && taken == 0u);
	taken = 777u;
	TEST_CHECK(kpnp_demo_player_feed(none, kpnp_span_of(NULL, 1u), &taken) == KPNP_E_INVALID && taken == 0u);
	begin(&r);
	taken = 777u;
	TEST_CHECK(kpnp_demo_player_feed(r.p, kpnp_span_of(g_file, 0u), &taken) == KPNP_OK && taken == 0u);
	taken = 777u;
	TEST_CHECK(kpnp_demo_player_feed(r.p, kpnp_span_of(g_file, d.len), &taken) == KPNP_OK && taken == d.len);
	TEST_CHECK(kpnp_demo_player_finish(r.p) == KPNP_OK);
	taken = 777u;
	TEST_CHECK(kpnp_demo_player_feed(r.p, kpnp_span_of(g_file, 1u), &taken) == KPNP_E_STATE && taken == 0u);
	(void)drain(&r);
	taken = 777u;
	TEST_CHECK(kpnp_demo_player_feed(r.p, kpnp_span_of(g_file, 1u), &taken) == KPNP_E_STATE && taken == 0u);
	end_run(&r);

	begin(&r);
	taken = 777u;
	TEST_CHECK(kpnp_demo_player_feed(r.p, kpnp_span_of(g_file, d.len), &taken) == KPNP_OK && taken == d.len);
	TEST_CHECK(kpnp_demo_player_feed(r.p, kpnp_span_of(g_file, 0u), &taken) == KPNP_OK && taken == 0u);
	end_run(&r);
}

/* 13: bindings are legal until the first feed. */
static void bind_until_feed(void)
{
	kpnp_demo_player *p = NULL;
	kpnp_field_bind f;
	kpnp_class_bind b;
	size_t taken = 0u;
	run r;

	begin(&r);
	memset(&f, 0, sizeof f);
	f.size = (uint32_t)sizeof f;
	f.ctype = KPNP_CT_U32;
	f.name = "health";
	f.count = 1u;
	memset(&b, 0, sizeof b);
	b.size = (uint32_t)sizeof b;
	b.kind = KPNP_KIND_PLAYER;
	b.row_size = 4u;
	b.fields = &f;
	b.field_count = 1u;
	p = r.p;
	TEST_CHECK(kpnp_demo_player_bind(p, &b, 1u) == KPNP_OK);
	TEST_CHECK(kpnp_demo_player_feed(p, kpnp_span_of(g_file, 0u), &taken) == KPNP_OK);
	TEST_CHECK(kpnp_demo_player_bind(p, &b, 1u) == KPNP_E_STATE);
	end_run(&r);
}

/* 13: the events carry the sum of the times of the records they came from, which never falls and never wraps. */
static void demo_time_sums(void)
{
	kpnp_test_demo d;
	run r;
	size_t i;

	start(&d);
	level_one(&d, 1u, 100u);
	{
		const kpnp_test_msg m[] = {MSG(KPNP_MSG_PARAM, param_body(26000u))};

		kpnp_test_demo_msgs(&d, 3u, 250u, m, 1u);
		kpnp_test_demo_msgs(&d, 3u, 7u, m, 1u);
		kpnp_test_demo_msgs(&d, 3u, UINT64_MAX, m, 1u); /* saturates */
		kpnp_test_demo_msgs(&d, 3u, 5u, m, 1u);
	}
	kpnp_test_demo_end(&d, 1u);
	begin(&r);
	play_all(&r, &d);
	TEST_CHECK(r.ev[1].time == 100u); /* LEVEL */
	TEST_CHECK(count_kind(&r, KPNP_CEV_PARAM) == 4u);
	for (i = 1u; i < r.n; i++) {
		TEST_CHECK_(r.ev[i].time >= r.ev[i - 1u].time, "event %u", (unsigned)i);
	}
	TEST_CHECK(r.ev[r.n - 3u].time == UINT64_MAX / 2u);
	check_demo_end(&r, 0u);
	end_run(&r);
}

/* 13: the client inside the player answers the const calls. */
static void client_const_reads(void)
{
	kpnp_test_demo d;
	kpnp_conn_stats st;
	run r;

	start(&d);
	level_one(&d, 4u, 0u);
	kpnp_test_demo_end(&d, 0u);
	begin(&r);
	TEST_CHECK(kpnp_demo_player_client(r.p) != NULL);
	TEST_CHECK(kpnp_demo_player_client(NULL) == NULL);
	play(&r, d.len - 1u, d.len, false); /* all but the record of kind 5 */
	memset(&st, 0, sizeof st);
	st.size = (uint32_t)sizeof st;
	TEST_CHECK(kpnp_client_conn_stats(kpnp_demo_player_client(r.p), &st) == KPNP_OK);
	TEST_CHECK(st.levels == 1u && st.level.v == 4u);
	end_run(&r);
}

/* 13: every allocation of the player and its client is given back, and one that fails makes create fail with nothing
   held. */
static void create_and_destroy(void)
{
	run r;
	size_t at;

	for (at = 1u; at < 40u; at++) {
		kpnp_result res;

		memset(&r, 0, sizeof r);
		kpnp_test_alloc_init(&g_alloc, at, 0u);
		config(&r);
		res = kpnp_demo_player_create(&r.cfg, &r.p);
		if (res == KPNP_OK) {
			TEST_CHECK(r.p != NULL);
			kpnp_demo_player_destroy(r.p);
		} else {
			TEST_CHECK_(res == KPNP_E_NOMEM && r.p == NULL, "failing call %u: %d", (unsigned)at, (int)res);
		}
		TEST_CHECK_(kpnp_test_alloc_clean(&g_alloc), "failing call %u", (unsigned)at);
	}
}

/* ---- the game's units, and the player's message figure ---- */

/* Every GAME_BYTES event taken, in order, against units of n[i] bytes made from seed[i]. */
static void check_units(const run *r, const size_t *n, const uint8_t *seed, size_t count)
{
	static uint8_t want[SMALL];
	size_t got = 0u;
	size_t i;

	for (i = 0u; i < r->n; i++) {
		const evrec *e = &r->ev[i];
		kpnp_span w;

		if (e->kind != KPNP_CEV_GAME_BYTES) {
			continue;
		}
		TEST_ASSERT(got < count);
		w = gamedata_body(want, 1u, n[got], seed[got]);
		w = kpnp_span_of(w.p + 1u, w.n - 1u); /* the unit, after the serial 1 */
		TEST_CHECK_(e->unit_n == n[got] && e->unit_hash == unit_hash(w), "unit %u: %u bytes", (unsigned)got,
		            (unsigned)e->unit_n);
		got++;
	}
	TEST_CHECK_(got == count, "%u units of %u", (unsigned)got, (unsigned)count);
	TEST_CHECK(r->dropped == 0u);
}

/* 7.2 CLASSDEF of kind 3 with one unsigned field "MYMOD_n" (form 0, enc 0, param 0, no flags). */
static kpnp_span event_class_body(uint64_t id)
{
	uint8_t *o = pool_take(64u);
	size_t n = put_var(o, id);

	n += put_var(o + n, 3u);
	n += put_text(o + n, "MYMOD_boom");
	n += put_var(o + n, 0u);
	n += put_var(o + n, 1u);
	n += put_text(o + n, "MYMOD_n");
	n += put_var(o + n, 0u);
	n += put_var(o + n, 0u);
	n += put_var(o + n, 0u);
	n += put_var(o + n, 0u);
	return kpnp_span_of(o, n);
}

/* 9.1 EVENT of level serial at tick 5: count records of class id, record i carrying i in its field, written at o. */
static kpnp_span event_body(uint8_t *o, uint64_t serial, uint64_t id, size_t count)
{
	size_t n = put_var(o, serial);
	size_t i;

	n += put_var(o + n, 5u);
	for (i = 0u; i < count; i++) {
		n += put_var(o + n, id);
		o[n++] = 0x04u; /* head bit 2: field 0 follows */
		n += put_var(o + n, (uint64_t)i);
	}
	return kpnp_span_of(o, n);
}

/* The binding of the event class: its one field as a uint32_t. */
static void bind_events(run *r)
{
	static kpnp_field_bind f;
	static kpnp_class_bind b;

	memset(&f, 0, sizeof f);
	f.size = (uint32_t)sizeof f;
	f.ctype = KPNP_CT_U32;
	f.name = "MYMOD_n";
	f.count = 1u;
	memset(&b, 0, sizeof b);
	b.size = (uint32_t)sizeof b;
	b.kind = KPNP_KIND_EVENT;
	b.row_size = 4u;
	b.fields = &f;
	b.field_count = 1u;
	TEST_ASSERT(kpnp_demo_player_bind(r->p, &b, 1u) == KPNP_OK);
}

/* The file fed whole, with one event taken whenever feed takes nothing, so that feed is called at every point where
   events wait; then the rest of the events. A feed that takes nothing when the one before it took nothing and no
   event came between them breaks the progress rule. */
static void play_one_by_one(run *r, size_t n)
{
	size_t at = 0u;
	size_t calls = 0u;
	bool idle = false;

	while (at < n && calls++ < 100000u) {
		size_t taken = 0u;

		TEST_ASSERT(kpnp_demo_player_feed(r->p, kpnp_span_of(g_file + at, n - at), &taken) == KPNP_OK);
		at += taken;
		if (taken != 0u) {
			idle = false;
		} else if (idle) {
			r->stuck = true;
			break;
		} else {
			idle = drain_some(r, 1u) == 0u;
		}
	}
	r->fed = at;
	(void)kpnp_demo_player_finish(r->p); /* KPNP_E_CLOSED when play has ended: its last events may still wait */
	(void)drain(r);
}

/* 13, 9.1, 9.3: an event waiting in the client points into the message the player read it from (a cursor over an
   EVENT's records): feed takes more of the file while events wait and moves nothing it holds, so every event and
   game unit is given with what was recorded. An EVENT has more records than the client's ring holds, game units
   fill its byte store, and a record the player skips, longer than its buffer, follows them. */
static void events_point_into_buffer(void)
{
	enum { RECORDS = 300 };
	static uint8_t body[3][SMALL];
	static uint8_t events[RECORDS * 4u + 16u];
	static uint8_t filler[3u * SMALL];
	static const size_t n[3] = {50000u, 50001u, 50002u};
	static const uint8_t seed[3] = {11u, 101u, 201u};
	kpnp_test_demo d;
	kpnp_test_msg m;
	size_t got = 0u;
	size_t i;
	run r;

	start(&d);
	{
		const kpnp_test_msg lv[] = {MSG(KPNP_MSG_LEVEL, level_body(1u, "main")),
		                            MSG(KPNP_MSG_CLASSDEF, class_body(1u, 2u, "kp.player")),
		                            MSG(KPNP_MSG_CLASSDEF, class_body(2u, 4u, "kp.input")),
		                            MSG(KPNP_MSG_CLASSDEF, event_class_body(3u)), MSG(KPNP_MSG_READY, serial_body(1u))};

		kpnp_test_demo_msgs(&d, 3u, 0u, lv, sizeof lv / sizeof lv[0]);
	}
	m.type = kpnp_msg_type_of(KPNP_MSG_GAMEDATA);
	for (i = 0u; i < 3u; i++) {
		m.body = gamedata_body(body[i], 1u, n[i], seed[i]);
		kpnp_test_demo_msgs(&d, 3u, 1u, &m, 1u);
	}
	m.type = kpnp_msg_type_of(KPNP_MSG_EVENT);
	m.body = event_body(events, 1u, 3u, RECORDS);
	kpnp_test_demo_msgs(&d, 3u, 1u, &m, 1u);
	memset(filler, 0xA5, sizeof filler);
	kpnp_test_demo_record(&d, 9u, 1u, kpnp_span_of(filler, sizeof filler));
	g_pool_n = 0u;
	m.type = kpnp_msg_type_of(KPNP_MSG_PARAM);
	m.body = param_body(25000u);
	kpnp_test_demo_msgs(&d, 3u, 1u, &m, 1u);
	kpnp_test_demo_end(&d, 0u);
	TEST_ASSERT(!d.failed);
	begin(&r);
	bind_events(&r);
	play_one_by_one(&r, d.len);
	check_units(&r, n, seed, 3u);
	for (i = 0u; i < r.n; i++) {
		if (r.ev[i].kind == KPNP_CEV_EVENT) {
			TEST_CHECK_(r.ev[i].row_value == (uint32_t)got, "event %u carries %u", (unsigned)got,
			            (unsigned)r.ev[i].row_value);
			got++;
		}
	}
	TEST_CHECK_(got == (size_t)RECORDS, "%u events", (unsigned)got);
	TEST_CHECK(count_kind(&r, KPNP_CEV_PARAM) == 1u);
	check_demo_end(&r, 0u);
	end_run(&r);
}

/* 13, 9.3: a unit longer than the delivery's least message is given whole: one of 60000 bytes in a record of kind
   3, and one of 1300 bytes in a record of kind 4. */
static void large_units_whole(void)
{
	static uint8_t big[SMALL];
	static uint8_t little[2048];
	static const size_t n[2] = {60000u, 1300u};
	static const uint8_t seed[2] = {3u, 77u};
	kpnp_test_demo d;
	kpnp_test_msg m;
	run r;

	start(&d);
	level_one(&d, 1u, 0u);
	m.type = kpnp_msg_type_of(KPNP_MSG_GAMEDATA);
	m.body = gamedata_body(big, 1u, n[0], seed[0]);
	kpnp_test_demo_msgs(&d, 3u, 1u, &m, 1u);
	m.body = gamedata_body(little, 1u, n[1], seed[1]);
	kpnp_test_demo_msgs(&d, 4u, 1u, &m, 1u);
	kpnp_test_demo_end(&d, 0u);
	TEST_ASSERT(!d.failed);
	begin(&r);
	play_all(&r, &d);
	check_units(&r, n, seed, 2u);
	check_demo_end(&r, 0u);
	end_run(&r);
}

/* 7.5 TABLEDEF of table 1: four entries of up to length bytes. */
static kpnp_span tabledef_body(uint32_t id, uint32_t entries, uint64_t length)
{
	uint8_t *o = pool_take(64u);
	kpnp_tabledef t;
	size_t n = 0u;

	memset(&t, 0, sizeof t);
	t.size = (uint32_t)sizeof t;
	t.id = kpnp_table_id_of(id);
	t.entries = entries;
	t.length = length;
	t.name.len = 7u;
	memcpy(t.name.text, "TST_tab", 7u);
	TEST_ASSERT(kpnp_tabledef_write(&t, kpnp_mspan_of(o, 64u), &n) == KPNP_OK);
	return kpnp_span_of(o, n);
}

/* 7.5 TABLESET of table 1, entry 0: n bytes, written at o (cap bytes). */
static kpnp_span tableset_body(uint8_t *o, size_t cap, size_t n)
{
	static uint8_t value[2048];
	kpnp_tableset m;
	size_t len = 0u;

	TEST_ASSERT(n <= sizeof value);
	memset(value, 'v', n);
	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	m.table = kpnp_table_id_of(1u);
	m.value = kpnp_span_of(value, n);
	TEST_ASSERT(kpnp_tableset_write(&m, kpnp_mspan_of(o, cap), &len) == KPNP_OK);
	return kpnp_span_of(o, len);
}

/* A limit of parameter bit 5, 7, 8, 9 or 14: the player's, and the one the record of kind 1 states. */
typedef struct over_case {
	unsigned bit;
	uint64_t player;
	uint64_t recorded;
} over_case;

/* The messages after a LEVEL that pass the player's limit of k by one: a unit of its "max_message" bytes with its
   serial, a class more than its "max_classes", a value a byte longer than its "max_table_bytes", a table of an
   entry more than its "max_table_entries", or a table more than its "max_tables"; how many. */
static size_t over_msgs(const over_case *k, kpnp_test_msg *m)
{
	static uint8_t unit[8192];
	static uint8_t set[2100];

	if (k->bit == 5u) {
		m[0].type = kpnp_msg_type_of(KPNP_MSG_GAMEDATA);
		m[0].body = gamedata_body(unit, 1u, (size_t)k->player, 5u);
		return 1u;
	}
	if (k->bit == 7u) {
		m[0].type = kpnp_msg_type_of(KPNP_MSG_CLASSDEF);
		m[0].body = class_body(1u, 2u, "kp.player");
		m[1].type = kpnp_msg_type_of(KPNP_MSG_CLASSDEF);
		m[1].body = class_body(2u, 4u, "kp.input");
		m[2].type = kpnp_msg_type_of(KPNP_MSG_CLASSDEF);
		m[2].body = event_class_body(3u);
		return 3u;
	}
	if (k->bit == 9u) {
		m[0].type = kpnp_msg_type_of(KPNP_MSG_TABLEDEF);
		m[0].body = tabledef_body(1u, (uint32_t)k->player + 1u, 64u);
		return 1u;
	}
	if (k->bit == 14u) {
		m[0].type = kpnp_msg_type_of(KPNP_MSG_TABLEDEF);
		m[0].body = tabledef_body(1u, 4u, 64u);
		m[1].type = kpnp_msg_type_of(KPNP_MSG_TABLEDEF);
		m[1].body = tabledef_body(2u, 4u, 64u);
		return 2u;
	}
	m[0].type = kpnp_msg_type_of(KPNP_MSG_TABLEDEF);
	m[0].body = tabledef_body(1u, 4u, 2000u);
	m[1].type = kpnp_msg_type_of(KPNP_MSG_TABLESET);
	m[1].body = tableset_body(set, sizeof set, (size_t)k->player + 1u);
	return 2u;
}

/* A file whose record of kind 1 states k's recorded limit, with a LEVEL and then, in a record of its own, the
   messages of over_msgs. */
static void over_file(kpnp_test_demo *d, const over_case *k)
{
	kpnp_hello c = client_hello();
	const kpnp_hello s = server_hello();
	kpnp_test_msg m[3];
	size_t n;

	c.present |= UINT64_C(1) << k->bit;
	c.max_message = k->bit == 5u ? k->recorded : c.max_message;
	c.max_classes = k->bit == 7u ? k->recorded : c.max_classes;
	c.max_table_bytes = k->bit == 8u ? k->recorded : c.max_table_bytes;
	c.max_table_entries = k->bit == 9u ? k->recorded : c.max_table_entries;
	c.max_tables = k->bit == 14u ? k->recorded : c.max_tables;
	g_pool_n = 0u;
	kpnp_test_demo_init(d, g_file, sizeof g_file);
	kpnp_test_demo_hellos(d, &c, &s);
	m[0].type = kpnp_msg_type_of(KPNP_MSG_LEVEL);
	m[0].body = level_body(1u, "main");
	kpnp_test_demo_msgs(d, 3u, 0u, m, 1u);
	n = over_msgs(k, m);
	kpnp_test_demo_msgs(d, 3u, 1u, m, n);
	kpnp_test_demo_end(d, 0u);
	TEST_ASSERT(!d->failed);
}

/* The file of k played into a player that holds k's player limit. */
static void over_play(run *r, const over_case *k, const kpnp_test_demo *d)
{
	memset(r, 0, sizeof *r);
	kpnp_test_alloc_init(&g_alloc, 0u, 0u);
	config(r);
	r->cfg.max_message = k->bit == 5u ? (size_t)k->player : 0u;
	r->lim.max_classes = k->bit == 7u ? (uint32_t)k->player : r->lim.max_classes; /* 2 */
	r->lim.max_table_bytes = k->bit == 8u ? k->player : r->lim.max_table_bytes;
	r->lim.max_table_entries = k->bit == 9u ? (uint32_t)k->player : r->lim.max_table_entries;
	r->lim.max_tables = k->bit == 14u ? (uint32_t)k->player : r->lim.max_tables;
	TEST_ASSERT(kpnp_demo_player_create(&r->cfg, &r->p) == KPNP_OK);
	play_all(r, d);
}

/* 13, 4.5, 7.6, REQ-DEMO-002, REQ-DEMO-029: a limit of the record of kind 1 above the player's is played under the
   player's, and the first record beyond the player's ends play there with KPNP_DIAG_DEMO_LIMIT (cause DEMO,
   KPNP_E_LIMIT from feed), after the events before it. The same record in a file whose record of kind 1 states the
   player's limit goes beyond the recorded client's own limit: it is refused as a client refuses it (cause PROTOCOL,
   the rule's diagnostic). One case for each limit the player holds lower: "max_message", "max_classes",
   "max_table_bytes", "max_table_entries" and "max_tables". */
static void record_beyond_lowered_limit(void)
{
	static const over_case cases[] = {{5u, KPNP_MAX_MESSAGE_MIN, 65536u}, {7u, 2u, 3u}, {8u, 1000u, 2000u},
		{9u, 100u, 2000u}, {14u, 1u, 2u}};
	size_t i;

	for (i = 0u; i < 2u * (sizeof cases / sizeof cases[0]); i++) {
		bool lowered = i % 2u == 0u;
		over_case k = cases[i / 2u];
		kpnp_test_demo d;
		run r;

		k.recorded = lowered ? k.recorded : k.player;
		over_file(&d, &k);
		over_play(&r, &k, &d);
		TEST_CHECK(count_kind(&r, KPNP_CEV_LEVEL) == 1u && count_kind(&r, KPNP_CEV_CONNECTED) == 1u);
		if (lowered) {
			TEST_CHECK_(r.first_error == KPNP_E_LIMIT, "limit %u: %d", k.bit, (int)r.first_error);
			check_demo_end(&r, KPNP_DIAG_DEMO_LIMIT);
			TEST_CHECK(r.ev[r.n - 2u].code == KPNP_E_LIMIT);
		} else {
			TEST_CHECK_(r.first_error == KPNP_E_PROTOCOL, "limit %u: %d", k.bit, (int)r.first_error);
			check_closed(&r, KPNP_CAUSE_PROTOCOL, k.bit == 5u ? KPNP_DIAG_STREAM_MAX_MESSAGE : KPNP_DIAG_DECL_LIMIT);
		}
		end_run(&r);
	}
}

/* The player of r with the members of the limits both sides send set: case 0 each in its range; 1 to 4 one out
   of it, or 0 among the others. */
static void members_set(run *r, unsigned c)
{
	memset(r, 0, sizeof *r);
	kpnp_test_alloc_init(&g_alloc, 0u, 0u);
	config(r);
	r->lim.mtu = c == 1u ? 0u : (c == 2u ? KPNP_MTU_MIN - 1u : 1200u);
	r->lim.rate = kpnp_rate_of(30000u);
	r->lim.window = c == 3u ? KPNP_WINDOW_MIN - 1u : 65536u;
	r->lim.max_message = 8192u;
	r->lim.ack_delay = kpnp_dur_of(c == 4u ? 1500u : 25000u); /* 1.5 ms: not a whole millisecond */
}

/* 13, kpnp_demo_player_config: the members of the limits both sides send (mtu, rate, window, max_message,
   ack_delay) are accepted all 0 or each in its range, and change nothing in play; one out of its range, or one 0
   among the others, is KPNP_E_INVALID. */
static void connection_members_unused(void)
{
	kpnp_test_demo d;
	run plain;
	run r;
	unsigned c;
	size_t i;

	start(&d);
	level_one(&d, 1u, 10u);
	kpnp_test_demo_end(&d, 5u);
	begin(&plain);
	play_all(&plain, &d);
	check_demo_end(&plain, 0u);
	end_run(&plain);
	members_set(&r, 0u);
	TEST_ASSERT(kpnp_demo_player_create(&r.cfg, &r.p) == KPNP_OK);
	play_all(&r, &d);
	check_demo_end(&r, 0u);
	TEST_CHECK(r.n == plain.n && r.first_error == plain.first_error);
	for (i = 0u; i < r.n && i < plain.n; i++) {
		TEST_CHECK_(r.ev[i].kind == plain.ev[i].kind && r.ev[i].time == plain.ev[i].time, "event %u", (unsigned)i);
	}
	end_run(&r);
	for (c = 1u; c <= 4u; c++) {
		kpnp_demo_player *p = NULL;

		members_set(&r, c);
		TEST_CHECK_(kpnp_demo_player_create(&r.cfg, &p) == KPNP_E_INVALID && p == NULL, "case %u", c);
		TEST_CHECK(kpnp_test_alloc_clean(&g_alloc));
	}
}
/* The file fed in pieces of chunk bytes as the peek asks for them, each event's time peeked twice before it is taken
   one at a time: the peek gives the time of the event taken next, the ending event included; KPNP_EMPTY, with the
   time not written, only while bytes are left to feed (then the file's end is given); KPNP_E_CLOSED, with the time
   not written, once the ending event was taken. */
static void play_peeking(run *r, size_t n, size_t chunk)
{
	const kpnp_time_us unset = kpnp_time_of(UINT64_C(0xDEAD));
	size_t at = 0u;
	size_t calls = 0u;
	bool finished = false;

	while (calls++ < 100000u) {
		kpnp_time_us t = unset;
		kpnp_time_us again = unset;
		kpnp_result res = kpnp_demo_player_peek_time(r->p, &t);

		if (res == KPNP_E_CLOSED) {
			TEST_CHECK(t.v == unset.v && r->closed == 1u);
			return;
		}
		if (res == KPNP_EMPTY) {
			size_t taken = 0u;
			size_t give = n - at < chunk ? n - at : chunk;

			TEST_CHECK(t.v == unset.v && !finished);
			if (at == n) {
				finished = kpnp_demo_player_finish(r->p) == KPNP_OK;
				TEST_ASSERT(finished);
				continue;
			}
			(void)kpnp_demo_player_feed(r->p, kpnp_span_of(g_file + at, give), &taken);
			TEST_ASSERT(taken != 0u); /* nothing waited: feed takes some */
			at += taken;
			continue;
		}
		TEST_ASSERT(res == KPNP_OK);
		TEST_CHECK(kpnp_demo_player_peek_time(r->p, &again) == KPNP_OK && again.v == t.v);
		TEST_ASSERT(drain_some(r, 1u) == 1u && r->n != 0u);
		TEST_CHECK_(last(r)->time == t.v, "event %u: time %llu, peeked %llu", (unsigned)r->n,
		            (unsigned long long)last(r)->time, (unsigned long long)t.v);
	}
	TEST_CHECK(false);
}

/* The file of d, whose play gives n events, fed whole and finished, its events but the last taken: the player's
   client gives its statistics while the ending event waits, and KPNP_E_CLOSED once the peek holds that event, which
   is then given. */
static void peek_at_the_end(const kpnp_test_demo *d, size_t n)
{
	kpnp_time_us t = kpnp_time_of(0u);
	kpnp_conn_stats st;
	size_t taken = 0u;
	run r;

	begin(&r);
	TEST_ASSERT(kpnp_demo_player_feed(r.p, kpnp_span_of(g_file, d->len), &taken) == KPNP_OK && taken == d->len);
	(void)kpnp_demo_player_finish(r.p); /* KPNP_E_CLOSED when the file's last record ended play */
	TEST_ASSERT(n != 0u && drain_some(&r, n - 1u) == n - 1u);
	memset(&st, 0, sizeof st);
	st.size = (uint32_t)sizeof st;
	TEST_CHECK(kpnp_client_conn_stats(kpnp_demo_player_client(r.p), &st) == KPNP_OK);
	TEST_ASSERT(kpnp_demo_player_peek_time(r.p, &t) == KPNP_OK);
	TEST_CHECK(kpnp_client_conn_stats(kpnp_demo_player_client(r.p), &st) == KPNP_E_CLOSED);
	TEST_CHECK(drain_some(&r, 1u) == 1u && last(&r)->kind == KPNP_CEV_CLOSED && last(&r)->time == t.v);
	check_demo_end(&r, 0u);
	end_run(&r);
}

/* 13: the peek. A file whose events have several times, with an EVENT of a class no binding holds, which gives no
   event, before a PARAM of a later record: played with the peek, in pieces that run out inside records, the events
   and their times are those of the file played without it, and every peek gives the time of the event taken next,
   the PARAM's after the EVENT. After the ending event every peek is KPNP_E_CLOSED. NULL arguments are
   KPNP_E_INVALID. A peek that holds the ending event ends the player's client (peek_at_the_end). */
static void peek_time(void)
{
	static uint8_t events[64];
	static const size_t chunks[] = {7u, 4096u};
	kpnp_time_us t = kpnp_time_of(0u);
	kpnp_test_demo d;
	kpnp_test_msg m;
	run plain;
	size_t c;
	size_t i;

	start_timed(&d, 0u, 20u);
	{
		const kpnp_test_msg lv[] = {MSG(KPNP_MSG_LEVEL, level_body(1u, "main")),
		                            MSG(KPNP_MSG_CLASSDEF, class_body(1u, 2u, "kp.player")),
		                            MSG(KPNP_MSG_CLASSDEF, class_body(2u, 4u, "kp.input")),
		                            MSG(KPNP_MSG_CLASSDEF, event_class_body(3u)), MSG(KPNP_MSG_READY, serial_body(1u))};

		kpnp_test_demo_msgs(&d, 3u, 10u, lv, sizeof lv / sizeof lv[0]);
	}
	m.type = kpnp_msg_type_of(KPNP_MSG_EVENT);
	m.body = event_body(events, 1u, 3u, 3u);
	kpnp_test_demo_msgs(&d, 3u, 7u, &m, 1u);
	m.type = kpnp_msg_type_of(KPNP_MSG_PARAM);
	m.body = param_body(25000u);
	kpnp_test_demo_msgs(&d, 3u, 30u, &m, 1u);
	kpnp_test_demo_end(&d, 3u);
	TEST_ASSERT(!d.failed);
	begin(&plain);
	play_all(&plain, &d);
	check_demo_end(&plain, 0u);
	TEST_CHECK(count_kind(&plain, KPNP_CEV_EVENT) == 0u && count_kind(&plain, KPNP_CEV_PARAM) == 1u);
	end_run(&plain);
	for (c = 0u; c < sizeof chunks / sizeof chunks[0]; c++) {
		run r;

		begin(&r);
		play_peeking(&r, d.len, chunks[c]);
		check_demo_end(&r, 0u);
		TEST_CHECK(r.n == plain.n && r.dropped == plain.dropped);
		for (i = 0u; i < r.n && i < plain.n; i++) {
			TEST_CHECK_(r.ev[i].kind == plain.ev[i].kind && r.ev[i].time == plain.ev[i].time, "event %u",
			            (unsigned)i);
		}
		TEST_CHECK(kpnp_demo_player_peek_time(r.p, &t) == KPNP_E_CLOSED && t.v == 0u);
		check_after_end(&r);
		TEST_CHECK(kpnp_demo_player_peek_time(NULL, &t) == KPNP_E_INVALID);
		TEST_CHECK(kpnp_demo_player_peek_time(r.p, NULL) == KPNP_E_INVALID);
		end_run(&r);
	}
	peek_at_the_end(&d, plain.n);
}

/* 13: a peek takes no event: peeked before feed takes the rest of a file, the event it holds is the next one given,
   and feed, which plays nothing while it is held, takes the file's bytes as far as they fit. */
static void peek_takes_no_event(void)
{
	kpnp_time_us t = kpnp_time_of(0u);
	kpnp_test_demo d;
	size_t taken = 0u;
	size_t half;
	run r;

	start_timed(&d, 0u, 20u);
	level_one(&d, 1u, 10u);
	half = d.len;
	level_one(&d, 2u, 5u);
	kpnp_test_demo_end(&d, 1u);
	begin(&r);
	TEST_ASSERT(kpnp_demo_player_feed(r.p, kpnp_span_of(g_file, half), &taken) == KPNP_OK && taken == half);
	TEST_ASSERT(kpnp_demo_player_peek_time(r.p, &t) == KPNP_OK && t.v == 20u); /* CONNECTED */
	TEST_CHECK(kpnp_demo_player_feed(r.p, kpnp_span_of(g_file + half, d.len - half), &taken) == KPNP_OK);
	TEST_CHECK(taken == d.len - half);
	TEST_CHECK(kpnp_demo_player_finish(r.p) == KPNP_OK);
	TEST_CHECK(drain_some(&r, 1u) == 1u && r.ev[0].kind == KPNP_CEV_CONNECTED && r.ev[0].time == 20u);
	(void)drain(&r);
	TEST_CHECK(count_kind(&r, KPNP_CEV_LEVEL) == 2u && count_kind(&r, KPNP_CEV_READY) == 2u);
	check_demo_end(&r, 0u);
	TEST_CHECK(last(&r)->time == 36u);
	end_run(&r);
}

/* 13: the player's message figure: a configured one from KPNP_MAX_MESSAGE_MIN to 16777216. A record of kind 1 that
   states a longer "max_message" plays while its messages are within the figure, which the player holds lower; one
   within it plays. */
static void max_message_config(void)
{
	static const size_t bad[] = {1u, KPNP_MAX_MESSAGE_MIN - 1u, (size_t)16777216u + 1u};
	kpnp_demo_player *p = NULL;
	kpnp_test_demo d;
	size_t i;
	run r;

	for (i = 0u; i < sizeof bad / sizeof bad[0]; i++) {
		memset(&r, 0, sizeof r);
		kpnp_test_alloc_init(&g_alloc, 0u, 0u);
		config(&r);
		r.cfg.max_message = bad[i];
		TEST_CHECK_(kpnp_demo_player_create(&r.cfg, &p) == KPNP_E_INVALID && p == NULL, "max_message %u",
		            (unsigned)bad[i]);
		TEST_CHECK(kpnp_test_alloc_clean(&g_alloc));
	}
	start(&d); /* its record of kind 1 states the default "max_message", 65536 */
	level_one(&d, 1u, 0u);
	kpnp_test_demo_end(&d, 0u);
	memset(&r, 0, sizeof r);
	kpnp_test_alloc_init(&g_alloc, 0u, 0u);
	config(&r);
	r.cfg.max_message = KPNP_MAX_MESSAGE_MIN;
	TEST_ASSERT(kpnp_demo_player_create(&r.cfg, &r.p) == KPNP_OK);
	play_all(&r, &d);
	TEST_CHECK(r.first_error == KPNP_OK && count_kind(&r, KPNP_CEV_READY) == 1u);
	check_demo_end(&r, 0u);
	end_run(&r);
	memset(&r, 0, sizeof r);
	kpnp_test_alloc_init(&g_alloc, 0u, 0u);
	config(&r);
	r.cfg.max_message = 65536u;
	TEST_ASSERT(kpnp_demo_player_create(&r.cfg, &r.p) == KPNP_OK);
	play_all(&r, &d);
	TEST_CHECK(r.first_error == KPNP_OK && count_kind(&r, KPNP_CEV_READY) == 1u);
	check_demo_end(&r, 0u);
	end_run(&r);
}

/* 13: a player never sends, and nothing it plays queues a message on its stream 0 beyond its own HELLO: a file of
   5000 levels plays to its record of kind 5. */
static void many_levels(void)
{
	enum { LEVELS = 5000 };
	kpnp_test_demo d;
	size_t i;
	run r;

	start(&d);
	for (i = 0u; i < LEVELS; i++) {
		kpnp_test_msg m;

		g_pool_n = 0u;
		m.type = kpnp_msg_type_of(KPNP_MSG_LEVEL);
		m.body = level_body(1u + (uint64_t)i, "main");
		kpnp_test_demo_msgs(&d, 3u, 1u, &m, 1u);
	}
	kpnp_test_demo_end(&d, 0u);
	TEST_ASSERT(!d.failed);
	begin(&r);
	play(&r, d.len, 65536u, true);
	TEST_CHECK(count_kind(&r, KPNP_CEV_LEVEL) == (size_t)LEVELS);
	check_demo_end(&r, 0u);
	end_run(&r);
}

/* 13: finish a second time while play goes on is KPNP_E_STATE: the file's events wait to be taken. */
static void finish_twice(void)
{
	kpnp_test_demo d;
	size_t taken = 0u;
	size_t i;
	run r;

	start(&d);
	for (i = 0u; i < 200u; i++) {
		const kpnp_test_msg m[] = {MSG(KPNP_MSG_PARAM, param_body(25000u + (uint64_t)i))};

		g_pool_n = 0u;
		kpnp_test_demo_msgs(&d, 3u, 1u, m, 1u);
	}
	kpnp_test_demo_end(&d, 0u);
	begin(&r);
	TEST_ASSERT(kpnp_demo_player_feed(r.p, kpnp_span_of(g_file, d.len), &taken) == KPNP_OK && taken == d.len);
	TEST_CHECK(kpnp_demo_player_finish(r.p) == KPNP_OK);
	TEST_CHECK(kpnp_demo_player_finish(r.p) == KPNP_E_STATE);
	(void)drain(&r);
	TEST_CHECK(count_kind(&r, KPNP_CEV_PARAM) == 200u);
	check_demo_end(&r, 0u);
	TEST_CHECK(kpnp_demo_player_finish(r.p) == KPNP_E_CLOSED);
	end_run(&r);
}

/* 13: memory the player cannot get while it plays ends play as a client's fault does: feed says KPNP_E_NOMEM, play
   ends with cause FAULT, and every allocation is given back. */
static void nomem_during_play(void)
{
	kpnp_test_demo d;
	run r;

	start(&d);
	level_one(&d, 1u, 0u);
	kpnp_test_demo_end(&d, 0u);
	begin(&r);
	g_alloc.budget = g_alloc.live_bytes; /* nothing more: the level's arena cannot grow */
	play_all(&r, &d);
	TEST_CHECK_(r.first_error == KPNP_E_NOMEM, "feed gave %d", (int)r.first_error);
	check_closed(&r, KPNP_CAUSE_FAULT, KPNP_DIAG_OWN_FAULT);
	TEST_CHECK(count_kind(&r, KPNP_CEV_READY) == 0u);
	end_run(&r);
}

TEST_LIST = {
	{"refuses_signature", refuses_signature},
	{"first_two_records", first_two_records},
	{"first_time_ignored", first_time_ignored},
	{"unknown_kind_skipped_time_added", unknown_kind_skipped_time_added},
	{"kind5_ends_whatever_body", kind5_ends_whatever_body},
	{"cut_inside_record", cut_inside_record},
	{"broken_header", broken_header},
	{"wrong_place_protocol", wrong_place_protocol},
	{"client_checks_apply", client_checks_apply},
	{"close_in_kind4", close_in_kind4},
	{"kind4_malformed_framing", kind4_malformed_framing},
	{"first_serial_as_it_stands", first_serial_as_it_stands},
	{"no_movement_needed", no_movement_needed},
	{"manifest_for_information", manifest_for_information},
	{"kind1_limit_above_config", kind1_limit_above_config},
	{"record_beyond_lowered_limit", record_beyond_lowered_limit},
	{"connection_members_unused", connection_members_unused},
	{"extension_lacking", extension_lacking},
	{"extension_lacking_base_zero", extension_lacking_base_zero},
	{"extension_not_offered_refused", extension_not_offered_refused},
	{"extension_offer_past_room", extension_offer_past_room},
	{"extension_listed_plays", extension_listed_plays},
	{"extension_listed_other_types", extension_listed_other_types},
	{"extension_not_listed_ends", extension_not_listed_ends},
	{"extension_listed_base_zero", extension_listed_base_zero},
	{"extension_list_refused", extension_list_refused},
	{"feed_takes_what_fits", feed_takes_what_fits},
	{"kind3_longer_than_buffer", kind3_longer_than_buffer},
	{"kind4_over_65535", kind4_over_65535},
	{"kind1_length_1gib", kind1_length_1gib},
	{"taken_every_return", taken_every_return},
	{"bind_until_feed", bind_until_feed},
	{"demo_time_sums", demo_time_sums},
	{"client_const_reads", client_const_reads},
	{"create_and_destroy", create_and_destroy},
	{"events_point_into_buffer", events_point_into_buffer},
	{"large_units_whole", large_units_whole},
	{"peek_time", peek_time},
	{"peek_takes_no_event", peek_takes_no_event},
	{"max_message_config", max_message_config},
	{"many_levels", many_levels},
	{"finish_twice", finish_twice},
	{"nomem_during_play", nomem_during_play},
	{NULL, NULL}
};
