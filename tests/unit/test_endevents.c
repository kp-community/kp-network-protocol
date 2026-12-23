/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.endevents: an endpoint's event bytes (src/endpoint/kpnp_endevents.h) and what the endpoints do with them,
   white-box: the store's ring of bytes; a server's event of a record kept as bytes and turned into the caller's row
   at next_event through its binding; such events dropped and counted in events_dropped when their level ends or
   their record cannot be read; the session's events held back while the store is full; the replication seams the
   pump feeds (the acknowledged declarations from delivery's stream 0, the send figures) and the direct queue's
   size. The session gives no event of a record yet, so the tests hand the server's sink one as the session will. */

#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "client_harness.h"
#include "base/kpnp_bytes.h"
#include "base/kpnp_names.h"
#include "conn/kpnp_session_decl.h"
#include "conn/kpnp_session_impl.h"
#include "endpoint/kpnp_client_impl.h"
#include "endpoint/kpnp_endevents.h"
#include "endpoint/kpnp_server_impl.h"
#include "kpnp/codec/control.h"
#include "kpnp/codec/decl.h"
#include "server_harness.h"

#define STEP_US UINT64_C(10000)

static sh g;

/* ---- the store ---- */

static kpnp_endev_ref put_of(kpnp_endevents *st, const char *text)
{
	kpnp_endev_ref r = {SIZE_MAX, 0u};

	TEST_CHECK(kpnp_endevents_put(st, kpnp_span_of(text, strlen(text)), &r));
	return r;
}

static bool holds(const kpnp_endevents *st, kpnp_endev_ref r, const char *text)
{
	kpnp_span b = kpnp_endevents_at(st, r);

	return b.n == strlen(text) && (b.n == 0u || memcmp(b.p, text, b.n) == 0);
}

/* 4.5, 6.4: the largest event lies in one message: the mtu sent directly, max_message in a stream, whose message
   is put together whole whatever the window. */
static void largest_from_limits(void)
{
	kpnp_delivery_limits l;

	memset(&l, 0, sizeof l);
	l.mtu = 1200u;
	l.window = 65536u;
	l.max_message = 4096u;
	TEST_CHECK(kpnp_endevents_largest(&l) == 4096u);
	l.window = 1000u;
	TEST_CHECK(kpnp_endevents_largest(&l) == 4096u);
	l.max_message = 70000u;
	TEST_CHECK(kpnp_endevents_largest(&l) == 70000u);
	l.max_message = 600u;
	TEST_CHECK(kpnp_endevents_largest(&l) == 1200u);
	TEST_CHECK(kpnp_endevents_bytes(9000u) == 18000u);
	TEST_CHECK(kpnp_endevents_bytes(SIZE_MAX) == SIZE_MAX);
}

/* The bytes come back in order; a copy that does not fit before the end starts at the front; room is for the
   largest event. */
static void store_ring_order_and_front(void)
{
	uint8_t buf[8];
	kpnp_endevents st;
	kpnp_endev_ref a;
	kpnp_endev_ref b;
	kpnp_endev_ref c;
	kpnp_endev_ref d;
	kpnp_endev_ref e;

	kpnp_endevents_init(&st, buf, 4u);
	TEST_CHECK(st.cap == 8u && kpnp_endevents_room(&st));
	TEST_CHECK(!kpnp_endevents_put(&st, kpnp_span_of("abcde", 5u), &a)); /* above the largest: never copied */
	TEST_CHECK(st.live == 0u && st.tail == 0u);
	a = put_of(&st, "abc");
	b = put_of(&st, "def");
	TEST_CHECK(a.at == 0u && b.at == 3u && !kpnp_endevents_room(&st));
	kpnp_endevents_pop(&st, a);
	TEST_CHECK(!kpnp_endevents_room(&st)); /* two at the end, three at the front */
	c = put_of(&st, "gh");
	TEST_CHECK(c.at == 6u && holds(&st, b, "def") && holds(&st, c, "gh"));
	kpnp_endevents_pop(&st, b);
	TEST_CHECK(kpnp_endevents_room(&st)); /* six at the front */
	d = put_of(&st, "ijkl");
	TEST_CHECK(d.at == 0u && st.wrapped && holds(&st, c, "gh") && holds(&st, d, "ijkl"));
	e = put_of(&st, "");
	TEST_CHECK(e.n == 0u && kpnp_endevents_at(&st, e).p == NULL);
	TEST_CHECK(!kpnp_endevents_room(&st));
	kpnp_endevents_pop(&st, c);
	TEST_CHECK(st.wrapped && st.head == 8u);
	kpnp_endevents_pop(&st, d);
	TEST_CHECK(!st.wrapped && st.head == 4u);
	kpnp_endevents_pop(&st, e);
	TEST_CHECK(st.live == 0u && st.head == 0u && st.tail == 0u && kpnp_endevents_room(&st));
}

/* ---- a server with a record's classes ---- */

/* "Count" in a U32 at offset 0 of a 4-byte row. */
static kpnp_field_bind count_bind(void)
{
	kpnp_field_bind f;

	memset(&f, 0, sizeof f);
	f.size = (uint32_t)sizeof f;
	f.ctype = KPNP_CT_U32;
	f.name = "Count";
	f.count = 1u;
	return f;
}

/* The server declares "kp.player" (1, kind 2), "kp.input" (2, kind 4) and "kp.ping" (3, kind 5), each with
   "Count". */
static kpnp_result server_classes(void)
{
	static const char *const names[3] = {"kp.player", "kp.input", "kp.ping"};
	static const uint64_t kinds[3] = {KPNP_KIND_PLAYER, KPNP_KIND_INPUT, KPNP_KIND_CLIENT_EVENT};
	static kpnp_field_bind f;
	static kpnp_field_desc d[3];
	kpnp_class_desc c[3];
	size_t i;

	f = count_bind();
	memset(d, 0, sizeof d);
	memset(c, 0, sizeof c);
	for (i = 0u; i < 3u; i++) {
		d[i].size = (uint32_t)sizeof d[i];
		d[i].bind = &f;
		c[i].size = (uint32_t)sizeof c[i];
		c[i].id = kpnp_class_id_of((uint32_t)i + 1u);
		c[i].kind = kinds[i];
		c[i].rate = kinds[i] == KPNP_KIND_CLIENT_EVENT ? 10u : 0u; /* 7.2: a client event class's rate */
		c[i].name = names[i];
		c[i].row_size = 4u;
		c[i].fields = &d[i];
		c[i].field_count = 1u;
	}
	return kpnp_server_classes(g.s, c, 3u);
}

/* A server with one connection that has been sent the level of server_classes; its slot. */
static kpnp_srv_slot *server_at_level(sh_client *c)
{
	kpnp_srv_slot *x;

	sh_config(&g, 1u);
	if (sh_create(&g, KPNP_LEVEL_OPEN) != KPNP_OK || server_classes() != KPNP_OK ||
	    sh_connected(&g, c, 1u, 1000u) != KPNP_OK ||
	    kpnp_server_level(g.s, c->cid, kpnp_entity_of(1u)) != KPNP_OK) {
		return NULL;
	}
	(void)sh_poll_all(&g, c->cid);
	(void)sh_drain(&g, 0u);
	x = kpnp_srv_lookup(g.s, c->cid);
	return x;
}

/* The bytes of one record of shape, of class id, with "Count" n, from zero. */
static size_t record_of(uint32_t shape, uint32_t id, uint64_t n, uint8_t *out, size_t cap)
{
	const kpnp_srv_class *k = kpnp_srv_class_of(g.s, kpnp_class_id_of(id));
	kpnp_wval row[KPNP_CLASS_MAX_FIELDS];
	kpnp_record rec;
	size_t len = 0u;

	if (k == NULL) {
		return 0u;
	}
	memset(row, 0, sizeof row);
	memset(&rec, 0, sizeof rec);
	rec.size = (uint32_t)sizeof rec;
	rec.shape = shape;
	rec.start = KPNP_START_ZERO;
	row[0].v = n;
	if (kpnp_record_diff(&rec, k->cls, NULL, row, &rec.head) != KPNP_OK ||
	    kpnp_record_write(&rec, k->cls, NULL, row, kpnp_mspan_of(out, cap), &len) != KPNP_OK) {
		return 0u;
	}
	return len;
}

/* The session's event of a record, as the input and events areas give it, handed to the server's sink. */
static void record_to_sink(kpnp_srv_slot *x, kpnp_session_ev_kind kind, kpnp_span record, uint64_t cmd)
{
	kpnp_session_event v;

	memset(&v, 0, sizeof v);
	v.kind = kind;
	v.record = record;
	v.cmd = kpnp_cmd_num_of(cmd);
	kpnp_srv_record_in(g.s, x, &v);
}

static uint64_t events_dropped(kpnp_conn_id c)
{
	kpnp_conn_stats st;

	memset(&st, 0, sizeof st);
	st.size = (uint32_t)sizeof st;
	return kpnp_server_conn_stats(g.s, c, &st) == KPNP_OK ? st.events_dropped : UINT64_MAX;
}

/* 10, 9.5: an INPUT's command and a CEVENT's record become the caller's rows of their classes at next_event, and
   the record's bytes are no longer needed then. */
static void record_converted_at_next_event(void)
{
	uint8_t b[64];
	uint32_t count = 0u;
	sh_client c;
	kpnp_srv_slot *x = server_at_level(&c);
	size_t n;

	TEST_ASSERT(x != NULL);
	if (x == NULL) {
		return;
	}
	n = record_of(KPNP_SHAPE_COMMAND, 2u, 7u, b, sizeof b);
	TEST_ASSERT(n != 0u);
	record_to_sink(x, KPNP_SESEV_INPUT, kpnp_span_of(b, n), 3u);
	n = record_of(KPNP_SHAPE_CEVENT, 3u, 9u, b, sizeof b);
	TEST_ASSERT(n != 0u);
	record_to_sink(x, KPNP_SESEV_CEVENT, kpnp_span_of(b, n), 0u);
	memset(b, 0, sizeof b); /* the bytes were copied into the store */
	TEST_ASSERT(sh_next(&g) == KPNP_OK);
	TEST_CHECK(g.ev.kind == KPNP_SEV_INPUT && g.ev.u.input.cmd.v == 3u && g.ev.u.input.row.n == 4u);
	if (g.ev.u.input.row.n == 4u) {
		memcpy(&count, g.ev.u.input.row.p, 4u);
	}
	TEST_CHECK(count == 7u);
	TEST_ASSERT(sh_next(&g) == KPNP_OK);
	TEST_CHECK(g.ev.kind == KPNP_SEV_CEVENT && g.ev.u.cevent.cls.v == 3u && g.ev.u.cevent.row.n == 4u);
	if (g.ev.u.cevent.row.n == 4u) {
		memcpy(&count, g.ev.u.cevent.row.p, 4u);
	}
	TEST_CHECK(count == 9u);
	TEST_CHECK(g.s->store.live == 0u && events_dropped(c.cid) == 0u);
	TEST_CHECK(sh_next(&g) == KPNP_EMPTY);
	TEST_CHECK(sh_destroy(&g));
}

/* A COMMAND read through ctx, from zero. */
static kpnp_result read_command(const kpnp_rec_ctx *ctx, kpnp_span record)
{
	kpnp_wval row[KPNP_CLASS_MAX_FIELDS];
	kpnp_record rec;
	size_t used = 0u;

	memset(&rec, 0, sizeof rec);
	rec.size = (uint32_t)sizeof rec;
	rec.shape = KPNP_SHAPE_COMMAND;
	rec.start = KPNP_START_ZERO;
	return kpnp_record_read(record, ctx, &rec, row, &used);
}

/* kpnp/kpnp.h, "The end of a level": an event of a record still queued when a level begins is dropped untaken and
   counted, and one that arrives for the ended level too; the arena its class was in is reset without the event
   reading it (the sanitizer build sees any read). */
static void level_change_drops_queued_records(void)
{
	uint8_t b[64];
	sh_client c;
	kpnp_srv_slot *x = server_at_level(&c);
	size_t n;

	TEST_ASSERT(x != NULL);
	if (x == NULL) {
		return;
	}
	n = record_of(KPNP_SHAPE_COMMAND, 2u, 5u, b, sizeof b);
	TEST_ASSERT(n != 0u);
	record_to_sink(x, KPNP_SESEV_INPUT, kpnp_span_of(b, n), 1u);
	record_to_sink(x, KPNP_SESEV_INPUT, kpnp_span_of(b, n), 2u);
	TEST_CHECK(events_dropped(c.cid) == 0u);
	TEST_ASSERT(sh_level(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_CHECK(events_dropped(c.cid) == 2u);
	record_to_sink(x, KPNP_SESEV_INPUT, kpnp_span_of(b, n), 3u); /* the level it belongs to has ended */
	TEST_CHECK(events_dropped(c.cid) == 3u);
	/* the superseded level's context: no class, no input class, so its COMMAND reads as of no class */
	TEST_CHECK(x->lvl[x->lvl_cur].ctx.input_class == NULL);
	TEST_CHECK(x->lvl[x->lvl_cur].ctx.class_of(x->lvl[x->lvl_cur].ctx.user, kpnp_class_id_of(2u)) == NULL);
	TEST_CHECK(read_command(&x->lvl[x->lvl_cur].ctx, kpnp_span_of(b, n)) == KPNP_E_RANGE);
	TEST_CHECK(sh_next(&g) == KPNP_EMPTY);
	TEST_CHECK(g.s->store.live == 0u && g.s->ring.n == 0u);
	TEST_CHECK(sh_destroy(&g));
}

/* A record its level's classes cannot read (trailing bytes, an unknown class) is dropped at next_event and counted;
   the events around it are given. */
static void unreadable_record_dropped(void)
{
	uint8_t b[64];
	uint8_t bad[4] = {0x63u, 0u, 0u, 0u}; /* class 99 */
	sh_client c;
	kpnp_srv_slot *x = server_at_level(&c);
	size_t n;

	TEST_ASSERT(x != NULL);
	if (x == NULL) {
		return;
	}
	n = record_of(KPNP_SHAPE_COMMAND, 2u, 5u, b, sizeof b);
	TEST_ASSERT(n != 0u && n < sizeof b);
	b[n] = 0u;
	record_to_sink(x, KPNP_SESEV_INPUT, kpnp_span_of(b, n + 1u), 1u);
	record_to_sink(x, KPNP_SESEV_CEVENT, kpnp_span_of(bad, sizeof bad), 0u);
	record_to_sink(x, KPNP_SESEV_INPUT, kpnp_span_of(b, n), 2u);
	TEST_ASSERT(sh_next(&g) == KPNP_OK);
	TEST_CHECK(g.ev.kind == KPNP_SEV_INPUT && g.ev.u.input.cmd.v == 2u);
	TEST_CHECK(events_dropped(c.cid) == 2u);
	TEST_CHECK(sh_next(&g) == KPNP_EMPTY);
	TEST_CHECK(sh_destroy(&g));
}

/* kpnp_endpump.h, Room: with the store full the session's events wait in the session, the connection backlogged;
   once the caller has taken what held the bytes, next_event hands them up in order. */
static void full_store_holds_events_back(void)
{
	static uint8_t big[262144];
	kpnp_command m;
	uint8_t body[64];
	size_t len = 0u;
	sh_client c;
	kpnp_srv_slot *x = server_at_level(&c);
	kpnp_endev_ref held[2];
	size_t largest;

	TEST_ASSERT(x != NULL);
	if (x == NULL) {
		return;
	}
	largest = g.s->store.largest;
	TEST_ASSERT(largest <= sizeof big);
	TEST_CHECK(kpnp_endevents_put(&g.s->store, kpnp_span_of(big, largest), &held[0]));
	TEST_CHECK(kpnp_endevents_put(&g.s->store, kpnp_span_of(big, largest), &held[1]));
	TEST_CHECK(!kpnp_endevents_room(&g.s->store));
	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	m.text = kpnp_span_of("say hi", 6u);
	TEST_ASSERT(kpnp_command_write(&m, kpnp_mspan_of(body, sizeof body), &len) == KPNP_OK);
	TEST_CHECK(sh_send(&g, &c, KPNP_MSG_COMMAND, body, len) == KPNP_OK);
	sh_at(&g, 1000000u); /* 10: the hold of a second is over at the next poll */
	(void)sh_poll_all(&g, c.cid);
	TEST_CHECK(x->conn.events_wait && x->conn.backlog);
	TEST_CHECK(sh_next(&g) == KPNP_EMPTY); /* still no room */
	kpnp_endevents_pop(&g.s->store, held[0]);
	kpnp_endevents_pop(&g.s->store, held[1]);
	TEST_ASSERT(sh_next(&g) == KPNP_OK);
	TEST_CHECK(g.ev.kind == KPNP_SEV_COMMAND && g.ev.u.command.text.n == 6u);
	TEST_CHECK(!x->conn.events_wait && !x->conn.backlog);
	TEST_CHECK(sh_destroy(&g));
}

/* ---- a real client beside the server ---- */

/* The client, its address as the server sees it and its connection. */
typedef struct tpair {
	ch c;
	kpnp_addr from;
	kpnp_conn_id cid;
} tpair;

static tpair tp;

/* rounds steps of 10 ms: every datagram each side has is given to the other, then the events are taken. */
static void pair_pump(size_t rounds)
{
	size_t k;

	for (k = 0u; k < rounds; k++) {
		sh_out o;

		while (ch_poll(&tp.c, &o) == KPNP_OK) {
			(void)sh_dgram(&g, &tp.from, kpnp_span_of(o.b, o.n));
		}
		while (sh_poll(&g, tp.cid, &o) == KPNP_OK) {
			(void)ch_dgram(&tp.c, kpnp_span_of(o.b, o.n));
		}
		(void)sh_drain(&g, 0u);
		(void)ch_drain(&tp.c, 0u);
		ch_at(&tp.c, STEP_US);
		sh_at(&g, STEP_US);
	}
}

/* A server of own mtu server_mtu with server_classes, and a client of mtu 1392, connected (CONNECTED taken on
   both sides); the server's slot of it, or NULL. */
static kpnp_srv_slot *pair_open(uint32_t server_mtu)
{
	static const char req[] = "\xff\xff\xff\xff"
	                          "connect 32 1234 5678 \"\\name\\x\" kpnp=1\n";
	char line[KPNP_ANSWER_TEXT_MAX + 16u];
	kpnp_connect_req q;
	kpnp_connect_ans ans;

	memset(&tp, 0, sizeof tp);
	sh_config(&g, 1u);
	g.lim.mtu = server_mtu;
	ch_config(&tp.c);
	tp.c.lim.mtu = KPNP_MTU_MAX;
	if (sh_create(&g, KPNP_LEVEL_OPEN) != KPNP_OK || server_classes() != KPNP_OK || ch_create(&tp.c) != KPNP_OK ||
	    ch_word(&tp.c, sizeof req - 1u) != KPNP_OK) {
		return NULL;
	}
	tp.from.size = (uint32_t)sizeof tp.from;
	tp.from.family = KPNP_AF_LOCAL;
	tp.from.port = 27901u;
	memset(&q, 0, sizeof q);
	q.size = (uint32_t)sizeof q;
	q.request = kpnp_span_of(req, sizeof req - 1u);
	q.from = &tp.from;
	memset(&ans, 0, sizeof ans);
	ans.size = (uint32_t)sizeof ans;
	if (kpnp_server_connect(g.s, &q, g.now, &ans) != KPNP_OK || ans.kind != KPNP_ANS_ACCEPT) {
		return NULL;
	}
	tp.cid = ans.conn;
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): the next copy adds the tokens and the zero */
	memcpy(line, "client_connect", 14u);
	memcpy(line + 14u, ans.text, (size_t)ans.len + 1u);
	if (ch_answer(&tp.c, KPNP_AIN_CLIENT_CONNECT, line) != KPNP_OK) {
		return NULL;
	}
	pair_pump(10u);
	return kpnp_srv_lookup(g.s, tp.cid);
}

static bool pair_close(void)
{
	bool c = ch_destroy(&tp.c);

	return sh_destroy(&g) && c;
}

/* ---- the seams the pump feeds ---- */

/* The send figures in the units kpnp_session_snap_tx.h states, from delivery, with the peer's mtu above the own:
   the direct queue, sized for the largest mtu, takes two snapshots of four parts at the peer's. */
static void send_room_from_delivery(void)
{
	kpnp_session_send_room room;
	kpnp_srv_slot *x = pair_open(600u);
	size_t credit;

	TEST_ASSERT(x != NULL);
	if (x == NULL) {
		return;
	}
	kpnp_endpump_send_room(&x->conn, g.now, &room);
	TEST_CHECK(room.direct_max == kpnp_delivery_direct_max(x->conn.d) && room.direct_max > 1200u);
	TEST_CHECK(room.room == (uint64_t)kpnp_delivery_direct_room(x->conn.d));
	TEST_CHECK(room.room >= 8u * ((uint64_t)room.direct_max + room.entry));
	TEST_CHECK(room.header == KPNP_HEADER_WITH_ACK && room.entry == KPNP_DELIVERY_DIRECT_ENTRY);
	credit = kpnp_delivery_credit(x->conn.d, g.now);
	TEST_CHECK(room.credit == (credit == SIZE_MAX ? UINT64_MAX : (uint64_t)credit)); /* no limit stays no limit */
	TEST_CHECK(pair_close());
}

/* 7.5, 8.5: delivery's acknowledged offset of stream 0 drives the declarations acknowledged to the level batch's
   count: the session counts each body framed (6.2) as delivery's stream does. */
static void decl_acked_follows_delivery(void)
{
	kpnp_srv_slot *x = pair_open(1200u);

	TEST_ASSERT(x != NULL);
	if (x == NULL) {
		return;
	}
	TEST_ASSERT(kpnp_server_level(g.s, tp.cid, kpnp_entity_of(1u)) == KPNP_OK);
	TEST_CHECK(kpnp_session_decl_acked(x->conn.sess) == 0u);
	pair_pump(30u);
	/* LEVEL and the three CLASSDEF, all acknowledged; READY is not a declaration */
	TEST_CHECK(kpnp_session_decl_acked(x->conn.sess) == 4u);
	TEST_CHECK(kpnp_delivery_unacked(x->conn.d, kpnp_stream_id_of(0u)).v == x->conn.sess->s0_end.v);
	TEST_CHECK(pair_close());
}

/* REQ-CLASS-015: a direct EVENT too large for a datagram goes on stream 0 before the level's declarations; its
   bytes count in stream 0 for the session, so the declarations are acknowledged only with the bytes before them. */
static void oversize_direct_counts_in_s0(void)
{
	static uint8_t body[3000]; /* serial 0: the client discards it as of no level */
	kpnp_session_action *a;
	kpnp_conn_stats st;
	kpnp_srv_slot *x = pair_open(1200u);
	uint64_t before;

	TEST_ASSERT(x != NULL);
	if (x == NULL) {
		return;
	}
	before = x->conn.sess->s0_end.v;
	a = kpnp_session_act(x->conn.sess, KPNP_SACT_SEND_DIRECT, kpnp_msg_type_of(KPNP_MSG_EVENT));
	a->body = kpnp_span_of(body, sizeof body);
	kpnp_srv_drain(g.s, x);
	TEST_CHECK(x->conn.sess->s0_end.v == before + kpnp_framed_size(kpnp_msg_type_of(KPNP_MSG_EVENT), sizeof body));
	memset(&st, 0, sizeof st);
	st.size = (uint32_t)sizeof st;
	TEST_CHECK(kpnp_server_conn_stats(g.s, tp.cid, &st) == KPNP_OK && st.direct_to_stream == 1u);
	TEST_ASSERT(kpnp_server_level(g.s, tp.cid, kpnp_entity_of(1u)) == KPNP_OK);
	/* acknowledged up to the end of the EVENT only: no declaration */
	TEST_CHECK(kpnp_session_note_s0_acked(x->conn.sess, kpnp_stream_off_of(x->conn.sess->s0_end.v - 1u)) == KPNP_OK);
	TEST_CHECK(kpnp_session_decl_acked(x->conn.sess) == 0u);
	pair_pump(30u);
	TEST_CHECK(kpnp_session_decl_acked(x->conn.sess) == 4u);
	TEST_CHECK(kpnp_delivery_unacked(x->conn.d, kpnp_stream_id_of(0u)).v == x->conn.sess->s0_end.v);
	TEST_CHECK(pair_close());
}

/* The client's sink as the session's areas will give it: a unit's bytes and a table read when they are given; an
   EVENT whose binding the client cannot have dropped and counted; the EVENTs still waiting at a LEVEL dropped and
   counted. */
static void client_events_of_bytes(void)
{
	kpnp_session_event v;
	kpnp_conn_stats st;
	kpnp_tabledef t;
	kpnp_level lv;
	uint8_t def[64];
	size_t len = 0u;
	kpnp_client *c;

	TEST_ASSERT(pair_open(1200u) != NULL);
	c = tp.c.c;
	memset(&v, 0, sizeof v);
	v.kind = KPNP_SESEV_GAME_BYTES;
	v.type = kpnp_msg_type_of(KPNP_MSG_LEGACY);
	v.record = kpnp_span_of("ab", 2u);
	kpnp_cli_sink(c, &v);
	TEST_ASSERT(ch_next(&tp.c) == KPNP_OK);
	TEST_CHECK(tp.c.ev.kind == KPNP_CEV_GAME_BYTES && tp.c.ev.u.game_bytes.kind == KPNP_GB_LEGACY);
	TEST_CHECK(tp.c.ev.u.game_bytes.unit.n == 2u && memcmp(tp.c.ev.u.game_bytes.unit.p, "ab", 2u) == 0);
	memset(&t, 0, sizeof t);
	t.size = (uint32_t)sizeof t;
	t.id = kpnp_table_id_of(3u);
	t.entries = 4u;
	t.length = 8u;
	TEST_ASSERT(kpnp_name_from_cstr("kp.skins", &t.name) == KPNP_OK);
	TEST_ASSERT(kpnp_tabledef_write(&t, kpnp_mspan_of(def, sizeof def), &len) == KPNP_OK);
	v.kind = KPNP_SESEV_TABLE;
	v.record = kpnp_span_of(def, len);
	kpnp_cli_sink(c, &v);
	TEST_ASSERT(ch_next(&tp.c) == KPNP_OK);
	TEST_CHECK(tp.c.ev.kind == KPNP_CEV_TABLE && tp.c.ev.u.table.id.v == 3u && tp.c.ev.u.table.entries == 4u);
	TEST_CHECK(tp.c.ev.u.table.length == 8u && tp.c.ev.u.table.name.len == 8u);
	v.kind = KPNP_SESEV_EVENT;
	v.record = kpnp_span_of("\x03\x00", 2u);
	kpnp_cli_sink(c, &v);
	TEST_CHECK(ch_next(&tp.c) == KPNP_EMPTY);
	kpnp_cli_sink(c, &v);
	memset(&lv, 0, sizeof lv);
	lv.size = (uint32_t)sizeof lv;
	memset(&v, 0, sizeof v);
	v.kind = KPNP_SESEV_LEVEL;
	v.serial = kpnp_level_serial_of(2u);
	v.level = &lv;
	kpnp_cli_sink(c, &v);
	TEST_ASSERT(ch_next(&tp.c) == KPNP_OK);
	TEST_CHECK(tp.c.ev.kind == KPNP_CEV_LEVEL);
	memset(&st, 0, sizeof st);
	st.size = (uint32_t)sizeof st;
	TEST_CHECK(kpnp_client_conn_stats(c, &st) == KPNP_OK && st.events_dropped == 2u);
	TEST_CHECK(c->store.live == 0u);
	TEST_CHECK(pair_close());
}

TEST_LIST = {
	{"largest_from_limits", largest_from_limits},
	{"store_ring_order_and_front", store_ring_order_and_front},
	{"record_converted_at_next_event", record_converted_at_next_event},
	{"level_change_drops_queued_records", level_change_drops_queued_records},
	{"unreadable_record_dropped", unreadable_record_dropped},
	{"full_store_holds_events_back", full_store_holds_events_back},
	{"send_room_from_delivery", send_room_from_delivery},
	{"decl_acked_follows_delivery", decl_acked_follows_delivery},
	{"oversize_direct_counts_in_s0", oversize_direct_counts_in_s0},
	{"client_events_of_bytes", client_events_of_bytes},
	{NULL, NULL}
};
