/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.conn_summary: what both endpoints give of a connection besides its messages (kpnp/diag.h, 4.4, 5.6): the
   statistics a pull gives (live, pending, frozen at the end, refused before and after the connection), the summary
   every CLOSED and REPLACED event points to, the diagnostic events (their fields, their rate, the count-only codes,
   the one that ends a connection just before its CLOSED event), a fault of this side's own, the refusals of a
   level judged before the client's limits, the wake of a closing connection whose messages wait, and the level
   arena a budget of 0 selects. A server and a client are each driven with the other side played by hand
   (server_harness.h, client_harness.h). */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "client_harness.h"
#include "conn/kpnp_delivery.h"
#include "endpoint/kpnp_client_impl.h"
#include "endpoint/kpnp_server_impl.h"
#include "kpnp/codec/class.h"
#include "kpnp/codec/decl.h"
#include "kpnp/codec/control.h"
#include "kpnp_test_dgram.h"
#include "server_harness.h"

static sh gs;
static ch gc;

/* ---- shared ---- */

/* What every summary holds: its size, statistics at the library's size, one count per code with entry 0 zero,
   counts that add up to the statistics' diagnostics, and a count for the code that ended it. */
static bool summary_sound(const kpnp_conn_summary *m)
{
	uint64_t sum = 0u;
	size_t i;

	if (m == NULL || m->size != sizeof *m || m->stats == NULL || m->diag_counts == NULL) {
		return false;
	}
	if (m->stats->size != sizeof *m->stats || m->diag_code_count != (size_t)kpnp_diag_count() + 1u ||
	    m->diag_counts[0] != 0u) {
		return false;
	}
	for (i = 0u; i < m->diag_code_count; i++) {
		sum += m->diag_counts[i];
	}
	return sum == m->stats->diagnostics && (m->close_diag == 0u || m->diag_counts[m->close_diag] >= 1u);
}

/* Whether span s holds the table's text of code d. */
static bool text_of(kpnp_span s, uint32_t d)
{
	const kpnp_diag_info *i = kpnp_diag_info_of(d);

	return i != NULL && s.n == i->text.n && s.p == i->text.p;
}

static kpnp_result srv_stats(kpnp_conn_id c, kpnp_conn_stats *st)
{
	memset(st, 0, sizeof *st);
	st->size = (uint32_t)sizeof *st;
	return kpnp_server_conn_stats(gs.s, c, st);
}

static kpnp_result cli_stats(kpnp_conn_stats *st)
{
	memset(st, 0, sizeof *st);
	st->size = (uint32_t)sizeof *st;
	return kpnp_client_conn_stats(gc.c, st);
}

/* ---- the server ---- */

/* A server with the harness's level and its least classes, and a connection that has said HELLO, from port 1000;
   its diagnostic events seen from here on. */
static void srv_connected(sh_client *a)
{
	sh_config(&gs, 2u);
	TEST_ASSERT(sh_create(&gs, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_classes_min(&gs) == KPNP_OK);
	TEST_ASSERT(sh_connected(&gs, a, 1u, 1000u) == KPNP_OK);
	gs.diags = true;
}

static kpnp_srv_slot *slot_of(kpnp_conn_id c)
{
	size_t i;

	for (i = 0u; i < gs.s->n_slots; i++) {
		if (kpnp_conn_id_eq(gs.s->slot[i].cid, c)) {
			return &gs.s->slot[i];
		}
	}
	return NULL;
}

/* A datagram of c with no message, from c's address at port. */
static kpnp_result srv_empty_from(sh_client *c, uint16_t port)
{
	kpnp_addr from = c->addr;
	kpnp_dg d;

	from.port = port;
	kpnp_dg_start(&d, c->cid.v, c->seq++);
	return sh_dgram(&gs, &from, kpnp_dg_span(&d));
}

/* Whether c's delivery has nothing more to send (5.6): its ending queued, or every CLOSE datagram given. */
static bool srv_sent_all(const kpnp_srv_slot *x)
{
	return x->state == KPNP_SLOT_ENDED || (x->conn.d != NULL && kpnp_delivery_finished(x->conn.d));
}

/* This side's CLOSE datagrams of c given, a round of polls a second (they are spaced), until its delivery has
   given them all; ten seconds at most. */
static void srv_close_out(const sh_client *c)
{
	const kpnp_srv_slot *x = slot_of(c->cid);
	size_t i;

	TEST_ASSERT(x != NULL);
	for (i = 0u; i < 10u && !srv_sent_all(x); i++) {
		(void)sh_poll_all(&gs, c->cid);
		if (!srv_sent_all(x)) {
			sh_at(&gs, 1000000u);
		}
	}
	TEST_CHECK(srv_sent_all(x));
}

/* A pending connection gives zeros, the time of its answer and its age at the server's latest now. */
static void stats_pending_opened_age(void)
{
	kpnp_conn_stats st;
	kpnp_time_us t0;
	sh_client a;
	sh_out o;

	sh_config(&gs, 1u);
	TEST_ASSERT(sh_create(&gs, KPNP_LEVEL_OPEN) == KPNP_OK);
	sh_at(&gs, 2000000u);
	TEST_ASSERT(sh_accept(&gs, &a, 1u, 1000u) == KPNP_OK);
	t0 = gs.now;
	sh_at(&gs, 1000000u);
	TEST_CHECK(sh_poll(&gs, a.cid, &o) == KPNP_EMPTY);
	TEST_CHECK(srv_stats(a.cid, &st) == KPNP_OK);
	TEST_CHECK(kpnp_time_eq(st.opened, t0) && st.age.v == 1000000u);
	TEST_CHECK(st.datagrams_received == 0u && st.datagrams_sent == 0u && st.diagnostics == 0u && st.levels == 0u);
	TEST_CHECK(sh_destroy(&gs));
}

/* A live connection gives delivery's counters with the session's levels and level, opened at its answer. */
static void stats_live_match_delivery_session(void)
{
	kpnp_conn_stats st;
	kpnp_conn_stats d;
	kpnp_srv_slot *x;
	sh_client a;

	srv_connected(&a);
	x = slot_of(a.cid);
	TEST_CHECK(x != NULL);
	if (x == NULL) {
		return;
	}
	TEST_CHECK(kpnp_server_level(gs.s, a.cid, kpnp_entity_of(0u)) == KPNP_OK);
	(void)sh_poll_all(&gs, a.cid);
	TEST_CHECK(srv_stats(a.cid, &st) == KPNP_OK);
	memset(&d, 0, sizeof d);
	d.size = (uint32_t)sizeof d;
	TEST_ASSERT(kpnp_delivery_stats(x->conn.d, &d) == KPNP_OK);
	TEST_CHECK(st.datagrams_received == 1u && st.datagrams_received == d.datagrams_received);
	TEST_CHECK(st.datagrams_sent >= 1u && st.datagrams_sent == d.datagrams_sent);
	TEST_CHECK(st.bytes_sent == d.bytes_sent && st.stream0_sent == d.stream0_sent);
	TEST_CHECK(st.rtt_samples == d.rtt_samples && st.diagnostics == d.diagnostics);
	TEST_CHECK(st.levels == 1u && st.level.v == 1u);
	TEST_CHECK(kpnp_time_eq(st.opened, x->opened));
	TEST_CHECK(sh_destroy(&gs));
}

/* 5.6: a peer's CLOSE: until its CLOSED event is taken the pull gives the frozen statistics, which the summary
   points to; the summary names the peer, the version, no code; once the event is taken the id is dead. */
static void stats_ended_frozen_then_closed(void)
{
	const kpnp_conn_summary *m;
	kpnp_conn_stats st;
	sh_client a;

	srv_connected(&a);
	TEST_CHECK(sh_send_close(&gs, &a, KPNP_CLOSE_RESTART) == KPNP_OK);
	TEST_CHECK(srv_stats(a.cid, &st) == KPNP_OK && st.datagrams_received == 2u);
	TEST_ASSERT(sh_next(&gs) == KPNP_OK && gs.ev.kind == KPNP_SEV_CLOSED);
	TEST_CHECK(gs.ev.u.closed.cause == KPNP_CAUSE_PEER);
	m = gs.ev.u.closed.summary;
	TEST_ASSERT(summary_sound(m));
	TEST_CHECK(memcmp(m->stats, &st, sizeof st) == 0);
	TEST_CHECK(m->peer != NULL && m->peer->port == 1000u && m->version.v == 1u && m->close_diag == 0u);
	TEST_CHECK(kpnp_time_eq(m->closed, gs.now) && m->ext_count == 0u && m->software.n == 0u);
	TEST_CHECK(srv_stats(a.cid, &st) == KPNP_E_CLOSED); /* the event is taken: dead, though not yet released */
	TEST_CHECK(sh_next(&gs) == KPNP_EMPTY);
	TEST_CHECK(srv_stats(a.cid, &st) == KPNP_E_CLOSED);
	TEST_CHECK(sh_destroy(&gs));
}

/* 5.6: this side's close: its CLOSE datagrams are counted in the summary, which has no code. */
static void summary_caller_close(void)
{
	const kpnp_conn_summary *m;
	sh_client a;

	srv_connected(&a);
	TEST_CHECK(kpnp_server_close(gs.s, a.cid, kpnp_close_reason_of(KPNP_CLOSE_RESTART), "bye") == KPNP_OK);
	srv_close_out(&a);
	TEST_ASSERT(sh_next(&gs) == KPNP_OK && gs.ev.kind == KPNP_SEV_CLOSED);
	TEST_CHECK(gs.ev.u.closed.cause == KPNP_CAUSE_CALLER);
	m = gs.ev.u.closed.summary;
	TEST_ASSERT(summary_sound(m));
	TEST_CHECK(m->close_diag == 0u && m->stats->datagrams_sent >= 3u);
	TEST_CHECK(sh_destroy(&gs));
}

/* REQ-TERM-001, kpnp/diag.h: a protocol error ends the connection; its diagnostic event, with the code, the
   message type and the table's text, comes just before the CLOSED event, and the summary names the code. */
static void summary_protocol_close_diag(void)
{
	const kpnp_conn_summary *m;
	kpnp_conn_stats st;
	sh_client a;

	srv_connected(&a);
	TEST_CHECK(sh_send_hello(&gs, &a) == KPNP_OK); /* a second HELLO */
	srv_close_out(&a);
	TEST_ASSERT(sh_next(&gs) == KPNP_OK && gs.ev.kind == KPNP_SEV_DIAGNOSTIC);
	TEST_CHECK(kpnp_conn_id_eq(gs.ev.conn, a.cid));
	TEST_CHECK(gs.ev.u.diagnostic.diag == KPNP_DIAG_HELLO_SECOND && gs.ev.u.diagnostic.code == KPNP_E_PROTOCOL);
	TEST_CHECK(gs.ev.u.diagnostic.has_msg_type == 1u && gs.ev.u.diagnostic.msg_type.v == KPNP_MSG_HELLO);
	TEST_CHECK(text_of(gs.ev.u.diagnostic.text, KPNP_DIAG_HELLO_SECOND));
	TEST_CHECK(srv_stats(a.cid, &st) == KPNP_OK); /* the CLOSED event still waits */
	TEST_ASSERT(sh_next(&gs) == KPNP_OK && gs.ev.kind == KPNP_SEV_CLOSED);
	TEST_CHECK(gs.ev.u.closed.cause == KPNP_CAUSE_PROTOCOL && gs.ev.u.closed.reason.v == KPNP_CLOSE_PROTOCOL);
	m = gs.ev.u.closed.summary;
	TEST_ASSERT(summary_sound(m));
	TEST_CHECK(m->close_diag == KPNP_DIAG_HELLO_SECOND && m->diag_counts[KPNP_DIAG_HELLO_SECOND] >= 1u);
	TEST_CHECK(memcmp(m->stats, &st, sizeof st) == 0);
	TEST_CHECK(sh_destroy(&gs));
}

/* 4.4, 5.6: a connection this side was closing when a fresh request from its address and port overtook it ends
   with its own CLOSED (cause CALLER, the reason and text given, close_diag 0), not REPLACED; the request is
   answered, and the new connection's HELLO from that address and port is taken (the quarantine of the one before
   is lifted from them). An open connection overtaken is still REPLACED, with close_diag 0. */
static void summary_closing_overtaken_closed(void)
{
	kpnp_connect_ans ans;
	sh_client a;
	sh_client b;
	sh_client n;

	srv_connected(&a);
	TEST_ASSERT(sh_connected(&gs, &b, 2u, 2000u) == KPNP_OK);
	TEST_CHECK(kpnp_server_close(gs.s, a.cid, kpnp_close_reason_of(KPNP_CLOSE_FINISHED), "bye") == KPNP_OK);
	TEST_CHECK(sh_connect_line(&gs, &a.addr, SH_LINE_WORD, NULL, &ans) == KPNP_OK && ans.kind == KPNP_ANS_ACCEPT);
	TEST_ASSERT(sh_next(&gs) == KPNP_OK && gs.ev.kind == KPNP_SEV_CLOSED);
	TEST_CHECK(kpnp_conn_id_eq(gs.ev.conn, a.cid));
	TEST_CHECK(gs.ev.u.closed.cause == KPNP_CAUSE_CALLER && gs.ev.u.closed.reason.v == KPNP_CLOSE_FINISHED);
	TEST_CHECK(gs.ev.u.closed.text.n == 3u && memcmp(gs.ev.u.closed.text.p, "bye", 3u) == 0);
	TEST_CHECK(summary_sound(gs.ev.u.closed.summary) && gs.ev.u.closed.summary->close_diag == 0u);
	TEST_CHECK(sh_next(&gs) == KPNP_EMPTY);
	n = a;
	n.cid = ans.conn;
	n.seq = 0u;
	n.off = 0u;
	TEST_CHECK(sh_send_hello(&gs, &n) == KPNP_OK);
	TEST_ASSERT(sh_next(&gs) == KPNP_OK && gs.ev.kind == KPNP_SEV_CONNECTED && kpnp_conn_id_eq(gs.ev.conn, n.cid));
	TEST_CHECK(sh_connect_line(&gs, &b.addr, SH_LINE_WORD, NULL, &ans) == KPNP_OK && ans.kind == KPNP_ANS_ACCEPT);
	TEST_ASSERT(sh_next(&gs) == KPNP_OK && gs.ev.kind == KPNP_SEV_REPLACED);
	TEST_CHECK(kpnp_conn_id_eq(gs.ev.u.replaced.old_conn, b.cid) && kpnp_conn_id_eq(gs.ev.conn, ans.conn));
	TEST_CHECK(summary_sound(gs.ev.u.replaced.summary) && gs.ev.u.replaced.summary->close_diag == 0u);
	TEST_CHECK(sh_destroy(&gs));
}

/* 4.4: a closing connection overtaken by a request with no word, on an open level: its own CLOSED, and the request
   is answered protocol 32. */
static void summary_closing_overtaken_by_p32(void)
{
	kpnp_connect_ans ans;
	sh_client a;

	srv_connected(&a);
	TEST_CHECK(kpnp_server_close(gs.s, a.cid, kpnp_close_reason_of(KPNP_CLOSE_FINISHED), "bye") == KPNP_OK);
	TEST_CHECK(sh_connect_line(&gs, &a.addr, SH_LINE_P32, NULL, &ans) == KPNP_OK && ans.kind == KPNP_ANS_P32);
	TEST_ASSERT(sh_next(&gs) == KPNP_OK && gs.ev.kind == KPNP_SEV_CLOSED && kpnp_conn_id_eq(gs.ev.conn, a.cid));
	TEST_CHECK(gs.ev.u.closed.cause == KPNP_CAUSE_CALLER && gs.ev.u.closed.reason.v == KPNP_CLOSE_FINISHED);
	TEST_CHECK(summary_sound(gs.ev.u.closed.summary) && gs.ev.u.closed.summary->close_diag == 0u);
	TEST_CHECK(sh_next(&gs) == KPNP_EMPTY);
	TEST_CHECK(sh_destroy(&gs));
}

/* kpnp/diag.h, 4.4: a connection closing for a protocol error when a fresh request overtakes it ends as that error
   says: the DIAGNOSTIC event of its code, then CLOSED (cause PROTOCOL, reason 1) whose summary names the code. */
static void summary_protocol_error_overtaken_closed(void)
{
	kpnp_connect_ans ans;
	sh_client a;

	srv_connected(&a);
	TEST_CHECK(sh_send_hello(&gs, &a) == KPNP_OK); /* a second HELLO */
	TEST_CHECK(sh_connect_line(&gs, &a.addr, SH_LINE_WORD, NULL, &ans) == KPNP_OK && ans.kind == KPNP_ANS_ACCEPT);
	TEST_ASSERT(sh_next(&gs) == KPNP_OK && gs.ev.kind == KPNP_SEV_DIAGNOSTIC);
	TEST_CHECK(kpnp_conn_id_eq(gs.ev.conn, a.cid));
	TEST_CHECK(gs.ev.u.diagnostic.diag == KPNP_DIAG_HELLO_SECOND && gs.ev.u.diagnostic.code == KPNP_E_PROTOCOL);
	TEST_ASSERT(sh_next(&gs) == KPNP_OK && gs.ev.kind == KPNP_SEV_CLOSED);
	TEST_CHECK(kpnp_conn_id_eq(gs.ev.conn, a.cid));
	TEST_CHECK(gs.ev.u.closed.cause == KPNP_CAUSE_PROTOCOL && gs.ev.u.closed.reason.v == KPNP_CLOSE_PROTOCOL);
	TEST_CHECK(summary_sound(gs.ev.u.closed.summary));
	TEST_CHECK(gs.ev.u.closed.summary->close_diag == KPNP_DIAG_HELLO_SECOND);
	TEST_CHECK(sh_next(&gs) == KPNP_EMPTY);
	TEST_CHECK(kpnp_server_cancel(gs.s, ans.conn) == KPNP_OK);
	TEST_CHECK(sh_destroy(&gs));
}

/* 4.4, REQ-XLOSS-002: a pending connection's five seconds: its diagnostic (46) and then CLOSED; the summary has the
   peer, the version, the code counted once and the instant the five seconds ended. */
static void summary_pending_timeout_46(void)
{
	const kpnp_conn_summary *m;
	kpnp_conn_stats st;
	kpnp_time_us t0;
	sh_client a;
	sh_out o;

	sh_config(&gs, 1u);
	TEST_ASSERT(sh_create(&gs, KPNP_LEVEL_OPEN) == KPNP_OK);
	gs.diags = true;
	TEST_ASSERT(sh_accept(&gs, &a, 1u, 1000u) == KPNP_OK);
	t0 = gs.now;
	sh_at(&gs, 6000000u);
	TEST_CHECK(sh_poll(&gs, a.cid, &o) == KPNP_EMPTY);
	TEST_CHECK(srv_stats(a.cid, &st) == KPNP_OK && st.diagnostics == 1u && kpnp_time_eq(st.opened, t0));
	TEST_ASSERT(sh_next(&gs) == KPNP_OK && gs.ev.kind == KPNP_SEV_DIAGNOSTIC);
	TEST_CHECK(gs.ev.u.diagnostic.diag == KPNP_DIAG_PENDING_TIMEOUT && gs.ev.u.diagnostic.code == KPNP_E_CLOSED);
	TEST_CHECK(gs.ev.u.diagnostic.has_msg_type == 0u && text_of(gs.ev.u.diagnostic.text, KPNP_DIAG_PENDING_TIMEOUT));
	TEST_ASSERT(sh_next(&gs) == KPNP_OK && gs.ev.kind == KPNP_SEV_CLOSED);
	TEST_CHECK(gs.ev.u.closed.cause == KPNP_CAUSE_TIMEOUT);
	m = gs.ev.u.closed.summary;
	TEST_ASSERT(summary_sound(m));
	TEST_CHECK(m->close_diag == KPNP_DIAG_PENDING_TIMEOUT && m->diag_counts[KPNP_DIAG_PENDING_TIMEOUT] == 1u);
	TEST_CHECK(m->stats->diagnostics == 1u && m->peer != NULL && m->peer->port == 1000u && m->version.v == 1u);
	TEST_CHECK(m->closed.v == t0.v + 5000000u);
	TEST_CHECK(sh_destroy(&gs));
}

/* 4.4, REQ-DEMUX-004: a pending connection replaced by another word from its address and port: a summary of
   zeros with no code. */
static void summary_replaced_pending(void)
{
	const kpnp_conn_summary *m;
	kpnp_connect_ans ans;
	kpnp_time_us t0;
	sh_client a;

	sh_config(&gs, 1u);
	TEST_ASSERT(sh_create(&gs, KPNP_LEVEL_OPEN) == KPNP_OK);
	gs.diags = true;
	TEST_ASSERT(sh_accept(&gs, &a, 1u, 1000u) == KPNP_OK);
	t0 = gs.now;
	TEST_CHECK(sh_connect_line(&gs, &a.addr, "connect 32 1234 5678 \"\\name\\x\" kpnp=2,1\n", NULL, &ans) ==
	           KPNP_OK);
	TEST_ASSERT(sh_next(&gs) == KPNP_OK && gs.ev.kind == KPNP_SEV_REPLACED);
	m = gs.ev.u.replaced.summary;
	TEST_ASSERT(summary_sound(m));
	TEST_CHECK(m->close_diag == 0u && m->stats->diagnostics == 0u && m->stats->datagrams_received == 0u);
	TEST_CHECK(kpnp_time_eq(m->stats->opened, t0) && m->version.v == 1u && m->peer != NULL);
	TEST_CHECK(sh_destroy(&gs));
}

/* 4.4, REQ-DEMUX-005: an active connection replaced by a fresh attempt from its address and port: the summary
   keeps its statistics, the peer and the version, with no code. */
static void summary_replaced_active(void)
{
	const kpnp_conn_summary *m;
	kpnp_connect_ans ans;
	sh_client a;

	srv_connected(&a);
	TEST_CHECK(sh_connect_line(&gs, &a.addr, SH_LINE_WORD, NULL, &ans) == KPNP_OK && ans.kind == KPNP_ANS_ACCEPT);
	TEST_ASSERT(sh_next(&gs) == KPNP_OK && gs.ev.kind == KPNP_SEV_REPLACED);
	TEST_CHECK(kpnp_conn_id_eq(gs.ev.u.replaced.old_conn, a.cid));
	m = gs.ev.u.replaced.summary;
	TEST_ASSERT(summary_sound(m));
	TEST_CHECK(m->close_diag == 0u && m->stats->datagrams_received == 1u && m->version.v == 1u);
	TEST_CHECK(m->peer != NULL && m->peer->port == 1000u && kpnp_time_eq(m->closed, gs.now));
	TEST_CHECK(sh_destroy(&gs));
}

/* 5.6, 7.6: a level the client's limits cannot hold closes with reason 2; no diagnostic code says it (the cause
   and the CLOSE's text do), so no diagnostic event comes before the CLOSED event. */
static void summary_cannot_hold_reason2_diag0(void)
{
	sh_client a;

	srv_connected(&a);
	TEST_CHECK(kpnp_server_level(gs.s, a.cid, kpnp_entity_of(2048u)) == KPNP_E_CLOSED);
	srv_close_out(&a);
	TEST_ASSERT(sh_next(&gs) == KPNP_OK && gs.ev.kind == KPNP_SEV_CLOSED);
	TEST_CHECK(gs.ev.u.closed.cause == KPNP_CAUSE_CANNOT_HOLD);
	TEST_CHECK(summary_sound(gs.ev.u.closed.summary) && gs.ev.u.closed.summary->close_diag == 0u);
	TEST_CHECK(sh_destroy(&gs));
}

/* REQ-DEMUX-003, kpnp/diag.h: a moved port is an event the first time, then at most one a second; each is counted. */
static void diag_port_moved_rate(void)
{
	kpnp_conn_stats st;
	size_t events = 0u;
	sh_client a;

	srv_connected(&a);
	TEST_CHECK(srv_empty_from(&a, 2000u) == KPNP_OK);
	TEST_CHECK(srv_empty_from(&a, 3000u) == KPNP_OK);
	sh_at(&gs, 1000000u);
	TEST_CHECK(srv_empty_from(&a, 4000u) == KPNP_OK);
	while (sh_next(&gs) == KPNP_OK) {
		if (gs.ev.kind == KPNP_SEV_DIAGNOSTIC && gs.ev.u.diagnostic.diag == KPNP_DIAG_PORT_MOVED) {
			TEST_CHECK(gs.ev.u.diagnostic.code == KPNP_OK && gs.ev.u.diagnostic.has_msg_type == 0u);
			events++;
		}
	}
	TEST_CHECK(events == 2u);
	TEST_CHECK(srv_stats(a.cid, &st) == KPNP_OK && st.diagnostics == 3u);
	TEST_CHECK(sh_destroy(&gs));
}

/* 7.1, 7.6, REQ-LEVEL-014: a level for another game directory is refused, and closes nothing, even when the
   client's limits could not hold it either: the refusal that leaves the connection as it was comes first. */
static void send_level_invalid_before_limit(void)
{
	kpnp_srv_slot *x;
	sh_client a;

	srv_connected(&a);
	TEST_CHECK(kpnp_server_level(gs.s, a.cid, kpnp_entity_of(0u)) == KPNP_OK);
	gs.level.game = "other";
	TEST_ASSERT(sh_level(&gs, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_classes_min(&gs) == KPNP_OK);
	TEST_CHECK(kpnp_server_level(gs.s, a.cid, kpnp_entity_of(2048u)) == KPNP_E_INVALID);
	x = slot_of(a.cid);
	TEST_CHECK(x != NULL);
	if (x == NULL) {
		return;
	}
	TEST_CHECK(x->state == KPNP_SLOT_ACTIVE && !kpnp_srv_ending(x));
	(void)sh_poll_all(&gs, a.cid);
	TEST_CHECK(sh_drain(&gs, KPNP_SEV_CLOSED) == 0u);
	TEST_CHECK(sh_destroy(&gs));
}

/* REQ-CLOSE-015, 5.6: the peer's CLOSE ends the connection; the summary the CLOSED event points to, and what it
   points to, stay valid through the const calls and until the next non-const call on the server. */
static void summary_peer_close(void)
{
	const kpnp_conn_summary *m;
	kpnp_conn_stats st;
	sh_client a;

	srv_connected(&a);
	TEST_CHECK(sh_send_close(&gs, &a, KPNP_CLOSE_FINISHED) == KPNP_OK);
	TEST_ASSERT(sh_next(&gs) == KPNP_OK && gs.ev.kind == KPNP_SEV_CLOSED);
	TEST_CHECK(gs.ev.u.closed.cause == KPNP_CAUSE_PEER && gs.ev.u.closed.by_peer == 1u);
	m = gs.ev.u.closed.summary;
	TEST_ASSERT(summary_sound(m));
	TEST_CHECK(srv_stats(a.cid, &st) == KPNP_E_CLOSED);
	(void)kpnp_server_wake(gs.s);
	TEST_CHECK(summary_sound(m) && m->peer->port == 1000u && m->stats->datagrams_received == 2u);
	TEST_CHECK(sh_next(&gs) == KPNP_EMPTY); /* the next non-const call: the summary is given back */
	TEST_CHECK(sh_destroy(&gs));
}

/* The extension a summary test makes active, which the server offers with a block. */
#define EXT_NAME "KP_SEA_V1"

/* c's HELLO from the client with the software "cli 1" and EXT_NAME offered. */
static kpnp_result srv_send_full_hello(sh_client *c)
{
	kpnp_ext_view e;
	uint8_t body[128];
	size_t len = 0u;
	kpnp_hello m;

	memset(&e, 0, sizeof e);
	e.size = (uint32_t)sizeof e;
	e.name_ok = 1u;
	e.name = kpnp_span_of(EXT_NAME, sizeof EXT_NAME - 1u);
	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	m.offered_count = 1u;
	m.offered[0] = kpnp_proto_ver_of(1u);
	m.present = (UINT64_C(1) << 10) | (UINT64_C(1) << 13);
	m.software = kpnp_span_of("cli 1", 5u);
	m.ext = &e;
	m.ext_count = 1u;
	if (kpnp_hello_write(&m, KPNP_FROM_CLIENT, kpnp_mspan_of(body, sizeof body), &len) != KPNP_OK) {
		return KPNP_E_INVALID;
	}
	return sh_dgram(&gs, &c->addr, sh_stream_dg(c, KPNP_MSG_HELLO, body, len));
}

/* What the CONNECTED event gave: the software and the one extension, at its block. */
static bool summary_has_peer_hello(const kpnp_conn_summary *m)
{
	return m != NULL && m->software.n == 5u && memcmp(m->software.p, "cli 1", 5u) == 0 && m->ext_count == 1u &&
	       m->ext[0].name.len == sizeof EXT_NAME - 1u && memcmp(m->ext[0].name.text, EXT_NAME, m->ext[0].name.len) == 0 &&
	       m->ext[0].base == KPNP_EXT_BASE_MIN;
}

/* 4.5, 4.7, 4.4: the summary of a connection whose peer gave its software and an extension names both, on CLOSED
   and on the REPLACED of an active connection. */
static void summary_software_ext_closed_replaced(void)
{
	kpnp_connect_ans ans;
	sh_client a;
	sh_client b;

	sh_config(&gs, 2u);
	gs.ext[0].size = (uint32_t)sizeof gs.ext[0];
	gs.ext[0].name = EXT_NAME;
	gs.ext[0].needs_block = 1u;
	gs.cfg.ext = gs.ext;
	gs.cfg.ext_count = 1u;
	TEST_ASSERT(sh_create(&gs, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_accept(&gs, &a, 1u, 1000u) == KPNP_OK && srv_send_full_hello(&a) == KPNP_OK);
	TEST_ASSERT(sh_next(&gs) == KPNP_OK && gs.ev.kind == KPNP_SEV_CONNECTED && gs.ev.u.connected.ext_count == 1u);
	TEST_ASSERT(sh_accept(&gs, &b, 2u, 2000u) == KPNP_OK && srv_send_full_hello(&b) == KPNP_OK);
	TEST_ASSERT(sh_next(&gs) == KPNP_OK && gs.ev.kind == KPNP_SEV_CONNECTED);
	TEST_CHECK(sh_send_close(&gs, &a, KPNP_CLOSE_FINISHED) == KPNP_OK);
	TEST_ASSERT(sh_next(&gs) == KPNP_OK && gs.ev.kind == KPNP_SEV_CLOSED);
	TEST_CHECK(summary_sound(gs.ev.u.closed.summary) && summary_has_peer_hello(gs.ev.u.closed.summary));
	TEST_CHECK(sh_connect_line(&gs, &b.addr, SH_LINE_WORD, NULL, &ans) == KPNP_OK && ans.kind == KPNP_ANS_ACCEPT);
	TEST_ASSERT(sh_next(&gs) == KPNP_OK && gs.ev.kind == KPNP_SEV_REPLACED);
	TEST_CHECK(summary_sound(gs.ev.u.replaced.summary) && summary_has_peer_hello(gs.ev.u.replaced.summary));
	TEST_CHECK(sh_destroy(&gs));
}

/* REQ-CLOSE-016: a protocol error in a message before the client's CLOSE in one datagram (a second HELLO) ends the
   reading there: the CLOSE is ignored, the server closes with reason 1 and sends its CLOSE. */
static void srv_error_before_close_wins(void)
{
	uint8_t framed[256];
	uint8_t body[64];
	size_t at = 0u;
	size_t len = 0u;
	size_t closes = 0u;
	size_t i;
	kpnp_hello m;
	sh_client a;
	sh_out o;
	kpnp_dg d;

	sh_config(&gs, 1u);
	TEST_ASSERT(sh_create(&gs, KPNP_LEVEL_OPEN) == KPNP_OK);
	gs.diags = true;
	TEST_ASSERT(sh_accept(&gs, &a, 1u, 1000u) == KPNP_OK);
	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	m.offered_count = 1u;
	m.offered[0] = kpnp_proto_ver_of(1u);
	TEST_ASSERT(kpnp_hello_write(&m, KPNP_FROM_CLIENT, kpnp_mspan_of(body, sizeof body), &len) == KPNP_OK);
	at += kpnp_dg_frame(framed + at, KPNP_MSG_HELLO, body, len);
	at += kpnp_dg_frame(framed + at, KPNP_MSG_HELLO, body, len);
	kpnp_dg_start(&d, a.cid.v, a.seq++);
	kpnp_dg_stream(&d, 0u, a.off, framed, at);
	kpnp_dg_close(&d, 0u, "", 0u);
	TEST_CHECK(sh_dgram(&gs, &a.addr, kpnp_dg_span(&d)) == KPNP_OK);
	for (i = 0u; i < 4u; i++) {
		while (sh_poll(&gs, a.cid, &o) == KPNP_OK) {
			closes += sh_count(&o, a.cid, KPNP_MSG_CLOSE);
		}
		sh_at(&gs, 1000000u);
	}
	TEST_CHECK(closes >= 1u);
	TEST_CHECK(sh_next(&gs) == KPNP_OK && gs.ev.kind == KPNP_SEV_CONNECTED);
	TEST_CHECK(sh_next(&gs) == KPNP_OK && gs.ev.kind == KPNP_SEV_DIAGNOSTIC &&
	           gs.ev.u.diagnostic.diag == KPNP_DIAG_HELLO_SECOND);
	TEST_ASSERT(sh_next(&gs) == KPNP_OK && gs.ev.kind == KPNP_SEV_CLOSED);
	TEST_CHECK(gs.ev.u.closed.cause == KPNP_CAUSE_PROTOCOL && gs.ev.u.closed.reason.v == KPNP_CLOSE_PROTOCOL);
	TEST_CHECK(gs.ev.u.closed.summary->close_diag == KPNP_DIAG_HELLO_SECOND);
	TEST_CHECK(sh_destroy(&gs));
}

/* The client's next datagram: n PARAM messages on stream 0. */
static kpnp_span srv_params_dg(sh_client *c, size_t n)
{
	static kpnp_dg d;
	uint8_t framed[1200];
	uint8_t body[32];
	size_t at = 0u;
	size_t i;

	for (i = 0u; i < n; i++) {
		kpnp_param m;
		size_t len = 0u;

		memset(&m, 0, sizeof m);
		m.size = (uint32_t)sizeof m;
		m.present = UINT64_C(1) << 3;
		m.rate = kpnp_rate_of(30000u + i);
		(void)kpnp_param_write(&m, KPNP_FROM_CLIENT, kpnp_mspan_of(body, sizeof body), &len);
		at += kpnp_dg_frame(framed + at, KPNP_MSG_PARAM, body, len);
	}
	kpnp_dg_start(&d, c->cid.v, c->seq++);
	kpnp_dg_stream(&d, 0u, c->off, framed, at);
	c->off += at;
	return kpnp_dg_span(&d);
}

/* 5.5, 5.6: the server's half of the closing connection whose messages wait for room: no wake in the past for its
   end; the CLOSED event follows as the caller takes the events. */
static void srv_wake_backlog_closing_not_past(void)
{
	kpnp_srv_slot *x;
	sh_client a;

	srv_connected(&a);
	TEST_CHECK(sh_dgram(&gs, &a.addr, srv_params_dg(&a, 40u)) == KPNP_OK);
	x = slot_of(a.cid);
	TEST_ASSERT(x != NULL && x->conn.backlog);
	TEST_CHECK(kpnp_server_close(gs.s, a.cid, kpnp_close_reason_of(KPNP_CLOSE_FINISHED), "bye") == KPNP_OK);
	srv_close_out(&a);
	sh_at(&gs, 2000000u);
	(void)sh_poll_all(&gs, a.cid);
	TEST_CHECK(x->state == KPNP_SLOT_ACTIVE && x->conn.backlog);
	TEST_CHECK(kpnp_time_lt(gs.now, kpnp_server_wake(gs.s)));
	TEST_CHECK(sh_drain(&gs, KPNP_SEV_CLOSED) == 1u);
	TEST_CHECK(sh_destroy(&gs));
}

/* ---- the client ---- */

static void cli_connected(void)
{
	ch_config(&gc);
	TEST_ASSERT(ch_create(&gc) == KPNP_OK);
	TEST_ASSERT(ch_connected(&gc) == KPNP_OK);
	gc.diags = true;
}

/* The next event of the client is of kind. */
static bool cli_next_is(uint32_t kind)
{
	return ch_next(&gc) == KPNP_OK && gc.ev.kind == kind;
}

/* Before the accepting answer there is no connection: KPNP_E_STATE. A close then gives a CLOSED event whose
   summary is of zeros, version 0, no peer, opened and closed the latest now; the pull gives the same until the
   event is taken, then KPNP_E_CLOSED. */
static void stats_client_before_answer_state(void)
{
	const kpnp_conn_summary *m;
	kpnp_conn_stats st;

	ch_config(&gc);
	TEST_ASSERT(ch_create(&gc) == KPNP_OK);
	TEST_CHECK(cli_stats(&st) == KPNP_E_STATE);
	TEST_ASSERT(ch_word(&gc, 100u) == KPNP_OK);
	TEST_CHECK(cli_stats(&st) == KPNP_E_STATE);
	ch_at(&gc, 3000000u);
	TEST_CHECK(ch_poll_all(&gc) == 0u); /* the client's now */
	TEST_CHECK(kpnp_client_close(gc.c, kpnp_close_reason_of(KPNP_CLOSE_FINISHED), "") == KPNP_OK);
	TEST_CHECK(cli_stats(&st) == KPNP_OK && st.datagrams_sent == 0u && st.opened.v == 3000000u && st.age.v == 0u);
	TEST_ASSERT(ch_next(&gc) == KPNP_OK && gc.ev.kind == KPNP_CEV_CLOSED);
	m = gc.ev.u.closed.summary;
	TEST_ASSERT(summary_sound(m));
	TEST_CHECK(m->version.v == 0u && m->peer == NULL && m->close_diag == 0u && m->stats->diagnostics == 0u);
	TEST_CHECK(m->closed.v == 3000000u && m->stats->opened.v == 3000000u);
	TEST_CHECK(cli_stats(&st) == KPNP_E_CLOSED);
	TEST_CHECK(ch_destroy(&gc));
}

/* An attempt that an answer ended without an event (protocol 32's) gives KPNP_E_CLOSED. */
static void stats_client_over_closed(void)
{
	kpnp_conn_stats st;

	ch_config(&gc);
	TEST_ASSERT(ch_create(&gc) == KPNP_OK);
	TEST_ASSERT(ch_word(&gc, 100u) == KPNP_OK);
	TEST_CHECK(ch_answer(&gc, KPNP_AIN_CLIENT_CONNECT, "client_connect") == KPNP_OK && gc.aout == KPNP_AOUT_P32);
	TEST_CHECK(cli_stats(&st) == KPNP_E_CLOSED);
	TEST_CHECK(ch_destroy(&gc));
}

/* 4.4, REQ-XLOSS-003: no datagram in the five seconds after the accepting answer: the diagnostic (44) and then
   CLOSED; the summary has no peer, the code counted once, and the instant the five seconds ended. */
static void summary_client_timeout_44(void)
{
	const kpnp_conn_summary *m;
	kpnp_conn_stats st;
	kpnp_time_us t0;
	sh_out o;

	ch_config(&gc);
	TEST_ASSERT(ch_create(&gc) == KPNP_OK);
	gc.diags = true;
	TEST_ASSERT(ch_accept(&gc) == KPNP_OK);
	t0 = gc.now;
	TEST_CHECK(cli_stats(&st) == KPNP_OK && kpnp_time_eq(st.opened, t0));
	ch_at(&gc, CH_S5 + 1000u);
	TEST_CHECK(ch_poll(&gc, &o) == KPNP_EMPTY);
	TEST_CHECK(cli_stats(&st) == KPNP_OK && st.diagnostics == 1u);
	TEST_ASSERT(cli_next_is(KPNP_CEV_DIAGNOSTIC));
	TEST_CHECK(gc.ev.u.diagnostic.diag == KPNP_DIAG_CONNECT_TIMEOUT && gc.ev.u.diagnostic.code == KPNP_E_CLOSED);
	TEST_CHECK(gc.ev.u.diagnostic.has_msg_type == 0u && text_of(gc.ev.u.diagnostic.text, KPNP_DIAG_CONNECT_TIMEOUT));
	TEST_ASSERT(cli_next_is(KPNP_CEV_CLOSED));
	TEST_CHECK(gc.ev.u.closed.cause == KPNP_CAUSE_TIMEOUT);
	m = gc.ev.u.closed.summary;
	TEST_ASSERT(summary_sound(m));
	TEST_CHECK(m->peer == NULL && m->version.v == 1u && m->close_diag == KPNP_DIAG_CONNECT_TIMEOUT);
	TEST_CHECK(m->diag_counts[KPNP_DIAG_CONNECT_TIMEOUT] == 1u && m->closed.v == t0.v + CH_S5);
	TEST_CHECK(cli_stats(&st) == KPNP_E_CLOSED);
	TEST_CHECK(ch_destroy(&gc));
}

/* REQ-CLOSE-002: nothing received for the idle limit: the connection is given up (21), its diagnostic just before
   CLOSED, which has reason 0. */
static void summary_idle_21(void)
{
	const kpnp_conn_summary *m;
	sh_out o;

	cli_connected();
	ch_at(&gc, 60000000u);
	TEST_CHECK(ch_poll(&gc, &o) == KPNP_EMPTY);
	TEST_ASSERT(cli_next_is(KPNP_CEV_DIAGNOSTIC));
	TEST_CHECK(gc.ev.u.diagnostic.diag == KPNP_DIAG_GIVEN_UP_SILENCE && gc.ev.u.diagnostic.code == KPNP_E_CLOSED);
	TEST_ASSERT(cli_next_is(KPNP_CEV_CLOSED));
	TEST_CHECK(gc.ev.u.closed.cause == KPNP_CAUSE_TIMEOUT && gc.ev.u.closed.reason.v == 0u);
	m = gc.ev.u.closed.summary;
	TEST_ASSERT(summary_sound(m));
	TEST_CHECK(m->close_diag == KPNP_DIAG_GIVEN_UP_SILENCE && m->peer == NULL && m->version.v == 1u);
	TEST_CHECK(ch_destroy(&gc));
}

/* kpnp/kpnp.h, KPNP_CAUSE_FAULT: memory the allocator refuses for a class closes with reason 1 for a fault of this
   side's own: its diagnostic (47) with the result it could not get past, just before CLOSED. */
static void fault_cause_and_47_client(void)
{
	const kpnp_conn_summary *m;
	kpnp_fielddef f;
	uint32_t before = 0u;

	cli_connected();
	memset(&f, 0, sizeof f);
	f.size = (uint32_t)sizeof f;
	f.name.len = 5u;
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): a counted text, its length beside it, no zero needed */
	memcpy(f.name.text, "Count", 5u);
	TEST_CHECK(ch_send_level(&gc, 1u, "main", "m1", "Level") == KPNP_OK);
	kpnp_test_alloc_fail_next(ch_alloc()); /* the level arena's first chunk */
	TEST_CHECK(ch_send_class(&gc, 1u, KPNP_KIND_PLAYER, "kp.player", &f, 1u) == KPNP_E_NOMEM);
	(void)ch_poll_all(&gc);
	ch_at(&gc, CH_S5);
	(void)ch_poll_all(&gc);
	while (ch_next(&gc) == KPNP_OK && gc.ev.kind != KPNP_CEV_CLOSED) {
		before = gc.ev.kind == KPNP_CEV_DIAGNOSTIC ? gc.ev.u.diagnostic.diag : 0u;
		if (before == KPNP_DIAG_OWN_FAULT) {
			TEST_CHECK(gc.ev.u.diagnostic.code == KPNP_E_NOMEM && gc.ev.u.diagnostic.has_msg_type == 0u);
		}
	}
	TEST_ASSERT(gc.ev.kind == KPNP_CEV_CLOSED);
	TEST_CHECK(before == KPNP_DIAG_OWN_FAULT); /* the event just before the CLOSED one */
	TEST_CHECK(gc.ev.u.closed.cause == KPNP_CAUSE_FAULT && gc.ev.u.closed.reason.v == KPNP_CLOSE_PROTOCOL);
	m = gc.ev.u.closed.summary;
	TEST_ASSERT(summary_sound(m));
	TEST_CHECK(m->close_diag == KPNP_DIAG_OWN_FAULT && m->diag_counts[KPNP_DIAG_OWN_FAULT] == 1u);
	TEST_CHECK(ch_destroy(&gc));
}

/* kpnp/kpnp.h, Cannot hold, on a client: the CLASS event with bound 0, then a diagnostic event of code
   KPNP_E_CANNOT_HOLD naming the CLASSDEF; the connection stays. */
static void cannot_hold_class_event_after_class(void)
{
	kpnp_class_bind b;
	kpnp_field_bind m;
	kpnp_fielddef f;

	ch_config(&gc);
	TEST_ASSERT(ch_create(&gc) == KPNP_OK);
	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	m.ctype = KPNP_CT_BYTES; /* a form 0 field cannot go into BYTES */
	m.name = "Count";
	m.count = 1u;
	m.capacity = 8u;
	memset(&b, 0, sizeof b);
	b.size = (uint32_t)sizeof b;
	b.kind = KPNP_KIND_PLAYER;
	b.row_size = 12u;
	b.fields = &m;
	b.field_count = 1u;
	TEST_ASSERT(kpnp_client_bind(gc.c, &b, 1u) == KPNP_OK);
	TEST_ASSERT(ch_connected(&gc) == KPNP_OK);
	gc.diags = true;
	memset(&f, 0, sizeof f);
	f.size = (uint32_t)sizeof f;
	f.name.len = 5u;
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): a counted text, its length beside it, no zero needed */
	memcpy(f.name.text, "Count", 5u);
	TEST_CHECK(ch_send_level(&gc, 1u, "main", "m1", "Level") == KPNP_OK);
	TEST_CHECK(ch_send_class(&gc, 1u, KPNP_KIND_PLAYER, "kp.player", &f, 1u) == KPNP_OK);
	TEST_CHECK(cli_next_is(KPNP_CEV_LEVEL));
	TEST_CHECK(cli_next_is(KPNP_CEV_CLASS) && gc.ev.u.cls.bound == 0u);
	TEST_ASSERT(cli_next_is(KPNP_CEV_DIAGNOSTIC));
	TEST_CHECK(gc.ev.u.diagnostic.diag == KPNP_DIAG_CANNOT_HOLD_CLASS);
	TEST_CHECK(gc.ev.u.diagnostic.code == KPNP_E_CANNOT_HOLD && gc.ev.u.diagnostic.has_msg_type == 1u);
	TEST_CHECK(gc.ev.u.diagnostic.msg_type.v == KPNP_MSG_CLASSDEF);
	TEST_CHECK(!kpnp_endpump_closing(&gc.c->conn));
	TEST_CHECK(ch_destroy(&gc));
}

/* kpnp/diag.h: a count-only code (a datagram received twice) is counted and never an event. */
static void diag_count_only_never_event(void)
{
	kpnp_conn_stats st;
	size_t n = 0u;
	kpnp_span d;
	kpnp_dg g;

	cli_connected();
	kpnp_dg_start(&g, gc.cid, gc.seq++);
	d = kpnp_dg_span(&g);
	TEST_CHECK(ch_dgram(&gc, d) == KPNP_OK);
	TEST_CHECK(ch_dgram(&gc, d) == KPNP_DISCARDED);
	while (ch_next(&gc) == KPNP_OK) {
		n += gc.ev.kind == KPNP_CEV_DIAGNOSTIC ? 1u : 0u;
	}
	TEST_CHECK(n == 0u);
	TEST_CHECK(cli_stats(&st) == KPNP_OK && st.diagnostics == 1u);
	TEST_CHECK(kpnp_delivery_diag_counts(gc.c->conn.d, NULL)[KPNP_DIAG_DUPLICATE] == 1u);
	TEST_CHECK(ch_destroy(&gc));
}

/* Counts the diagnostic events a pump hands up. */
static void count_diag(void *owner, const kpnp_ev_diag *g)
{
	size_t *n = owner;

	*n += g->diag == KPNP_DIAG_PORT_MOVED ? 1u : 0u;
}

/* kpnp/diag.h: a diagnostic that finds no room waits in delivery's queue and is handed up once there is room; it
   is counted all the while, and the connection says that diagnostics may wait. White-box: the rings are the
   test's. */
static void diag_ring_full_waits_counted(void)
{
	kpnp_endring full = {1u, 0u, 0u, 0u, 1u};
	kpnp_endring roomy = {4u, 0u, 0u, 0u, 1u};
	size_t n = 0u;

	cli_connected();
	TEST_CHECK(kpnp_delivery_note_survived(gc.c->conn.d, KPNP_DIAG_PORT_MOVED, KPNP_OK, NULL, gc.now) == KPNP_OK);
	kpnp_endpump_diags(&gc.c->conn, &full, count_diag, &n);
	TEST_CHECK(n == 0u && gc.c->conn.diag_wait);
	TEST_CHECK(kpnp_delivery_diag_counts(gc.c->conn.d, NULL)[KPNP_DIAG_PORT_MOVED] == 1u);
	kpnp_endpump_diags(&gc.c->conn, &roomy, count_diag, &n);
	TEST_CHECK(n == 1u && !gc.c->conn.diag_wait);
	TEST_CHECK(ch_destroy(&gc));
}

/* KPNP_CAUSE_FAULT: the first fault of this side's own closes the connection and names its result; a later one
   changes neither. White-box: the faults are the test's. */
static void first_fault_names_the_end(void)
{
	cli_connected();
	kpnp_endpump_fault(&gc.c->conn, KPNP_E_CLOSED, gc.now);
	TEST_CHECK(gc.c->conn.faulted && gc.c->conn.fault_code == KPNP_E_CLOSED);
	kpnp_endpump_fault(&gc.c->conn, KPNP_E_NOMEM, gc.now);
	TEST_CHECK(gc.c->conn.faulted && gc.c->conn.fault_code == KPNP_E_CLOSED);
	TEST_CHECK(kpnp_endpump_closing(&gc.c->conn));
	TEST_CHECK(ch_destroy(&gc));
}

/* The server's next datagram: n PARAM messages on stream 0. */
static kpnp_span params_dg(size_t n)
{
	static kpnp_dg d;
	uint8_t framed[1200];
	uint8_t body[32];
	size_t at = 0u;
	size_t i;

	for (i = 0u; i < n; i++) {
		kpnp_param m;
		size_t len = 0u;

		memset(&m, 0, sizeof m);
		m.size = (uint32_t)sizeof m;
		m.present = UINT64_C(1) << 3;
		m.rate = kpnp_rate_of(30000u + i);
		(void)kpnp_param_write(&m, KPNP_FROM_SERVER, kpnp_mspan_of(body, sizeof body), &len);
		at += kpnp_dg_frame(framed + at, KPNP_MSG_PARAM, body, len);
	}
	kpnp_dg_start(&d, gc.cid, gc.seq++);
	kpnp_dg_stream(&d, 0u, gc.off, framed, at);
	gc.off += at;
	return kpnp_dg_span(&d);
}

/* 5.5, 5.6: a closing connection whose messages wait for room in the ring is not woken for its end, which only
   next_event can move: wake is later than now after its five seconds; as the caller takes the events the backlog
   clears and the CLOSED event follows. */
static void wake_backlog_closing_not_past(void)
{
	cli_connected();
	TEST_CHECK(ch_dgram(&gc, params_dg(60u)) == KPNP_OK && gc.c->conn.backlog);
	TEST_CHECK(kpnp_client_close(gc.c, kpnp_close_reason_of(KPNP_CLOSE_FINISHED), "bye") == KPNP_OK);
	(void)ch_poll_all(&gc);
	ch_at(&gc, CH_S5 + 1u);
	(void)ch_poll_all(&gc);
	TEST_CHECK(kpnp_delivery_finished(gc.c->conn.d)); /* its CLOSE given, its five seconds over */
	TEST_CHECK(gc.c->conn.backlog && gc.c->state == KPNP_CLI_KPNP);
	TEST_CHECK(kpnp_time_lt(gc.now, kpnp_client_wake(gc.c)));
	TEST_CHECK(ch_drain(&gc, KPNP_CEV_CLOSED) == 1u);
	TEST_CHECK(ch_destroy(&gc));
}

/* REQ-CLOSE-016: one datagram whose stream holds the server's HELLO and a LEVEL of serial 2, then a CLOSE of
   reason 0: the protocol error ends the reading, the CLOSE is ignored, and the client closes with reason 1. */
static void cli_error_before_close_wins(void)
{
	uint8_t framed[512];
	uint8_t body[256];
	size_t at = 0u;
	size_t len = 0u;
	size_t ones = 0u;
	kpnp_hello h;
	kpnp_level lv;
	sh_out o;
	kpnp_dg d;
	size_t i;

	ch_config(&gc);
	TEST_ASSERT(ch_create(&gc) == KPNP_OK);
	gc.diags = true;
	TEST_ASSERT(ch_accept(&gc) == KPNP_OK);
	memset(&h, 0, sizeof h);
	h.size = (uint32_t)sizeof h;
	h.offered_count = 1u;
	h.offered[0] = kpnp_proto_ver_of(1u);
	TEST_ASSERT(kpnp_hello_write(&h, KPNP_FROM_SERVER, kpnp_mspan_of(body, sizeof body), &len) == KPNP_OK);
	at += kpnp_dg_frame(framed + at, KPNP_MSG_HELLO, body, len);
	memset(&lv, 0, sizeof lv);
	lv.size = (uint32_t)sizeof lv;
	lv.serial = kpnp_level_serial_of(2u); /* the first LEVEL has serial 1 */
	lv.tick_usec = 100000u;
	lv.player = kpnp_entity_of(1u);
	lv.map = kpnp_span_of("m1", 2u);
	lv.title = kpnp_span_of("Level", 5u);
	lv.game.len = 4u;
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): a counted text, its length beside it, no zero needed */
	memcpy(lv.game.text, "main", 4u);
	lv.movement.len = (uint8_t)(sizeof CH_MOVEMENT - 1u);
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): a counted text, its length beside it, no zero needed */
	memcpy(lv.movement.text, CH_MOVEMENT, sizeof CH_MOVEMENT - 1u);
	TEST_ASSERT(kpnp_level_write(&lv, kpnp_mspan_of(body, sizeof body), &len) == KPNP_OK);
	at += kpnp_dg_frame(framed + at, KPNP_MSG_LEVEL, body, len);
	kpnp_dg_start(&d, gc.cid, gc.seq++);
	kpnp_dg_stream(&d, 0u, gc.off, framed, at);
	kpnp_dg_close(&d, 0u, "", 0u);
	TEST_CHECK(ch_dgram(&gc, kpnp_dg_span(&d)) == KPNP_E_PROTOCOL);
	for (i = 0u; i < 4u; i++) {
		while (ch_poll(&gc, &o) == KPNP_OK) {
			uint64_t reason = 99u;

			ones += ch_close_reason(&o, &reason) && reason == KPNP_CLOSE_PROTOCOL ? 1u : 0u;
		}
		ch_at(&gc, 1000000u);
	}
	TEST_CHECK(ones >= 1u);
	TEST_CHECK(cli_next_is(KPNP_CEV_CONNECTED));
	TEST_CHECK(cli_next_is(KPNP_CEV_DIAGNOSTIC) && gc.ev.u.diagnostic.diag == KPNP_DIAG_LEVEL_SERIAL);
	TEST_ASSERT(cli_next_is(KPNP_CEV_CLOSED));
	TEST_CHECK(gc.ev.u.closed.cause == KPNP_CAUSE_PROTOCOL && gc.ev.u.closed.reason.v == KPNP_CLOSE_PROTOCOL);
	TEST_CHECK(gc.ev.u.closed.summary->close_diag == KPNP_DIAG_LEVEL_SERIAL);
	TEST_CHECK(ch_destroy(&gc));
}

/* ---- the level arena a budget of 0 selects ---- */

/* The longest names: 60 bytes and three digits. */
#define NAME60 "F2345678901234567890123456789012345678901234567890123456789."
#define ROW_MAX (4u * KPNP_CLASS_MAX_FIELDS)

static char g_names[KPNP_CLASS_MAX_FIELDS + 64u][64];

/* Name i: NAME60 and i in three digits. */
static const char *long_name(size_t i)
{
	char *n = g_names[i];

	memcpy(n, NAME60, sizeof NAME60 - 1u);
	n[60] = (char)('0' + (i / 100u) % 10u);
	n[61] = (char)('0' + (i / 10u) % 10u);
	n[62] = (char)('0' + i % 10u);
	n[63] = '\0';
	return n;
}

/* Every field of the largest class bound: KPNP_CLASS_MAX_FIELDS U32 members, one after the other, with the
   longest names. */
static void members_max(kpnp_field_bind *f)
{
	size_t i;

	memset(f, 0, KPNP_CLASS_MAX_FIELDS * sizeof f[0]);
	for (i = 0u; i < KPNP_CLASS_MAX_FIELDS; i++) {
		f[i].size = (uint32_t)sizeof f[i];
		f[i].ctype = KPNP_CT_U32;
		f[i].name = long_name(i);
		f[i].offset = 4u * i;
		f[i].count = 1u;
	}
}

/* 7.6: a server's default level budget holds its worst case: the most classes it is sized for, each of
   KPNP_CLASS_MAX_FIELDS bound fields with the longest names, and the table and manifest bytes besides. */
static void level_budget_default_holds_server(void)
{
	static kpnp_field_bind f[KPNP_CLASS_MAX_FIELDS];
	static kpnp_field_desc d[KPNP_CLASS_MAX_FIELDS];
	size_t held;
	size_t i;

	sh_config(&gs, 1u);
	gs.cfg.level_arena_budget = 0u;
	TEST_ASSERT(sh_create(&gs, KPNP_LEVEL_OPEN) == KPNP_OK);
	members_max(f);
	memset(d, 0, sizeof d);
	for (i = 0u; i < KPNP_CLASS_MAX_FIELDS; i++) {
		d[i].size = (uint32_t)sizeof d[i];
		d[i].bind = &f[i];
	}
	for (i = 0u; i < KPNP_ENDPUMP_SERVER_CLASSES; i++) {
		kpnp_class_desc c;

		memset(&c, 0, sizeof c);
		c.size = (uint32_t)sizeof c;
		c.id = kpnp_class_id_of((uint32_t)i + 10u);
		c.kind = KPNP_KIND_ENTITY;
		c.name = long_name(KPNP_CLASS_MAX_FIELDS + i);
		c.row_size = ROW_MAX;
		c.fields = d;
		c.field_count = KPNP_CLASS_MAX_FIELDS;
		TEST_ASSERT_(kpnp_server_classes(gs.s, &c, 1u) == KPNP_OK, "class %u", (unsigned)i);
	}
	held = kpnp_arena_held(&gs.s->level_arena);
	TEST_CHECK_(held <= KPNP_ENDPUMP_SERVER_CLASSES * KPNP_ENDPUMP_CLASS_COST, "%u bytes for %u classes",
	            (unsigned)held, (unsigned)KPNP_ENDPUMP_SERVER_CLASSES);
	TEST_CHECK(sh_destroy(&gs));
}

/* The body of a CLASSDEF of class id (kind 1, name n) with KPNP_CLASS_MAX_FIELDS fields of the longest names. */
static kpnp_span classdef_max(uint32_t id, size_t n)
{
	static kpnp_fielddef fd[KPNP_CLASS_MAX_FIELDS];
	static uint8_t body[32768];
	kpnp_classdef c;
	size_t len = 0u;
	size_t i;

	memset(fd, 0, sizeof fd);
	for (i = 0u; i < KPNP_CLASS_MAX_FIELDS; i++) {
		fd[i].size = (uint32_t)sizeof fd[i];
		fd[i].name.len = 63u;
		/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): a counted text, its length beside it, no zero needed */
		memcpy(fd[i].name.text, long_name(i), 63u);
	}
	memset(&c, 0, sizeof c);
	c.size = (uint32_t)sizeof c;
	c.id = kpnp_class_id_of(id);
	c.kind = KPNP_KIND_ENTITY;
	c.fields = fd;
	c.field_count = KPNP_CLASS_MAX_FIELDS;
	c.name.len = 63u;
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): a counted text, its length beside it, no zero needed */
	memcpy(c.name.text, long_name(n), 63u);
	(void)kpnp_classdef_write(&c, kpnp_mspan_of(body, sizeof body), &len);
	return kpnp_span_of(body, len);
}

/* 7.6: a client's default level budget holds its worst case: max_classes classes of KPNP_CLASS_MAX_FIELDS fields
   with the longest names, each bound by the caller, and the table and manifest bytes besides. White-box: the
   CLASSDEFs go to the session as delivery would hand them up, since one is larger than a played datagram. */
static void level_budget_default_holds_client(void)
{
	static kpnp_field_bind f[KPNP_CLASS_MAX_FIELDS];
	kpnp_class_bind b;
	size_t bound = 0u;
	size_t held;
	size_t i;

	ch_config(&gc);
	gc.lim.max_classes = 8u;
	gc.cfg.level_arena_budget = 0u;
	TEST_ASSERT(ch_create(&gc) == KPNP_OK);
	members_max(f);
	memset(&b, 0, sizeof b);
	b.size = (uint32_t)sizeof b;
	b.kind = KPNP_KIND_ENTITY;
	b.row_size = ROW_MAX;
	b.fields = f;
	b.field_count = KPNP_CLASS_MAX_FIELDS;
	TEST_ASSERT(kpnp_client_bind(gc.c, &b, 1u) == KPNP_OK);
	TEST_ASSERT(ch_connected(&gc) == KPNP_OK);
	TEST_ASSERT(ch_send_level(&gc, 1u, "main", "m1", "Level") == KPNP_OK);
	TEST_ASSERT(cli_next_is(KPNP_CEV_LEVEL));
	for (i = 0u; i < 8u; i++) {
		kpnp_result r = kpnp_session_recv(gc.c->conn.sess, KPNP_PLACE_S0, kpnp_msg_type_of(KPNP_MSG_CLASSDEF),
			classdef_max((uint32_t)i + 10u, KPNP_CLASS_MAX_FIELDS + i), gc.now);

		TEST_ASSERT_(r == KPNP_OK, "class %u: %d", (unsigned)i, (int)r);
		kpnp_cli_drain(gc.c);
		while (ch_next(&gc) == KPNP_OK) {
			bound += gc.ev.kind == KPNP_CEV_CLASS && gc.ev.u.cls.bound == 1u ? 1u : 0u;
		}
	}
	TEST_CHECK(bound == 8u && !kpnp_endpump_closing(&gc.c->conn));
	held = kpnp_arena_held(&gc.c->level_arena);
	TEST_CHECK_(held <= 8u * KPNP_ENDPUMP_CLASS_COST, "%u bytes for 8 classes and a level", (unsigned)held);
	TEST_CHECK(ch_destroy(&gc));
}

TEST_LIST = {
	{"stats_pending_opened_age", stats_pending_opened_age},
	{"stats_live_match_delivery_session", stats_live_match_delivery_session},
	{"stats_ended_frozen_then_closed", stats_ended_frozen_then_closed},
	{"summary_caller_close", summary_caller_close},
	{"summary_protocol_close_diag", summary_protocol_close_diag},
	{"summary_closing_overtaken_closed", summary_closing_overtaken_closed},
	{"summary_closing_overtaken_by_p32", summary_closing_overtaken_by_p32},
	{"summary_protocol_error_overtaken_closed", summary_protocol_error_overtaken_closed},
	{"summary_pending_timeout_46", summary_pending_timeout_46},
	{"summary_replaced_pending", summary_replaced_pending},
	{"summary_replaced_active", summary_replaced_active},
	{"summary_cannot_hold_reason2_diag0", summary_cannot_hold_reason2_diag0},
	{"diag_port_moved_rate", diag_port_moved_rate},
	{"send_level_invalid_before_limit", send_level_invalid_before_limit},
	{"summary_peer_close", summary_peer_close},
	{"summary_software_ext_closed_replaced", summary_software_ext_closed_replaced},
	{"srv_error_before_close_wins", srv_error_before_close_wins},
	{"srv_wake_backlog_closing_not_past", srv_wake_backlog_closing_not_past},
	{"stats_client_before_answer_state", stats_client_before_answer_state},
	{"stats_client_over_closed", stats_client_over_closed},
	{"summary_client_timeout_44", summary_client_timeout_44},
	{"summary_idle_21", summary_idle_21},
	{"fault_cause_and_47_client", fault_cause_and_47_client},
	{"cannot_hold_class_event_after_class", cannot_hold_class_event_after_class},
	{"diag_count_only_never_event", diag_count_only_never_event},
	{"diag_ring_full_waits_counted", diag_ring_full_waits_counted},
	{"first_fault_names_the_end", first_fault_names_the_end},
	{"wake_backlog_closing_not_past", wake_backlog_closing_not_past},
	{"cli_error_before_close_wins", cli_error_before_close_wins},
	{"level_budget_default_holds_server", level_budget_default_holds_server},
	{"level_budget_default_holds_client", level_budget_default_holds_client},
	{NULL, NULL}
};
