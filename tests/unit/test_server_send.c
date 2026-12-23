/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.server_send: kpnp_server_send_event and kpnp_client_cevent on a real server and a real client joined in
   memory (KPNP_AF_LOCAL), over the harnesses of server_harness.h and client_harness.h, signed on to a level that
   declares an event class and two client event classes of a mod: the event and its row, tick and "predicted" at
   the client; records joined until the poll, the bytes held left out of the room figures the endpoint gives
   (white-box), stream 0's in order; before ENTER; the refusals; a class declared after READY on stream 0 until it
   is acknowledged; the client dropping a level's events at the next LEVEL; the client's scratch row of an event
   taken with the level's classes, so that no event needs memory when it is given; KPNP_E_BUFFER and KPNP_E_LIMIT
   of both calls and the server's KPNP_E_NOMEM; and the client's events at the server, within their rate. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "client_harness.h"
#include "conn/kpnp_session_decl.h"
#include "conn/kpnp_session_events.h"
#include "endpoint/kpnp_client_impl.h"
#include "endpoint/kpnp_server_impl.h"
#include "server_harness.h"

#define STEP_US UINT64_C(10000)
#define ROUNDS 10u
#define BOOM 3u    /* kind 3: MYMOD_n, MYMOD_who (an entity) */
#define SAY 5u     /* kind 5, rate 2: MYMOD_n */
#define QUIET 6u   /* kind 5, rate 2, no binding on the client */
#define BLOB 7u    /* kind 3: MYMOD_data, bytes */
#define BIG 8u     /* kind 5, rate 2: MYMOD_data, bytes */
#define LATE 9u    /* kind 3, declared after READY: MYMOD_n */
#define BLOB_CAP 5000u
#define ENTITIES 2048u

typedef struct boom_row {
	uint32_t n;
	uint32_t who;
} boom_row;

typedef struct say_row {
	uint32_t n;
} say_row;

/* A row of one bytes field: its length, then its bytes. */
typedef struct blob_row {
	uint32_t len;
	uint8_t data[BLOB_CAP];
} blob_row;

static const char request[] = "\xff\xff\xff\xff"
                              "connect 32 1234 5678 \"\\name\\x\" kpnp=1\n";

static sh g_s;
static ch g_c;
static kpnp_addr g_from;
static kpnp_conn_id g_cid;
static kpnp_field_bind g_sbind[4];
static kpnp_field_desc g_sfield[4];
static kpnp_field_bind g_cbind[4];
static blob_row g_blob;
static uint32_t g_got_n[32]; /* MYMOD_n of the client's events, in the order taken */
static size_t g_got_k;
static size_t g_cev[32];
static size_t g_sev[16];
static boom_row g_got;
static kpnp_ev_closed g_closed; /* the client's CLOSED event */
static kpnp_client_event g_event;
static kpnp_server_event g_cevent;

static kpnp_field_bind bind_u32(const char *name, size_t offset)
{
	kpnp_field_bind b;

	memset(&b, 0, sizeof b);
	b.size = (uint32_t)sizeof b;
	b.ctype = KPNP_CT_U32;
	b.name = name;
	b.offset = offset;
	b.count = 1u;
	return b;
}

static kpnp_class_desc class_desc(uint32_t id, uint64_t kind, uint64_t rate, const char *name)
{
	kpnp_class_desc c;

	memset(&c, 0, sizeof c);
	c.size = (uint32_t)sizeof c;
	c.id = kpnp_class_id_of(id);
	c.kind = kind;
	c.rate = rate;
	c.name = name;
	return c;
}

/* A bytes member of BLOB_CAP bytes at the start of a blob_row. */
static kpnp_field_bind bind_blob(void)
{
	kpnp_field_bind b;

	memset(&b, 0, sizeof b);
	b.size = (uint32_t)sizeof b;
	b.ctype = KPNP_CT_BYTES;
	b.name = "MYMOD_data";
	b.count = 1u;
	b.capacity = BLOB_CAP;
	return b;
}

/* The server's classes: a player and an input class with no fields, MYMOD_boom, MYMOD_say, MYMOD_quiet, and the
   blob classes MYMOD_blob (kind 3) and MYMOD_big (kind 5). */
static kpnp_result server_classes(void)
{
	kpnp_class_desc c[7];
	size_t i;

	g_sbind[0] = bind_u32("MYMOD_n", offsetof(boom_row, n));
	g_sbind[1] = bind_u32("MYMOD_who", offsetof(boom_row, who));
	g_sbind[2] = bind_u32("MYMOD_n", 0u);
	g_sbind[3] = bind_blob();
	memset(g_sfield, 0, sizeof g_sfield);
	for (i = 0u; i < 4u; i++) {
		g_sfield[i].size = (uint32_t)sizeof g_sfield[i];
		g_sfield[i].bind = &g_sbind[i];
	}
	g_sfield[1].enc = 5u;
	g_sfield[3].form = 2u;
	g_sfield[3].param = BLOB_CAP;
	c[0] = class_desc(1u, KPNP_KIND_PLAYER, 0u, "kp.player");
	c[1] = class_desc(2u, KPNP_KIND_INPUT, 0u, "kp.input");
	c[2] = class_desc(BOOM, KPNP_KIND_EVENT, 0u, "MYMOD_boom");
	c[2].row_size = sizeof(boom_row);
	c[2].fields = g_sfield;
	c[2].field_count = 2u;
	c[3] = class_desc(SAY, KPNP_KIND_CLIENT_EVENT, 2u, "MYMOD_say");
	c[3].row_size = sizeof(say_row);
	c[3].fields = &g_sfield[2];
	c[3].field_count = 1u;
	c[4] = class_desc(QUIET, KPNP_KIND_CLIENT_EVENT, 2u, "MYMOD_quiet");
	c[4].row_size = sizeof(say_row);
	c[4].fields = &g_sfield[2];
	c[4].field_count = 1u;
	c[5] = class_desc(BLOB, KPNP_KIND_EVENT, 0u, "MYMOD_blob");
	c[5].row_size = sizeof(blob_row);
	c[5].fields = &g_sfield[3];
	c[5].field_count = 1u;
	c[6] = class_desc(BIG, KPNP_KIND_CLIENT_EVENT, 2u, "MYMOD_big");
	c[6].row_size = sizeof(blob_row);
	c[6].fields = &g_sfield[3];
	c[6].field_count = 1u;
	return kpnp_server_classes(g_s.s, c, 7u);
}

static kpnp_class_bind class_bind(uint64_t kind, const char *name, size_t row_size, size_t first, size_t n)
{
	kpnp_class_bind b;

	memset(&b, 0, sizeof b);
	b.size = (uint32_t)sizeof b;
	b.kind = kind;
	b.class_name = name;
	b.row_size = row_size;
	b.fields = n != 0u ? &g_cbind[first] : NULL;
	b.field_count = n;
	return b;
}

/* The client's bindings: the player and the input class with no member, MYMOD_boom, MYMOD_say and MYMOD_big. */
static kpnp_result client_binds(void)
{
	kpnp_class_bind b[5];

	g_cbind[0] = bind_u32("MYMOD_n", offsetof(boom_row, n));
	g_cbind[1] = bind_u32("MYMOD_who", offsetof(boom_row, who));
	g_cbind[2] = bind_u32("MYMOD_n", 0u);
	g_cbind[3] = bind_blob();
	b[0] = class_bind(KPNP_KIND_PLAYER, NULL, 0u, 0u, 0u);
	b[1] = class_bind(KPNP_KIND_INPUT, NULL, 0u, 0u, 0u);
	b[2] = class_bind(KPNP_KIND_EVENT, "MYMOD_boom", sizeof(boom_row), 0u, 2u);
	b[3] = class_bind(KPNP_KIND_CLIENT_EVENT, "MYMOD_say", sizeof(say_row), 2u, 1u);
	b[4] = class_bind(KPNP_KIND_CLIENT_EVENT, "MYMOD_big", sizeof(blob_row), 3u, 1u);
	return kpnp_client_bind(g_c.c, b, 5u);
}

static void take_client_events(void)
{
	while (ch_next(&g_c) == KPNP_OK) {
		g_cev[g_c.ev.kind < 32u ? g_c.ev.kind : 0u]++;
		if (g_c.ev.kind == KPNP_CEV_CLOSED) {
			g_closed = g_c.ev.u.closed;
		}
		if (g_c.ev.kind == KPNP_CEV_EVENT) {
			g_event = g_c.ev;
			TEST_ASSERT(g_event.u.event.row.n == sizeof g_got);
			memcpy(&g_got, g_event.u.event.row.p, sizeof g_got);
			if (g_got_k < sizeof g_got_n / sizeof g_got_n[0]) {
				g_got_n[g_got_k++] = g_got.n;
			}
		}
	}
}

/* rounds steps of 10 ms: every datagram each side has is given to the other, then the events are taken (the
   client's only when take_client is set). */
static void pump_with(size_t rounds, bool take_client)
{
	size_t k;

	for (k = 0u; k < rounds; k++) {
		sh_out o;

		while (ch_poll(&g_c, &o) == KPNP_OK) {
			(void)sh_dgram(&g_s, &g_from, kpnp_span_of(o.b, o.n));
		}
		while (sh_poll(&g_s, g_cid, &o) == KPNP_OK) {
			(void)ch_dgram(&g_c, kpnp_span_of(o.b, o.n));
		}
		while (sh_next(&g_s) == KPNP_OK) {
			g_sev[g_s.ev.kind < 16u ? g_s.ev.kind : 0u]++;
			if (g_s.ev.kind == KPNP_SEV_CEVENT) {
				g_cevent = g_s.ev;
			}
		}
		if (take_client) {
			take_client_events();
		}
		ch_at(&g_c, STEP_US);
		sh_at(&g_s, STEP_US);
	}
}

static void pump(size_t rounds)
{
	pump_with(rounds, true);
}

/* The connect exchange: the server's answer given to the client as its engine reads it. */
static kpnp_result pair_connect(void)
{
	char line[KPNP_ANSWER_TEXT_MAX + 16u];
	kpnp_connect_req q;
	kpnp_connect_ans ans;
	kpnp_result r = ch_word(&g_c, sizeof request - 1u);

	memset(&q, 0, sizeof q);
	q.size = (uint32_t)sizeof q;
	q.request = kpnp_span_of(request, sizeof request - 1u);
	q.from = &g_from;
	memset(&ans, 0, sizeof ans);
	ans.size = (uint32_t)sizeof ans;
	if (r == KPNP_OK) {
		r = kpnp_server_connect(g_s.s, &q, g_s.now, &ans);
	}
	if (r != KPNP_OK || ans.kind != KPNP_ANS_ACCEPT) {
		return r != KPNP_OK ? r : KPNP_E_STATE;
	}
	g_cid = ans.conn;
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): the next copy adds the tokens and the zero */
	memcpy(line, "client_connect", 14u);
	memcpy(line + 14u, ans.text, (size_t)ans.len + 1u);
	return ch_answer(&g_c, KPNP_AIN_CLIENT_CONNECT, line);
}

/* The pair, of the configurations g_s and g_c hold, at the client's READY of level 1 (entered too when enter),
   its first datagrams acknowledged. */
static void pair_open_configured(bool enter)
{
	memset(g_cev, 0, sizeof g_cev);
	memset(g_sev, 0, sizeof g_sev);
	g_got_k = 0u;
	memset(&g_from, 0, sizeof g_from);
	g_from.size = (uint32_t)sizeof g_from;
	g_from.family = KPNP_AF_LOCAL;
	g_from.port = 27901u;
	TEST_ASSERT(sh_create(&g_s, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(ch_create(&g_c) == KPNP_OK);
	TEST_ASSERT(server_classes() == KPNP_OK);
	TEST_ASSERT(client_binds() == KPNP_OK);
	TEST_ASSERT(pair_connect() == KPNP_OK);
	pump(ROUNDS);
	TEST_ASSERT(kpnp_server_level(g_s.s, g_cid, kpnp_entity_of(1u)) == KPNP_OK);
	pump(ROUNDS);
	TEST_ASSERT(g_cev[KPNP_CEV_READY] == 1u);
	if (enter) {
		TEST_ASSERT(kpnp_client_enter(g_c.c, kpnp_level_serial_of(1u)) == KPNP_OK);
		pump(ROUNDS);
		TEST_ASSERT(g_sev[KPNP_SEV_ENTER] == 1u);
	}
}

/* pair_open_configured with the harnesses' configurations. */
static void pair_open(bool enter)
{
	sh_config(&g_s, 1u);
	ch_config(&g_c);
	pair_open_configured(enter);
}

static void pair_close(void)
{
	TEST_CHECK(ch_destroy(&g_c));
	TEST_CHECK(sh_destroy(&g_s));
}

static kpnp_event_out event_out(const boom_row *row, uint64_t tick, bool reliable)
{
	kpnp_event_out e;

	memset(&e, 0, sizeof e);
	e.size = (uint32_t)sizeof e;
	e.cls = kpnp_class_id_of(BOOM);
	e.tick = kpnp_tick_of(tick);
	e.row = row;
	e.reliable = reliable ? 1u : 0u;
	return e;
}

static kpnp_result send_boom(uint32_t n, uint64_t tick, bool reliable)
{
	boom_row row = {n, 7u};
	kpnp_event_out e = event_out(&row, tick, reliable);

	return kpnp_server_send_event(g_s.s, g_cid, &e);
}

/* ---- the server's events ---- */

/* 9.1, REQ-EVENT-002: a reliable and an unreliable event reach the client with their row and tick, each way's
   records of one tick joined until the poll; until then their bytes are left out of the room figures. */
static void events_reach_the_client(void)
{
	const kpnp_srv_slot *x;
	uint64_t s0_before;
	uint64_t direct_before;
	kpnp_session_held h;

	pair_open(true);
	x = kpnp_srv_find(g_s.s, g_cid);
	TEST_ASSERT(x != NULL);
	s0_before = kpnp_endpump_s0_room(&x->conn);
	direct_before = kpnp_endpump_ungrouped_room(&x->conn);
	TEST_CHECK(send_boom(5u, 9u, true) == KPNP_OK);
	TEST_CHECK(send_boom(6u, 9u, true) == KPNP_OK);
	TEST_CHECK(send_boom(8u, 9u, false) == KPNP_OK);
	kpnp_session_flush_held(x->conn.sess, &h);
	TEST_CHECK(h.s0 != 0u && h.direct != 0u);
	TEST_CHECK(kpnp_endpump_s0_room(&x->conn) == s0_before - h.s0);
	TEST_CHECK(kpnp_endpump_ungrouped_room(&x->conn) == direct_before - h.direct);
	pump(ROUNDS);
	kpnp_session_flush_held(x->conn.sess, &h);
	TEST_CHECK(h.s0 == 0u && h.direct == 0u);
	TEST_CHECK(g_cev[KPNP_CEV_EVENT] == 3u && g_got_k == 3u);
	TEST_CHECK(g_event.u.event.cls.v == BOOM && g_event.u.event.tick.v == 9u && g_event.u.event.predicted.v == 0u);
	TEST_CHECK(g_got.who == 7u);
	/* stream 0's two in the order sent, the direct one before or after them */
	TEST_CHECK((g_got_n[0] == 5u && g_got_n[1] == 6u) || (g_got_n[0] == 5u && g_got_n[2] == 6u) ||
		(g_got_n[1] == 5u && g_got_n[2] == 6u));
	pair_close();
}

/* 9.1: "predicted" is a command the server has given; the client's event carries it. */
static void predicted_reaches_the_client(void)
{
	boom_row row = {1u, 2u};
	kpnp_event_out e;
	kpnp_cmd_num num = kpnp_cmd_num_of(0u);

	pair_open(true);
	e = event_out(&row, 3u, true);
	e.predicted = kpnp_cmd_num_of(1u);
	TEST_CHECK(kpnp_server_send_event(g_s.s, g_cid, &e) == KPNP_E_INVALID);
	TEST_ASSERT(kpnp_client_command(g_c.c, NULL, g_c.now, &num) == KPNP_OK && num.v == 1u);
	pump(ROUNDS);
	TEST_ASSERT(g_sev[KPNP_SEV_INPUT] == 1u);
	e.predicted = kpnp_cmd_num_of(2u);
	TEST_CHECK(kpnp_server_send_event(g_s.s, g_cid, &e) == KPNP_E_INVALID);
	e.predicted = kpnp_cmd_num_of(1u);
	TEST_CHECK(kpnp_server_send_event(g_s.s, g_cid, &e) == KPNP_OK);
	pump(ROUNDS);
	TEST_CHECK(g_cev[KPNP_CEV_EVENT] == 1u && g_event.u.event.predicted.v == 1u);
	TEST_CHECK(g_got.n == 1u && g_got.who == 2u);
	pair_close();
}

/* 11.1, REQ-SIGNON-002: before ENTER an unreliable event is not sent, and a reliable one reaches the client behind
   READY. */
static void no_event_before_enter(void)
{
	pair_open(false);
	TEST_CHECK(send_boom(1u, 2u, false) == KPNP_OK);
	TEST_CHECK(send_boom(2u, 2u, true) == KPNP_OK);
	pump(ROUNDS);
	TEST_CHECK(g_cev[KPNP_CEV_EVENT] == 1u && g_got.n == 2u);
	pair_close();
}

/* 9.1: KPNP_E_STATE before the connection was sent the level; KPNP_E_INVALID for a class that is not of kind 3 and
   a NULL row of one whose rows have bytes; KPNP_E_RANGE for an entity number the client cannot read. */
static void server_refusals(void)
{
	boom_row row = {1u, ENTITIES};
	kpnp_event_out e = event_out(&row, 1u, true);

	sh_config(&g_s, 1u);
	ch_config(&g_c);
	TEST_ASSERT(sh_create(&g_s, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_CHECK(kpnp_server_send_event(g_s.s, kpnp_conn_id_of(1u), &e) == KPNP_E_CLOSED);
	TEST_ASSERT(sh_destroy(&g_s));
	pair_open(true);
	TEST_CHECK(kpnp_server_send_event(g_s.s, g_cid, &e) == KPNP_E_RANGE);
	row.who = ENTITIES - 1u;
	e.cls = kpnp_class_id_of(SAY);
	TEST_CHECK(kpnp_server_send_event(g_s.s, g_cid, &e) == KPNP_E_INVALID);
	e.cls = kpnp_class_id_of(9u);
	TEST_CHECK(kpnp_server_send_event(g_s.s, g_cid, &e) == KPNP_E_INVALID);
	e.cls = kpnp_class_id_of(BOOM);
	e.row = NULL;
	TEST_CHECK(kpnp_server_send_event(g_s.s, g_cid, &e) == KPNP_E_INVALID);
	e.row = &row;
	TEST_CHECK(kpnp_server_send_event(g_s.s, g_cid, &e) == KPNP_OK);
	TEST_CHECK(sh_level(&g_s, KPNP_LEVEL_OPEN) == KPNP_OK); /* a newer level: this one is not sent to it */
	TEST_CHECK(kpnp_server_send_event(g_s.s, g_cid, &e) == KPNP_E_STATE);
	pair_close();
}

/* 7.2, REQ-CLASS-015: an unreliable event of a class declared after READY goes on stream 0 until the client has
   acknowledged its CLASSDEF; then it goes direct. */
static void late_class_on_stream_0_until_acknowledged(void)
{
	kpnp_class_desc c = class_desc(LATE, KPNP_KIND_EVENT, 0u, "MYMOD_late");
	say_row row = {3u};
	kpnp_event_out e;
	const kpnp_srv_slot *x;
	kpnp_session_held h;

	pair_open(true);
	x = kpnp_srv_find(g_s.s, g_cid);
	TEST_ASSERT(x != NULL);
	c.row_size = sizeof(say_row);
	c.fields = &g_sfield[2];
	c.field_count = 1u;
	TEST_ASSERT(kpnp_server_classes(g_s.s, &c, 1u) == KPNP_OK);
	memset(&e, 0, sizeof e);
	e.size = (uint32_t)sizeof e;
	e.cls = kpnp_class_id_of(LATE);
	e.tick = kpnp_tick_of(4u);
	e.row = &row;
	TEST_CHECK(kpnp_server_send_event(g_s.s, g_cid, &e) == KPNP_OK);
	kpnp_session_flush_held(x->conn.sess, &h);
	TEST_CHECK(h.s0 != 0u && h.direct == 0u);
	TEST_CHECK(send_boom(1u, 4u, false) == KPNP_OK); /* a class of the batch: direct */
	kpnp_session_flush_held(x->conn.sess, &h);
	TEST_CHECK(h.direct != 0u);
	pump(ROUNDS);
	e.tick = kpnp_tick_of(5u);
	TEST_CHECK(kpnp_server_send_event(g_s.s, g_cid, &e) == KPNP_OK);
	kpnp_session_flush_held(x->conn.sess, &h);
	TEST_CHECK(h.s0 == 0u && h.direct != 0u);
	pair_close();
}

/* 7.1: record events of a level the client has not taken when the next LEVEL is read are dropped with it. */
static void client_drops_events_at_level(void)
{
	pair_open(true);
	TEST_CHECK(send_boom(1u, 2u, true) == KPNP_OK);
	pump_with(ROUNDS, false);
	TEST_ASSERT(sh_level(&g_s, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(server_classes() == KPNP_OK);
	TEST_ASSERT(kpnp_server_level(g_s.s, g_cid, kpnp_entity_of(1u)) == KPNP_OK);
	pump_with(ROUNDS, false);
	take_client_events();
	TEST_CHECK(g_cev[KPNP_CEV_EVENT] == 0u && g_cev[KPNP_CEV_LEVEL] == 2u);
	pair_close();
}

/* The client's level arena filled and its allocator refusing every call: nothing more can be taken from either. */
static void client_memory_full(void)
{
	kpnp_test_alloc *a = ch_alloc();
	void *p = NULL;
	size_t n;

	a->budget = a->live_bytes;
	for (n = (size_t)1u << 24; n != 0u; n /= 2u) {
		while (kpnp_arena_alloc(&g_c.c->level_arena, n, 1u, &p) == KPNP_OK) {
			p = NULL;
		}
	}
}

/* kpnp/kpnp.h, Failure and "The end of a level": the scratch row the client makes an EVENT's record into is taken
   with the CLASSDEF of its class, before READY. An EVENT of a class no binding holds goes first, so that the
   session has read a record of the level and nothing of the client's row has been taken at an EVENT; then the
   client's memory is made full, where a row taken at the first event given would fail. A reliable event is then
   given with its row, nothing more is dropped and the connection stays open. */
static void event_row_taken_with_the_classes(void)
{
	kpnp_event_out e = event_out(NULL, 2u, true);
	kpnp_conn_stats st;
	uint64_t dropped;
	size_t failed;

	pair_open(true);
	TEST_CHECK(kpnp_session_decl_event_row(g_c.c->conn.sess).n >= sizeof(boom_row));
	memset(&g_blob, 0x43, sizeof g_blob);
	g_blob.len = 3u;
	e.cls = kpnp_class_id_of(BLOB);
	e.row = &g_blob;
	TEST_ASSERT(kpnp_server_send_event(g_s.s, g_cid, &e) == KPNP_OK);
	pump(ROUNDS);
	memset(&st, 0, sizeof st);
	st.size = (uint32_t)sizeof st;
	TEST_ASSERT(kpnp_client_conn_stats(g_c.c, &st) == KPNP_OK);
	TEST_CHECK(g_cev[KPNP_CEV_EVENT] == 0u);
	dropped = st.events_dropped;
	client_memory_full();
	failed = ch_alloc()->failed;
	TEST_CHECK(send_boom(4u, 3u, true) == KPNP_OK);
	pump(ROUNDS);
	TEST_CHECK(g_cev[KPNP_CEV_EVENT] == 1u && g_got.n == 4u && g_got.who == 7u);
	TEST_CHECK(g_cev[KPNP_CEV_CLOSED] == 0u && ch_alloc()->failed == failed);
	TEST_ASSERT(kpnp_client_conn_stats(g_c.c, &st) == KPNP_OK);
	TEST_CHECK_(st.events_dropped == dropped, "dropped %llu, before %llu", (unsigned long long)st.events_dropped,
		(unsigned long long)dropped);
	ch_alloc()->budget = 0u;
	pair_close();
}

/* kpnp/kpnp.h, Failure: the client's memory made full before the level's first EVENT, which the session needs room
   to read: the datagram that carries it is KPNP_E_NOMEM from kpnp_client_datagram, and the connection closes for
   the client's own fault (reason 1, KPNP_CAUSE_FAULT); the event is not given, and not dropped in silence. */
static void event_without_memory_closes(void)
{
	kpnp_result nomem = KPNP_OK;
	size_t k;

	pair_open(true);
	memset(&g_closed, 0, sizeof g_closed);
	client_memory_full();
	TEST_CHECK(send_boom(4u, 3u, true) == KPNP_OK);
	for (k = 0u; k < ROUNDS; k++) {
		sh_out o;

		while (ch_poll(&g_c, &o) == KPNP_OK) {
			(void)sh_dgram(&g_s, &g_from, kpnp_span_of(o.b, o.n));
		}
		while (sh_poll(&g_s, g_cid, &o) == KPNP_OK) {
			kpnp_result r = ch_dgram(&g_c, kpnp_span_of(o.b, o.n));

			nomem = r == KPNP_E_NOMEM ? r : nomem;
		}
		take_client_events();
		ch_at(&g_c, STEP_US);
		sh_at(&g_s, STEP_US);
	}
	pump(100u * ROUNDS); /* the CLOSED event follows the CLOSE datagrams, or five seconds */
	TEST_CHECK(nomem == KPNP_E_NOMEM);
	TEST_CHECK(g_cev[KPNP_CEV_EVENT] == 0u && g_cev[KPNP_CEV_CLOSED] == 1u);
	TEST_CHECK_(g_closed.cause == KPNP_CAUSE_FAULT && g_closed.reason.v == KPNP_CLOSE_PROTOCOL &&
		g_closed.by_peer == 0u, "cause %u, reason %u", (unsigned)g_closed.cause, (unsigned)g_closed.reason.v);
	ch_alloc()->budget = 0u;
	pair_close();
}

/* kpnp/kpnp.h, kpnp_server_send_event: KPNP_E_BUFFER when stream 0 has no room for a reliable record, KPNP_E_LIMIT
   for a record above the client's max_message, KPNP_E_NOMEM when the level block cannot hold the event bodies. */
static void server_buffer_limit_nomem(void)
{
	kpnp_event_out e = event_out(NULL, 1u, true);
	kpnp_param_change p;
	size_t i;

	sh_config(&g_s, 1u);
	ch_config(&g_c);
	g_c.lim.max_message = KPNP_MAX_MESSAGE_MIN;
	pair_open_configured(true);
	memset(&g_blob, 0x41, sizeof g_blob);
	g_blob.len = BLOB_CAP;
	e.cls = kpnp_class_id_of(BLOB);
	e.row = &g_blob;
	TEST_CHECK(kpnp_server_send_event(g_s.s, g_cid, &e) == KPNP_E_LIMIT);
	memset(&p, 0, sizeof p);
	p.size = (uint32_t)sizeof p;
	p.has_rate = 1u;
	for (i = 0u; i < 100000u; i++) {
		p.rate = kpnp_rate_of(30000u + (uint32_t)(i % 2u));
		if (kpnp_server_param(g_s.s, g_cid, &p) != KPNP_OK) {
			break;
		}
	}
	g_blob.len = 1000u; /* within the client's max_message, not within what stream 0 has left */
	TEST_CHECK(kpnp_server_send_event(g_s.s, g_cid, &e) == KPNP_E_BUFFER);
	pair_close();
	sh_config(&g_s, 1u);
	ch_config(&g_c);
	g_s.cfg.tick_store_budget = 8192u; /* level blocks of 2 KiB: too small for the event bodies */
	pair_open_configured(true);
	TEST_CHECK(send_boom(1u, 1u, true) == KPNP_E_NOMEM);
	pair_close();
}

/* ---- the client's events ---- */

static kpnp_result send_say(uint32_t cls, uint32_t n, bool reliable)
{
	say_row row = {n};
	kpnp_cevent_out e;

	memset(&e, 0, sizeof e);
	e.size = (uint32_t)sizeof e;
	e.cls = kpnp_class_id_of(cls);
	e.row = &row;
	e.reliable = reliable ? 1u : 0u;
	return kpnp_client_cevent(g_c.c, &e);
}

/* kpnp/kpnp.h, kpnp_client_cevent: KPNP_E_BUFFER when stream 0 has no room for a reliable record, KPNP_E_LIMIT
   for a record the client's scratch cannot hold. */
static void client_buffer_and_limit(void)
{
	kpnp_cevent_out e;
	kpnp_param_change p;
	size_t i;

	pair_open(false);
	memset(&g_blob, 0x42, sizeof g_blob);
	g_blob.len = BLOB_CAP;
	memset(&e, 0, sizeof e);
	e.size = (uint32_t)sizeof e;
	e.cls = kpnp_class_id_of(BIG);
	e.row = &g_blob;
	e.reliable = 1u;
	TEST_CHECK(kpnp_client_cevent(g_c.c, &e) == KPNP_E_LIMIT);
	memset(&p, 0, sizeof p);
	p.size = (uint32_t)sizeof p;
	p.has_rate = 1u;
	for (i = 0u; i < 100000u; i++) {
		p.rate = kpnp_rate_of(30000u + (uint32_t)(i % 2u));
		if (kpnp_client_param(g_c.c, &p) != KPNP_OK) {
			break;
		}
	}
	g_blob.len = 1000u; /* within the client's scratch, not within what stream 0 has left */
	TEST_CHECK(kpnp_client_cevent(g_c.c, &e) == KPNP_E_BUFFER);
	pair_close();
}

/* 9.5, REQ-CEVENT-003: the client's events reach the server with their row and "after", before ENTER too, at most
   "rate" of a class in a second; a class no binding holds is KPNP_E_CANNOT_HOLD, one not of kind 5 KPNP_E_STATE. */
static void client_events_reach_the_server(void)
{
	say_row got;

	pair_open(false);
	TEST_CHECK(send_say(SAY, 4u, true) == KPNP_OK);
	TEST_CHECK(send_say(SAY, 5u, false) == KPNP_OK);
	TEST_CHECK(send_say(SAY, 6u, true) == KPNP_E_LIMIT);
	TEST_CHECK(send_say(QUIET, 1u, true) == KPNP_E_CANNOT_HOLD);
	TEST_CHECK(send_say(BOOM, 1u, true) == KPNP_E_STATE);
	TEST_CHECK(send_say(9u, 1u, true) == KPNP_E_STATE);
	pump(ROUNDS);
	TEST_CHECK(g_sev[KPNP_SEV_CEVENT] == 2u);
	TEST_ASSERT(g_cevent.u.cevent.row.n == sizeof got);
	memcpy(&got, g_cevent.u.cevent.row.p, sizeof got);
	TEST_CHECK(g_cevent.u.cevent.cls.v == SAY && g_cevent.u.cevent.after.v == 0u && (got.n == 4u || got.n == 5u));
	/* a second and a bucket later (the client's now moves at its poll) */
	ch_at(&g_c, 1200000u);
	sh_at(&g_s, 1200000u);
	pump(1u);
	TEST_CHECK(send_say(SAY, 6u, true) == KPNP_OK);
	pair_close();
}

/* 9.5: before the client is connected, KPNP_E_STATE. */
static void client_refusals(void)
{
	ch_config(&g_c);
	TEST_ASSERT(ch_create(&g_c) == KPNP_OK);
	TEST_CHECK(send_say(SAY, 1u, true) == KPNP_E_STATE);
	TEST_CHECK(ch_destroy(&g_c));
}

TEST_LIST = {
	{"events_reach_the_client", events_reach_the_client},
	{"predicted_reaches_the_client", predicted_reaches_the_client},
	{"no_event_before_enter", no_event_before_enter},
	{"server_refusals", server_refusals},
	{"late_class_on_stream_0_until_acknowledged", late_class_on_stream_0_until_acknowledged},
	{"client_drops_events_at_level", client_drops_events_at_level},
	{"event_row_taken_with_the_classes", event_row_taken_with_the_classes},
	{"event_without_memory_closes", event_without_memory_closes},
	{"server_buffer_limit_nomem", server_buffer_limit_nomem},
	{"client_buffer_and_limit", client_buffer_and_limit},
	{"client_events_reach_the_server", client_events_reach_the_server},
	{"client_refusals", client_refusals},
	{NULL, NULL}
};
