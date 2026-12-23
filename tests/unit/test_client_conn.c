/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.client_conn: the client's connection (4.5, 4.6, 5.1, 5.5, 5.6, 10): its datagrams, a protocol error, the
   peer's CLOSE and its reason, the client's close, CONNECTED and PARAM, the messages the caller sends and their
   room, a short poll buffer, the event ring's back-pressure, time, and the failure sweeps of both ports. */

#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "client_harness.h"
#include "endpoint/kpnp_client_impl.h"
#include "kpnp/codec/control.h"
#include "kpnp_test_dgram.h"
#include "kpnp_test_sweep.h"

static ch g;

/* The extension a test makes active: the client offers it, the server's HELLO gives it base 64. */
#define EXT_NAME "KP_SEA_V1"
#define EXT_BASE 64u

/* The server's HELLO with rate 30000, the software "srv 1" and, when with_ext, EXT_NAME at EXT_BASE. */
static kpnp_result send_hello_with(bool with_ext)
{
	kpnp_ext_view e;
	uint8_t body[128];
	size_t len = 0u;
	kpnp_hello m;

	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	m.offered_count = 1u;
	m.offered[0] = kpnp_proto_ver_of(1u);
	m.present = (UINT64_C(1) << 3) | (UINT64_C(1) << 13);
	m.rate = kpnp_rate_of(30000u);
	m.software = kpnp_span_of("srv 1", 5u);
	if (with_ext) {
		memset(&e, 0, sizeof e);
		e.size = (uint32_t)sizeof e;
		e.name_ok = 1u;
		e.base = EXT_BASE;
		e.name = kpnp_span_of(EXT_NAME, sizeof EXT_NAME - 1u);
		m.present |= UINT64_C(1) << 10;
		m.ext = &e;
		m.ext_count = 1u;
	}
	if (kpnp_hello_write(&m, KPNP_FROM_SERVER, kpnp_mspan_of(body, sizeof body), &len) != KPNP_OK) {
		return KPNP_E_INVALID;
	}
	return ch_send(&g, KPNP_MSG_HELLO, body, len);
}

/* A client that offers EXT_NAME, connected with it active. */
static void connected_with_ext(void)
{
	ch_config(&g);
	g.ext[0].name = EXT_NAME;
	g.ext[0].needs_block = 1u;
	g.cfg.ext = g.ext;
	g.cfg.ext_count = 1u;
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_accept(&g) == KPNP_OK);
	TEST_ASSERT(send_hello_with(true) == KPNP_OK);
	TEST_ASSERT(ch_next(&g) == KPNP_OK && g.ev.kind == KPNP_CEV_CONNECTED);
}

/* A PARAM body of the server's with rate r. */
static size_t param_body(uint64_t r, uint8_t *out, size_t cap)
{
	kpnp_param m;
	size_t len = 0u;

	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	m.present = UINT64_C(1) << 3;
	m.rate = kpnp_rate_of(r);
	(void)kpnp_param_write(&m, KPNP_FROM_SERVER, kpnp_mspan_of(out, cap), &len);
	return len;
}

/* n framed PARAM messages into out (room for 60 at least); their bytes. */
static size_t params_framed(uint8_t *out, size_t n)
{
	uint8_t body[32];
	size_t at = 0u;
	size_t i;

	for (i = 0u; i < n; i++) {
		size_t len = param_body(30000u + i, body, sizeof body);

		at += kpnp_dg_frame(out + at, KPNP_MSG_PARAM, body, len);
	}
	return at;
}

/* n PARAM messages on stream 0 at the next offset, in a STREAM message of d. */
static void params_stream(kpnp_dg *d, size_t n)
{
	uint8_t framed[1200];
	size_t at = params_framed(framed, n);

	kpnp_dg_stream(d, 0u, g.off, framed, at);
	g.off += at;
}

/* The server's next datagram: n PARAM messages on stream 0. */
static kpnp_span params_dg(size_t n)
{
	static kpnp_dg d;

	kpnp_dg_start(&d, g.cid, g.seq++);
	params_stream(&d, n);
	return kpnp_dg_span(&d);
}

/* Polls for one second of time in steps of 100 ms; the CLOSE messages given, each reason in *reasons (at most 8),
   and every reason 7 counted in *sevens. */
static size_t closes_over_a_second(uint64_t *reasons, size_t *sevens)
{
	size_t n = 0u;
	size_t k;
	sh_out o;

	*sevens = 0u;
	for (k = 0u; k < 10u; k++) {
		while (ch_poll(&g, &o) == KPNP_OK) {
			uint64_t reason = 0u;

			if (ch_close_reason(&o, &reason)) {
				reasons[n < 8u ? n : 7u] = reason;
				*sevens += reason == KPNP_CLOSE_CANNOT_HOLD ? 1u : 0u;
				n++;
			}
		}
		ch_at(&g, 100000u);
	}
	return n;
}

/* ---- datagrams ---- */

/* 5.2 test 1: four bytes of all ones are protocol 32's, not the connection's. */
static void datagram_ff_not_mine(void)
{
	static const char p32[] = "\xff\xff\xff\xffprint\nhello\n";

	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_connected(&g) == KPNP_OK);
	TEST_CHECK(ch_dgram(&g, kpnp_span_of(p32, sizeof p32 - 1u)) == KPNP_NOT_MINE);
	TEST_CHECK(ch_dgram(&g, kpnp_span_of(p32, 3u)) == KPNP_DISCARDED); /* three bytes: no header */
	TEST_CHECK(ch_destroy(&g));
}

/* Before the accepting answer there is no connection for a datagram. */
static void datagram_before_answer_state(void)
{
	static const uint8_t one[] = {0x40u};

	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_CHECK(ch_dgram(&g, kpnp_span_of(one, 1u)) == KPNP_E_STATE);
	TEST_ASSERT(ch_word(&g, 100u) == KPNP_OK);
	TEST_CHECK(ch_dgram(&g, kpnp_span_of(one, 1u)) == KPNP_E_STATE);
	TEST_CHECK(ch_dgram(&g, kpnp_span_of("\xff\xff\xff\xff", 4u)) == KPNP_E_STATE);
	TEST_CHECK(ch_destroy(&g));
}

static uint8_t g_big[65536];

/* The server's next datagram of n bytes: its header, then one PAD message that fills the rest (a type of one byte
   and a length of three). */
static kpnp_span big_dg(size_t n)
{
	kpnp_dg d;
	kpnp_span h;
	size_t pad;

	kpnp_dg_start(&d, g.cid, g.seq++);
	h = kpnp_dg_span(&d);
	memset(g_big, 0, sizeof g_big);
	memcpy(g_big, h.p, h.n);
	pad = n - h.n - 4u;
	g_big[h.n] = (uint8_t)KPNP_MSG_PAD;
	g_big[h.n + 1u] = (uint8_t)(0x80u | (pad & 0x7Fu));
	g_big[h.n + 2u] = (uint8_t)(0x80u | ((pad >> 7) & 0x7Fu));
	g_big[h.n + 3u] = (uint8_t)(pad >> 14);
	return kpnp_span_of(g_big, n);
}

/* 5.1: 65535 bytes, the most UDP carries, are the connection's; one byte more cannot have arrived over UDP and is
   discarded. */
static void datagram_65535_vs_65536(void)
{
	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_connected(&g) == KPNP_OK);
	TEST_CHECK(ch_dgram(&g, big_dg(65536u)) == KPNP_DISCARDED);
	TEST_CHECK(ch_dgram(&g, big_dg(65535u)) == KPNP_OK);
	TEST_CHECK(ch_destroy(&g));
}

/* 5.1: a datagram with another identifier is discarded and is not the first datagram: the five seconds still
   run. */
static void datagram_wrong_cid_discarded(void)
{
	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_accept(&g) == KPNP_OK);
	g.cid = CH_CID + 1u;
	TEST_CHECK(ch_send_hello(&g) == KPNP_DISCARDED);
	TEST_CHECK(!g.c->got_dgram && ch_next(&g) == KPNP_EMPTY);
	g.cid = CH_CID;
	g.off = 0u;
	ch_at(&g, CH_S5);
	TEST_CHECK(ch_send_hello(&g) == KPNP_E_CLOSED);
	TEST_ASSERT(ch_next(&g) == KPNP_OK && g.ev.kind == KPNP_CEV_CLOSED);
	TEST_CHECK(g.ev.u.closed.cause == KPNP_CAUSE_TIMEOUT);
	TEST_CHECK(ch_destroy(&g));
}

/* REQ-TERM-001: a message the client cannot read closes with reason 1: the call returns KPNP_E_PROTOCOL, the
   CLOSE datagrams follow, then the CLOSED event with cause PROTOCOL. */
static void proto_error_returns_protocol(void)
{
	static const uint8_t bad[] = {0xFFu};
	uint64_t reasons[8] = {0u};
	size_t sevens = 0u;

	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_connected(&g) == KPNP_OK);
	TEST_CHECK(ch_send(&g, KPNP_MSG_PARAM, bad, sizeof bad) == KPNP_E_PROTOCOL);
	TEST_CHECK(ch_send(&g, KPNP_MSG_PARAM, bad, sizeof bad) == KPNP_DISCARDED); /* closing */
	TEST_CHECK(closes_over_a_second(reasons, &sevens) >= 1u && reasons[0] == KPNP_CLOSE_PROTOCOL);
	TEST_ASSERT(ch_next(&g) == KPNP_OK && g.ev.kind == KPNP_CEV_CLOSED);
	TEST_CHECK(g.ev.u.closed.cause == KPNP_CAUSE_PROTOCOL && g.ev.u.closed.reason.v == KPNP_CLOSE_PROTOCOL);
	TEST_CHECK(g.ev.u.closed.by_peer == 0u && g.ev.u.closed.text.n > 0u);
	TEST_CHECK(ch_destroy(&g));
}

/* ---- the peer's CLOSE ---- */

/* REQ-CLOSE-009: a reason the client does not know is read as 1. */
static void peer_reason_unknown_is_1(void)
{
	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_connected(&g) == KPNP_OK);
	TEST_CHECK(ch_send_close(&g, 40u, "why") == KPNP_OK);
	TEST_ASSERT(ch_next(&g) == KPNP_OK && g.ev.kind == KPNP_CEV_CLOSED);
	TEST_CHECK(g.ev.u.closed.cause == KPNP_CAUSE_PEER && g.ev.u.closed.by_peer == 1u);
	TEST_CHECK(g.ev.u.closed.reason.v == KPNP_CLOSE_PROTOCOL);
	TEST_CHECK(g.ev.u.closed.text.n == 3u && memcmp(g.ev.u.closed.text.p, "why", 3u) == 0);
	TEST_CHECK(ch_destroy(&g));
}

/* REQ-CLOSE-004, REQ-CLOSE-005: reason 6 is given as it is, for the engine to connect again; the library never
   does: nothing is sent after the CLOSE, and once the event is taken the attempt is over. */
static void peer_reason6_kept_attempt_over(void)
{
	sh_out o;

	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_connected(&g) == KPNP_OK);
	(void)ch_poll_all(&g);
	TEST_CHECK(ch_send_close(&g, KPNP_CLOSE_RESTART, "") == KPNP_OK);
	TEST_CHECK(ch_poll(&g, &o) == KPNP_EMPTY); /* ENDED: nothing more is sent */
	TEST_CHECK(kpnp_client_close(g.c, kpnp_close_reason_of(0u), "") == KPNP_E_CLOSED);
	TEST_ASSERT(ch_next(&g) == KPNP_OK && g.ev.kind == KPNP_CEV_CLOSED);
	TEST_CHECK(g.ev.u.closed.reason.v == KPNP_CLOSE_RESTART && g.ev.u.closed.cause == KPNP_CAUSE_PEER);
	ch_at(&g, 10u * CH_S5);
	TEST_CHECK(ch_poll(&g, &o) == KPNP_E_CLOSED && ch_word(&g, 100u) == KPNP_E_CLOSED);
	TEST_CHECK(ch_answer(&g, KPNP_AIN_CLIENT_CONNECT, "client_connect") == KPNP_E_CLOSED);
	TEST_CHECK(ch_send_hello(&g) == KPNP_E_CLOSED && ch_next(&g) == KPNP_E_CLOSED);
	TEST_CHECK(kpnp_time_eq(kpnp_client_wake(g.c), kpnp_time_of(KPNP_TIME_NEVER)));
	TEST_CHECK(ch_destroy(&g));
}

/* 4.7, 5.6: a reason of the block of an extension active on the connection is kept. */
static void peer_ext_reason_kept(void)
{
	connected_with_ext();
	TEST_CHECK(ch_send_close(&g, EXT_BASE + 3u, "") == KPNP_OK);
	TEST_ASSERT(ch_next(&g) == KPNP_OK && g.ev.kind == KPNP_CEV_CLOSED);
	TEST_CHECK(g.ev.u.closed.reason.v == EXT_BASE + 3u && g.ev.u.closed.cause == KPNP_CAUSE_PEER);
	TEST_CHECK(ch_destroy(&g));
}

/* ---- the client's close ---- */

/* REQ-CLOSE-006: three CLOSE datagrams, then the CLOSED event (cause CALLER), not before. */
static void close_three_then_event(void)
{
	uint64_t reasons[8] = {0u};
	size_t sevens = 0u;
	size_t n;

	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_connected(&g) == KPNP_OK);
	(void)ch_poll_all(&g);
	TEST_CHECK(kpnp_client_close(g.c, kpnp_close_reason_of(KPNP_CLOSE_FINISHED), "bye") == KPNP_OK);
	TEST_CHECK(kpnp_client_close(g.c, kpnp_close_reason_of(KPNP_CLOSE_FINISHED), "") == KPNP_E_CLOSED);
	TEST_CHECK(kpnp_client_console(g.c, "say hi") == KPNP_E_CLOSED);
	TEST_CHECK(ch_next(&g) == KPNP_EMPTY);
	n = closes_over_a_second(reasons, &sevens);
	TEST_CHECK(n == 3u && reasons[0] == KPNP_CLOSE_FINISHED && reasons[2] == KPNP_CLOSE_FINISHED);
	TEST_ASSERT(ch_next(&g) == KPNP_OK && g.ev.kind == KPNP_CEV_CLOSED);
	TEST_CHECK(g.ev.u.closed.cause == KPNP_CAUSE_CALLER && g.ev.u.closed.reason.v == KPNP_CLOSE_FINISHED);
	TEST_CHECK(g.ev.u.closed.text.n == 3u && g.ev.u.closed.by_peer == 0u);
	TEST_CHECK(ch_destroy(&g));
}

/* 5.6: a close whose datagrams are never polled ends five seconds after it, found by any call with now. */
static void close_event_after_5s_unpolled(void)
{
	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_connected(&g) == KPNP_OK);
	TEST_CHECK(kpnp_client_close(g.c, kpnp_close_reason_of(KPNP_CLOSE_FINISHED), "") == KPNP_OK);
	ch_at(&g, CH_S5 - 1u);
	TEST_CHECK(ch_answer(&g, KPNP_AIN_PRINT, "hello\n") == KPNP_OK);
	TEST_CHECK(ch_next(&g) == KPNP_EMPTY);
	ch_at(&g, 1u);
	TEST_CHECK(ch_answer(&g, KPNP_AIN_PRINT, "hello\n") == KPNP_E_CLOSED);
	TEST_ASSERT(ch_next(&g) == KPNP_OK && g.ev.kind == KPNP_CEV_CLOSED);
	TEST_CHECK(g.ev.u.closed.cause == KPNP_CAUSE_CALLER);
	TEST_CHECK(ch_destroy(&g));
}

/* 5.6, 4.7: a reason from 64 is one of an active extension's block or KPNP_E_INVALID; reason 7 is the caller's to
   give. */
static void close_ext_reason_inactive_invalid(void)
{
	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_connected(&g) == KPNP_OK);
	TEST_CHECK(kpnp_client_close(g.c, kpnp_close_reason_of(EXT_BASE + 1u), "") == KPNP_E_INVALID);
	TEST_CHECK(g.c->state == KPNP_CLI_KPNP && !kpnp_endpump_closing(&g.c->conn));
	TEST_CHECK(kpnp_client_close(g.c, kpnp_close_reason_of(KPNP_CLOSE_CANNOT_HOLD), "") == KPNP_OK);
	TEST_CHECK(ch_destroy(&g));
	connected_with_ext();
	TEST_CHECK(kpnp_client_close(g.c, kpnp_close_reason_of(EXT_BASE + 1u), "") == KPNP_OK);
	TEST_CHECK(ch_destroy(&g));
}

/* ---- CONNECTED and PARAM ---- */

/* 4.5, 4.7: CONNECTED gives what the server's HELLO stated: its rate, its software and its extensions. */
static void connected_values(void)
{
	const kpnp_ev_hello *h;

	connected_with_ext();
	h = &g.ev.u.connected;
	TEST_ASSERT(h->limits != NULL);
	TEST_CHECK(h->limits->size == sizeof(kpnp_limits) && h->limits->rate.v == 30000u);
	TEST_CHECK(h->software.n == 5u && memcmp(h->software.p, "srv 1", 5u) == 0);
	TEST_ASSERT(h->ext_count == 1u);
	TEST_CHECK(h->ext[0].base == EXT_BASE && h->ext[0].size == sizeof(kpnp_ext_info));
	TEST_CHECK(g.c->connected);
	TEST_CHECK(ch_destroy(&g));
}

/* 4.6: the server's PARAM is an event; the client's goes into stream 0. */
static void param_both_ways(void)
{
	kpnp_param_change p;
	uint8_t body[32];
	size_t room;

	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_connected(&g) == KPNP_OK);
	TEST_CHECK(ch_send(&g, KPNP_MSG_PARAM, body, param_body(40000u, body, sizeof body)) == KPNP_OK);
	TEST_ASSERT(ch_next(&g) == KPNP_OK && g.ev.kind == KPNP_CEV_PARAM);
	TEST_CHECK(g.ev.u.param.has_rate == 1u && g.ev.u.param.rate.v == 40000u && g.ev.u.param.has_snap_interval == 0u);
	memset(&p, 0, sizeof p);
	p.size = (uint32_t)sizeof p;
	p.has_rate = 1u;
	p.rate = kpnp_rate_of(50000u);
	room = kpnp_delivery_stream_room(g.c->conn.d, kpnp_stream_id_of(0u));
	TEST_CHECK(kpnp_client_param(g.c, &p) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_stream_room(g.c->conn.d, kpnp_stream_id_of(0u)) < room);
	TEST_CHECK(ch_destroy(&g));
}

/* ---- what the caller sends ---- */

/* 10: a console text is game text: each of the commands of protocol 32's sign-on and file transfer is sent like any
   other, and every call takes a framed COMMAND from the room of stream 0. */
static void console_any_words_sent(void)
{
	static const char *const texts[] = {"new", "configstrings", "baselines 1 0", "begin 1", "download x.bsp",
		"nextdl", "download5 x.bsp 0", "nextdl2", "New"};
	size_t room;
	size_t i;

	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_connected(&g) == KPNP_OK);
	for (i = 0u; i < sizeof texts / sizeof texts[0]; i++) {
		room = kpnp_delivery_stream_room(g.c->conn.d, kpnp_stream_id_of(0u));
		TEST_CHECK_(kpnp_client_console(g.c, texts[i]) == KPNP_OK, "%s", texts[i]);
		TEST_CHECK_(kpnp_delivery_stream_room(g.c->conn.d, kpnp_stream_id_of(0u)) < room, "%s", texts[i]);
	}
	TEST_CHECK(kpnp_client_console(g.c, "say hi") == KPNP_OK);
	TEST_CHECK(kpnp_client_userinfo(g.c, "\\name\\x") == KPNP_OK);
	TEST_CHECK(g.c->state == KPNP_CLI_KPNP && !kpnp_endpump_closing(&g.c->conn));
	TEST_CHECK(ch_destroy(&g));
}

/* Nothing is sent before KPNP_CEV_CONNECTED: before the answer, and after it before the server's HELLO. */
static void sends_before_connected_state(void)
{
	kpnp_param_change p;

	memset(&p, 0, sizeof p);
	p.size = (uint32_t)sizeof p;
	p.has_rate = 1u;
	p.rate = kpnp_rate_of(50000u);
	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_CHECK(kpnp_client_console(g.c, "say hi") == KPNP_E_STATE);
	TEST_ASSERT(ch_accept(&g) == KPNP_OK);
	TEST_CHECK(kpnp_client_console(g.c, "say hi") == KPNP_E_STATE);
	TEST_CHECK(kpnp_client_userinfo(g.c, "\\name\\x") == KPNP_E_STATE);
	TEST_CHECK(kpnp_client_param(g.c, &p) == KPNP_E_STATE);
	TEST_ASSERT(ch_send_hello(&g) == KPNP_OK);
	TEST_CHECK(kpnp_client_param(g.c, &p) == KPNP_OK); /* CONNECTED is queued, taken or not */
	TEST_CHECK(ch_destroy(&g));
}

/* KPNP_E_BUFFER when stream 0 has no room for the message: nothing is queued and the connection lives. */
static void sends_stream0_full_buffer(void)
{
	char text[KPNP_USERINFO_MAX + 1u];
	size_t fixed;
	size_t room;
	size_t k;
	kpnp_result r = KPNP_OK;

	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	fixed = g.c->conn_budget - g.c->s0_queue;
	TEST_CHECK(ch_destroy(&g));
	ch_config(&g);
	g.cfg.conn_arena_budget = fixed + 8192u;
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_connected(&g) == KPNP_OK);
	memset(text, 'u', sizeof text - 1u);
	text[sizeof text - 1u] = '\0';
	for (k = 0u; k < 64u && r == KPNP_OK; k++) {
		r = kpnp_client_userinfo(g.c, text);
	}
	TEST_CHECK(r == KPNP_E_BUFFER && k > 1u);
	room = kpnp_delivery_stream_room(g.c->conn.d, kpnp_stream_id_of(0u));
	TEST_CHECK(room < sizeof text + 8u);
	TEST_CHECK(kpnp_client_console(g.c, text) == KPNP_E_BUFFER);
	TEST_CHECK(kpnp_delivery_stream_room(g.c->conn.d, kpnp_stream_id_of(0u)) == room);
	TEST_CHECK(g.c->state == KPNP_CLI_KPNP && !kpnp_endpump_closing(&g.c->conn));
	TEST_CHECK(ch_destroy(&g));
}

/* 5.5: a buffer below what delivery needs is KPNP_E_BUFFER with the room needed; the datagram waits for the next
   poll. */
static void poll_short_buffer_need(void)
{
	uint8_t shortbuf[16];
	kpnp_outgoing o;
	sh_out full;

	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_accept(&g) == KPNP_OK);
	memset(&o, 0, sizeof o);
	o.size = (uint32_t)sizeof o;
	o.buf = kpnp_mspan_of(shortbuf, sizeof shortbuf);
	TEST_CHECK(kpnp_client_poll(g.c, g.now, &o) == KPNP_E_BUFFER && o.len > sizeof shortbuf);
	TEST_CHECK(o.len <= sizeof full.b);
	TEST_CHECK(ch_poll(&g, &full) == KPNP_OK && full.n > 0u);
	TEST_CHECK(ch_destroy(&g));
}

/* The event ring's back-pressure: messages wait in delivery while the ring has no room for a step; a datagram of
   stream messages alone then is carried beside them (6.4), one with a message for the session is discarded (5.1:
   no effect), and every message becomes an event as the caller takes them. */
static void event_backpressure_no_loss(void)
{
	kpnp_dg d;
	size_t params;

	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_connected(&g) == KPNP_OK);
	TEST_CHECK(ch_dgram(&g, params_dg(60u)) == KPNP_OK);
	TEST_CHECK(g.c->conn.backlog && g.c->ring.n <= g.c->ring.cap);
	TEST_CHECK(ch_dgram(&g, params_dg(1u)) == KPNP_OK);
	TEST_CHECK(g.c->conn.backlog);
	kpnp_dg_start(&d, g.cid, g.seq);
	kpnp_dg_msg(&d, KPNP_MSG_SNAP, "x", 1u);
	TEST_CHECK(ch_dgram(&g, kpnp_dg_span(&d)) == KPNP_DISCARDED);
	params = ch_drain(&g, KPNP_CEV_PARAM);
	TEST_CHECK(params == 61u && !g.c->conn.backlog);
	g.seq++;
	TEST_CHECK(ch_dgram(&g, params_dg(1u)) == KPNP_OK && ch_drain(&g, KPNP_CEV_PARAM) == 1u);
	TEST_CHECK(ch_destroy(&g));
}

/* The events the caller takes: how many PARAM, and how many of any other kind, diagnostics included. */
static void take_counted(size_t *params, size_t *others)
{
	*params = 0u;
	*others = 0u;
	g.diags = true;
	while (ch_next(&g) == KPNP_OK) {
		*params += g.ev.kind == KPNP_CEV_PARAM ? 1u : 0u;
		*others += g.ev.kind != KPNP_CEV_PARAM ? 1u : 0u;
	}
	g.diags = false;
}

/* A datagram of stream bytes alone (one PARAM, at the next offset) from conn with sequence seq, whose
   acknowledgement fields, read as messages from byte 7, frame a SNAP with a body of five bytes. */
static kpnp_span forged_dg(uint32_t conn, uint16_t seq)
{
	static kpnp_dg d;
	uint8_t framed[64];
	size_t n = params_framed(framed, 1u);

	kpnp_dg_start(&d, conn, seq);
	kpnp_dg_acking(&d, (uint16_t)(KPNP_MSG_SNAP | 5u << 8), 0u, 0u);
	kpnp_dg_stream(&d, 0u, g.off, framed, n);
	return kpnp_dg_span(&d);
}

/* 5.1, 5.3, REQ-HDR-010: while the messages of a datagram of two STREAM messages wait (the ring full inside the
   first), a stream-only datagram with another identifier, and one with a sequence received before, is discarded
   with no effect at all: it counts nothing and overwrites none of the waiting bytes, so the SNAP its header's bytes
   would frame at the waiting datagram's first message is never read. Every PARAM comes, nothing else. */
static void forged_datagram_during_backlog_no_effect(void)
{
	kpnp_conn_stats before;
	kpnp_conn_stats after;
	kpnp_dg d;
	size_t params;
	size_t others;
	uint16_t seq;

	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_connected(&g) == KPNP_OK);
	seq = g.seq;
	kpnp_dg_start(&d, g.cid, g.seq++);
	params_stream(&d, 60u);
	params_stream(&d, 1u);
	TEST_CHECK(ch_dgram(&g, kpnp_dg_span(&d)) == KPNP_OK);
	TEST_ASSERT(g.c->conn.backlog);
	memset(&before, 0, sizeof before);
	before.size = (uint32_t)sizeof before;
	after = before;
	TEST_ASSERT(kpnp_client_conn_stats(g.c, &before) == KPNP_OK);
	TEST_CHECK(ch_dgram(&g, forged_dg(g.cid ^ 1u, g.seq)) == KPNP_DISCARDED);
	TEST_CHECK(ch_dgram(&g, forged_dg(g.cid, seq)) == KPNP_DISCARDED);
	take_counted(&params, &others);
	TEST_CHECK_(params == 61u && others == 0u, "params %u others %u", (unsigned)params, (unsigned)others);
	TEST_CHECK(kpnp_client_conn_stats(g.c, &after) == KPNP_OK);
	TEST_CHECK(after.datagrams_discarded == before.datagrams_discarded && after.diagnostics == before.diagnostics);
	TEST_CHECK(after.datagrams_received == before.datagrams_received);
	TEST_CHECK(!g.c->conn.backlog && !kpnp_endpump_closing(&g.c->conn));
	TEST_CHECK(ch_destroy(&g));
}

/* The event store's back-pressure: while an event waits in the session for room in the store (its bytes point into
   the message delivery handed up), a datagram of stream messages alone is discarded, not carried, and taken once the
   caller has taken events. */
static void datagram_discarded_while_an_event_waits(void)
{
	static uint8_t unit[60000];
	kpnp_session_event v;
	size_t params;
	size_t others;
	uint64_t off;
	uint16_t seq;

	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_connected(&g) == KPNP_OK);
	memset(&v, 0, sizeof v);
	v.kind = KPNP_SESEV_GAME_BYTES;
	v.type = kpnp_msg_type_of(KPNP_MSG_LEGACY);
	v.record = kpnp_span_of(unit, sizeof unit);
	kpnp_cli_sink(g.c, &v);
	kpnp_cli_sink(g.c, &v); /* the store now has no room for an event of the largest size */
	TEST_CHECK(ch_dgram(&g, params_dg(1u)) == KPNP_OK);
	TEST_ASSERT(g.c->conn.backlog && g.c->conn.events_wait);
	seq = g.seq;
	off = g.off;
	TEST_CHECK(ch_dgram(&g, params_dg(1u)) == KPNP_DISCARDED);
	take_counted(&params, &others);
	TEST_CHECK(params == 1u && others == 2u && !g.c->conn.backlog);
	g.seq = seq; /* the discarded datagram again */
	g.off = off;
	TEST_CHECK(ch_dgram(&g, params_dg(1u)) == KPNP_OK && ch_drain(&g, KPNP_CEV_PARAM) == 1u);
	TEST_CHECK(ch_destroy(&g));
}

/* A now earlier than the client's is refused, and changes nothing. */
static void time_backwards_invalid(void)
{
	sh_out o;

	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_word(&g, 100u) == KPNP_OK);
	ch_at(&g, 1000u);
	TEST_ASSERT(ch_accept(&g) == KPNP_OK);
	g.now = kpnp_time_of(999u);
	TEST_CHECK(ch_poll(&g, &o) == KPNP_E_INVALID);
	TEST_CHECK(ch_send_hello(&g) == KPNP_E_INVALID && !g.c->got_dgram);
	TEST_CHECK(ch_answer(&g, KPNP_AIN_CLIENT_CONNECT, "client_connect") == KPNP_E_INVALID);
	TEST_CHECK(g.c->state == KPNP_CLI_KPNP && g.c->now.v == 1000u);
	TEST_CHECK(ch_destroy(&g));
}

/* REQ-CLOSE-011: where the library closes by itself (a protocol error, the first datagram's time-out), it sends
   reason 1 or nothing, never 7; reason 7 goes out only when the caller gives it. */
static void library_never_sends_reason7(void)
{
	static const uint8_t bad[] = {0xFFu};
	uint64_t reasons[8] = {0u};
	size_t sevens = 0u;

	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_connected(&g) == KPNP_OK);
	TEST_CHECK(ch_send(&g, KPNP_MSG_PARAM, bad, sizeof bad) == KPNP_E_PROTOCOL);
	TEST_CHECK(closes_over_a_second(reasons, &sevens) >= 1u && sevens == 0u);
	TEST_CHECK(ch_destroy(&g));
	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_accept(&g) == KPNP_OK);
	ch_at(&g, CH_S5);
	TEST_CHECK(closes_over_a_second(reasons, &sevens) == 0u && sevens == 0u);
	TEST_CHECK(ch_destroy(&g));
	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_connected(&g) == KPNP_OK);
	TEST_CHECK(kpnp_client_close(g.c, kpnp_close_reason_of(KPNP_CLOSE_CANNOT_HOLD), "") == KPNP_OK);
	TEST_CHECK(closes_over_a_second(reasons, &sevens) == 3u && sevens == 3u);
	TEST_CHECK(ch_destroy(&g));
}

/* ---- the failure sweeps ---- */

/* Create, bind, connect, sign on to a level, enter it, send, close and drain, on the swept ports. */
static kpnp_result scenario(void *ctx, const kpnp_allocator *a, const kpnp_random *r)
{
	static ch h;
	kpnp_result res;

	(void)ctx;
	ch_config(&h);
	h.cfg.alloc = a;
	h.cfg.random = r;
	res = ch_create(&h);
	if (res != KPNP_OK) {
		return res;
	}
	res = ch_bind_min(&h);
	if (res == KPNP_OK) {
		res = ch_connected(&h);
	}
	if (res == KPNP_OK) {
		res = ch_signon(&h, 1u); /* the classes take the level arena's memory */
	}
	if (res == KPNP_OK) {
		(void)ch_drain(&h, 0u);
		res = kpnp_client_enter(h.c, kpnp_level_serial_of(1u));
	}
	if (res == KPNP_OK) {
		res = kpnp_client_console(h.c, "say hi");
	}
	if (res == KPNP_OK) {
		res = kpnp_client_close(h.c, kpnp_close_reason_of(KPNP_CLOSE_FINISHED), "");
		(void)ch_poll_all(&h);
		ch_at(&h, CH_S5);
		(void)ch_poll_all(&h);
		(void)ch_drain(&h, 0u);
	}
	kpnp_client_destroy(h.c);
	return res;
}

static bool expect_nomem(void *ctx, size_t failed_call, kpnp_result result)
{
	(void)ctx;
	return failed_call == 0u ? result == KPNP_OK : result == KPNP_E_NOMEM;
}

static bool expect_ok(void *ctx, size_t failed_call, kpnp_result result)
{
	(void)ctx;
	return failed_call == 0u && result == KPNP_OK;
}

static kpnp_test_alloc g_sweep;

/* TB7: the client allocates at create, at bind and for the level's classes; each failure is KPNP_E_NOMEM with
   nothing left held. A failure in the level closes the connection, and the datagram that found it says so. */
static void sweep_alloc_create_bind_connect_signon_close(void)
{
	kpnp_test_sweep_case k;
	kpnp_test_sweep_result res;

	memset(&k, 0, sizeof k);
	k.run = scenario;
	k.expect = expect_nomem;
	k.seed = 3u;
	k.limit = 40u;
	kpnp_test_sweep_alloc(&g_sweep, &k, &res);
	/* the struct's block, the connection's block, the bindings' block and at least one chunk of the level arena */
	TEST_CHECK(res.check.failed == 0u && res.injected == res.calls_to_finish && res.calls_to_finish >= 4u);
	TEST_MSG("%s (runs %u)", res.check.first, (unsigned)res.runs);
}

/* K3: a client of this library draws nothing, so the random port is never called. */
static void sweep_random_zero_draws(void)
{
	kpnp_test_sweep_case k;
	kpnp_test_sweep_result res;

	memset(&k, 0, sizeof k);
	k.run = scenario;
	k.expect = expect_ok;
	k.seed = 3u;
	k.limit = 4u;
	kpnp_test_sweep_random(&g_sweep, &k, &res);
	TEST_CHECK(res.check.failed == 0u && res.injected == 0u && res.calls_to_finish == 0u && res.runs == 1u);
	TEST_MSG("%s (runs %u)", res.check.first, (unsigned)res.runs);
}

TEST_LIST = {
	{"datagram_ff_not_mine", datagram_ff_not_mine},
	{"datagram_before_answer_state", datagram_before_answer_state},
	{"datagram_wrong_cid_discarded", datagram_wrong_cid_discarded},
	{"datagram_65535_vs_65536", datagram_65535_vs_65536},
	{"proto_error_returns_protocol", proto_error_returns_protocol},
	{"peer_reason_unknown_is_1", peer_reason_unknown_is_1},
	{"peer_reason6_kept_attempt_over", peer_reason6_kept_attempt_over},
	{"peer_ext_reason_kept", peer_ext_reason_kept},
	{"close_three_then_event", close_three_then_event},
	{"close_event_after_5s_unpolled", close_event_after_5s_unpolled},
	{"close_ext_reason_inactive_invalid", close_ext_reason_inactive_invalid},
	{"connected_values", connected_values},
	{"param_both_ways", param_both_ways},
	{"console_any_words_sent", console_any_words_sent},
	{"sends_before_connected_state", sends_before_connected_state},
	{"sends_stream0_full_buffer", sends_stream0_full_buffer},
	{"poll_short_buffer_need", poll_short_buffer_need},
	{"event_backpressure_no_loss", event_backpressure_no_loss},
	{"forged_datagram_during_backlog_no_effect", forged_datagram_during_backlog_no_effect},
	{"datagram_discarded_while_an_event_waits", datagram_discarded_while_an_event_waits},
	{"time_backwards_invalid", time_backwards_invalid},
	{"library_never_sends_reason7", library_never_sends_reason7},
	{"sweep_alloc_create_bind_connect_signon_close", sweep_alloc_create_bind_connect_signon_close},
	{"sweep_random_zero_draws", sweep_random_zero_draws},
	{NULL, NULL}
};
