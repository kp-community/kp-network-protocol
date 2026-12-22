/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.client_front: the client's attempt up to its first datagram (4.1 to 4.4): create and what it refuses, the
   connect word and the 544-byte rule, every branch of kpnp_client_answer, poll before the answer, the HELLO in the
   first datagram, the first datagram's five seconds, and a close before the answer or before the first poll. */

#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "client_harness.h"
#include "endpoint/kpnp_client_impl.h"
#include "kpnp/codec/negotiate.h"

static ch g;

/* The request most tests count: the four bytes of all ones and a protocol 32 connect line. */
static const char request_p32[] = "\xff\xff\xff\xff" "connect 32 1234 5678 \"\\name\\x\"\n";

/* ---- create ---- */

/* A configuration of zeros selects the defaults: stream 0 gets 64 KiB beyond what the connection needs, and the
   client takes two blocks (itself and the connection's arena), the level arena none yet. */
static void create_zero_defaults(void)
{
	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_CHECK(g.c->s0_queue >= (size_t)65536u && g.c->conn_budget > g.c->s0_queue);
	TEST_CHECK(g.c->state == KPNP_CLI_NEW && g.c->ring.cap == KPNP_CLI_RING);
	TEST_CHECK(ch_alloc()->misuse == 0u && ch_alloc()->live_blocks == 2u);
	TEST_CHECK(ch_destroy(&g));
}

/* A non-zero budget below what a connection needs and 8 KiB of stream 0 is refused before anything is
   allocated. */
static void create_budget_below_min_invalid(void)
{
	kpnp_client *c = NULL;
	size_t fixed;

	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	fixed = g.c->conn_budget - g.c->s0_queue;
	TEST_CHECK(ch_destroy(&g));
	ch_config(&g);
	g.cfg.conn_arena_budget = fixed + 8191u;
	TEST_CHECK(kpnp_client_create(&g.cfg, &c) == KPNP_E_INVALID && c == NULL);
	TEST_CHECK(ch_alloc()->calls == 0u);
	g.cfg.conn_arena_budget = fixed + 8192u;
	TEST_ASSERT(kpnp_client_create(&g.cfg, &c) == KPNP_OK);
	TEST_CHECK(c->s0_queue == 8192u);
	kpnp_client_destroy(c);
	TEST_CHECK(kpnp_test_alloc_clean(ch_alloc()));
}

/* REQ-CONNECT-001: a version listed twice is refused. */
static void create_versions_repeat_invalid(void)
{
	kpnp_client *c = NULL;

	ch_config(&g);
	g.ver[1] = kpnp_proto_ver_of(1u);
	g.cfg.version_count = 2u;
	TEST_CHECK(kpnp_client_create(&g.cfg, &c) == KPNP_E_INVALID && c == NULL);
	TEST_CHECK(ch_alloc()->calls == 0u);
}

/* Each version is one this library implements: version 1 only; and 1 to 8 of them. */
static void create_version_unimplemented_invalid(void)
{
	kpnp_client *c = NULL;

	ch_config(&g);
	g.ver[0] = kpnp_proto_ver_of(2u);
	TEST_CHECK(kpnp_client_create(&g.cfg, &c) == KPNP_E_INVALID && c == NULL);
	g.ver[0] = kpnp_proto_ver_of(1u);
	g.ver[1] = kpnp_proto_ver_of(2u);
	g.cfg.version_count = 2u;
	TEST_CHECK(kpnp_client_create(&g.cfg, &c) == KPNP_E_INVALID && c == NULL);
	g.cfg.version_count = 0u;
	TEST_CHECK(kpnp_client_create(&g.cfg, &c) == KPNP_E_INVALID && c == NULL);
	g.cfg.version_count = 1u;
	TEST_CHECK(ch_alloc()->calls == 0u);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_CHECK(ch_destroy(&g));
}

/* 4.7, 12.4: KP_DRAFT_HASHFETCH_1 numbers nothing, so needs_block 1 is refused. */
static void create_hashfetch_needs_block_invalid(void)
{
	kpnp_client *c = NULL;

	ch_config(&g);
	g.ext[0].name = "KP_DRAFT_HASHFETCH_1";
	g.ext[0].needs_block = 1u;
	g.cfg.ext = g.ext;
	g.cfg.ext_count = 1u;
	TEST_CHECK(kpnp_client_create(&g.cfg, &c) == KPNP_E_INVALID && c == NULL);
	g.ext[0].needs_block = 0u;
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_CHECK(ch_destroy(&g));
}

/* 4.7: a name off the syntax, or a name twice, is refused before anything is allocated. */
static void create_ext_name_syntax_repeat(void)
{
	kpnp_client *c = NULL;

	ch_config(&g);
	g.ext[0].name = "KP_DRAFT_BEE_1";
	g.ext[1].name = "KP_TEST_1";
	g.cfg.ext = g.ext;
	g.cfg.ext_count = 2u;
	TEST_CHECK(kpnp_client_create(&g.cfg, &c) == KPNP_E_INVALID && c == NULL);
	g.ext[1].name = "KP_DRAFT_BEE_1";
	TEST_CHECK(kpnp_client_create(&g.cfg, &c) == KPNP_E_INVALID && c == NULL);
	TEST_CHECK(ch_alloc()->calls == 0u);
	g.ext[1].name = "KP_SEA_V1";
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_CHECK(ch_destroy(&g));
}

/* ---- the connect word ---- */

/* REQ-CONNECT-004, REQ-CONNECT-014, REQ-CONNECT-015: the size counts every byte of the payload; with the space and
   the six bytes of "kpnp=1", 543 and 544 bytes take the word, 545 leave it out; the latest call decides. */
static void word_543_544_545(void)
{
	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_CHECK(ch_word(&g, 536u) == KPNP_OK && g.word.len == 6u && !g.c->word_omitted);
	TEST_CHECK(ch_word(&g, 537u) == KPNP_OK && g.word.len == 6u && !g.c->word_omitted);
	TEST_CHECK(ch_word(&g, 538u) == KPNP_OK && g.word.len == 0u && g.word.text[0] == '\0' && g.c->word_omitted);
	TEST_CHECK(ch_word(&g, SIZE_MAX) == KPNP_OK && g.word.len == 0u);
	TEST_CHECK(ch_word(&g, 537u) == KPNP_OK && g.word.len == 6u && !g.c->word_omitted);
	TEST_CHECK(ch_destroy(&g));
}

/* REQ-CONNECT-009, REQ-CONNECT-012: the word is ASCII from 0x21 to 0x7E with no double quote, so it goes in
   unquoted; text holds it alone, without the space. */
static void word_text_ascii_unquoted(void)
{
	size_t i;

	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_word(&g, sizeof request_p32 - 1u) == KPNP_OK);
	TEST_CHECK(g.word.len == strlen(g.word.text) && strcmp(g.word.text, "kpnp=1") == 0);
	for (i = 0u; i < g.word.len; i++) {
		uint8_t b = (uint8_t)g.word.text[i];

		TEST_CHECK(b >= 0x21u && b <= 0x7Eu && b != (uint8_t)'"');
	}
	TEST_CHECK(g.word.pad[0] == 0u && g.word.pad[1] == 0u && g.word.pad[2] == 0u);
	TEST_CHECK(ch_destroy(&g));
}

/* REQ-CONNECT-013: one space and the word before the line feed that ends the request: the argument split finds it
   as a server does, and the request is the one kpnp_connect_word_append writes. */
static void word_inserted_found_by_split(void)
{
	uint8_t req[600];
	uint8_t want[600];
	kpnp_versions v;
	kpnp_span w;
	size_t n = sizeof request_p32 - 1u;
	size_t want_n = 0u;

	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_word(&g, n) == KPNP_OK && g.word.len == 6u);
	memcpy(req, request_p32, n - 1u);
	req[n - 1u] = (uint8_t)' ';
	memcpy(req + n, g.word.text, g.word.len);
	req[n + g.word.len] = (uint8_t)'\n';
	TEST_ASSERT(kpnp_connect_word_find(kpnp_span_of(req, n + 1u + g.word.len), &w) == KPNP_OK);
	TEST_CHECK(w.n == 6u && memcmp(w.p, "kpnp=1", 6u) == 0);
	memset(&v, 0, sizeof v);
	v.size = (uint32_t)sizeof v;
	TEST_CHECK(kpnp_connect_word_parse(w, &v) == KPNP_OK && v.count == 1u && v.v[0].v == 1u);
	TEST_ASSERT(kpnp_connect_word_append(kpnp_span_of(request_p32, n), &v, kpnp_mspan_of(want, sizeof want),
		&want_n) == KPNP_OK);
	TEST_CHECK(want_n == n + 1u + g.word.len && memcmp(want, req, want_n) == 0);
	TEST_CHECK(ch_destroy(&g));
}

/* ---- the answer ---- */

static void answer_before_word_state(void)
{
	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_CHECK(ch_answer(&g, KPNP_AIN_CLIENT_CONNECT, "client_connect") == KPNP_E_STATE);
	TEST_CHECK(ch_answer(&g, KPNP_AIN_PRINT, "No.\n") == KPNP_E_STATE);
	TEST_CHECK(ch_destroy(&g));
}

/* REQ-FALLBACK-001: protocol 32's answer: the engine goes on as protocol 32 and the attempt is over for the
   library. */
static void answer_p32_continues(void)
{
	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_word(&g, 100u) == KPNP_OK);
	TEST_CHECK(ch_answer(&g, KPNP_AIN_CLIENT_CONNECT, "client_connect") == KPNP_OK && g.aout == KPNP_AOUT_P32);
	TEST_CHECK(ch_answer(&g, KPNP_AIN_CLIENT_CONNECT, "client_connect") == KPNP_E_CLOSED);
	TEST_CHECK(ch_word(&g, 100u) == KPNP_E_CLOSED && ch_next(&g) == KPNP_E_CLOSED);
	TEST_CHECK(ch_destroy(&g));
}

/* REQ-FALLBACK-002, REQ-FALLBACK-003: tokens that are not the accept-line abandon the attempt, with no event and
   nothing sent; a new attempt is a new client. */
static void answer_abandon_tokens_then_closed(void)
{
	sh_out o;

	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_word(&g, 100u) == KPNP_OK);
	TEST_CHECK(ch_answer(&g, KPNP_AIN_CLIENT_CONNECT, "client_connect kpnp=1 cid=zz") == KPNP_OK &&
		g.aout == KPNP_AOUT_ABANDON);
	TEST_CHECK(ch_poll(&g, &o) == KPNP_E_CLOSED && ch_next(&g) == KPNP_E_CLOSED);
	TEST_CHECK(ch_destroy(&g));
	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_CHECK(ch_accept(&g) == KPNP_OK); /* the new attempt */
	TEST_CHECK(ch_destroy(&g));
}

/* An answer whose first word is not client_connect changes nothing. */
static void answer_other_ignored(void)
{
	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_word(&g, 100u) == KPNP_OK);
	TEST_CHECK(ch_answer(&g, KPNP_AIN_CLIENT_CONNECT, "challenge 1234") == KPNP_OK && g.aout == KPNP_AOUT_IGNORED);
	TEST_CHECK(g.c->state == KPNP_CLI_WORD);
	TEST_CHECK(ch_accept(&g) == KPNP_OK);
	TEST_CHECK(ch_destroy(&g));
}

/* 4.2: the accept-line opens the connection: its identifier and version, and the HELLO waiting for poll. */
static void answer_kpnp_opens(void)
{
	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_accept(&g) == KPNP_OK);
	TEST_CHECK(g.c->state == KPNP_CLI_KPNP && g.c->cid.v == CH_CID && g.c->version.v == 1u);
	TEST_CHECK(kpnp_client_wake(g.c).v <= g.now.v); /* the HELLO is waiting for poll now */
	TEST_CHECK(ch_word(&g, 100u) == KPNP_E_STATE); /* the word is decided */
	TEST_CHECK(ch_poll_all(&g) >= 1u);
	TEST_CHECK(ch_destroy(&g));
}

/* The accept-line when the word was left out: the server cannot have read one, so the attempt is abandoned. */
static void answer_tokens_without_word_abandon(void)
{
	char line[64];

	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_word(&g, 540u) == KPNP_OK && g.word.len == 0u);
	ch_accept_line(CH_CID, line);
	TEST_CHECK(ch_answer(&g, KPNP_AIN_CLIENT_CONNECT, line) == KPNP_OK && g.aout == KPNP_AOUT_ABANDON);
	TEST_CHECK(ch_destroy(&g));
}

/* REQ-XLOSS-001: the same accept-line again before the first datagram is the server's answer to the request sent
   again: ignored, and the five seconds run on from the first. */
static void answer_repeat_ignored(void)
{
	char line[64];
	sh_out o;

	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_accept(&g) == KPNP_OK);
	ch_at(&g, 1000000u);
	ch_accept_line(CH_CID, line);
	TEST_CHECK(ch_answer(&g, KPNP_AIN_CLIENT_CONNECT, line) == KPNP_OK && g.aout == KPNP_AOUT_IGNORED);
	g.now = kpnp_time_of(CH_S5 - 1u);
	(void)ch_poll_all(&g);
	TEST_CHECK(ch_next(&g) == KPNP_EMPTY);
	g.now = kpnp_time_of(CH_S5);
	TEST_CHECK(ch_poll(&g, &o) == KPNP_EMPTY);
	TEST_ASSERT(ch_next(&g) == KPNP_OK && g.ev.kind == KPNP_CEV_CLOSED);
	TEST_CHECK(g.ev.u.closed.cause == KPNP_CAUSE_TIMEOUT);
	TEST_CHECK(ch_destroy(&g));
}

/* A plain client_connect after the accept-line and before the first datagram is protocol 32's answer: the attempt
   is the engine's, and over for the library. */
static void answer_p32_after_accept_ends(void)
{
	sh_out o;

	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_accept(&g) == KPNP_OK);
	TEST_CHECK(ch_answer(&g, KPNP_AIN_CLIENT_CONNECT, "client_connect") == KPNP_OK && g.aout == KPNP_AOUT_P32);
	TEST_CHECK(ch_poll(&g, &o) == KPNP_E_CLOSED && ch_next(&g) == KPNP_E_CLOSED);
	TEST_CHECK(ch_destroy(&g));
}

/* An accept-line with another version before the first datagram: not this attempt's, so it is abandoned. */
static void answer_other_version_abandon(void)
{
	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_accept(&g) == KPNP_OK);
	TEST_CHECK(ch_answer(&g, KPNP_AIN_CLIENT_CONNECT, "client_connect kpnp=2 cid=1234abcd") == KPNP_OK &&
		g.aout == KPNP_AOUT_ABANDON);
	TEST_CHECK(ch_next(&g) == KPNP_E_CLOSED);
	TEST_CHECK(ch_destroy(&g));
}

/* A close under way ends with its CLOSED event: every answer is then ignored, protocol 32's and another
   identifier's included. */
static void close_under_way_answers_ignored(void)
{
	char line[64];
	size_t k;

	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_accept(&g) == KPNP_OK);
	TEST_CHECK(kpnp_client_close(g.c, kpnp_close_reason_of(KPNP_CLOSE_FINISHED), "") == KPNP_OK);
	TEST_CHECK(ch_answer(&g, KPNP_AIN_CLIENT_CONNECT, "client_connect") == KPNP_OK && g.aout == KPNP_AOUT_IGNORED);
	ch_accept_line(CH_CID + 1u, line);
	TEST_CHECK(ch_answer(&g, KPNP_AIN_CLIENT_CONNECT, line) == KPNP_OK && g.aout == KPNP_AOUT_IGNORED);
	TEST_CHECK(ch_answer(&g, KPNP_AIN_PRINT, "No (kpnp=2)\n") == KPNP_OK && g.aout == KPNP_AOUT_IGNORED);
	for (k = 0u; k < 10u; k++) {
		(void)ch_poll_all(&g);
		ch_at(&g, 100000u);
	}
	TEST_ASSERT(ch_next(&g) == KPNP_OK && g.ev.kind == KPNP_CEV_CLOSED);
	TEST_CHECK(g.ev.u.closed.cause == KPNP_CAUSE_CALLER);
	TEST_CHECK(ch_destroy(&g));
}

/* Another identifier before the first datagram: two connections cannot both be this attempt, so it is
   abandoned; no CLOSE and no event. */
static void answer_other_cid_abandon(void)
{
	char line[64];
	sh_out o;

	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_accept(&g) == KPNP_OK);
	ch_accept_line(CH_CID + 1u, line);
	TEST_CHECK(ch_answer(&g, KPNP_AIN_CLIENT_CONNECT, line) == KPNP_OK && g.aout == KPNP_AOUT_ABANDON);
	TEST_CHECK(ch_poll(&g, &o) == KPNP_E_CLOSED && ch_next(&g) == KPNP_E_CLOSED);
	TEST_CHECK(ch_destroy(&g));
}

/* REQ-XLOSS-004: once a datagram has been received, every client_connect is ignored, protocol 32's included. */
static void answer_after_datagram_ignored(void)
{
	char line[64];

	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_connected(&g) == KPNP_OK);
	ch_accept_line(CH_CID + 1u, line);
	TEST_CHECK(ch_answer(&g, KPNP_AIN_CLIENT_CONNECT, line) == KPNP_OK && g.aout == KPNP_AOUT_IGNORED);
	TEST_CHECK(ch_answer(&g, KPNP_AIN_CLIENT_CONNECT, "client_connect") == KPNP_OK && g.aout == KPNP_AOUT_IGNORED);
	TEST_CHECK(ch_answer(&g, KPNP_AIN_PRINT, "No (kpnp=2)\n") == KPNP_OK && g.aout == KPNP_AOUT_IGNORED);
	TEST_CHECK(g.c->state == KPNP_CLI_KPNP);
	TEST_CHECK(ch_destroy(&g));
}

/* REQ-FALLBACK-007: a refusal that lists no version the client implements stops the attempt. */
static void refusal_no_common_version_stop(void)
{
	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_word(&g, 100u) == KPNP_OK);
	TEST_CHECK(ch_answer(&g, KPNP_AIN_PRINT, "This server needs a newer client (kpnp=2,3)\n") == KPNP_OK &&
		g.aout == KPNP_AOUT_STOP);
	TEST_CHECK(ch_word(&g, 100u) == KPNP_E_CLOSED);
	TEST_CHECK(ch_destroy(&g));
}

/* REQ-FALLBACK-018: a refusal after a request that had no room for the word stops the attempt, a common version
   or not. */
static void refusal_after_omitted_word_stop(void)
{
	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_word(&g, 540u) == KPNP_OK && g.word.len == 0u);
	TEST_CHECK(ch_answer(&g, KPNP_AIN_PRINT, "This server needs a newer client (kpnp=1)\n") == KPNP_OK &&
		g.aout == KPNP_AOUT_STOP);
	TEST_CHECK(ch_destroy(&g));
}

/* A refusal with a version in common, the word sent: asking again can cure it, so it is ignored. */
static void refusal_common_version_ignored(void)
{
	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_word(&g, 100u) == KPNP_OK);
	TEST_CHECK(ch_answer(&g, KPNP_AIN_PRINT, "Try again (kpnp=1)\n") == KPNP_OK && g.aout == KPNP_AOUT_IGNORED);
	TEST_CHECK(ch_accept(&g) == KPNP_OK);
	TEST_CHECK(ch_destroy(&g));
}

/* A print with no refusal-end is no refusal: ignored, even after a word left out. */
static void print_without_refusal_end_ignored(void)
{
	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_word(&g, 540u) == KPNP_OK && g.word.len == 0u);
	TEST_CHECK(ch_answer(&g, KPNP_AIN_PRINT, "Server is full.\n") == KPNP_OK && g.aout == KPNP_AOUT_IGNORED);
	TEST_CHECK(g.c->state == KPNP_CLI_WORD);
	TEST_CHECK(ch_destroy(&g));
}

/* 4.3: the refusal-end's line feed may be missing. */
static void refusal_end_without_lf(void)
{
	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_word(&g, 100u) == KPNP_OK);
	TEST_CHECK(ch_answer(&g, KPNP_AIN_PRINT, "Newer client needed (kpnp=2)") == KPNP_OK &&
		g.aout == KPNP_AOUT_STOP);
	TEST_CHECK(ch_destroy(&g));
}

/* ---- the first datagram ---- */

/* REQ-CONNECT-005: nothing is sent before the accepting answer. */
static void poll_empty_before_answer(void)
{
	sh_out o;

	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_CHECK(ch_poll(&g, &o) == KPNP_EMPTY && o.n == 0u);
	TEST_ASSERT(ch_word(&g, 100u) == KPNP_OK);
	TEST_CHECK(ch_poll(&g, &o) == KPNP_EMPTY && o.n == 0u);
	TEST_CHECK(ch_answer(&g, KPNP_AIN_PRINT, "Try again (kpnp=1)\n") == KPNP_OK);
	TEST_CHECK(ch_poll(&g, &o) == KPNP_EMPTY && o.n == 0u);
	TEST_CHECK(kpnp_time_eq(kpnp_client_wake(g.c), kpnp_time_of(KPNP_TIME_NEVER)));
	TEST_CHECK(ch_destroy(&g));
}

/* REQ-HELLO-001: the first datagram carries stream 0 from offset zero, and it begins with the HELLO. */
static void first_datagram_hello_offset0(void)
{
	uint64_t stream = 9u;
	uint64_t off = 9u;
	uint64_t type = 0u;
	sh_out o;

	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_accept(&g) == KPNP_OK);
	TEST_ASSERT(ch_poll(&g, &o) == KPNP_OK);
	TEST_CHECK(sh_count(&o, kpnp_conn_id_of(CH_CID), KPNP_MSG_STREAM) >= 1u);
	TEST_CHECK(ch_first_stream(&o, &stream, &off, &type));
	TEST_CHECK(stream == 0u && off == 0u && type == KPNP_MSG_HELLO);
	TEST_CHECK(ch_destroy(&g));
}

/* REQ-XLOSS-003: no datagram from the server: open at 4.999999 s, closed at 5 s with TIMEOUT, reason 0, and no
   CLOSE sent then or after. */
static void timeout_4_999999_vs_5(void)
{
	sh_out o;

	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_accept(&g) == KPNP_OK);
	(void)ch_poll_all(&g);
	ch_at(&g, CH_S5 - 1u);
	while (ch_poll(&g, &o) == KPNP_OK) {
		TEST_CHECK(sh_count(&o, kpnp_conn_id_of(CH_CID), KPNP_MSG_CLOSE) == 0u);
	}
	TEST_CHECK(ch_next(&g) == KPNP_EMPTY && g.c->state == KPNP_CLI_KPNP);
	ch_at(&g, 1u);
	TEST_CHECK(ch_poll(&g, &o) == KPNP_EMPTY && o.n == 0u);
	TEST_ASSERT(ch_next(&g) == KPNP_OK && g.ev.kind == KPNP_CEV_CLOSED);
	TEST_CHECK(g.ev.u.closed.cause == KPNP_CAUSE_TIMEOUT && g.ev.u.closed.reason.v == 0u);
	TEST_CHECK(g.ev.u.closed.text.n == 0u && g.ev.u.closed.by_peer == 0u && g.ev.u.closed.summary != NULL);
	TEST_CHECK(g.c->sum.sum.close_diag == KPNP_DIAG_CONNECT_TIMEOUT);
	TEST_CHECK(ch_poll(&g, &o) == KPNP_E_CLOSED);
	TEST_CHECK(ch_destroy(&g));
}

/* The five seconds are found by any call with now: a datagram that comes too late finds the connection ended. */
static void timeout_found_by_datagram(void)
{
	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_accept(&g) == KPNP_OK);
	ch_at(&g, CH_S5);
	TEST_CHECK(ch_send_hello(&g) == KPNP_E_CLOSED);
	TEST_ASSERT(ch_next(&g) == KPNP_OK && g.ev.kind == KPNP_CEV_CLOSED);
	TEST_CHECK(g.ev.u.closed.cause == KPNP_CAUSE_TIMEOUT);
	TEST_CHECK(ch_destroy(&g));
}

/* 5.5: wake gives the first datagram's five seconds at the latest, and never before the answer; once a datagram
   is received they no longer count. */
static void wake_deadline(void)
{
	size_t k;

	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_CHECK(kpnp_time_eq(kpnp_client_wake(g.c), kpnp_time_of(KPNP_TIME_NEVER)));
	TEST_ASSERT(ch_accept(&g) == KPNP_OK);
	/* polled only at its wake, the client reaches its time-out at the answer + 5 s */
	for (k = 0u; k < 200u && g.c->state == KPNP_CLI_KPNP; k++) {
		TEST_CHECK(kpnp_client_wake(g.c).v <= CH_S5);
		g.now = kpnp_client_wake(g.c);
		(void)ch_poll_all(&g);
	}
	TEST_ASSERT(ch_next(&g) == KPNP_OK && g.ev.kind == KPNP_CEV_CLOSED);
	TEST_CHECK(g.ev.u.closed.cause == KPNP_CAUSE_TIMEOUT && g.now.v == CH_S5);
	TEST_CHECK(ch_destroy(&g));
	/* a close under way: the five seconds no longer count, and its own end comes at its wake */
	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_accept(&g) == KPNP_OK);
	ch_at(&g, 1000000u);
	TEST_ASSERT(kpnp_client_close(g.c, kpnp_close_reason_of(KPNP_CLOSE_FINISHED), "") == KPNP_OK);
	for (k = 0u; k < 200u && g.c->state == KPNP_CLI_KPNP; k++) {
		g.now = kpnp_client_wake(g.c);
		(void)ch_poll_all(&g);
	}
	TEST_ASSERT(ch_next(&g) == KPNP_OK && g.ev.kind == KPNP_CEV_CLOSED);
	TEST_CHECK(g.ev.u.closed.cause == KPNP_CAUSE_CALLER);
	TEST_CHECK(ch_destroy(&g));
	/* after the first datagram */
	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_accept(&g) == KPNP_OK);
	(void)ch_poll_all(&g);
	ch_at(&g, 1000u);
	TEST_ASSERT(ch_send_hello(&g) == KPNP_OK);
	(void)ch_drain(&g, 0u);
	(void)ch_poll_all(&g);
	TEST_CHECK(kpnp_client_wake(g.c).v > g.now.v);
	g.now = kpnp_client_wake(g.c);
	(void)ch_poll_all(&g);
	TEST_CHECK(ch_next(&g) == KPNP_EMPTY && g.c->state == KPNP_CLI_KPNP); /* no time-out at its wake */
	TEST_CHECK(ch_destroy(&g));
}

/* ---- close before the connection runs ---- */

/* Before the accepting answer nothing was sent, so a close sends nothing: its CLOSED event follows at once. A
   reason of an extension's block is refused there (none is active). */
static void close_before_answer_no_datagram(void)
{
	sh_out o;

	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_word(&g, 100u) == KPNP_OK);
	TEST_CHECK(kpnp_client_close(g.c, kpnp_close_reason_of(KPNP_EXT_BASE_MIN), "") == KPNP_E_INVALID);
	TEST_CHECK(kpnp_client_close(g.c, kpnp_close_reason_of(KPNP_CLOSE_FINISHED), "bye") == KPNP_OK);
	TEST_CHECK(ch_poll(&g, &o) == KPNP_EMPTY && o.n == 0u);
	TEST_CHECK(kpnp_client_close(g.c, kpnp_close_reason_of(KPNP_CLOSE_FINISHED), "") == KPNP_E_CLOSED);
	TEST_ASSERT(ch_next(&g) == KPNP_OK && g.ev.kind == KPNP_CEV_CLOSED);
	TEST_CHECK(g.ev.u.closed.cause == KPNP_CAUSE_CALLER && g.ev.u.closed.reason.v == KPNP_CLOSE_FINISHED);
	TEST_CHECK(g.ev.u.closed.text.n == 3u && memcmp(g.ev.u.closed.text.p, "bye", 3u) == 0);
	TEST_CHECK(ch_next(&g) == KPNP_E_CLOSED && ch_poll(&g, &o) == KPNP_E_CLOSED);
	TEST_CHECK(ch_destroy(&g));
}

/* REQ-HELLO-001, REQ-CLOSE-015: a close after the answer and before the first poll: the first datagram holds only
   the CLOSE, and the five seconds of the first datagram no longer count. */
static void close_before_first_poll_bare_close(void)
{
	uint64_t stream = 0u;
	uint64_t off = 0u;
	uint64_t type = 0u;
	uint64_t reason = 99u;
	sh_out o;

	ch_config(&g);
	TEST_ASSERT(ch_create(&g) == KPNP_OK);
	TEST_ASSERT(ch_accept(&g) == KPNP_OK);
	TEST_CHECK(kpnp_client_close(g.c, kpnp_close_reason_of(KPNP_CLOSE_FINISHED), "") == KPNP_OK);
	TEST_ASSERT(ch_poll(&g, &o) == KPNP_OK);
	TEST_CHECK(sh_count(&o, kpnp_conn_id_of(CH_CID), KPNP_MSG_CLOSE) == 1u);
	TEST_CHECK(!ch_first_stream(&o, &stream, &off, &type));
	TEST_CHECK(ch_close_reason(&o, &reason) && reason == KPNP_CLOSE_FINISHED);
	(void)ch_poll_all(&g);
	ch_at(&g, CH_S5);
	(void)ch_poll_all(&g);
	TEST_ASSERT(ch_next(&g) == KPNP_OK && g.ev.kind == KPNP_CEV_CLOSED);
	TEST_CHECK(g.ev.u.closed.cause == KPNP_CAUSE_CALLER);
	TEST_CHECK(ch_destroy(&g));
}

TEST_LIST = {
	{"create_zero_defaults", create_zero_defaults},
	{"create_budget_below_min_invalid", create_budget_below_min_invalid},
	{"create_versions_repeat_invalid", create_versions_repeat_invalid},
	{"create_version_unimplemented_invalid", create_version_unimplemented_invalid},
	{"create_hashfetch_needs_block_invalid", create_hashfetch_needs_block_invalid},
	{"create_ext_name_syntax_repeat", create_ext_name_syntax_repeat},
	{"word_543_544_545", word_543_544_545},
	{"word_text_ascii_unquoted", word_text_ascii_unquoted},
	{"word_inserted_found_by_split", word_inserted_found_by_split},
	{"answer_before_word_state", answer_before_word_state},
	{"answer_p32_continues", answer_p32_continues},
	{"answer_abandon_tokens_then_closed", answer_abandon_tokens_then_closed},
	{"answer_other_ignored", answer_other_ignored},
	{"answer_kpnp_opens", answer_kpnp_opens},
	{"answer_tokens_without_word_abandon", answer_tokens_without_word_abandon},
	{"answer_repeat_ignored", answer_repeat_ignored},
	{"answer_p32_after_accept_ends", answer_p32_after_accept_ends},
	{"answer_other_version_abandon", answer_other_version_abandon},
	{"close_under_way_answers_ignored", close_under_way_answers_ignored},
	{"answer_other_cid_abandon", answer_other_cid_abandon},
	{"answer_after_datagram_ignored", answer_after_datagram_ignored},
	{"refusal_no_common_version_stop", refusal_no_common_version_stop},
	{"refusal_after_omitted_word_stop", refusal_after_omitted_word_stop},
	{"refusal_common_version_ignored", refusal_common_version_ignored},
	{"print_without_refusal_end_ignored", print_without_refusal_end_ignored},
	{"refusal_end_without_lf", refusal_end_without_lf},
	{"poll_empty_before_answer", poll_empty_before_answer},
	{"first_datagram_hello_offset0", first_datagram_hello_offset0},
	{"timeout_4_999999_vs_5", timeout_4_999999_vs_5},
	{"timeout_found_by_datagram", timeout_found_by_datagram},
	{"wake_deadline", wake_deadline},
	{"close_before_answer_no_datagram", close_before_answer_no_datagram},
	{"close_before_first_poll_bare_close", close_before_first_poll_bare_close},
	{NULL, NULL}
};
