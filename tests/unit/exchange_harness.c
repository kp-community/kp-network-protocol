/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The connect exchange between the harnesses (exchange_harness.h). */

#include "exchange_harness.h"

#include <string.h>

/* The request line the client's engine sends, before the word; the word and a line feed follow it. */
static const char request_line[] = "\xff\xff\xff\xff"
                                   "connect 32 1234 5678 \"\\name\\x\"";

kpnp_result xh_request_make(ch *c, const kpnp_addr *from, xh_request *r)
{
	size_t n = sizeof request_line - 1u;
	kpnp_result res = ch_word(c, n + 1u); /* the line feed counts in the request */

	if (res != KPNP_OK) {
		return res;
	}
	if (n + 2u + c->word.len > sizeof r->b) {
		return KPNP_E_RANGE;
	}
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): packet bytes, the word follows */
	memcpy(r->b, request_line, n);
	r->b[n] = (uint8_t)' ';
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): packet bytes, the line feed follows */
	memcpy(r->b + n + 1u, c->word.text, c->word.len);
	r->b[n + 1u + c->word.len] = (uint8_t)'\n';
	memset(&r->q, 0, sizeof r->q);
	r->q.size = (uint32_t)sizeof r->q;
	r->q.request = kpnp_span_of(r->b, n + 2u + c->word.len);
	r->q.from = from;
	return KPNP_OK;
}

kpnp_result xh_answer_take(ch *c, const kpnp_connect_ans *ans, kpnp_conn_id *cid)
{
	char line[KPNP_ANSWER_TEXT_MAX + 16u];
	kpnp_result res;

	if (ans->kind != KPNP_ANS_ACCEPT) {
		return KPNP_E_STATE;
	}
	*cid = ans->conn;
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): the next copy adds the tokens and the zero */
	memcpy(line, "client_connect", 14u);
	memcpy(line + 14u, ans->text, (size_t)ans->len + 1u);
	res = ch_answer(c, KPNP_AIN_CLIENT_CONNECT, line);
	return res == KPNP_OK && c->aout != KPNP_AOUT_KPNP ? KPNP_E_STATE : res;
}

kpnp_result xh_connect(sh *s, ch *c, const kpnp_addr *from, kpnp_conn_id *cid)
{
	xh_request r;
	kpnp_connect_ans ans;
	kpnp_result res = xh_request_make(c, from, &r);

	if (res != KPNP_OK) {
		return res;
	}
	memset(&ans, 0, sizeof ans);
	ans.size = (uint32_t)sizeof ans;
	res = kpnp_server_connect(s->s, &r.q, s->now, &ans);
	return res == KPNP_OK ? xh_answer_take(c, &ans, cid) : res;
}

size_t xh_url_list(uint8_t *out, const char *const *urls, size_t n)
{
	size_t at = 0u;
	size_t i;

	out[at++] = (uint8_t)n;
	for (i = 0u; i < n; i++) {
		size_t len = strlen(urls[i]);

		out[at++] = (uint8_t)len;
		memcpy(out + at, urls[i], len);
		at += len;
	}
	return at;
}
