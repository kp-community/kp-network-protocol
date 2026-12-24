/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.server_front: the server's front door (4.1 to 4.4, 5.6): create and its defaults, connect requests and their
   answers, pending connections, identifiers, the quarantine and cancel. */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "acutest.h"
#include "endpoint/kpnp_server_impl.h"
#include "server_harness.h"

static sh g;

#define S5 UINT64_C(5000000)

/* ---- create ---- */

/* A configuration of zeros takes the defaults: max_pending max_connections, a quarantine of twice the slots, and a
   connection budget beyond what a connection needs. */
static void create_zero_defaults(void)
{
	sh_config(&g, 3u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_CHECK(g.s->max_pending == 3u && g.s->n_slots == 6u);
	TEST_CHECK(g.s->quar_cap == 12u);
	TEST_CHECK(g.s->s0_queue >= (size_t)262144u);
	TEST_CHECK(sh_alloc()->misuse == 0u && sh_alloc()->live_blocks == 1u); /* one block, and no arena yet */
	TEST_CHECK(sh_destroy(&g));
}

/* A non-zero budget below what a connection needs, or a quarantine smaller than the slots, is refused before
   anything is allocated. */
static void create_budget_below_min_invalid(void)
{
	kpnp_server *s = NULL;

	sh_config(&g, 2u);
	g.cfg.conn_arena_budget = 65536u;
	TEST_CHECK(kpnp_server_create(&g.cfg, &s) == KPNP_E_INVALID && s == NULL);
	g.cfg.conn_arena_budget = 0u;
	g.cfg.quarantine = 3u;
	TEST_CHECK(kpnp_server_create(&g.cfg, &s) == KPNP_E_INVALID && s == NULL);
	g.cfg.quarantine = 4u;
	TEST_CHECK(kpnp_server_create(&g.cfg, &s) == KPNP_OK);
	kpnp_server_destroy(s);
	TEST_CHECK(sh_alloc()->calls == 1u && kpnp_test_alloc_clean(sh_alloc()));
}

/* 4.7, 12.4: KP_DRAFT_HASHFETCH_1 numbers nothing, so needs_block 1 is refused. */
static void create_hashfetch_needs_block_invalid(void)
{
	static const uint8_t urls[] = {1u, 9u, 'h', 't', 't', 'p', ':', '/', '/', 'a', '/'};
	kpnp_server *s = NULL;

	sh_config(&g, 1u);
	g.ext[0].size = (uint32_t)sizeof g.ext[0];
	g.ext[0].name = "KP_DRAFT_HASHFETCH_1";
	g.ext[0].bytes = kpnp_span_of(urls, sizeof urls);
	g.ext[0].needs_block = 1u;
	g.cfg.ext = g.ext;
	g.cfg.ext_count = 1u;
	TEST_CHECK(kpnp_server_create(&g.cfg, &s) == KPNP_E_INVALID);
	g.ext[0].needs_block = 0u;
	TEST_CHECK(kpnp_server_create(&g.cfg, &s) == KPNP_OK);
	kpnp_server_destroy(s);
	TEST_CHECK(kpnp_test_alloc_clean(sh_alloc()));
}

/* 4.7: a name off the syntax, or a name twice, is refused. */
static void create_ext_name_syntax_dup(void)
{
	kpnp_server *s = NULL;

	sh_config(&g, 1u);
	g.ext[0].size = g.ext[1].size = (uint32_t)sizeof g.ext[0];
	g.ext[0].name = "KP_DRAFT_BEE_1";
	g.ext[1].name = "KP_TEST_1";
	g.ext[1].needs_block = 1u;
	g.cfg.ext = g.ext;
	g.cfg.ext_count = 2u;
	TEST_CHECK(kpnp_server_create(&g.cfg, &s) == KPNP_E_INVALID);
	g.ext[1].name = "KP_DRAFT_BEE_1";
	TEST_CHECK(kpnp_server_create(&g.cfg, &s) == KPNP_E_INVALID);
	g.ext[1].name = "KP_SEA_V1";
	TEST_CHECK(kpnp_server_create(&g.cfg, &s) == KPNP_OK);
	kpnp_server_destroy(s);
	TEST_CHECK(sh_alloc()->calls == 1u && kpnp_test_alloc_clean(sh_alloc()));
}

/* ---- connect ---- */

static void connect_before_level_state(void)
{
	kpnp_connect_ans ans;
	kpnp_addr a = sh_addr(1u, 1000u);

	sh_config(&g, 1u);
	TEST_ASSERT(kpnp_server_create(&g.cfg, &g.s) == KPNP_OK);
	TEST_CHECK(sh_connect_line(&g, &a, SH_LINE_WORD, NULL, &ans) == KPNP_E_STATE);
	TEST_CHECK(ans.kind == 0u);
	TEST_CHECK(sh_destroy(&g));
}

/* 4.1: a connect request is a connectionless packet of protocol 32. */
static void connect_not_ff_invalid(void)
{
	static const uint8_t bytes[] = "\xff\xff\xff\x00connect 32 1 2 \"\" kpnp=1\n";
	kpnp_connect_req q;
	kpnp_connect_ans ans;
	kpnp_addr a = sh_addr(1u, 1000u);

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	memset(&q, 0, sizeof q);
	q.size = (uint32_t)sizeof q;
	q.request = kpnp_span_of(bytes, sizeof bytes - 1u);
	q.from = &a;
	memset(&ans, 0, sizeof ans);
	ans.size = (uint32_t)sizeof ans;
	TEST_CHECK(kpnp_server_connect(g.s, &q, g.now, &ans) == KPNP_E_INVALID);
	TEST_CHECK(sh_connect_line(&g, &a, SH_LINE_WORD, "bad \xff text", &ans) == KPNP_E_INVALID);
	TEST_CHECK(sh_destroy(&g));
}

/* 4.2, REQ-ANSWER-001, REQ-ANSWER-007: the two tokens to append, no line feed after the identifier. */
static void connect_open_word_accept_text(void)
{
	char want[64];
	kpnp_connect_ans ans;
	kpnp_addr a = sh_addr(1u, 1000u);

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_CHECK(sh_connect_line(&g, &a, SH_LINE_WORD, NULL, &ans) == KPNP_OK);
	TEST_CHECK(ans.kind == KPNP_ANS_ACCEPT && kpnp_conn_id_valid(ans.conn));
	(void)snprintf(want, sizeof want, " kpnp=1 cid=%08x", (unsigned)ans.conn.v);
	TEST_CHECK(ans.len == strlen(want) && strcmp(ans.text, want) == 0);
	TEST_MSG("text: %s", ans.text);
	TEST_CHECK(sh_drain(&g, 0u) == 0u); /* no event for an answer */
	TEST_CHECK(sh_destroy(&g));
}

/* 4.1, 4.2: where the word is looked for and what makes it absent, on an open level. */
static void connect_word_table(void)
{
	static const struct {
		const char *line;
		uint32_t kind;
	} rows[] = {
		{"connect 32 1 2 \"\\n\\x\"\n", KPNP_ANS_P32},                 /* no fifth argument: REQ-CONNECT-020 */
		{"connect 32 1 2 \"\\n\\x\" kpnp=01\n", KPNP_ANS_P32},         /* off the grammar: REQ-CONNECT-007 */
		{"connect 32 1 2 \"\\n\\x\" // kpnp=1\n", KPNP_ANS_P32},       /* after "//": REQ-CONNECT-018 */
		{"connect 32 1 2 \"\\n\\x\"\nkpnp=1", KPNP_ANS_P32},           /* after the line feed: REQ-CONNECT-016 */
		{"connect 32 1 2 \"\\n\\x\" kpnp=2 kpnp=1\n", KPNP_ANS_P32},   /* the first one counts: REQ-CONNECT-006 */
		{"connect 32 1 2 \"\\n\\x\" KPNP=1\n", KPNP_ANS_P32},          /* lower case: REQ-CONNECT-019 */
		{"connect 32 1 kpnp=1\n", KPNP_ANS_P32},                       /* the fourth argument: REQ-CONNECT-008 */
		{"connect 32 1 2 \"\\n\\x\" x kpnp=2,1\n", KPNP_ANS_ACCEPT},  /* from the fifth on: REQ-CONNECT-017 */
		{"connect 32 1 2 \"\\n\\x\" kpnp=1 kpnp=01\n", KPNP_ANS_ACCEPT},
	};
	size_t i;

	for (i = 0u; i < sizeof rows / sizeof rows[0]; i++) {
		kpnp_connect_ans ans;
		kpnp_addr a = sh_addr((uint8_t)(i + 1u), 1000u);

		TEST_CASE(rows[i].line);
		sh_config(&g, 1u);
		TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
		TEST_CHECK(sh_connect_line(&g, &a, rows[i].line, NULL, &ans) == KPNP_OK);
		TEST_CHECK(ans.kind == rows[i].kind);
		TEST_CHECK(rows[i].kind == KPNP_ANS_ACCEPT || (ans.len == 0u && !kpnp_conn_id_valid(ans.conn)));
		TEST_CHECK(sh_destroy(&g));
	}
}

/* 4.3, REQ-FALLBACK-004, -005, -012, -013: on a level that is not open, a request without a word, or with no common
   version, is refused: the text and the refusal-end after FF FF FF FF "print" and a line feed. */
static void connect_closed_level_refuse(void)
{
	static const char *const lines[] = {SH_LINE_P32, "connect 32 1234 5678 \"\\name\\x\" kpnp=2\n"};
	size_t i;

	for (i = 0u; i < 2u; i++) {
		kpnp_connect_ans ans;
		kpnp_addr a = sh_addr(1u, 1000u);

		sh_config(&g, 1u);
		TEST_ASSERT(sh_create(&g, 0u) == KPNP_OK);
		TEST_CHECK(sh_connect_line(&g, &a, lines[i], "Go away", &ans) == KPNP_OK);
		TEST_CHECK(ans.kind == KPNP_ANS_REFUSE && !kpnp_conn_id_valid(ans.conn));
		TEST_CHECK(strcmp(ans.text, "Go away (kpnp=1)\n") == 0 && ans.len == 17u);
		TEST_MSG("text: %s", ans.text);
		TEST_CHECK(sh_destroy(&g));
	}
}

/* 4.8: what a local peer passes in memory is outside the document, so the open bit is not for it. On a level that
   is not open, a request with no word (none, or one off the grammar) from KPNP_AF_LOCAL is answered P32, and it ends
   the local connection at its address and port as on an open level. The same request over IPv4 is still refused,
   a local request with a word of no common version is refused as any other, and a local request with the word is
   accepted as before. */
static void connect_closed_level_local_no_word_p32(void)
{
	static const char *const lines[] = {SH_LINE_P32, "connect 32 1234 5678 \"\\name\\x\" kpnp=01\n"};
	kpnp_connect_ans ans;
	kpnp_addr net = sh_addr(2u, 1000u);
	sh_client c;
	size_t i;

	memset(&c, 0, sizeof c);
	c.addr = sh_addr(1u, 1000u);
	c.addr.family = KPNP_AF_LOCAL;
	sh_config(&g, 2u);
	TEST_ASSERT(sh_create(&g, 0u) == KPNP_OK);
	for (i = 0u; i < 2u; i++) {
		TEST_CASE(lines[i]);
		TEST_CHECK(sh_connect_line(&g, &net, lines[i], "Go away", &ans) == KPNP_OK && ans.kind == KPNP_ANS_REFUSE);
		TEST_CHECK(sh_connect_line(&g, &c.addr, lines[i], "Go away", &ans) == KPNP_OK);
		TEST_CHECK(ans.kind == KPNP_ANS_P32 && ans.len == 0u && !kpnp_conn_id_valid(ans.conn));
	}
	TEST_CHECK(sh_connect_line(&g, &c.addr, "connect 32 1234 5678 \"\\name\\x\" kpnp=2\n", "Go away", &ans) == KPNP_OK);
	TEST_CHECK(ans.kind == KPNP_ANS_REFUSE && strcmp(ans.text, "Go away (kpnp=1)\n") == 0);
	TEST_CHECK(sh_connect_line(&g, &c.addr, SH_LINE_WORD, NULL, &ans) == KPNP_OK && ans.kind == KPNP_ANS_ACCEPT);
	c.cid = ans.conn;
	TEST_CHECK(sh_send_hello(&g, &c) == KPNP_OK);
	TEST_CHECK(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_CONNECTED && kpnp_conn_id_eq(g.ev.conn, c.cid));
	TEST_CHECK(sh_connect_line(&g, &c.addr, SH_LINE_P32, NULL, &ans) == KPNP_OK && ans.kind == KPNP_ANS_P32);
	TEST_CHECK(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_REPLACED && !kpnp_conn_id_valid(g.ev.conn));
	TEST_CHECK(kpnp_conn_id_eq(g.ev.u.replaced.old_conn, c.cid));
	TEST_CHECK(sh_destroy(&g));
}

/* REQ-FALLBACK-006, -015, -016: never longer than the request: the text is cut from its end, to the length of the
   request. */
static void refusal_len_equal_request(void)
{
	static const char line[] = "connect 32 1 2 \"\\name\\x\"\n"; /* 4 + 25 bytes */
	char text[200];
	kpnp_connect_ans ans;
	kpnp_addr a = sh_addr(1u, 1000u);

	memset(text, 'a', sizeof text - 1u);
	text[sizeof text - 1u] = '\0';
	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, 0u) == KPNP_OK);
	TEST_CHECK(sh_connect_line(&g, &a, line, text, &ans) == KPNP_OK);
	TEST_CHECK(ans.kind == KPNP_ANS_REFUSE);
	TEST_CHECK(10u + ans.len == 4u + sizeof line - 1u);
	TEST_CHECK(strcmp(ans.text, "aaaaaaaaa (kpnp=1)\n") == 0);
	TEST_MSG("text: %s", ans.text);
	TEST_CHECK(sh_destroy(&g));
}

/* REQ-FALLBACK-010: the cut does not split a UTF-8 sequence. */
static void refusal_cut_utf8(void)
{
	static const char line[] = "connect 32 1 2 \"\\name\\x\"\n";
	kpnp_connect_ans ans;
	kpnp_addr a = sh_addr(1u, 1000u);

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, 0u) == KPNP_OK);
	/* nine bytes fit: "aaaa" and two-byte letters, the fifth of which would be cut in two */
	TEST_CHECK(sh_connect_line(&g, &a, line, "aaaa\xc3\xa9\xc3\xa9\xc3\xa9", &ans) == KPNP_OK);
	TEST_CHECK(ans.kind == KPNP_ANS_REFUSE);
	TEST_CHECK(strcmp(ans.text, "aaaa\xc3\xa9\xc3\xa9 (kpnp=1)\n") == 0);
	TEST_MSG("text: %s", ans.text);
	TEST_CHECK(sh_destroy(&g));
}

/* REQ-FALLBACK-017: when even the refusal-end does not fit, no answer at all. */
static void refusal_silent_when_too_short(void)
{
	kpnp_connect_ans ans;
	kpnp_addr a = sh_addr(1u, 1000u);

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, 0u) == KPNP_OK);
	TEST_CHECK(sh_connect_line(&g, &a, "connect 32\n", NULL, &ans) == KPNP_OK);
	TEST_CHECK(ans.kind == KPNP_ANS_SILENT && ans.len == 0u && ans.text[0] == '\0');
	TEST_CHECK(sh_destroy(&g));
}

/* ---- pending connections (4.4) ---- */

/* REQ-XLOSS-001, -002: the same word from the same address and port is the same attempt: the same answer, and its
   five seconds start again. */
static void retry_same_word_same_cid_refresh(void)
{
	kpnp_connect_ans ans;
	sh_client c;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_accept(&g, &c, 1u, 1000u) == KPNP_OK);
	sh_at(&g, 4000000u);
	TEST_CHECK(sh_connect_line(&g, &c.addr, SH_LINE_WORD, NULL, &ans) == KPNP_OK);
	TEST_CHECK(ans.kind == KPNP_ANS_ACCEPT && kpnp_conn_id_eq(ans.conn, c.cid));
	TEST_CHECK(kpnp_server_wake(g.s).v == 9000000u);
	sh_at(&g, 4999999u);
	TEST_CHECK(sh_poll_all(&g, c.cid) == 0u && sh_drain(&g, 0u) == 0u);
	sh_at(&g, 1u);
	TEST_CHECK(sh_poll_all(&g, c.cid) == 0u);
	TEST_CHECK(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_CLOSED && kpnp_conn_id_eq(g.ev.conn, c.cid));
	TEST_CHECK(g.ev.u.closed.cause == KPNP_CAUSE_TIMEOUT && g.ev.u.closed.reason.v == 0u);
	TEST_CHECK(sh_destroy(&g));
}

/* 4.4: another word from the same address and port is a fresh attempt; the pending one is replaced. */
static void retry_other_word_replaces_pending(void)
{
	kpnp_connect_ans ans;
	sh_client c;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_accept(&g, &c, 1u, 1000u) == KPNP_OK);
	TEST_CHECK(sh_connect_line(&g, &c.addr, "connect 32 1234 5678 \"\\name\\x\" kpnp=2,1\n", NULL, &ans) ==
	           KPNP_OK);
	TEST_CHECK(ans.kind == KPNP_ANS_ACCEPT && !kpnp_conn_id_eq(ans.conn, c.cid));
	TEST_CHECK(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_REPLACED);
	TEST_CHECK(kpnp_conn_id_eq(g.ev.conn, ans.conn) && kpnp_conn_id_eq(g.ev.u.replaced.old_conn, c.cid));
	TEST_CHECK(g.ev.u.replaced.summary != NULL && g.ev.u.replaced.summary->close_diag == 0u);
	TEST_CHECK(kpnp_server_cancel(g.s, c.cid) == KPNP_E_CLOSED);
	TEST_CHECK(kpnp_server_cancel(g.s, ans.conn) == KPNP_OK);
	TEST_CHECK(sh_destroy(&g));
}

/* 4.4: no word from the same address and port: the pending one is replaced and the request is protocol 32's. */
static void retry_no_word_replaces_pending(void)
{
	kpnp_connect_ans ans;
	sh_client c;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_accept(&g, &c, 1u, 1000u) == KPNP_OK);
	TEST_CHECK(sh_connect_line(&g, &c.addr, SH_LINE_P32, NULL, &ans) == KPNP_OK);
	TEST_CHECK(ans.kind == KPNP_ANS_P32);
	TEST_CHECK(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_REPLACED && !kpnp_conn_id_valid(g.ev.conn));
	TEST_CHECK(kpnp_conn_id_eq(g.ev.u.replaced.old_conn, c.cid));
	/* on a level that is not open the refusal removes it as well */
	sh_level(&g, 0u);
	TEST_ASSERT(sh_accept(&g, &c, 2u, 1000u) == KPNP_OK);
	TEST_CHECK(sh_connect_line(&g, &c.addr, SH_LINE_P32, NULL, &ans) == KPNP_OK && ans.kind == KPNP_ANS_REFUSE);
	TEST_CHECK(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_REPLACED && !kpnp_conn_id_valid(g.ev.conn));
	TEST_CHECK(sh_destroy(&g));
}

/* REQ-ANSWER-002: never zero, never a number in use: drawn again. */
static void cid_nonzero_and_collision_retry(void)
{
	sh_client a;
	sh_client b;

	sh_config(&g, 2u);
	g.rnd.script[0] = 0u;
	g.rnd.script[1] = 0x11111111u;
	g.rnd.script[2] = 0x11111111u;
	g.rnd.script[3] = 0x22222222u;
	g.rnd.script_n = 4u;
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_CHECK(sh_accept(&g, &a, 1u, 1000u) == KPNP_OK && a.cid.v == 0x11111111u);
	TEST_CHECK(sh_accept(&g, &b, 2u, 1000u) == KPNP_OK && b.cid.v == 0x22222222u);
	TEST_CHECK(g.rnd.script_at == 4u);
	TEST_CHECK(sh_destroy(&g));
}

/* KPNP_E_RANDOM: the port failed, or sixteen draws were all zero or in use; nothing taken, the answer untouched. */
static void cid_random_error_untouched(void)
{
	kpnp_connect_ans ans;
	kpnp_addr a = sh_addr(1u, 1000u);
	sh_client c;

	sh_config(&g, 1u);
	g.rnd.script_n = KPNP_SRV_CID_DRAWS; /* all zero */
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_CHECK(sh_connect_line(&g, &a, SH_LINE_WORD, NULL, &ans) == KPNP_E_RANDOM);
	TEST_CHECK(ans.kind == 0u && ans.len == 0u && g.rnd.script_at == KPNP_SRV_CID_DRAWS);
	g.rnd.fail = true;
	TEST_CHECK(sh_connect_line(&g, &a, SH_LINE_WORD, NULL, &ans) == KPNP_E_RANDOM);
	TEST_CHECK(ans.kind == 0u && g.s->n_pending == 0u && sh_drain(&g, 0u) == 0u);
	g.rnd.fail = false;
	TEST_CHECK(sh_accept(&g, &c, 1u, 1000u) == KPNP_OK && g.s->n_pending == 1u);
	TEST_CHECK(sh_destroy(&g));
}

/* 4.2: a full pending table refuses with KPNP_E_LIMIT, the answer untouched; a retry of a pending one is still
   answered. */
static void pending_table_full_limit(void)
{
	kpnp_connect_ans ans;
	kpnp_addr b = sh_addr(2u, 1000u);
	sh_client a;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_accept(&g, &a, 1u, 1000u) == KPNP_OK);
	TEST_CHECK(sh_connect_line(&g, &b, SH_LINE_WORD, NULL, &ans) == KPNP_E_LIMIT && ans.kind == 0u);
	TEST_CHECK(sh_connect_line(&g, &a.addr, SH_LINE_WORD, NULL, &ans) == KPNP_OK && kpnp_conn_id_eq(ans.conn, a.cid));
	TEST_CHECK(sh_connect_line(&g, &b, SH_LINE_P32, NULL, &ans) == KPNP_OK && ans.kind == KPNP_ANS_P32);
	TEST_CHECK(sh_destroy(&g));
}

/* 5.6: a quarantine entry is held for every live slot; when none is free for a new one, KPNP_E_LIMIT until the
   entries expire. */
static void quarantine_reserve_limit(void)
{
	kpnp_connect_ans ans;
	kpnp_addr c = sh_addr(3u, 1000u);
	sh_client a;

	sh_config(&g, 1u);
	g.cfg.quarantine = 2u;
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_accept(&g, &a, 1u, 1000u) == KPNP_OK);
	TEST_CHECK(kpnp_server_cancel(g.s, a.cid) == KPNP_OK);
	TEST_ASSERT(sh_accept(&g, &a, 2u, 1000u) == KPNP_OK);
	TEST_CHECK(kpnp_server_cancel(g.s, a.cid) == KPNP_OK);
	TEST_CHECK(sh_connect_line(&g, &c, SH_LINE_WORD, NULL, &ans) == KPNP_E_LIMIT);
	sh_at(&g, S5);
	TEST_CHECK(sh_connect_line(&g, &c, SH_LINE_WORD, NULL, &ans) == KPNP_OK && ans.kind == KPNP_ANS_ACCEPT);
	TEST_CHECK(sh_destroy(&g));
}

/* REQ-XLOSS-002, REQ-ANSWER-005: no datagram, ever; at five seconds after the answer it ends, with TIMEOUT. */
static void pending_expires_5s(void)
{
	sh_client c;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_accept(&g, &c, 1u, 1000u) == KPNP_OK);
	TEST_CHECK(kpnp_server_wake(g.s).v == S5);
	sh_at(&g, S5 - 1u);
	TEST_CHECK(sh_poll_all(&g, c.cid) == 0u && sh_drain(&g, 0u) == 0u);
	sh_at(&g, 1u);
	TEST_CHECK(sh_poll_all(&g, c.cid) == 0u);
	TEST_CHECK(kpnp_server_wake(g.s).v == KPNP_TIME_NEVER);
	TEST_CHECK(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_CLOSED && g.ev.u.closed.cause == KPNP_CAUSE_TIMEOUT);
	TEST_CHECK(g.ev.u.closed.by_peer == 0u && g.ev.u.closed.text.n == 0u);
	TEST_CHECK(sh_poll_all(&g, c.cid) == 0u);
	TEST_CHECK(kpnp_server_cancel(g.s, c.cid) == KPNP_E_CLOSED);
	TEST_CHECK(sh_destroy(&g));
}

/* 4.2, REQ-ANSWER-005, REQ-SEC-001: a pending connection sends nothing, and a datagram that is not its own takes no
   memory. */
static void no_datagram_before_first_received(void)
{
	kpnp_span d;
	sh_client c;
	sh_client wrong;
	size_t live;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_accept(&g, &c, 1u, 1000u) == KPNP_OK);
	live = sh_alloc()->live_blocks;
	wrong = c;
	wrong.cid = kpnp_conn_id_of(c.cid.v ^ 1u);
	d = sh_stream_dg(&wrong, KPNP_MSG_HELLO, "\x01\x01\x01", 3u);
	TEST_CHECK(sh_dgram(&g, &c.addr, d) == KPNP_DISCARDED);
	TEST_CHECK(sh_alloc()->live_blocks == live);
	sh_at(&g, 1000000u);
	TEST_CHECK(sh_poll_all(&g, c.cid) == 0u);
	TEST_CHECK(sh_destroy(&g));
}

/* ---- cancel ---- */

/* 4.2, REQ-CLOSE-008: dead at once, no event; its identifier and address quarantined five seconds. */
static void cancel_pending_no_event_quarantined(void)
{
	kpnp_span d;
	sh_client c;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_accept(&g, &c, 1u, 1000u) == KPNP_OK);
	TEST_CHECK(kpnp_server_cancel(g.s, c.cid) == KPNP_OK);
	TEST_CHECK(kpnp_server_cancel(g.s, c.cid) == KPNP_E_CLOSED);
	TEST_CHECK(sh_drain(&g, 0u) == 0u);
	sh_at(&g, S5 - 1u);
	d = sh_stream_dg(&c, KPNP_MSG_HELLO, "\x01\x01\x01", 3u);
	TEST_CHECK(sh_dgram(&g, &c.addr, d) == KPNP_DISCARDED);
	sh_at(&g, 1u);
	TEST_CHECK(sh_dgram(&g, &c.addr, d) == KPNP_NOT_MINE);
	TEST_CHECK(sh_destroy(&g));
}

/* 4.2: once a datagram was received, cancel is the wrong call. */
static void cancel_active_state(void)
{
	sh_client c;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_connected(&g, &c, 1u, 1000u) == KPNP_OK);
	TEST_CHECK(kpnp_server_cancel(g.s, c.cid) == KPNP_E_STATE);
	TEST_CHECK(kpnp_server_cancel(g.s, kpnp_conn_id_of(c.cid.v + 1u)) == KPNP_E_CLOSED);
	TEST_CHECK(sh_destroy(&g));
}

/* One time for the whole server: an earlier now is refused, the same now accepted. */
static void time_backwards_invalid(void)
{
	kpnp_connect_ans ans;
	sh_out o;
	sh_client c;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	sh_at(&g, 100u);
	TEST_ASSERT(sh_accept(&g, &c, 1u, 1000u) == KPNP_OK);
	g.now = kpnp_time_of(99u);
	TEST_CHECK(sh_connect_line(&g, &c.addr, SH_LINE_WORD, NULL, &ans) == KPNP_E_INVALID);
	TEST_CHECK(sh_poll(&g, c.cid, &o) == KPNP_E_INVALID);
	TEST_CHECK(sh_dgram(&g, &c.addr, kpnp_span_of("x", 1u)) == KPNP_E_INVALID);
	g.now = kpnp_time_of(100u);
	TEST_CHECK(sh_poll(&g, c.cid, &o) == KPNP_EMPTY);
	TEST_CHECK(sh_destroy(&g));
}

/* 4.4: a pending connection's five seconds are over when any call with a time looks: a connect request from
   another address ends it, with no poll. */
static void pending_expiry_found_through_connect(void)
{
	sh_client c;
	sh_client d;

	sh_config(&g, 2u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_accept(&g, &c, 1u, 1000u) == KPNP_OK);
	sh_at(&g, S5);
	TEST_CHECK(sh_accept(&g, &d, 2u, 1000u) == KPNP_OK);
	TEST_CHECK(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_CLOSED && g.ev.u.closed.cause == KPNP_CAUSE_TIMEOUT);
	TEST_CHECK(kpnp_conn_id_eq(g.ev.conn, c.cid));
	TEST_CHECK(sh_destroy(&g));
}

/* A call with the time, from an address no connection has: how many connections ended at it. */
static size_t closed_at(uint64_t us, const kpnp_addr *other)
{
	sh_at(&g, us);
	TEST_CHECK(sh_dgram(&g, other, kpnp_span_of("\x01", 1u)) == KPNP_NOT_MINE);
	return sh_drain(&g, KPNP_SEV_CLOSED);
}

/* The ends of 4.4 and 5.6 come at their own instants whatever the scans before them (the scan is skipped while
   nothing is due): b's five seconds from its answer at 0, a's from its close at 1 s, c's from its answer at 2 s. */
static void expiry_ends_each_slot_when_due(void)
{
	kpnp_addr other = sh_addr(9u, 9u);
	sh_client a;
	sh_client b;
	sh_client c;

	sh_config(&g, 3u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_connected(&g, &a, 1u, 1000u) == KPNP_OK);
	TEST_ASSERT(sh_accept(&g, &b, 2u, 1000u) == KPNP_OK); /* due at 5 s */
	TEST_CHECK(closed_at(0u, &other) == 0u);               /* skipped: nothing before 5 s is due */
	TEST_CHECK(closed_at(1000000u, &other) == 0u);
	TEST_CHECK(kpnp_server_close(g.s, a.cid, kpnp_close_reason_of(0u), "") == KPNP_OK); /* due at 6 s */
	sh_at(&g, 1000000u);
	TEST_ASSERT(sh_accept(&g, &c, 3u, 1000u) == KPNP_OK); /* due at 7 s */
	TEST_CHECK(closed_at(2999999u, &other) == 0u);        /* 4.999999 s */
	TEST_CHECK(closed_at(1u, &other) == 1u);              /* 5 s: b */
	TEST_CHECK(closed_at(999999u, &other) == 0u);         /* 5.999999 s */
	TEST_CHECK(closed_at(1u, &other) == 1u);              /* 6 s: a */
	TEST_CHECK(closed_at(999999u, &other) == 0u);         /* 6.999999 s */
	TEST_CHECK(closed_at(1u, &other) == 1u);              /* 7 s: c */
	TEST_CHECK(closed_at(S5, &other) == 0u);
	TEST_CHECK(sh_destroy(&g));
}

/* The scan the cases below start from: one client is connected and a call past its five seconds as a pending
   connection makes a scan that leaves nothing due, so the next due time to look at is never. */
static void scanned_to_never(sh_client *a, const kpnp_addr *other)
{
	sh_config(&g, 2u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_connected(&g, a, 1u, 1000u) == KPNP_OK);
	TEST_CHECK(closed_at(S5 + 1000000u, other) == 0u);
}

/* What follows must end five seconds after the call that made it, which is 6 s on. */
static void ends_five_seconds_on(const kpnp_addr *other)
{
	TEST_CHECK(closed_at(S5 - 1u, other) == 0u);
	TEST_CHECK(closed_at(1u, other) == 1u);
	TEST_CHECK(closed_at(S5, other) == 0u);
	TEST_CHECK(sh_destroy(&g));
}

/* 5.6: a close made after a scan that left nothing due ends on time with no poll (the note in check_end). */
static void expiry_after_scan_close(void)
{
	kpnp_addr other = sh_addr(9u, 9u);
	sh_client a;

	scanned_to_never(&a, &other);
	TEST_CHECK(kpnp_server_close(g.s, a.cid, kpnp_close_reason_of(0u), "") == KPNP_OK);
	ends_five_seconds_on(&other);
}

/* 5.6: a protocol error received after such a scan (a second HELLO) ends on time with no poll. */
static void expiry_after_scan_protocol_error(void)
{
	kpnp_addr other = sh_addr(9u, 9u);
	sh_client a;

	scanned_to_never(&a, &other);
	TEST_CHECK(sh_send(&g, &a, KPNP_MSG_HELLO, "", 3u) == KPNP_OK);
	TEST_CHECK(sh_drain(&g, KPNP_SEV_CLOSED) == 0u);
	ends_five_seconds_on(&other);
}

/* 4.4: a connection answered after such a scan ends five seconds after its answer (the note in take_new). */
static void expiry_after_scan_accept(void)
{
	kpnp_addr other = sh_addr(9u, 9u);
	sh_client a;
	sh_client b;

	scanned_to_never(&a, &other);
	TEST_ASSERT(sh_accept(&g, &b, 2u, 1000u) == KPNP_OK);
	ends_five_seconds_on(&other);
}

/* A packet of protocol 32 (its sequence's top bit set: not the shape of 5.2 test 3). */
static const uint8_t p32_packet[] = {0x01u, 0x00u, 0x00u, 0x80u};

/* An active connection the peer closed, at 10.0.0.1:1000, whose ending event is taken: its address, port and
   identifier quarantined for five seconds. */
static void closed_by_peer(sh_client *c, uint64_t level_flags)
{
	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, level_flags) == KPNP_OK);
	TEST_ASSERT(sh_connected(&g, c, 1u, 1000u) == KPNP_OK);
	TEST_ASSERT(sh_send_close(&g, c, 0u) == KPNP_OK);
	TEST_ASSERT(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_CLOSED);
	sh_at(&g, 10u);
}

/* 5.2 test 4, 5.6: a protocol 32 request answered KPNP_ANS_P32 from the address and port of a connection that
   ended there lifts the address-and-port half of its quarantine: the protocol 32 client's packets are not
   discarded. The identifier half stays: a datagram with the old identifier is still discarded, from that port
   and from another. */
static void p32_answer_lifts_addr_port_quarantine(void)
{
	kpnp_connect_ans ans;
	kpnp_addr other = sh_addr(1u, 2000u);
	sh_client c;

	closed_by_peer(&c, KPNP_LEVEL_OPEN);
	TEST_CHECK(sh_dgram(&g, &c.addr, kpnp_span_of(p32_packet, sizeof p32_packet)) == KPNP_DISCARDED);
	TEST_CHECK(sh_connect_line(&g, &c.addr, SH_LINE_P32, NULL, &ans) == KPNP_OK && ans.kind == KPNP_ANS_P32);
	TEST_CHECK(sh_dgram(&g, &c.addr, kpnp_span_of(p32_packet, sizeof p32_packet)) == KPNP_NOT_MINE);
	TEST_CHECK(sh_dgram(&g, &c.addr, sh_stream_dg(&c, KPNP_MSG_PAD, NULL, 0u)) == KPNP_DISCARDED);
	TEST_CHECK(sh_dgram(&g, &other, sh_stream_dg(&c, KPNP_MSG_PAD, NULL, 0u)) == KPNP_DISCARDED);
	TEST_CHECK(sh_destroy(&g));
}

/* 5.2 tests 3 and 4: a request answered KPNP_ANS_ACCEPT from the address and port of a connection that ended there
   lifts the address-and-port half too, and the same request again (REQ-XLOSS-001) gets the same answer. The new
   connection's HELLO comes from another port and moves it there (test 3), and a protocol 32 packet from the old
   port is then not discarded. */
static void accept_answer_lifts_addr_port_quarantine(void)
{
	kpnp_connect_ans ans;
	kpnp_addr moved = sh_addr(1u, 2000u);
	sh_client b;
	sh_client c;

	closed_by_peer(&c, KPNP_LEVEL_OPEN);
	TEST_CHECK(sh_connect_line(&g, &c.addr, SH_LINE_WORD, NULL, &ans) == KPNP_OK && ans.kind == KPNP_ANS_ACCEPT);
	memset(&b, 0, sizeof b);
	b.addr = c.addr;
	b.cid = ans.conn;
	sh_at(&g, 10u);
	TEST_CHECK(sh_connect_line(&g, &c.addr, SH_LINE_WORD, NULL, &ans) == KPNP_OK && ans.kind == KPNP_ANS_ACCEPT);
	TEST_CHECK(kpnp_conn_id_eq(ans.conn, b.cid));
	TEST_CHECK(sh_send_hello_from(&g, &b, &moved) == KPNP_OK);
	TEST_CHECK(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_CONNECTED && kpnp_conn_id_eq(g.ev.conn, b.cid));
	TEST_CHECK(sh_dgram(&g, &c.addr, kpnp_span_of(p32_packet, sizeof p32_packet)) == KPNP_NOT_MINE);
	TEST_CHECK(sh_destroy(&g));
}

/* 5.2 test 4: a refused request lifts nothing: the address and port stay quarantined. */
static void refusal_lifts_nothing(void)
{
	kpnp_connect_ans ans;
	sh_client c;

	closed_by_peer(&c, 0u);
	TEST_CHECK(sh_connect_line(&g, &c.addr, SH_LINE_P32, NULL, &ans) == KPNP_OK && ans.kind == KPNP_ANS_REFUSE);
	TEST_CHECK(sh_dgram(&g, &c.addr, kpnp_span_of(p32_packet, sizeof p32_packet)) == KPNP_DISCARDED);
	TEST_CHECK(sh_destroy(&g));
}

TEST_LIST = {
	{"create_zero_defaults", create_zero_defaults},
	{"create_budget_below_min_invalid", create_budget_below_min_invalid},
	{"create_hashfetch_needs_block_invalid", create_hashfetch_needs_block_invalid},
	{"create_ext_name_syntax_dup", create_ext_name_syntax_dup},
	{"connect_before_level_state", connect_before_level_state},
	{"connect_not_ff_invalid", connect_not_ff_invalid},
	{"connect_open_word_accept_text", connect_open_word_accept_text},
	{"connect_word_table", connect_word_table},
	{"connect_closed_level_refuse", connect_closed_level_refuse},
	{"connect_closed_level_local_no_word_p32", connect_closed_level_local_no_word_p32},
	{"refusal_len_equal_request", refusal_len_equal_request},
	{"refusal_cut_utf8", refusal_cut_utf8},
	{"refusal_silent_when_too_short", refusal_silent_when_too_short},
	{"retry_same_word_same_cid_refresh", retry_same_word_same_cid_refresh},
	{"retry_other_word_replaces_pending", retry_other_word_replaces_pending},
	{"retry_no_word_replaces_pending", retry_no_word_replaces_pending},
	{"cid_nonzero_and_collision_retry", cid_nonzero_and_collision_retry},
	{"cid_random_error_untouched", cid_random_error_untouched},
	{"pending_table_full_limit", pending_table_full_limit},
	{"quarantine_reserve_limit", quarantine_reserve_limit},
	{"pending_expires_5s", pending_expires_5s},
	{"no_datagram_before_first_received", no_datagram_before_first_received},
	{"cancel_pending_no_event_quarantined", cancel_pending_no_event_quarantined},
	{"cancel_active_state", cancel_active_state},
	{"time_backwards_invalid", time_backwards_invalid},
	{"pending_expiry_found_through_connect", pending_expiry_found_through_connect},
	{"expiry_ends_each_slot_when_due", expiry_ends_each_slot_when_due},
	{"expiry_after_scan_close", expiry_after_scan_close},
	{"expiry_after_scan_protocol_error", expiry_after_scan_protocol_error},
	{"expiry_after_scan_accept", expiry_after_scan_accept},
	{"p32_answer_lifts_addr_port_quarantine", p32_answer_lifts_addr_port_quarantine},
	{"accept_answer_lifts_addr_port_quarantine", accept_answer_lifts_addr_port_quarantine},
	{"refusal_lifts_nothing", refusal_lifts_nothing},
	{NULL, NULL}
};
