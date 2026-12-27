/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.demo_rec: the client's recording of its connection (kpnp/kpnp.h, 13; endpoint/kpnp_client_demo.c), white-box.
   A hand-played server (client_harness.h) gives the records a recording makes of known datagrams: the start from the
   connection's start and in the middle of a level (its tables, values, baselines, READY and PARAM, the server's
   "rate" as sent; a start while the level is declared; none when the client keeps no table values), a datagram's
   messages in the order they were read, a datagram that leaves nothing to write, the end of a datagram called twice,
   a take while a datagram's messages wait for room, the end of the recording with the connection, and what take gives
   while the client lives. The table values a client keeps stay within their own room of the level arena. SNAPs
   written here give the parts a recorder holds against what the client's decoder did with each: a SNAP discarded
   between two parts, parts of an older and of a newer snapshot between them, a LEVEL between them, a start between
   them, a snapshot of max_parts parts in the default budget, a held part that finds no room, the parts held directly
   before the record of the SNAP that completes them, a snapshot with a base left out while a recording waits, and
   what the client sends left out. A message of nearly max_message bytes that one datagram makes whole fits the
   default budget. The pump's tap is called by a pump of its own to show its order. A real server and client joined in
   memory (kpnp_test_repl.h) give the SNAP parts: held until their snapshot is complete, written before the datagram
   that completes it, the first snapshot of the file with no base, and the file played into a second client that ends
   with the snapshot the first holds. The recording's figures (kpnp_client_demo_stats) count what take gives, each
   snapshot once, and stay until the next start. Files are read back with kpnp_test_demo.h. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "client_harness.h"
#include "base/kpnp_bytes.h"
#include "conn/kpnp_session_decl.h"
#include "conn/kpnp_session_input.h"
#include "conn/kpnp_session_snap_rx.h"
#include "endpoint/kpnp_client_impl.h"
#include "kpnp/codec/decl.h"
#include "kpnp/codec/control.h"
#include "kpnp/codec/header.h"
#include "kpnp/codec/payload.h"
#include "kpnp_test_alloc.h"
#include "kpnp_test_dgram.h"
#include "kpnp_test_demo.h"
#include "kpnp_test_repl.h"
#include "sm/kpnp_schema.h"

#define FILE_MAX (1u << 21)
#define MSGS_MAX 256u
#define MAX_MESSAGE 65536u
#define STEP 10000u
#define LEGACY_BODY "\001a" /* LEVEL serial 1, one byte */

static uint8_t g_file[FILE_MAX];
static size_t g_file_n;
static uint8_t g_chunk[FILE_MAX];
static ch g_h;
static ch g_play;
static krepl g_r;
static kpnp_test_alloc g_pair_alloc; /* both sides of the pair, apart from the harness client's */
static kpnp_test_alloc g_hand_alloc; /* the hand client's, apart from the client a file is played into */

static bool pair_clean(void *ctx)
{
	return kpnp_test_alloc_clean(ctx);
}

static kpnp_span file_span(void)
{
	return kpnp_span_of(g_file, g_file_n);
}

/* Everything take gives, after what g_file holds, a piece at a time; the result that ended it (KPNP_EMPTY, or
   KPNP_E_NOMEM). */
static kpnp_result take_more(kpnp_client *c)
{
	kpnp_result r;
	size_t n = 0u;

	for (;;) {
		n = 0u;
		r = kpnp_client_demo_take(c, kpnp_mspan_of(g_chunk, sizeof g_chunk), &n);
		if (r != KPNP_OK) {
			return r;
		}
		TEST_ASSERT(g_file_n + n <= FILE_MAX);
		memcpy(g_file + g_file_n, g_chunk, n);
		g_file_n += n;
	}
}

/* Everything take gives into g_file, from its start. */
static kpnp_result take_all(kpnp_client *c)
{
	g_file_n = 0u;
	return take_more(c);
}

/* Record i of the file read back. */
static kpnp_demo_record rec_at(size_t i)
{
	kpnp_demo_record r;

	memset(&r, 0, sizeof r);
	TEST_ASSERT_(kpnp_test_demo_at(file_span(), i, &r), "record %u is not in the file", (unsigned)i);
	return r;
}

/* The types of the messages of record i, in order; how many. */
static size_t types_of(size_t i, uint64_t *out)
{
	kpnp_test_msg m[MSGS_MAX];
	kpnp_demo_record r = rec_at(i);
	size_t n = kpnp_test_demo_msgs_of(&r, MAX_MESSAGE, m, MSGS_MAX);
	size_t k;

	for (k = 0u; k < n; k++) {
		out[k] = m[k].type.v;
	}
	return n;
}

/* Record i is of kind, at time us after the record before, and its messages are of the n types in want. */
static void check_record(size_t i, uint64_t kind, uint64_t us, const uint64_t *want, size_t n)
{
	kpnp_demo_record r = rec_at(i);
	uint64_t got[MSGS_MAX];
	size_t k;
	size_t count = 0u;

	TEST_CHECK_(r.kind == kind, "record %u is of kind %u, not %u", (unsigned)i, (unsigned)r.kind, (unsigned)kind);
	TEST_CHECK_(r.time_us == us, "record %u has time %llu, not %llu", (unsigned)i, (unsigned long long)r.time_us,
	            (unsigned long long)us);
	if (n == 0u) {
		return;
	}
	count = types_of(i, got);
	TEST_CHECK_(count == n, "record %u holds %u messages, not %u", (unsigned)i, (unsigned)count, (unsigned)n);
	for (k = 0u; k < count && k < n; k++) {
		TEST_CHECK_(got[k] == want[k], "record %u message %u is type %u, not %u", (unsigned)i, (unsigned)k,
		            (unsigned)got[k], (unsigned)want[k]);
	}
}

/* ---- the hand-played server ---- */

/* The harness client's configuration; with keep, it keeps the table values (keep_table_values), with the level
   arena's default budget, which counts them. */
static void hand_config(bool keep)
{
	ch_config(&g_h);
	kpnp_test_alloc_init(&g_hand_alloc, 0u, 0u);
	g_h.cfg.alloc = &g_hand_alloc.port;
	if (keep) {
		g_h.cfg.keep_table_values = 1u;
		g_h.cfg.level_arena_budget = 0u;
	}
}

static void hand_create(void)
{
	TEST_ASSERT(ch_create(&g_h) == KPNP_OK);
	TEST_ASSERT(ch_connected(&g_h) == KPNP_OK);
}

/* A connected client; with keep, one that keeps the table values. */
static void hand_open(bool keep)
{
	hand_config(keep);
	hand_create();
}

static void hand_close(void)
{
	TEST_CHECK(ch_destroy(&g_h));
	TEST_CHECK(kpnp_test_alloc_clean(&g_hand_alloc) && kpnp_test_alloc_drain(&g_hand_alloc) == 0u);
}

/* The server's PARAM with a rate and a "snap_usec", on stream 0. */
static kpnp_result send_param(ch *h, uint64_t rate, uint64_t snap_usec)
{
	uint8_t body[32];
	size_t n = 0u;
	kpnp_param m;

	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	m.present = kpnp_pid_bit(KPNP_PID_RATE) | kpnp_pid_bit(KPNP_PID_SNAP_USEC);
	m.rate = kpnp_rate_of(rate);
	m.snap_usec = snap_usec;
	if (kpnp_param_write(&m, KPNP_FROM_SERVER, kpnp_mspan_of(body, sizeof body), &n) != KPNP_OK) {
		return KPNP_E_INVALID;
	}
	return ch_send(h, KPNP_MSG_PARAM, body, n);
}

/* A datagram with the direct message LEGACY, a PARAM on stream 0, and a LEGACY again, in that order. */
static kpnp_result send_mixed(ch *h)
{
	uint8_t body[32];
	uint8_t framed[64];
	size_t n = 0u;
	size_t len;
	kpnp_param m;
	kpnp_dg g;

	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	m.present = kpnp_pid_bit(KPNP_PID_RATE);
	m.rate = kpnp_rate_of(30000u);
	if (kpnp_param_write(&m, KPNP_FROM_SERVER, kpnp_mspan_of(body, sizeof body), &n) != KPNP_OK) {
		return KPNP_E_INVALID;
	}
	len = kpnp_dg_frame(framed, KPNP_MSG_PARAM, body, n);
	kpnp_dg_start(&g, h->cid, h->seq++);
	kpnp_dg_msg(&g, KPNP_MSG_LEGACY, LEGACY_BODY, 2u);
	kpnp_dg_stream(&g, 0u, h->off, framed, len);
	h->off += len;
	kpnp_dg_msg(&g, KPNP_MSG_LEGACY, LEGACY_BODY, 2u);
	return ch_dgram(h, kpnp_dg_span(&g));
}

/* A datagram of padding alone: it holds no message to hand up. */
static kpnp_result send_pad(ch *h)
{
	kpnp_dg g;

	kpnp_dg_start(&g, h->cid, h->seq++);
	kpnp_dg_msg(&g, KPNP_MSG_PAD, "pad", 3u);
	return ch_dgram(h, kpnp_dg_span(&g));
}

/* The client polled at the harness time, so that its own time is that. */
static void poll_now(ch *h)
{
	sh_out o;

	(void)ch_poll(h, &o);
}

/* ---- the start ---- */

/* 13: a recording started at the connection's start holds the signature, the two HELLO bodies and, after them, the
   server's PARAM it holds; then each datagram's messages as they come, in a record each, with the time since the
   record before, 0 in the first; the end of the recording is the record of kind 5. The first record of the start has
   the time 0, and the first of the datagrams the time since the start. */
static void from_the_connections_start(void)
{
	static const uint64_t param[] = {KPNP_MSG_PARAM};
	static const uint64_t level[] = {KPNP_MSG_LEVEL};
	static const uint64_t cls[] = {KPNP_MSG_CLASSDEF};
	static const uint64_t ready[] = {KPNP_MSG_READY};
	kpnp_hello hello;
	kpnp_param m;
	kpnp_demo_record r;

	hand_open(false); /* no table values kept: a recording starts before the first LEVEL */
	TEST_ASSERT(send_param(&g_h, 20000u, 100000u) == KPNP_OK);
	TEST_CHECK(!kpnp_session_snap_rx_nobase_wanted(g_h.c->conn.sess));
	TEST_ASSERT(kpnp_client_demo_start(g_h.c, 0u, g_h.now) == KPNP_OK);
	TEST_CHECK(!kpnp_session_snap_rx_nobase_wanted(g_h.c->conn.sess)); /* no level: the first SNAP has no base */
	ch_at(&g_h, 5000u);
	TEST_ASSERT(ch_signon(&g_h, 1u) == KPNP_OK);
	ch_at(&g_h, 2000u);
	poll_now(&g_h);
	TEST_ASSERT(kpnp_client_demo_stop(g_h.c) == KPNP_OK);
	TEST_CHECK(take_all(g_h.c) == KPNP_EMPTY);
	TEST_CHECK(kpnp_test_demo_count(file_span()) == 8u);
	check_record(0u, 1u, 0u, NULL, 0u);
	check_record(1u, 2u, 0u, NULL, 0u);
	check_record(2u, 3u, 0u, param, 1u);
	check_record(3u, 3u, 5000u, level, 1u);
	check_record(4u, 3u, 0u, cls, 1u);
	check_record(5u, 3u, 0u, cls, 1u);
	check_record(6u, 3u, 0u, ready, 1u);
	check_record(7u, KPNP_DEMO_KIND_END, 2000u, NULL, 0u);
	r = rec_at(0u);
	memset(&hello, 0, sizeof hello);
	hello.size = (uint32_t)sizeof hello;
	TEST_CHECK(r.body.n == g_h.c->hellos.own_n && memcmp(r.body.p, g_h.c->hellos.own, r.body.n) == 0);
	TEST_CHECK(kpnp_hello_read(r.body, KPNP_FROM_CLIENT, &hello) == KPNP_OK && hello.mtu == g_h.lim.mtu);
	r = rec_at(1u);
	TEST_CHECK(kpnp_hello_read(r.body, KPNP_FROM_SERVER, &hello) == KPNP_OK && hello.offered_count == 1u &&
	           hello.offered[0].v == 1u);
	r = rec_at(2u);
	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	{
		kpnp_test_msg msg;

		TEST_ASSERT(kpnp_test_demo_msgs_of(&r, MAX_MESSAGE, &msg, 1u) == 1u);
		TEST_CHECK(kpnp_param_read(msg.body, KPNP_FROM_SERVER, &m) == KPNP_OK && m.rate.v == 20000u &&
		           m.snap_usec == 100000u);
		TEST_CHECK(m.present == (kpnp_pid_bit(KPNP_PID_RATE) | kpnp_pid_bit(KPNP_PID_SNAP_USEC)));
	}
	hand_close();
}

/* 13: the PARAM a recorder writes itself holds the server's "rate" as sent, also below the floor of 2500 that a
   reader applies (4.5). */
static void own_param_rate_as_sent(void)
{
	static const uint64_t param[] = {KPNP_MSG_PARAM};
	kpnp_test_msg msg;
	kpnp_param m;
	kpnp_demo_record r;

	hand_open(false);
	TEST_ASSERT(send_param(&g_h, 1000u, 100000u) == KPNP_OK);
	TEST_ASSERT(kpnp_client_demo_start(g_h.c, 0u, g_h.now) == KPNP_OK);
	TEST_ASSERT(kpnp_client_demo_stop(g_h.c) == KPNP_OK);
	TEST_CHECK(take_all(g_h.c) == KPNP_EMPTY);
	check_record(2u, 3u, 0u, param, 1u);
	r = rec_at(2u);
	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	TEST_ASSERT(kpnp_test_demo_msgs_of(&r, MAX_MESSAGE, &msg, 1u) == 1u);
	TEST_ASSERT(kpnp_param_read(msg.body, KPNP_FROM_SERVER, &m) == KPNP_OK);
	TEST_CHECK_(m.rate.v == 1000u, "rate %u, not 1000 as sent", (unsigned)m.rate.v);
	TEST_CHECK(m.snap_usec == 100000u);
	hand_close();
}

/* ---- a level of the test's own ---- */

#define BLOB_MAX 1100u /* the most bytes of the blob class's field */
#define TABLE_LEN 1024u

static kpnp_name name_of(const char *t)
{
	kpnp_name n;

	memset(&n, 0, sizeof n);
	n.len = (uint8_t)strlen(t);
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): a counted text, its length beside it, no zero needed */
	memcpy(n.text, t, n.len);
	return n;
}

/* TABLEDEF of table id with entries entries of up to length bytes. */
static kpnp_result send_tabledef_of(uint32_t id, uint64_t entries, uint64_t length)
{
	uint8_t body[64];
	size_t n = 0u;
	kpnp_tabledef t;

	memset(&t, 0, sizeof t);
	t.size = (uint32_t)sizeof t;
	t.id = kpnp_table_id_of(id);
	t.entries = entries;
	t.length = length;
	t.name = name_of("TST_tab");
	TEST_ASSERT(kpnp_tabledef_write(&t, kpnp_mspan_of(body, sizeof body), &n) == KPNP_OK);
	return ch_send(&g_h, KPNP_MSG_TABLEDEF, body, n);
}

/* TABLEDEF of table id with entries entries of up to TABLE_LEN bytes. */
static kpnp_result send_tabledef(uint32_t id, uint64_t entries)
{
	return send_tabledef_of(id, entries, TABLE_LEN);
}

/* TABLESET of entry index of table id: n bytes of c. */
static kpnp_result send_tableset(uint32_t id, uint64_t index, char c, size_t n)
{
	static char value[TABLE_LEN];
	uint8_t body[TABLE_LEN + 32u];
	size_t len = 0u;
	kpnp_tableset m;

	TEST_ASSERT(n <= sizeof value);
	memset(value, c, n);
	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	m.table = kpnp_table_id_of(id);
	m.index = index;
	m.value = kpnp_span_of(value, n);
	TEST_ASSERT(kpnp_tableset_write(&m, kpnp_mspan_of(body, sizeof body), &len) == KPNP_OK);
	return ch_send(&g_h, KPNP_MSG_TABLESET, body, len);
}

/* The class the client compiled with number id. */
static const kpnp_class *client_class(uint32_t id)
{
	const kpnp_class *c = kpnp_schema_class(kpnp_session_decl_schema(g_h.c->conn.sess), kpnp_class_id_of(id));

	TEST_ASSERT(c != NULL);
	return c;
}

/* BASELINE of entity e, of the blob class with n bytes in its field. */
static kpnp_result send_baseline(uint32_t e, size_t n)
{
	static uint8_t blob[BLOB_MAX];
	uint8_t body[BLOB_MAX + 64u];
	size_t len = 0u;
	kpnp_wval row[1];
	kpnp_record rec;

	memset(blob, 'b', sizeof blob);
	memset(row, 0, sizeof row);
	row[0].bytes = kpnp_span_of(blob, n);
	memset(&rec, 0, sizeof rec);
	rec.size = (uint32_t)sizeof rec;
	rec.shape = KPNP_SHAPE_BASELINE;
	rec.entity = kpnp_entity_of(e);
	rec.class_id = kpnp_class_id_of(3u);
	TEST_ASSERT(kpnp_record_diff(&rec, client_class(3u), NULL, row, &rec.head) == KPNP_OK);
	TEST_ASSERT(kpnp_baseline_write(&rec, client_class(3u), row, kpnp_mspan_of(body, sizeof body), &len) == KPNP_OK);
	return ch_send(&g_h, KPNP_MSG_BASELINE, body, len);
}

/* LEVEL serial, table 1 of entries entries (none for 0), and the classes: the player (1), the input (2) and the blob
   class (3, an entity class whose one field holds up to BLOB_MAX bytes); READY when ready. The events are taken. */
static void level_of_blobs(uint64_t serial, uint64_t entries, bool ready)
{
	kpnp_fielddef f;

	memset(&f, 0, sizeof f);
	f.size = (uint32_t)sizeof f;
	f.form = 2u;
	f.param = BLOB_MAX;
	f.name = name_of("TST_b");
	TEST_ASSERT(ch_send_level(&g_h, serial, "main", "m1", "Level") == KPNP_OK);
	if (entries != 0u) {
		TEST_ASSERT(send_tabledef(1u, entries) == KPNP_OK);
	}
	TEST_ASSERT(ch_send_class(&g_h, 1u, KPNP_KIND_PLAYER, "kp.player", NULL, 0u) == KPNP_OK);
	TEST_ASSERT(ch_send_class(&g_h, 2u, KPNP_KIND_INPUT, "kp.input", NULL, 0u) == KPNP_OK);
	TEST_ASSERT(ch_send_class(&g_h, 3u, KPNP_KIND_ENTITY, "TST_blob", &f, 1u) == KPNP_OK);
	if (ready) {
		TEST_ASSERT(ch_send_ready(&g_h, serial) == KPNP_OK);
	}
	(void)ch_drain(&g_h, 0u);
}

/* ---- SNAPs written here ---- */

/* One SNAP part of level serial: snapshot number on the one base_back before it (0: none), part, last; part 0
   holds the player record (class 1, from zero); a part with blob_entity holds that entity of the blob class too,
   with blob_n bytes. */
typedef struct part_in {
	uint64_t serial;
	uint64_t number;
	uint64_t base_back;
	uint64_t part;
	bool last;
	uint32_t blob_entity;
	size_t blob_n;
} part_in;

/* Part `part` of snapshot number of level 1 with no base. */
static void part_of(part_in *p, uint64_t number, uint64_t part, bool last)
{
	memset(p, 0, sizeof *p);
	p->serial = 1u;
	p->number = number;
	p->part = part;
	p->last = last;
}

/* A record from zero of entity e (0: the player) of class cls, whose row is row. */
static void rec_from_zero(uint32_t e, uint32_t cls, const kpnp_wval *row, kpnp_record *rec)
{
	kpnp_bits head;

	memset(rec, 0, sizeof *rec);
	rec->size = (uint32_t)sizeof *rec;
	rec->shape = e == 0u ? KPNP_SHAPE_PLAYER : KPNP_SHAPE_ENTITY;
	rec->entity = kpnp_entity_of(e);
	rec->class_id = kpnp_class_id_of(cls);
	rec->ref = 2u * cls;
	kpnp_bits_set(&rec->head, 1u);
	memset(&head, 0, sizeof head);
	TEST_ASSERT(kpnp_record_diff(rec, client_class(cls), NULL, row, &head) == KPNP_OK);
	kpnp_bits_set(&head, 1u);
	rec->head = head;
}

static uint8_t g_snap_body[BLOB_MAX + 128u];

/* The body of part p in g_snap_body; its length. */
static size_t write_part(const part_in *p)
{
	static uint8_t blob[BLOB_MAX];
	kpnp_body_writer bw;
	kpnp_snap_head h;
	kpnp_record rec;
	kpnp_wval row[1];

	memset(&h, 0, sizeof h);
	h.size = (uint32_t)sizeof h;
	h.level = kpnp_level_serial_of(p->serial);
	h.number = kpnp_snap_num_of(p->number);
	h.base_back = kpnp_snap_num_of(p->base_back);
	h.tick = kpnp_tick_of(40u + p->number);
	h.pf = p->part << 1;
	memset(&bw, 0, sizeof bw);
	bw.size = (uint32_t)sizeof bw;
	TEST_ASSERT(kpnp_body_writer_init(&bw, kpnp_mspan_of(g_snap_body, sizeof g_snap_body)) == KPNP_OK);
	TEST_ASSERT(kpnp_snap_write_head(&bw, &h) == KPNP_OK);
	memset(row, 0, sizeof row);
	if (p->part == 0u) {
		rec_from_zero(0u, 1u, row, &rec);
		TEST_ASSERT(kpnp_snap_write_player(&bw, &rec, client_class(1u), NULL, row) == KPNP_OK);
		TEST_ASSERT(kpnp_snap_write_vis(&bw, kpnp_span_of(NULL, 0u)) == KPNP_OK);
	}
	if (p->blob_entity != 0u) {
		memset(blob, 'a' + (int)(p->blob_entity % 26u), p->blob_n);
		row[0].bytes = kpnp_span_of(blob, p->blob_n);
		rec_from_zero(p->blob_entity, 3u, row, &rec);
		TEST_ASSERT(kpnp_body_write_record(&bw, &rec, client_class(3u), NULL, row) == KPNP_OK);
	}
	if (p->last) {
		TEST_ASSERT(kpnp_snap_mark_last(&bw) == KPNP_OK);
	}
	return bw.len;
}

/* Part p alone in the played server's next datagram; the client's result. */
static kpnp_result send_part(const part_in *p)
{
	static kpnp_dg g;
	size_t len = write_part(p);

	kpnp_dg_start(&g, g_h.cid, g_h.seq++);
	kpnp_dg_msg(&g, KPNP_MSG_SNAP, g_snap_body, len);
	return ch_dgram(&g_h, kpnp_dg_span(&g));
}

/* Part p sent, and what the client's session did with it. */
static kpnp_session_snap_did sent(uint64_t serial, uint64_t number, uint64_t base_back, uint64_t part, bool last)
{
	part_in p;

	part_of(&p, number, part, last);
	p.serial = serial;
	p.base_back = base_back;
	TEST_ASSERT(send_part(&p) == KPNP_OK);
	(void)ch_drain(&g_h, 0u);
	return kpnp_session_snap_rx_did(g_h.c->conn.sess);
}

/* ---- the start in a level ---- */

/* 13: a recording started in the middle of a level writes the level as the client holds it, in one record at the
   time 0: the LEVEL, the TABLEDEF, the classes, the TABLESETs with the values as they are at that moment (an entry
   set twice gives its latest value, one set empty none), the BASELINE, READY and the server's PARAM; then the client
   waits for a snapshot with no base (8.3). */
static void mid_level_start_set(void)
{
	static const uint64_t want[] = {KPNP_MSG_LEVEL,    KPNP_MSG_TABLEDEF, KPNP_MSG_CLASSDEF, KPNP_MSG_CLASSDEF,
	                                KPNP_MSG_CLASSDEF, KPNP_MSG_TABLESET, KPNP_MSG_TABLESET, KPNP_MSG_BASELINE,
	                                KPNP_MSG_READY,    KPNP_MSG_PARAM};
	kpnp_test_msg m[MSGS_MAX];
	kpnp_demo_record r;
	kpnp_tableset v;
	size_t n;

	hand_open(true);
	level_of_blobs(1u, 8u, false);
	TEST_ASSERT(send_tableset(1u, 2u, 'x', 3u) == KPNP_OK);
	TEST_ASSERT(send_tableset(1u, 2u, 'y', 5u) == KPNP_OK); /* the latest value */
	TEST_ASSERT(send_tableset(1u, 4u, 'z', 9u) == KPNP_OK);
	TEST_ASSERT(send_tableset(1u, 6u, 'w', 2u) == KPNP_OK);
	TEST_ASSERT(send_tableset(1u, 6u, 'w', 0u) == KPNP_OK); /* emptied: not written */
	TEST_ASSERT(send_baseline(5u, 7u) == KPNP_OK);
	TEST_ASSERT(ch_send_ready(&g_h, 1u) == KPNP_OK);
	TEST_ASSERT(send_param(&g_h, 20000u, 100000u) == KPNP_OK);
	(void)ch_drain(&g_h, 0u);
	TEST_ASSERT(kpnp_client_demo_start(g_h.c, 0u, g_h.now) == KPNP_OK);
	TEST_CHECK(kpnp_session_snap_rx_nobase_wanted(g_h.c->conn.sess));
	TEST_CHECK(kpnp_client_demo_stop(g_h.c) == KPNP_OK);
	TEST_CHECK(take_all(g_h.c) == KPNP_EMPTY);
	n = kpnp_test_demo_count(file_span());
	TEST_CHECK(n == 4u);
	check_record(0u, 1u, 0u, NULL, 0u);
	check_record(1u, 2u, 0u, NULL, 0u);
	check_record(2u, 3u, 0u, want, sizeof want / sizeof want[0]);
	check_record(3u, KPNP_DEMO_KIND_END, 0u, NULL, 0u);
	r = rec_at(2u);
	TEST_ASSERT(kpnp_test_demo_msgs_of(&r, MAX_MESSAGE, m, MSGS_MAX) == sizeof want / sizeof want[0]);
	memset(&v, 0, sizeof v);
	v.size = (uint32_t)sizeof v;
	TEST_CHECK(kpnp_tableset_read(m[5].body, kpnp_session_decl_tables(g_h.c->conn.sess), &v) == KPNP_OK &&
	           v.index == 2u && v.value.n == 5u && memcmp(v.value.p, "yyyyy", 5u) == 0);
	TEST_CHECK(kpnp_tableset_read(m[6].body, kpnp_session_decl_tables(g_h.c->conn.sess), &v) == KPNP_OK &&
	           v.index == 4u && v.value.n == 9u && v.value.p[0] == 'z');
	hand_close();
}

/* 13: a recording started while the level is declared, before READY, writes what the client holds, without READY. */
static void start_while_declaring(void)
{
	static const uint64_t want[] = {KPNP_MSG_LEVEL, KPNP_MSG_CLASSDEF, KPNP_MSG_CLASSDEF, KPNP_MSG_CLASSDEF};
	static const uint64_t ready[] = {KPNP_MSG_READY};

	hand_open(true);
	level_of_blobs(1u, 0u, false);
	TEST_ASSERT(kpnp_client_demo_start(g_h.c, 0u, g_h.now) == KPNP_OK);
	TEST_ASSERT(ch_send_ready(&g_h, 1u) == KPNP_OK);
	TEST_ASSERT(kpnp_client_demo_stop(g_h.c) == KPNP_OK);
	TEST_CHECK(take_all(g_h.c) == KPNP_EMPTY);
	TEST_CHECK(kpnp_test_demo_count(file_span()) == 5u);
	check_record(2u, 3u, 0u, want, sizeof want / sizeof want[0]);
	check_record(3u, 3u, 0u, ready, 1u); /* READY as it came */
	hand_close();
}

/* kpnp/kpnp.h: a client that keeps no table values cannot start a recording in a level (KPNP_E_STATE: nothing
   changes, no snapshot is asked for); it records from before its first LEVEL. */
static void no_kept_values_no_start_in_a_level(void)
{
	size_t n = 0u;

	hand_open(false);
	TEST_ASSERT(ch_signon(&g_h, 1u) == KPNP_OK);
	TEST_CHECK(kpnp_client_demo_start(g_h.c, 0u, g_h.now) == KPNP_E_STATE);
	TEST_CHECK(!kpnp_session_snap_rx_nobase_wanted(g_h.c->conn.sess));
	TEST_CHECK(kpnp_client_demo_take(g_h.c, kpnp_mspan_of(g_chunk, sizeof g_chunk), &n) == KPNP_E_STATE && n == 0u);
	TEST_CHECK(g_h.c->values_budget == 0u);
	hand_close();
}

/* kpnp/kpnp.h: the table values a client keeps have room of their own in the level arena: the default budget grows
   by it, and a non-zero budget below the floor and that room is refused. With the budget at that floor, a level
   whose entries grow step by step until their values fill max_table_bytes, after the level's first snapshot, takes
   every TABLESET and still holds its snapshots, and the arena the values took stays within their room. */
static void kept_values_within_their_room(void)
{
	size_t room;
	size_t floor;
	uint64_t e;
	size_t len;
	part_in p;

	hand_config(true);
	room = kpnp_endpump_values_budget(&g_h.lim);
	floor = (size_t)(g_h.lim.max_table_bytes + g_h.lim.max_manifest) + kpnp_endpump_pool_room(&g_h.lim);
	TEST_CHECK(room >= 4u * (size_t)g_h.lim.max_table_bytes);
	g_h.cfg.level_arena_budget = floor + room - 1u;
	TEST_CHECK(ch_create(&g_h) == KPNP_E_INVALID);
	g_h.cfg.level_arena_budget = floor + room;
	hand_create();
	TEST_CHECK(g_h.c->values_budget == room && g_h.c->level_budget == floor + room);
	level_of_blobs(1u, g_h.lim.max_table_bytes / TABLE_LEN, true);
	part_of(&p, 1u, 0u, true);
	TEST_ASSERT(send_part(&p) == KPNP_OK);
	for (len = 1u; len <= TABLE_LEN; len *= 2u) {
		for (e = 0u; e < g_h.lim.max_table_bytes / TABLE_LEN; e++) {
			TEST_ASSERT_(send_tableset(1u, e, 'v', len) == KPNP_OK, "entry %u at %u bytes", (unsigned)e,
			             (unsigned)len);
			(void)ch_drain(&g_h, 0u);
		}
	}
	TEST_CHECK(kpnp_schema_value_bytes(kpnp_session_decl_schema(g_h.c->conn.sess)) == g_h.lim.max_table_bytes);
	TEST_CHECK(kpnp_schema_values_held(kpnp_session_decl_schema(g_h.c->conn.sess)) > g_h.lim.max_table_bytes);
	TEST_CHECK(kpnp_schema_values_held(kpnp_session_decl_schema(g_h.c->conn.sess)) <= room);
	part_of(&p, 2u, 0u, true);
	TEST_ASSERT(send_part(&p) == KPNP_OK);
	TEST_CHECK(kpnp_session_snap_rx_did(g_h.c->conn.sess) == KPNP_SESSION_SNAP_COMPLETE);
	TEST_CHECK(ch_drain(&g_h, KPNP_CEV_CLOSED) == 0u);
	hand_close();
}

/* A MANIFEST of 40 entries whose body is exactly `size` bytes (its count and each entry's path length, size, hash and
   flags counted), into body; its length. The paths are a000 and so on, one a little longer than the rest. */
static size_t manifest_body(uint8_t *body, size_t cap, size_t size)
{
	kpnp_manifest_item it[40];
	size_t extra = size - 1u - 40u * 35u; /* the bytes the paths take */
	size_t n = 0u;
	size_t i;

	memset(it, 0, sizeof it);
	for (i = 0u; i < 40u; i++) {
		size_t len = extra / 40u + (i == 39u ? extra % 40u : 0u);

		it[i].size = (uint32_t)sizeof it[i];
		it[i].file_size = i + 1u; /* one byte as a varint */
		it[i].hash.b[0] = (uint8_t)(i + 1u);
		it[i].path.len = (uint8_t)len;
		memset(it[i].path.text, 'x', len);
		it[i].path.text[0] = 'a';
		it[i].path.text[1] = (char)('0' + i / 10u);
		it[i].path.text[2] = (char)('0' + i % 10u);
	}
	TEST_ASSERT(kpnp_manifest_write(it, 40u, kpnp_mspan_of(body, cap), &n) == KPNP_OK);
	return n;
}

/* The framed message of type with body as bytes of stream 0, a datagram of up to 900 bytes of them at a time. */
static void send_stream(ch *h, uint64_t type, const uint8_t *body, size_t n)
{
	static uint8_t framed[8192];
	size_t len = kpnp_dg_frame(framed, type, body, n);
	size_t at = 0u;

	TEST_ASSERT(len <= sizeof framed);
	while (at < len) {
		size_t piece = len - at < 900u ? len - at : 900u;
		kpnp_dg g;

		kpnp_dg_start(&g, h->cid, h->seq++);
		kpnp_dg_stream(&g, 0u, h->off, framed + at, piece);
		h->off += piece;
		at += piece;
		TEST_ASSERT(ch_dgram(h, kpnp_dg_span(&g)) == KPNP_OK);
	}
}

/* 12.1, 13: a manifest the client accepted at exactly its max_manifest is written by the start set, whole: the writer
   counts the count of its body as the client did. The recorded body is the one the server sent. */
static void start_mid_level_full_manifest(void)
{
	static const uint64_t want[] = {KPNP_MSG_LEVEL, KPNP_MSG_MANIFEST, KPNP_MSG_CLASSDEF, KPNP_MSG_CLASSDEF,
	                                KPNP_MSG_READY};
	static uint8_t body[8192];
	kpnp_test_msg m[MSGS_MAX];
	kpnp_demo_record r;
	size_t n;

	hand_open(true);
	n = manifest_body(body, sizeof body, (size_t)g_h.lim.max_manifest);
	TEST_ASSERT(n == g_h.lim.max_manifest);
	TEST_ASSERT(ch_send_level(&g_h, 1u, "main", "m1", "Level") == KPNP_OK);
	send_stream(&g_h, KPNP_MSG_MANIFEST, body, n);
	(void)ch_drain(&g_h, 0u); /* the entries' events: the ring holds them until they are taken */
	TEST_ASSERT(ch_send_class(&g_h, 1u, KPNP_KIND_PLAYER, "kp.player", NULL, 0u) == KPNP_OK);
	TEST_ASSERT(ch_send_class(&g_h, 2u, KPNP_KIND_INPUT, "kp.input", NULL, 0u) == KPNP_OK);
	TEST_ASSERT(ch_send_ready(&g_h, 1u) == KPNP_OK);
	TEST_ASSERT(kpnp_client_demo_start(g_h.c, 0u, g_h.now) == KPNP_OK);
	TEST_ASSERT(kpnp_client_demo_stop(g_h.c) == KPNP_OK);
	TEST_CHECK(take_all(g_h.c) == KPNP_EMPTY);
	check_record(2u, 3u, 0u, want, 5u);
	r = rec_at(2u);
	TEST_ASSERT(kpnp_test_demo_msgs_of(&r, MAX_MESSAGE, m, MSGS_MAX) == 5u);
	{
		size_t d = 0u;

		while (d < n && d < m[1].body.n && m[1].body.p[d] == body[d]) {
			d++;
		}
		TEST_CHECK_(m[1].body.n == n && d == n, "recorded %u bytes, sent %u, differ at %u", (unsigned)m[1].body.n,
		            (unsigned)n, (unsigned)d);
	}
	hand_close();
}

/* ---- the datagrams ---- */

/* 13: the messages of a datagram are written in the order they were read, a record of kind 4 for each run of direct
   messages and one of kind 3 for each run of stream 0 messages, each after the first with the time 0; a datagram that
   leaves no message makes no record; and the call that ends a datagram, made twice or with nothing waiting, writes
   nothing more. */
static void datagram_in_read_order(void)
{
	static const uint64_t legacy[] = {KPNP_MSG_LEGACY};
	static const uint64_t param[] = {KPNP_MSG_PARAM};

	hand_open(true);
	TEST_ASSERT(ch_signon(&g_h, 1u) == KPNP_OK);
	kpnp_cli_demo_tap(g_h.c, NULL, KPNP_OK, g_h.now); /* no recording: nothing to do */
	TEST_ASSERT(kpnp_client_demo_start(g_h.c, 0u, g_h.now) == KPNP_OK);
	ch_at(&g_h, 1000u);
	TEST_ASSERT(send_mixed(&g_h) == KPNP_OK);
	kpnp_cli_demo_tap(g_h.c, NULL, KPNP_OK, g_h.now); /* the end of the datagram, called again */
	kpnp_cli_demo_tap(g_h.c, NULL, KPNP_OK, g_h.now);
	ch_at(&g_h, 500u);
	TEST_ASSERT(send_pad(&g_h) == KPNP_OK);
	ch_at(&g_h, 700u);
	TEST_ASSERT(send_mixed(&g_h) == KPNP_OK);
	poll_now(&g_h);
	TEST_ASSERT(kpnp_client_demo_stop(g_h.c) == KPNP_OK);
	TEST_CHECK(take_all(g_h.c) == KPNP_EMPTY);
	TEST_CHECK(kpnp_test_demo_count(file_span()) == 10u);
	check_record(3u, 4u, 1000u, legacy, 1u);
	check_record(4u, 3u, 0u, param, 1u);
	check_record(5u, 4u, 0u, legacy, 1u);
	check_record(6u, 4u, 1200u, legacy, 1u); /* the padding made no record: its time goes to the next */
	check_record(7u, 3u, 0u, param, 1u);
	check_record(8u, 4u, 0u, legacy, 1u);
	check_record(9u, KPNP_DEMO_KIND_END, 0u, NULL, 0u);
	hand_close();
}

/* ---- the pump's tap ---- */

typedef struct tap_log {
	size_t calls;
	size_t ends;                 /* the calls with no message */
	kpnp_result r[8];
	uint64_t type[8];
	size_t ring[8];              /* the entries in the client's ring at each call */
	bool level[8];               /* the session held a level at each call */
	kpnp_client *c;
} tap_log;

static tap_log g_tap;

static void log_tap(void *owner, const kpnp_delivery_msg *m, kpnp_result r, kpnp_time_us now)
{
	tap_log *t = &g_tap;
	size_t i = t->calls < 8u ? t->calls : 7u;

	(void)owner;
	(void)now;
	t->calls++;
	if (m == NULL) {
		t->ends++;
		t->type[i] = 0u;
		return;
	}
	t->r[i] = r;
	t->type[i] = m->type.v;
	t->ring[i] = t->c->ring.n;
	t->level[i] = kpnp_session_level_current(t->c->conn.sess) != NULL;
}

/* The pump of the client with the test's tap in place of the recorder's. */
static kpnp_endsink test_sink(kpnp_client *c)
{
	memset(&g_tap, 0, sizeof g_tap);
	g_tap.c = c;
	return (kpnp_endsink){.f = kpnp_cli_sink, .owner = c, .ring = &c->ring, .store = &c->store, .tap = log_tap};
}

/* A LEVEL as the next of the connection, handed to kpnp_endpump_give. */
static kpnp_delivery_msg level_msg(uint64_t serial, uint8_t *body, size_t cap, uint64_t seq)
{
	kpnp_level m;
	kpnp_delivery_msg d;
	size_t n = 0u;

	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	m.serial = kpnp_level_serial_of(serial);
	m.tick_usec = 100000u;
	m.player = kpnp_entity_of(1u);
	m.map = kpnp_span_of("m1", 2u);
	m.title = kpnp_span_of("t", 1u);
	m.move_id = kpnp_span_of("pm", 2u);
	m.game.len = 4u;
	memcpy(m.game.text, "main", 4u);
	m.movement.len = 8u;
	memcpy(m.movement.text, "kp.pmove", 8u);
	TEST_ASSERT(kpnp_level_write(&m, kpnp_mspan_of(body, cap), &n) == KPNP_OK);
	memset(&d, 0, sizeof d);
	d.type = kpnp_msg_type_of(KPNP_MSG_LEVEL);
	d.place = KPNP_PLACE_S0;
	d.stream = kpnp_stream_id_of(0u);
	d.body = kpnp_span_of(body, n);
	d.seq = kpnp_seq_of(seq);
	return d;
}

/* 13: the tap sees a message after the session read it (the level is there) and before the pump drains it (the
   ring has not its event yet), with the session's result, a refusal included; and after the last message of a
   datagram it is called with no message, once for each time the pump finds nothing more to hand up. */
static void tap_order_and_end(void)
{
	uint8_t body[256];
	kpnp_dg g;
	kpnp_endsink k;
	kpnp_delivery_msg m;
	size_t before;

	hand_open(true);
	k = test_sink(g_h.c);
	before = g_h.c->ring.n;
	m = level_msg(1u, body, sizeof body, 65536u);
	TEST_CHECK(kpnp_endpump_give(&g_h.c->conn, &m, g_h.now, &k) == KPNP_OK);
	TEST_ASSERT(g_tap.calls == 1u && g_tap.ends == 0u);
	TEST_CHECK(g_tap.type[0] == KPNP_MSG_LEVEL && g_tap.r[0] == KPNP_OK && g_tap.level[0]);
	TEST_CHECK(g_tap.ring[0] == before);       /* before the drain */
	TEST_CHECK(g_h.c->ring.n > before);        /* the drain gave the event */
	/* a datagram of two direct messages, then the pump's feed: each message tapped, then the end, once per feed */
	k = test_sink(g_h.c);
	kpnp_dg_start(&g, g_h.cid, g_h.seq++);
	kpnp_dg_msg(&g, KPNP_MSG_LEGACY, LEGACY_BODY, 2u);
	kpnp_dg_msg(&g, KPNP_MSG_LEGACY, LEGACY_BODY, 2u);
	TEST_ASSERT(kpnp_delivery_datagram(g_h.c->conn.d, kpnp_dg_span(&g), g_h.now) == KPNP_OK);
	TEST_CHECK(kpnp_endpump_feed(&g_h.c->conn, g_h.now, &k) == KPNP_OK);
	TEST_CHECK(g_tap.calls == 3u && g_tap.ends == 1u && g_tap.type[0] == KPNP_MSG_LEGACY &&
	           g_tap.type[1] == KPNP_MSG_LEGACY && g_tap.type[2] == 0u);
	TEST_CHECK(kpnp_endpump_feed(&g_h.c->conn, g_h.now, &k) == KPNP_OK);
	TEST_CHECK(g_tap.calls == 4u && g_tap.ends == 2u); /* nothing waits: the end again, no message */
	/* a message the session refuses (a LEVEL that is not the next) is tapped with its result */
	k = test_sink(g_h.c);
	m = level_msg(5u, body, sizeof body, 65537u);
	TEST_CHECK(kpnp_endpump_give(&g_h.c->conn, &m, g_h.now, &k) == KPNP_E_PROTOCOL);
	TEST_CHECK(g_tap.calls == 1u && g_tap.r[0] == KPNP_E_PROTOCOL && g_tap.type[0] == KPNP_MSG_LEVEL);
	hand_close();
}

/* ---- take and the ends ---- */

/* 13: take gives whole records, the signature with the first; one that does not fit is KPNP_E_BUFFER with the room
   it needs, and the bytes are kept; every piece put together is the file take_all gives; and after the end, nothing
   more (KPNP_EMPTY). */
static void take_in_pieces(void)
{
	uint8_t piece[8];
	uint8_t one[512];
	size_t need = 0u;
	size_t n = 0u;
	size_t total = 0u;
	kpnp_result r;

	hand_open(true);
	TEST_ASSERT(ch_signon(&g_h, 1u) == KPNP_OK);
	TEST_ASSERT(kpnp_client_demo_start(g_h.c, 0u, g_h.now) == KPNP_OK);
	TEST_ASSERT(kpnp_client_demo_stop(g_h.c) == KPNP_OK);
	r = kpnp_client_demo_take(g_h.c, kpnp_mspan_of(piece, sizeof piece), &need);
	TEST_CHECK(r == KPNP_E_BUFFER && need > sizeof piece); /* the signature with the first record */
	r = kpnp_client_demo_take(g_h.c, kpnp_mspan_of(one, need - 1u), &n);
	TEST_CHECK(r == KPNP_E_BUFFER && n == need);
	r = kpnp_client_demo_take(g_h.c, kpnp_mspan_of(one, need), &n);
	TEST_ASSERT(r == KPNP_OK && n == need);
	TEST_CHECK(memcmp(one, "KPNP\r\n\x1a\n", 8u) == 0);
	total += n;
	while ((r = kpnp_client_demo_take(g_h.c, kpnp_mspan_of(one, sizeof one), &n)) == KPNP_OK) {
		TEST_CHECK(n != 0u);
		total += n;
	}
	TEST_CHECK(r == KPNP_EMPTY && n == 0u);
	TEST_CHECK(total > need);
	hand_close();
}

/* 13: start is KPNP_E_STATE while a recording runs and while the bytes of one wait to be taken; it is KPNP_E_NOMEM
   when its budget cannot hold the start, and then nothing changes (no snapshot is asked for, no recording is kept); a
   recording whose budget runs out ends where it is without its record of kind 5, take gives its bytes and then
   KPNP_E_NOMEM once, then KPNP_EMPTY, and the next start is allowed. */
static void budget_and_states(void)
{
	size_t start_bytes;
	kpnp_result r;
	size_t n = 0u;

	hand_open(true);
	TEST_ASSERT(ch_signon(&g_h, 1u) == KPNP_OK);
	TEST_CHECK(kpnp_client_demo_start(g_h.c, 20u, g_h.now) == KPNP_E_NOMEM);
	TEST_CHECK(!kpnp_session_snap_rx_nobase_wanted(g_h.c->conn.sess));
	TEST_CHECK(kpnp_client_demo_take(g_h.c, kpnp_mspan_of(g_chunk, sizeof g_chunk), &n) == KPNP_E_STATE);
	TEST_ASSERT(kpnp_client_demo_start(g_h.c, 0u, g_h.now) == KPNP_OK);
	TEST_CHECK(kpnp_client_demo_start(g_h.c, 0u, g_h.now) == KPNP_E_STATE);
	TEST_ASSERT(kpnp_client_demo_stop(g_h.c) == KPNP_OK);
	TEST_CHECK(kpnp_client_demo_stop(g_h.c) == KPNP_E_STATE);
	TEST_CHECK(kpnp_client_demo_start(g_h.c, 0u, g_h.now) == KPNP_E_STATE); /* its bytes wait */
	TEST_CHECK(take_all(g_h.c) == KPNP_EMPTY);
	start_bytes = g_file_n - 3u; /* without the record of kind 5 */
	/* a budget that holds the start and the room kept for the record of kind 5, and not a datagram more */
	TEST_ASSERT(kpnp_client_demo_start(g_h.c, start_bytes + 2u * 30u + 2u, g_h.now) == KPNP_OK);
	ch_at(&g_h, 1000u);
	TEST_ASSERT(ch_send(&g_h, KPNP_MSG_LEGACY, LEGACY_BODY, 2u) == KPNP_OK);
	r = take_all(g_h.c);
	TEST_CHECK(r == KPNP_E_NOMEM && g_file_n == start_bytes);
	TEST_CHECK(kpnp_client_demo_take(g_h.c, kpnp_mspan_of(g_chunk, sizeof g_chunk), &n) == KPNP_EMPTY);
	TEST_CHECK(kpnp_client_demo_stop(g_h.c) == KPNP_E_STATE);
	TEST_CHECK(kpnp_test_demo_count(file_span()) == 3u);
	TEST_ASSERT(kpnp_client_demo_start(g_h.c, 0u, g_h.now) == KPNP_OK);
	hand_close();
}

/* 13, kpnp/kpnp.h: a budget of 0 takes the default: the client's window and max_message, max_parts datagrams of its
   mtu twice and one datagram of 65535 bytes more, beside the start (the signature, the two HELLO bodies and what the
   client holds). With the harness's limits (window 65536, max_message 65536, mtu 1200, max_parts 32) that is 275,327
   bytes besides the start, which at the connection's start is less than the two HELLO maxima and a few record
   heads. */
static void default_budget_of_the_limits(void)
{
	const size_t beside = 65536u + 65536u + 2u * 32u * (1200u + 30u) + 65535u;
	size_t before;
	size_t block;

	hand_open(false);
	before = g_hand_alloc.live_bytes;
	TEST_ASSERT(kpnp_client_demo_start(g_h.c, 0u, g_h.now) == KPNP_OK);
	block = g_hand_alloc.live_bytes - before;
	TEST_CHECK_(block >= beside && block < beside + 2u * 4096u + 1024u, "the block is %u bytes", (unsigned)block);
	hand_close();
}

/* 13: the connection ends (a CLOSE from the server): the recording ends with its record of kind 5, and take works
   after KPNP_CEV_CLOSED was queued and after it was taken, until destroy; start and stop are KPNP_E_CLOSED. */
static void close_ends_in_order(void)
{
	static const uint64_t legacy[] = {KPNP_MSG_LEGACY};
	size_t n = 0u;

	hand_open(true);
	TEST_ASSERT(ch_signon(&g_h, 1u) == KPNP_OK);
	TEST_ASSERT(kpnp_client_demo_start(g_h.c, 0u, g_h.now) == KPNP_OK);
	ch_at(&g_h, 3000u);
	TEST_ASSERT(ch_send(&g_h, KPNP_MSG_LEGACY, LEGACY_BODY, 2u) == KPNP_OK);
	ch_at(&g_h, 4000u);
	TEST_ASSERT(ch_send_close(&g_h, KPNP_CLOSE_FINISHED, "bye") == KPNP_OK);
	TEST_CHECK(ch_drain(&g_h, KPNP_CEV_CLOSED) == 1u); /* the CLOSED event taken */
	TEST_CHECK(kpnp_client_demo_stop(g_h.c) == KPNP_E_CLOSED);
	TEST_CHECK(kpnp_client_demo_start(g_h.c, 0u, g_h.now) == KPNP_E_CLOSED);
	TEST_CHECK(take_all(g_h.c) == KPNP_EMPTY);
	TEST_CHECK(kpnp_test_demo_count(file_span()) == 5u);
	check_record(3u, 3u, 3000u, legacy, 1u);
	check_record(4u, KPNP_DEMO_KIND_END, 4000u, NULL, 0u);
	TEST_CHECK(kpnp_client_demo_take(g_h.c, kpnp_mspan_of(g_chunk, sizeof g_chunk), &n) == KPNP_EMPTY && n == 0u);
	hand_close();
}

/* ---- the snapshots ---- */

#define TICKS 14u
#define WARM 4u

/* A SNAP message of the file: its snapshot number, the part number, whether it is the last, and its base_back. */
typedef struct snap_at {
	size_t rec;      /* its record */
	size_t count;    /* the messages of that record */
	uint64_t number;
	uint64_t part;
	bool last;
	uint64_t base_back;
	uint64_t time_us;
} snap_at;

#define SNAPS_MAX 512u
static snap_at g_snaps[SNAPS_MAX];
static size_t g_snap_n;

/* Every SNAP of the file's records of kind 4, in order, into g_snaps. */
static void read_snaps(void)
{
	size_t n = kpnp_test_demo_count(file_span());
	size_t i;

	g_snap_n = 0u;
	for (i = 2u; i < n; i++) {
		kpnp_demo_record r = rec_at(i);
		kpnp_test_msg m[MSGS_MAX];
		size_t k;
		size_t count;

		if (r.kind != 4u) {
			continue;
		}
		count = kpnp_test_demo_msgs_of(&r, MAX_MESSAGE, m, MSGS_MAX);
		for (k = 0u; k < count; k++) {
			kpnp_body_iter it;
			kpnp_snap_head h;

			if (m[k].type.v != KPNP_MSG_SNAP) {
				continue;
			}
			memset(&it, 0, sizeof it);
			it.size = (uint32_t)sizeof it;
			memset(&h, 0, sizeof h);
			h.size = (uint32_t)sizeof h;
			TEST_ASSERT(kpnp_snap_begin(&it, &h, m[k].body, KPNP_MAX_PARTS_MAX) == KPNP_OK);
			TEST_ASSERT(g_snap_n < SNAPS_MAX);
			g_snaps[g_snap_n].rec = i;
			g_snaps[g_snap_n].count = count;
			g_snaps[g_snap_n].number = h.number.v;
			g_snaps[g_snap_n].part = h.pf >> 1;
			g_snaps[g_snap_n].last = (h.pf & 1u) != 0u;
			g_snaps[g_snap_n].base_back = h.base_back.v;
			g_snaps[g_snap_n].time_us = r.time_us;
			g_snap_n++;
		}
	}
}

/* A checksum of the rows of snapshot number n a session holds; 0 when it holds none. */
static uint64_t snap_sum(const kpnp_session *s, uint64_t n)
{
	kpnp_snapdec_snap snap;
	uint64_t sum = UINT64_C(1469598103934665603);
	size_t i;

	if (kpnp_session_snap_rx_get(s, kpnp_snap_num_of(n), &snap) != KPNP_OK) {
		return 0u;
	}
	for (i = 0u; i <= snap.count; i++) {
		kpnp_snapdec_row row;
		size_t k;

		TEST_ASSERT(kpnp_snapdec_row_at(&snap, i, &row) == KPNP_OK);
		sum = (sum ^ row.entity.v ^ ((uint64_t)row.cls.v << 32)) * UINT64_C(1099511628211);
		for (k = 0u; k < row.packed.n; k++) {
			sum = (sum ^ row.packed.p[k]) * UINT64_C(1099511628211);
		}
	}
	return sum;
}

/* The file played into a second, hand-played client stating the mtu and max_parts of lim: its HELLO as the record of
   kind 2 gives it, then each record of kind 3 as bytes of stream 0 and each of kind 4 as the direct messages of a
   datagram. */
static void play_file(const kpnp_limits *lim)
{
	kpnp_demo_record r;
	size_t n = kpnp_test_demo_count(file_span());
	uint8_t framed[KPNP_DG_MAX];
	size_t i;
	size_t len;
	kpnp_dg g;

	ch_config(&g_play);
	g_play.cfg.level_arena_budget = 0u;
	g_play.lim.mtu = lim->mtu;
	g_play.lim.max_parts = lim->max_parts;
	TEST_ASSERT(ch_create(&g_play) == KPNP_OK);
	TEST_ASSERT(ch_accept(&g_play) == KPNP_OK);
	r = rec_at(1u);
	len = kpnp_dg_frame(framed, KPNP_MSG_HELLO, r.body.p, r.body.n);
	kpnp_dg_start(&g, g_play.cid, g_play.seq++);
	kpnp_dg_stream(&g, 0u, g_play.off, framed, len);
	g_play.off += len;
	TEST_ASSERT(ch_dgram(&g_play, kpnp_dg_span(&g)) == KPNP_OK);
	TEST_ASSERT(ch_next(&g_play) == KPNP_OK && g_play.ev.kind == KPNP_CEV_CONNECTED);
	for (i = 2u; i < n; i++) {
		size_t at = 0u;

		r = rec_at(i);
		if (r.kind == 4u) {
			kpnp_dg_start(&g, g_play.cid, g_play.seq++);
			kpnp_dg_raw(&g, r.body.p, r.body.n);
			TEST_ASSERT_(ch_dgram(&g_play, kpnp_dg_span(&g)) == KPNP_OK, "record %u", (unsigned)i);
		}
		while (r.kind == 3u && at < r.body.n) {
			size_t piece = r.body.n - at < 800u ? r.body.n - at : 800u;

			kpnp_dg_start(&g, g_play.cid, g_play.seq++);
			kpnp_dg_stream(&g, 0u, g_play.off, r.body.p + at, piece);
			g_play.off += piece;
			at += piece;
			TEST_ASSERT_(ch_dgram(&g_play, kpnp_dg_span(&g)) == KPNP_OK, "record %u", (unsigned)i);
		}
		(void)ch_drain(&g_play, KPNP_CEV_SNAPSHOT);
	}
}

/* Every snapshot of g_snaps: parts 0, 1, ... in order, each group closed by its last part, each part but the last
   in a record of its own, and each record of a group after the first with the time 0; how many are whole. */
static size_t check_groups(void)
{
	size_t whole = 0u;
	size_t first_rec = 0u;
	size_t i;

	for (i = 0u; i < g_snap_n; i++) {
		uint64_t part = g_snaps[i].part;

		if (part == 0u) {
			first_rec = i;
		} else {
			TEST_CHECK_(i > 0u && g_snaps[i - 1u].number == g_snaps[i].number && g_snaps[i - 1u].part + 1u == part,
			            "SNAP %u of snapshot %llu: part %llu does not follow", (unsigned)i,
			            (unsigned long long)g_snaps[i].number, (unsigned long long)part);
			TEST_CHECK_(g_snaps[i].time_us == 0u, "part %llu of snapshot %llu has time %llu", (unsigned long long)part,
			            (unsigned long long)g_snaps[i].number, (unsigned long long)g_snaps[i].time_us);
		}
		if (g_snaps[i].last) {
			TEST_CHECK_(g_snaps[first_rec].number == g_snaps[i].number && g_snaps[first_rec].part == 0u,
			            "snapshot %llu ends without its part 0", (unsigned long long)g_snaps[i].number);
			whole++;
		} else {
			TEST_CHECK_(i + 1u < g_snap_n && g_snaps[i + 1u].number == g_snaps[i].number,
			            "snapshot %llu has a part left over", (unsigned long long)g_snaps[i].number);
			TEST_CHECK_(g_snaps[i].count == 1u, "a part held shares its record");
		}
	}
	return whole;
}

/* 8.3, 8.4, 13: a recording of a client whose snapshots take several parts of a small datagram. The first snapshot of
   the file has no base. Every snapshot in the file is whole: its parts in the order received, each part but the last
   in a record of kind 4 of its own with the one SNAP, the last in the record of its datagram, and each record of the
   group after the first with the time 0. The client the file is played into ends with the snapshot the first holds. */
static void snapshots_whole_and_played_back(void)
{
	kpnp_snap_num newest = kpnp_snap_num_of(0u);
	uint64_t want;
	size_t whole;
	uint64_t t;
	krepl_alloc al = {&g_pair_alloc.port, pair_clean, &g_pair_alloc};

	kpnp_test_alloc_init(&g_pair_alloc, 0u, 0u);
	TEST_ASSERT(krepl_open_keep(&g_r, 31u, KPNP_MTU_MIN, 0u, &al) == KPNP_OK);
	for (t = 0u; t < WARM; t++) {
		TEST_ASSERT(krepl_tick(&g_r) == KPNP_OK && krepl_snapshot(&g_r) == KPNP_OK);
		krepl_pump(&g_r, 1u);
	}
	TEST_ASSERT(kpnp_client_demo_start(g_r.c.c, 0u, g_r.c.now) == KPNP_OK);
	for (t = 0u; t < TICKS; t++) {
		TEST_ASSERT(krepl_tick(&g_r) == KPNP_OK && krepl_snapshot(&g_r) == KPNP_OK);
		krepl_pump(&g_r, 1u);
	}
	krepl_pump(&g_r, 3u);
	TEST_ASSERT(kpnp_client_demo_stop(g_r.c.c) == KPNP_OK);
	TEST_ASSERT(take_all(g_r.c.c) == KPNP_EMPTY);
	TEST_CHECK(!kpnp_session_snap_rx_nobase_wanted(g_r.c.c->conn.sess));
	read_snaps();
	TEST_ASSERT(g_snap_n > 0u);
	TEST_CHECK_(g_snaps[0].base_back == 0u, "the first SNAP of the file has base_back %llu",
	            (unsigned long long)g_snaps[0].base_back);
	whole = check_groups();
	TEST_CHECK(whole >= TICKS / 2u);
	TEST_CHECK(g_snap_n > whole); /* some snapshot took more than one part */
	/* played into a second client: the same newest snapshot */
	TEST_ASSERT(kpnp_session_snap_rx_newest(g_r.c.c->conn.sess, &newest));
	want = snap_sum(g_r.c.c->conn.sess, newest.v);
	TEST_CHECK(want != 0u);
	play_file(&g_r.c.lim);
	{
		kpnp_snap_num got = kpnp_snap_num_of(0u);

		TEST_CHECK(kpnp_session_snap_rx_newest(g_play.c->conn.sess, &got) && got.v == newest.v);
		TEST_CHECK(snap_sum(g_play.c->conn.sess, newest.v) == want);
	}
	TEST_CHECK(ch_destroy(&g_play));
	TEST_CHECK(krepl_close(&g_r));
}

/* The datagram the pair kept (krepl_hold_next) given to the client with a LEGACY message ahead of its messages. */
static void give_with_legacy(krepl *r)
{
	static uint8_t dg[SH_DG + 16u];
	uint8_t frame[16];
	kpnp_header hd;
	size_t head = 0u;
	size_t flen = kpnp_dg_frame(frame, KPNP_MSG_LEGACY, LEGACY_BODY, 2u);

	memset(&hd, 0, sizeof hd);
	hd.size = (uint32_t)sizeof hd;
	TEST_ASSERT(kpnp_header_decode(kpnp_span_of(r->held.b, r->held.n), false, &hd, &head) == KPNP_OK);
	memcpy(dg, r->held.b, head);
	memcpy(dg + head, frame, flen);
	memcpy(dg + head + flen, r->held.b + head, r->held.n - head);
	r->has_held = false;
	(void)ch_dgram(&r->c, kpnp_span_of(dg, r->held.n + flen));
}

/* Whether record i holds a LEGACY and then a SNAP, and the record before it holds one SNAP, of the same snapshot:
   the parts held, then the datagram's record; the time of that record is 0 (13). */
static bool mixed_after_part(size_t i)
{
	uint64_t got[MSGS_MAX];
	size_t k;
	size_t here = SIZE_MAX;
	size_t before = SIZE_MAX;

	if (rec_at(i).kind != 4u || types_of(i, got) != 2u || got[0] != KPNP_MSG_LEGACY || got[1] != KPNP_MSG_SNAP) {
		return false;
	}
	for (k = 0u; k < g_snap_n; k++) {
		here = g_snaps[k].rec == i ? k : here;
		before = g_snaps[k].rec == i - 1u ? k : before;
	}
	if (here == SIZE_MAX || before == SIZE_MAX || g_snaps[before].number != g_snaps[here].number ||
	    g_snaps[before].count != 1u) {
		return false; /* a snapshot of one part: no parts were held */
	}
	TEST_CHECK_(g_snaps[here].time_us == 0u, "record %u has time %llu", (unsigned)i,
	            (unsigned long long)g_snaps[here].time_us);
	return true;
}

/* 13: records of a datagram that completes a snapshot with messages before its SNAP: the parts held come first, each in
   a record of its own, and the datagram's record, with the time 0, holds its messages in the order read. The datagram
   that completes a snapshot is the one the pair kept, so that its parts come before it; the file is played into a
   second client that ends with the snapshot the first holds. */
static void completing_record_holds_earlier_messages(void)
{
	kpnp_snap_num newest = kpnp_snap_num_of(0u);
	krepl_alloc al = {&g_pair_alloc.port, pair_clean, &g_pair_alloc};
	size_t mixed = 0u;
	size_t n;
	size_t i;
	uint64_t t;

	kpnp_test_alloc_init(&g_pair_alloc, 0u, 0u);
	TEST_ASSERT(krepl_open_keep(&g_r, 47u, KPNP_MTU_MIN, 0u, &al) == KPNP_OK);
	TEST_ASSERT(krepl_tick(&g_r) == KPNP_OK && krepl_snapshot(&g_r) == KPNP_OK);
	krepl_pump(&g_r, 2u);
	TEST_ASSERT(kpnp_client_demo_start(g_r.c.c, 0u, g_r.c.now) == KPNP_OK);
	for (t = 0u; t < TICKS; t++) {
		TEST_ASSERT(krepl_tick(&g_r) == KPNP_OK && krepl_snapshot(&g_r) == KPNP_OK);
		krepl_hold_next(&g_r);
		krepl_pump(&g_r, 1u);
		if (g_r.has_held) {
			give_with_legacy(&g_r);
		}
	}
	krepl_pump(&g_r, 3u);
	TEST_ASSERT(kpnp_client_demo_stop(g_r.c.c) == KPNP_OK);
	TEST_ASSERT(take_all(g_r.c.c) == KPNP_EMPTY);
	read_snaps();
	n = kpnp_test_demo_count(file_span());
	for (i = 3u; i < n; i++) {
		mixed += mixed_after_part(i) ? 1u : 0u;
	}
	TEST_CHECK_(mixed > 0u, "no record holds a LEGACY and the SNAP that completes a snapshot of several parts");
	TEST_ASSERT(kpnp_session_snap_rx_newest(g_r.c.c->conn.sess, &newest));
	play_file(&g_r.c.lim);
	{
		kpnp_snap_num got = kpnp_snap_num_of(0u);

		TEST_CHECK(kpnp_session_snap_rx_newest(g_play.c->conn.sess, &got) && got.v == newest.v);
		TEST_CHECK(snap_sum(g_play.c->conn.sess, newest.v) == snap_sum(g_r.c.c->conn.sess, newest.v));
	}
	TEST_CHECK(ch_destroy(&g_play));
	TEST_CHECK(krepl_close(&g_r));
}

/* ---- SNAP parts against what the decoder did ---- */

/* The file of the hand client's recording, stopped and taken: its SNAPs (read_snaps), every snapshot whole
   (check_groups); how many whole. */
static size_t hand_file_groups(void)
{
	TEST_ASSERT(kpnp_client_demo_stop(g_h.c) == KPNP_OK);
	TEST_CHECK(take_all(g_h.c) == KPNP_EMPTY);
	read_snaps();
	return check_groups();
}

/* The file played into a second client ends with the hand client's newest snapshot, number n. */
static void hand_played_back(uint64_t n)
{
	kpnp_snap_num got = kpnp_snap_num_of(0u);

	TEST_ASSERT(kpnp_session_snap_rx_newest(g_h.c->conn.sess, &got) && got.v == n);
	play_file(&g_h.lim);
	TEST_CHECK(kpnp_session_snap_rx_newest(g_play.c->conn.sess, &got) && got.v == n);
	TEST_CHECK(snap_sum(g_play.c->conn.sess, n) == snap_sum(g_h.c->conn.sess, n));
	TEST_CHECK(ch_destroy(&g_play));
}

/* 13, 8.3: a SNAP the decoder discards between two parts (its base is not held) changes nothing the recorder holds:
   the snapshot completes with both its parts in the file, and the discarded SNAP is not written. */
static void discarded_snap_between_parts(void)
{
	hand_open(false);
	TEST_ASSERT(kpnp_client_demo_start(g_h.c, 0u, g_h.now) == KPNP_OK);
	level_of_blobs(1u, 0u, true);
	TEST_CHECK(sent(1u, 12u, 0u, 0u, false) == KPNP_SESSION_SNAP_TAKEN);
	TEST_CHECK(sent(1u, 13u, 1u, 0u, true) == KPNP_SESSION_SNAP_DISCARDED); /* its base, 12, is not held */
	TEST_CHECK(sent(1u, 12u, 0u, 1u, true) == KPNP_SESSION_SNAP_COMPLETE);
	TEST_CHECK(hand_file_groups() == 1u);
	TEST_CHECK(g_snap_n == 2u && g_snaps[0].number == 12u && g_snaps[1].number == 12u);
	hand_played_back(12u);
	hand_close();
}

/* 8.4, 13: a part of an older snapshot between two parts is discarded and changes nothing; a part of a newer one
   gives up the snapshot being built, whose parts the recorder drops, and a later part of the snapshot given up is
   discarded. Only whole snapshots are in the file. */
static void parts_of_other_snapshots_between(void)
{
	size_t i;

	hand_open(false);
	TEST_ASSERT(kpnp_client_demo_start(g_h.c, 0u, g_h.now) == KPNP_OK);
	level_of_blobs(1u, 0u, true);
	TEST_CHECK(sent(1u, 1u, 0u, 0u, true) == KPNP_SESSION_SNAP_COMPLETE);
	TEST_CHECK(sent(1u, 2u, 0u, 0u, false) == KPNP_SESSION_SNAP_TAKEN);
	TEST_CHECK(sent(1u, 1u, 0u, 0u, true) == KPNP_SESSION_SNAP_DISCARDED); /* older */
	TEST_CHECK(sent(1u, 2u, 0u, 1u, true) == KPNP_SESSION_SNAP_COMPLETE);
	TEST_CHECK(sent(1u, 3u, 0u, 0u, false) == KPNP_SESSION_SNAP_TAKEN);
	TEST_CHECK(sent(1u, 4u, 0u, 0u, false) == KPNP_SESSION_SNAP_TAKEN); /* gives up snapshot 3 */
	TEST_CHECK(sent(1u, 3u, 0u, 1u, true) == KPNP_SESSION_SNAP_DISCARDED);
	TEST_CHECK(sent(1u, 4u, 0u, 1u, true) == KPNP_SESSION_SNAP_COMPLETE);
	TEST_CHECK(hand_file_groups() == 3u);
	TEST_CHECK(g_snap_n == 5u);
	for (i = 0u; i < g_snap_n; i++) {
		TEST_CHECK_(g_snaps[i].number != 3u, "a part of snapshot 3 is in the file");
	}
	hand_played_back(4u);
	hand_close();
}

/* REQ-LEVEL-006, 13: a LEVEL between two parts drops the part held; the new level's snapshot is the file's only
   one. */
static void level_between_parts(void)
{
	hand_open(false);
	TEST_ASSERT(kpnp_client_demo_start(g_h.c, 0u, g_h.now) == KPNP_OK);
	level_of_blobs(1u, 0u, true);
	TEST_CHECK(sent(1u, 5u, 0u, 0u, false) == KPNP_SESSION_SNAP_TAKEN);
	level_of_blobs(2u, 0u, true);
	TEST_CHECK(sent(2u, 1u, 0u, 0u, true) == KPNP_SESSION_SNAP_COMPLETE);
	TEST_CHECK(hand_file_groups() == 1u);
	TEST_CHECK(g_snap_n == 1u && g_snaps[0].number == 1u);
	hand_played_back(1u);
	hand_close();
}

/* The "snap" of the newest INPUT the client queued; 0 for none or one that names none. */
static uint64_t snap_told(void)
{
	kpnp_snap_num n = kpnp_snap_num_of(0u);

	return kpnp_session_input_snap_told(g_h.c->conn.sess, &n) ? n.v : 0u;
}

/* 8.3, 13: a recording started while a snapshot with no base is being built: that snapshot, complete, neither ends
   the wait for one with no base nor is written, and the client's poll goes on acknowledging none; the next snapshot
   with no base is the file's first, ends the wait, and is acknowledged. Before the start the client acknowledged
   the snapshot it held; from the start's poll its INPUTs name none while it waits. */
static void start_between_parts(void)
{
	hand_open(true);
	level_of_blobs(1u, 0u, true);
	TEST_CHECK(sent(1u, 6u, 0u, 0u, true) == KPNP_SESSION_SNAP_COMPLETE);
	poll_now(&g_h);
	TEST_CHECK(snap_told() == 6u);
	TEST_CHECK(sent(1u, 7u, 0u, 0u, false) == KPNP_SESSION_SNAP_TAKEN);
	TEST_ASSERT(kpnp_client_demo_start(g_h.c, 0u, g_h.now) == KPNP_OK);
	TEST_CHECK(kpnp_session_snap_rx_nobase_wanted(g_h.c->conn.sess));
	poll_now(&g_h);
	TEST_CHECK(snap_told() == 0u); /* an INPUT that acknowledges none */
	TEST_CHECK(sent(1u, 7u, 0u, 1u, true) == KPNP_SESSION_SNAP_COMPLETE);
	TEST_CHECK(kpnp_session_snap_rx_nobase_wanted(g_h.c->conn.sess)); /* begun before the start */
	TEST_CHECK(!kpnp_session_snap_rx_recordable(g_h.c->conn.sess, kpnp_snap_num_of(7u), kpnp_snap_num_of(0u)));
	poll_now(&g_h);
	TEST_CHECK(snap_told() == 0u);
	TEST_CHECK(sent(1u, 8u, 0u, 0u, true) == KPNP_SESSION_SNAP_COMPLETE);
	TEST_CHECK(!kpnp_session_snap_rx_nobase_wanted(g_h.c->conn.sess));
	poll_now(&g_h);
	TEST_CHECK(snap_told() == 8u);
	TEST_CHECK(hand_file_groups() == 1u);
	TEST_CHECK(g_snap_n == 1u && g_snaps[0].number == 8u && g_snaps[0].base_back == 0u);
	hand_played_back(8u);
	hand_close();
}

/* The datagram of the played server that holds, in order, a STREAM with the framed TABLESET of entry index of
   table 1 (value "x") when tableset, and then each of the n parts of p; the client's result. */
static kpnp_result send_parts(bool tableset, uint64_t index, const part_in *p, size_t n)
{
	static kpnp_dg g;
	uint8_t body[16];
	uint8_t framed[32];
	size_t len = 0u;
	size_t i;
	kpnp_tableset m;

	kpnp_dg_start(&g, g_h.cid, g_h.seq++);
	if (tableset) {
		memset(&m, 0, sizeof m);
		m.size = (uint32_t)sizeof m;
		m.table = kpnp_table_id_of(1u);
		m.index = index;
		m.value = kpnp_span_of("x", 1u);
		TEST_ASSERT(kpnp_tableset_write(&m, kpnp_mspan_of(body, sizeof body), &len) == KPNP_OK);
		len = kpnp_dg_frame(framed, KPNP_MSG_TABLESET, body, len);
		kpnp_dg_stream(&g, 0u, g_h.off, framed, len);
		g_h.off += len;
	}
	for (i = 0u; i < n; i++) {
		size_t k = write_part(&p[i]);

		kpnp_dg_msg(&g, KPNP_MSG_SNAP, g_snap_body, k);
	}
	return ch_dgram(&g_h, kpnp_dg_span(&g));
}

/* Record i holds one message of type, and the record is of kind and time us. */
static void check_one(size_t i, uint64_t kind, uint64_t us, uint64_t type)
{
	check_record(i, kind, us, &type, 1u);
}

/* 13, REQ-DEMO-018, -021, -022: the parts held go directly before the record that holds the SNAP that completes
   their snapshot. A datagram that makes a TABLESET whole and then completes a snapshot gives the record of kind 3,
   the part held and the record of kind 4 with the SNAP, in that order. A datagram whose run of direct messages
   already holds a SNAP when a later SNAP completes another snapshot ends that run before the parts of the other:
   the part held of the first, its last part, the part held of the second, and its last part, each a record of kind
   4. Every record written for one datagram after the first has the time 0. */
static void parts_directly_before_the_completing_snap(void)
{
	part_in p[3];
	size_t n;

	hand_open(false);
	TEST_ASSERT(kpnp_client_demo_start(g_h.c, 0u, g_h.now) == KPNP_OK);
	level_of_blobs(1u, 4u, true);
	TEST_CHECK(sent(1u, 1u, 0u, 0u, false) == KPNP_SESSION_SNAP_TAKEN);
	ch_at(&g_h, 1000u);
	part_of(&p[0], 1u, 1u, true);
	TEST_ASSERT(send_parts(true, 0u, p, 1u) == KPNP_OK);
	(void)ch_drain(&g_h, 0u);
	TEST_CHECK(kpnp_session_snap_rx_did(g_h.c->conn.sess) == KPNP_SESSION_SNAP_COMPLETE);
	TEST_CHECK(sent(1u, 2u, 0u, 0u, false) == KPNP_SESSION_SNAP_TAKEN);
	ch_at(&g_h, 1000u);
	part_of(&p[0], 2u, 1u, true);
	part_of(&p[1], 3u, 0u, false);
	part_of(&p[2], 3u, 1u, true);
	TEST_ASSERT(send_parts(false, 0u, p, 3u) == KPNP_OK);
	(void)ch_drain(&g_h, 0u);
	TEST_CHECK(kpnp_session_snap_rx_did(g_h.c->conn.sess) == KPNP_SESSION_SNAP_COMPLETE);
	TEST_CHECK(hand_file_groups() == 3u);
	n = kpnp_test_demo_count(file_span());
	TEST_ASSERT(n >= 10u);
	check_one(n - 8u, 3u, 1000u, KPNP_MSG_TABLESET); /* the first datagram's records */
	check_one(n - 7u, 4u, 0u, KPNP_MSG_SNAP);
	check_one(n - 6u, 4u, 0u, KPNP_MSG_SNAP);
	check_one(n - 5u, 4u, 1000u, KPNP_MSG_SNAP); /* the second's */
	check_one(n - 4u, 4u, 0u, KPNP_MSG_SNAP);
	check_one(n - 3u, 4u, 0u, KPNP_MSG_SNAP);
	check_one(n - 2u, 4u, 0u, KPNP_MSG_SNAP);
	TEST_ASSERT(g_snap_n == 6u);
	TEST_CHECK(g_snaps[0].number == 1u && g_snaps[0].part == 0u && g_snaps[0].rec == n - 7u);
	TEST_CHECK(g_snaps[1].number == 1u && g_snaps[1].part == 1u && g_snaps[1].rec == n - 6u);
	TEST_CHECK(g_snaps[2].number == 2u && g_snaps[2].part == 0u && g_snaps[3].number == 2u && g_snaps[3].part == 1u);
	TEST_CHECK(g_snaps[4].number == 3u && g_snaps[4].part == 0u && g_snaps[5].number == 3u && g_snaps[5].part == 1u);
	hand_played_back(3u);
	hand_close();
}

/* 13, 8.3, REQ-DEMO-016: while a recording started in a level waits for a snapshot with no base, a snapshot with a
   base that the client completes is not written; the first snapshot with no base it holds whole is the file's
   first, and a snapshot with a base on it, after the wait, is written. */
static void based_snapshot_left_out_while_waiting(void)
{
	hand_open(true);
	level_of_blobs(1u, 0u, true);
	TEST_CHECK(sent(1u, 6u, 0u, 0u, true) == KPNP_SESSION_SNAP_COMPLETE);
	poll_now(&g_h);
	TEST_ASSERT(kpnp_client_demo_start(g_h.c, 0u, g_h.now) == KPNP_OK);
	TEST_CHECK(sent(1u, 7u, 1u, 0u, true) == KPNP_SESSION_SNAP_COMPLETE); /* on 6: left out */
	TEST_CHECK(kpnp_session_snap_rx_nobase_wanted(g_h.c->conn.sess));
	TEST_CHECK(sent(1u, 8u, 0u, 0u, false) == KPNP_SESSION_SNAP_TAKEN);
	TEST_CHECK(sent(1u, 8u, 0u, 1u, true) == KPNP_SESSION_SNAP_COMPLETE);
	TEST_CHECK(!kpnp_session_snap_rx_nobase_wanted(g_h.c->conn.sess));
	TEST_CHECK(sent(1u, 9u, 1u, 0u, true) == KPNP_SESSION_SNAP_COMPLETE); /* on 8: written */
	TEST_CHECK(hand_file_groups() == 2u);
	TEST_CHECK(g_snap_n == 3u && g_snaps[0].number == 8u && g_snaps[0].base_back == 0u && g_snaps[1].number == 8u &&
	           g_snaps[2].number == 9u && g_snaps[2].base_back == 1u);
	hand_played_back(9u);
	hand_close();
}

/* 13, REQ-DEMO-028: what the client itself sends is not recorded: a PARAM after its HELLO, a console command, its
   user information, a movement command (an INPUT) and a client event of a class of kind 5, reliable and not, sent
   while it records, are in no record; the server's LEGACY after them is. */
static void own_messages_not_recorded(void)
{
	kpnp_class_bind b[3];
	kpnp_classdef d;
	uint8_t body[64];
	size_t len = 0u;
	kpnp_param_change pc;
	kpnp_cevent_out ce;
	kpnp_cmd_num num = kpnp_cmd_num_of(0u);
	size_t n;
	size_t i;

	hand_config(true);
	TEST_ASSERT(ch_create(&g_h) == KPNP_OK);
	memset(b, 0, sizeof b);
	b[0].size = b[1].size = b[2].size = (uint32_t)sizeof b[0];
	b[0].kind = KPNP_KIND_PLAYER;
	b[0].class_name = "kp.player";
	b[1].kind = KPNP_KIND_INPUT;
	b[2].kind = KPNP_KIND_CLIENT_EVENT;
	b[2].class_name = "TST_ce";
	TEST_ASSERT(kpnp_client_bind(g_h.c, b, 3u) == KPNP_OK);
	TEST_ASSERT(ch_connected(&g_h) == KPNP_OK);
	TEST_ASSERT(ch_send_level(&g_h, 1u, "main", "m1", "Level") == KPNP_OK);
	TEST_ASSERT(ch_send_class(&g_h, 1u, KPNP_KIND_PLAYER, "kp.player", NULL, 0u) == KPNP_OK);
	TEST_ASSERT(ch_send_class(&g_h, 2u, KPNP_KIND_INPUT, "kp.input", NULL, 0u) == KPNP_OK);
	memset(&d, 0, sizeof d);
	d.size = (uint32_t)sizeof d;
	d.id = kpnp_class_id_of(3u);
	d.kind = KPNP_KIND_CLIENT_EVENT;
	d.rate = 10u; /* 7.2: a client event class has a rate */
	d.name = name_of("TST_ce");
	TEST_ASSERT(kpnp_classdef_write(&d, kpnp_mspan_of(body, sizeof body), &len) == KPNP_OK);
	TEST_ASSERT(ch_send(&g_h, KPNP_MSG_CLASSDEF, body, len) == KPNP_OK);
	TEST_ASSERT(ch_send_ready(&g_h, 1u) == KPNP_OK);
	(void)ch_drain(&g_h, 0u);
	TEST_ASSERT(kpnp_client_enter(g_h.c, kpnp_level_serial_of(1u)) == KPNP_OK);
	(void)ch_poll_all(&g_h);
	TEST_ASSERT(kpnp_client_demo_start(g_h.c, 0u, g_h.now) == KPNP_OK);
	memset(&pc, 0, sizeof pc);
	pc.size = (uint32_t)sizeof pc;
	pc.has_rate = 1u;
	pc.rate = kpnp_rate_of(40000u);
	TEST_ASSERT(kpnp_client_param(g_h.c, &pc) == KPNP_OK);
	TEST_ASSERT(kpnp_client_console(g_h.c, "say recorded") == KPNP_OK);
	TEST_ASSERT(kpnp_client_userinfo(g_h.c, "\\name\\demo") == KPNP_OK);
	TEST_ASSERT(kpnp_client_command(g_h.c, NULL, g_h.now, &num) == KPNP_OK);
	memset(&ce, 0, sizeof ce);
	ce.size = (uint32_t)sizeof ce;
	ce.cls = kpnp_class_id_of(3u);
	TEST_ASSERT(kpnp_client_cevent(g_h.c, &ce) == KPNP_OK);
	ce.reliable = 1u;
	TEST_ASSERT(kpnp_client_cevent(g_h.c, &ce) == KPNP_OK);
	TEST_CHECK(ch_poll_all(&g_h) != 0u);
	ch_at(&g_h, 1000u);
	TEST_ASSERT(ch_send(&g_h, KPNP_MSG_LEGACY, LEGACY_BODY, 2u) == KPNP_OK);
	TEST_ASSERT(kpnp_client_demo_stop(g_h.c) == KPNP_OK);
	TEST_CHECK(take_all(g_h.c) == KPNP_EMPTY);
	n = kpnp_test_demo_count(file_span());
	TEST_ASSERT(n >= 4u);
	for (i = 2u; i + 1u < n; i++) {
		uint64_t types[MSGS_MAX];
		size_t k;
		size_t count = types_of(i, types);

		for (k = 0u; k < count; k++) {
			TEST_CHECK_(types[k] != KPNP_MSG_PARAM && types[k] != KPNP_MSG_COMMAND && types[k] != KPNP_MSG_USERINFO &&
			                types[k] != KPNP_MSG_INPUT && types[k] != KPNP_MSG_CEVENT,
			            "record %u holds a message of type %u", (unsigned)i, (unsigned)types[k]);
		}
	}
	check_one(n - 2u, 3u, 1000u, KPNP_MSG_LEGACY);
	hand_close();
}

/* The snapshot the client held when it queued its newest INPUT; 0 for none. */
static uint64_t snap_seen(void)
{
	kpnp_snap_num n = kpnp_snap_num_of(0u);

	return kpnp_session_input_snap_seen(g_h.c->conn.sess, &n) ? n.v : 0u;
}

/* 8.3, 13: while a snapshot with no base is wanted, the client's poll sends an INPUT that names none again each time
   a snapshot with a base has been completed since the last, so that one lost INPUT does not leave the server on its
   base; with nothing newer it sends none. */
static void nobase_ask_again_after_each_based_snapshot(void)
{
	hand_open(true);
	level_of_blobs(1u, 0u, true);
	TEST_CHECK(sent(1u, 6u, 0u, 0u, true) == KPNP_SESSION_SNAP_COMPLETE);
	poll_now(&g_h);
	TEST_ASSERT(kpnp_client_demo_start(g_h.c, 0u, g_h.now) == KPNP_OK);
	poll_now(&g_h);
	TEST_CHECK(snap_told() == 0u && snap_seen() == 6u); /* the first INPUT that names none */
	TEST_CHECK(sent(1u, 7u, 1u, 0u, true) == KPNP_SESSION_SNAP_COMPLETE); /* the server kept its base */
	TEST_CHECK(kpnp_session_snap_rx_nobase_wanted(g_h.c->conn.sess));
	poll_now(&g_h);
	TEST_CHECK(snap_told() == 0u && snap_seen() == 7u); /* asked again */
	poll_now(&g_h);
	TEST_CHECK(snap_seen() == 7u);
	TEST_CHECK(sent(1u, 8u, 0u, 0u, true) == KPNP_SESSION_SNAP_COMPLETE);
	TEST_CHECK(!kpnp_session_snap_rx_nobase_wanted(g_h.c->conn.sess));
	poll_now(&g_h);
	TEST_CHECK(snap_told() == 8u && snap_seen() == 8u);
	hand_close();
}

#define PARTS 96u

/* 13, kpnp/kpnp.h: the default budget holds a snapshot of max_parts parts of nearly mtu bytes each, for a client of
   the least window that takes the file after every datagram: when the last part comes the parts held are written as
   records beside themselves, and the recording goes on. */
static void max_parts_snapshot_in_the_default_budget(void)
{
	uint64_t i;
	part_in p;

	hand_config(false);
	g_h.lim.window = KPNP_WINDOW_MIN;
	g_h.lim.max_parts = PARTS;
	g_h.cfg.level_arena_budget = 0u; /* the snapshot's rows take more than the floor gives the pool */
	hand_create();
	TEST_ASSERT(kpnp_client_demo_start(g_h.c, 0u, g_h.now) == KPNP_OK);
	level_of_blobs(1u, 0u, true);
	g_file_n = 0u;
	TEST_CHECK(take_more(g_h.c) == KPNP_EMPTY);
	for (i = 0u; i < PARTS; i++) {
		part_of(&p, 1u, i, i + 1u == PARTS);
		p.blob_entity = (uint32_t)(i + 1u);
		p.blob_n = BLOB_MAX;
		TEST_ASSERT(send_part(&p) == KPNP_OK);
		(void)ch_drain(&g_h, 0u);
		TEST_ASSERT_(take_more(g_h.c) == KPNP_EMPTY, "the recording ended at part %u", (unsigned)i);
	}
	TEST_CHECK(kpnp_session_snap_rx_did(g_h.c->conn.sess) == KPNP_SESSION_SNAP_COMPLETE);
	TEST_ASSERT(kpnp_client_demo_stop(g_h.c) == KPNP_OK);
	TEST_CHECK(take_more(g_h.c) == KPNP_EMPTY);
	read_snaps();
	TEST_CHECK(check_groups() == 1u && g_snap_n == PARTS);
	hand_played_back(1u);
	hand_close();
}

#define LONG_MAX_MESSAGE (1u << 18) /* the client's max_message */
#define LONG_VALUE (LONG_MAX_MESSAGE - 2u) /* a TABLESET of table 1, entry 0, with it has a body of max_message bytes */
#define BEHIND 341u /* TABLESETs of 12 bytes framed behind it: 4092 bytes, as much of the least window as they fill */

/* The framed bytes data[0, n) of stream 0 at the played server's offset off, in datagrams of up to 900 bytes, the
   file taken after each. */
static void stream_at(uint64_t off, const uint8_t *data, size_t n)
{
	size_t at = 0u;

	while (at < n) {
		size_t piece = n - at < 900u ? n - at : 900u;
		kpnp_dg g;

		kpnp_dg_start(&g, g_h.cid, g_h.seq++);
		kpnp_dg_stream(&g, 0u, off + at, data + at, piece);
		at += piece;
		TEST_ASSERT(ch_dgram(&g_h, kpnp_dg_span(&g)) == KPNP_OK);
		(void)ch_drain(&g_h, 0u);
		TEST_ASSERT_(take_more(g_h.c) == KPNP_EMPTY, "the recording ended at byte %u", (unsigned)(off + at));
	}
}

/* 13, 6.4, kpnp/kpnp.h, REQ-DEMO-023: a record of kind 3 that one datagram makes holds what it made whole, which the
   client's window and max_message bound, and the default budget holds one at that bound, for a client of the least
   window that takes the file after every datagram: a TABLESET whose body is max_message bytes, all but its last
   byte delivered by earlier datagrams, and a window of further messages held behind it, which the datagram with
   that last byte makes whole together. The recording goes on, and one record of kind 3 holds them all. */
static void long_message_in_the_default_budget(void)
{
	static uint8_t value[LONG_VALUE];
	static uint8_t body[LONG_MAX_MESSAGE];
	static uint8_t framed[LONG_MAX_MESSAGE + 16u];
	static uint8_t behind[BEHIND * 12u];
	static kpnp_test_msg msgs[BEHIND + 8u];
	kpnp_demo_record r;
	kpnp_tableset m;
	uint8_t short_body[16];
	size_t n = 0u;
	size_t len;
	size_t count;
	size_t k;

	hand_config(false);
	g_h.lim.window = KPNP_WINDOW_MIN;
	g_h.lim.max_message = LONG_MAX_MESSAGE;
	g_h.lim.max_table_bytes = 2u * LONG_MAX_MESSAGE;
	g_h.cfg.level_arena_budget = 0u;
	hand_create();
	TEST_ASSERT(kpnp_client_demo_start(g_h.c, 0u, g_h.now) == KPNP_OK);
	TEST_ASSERT(ch_send_level(&g_h, 1u, "main", "m1", "Level") == KPNP_OK);
	TEST_ASSERT(send_tabledef_of(1u, 1u, LONG_VALUE) == KPNP_OK);
	TEST_ASSERT(send_tabledef_of(2u, 128u, 8u) == KPNP_OK);
	(void)ch_drain(&g_h, 0u);
	g_file_n = 0u;
	TEST_CHECK(take_more(g_h.c) == KPNP_EMPTY);
	memset(value, 'v', sizeof value);
	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	m.table = kpnp_table_id_of(1u);
	m.value = kpnp_span_of(value, sizeof value);
	TEST_ASSERT(kpnp_tableset_write(&m, kpnp_mspan_of(body, sizeof body), &n) == KPNP_OK);
	TEST_ASSERT(n == LONG_MAX_MESSAGE);
	len = kpnp_dg_frame(framed, KPNP_MSG_TABLESET, body, n);
	m.table = kpnp_table_id_of(2u);
	m.value = kpnp_span_of("abcdefgh", 8u);
	for (k = 0u; k < BEHIND; k++) {
		size_t one = 0u;

		m.index = k % 128u;
		TEST_ASSERT(kpnp_tableset_write(&m, kpnp_mspan_of(short_body, sizeof short_body), &one) == KPNP_OK && one == 10u);
		TEST_ASSERT(kpnp_dg_frame(behind + 12u * k, KPNP_MSG_TABLESET, short_body, one) == 12u);
	}
	stream_at(g_h.off, framed, len - 1u);                /* all but the last byte, delivered */
	stream_at(g_h.off + len, behind, sizeof behind);      /* held behind it, within the window */
	stream_at(g_h.off + len - 1u, framed + len - 1u, 1u); /* the last byte makes everything whole */
	g_h.off += len + sizeof behind;
	TEST_ASSERT(kpnp_client_demo_stop(g_h.c) == KPNP_OK);
	TEST_CHECK(take_more(g_h.c) == KPNP_EMPTY);
	count = kpnp_test_demo_count(file_span());
	TEST_ASSERT(count >= 2u);
	r = rec_at(count - 2u);
	TEST_CHECK(r.kind == 3u && r.body.n == len + sizeof behind);
	TEST_CHECK(kpnp_test_demo_msgs_of(&r, LONG_MAX_MESSAGE, msgs, BEHIND + 8u) == BEHIND + 1u);
	TEST_CHECK(msgs[0].type.v == KPNP_MSG_TABLESET && msgs[0].body.n == n && memcmp(msgs[0].body.p, body, n) == 0);
	check_record(count - 1u, KPNP_DEMO_KIND_END, 0u, NULL, 0u);
	hand_close();
}

/* 13: a held part that finds no room ends the recording where it is: take gives the bytes before it, without the
   parts held or a record of kind 5, then KPNP_E_NOMEM once. */
static void held_part_without_room(void)
{
	size_t start_bytes;
	part_in p;

	hand_open(true);
	level_of_blobs(1u, 0u, true);
	TEST_ASSERT(kpnp_client_demo_start(g_h.c, 0u, g_h.now) == KPNP_OK);
	TEST_ASSERT(kpnp_client_demo_stop(g_h.c) == KPNP_OK);
	TEST_CHECK(take_all(g_h.c) == KPNP_EMPTY);
	start_bytes = g_file_n - 3u; /* without the record of kind 5 */
	/* the start, the room kept for the record of kind 5, and one part held */
	TEST_ASSERT(kpnp_client_demo_start(g_h.c, start_bytes + 30u + BLOB_MAX + 100u, g_h.now) == KPNP_OK);
	part_of(&p, 1u, 0u, false);
	p.blob_entity = 1u;
	p.blob_n = BLOB_MAX;
	TEST_ASSERT(send_part(&p) == KPNP_OK);
	TEST_CHECK(kpnp_session_snap_rx_did(g_h.c->conn.sess) == KPNP_SESSION_SNAP_TAKEN);
	part_of(&p, 1u, 1u, false);
	p.blob_entity = 2u;
	p.blob_n = BLOB_MAX;
	TEST_ASSERT(send_part(&p) == KPNP_OK);
	(void)ch_drain(&g_h, 0u);
	TEST_CHECK(take_all(g_h.c) == KPNP_E_NOMEM && g_file_n == start_bytes);
	TEST_CHECK(kpnp_test_demo_count(file_span()) == 3u);
	TEST_CHECK(kpnp_client_demo_stop(g_h.c) == KPNP_E_STATE);
	hand_close();
}

/* 13: take while the messages of a datagram wait for room in the client's ring (its run is not yet a record): take
   gives the records before it; once the events are taken, the datagram's messages are one record, in the order
   read. */
static void take_while_a_run_waits(void)
{
	static const uint64_t legacy[] = {KPNP_MSG_LEGACY};
	uint64_t types[MSGS_MAX];
	size_t i;
	kpnp_dg g;

	hand_open(true);
	TEST_ASSERT(ch_signon(&g_h, 1u) == KPNP_OK);
	(void)ch_drain(&g_h, 0u);
	TEST_ASSERT(kpnp_client_demo_start(g_h.c, 0u, g_h.now) == KPNP_OK);
	ch_at(&g_h, 1000u);
	TEST_ASSERT(ch_send(&g_h, KPNP_MSG_LEGACY, LEGACY_BODY, 2u) == KPNP_OK);
	ch_at(&g_h, 1000u);
	kpnp_dg_start(&g, g_h.cid, g_h.seq++);
	for (i = 0u; i < 200u; i++) {
		kpnp_dg_msg(&g, KPNP_MSG_LEGACY, LEGACY_BODY, 2u);
	}
	TEST_ASSERT(ch_dgram(&g_h, kpnp_dg_span(&g)) == KPNP_OK);
	TEST_ASSERT(g_h.c->conn.backlog); /* the ring is full: the rest of the datagram waits */
	TEST_CHECK(take_all(g_h.c) == KPNP_EMPTY);
	TEST_CHECK(kpnp_test_demo_count(file_span()) == 4u);
	check_record(3u, 3u, 1000u, legacy, 1u);
	(void)ch_drain(&g_h, 0u);
	TEST_CHECK(!g_h.c->conn.backlog);
	TEST_CHECK(take_more(g_h.c) == KPNP_EMPTY);
	TEST_ASSERT(kpnp_test_demo_count(file_span()) == 5u);
	check_record(4u, 4u, 1000u, NULL, 0u);
	TEST_CHECK(types_of(4u, types) == 200u);
	hand_close();
}

/* ---- the figures ---- */

/* The figures of the recording of g_h's client, at their full size. */
static kpnp_demo_rec_stats rec_stats(void)
{
	kpnp_demo_rec_stats st;

	memset(&st, 0, sizeof st);
	st.size = (uint32_t)sizeof st;
	TEST_ASSERT(kpnp_client_demo_stats(g_h.c, &st) == KPNP_OK);
	return st;
}

/* What take gives into g_file, from its start, in pieces of at most 64 bytes more than the first record with the
   signature; the largest piece. */
static size_t take_pieces(void)
{
	size_t largest = 0u;
	size_t n = 0u;
	kpnp_result r;

	g_file_n = 0u;
	r = kpnp_client_demo_take(g_h.c, kpnp_mspan_of(g_chunk, 0u), &n);
	TEST_ASSERT(r == KPNP_E_BUFFER && n != 0u);
	for (;;) {
		size_t cap = n + 64u;

		n = 0u;
		r = kpnp_client_demo_take(g_h.c, kpnp_mspan_of(g_file + g_file_n, cap), &n);
		if (r == KPNP_E_BUFFER) {
			continue; /* n is the room the next record takes */
		}
		if (r != KPNP_OK) {
			TEST_CHECK(r == KPNP_EMPTY);
			return largest;
		}
		largest = n > largest ? n : largest;
		g_file_n += n;
		n = 0u;
	}
}

/* 13, kpnp_client_demo_stats: a size the rule of kpnp_conn_stats refuses is KPNP_E_STRUCT_SIZE with nothing
   written. */
static void refused_sizes(void)
{
	static const uint32_t refused[] = {0u, 8u, (uint32_t)sizeof(kpnp_demo_rec_stats) - 8u,
	                                   (uint32_t)sizeof(kpnp_demo_rec_stats) + 1u,
	                                   (uint32_t)sizeof(kpnp_demo_rec_stats) + 8u};
	union {
		kpnp_demo_rec_stats st;
		uint8_t raw[sizeof(kpnp_demo_rec_stats) + 16u];
	} u;
	size_t i;

	for (i = 0u; i < sizeof refused / sizeof refused[0]; i++) {
		memset(&u, 0x5A, sizeof u);
		u.st.size = refused[i];
		TEST_CHECK_(kpnp_client_demo_stats(g_h.c, &u.st) == KPNP_E_STRUCT_SIZE, "size %u", (unsigned)refused[i]);
		TEST_CHECK(u.st.size == refused[i] && u.raw[sizeof u.st.size] == 0x5Au && u.raw[sizeof u.raw - 1u] == 0x5Au);
	}
}

/* 13, kpnp_client_demo_stats, by the size rule of kpnp_conn_stats: after a start the size is kept, the pad is 0 and
   budget is the buffer's size, the default worked out for a start that gave 0, and nothing past the first size is
   written; a size the rule refuses writes nothing (refused_sizes). The records and bytes are those take
   gives, the signature among the bytes and not the records, and the peak is at least each take. The figures stay
   after the recording ends and after a start that fails, until the next start; and after the connection ends. */
static void figures_after_a_start(void)
{
	union {
		kpnp_demo_rec_stats st;
		uint8_t raw[sizeof(kpnp_demo_rec_stats) + 16u];
	} u;
	kpnp_demo_rec_stats st;
	kpnp_demo_rec_stats kept;
	size_t before;
	size_t block;
	size_t largest;
	size_t i;

	hand_open(true);
	TEST_ASSERT(ch_signon(&g_h, 1u) == KPNP_OK);
	before = g_hand_alloc.live_bytes;
	TEST_ASSERT(kpnp_client_demo_start(g_h.c, 0u, g_h.now) == KPNP_OK);
	block = g_hand_alloc.live_bytes - before;
	memset(&u, 0xA5, sizeof u);
	u.st.size = (uint32_t)sizeof u.st;
	TEST_ASSERT(kpnp_client_demo_stats(g_h.c, &u.st) == KPNP_OK);
	TEST_CHECK(u.st.size == sizeof u.st && u.st.pad == 0u);
	TEST_CHECK_(u.st.budget < block && block - u.st.budget < 512u, "budget %llu of a block of %u bytes",
	            (unsigned long long)u.st.budget, (unsigned)block);
	TEST_CHECK(u.st.records >= 2u && u.st.bytes > 8u && u.st.held_peak == u.st.bytes && u.st.snapshots == 0u);
	for (i = sizeof u.st; i < sizeof u.raw; i++) {
		TEST_CHECK_(u.raw[i] == 0xA5u, "byte %u past the first size written", (unsigned)i);
	}
	refused_sizes();
	ch_at(&g_h, 1000u);
	TEST_ASSERT(ch_send(&g_h, KPNP_MSG_LEGACY, LEGACY_BODY, 2u) == KPNP_OK);
	ch_at(&g_h, 2000u);
	TEST_ASSERT(ch_send(&g_h, KPNP_MSG_LEGACY, LEGACY_BODY, 2u) == KPNP_OK);
	TEST_ASSERT(kpnp_client_demo_stop(g_h.c) == KPNP_OK);
	largest = take_pieces();
	kept = rec_stats();
	TEST_CHECK_(kept.records == kpnp_test_demo_count(file_span()), "%llu records, %u in the file",
	            (unsigned long long)kept.records, (unsigned)kpnp_test_demo_count(file_span()));
	TEST_CHECK_(kept.bytes == g_file_n, "%llu bytes, %u taken", (unsigned long long)kept.bytes, (unsigned)g_file_n);
	TEST_CHECK(kept.held_peak >= largest && kept.held_peak <= kept.bytes && kept.budget == u.st.budget);
	TEST_CHECK(kpnp_client_demo_start(g_h.c, 20u, g_h.now) == KPNP_E_NOMEM);
	st = rec_stats();
	TEST_CHECK(memcmp(&st, &kept, sizeof st) == 0);
	TEST_ASSERT(kpnp_client_demo_start(g_h.c, 100000u, g_h.now) == KPNP_OK);
	st = rec_stats();
	TEST_CHECK(st.budget == 100000u && st.held_peak == st.bytes && st.records < kept.records);
	ch_at(&g_h, 3000u);
	TEST_ASSERT(ch_send_close(&g_h, KPNP_CLOSE_FINISHED, "bye") == KPNP_OK);
	TEST_CHECK(ch_drain(&g_h, KPNP_CEV_CLOSED) == 1u);
	TEST_CHECK(take_all(g_h.c) == KPNP_EMPTY);
	kept = rec_stats();
	TEST_CHECK(kept.records == kpnp_test_demo_count(file_span()) && kept.bytes == g_file_n);
	TEST_CHECK(kept.budget == 100000u && kept.held_peak == g_file_n);
	hand_close();
}

/* 8.4, 13: snapshots counts each snapshot written once, however many records its parts took: a recording of
   snapshots of several parts, nothing taken until it ends, counts the whole snapshots of the file, its records, and
   its bytes, which all waited at once. */
static void figures_count_snapshots_once(void)
{
	krepl_alloc al = {&g_pair_alloc.port, pair_clean, &g_pair_alloc};
	kpnp_demo_rec_stats st;
	size_t whole;
	uint64_t t;

	kpnp_test_alloc_init(&g_pair_alloc, 0u, 0u);
	TEST_ASSERT(krepl_open_keep(&g_r, 31u, KPNP_MTU_MIN, 0u, &al) == KPNP_OK);
	for (t = 0u; t < WARM; t++) {
		TEST_ASSERT(krepl_tick(&g_r) == KPNP_OK && krepl_snapshot(&g_r) == KPNP_OK);
		krepl_pump(&g_r, 1u);
	}
	TEST_ASSERT(kpnp_client_demo_start(g_r.c.c, 0u, g_r.c.now) == KPNP_OK);
	for (t = 0u; t < TICKS; t++) {
		TEST_ASSERT(krepl_tick(&g_r) == KPNP_OK && krepl_snapshot(&g_r) == KPNP_OK);
		krepl_pump(&g_r, 1u);
	}
	krepl_pump(&g_r, 3u);
	TEST_ASSERT(kpnp_client_demo_stop(g_r.c.c) == KPNP_OK);
	TEST_ASSERT(take_all(g_r.c.c) == KPNP_EMPTY);
	read_snaps();
	whole = check_groups();
	TEST_CHECK(whole >= TICKS / 2u && g_snap_n > whole); /* some snapshot took more than one part */
	memset(&st, 0, sizeof st);
	st.size = (uint32_t)sizeof st;
	TEST_ASSERT(kpnp_client_demo_stats(g_r.c.c, &st) == KPNP_OK);
	TEST_CHECK_(st.snapshots == whole, "%llu snapshots, %u whole in the file", (unsigned long long)st.snapshots,
	            (unsigned)whole);
	TEST_CHECK(st.records == kpnp_test_demo_count(file_span()) && st.bytes == g_file_n);
	TEST_CHECK(st.held_peak == g_file_n && st.budget >= g_file_n);
	TEST_CHECK(krepl_close(&g_r));
}

TEST_LIST = {
	{"from_the_connections_start", from_the_connections_start},
	{"own_param_rate_as_sent", own_param_rate_as_sent},
	{"mid_level_start_set", mid_level_start_set},
	{"start_while_declaring", start_while_declaring},
	{"no_kept_values_no_start_in_a_level", no_kept_values_no_start_in_a_level},
	{"kept_values_within_their_room", kept_values_within_their_room},
	{"start_mid_level_full_manifest", start_mid_level_full_manifest},
	{"datagram_in_read_order", datagram_in_read_order},
	{"tap_order_and_end", tap_order_and_end},
	{"take_in_pieces", take_in_pieces},
	{"take_while_a_run_waits", take_while_a_run_waits},
	{"budget_and_states", budget_and_states},
	{"default_budget_of_the_limits", default_budget_of_the_limits},
	{"close_ends_in_order", close_ends_in_order},
	{"snapshots_whole_and_played_back", snapshots_whole_and_played_back},
	{"completing_record_holds_earlier_messages", completing_record_holds_earlier_messages},
	{"discarded_snap_between_parts", discarded_snap_between_parts},
	{"parts_of_other_snapshots_between", parts_of_other_snapshots_between},
	{"level_between_parts", level_between_parts},
	{"start_between_parts", start_between_parts},
	{"nobase_ask_again_after_each_based_snapshot", nobase_ask_again_after_each_based_snapshot},
	{"max_parts_snapshot_in_the_default_budget", max_parts_snapshot_in_the_default_budget},
	{"long_message_in_the_default_budget", long_message_in_the_default_budget},
	{"held_part_without_room", held_part_without_room},
	{"parts_directly_before_the_completing_snap", parts_directly_before_the_completing_snap},
	{"based_snapshot_left_out_while_waiting", based_snapshot_left_out_while_waiting},
	{"own_messages_not_recorded", own_messages_not_recorded},
	{"figures_after_a_start", figures_after_a_start},
	{"figures_count_snapshots_once", figures_count_snapshots_once},
	{NULL, NULL}
};
