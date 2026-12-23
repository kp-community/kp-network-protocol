/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The connectionless packets of the connect exchange (kpnp_test_oob.h). */

#include "kpnp_test_oob.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#define CONNECT_WORD "connect"
#define ACCEPT_WORD "client_connect"
#define PRINT_HEAD "print\n"
#define GETCHALLENGE_WORD "getchallenge"
#define CHALLENGE_WORD "challenge"
#define PROTOCOL_NUMBER 32u

/* sizeof of a string literal, less its zero byte */
#define LIT_BYTES(s) (sizeof(s) - 1u)

/* A packet being written: bytes go in while they fit, and ok stays true. */
typedef struct oob_out {
	uint8_t *p;
	size_t cap;
	size_t n;
	bool ok;
} oob_out;

static oob_out out_begin(uint8_t *p, size_t cap)
{
	oob_out o;

	o.p = p;
	o.cap = p != NULL ? cap : 0u;
	o.n = 0u;
	o.ok = p != NULL && cap >= KPNP_OOB_PREFIX_BYTES;
	if (o.ok) {
		memset(p, 0xFF, KPNP_OOB_PREFIX_BYTES);
		o.n = KPNP_OOB_PREFIX_BYTES;
	}
	return o;
}

static void put(oob_out *o, const void *b, size_t n)
{
	if (!o->ok || n > o->cap - o->n) {
		o->ok = false;
		return;
	}
	if (n != 0u) {
		memcpy(o->p + o->n, b, n);
	}
	o->n += n;
}

static void put_str(oob_out *o, const char *s)
{
	put(o, s, strlen(s));
}

static size_t out_end(const oob_out *o)
{
	return o->ok ? o->n : 0u;
}

static bool starts_with(kpnp_span d, size_t at, const char *text, size_t n)
{
	return d.p != NULL && d.n >= at && d.n - at >= n && memcmp(d.p + at, text, n) == 0;
}

bool kpnp_oob_is(kpnp_span d)
{
	return starts_with(d, 0u, "\xff\xff\xff\xff", KPNP_OOB_PREFIX_BYTES);
}

bool kpnp_oob_is_connect(kpnp_span d)
{
	return kpnp_oob_is(d) && starts_with(d, KPNP_OOB_PREFIX_BYTES, CONNECT_WORD, LIT_BYTES(CONNECT_WORD));
}

bool kpnp_oob_is_getchallenge(kpnp_span d)
{
	return kpnp_oob_is(d) && starts_with(d, KPNP_OOB_PREFIX_BYTES, GETCHALLENGE_WORD, LIT_BYTES(GETCHALLENGE_WORD));
}

/* The packet of the prefix, the head (a string) and the text. */
static size_t wrap(uint8_t *out, size_t cap, const char *head, kpnp_span text)
{
	oob_out o = out_begin(out, cap);

	put_str(&o, head);
	put(&o, text.p, text.n);
	return out_end(&o);
}

size_t kpnp_oob_getchallenge(uint8_t *out, size_t cap)
{
	return wrap(out, cap, GETCHALLENGE_WORD "\n", kpnp_span_of(NULL, 0u));
}

size_t kpnp_oob_challenge(uint8_t *out, size_t cap, int32_t challenge)
{
	char text[24];
	int n = snprintf(text, sizeof text, CHALLENGE_WORD " %" PRId32, challenge);

	return n > 0 ? wrap(out, cap, "", kpnp_span_of(text, (size_t)n)) : 0u;
}

/* ---- reading numbers of a packet's text ---- */

/* Whether the byte at d[at] ends a token: the end of d, a space, a line feed or a zero byte. */
static bool token_end(kpnp_span d, size_t at)
{
	return at >= d.n || d.p[at] == ' ' || d.p[at] == '\n' || d.p[at] == 0u;
}

/* The spaces at *at skipped, then a decimal number with an optional minus sign up to the end of a token, within
   [lo, hi]: false when there is none. */
static bool read_number(kpnp_span d, size_t *at, int64_t lo, int64_t hi, int64_t *v)
{
	size_t i = *at;
	bool neg = false;
	int64_t x = 0;
	size_t digits = 0u;

	while (i < d.n && d.p[i] == ' ') {
		i++;
	}
	if (i < d.n && d.p[i] == '-') {
		neg = true;
		i++;
	}
	for (; i < d.n && d.p[i] >= '0' && d.p[i] <= '9'; i++, digits++) {
		if (x > (INT64_C(1) << 40)) {
			return false;
		}
		x = x * 10 + (int64_t)(d.p[i] - '0');
	}
	x = neg ? -x : x;
	if (digits == 0u || !token_end(d, i) || x < lo || x > hi) {
		return false;
	}
	*at = i;
	*v = x;
	return true;
}

bool kpnp_oob_parse_challenge(kpnp_span d, int32_t *challenge)
{
	size_t at = KPNP_OOB_PREFIX_BYTES + LIT_BYTES(CHALLENGE_WORD);
	int64_t v = 0;

	if (challenge == NULL || !kpnp_oob_is(d) ||
		!starts_with(d, KPNP_OOB_PREFIX_BYTES, CHALLENGE_WORD " ", LIT_BYTES(CHALLENGE_WORD " ")) ||
		!read_number(d, &at, INT32_MIN, INT32_MAX, &v)) {
		return false;
	}
	*challenge = (int32_t)v;
	return true;
}

bool kpnp_oob_parse_connect(kpnp_span d, uint32_t *protocol, uint32_t *qport, int32_t *challenge)
{
	size_t at = KPNP_OOB_PREFIX_BYTES + LIT_BYTES(CONNECT_WORD);
	int64_t p = 0;
	int64_t q = 0;
	int64_t c = 0;

	if (protocol == NULL || qport == NULL || challenge == NULL ||
		!starts_with(d, KPNP_OOB_PREFIX_BYTES, CONNECT_WORD " ", LIT_BYTES(CONNECT_WORD " ")) || !kpnp_oob_is(d) ||
		!read_number(d, &at, 0, UINT32_MAX, &p) || !read_number(d, &at, 0, UINT32_MAX, &q) ||
		!read_number(d, &at, INT32_MIN, INT32_MAX, &c)) {
		return false;
	}
	*protocol = (uint32_t)p;
	*qport = (uint32_t)q;
	*challenge = (int32_t)c;
	return true;
}

size_t kpnp_oob_answer(uint8_t *out, size_t cap, const kpnp_connect_ans *a)
{
	if (a == NULL || a->len > KPNP_ANSWER_TEXT_MAX) {
		return 0u;
	}
	switch (a->kind) {
	case KPNP_ANS_ACCEPT:
		return wrap(out, cap, ACCEPT_WORD, kpnp_span_of(a->text, a->len));
	case KPNP_ANS_P32:
		return wrap(out, cap, ACCEPT_WORD, kpnp_span_of(NULL, 0u));
	case KPNP_ANS_REFUSE:
		return wrap(out, cap, PRINT_HEAD, kpnp_span_of(a->text, a->len));
	default:
		return 0u;
	}
}

/* The helper's own rule, stricter than 4.1 asks: inside the double quotes no byte ends the request's line (a line
   feed, 0xFF) or closes the quotes, and none from 0x80 up is sent. */
static bool userinfo_ok(const char *s)
{
	for (; *s != '\0'; s++) {
		unsigned char ch = (unsigned char)*s;

		if (ch == '"' || ch == '\n' || ch >= 0x80u) {
			return false;
		}
	}
	return true;
}

size_t kpnp_oob_connect(uint8_t *out, size_t cap, const kpnp_oob_connect_args *q)
{
	const kpnp_word *w = q != NULL ? q->word : NULL;
	const char *userinfo = q != NULL ? q->userinfo : NULL;
	bool has_word = w != NULL && w->len != 0u;
	char head[64];
	oob_out o;
	int n;

	if (userinfo == NULL || !userinfo_ok(userinfo) || (w != NULL && w->len > KPNP_WORD_MAX)) {
		return 0u;
	}
	n = snprintf(head, sizeof head, CONNECT_WORD " %u %" PRIu32 " %" PRId32 " \"", PROTOCOL_NUMBER, q->qport,
		q->challenge);
	if (n <= 0 || (size_t)n >= sizeof head) {
		return 0u;
	}
	o = out_begin(out, cap);
	put(&o, head, (size_t)n);
	put_str(&o, userinfo);
	put_str(&o, "\"");
	if (has_word) {
		put_str(&o, " ");
		put(&o, w->text, w->len);
	}
	put_str(&o, "\n");
	if (has_word && o.n > KPNP_CONNECT_REQ_MAX) {
		return 0u;
	}
	return out_end(&o);
}

/* The bytes of d after the first `at`, up to the first of the stop bytes (a zero byte, and with lf_ff a line feed
   or 0xFF), copied to buf with a zero after them: false when they do not fit. */
static bool copy_line(kpnp_span d, size_t at, bool lf_ff, char *buf, size_t cap)
{
	size_t n = 0u;

	while (at + n < d.n) {
		uint8_t b = d.p[at + n];

		if (b == 0u || (lf_ff && (b == '\n' || b == 0xFFu))) {
			break;
		}
		n++;
	}
	if (buf == NULL || n >= cap) {
		return false;
	}
	if (n != 0u) {
		memcpy(buf, d.p + at, n);
	}
	buf[n] = '\0';
	return true;
}

bool kpnp_oob_parse_answer(kpnp_span d, char *buf, size_t cap, kpnp_answer_in *in)
{
	uint32_t kind;
	size_t at = KPNP_OOB_PREFIX_BYTES;
	bool lf_ff;

	if (in == NULL || !kpnp_oob_is(d)) {
		return false;
	}
	if (starts_with(d, at, ACCEPT_WORD, LIT_BYTES(ACCEPT_WORD))) {
		kind = KPNP_AIN_CLIENT_CONNECT;
		lf_ff = true;
	} else if (starts_with(d, at, PRINT_HEAD, LIT_BYTES(PRINT_HEAD))) {
		kind = KPNP_AIN_PRINT;
		at += LIT_BYTES(PRINT_HEAD);
		lf_ff = false;
	} else {
		return false;
	}
	if (!copy_line(d, at, lf_ff, buf, cap)) {
		return false;
	}
	in->kind = kind;
	in->line = buf;
	return true;
}
