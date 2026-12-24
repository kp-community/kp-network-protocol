/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.client_pair: a real client and a real server joined in memory (4.8, KPNP_AF_LOCAL): the connect exchange,
   the datagrams both ways, CONNECTED on both sides, a level signed on and entered, PARAM both ways, a console
   command and the user information, a close from either side, a close in the client's first datagram, the word
   left out against an open and a closed level, and a client whose datagrams are all lost. */

#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "client_harness.h"
#include "endpoint/kpnp_client_impl.h"
#include "endpoint/kpnp_server_impl.h"
#include "server_harness.h"

/* The request the client's engine sends: the four bytes of all ones and a protocol 32 connect line. */
static const char request_p32[] = "\xff\xff\xff\xff" "connect 32 1234 5678 \"\\name\\x\"\n";

#define STEP_US UINT64_C(10000)

/* Both sides, the server's address of the client, and what each side's events gave. */
typedef struct pair {
	sh s;
	ch c;
	kpnp_addr from;
	kpnp_conn_id cid;
	size_t sev[16];
	size_t cev[24];
	size_t bound;               /* the client's CLASS events with a binding that holds the class */
	uint64_t ready;             /* the serial of the client's last READY */
	kpnp_ev_closed s_closed;    /* the server's CLOSED event (its text not kept) */
	kpnp_ev_closed c_closed;
	uint8_t command[64];        /* the COMMAND's text */
	size_t command_n;
	bool lose_client;           /* the client's datagrams never arrive */
} pair;

static pair p;

/* A request of n bytes (at least that of request_p32): the user information string padded with 'x'. */
static size_t request_of(size_t n, uint8_t *out)
{
	size_t base = sizeof request_p32 - 1u;
	size_t pad = n > base ? n - base : 0u;

	memcpy(out, request_p32, base - 3u); /* up to the x */
	memset(out + base - 3u, 'x', pad + 1u);
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): packet bytes, the closing quote and line feed */
	memcpy(out + base - 2u + pad, "\"\n", 2u);
	return base + pad;
}

/* Both sides created, the server's level begun with flags. */
static void pair_open(uint64_t level_flags)
{
	memset(&p, 0, sizeof p);
	sh_config(&p.s, 1u);
	TEST_ASSERT(sh_create(&p.s, level_flags) == KPNP_OK);
	ch_config(&p.c);
	TEST_ASSERT(ch_create(&p.c) == KPNP_OK);
	memset(&p.from, 0, sizeof p.from);
	p.from.size = (uint32_t)sizeof p.from;
	p.from.family = KPNP_AF_LOCAL;
	p.from.port = 27901u;
}

/* The connect exchange for a request of request_n bytes: the word asked for and inserted before the line feed,
   the server's answer, and that answer given to the client as its engine reads it. */
static kpnp_result pair_connect(size_t request_n)
{
	uint8_t req[600];
	uint8_t sent[640];
	kpnp_connect_req q;
	kpnp_connect_ans ans;
	char line[KPNP_ANSWER_TEXT_MAX + 16u];
	size_t n = request_of(request_n, req);
	size_t m = n;
	kpnp_result r = ch_word(&p.c, n);

	if (r != KPNP_OK) {
		return r;
	}
	memcpy(sent, req, n);
	if (p.c.word.len != 0u) {
		sent[n - 1u] = (uint8_t)' ';
		memcpy(sent + n, p.c.word.text, p.c.word.len);
		sent[n + p.c.word.len] = (uint8_t)'\n';
		m = n + 1u + p.c.word.len;
	}
	memset(&q, 0, sizeof q);
	q.size = (uint32_t)sizeof q;
	q.request = kpnp_span_of(sent, m);
	q.from = &p.from;
	memset(&ans, 0, sizeof ans);
	ans.size = (uint32_t)sizeof ans;
	r = kpnp_server_connect(p.s.s, &q, p.s.now, &ans);
	if (r != KPNP_OK) {
		return r;
	}
	if (ans.kind == KPNP_ANS_REFUSE) {
		return ch_answer(&p.c, KPNP_AIN_PRINT, ans.text);
	}
	if (ans.kind == KPNP_ANS_SILENT) {
		return KPNP_EMPTY;
	}
	p.cid = ans.conn;
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): the next copy adds the tokens and the zero */
	memcpy(line, "client_connect", 14u);
	memcpy(line + 14u, ans.text, (size_t)ans.len + 1u); /* ACCEPT: the tokens; P32: nothing */
	return ch_answer(&p.c, KPNP_AIN_CLIENT_CONNECT, line);
}

static void take_events(void)
{
	while (sh_next(&p.s) == KPNP_OK) {
		p.sev[p.s.ev.kind < 16u ? p.s.ev.kind : 0u]++;
		if (p.s.ev.kind == KPNP_SEV_CLOSED) {
			p.s_closed = p.s.ev.u.closed;
			p.s_closed.text = kpnp_span_of(NULL, 0u);
		} else if (p.s.ev.kind == KPNP_SEV_COMMAND && p.s.ev.u.command.text.n < sizeof p.command) {
			p.command_n = p.s.ev.u.command.text.n;
			memcpy(p.command, p.s.ev.u.command.text.p, p.command_n);
		}
	}
	while (ch_next(&p.c) == KPNP_OK) {
		p.cev[p.c.ev.kind < 24u ? p.c.ev.kind : 0u]++;
		if (p.c.ev.kind == KPNP_CEV_CLOSED) {
			p.c_closed = p.c.ev.u.closed;
			p.c_closed.text = kpnp_span_of(NULL, 0u);
		} else if (p.c.ev.kind == KPNP_CEV_CLASS) {
			p.bound += p.c.ev.u.cls.bound;
		} else if (p.c.ev.kind == KPNP_CEV_READY) {
			p.ready = p.c.ev.u.ready.serial.v;
		}
	}
}

/* rounds steps of STEP_US: every datagram each side has is given to the other, then the events are taken. */
static void pump(size_t rounds)
{
	size_t k;

	for (k = 0u; k < rounds; k++) {
		sh_out o;

		while (ch_poll(&p.c, &o) == KPNP_OK) {
			if (!p.lose_client) {
				(void)sh_dgram(&p.s, &p.from, kpnp_span_of(o.b, o.n));
			}
		}
		while (sh_poll(&p.s, p.cid, &o) == KPNP_OK) {
			(void)ch_dgram(&p.c, kpnp_span_of(o.b, o.n));
		}
		take_events();
		ch_at(&p.c, STEP_US);
		sh_at(&p.s, STEP_US);
	}
}

static bool pair_close(void)
{
	bool c = ch_destroy(&p.c);

	return sh_destroy(&p.s) && c;
}

/* One field, "Count" in a U32 at offset 0 of a 4-byte row: the server's and the client's binding of it. */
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

/* The server declares "kp.player" (1, kind 2) and "kp.input" (2, kind 4), each with the field "Count". */
static kpnp_result server_classes(void)
{
	static kpnp_field_bind f;
	static kpnp_field_desc d[2];
	kpnp_class_desc c[2];
	size_t i;

	f = count_bind();
	memset(d, 0, sizeof d);
	memset(c, 0, sizeof c);
	for (i = 0u; i < 2u; i++) {
		d[i].size = (uint32_t)sizeof d[i];
		d[i].bind = &f;
		c[i].size = (uint32_t)sizeof c[i];
		c[i].id = kpnp_class_id_of((uint32_t)i + 1u);
		c[i].row_size = 4u;
		c[i].fields = &d[i];
		c[i].field_count = 1u;
	}
	c[0].kind = KPNP_KIND_PLAYER;
	c[0].name = "kp.player";
	c[1].kind = KPNP_KIND_INPUT;
	c[1].name = "kp.input";
	return kpnp_server_classes(p.s.s, c, 2u);
}

/* The client binds both classes in one call: "kp.player" by name, kind 4 for any name, each with "Count". */
static kpnp_result client_binds(void)
{
	kpnp_field_bind f[2];
	kpnp_class_bind b[2];
	size_t i;

	memset(b, 0, sizeof b);
	for (i = 0u; i < 2u; i++) {
		f[i] = count_bind();
		b[i].size = (uint32_t)sizeof b[i];
		b[i].row_size = 4u;
		b[i].fields = &f[i];
		b[i].field_count = 1u;
	}
	b[0].kind = KPNP_KIND_PLAYER;
	b[0].class_name = "kp.player";
	b[1].kind = KPNP_KIND_INPUT;
	return kpnp_client_bind(p.c.c, b, 2u);
}

/* Whether the client's binding holds field 0 of class id. */
static bool field0_bound(uint32_t id)
{
	kpnp_field_info info;

	memset(&info, 0, sizeof info);
	info.size = (uint32_t)sizeof info;
	return kpnp_client_class_field(p.c.c, kpnp_class_id_of(id), 0u, &info) == KPNP_OK && info.bound == 1u;
}

/* The whole exchange up to the client's close. */
static void pair_full(void)
{
	kpnp_param_change pc;

	pair_open(KPNP_LEVEL_OPEN);
	TEST_ASSERT(server_classes() == KPNP_OK && client_binds() == KPNP_OK);
	TEST_ASSERT(pair_connect(sizeof request_p32 - 1u) == KPNP_OK && p.c.aout == KPNP_AOUT_KPNP);
	TEST_CHECK(p.c.c->cid.v == p.cid.v);
	pump(10u);
	TEST_CHECK(p.sev[KPNP_SEV_CONNECTED] == 1u && p.cev[KPNP_CEV_CONNECTED] == 1u);
	/* 7.1, 11.1: the level sent, its classes held by the client's bindings, READY read and ENTER sent */
	TEST_CHECK(kpnp_server_level(p.s.s, p.cid, kpnp_entity_of(1u)) == KPNP_OK);
	pump(10u);
	TEST_CHECK(p.cev[KPNP_CEV_LEVEL] == 1u && p.cev[KPNP_CEV_CLASS] == 2u && p.bound == 2u);
	TEST_CHECK(p.cev[KPNP_CEV_READY] == 1u && p.ready == 1u);
	TEST_CHECK(field0_bound(1u) && field0_bound(2u)); /* each binding's own element */
	TEST_CHECK(kpnp_client_enter(p.c.c, kpnp_level_serial_of(1u)) == KPNP_OK);
	pump(10u);
	TEST_CHECK(p.sev[KPNP_SEV_ENTER] == 1u);
	memset(&pc, 0, sizeof pc);
	pc.size = (uint32_t)sizeof pc;
	pc.has_rate = 1u;
	pc.rate = kpnp_rate_of(40000u);
	TEST_CHECK(kpnp_client_param(p.c.c, &pc) == KPNP_OK);
	pc.rate = kpnp_rate_of(45000u);
	TEST_CHECK(kpnp_server_param(p.s.s, p.cid, &pc) == KPNP_OK);
	TEST_CHECK(kpnp_client_console(p.c.c, "say hi") == KPNP_OK);
	TEST_CHECK(kpnp_client_userinfo(p.c.c, "\\name\\y") == KPNP_OK);
	pump(150u); /* past the server's hold of a COMMAND */
	TEST_CHECK(p.sev[KPNP_SEV_PARAM] == 1u && p.cev[KPNP_CEV_PARAM] == 1u);
	TEST_CHECK(p.sev[KPNP_SEV_COMMAND] == 1u && p.command_n == 6u && memcmp(p.command, "say hi", 6u) == 0);
	TEST_CHECK(p.sev[KPNP_SEV_USERINFO] == 1u);
	TEST_CHECK(kpnp_client_close(p.c.c, kpnp_close_reason_of(KPNP_CLOSE_FINISHED), "bye") == KPNP_OK);
	pump(100u);
	TEST_CHECK(p.sev[KPNP_SEV_CLOSED] == 1u && p.s_closed.cause == KPNP_CAUSE_PEER);
	TEST_CHECK(p.s_closed.reason.v == KPNP_CLOSE_FINISHED);
	TEST_CHECK(p.cev[KPNP_CEV_CLOSED] == 1u && p.c_closed.cause == KPNP_CAUSE_CALLER);
	TEST_CHECK(p.c.c->state == KPNP_CLI_OVER || ch_next(&p.c) == KPNP_E_CLOSED);
	TEST_CHECK(pair_close());
}

/* REQ-CLOSE-004: the server's reason 6 reaches the client as it is. */
static void pair_server_close_reason6(void)
{
	pair_open(KPNP_LEVEL_OPEN);
	TEST_ASSERT(pair_connect(sizeof request_p32 - 1u) == KPNP_OK && p.c.aout == KPNP_AOUT_KPNP);
	pump(10u);
	TEST_ASSERT(p.cev[KPNP_CEV_CONNECTED] == 1u);
	TEST_CHECK(kpnp_server_close(p.s.s, p.cid, kpnp_close_reason_of(KPNP_CLOSE_RESTART), "restart") == KPNP_OK);
	pump(100u);
	TEST_CHECK(p.cev[KPNP_CEV_CLOSED] == 1u && p.c_closed.reason.v == KPNP_CLOSE_RESTART);
	TEST_CHECK(p.c_closed.cause == KPNP_CAUSE_PEER && p.c_closed.by_peer == 1u);
	TEST_CHECK(p.sev[KPNP_SEV_CLOSED] == 1u && p.s_closed.cause == KPNP_CAUSE_CALLER);
	TEST_CHECK(pair_close());
}

/* REQ-CLOSE-015: a client that closes before its first datagram sends only the CLOSE, and the server acts on it in
   that first datagram: its connection ends, never connected. */
static void pair_close_first_datagram(void)
{
	pair_open(KPNP_LEVEL_OPEN);
	TEST_ASSERT(pair_connect(sizeof request_p32 - 1u) == KPNP_OK && p.c.aout == KPNP_AOUT_KPNP);
	TEST_CHECK(kpnp_client_close(p.c.c, kpnp_close_reason_of(KPNP_CLOSE_FINISHED), "") == KPNP_OK);
	pump(100u);
	TEST_CHECK(p.sev[KPNP_SEV_CONNECTED] == 0u && p.sev[KPNP_SEV_CLOSED] == 1u);
	TEST_CHECK(p.s_closed.cause == KPNP_CAUSE_PEER && p.s_closed.reason.v == KPNP_CLOSE_FINISHED);
	TEST_CHECK(p.cev[KPNP_CEV_CONNECTED] == 0u && p.cev[KPNP_CEV_CLOSED] == 1u);
	TEST_CHECK(pair_close());
}

/* REQ-CONNECT-004, REQ-FALLBACK-001: a request with no room for the word, to a server whose level is open: protocol
   32's answer, and the attempt is the engine's. */
static void pair_p32_word_omitted_open_level(void)
{
	pair_open(KPNP_LEVEL_OPEN);
	TEST_ASSERT(pair_connect(540u) == KPNP_OK);
	TEST_CHECK(p.c.word.len == 0u && p.c.aout == KPNP_AOUT_P32);
	TEST_CHECK(p.s.s->n_pending == 0u && sh_drain(&p.s, 0u) == 0u);
	TEST_CHECK(ch_next(&p.c) == KPNP_E_CLOSED);
	TEST_CHECK(pair_close());
}

/* REQ-FALLBACK-018: the same request to a server whose level is closed: its refusal stops the attempt, though it
   lists the version the client implements. The pair is given an IPv4 address here: a request with no word from
   KPNP_AF_LOCAL is answered protocol 32 on any level (4.8). */
static void pair_refusal_word_omitted_closed_level(void)
{
	pair_open(0u);
	p.from = sh_addr(1u, 27901u);
	TEST_ASSERT(pair_connect(540u) == KPNP_OK);
	TEST_CHECK(p.c.word.len == 0u && p.c.aout == KPNP_AOUT_STOP);
	TEST_CHECK(ch_next(&p.c) == KPNP_E_CLOSED);
	TEST_CHECK(pair_close());
}

/* REQ-XLOSS-003: every datagram of the client lost: the server's pending connection and the client both end five
   seconds after the answer, the client with no CLOSE. */
static void pair_all_client_datagrams_lost(void)
{
	pair_open(KPNP_LEVEL_OPEN);
	TEST_ASSERT(pair_connect(sizeof request_p32 - 1u) == KPNP_OK && p.c.aout == KPNP_AOUT_KPNP);
	p.lose_client = true;
	pump(499u);
	TEST_CHECK(p.cev[KPNP_CEV_CLOSED] == 0u && p.sev[KPNP_SEV_CLOSED] == 0u);
	pump(2u);
	TEST_CHECK(p.cev[KPNP_CEV_CLOSED] == 1u && p.c_closed.cause == KPNP_CAUSE_TIMEOUT);
	TEST_CHECK(p.sev[KPNP_SEV_CLOSED] == 1u && p.s_closed.cause == KPNP_CAUSE_TIMEOUT);
	TEST_CHECK(p.sev[KPNP_SEV_CONNECTED] == 0u && p.cev[KPNP_CEV_CONNECTED] == 0u);
	TEST_CHECK(pair_close());
}

TEST_LIST = {
	{"pair_full", pair_full},
	{"pair_server_close_reason6", pair_server_close_reason6},
	{"pair_close_first_datagram", pair_close_first_datagram},
	{"pair_p32_word_omitted_open_level", pair_p32_word_omitted_open_level},
	{"pair_refusal_word_omitted_closed_level", pair_refusal_word_omitted_closed_level},
	{"pair_all_client_datagrams_lost", pair_all_client_datagrams_lost},
	{NULL, NULL}
};
