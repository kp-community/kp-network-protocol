/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.server_wake: when a server's connections have work for a poll (5.5), and how many events have waited.
   The wake, on a real server and a real client joined in memory (kpnp_test_repl.h), on the classic world, entered:
   an event or a unit the server joins with later ones makes no delivery call, yet a poll would send it, so while
   one is held the wake is the latest time the server was given, and a poll at that time gives the datagram that
   carries it. A dead session's held bytes never go out, so they are no reason to wake (white-box: no call of the
   interface leaves a server's session dead with bytes held). The due list (kpnp_server_due): its arguments, its
   bound and a partial fill on servers with clients played by hand (server_harness.h); a pending connection due at
   its five seconds; an ended one never; and each thing that gives a connection work making it due and no other,
   a connection not listed having nothing for a poll. The events_peak of kpnp_conn_stats on a server, where the
   other connections' events count, and on a client. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "client_harness.h"
#include "conn/kpnp_session.h"
#include "conn/kpnp_session_impl.h"
#include "endpoint/kpnp_client_impl.h"
#include "endpoint/kpnp_server_impl.h"
#include "game_shapes.h"
#include "kpnp/codec/control.h"
#include "kpnp/codec/payload.h"
#include "kpnp_test_files.h"
#include "kpnp_test_repl.h"
#include "server_harness.h"

#define SEED 11u
#define ROUNDS 10u
#define DUE_CAP 8u
#define FILE_SEED 7u
#define FILE_BYTES 5000u
#define FILEREQ_MAX 30u /* a FILEREQ body of small numbers */
#define HAND_EVENT 3u   /* the event class of the levels played by hand */

static krepl g_r;

/* The due list of h at its harness time into ids (DUE_CAP entries): how many, or SIZE_MAX when the call refused. */
static size_t due_at(const sh *h, kpnp_conn_id *ids)
{
	size_t n = 0u;

	return kpnp_server_due(h->s, h->now, ids, DUE_CAP, &n) == KPNP_OK ? n : SIZE_MAX;
}

static bool due_none(const sh *h)
{
	kpnp_conn_id ids[DUE_CAP];

	return due_at(h, ids) == 0u;
}

/* Whether c alone is due. */
static bool due_alone(const sh *h, kpnp_conn_id c)
{
	kpnp_conn_id ids[DUE_CAP];

	return due_at(h, ids) == 1u && kpnp_conn_id_eq(ids[0], c);
}

/* The server polled at the harness time until it has nothing, and its events taken: the time it was given last
   is g_r.s.now, and its wake is later. */
static void settle(void)
{
	(void)sh_poll_all(&g_r.s, g_r.cid);
	(void)sh_drain(&g_r.s, 0u);
	TEST_CHECK(kpnp_time_lt(g_r.s.now, kpnp_server_wake(g_r.s.s)));
}

/* The pair entered and quiet (settle). */
static void open_quiet(void)
{
	TEST_ASSERT(krepl_open(&g_r, SEED) == KPNP_OK);
	krepl_pump(&g_r, ROUNDS);
	settle();
}

/* An unreliable event of the profile's sound class for the client at the world's tick: alone in its body, a
   message of its own outside stream 0. */
static kpnp_result send_sound(void)
{
	gs_sound row;
	kpnp_event_out e;

	memset(&row, 0, sizeof row);
	row.entity = kc_player_entity(0u);
	memset(&e, 0, sizeof e);
	e.size = (uint32_t)sizeof e;
	e.cls = kpnp_class_id_of(KC_SOUND + 1u);
	e.tick = kpnp_tick_of(g_r.world->tick);
	e.row = &row;
	return kpnp_server_send_event(g_r.s.s, g_r.cid, &e);
}

/* An unreliable LEGACY unit. */
static kpnp_result send_unit(void)
{
	static const uint8_t unit[] = {12u, 'a', 0u};
	kpnp_game_bytes g;

	memset(&g, 0, sizeof g);
	g.size = (uint32_t)sizeof g;
	g.kind = KPNP_GB_LEGACY;
	g.unit = kpnp_span_of(unit, sizeof unit);
	return kpnp_server_game_bytes(g_r.s.s, g_r.cid, &g);
}

/* The wake is the latest time while what was given is held, and the poll at that time sends it as a message of
   type; afterwards the wake is later again. */
static void held_until_the_poll(uint64_t type)
{
	sh_out o;

	TEST_CHECK(kpnp_server_wake(g_r.s.s).v == g_r.s.now.v);
	TEST_ASSERT(sh_poll(&g_r.s, g_r.cid, &o) == KPNP_OK);
	TEST_CHECK(sh_count(&o, g_r.cid, type) == 1u);
	settle();
}

/* 5.5, 9.1: an event joined and held, with no poll since, makes the wake the latest time given, also when a later
   time comes with another call (a connectionless packet). */
static void held_event_wakes(void)
{
	static const uint8_t oob[] = {0xFFu, 0xFFu, 0xFFu, 0xFFu};

	open_quiet();
	TEST_ASSERT(send_sound() == KPNP_OK);
	TEST_CHECK(kpnp_server_wake(g_r.s.s).v == g_r.s.now.v);
	sh_at(&g_r.s, 1000u);
	TEST_CHECK(sh_dgram(&g_r.s, &g_r.from, kpnp_span_of(oob, sizeof oob)) == KPNP_NOT_MINE);
	held_until_the_poll(KPNP_MSG_EVENT);
	TEST_CHECK(krepl_close(&g_r));
}

/* 5.5, 9.2: so does a unit. */
static void held_unit_wakes(void)
{
	open_quiet();
	TEST_ASSERT(send_unit() == KPNP_OK);
	held_until_the_poll(KPNP_MSG_LEGACY);
	TEST_CHECK(krepl_close(&g_r));
}

/* 5.5: a dead session's held bytes do not make its connection due; only a server's session that is alive and
   holds bytes is due to flush. */
static void dead_session_not_due(void)
{
	kpnp_srv_slot *x;

	open_quiet();
	x = kpnp_srv_lookup(g_r.s.s, g_r.cid);
	TEST_ASSERT(x != NULL);
	TEST_CHECK(!kpnp_session_flush_due(x->conn.sess));
	TEST_ASSERT(send_sound() == KPNP_OK);
	TEST_CHECK(kpnp_session_flush_due(x->conn.sess));
	x->conn.sess->dead = true;
	kpnp_srv_touch(g_r.s.s, x); /* the test writes a slot's state behind the library's calls: it marks it */
	TEST_CHECK(!kpnp_session_flush_due(x->conn.sess));
	TEST_CHECK(kpnp_time_lt(g_r.s.now, kpnp_server_wake(g_r.s.s)) && due_none(&g_r.s));
	x->conn.sess->dead = false;
	kpnp_srv_touch(g_r.s.s, x); /* and marks it again when it writes the state back */
	TEST_CHECK(kpnp_server_wake(g_r.s.s).v == g_r.s.now.v);
	TEST_CHECK(!kpnp_session_flush_due(NULL));
	TEST_CHECK(!kpnp_session_flush_due(g_r.c.c->conn.sess));
	settle();
	TEST_CHECK(krepl_close(&g_r));
}

/* ---- the due list ---- */

/* A connection not listed has nothing for a poll: KPNP_EMPTY, and no event (h's events were all taken). */
static bool nothing_for(sh *h, kpnp_conn_id c)
{
	sh_out o;

	return sh_poll(h, c, &o) == KPNP_EMPTY && sh_next(h) == KPNP_EMPTY;
}

/* 5.5: KPNP_E_INVALID for a NULL server or count, NULL ids with a cap above 0 and a now earlier than the latest
   given, *n not written then; NULL ids with a cap of 0 counts. */
static void due_arguments(void)
{
	static sh h;
	kpnp_conn_id ids[2];
	sh_client a;
	size_t n = 0u;

	sh_config(&h, 1u);
	TEST_ASSERT(sh_create(&h, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_CHECK(kpnp_server_due(h.s, h.now, NULL, 0u, &n) == KPNP_OK && n == 0u);
	sh_at(&h, 1000u);
	TEST_ASSERT(sh_accept(&h, &a, 1u, 1000u) == KPNP_OK);
	n = 77u;
	TEST_CHECK(kpnp_server_due(NULL, h.now, ids, 2u, &n) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_server_due(h.s, h.now, ids, 2u, NULL) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_server_due(h.s, h.now, NULL, 1u, &n) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_server_due(h.s, kpnp_time_of(999u), ids, 2u, &n) == KPNP_E_INVALID);
	TEST_CHECK(n == 77u);
	TEST_CHECK(sh_destroy(&h));
}

/* 4.4, 5.5: a pending connection is due at its five seconds and not before (a later now than the latest given is
   only compared); the poll then ends it, and an ended connection is never listed, its ending event taken or not. */
static void pending_due_at_its_deadline(void)
{
	static sh h;
	sh_client a;
	sh_out o;

	sh_config(&h, 1u);
	TEST_ASSERT(sh_create(&h, KPNP_LEVEL_OPEN) == KPNP_OK);
	sh_at(&h, 1000u);
	TEST_ASSERT(sh_accept(&h, &a, 1u, 1000u) == KPNP_OK);
	TEST_CHECK(due_none(&h));
	sh_at(&h, CH_S5 - 1u);
	TEST_CHECK(due_none(&h));
	sh_at(&h, 1u);
	TEST_CHECK(due_alone(&h, a.cid));
	TEST_CHECK(sh_poll(&h, a.cid, &o) == KPNP_EMPTY);
	TEST_CHECK(due_none(&h));
	TEST_CHECK(sh_drain(&h, KPNP_SEV_CLOSED) == 1u);
	TEST_CHECK(due_none(&h));
	TEST_CHECK(sh_destroy(&h));
}

/* sh_connected for host on port 1000, saying on a failure what it was: the result code and the allocator's failed
   calls and misuse (KPNP_E_NOMEM with failed calls is the host's memory; KPNP_E_STATE an event out of order). */
static bool connected(sh *h, sh_client *c, uint8_t host)
{
	kpnp_result r = sh_connected(h, c, host, 1000u);
	bool ok = TEST_CHECK_(r == KPNP_OK, "host %u connected", (unsigned)host) != 0;

	if (!ok) {
		TEST_MSG("host %u: result %d, allocator failed %llu, misuse 0x%x", (unsigned)host, (int)r,
		         (unsigned long long)sh_alloc()->failed, (unsigned)sh_alloc()->misuse);
	}
	return ok;
}

/* Accepts connections from hosts first, first + 1, ... until the server refuses one (at most DUE_CAP); how many it
   took. */
static size_t accept_all(sh *h, uint8_t first)
{
	sh_client c;
	size_t k = 0u;

	while (k < DUE_CAP && sh_accept(h, &c, (uint8_t)(first + k), 1000u) == KPNP_OK) {
		k++;
	}
	return k;
}

/* 5.5: two active connections due and a cap of 1: KPNP_E_BUFFER, the first in slot order written and nothing after
   it, *n 2; the pending ones are not due before their five seconds, then every connection is (a max_pending of 0
   being max_connections). The bound max_connections + max_pending is not reached through the interface: a pending
   connection is refused while the active table is full. */
static void due_partial_fill_and_bound(void)
{
	static sh h;
	sh_client a;
	sh_client b;
	kpnp_conn_id ids[DUE_CAP];
	size_t n = 0u;

	sh_config(&h, 3u);
	TEST_ASSERT(sh_create(&h, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(connected(&h, &a, 1u));
	TEST_ASSERT(connected(&h, &b, 2u));
	TEST_CHECK(accept_all(&h, 3u) == 3u);
	ids[1] = kpnp_conn_id_of(77u);
	TEST_CHECK(kpnp_server_due(h.s, h.now, ids, 1u, &n) == KPNP_E_BUFFER);
	TEST_CHECK(n == 2u && kpnp_conn_id_eq(ids[0], a.cid) && ids[1].v == 77u);
	sh_at(&h, CH_S5);
	n = due_at(&h, ids);
	TEST_CHECK(n == 5u);
	TEST_CHECK(sh_destroy(&h));
	sh_config(&h, 2u);
	h.cfg.max_pending = 3u;
	TEST_ASSERT(sh_create(&h, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(connected(&h, &a, 1u));
	TEST_CHECK(accept_all(&h, 2u) == 3u);
	sh_at(&h, CH_S5);
	n = due_at(&h, ids);
	TEST_CHECK(n == 4u);
	TEST_CHECK(sh_destroy(&h));
}

/* 5.5: with the pair quiet its connection is not due; an event held, a unit held, a snapshot and a close each make
   it due, and a datagram from the client that asks for an acknowledgement makes it due when that is owed, not at
   once (a poll before would send nothing). (The pair's server takes one connection: the cases played by hand show that
   no other is listed.) */
static void due_for_the_pair(void)
{
	sh_out o;

	open_quiet();
	TEST_CHECK(due_none(&g_r.s));
	TEST_ASSERT(send_sound() == KPNP_OK);
	TEST_CHECK(due_alone(&g_r.s, g_r.cid));
	settle();
	TEST_CHECK(due_none(&g_r.s));
	TEST_ASSERT(send_unit() == KPNP_OK);
	TEST_CHECK(due_alone(&g_r.s, g_r.cid));
	settle();
	TEST_ASSERT(krepl_tick(&g_r) == KPNP_OK && krepl_snapshot(&g_r) == KPNP_OK);
	TEST_CHECK(due_alone(&g_r.s, g_r.cid));
	settle();
	TEST_ASSERT(kpnp_client_userinfo(g_r.c.c, "\\name\\y") == KPNP_OK);
	TEST_ASSERT(ch_poll(&g_r.c, &o) == KPNP_OK);
	TEST_ASSERT(sh_dgram(&g_r.s, &g_r.from, kpnp_span_of(o.b, o.n)) == KPNP_OK);
	TEST_CHECK(due_none(&g_r.s) && kpnp_time_lt(g_r.s.now, kpnp_server_wake(g_r.s.s))); /* its ack waits its delay */
	sh_at(&g_r.s, kpnp_server_wake(g_r.s.s).v - g_r.s.now.v);
	TEST_CHECK(due_alone(&g_r.s, g_r.cid));
	TEST_CHECK(sh_poll(&g_r.s, g_r.cid, &o) == KPNP_OK); /* the acknowledgement */
	settle();
	TEST_ASSERT(kpnp_server_close(g_r.s.s, g_r.cid, kpnp_close_reason_of(KPNP_CLOSE_FINISHED), "bye") == KPNP_OK);
	TEST_CHECK(due_alone(&g_r.s, g_r.cid));
	TEST_CHECK(krepl_close(&g_r));
}

/* The event class of the levels played by hand: number HAND_EVENT, one field MYMOD_n of a uint32_t row. */
static kpnp_result hand_event_class(sh *h)
{
	static kpnp_field_bind bind;
	static kpnp_field_desc field;
	kpnp_class_desc c;

	memset(&bind, 0, sizeof bind);
	bind.size = (uint32_t)sizeof bind;
	bind.ctype = KPNP_CT_U32;
	bind.name = "MYMOD_n";
	bind.count = 1u;
	memset(&field, 0, sizeof field);
	field.size = (uint32_t)sizeof field;
	field.bind = &bind;
	memset(&c, 0, sizeof c);
	c.size = (uint32_t)sizeof c;
	c.id = kpnp_class_id_of(HAND_EVENT);
	c.kind = KPNP_KIND_EVENT;
	c.name = "MYMOD_n";
	c.row_size = sizeof(uint32_t);
	c.fields = &field;
	c.field_count = 1u;
	return kpnp_server_classes(h->s, &c, 1u);
}

/* Two connections played by hand on a server whose level has an event class and one in-band file (entry 0), both
   sent the level and polled until they have nothing. */
static void hand_open(sh *h, sh_client *a, sh_client *b)
{
	kpnp_test_file f;
	kpnp_manifest_entry e;
	char text[KPNP_PATH_MAX + 1u];

	sh_config(h, 2u);
	h->lim.max_manifest = 65536u;
	TEST_ASSERT(sh_create(h, KPNP_LEVEL_OPEN) == KPNP_OK && sh_classes_min(h) == KPNP_OK);
	TEST_ASSERT(hand_event_class(h) == KPNP_OK);
	memset(&f, 0, sizeof f);
	f.seed = FILE_SEED;
	f.size = FILE_BYTES;
	f.flags = KPNP_MANIFEST_IN_BAND;
	TEST_ASSERT(kpnp_test_file_entry(&f, text, &e) == KPNP_OK && kpnp_server_manifest(h->s, &e, 1u) == KPNP_OK);
	TEST_ASSERT(connected(h, a, 1u));
	TEST_ASSERT(connected(h, b, 2u));
	TEST_ASSERT(kpnp_server_level(h->s, a->cid, kpnp_entity_of(1u)) == KPNP_OK);
	TEST_ASSERT(kpnp_server_level(h->s, b->cid, kpnp_entity_of(1u)) == KPNP_OK);
	(void)sh_poll_all(h, a->cid);
	(void)sh_poll_all(h, b->cid);
	(void)sh_drain(h, 0u);
}

/* a's FILEREQ for entry 0 of the level from offset 0. */
static kpnp_result hand_request(sh *h, sh_client *a)
{
	uint8_t body[FILEREQ_MAX];
	size_t len = 0u;
	kpnp_filereq rq;

	memset(&rq, 0, sizeof rq);
	rq.size = (uint32_t)sizeof rq;
	rq.serial = kpnp_level_serial_of(1u);
	TEST_ASSERT(kpnp_filereq_write(&rq, kpnp_mspan_of(body, sizeof body), &len) == KPNP_OK);
	return sh_send(h, a, KPNP_MSG_FILEREQ, body, len);
}

/* The game's answer to the need h's event names: as many of the file's bytes as it asks for. */
static kpnp_result answer_need(sh *h, kpnp_conn_id c)
{
	static uint8_t bytes[KPNP_FILEDATA_MAX];
	kpnp_file_chunk ck;
	size_t n = h->ev.u.file_need.max_bytes < sizeof bytes ? h->ev.u.file_need.max_bytes : sizeof bytes;

	kpnp_test_file_bytes(FILE_SEED, 0u, h->ev.u.file_need.offset.v, bytes, n);
	memset(&ck, 0, sizeof ck);
	ck.size = (uint32_t)sizeof ck;
	ck.serial = h->ev.u.file_need.serial;
	ck.entry = h->ev.u.file_need.entry;
	ck.offset = h->ev.u.file_need.offset;
	ck.data = kpnp_span_of(bytes, n);
	return kpnp_server_file_bytes(h->s, c, &ck);
}

/* A reliable event of the hand class and a reliable LEGACY unit for c, each held to join and making c due alone. */
static void hand_event_and_unit(sh *h, kpnp_conn_id c)
{
	static const uint8_t unit[] = {12u, 97u, 0u};
	uint32_t row = 5u;
	kpnp_event_out e;
	kpnp_game_bytes g;

	memset(&e, 0, sizeof e);
	e.size = (uint32_t)sizeof e;
	e.cls = kpnp_class_id_of(HAND_EVENT);
	e.tick = kpnp_tick_of(1u);
	e.row = &row;
	e.reliable = 1u;
	TEST_ASSERT(kpnp_server_send_event(h->s, c, &e) == KPNP_OK);
	TEST_CHECK(due_alone(h, c));
	memset(&g, 0, sizeof g);
	g.size = (uint32_t)sizeof g;
	g.kind = KPNP_GB_LEGACY;
	g.unit = kpnp_span_of(unit, sizeof unit);
	g.reliable = 1u;
	TEST_ASSERT(kpnp_server_game_bytes(h->s, c, &g) == KPNP_OK);
	TEST_CHECK(due_alone(h, c));
}

/* 5.5, 12.3: an event held, a unit held, a datagram from a peer, the game's answer with a file's bytes and a close
   each make their own connection due and not the other active one, which has nothing for a poll. */
static void due_for_hand_connections(void)
{
	static sh h;
	sh_client a;
	sh_client b;

	hand_open(&h, &a, &b);
	TEST_CHECK(due_none(&h));
	hand_event_and_unit(&h, b.cid);
	TEST_CHECK(nothing_for(&h, a.cid));
	(void)sh_poll_all(&h, b.cid);
	TEST_CHECK(due_none(&h));
	TEST_ASSERT(hand_request(&h, &a) == KPNP_OK);
	TEST_CHECK(due_alone(&h, a.cid) && nothing_for(&h, b.cid));
	(void)sh_poll_all(&h, a.cid);
	TEST_ASSERT(sh_next(&h) == KPNP_OK && h.ev.kind == KPNP_SEV_FILE_NEED);
	TEST_CHECK(due_none(&h));
	TEST_ASSERT(answer_need(&h, a.cid) == KPNP_OK);
	TEST_CHECK(due_alone(&h, a.cid) && nothing_for(&h, b.cid));
	(void)sh_poll_all(&h, a.cid);
	(void)sh_drain(&h, 0u);
	TEST_ASSERT(kpnp_server_close(h.s, b.cid, kpnp_close_reason_of(KPNP_CLOSE_FINISHED), "bye") == KPNP_OK);
	TEST_CHECK(due_alone(&h, b.cid) && nothing_for(&h, a.cid));
	TEST_CHECK(sh_destroy(&h));
}

/* ---- the peak of the event queue ---- */

/* A USERINFO of c, which the server queues as an event at once. */
static void send_userinfo(sh *h, sh_client *c)
{
	static const char text[] = "\\name\\x";
	uint8_t body[64];
	size_t len = 0u;

	TEST_ASSERT(kpnp_userinfo_write(kpnp_span_of(text, sizeof text - 1u), kpnp_mspan_of(body, sizeof body), &len) ==
		KPNP_OK);
	TEST_ASSERT(sh_send(h, c, KPNP_MSG_USERINFO, body, len) == KPNP_OK);
}

static uint64_t server_peak(const sh *h, kpnp_conn_id c)
{
	kpnp_conn_stats st;

	memset(&st, 0, sizeof st);
	st.size = (uint32_t)sizeof st;
	TEST_ASSERT(kpnp_server_conn_stats(h->s, c, &st) == KPNP_OK);
	return st.events_peak;
}

/* 13: a connection's events_peak is the most events waiting when one of its own was queued, that one counted: the
   server's one queue counts the other connection's events too, and a peak stays when fewer wait. The summary a
   CLOSED event carries counts that event. */
static void events_peak_server(void)
{
	static sh h;
	sh_client a;
	sh_client b;
	uint64_t peak = 0u;

	sh_config(&h, 2u);
	TEST_ASSERT(sh_create(&h, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(connected(&h, &a, 1u));
	TEST_ASSERT(connected(&h, &b, 2u));
	TEST_CHECK(server_peak(&h, a.cid) == 1u && server_peak(&h, b.cid) == 1u);
	send_userinfo(&h, &b);
	send_userinfo(&h, &b);
	send_userinfo(&h, &a);
	TEST_CHECK(server_peak(&h, b.cid) == 2u);
	TEST_CHECK(server_peak(&h, a.cid) == 3u);
	TEST_CHECK(sh_drain(&h, KPNP_SEV_USERINFO) == 3u);
	send_userinfo(&h, &a);
	TEST_CHECK(server_peak(&h, a.cid) == 3u);
	send_userinfo(&h, &b);
	send_userinfo(&h, &b);
	send_userinfo(&h, &b);
	TEST_CHECK(sh_send_close(&h, &a, 0u) == KPNP_OK);
	while (sh_next(&h) == KPNP_OK) {
		if (h.ev.kind == KPNP_SEV_CLOSED) {
			peak = h.ev.u.closed.summary->stats->events_peak;
		}
	}
	TEST_CHECK(peak == 5u);
	TEST_CHECK(sh_destroy(&h));
}

/* 13: a client's events_peak: the sign-on's LEVEL and two CLASS events waiting at once, then one at a time. */
static void events_peak_client(void)
{
	static ch h;
	kpnp_conn_stats st;

	ch_config(&h);
	TEST_ASSERT(ch_create(&h) == KPNP_OK && ch_bind_min(&h) == KPNP_OK && ch_connected(&h) == KPNP_OK);
	TEST_ASSERT(ch_send_level(&h, 1u, "main", "m1", "Level") == KPNP_OK);
	TEST_ASSERT(ch_send_class(&h, 1u, KPNP_KIND_PLAYER, "kp.player", NULL, 0u) == KPNP_OK);
	TEST_ASSERT(ch_send_class(&h, 2u, KPNP_KIND_INPUT, "kp.input", NULL, 0u) == KPNP_OK);
	memset(&st, 0, sizeof st);
	st.size = (uint32_t)sizeof st;
	TEST_ASSERT(kpnp_client_conn_stats(h.c, &st) == KPNP_OK);
	TEST_CHECK(st.events_peak == 3u);
	(void)ch_drain(&h, 0u);
	TEST_ASSERT(ch_send_ready(&h, 1u) == KPNP_OK);
	(void)ch_drain(&h, 0u);
	TEST_ASSERT(kpnp_client_conn_stats(h.c, &st) == KPNP_OK);
	TEST_CHECK(st.events_peak == 3u);
	TEST_CHECK(ch_destroy(&h));
}

/* Whether c is in h's due list. */
static bool listed(const sh *h, kpnp_conn_id c)
{
	kpnp_conn_id ids[DUE_CAP];
	size_t n = due_at(h, ids);
	size_t i;

	for (i = 0u; n != SIZE_MAX && i < n; i++) {
		if (kpnp_conn_id_eq(ids[i], c)) {
			return true;
		}
	}
	return false;
}

/* 5.5, 12.3: a FILEREQ that comes while the event queue has no room for a step waits in its connection's delivery
   and is read as the caller takes events; the connection is then due, and its poll asks the game for the bytes. */
static void due_after_back_pressure(void)
{
	static sh h;
	sh_client a;
	sh_client b;
	size_t k;

	hand_open(&h, &a, &b);
	for (k = 0u; k < 256u && kpnp_endring_room(&h.s->ring) >= KPNP_ENDPUMP_STEP; k++) {
		send_userinfo(&h, &b);
	}
	TEST_ASSERT(kpnp_endring_room(&h.s->ring) < KPNP_ENDPUMP_STEP);
	TEST_ASSERT(hand_request(&h, &a) == KPNP_OK);
	(void)sh_poll_all(&h, a.cid);
	(void)sh_drain(&h, 0u);
	TEST_CHECK(listed(&h, a.cid));
	(void)sh_poll_all(&h, a.cid);
	TEST_CHECK(sh_next(&h) == KPNP_OK && h.ev.kind == KPNP_SEV_FILE_NEED);
	TEST_CHECK(sh_destroy(&h));
}

TEST_LIST = {
	{"held_event_wakes", held_event_wakes},
	{"held_unit_wakes", held_unit_wakes},
	{"dead_session_not_due", dead_session_not_due},
	{"due_arguments", due_arguments},
	{"pending_due_at_its_deadline", pending_due_at_its_deadline},
	{"due_partial_fill_and_bound", due_partial_fill_and_bound},
	{"due_for_the_pair", due_for_the_pair},
	{"due_for_hand_connections", due_for_hand_connections},
	{"due_after_back_pressure", due_after_back_pressure},
	{"events_peak_server", events_peak_server},
	{"events_peak_client", events_peak_client},
	{NULL, NULL},
};
