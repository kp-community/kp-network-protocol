/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The fuzz target of the session's files area (conn/kpnp_session_files.h): a client session and a server session
   joined in memory (kpnp_test_session_pair.h), the server given a table from the input, and fuzzed operations on
   both: answers, steps with rooms from the input, the game's bytes, HTTP bytes, done and fail, FILEREQ and FILEDATA
   messages built or skewed (the none serial included), the server's table and drop, and a new level.

   Input layout:
     byte 0: bits 0-1 the files, 1 to 4; bit 2 the client is given one base URL; bit 3 the server's level is sent
             with its table set; bit 4 the client's max_message is 4096 (else 65536)
     then for each file: a size selector (0, 1, 100, 16384, 16385, 40000, 70000, 5) and a flags byte (its low two
             bits are the flags 12.1 defines)
     rest:   operations, a selector byte (modulo OPS) and its operands (see op_run)

   The rules checked after every call, each worked out from 12.1-12.5 and the area's header, not from its code:
     - the result of an answer (have, skip, fetch) is KPNP_E_STATE for another serial than the level's, KPNP_E_INVALID
       for an entry not in the manifest or from past its size, KPNP_E_STATE for an entry answered already, else
       KPNP_OK; a FILEREQ of another serial than the level this connection was sent is KPNP_OK and counted
       (KPNP_DIAG_STALE_LEVEL), of the serial an entry not listed or an offset past its size is KPNP_E_PROTOCOL
       (KPNP_DIAG_FILEREQ_BAD), and a well formed FILEDATA is KPNP_E_PROTOCOL only for more than 16384 data bytes;
     - a call that refuses (KPNP_E_STATE, KPNP_E_INVALID, KPNP_E_BUFFER, KPNP_EMPTY) queues no action and no event;
     - every FILE_WANT names the next entry of the level, once; every FILE_NEED is for the transfer the server's last
       accepted FILEREQ began, at its next offset, for at least one byte and no more than 16384, what is left of the
       file, or what the room holds; every FILEDATA the server sends fits the room the call was given and the client's
       max_message, and carries the file's bytes at its offset; the game's answer to a need that is no longer
       outstanding (a drop, a new level, a newer request, or one answered already) is KPNP_E_STATE;
     - a FILE_DATA is for the entry and offset the model's bytes continue (an offset of 0 starts them again); a
       FILE_DONE only when the bytes the model was given, in order, have the entry's length and SHA-256;
     - events are the right side's, none after a protocol error, and no ring is full. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define FUZZ_TARGET "fuzz_sfiles"
#include "base/kpnp_bytes.h"
#include "base/kpnp_names.h"
#include "base/kpnp_sha256.h"
#include "conn/kpnp_session_files.h"
#include "fuzz_check.h"
#include "kpnp/codec/payload.h"
#include "kpnp/diag.h"
#include "kpnp_test_arena.h"
#include "kpnp_test_files.h"
#include "kpnp_test_session_pair.h"
#include "sm/kpnp_files.h"

#define MAX_INPUT 2048u
#define MAX_OPS 160u
#define SEED 11u
#define FILES_MAX 4u
#define OPS 12u
#define T0 UINT64_C(1000000)
#define BIG UINT64_MAX
#define DATA_MAX 16384u
#define TABLE_BYTES (1u << 18)

static const uint64_t g_sizes[] = {0u, 1u, 100u, 16384u, 16385u, 40000u, 70000u, 5u};
/* the rooms where the first guess of the body is lowered once (130) and twice (16387, 16388) are among them */
static const uint64_t g_rooms[] = {BIG, 0u, 5u, 6u, 7u, 40u, 130u, 4100u, 16390u, 70000u, 131u, 16387u, 16388u};

typedef struct cursor {
	const uint8_t *p;
	size_t n;
	size_t at;
} cursor;

static uint8_t take8(cursor *c)
{
	return c->at < c->n ? c->p[c->at++] : 0u;
}

static uint32_t take16(cursor *c)
{
	uint32_t hi = take8(c);

	return (hi << 8) | take8(c);
}

/* What the oracle knows: the files, both sides' state, the bytes the client was given of each entry. */
typedef struct model {
	size_t count;
	uint64_t size[FILES_MAX];
	uint64_t flags[FILES_MAX];
	kpnp_sha256 hash[FILES_MAX];
	uint64_t level;                  /* the level the server sent last, 0: none */
	uint64_t clevel;                 /* the level the client has read */
	uint64_t served;                 /* the serial the server judges FILEREQs by; 0: none */
	bool table;                      /* the server holds the table */
	uint32_t urls;
	bool answered[FILES_MAX];
	size_t offered;                  /* entries the client was offered of this level */
	int sphase;                      /* the server's transfer: 0 idle, 1 refuse, 2 active, 3 asked */
	uint32_t sentry;
	uint64_t snext;
	uint64_t got_next[FILES_MAX];    /* the bytes the client was given of each entry */
	kpnp_sha256_ctx got[FILES_MAX];
	bool use_table;                  /* every level is sent with the table set */
	uint64_t cmax;                   /* the client's max_message: no FILEDATA body is longer */
	size_t smax;                     /* the max_bytes of the FILE_NEED the game has not answered */
	uint64_t sroom;                  /* the room that step was given */
	bool asked;                      /* a FILE_NEED came: the four below are the last one's */
	uint64_t aserial;
	uint32_t aentry;
	uint64_t aoffset;
	size_t amax;
	bool stop;
} model;

static kpnp_test_session_pair g_pair;
static kpnp_test_pair_level g_level;
static kpnp_manifest_item g_items[FILES_MAX];
static kpnp_arena g_tarena;
static uint8_t g_tmem[TABLE_BYTES];
static kpnp_files_table *g_table;
static uint8_t g_buf[1u << 16];
static model g_m;

static kpnp_test_pair_side *cli(void)
{
	return &g_pair.client;
}

static kpnp_test_pair_side *srv(void)
{
	return &g_pair.server;
}

static kpnp_time_us now(void)
{
	return kpnp_time_of(T0);
}

static kpnp_level_serial ser(uint64_t v)
{
	return kpnp_level_serial_of(v);
}

static kpnp_entry_ix ix(uint32_t v)
{
	return kpnp_entry_ix_of(v);
}

/* ---- the model ---- */

static void got_reset(model *m, uint32_t e)
{
	m->got_next[e] = 0u;
	kpnp_sha256_init(&m->got[e]);
}

static void got_add(model *m, uint32_t e, uint64_t offset, kpnp_span data)
{
	if (offset == 0u) {
		got_reset(m, e);
	}
	CHECK(offset == m->got_next[e]);
	kpnp_sha256_update(&m->got[e], data);
	m->got_next[e] += data.n;
}

static bool got_whole(model *m, uint32_t e)
{
	kpnp_sha256_ctx c = m->got[e];
	kpnp_sha256 d = kpnp_sha256_final(&c);

	return m->got_next[e] == m->size[e] && kpnp_sha256_eq(&d, &m->hash[e]);
}

/* The server begins a level: no transfer. */
static void level_reset(model *m)
{
	m->sphase = 0;
}

/* The client reads a LEVEL: its offers, answers and bytes start again. */
static void client_level(model *m, uint64_t serial)
{
	uint32_t e;

	m->clevel = serial;
	m->offered = 0u;
	for (e = 0u; e < FILES_MAX; e++) {
		m->answered[e] = false;
		got_reset(m, e);
	}
}

/* ---- the events ---- */

/* The events of the bytes: data in order, the end only of whole bytes, a failure with a cause. */
static void check_end_event(model *m, const kpnp_session_event *e)
{
	CHECK(e->entry.v < m->count);
	if (e->kind == KPNP_SESEV_FILE_DATA) {
		CHECK(e->serial.v == m->clevel && e->record.n > 0u && e->record.n <= DATA_MAX);
		got_add(m, e->entry.v, e->offset.v, e->record);
	} else if (e->kind == KPNP_SESEV_FILE_DONE) {
		CHECK(got_whole(m, e->entry.v));
	} else {
		CHECK(e->cause >= 1u && e->cause <= 6u);
	}
}

static void check_client_event(model *m, const kpnp_session_event *e)
{
	switch (e->kind) {
	case KPNP_SESEV_LEVEL:
		client_level(m, e->serial.v);
		break;
	case KPNP_SESEV_FILE_WANT:
		CHECK(e->entry.v == m->offered && e->entry.v < m->count && e->serial.v == m->clevel);
		m->offered++;
		break;
	case KPNP_SESEV_FILE_HTTP:
		CHECK(e->url < m->urls && e->entry.v < m->count && e->serial.v == m->clevel);
		break;
	case KPNP_SESEV_FILE_RESUME:
		CHECK(e->entry.v < m->count && e->serial.v == m->clevel && e->offset.v <= m->size[e->entry.v]);
		break;
	case KPNP_SESEV_FILE_DATA:
	case KPNP_SESEV_FILE_DONE:
	case KPNP_SESEV_FILE_FAILED:
		check_end_event(m, e);
		break;
	default:
		break;
	}
}

static void check_server_event(const model *m, const kpnp_session_event *e)
{
	CHECK(e->kind != KPNP_SESEV_FILE_WANT && e->kind != KPNP_SESEV_FILE_HTTP && e->kind != KPNP_SESEV_FILE_DATA);
	if (e->kind == KPNP_SESEV_FILE_NEED) {
		CHECK(m->sphase == 3 && e->entry.v == m->sentry && e->serial.v == m->served && e->offset.v == m->snext);
		CHECK(e->max_bytes >= 1u && e->max_bytes <= DATA_MAX && e->max_bytes <= m->size[m->sentry] - m->snext);
	}
}

static void check_events(model *m)
{
	size_t i;

	if (cli()->overflow || srv()->overflow) {
		m->stop = true; /* a log or an outbox of the pair is full: the run ends, nothing is judged from what was lost */
		return;
	}

	for (i = 0u; i < cli()->ev_n; i++) {
		check_client_event(m, &cli()->evs[i].e);
	}
	for (i = 0u; i < srv()->ev_n; i++) {
		check_server_event(m, &srv()->evs[i].e);
	}
	if (kpnp_test_pair_proto_error(cli()) != 0u || kpnp_test_pair_proto_error(srv()) != 0u) {
		m->stop = true;
	}
	CHECK(cli()->take_result == KPNP_OK && srv()->take_result == KPNP_OK);
	cli()->ev_n = 0u;
	srv()->ev_n = 0u;
	cli()->act_n = 0u;
	srv()->act_n = 0u;
}

static void filereq_model(model *m, kpnp_span body, kpnp_result r);

/* Hands one message of from to to, and checks what came. */
static bool deliver(model *m, kpnp_test_pair_side *from, kpnp_test_pair_side *to)
{
	const kpnp_test_pair_msg *msg;
	kpnp_span body;
	kpnp_result r;

	if (from->out_n == 0u || m->stop) {
		return false;
	}
	msg = &from->out[from->out_head];
	body = kpnp_span_of(&from->out_bytes[msg->off], msg->len);
	from->out_head++;
	from->out_n--;
	r = kpnp_test_session_pair_recv(&g_pair, to, msg->place, msg->type, body);
	CHECK(r == KPNP_OK || r == KPNP_E_PROTOCOL || r == KPNP_E_CLOSED);
	if (to == srv() && msg->type.v == KPNP_MSG_FILEREQ) {
		filereq_model(m, body, r);
	}
	check_events(m);
	if (from->out_n == 0u) {
		from->out_head = 0u;
		from->out_used = 0u;
	}
	return true;
}

static void settle(model *m)
{
	size_t i;

	kpnp_test_session_pair_drain(cli());
	kpnp_test_session_pair_drain(srv());
	check_events(m);
	for (i = 0u; i < 64u && (deliver(m, cli(), srv()) || deliver(m, srv(), cli())); i++) {
	}
}

/* ---- the setup ---- */

static kpnp_result item_at(void *user, size_t i, kpnp_manifest_item *out)
{
	(void)user;
	*out = g_items[i];
	return KPNP_OK;
}


/* The server sends level serial with its table set when the input said so; a refusal changes no level. */
static kpnp_result level_out(model *m, uint64_t serial, uint64_t room)
{
	kpnp_result r;

	CHECK(kpnp_test_pair_level_min(&g_level, serial, "main") == KPNP_OK);
	g_level.set.manifest_count = m->count;
	g_level.set.manifest_at = item_at;
	if (m->use_table) {
		kpnp_session_files_set_table(srv()->s, g_table);
		m->table = true;
	}
	r = kpnp_session_send_level(srv()->s, &g_level.set, room, now(), NULL);
	if (r == KPNP_OK) {
		m->level = serial;
		m->served = serial;
		level_reset(m);
	}
	return r;
}

static void setup(model *m, cursor *c)
{
	static kpnp_param_ext ce;
	static kpnp_param_ext se;
	static const uint8_t url[] = {0x01u, 0x14u, 'h', 't', 't', 'p', ':', '/', '/', 'f', 'i', 'l', 'e', 's', '.', 'x',
	                              '/', 'g', '/', 'k', 'p', '/'};
	kpnp_params_config cc = kpnp_test_pair_config(KPNP_FROM_CLIENT);
	kpnp_params_config sc = kpnp_test_pair_config(KPNP_FROM_SERVER);
	kpnp_arena_config ac = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_tmem, sizeof g_tmem), NULL);
	uint8_t b0 = take8(c);
	size_t i;

	memset(m, 0, sizeof *m);
	m->count = 1u + (b0 & 3u);
	m->use_table = (b0 & 8u) != 0u;
	if ((b0 & 0x10u) != 0u) {
		cc.own.max_message = 4096u;
	}
	m->cmax = cc.own.max_message;
	if ((b0 & 4u) != 0u) {
		kpnp_span name = kpnp_span_of(KPNP_HASHFETCH_EXT, strlen(KPNP_HASHFETCH_EXT));

		memset(&ce, 0, sizeof ce);
		memset(&se, 0, sizeof se);
		CHECK(kpnp_ext_name_parse(name, &ce.name) == KPNP_OK && kpnp_ext_name_parse(name, &se.name) == KPNP_OK);
		se.bytes = kpnp_span_of(url, sizeof url);
		cc.ext = &ce;
		cc.ext_count = 1u;
		sc.ext = &se;
		sc.ext_count = 1u;
		m->urls = 1u;
	}
	CHECK(kpnp_test_session_pair_connect(&g_pair, &cc, &sc, now()) == KPNP_OK);
	kpnp_test_arena_start(&g_tarena);
	CHECK(kpnp_arena_init(&g_tarena, &ac) == KPNP_OK);
	CHECK(kpnp_files_table_create(&g_tarena, 65536u, &g_table) == KPNP_OK);
	for (i = 0u; i < m->count; i++) {
		uint8_t sel = take8(c) & 7u;
		/* the hash of a generated file is the cost of a setup: made once for each entry and size */
		static kpnp_manifest_item made[FILES_MAX][8];
		static bool have[FILES_MAX][8];

		if (!have[i][sel]) {
			kpnp_test_file f;

			memset(&f, 0, sizeof f);
			f.seed = SEED;
			f.entry = (uint32_t)i;
			f.size = g_sizes[sel];
			CHECK(kpnp_test_file_item(&f, &made[i][sel]) == KPNP_OK);
			have[i][sel] = true;
		}
		g_items[i] = made[i][sel];
		g_items[i].flags = take8(c) & 3u;
		CHECK(kpnp_files_table_add(g_table, &g_tarena, &g_items[i]) == KPNP_OK);
		m->size[i] = g_items[i].file_size;
		m->flags[i] = g_items[i].flags;
		m->hash[i] = g_items[i].hash;
	}
	CHECK(level_out(m, 1u, BIG) == KPNP_OK);
	settle(m);
	CHECK(m->offered == m->count);
}

/* ---- the operations ---- */

/* After a call with result r: everything is taken; a refusal queued nothing and changed no outbox. */
static void finish(model *m, kpnp_result r, size_t cout, size_t sout)
{
	bool refused = r != KPNP_OK && r != KPNP_DISCARDED;

	kpnp_test_session_pair_drain(cli());
	kpnp_test_session_pair_drain(srv());
	if (refused) {
		CHECK(cli()->ev_n == 0u && srv()->ev_n == 0u && cli()->act_n == 0u && srv()->act_n == 0u);
		CHECK(cli()->out_n == cout && srv()->out_n == sout);
	}
	check_events(m);
}

static uint64_t entry_size(const model *m, uint32_t e)
{
	return e < m->count ? m->size[e] : 1u;
}

/* An answer the target made: have, skip or fetch (how) of entry e of serial, from `from`. */
typedef struct answer {
	uint64_t serial;
	uint32_t e;
	uint8_t how;
	uint64_t from;
} answer;

/* Whether r is what the answer gives. */
static bool answer_ok(const model *m, kpnp_result r, const answer *a)
{
	uint32_t e = a->e;
	bool past = a->how == 2u && e < m->count && a->from > m->size[e];

	if (a->serial != m->clevel) {
		return r == KPNP_E_STATE;
	}
	if (e >= m->count) {
		return r == KPNP_E_INVALID;
	}
	if (m->answered[e]) {
		return r == KPNP_E_STATE || (past && r == KPNP_E_INVALID); /* which comes first is not stated */
	}
	return past ? r == KPNP_E_INVALID : r == KPNP_OK;
}

static void op_answer(model *m, cursor *c)
{
	uint32_t e = take8(c) % (uint32_t)(m->count + 2u);
	uint8_t how = take8(c) % 3u;
	uint64_t from = take16(c) % (entry_size(m, e) + 3u);
	uint64_t serial = (take8(c) & 7u) == 0u ? m->clevel + 1u : m->clevel;
	size_t co = cli()->out_n;
	size_t so = srv()->out_n;
	kpnp_result r;

	if (how == 0u) {
		r = kpnp_session_files_have(cli()->s, ser(serial), ix(e), now());
	} else if (how == 1u) {
		r = kpnp_session_files_skip(cli()->s, ser(serial), ix(e), now());
	} else {
		r = kpnp_session_files_fetch(cli()->s, ser(serial), ix(e), kpnp_file_off_of(from), now());
	}
	{
		answer a = {serial, e, how, from};

		CHECK(answer_ok(m, r, &a));
	}
	if (r == KPNP_OK) {
		m->answered[e] = true;
	}
	finish(m, r, co, so);
}

static void op_fetch_step(model *m, cursor *c)
{
	uint64_t room = g_rooms[take8(c) % (sizeof g_rooms / sizeof g_rooms[0])];
	size_t co = cli()->out_n;
	size_t so = srv()->out_n;
	kpnp_result r = kpnp_session_files_fetch_step(cli()->s, room, now());
	size_t i;

	CHECK(r == KPNP_OK || r == KPNP_EMPTY);
	finish(m, r, co, so);
	if (m->stop) {
		return;
	}
	for (i = co; i < cli()->out_n; i++) {
		const kpnp_test_pair_msg *msg = &cli()->out[cli()->out_head + i];
		kpnp_filereq q;

		memset(&q, 0, sizeof q);
		q.size = (uint32_t)sizeof q;
		CHECK(msg->type.v == KPNP_MSG_FILEREQ && msg->place == KPNP_PLACE_S0);
		CHECK(kpnp_filereq_read(kpnp_span_of(&cli()->out_bytes[msg->off], msg->len), &q) == KPNP_OK);
		CHECK(q.serial.v == m->clevel && q.entry < m->count && q.offset.v <= m->size[q.entry]);
		CHECK((uint64_t)kpnp_framed_size(msg->type, msg->len) <= room);
	}
}

static void op_serve_step(model *m, cursor *c)
{
	uint64_t room = g_rooms[take8(c) % (sizeof g_rooms / sizeof g_rooms[0])];
	size_t co = cli()->out_n;
	size_t so = srv()->out_n;
	int before = m->sphase;
	kpnp_result r = kpnp_session_files_send_step(srv()->s, room, now());
	const kpnp_session_event *need;

	CHECK(r == KPNP_OK || r == KPNP_EMPTY);
	CHECK(r == KPNP_EMPTY || before == 1 || before == 2);
	kpnp_test_session_pair_drain(srv());
	if (srv()->overflow) {
		m->stop = true;
		return;
	}
	need = kpnp_test_pair_last_event(srv(), KPNP_SESEV_FILE_NEED);
	CHECK((r == KPNP_OK && before == 2) == (need != NULL));
	if (need != NULL) {
		m->sphase = 3;
		m->smax = need->max_bytes;
		m->sroom = room;
		m->asked = true;
		m->aserial = need->serial.v;
		m->aentry = need->entry.v;
		m->aoffset = need->offset.v;
		m->amax = need->max_bytes;
	} else if (r == KPNP_OK) {
		const kpnp_test_pair_msg *msg = &srv()->out[srv()->out_head + so];
		kpnp_filedata d;

		memset(&d, 0, sizeof d);
		d.size = (uint32_t)sizeof d;
		CHECK(srv()->out_n == so + 1u && msg->place == KPNP_PLACE_S1 && msg->type.v == KPNP_MSG_FILEDATA);
		CHECK(kpnp_filedata_read(kpnp_span_of(&srv()->out_bytes[msg->off], msg->len), &d) == KPNP_OK);
		CHECK(d.status == 1u && d.data.n == 0u && d.serial.v == m->served && d.entry == m->sentry &&
		      d.offset.v == m->snext && (uint64_t)kpnp_framed_size(msg->type, msg->len) <= room);
		CHECK((uint64_t)msg->len <= m->cmax);
		m->sphase = 0;
	}
	finish(m, r, co, so);
}

/* The server's FILEDATA just queued is the file's bytes at the transfer's next offset, within room. */
static void check_data_message(model *m, size_t at, size_t n, uint64_t room)
{
	const kpnp_test_pair_msg *msg = &srv()->out[srv()->out_head + at];
	kpnp_filedata d;
	uint8_t want[DATA_MAX];

	memset(&d, 0, sizeof d);
	d.size = (uint32_t)sizeof d;
	CHECK(msg->place == KPNP_PLACE_S1 && msg->type.v == KPNP_MSG_FILEDATA);
	CHECK(kpnp_filedata_read(kpnp_span_of(&srv()->out_bytes[msg->off], msg->len), &d) == KPNP_OK);
	CHECK(d.status == 0u && d.serial.v == m->served && d.entry == m->sentry && d.offset.v == m->snext && d.data.n == n);
	kpnp_test_file_bytes(SEED, m->sentry, m->snext, want, n);
	CHECK(memcmp(want, d.data.p, n) == 0);
	CHECK((uint64_t)kpnp_framed_size(msg->type, msg->len) <= room && (uint64_t)msg->len <= m->cmax);
}

/* 12.3: the game answers the last FILE_NEED once it is no longer outstanding (the transfer dropped, a new level, a
   newer request, or the need answered already): KPNP_E_STATE, nothing sent. */
static void op_late_bytes(model *m)
{
	size_t co = cli()->out_n;
	size_t so = srv()->out_n;
	kpnp_files_piece p;
	kpnp_result r;

	if (!m->asked) {
		return;
	}
	if (m->sphase == 2 && m->aserial == m->served && m->aentry == m->sentry && m->aoffset == m->snext) {
		return; /* a newer request for the same bytes: they are the transfer's next, and would be taken */
	}
	memset(&p, 0, sizeof p);
	p.serial = ser(m->aserial);
	p.entry = ix(m->aentry);
	p.offset = kpnp_file_off_of(m->aoffset);
	kpnp_test_file_bytes(SEED, m->aentry, m->aoffset, g_buf, m->amax);
	p.data = kpnp_span_of(g_buf, m->amax);
	r = kpnp_session_files_send_bytes(srv()->s, &p, BIG, now());
	CHECK(r == KPNP_E_STATE);
	finish(m, r, co, so);
}

static void op_game_bytes(model *m, cursor *c)
{
	uint8_t how = take8(c) % 4u;
	size_t co = cli()->out_n;
	size_t so = srv()->out_n;
	kpnp_files_piece p;
	kpnp_result r;
	size_t n;

	if (m->sphase != 3) {
		op_late_bytes(m);
		return;
	}
	n = how == 0u ? m->smax : 1u + (size_t)(take16(c) % m->smax);
	if (how == 2u) {
		n = m->smax + 1u;
	}
	memset(&p, 0, sizeof p);
	p.serial = ser(m->served);
	p.entry = ix(m->sentry);
	p.offset = kpnp_file_off_of(how == 3u ? m->snext + 1u : m->snext);
	kpnp_test_file_bytes(SEED, m->sentry, p.offset.v, g_buf, n);
	p.data = kpnp_span_of(g_buf, n);
	r = kpnp_session_files_send_bytes(srv()->s, &p, m->sroom, now());
	if (how == 3u) {
		CHECK(r == KPNP_E_STATE);
	} else if (how == 2u) {
		CHECK(r == KPNP_E_BUFFER || r == KPNP_E_INVALID);
	} else {
		CHECK(r == KPNP_OK);
	}
	finish(m, r, co, so);
	if (m->stop) {
		return;
	}
	if (r == KPNP_OK) {
		CHECK(srv()->out_n == so + 1u);
		check_data_message(m, so, n, m->sroom);
		m->snext += n;
		m->sphase = m->snext == m->size[m->sentry] ? 0 : 2;
	}
}

static void op_game_fail(model *m, cursor *c)
{
	uint64_t room = g_rooms[take8(c) % (sizeof g_rooms / sizeof g_rooms[0])];
	bool skew = (take8(c) & 3u) == 0u;
	size_t co = cli()->out_n;
	size_t so = srv()->out_n;
	kpnp_result r = kpnp_session_files_send_fail(srv()->s, ser(skew ? m->served + 1u : m->served), ix(m->sentry), room,
	                                             now());
	bool active = m->sphase == 2 || m->sphase == 3;

	if (skew || !active) {
		CHECK(r == KPNP_E_STATE);
	} else {
		CHECK(r == KPNP_OK || r == KPNP_E_BUFFER);
	}
	finish(m, r, co, so);
	if (m->stop) {
		return;
	}
	if (r == KPNP_OK) {
		m->sphase = 0;
		CHECK(srv()->out_n == so + 1u);
	}
}

/* The model of a FILEREQ the server was handed, with the result r (checked before the events are). */
static void filereq_model(model *m, kpnp_span body, kpnp_result r)
{
	kpnp_filereq q;
	size_t stale = kpnp_test_pair_diags(srv(), KPNP_DIAG_STALE_LEVEL);

	memset(&q, 0, sizeof q);
	q.size = (uint32_t)sizeof q;
	if (kpnp_filereq_read(body, &q) != KPNP_OK) {
		CHECK(r == KPNP_E_PROTOCOL && kpnp_test_pair_proto_error(srv()) == KPNP_DIAG_FILEREQ_BAD);
		m->stop = true;
	} else if (q.serial.v != m->served || m->served == 0u) {
		CHECK(r == KPNP_OK && stale == 1u && kpnp_test_pair_proto_error(srv()) == 0u);
	} else if (!m->table || q.entry >= m->count || q.offset.v > m->size[q.entry]) {
		CHECK(r == KPNP_E_PROTOCOL && kpnp_test_pair_proto_error(srv()) == KPNP_DIAG_FILEREQ_BAD);
		m->stop = true;
	} else {
		CHECK(r == KPNP_OK && stale == 0u);
		m->sentry = (uint32_t)q.entry;
		m->snext = q.offset.v;
		if (q.offset.v == m->size[q.entry]) {
			m->sphase = 0;
		} else {
			m->sphase = (m->flags[q.entry] & KPNP_MANIFEST_IN_BAND) != 0u ? 2 : 1;
		}
	}
}

static void op_raw_filereq(model *m, cursor *c)
{
	uint8_t b[64];
	size_t n = 0u;
	uint8_t v = take8(c);
	uint64_t serials[4];
	kpnp_result r;
	uint64_t sr;

	serials[0] = m->level;
	serials[1] = m->level > 1u ? m->level - 1u : 2u;
	serials[2] = m->level + 1u;
	serials[3] = 0u;
	sr = serials[v & 3u];
	if ((v & 0x10u) != 0u) { /* a body cut or malformed, from the input */
		size_t k = take8(c) % 12u;

		for (n = 0u; n < k; n++) {
			b[n] = take8(c);
		}
	} else {
		kpnp_filereq q;
		uint32_t e = take8(c) % (uint32_t)(m->count + 2u);

		memset(&q, 0, sizeof q);
		q.size = (uint32_t)sizeof q;
		q.serial = ser(sr);
		q.entry = e;
		q.offset = kpnp_file_off_of(take16(c) % (entry_size(m, e) + 3u));
		CHECK(kpnp_filereq_write(&q, kpnp_mspan_of(b, sizeof b), &n) == KPNP_OK);
	}
	r = kpnp_test_session_pair_recv(&g_pair, srv(), KPNP_PLACE_S0, kpnp_msg_type_of(KPNP_MSG_FILEREQ),
	                                kpnp_span_of(b, n));
	filereq_model(m, kpnp_span_of(b, n), r);
	check_events(m);
}

/* A FILEDATA handed to the client: its serial, entry, offset and status from the input (or the model), n data bytes. */
static void op_raw_filedata(model *m, cursor *c)
{
	uint8_t v = take8(c);
	uint32_t e = take8(c) % (uint32_t)(m->count + 1u);
	uint64_t offset = (v & 1u) != 0u ? m->got_next[e % FILES_MAX] : take16(c) % (entry_size(m, e) + 2u);
	uint64_t status = (v & 6u) == 0u ? (uint64_t)(1u + (v >> 3)) : 0u;
	size_t n = (v & 0x80u) != 0u ? take16(c) % 20000u : take16(c) % 3000u;
	size_t len = 0u;
	size_t k;
	kpnp_result r;
	uint64_t serial = (v & 0x40u) != 0u ? m->clevel + 1u : m->clevel;

	for (k = 0u; k < 4u; k++) {
		uint64_t val = k == 0u ? serial : (k == 1u ? e : (k == 2u ? offset : status));

		while (val >= 0x80u) {
			g_buf[len++] = (uint8_t)(0x80u | (val & 0x7Fu));
			val >>= 7;
		}
		g_buf[len++] = (uint8_t)val;
	}
	kpnp_test_file_bytes(SEED, e, offset, g_buf + len, n);
	if ((v & 0x20u) != 0u && n > 0u) {
		g_buf[len] ^= 0x5Au;
	}
	r = kpnp_test_session_pair_recv(&g_pair, cli(), KPNP_PLACE_S1, kpnp_msg_type_of(KPNP_MSG_FILEDATA),
	                                kpnp_span_of(g_buf, len + n));
	if (n > DATA_MAX) {
		CHECK(r == KPNP_E_PROTOCOL && kpnp_test_pair_proto_error(cli()) == KPNP_DIAG_FILEDATA_BAD);
		m->stop = true;
	} else {
		CHECK(r == KPNP_OK);
	}
	check_events(m);
}

/* The caller's bytes of a fetch (HTTP, or the held part), right, corrupted or at another offset; done; fail. */
static void op_http(model *m, cursor *c)
{
	uint32_t e = take8(c) % (uint32_t)(m->count + 1u);
	uint8_t how = take8(c) % 5u;
	size_t co = cli()->out_n;
	size_t so = srv()->out_n;
	kpnp_files_piece p;
	kpnp_result r;
	size_t n = take16(c) % 6000u;
	uint64_t at = (take8(c) & 1u) != 0u ? m->got_next[e % FILES_MAX] : take16(c) % (entry_size(m, e) + 1u);

	if (how < 3u) {
		memset(&p, 0, sizeof p);
		p.serial = ser(m->clevel);
		p.entry = ix(e);
		p.offset = kpnp_file_off_of(how == 2u ? at + 1u : at);
		kpnp_test_file_bytes(SEED, e, p.offset.v, g_buf, n);
		if (how == 1u && n > 0u) {
			g_buf[0] ^= 0xA5u;
		}
		p.data = kpnp_span_of(g_buf, n);
		r = kpnp_session_files_bytes(cli()->s, &p, now());
		CHECK(r == KPNP_OK || r == KPNP_DISCARDED || r == KPNP_E_STATE || r == KPNP_E_INVALID);
		if (r == KPNP_OK && e < m->count) {
			got_add(m, e, p.offset.v, p.data);
		}
	} else if (how == 3u) {
		r = kpnp_session_files_http_done(cli()->s, ser(m->clevel), ix(e), now());
		CHECK(r == KPNP_OK || r == KPNP_E_STATE);
	} else {
		r = kpnp_session_files_http_fail(cli()->s, ser(m->clevel), ix(e), now());
		CHECK(r == KPNP_OK || r == KPNP_E_STATE);
	}
	finish(m, r, co, so);
}

static void op_server(model *m, cursor *c)
{
	uint8_t v = take8(c) % 3u;
	size_t co = cli()->out_n;
	size_t so = srv()->out_n;
	uint64_t room;

	if (v == 0u) {
		kpnp_session_files_drop(srv()->s);
		m->served = 0u;
		m->table = false;
		m->sphase = 0;
	} else if (v == 1u) {
		kpnp_session_files_set_table(srv()->s, g_table);
		m->table = true;
	} else {
		kpnp_result r;

		room = g_rooms[take8(c) % (sizeof g_rooms / sizeof g_rooms[0])];
		r = level_out(m, m->level + 1u, room);
		CHECK(r == KPNP_OK || r == KPNP_E_BUFFER || r == KPNP_E_STATE);
		if (r != KPNP_OK) {
			CHECK(srv()->out_n == so);
		}
		settle(m);
	}
	finish(m, KPNP_OK, co, so);
}

/* A call of a side that may not make it, or with a time before the latest: refused, nothing changes. */
static void op_refused(model *m, cursor *c)
{
	uint8_t v = take8(c) % 5u;
	size_t co = cli()->out_n;
	size_t so = srv()->out_n;
	kpnp_result r;
	kpnp_files_piece p;

	memset(&p, 0, sizeof p);
	if (v == 0u) {
		r = kpnp_session_files_send_step(cli()->s, BIG, now());
	} else if (v == 1u) {
		r = kpnp_session_files_fetch_step(srv()->s, BIG, now());
	} else if (v == 2u) {
		r = kpnp_session_files_have(srv()->s, ser(m->level), ix(0u), now());
	} else if (v == 3u) {
		r = kpnp_session_files_send_bytes(cli()->s, &p, BIG, now());
	} else {
		r = kpnp_session_files_skip(cli()->s, ser(m->level), ix(0u), kpnp_time_of(T0 - 1u));
	}
	CHECK(r == KPNP_E_INVALID);
	finish(m, r, co, so);
}

static void op_run(model *m, cursor *c)
{
	switch (take8(c) % OPS) {
	case 0:
	case 1:
		op_answer(m, c);
		break;
	case 2:
		op_fetch_step(m, c);
		break;
	case 3:
		op_serve_step(m, c);
		break;
	case 4:
		op_game_bytes(m, c);
		break;
	case 5:
		(void)deliver(m, cli(), srv());
		break;
	case 6:
		(void)deliver(m, srv(), cli());
		break;
	case 7:
		op_raw_filereq(m, c);
		break;
	case 8:
		op_raw_filedata(m, c);
		break;
	case 9:
		op_http(m, c);
		break;
	case 10:
		op_server(m, c);
		break;
	default:
		if ((take8(c) & 1u) == 0u) {
			op_game_fail(m, c);
		} else {
			op_refused(m, c);
		}
		break;
	}
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	cursor c;
	size_t i;

	if (size == 0u || size > MAX_INPUT) {
		return 0;
	}
	c.p = data;
	c.n = size;
	c.at = 0u;
	setup(&g_m, &c);
	for (i = 0u; i < MAX_OPS && c.at < c.n && !g_m.stop; i++) {
		op_run(&g_m, &c);
	}
	return 0;
}
