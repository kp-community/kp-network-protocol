/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.oob: the connectionless packets of the connect exchange (kpnp_test_oob.h), against the bytes of 4.1 to 4.3
   written out here:
     request_bytes     the request of 4.1 with and without the word: protocol number 32, the port value, the
                       challenge and the quoted user information string, the word after one space, a line feed last
     request_limits    a request that does not fit, a byte the quotes cannot hold, no user information
     request_size_rule 4.1's 544 bytes with the word, counted from the first of the four bytes of all ones, and no
                       such limit without it
     challenge         the challenge request and the challenge, a signed decimal integer as protocol 32 carries it;
                       the challenge read back unchanged, and what is not one
     parse_connect     the protocol number, port value and challenge read from a connect request
     answer_bytes      4.2: "client_connect" and the tokens appended with no line feed; protocol 32: the word alone;
                       4.3: "print", a line feed and the text; a silent answer writes nothing
     answer_limits     the room an answer needs, to the byte
     parse_answer      4.3: what the engine hands kpnp_client_answer, and what it does not
     classify          connectionless or not, connect request or not */

#include <string.h>

#include "acutest.h"
#include "kpnp_test_oob.h"

#define FF4 "\xff\xff\xff\xff"

/* the connect request of the arguments after the first two */
#define BUILD(b, cap, ...) kpnp_oob_connect(b, cap, &(kpnp_oob_connect_args){ __VA_ARGS__ })

static kpnp_span text_span(const char *s)
{
	return kpnp_span_of(s, strlen(s));
}

static kpnp_word word_of(const char *s)
{
	kpnp_word w;

	memset(&w, 0, sizeof w);
	w.size = (uint32_t)sizeof w;
	w.len = (uint32_t)strlen(s);
	memcpy(w.text, s, w.len);
	return w;
}

static kpnp_connect_ans answer_of(uint32_t kind, const char *text)
{
	kpnp_connect_ans a;

	memset(&a, 0, sizeof a);
	a.size = (uint32_t)sizeof a;
	a.kind = kind;
	a.len = (uint32_t)strlen(text);
	memcpy(a.text, text, a.len);
	return a;
}

static void request_bytes(void)
{
	static const char plain[] = FF4 "connect 32 1234 5678 \"\\name\\peer\"\n";
	static const char with_word[] = FF4 "connect 32 1234 5678 \"\\name\\peer\" kpnp=1,2\n";
	static const char largest[] = FF4 "connect 32 65535 2147483647 \"\"\n";
	static const char negative[] = FF4 "connect 32 1 -2147483648 \"\"\n";
	uint8_t b[KPNP_CONNECT_REQ_MAX];
	kpnp_word w = word_of("kpnp=1,2");
	kpnp_word none = word_of("");
	size_t n = BUILD(b, sizeof b, 1234u, 5678u, "\\name\\peer", NULL);

	TEST_CHECK(n == sizeof plain - 1u && memcmp(b, plain, n) == 0);
	n = BUILD(b, sizeof b, 1234u, 5678u, "\\name\\peer", &w);
	TEST_CHECK(n == sizeof with_word - 1u && memcmp(b, with_word, n) == 0);
	/* a word of length 0 is no word */
	n = BUILD(b, sizeof b, 1234u, 5678u, "\\name\\peer", &none);
	TEST_CHECK(n == sizeof plain - 1u && memcmp(b, plain, n) == 0);
	n = BUILD(b, sizeof b, 65535u, INT32_MAX, "", NULL);
	TEST_CHECK(n == sizeof largest - 1u && memcmp(b, largest, n) == 0);
	n = BUILD(b, sizeof b, 1u, INT32_MIN, "", NULL);
	TEST_CHECK(n == sizeof negative - 1u && memcmp(b, negative, n) == 0);
}

static void request_limits(void)
{
	static const char *const bad_text[] = { "a\"b", "a\nb", "a\xe9" "b", "a\xff" "b" };
	uint8_t b[KPNP_CONNECT_REQ_MAX];
	char big[KPNP_CONNECT_REQ_MAX + 8u];
	kpnp_word w = word_of("kpnp=1");
	size_t n = BUILD(b, sizeof b, 1u, 2u, "abc", &w);
	size_t k;

	TEST_CHECK(n != 0u);
	/* room for the request to the byte */
	TEST_CHECK(BUILD(b, n, 1u, 2u, "abc", &w) == n);
	TEST_CHECK(BUILD(b, n - 1u, 1u, 2u, "abc", &w) == 0u);
	TEST_CHECK(BUILD(NULL, n, 1u, 2u, "abc", &w) == 0u);
	TEST_CHECK(BUILD(b, sizeof b, 1u, 2u, NULL, &w) == 0u);
	/* 4.1: a double quote, a line feed and a byte from 0x80 up are not sent in the string */
	for (k = 0u; k < sizeof bad_text / sizeof bad_text[0]; k++) {
		TEST_CHECK(BUILD(b, sizeof b, 1u, 2u, bad_text[k], &w) == 0u);
		TEST_MSG("string %u", (unsigned)k);
	}
	memset(big, 'x', sizeof big - 1u);
	big[sizeof big - 1u] = '\0';
	TEST_CHECK(BUILD(b, sizeof b, 1u, 2u, big, NULL) == 0u);
}

/* user information of len bytes of 'x' in s (room for len + 1) */
static const char *xs(char *s, size_t len)
{
	memset(s, 'x', len);
	s[len] = '\0';
	return s;
}

/* 4.1: the request with the word is at most 544 bytes, from the first of the four bytes of all ones; the request
   without it has no such limit. With the word "kpnp=1" the request is 29 bytes and the string; without, 22. */
static void request_size_rule(void)
{
	uint8_t b[KPNP_CONNECT_REQ_MAX + 64u];
	char s[KPNP_CONNECT_REQ_MAX];
	kpnp_word w = word_of("kpnp=1");

	TEST_CHECK(BUILD(b, sizeof b, 1u, 2u, xs(s, 515u), &w) == KPNP_CONNECT_REQ_MAX);
	TEST_CHECK(BUILD(b, sizeof b, 1u, 2u, xs(s, 516u), &w) == 0u);
	TEST_CHECK(BUILD(b, sizeof b, 1u, 2u, xs(s, 523u), NULL) == KPNP_CONNECT_REQ_MAX + 1u);
	TEST_CHECK(BUILD(b, sizeof b, 1u, 2u, xs(s, 530u), NULL) == KPNP_CONNECT_REQ_MAX + 8u);
}

static void challenge(void)
{
	static const char *const not_one[] = { FF4 "challenge", FF4 "challenge ", FF4 "challenge x", FF4 "challenge 1x",
		FF4 "challenge 2147483648", FF4 "challenge -2147483649", FF4 "challeng 1", "\x01\x02\x03\x04" "challenge 1",
		FF4 "challenge -" };
	uint8_t b[64];
	int32_t v = 7;
	size_t n = kpnp_oob_getchallenge(b, sizeof b);
	size_t k;

	TEST_CHECK(n == 4u + 13u && memcmp(b, FF4 "getchallenge\n", n) == 0);
	TEST_CHECK(kpnp_oob_is_getchallenge(kpnp_span_of(b, n)));
	TEST_CHECK(kpnp_oob_getchallenge(b, n - 1u) == 0u);
	TEST_CHECK(!kpnp_oob_is_getchallenge(text_span(FF4 "connect 32")));
	n = kpnp_oob_challenge(b, sizeof b, INT32_MIN);
	TEST_CHECK(n == 4u + 21u && memcmp(b, FF4 "challenge -2147483648", n) == 0);
	TEST_CHECK(kpnp_oob_parse_challenge(kpnp_span_of(b, n), &v) && v == INT32_MIN);
	n = kpnp_oob_challenge(b, sizeof b, INT32_MAX);
	TEST_CHECK(n == 4u + 20u && memcmp(b, FF4 "challenge 2147483647", n) == 0);
	TEST_CHECK(kpnp_oob_parse_challenge(kpnp_span_of(b, n), &v) && v == INT32_MAX);
	TEST_CHECK(kpnp_oob_challenge(b, n - 1u, INT32_MAX) == 0u);
	TEST_CHECK(kpnp_oob_parse_challenge(text_span(FF4 "challenge  -5\n"), &v) && v == -5);
	v = 7;
	for (k = 0u; k < sizeof not_one / sizeof not_one[0]; k++) {
		TEST_CHECK(!kpnp_oob_parse_challenge(text_span(not_one[k]), &v) && v == 7);
		TEST_MSG("packet %u", (unsigned)k);
	}
}

static void parse_connect(void)
{
	uint8_t b[128];
	uint32_t proto = 0u;
	uint32_t qport = 0u;
	int32_t ch = 0;
	size_t n = BUILD(b, sizeof b, 27901u, -42, "\\name\\x", NULL);

	TEST_CHECK(kpnp_oob_parse_connect(kpnp_span_of(b, n), &proto, &qport, &ch));
	TEST_CHECK(proto == 32u && qport == 27901u && ch == -42);
	TEST_CHECK(!kpnp_oob_parse_connect(text_span(FF4 "connect 32 1"), &proto, &qport, &ch));
	TEST_CHECK(!kpnp_oob_parse_connect(text_span(FF4 "connect 32 1 x \"\""), &proto, &qport, &ch));
	TEST_CHECK(!kpnp_oob_parse_connect(text_span(FF4 "getchallenge\n"), &proto, &qport, &ch));
	TEST_CHECK(!kpnp_oob_parse_connect(text_span("connect 32 1 2"), &proto, &qport, &ch));
	TEST_CHECK(proto == 32u && qport == 27901u && ch == -42);
}

static void answer_bytes(void)
{
	static const char accept_bytes[] = FF4 "client_connect kpnp=1 cid=0000002a";
	static const char refuse_bytes[] = FF4 "print\nfull (kpnp=1)\n";
	uint8_t b[64];
	kpnp_connect_ans acc = answer_of(KPNP_ANS_ACCEPT, " kpnp=1 cid=0000002a");
	kpnp_connect_ans p32 = answer_of(KPNP_ANS_P32, "");
	kpnp_connect_ans ref = answer_of(KPNP_ANS_REFUSE, "full (kpnp=1)\n");
	kpnp_connect_ans silent = answer_of(KPNP_ANS_SILENT, "");
	size_t n = kpnp_oob_answer(b, sizeof b, &acc);

	/* 4.2: no line feed after the identifier */
	TEST_CHECK(n == sizeof accept_bytes - 1u && memcmp(b, accept_bytes, n) == 0);
	n = kpnp_oob_answer(b, sizeof b, &p32);
	TEST_CHECK(n == 4u + 14u && memcmp(b, FF4 "client_connect", n) == 0);
	n = kpnp_oob_answer(b, sizeof b, &ref);
	TEST_CHECK(n == sizeof refuse_bytes - 1u && memcmp(b, refuse_bytes, n) == 0);
	TEST_CHECK(kpnp_oob_answer(b, sizeof b, &silent) == 0u);
	TEST_CHECK(kpnp_oob_answer(b, sizeof b, NULL) == 0u);
	ref.kind = 99u;
	TEST_CHECK(kpnp_oob_answer(b, sizeof b, &ref) == 0u);
}

static void answer_limits(void)
{
	uint8_t b[64];
	kpnp_connect_ans acc = answer_of(KPNP_ANS_ACCEPT, " kpnp=1 cid=0000002a");

	TEST_CHECK(kpnp_oob_answer(b, 38u, &acc) == 38u);
	TEST_CHECK(kpnp_oob_answer(b, 37u, &acc) == 0u);
	TEST_CHECK(kpnp_oob_answer(NULL, 64u, &acc) == 0u);
	acc.len = KPNP_ANSWER_TEXT_MAX + 1u;
	TEST_CHECK(kpnp_oob_answer(b, sizeof b, &acc) == 0u);
}

static void parse_answer(void)
{
	static const char accept_lf[] = FF4 "client_connect kpnp=1 cid=0000002a\nrest";
	static const char refuse[] = FF4 "print\nfull\nup (kpnp=1)\n";
	static const char other[] = FF4 "info\n";
	static const char plain[] = "\x01\x02\x03\x04" "client_connect";
	char buf[64];
	kpnp_answer_in in;

	memset(&in, 0, sizeof in);
	TEST_CHECK(kpnp_oob_parse_answer(text_span(accept_lf), buf, sizeof buf, &in));
	TEST_CHECK(in.kind == KPNP_AIN_CLIENT_CONNECT && in.line == buf);
	/* the line ends at the first line feed */
	TEST_CHECK(strcmp(buf, "client_connect kpnp=1 cid=0000002a") == 0);
	/* a print keeps its line feeds */
	TEST_CHECK(kpnp_oob_parse_answer(text_span(refuse), buf, sizeof buf, &in));
	TEST_CHECK(in.kind == KPNP_AIN_PRINT && strcmp(buf, "full\nup (kpnp=1)\n") == 0);
	/* a line that does not fit, to the byte (the zero byte is counted) */
	TEST_CHECK(kpnp_oob_parse_answer(text_span(refuse), buf, 18u, &in));
	TEST_CHECK(!kpnp_oob_parse_answer(text_span(refuse), buf, 17u, &in));
	TEST_CHECK(!kpnp_oob_parse_answer(text_span(other), buf, sizeof buf, &in));
	TEST_CHECK(!kpnp_oob_parse_answer(text_span(plain), buf, sizeof buf, &in));
	TEST_CHECK(!kpnp_oob_parse_answer(kpnp_span_of(refuse, 4u), buf, sizeof buf, &in));
	TEST_CHECK(!kpnp_oob_parse_answer(kpnp_span_of(NULL, 0u), buf, sizeof buf, &in));
	/* "print" without its line feed is not a print */
	TEST_CHECK(!kpnp_oob_parse_answer(text_span(FF4 "print"), buf, sizeof buf, &in));
}

static void classify(void)
{
	TEST_CHECK(kpnp_oob_is(text_span(FF4 "x")));
	TEST_CHECK(kpnp_oob_is(text_span(FF4)));
	TEST_CHECK(!kpnp_oob_is(text_span("\xff\xff\xff")));
	TEST_CHECK(!kpnp_oob_is(text_span("\xff\xff\xff\xfe")));
	TEST_CHECK(!kpnp_oob_is(kpnp_span_of(NULL, 0u)));
	TEST_CHECK(kpnp_oob_is_connect(text_span(FF4 "connect 32")));
	TEST_CHECK(kpnp_oob_is_connect(text_span(FF4 "connect")));
	TEST_CHECK(!kpnp_oob_is_connect(text_span(FF4 "connec")));
	TEST_CHECK(!kpnp_oob_is_connect(text_span(FF4 "print\n")));
	TEST_CHECK(!kpnp_oob_is_connect(text_span("connect 32")));
}

TEST_LIST = {
	{ "request_bytes", request_bytes },
	{ "request_limits", request_limits },
	{ "request_size_rule", request_size_rule },
	{ "challenge", challenge },
	{ "parse_connect", parse_connect },
	{ "answer_bytes", answer_bytes },
	{ "answer_limits", answer_limits },
	{ "parse_answer", parse_answer },
	{ "classify", classify },
	{ NULL, NULL }
};
