/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The fuzz target of the server endpoint (kpnp/kpnp.h): a live kpnp_server over the counting allocator and a
   seeded random port, driven by fuzzed connect requests, cancels, closes, datagrams from several addresses (clients
   played by hand, and bytes as they come), levels, PARAM, polls, the passing of time and wakes.

   Input layout:
     byte 0: config (bits 0..1: max_connections 1 to 4; bits 2..3: max_pending, the default or 1 to 3; bit 4: the
                     level is open; bit 5: the events are taken after every operation, not only when asked; bit 6:
                     the quarantine is the least the configuration allows)
     byte 1: the seed of the random port
     rest:   operations, one byte each with its arguments after it.

   The model the server is judged against is a table of the connections its answers gave, the events taken for
   them and the time; of the server's own state it reads only the event ring's counters. Checked after every
   call:
     - 5.2: a datagram that begins with FF FF FF FF is KPNP_NOT_MINE. A datagram from the address and port of a
       connection known open less than five seconds ago (its answer, a datagram or a call it took; no other
       request from there since), or of one whose closed event put it in quarantine less than five seconds ago,
       or that carries the identifier of such a connection from its network address, is never KPNP_NOT_MINE
       (tests 2 to 4). One that no live or quarantined connection of its network address can match by address
       and port (or a port it may have moved to) or by identifier is (test 5): a second player behind one NAT,
       from another port, is protocol 32's (REQ-COMPAT-003);
     - 4.2, 4.4, 5.6: an accepted identifier is not zero, and not one of a connection that is live or ended less
       than five seconds ago; a request with the word of version 1 is accepted, one without is answered as
       protocol 32 on an open level and refused on a closed one (never with the tokens, REQ-ANSWER-003); the same
       word again from a pending connection's address gets the same answer (REQ-XLOSS-001); a connection no
       datagram could reach ends five seconds after its last answer (REQ-XLOSS-002); KPNP_E_RANDOM and
       KPNP_E_LIMIT leave the answer untouched;
     - one ending event (CLOSED or REPLACED) per identifier, only for a live one; every event names a live
       connection, and the events after CONNECTED a connected one; every ending summary is there, with
       diag_code_count kpnp_diag_count() + 1, a zero entry 0, its counts summing to stats->diagnostics, its
       close_diag counted, the peer's network address, and a closed time between the accepting answer and now;
     - a call that names a dead identifier is KPNP_E_CLOSED (or KPNP_E_INVALID for its arguments); cancel works
       only on a connection that never gave CONNECTED; a datagram polled carries its connection's identifier and
       goes to its network address;
     - after every connection has been polled to KPNP_EMPTY and every event taken, kpnp_server_wake is later than
       now; the event ring never holds more than its capacity; KPNP_E_NOMEM and KPNP_E_RANDOM only when the
       allocator or the random port was made to fail;
     - 12.3: no KPNP_SEV_FILE_NEED is ever given (no manifest is given here, so no request can name an entry), and
       a well-formed FILEREQ for a connection that is open, has said HELLO and been sent no level is discarded: the
       connection is still open after it;
     - an ending event is always delivered: at the end of the run, with time moved on to each wake and everything
       polled and taken, every connection still live has ended with its CLOSED or REPLACED event within 120
       seconds, and while one is live the wake is never "never";
     - destroy leaves no block allocated and no misuse of the allocator. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define FUZZ_TARGET "fuzz_server"
#include "base/kpnp_count.h"
#include "endpoint/kpnp_server_impl.h"
#include "fuzz_check.h"
#include "fuzz_delivery_oracle.h"
#include "kpnp/codec/control.h"
#include "kpnp/codec/payload.h"
#include "kpnp/kpnp.h"
#include "kpnp_test_alloc.h"
#include "kpnp_test_dgram.h"
#include "kpnp_test_random.h"
#include "kpnp_test_wake_oracle.h"

#define MAX_INPUT 4096u
#define MAX_OPS 160u
#define N_ADDRS 16u     /* 4 network addresses of 4 ports; requests come from the first 3 */
#define N_REQ_ADDRS 12u
#define N_CONNS 48u
#define HOLD UINT64_C(5000000)
#define T0 UINT64_C(1000000)
#define POLL_MAX 64u
#define DG_BUF 2048u
/* The end of a run: how long and how many wakes a live connection may take to end. 5.6's thirty seconds of silence
   and its five of CLOSE repeats, with room to spare. */
#define RUN_OUT_US UINT64_C(120000000)
#define RUN_OUT_ROUNDS 4096u

enum { M_LIVE = 1, M_ENDED = 2, M_CANCELLED = 3 };

/* A connection an accepting answer gave, as the model knows it. */
typedef struct mconn {
	uint32_t cid;
	uint32_t addr;         /* the address index it was accepted from */
	uint32_t state;        /* M_* */
	uint64_t opened;       /* its first accepting answer */
	uint64_t t_acc;        /* its latest accepting answer */
	uint64_t alive;        /* the latest time a call showed it open: an answer, a datagram or a call it took */
	uint64_t gen;          /* the address's request count at that answer */
	uint64_t quar_end;     /* ended or cancelled: when its quarantine ends at the latest */
	bool port_too;         /* ended by a closed event: the quarantine holds its address and port */
	bool moved;            /* a datagram with its identifier came from another port of its network address */
	bool connected;        /* its CONNECTED event was taken */
	bool hello;            /* its client sent a HELLO */
	bool touched;          /* a datagram that could be its was sent: from its address, or with its identifier */
	bool closed;           /* kpnp_server_close took it */
	bool level_sent;       /* kpnp_server_level took it */
	uint16_t seq;          /* the hand-played client's next sequence and stream 0 offset */
	uint64_t off;
} mconn;

typedef struct world {
	kpnp_limits lim;
	kpnp_level_desc level;
	kpnp_server_config cfg;
	kpnp_server *s;
	uint64_t now;
	uint64_t last;         /* the latest now a call gave the server: a call without one acts then */
	bool have_level;
	bool level_open;
	bool auto_events;
	bool alloc_armed;      /* the allocator was told to fail its next call */
	size_t alloc_failed;   /* its count of failed calls then */
	bool poll_capped;      /* a poll of the latest round stopped at POLL_MAX with more to give */
	bool random_armed;     /* the random port was told to fail its next call */
	mconn conn[N_CONNS];
	size_t n_conn;
	uint64_t gen[N_ADDRS];  /* connect requests from each address */
	kpnp_server_event ev;
} world;

static world g;
static kpnp_test_alloc g_alloc;
static kpnp_test_random g_rnd;
static kpnp_dg g_dg;
static uint8_t g_buf[DG_BUF];
static uint8_t g_req[600];

static const uint64_t g_dts[] = {
	0u, 1u, 1000u, 10000u, 100000u, 250000u, 500000u, 999999u,
	1000000u, 2000000u, 3000000u, 4999999u, 5000000u, 5000001u, 6000000u, 10000000u,
};
static const uint64_t g_msg_types[] = {
	KPNP_MSG_PARAM, KPNP_MSG_COMMAND, KPNP_MSG_USERINFO, KPNP_MSG_ENTER, KPNP_MSG_CEVENT, KPNP_MSG_FILEREQ,
	KPNP_MSG_LEVEL, KPNP_MSG_HELLO, KPNP_MSG_INPUT, 63u, 64u, 200u,
};
/* The request lines after FF FF FF FF: with the word of version 1 (two of them), the word of version 2 only,
   no word, a word off the grammar, a request too short to answer. */
static const char *const g_lines[] = {
	"connect 32 1234 5678 \"\\name\\x\" kpnp=1\n",
	"connect 32 1234 9999 \"\\name\\y\" kpnp=1\n",
	"connect 32 1234 5678 \"\\name\\x\" kpnp=2\n",
	"connect 32 1234 5678 \"\\name\\x\"\n",
	"connect 32 1234 5678 \"\\name\\x\" kpnp=x\n",
	"conn",
};
enum { LINE_V1 = 0, LINE_V1B = 1, LINE_V2 = 2, LINE_NONE = 3, LINE_BAD = 4 };

/* ---- addresses ---- */

static kpnp_addr addr_of(uint32_t i)
{
	kpnp_addr a;

	memset(&a, 0, sizeof a);
	a.size = (uint32_t)sizeof a;
	a.family = KPNP_AF_IPV4;
	a.ip[0] = 10u;
	a.ip[3] = (uint8_t)(1u + i / 4u);
	a.port = (uint16_t)(27901u + i % 4u);
	return a;
}

static uint32_t net_of(uint32_t i)
{
	return i / 4u;
}

/* ---- the model ---- */

static mconn *by_cid(uint32_t cid)
{
	size_t i;

	for (i = g.n_conn; i > 0u; i--) {
		if (g.conn[i - 1u].cid == cid) {
			return &g.conn[i - 1u];
		}
	}
	return NULL;
}

/* Connection k of the table, or the newest one its number was given to since. */
static mconn *conn_at(uint8_t k)
{
	return g.n_conn == 0u ? NULL : by_cid(g.conn[k % g.n_conn].cid);
}

static bool live(const mconn *c)
{
	return c != NULL && c->state == M_LIVE;
}

/* Whether a datagram from address a carrying (when shaped) identifier cid must belong to the server: tests 2 to 4
   claim it whatever has happened since, by the rules in the file's comment. */
static bool must_be_mine(uint32_t a, bool shaped, uint32_t cid)
{
	size_t i;

	for (i = 0u; i < g.n_conn; i++) {
		const mconn *c = &g.conn[i];
		/* open at alive, so any end is at or after it, and its quarantine lasts five seconds from there */
		bool fresh = g.now < c->alive + HOLD;
		bool quar = c->state != M_LIVE && g.now < c->quar_end;

		if (c->addr == a && !c->moved && g.gen[a] == c->gen &&
		    (fresh || (quar && (c->port_too || c->state == M_CANCELLED)))) {
			return true;
		}
		if (shaped && c->cid == cid && net_of(c->addr) == net_of(a) && (fresh || quar)) {
			return true;
		}
	}
	return false;
}

/* Whether such a datagram must be protocol 32's (test 5): no live or quarantined connection of its network
   address can match it, by its address and port (or a port it may have moved to) or by the identifier it
   carries. A second player behind one NAT, from another port, is protocol 32's (REQ-COMPAT-003). */
static bool must_be_p32(uint32_t a, bool shaped, uint32_t cid)
{
	size_t i;

	for (i = 0u; i < g.n_conn; i++) {
		const mconn *c = &g.conn[i];

		if (net_of(c->addr) == net_of(a) && (c->state == M_LIVE || g.now < c->quar_end) &&
		    (c->addr == a || c->moved || (shaped && c->cid == cid))) {
			return false;
		}
	}
	return true;
}

/* The connection a datagram from a reached when the server took it (KPNP_OK): the one live connection of its
   network address that tests 2 and 3 could match, by its address and port (or a port it may have moved to) or by
   identifier; NULL when the model cannot tell which. */
static mconn *reached(uint32_t a, bool shaped, uint32_t cid)
{
	mconn *found = NULL;
	size_t i;

	for (i = 0u; i < g.n_conn; i++) {
		mconn *c = &g.conn[i];

		if (live(c) && net_of(c->addr) == net_of(a) &&
		    (c->addr == a || c->moved || (shaped && c->cid == cid))) {
			if (found != NULL) {
				return NULL;
			}
			found = c;
		}
	}
	return found;
}

/* Every connection a datagram from a could reach. */
static void touch(uint32_t a, bool shaped, uint32_t cid)
{
	size_t i;

	for (i = 0u; i < g.n_conn; i++) {
		if (g.conn[i].addr == a || (shaped && g.conn[i].cid == cid)) {
			g.conn[i].touched = true;
		}
	}
}

/* ---- events ---- */

static void check_summary(const kpnp_conn_summary *m, const mconn *c)
{
	kpnp_addr a = addr_of(c->addr);
	uint64_t sum = 0u;
	size_t i;

	CHECK(m != NULL && m->stats != NULL && m->diag_counts != NULL);
	CHECK(m->diag_code_count == (size_t)kpnp_diag_count() + 1u && m->diag_counts[0] == 0u);
	for (i = 1u; i < m->diag_code_count; i++) {
		sum += m->diag_counts[i];
	}
	CHECK(m->stats->diagnostics == sum);
	CHECK(m->close_diag == 0u || (m->close_diag < m->diag_code_count && m->diag_counts[m->close_diag] >= 1u));
	CHECK(m->peer != NULL && m->peer->family == a.family && memcmp(m->peer->ip, a.ip, sizeof a.ip) == 0);
	CHECK(m->closed.v >= c->opened && m->closed.v <= g.now);
}

/* The connection's end: one per identifier, of a live connection. */
static mconn *ended(kpnp_conn_id id, const kpnp_conn_summary *m, bool port_too)
{
	mconn *c = by_cid(id.v);

	CHECK(live(c));
	check_summary(m, c);
	c->state = M_ENDED;
	c->port_too = port_too;
	c->quar_end = m->closed.v + HOLD;
	return c;
}

static void on_event(const kpnp_server_event *e)
{
	mconn *c;

	CHECK(e->kind >= KPNP_SEV_CONNECTED && e->kind <= KPNP_SEV_DIAGNOSTIC);
	CHECK(e->kind != KPNP_SEV_FILE_NEED); /* 12.3: no manifest is given, so no request can ask for a file */
	if (e->kind == KPNP_SEV_CLOSED) {
		(void)ended(e->conn, e->u.closed.summary, true);
		CHECK(e->u.closed.cause >= KPNP_CAUSE_PEER && e->u.closed.cause <= KPNP_CAUSE_FAULT);
		CHECK(e->u.closed.by_peer == (e->u.closed.cause == KPNP_CAUSE_PEER ? 1u : 0u));
		return;
	}
	if (e->kind == KPNP_SEV_REPLACED) {
		c = ended(e->u.replaced.old_conn, e->u.replaced.summary, false);
		if (e->conn.v != 0u) {
			const mconn *n = by_cid(e->conn.v);

			/* the request came from the old connection's address and port, which test 3 may have moved; the new
			   connection may have been cancelled since, but its own end comes after this event */
			CHECK(n != NULL && n != c && n->state != M_ENDED);
			CHECK(n->addr == c->addr || (c->moved && net_of(n->addr) == net_of(c->addr)));
		}
		return;
	}
	c = by_cid(e->conn.v);
	if (e->kind == KPNP_SEV_DIAGNOSTIC && e->conn.v == 0u) {
		return;
	}
	CHECK(live(c));
	if (e->kind == KPNP_SEV_CONNECTED) {
		CHECK(!c->connected);
		c->connected = true;
	} else if (e->kind != KPNP_SEV_DIAGNOSTIC) {
		CHECK(c->connected);
	}
}

static void take_events(void)
{
	kpnp_result r;

	for (;;) {
		memset(&g.ev, 0, sizeof g.ev);
		g.ev.size = (uint32_t)sizeof g.ev;
		r = kpnp_server_next_event(g.s, &g.ev);
		if (r != KPNP_OK) {
			break;
		}
		on_event(&g.ev);
	}
	CHECK(r == KPNP_EMPTY);
}

/* ---- the server's side of a call ---- */

/* What every call shares: the ring within its capacity, and the events taken when the run says so. */
static void after(void)
{
	CHECK(g.s->ring.n <= g.s->ring.cap && g.s->ring.msgs <= g.s->ring.n);
	if (g.auto_events) {
		take_events();
	}
}

/* Results that a failure of a port explains: only after the port was made to fail. */
static void port_results(kpnp_result r)
{
	CHECK(r != KPNP_E_NOMEM || g.alloc_armed);
	CHECK(r != KPNP_E_RANDOM || g.random_armed);
	g.alloc_armed = g.alloc_armed && g_alloc.failed == g.alloc_failed;
	g.random_armed = g.random_armed && g_rnd.fail_at != 0u && g_rnd.calls < g_rnd.fail_at;
}

/* 5.2 test 3's shape: at least 7 bytes, bit 6 of the first one and bit 7 zero; the identifier in bytes 1 to 4. */
static bool shaped_cid(kpnp_span d, uint32_t *cid)
{
	if (d.n < 7u || (d.p[0] & 0xC0u) != 0x40u) {
		return false;
	}
	*cid = (uint32_t)d.p[1] | (uint32_t)d.p[2] << 8 | (uint32_t)d.p[3] << 16 | (uint32_t)d.p[4] << 24;
	return true;
}

static bool p32_packet(kpnp_span d)
{
	return d.n >= 4u && d.p[0] == 0xFFu && d.p[1] == 0xFFu && d.p[2] == 0xFFu && d.p[3] == 0xFFu;
}

static void dgram(uint32_t a, kpnp_span d)
{
	kpnp_addr from = addr_of(a);
	bool ff = p32_packet(d);
	uint32_t cid = 0u;
	bool shaped = shaped_cid(d, &cid);
	mconn *c = shaped ? by_cid(cid) : NULL;
	bool mine;
	bool p32;
	kpnp_result r;

	if (c != NULL && net_of(c->addr) == net_of(a) && c->addr != a) {
		c->moved = true; /* 5.2 test 3 may move its port here */
	}
	/* judged before the call: what the call's own expiry ends was matched until now */
	mine = !ff && must_be_mine(a, shaped, cid);
	p32 = ff || must_be_p32(a, shaped, cid);
	if (!ff) {
		touch(a, shaped, cid);
	}
	g.last = g.now;
	r = kpnp_server_datagram(g.s, &from, d, kpnp_time_of(g.now));
	CHECK(r == KPNP_OK || r == KPNP_NOT_MINE || r == KPNP_DISCARDED || r == KPNP_E_NOMEM);
	CHECK(!mine || r != KPNP_NOT_MINE);
	CHECK(!p32 || r == KPNP_NOT_MINE);
	c = r == KPNP_OK ? reached(a, shaped, cid) : NULL;
	if (c != NULL) {
		c->alive = g.now;
	}
	port_results(r);
	after();
}

/* The hand-played client of c: a datagram of its identifier with one framed message of type and body on stream
   0, from address a. */
static void client_msg(mconn *c, uint32_t a, uint64_t type, const uint8_t *body, size_t n)
{
	uint8_t framed[600];
	size_t len;

	if (n > 512u) {
		return;
	}
	len = kpnp_dg_frame(framed, type, body, n);
	kpnp_dg_start(&g_dg, c->cid, c->seq++);
	kpnp_dg_stream(&g_dg, 0u, c->off, framed, len);
	c->off += len;
	dgram(a, kpnp_dg_span(&g_dg));
}

/* ---- the operations ---- */

/* Whether kind is the answer 4.3 gives a request of line variant v: the word of version 1 is accepted; no word,
   a word off the grammar (REQ-CONNECT-007) or no common version is protocol 32 on an open level and a refusal
   (or silence, when not even a refusal fits) on a closed one. Fuzzed lines are not judged. */
static bool answer_ok(size_t v, uint32_t kind)
{
	if (v == LINE_V1 || v == LINE_V1B) {
		return kind == KPNP_ANS_ACCEPT;
	}
	if (v == LINE_V2 || v == LINE_NONE || v == LINE_BAD) {
		return g.level_open ? kind == KPNP_ANS_P32 : (kind == KPNP_ANS_REFUSE || kind == KPNP_ANS_SILENT);
	}
	return true;
}

static void accepted(uint32_t a, uint32_t cid)
{
	mconn *c = by_cid(cid);
	size_t i;

	CHECK(cid != 0u);
	if (live(c) && c->addr == a) {
		c->t_acc = g.now; /* REQ-XLOSS-001: the same attempt, the same answer */
		c->alive = g.now;
		c->gen = g.gen[a];
		return;
	}
	/* 5.6: not the number of a live connection, nor of one ended less than five seconds ago */
	for (i = 0u; i < g.n_conn; i++) {
		CHECK(g.conn[i].cid != cid || (g.conn[i].state != M_LIVE && g.now >= g.conn[i].quar_end));
	}
	if (g.n_conn >= N_CONNS) {
		return;
	}
	c = &g.conn[g.n_conn++];
	memset(c, 0, sizeof *c);
	c->cid = cid;
	c->addr = a;
	c->state = M_LIVE;
	c->opened = g.now;
	c->t_acc = g.now;
	c->alive = g.now;
	c->gen = g.gen[a];
}

/* What a connect request's result r and answer say, for a request of line variant line from address a; bad: it
   did not begin with the four bytes of all ones. */
/* REQ-XLOSS-001: the pending connection of address a that a request with the same word must get the same answer
   for: no datagram could have reached it, no other request came from a since, it was not closed, and its five
   seconds are not over. */
static const mconn *pending_of(uint32_t a, size_t line)
{
	size_t i;

	if (line != LINE_V1 && line != LINE_V1B) {
		return NULL;
	}
	for (i = 0u; i < g.n_conn; i++) {
		const mconn *c = &g.conn[i];

		if (live(c) && c->addr == a && !c->touched && !c->closed && g.gen[a] == c->gen &&
		    g.now < c->t_acc + HOLD) {
			return c;
		}
	}
	return NULL;
}

static void connect_result(kpnp_result r, const kpnp_connect_ans *ans, bool bad, size_t line, uint32_t a)
{
	if (bad) {
		CHECK(r == KPNP_E_INVALID);
	} else if (!g.have_level) {
		CHECK(r == KPNP_E_STATE);
	} else if (r != KPNP_OK) {
		CHECK(r == KPNP_E_RANDOM || r == KPNP_E_LIMIT);
		CHECK(ans->kind == 0u && ans->conn.v == 0u); /* untouched */
	} else {
		CHECK(ans->kind >= KPNP_ANS_P32 && ans->kind <= KPNP_ANS_SILENT);
		CHECK(answer_ok(line, ans->kind));
		if (ans->kind == KPNP_ANS_ACCEPT) {
			accepted(a, ans->conn.v);
		}
	}
}

static void op_connect(fz_cursor *cur, uint8_t op)
{
	uint8_t a = 0u;
	uint8_t v = 0u;
	size_t n;
	size_t line;
	kpnp_addr from;
	kpnp_connect_req q;
	kpnp_connect_ans ans;
	const mconn *same;
	kpnp_result r;

	if (!fz_cur_u8(cur, &a) || !fz_cur_u8(cur, &v) || g.n_conn >= N_CONNS) {
		return;
	}
	a %= N_REQ_ADDRS;
	from = addr_of(a);
	line = (size_t)v % (COUNT_OF(g_lines) + 1u);
	memset(g_req, 0xFF, 4u);
	if (line < COUNT_OF(g_lines)) {
		n = strlen(g_lines[line]);
		/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): packet bytes, no zero after the line */
		memcpy(g_req + 4u, g_lines[line], n);
	} else { /* fuzzed bytes after the four of all ones */
		n = (size_t)(v >> 3) <= cur->n - cur->at ? (size_t)(v >> 3) : cur->n - cur->at;
		/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): packet bytes from the input */
		memcpy(g_req + 4u, cur->p + cur->at, n);
		cur->at += n;
	}
	if ((op & 0x10u) != 0u) {
		g_req[0] = 0x7Fu; /* not a connectionless packet: refused */
	}
	memset(&q, 0, sizeof q);
	q.size = (uint32_t)sizeof q;
	q.request = kpnp_span_of(g_req, n + 4u);
	q.from = &from;
	q.refusal_text = (op & 0x20u) != 0u ? "go away" : NULL;
	memset(&ans, 0, sizeof ans);
	ans.size = (uint32_t)sizeof ans;
	same = (op & 0x10u) != 0u ? NULL : pending_of(a, line);
	g.gen[a]++;
	g.last = (op & 0x10u) != 0u ? g.last : g.now; /* a refused request takes no time */
	r = kpnp_server_connect(g.s, &q, kpnp_time_of(g.now), &ans);
	port_results(r);
	CHECK(same == NULL || (r == KPNP_OK && ans.kind == KPNP_ANS_ACCEPT && ans.conn.v == same->cid));
	connect_result(r, &ans, (op & 0x10u) != 0u, line, a);
	after();
}

/* The client's HELLO (offered 1) for connection k, from its address or (bit 4) another port of it. */
static void op_hello(fz_cursor *cur, uint8_t op)
{
	uint8_t k = 0u;
	uint8_t body[64];
	size_t len = 0u;
	kpnp_hello m;
	mconn *c;

	if (!fz_cur_u8(cur, &k) || (c = conn_at(k)) == NULL) {
		return;
	}
	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	m.offered_count = 1u;
	m.offered[0] = kpnp_proto_ver_of(1u);
	CHECK(kpnp_hello_write(&m, KPNP_FROM_CLIENT, kpnp_mspan_of(body, sizeof body), &len) == KPNP_OK);
	c->hello = true;
	client_msg(c, (op & 0x10u) != 0u ? (c->addr & ~3u) | ((c->addr + 1u) & 3u) : c->addr, KPNP_MSG_HELLO, body,
		len);
}

/* 12.3, bit 4 of op_message's op: a well-formed FILEREQ of fuzzed serial, entry and offset. Before the connection is
   sent a level the server discards it, whatever it names: the connection stays open. */
static void op_filereq(fz_cursor *cur, mconn *c)
{
	uint8_t v[3] = {0u, 0u, 0u};
	uint8_t body[KPNP_FILES_REQ_MAX];
	size_t len = 0u;
	kpnp_filereq m;
	kpnp_conn_id id = kpnp_conn_id_of(c->cid);
	bool early = c->connected && c->hello && !c->level_sent && !c->closed && live(c);
	size_t i;

	for (i = 0u; i < 3u; i++) {
		(void)fz_cur_u8(cur, &v[i]);
	}
	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	m.serial = kpnp_level_serial_of(v[0]);
	m.entry = v[1];
	m.offset = kpnp_file_off_of(v[2]);
	CHECK(kpnp_filereq_write(&m, kpnp_mspan_of(body, sizeof body), &len) == KPNP_OK);
	early = early && kpnp_srv_find(g.s, id) != NULL && !kpnp_srv_ending(kpnp_srv_find(g.s, id)); /* open now */
	client_msg(c, c->addr, KPNP_MSG_FILEREQ, body, len);
	if (early) {
		const kpnp_srv_slot *x = kpnp_srv_find(g.s, id);

		CHECK(x != NULL && !kpnp_srv_ending(x));
	}
}

/* A message of a fuzzed body for connection k; with bit 4 of op, a well-formed FILEREQ. */
static void op_message(fz_cursor *cur, uint8_t op)
{
	uint8_t k = 0u;
	uint8_t t = 0u;
	uint8_t n = 0u;
	size_t len;
	mconn *c;

	if (!fz_cur_u8(cur, &k) || !fz_cur_u8(cur, &t) || !fz_cur_u8(cur, &n) || (c = conn_at(k)) == NULL) {
		return;
	}
	if ((op & 0x10u) != 0u) {
		op_filereq(cur, c);
		return;
	}
	len = n <= cur->n - cur->at ? n : cur->n - cur->at;
	client_msg(c, c->addr, g_msg_types[t % COUNT_OF(g_msg_types)], cur->p + cur->at, len);
	cur->at += len;
}

/* Bytes as they come from address a; bit 4: with the shape and identifier of connection k written over the first
   five. */
static void op_raw(fz_cursor *cur, uint8_t op)
{
	uint8_t a = 0u;
	uint8_t k = 0u;
	uint8_t n = 0u;
	size_t len;
	mconn *c;

	if (!fz_cur_u8(cur, &a) || !fz_cur_u8(cur, &k) || !fz_cur_u8(cur, &n)) {
		return;
	}
	len = n <= cur->n - cur->at ? n : cur->n - cur->at;
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): datagram bytes from the input */
	memcpy(g_buf, cur->p + cur->at, len);
	cur->at += len;
	memset(g_buf + len, 0, 8u); /* what a short datagram is padded with below */
	c = conn_at(k);
	if ((op & 0x10u) != 0u && c != NULL) {
		len = len < 7u ? 7u : len;
		g_buf[0] = (uint8_t)(0x40u | (g_buf[0] & 0x3Fu));
		g_buf[1] = (uint8_t)c->cid;
		g_buf[2] = (uint8_t)(c->cid >> 8);
		g_buf[3] = (uint8_t)(c->cid >> 16);
		g_buf[4] = (uint8_t)(c->cid >> 24);
	}
	if ((op & 0x20u) != 0u) {
		len = len < 4u ? 4u : len;
		memset(g_buf, 0xFF, 4u); /* a connectionless packet of protocol 32 */
	}
	dgram(a % N_ADDRS, kpnp_span_of(g_buf, len));
}

/* A CLOSE from connection k's client with a fuzzed reason. */
static void op_peer_close(fz_cursor *cur, uint8_t op)
{
	uint8_t k = 0u;
	uint8_t why = 0u;
	mconn *c;

	(void)op;
	if (!fz_cur_u8(cur, &k) || !fz_cur_u8(cur, &why) || (c = conn_at(k)) == NULL) {
		return;
	}
	kpnp_dg_start(&g_dg, c->cid, c->seq++);
	kpnp_dg_close(&g_dg, why, "bye", 3u);
	dgram(c->addr, kpnp_dg_span(&g_dg));
}

/* 4.2: cancel of connection c. */
static kpnp_result cancel(mconn *c)
{
	kpnp_result r = kpnp_server_cancel(g.s, kpnp_conn_id_of(c->cid));

	/* only a connection that never received a datagram; the model cannot see the promotion, so it holds cancel
	   to before the CONNECTED event is taken (the unit tests judge the rest) */
	CHECK(r != KPNP_OK || (live(c) && !c->connected));
	if (r == KPNP_OK) {
		c->state = M_CANCELLED;
		c->quar_end = g.last + HOLD; /* cancel takes no now: it acts at the latest */
	}
	return r;
}

/* close (1), level (2) or PARAM (3) of connection id, with the value v. */
static kpnp_result call_on(kpnp_conn_id id, uint32_t what, uint8_t v)
{
	kpnp_param_change p;

	if (what == 1u) {
		return kpnp_server_close(g.s, id, kpnp_close_reason_of(v % 12u), (v & 0x80u) != 0u ? "closing" : "");
	}
	if (what == 2u) {
		return kpnp_server_level(g.s, id, kpnp_entity_of(v));
	}
	memset(&p, 0, sizeof p);
	p.size = (uint32_t)sizeof p;
	p.has_rate = 1u;
	p.rate = kpnp_rate_of((uint64_t)v * 1000u);
	return kpnp_server_param(g.s, id, &p);
}

/* A call that names connection k: cancel (0), close (1), level (2), PARAM (3). */
static void op_call(fz_cursor *cur, uint8_t op)
{
	uint8_t k = 0u;
	uint8_t v = 0u;
	mconn *c;
	kpnp_conn_id id;
	kpnp_result r;
	uint32_t what = (uint32_t)(op >> 4) & 3u;
	bool was_live;

	if (!fz_cur_u8(cur, &k) || !fz_cur_u8(cur, &v) || (c = conn_at(k)) == NULL) {
		return;
	}
	id = kpnp_conn_id_of(c->cid);
	was_live = live(c);
	r = what == 0u ? cancel(c) : call_on(id, what, v);
	CHECK(r != KPNP_OK || what <= 1u || c->hello); /* level and PARAM only after CONNECTED, which needs a HELLO */
	port_results(r);
	CHECK(was_live || r == KPNP_E_CLOSED || r == KPNP_E_INVALID);
	if (r == KPNP_OK && what != 0u) {
		c->level_sent = c->level_sent || what == 2u;
		c->alive = g.last; /* it took the call, at the latest now */
		c->closed = c->closed || what == 1u;
	}
	after();
}

/* 7.5: a table of the current level, of fuzzed number and entries, and an entry of it set: before READY or after a
   connection has the level, which a server may do at any time during a level. */
static void table_call(fz_cursor *cur)
{
	kpnp_table_desc t;
	uint8_t v = 0u;
	kpnp_result r;

	if (!fz_cur_u8(cur, &v)) {
		return;
	}
	memset(&t, 0, sizeof t);
	t.size = (uint32_t)sizeof t;
	t.id = kpnp_table_id_of((uint32_t)(v % 8u));
	t.entries = 1u + (v >> 3);
	t.length = 8u;
	t.name = "TST_fuzz";
	r = kpnp_server_tables(g.s, &t, 1u);
	port_results(r);
	CHECK(r == KPNP_OK || r == KPNP_E_INVALID || r == KPNP_E_STATE || r == KPNP_E_NOMEM || r == KPNP_E_LIMIT);
	CHECK(r != KPNP_OK || (g.have_level && v % 8u != 0u));
	if (r == KPNP_OK) {
		r = kpnp_server_table_set(g.s, t.id, kpnp_table_ix_of(0u), kpnp_span_of("x", 1u));
		port_results(r);
		CHECK(r == KPNP_OK || r == KPNP_E_NOMEM || r == KPNP_E_LIMIT);
	}
	after();
}

/* A new level, open or closed, with the classes READY needs, one of them, or none; with bits 5 to 7 all set, a table
   of the current level instead (table_call). */
static void op_level_begin(fz_cursor *cur, uint8_t op)
{
	kpnp_class_desc c[2];
	size_t n = (size_t)(op >> 5) % 3u;
	kpnp_result r;

	if ((op >> 5) == 7u) {
		table_call(cur);
		return;
	}
	g.level.flags = (op & 0x10u) != 0u ? KPNP_LEVEL_OPEN : 0u;
	r = kpnp_server_level_begin(g.s, &g.level);
	port_results(r);
	CHECK(r == KPNP_OK || r == KPNP_E_NOMEM);
	if (r == KPNP_OK) {
		g.have_level = true;
		g.level_open = (op & 0x10u) != 0u;
	}
	memset(c, 0, sizeof c);
	c[0].size = c[1].size = (uint32_t)sizeof c[0];
	c[0].id = kpnp_class_id_of(1u);
	c[0].kind = KPNP_KIND_PLAYER;
	c[0].name = "kp.player";
	c[1].id = kpnp_class_id_of(2u);
	c[1].kind = KPNP_KIND_INPUT;
	c[1].name = "kp.input";
	if (n > 0u && g.have_level) {
		r = kpnp_server_classes(g.s, n == 1u ? &c[1] : c, n == 1u ? 1u : 2u);
		port_results(r);
	}
	after();
}

/* Every datagram of connection k (or of all, bit 4) until KPNP_EMPTY. */
static void poll_conn(mconn *c)
{
	kpnp_outgoing o;
	kpnp_addr to;
	kpnp_result r = KPNP_OK;
	size_t i;

	for (i = 0u; i < POLL_MAX && r == KPNP_OK; i++) {
		memset(&o, 0, sizeof o);
		o.size = (uint32_t)sizeof o;
		o.buf = kpnp_mspan_of(g_buf, sizeof g_buf);
		memset(&to, 0, sizeof to);
		to.size = (uint32_t)sizeof to;
		g.last = g.now;
		r = kpnp_server_poll(g.s, kpnp_conn_id_of(c->cid), kpnp_time_of(g.now), &o, &to);
		CHECK(r == KPNP_OK || r == KPNP_EMPTY || r == KPNP_E_CLOSED);
		CHECK(live(c) || r == KPNP_E_CLOSED);
		if (r == KPNP_OK) {
			kpnp_addr a = addr_of(c->addr);

			CHECK(o.len >= 7u && o.len <= sizeof g_buf && (g_buf[0] & 0xC0u) == 0x40u);
			CHECK(((uint32_t)g_buf[1] | (uint32_t)g_buf[2] << 8 | (uint32_t)g_buf[3] << 16 |
				(uint32_t)g_buf[4] << 24) == c->cid);
			CHECK(to.family == a.family && memcmp(to.ip, a.ip, sizeof a.ip) == 0);
		}
		after();
	}
	g.poll_capped = g.poll_capped || r == KPNP_OK;
}

static void poll_all(void)
{
	size_t i;

	for (i = 0u; i < g.n_conn; i++) {
		if (live(&g.conn[i])) {
			poll_conn(&g.conn[i]);
		}
	}
}

static void op_poll(fz_cursor *cur, uint8_t op)
{
	uint8_t k = 0u;
	mconn *c;

	if ((op & 0x10u) != 0u) {
		poll_all();
		return;
	}
	if (fz_cur_u8(cur, &k) && (c = conn_at(k)) != NULL) {
		poll_conn(c);
	}
}

static void op_time(fz_cursor *cur, uint8_t op)
{
	(void)cur;
	g.now += g_dts[op >> 4];
}

static void op_events(fz_cursor *cur, uint8_t op)
{
	(void)cur;
	(void)op;
	take_events();
}

/* REQ-XLOSS-002: once everything is polled and taken, a connection that no datagram could have reached ended five
   seconds after its last answer. */
static void no_silent_pending(void)
{
	size_t i;

	for (i = 0u; i < g.n_conn; i++) {
		const mconn *c = &g.conn[i];

		CHECK(!live(c) || c->touched || g.now < c->t_acc + HOLD);
	}
}

/* The server's wake time and due list against a scan of every connection (kpnp_test_wake_oracle.h), at the server's
   time. */
static void check_wake(const kpnp_server *s, kpnp_time_us now)
{
	char why[160];
	bool same = kto_compare(s, now, why, sizeof why);

	if (!same) {
		(void)fprintf(stderr, "%s\n", why);
	}
	CHECK(same);
}

/* The comparison runs after every operation when the first byte's bit 7 is set (wake_each), else where an operation
   settles the server, as a loop that asks for its wake. */
static bool wake_each;

/* 5.5, 5.6: every connection polled and every event taken, twice (the events taken may have let a backlog through):
   the wake is later than now, unless a poll stopped at POLL_MAX. Returns the wake. */
static uint64_t settle(void)
{
	uint64_t w;

	poll_all();
	take_events();
	g.poll_capped = false;
	poll_all();
	take_events();
	check_wake(g.s, kpnp_time_of(g.now));
	w = kpnp_server_wake(g.s).v;
	CHECK(w > g.now || g.poll_capped);
	return w;
}

/* The wake after settle; bit 4 moves time to it (when it is within ten seconds). */
static void op_wake(fz_cursor *cur, uint8_t op)
{
	uint64_t w;

	(void)cur;
	w = settle();
	no_silent_pending();
	if ((op & 0x10u) != 0u && w != KPNP_TIME_NEVER && w - g.now <= 2u * HOLD) {
		g.now = w;
	}
}

/* The ports made to fail at their next call: the allocator (bit 4 clear) or the random port. */
static void op_fail(fz_cursor *cur, uint8_t op)
{
	(void)cur;
	if ((op & 0x10u) == 0u) {
		kpnp_test_alloc_fail_next(&g_alloc);
		g.alloc_failed = g_alloc.failed;
		g.alloc_armed = true;
	} else {
		g_rnd.fail_at = g_rnd.calls + 1u;
		g.random_armed = true;
	}
}

/* The statistics of connection k: a dead identifier is KPNP_E_CLOSED. */
static void op_stats(fz_cursor *cur, uint8_t op)
{
	uint8_t k = 0u;
	kpnp_conn_stats st;
	kpnp_result r;
	mconn *c;

	(void)op;
	if (!fz_cur_u8(cur, &k) || (c = conn_at(k)) == NULL) {
		return;
	}
	memset(&st, 0, sizeof st);
	st.size = (uint32_t)sizeof st;
	r = kpnp_server_conn_stats(g.s, kpnp_conn_id_of(c->cid), &st);
	CHECK(r == KPNP_OK || r == KPNP_E_CLOSED);
	CHECK(live(c) || r == KPNP_E_CLOSED);
	CHECK(r != KPNP_OK || st.opened.v >= c->opened);
}

typedef void (*op_fn)(fz_cursor *cur, uint8_t op);

static const op_fn g_ops[16] = {
	op_connect, op_connect, op_hello, op_message, op_raw, op_peer_close, op_call, op_call,
	op_level_begin, op_poll, op_time, op_events, op_wake, op_fail, op_stats, op_hello,
};

/* ---- one run ---- */

static void init_run(uint8_t cfg, uint8_t seed)
{
	memset(&g, 0, sizeof g);
	kpnp_test_alloc_init(&g_alloc, 0u, 0u);
	kpnp_test_random_init(&g_rnd, seed, 0u);
	g.now = T0;
	g.auto_events = (cfg & 0x20u) != 0u;
	g.lim.size = (uint32_t)sizeof g.lim;
	g.lim.mtu = 1200u;
	g.lim.rate = kpnp_rate_of(1000000u);
	g.lim.window = 16384u;
	g.lim.max_message = 16384u;
	g.lim.max_table_bytes = 65536u;
	g.lim.max_manifest = 4096u;
	g.lim.ack_delay = kpnp_dur_of_ms(25u);
	g.cfg.size = (uint32_t)sizeof g.cfg;
	g.cfg.limits = &g.lim;
	g.cfg.alloc = &g_alloc.port;
	g.cfg.random = &g_rnd.port;
	g.cfg.max_connections = 1u + (cfg & 3u);
	g.cfg.max_pending = (cfg >> 2) & 3u;
	g.cfg.quarantine = (cfg & 0x40u) != 0u
		? g.cfg.max_connections + (g.cfg.max_pending != 0u ? g.cfg.max_pending : g.cfg.max_connections) : 0u;
	g.cfg.software = "fuzz 1";
	g.level.size = (uint32_t)sizeof g.level;
	g.level.tick_len = kpnp_dur_of(100000u);
	g.level.game = "main";
	g.level.map = "m1";
	g.level.title = "Level";
	g.level.movement = "kp.pmove";
	CHECK(kpnp_server_create(&g.cfg, &g.s) == KPNP_OK);
	op_level_begin(NULL, (uint8_t)(0x40u | (cfg & 0x10u)));
}

static bool any_live(void)
{
	size_t i;

	for (i = 0u; i < g.n_conn; i++) {
		if (live(&g.conn[i])) {
			return true;
		}
	}
	return false;
}

/* An ending event is always delivered: time moves on to each wake, with every connection polled and every event
   taken, until no connection of the model is live; within RUN_OUT_US and RUN_OUT_ROUNDS every one has ended with
   its event. */
static void run_out(void)
{
	uint64_t until = g.now + RUN_OUT_US;
	uint32_t round;
	uint64_t w;

	for (round = 0u; round < RUN_OUT_ROUNDS && g.now <= until; round++) {
		w = settle();
		if (!any_live()) {
			return;
		}
		CHECK(w != KPNP_TIME_NEVER);
		g.now = w > g.now ? w : g.now + 1u;
	}
	CHECK(!any_live());
}

static void end_run(void)
{
	char what[160];

	take_events();
	run_out();
	kpnp_server_destroy(g.s);
	g.s = NULL;
	if (!kpnp_test_alloc_clean(&g_alloc)) {
		kpnp_test_alloc_describe(&g_alloc, what, sizeof what);
		(void)fprintf(stderr, "%s\n", what);
	}
	CHECK(kpnp_test_alloc_clean(&g_alloc));
	(void)kpnp_test_alloc_drain(&g_alloc);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	fz_cursor cur;
	uint8_t op;
	uint32_t ops = 0u;

	if (size < 2u || size > MAX_INPUT) {
		return 0;
	}
	cur.p = data;
	cur.n = size;
	cur.at = 2u;
	init_run(data[0], data[1]);
	wake_each = (data[0] & 0x80u) != 0u;
	while (ops < MAX_OPS && fz_cur_u8(&cur, &op)) {
		ops++;
		g_ops[op & 0x0Fu](&cur, op);
		if (wake_each) {
			check_wake(g.s, kpnp_time_of(g.now));
		}
	}
	end_run();
	return 0;
}
