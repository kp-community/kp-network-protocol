/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.endpoint_sweep: a real server and a real client joined in memory (4.8, KPNP_AF_LOCAL) through their whole
   life: create, bindings, the connect exchange, sign-on, a level change and a close. The allocation sweep fails
   each call of the allocator both share in turn; the random sweep fails each draw of the server's random port and
   goes on with the same server; the client takes no draw at all; and the allocator is called only at create, at a
   connection's first datagram (the server), and for bindings and levels. */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "client_harness.h"
#include "kpnp_test_sweep.h"
#include "server_harness.h"

#define STEP_US UINT64_C(10000)

/* The request line the client's engine sends, before the word; the word and a line feed follow it. */
static const char request_line[] = "\xff\xff\xff\xff" "connect 32 1234 5678 \"\\name\\x\"";

/* Both sides, the server's address of the client, what each side's events gave, and the first result of a pump
   that is not one a working pair gives. */
typedef struct pair {
	sh s;
	ch c;
	kpnp_addr from;
	kpnp_conn_id cid;
	size_t sev[16];
	size_t cev[24];
	uint64_t ready;            /* the serial of the client's last READY */
	kpnp_result first;
} pair;

static pair p;

static void note(kpnp_result r)
{
	if (p.first == KPNP_OK && r != KPNP_OK && r != KPNP_DISCARDED && r != KPNP_EMPTY) {
		p.first = r;
	}
}

static void take_events(void)
{
	kpnp_result r;

	while ((r = sh_next(&p.s)) == KPNP_OK) {
		p.sev[p.s.ev.kind < 16u ? p.s.ev.kind : 0u]++;
	}
	note(r);
	while ((r = ch_next(&p.c)) == KPNP_OK) {
		p.cev[p.c.ev.kind < 24u ? p.c.ev.kind : 0u]++;
		if (p.c.ev.kind == KPNP_CEV_READY) {
			p.ready = p.c.ev.u.ready.serial.v;
		}
	}
	if (r != KPNP_E_CLOSED) {
		note(r);
	}
}

/* rounds steps of STEP_US: every datagram each side has goes to the other, then the events are taken. */
static void pump(size_t rounds)
{
	size_t k;

	for (k = 0u; k < rounds && p.first == KPNP_OK; k++) {
		sh_out o;
		kpnp_result r;

		while ((r = ch_poll(&p.c, &o)) == KPNP_OK) {
			note(sh_dgram(&p.s, &p.from, kpnp_span_of(o.b, o.n)));
		}
		note(r == KPNP_E_CLOSED ? KPNP_OK : r);
		while ((r = sh_poll(&p.s, p.cid, &o)) == KPNP_OK) {
			kpnp_result d = ch_dgram(&p.c, kpnp_span_of(o.b, o.n));

			note(d == KPNP_E_CLOSED ? KPNP_OK : d); /* the client's attempt is over */
		}
		note(r == KPNP_E_CLOSED ? KPNP_OK : r);
		take_events();
		ch_at(&p.c, STEP_US);
		sh_at(&p.s, STEP_US);
	}
}

/* Both sides created on the ports given, the server's level begun with its classes, the client's bindings made. */
static kpnp_result pair_open(const kpnp_allocator *a_srv, const kpnp_allocator *a_cli, const kpnp_random *r_srv)
{
	kpnp_result r;

	memset(&p, 0, sizeof p);
	sh_config(&p.s, 1u);
	p.s.cfg.alloc = a_srv;
	p.s.cfg.random = r_srv;
	ch_config(&p.c);
	p.c.cfg.alloc = a_cli;
	p.from.size = (uint32_t)sizeof p.from;
	p.from.family = KPNP_AF_LOCAL;
	p.from.port = 27901u;
	r = kpnp_server_create(&p.s.cfg, &p.s.s);
	if (r == KPNP_OK) {
		r = sh_level(&p.s, KPNP_LEVEL_OPEN);
	}
	if (r == KPNP_OK) {
		r = sh_classes_min(&p.s);
	}
	if (r == KPNP_OK) {
		r = kpnp_client_create(&p.c.cfg, &p.c.c);
	}
	return r == KPNP_OK ? ch_bind_min(&p.c) : r;
}

static void pair_close(void)
{
	kpnp_client_destroy(p.c.c);
	kpnp_server_destroy(p.s.s);
	p.c.c = NULL;
	p.s.s = NULL;
}

/* The request with the word, sent to the server; a KPNP_E_RANDOM answer is tried again once, and the server must
   then accept (the failure took nothing). *random_seen says the retry was made. */
static kpnp_result pair_connect(bool *random_seen)
{
	uint8_t req[160];
	size_t n = sizeof request_line - 1u;
	kpnp_connect_req q;
	kpnp_connect_ans ans;
	char line[KPNP_ANSWER_TEXT_MAX + 16u];
	kpnp_result r = ch_word(&p.c, n + 1u); /* the line feed counts in the request */

	if (r != KPNP_OK) {
		return r;
	}
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): packet bytes, the word follows */
	memcpy(req, request_line, n);
	req[n] = (uint8_t)' ';
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): packet bytes, the line feed follows */
	memcpy(req + n + 1u, p.c.word.text, p.c.word.len);
	req[n + 1u + p.c.word.len] = (uint8_t)'\n';
	memset(&q, 0, sizeof q);
	q.size = (uint32_t)sizeof q;
	q.request = kpnp_span_of(req, n + 2u + p.c.word.len);
	q.from = &p.from;
	memset(&ans, 0, sizeof ans);
	ans.size = (uint32_t)sizeof ans;
	r = kpnp_server_connect(p.s.s, &q, p.s.now, &ans);
	if (r == KPNP_E_RANDOM) {
		/* kpnp.h: no connection is taken and the answer is untouched; the server is usable: no event is queued,
		   the same request is then accepted, and nothing_taken looks for a connection the failure left behind */
		*random_seen = true;
		if (ans.kind != 0u || sh_next(&p.s) != KPNP_EMPTY) {
			return KPNP_E_STATE;
		}
		r = kpnp_server_connect(p.s.s, &q, p.s.now, &ans);
	}
	if (r != KPNP_OK) {
		return r;
	}
	if (ans.kind != KPNP_ANS_ACCEPT) {
		return KPNP_E_STATE;
	}
	p.cid = ans.conn;
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): the next copy adds the tokens and the zero */
	memcpy(line, "client_connect", 14u);
	memcpy(line + 14u, ans.text, (size_t)ans.len + 1u);
	r = ch_answer(&p.c, KPNP_AIN_CLIENT_CONNECT, line);
	return r == KPNP_OK && p.c.aout != KPNP_AOUT_KPNP ? KPNP_E_STATE : r;
}

/* A level sent to the client and entered: its READY read and its ENTER taken by the server. */
static kpnp_result signon(uint64_t serial)
{
	size_t enters = p.sev[KPNP_SEV_ENTER];
	kpnp_result r = kpnp_server_level(p.s.s, p.cid, kpnp_entity_of(1u));

	if (r != KPNP_OK) {
		return r;
	}
	pump(10u);
	if (p.first != KPNP_OK) {
		return p.first;
	}
	if (p.ready != serial) {
		return KPNP_E_STATE;
	}
	r = kpnp_client_enter(p.c.c, kpnp_level_serial_of(serial));
	if (r != KPNP_OK) {
		return r;
	}
	pump(10u);
	if (p.first != KPNP_OK) {
		return p.first;
	}
	return p.sev[KPNP_SEV_ENTER] == enters + 1u ? KPNP_OK : KPNP_E_STATE;
}

/* The second level: begun again with its classes, sent and entered. */
static kpnp_result level_change(void)
{
	kpnp_result r = sh_level(&p.s, KPNP_LEVEL_OPEN);

	if (r == KPNP_OK) {
		r = sh_classes_min(&p.s);
	}
	return r == KPNP_OK ? signon(2u) : r;
}

/* The client closes; both sides give their closed event. */
static kpnp_result close_both(void)
{
	kpnp_result r = kpnp_client_close(p.c.c, kpnp_close_reason_of(KPNP_CLOSE_FINISHED), "bye");

	if (r != KPNP_OK) {
		return r;
	}
	pump(100u);
	if (p.first != KPNP_OK) {
		return p.first;
	}
	return p.sev[KPNP_SEV_CLOSED] == 1u && p.cev[KPNP_CEV_CLOSED] == 1u ? KPNP_OK : KPNP_E_STATE;
}

/* The connect exchange and both CONNECTED events. */
static kpnp_result connect_both(bool *random_seen)
{
	kpnp_result r = pair_connect(random_seen);

	if (r != KPNP_OK) {
		return r;
	}
	pump(10u);
	if (p.first != KPNP_OK) {
		return p.first;
	}
	return p.sev[KPNP_SEV_CONNECTED] == 1u && p.cev[KPNP_CEV_CONNECTED] == 1u ? KPNP_OK : KPNP_E_STATE;
}

/* The whole life after pair_open: KPNP_OK, or the first result that stopped it. */
static kpnp_result lifecycle(bool *random_seen)
{
	kpnp_result r = connect_both(random_seen);

	if (r == KPNP_OK) {
		r = signon(1u);
	}
	if (r == KPNP_OK) {
		r = level_change();
	}
	return r == KPNP_OK ? close_both() : r;
}

/* After a failed draw and the whole life: a connection the failed request had taken would have ended within five
   seconds of its answer with an event of its own (4.4); six seconds on, the only ending event is still that of the
   connection the retry opened. */
static kpnp_result nothing_taken(void)
{
	pump(600u);
	if (p.first != KPNP_OK) {
		return p.first;
	}
	return p.sev[KPNP_SEV_CLOSED] == 1u && p.sev[KPNP_SEV_REPLACED] == 0u ? KPNP_OK : KPNP_E_STATE;
}

/* ---- the sweeps ---- */

/* Both endpoints on the swept allocator; the server on the swept random port. */
static kpnp_result scenario(void *ctx, const kpnp_allocator *a, const kpnp_random *r)
{
	bool random_seen = false;
	kpnp_result res = pair_open(a, a, r);

	(void)ctx;
	if (res == KPNP_OK) {
		res = lifecycle(&random_seen);
	}
	if (res == KPNP_OK && random_seen) {
		res = nothing_taken();
	}
	pair_close();
	if (res == KPNP_OK && random_seen) {
		res = KPNP_E_RANDOM; /* the failure was seen, and the server went on after it */
	}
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

/* TB7, K2: every allocation of either endpoint over the whole life fails in turn: each is reported as
   KPNP_E_NOMEM by the call that met it, and nothing is left allocated or misused. */
static void sweep_alloc_pair_lifecycle(void)
{
	kpnp_test_sweep_case k;
	kpnp_test_sweep_result res;

	memset(&k, 0, sizeof k);
	k.run = scenario;
	k.expect = expect_nomem;
	k.seed = 5u;
	k.limit = 200u;
	kpnp_test_sweep_alloc(&g_sweep, &k, &res);
	/* at least: the server's block, its classes and the connection; the client's block with its connection's, its
	   bindings and the classes of a level */
	TEST_CHECK(res.check.failed == 0u && res.injected == res.calls_to_finish && res.calls_to_finish >= 6u);
	TEST_MSG("%s (runs %u, calls %u)", res.check.first, (unsigned)res.runs, (unsigned)res.calls_to_finish);
}

/* 4.2, REQ-ANSWER-002, K3: the server's identifier draw fails: KPNP_E_RANDOM, nothing taken, and the same server
   accepts the request again and serves the whole life. */
static void sweep_random_server_cids(void)
{
	kpnp_test_sweep_case k;
	kpnp_test_sweep_result res;

	memset(&k, 0, sizeof k);
	k.run = scenario;
	k.expect = expect_random;
	k.seed = 5u;
	k.limit = 20u;
	kpnp_test_sweep_random(&g_sweep, &k, &res);
	TEST_CHECK(res.check.failed == 0u && res.injected >= 1u && res.calls_to_finish >= 1u);
	TEST_MSG("%s (runs %u)", res.check.first, (unsigned)res.runs);
}

/* K3: a client never draws from its random port, through the whole life; the server draws its identifier. */
static void client_k3_zero_draws(void)
{
	bool random_seen = false;
	kpnp_result r;

	kpnp_test_alloc_init(&g_sweep, 0u, 0u);
	r = pair_open(&g_sweep.port, &g_sweep.port, &p.s.rnd.port); /* the server harness's own port, which counts */
	TEST_ASSERT(r == KPNP_OK);
	TEST_CHECK(lifecycle(&random_seen) == KPNP_OK && !random_seen);
	TEST_CHECK(p.c.rnd.calls == 0u);
	TEST_MSG("client draws %u", (unsigned)p.c.rnd.calls);
	TEST_CHECK(p.s.rnd.inner.calls >= 1u);
	pair_close();
	TEST_CHECK(kpnp_test_alloc_clean(&g_sweep));
	(void)kpnp_test_alloc_drain(&g_sweep);
}

static kpnp_test_alloc g_srv_alloc;
static kpnp_test_alloc g_cli_alloc;

/* The allocate calls each side has made. */
typedef struct calls_at {
	size_t srv;
	size_t cli;
} calls_at;

static calls_at calls_now(void)
{
	calls_at c = {g_srv_alloc.calls, g_cli_alloc.calls};

	return c;
}

/* Steady traffic on a signed-on connection: PARAM both ways, a console command, the user information and two
   seconds of polls. */
static void traffic(void)
{
	kpnp_param_change pc;

	memset(&pc, 0, sizeof pc);
	pc.size = (uint32_t)sizeof pc;
	pc.has_rate = 1u;
	pc.rate = kpnp_rate_of(40000u);
	TEST_CHECK(kpnp_client_param(p.c.c, &pc) == KPNP_OK);
	pc.rate = kpnp_rate_of(45000u);
	TEST_CHECK(kpnp_server_param(p.s.s, p.cid, &pc) == KPNP_OK);
	TEST_CHECK(kpnp_client_console(p.c.c, "say hi") == KPNP_OK);
	TEST_CHECK(kpnp_client_userinfo(p.c.c, "\\name\\y") == KPNP_OK);
	pump(200u);
	TEST_CHECK(p.first == KPNP_OK && p.sev[KPNP_SEV_COMMAND] == 1u && p.sev[KPNP_SEV_USERINFO] == 1u);
}

/* TB7, K2: each endpoint on its own counting allocator. Creates, bindings, the server's classes, a connection's
   first datagram on the server (4.2) and levels may allocate; the connect exchange on the client, traffic, close
   and destroy never do. */
static void k2_only_create_promotion_classes_bind_levels(void)
{
	bool random_seen = false;
	calls_at before;
	calls_at after;

	kpnp_test_alloc_init(&g_srv_alloc, 0u, 0u);
	kpnp_test_alloc_init(&g_cli_alloc, 0u, 0u);
	TEST_ASSERT(pair_open(&g_srv_alloc.port, &g_cli_alloc.port, &p.s.rnd.port) == KPNP_OK);
	/* the server's block and its classes; the client's block, its connection's and its bindings */
	TEST_CHECK(g_srv_alloc.calls >= 2u && g_cli_alloc.calls >= 3u);
	before = calls_now();
	TEST_ASSERT(connect_both(&random_seen) == KPNP_OK);
	after = calls_now();
	/* 4.2: the server takes the connection's one block at the first datagram it receives; the client has its own */
	TEST_CHECK(after.srv == before.srv + 1u && after.cli == before.cli);
	TEST_MSG("connect: server %u, client %u", (unsigned)(after.srv - before.srv), (unsigned)(after.cli - before.cli));
	TEST_ASSERT(signon(1u) == KPNP_OK);
	before = calls_now();
	traffic();
	after = calls_now();
	TEST_CHECK(after.srv == before.srv && after.cli == before.cli);
	TEST_MSG("traffic: server %u, client %u", (unsigned)(after.srv - before.srv), (unsigned)(after.cli - before.cli));
	TEST_ASSERT(level_change() == KPNP_OK);
	before = calls_now();
	TEST_CHECK(close_both() == KPNP_OK);
	pair_close();
	after = calls_now();
	TEST_CHECK(after.srv == before.srv && after.cli == before.cli);
	TEST_MSG("close and destroy: server %u, client %u", (unsigned)(after.srv - before.srv),
		(unsigned)(after.cli - before.cli));
	TEST_CHECK(kpnp_test_alloc_clean(&g_srv_alloc) && kpnp_test_alloc_clean(&g_cli_alloc));
	(void)kpnp_test_alloc_drain(&g_srv_alloc);
	(void)kpnp_test_alloc_drain(&g_cli_alloc);
}

TEST_LIST = {
	{"sweep_alloc_pair_lifecycle", sweep_alloc_pair_lifecycle},
	{"sweep_random_server_cids", sweep_random_server_cids},
	{"client_k3_zero_draws", client_k3_zero_draws},
	{"k2_only_create_promotion_classes_bind_levels", k2_only_create_promotion_classes_bind_levels},
	{NULL, NULL}
};
