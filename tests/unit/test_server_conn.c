/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.server_conn: the server's connections (4.5, 4.6, 5.1, 5.2, 5.5, 5.6): the tests of 5.2 in their order, the
   first datagram of a pending connection, the drive between delivery and the session, the events and their
   back-pressure, poll, close and param, and the failure sweeps of the allocator and the random port. */

#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "endpoint/kpnp_server_impl.h"
#include "kpnp/codec/control.h"
#include "kpnp_test_dgram.h"
#include "kpnp_test_sweep.h"
#include "server_harness.h"

static sh g;

#define S5 UINT64_C(5000000)

static kpnp_span body_of(const char *s)
{
	return kpnp_span_of(s, strlen(s));
}

/* A PARAM body of the client's with rate r: one event each, at once. */
static size_t param_body(uint64_t r, uint8_t *out, size_t cap)
{
	kpnp_param m;
	size_t len = 0u;

	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	m.present = UINT64_C(1) << 3;
	m.rate = kpnp_rate_of(r);
	(void)kpnp_param_write(&m, KPNP_FROM_CLIENT, kpnp_mspan_of(out, cap), &len);
	return len;
}

/* n PARAM messages of c on stream 0 at its next offset, in a STREAM message of d. */
static void params_stream(kpnp_dg *d, sh_client *c, size_t n)
{
	uint8_t framed[1200];
	uint8_t body[32];
	size_t at = 0u;
	size_t i;

	for (i = 0u; i < n; i++) {
		size_t len = param_body(30000u + i, body, sizeof body);

		at += kpnp_dg_frame(framed + at, KPNP_MSG_PARAM, body, len);
	}
	kpnp_dg_stream(d, 0u, c->off, framed, at);
	c->off += at;
}

/* c's next datagram: n PARAM messages on stream 0, then a CLOSE when with_close. */
static kpnp_span params_dg(sh_client *c, size_t n, bool with_close)
{
	static kpnp_dg d;

	kpnp_dg_start(&d, c->cid.v, c->seq++);
	params_stream(&d, c, n);
	if (with_close) {
		kpnp_dg_close(&d, 0u, "bye", 3u);
	}
	return kpnp_dg_span(&d);
}

/* Whether a connection of the server has messages waiting for room in the event ring, whichever its slot. */
static bool any_backlog(void)
{
	size_t i;

	for (i = 0u; i < g.s->n_slots; i++) {
		if (g.s->slot[i].conn.backlog) {
			return true;
		}
	}
	return false;
}

/* ---- 5.2 ---- */

/* Test 1, REQ-DEMUX-001, REQ-COMPAT-003: four bytes of all ones are protocol 32's, from any address. */
static void demux_ff_not_mine(void)
{
	sh_client c;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_connected(&g, &c, 1u, 1000u) == KPNP_OK);
	TEST_CHECK(sh_dgram(&g, &c.addr, body_of("\xff\xff\xff\xffgetstatus\n")) == KPNP_NOT_MINE);
	TEST_CHECK(sh_dgram(&g, &c.addr, body_of("\xff\xff\xff")) == KPNP_DISCARDED); /* test 2 claims it */
	TEST_CHECK(sh_destroy(&g));
}

/* Test 2, REQ-DEMUX-002: the address and port of a pending connection; the first datagram received promotes it. */
static void demux_test2_promotes(void)
{
	sh_client c;
	size_t live;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_accept(&g, &c, 1u, 1000u) == KPNP_OK);
	live = sh_alloc()->live_blocks;
	TEST_CHECK(sh_send_hello(&g, &c) == KPNP_OK);
	TEST_CHECK(sh_alloc()->live_blocks > live);
	TEST_CHECK(g.s->n_pending == 0u && g.s->n_active == 1u);
	TEST_CHECK(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_CONNECTED);
	TEST_CHECK(sh_poll_all(&g, c.cid) >= 1u);
	TEST_CHECK(sh_destroy(&g));
}

/* Test 2 with 5.1: a datagram the connection discards leaves it pending, with nothing taken. */
static void demux_test2_discard_keeps_pending(void)
{
	kpnp_dg d;
	sh_client c;
	size_t live;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_accept(&g, &c, 1u, 1000u) == KPNP_OK);
	live = sh_alloc()->live_blocks;
	kpnp_dg_start(&d, c.cid.v, 0u);
	kpnp_dg_flags(&d, 0x80u); /* bit 7 */
	TEST_CHECK(sh_dgram(&g, &c.addr, kpnp_dg_span(&d)) == KPNP_DISCARDED);
	kpnp_dg_start(&d, c.cid.v, 0u);
	kpnp_dg_raw(&d, "\x01\x7f", 2u); /* a STREAM message longer than the datagram: framing */
	TEST_CHECK(sh_dgram(&g, &c.addr, kpnp_dg_span(&d)) == KPNP_DISCARDED);
	TEST_CHECK(sh_alloc()->live_blocks == live && g.s->n_pending == 1u && g.s->n_mem == 0u);
	TEST_CHECK(sh_send_hello(&g, &c) == KPNP_OK && g.s->n_active == 1u);
	TEST_CHECK(sh_destroy(&g));
}

/* Test 3, REQ-DEMUX-003: a newer datagram with the identifier from another port moves the connection there. */
static void demux_test3_port_move_newer(void)
{
	kpnp_addr moved;
	sh_out o;
	sh_client c;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_connected(&g, &c, 1u, 1000u) == KPNP_OK);
	moved = sh_addr(1u, 2000u);
	TEST_CHECK(sh_dgram(&g, &moved, sh_stream_dg(&c, KPNP_MSG_USERINFO, "\\a\\b", 4u)) == KPNP_OK);
	TEST_CHECK(sh_poll(&g, c.cid, &o) == KPNP_OK && o.to.port == 2000u);
	TEST_CHECK(sh_destroy(&g));
}

/* Test 3: an older or repeated datagram from another port belongs to the connection but does not move it. */
static void demux_test3_no_move_older_dup(void)
{
	kpnp_addr other = sh_addr(1u, 2000u);
	kpnp_span d;
	sh_out o;
	sh_client c;
	sh_client late;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_connected(&g, &c, 1u, 1000u) == KPNP_OK);
	late = c;
	c.seq = 5u;
	TEST_CHECK(sh_send(&g, &c, KPNP_MSG_USERINFO, "\\a\\b", 4u) == KPNP_OK);
	late.seq = 3u; /* older than 5, never received */
	d = sh_stream_dg(&late, KPNP_MSG_PAD, NULL, 0u);
	TEST_CHECK(sh_dgram(&g, &other, d) == KPNP_OK);
	TEST_CHECK(sh_dgram(&g, &other, d) == KPNP_DISCARDED); /* a duplicate */
	TEST_CHECK(sh_poll(&g, c.cid, &o) == KPNP_OK && o.to.port == 1000u);
	TEST_CHECK(sh_destroy(&g));
}

/* Test 3 on a pending connection: its first datagram from another port promotes it there. */
static void demux_test3_pending(void)
{
	kpnp_addr other = sh_addr(1u, 2000u);
	sh_out o;
	sh_client c;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_accept(&g, &c, 1u, 1000u) == KPNP_OK);
	TEST_CHECK(sh_send_hello_from(&g, &c, &other) == KPNP_OK);
	TEST_CHECK(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_CONNECTED);
	TEST_CHECK(sh_poll(&g, c.cid, &o) == KPNP_OK && o.to.port == 2000u);
	TEST_CHECK(sh_destroy(&g));
}

/* REQ-SEC-001: the identifier from another network address is not the connection's. */
static void demux_spoofed_ip_not_mine(void)
{
	kpnp_addr spoof = sh_addr(9u, 1000u);
	sh_client c;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_connected(&g, &c, 1u, 1000u) == KPNP_OK);
	TEST_CHECK(sh_dgram(&g, &spoof, sh_stream_dg(&c, KPNP_MSG_USERINFO, "\\a\\b", 4u)) == KPNP_NOT_MINE);
	TEST_CHECK(sh_drain(&g, 0u) == 0u);
	TEST_CHECK(sh_destroy(&g));
}

/* REQ-COMPAT-003, REQ-DEMUX-005: a protocol 32 client on the same network address, another port: its sequenced
   packets are protocol 32's, whatever their bytes, unless they carry a live identifier. */
static void demux_p32_same_ip_other_port_not_mine(void)
{
	static const uint8_t p32[] = {0x01u, 0x00u, 0x00u, 0x80u, 0x22u, 0x11u, 0x05u, 0x00u};
	kpnp_addr other = sh_addr(1u, 27901u);
	sh_client c;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_connected(&g, &c, 1u, 1000u) == KPNP_OK);
	TEST_CHECK(sh_dgram(&g, &other, kpnp_span_of(p32, sizeof p32)) == KPNP_NOT_MINE);
	TEST_CHECK(sh_destroy(&g));
}

/* REQ-ANSWER-006: the port value of the request plays no part; the datagram's own port does. */
static void demux_request_port_ignored(void)
{
	kpnp_connect_ans ans;
	sh_client c;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	memset(&c, 0, sizeof c);
	c.addr = sh_addr(1u, 5000u);
	TEST_CHECK(sh_connect_line(&g, &c.addr, "connect 32 5001 1 \"\\name\\x\" kpnp=1\n", NULL, &ans) == KPNP_OK);
	c.cid = ans.conn;
	TEST_CHECK(sh_send_hello(&g, &c) == KPNP_OK && g.s->n_active == 1u);
	TEST_CHECK(sh_destroy(&g));
}

/* Test 4, REQ-DEMUX-004, REQ-CLOSE-008: five seconds after the peer's CLOSE, its address and port, and its
   identifier from its network address, are discarded; at five seconds they are protocol 32's again. */
static void quarantine_addr_port_4_999999_vs_5(void)
{
	static const uint8_t p32[] = {0x01u, 0x00u, 0x00u, 0x80u};
	kpnp_addr other = sh_addr(1u, 2000u);
	kpnp_span d;
	sh_client c;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_connected(&g, &c, 1u, 1000u) == KPNP_OK);
	sh_at(&g, 10u);
	TEST_CHECK(sh_send_close(&g, &c, 0u) == KPNP_OK);
	TEST_CHECK(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_CLOSED && g.ev.u.closed.cause == KPNP_CAUSE_PEER);
	TEST_CHECK(g.ev.u.closed.by_peer == 1u && g.ev.u.closed.text.n == 3u);
	sh_at(&g, S5 - 1u);
	TEST_CHECK(sh_dgram(&g, &c.addr, kpnp_span_of(p32, sizeof p32)) == KPNP_DISCARDED);
	d = sh_stream_dg(&c, KPNP_MSG_PAD, NULL, 0u);
	TEST_CHECK(sh_dgram(&g, &other, d) == KPNP_DISCARDED);
	sh_at(&g, 1u);
	TEST_CHECK(sh_dgram(&g, &c.addr, kpnp_span_of(p32, sizeof p32)) == KPNP_NOT_MINE);
	TEST_CHECK(sh_dgram(&g, &other, d) == KPNP_NOT_MINE);
	TEST_CHECK(sh_destroy(&g));
}

/* 4.4, 5.2: an active connection replaced by a protocol 32 request: only its identifier is quarantined, so the
   protocol 32 client at that address and port is not discarded. */
static void active_replaced_by_p32_quarantine_cid_only(void)
{
	static const uint8_t p32[] = {0x01u, 0x00u, 0x00u, 0x80u};
	kpnp_connect_ans ans;
	kpnp_addr other = sh_addr(1u, 2000u);
	sh_client c;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_connected(&g, &c, 1u, 1000u) == KPNP_OK);
	TEST_CHECK(sh_connect_line(&g, &c.addr, SH_LINE_P32, NULL, &ans) == KPNP_OK && ans.kind == KPNP_ANS_P32);
	TEST_CHECK(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_REPLACED && !kpnp_conn_id_valid(g.ev.conn));
	TEST_CHECK(kpnp_conn_id_eq(g.ev.u.replaced.old_conn, c.cid));
	TEST_CHECK(sh_dgram(&g, &c.addr, kpnp_span_of(p32, sizeof p32)) == KPNP_NOT_MINE);
	TEST_CHECK(sh_dgram(&g, &other, sh_stream_dg(&c, KPNP_MSG_PAD, NULL, 0u)) == KPNP_DISCARDED);
	TEST_CHECK(sh_poll_all(&g, c.cid) == 0u);
	TEST_CHECK(sh_destroy(&g));
}

/* 4.4: an active connection replaced by an accepted request: the new id in the event, no CLOSE sent. */
static void active_replaced_by_accept(void)
{
	kpnp_connect_ans ans;
	sh_out o;
	sh_client c;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_connected(&g, &c, 1u, 1000u) == KPNP_OK);
	(void)sh_poll_all(&g, c.cid);
	TEST_CHECK(sh_connect_line(&g, &c.addr, SH_LINE_WORD, NULL, &ans) == KPNP_OK && ans.kind == KPNP_ANS_ACCEPT);
	TEST_CHECK(!kpnp_conn_id_eq(ans.conn, c.cid));
	TEST_CHECK(sh_poll(&g, c.cid, &o) == KPNP_EMPTY); /* ended: nothing more, and no CLOSE */
	TEST_CHECK(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_REPLACED && kpnp_conn_id_eq(g.ev.conn, ans.conn));
	TEST_CHECK(sh_poll(&g, c.cid, &o) == KPNP_E_CLOSED);
	c.cid = ans.conn;
	c.seq = 0u;
	c.off = 0u;
	TEST_CHECK(sh_send_hello(&g, &c) == KPNP_OK); /* the replaced one's memory is back: room for the new one */
	TEST_CHECK(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_CONNECTED);
	TEST_CHECK(sh_destroy(&g));
}

/* 4.3, 4.4: a refusal never ends an active connection. */
static void refusal_keeps_active(void)
{
	kpnp_connect_ans ans;
	sh_out o;
	sh_client c;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, 0u) == KPNP_OK);
	TEST_ASSERT(sh_connected(&g, &c, 1u, 1000u) == KPNP_OK);
	TEST_CHECK(sh_connect_line(&g, &c.addr, SH_LINE_P32, NULL, &ans) == KPNP_OK && ans.kind == KPNP_ANS_REFUSE);
	TEST_CHECK(sh_drain(&g, 0u) == 0u);
	TEST_CHECK(sh_poll(&g, c.cid, &o) == KPNP_OK);
	TEST_CHECK(sh_destroy(&g));
}

/* ---- the drive ---- */

/* 4.5, 4.7: CONNECTED gives the client's HELLO: its limits as read (the defaults of 4.5 here), its software, its
   extensions. */
static void connected_event_hello_values(void)
{
	sh_client c;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_connected(&g, &c, 1u, 1000u) == KPNP_OK);
	TEST_ASSERT(g.ev.u.connected.limits != NULL);
	TEST_CHECK(g.ev.u.connected.limits->size == sizeof(kpnp_limits));
	TEST_CHECK(g.ev.u.connected.limits->mtu == 1200u && g.ev.u.connected.limits->rate.v == 25000u);
	TEST_MSG("mtu %u", (unsigned)g.ev.u.connected.limits->mtu);
	TEST_CHECK(g.ev.u.connected.software.n == 0u && g.ev.u.connected.ext_count == 0u);
	TEST_CHECK(sh_destroy(&g));
}

/* REQ-TERM-001: a protocol error closes that connection only, and the call returns KPNP_OK. */
static void proto_error_closes_one_returns_ok(void)
{
	sh_out o;
	sh_client a;
	sh_client b;
	size_t closes = 0u;
	size_t i;

	sh_config(&g, 2u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_connected(&g, &a, 1u, 1000u) == KPNP_OK);
	TEST_ASSERT(sh_connected(&g, &b, 2u, 1000u) == KPNP_OK);
	TEST_CHECK(sh_send(&g, &a, KPNP_MSG_HELLO, "\x01\x01\x01", 3u) == KPNP_OK); /* a second HELLO */
	TEST_CHECK(sh_drain(&g, 0u) == 0u);
	for (i = 0u; i < 3u; i++) {
		TEST_CHECK(sh_poll(&g, a.cid, &o) == KPNP_OK);
		closes += sh_count(&o, a.cid, KPNP_MSG_CLOSE);
		sh_at(&g, 1000000u);
	}
	TEST_CHECK(closes == 3u);
	TEST_CHECK(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_CLOSED && g.ev.u.closed.cause == KPNP_CAUSE_PROTOCOL);
	TEST_CHECK(g.ev.u.closed.reason.v == KPNP_CLOSE_PROTOCOL);
	TEST_CHECK(sh_send(&g, &b, KPNP_MSG_USERINFO, "\\a\\b", 4u) == KPNP_OK);
	TEST_CHECK(sh_poll(&g, b.cid, &o) == KPNP_OK && sh_count(&o, b.cid, KPNP_MSG_CLOSE) == 0u);
	TEST_CHECK(sh_destroy(&g));
}

/* 4.6: a client's PARAM is an event; the server's rate change is sent; an interval waits for the level. */
static void param_in_out_rate(void)
{
	kpnp_param_change p;
	kpnp_param m;
	uint8_t body[32];
	size_t len = 0u;
	sh_client c;
	sh_client pend;

	sh_config(&g, 2u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_connected(&g, &c, 1u, 1000u) == KPNP_OK);
	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	m.present = UINT64_C(1) << 3;
	m.rate = kpnp_rate_of(50000u);
	TEST_ASSERT(kpnp_param_write(&m, KPNP_FROM_CLIENT, kpnp_mspan_of(body, sizeof body), &len) == KPNP_OK);
	TEST_CHECK(sh_send(&g, &c, KPNP_MSG_PARAM, body, len) == KPNP_OK);
	TEST_CHECK(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_PARAM);
	TEST_CHECK(g.ev.u.param.has_rate == 1u && g.ev.u.param.rate.v == 50000u && g.ev.u.param.has_snap_interval == 0u);
	memset(&p, 0, sizeof p);
	p.size = (uint32_t)sizeof p;
	p.has_rate = 1u;
	p.rate = kpnp_rate_of(30000u);
	TEST_CHECK(kpnp_server_param(g.s, c.cid, &p) == KPNP_OK);
	p.has_snap_interval = 1u;
	p.snap_interval = kpnp_dur_of(100000u);
	TEST_CHECK(kpnp_server_param(g.s, c.cid, &p) == KPNP_E_STATE);
	p.has_snap_interval = 0u;
	TEST_ASSERT(sh_accept(&g, &pend, 2u, 1000u) == KPNP_OK);
	TEST_CHECK(kpnp_server_param(g.s, pend.cid, &p) == KPNP_E_STATE);
	TEST_CHECK(sh_destroy(&g));
}

/* 10: a COMMAND and a USERINFO reach the caller with their text. */
static void command_userinfo_events(void)
{
	kpnp_command m;
	uint8_t body[64];
	size_t len = 0u;
	sh_client c;
	size_t seen = 0u;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_connected(&g, &c, 1u, 1000u) == KPNP_OK);
	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	m.text = body_of("say hi");
	TEST_ASSERT(kpnp_command_write(&m, kpnp_mspan_of(body, sizeof body), &len) == KPNP_OK);
	TEST_CHECK(sh_send(&g, &c, KPNP_MSG_COMMAND, body, len) == KPNP_OK);
	TEST_ASSERT(kpnp_userinfo_write(body_of("\\name\\y"), kpnp_mspan_of(body, sizeof body), &len) == KPNP_OK);
	TEST_CHECK(sh_send(&g, &c, KPNP_MSG_USERINFO, body, len) == KPNP_OK);
	sh_at(&g, 1000000u); /* 10: held messages wait at most a second */
	(void)sh_poll_all(&g, c.cid);
	while (sh_next(&g) == KPNP_OK) {
		if (g.ev.kind == KPNP_SEV_COMMAND) {
			TEST_CHECK(g.ev.u.command.text.n == 6u && memcmp(g.ev.u.command.text.p, "say hi", 6u) == 0);
			seen |= 1u;
		} else if (g.ev.kind == KPNP_SEV_USERINFO) {
			TEST_CHECK(g.ev.u.userinfo.text.n == 7u && memcmp(g.ev.u.userinfo.text.p, "\\name\\y", 7u) == 0);
			seen |= 2u;
		}
	}
	TEST_CHECK(seen == 3u);
	TEST_CHECK(sh_destroy(&g));
}

/* c's next datagram: n USERINFO messages on stream 0 (n at most 100), the i-th a five-byte text ending in i in
   two digits. */
static kpnp_span userinfo_dg(sh_client *c, size_t n)
{
	static kpnp_dg d;
	uint8_t framed[1100];
	uint8_t body[16];
	size_t at = 0u;
	size_t i;

	for (i = 0u; i < n && i < 100u; i++) {
		char text[8];
		size_t len = 0u;

		text[0] = '\\';
		text[1] = 'n';
		text[2] = '\\';
		text[3] = (char)('0' + (char)(i / 10u));
		text[4] = (char)('0' + (char)(i % 10u));
		(void)kpnp_userinfo_write(kpnp_span_of(text, 5u), kpnp_mspan_of(body, sizeof body), &len);
		at += kpnp_dg_frame(framed + at, KPNP_MSG_USERINFO, body, len);
	}
	kpnp_dg_start(&d, c->cid.v, c->seq++);
	kpnp_dg_stream(&d, 0u, c->off, framed, at);
	c->off += at;
	return kpnp_dg_span(&d);
}

/* Takes events until KPNP_EMPTY, polling c's connection before each take when poll; true when the USERINFO events
   number n and come in order. */
static bool userinfo_in_order(const sh_client *c, size_t n, bool poll)
{
	size_t got = 0u;
	bool ordered = true;

	for (;;) {
		if (poll) {
			(void)sh_poll_all(&g, c->cid);
		}
		if (sh_next(&g) != KPNP_OK) {
			break;
		}
		if (g.ev.kind == KPNP_SEV_USERINFO) {
			ordered = ordered && g.ev.u.userinfo.text.n == 5u &&
			          (size_t)(g.ev.u.userinfo.text.p[3] - '0') == got / 10u &&
			          (size_t)(g.ev.u.userinfo.text.p[4] - '0') == got % 10u;
			got++;
		}
	}
	TEST_MSG("userinfo events: %u", (unsigned)got);
	return ordered && got == n;
}

/* Back-pressure: more message events than the ring holds wait in the connection, and all of them come, in order.
   White-box: next_event looks for waiting work while a connection is left with some, and stops once none is. */
static void event_backpressure_no_loss(void)
{
	sh_client c;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_connected(&g, &c, 1u, 1000u) == KPNP_OK);
	TEST_CHECK(sh_dgram(&g, &c.addr, userinfo_dg(&c, 100u)) == KPNP_OK);
	TEST_CHECK(any_backlog() && g.s->catch_up_due);
	sh_at(&g, 1000000u);
	TEST_CHECK(userinfo_in_order(&c, 100u, true));
	TEST_CHECK(!any_backlog() && !g.s->catch_up_due);
	TEST_CHECK(sh_destroy(&g));
}

/* The same with next_event alone: no poll and no datagram between the takes, so each step of the backlog is
   handed up by next_event, which keeps looking while the connection is left with messages waiting. */
static void event_backpressure_next_event_only(void)
{
	sh_client c;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_connected(&g, &c, 1u, 1000u) == KPNP_OK);
	TEST_CHECK(sh_dgram(&g, &c.addr, userinfo_dg(&c, 100u)) == KPNP_OK);
	TEST_CHECK(any_backlog() && g.s->catch_up_due);
	TEST_CHECK(userinfo_in_order(&c, 100u, false));
	TEST_CHECK(!any_backlog() && !g.s->catch_up_due);
	TEST_CHECK(sh_destroy(&g));
}

/* c's next datagram with nothing in it: received without a message for the session. */
static kpnp_span bare_dg(sh_client *c)
{
	static kpnp_dg d;

	kpnp_dg_start(&d, c->cid.v, c->seq++);
	return kpnp_dg_span(&d);
}

/* kpnp/diag.h: a diagnostic that finds the ring full waits in delivery, with no message waiting anywhere, and
   next_event alone hands it up once the caller has taken events: no poll and no datagram between the takes.
   The ring is filled with USERINFO events and then with the PORT_MOVED events of empty datagrams a second apart
   (one a second is the rate of a code; an empty datagram gives the session no message, which would wait). White-box: the ring's room is read to fill it. */
static void diag_waits_for_room_next_event_only(void)
{
	const kpnp_addr ports[2] = {sh_addr(1u, 2000u), sh_addr(1u, 1000u)};
	const kpnp_srv_slot *x;
	size_t room;
	size_t moves = 0u;
	size_t moved = 0u;
	sh_client c;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_connected(&g, &c, 1u, 1000u) == KPNP_OK);
	room = kpnp_endring_room(&g.s->ring);
	TEST_ASSERT(room >= KPNP_ENDPUMP_STEP && room - (KPNP_ENDPUMP_STEP - 1u) <= 100u);
	TEST_CHECK(sh_dgram(&g, &c.addr, userinfo_dg(&c, room - (KPNP_ENDPUMP_STEP - 1u))) == KPNP_OK);
	TEST_ASSERT(!any_backlog() && kpnp_endring_room(&g.s->ring) == KPNP_ENDPUMP_STEP - 1u);
	while (kpnp_endring_room(&g.s->ring) != 0u && moves <= KPNP_ENDPUMP_STEP) {
		sh_at(&g, 1000000u);
		TEST_CHECK(sh_dgram(&g, &ports[moves % 2u], bare_dg(&c)) == KPNP_OK);
		moves++;
	}
	TEST_ASSERT(kpnp_endring_room(&g.s->ring) == 0u);
	sh_at(&g, 1000000u);
	TEST_CHECK(sh_dgram(&g, &ports[moves % 2u], bare_dg(&c)) == KPNP_OK);
	moves++; /* its diagnostic finds no room */
	x = kpnp_srv_find(g.s, c.cid);
	TEST_ASSERT(x != NULL);
	if (x == NULL) {
		return;
	}
	TEST_CHECK(!any_backlog() && x->conn.diag_wait && g.s->catch_up_due);
	g.diags = true;
	while (sh_next(&g) == KPNP_OK) {
		moved += g.ev.kind == KPNP_SEV_DIAGNOSTIC && g.ev.u.diagnostic.diag == KPNP_DIAG_PORT_MOVED ? 1u : 0u;
	}
	TEST_CHECK(moved == moves);
	TEST_MSG("port moves %u, their events %u", (unsigned)moves, (unsigned)moved);
	TEST_CHECK(!x->conn.diag_wait && !g.s->catch_up_due);
	TEST_CHECK(sh_destroy(&g));
}

/* The span of an ending event stays valid until the next non-const call, which then gives the slot's memory back. */
static void event_span_lifetime_release(void)
{
	sh_out o;
	sh_client c;
	size_t live;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_connected(&g, &c, 1u, 1000u) == KPNP_OK);
	TEST_CHECK(sh_send_close(&g, &c, 4u) == KPNP_OK);
	live = sh_alloc()->live_blocks;
	TEST_CHECK(kpnp_server_wake(g.s).v == KPNP_TIME_NEVER);
	TEST_CHECK(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_CLOSED && g.ev.u.closed.reason.v == 4u);
	TEST_CHECK(g.ev.u.closed.text.n == 3u && memcmp(g.ev.u.closed.text.p, "bye", 3u) == 0);
	TEST_CHECK(sh_alloc()->live_blocks == live);
	TEST_CHECK(sh_poll(&g, c.cid, &o) == KPNP_E_CLOSED);
	TEST_CHECK(sh_alloc()->live_blocks < live && g.s->n_mem == 0u);
	TEST_CHECK(sh_destroy(&g));
}

/* 5.5: a buffer smaller than the datagram: KPNP_E_BUFFER with the room needed, the datagram kept. */
static void poll_short_buffer_need(void)
{
	uint8_t short_buf[100];
	kpnp_outgoing out;
	kpnp_addr to;
	sh_out o;
	sh_client c;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_connected(&g, &c, 1u, 1000u) == KPNP_OK);
	memset(&out, 0, sizeof out);
	out.size = (uint32_t)sizeof out;
	out.buf = kpnp_mspan_of(short_buf, sizeof short_buf);
	memset(&to, 0, sizeof to);
	to.size = (uint32_t)sizeof to;
	TEST_CHECK(kpnp_server_poll(g.s, c.cid, g.now, &out, &to) == KPNP_E_BUFFER);
	TEST_CHECK(out.len == 1200u); /* the client's mtu: the default of 4.5 */
	TEST_MSG("need %u", (unsigned)out.len);
	TEST_CHECK(sh_poll(&g, c.cid, &o) == KPNP_OK && sh_count(&o, c.cid, KPNP_MSG_STREAM) >= 1u);
	TEST_CHECK(sh_destroy(&g));
}

/* ---- close ---- */

/* REQ-ANSWER-005: closing a pending connection sends nothing; CLOSED with cause CALLER at once. */
static void close_pending_zero_datagrams(void)
{
	sh_out o;
	sh_client c;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_accept(&g, &c, 1u, 1000u) == KPNP_OK);
	TEST_CHECK(kpnp_server_close(g.s, c.cid, kpnp_close_reason_of(4u), "kicked") == KPNP_OK);
	TEST_CHECK(sh_poll(&g, c.cid, &o) == KPNP_EMPTY);
	TEST_CHECK(kpnp_server_close(g.s, c.cid, kpnp_close_reason_of(0u), "") == KPNP_E_CLOSED);
	TEST_CHECK(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_CLOSED && g.ev.u.closed.cause == KPNP_CAUSE_CALLER);
	TEST_CHECK(g.ev.u.closed.reason.v == 4u && g.ev.u.closed.text.n == 6u);
	TEST_CHECK(sh_poll(&g, c.cid, &o) == KPNP_E_CLOSED);
	TEST_CHECK(sh_destroy(&g));
}

/* 5.6: three CLOSE datagrams, then the event; the id refuses every call but poll in between. */
static void close_active_three_closes_then_event(void)
{
	kpnp_param_change p;
	sh_out o;
	sh_client c;
	size_t closes = 0u;
	size_t i;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_connected(&g, &c, 1u, 1000u) == KPNP_OK);
	(void)sh_poll_all(&g, c.cid);
	TEST_CHECK(kpnp_server_close(g.s, c.cid, kpnp_close_reason_of(0u), "bye") == KPNP_OK);
	memset(&p, 0, sizeof p);
	p.size = (uint32_t)sizeof p;
	p.has_rate = 1u;
	p.rate = kpnp_rate_of(30000u);
	TEST_CHECK(kpnp_server_param(g.s, c.cid, &p) == KPNP_E_CLOSED);
	TEST_CHECK(kpnp_server_close(g.s, c.cid, kpnp_close_reason_of(0u), "") == KPNP_E_CLOSED);
	TEST_CHECK(kpnp_server_cancel(g.s, c.cid) == KPNP_E_CLOSED);
	for (i = 0u; i < 16u && closes < 3u; i++) {
		TEST_CHECK(sh_drain(&g, 0u) == 0u); /* no event before the third CLOSE */
		if (kpnp_time_lt(g.now, kpnp_server_wake(g.s))) {
			g.now = kpnp_server_wake(g.s);
		}
		if (sh_poll(&g, c.cid, &o) == KPNP_OK) {
			TEST_CHECK(sh_count(&o, c.cid, KPNP_MSG_CLOSE) == 1u);
			closes++;
		}
	}
	TEST_CHECK(closes == 3u);
	TEST_CHECK(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_CLOSED && g.ev.u.closed.cause == KPNP_CAUSE_CALLER);
	TEST_CHECK(g.ev.u.closed.text.n == 3u && g.ev.u.closed.by_peer == 0u);
	TEST_CHECK(sh_destroy(&g));
}

/* 5.6, 4.7: a reason from 64 needs an active extension whose block holds it: never on a pending connection. */
static void close_ext_reason(void)
{
	kpnp_close_reason ext = kpnp_close_reason_of(64u);
	sh_client c;
	sh_client p;

	sh_config(&g, 2u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_connected(&g, &c, 1u, 1000u) == KPNP_OK);
	TEST_ASSERT(sh_accept(&g, &p, 2u, 1000u) == KPNP_OK);
	TEST_CHECK(kpnp_server_close(g.s, p.cid, ext, "") == KPNP_E_INVALID);
	TEST_CHECK(kpnp_server_close(g.s, c.cid, ext, "") == KPNP_E_INVALID);
	TEST_CHECK(kpnp_server_close(g.s, c.cid, kpnp_close_reason_of(8u), "") == KPNP_E_INVALID);
	TEST_CHECK(kpnp_server_close(g.s, c.cid, kpnp_close_reason_of(7u), "") == KPNP_OK);
	TEST_CHECK(sh_destroy(&g));
}

/* The least conn_arena_budget create accepts is enough: a connection with it signs on and exchanges PARAM both
   ways, with no KPNP_E_NOMEM, its arena one fixed block. */
static void least_budget_signs_on(void)
{
	kpnp_param_change p;
	kpnp_param m;
	uint8_t body[32];
	size_t len = 0u;
	size_t lo = 1u;
	size_t hi = (size_t)1u << 22;
	kpnp_server *probe = NULL;
	sh_client c;

	sh_config(&g, 1u);
	while (lo < hi) { /* the least budget create accepts */
		size_t mid = lo + (hi - lo) / 2u;

		g.cfg.conn_arena_budget = mid;
		if (kpnp_server_create(&g.cfg, &probe) == KPNP_OK) {
			kpnp_server_destroy(probe);
			hi = mid;
		} else {
			lo = mid + 1u;
		}
	}
	g.cfg.conn_arena_budget = lo - 1u;
	TEST_CHECK(kpnp_server_create(&g.cfg, &probe) == KPNP_E_INVALID);
	g.cfg.conn_arena_budget = lo;
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_connected(&g, &c, 1u, 1000u) == KPNP_OK);
	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	m.present = UINT64_C(1) << 3;
	m.rate = kpnp_rate_of(50000u);
	TEST_ASSERT(kpnp_param_write(&m, KPNP_FROM_CLIENT, kpnp_mspan_of(body, sizeof body), &len) == KPNP_OK);
	TEST_CHECK(sh_send(&g, &c, KPNP_MSG_PARAM, body, len) == KPNP_OK);
	TEST_CHECK(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_PARAM);
	memset(&p, 0, sizeof p);
	p.size = (uint32_t)sizeof p;
	p.has_rate = 1u;
	p.rate = kpnp_rate_of(30000u);
	TEST_CHECK(kpnp_server_param(g.s, c.cid, &p) == KPNP_OK);
	TEST_CHECK(sh_poll_all(&g, c.cid) >= 1u);
	TEST_CHECK(sh_drain(&g, KPNP_SEV_CLOSED) == 0u); /* no fault closed it */
	TEST_MSG("least budget %u", (unsigned)lo);
	TEST_CHECK(sh_destroy(&g));
}

/* Takes every event: the ring within its capacity each time, and each ending event's id once. */
static void churn_take(size_t *params, size_t *replaced, size_t *closed)
{
	kpnp_conn_id ended[64];
	size_t n_ended = 0u;
	size_t j;

	while (sh_next(&g) == KPNP_OK) {
		kpnp_conn_id id = g.ev.kind == KPNP_SEV_REPLACED ? g.ev.u.replaced.old_conn : g.ev.conn;

		TEST_CHECK(g.s->ring.n <= g.s->ring.cap);
		*params += g.ev.kind == KPNP_SEV_PARAM ? 1u : 0u;
		*replaced += g.ev.kind == KPNP_SEV_REPLACED ? 1u : 0u;
		*closed += g.ev.kind == KPNP_SEV_CLOSED ? 1u : 0u;
		if (g.ev.kind != KPNP_SEV_REPLACED && g.ev.kind != KPNP_SEV_CLOSED) {
			continue;
		}
		for (j = 0u; j < n_ended; j++) {
			TEST_CHECK(!kpnp_conn_id_eq(ended[j], id));
		}
		if (n_ended < 64u) {
			ended[n_ended++] = id;
		}
	}
}

/* The ring never overflows: message events held back, replacements and closes of many connections at once, the
   caller taking no event; then every event comes once, each ending event exactly once. */
static void churn_ring_never_overflows(void)
{
	static sh_client cl[16];
	kpnp_connect_ans ans;
	size_t params = 0u;
	size_t replaced = 0u;
	size_t closed = 0u;
	size_t i;

	sh_config(&g, 16u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(g.s->ring.cap == 32u + 2u * KPNP_ENDPUMP_STEP + KPNP_SRV_RING_SPARE);
	TEST_ASSERT(sh_connected(&g, &cl[0], 1u, 1000u) == KPNP_OK);
	TEST_CHECK(sh_dgram(&g, &cl[0].addr, params_dg(&cl[0], 64u, false)) == KPNP_OK);
	TEST_CHECK(g.s->ring.n <= g.s->ring.cap);
	for (i = 1u; i < 16u; i++) {
		TEST_CHECK(sh_accept(&g, &cl[i], (uint8_t)(i + 1u), 1000u) == KPNP_OK);
	}
	for (i = 1u; i < 16u; i++) { /* another word: each pending one replaced */
		TEST_CHECK(sh_connect_line(&g, &cl[i].addr, "connect 32 1 2 \"\\n\\x\" kpnp=1,2\n", NULL, &ans) == KPNP_OK);
		cl[i].cid = ans.conn;
		TEST_CHECK(g.s->ring.n <= g.s->ring.cap);
	}
	for (i = 1u; i < 16u; i++) { /* a CLOSE in each first datagram */
		TEST_CHECK(sh_send_close(&g, &cl[i], 0u) == KPNP_OK);
		TEST_CHECK(g.s->ring.n <= g.s->ring.cap);
	}
	for (i = 100u; i < 110u; i++) {
		kpnp_addr a = sh_addr((uint8_t)i, 1000u);
		kpnp_result r = sh_connect_line(&g, &a, SH_LINE_WORD, NULL, &ans);

		TEST_CHECK(r == KPNP_OK || r == KPNP_E_LIMIT);
		TEST_CHECK(g.s->ring.n <= g.s->ring.cap);
	}
	churn_take(&params, &replaced, &closed);
	TEST_CHECK(params == 64u && replaced == 15u && closed == 15u);
	TEST_MSG("params %u replaced %u closed %u", (unsigned)params, (unsigned)replaced, (unsigned)closed);
	TEST_CHECK(sh_destroy(&g));
}

/* 5.6: the messages before a peer's CLOSE are acted on, even when they wait for room in the ring; the CLOSED
   event comes after them. */
static void close_after_messages_under_backpressure(void)
{
	sh_client c;
	size_t params = 0u;
	bool closed_last = false;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_connected(&g, &c, 1u, 1000u) == KPNP_OK);
	TEST_CHECK(sh_dgram(&g, &c.addr, params_dg(&c, 40u, true)) == KPNP_OK);
	TEST_CHECK(g.s->n_active == 1u); /* not ended while its messages wait */
	while (sh_next(&g) == KPNP_OK) {
		TEST_CHECK(!closed_last);
		params += g.ev.kind == KPNP_SEV_PARAM ? 1u : 0u;
		closed_last = g.ev.kind == KPNP_SEV_CLOSED && g.ev.u.closed.cause == KPNP_CAUSE_PEER;
	}
	TEST_CHECK(params == 40u && closed_last);
	TEST_MSG("params %u", (unsigned)params);
	TEST_CHECK(sh_destroy(&g));
}

/* A datagram for a connection whose messages wait for room: one of stream messages alone is carried beside them
   (6.4), one with a message for the session is discarded (5.1: no effect) and taken once the caller has taken
   events. */
static void datagram_during_backlog(void)
{
	sh_client c;
	kpnp_dg d;
	size_t params;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_connected(&g, &c, 1u, 1000u) == KPNP_OK);
	TEST_CHECK(sh_dgram(&g, &c.addr, params_dg(&c, 40u, false)) == KPNP_OK);
	TEST_ASSERT(any_backlog());
	TEST_CHECK(sh_dgram(&g, &c.addr, params_dg(&c, 1u, false)) == KPNP_OK);
	kpnp_dg_start(&d, c.cid.v, c.seq);
	kpnp_dg_msg(&d, KPNP_MSG_INPUT, "i", 1u);
	TEST_CHECK(sh_dgram(&g, &c.addr, kpnp_dg_span(&d)) == KPNP_DISCARDED);
	params = sh_drain(&g, KPNP_SEV_PARAM);
	TEST_CHECK(params == 41u);
	c.seq++;
	TEST_CHECK(sh_dgram(&g, &c.addr, params_dg(&c, 1u, false)) == KPNP_OK);
	TEST_CHECK(sh_drain(&g, KPNP_SEV_PARAM) == 1u);
	TEST_CHECK(sh_destroy(&g));
}

/* The server's events: how many PARAM, how many CLOSED with the peer as cause, and how many of any other kind. */
static void take_counted(size_t *params, size_t *closed, size_t *others)
{
	*params = 0u;
	*closed = 0u;
	*others = 0u;
	while (sh_next(&g) == KPNP_OK) {
		bool peer_close = g.ev.kind == KPNP_SEV_CLOSED && g.ev.u.closed.cause == KPNP_CAUSE_PEER;

		*params += g.ev.kind == KPNP_SEV_PARAM ? 1u : 0u;
		*closed += peer_close ? 1u : 0u;
		*others += g.ev.kind != KPNP_SEV_PARAM && !peer_close ? 1u : 0u;
	}
}

/* A datagram of stream bytes alone (one PARAM of c, at its next offset) with identifier cid and sequence seq,
   whose acknowledgement fields, read as messages from byte 7, frame an INPUT with a body of five bytes. */
static kpnp_span forged_dg(sh_client *c, uint32_t cid, uint16_t seq)
{
	static kpnp_dg d;
	uint64_t off = c->off;

	kpnp_dg_start(&d, cid, seq);
	kpnp_dg_acking(&d, (uint16_t)(KPNP_MSG_INPUT | 5u << 8), 0u, 0u);
	params_stream(&d, c, 1u);
	c->off = off;
	return kpnp_dg_span(&d);
}

/* 5.1, 5.3, REQ-HDR-010: while the messages of a datagram of two STREAM messages wait (the ring full inside the
   first), a stream-only datagram from the client's address with another identifier, and one with a sequence
   received before, is discarded with no effect at all: it counts nothing and overwrites none of the waiting bytes,
   so the INPUT its header's bytes would frame at the waiting datagram's first message is never read. Every PARAM
   comes, nothing else, and the connection stays open. */
static void forged_datagram_during_backlog_no_effect(void)
{
	kpnp_conn_stats before;
	kpnp_conn_stats after;
	sh_client c;
	kpnp_dg d;
	size_t params;
	size_t closed;
	size_t others;
	uint16_t seq;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_connected(&g, &c, 1u, 1000u) == KPNP_OK);
	seq = c.seq;
	kpnp_dg_start(&d, c.cid.v, c.seq++);
	params_stream(&d, &c, 40u);
	params_stream(&d, &c, 1u);
	TEST_CHECK(sh_dgram(&g, &c.addr, kpnp_dg_span(&d)) == KPNP_OK);
	TEST_ASSERT(any_backlog());
	memset(&before, 0, sizeof before);
	before.size = (uint32_t)sizeof before;
	after = before;
	TEST_ASSERT(kpnp_server_conn_stats(g.s, c.cid, &before) == KPNP_OK);
	TEST_CHECK(sh_dgram(&g, &c.addr, forged_dg(&c, c.cid.v ^ 1u, c.seq)) == KPNP_DISCARDED);
	TEST_CHECK(sh_dgram(&g, &c.addr, forged_dg(&c, c.cid.v, seq)) == KPNP_DISCARDED);
	take_counted(&params, &closed, &others);
	TEST_CHECK_(params == 41u && closed == 0u && others == 0u, "params %u closed %u others %u", (unsigned)params,
		(unsigned)closed, (unsigned)others);
	TEST_CHECK(!any_backlog() && kpnp_server_conn_stats(g.s, c.cid, &after) == KPNP_OK);
	TEST_CHECK(after.datagrams_discarded == before.datagrams_discarded && after.diagnostics == before.diagnostics);
	TEST_CHECK(after.datagrams_received == before.datagrams_received);
	TEST_CHECK(sh_destroy(&g));
}

/* 5.6: a carried datagram that ends in the client's CLOSE: the waiting messages, then its own before the CLOSE,
   then CLOSED with the peer as cause. */
static void close_in_carried_datagram(void)
{
	sh_client c;
	size_t params = 0u;
	size_t closed = 0u;
	size_t others = 0u;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_connected(&g, &c, 1u, 1000u) == KPNP_OK);
	TEST_CHECK(sh_dgram(&g, &c.addr, params_dg(&c, 40u, false)) == KPNP_OK);
	TEST_ASSERT(any_backlog());
	TEST_CHECK(sh_dgram(&g, &c.addr, params_dg(&c, 2u, true)) == KPNP_OK);
	while (sh_next(&g) == KPNP_OK) {
		TEST_CHECK(closed == 0u); /* CLOSED comes last */
		params += g.ev.kind == KPNP_SEV_PARAM ? 1u : 0u;
		closed += g.ev.kind == KPNP_SEV_CLOSED && g.ev.u.closed.cause == KPNP_CAUSE_PEER ? 1u : 0u;
		others += g.ev.kind != KPNP_SEV_PARAM && g.ev.kind != KPNP_SEV_CLOSED ? 1u : 0u;
	}
	TEST_CHECK_(params == 42u && closed == 1u && others == 0u, "params %u closed %u others %u", (unsigned)params,
		(unsigned)closed, (unsigned)others);
	TEST_CHECK(sh_destroy(&g));
}

/* 5.6: a close of this side ends five seconds after it even when poll never gives its CLOSE datagrams; any call
   with the time finds it. */
static void close_ends_at_5s_without_poll(void)
{
	kpnp_addr other = sh_addr(9u, 9u);
	sh_client c;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_connected(&g, &c, 1u, 1000u) == KPNP_OK);
	sh_at(&g, 100u);
	(void)sh_poll_all(&g, c.cid); /* the server's time is 100: close acts at it */
	TEST_CHECK(kpnp_server_close(g.s, c.cid, kpnp_close_reason_of(0u), "bye") == KPNP_OK);
	TEST_CHECK(kpnp_server_wake(g.s).v <= 100u + S5);
	sh_at(&g, S5 - 1u);
	TEST_CHECK(sh_dgram(&g, &other, body_of("\x01")) == KPNP_NOT_MINE);
	TEST_CHECK(sh_drain(&g, 0u) == 0u);
	sh_at(&g, 1u);
	TEST_CHECK(sh_dgram(&g, &other, body_of("\x01")) == KPNP_NOT_MINE);
	TEST_CHECK(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_CLOSED && g.ev.u.closed.cause == KPNP_CAUSE_CALLER);
	TEST_CHECK(sh_destroy(&g));
}

/* 4.2: a pending connection's first datagram while every connection's memory is held is discarded; it is promoted
   once the caller has taken the event that frees one. */
static void promotion_full_table_discarded(void)
{
	sh_client a;
	sh_client b;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_connected(&g, &a, 1u, 1000u) == KPNP_OK);
	TEST_CHECK(sh_send_close(&g, &a, 0u) == KPNP_OK); /* ended; its memory held until its event is taken */
	TEST_ASSERT(sh_accept(&g, &b, 2u, 1000u) == KPNP_OK);
	TEST_CHECK(sh_send_hello(&g, &b) == KPNP_DISCARDED);
	TEST_CHECK(g.s->n_pending == 1u && g.s->n_mem == 1u);
	TEST_CHECK(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_CLOSED);
	b.off = 0u; /* the HELLO again, in a new datagram */
	TEST_CHECK(sh_send_hello(&g, &b) == KPNP_OK);
	TEST_CHECK(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_CONNECTED && kpnp_conn_id_eq(g.ev.conn, b.cid));
	TEST_CHECK(sh_destroy(&g));
}

/* 5.6: the peer's CLOSE behind messages that wait for room, the caller taking only some events, then the peer's
   next CLOSE copy: the datagram that feeds the last of them also queues CLOSED, which comes once, with no poll. */
static void closed_after_backlog_cleared_by_datagram(void)
{
	sh_client c;
	size_t n;
	size_t params = 0u;
	size_t closed = 0u;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_connected(&g, &c, 1u, 1000u) == KPNP_OK);
	/* all but one fit before the ring keeps a step free; the last waits */
	n = g.s->ring.cap - g.s->n_slots - KPNP_ENDPUMP_STEP + 2u;
	TEST_CHECK(sh_dgram(&g, &c.addr, params_dg(&c, n, true)) == KPNP_OK);
	TEST_ASSERT(any_backlog());
	TEST_CHECK(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_PARAM);
	params++;
	TEST_CHECK(sh_send_close(&g, &c, 0u) == KPNP_DISCARDED); /* delivery has ended: no effect */
	TEST_CHECK(!any_backlog());
	while (sh_next(&g) == KPNP_OK) {
		params += g.ev.kind == KPNP_SEV_PARAM ? 1u : 0u;
		closed += g.ev.kind == KPNP_SEV_CLOSED && g.ev.u.closed.cause == KPNP_CAUSE_PEER ? 1u : 0u;
	}
	TEST_CHECK(params == n && closed == 1u);
	TEST_MSG("params %u closed %u", (unsigned)params, (unsigned)closed);
	TEST_CHECK(sh_drain(&g, 0u) == 0u);
	TEST_CHECK(sh_destroy(&g));
}

/* ---- boundaries ---- */

/* The connection's slot, whichever it is. */
static kpnp_srv_slot *slot_of(kpnp_conn_id c)
{
	size_t i;

	for (i = 0u; i < g.s->n_slots; i++) {
		if (g.s->slot[i].state != KPNP_SLOT_FREE && kpnp_conn_id_eq(g.s->slot[i].cid, c)) {
			return &g.s->slot[i];
		}
	}
	return NULL;
}

static uint8_t g_big[65536];

/* A datagram of c of n bytes: its header, then one PAD message that fills the rest. */
static kpnp_span big_dg(sh_client *c, size_t n)
{
	kpnp_dg d;
	kpnp_span h;
	size_t m;
	size_t at;

	kpnp_dg_start(&d, c->cid.v, c->seq++);
	h = kpnp_dg_span(&d);
	memset(g_big, 0, sizeof g_big);
	memcpy(g_big, h.p, h.n);
	m = n - h.n - 4u; /* a type of one byte and a length of three */
	at = h.n;
	g_big[at++] = (uint8_t)KPNP_MSG_PAD;
	g_big[at++] = (uint8_t)(0x80u | (m & 0x7Fu));
	g_big[at++] = (uint8_t)(0x80u | ((m >> 7) & 0x7Fu));
	g_big[at++] = (uint8_t)(m >> 14);
	return kpnp_span_of(g_big, n);
}

/* 5.1: a datagram of 65535 bytes, the most UDP carries, is the connection's; one byte more cannot have arrived
   over UDP and is discarded. */
static void datagram_65535_vs_65536(void)
{
	sh_client c;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_connected(&g, &c, 1u, 1000u) == KPNP_OK);
	TEST_CHECK(sh_dgram(&g, &c.addr, big_dg(&c, 65536u)) == KPNP_DISCARDED);
	TEST_CHECK(sh_dgram(&g, &c.addr, big_dg(&c, 65535u)) == KPNP_OK);
	TEST_CHECK(sh_destroy(&g));
}

/* 4.2: a first datagram whose memory the allocator refuses leaves the connection pending with nothing taken
   (KPNP_E_NOMEM); the next one promotes it. */
static void promotion_retried_after_nomem(void)
{
	sh_client keep;
	sh_client c;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_accept(&g, &c, 1u, 1000u) == KPNP_OK);
	keep = c;
	kpnp_test_alloc_fail_next(sh_alloc());
	TEST_CHECK(sh_send_hello(&g, &c) == KPNP_E_NOMEM);
	TEST_CHECK(g.s->n_pending == 1u && g.s->n_mem == 0u && sh_drain(&g, 0u) == 0u);
	c = keep; /* the same datagram again */
	TEST_CHECK(sh_send_hello(&g, &c) == KPNP_OK && g.s->n_active == 1u);
	TEST_CHECK(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_CONNECTED);
	TEST_CHECK(sh_destroy(&g));
}

/* 10, 5.5: a COMMAND held for a command not yet applied waits a second at most, and kpnp_server_wake is no later
   than the end of that wait. */
static void wake_covers_held_command(void)
{
	kpnp_command m;
	uint8_t body[64];
	size_t len = 0u;
	kpnp_srv_slot *x;
	kpnp_time_us held;
	sh_client c;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_connected(&g, &c, 1u, 1000u) == KPNP_OK);
	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	m.after = kpnp_cmd_num_of(5u); /* after a command not applied yet: held */
	m.text = body_of("say hi");
	TEST_ASSERT(kpnp_command_write(&m, kpnp_mspan_of(body, sizeof body), &len) == KPNP_OK);
	sh_at(&g, 100u);
	TEST_CHECK(sh_send(&g, &c, KPNP_MSG_COMMAND, body, len) == KPNP_OK);
	(void)sh_poll_all(&g, c.cid);
	x = slot_of(c.cid);
	TEST_ASSERT(x != NULL);
	held = kpnp_session_wake(x->conn.sess);
	TEST_CHECK(held.v == g.now.v + 1000000u);
	TEST_CHECK(kpnp_server_wake(g.s).v <= held.v);
	TEST_CHECK(sh_drain(&g, KPNP_SEV_COMMAND) == 0u);
	g.now = held;
	(void)sh_poll_all(&g, c.cid);
	TEST_CHECK(sh_drain(&g, KPNP_SEV_COMMAND) == 1u);
	TEST_CHECK(sh_destroy(&g));
}

/* The usual request with the word from a, accepted: c's address and id set. */
static kpnp_result accept_at(sh_client *c, const kpnp_addr *a)
{
	kpnp_connect_ans ans;
	kpnp_result r;

	memset(c, 0, sizeof *c);
	c->addr = *a;
	r = sh_connect_line(&g, a, SH_LINE_WORD, NULL, &ans);
	c->cid = ans.conn;
	return r == KPNP_OK && ans.kind != KPNP_ANS_ACCEPT ? KPNP_E_STATE : r;
}

/* 5.2: addresses match by family, address and scope: an IPv6 address of another scope, or another local address,
   is another network address. */
static void address_family_and_scope_match(void)
{
	kpnp_addr a6 = sh_addr(1u, 1000u);
	kpnp_addr b6;
	kpnp_addr la;
	kpnp_addr lb;
	sh_client keep;
	sh_client c;

	a6.family = KPNP_AF_IPV6;
	a6.ip[0] = 0xFEu;
	a6.ip[1] = 0x80u;
	a6.ip[15] = 1u;
	a6.scope_id = 1u;
	b6 = a6;
	b6.scope_id = 2u;
	la = a6;
	la.family = KPNP_AF_LOCAL;
	la.scope_id = 0u;
	lb = la;
	lb.ip[15] = 2u;
	TEST_CHECK(kpnp_srv_addr_eq(&a6, &a6, true) && !kpnp_srv_addr_eq(&a6, &b6, false));
	TEST_CHECK(!kpnp_srv_addr_eq(&la, &lb, false) && !kpnp_srv_addr_eq(&la, &a6, false));
	sh_config(&g, 2u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_CHECK(accept_at(&c, &a6) == KPNP_OK);
	keep = c;
	TEST_CHECK(sh_send_hello_from(&g, &c, &b6) == KPNP_NOT_MINE);
	c = keep; /* the HELLO again, as the first datagram of c */
	TEST_CHECK(sh_send_hello_from(&g, &c, &a6) == KPNP_OK);
	TEST_CHECK(accept_at(&c, &la) == KPNP_OK);
	keep = c;
	TEST_CHECK(sh_send_hello_from(&g, &c, &lb) == KPNP_NOT_MINE);
	c = keep;
	TEST_CHECK(sh_send_hello_from(&g, &c, &la) == KPNP_OK);
	TEST_CHECK(sh_drain(&g, KPNP_SEV_CONNECTED) == 2u);
	TEST_CHECK(sh_destroy(&g));
}

/* ---- the failure sweeps of the two ports ---- */

/* create, a level with its classes, a connect, the HELLO, the level sent, a close and its CLOSE datagrams, the
   events, destroy. */
static kpnp_result scenario(void *ctx, const kpnp_allocator *a, const kpnp_random *r)
{
	static sh h;
	kpnp_result res;
	sh_client c;

	(void)ctx;
	memset(&c, 0, sizeof c);
	sh_config(&h, 1u);
	h.cfg.alloc = a;
	h.cfg.random = r;
	res = kpnp_server_create(&h.cfg, &h.s);
	if (res != KPNP_OK) {
		return res;
	}
	res = sh_level(&h, KPNP_LEVEL_OPEN);
	if (res == KPNP_OK) {
		res = sh_classes_min(&h);
	}
	if (res == KPNP_OK) {
		res = sh_accept(&h, &c, 1u, 1000u);
	}
	if (res == KPNP_OK) {
		res = sh_send_hello(&h, &c);
	}
	if (res == KPNP_OK) {
		(void)sh_drain(&h, 0u);
		res = kpnp_server_level(h.s, c.cid, kpnp_entity_of(0u));
	}
	if (res == KPNP_OK) {
		res = kpnp_server_close(h.s, c.cid, kpnp_close_reason_of(0u), "");
		(void)sh_poll_all(&h, c.cid);
		(void)sh_drain(&h, 0u);
	}
	kpnp_server_destroy(h.s);
	return res;
}

static bool expect_nomem(void *ctx, size_t failed_call, kpnp_result result)
{
	(void)ctx;
	return failed_call == 0u ? result == KPNP_OK : result == KPNP_E_NOMEM;
}

static bool expect_random(void *ctx, size_t failed_call, kpnp_result result)
{
	(void)ctx;
	return failed_call == 0u ? result == KPNP_OK : result == KPNP_E_RANDOM;
}

static kpnp_test_alloc g_sweep;

static void sweep_alloc_create_connect_signon_close(void)
{
	kpnp_test_sweep_case k;
	kpnp_test_sweep_result res;

	memset(&k, 0, sizeof k);
	k.run = scenario;
	k.expect = expect_nomem;
	k.seed = 3u;
	k.limit = 200u;
	kpnp_test_sweep_alloc(&g_sweep, &k, &res);
	TEST_CHECK(res.check.failed == 0u && res.injected >= 2u && res.calls_to_finish >= 2u);
	TEST_MSG("%s (runs %u)", res.check.first, (unsigned)res.runs);
}

static void sweep_random_connect(void)
{
	kpnp_test_sweep_case k;
	kpnp_test_sweep_result res;

	memset(&k, 0, sizeof k);
	k.run = scenario;
	k.expect = expect_random;
	k.seed = 3u;
	k.limit = 20u;
	kpnp_test_sweep_random(&g_sweep, &k, &res);
	TEST_CHECK(res.check.failed == 0u && res.injected >= 1u);
	TEST_MSG("%s (runs %u)", res.check.first, (unsigned)res.runs);
}

TEST_LIST = {
	{"demux_ff_not_mine", demux_ff_not_mine},
	{"demux_test2_promotes", demux_test2_promotes},
	{"demux_test2_discard_keeps_pending", demux_test2_discard_keeps_pending},
	{"demux_test3_port_move_newer", demux_test3_port_move_newer},
	{"demux_test3_no_move_older_dup", demux_test3_no_move_older_dup},
	{"demux_test3_pending", demux_test3_pending},
	{"demux_spoofed_ip_not_mine", demux_spoofed_ip_not_mine},
	{"demux_p32_same_ip_other_port_not_mine", demux_p32_same_ip_other_port_not_mine},
	{"demux_request_port_ignored", demux_request_port_ignored},
	{"quarantine_addr_port_4_999999_vs_5", quarantine_addr_port_4_999999_vs_5},
	{"active_replaced_by_p32_quarantine_cid_only", active_replaced_by_p32_quarantine_cid_only},
	{"active_replaced_by_accept", active_replaced_by_accept},
	{"refusal_keeps_active", refusal_keeps_active},
	{"connected_event_hello_values", connected_event_hello_values},
	{"proto_error_closes_one_returns_ok", proto_error_closes_one_returns_ok},
	{"param_in_out_rate", param_in_out_rate},
	{"command_userinfo_events", command_userinfo_events},
	{"event_backpressure_no_loss", event_backpressure_no_loss},
	{"event_backpressure_next_event_only", event_backpressure_next_event_only},
	{"diag_waits_for_room_next_event_only", diag_waits_for_room_next_event_only},
	{"event_span_lifetime_release", event_span_lifetime_release},
	{"poll_short_buffer_need", poll_short_buffer_need},
	{"close_pending_zero_datagrams", close_pending_zero_datagrams},
	{"close_active_three_closes_then_event", close_active_three_closes_then_event},
	{"close_ext_reason", close_ext_reason},
	{"least_budget_signs_on", least_budget_signs_on},
	{"churn_ring_never_overflows", churn_ring_never_overflows},
	{"close_after_messages_under_backpressure", close_after_messages_under_backpressure},
	{"datagram_during_backlog", datagram_during_backlog},
	{"forged_datagram_during_backlog_no_effect", forged_datagram_during_backlog_no_effect},
	{"close_in_carried_datagram", close_in_carried_datagram},
	{"close_ends_at_5s_without_poll", close_ends_at_5s_without_poll},
	{"promotion_full_table_discarded", promotion_full_table_discarded},
	{"closed_after_backlog_cleared_by_datagram", closed_after_backlog_cleared_by_datagram},
	{"datagram_65535_vs_65536", datagram_65535_vs_65536},
	{"promotion_retried_after_nomem", promotion_retried_after_nomem},
	{"wake_covers_held_command", wake_covers_held_command},
	{"address_family_and_scope_match", address_family_and_scope_match},
	{"sweep_alloc_create_connect_signon_close", sweep_alloc_create_connect_signon_close},
	{"sweep_random_connect", sweep_random_connect},
	{NULL, NULL}
};
