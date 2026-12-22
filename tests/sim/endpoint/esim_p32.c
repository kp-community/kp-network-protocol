/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Connectionless packets and protocol 32 in the endpoint simulator (esim_world.h): the server's engine answering
   connect requests, its own table of protocol 32 clients, and the protocol 32 peers. The checks of the answers
   are written from 4.2 and 4.3. */

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "esim_world.h"

#define ALL_ONES_BYTES 4u
#define PRINT_HEAD "print\n"
#define PRINT_HEAD_BYTES 6u
#define ACCEPT_WORD "client_connect"
#define ACCEPT_WORD_BYTES 14u
/* 4.3: the refusal-end of a server that implements version 1. */
#define REFUSAL_END " (kpnp=1)\n"
#define REFUSAL_END_BYTES 10u
/* A sequenced packet of protocol 32 from a client: sequence, acknowledgement, the port value, one byte. */
#define P32_PACKET_BYTES 11u
#define P32_QPORT_AT 8u
#define P32_REPLY_BYTES 9u
/* 4.1: the connect word, its versions (1 to 999, at most eight), and the argument it may be first (the command
   name is argument 0, the protocol number 1, the user information string 4). */
#define CONNECT_WORD_PREFIX "kpnp="
#define CONNECT_WORD_PREFIX_BYTES 5u
#define VERSION_DIGITS_MAX 3u
#define VERSIONS_MAX 8u
#define WORD_FIRST_ARG 5u

static uint32_t le32_at(const uint8_t *b)
{
	return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
}

static void put_le32(uint8_t *b, uint32_t v)
{
	b[0] = (uint8_t)v;
	b[1] = (uint8_t)(v >> 8);
	b[2] = (uint8_t)(v >> 16);
	b[3] = (uint8_t)(v >> 24);
}

/* The next argument of the line b[0, n) from *at, by the argument split of 4.1.1: true with its bytes in
   [*start, *end), or false at the end of the line. */
static bool next_arg(const uint8_t *b, size_t n, size_t *at, size_t *start, size_t *end)
{
	size_t i = *at;

	while (i < n && b[i] >= 0x01u && b[i] <= 0x20u) {
		i++;
	}
	if (i >= n || (i + 1u < n && b[i] == '/' && b[i + 1u] == '/')) {
		return false;
	}
	if (b[i] == '"') {
		*start = ++i;
		while (i < n && b[i] != '"') {
			i++;
		}
		*end = i;
		*at = i < n ? i + 1u : i;
		return true;
	}
	*start = i;
	while (i < n && !(b[i] >= 0x01u && b[i] <= 0x20u)) {
		i++;
	}
	*end = i;
	*at = i;
	return true;
}

/* A connect-word of 4.1 (b[0, n) begins with "kpnp=") that matches the grammar and lists version 1. */
static bool word_lists_version1(const uint8_t *b, size_t n)
{
	size_t i = CONNECT_WORD_PREFIX_BYTES;
	uint32_t versions = 0u;
	bool one = false;

	for (;;) {
		size_t first = i;
		uint32_t v = 0u;

		while (i < n && b[i] >= '0' && b[i] <= '9' && i - first < VERSION_DIGITS_MAX) {
			v = v * 10u + (uint32_t)(b[i] - '0');
			i++;
		}
		if (i == first || b[first] == '0' || ++versions > VERSIONS_MAX) {
			return false;
		}
		one = one || v == 1u;
		if (i == n) {
			return one;
		}
		if (b[i] != ',') {
			return false;
		}
		i++;
	}
}

/* Whether the request asks for version 1 (4.1): its line (after the four bytes of all ones, up to the first line
   feed, zero byte or 0xFF) has, from its fifth argument on, a first argument that begins with "kpnp=", and that
   word matches the grammar and lists version 1. The command name is not counted. */
static bool asks_version1(const uint8_t *req, size_t n)
{
	const uint8_t *line;
	size_t len = 0u;
	size_t at = 0u;
	size_t start = 0u;
	size_t end = 0u;
	uint32_t k;

	if (n < ALL_ONES_BYTES) {
		return false;
	}
	line = req + ALL_ONES_BYTES;
	while (ALL_ONES_BYTES + len < n && line[len] != '\n' && line[len] != 0u && line[len] != 0xFFu) {
		len++;
	}
	for (k = 0u; next_arg(line, len, &at, &start, &end); k++) {
		if (k >= WORD_FIRST_ARG && end - start >= CONNECT_WORD_PREFIX_BYTES &&
			memcmp(line + start, CONNECT_WORD_PREFIX, CONNECT_WORD_PREFIX_BYTES) == 0) {
			return word_lists_version1(line + start, end - start);
		}
	}
	return false;
}

/* The text for the user a refusal to a request of req_n bytes carries: the longest start of text that fits, cut
   back to the start of a character (4.3: shortened as far as the length requires, no UTF-8 sequence cut). */
static size_t refusal_fit(const char *text, size_t text_n, size_t req_n)
{
	size_t head = ALL_ONES_BYTES + PRINT_HEAD_BYTES + REFUSAL_END_BYTES;
	size_t n = req_n > head ? req_n - head : 0u;

	if (n >= text_n) {
		return text_n;
	}
	while (n > 0u && ((uint8_t)text[n] & 0xC0u) == 0x80u) {
		n--;
	}
	return n;
}

/* 4.2: "client_connect kpnp=1 cid=" and eight lower-case hex digits of the identifier, no line feed. */
static void check_accept(esim_world *w, esim_peer *p, const kpnp_connect_ans *a, const uint8_t *req, size_t n)
{
	char want[64];

	snprintf(want, sizeof want, " kpnp=1 cid=%08" PRIx32, a->conn.v);
	if (a->len != strlen(want) || memcmp(a->text, want, a->len) != 0) {
		esim_breach(w, "%s: the accept tokens are not those of 4.2 for %08" PRIx32, p->cfg->name, a->conn.v);
	}
	if (!asks_version1(req, n)) {
		esim_breach(w, "%s: tokens for a request without the word", p->cfg->name);
	}
}

/* 4.3: the refusal's form, its length against the request's, and its text against the configured one, cut no
   further than the length and a whole last character require. */
static void check_refusal(esim_world *w, esim_peer *p, const kpnp_connect_ans *a, size_t req_n)
{
	const char *cfg = w->sc->server.refusal;
	size_t user_n = a->len >= REFUSAL_END_BYTES ? a->len - REFUSAL_END_BYTES : 0u;
	size_t want = refusal_fit(cfg, strlen(cfg), req_n);

	if (ALL_ONES_BYTES + PRINT_HEAD_BYTES + (size_t)a->len > req_n) {
		esim_breach(w, "%s: a refusal of %u bytes of text to a request of %zu", p->cfg->name, a->len, req_n);
	}
	if (a->len < REFUSAL_END_BYTES || memcmp(a->text + user_n, REFUSAL_END, REFUSAL_END_BYTES) != 0) {
		esim_breach(w, "%s: the refusal does not end with the refusal-end", p->cfg->name);
		return;
	}
	if (memchr(a->text, 0, a->len) != NULL || memchr(a->text, 0xFF, a->len) != NULL) {
		esim_breach(w, "%s: a zero byte or 0xFF in the refusal", p->cfg->name);
	}
	if (user_n != want || memcmp(a->text, cfg, user_n) != 0) {
		esim_breach(w, "%s: the refusal's text has %zu bytes, not the %zu of the configured one that fit", p->cfg->name,
			user_n, want);
	}
}

static void send_text(esim_world *w, esim_peer *p, const char *head, size_t head_n, const char *text, size_t n)
{
	uint8_t b[ESIM_REQ_BYTES + 32u];

	if (ALL_ONES_BYTES + head_n + n > sizeof b) {
		esim_breach(w, "%s: an answer too long for the engine", p->cfg->name);
		return;
	}
	memset(b, 0xFF, ALL_ONES_BYTES);
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): packet bytes; a connectionless packet has no zero */
	memcpy(b + ALL_ONES_BYTES, head, head_n);
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): packet bytes, as above */
	memcpy(b + ALL_ONES_BYTES + head_n, text, n);
	esim_send(w, p, 1u, b, ALL_ONES_BYTES + head_n + n);
}

static void engine_accept(esim_world *w, esim_peer *p, const kpnp_connect_ans *a)
{
	uint32_t i;

	p->res.s_answers++;
	p->res.s_answer_at = w->now;
	if (p->has_cid && p->cid.v == a->conn.v && p->srv_live) {
		return;
	}
	esim_check_new_cid(w, a->conn);
	for (i = 0u; i < w->sc->npeers; i++) {
		const esim_peer *o = &w->peer[i];

		if (o != p && o->srv_live && o->cid.v == a->conn.v) {
			esim_breach(w, "%s: identifier %08" PRIx32 " is %s's", p->cfg->name, a->conn.v, o->cfg->name);
		}
	}
	p->cid = a->conn;
	p->has_cid = true;
	p->srv_live = true;
	p->srv_got = false;
	p->srv_connected = false;
	p->has_high = false;
	p->srv_endings = 0u;
	p->has_s_pull = false;
	p->res.s_cids++;
}

void esim_engine_connless(esim_world *w, esim_peer *p, const kpnp_addr *from, const uint8_t *b, size_t n)
{
	kpnp_connect_req q;
	kpnp_connect_ans a;
	kpnp_result r;

	if (n < ALL_ONES_BYTES + 7u || memcmp(b + ALL_ONES_BYTES, "connect", 7u) != 0) {
		return;
	}
	p->res.s_requests++;
	memset(&q, 0, sizeof q);
	q.size = (uint32_t)sizeof q;
	q.request = kpnp_span_of(b, n);
	q.from = from;
	q.refusal_text = w->sc->server.refusal;
	memset(&a, 0, sizeof a);
	a.size = (uint32_t)sizeof a;
	r = kpnp_server_connect(w->s, &q, kpnp_time_of(w->now), &a);
	esim_line(w, "s connect %s r=%d kind=%u cid=%08" PRIx32 " len=%u", p->cfg->name, (int)r, a.kind, a.conn.v, a.len);
	if (r != KPNP_OK) {
		return;
	}
	switch (a.kind) {
	case KPNP_ANS_ACCEPT:
		check_accept(w, p, &a, b, n);
		engine_accept(w, p, &a);
		send_text(w, p, ACCEPT_WORD, ACCEPT_WORD_BYTES, a.text, a.len);
		break;
	case KPNP_ANS_P32:
		p->res.s_p32++;
		if (a.len != 0u) {
			esim_breach(w, "%s: a protocol 32 answer with text", p->cfg->name);
		}
		p->p32_known = true;
		send_text(w, p, ACCEPT_WORD, ACCEPT_WORD_BYTES, "", 0u);
		break;
	case KPNP_ANS_REFUSE:
		p->res.s_refusals++;
		check_refusal(w, p, &a, n);
		send_text(w, p, PRINT_HEAD, PRINT_HEAD_BYTES, a.text, a.len);
		break;
	default:
		p->res.s_silent++;
		break;
	}
	if ((a.kind == KPNP_ANS_SILENT) != (ALL_ONES_BYTES + PRINT_HEAD_BYTES + REFUSAL_END_BYTES > n) &&
		(a.kind == KPNP_ANS_SILENT || a.kind == KPNP_ANS_REFUSE)) {
		esim_breach(w, "%s: silent is for a request shorter than the refusal-end alone (%zu bytes)", p->cfg->name, n);
	}
}

void esim_engine_p32(esim_world *w, esim_peer *p, const kpnp_addr *from, const uint8_t *b, size_t n)
{
	uint8_t reply[P32_REPLY_BYTES];
	uint32_t qport;

	if (p->cfg->kind != ESIM_PEER_P32 || !p->p32_known || n < P32_PACKET_BYTES) {
		esim_line(w, "s engine drops a packet from port %u", (unsigned)from->port);
		return;
	}
	qport = (uint32_t)b[P32_QPORT_AT] | (uint32_t)b[P32_QPORT_AT + 1u] << 8;
	if (qport != p->cfg->qport) {
		esim_line(w, "s engine drops a packet of port value %u", (unsigned)qport);
		return;
	}
	put_le32(reply, le32_at(b));
	put_le32(reply + 4, le32_at(b));
	reply[8] = 0u;
	esim_send(w, p, 1u, reply, sizeof reply);
}

void esim_p32_connect(esim_world *w, esim_peer *p)
{
	uint8_t b[ESIM_REQ_BYTES];
	char text[ESIM_TEXT_BYTES + 64u];
	int len;
	size_t n;

	if (p->cfg->line[0] != '\0') {
		len = snprintf(text, sizeof text, "%s\n", p->cfg->line);
	} else {
		len = snprintf(text, sizeof text, "connect 32 %u 5678 \"\\name\\%s\"\n", p->cfg->qport, p->cfg->name);
	}
	n = len > 0 ? (size_t)len : 0u;
	if (ALL_ONES_BYTES + n > sizeof b) {
		esim_breach(w, "%s: the request is too long", p->cfg->name);
		return;
	}
	memset(b, 0xFF, ALL_ONES_BYTES);
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): packet bytes; the request ends with its line feed */
	memcpy(b + ALL_ONES_BYTES, text, n);
	p->res.p_request_len = ALL_ONES_BYTES + n;
	p->asked = true;
	esim_send(w, p, 0u, b, ALL_ONES_BYTES + n);
}

void esim_p32_receive(esim_world *w, esim_peer *p, const uint8_t *b, size_t n)
{
	if (n >= ALL_ONES_BYTES + ACCEPT_WORD_BYTES && memcmp(b, "\xff\xff\xff\xff" ACCEPT_WORD, 18u) == 0) {
		p->res.p_answers++;
		if (!p->p32_on) {
			p->p32_on = true;
			p->p32_next = w->now;
		}
	} else if (n >= ALL_ONES_BYTES + PRINT_HEAD_BYTES && memcmp(b, "\xff\xff\xff\xff" PRINT_HEAD, 10u) == 0) {
		p->res.p_prints++;
		p->res.p_print_len = n;
	} else {
		p->res.p_replies++;
	}
	esim_line(w, "%s receives len=%zu", p->cfg->name, n);
}

void esim_p32_turn(esim_world *w, esim_peer *p)
{
	uint8_t b[P32_PACKET_BYTES];

	while (p->p32_on && p->res.p_sent < p->cfg->packets && w->now >= p->p32_next) {
		p->p32_seq++;
		put_le32(b, p->p32_seq);
		put_le32(b + 4, p->p32_seq - 1u);
		b[P32_QPORT_AT] = (uint8_t)p->cfg->qport;
		b[P32_QPORT_AT + 1u] = (uint8_t)(p->cfg->qport >> 8);
		b[10] = 1u;
		p->res.p_sent++;
		p->p32_next += p->cfg->every;
		esim_send(w, p, 0u, b, sizeof b);
	}
}

uint64_t esim_p32_wake(const esim_peer *p)
{
	return p->p32_on && p->res.p_sent < p->cfg->packets ? p->p32_next : UINT64_MAX;
}
