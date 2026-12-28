/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.ext_messages: the messages of an extension's block (4.7, 6.3), both ways. A real server and a real client
   joined in memory send each other one extension's messages in every place (directly, inside stream 0, and from the
   server inside stream 1), with an odd and an even offset, and the event of each gives the extension's name, the
   offset, the place and the body; the messages of a stream keep their order with the stream's other messages; a
   type in no active block is skipped when even and a protocol error when odd; a client that offered a block
   extension judges the types of 64 and above that come before it has read the server's HELLO by 6.3 after the
   messages before them; the server's direct messages and its messages on stream 1 wait until the client has
   acknowledged the HELLO; every refusal of the two calls; a direct message dropped after 250 milliseconds and at a
   level change; the largest body of each place; a full event queue; the event kept across a level begun; two blocks
   behind an extension that numbers nothing, and a block at a high base; a server's message held behind a COMMAND
   it holds; and the recording and the playing of a connection. */

#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "client_harness.h"
#include "exchange_harness.h"
#include "kpnp/codec/control.h"
#include "kpnp_test_alloc.h"
#include "kpnp_test_dgram.h"
#include "server_harness.h"

/* The extension with a block, the server's HELLO gives it base 64; and one that numbers nothing (base 0). */
#define EXT "KP_SEA_V1"
#define EXT_FLAT "KP_SEB_V1"
#define EXT2 "KP_SEC_V1"
#define EXT_BASE 64u
#define STEP_US UINT64_C(10000)
#define BODY_MAX 4608u
#define LOG_MAX 40u

/* One extension event as the caller took it. */
typedef struct got {
	char ext[32];
	uint32_t offset;
	uint32_t place;
	uint8_t body[BODY_MAX];
	size_t n;
} got;

typedef struct side_log {
	got ev[LOG_MAX];
	size_t count;             /* every extension event, past LOG_MAX too */
	size_t kind[32];          /* every event by kind */
	bool closed;
	uint32_t cause;
} side_log;

static sh S;
static ch C;
static kpnp_addr from;
static kpnp_conn_id cid;
static side_log srv_log;
static side_log cli_log;
static bool take;
static size_t s_budget; /* the server's conn_arena_budget in open_pair (0, the default) */

/* A body of n bytes of a pattern that the index n and the offset seed. */
static void fill(uint8_t *b, size_t n, uint8_t seed)
{
	size_t i;

	for (i = 0u; i < n; i++) {
		b[i] = (uint8_t)(seed + i * 7u);
	}
}

static void note(side_log *l, const kpnp_ext_name *ext, uint32_t offset, uint32_t place, kpnp_span body)
{
	got *g = &l->ev[l->count < LOG_MAX ? l->count : LOG_MAX - 1u];

	if (l->count < LOG_MAX) {
		memset(g, 0, sizeof *g);
		memcpy(g->ext, ext->text, ext->len);
		g->offset = offset;
		g->place = place;
		g->n = body.n < BODY_MAX ? body.n : BODY_MAX;
		if (g->n != 0u) {
			memcpy(g->body, body.p, g->n);
		}
	}
	l->count++;
}

static void take_events(void)
{
	while (sh_next(&S) == KPNP_OK) {
		srv_log.kind[S.ev.kind < 32u ? S.ev.kind : 0u]++;
		if (S.ev.kind == KPNP_SEV_EXT_MESSAGE) {
			note(&srv_log, S.ev.u.ext_message.ext, S.ev.u.ext_message.offset, S.ev.u.ext_message.place,
				S.ev.u.ext_message.body);
		} else if (S.ev.kind == KPNP_SEV_CLOSED) {
			srv_log.closed = true;
			srv_log.cause = S.ev.u.closed.cause;
		}
	}
	while (ch_next(&C) == KPNP_OK) {
		cli_log.kind[C.ev.kind < 32u ? C.ev.kind : 0u]++;
		if (C.ev.kind == KPNP_CEV_EXT_MESSAGE) {
			note(&cli_log, C.ev.u.ext_message.ext, C.ev.u.ext_message.offset, C.ev.u.ext_message.place,
				C.ev.u.ext_message.body);
		} else if (C.ev.kind == KPNP_CEV_CLOSED) {
			cli_log.closed = true;
			cli_log.cause = C.ev.u.closed.cause;
		}
	}
}

/* rounds steps: every datagram each side has is given to the other, then the events are taken (when take). */
static void pump(size_t rounds)
{
	size_t k;

	for (k = 0u; k < rounds; k++) {
		sh_out o;

		while (ch_poll(&C, &o) == KPNP_OK) {
			(void)sh_dgram(&S, &from, kpnp_span_of(o.b, o.n));
		}
		while (sh_poll(&S, cid, &o) == KPNP_OK) {
			(void)ch_dgram(&C, kpnp_span_of(o.b, o.n));
		}
		if (take) {
			take_events();
		}
		ch_at(&C, STEP_US);
		sh_at(&S, STEP_US);
	}
}

/* Both sides offer EXT with a block and EXT_FLAT with none; a message limit of max_message when it is not 0. */
static void offers(uint64_t max_message)
{
	if (max_message != 0u) {
		S.lim.max_message = max_message;
		C.lim.max_message = max_message;
	}
	S.ext[0].size = S.ext[1].size = (uint32_t)sizeof S.ext[0];
	S.ext[0].name = EXT;
	S.ext[0].needs_block = 1u;
	S.ext[1].name = EXT_FLAT;
	S.cfg.ext = S.ext;
	S.cfg.ext_count = 2u;
	C.ext[0].name = EXT;
	C.ext[0].needs_block = 1u;
	C.ext[1].name = EXT_FLAT;
	C.cfg.ext = C.ext;
	C.cfg.ext_count = 2u;
}

/* A real server and a real client, the exchange done, nothing sent yet. */
static void open_pair(uint64_t max_message)
{
	memset(&srv_log, 0, sizeof srv_log);
	memset(&cli_log, 0, sizeof cli_log);
	take = true;
	sh_config(&S, 1u);
	ch_config(&C);
	offers(max_message);
	S.cfg.conn_arena_budget = s_budget;
	TEST_ASSERT(sh_create(&S, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(ch_create(&C) == KPNP_OK);
	from = sh_addr(1u, 27901u);
	TEST_ASSERT(xh_connect(&S, &C, &from, &cid) == KPNP_OK);
}

/* The pair with the HELLOs read and acknowledged on both sides. */
static void open_ready(uint64_t max_message)
{
	open_pair(max_message);
	pump(10u);
	TEST_ASSERT(srv_log.kind[KPNP_SEV_CONNECTED] == 1u && cli_log.kind[KPNP_CEV_CONNECTED] == 1u);
}

static void close_pair(void)
{
	bool c = ch_destroy(&C);

	TEST_CHECK(sh_destroy(&S) && c);
}

static kpnp_ext_msg_out msg(const char *ext, uint32_t offset, uint32_t place, const uint8_t *body, size_t n)
{
	kpnp_ext_msg_out m;

	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	m.ext = ext;
	m.offset = offset;
	m.place = place;
	m.body = kpnp_span_of(body, n);
	return m;
}

static kpnp_result server_send(uint32_t offset, uint32_t place, const uint8_t *body, size_t n)
{
	kpnp_ext_msg_out m = msg(EXT, offset, place, body, n);

	return kpnp_server_ext_send(S.s, cid, &m);
}

static kpnp_result client_send(uint32_t offset, uint32_t place, const uint8_t *body, size_t n)
{
	kpnp_ext_msg_out m = msg(EXT, offset, place, body, n);

	return kpnp_client_ext_send(C.c, &m);
}

/* The latest extension event of a side is the message of ext EXT at offset and place with body b of n bytes. */
static bool last_is(const side_log *l, uint32_t offset, uint32_t place, const uint8_t *b, size_t n)
{
	const got *g = &l->ev[(l->count < LOG_MAX ? l->count : LOG_MAX) - 1u];

	return l->count != 0u && strcmp(g->ext, EXT) == 0 && g->offset == offset && g->place == place && g->n == n &&
	       (n == 0u || memcmp(g->body, b, n) == 0);
}

static kpnp_conn_stats server_stats(void)
{
	kpnp_conn_stats st;

	memset(&st, 0, sizeof st);
	st.size = (uint32_t)sizeof st;
	TEST_CHECK(kpnp_server_conn_stats(S.s, cid, &st) == KPNP_OK);
	return st;
}

/* ---- both ways ---- */

/* 4.7, 6.3, REQ-FRAME-015: each place each way, an even and an odd offset, the first and the last of the block: the
   event gives the extension's name, the offset, the place and the body; stream 1 is the server's only. */
static void each_place_each_way(void)
{
	static const uint32_t offsets[4] = {0u, 1u, 2u, 31u};
	static const uint32_t places[3] = {KPNP_EXT_DIRECT, KPNP_EXT_STREAM0, KPNP_EXT_STREAM1};
	uint8_t body[200];
	size_t i;
	size_t j;

	open_ready(0u);
	for (i = 0u; i < 4u; i++) {
		for (j = 0u; j < 3u; j++) {
			size_t before = cli_log.count;

			fill(body, sizeof body, (uint8_t)(i * 3u + j));
			TEST_CHECK(server_send(offsets[i], places[j], body, sizeof body) == KPNP_OK);
			pump(3u);
			TEST_CHECK(cli_log.count == before + 1u && last_is(&cli_log, offsets[i], places[j], body, sizeof body));
		}
		for (j = 0u; j < 2u; j++) {
			size_t before = srv_log.count;

			fill(body, 90u, (uint8_t)(100u + i * 3u + j));
			TEST_CHECK(client_send(offsets[i], places[j], body, 90u) == KPNP_OK);
			pump(3u);
			TEST_CHECK(srv_log.count == before + 1u && last_is(&srv_log, offsets[i], places[j], body, 90u));
		}
	}
	TEST_CHECK(server_send(5u, KPNP_EXT_DIRECT, NULL, 0u) == KPNP_OK); /* an empty body is a message */
	pump(3u);
	TEST_CHECK(last_is(&cli_log, 5u, KPNP_EXT_DIRECT, NULL, 0u));
	close_pair();
}

/* 6.4: the messages of one stream keep their order with that stream's other messages, from either side. (A server's
   COMMAND, USERINFO and CEVENT held for a command: held_command_then_extension.) */
static void order_on_a_stream(void)
{
	kpnp_param_change pc;
	size_t i;

	open_ready(0u);
	take = false;
	memset(&pc, 0, sizeof pc);
	pc.size = (uint32_t)sizeof pc;
	pc.has_rate = 1u;
	pc.rate = kpnp_rate_of(45000u);
	TEST_CHECK(server_send(2u, KPNP_EXT_STREAM0, (const uint8_t *)"a", 1u) == KPNP_OK);
	TEST_CHECK(kpnp_server_param(S.s, cid, &pc) == KPNP_OK);
	TEST_CHECK(server_send(3u, KPNP_EXT_STREAM0, (const uint8_t *)"b", 1u) == KPNP_OK);
	TEST_CHECK(server_send(2u, KPNP_EXT_STREAM0, (const uint8_t *)"c", 1u) == KPNP_OK);
	pc.rate = kpnp_rate_of(40000u);
	TEST_CHECK(client_send(4u, KPNP_EXT_STREAM0, (const uint8_t *)"x", 1u) == KPNP_OK);
	TEST_CHECK(kpnp_client_param(C.c, &pc) == KPNP_OK);
	TEST_CHECK(client_send(5u, KPNP_EXT_STREAM0, (const uint8_t *)"y", 1u) == KPNP_OK);
	pump(5u);
	/* the client's events in the order sent */
	{
		static const uint32_t want[4] = {KPNP_CEV_EXT_MESSAGE, KPNP_CEV_PARAM, KPNP_CEV_EXT_MESSAGE,
			KPNP_CEV_EXT_MESSAGE};
		static const char body_of[4] = {'a', '-', 'b', 'c'}; /* by event; the PARAM has none */

		for (i = 0u; i < 4u; i++) {
			TEST_ASSERT(ch_next(&C) == KPNP_OK);
			TEST_CHECK(C.ev.kind == want[i]);
			if (C.ev.kind == KPNP_CEV_EXT_MESSAGE) {
				TEST_CHECK(C.ev.u.ext_message.body.n == 1u && C.ev.u.ext_message.body.p[0] == (uint8_t)body_of[i]);
			}
		}
	}
	{
		static const uint32_t want[3] = {KPNP_SEV_EXT_MESSAGE, KPNP_SEV_PARAM, KPNP_SEV_EXT_MESSAGE};

		/* the server's CONNECTED event came first, and was taken by open_ready's pumps */
		for (i = 0u; i < 3u; i++) {
			TEST_ASSERT(sh_next(&S) == KPNP_OK);
			TEST_CHECK(S.ev.kind == want[i]);
		}
	}
	close_pair();
}

/* ---- types in no block ---- */

/* The client's HELLO as a played client writes it: EXT offered, and the server's answer read. */
static kpnp_result played_client_hello(sh_client *a)
{
	kpnp_ext_view e;
	uint8_t body[128];
	size_t len = 0u;
	kpnp_hello m;

	memset(&e, 0, sizeof e);
	e.size = (uint32_t)sizeof e;
	e.name_ok = 1u;
	e.name = kpnp_span_of(EXT, sizeof EXT - 1u);
	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	m.offered_count = 1u;
	m.offered[0] = kpnp_proto_ver_of(1u);
	m.present = UINT64_C(1) << 10;
	m.ext = &e;
	m.ext_count = 1u;
	if (kpnp_hello_write(&m, KPNP_FROM_CLIENT, kpnp_mspan_of(body, sizeof body), &len) != KPNP_OK) {
		return KPNP_E_INVALID;
	}
	return sh_send(&S, a, KPNP_MSG_HELLO, body, len);
}

/* The CLOSE datagrams of a connection closing are polled, over the time between them, so that its end is given. */
static void give_close_server(kpnp_conn_id c)
{
	size_t k;

	for (k = 0u; k < 10u; k++) {
		(void)sh_poll_all(&S, c);
		sh_at(&S, 100000u);
	}
}

static void give_close_client(void)
{
	size_t k;

	for (k = 0u; k < 10u; k++) {
		(void)ch_poll_all(&C);
		ch_at(&C, 100000u);
	}
}

/* A direct message of type in the next datagram of a played client. */
static kpnp_result played_direct(sh_client *a, uint64_t type)
{
	kpnp_dg g;

	kpnp_dg_start(&g, a->cid.v, a->seq++);
	kpnp_dg_msg(&g, type, "d", 1u);
	return sh_dgram(&S, &a->addr, kpnp_dg_span(&g));
}

static void played_server_start(sh_client *a)
{
	memset(&srv_log, 0, sizeof srv_log);
	take = true;
	sh_config(&S, 1u);
	S.ext[0].size = (uint32_t)sizeof S.ext[0];
	S.ext[0].name = EXT;
	S.ext[0].needs_block = 1u;
	S.cfg.ext = S.ext;
	S.cfg.ext_count = 1u;
	TEST_ASSERT(sh_create(&S, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_accept(&S, a, 1u, 4001u) == KPNP_OK);
	TEST_ASSERT(played_client_hello(a) == KPNP_OK);
	take_events();
	TEST_ASSERT(srv_log.kind[KPNP_SEV_CONNECTED] == 1u);
}

/* 6.3, REQ-UNKNOWN-001, REQ-UNKNOWN-002: on a server whose connection has the block 64 to 95, a type of the block
   is an event, odd or even, in D and S0; a type of another block is skipped when even and a protocol error when odd,
   in either place. */
static void unknown_type_server(void)
{
	static const uint8_t b[1] = {'q'};
	sh_client a;
	size_t ext_events;

	played_server_start(&a);
	TEST_CHECK(sh_send(&S, &a, EXT_BASE + 2u, b, 1u) == KPNP_OK && played_direct(&a, EXT_BASE + 3u) == KPNP_OK);
	take_events();
	TEST_CHECK(srv_log.count == 2u && srv_log.ev[0].offset == 2u && srv_log.ev[0].place == KPNP_EXT_STREAM0 &&
	           srv_log.ev[1].offset == 3u && srv_log.ev[1].place == KPNP_EXT_DIRECT);
	ext_events = srv_log.count;
	TEST_CHECK(sh_send(&S, &a, 96u, b, 1u) == KPNP_OK && played_direct(&a, 98u) == KPNP_OK); /* even: skipped */
	take_events();
	TEST_CHECK(srv_log.count == ext_events && !srv_log.closed && srv_log.kind[KPNP_SEV_CLOSED] == 0u);
	TEST_CHECK(played_direct(&a, 97u) == KPNP_OK); /* odd: a protocol error, which closes this connection only */
	give_close_server(a.cid); /* the CLOSE datagrams, after which the connection ends */
	take_events();
	TEST_CHECK(srv_log.closed && srv_log.cause == KPNP_CAUSE_PROTOCOL);
	TEST_CHECK(sh_destroy(&S));

	played_server_start(&a);
	TEST_CHECK(sh_send(&S, &a, 97u, b, 1u) == KPNP_OK); /* odd in S0 */
	give_close_server(a.cid);
	take_events();
	TEST_CHECK(srv_log.closed && srv_log.cause == KPNP_CAUSE_PROTOCOL && srv_log.count == 0u);
	TEST_CHECK(sh_destroy(&S));
}

/* A client that offered EXT with a block, played server beside it, accepted; no HELLO read yet. */
static void played_client_start(void)
{
	memset(&cli_log, 0, sizeof cli_log);
	ch_config(&C);
	C.ext[0].name = EXT;
	C.ext[0].needs_block = 1u;
	C.cfg.ext = C.ext;
	C.cfg.ext_count = 1u;
	TEST_ASSERT(ch_create(&C) == KPNP_OK);
	TEST_ASSERT(ch_accept(&C) == KPNP_OK);
}

/* An extension of a played server's HELLO: its name and the base it gives. */
typedef struct sv_ext {
	const char *name;
	uint64_t base;
} sv_ext;

/* What a played server's datagram holds around its HELLO, each a type or 0 for none: a message inside stream 1 and
   a direct message before the HELLO, a message behind the HELLO in its stream bytes, and a direct message after it. */
typedef struct around {
	uint64_t s1_before;
	uint64_t d_before;
	uint64_t s0_after;
	uint64_t d_after;
} around;

static const sv_ext one_ext = {EXT, EXT_BASE};

/* The played server's HELLO with ext (n of them) into hello; its length. */
static size_t played_hello(const sv_ext *ext, size_t n, uint8_t *hello, size_t cap)
{
	kpnp_ext_view e[3];
	size_t len = 0u;
	size_t i;
	kpnp_hello m;

	TEST_ASSERT(n <= 3u);
	memset(e, 0, sizeof e);
	for (i = 0u; i < n; i++) {
		e[i].size = (uint32_t)sizeof e[i];
		e[i].name_ok = 1u;
		e[i].base = ext[i].base;
		e[i].name = kpnp_span_of(ext[i].name, strlen(ext[i].name));
	}
	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	m.offered_count = 1u;
	m.offered[0] = kpnp_proto_ver_of(1u);
	m.present = n != 0u ? UINT64_C(1) << 10 : 0u;
	m.ext = n != 0u ? e : NULL;
	m.ext_count = n;
	TEST_ASSERT(kpnp_hello_write(&m, KPNP_FROM_SERVER, kpnp_mspan_of(hello, cap), &len) == KPNP_OK);
	return len;
}

/* The played server's datagram: its HELLO with ext, and the messages of a around it. */
static kpnp_span hello_datagram_of(const sv_ext *ext, size_t n, const around *a)
{
	static kpnp_dg g;
	uint8_t hello[160];
	uint8_t framed[300];
	size_t len = played_hello(ext, n, hello, sizeof hello);
	size_t k;

	kpnp_dg_start(&g, C.cid, C.seq++);
	if (a->s1_before != 0u) {
		k = kpnp_dg_frame(framed, a->s1_before, "s", 1u);
		kpnp_dg_stream(&g, 1u, 0u, framed, k); /* the first bytes of stream 1 */
	}
	if (a->d_before != 0u) {
		kpnp_dg_msg(&g, a->d_before, "d", 1u);
	}
	k = kpnp_dg_frame(framed, KPNP_MSG_HELLO, hello, len);
	if (a->s0_after != 0u) {
		k += kpnp_dg_frame(framed + k, a->s0_after, "yz", 2u);
	}
	kpnp_dg_stream(&g, 0u, C.off, framed, k);
	C.off += k;
	if (a->d_after != 0u) {
		kpnp_dg_msg(&g, a->d_after, "w", 1u);
	}
	return kpnp_dg_span(&g);
}

/* The played server's datagram with EXT at base 64: a direct message of type d_before (0: none), the HELLO followed
   in its stream bytes by a message of type s0_after (0: none), and a direct message of type d_after (0: none). */
static kpnp_span hello_datagram(uint64_t d_before, uint64_t s0_after, uint64_t d_after)
{
	around a;

	memset(&a, 0, sizeof a);
	a.d_before = d_before;
	a.s0_after = s0_after;
	a.d_after = d_after;
	return hello_datagram_of(&one_ext, 1u, &a);
}

/* One direct message of type t in the played server's next datagram. */
static kpnp_result played_direct_to_client(uint64_t t, const char *b)
{
	kpnp_dg g;

	kpnp_dg_start(&g, C.cid, C.seq++);
	kpnp_dg_msg(&g, t, b, strlen(b));
	return ch_dgram(&C, kpnp_dg_span(&g));
}

/* 4.7, 6.3, REQ-EXT-013: a client that offered a block extension and has not read the server's HELLO leaves a type
   of 64 and above to the session, which judges it after the messages before it: a block message on stream 0 in the
   datagram that carries the HELLO is an event; so is a direct one after the HELLO in it. */
static void pending_block_message_after_hello(void)
{
	played_client_start();
	TEST_CHECK(ch_dgram(&C, hello_datagram(0u, EXT_BASE + 2u, EXT_BASE + 5u)) == KPNP_OK);
	take_events();
	TEST_CHECK(cli_log.kind[KPNP_CEV_CONNECTED] == 1u && cli_log.count == 2u);
	TEST_CHECK(cli_log.ev[0].offset == 2u && cli_log.ev[0].place == KPNP_EXT_STREAM0 && cli_log.ev[0].n == 2u &&
	           memcmp(cli_log.ev[0].body, "yz", 2u) == 0);
	TEST_CHECK(cli_log.ev[1].offset == 5u && cli_log.ev[1].place == KPNP_EXT_DIRECT && cli_log.ev[1].n == 1u &&
	           cli_log.ev[1].body[0] == 'w');
	TEST_CHECK(!cli_log.closed);
	TEST_CHECK(ch_destroy(&C));
}

/* 6.3, REQ-UNKNOWN-001, REQ-UNKNOWN-002, REQ-EXT-013: a type of 64 and above directly in the datagram before the
   HELLO is judged as no extension's: odd is a protocol error, and none of the datagram after it is acted on (no
   CONNECTED); even is skipped. */
static void pending_direct_before_hello(void)
{
	played_client_start();
	TEST_CHECK(ch_dgram(&C, hello_datagram(EXT_BASE + 1u, 0u, 0u)) == KPNP_E_PROTOCOL);
	give_close_client();
	take_events();
	TEST_CHECK(cli_log.closed && cli_log.cause == KPNP_CAUSE_PROTOCOL && cli_log.kind[KPNP_CEV_CONNECTED] == 0u &&
	           cli_log.count == 0u);
	TEST_CHECK(ch_destroy(&C));
	played_client_start();
	TEST_CHECK(ch_dgram(&C, hello_datagram(EXT_BASE + 2u, 0u, 0u)) == KPNP_OK);
	take_events();
	TEST_CHECK(!cli_log.closed && cli_log.kind[KPNP_CEV_CONNECTED] == 1u && cli_log.count == 0u);
	TEST_CHECK(ch_destroy(&C));
}

/* 6.3: a type in no block after the HELLO in the datagram that carries it, which was read while the blocks were
   pending: odd, direct or in stream 0, is a protocol error after the HELLO took effect; even is skipped; and once
   the blocks are known the same types are judged on arrival as at the base. */
static void pending_unknown_after_hello(void)
{
	played_client_start();
	TEST_CHECK(ch_dgram(&C, hello_datagram(0u, 97u, 0u)) == KPNP_E_PROTOCOL);
	give_close_client();
	take_events();
	TEST_CHECK(cli_log.kind[KPNP_CEV_CONNECTED] == 1u && cli_log.closed && cli_log.cause == KPNP_CAUSE_PROTOCOL &&
	           cli_log.count == 0u);
	TEST_CHECK(ch_destroy(&C));
	played_client_start();
	TEST_CHECK(ch_dgram(&C, hello_datagram(0u, 0u, 97u)) == KPNP_E_PROTOCOL);
	give_close_client();
	take_events();
	TEST_CHECK(cli_log.kind[KPNP_CEV_CONNECTED] == 1u && cli_log.closed && cli_log.cause == KPNP_CAUSE_PROTOCOL &&
	           cli_log.count == 0u);
	TEST_CHECK(ch_destroy(&C));
	played_client_start();
	TEST_CHECK(ch_dgram(&C, hello_datagram(0u, 98u, 100u)) == KPNP_OK);
	take_events();
	TEST_CHECK(!cli_log.closed && cli_log.kind[KPNP_CEV_CONNECTED] == 1u && cli_log.count == 0u);
	TEST_CHECK(ch_destroy(&C));
	played_client_start();
	TEST_CHECK(ch_dgram(&C, hello_datagram(0u, 0u, 0u)) == KPNP_OK);
	TEST_CHECK(played_direct_to_client(97u, "d") == KPNP_E_PROTOCOL);
	give_close_client();
	take_events();
	TEST_CHECK(cli_log.closed && cli_log.cause == KPNP_CAUSE_PROTOCOL);
	TEST_CHECK(ch_destroy(&C));
}

/* 4.7, 6.3, REQ-EXT-013: a type of 64 and above inside stream 1 before the server's HELLO is read is judged as no
   extension's: odd is a protocol error, even is skipped. */
static void pending_stream1_before_hello(void)
{
	around a;

	memset(&a, 0, sizeof a);
	a.s1_before = EXT_BASE + 1u;
	played_client_start();
	TEST_CHECK(ch_dgram(&C, hello_datagram_of(&one_ext, 1u, &a)) == KPNP_E_PROTOCOL);
	give_close_client();
	take_events();
	TEST_CHECK(cli_log.closed && cli_log.cause == KPNP_CAUSE_PROTOCOL && cli_log.count == 0u);
	TEST_CHECK(ch_destroy(&C));
	a.s1_before = EXT_BASE + 2u;
	played_client_start();
	TEST_CHECK(ch_dgram(&C, hello_datagram_of(&one_ext, 1u, &a)) == KPNP_OK);
	take_events();
	TEST_CHECK(!cli_log.closed && cli_log.kind[KPNP_CEV_CONNECTED] == 1u && cli_log.count == 0u);
	TEST_CHECK(ch_destroy(&C));
}

/* 4.7, 6.3: a client that offered a block extension whose server activates none: once the HELLO is read the blocks
   are known to be none, the extension's message is refused, and an odd type of 64 and above is a protocol error. */
static void pending_and_no_block_given(void)
{
	played_client_start();
	TEST_CHECK(ch_dgram(&C, hello_datagram_of(NULL, 0u, &(around){0u, 0u, 0u, 0u})) == KPNP_OK);
	take_events();
	TEST_CHECK(cli_log.kind[KPNP_CEV_CONNECTED] == 1u && !cli_log.closed);
	TEST_CHECK(client_send(2u, KPNP_EXT_STREAM0, (const uint8_t *)"x", 1u) == KPNP_E_INVALID);
	TEST_CHECK(played_direct_to_client(EXT_BASE + 2u, "e") == KPNP_OK); /* even: skipped */
	TEST_CHECK(played_direct_to_client(EXT_BASE + 1u, "o") == KPNP_E_PROTOCOL);
	give_close_client();
	take_events();
	TEST_CHECK(cli_log.closed && cli_log.cause == KPNP_CAUSE_PROTOCOL && cli_log.count == 0u);
	TEST_CHECK(ch_destroy(&C));
}

/* ---- the wait for the HELLO ---- */

/* 4.7, REQ-EXT-012: a server's message directly or on stream 1 waits until the client has acknowledged the whole of
   the server's HELLO (KPNP_E_STATE, then accepted); one on stream 0 does not wait. */
static void hello_wait_before_direct_and_stream1(void)
{
	size_t round;
	kpnp_result r = KPNP_E_STATE;

	open_pair(0u);
	TEST_CHECK(server_send(1u, KPNP_EXT_STREAM0, (const uint8_t *)"x", 1u) == KPNP_E_STATE); /* not connected */
	pump(1u); /* the client's HELLO is read, the server's is sent */
	TEST_ASSERT(srv_log.kind[KPNP_SEV_CONNECTED] == 1u);
	TEST_CHECK(server_send(1u, KPNP_EXT_DIRECT, (const uint8_t *)"x", 1u) == KPNP_E_STATE);
	TEST_CHECK(server_send(1u, KPNP_EXT_STREAM1, (const uint8_t *)"x", 1u) == KPNP_E_STATE);
	for (round = 0u; round < 20u && r == KPNP_E_STATE; round++) {
		pump(1u);
		r = server_send(1u, KPNP_EXT_DIRECT, (const uint8_t *)"x", 1u);
	}
	TEST_CHECK(r == KPNP_OK && round > 0u);
	TEST_CHECK(server_send(1u, KPNP_EXT_STREAM1, (const uint8_t *)"y", 1u) == KPNP_OK);
	pump(3u);
	TEST_CHECK(cli_log.count == 2u);
	close_pair();
}

/* 4.7: a message on stream 0 is accepted as soon as the connection is connected, before the HELLO is acknowledged;
   it arrives behind the HELLO. */
static void stream0_does_not_wait(void)
{
	open_pair(0u);
	pump(1u);
	TEST_ASSERT(srv_log.kind[KPNP_SEV_CONNECTED] == 1u);
	TEST_CHECK(server_send(2u, KPNP_EXT_STREAM0, (const uint8_t *)"s0", 2u) == KPNP_OK);
	pump(5u);
	TEST_CHECK(cli_log.count == 1u && last_is(&cli_log, 2u, KPNP_EXT_STREAM0, (const uint8_t *)"s0", 2u));
	close_pair();
}

/* ---- refusals ---- */

/* 4.7, REQ-EXT-002: every refusal the header lists, on both calls: among them a name not active, and one active with
   a base of 0, which numbers nothing. */
static void refusals(void)
{
	static uint8_t big[70000];
	kpnp_ext_msg_out m;
	kpnp_conn_id gone = kpnp_conn_id_of(0x7777u);
	size_t i;

	open_ready(0u);
	m = msg("KP_NOT_THERE_V1", 0u, KPNP_EXT_STREAM0, (const uint8_t *)"x", 1u);
	TEST_CHECK(kpnp_server_ext_send(S.s, cid, &m) == KPNP_E_INVALID && kpnp_client_ext_send(C.c, &m) == KPNP_E_INVALID);
	m = msg(EXT_FLAT, 0u, KPNP_EXT_STREAM0, (const uint8_t *)"x", 1u); /* active, base 0: numbers nothing */
	TEST_CHECK(kpnp_server_ext_send(S.s, cid, &m) == KPNP_E_INVALID && kpnp_client_ext_send(C.c, &m) == KPNP_E_INVALID);
	m = msg(EXT, 0u, KPNP_EXT_STREAM0, (const uint8_t *)"x", 1u);
	TEST_CHECK(kpnp_server_ext_send(S.s, gone, &m) == KPNP_E_CLOSED);
	m.place = KPNP_EXT_STREAM1;
	TEST_CHECK(kpnp_client_ext_send(C.c, &m) == KPNP_E_INVALID); /* a client has no stream 1 */
	m.place = KPNP_EXT_STREAM0;
	m.offset = 32u;
	TEST_CHECK(kpnp_server_ext_send(S.s, cid, &m) == KPNP_E_INVALID && kpnp_client_ext_send(C.c, &m) == KPNP_E_INVALID);
	/* a stream message the peer's max_message refuses, directly a body one datagram cannot carry */
	m.offset = 2u;
	m.body = kpnp_span_of(big, 65537u);
	TEST_CHECK(kpnp_server_ext_send(S.s, cid, &m) == KPNP_E_LIMIT && kpnp_client_ext_send(C.c, &m) == KPNP_E_LIMIT);
	m.place = KPNP_EXT_STREAM1;
	TEST_CHECK(kpnp_server_ext_send(S.s, cid, &m) == KPNP_E_LIMIT);
	m.place = KPNP_EXT_DIRECT;
	m.body = kpnp_span_of(big, 1300u);
	TEST_CHECK(kpnp_server_ext_send(S.s, cid, &m) == KPNP_E_LIMIT && kpnp_client_ext_send(C.c, &m) == KPNP_E_LIMIT);
	/* no room: nothing is queued, and a message that fits goes after the queue is polled */
	m.place = KPNP_EXT_STREAM0;
	m.body = kpnp_span_of(big, 6000u);
	for (i = 0u; i < 200u && kpnp_server_ext_send(S.s, cid, &m) == KPNP_OK; i++) {
	}
	TEST_CHECK_(i > 1u && i < 200u && kpnp_server_ext_send(S.s, cid, &m) == KPNP_E_BUFFER, "i %u", (unsigned)i);
	TEST_CHECK(!srv_log.closed);
	pump(300u);
	TEST_CHECK(cli_log.count == i && !cli_log.closed && !srv_log.closed);
	TEST_CHECK(kpnp_server_ext_send(S.s, cid, &m) == KPNP_OK);
	/* the connection is closed: KPNP_E_CLOSED on both */
	TEST_CHECK(kpnp_client_close(C.c, kpnp_close_reason_of(KPNP_CLOSE_FINISHED), "bye") == KPNP_OK);
	m.body = kpnp_span_of(big, 1u);
	TEST_CHECK(kpnp_client_ext_send(C.c, &m) == KPNP_E_CLOSED);
	pump(60u);
	TEST_CHECK(kpnp_server_ext_send(S.s, cid, &m) == KPNP_E_CLOSED);
	close_pair();
}

/* REQ-EXT-002: a client does not send anything an extension defines before KPNP_CEV_CONNECTED: the attempt is
   accepted, the server's HELLO is not read yet, and then the call is KPNP_E_STATE, whatever it names. */
static void client_refuses_before_connected(void)
{
	kpnp_ext_msg_out m = msg(EXT, 0u, KPNP_EXT_STREAM0, (const uint8_t *)"x", 1u);

	open_pair(0u); /* the connect exchange is done: the client's engine uses KPNP, no datagram yet */
	TEST_CHECK(kpnp_client_ext_send(C.c, &m) == KPNP_E_STATE);
	pump(1u); /* the client's HELLO goes, the server's comes back */
	TEST_CHECK(cli_log.kind[KPNP_CEV_CONNECTED] == 1u);
	TEST_CHECK(kpnp_client_ext_send(C.c, &m) == KPNP_OK);
	close_pair();
}

/* ---- the direct queue ---- */

/* 4.7, 11.2: a direct message not gone within 250 ms is dropped and counted; and so is one still waiting when the
   server queues the next level. */
static void direct_dropped_late_and_at_a_level(void)
{
	uint64_t before;

	open_ready(0u);
	TEST_ASSERT(sh_classes_min(&S) == KPNP_OK);
	before = server_stats().direct_dropped;
	TEST_CHECK(server_send(1u, KPNP_EXT_DIRECT, (const uint8_t *)"late", 4u) == KPNP_OK);
	sh_at(&S, 300000u);
	pump(1u);
	TEST_CHECK(cli_log.count == 0u && server_stats().direct_dropped == before + 1u);
	TEST_CHECK(server_send(1u, KPNP_EXT_DIRECT, (const uint8_t *)"in time", 7u) == KPNP_OK);
	sh_at(&S, 200000u);
	ch_at(&C, 500000u);
	pump(1u);
	TEST_CHECK(cli_log.count == 1u && server_stats().direct_dropped == before + 1u);
	TEST_CHECK(server_send(1u, KPNP_EXT_DIRECT, (const uint8_t *)"level", 5u) == KPNP_OK);
	TEST_CHECK(kpnp_server_level(S.s, cid, kpnp_entity_of(1u)) == KPNP_OK);
	TEST_CHECK(server_stats().direct_dropped == before + 2u);
	/* the level's declarations went out within the call: a message may be sent at once after it */
	TEST_CHECK(server_send(2u, KPNP_EXT_STREAM0, (const uint8_t *)"after", 5u) == KPNP_OK);
	pump(5u);
	TEST_CHECK(cli_log.count == 2u && last_is(&cli_log, 2u, KPNP_EXT_STREAM0, (const uint8_t *)"after", 5u));
	close_pair();
}

/* ---- the life of a direct message ---- */

/* The latest time the endpoints were given: a poll at the harness's time, so that a call made next is made then. */
static void sync_now(void)
{
	(void)sh_poll_all(&S, cid);
	(void)ch_poll_all(&C);
}

/* 4.7, 5.5: a direct message is dropped once more than 250 milliseconds have passed since the call that queued it: a
   poll at exactly 250,000 microseconds after still sends it, one at 250,001 does not, on either side. */
static void direct_life_edges(void)
{
	kpnp_conn_stats cs;
	uint64_t before;

	open_ready(0u);
	before = server_stats().direct_dropped;
	sync_now();
	TEST_CHECK(server_send(1u, KPNP_EXT_DIRECT, (const uint8_t *)"a", 1u) == KPNP_OK);
	sh_at(&S, 250000u);
	pump(1u);
	TEST_CHECK(cli_log.count == 1u && server_stats().direct_dropped == before);
	sync_now();
	TEST_CHECK(server_send(1u, KPNP_EXT_DIRECT, (const uint8_t *)"b", 1u) == KPNP_OK);
	sh_at(&S, 250001u);
	pump(1u);
	TEST_CHECK(cli_log.count == 1u && server_stats().direct_dropped == before + 1u);
	memset(&cs, 0, sizeof cs);
	cs.size = (uint32_t)sizeof cs;
	TEST_ASSERT(kpnp_client_conn_stats(C.c, &cs) == KPNP_OK);
	before = cs.direct_dropped;
	sync_now();
	TEST_CHECK(client_send(1u, KPNP_EXT_DIRECT, (const uint8_t *)"c", 1u) == KPNP_OK);
	ch_at(&C, 250000u);
	pump(1u);
	TEST_CHECK(srv_log.count == 1u);
	sync_now();
	TEST_CHECK(client_send(1u, KPNP_EXT_DIRECT, (const uint8_t *)"d", 1u) == KPNP_OK);
	ch_at(&C, 250001u);
	pump(1u);
	TEST_ASSERT(kpnp_client_conn_stats(C.c, &cs) == KPNP_OK);
	TEST_CHECK(srv_log.count == 1u && cs.direct_dropped == before + 1u);
	close_pair();
}

/* ---- the largest body of each place ---- */

/* 4.7: the largest body each place takes is delivered whole and the next size is KPNP_E_LIMIT: directly, what one
   datagram holds beside its header; on a stream, the peer's max_message. */
static void largest_body_each_place(void)
{
	static uint8_t body[BODY_MAX];
	static const uint32_t places[3] = {KPNP_EXT_DIRECT, KPNP_EXT_STREAM0, KPNP_EXT_STREAM1};
	size_t largest[3];
	size_t j;
	size_t n;

	open_ready(4096u);
	fill(body, sizeof body, 3u);
	for (j = 0u; j < 3u; j++) {
		for (n = j == 0u ? 1000u : 4090u; n < BODY_MAX; n++) {
			kpnp_result r = server_send(30u, places[j], body, n);

			TEST_ASSERT(r == KPNP_OK || r == KPNP_E_LIMIT);
			if (r == KPNP_E_LIMIT) {
				break;
			}
			pump(2u);
		}
		largest[j] = n - 1u;
		TEST_CHECK_(largest[j] >= 1100u && largest[j] < 1200u * (j == 0u ? 1u : 4u), "largest %u", (unsigned)largest[j]);
		cli_log.count = 0u;
		TEST_CHECK(server_send(30u, places[j], body, largest[j]) == KPNP_OK);
		pump(3u);
		TEST_CHECK(cli_log.count == 1u && last_is(&cli_log, 30u, places[j], body, largest[j]));
	}
	TEST_CHECK(largest[1] == 4096u && largest[2] == 4096u);
	for (j = 0u; j < 2u; j++) {
		for (n = j == 0u ? 1000u : 4090u; n < BODY_MAX; n++) {
			kpnp_result r = client_send(30u, places[j], body, n);

			TEST_ASSERT(r == KPNP_OK || r == KPNP_E_LIMIT);
			if (r == KPNP_E_LIMIT) {
				break;
			}
			pump(2u);
		}
		TEST_CHECK(n - 1u == largest[j]);
		srv_log.count = 0u;
		TEST_CHECK(client_send(30u, places[j], body, largest[j]) == KPNP_OK);
		pump(3u);
		TEST_CHECK(srv_log.count == 1u && last_is(&srv_log, 30u, places[j], body, largest[j]));
	}
	close_pair();
}

/* The rounds it takes, at most 200, until a side's next events hold an extension message of n bytes equal to b. */
static bool arrives_whole(bool to_client, const uint8_t *b, size_t n)
{
	size_t k;

	for (k = 0u; k < 200u; k++) {
		pump(1u);
		while (to_client ? ch_next(&C) == KPNP_OK : sh_next(&S) == KPNP_OK) {
			kpnp_span body = to_client ? C.ev.u.ext_message.body : S.ev.u.ext_message.body;
			bool ext = to_client ? C.ev.kind == KPNP_CEV_EXT_MESSAGE : S.ev.kind == KPNP_SEV_EXT_MESSAGE;

			if (ext) {
				return body.n == n && memcmp(body.p, b, n) == 0;
			}
		}
	}
	return false;
}

/* 4.5, 4.7: at the default limits a server's message of 65536 bytes, the most the client's max_message allows, goes
   inside stream 0 and arrives whole: the server's send queue takes it and the client's event store holds it. The
   client's largest is what its stream 0 queue holds, and arrives whole too; one byte more, which no wait would let
   go, is refused at once. */
static void largest_stream0_at_the_defaults(void)
{
	static uint8_t big[65536];

	open_ready(0u);
	take = false;
	fill(big, sizeof big, 9u);
	TEST_CHECK(server_send(4u, KPNP_EXT_STREAM0, big, sizeof big) == KPNP_OK);
	TEST_CHECK(arrives_whole(true, big, sizeof big));
	fill(big, sizeof big, 77u);
	/* the client's stream 0 queue at its default budget is 65536 bytes, the framing included: 65532 bytes of body
	   with a type of one byte and a length of three is its largest message; one the server's max_message allows
	   beyond that is KPNP_E_INVALID, as its queue could never take it, and nothing is queued */
	TEST_CHECK(client_send(5u, KPNP_EXT_STREAM0, big, 65533u) == KPNP_E_INVALID);
	TEST_CHECK(client_send(5u, KPNP_EXT_STREAM0, big, sizeof big) == KPNP_E_INVALID);
	TEST_CHECK(client_send(5u, KPNP_EXT_STREAM0, big, 65532u) == KPNP_OK);
	TEST_CHECK(arrives_whole(false, big, 65532u));
	close_pair();
}

/* The least conn_arena_budget a server with offers() creates with. */
static size_t least_server_budget(void)
{
	size_t lo = 1u;
	size_t hi = (size_t)1u << 22;
	kpnp_server *probe = NULL;

	while (lo < hi) {
		size_t mid = lo + (hi - lo) / 2u;

		sh_config(&S, 1u);
		offers(0u);
		S.cfg.conn_arena_budget = mid;
		if (kpnp_server_create(&S.cfg, &probe) == KPNP_OK) {
			kpnp_server_destroy(probe);
			hi = mid;
		} else {
			lo = mid + 1u;
		}
	}
	return lo;
}

/* 4.7: a server whose conn_arena_budget leaves stream 0 a queue smaller than the client's max_message refuses at once
   a message its queue could never take, and the largest it takes is queued and arrives whole. */
static void stream0_past_the_server_queue(void)
{
	static uint8_t big[65536];
	size_t n = sizeof big;
	kpnp_result r = KPNP_E_INVALID;

	s_budget = least_server_budget();
	open_ready(0u);
	take = false;
	fill(big, sizeof big, 21u);
	while (n > 0u && (r = server_send(6u, KPNP_EXT_STREAM0, big, n)) == KPNP_E_INVALID) {
		n--;
	}
	s_budget = 0u;
	/* the queue is the least create allows, well below 65536 bytes: the first size not refused is taken whole */
	TEST_CHECK_(n > 1000u && n < sizeof big - 4u, "largest %u", (unsigned)n);
	TEST_CHECK(r == KPNP_OK);
	TEST_CHECK(arrives_whole(true, big, n));
	TEST_CHECK(server_send(6u, KPNP_EXT_STREAM0, big, n + 1u) == KPNP_E_INVALID);
	close_pair();
}

/* ---- the event queue ---- */

/* 4.7: with the events not taken the client's ring fills and the messages wait where delivery holds them: taking the
   events gives every one, in order, none lost. */
static void event_queue_full_waits(void)
{
	uint8_t b[2];
	size_t i;
	size_t seen = 0u;

	open_ready(0u);
	take = false;
	for (i = 0u; i < 150u; i++) {
		b[0] = (uint8_t)i;
		b[1] = (uint8_t)(i >> 8);
		TEST_ASSERT(server_send(2u, KPNP_EXT_STREAM0, b, 2u) == KPNP_OK);
		if (i % 10u == 9u) {
			pump(1u);
		}
	}
	pump(20u);
	while (seen < 200u && ch_next(&C) == KPNP_OK) {
		if (C.ev.kind == KPNP_CEV_EXT_MESSAGE) {
			TEST_CHECK(C.ev.u.ext_message.body.n == 2u && C.ev.u.ext_message.body.p[0] == (uint8_t)seen);
			seen++;
		}
		if (seen % 20u == 0u) {
			pump(1u);
		}
	}
	TEST_CHECK(seen == 150u);
	close_pair();
}

/* ---- the level ---- */

/* 4.7, kpnp.h "The end of a level": an extension's message not yet taken stays across a level begun, as given, and
   is not counted as dropped. */
static void event_kept_across_a_level(void)
{
	uint64_t before;
	size_t i;

	open_ready(0u);
	before = server_stats().events_dropped;
	take = false;
	for (i = 0u; i < 3u; i++) {
		TEST_CHECK(client_send(2u, KPNP_EXT_STREAM0, (const uint8_t *)"kept", 4u) == KPNP_OK);
	}
	pump(5u);
	TEST_CHECK(sh_level(&S, KPNP_LEVEL_OPEN) == KPNP_OK);
	take = true;
	take_events();
	TEST_CHECK(srv_log.count == 3u && last_is(&srv_log, 2u, KPNP_EXT_STREAM0, (const uint8_t *)"kept", 4u));
	TEST_CHECK(server_stats().events_dropped == before);
	close_pair();
}

/* ---- two blocks, and a high base ---- */

/* The extension the latest event of a side names is name, at offset and place. */
static bool last_named(const side_log *l, const char *name, uint32_t offset, uint32_t place)
{
	const got *g = &l->ev[(l->count < LOG_MAX ? l->count : LOG_MAX) - 1u];

	return l->count != 0u && strcmp(g->ext, name) == 0 && g->offset == offset && g->place == place;
}

/* The three offers of a side: EXT_FLAT, which numbers nothing, first, then EXT and EXT2 with blocks. */
static void three_offers(kpnp_ext_offer *list)
{
	memset(list, 0, 3u * sizeof *list);
	list[0].size = list[1].size = list[2].size = (uint32_t)sizeof list[0];
	list[0].name = EXT_FLAT;
	list[1].name = EXT;
	list[1].needs_block = 1u;
	list[2].name = EXT2;
	list[2].needs_block = 1u;
}

/* 4.7: three extensions active, the first numbering nothing: the server gives EXT the block 64 and EXT2 the block 96,
   and a message sent by either name, in every place either side has, arrives as that extension's, at its offset. */
static void two_blocks_after_a_flat_one(void)
{
	static kpnp_ext_offer s_list[3];
	static kpnp_ext_offer c_list[3];
	static const char *const names[2] = {EXT, EXT2};
	static const uint32_t places[3] = {KPNP_EXT_DIRECT, KPNP_EXT_STREAM0, KPNP_EXT_STREAM1};
	size_t i;
	size_t j;

	memset(&srv_log, 0, sizeof srv_log);
	memset(&cli_log, 0, sizeof cli_log);
	take = true;
	sh_config(&S, 1u);
	ch_config(&C);
	three_offers(s_list);
	three_offers(c_list);
	S.cfg.ext = s_list;
	S.cfg.ext_count = 3u;
	C.cfg.ext = c_list;
	C.cfg.ext_count = 3u;
	TEST_ASSERT(sh_create(&S, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(ch_create(&C) == KPNP_OK);
	from = sh_addr(1u, 27901u);
	TEST_ASSERT(xh_connect(&S, &C, &from, &cid) == KPNP_OK);
	pump(10u);
	for (i = 0u; i < 2u; i++) {
		for (j = 0u; j < 3u; j++) {
			kpnp_ext_msg_out m = msg(names[i], (uint32_t)(31u - j), places[j], (const uint8_t *)"b", 1u);

			TEST_CHECK(kpnp_server_ext_send(S.s, cid, &m) == KPNP_OK);
			pump(3u);
			TEST_CHECK(last_named(&cli_log, names[i], (uint32_t)(31u - j), places[j]));
			if (j < 2u) {
				TEST_CHECK(kpnp_client_ext_send(C.c, &m) == KPNP_OK);
				pump(3u);
				TEST_CHECK(last_named(&srv_log, names[i], (uint32_t)(31u - j), places[j]));
			}
		}
	}
	close_pair();
}

/* 4.7, 6.3, REQ-UNKNOWN-001, REQ-UNKNOWN-002: a played server gives EXT_FLAT no block, EXT 64 and EXT2 96: 95 is
   EXT's last type, 96 EXT2's first and 127 its last; 128 lies in no block and is skipped, 129 is a protocol error. */
static void two_blocks_at_their_edges(void)
{
	static kpnp_ext_offer list[3];
	static const sv_ext three[3] = {{EXT_FLAT, 0u}, {EXT, 64u}, {EXT2, 96u}};

	memset(&cli_log, 0, sizeof cli_log);
	ch_config(&C);
	three_offers(list);
	C.cfg.ext = list;
	C.cfg.ext_count = 3u;
	TEST_ASSERT(ch_create(&C) == KPNP_OK);
	TEST_ASSERT(ch_accept(&C) == KPNP_OK);
	TEST_CHECK(ch_dgram(&C, hello_datagram_of(three, 3u, &(around){0u, 0u, 0u, 0u})) == KPNP_OK);
	TEST_CHECK(played_direct_to_client(95u, "a") == KPNP_OK && played_direct_to_client(96u, "b") == KPNP_OK &&
	           played_direct_to_client(127u, "c") == KPNP_OK && played_direct_to_client(128u, "d") == KPNP_OK);
	take_events();
	TEST_CHECK(cli_log.count == 3u && !cli_log.closed);
	TEST_CHECK(strcmp(cli_log.ev[0].ext, EXT) == 0 && cli_log.ev[0].offset == 31u);
	TEST_CHECK(strcmp(cli_log.ev[1].ext, EXT2) == 0 && cli_log.ev[1].offset == 0u);
	TEST_CHECK(strcmp(cli_log.ev[2].ext, EXT2) == 0 && cli_log.ev[2].offset == 31u);
	TEST_CHECK(played_direct_to_client(129u, "e") == KPNP_E_PROTOCOL);
	TEST_CHECK(ch_destroy(&C));
}

/* The largest body the client sends directly by EXT's name, found from above: the first size not KPNP_E_LIMIT. */
static size_t largest_client_direct(void)
{
	static uint8_t body[1500];
	size_t n;
	kpnp_result r = KPNP_E_LIMIT;

	for (n = sizeof body; n > 0u && r == KPNP_E_LIMIT; n--) {
		r = client_send(2u, KPNP_EXT_DIRECT, body, n);
	}
	TEST_CHECK(r == KPNP_OK);
	return n + 1u;
}

/* 4.7: a block at a high base, 2^49, whose types take eight bytes: the server's messages at offsets 0 and 31 arrive,
   and the client's largest direct body is seven bytes less than at base 64, whose types take one. */
static void a_block_at_a_high_base(void)
{
	static const sv_ext high = {EXT, UINT64_C(1) << 49};
	size_t at_high;
	size_t at_64;

	played_client_start();
	TEST_ASSERT(ch_dgram(&C, hello_datagram_of(&high, 1u, &(around){0u, 0u, 0u, 0u})) == KPNP_OK);
	TEST_CHECK(played_direct_to_client(high.base, "a") == KPNP_OK &&
	           played_direct_to_client(high.base + 31u, "b") == KPNP_OK);
	take_events();
	TEST_CHECK(cli_log.count == 2u && cli_log.ev[0].offset == 0u && cli_log.ev[1].offset == 31u && !cli_log.closed);
	at_high = largest_client_direct();
	TEST_CHECK(ch_destroy(&C));
	played_client_start();
	TEST_ASSERT(ch_dgram(&C, hello_datagram(0u, 0u, 0u)) == KPNP_OK);
	take_events();
	at_64 = largest_client_direct();
	TEST_CHECK(ch_destroy(&C));
	TEST_CHECK(at_64 > 1000u && at_64 - at_high == 7u);
}

/* ---- a server's hold queue ---- */

/* A COMMAND of the played client a issued after command after, with text. */
static kpnp_result played_command(sh_client *a, uint32_t after, const char *text)
{
	uint8_t body[64];
	size_t len = 0u;
	kpnp_command c;

	memset(&c, 0, sizeof c);
	c.size = (uint32_t)sizeof c;
	c.after = kpnp_cmd_num_of(after);
	c.text = kpnp_span_of(text, strlen(text));
	if (kpnp_command_write(&c, kpnp_mspan_of(body, sizeof body), &len) != KPNP_OK) {
		return KPNP_E_INVALID;
	}
	return sh_send(&S, a, KPNP_MSG_COMMAND, body, len);
}

/* The kinds of the server's events taken now, in order, at most cap; how many. */
static size_t server_kinds(uint32_t *kinds, size_t cap)
{
	size_t n = 0u;

	while (sh_next(&S) == KPNP_OK) {
		if (n < cap) {
			kinds[n] = S.ev.kind;
		}
		n++;
	}
	return n;
}

/* 4.7, 6.4, 10, REQ-INPUT-008: an extension's message inside stream 0 behind a COMMAND the server holds for the
   command it comes after waits behind it: nothing is given until the wait of one second ends, and then the COMMAND
   and the message in stream 0's order. One larger than a held text lets the held COMMAND go at once, and follows
   it. */
static void held_command_then_extension(void)
{
	static uint8_t big[1100];
	uint32_t kinds[4];
	sh_client a;

	played_server_start(&a);
	TEST_ASSERT(played_command(&a, 5u, "say hi") == KPNP_OK);
	TEST_ASSERT(sh_send(&S, &a, EXT_BASE + 2u, "e", 1u) == KPNP_OK);
	TEST_CHECK(server_kinds(kinds, 4u) == 0u);
	sh_at(&S, 1100000u);
	(void)sh_poll_all(&S, a.cid);
	TEST_CHECK(server_kinds(kinds, 4u) == 2u && kinds[0] == KPNP_SEV_COMMAND && kinds[1] == KPNP_SEV_EXT_MESSAGE);
	TEST_ASSERT(played_command(&a, 6u, "say ho") == KPNP_OK);
	TEST_CHECK(server_kinds(kinds, 4u) == 0u);
	fill(big, sizeof big, 1u);
	TEST_ASSERT(sh_send(&S, &a, EXT_BASE + 4u, big, sizeof big) == KPNP_OK);
	TEST_CHECK(server_kinds(kinds, 4u) == 2u && kinds[0] == KPNP_SEV_COMMAND && kinds[1] == KPNP_SEV_EXT_MESSAGE);
	TEST_CHECK(sh_destroy(&S));
}

/* ---- recorded and played ---- */

/* The events a demo player gave of a file: the extension events (the first LOG_MAX of them), and whether the play
   ended cleanly (a record of kind 5) or with KPNP_DIAG_DEMO_EXT. */
typedef struct played {
	side_log log;
	bool connected;
	uint32_t cause;
	uint32_t close_diag;
} played;

static void play_file(const uint8_t *file, size_t n, const kpnp_ext_offer *list, size_t list_n, played *out)
{
	kpnp_test_alloc pa;
	kpnp_limits lim = C.lim;
	kpnp_demo_player_config cfg;
	kpnp_demo_player *p = NULL;
	kpnp_client_event ev;
	size_t taken = 0u;

	memset(out, 0, sizeof *out);
	kpnp_test_alloc_init(&pa, 0u, 0u);
	memset(&cfg, 0, sizeof cfg);
	cfg.size = (uint32_t)sizeof cfg;
	cfg.limits = &lim;
	cfg.alloc = &pa.port;
	cfg.ext = list;
	cfg.ext_count = list_n;
	TEST_ASSERT(kpnp_demo_player_create(&cfg, &p) == KPNP_OK);
	(void)kpnp_demo_player_feed(p, kpnp_span_of(file, n), &taken);
	(void)kpnp_demo_player_finish(p);
	for (;;) {
		memset(&ev, 0, sizeof ev);
		ev.size = (uint32_t)sizeof ev;
		if (kpnp_demo_player_next_event(p, &ev) != KPNP_OK) {
			break;
		}
		if (ev.kind == KPNP_CEV_CONNECTED) {
			out->connected = true;
		} else if (ev.kind == KPNP_CEV_EXT_MESSAGE) {
			note(&out->log, ev.u.ext_message.ext, ev.u.ext_message.offset, ev.u.ext_message.place,
				ev.u.ext_message.body);
		} else if (ev.kind == KPNP_CEV_CLOSED) {
			out->cause = ev.u.closed.cause;
			out->close_diag = ev.u.closed.summary->close_diag;
		}
	}
	kpnp_demo_player_destroy(p);
	TEST_CHECK(kpnp_test_alloc_clean(&pa) && kpnp_test_alloc_drain(&pa) == 0u);
}

/* 13, 4.7, REQ-DEMO-030: a connection recorded while the server sent an extension's messages in every place plays
   back with the messages of stream 0 and the direct ones as events with the extension's name when the player's list
   names it with a block, and the one inside stream 1 is not in the file; a list that does not name it ends play with
   KPNP_DIAG_DEMO_EXT. */
static void recorded_and_played(void)
{
	static uint8_t file[1u << 16];
	size_t n = 0u;
	played pl;
	kpnp_ext_offer list[1];

	open_ready(0u);
	TEST_ASSERT(kpnp_client_demo_start(C.c, 0u, C.now) == KPNP_OK);
	TEST_CHECK(server_send(2u, KPNP_EXT_STREAM0, (const uint8_t *)"s0", 2u) == KPNP_OK);
	TEST_CHECK(server_send(3u, KPNP_EXT_DIRECT, (const uint8_t *)"dir", 3u) == KPNP_OK);
	TEST_CHECK(server_send(4u, KPNP_EXT_STREAM1, (const uint8_t *)"s1", 2u) == KPNP_OK);
	pump(5u);
	TEST_CHECK(cli_log.count == 3u);
	TEST_ASSERT(kpnp_client_demo_stop(C.c) == KPNP_OK);
	TEST_ASSERT(kpnp_client_demo_take(C.c, kpnp_mspan_of(file, sizeof file), &n) == KPNP_OK && n != 0u);
	memset(list, 0, sizeof list);
	list[0].size = (uint32_t)sizeof list[0];
	list[0].name = EXT;
	list[0].needs_block = 1u;
	play_file(file, n, list, 1u, &pl);
	TEST_CHECK(pl.connected && pl.cause == KPNP_CAUSE_DEMO && pl.close_diag == 0u);
	TEST_CHECK(pl.log.count == 2u);
	TEST_CHECK(strcmp(pl.log.ev[0].ext, EXT) == 0 && pl.log.ev[0].offset == 2u && pl.log.ev[0].place == KPNP_EXT_STREAM0 &&
	           pl.log.ev[0].n == 2u && memcmp(pl.log.ev[0].body, "s0", 2u) == 0);
	TEST_CHECK(strcmp(pl.log.ev[1].ext, EXT) == 0 && pl.log.ev[1].offset == 3u && pl.log.ev[1].place == KPNP_EXT_DIRECT &&
	           pl.log.ev[1].n == 3u && memcmp(pl.log.ev[1].body, "dir", 3u) == 0);
	play_file(file, n, NULL, 0u, &pl);
	TEST_CHECK(!pl.connected && pl.cause == KPNP_CAUSE_DEMO && pl.close_diag == KPNP_DIAG_DEMO_EXT && pl.log.count == 0u);
	list[0].needs_block = 0u;
	play_file(file, n, list, 1u, &pl);
	TEST_CHECK(!pl.connected && pl.close_diag == KPNP_DIAG_DEMO_EXT);
	close_pair();
}

/* 13, 4.7: a message of a type of 64 and above that the session skips is not recorded: the file holds the messages
   of the block only. */
static void skipped_not_recorded(void)
{
	static uint8_t file[1u << 16];
	size_t n = 0u;
	size_t at;
	played pl;
	kpnp_ext_offer list[1];

	played_client_start();
	TEST_CHECK(ch_dgram(&C, hello_datagram(0u, 0u, 0u)) == KPNP_OK);
	take_events();
	TEST_ASSERT(kpnp_client_demo_start(C.c, 0u, C.now) == KPNP_OK);
	/* a block message, a type of no block (even: skipped), another block message, in one datagram */
	{
		static kpnp_dg g;

		kpnp_dg_start(&g, C.cid, C.seq++);
		kpnp_dg_msg(&g, EXT_BASE + 6u, "one", 3u);
		kpnp_dg_msg(&g, 100u, "none", 4u);
		kpnp_dg_msg(&g, EXT_BASE + 7u, "two", 3u);
		TEST_CHECK(ch_dgram(&C, kpnp_dg_span(&g)) == KPNP_OK);
	}
	take_events();
	TEST_CHECK(cli_log.count == 2u);
	TEST_ASSERT(kpnp_client_demo_stop(C.c) == KPNP_OK);
	TEST_ASSERT(kpnp_client_demo_take(C.c, kpnp_mspan_of(file, sizeof file), &n) == KPNP_OK);
	for (at = 0u; at + 4u <= n; at++) { /* "none" is nowhere in the bytes */
		TEST_CHECK(memcmp(file + at, "none", 4u) != 0);
	}
	memset(list, 0, sizeof list);
	list[0].size = (uint32_t)sizeof list[0];
	list[0].name = EXT;
	list[0].needs_block = 1u;
	play_file(file, n, list, 1u, &pl);
	TEST_CHECK(pl.log.count == 2u && pl.log.ev[0].offset == 6u && pl.log.ev[1].offset == 7u);
	TEST_CHECK(ch_destroy(&C));
}

TEST_LIST = {
	{"each_place_each_way", each_place_each_way},
	{"order_on_a_stream", order_on_a_stream},
	{"unknown_type_server", unknown_type_server},
	{"pending_block_message_after_hello", pending_block_message_after_hello},
	{"pending_direct_before_hello", pending_direct_before_hello},
	{"pending_unknown_after_hello", pending_unknown_after_hello},
	{"pending_stream1_before_hello", pending_stream1_before_hello},
	{"pending_and_no_block_given", pending_and_no_block_given},
	{"hello_wait_before_direct_and_stream1", hello_wait_before_direct_and_stream1},
	{"stream0_does_not_wait", stream0_does_not_wait},
	{"refusals", refusals},
	{"client_refuses_before_connected", client_refuses_before_connected},
	{"direct_dropped_late_and_at_a_level", direct_dropped_late_and_at_a_level},
	{"direct_life_edges", direct_life_edges},
	{"largest_body_each_place", largest_body_each_place},
	{"largest_stream0_at_the_defaults", largest_stream0_at_the_defaults},
	{"stream0_past_the_server_queue", stream0_past_the_server_queue},
	{"event_queue_full_waits", event_queue_full_waits},
	{"event_kept_across_a_level", event_kept_across_a_level},
	{"two_blocks_after_a_flat_one", two_blocks_after_a_flat_one},
	{"two_blocks_at_their_edges", two_blocks_at_their_edges},
	{"a_block_at_a_high_base", a_block_at_a_high_base},
	{"held_command_then_extension", held_command_then_extension},
	{"recorded_and_played", recorded_and_played},
	{"skipped_not_recorded", skipped_not_recorded},
	{NULL, NULL}
};
