/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.negotiate: the argument split of 4.1.1, the line of a connect request and its connect word (4.1), the version
   choice and the accepting answer (4.2), the reading of an answer and the refusal (4.3), through the public codec
   header kpnp/codec/negotiate.h. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "kpnp_test_count.h"
#include "kpnp/codec/negotiate.h"

#define MAX_ARGS 16u

/* The arguments of a line, as NUL-terminated copies. */
typedef struct split_result {
	size_t count;
	char arg[MAX_ARGS][64];
} split_result;

static void split(const char *line, size_t len, split_result *out)
{
	kpnp_split_iter it;
	kpnp_span a;

	memset(out, 0, sizeof *out);
	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	TEST_ASSERT(kpnp_split_begin(&it, kpnp_span_of(line, len)) == KPNP_OK);
	while (kpnp_split_next(&it, &a) == KPNP_OK) {
		TEST_ASSERT(out->count < MAX_ARGS && a.n < sizeof out->arg[0]);
		if (a.n != 0u) {
			memcpy(out->arg[out->count], a.p, a.n);
		}
		out->count++;
	}
	TEST_CHECK(it.rest.n == 0u);
}

/* The line splits into exactly the arguments want, a NULL-terminated list. */
static void expect_split(const char *line, size_t len, const char *const *want)
{
	split_result got;
	size_t n = 0u;

	split(line, len, &got);
	while (want[n] != NULL) {
		TEST_CHECK_(n < got.count && strcmp(got.arg[n], want[n]) == 0, "argument %u of [%s] is [%s]", (unsigned)n,
		            line, n < got.count ? got.arg[n] : "(none)");
		n++;
	}
	TEST_CHECK_(got.count == n, "[%s] has %u arguments, not %u", line, (unsigned)got.count, (unsigned)n);
}

#define SPLIT(line, ...) \
	do { \
		static const char *const want_[] = {__VA_ARGS__, NULL}; \
		expect_split(line, sizeof(line) - 1u, want_); \
	} while (0)

/* 4.1.1, first bullet: the bytes 0x01 to 0x20 separate; several in a row are one; none at the ends counts. */
static void separators(void)
{
	static const char none[] = "";
	static const char only_space[] = " \t\x01 ";
	split_result got;

	SPLIT("connect 32 1234", "connect", "32", "1234");
	SPLIT("  a \t\x01\x20 b  ", "a", "b");
	SPLIT("a\x1f" "b", "a", "b");
	SPLIT("a\x21" "b", "a!b");
	split(none, 0u, &got);
	TEST_CHECK(got.count == 0u);
	split(only_space, sizeof only_space - 1u, &got);
	TEST_CHECK(got.count == 0u);
}

/* 4.1.1, second bullet: "//" where an argument would begin ends the line, and only there. */
static void comments(void)
{
	SPLIT("a // b", "a");
	SPLIT("a b//c d", "a", "b//c", "d");
	SPLIT("a /x", "a", "/x");
}

/* 4.1.1, third and fourth bullets: quotes. */
static void quotes(void)
{
	SPLIT("a \"b c\" d", "a", "b c", "d");
	SPLIT("\"\"", "");
	SPLIT("\"\" x", "", "x");
	SPLIT("\"ab\"cd", "ab", "cd");
	SPLIT("\"open to the end", "open to the end");
	SPLIT("ab\"cd ef", "ab\"cd", "ef");
	SPLIT("\"a//b\" //c", "a//b");
}

/* 4.1.1, last bullet: 0x80 to 0xFF, and a zero byte, are ordinary bytes. */
static void ordinary_bytes(void)
{
	static const char line[] = "a\x80\xff" "b c\0d";
	split_result got;

	split(line, sizeof line - 1u, &got);
	TEST_CHECK(got.count == 2u);
	TEST_CHECK(strcmp(got.arg[0], "a\x80\xff" "b") == 0);
	TEST_CHECK(memcmp(got.arg[1], "c\0d", 3u) == 0);
}

/* "//" at the start of the line ends it before any argument. */
static void comment_at_start(void)
{
	split_result got;
	static const char line[] = "//a b";

	split(line, sizeof line - 1u, &got);
	TEST_CHECK(got.count == 0u);
}

static void iterator_checks(void)
{
	kpnp_split_iter it;
	kpnp_span a;

	memset(&it, 0, sizeof it);
	TEST_CHECK(kpnp_split_begin(&it, kpnp_span_of("x", 1u)) == KPNP_E_STRUCT_SIZE);
	it.size = (uint32_t)sizeof it;
	it.pad = 1u;
	TEST_CHECK(kpnp_split_begin(&it, kpnp_span_of("x", 1u)) == KPNP_E_INVALID);
	it.pad = 0u;
	TEST_CHECK(kpnp_split_begin(NULL, kpnp_span_of("x", 1u)) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_split_begin(&it, kpnp_span_of(NULL, 1u)) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_split_begin(&it, kpnp_span_of(NULL, 0u)) == KPNP_OK);
	TEST_CHECK(kpnp_split_next(&it, &a) == KPNP_EMPTY);
	TEST_CHECK(kpnp_split_next(&it, NULL) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_split_next(NULL, &a) == KPNP_E_INVALID);
	it.size = 0u;
	TEST_CHECK(kpnp_split_next(&it, &a) == KPNP_E_STRUCT_SIZE);
}

/* The word a request gives, or NULL for none. */
static void expect_word(const char *req, size_t len, const char *want)
{
	kpnp_span w;
	kpnp_result r = kpnp_connect_word_find(kpnp_span_of(req, len), &w);

	if (want == NULL) {
		TEST_CHECK_(r == KPNP_EMPTY, "no word in [%s]", req + 4);
		return;
	}
	TEST_CHECK_(r == KPNP_OK && w.n == strlen(want) && memcmp(w.p, want, w.n) == 0, "word %s in [%s]", want,
	            req + 4);
}

#define WORD(req, want) expect_word(req, sizeof(req) - 1u, want)

/* The beginning of a connect request, up to the user information string. */
#define HEAD "\xff\xff\xff\xff" "connect 32 1234 5678 \"\\name\\x\""

/* 4.1 (B.39): the line is the bytes after the four of all ones up to the first line feed, zero byte or 0xFF: a word
   after the end of the line is not found. A request that does not begin with four bytes of all ones is malformed. */
static void connect_lines(void)
{
	kpnp_span w;

	WORD(HEAD " kpnp=1\n", "kpnp=1");
	WORD(HEAD " kpnp=1\xff", "kpnp=1");
	WORD(HEAD "\0 kpnp=1", NULL);
	WORD(HEAD "\xff kpnp=1", NULL);
	WORD(HEAD "\n kpnp=1", NULL);
	TEST_CHECK(kpnp_connect_word_find(kpnp_span_of("\xff\xff\xff\xff", 4u), &w) == KPNP_EMPTY);
	TEST_CHECK(kpnp_connect_word_find(kpnp_span_of("\xff\xff\xff\xff", 3u), &w) == KPNP_E_MALFORMED);
	TEST_CHECK(kpnp_connect_word_find(kpnp_span_of("\xff\xff\xff\xfe" " kpnp=1", 11u), &w) == KPNP_E_MALFORMED);
	TEST_CHECK(kpnp_connect_word_find(kpnp_span_of(NULL, 4u), &w) == KPNP_E_INVALID);
}

/* 4.1, REQ-CONNECT-020: a request with no fifth argument, down to an empty line, holds no word and is no error. */
static void empty_connect_request(void)
{
	kpnp_span w;

	TEST_CHECK(kpnp_connect_word_find(kpnp_span_of("\xff\xff\xff\xff", 4u), &w) == KPNP_EMPTY);
	TEST_CHECK(kpnp_connect_word_find(kpnp_span_of("\xff\xff\xff\xff\n", 5u), &w) == KPNP_EMPTY);
	WORD("\xff\xff\xff\xff" "connect", NULL);
	WORD("\xff\xff\xff\xff" "connect\n", NULL);
	WORD("\xff\xff\xff\xff" "connect 32 1 2 \"\\name\\x\"", NULL);
}

/* 4.1: the first argument from the fifth on that begins with "kpnp="; not before it, not after "//" or the end of
   the line; the grammar is the caller's. */
static void connect_words(void)
{
	kpnp_span w;

	WORD("\xff\xff\xff\xff" "connect 32 1234 5678 \"\\name\\x\" kpnp=2,1\n", "kpnp=2,1");
	WORD("\xff\xff\xff\xff" "connect 32 1234 5678 \"\\name\\x\" other kpnp=1 kpnp=2", "kpnp=1");
	WORD("\xff\xff\xff\xff" "connect 32 1234 5678 \"\\name\\x\"", NULL);
	WORD("\xff\xff\xff\xff" "connect kpnp=1 1234 5678 \"\\name\\x\"", NULL);
	WORD("\xff\xff\xff\xff" "connect 32 1234 5678 kpnp=1", NULL);
	WORD("\xff\xff\xff\xff" "connect 32 1234 5678 \"\\name\\x\" // kpnp=1", NULL);
	WORD("\xff\xff\xff\xff" "connect 32 1234 5678 \"\\name\\x\"\n kpnp=1", NULL);
	WORD("\xff\xff\xff\xff" "connect 32 1234 5678 \"\\name\\x\" kpnp=x", "kpnp=x");
	WORD("\xff\xff\xff\xff" "connect 32 1234 5678 \"\\name\\x\"\"kpnp=1\"", "kpnp=1");
	TEST_CHECK(kpnp_connect_word_find(kpnp_span_of("connect", 7u), &w) == KPNP_E_MALFORMED);
	TEST_CHECK(kpnp_connect_word_find(kpnp_span_of("\xff\xff\xff\xff", 4u), NULL) == KPNP_E_INVALID);
}

/* ---- the connect word, its version list, the accepting answer and the refusal (4.1 to 4.3) ---- */

#define FF4 "\xff\xff\xff\xff"

/* A list of n versions, size set. */
static kpnp_versions versions_of(const uint32_t *list, uint32_t n)
{
	kpnp_versions v;
	uint32_t i;

	memset(&v, 0, sizeof v);
	v.size = (uint32_t)sizeof v;
	v.count = n;
	for (i = 0u; i < n && i < KPNP_CONNECT_VERSIONS_MAX; i++) {
		v.v[i] = kpnp_proto_ver_of(list[i]);
	}
	return v;
}

#define VERS(name, ...) \
	static const uint32_t name##_list[] = {__VA_ARGS__}; \
	kpnp_versions name = versions_of(name##_list, (uint32_t)COUNT_OF(name##_list))

static bool same_list(const kpnp_versions *v, const uint32_t *want, uint32_t n)
{
	uint32_t i;

	if (v->count != n) {
		return false;
	}
	for (i = 0u; i < n; i++) {
		if (v->v[i].v != want[i]) {
			return false;
		}
	}
	return true;
}

/* A word that parses to the list want. */
#define ACCEPT_WORD(word, ...) \
	do { \
		static const uint32_t want_[] = {__VA_ARGS__}; \
		kpnp_versions got_ = versions_of(NULL, 0u); \
		kpnp_result r_ = kpnp_connect_word_parse(kpnp_span_of(word, sizeof(word) - 1u), &got_); \
		TEST_CHECK_(r_ == KPNP_OK && same_list(&got_, want_, (uint32_t)(COUNT_OF(want_))), \
		            "word %s", word); \
	} while (0)

#define REFUSE_WORD(word) \
	do { \
		kpnp_versions got_ = versions_of(NULL, 0u); \
		kpnp_result r_ = kpnp_connect_word_parse(kpnp_span_of(word, sizeof(word) - 1u), &got_); \
		TEST_CHECK_(r_ == KPNP_E_MALFORMED && got_.count == 0u, "word %s", word); \
	} while (0)

/* 4.1, REQ-CONNECT-006, REQ-CONNECT-007: the grammar of the connect word, case as written, 1 to 999 with no leading
   zero, at most eight. A word outside it is malformed (the server treats it as absent). */
static void word_grammar(void)
{
	ACCEPT_WORD("kpnp=1", 1u);
	ACCEPT_WORD("kpnp=2,1", 2u, 1u);
	ACCEPT_WORD("kpnp=999", 999u);
	ACCEPT_WORD("kpnp=10,100,99", 10u, 100u, 99u);
	ACCEPT_WORD("kpnp=1,2,3,4,5,6,7,8", 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u);
	REFUSE_WORD("kpnp=1000");
	REFUSE_WORD("kpnp=01");
	REFUSE_WORD("kpnp=0");
	REFUSE_WORD("KPNP=1");
	REFUSE_WORD("Kpnp=1");
	REFUSE_WORD("kpnp=");
	REFUSE_WORD("kpnp=1,");
	REFUSE_WORD("kpnp=,1");
	REFUSE_WORD("kpnp=1,,2");
	REFUSE_WORD("kpnp=1,2,3,4,5,6,7,8,9");
	REFUSE_WORD("kpnp=a");
	REFUSE_WORD("kpnp=1 ");
	REFUSE_WORD(" kpnp=1");
	REFUSE_WORD("kpnp=1;2");
	REFUSE_WORD("kpnp=-1");
	REFUSE_WORD("");
	REFUSE_WORD("kpnp");
}

/* 4.1, REQ-CONNECT-001: the grammar allows a version twice, and a reader lists it once, at its first place; a writer
   refuses to send it. The eight-version limit counts the versions as written. */
static void repeated_version_once(void)
{
	uint8_t buf[64];
	size_t len = 0u;
	VERS(twice, 1u, 1u);

	ACCEPT_WORD("kpnp=1,1", 1u);
	ACCEPT_WORD("kpnp=2,1,2", 2u, 1u);
	ACCEPT_WORD("kpnp=3,3,3,3,3,3,3,3", 3u);
	ACCEPT_WORD("kpnp=5,4,5,4,6,5", 5u, 4u, 6u);
	REFUSE_WORD("kpnp=1,1,1,1,1,1,1,1,1");
	REFUSE_WORD("kpnp=1,1,");
	TEST_CHECK(kpnp_connect_word_write(&twice, kpnp_mspan_of(buf, sizeof buf), &len) == KPNP_E_INVALID);
}

/* 4.1, REQ-CONNECT-019: the prefix is matched in lower case only, as the grammar gives it: a request whose argument
   begins "KPNP=" or "Kpnp=" has no connect word, and a word read with another case is malformed. */
static void connect_prefix_lower_case(void)
{
	static const char upper[] = "\xff\xff\xff\xff" "connect 32 1234 abc info KPNP=1";
	static const char mixed[] = "\xff\xff\xff\xff" "connect 32 1234 abc info Kpnp=1";
	static const char lower[] = "\xff\xff\xff\xff" "connect 32 1234 abc info kpnp=1";
	kpnp_span w;

	TEST_CHECK(kpnp_connect_word_find(kpnp_span_of(upper, sizeof upper - 1u), &w) == KPNP_EMPTY);
	TEST_CHECK(kpnp_connect_word_find(kpnp_span_of(mixed, sizeof mixed - 1u), &w) == KPNP_EMPTY);
	TEST_CHECK(kpnp_connect_word_find(kpnp_span_of(lower, sizeof lower - 1u), &w) == KPNP_OK && w.n == 6u);
	REFUSE_WORD("KPNP=1");
	REFUSE_WORD("Kpnp=1");
	REFUSE_WORD("kpnP=1");
}

/* The writer gives exactly the bytes want, all of them printable ASCII. */
static void check_word_bytes(const kpnp_versions *v, const char *want)
{
	uint8_t buf[64];
	size_t len = 99u;
	kpnp_result r = kpnp_connect_word_write(v, kpnp_mspan_of(buf, sizeof buf), &len);
	size_t i;

	TEST_CHECK_(r == KPNP_OK && len == strlen(want) && memcmp(buf, want, len) == 0, "writes %s", want);
	for (i = 0u; i < len; i++) {
		TEST_CHECK(buf[i] >= 0x20u && buf[i] < 0x7Fu);
	}
}

/* 4.1: the writer's bytes, and what it refuses. */
static void word_write(void)
{
	uint8_t buf[64];
	uint8_t tight[5];
	size_t len = 99u;
	VERS(one, 1u);
	VERS(two, 2u, 1u);
	VERS(wide, 10u, 100u, 999u);
	VERS(eight, 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u);
	VERS(version_zero, 0u);
	VERS(version_1000, 1000u);
	VERS(count_zero, 1u);
	VERS(count_nine, 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u);

	check_word_bytes(&one, "kpnp=1");
	check_word_bytes(&two, "kpnp=2,1");
	check_word_bytes(&wide, "kpnp=10,100,999");
	check_word_bytes(&eight, "kpnp=1,2,3,4,5,6,7,8");
	count_zero.count = 0u;
	count_nine.count = 9u;
	TEST_CHECK(kpnp_connect_word_write(&count_zero, kpnp_mspan_of(buf, sizeof buf), &len) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_connect_word_write(&count_nine, kpnp_mspan_of(buf, sizeof buf), &len) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_connect_word_write(&version_zero, kpnp_mspan_of(buf, sizeof buf), &len) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_connect_word_write(&version_1000, kpnp_mspan_of(buf, sizeof buf), &len) == KPNP_E_INVALID);
	/* "kpnp=1" is six bytes: five is too tight, and nothing is reported written */
	TEST_CHECK(kpnp_connect_word_write(&one, kpnp_mspan_of(tight, sizeof tight), &len) == KPNP_E_BUFFER && len == 0u);
}

/* Parse of what was written reads the same list back, for every list of one to three versions of a few values. */
static void word_round_trip(void)
{
	static const uint32_t pool[] = {1u, 2u, 9u, 10u, 99u, 100u, 999u};
	uint32_t i;

	/* i runs over the triples of the pool (a base 7 number), those with a version twice left out */
	for (i = 0u; i < 7u * 7u * 7u; i++) {
		uint32_t list[3];
		kpnp_versions v;
		kpnp_versions back = versions_of(NULL, 0u);
		uint8_t buf[64];
		size_t len = 0u;

		list[0] = pool[i % 7u];
		list[1] = pool[(i / 7u) % 7u];
		list[2] = pool[i / 49u];
		if (list[0] == list[1] || list[0] == list[2] || list[1] == list[2]) {
			continue;
		}
		v = versions_of(list, 3u);
		TEST_ASSERT(kpnp_connect_word_write(&v, kpnp_mspan_of(buf, sizeof buf), &len) == KPNP_OK);
		TEST_ASSERT(kpnp_connect_word_parse(kpnp_span_of(buf, len), &back) == KPNP_OK);
		TEST_CHECK(same_list(&back, list, 3u));
	}
}

/* A request of total bytes (before any word): the four of all ones, "connect 32 1 2 " and the user information
   string, padded to the length, then a line feed when lf. */
static size_t make_request(uint8_t *buf, size_t total, bool lf)
{
	static const char head[] = FF4 "connect 32 1 2 \"\\name\\";
	size_t n = sizeof head - 1u;
	size_t end = lf ? total - 2u : total - 1u;

	memcpy(buf, head, n);
	while (n < end) {
		buf[n++] = 'x';
	}
	buf[n++] = '"';
	if (lf) {
		buf[n++] = '\n';
	}
	return n;
}

/* 4.1, REQ-CONNECT-004, REQ-CONNECT-014, REQ-CONNECT-015 (negotiation:544): with "kpnp=1" the request gains seven
   bytes (a space and the word); 544 is sent, 545 is not. */
static void append_544(void)
{
	static const size_t base[] = {536u, 537u, 538u};
	uint8_t req[600];
	uint8_t out[600];
	VERS(one, 1u);
	size_t b;
	int lf;

	for (lf = 0; lf < 2; lf++) {
		for (b = 0u; b < 3u; b++) {
			size_t n = make_request(req, base[b], lf != 0);
			size_t len = 0u;
			kpnp_result r = kpnp_connect_word_append(kpnp_span_of(req, n), &one, kpnp_mspan_of(out, sizeof out), &len);

			TEST_CHECK_(n == base[b], "request of %u bytes", (unsigned)base[b]);
			if (b < 2u) {
				TEST_CHECK_(r == KPNP_OK && len == n + 7u && len == base[b] + 7u, "%u to %u, lf %d",
				            (unsigned)base[b], (unsigned)len, lf);
				TEST_CHECK(len <= KPNP_CONNECT_REQ_MAX);
				TEST_CHECK(memcmp(out + len - 7u - (size_t)lf, " kpnp=1", 7u) == 0);
				TEST_CHECK(lf == 0 || out[len - 1u] == '\n');
				TEST_CHECK(memcmp(out, req, n - (size_t)lf) == 0);
			} else {
				TEST_CHECK_(r == KPNP_EMPTY && len == n && memcmp(out, req, n) == 0, "545 refused, lf %d", lf);
			}
		}
	}
}

/* 4.1, A.2: the connect request of the example, built from the request without the word. */
static void append_a2(void)
{
	static const char without[] = FF4 "connect 32 27901 1804289383 \"\\name\\Joe Bloggs\"\n";
	static const char with[] = FF4 "connect 32 27901 1804289383 \"\\name\\Joe Bloggs\" kpnp=1\n";
	uint8_t out[128];
	size_t len = 0u;
	kpnp_span w;
	VERS(one, 1u);

	TEST_CHECK(kpnp_connect_word_append(kpnp_span_of(without, sizeof without - 1u), &one,
	                                    kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK);
	TEST_CHECK(len == sizeof with - 1u && memcmp(out, with, len) == 0);
	TEST_CHECK(len == 58u);
	TEST_CHECK(kpnp_connect_word_find(kpnp_span_of(out, len), &w) == KPNP_OK && w.n == 6u);
	/* no line feed at the end: the word is last */
	TEST_CHECK(kpnp_connect_word_append(kpnp_span_of(without, sizeof without - 2u), &one,
	                                    kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK);
	TEST_CHECK(len == 57u && memcmp(out, with, 56u) == 0 && out[56] == '1');
	/* a request that already carries another word: the word goes after it (REQ-COMPAT-012) */
	{
		static const char other[] = FF4 "connect 32 1 2 \"\\name\\x\" foo=3\n";
		static const char other_with[] = FF4 "connect 32 1 2 \"\\name\\x\" foo=3 kpnp=1\n";

		TEST_CHECK(kpnp_connect_word_append(kpnp_span_of(other, sizeof other - 1u), &one,
		                                    kpnp_mspan_of(out, sizeof out), &len) == KPNP_OK);
		TEST_CHECK(len == sizeof other_with - 1u && memcmp(out, other_with, len) == 0);
	}
	/* a line feed, zero byte or byte 0xFF inside the request ends the line before the word: refused */
	{
		static const char inner_lf[] = FF4 "connect 32 1 2\n\"\\name\\x\"\n";
		static const char inner_zero[] = FF4 "connect 32 1 2\0\"\\name\\x\"";
		static const char inner_ff[] = FF4 "connect 32 1 2\xff\"\\name\\x\"\n";

		TEST_CHECK(kpnp_connect_word_append(kpnp_span_of(inner_lf, sizeof inner_lf - 1u), &one,
		                                    kpnp_mspan_of(out, sizeof out), &len) == KPNP_E_INVALID);
		TEST_CHECK(kpnp_connect_word_append(kpnp_span_of(inner_zero, sizeof inner_zero - 1u), &one,
		                                    kpnp_mspan_of(out, sizeof out), &len) == KPNP_E_INVALID);
		TEST_CHECK(kpnp_connect_word_append(kpnp_span_of(inner_ff, sizeof inner_ff - 1u), &one,
		                                    kpnp_mspan_of(out, sizeof out), &len) == KPNP_E_INVALID);
	}
	/* not a connectionless packet; a buffer too tight */
	TEST_CHECK(kpnp_connect_word_append(kpnp_span_of("connect", 7u), &one, kpnp_mspan_of(out, sizeof out), &len) ==
	           KPNP_E_INVALID);
	TEST_CHECK(kpnp_connect_word_append(kpnp_span_of(without, sizeof without - 1u), &one, kpnp_mspan_of(out, 20u),
	                                    &len) == KPNP_E_BUFFER && len == 0u);
}

/* 4.2, REQ-ANSWER-001: the first version of the client's list that the server lists. */
static void version_choice(void)
{
	kpnp_proto_ver got = kpnp_proto_ver_of(0u);
	VERS(client21, 2u, 1u);
	VERS(client12, 1u, 2u);
	VERS(server1, 1u);
	VERS(server21, 2u, 1u);
	VERS(server3, 3u);

	TEST_CHECK(kpnp_version_choose(&client21, &server1, &got) == KPNP_OK && got.v == 1u);
	TEST_CHECK(kpnp_version_choose(&client21, &server21, &got) == KPNP_OK && got.v == 2u);
	TEST_CHECK(kpnp_version_choose(&client12, &server21, &got) == KPNP_OK && got.v == 1u);
	got = kpnp_proto_ver_of(77u);
	TEST_CHECK(kpnp_version_choose(&client21, &server3, &got) == KPNP_EMPTY && got.v == 77u);
}

/* 4.2, REQ-ANSWER-001 (negotiation:accept): the two tokens, the identifier as eight lower-case hex digits. */
static void accept_bytes(void)
{
	uint8_t buf[64];
	uint8_t tight[19];
	size_t len = 99u;

	TEST_CHECK(kpnp_accept_write(kpnp_proto_ver_of(1u), kpnp_conn_id_of(0x5e01c2a7u), kpnp_mspan_of(buf, sizeof buf),
	                             &len) == KPNP_OK);
	TEST_CHECK(len == 20u && memcmp(buf, " kpnp=1 cid=5e01c2a7", len) == 0);
	TEST_CHECK(kpnp_accept_write(kpnp_proto_ver_of(999u), kpnp_conn_id_of(0xFFFFFFFFu), kpnp_mspan_of(buf, sizeof buf),
	                             &len) == KPNP_OK);
	TEST_CHECK(len == KPNP_ACCEPT_TOKENS_MAX && memcmp(buf, " kpnp=999 cid=ffffffff", len) == 0);
	TEST_CHECK(kpnp_accept_write(kpnp_proto_ver_of(12u), kpnp_conn_id_of(1u), kpnp_mspan_of(buf, sizeof buf), &len) ==
	           KPNP_OK);
	TEST_CHECK(len == 21u && memcmp(buf, " kpnp=12 cid=00000001", len) == 0);
	TEST_CHECK(kpnp_accept_write(kpnp_proto_ver_of(1u), kpnp_conn_id_of(1u), kpnp_mspan_of(tight, sizeof tight), &len) ==
	               KPNP_E_BUFFER && len == 0u);
	TEST_CHECK(kpnp_accept_write(kpnp_proto_ver_of(0u), kpnp_conn_id_of(1u), kpnp_mspan_of(buf, sizeof buf), &len) ==
	           KPNP_E_INVALID);
	TEST_CHECK(kpnp_accept_write(kpnp_proto_ver_of(1000u), kpnp_conn_id_of(1u), kpnp_mspan_of(buf, sizeof buf), &len) ==
	           KPNP_E_INVALID);
}

/* The kind (and for KPNP, the version and the connection) an answer line gives with the list sent = {1}. */
static void expect_answer(const char *line, size_t len, uint32_t kind, uint32_t version, uint32_t conn)
{
	VERS(sent, 1u);
	kpnp_answer_read out;
	kpnp_result r;

	memset(&out, 0xAA, sizeof out);
	out.size = (uint32_t)sizeof out;
	r = kpnp_answer_classify(kpnp_span_of(line, len), &sent, &out);
	TEST_CHECK_(r == KPNP_OK && out.kind == kind && out.version.v == version && out.conn.v == conn,
	            "answer [%s]: result %d kind %u version %u conn %08x", line, (int)r, (unsigned)out.kind,
	            (unsigned)out.version.v, (unsigned)out.conn.v);
}

#define ANSWER(line, kind, version, conn) expect_answer(line, sizeof(line) - 1u, kind, version, conn)

/* 4.3, REQ-FALLBACK-001: the first word is client_connect and none after it begins with "kpnp=" or "cid=": a
   protocol 32 answer, whatever else it says. */
static void classify_p32(void)
{
	ANSWER("client_connect", KPNP_ANSWER_P32, 0u, 0u);
	ANSWER("client_connect\n", KPNP_ANSWER_P32, 0u, 0u);
	ANSWER("client_connect extra words", KPNP_ANSWER_P32, 0u, 0u);
	ANSWER("client_connect xkpnp=1 cid", KPNP_ANSWER_P32, 0u, 0u);
	ANSWER("client_connect Kpnp=1 CID=5e01c2a7", KPNP_ANSWER_P32, 0u, 0u);
}

/* 4.3, reading 2 (negotiation:accept): the line is the accept-line, the version one the client listed, the
   identifier not zero. */
static void classify_kpnp(void)
{
	ANSWER("client_connect kpnp=1 cid=5e01c2a7", KPNP_ANSWER_KPNP, 1u, 0x5e01c2a7u);
	ANSWER("client_connect kpnp=1 cid=5e01c2a7\n", KPNP_ANSWER_KPNP, 1u, 0x5e01c2a7u);
	ANSWER("client_connect kpnp=1 cid=00000001", KPNP_ANSWER_KPNP, 1u, 1u);
	ANSWER("client_connect kpnp=1 cid=ffffffff", KPNP_ANSWER_KPNP, 1u, 0xFFFFFFFFu);
	/* the line ends at a zero byte or the byte 0xFF as at a line feed (4.3): what follows is not read */
	expect_answer("client_connect kpnp=1 cid=5e01c2a7\0 x", 37u, KPNP_ANSWER_KPNP, 1u, 0x5e01c2a7u);
	expect_answer("client_connect kpnp=1 cid=5e01c2a7\xff" "z", 36u, KPNP_ANSWER_KPNP, 1u, 0x5e01c2a7u);
	expect_answer("client_connect kpnp=1 cid=5e01c2a7\n kpnp=2", 42u, KPNP_ANSWER_KPNP, 1u, 0x5e01c2a7u);
}

/* 4.2, 4.3, REQ-ANSWER-007, REQ-CONNECT-019: a server sends no line feed after the identifier, and a client takes
   the accept-line with or without one; an upper-case prefix is no connect word, so that answer is a protocol 32 one. */
static void accept_line_no_lf(void)
{
	uint8_t buf[32];
	size_t len = 0u;

	ANSWER("client_connect kpnp=1 cid=5e01c2a7", KPNP_ANSWER_KPNP, 1u, 0x5e01c2a7u);
	ANSWER("client_connect kpnp=1 cid=5e01c2a7\n", KPNP_ANSWER_KPNP, 1u, 0x5e01c2a7u);
	ANSWER("client_connect kpnp=1 cid=5e01c2a7\r\n", KPNP_ANSWER_ABANDON, 0u, 0u);
	TEST_CHECK(kpnp_accept_write(kpnp_proto_ver_of(1u), kpnp_conn_id_of(0x5e01c2a7u), kpnp_mspan_of(buf, sizeof buf),
	                             &len) == KPNP_OK && len == 20u && buf[len - 1u] != '\n');
	/* a repeated version is no one version, even where the list reads as one */
	ANSWER("client_connect kpnp=1,1 cid=5e01c2a7", KPNP_ANSWER_ABANDON, 0u, 0u);
	ANSWER("client_connect KPNP=1 CID=5e01c2a7", KPNP_ANSWER_P32, 0u, 0u);
}

/* 4.3, REQ-FALLBACK-002 (negotiation:abandon): anything else whose first word is client_connect, once a token of
   KPNP is there. */
static void classify_abandon(void)
{
	ANSWER("client_connect kpnp=2 cid=5e01c2a7", KPNP_ANSWER_ABANDON, 0u, 0u);
	ANSWER("client_connect kpnp=1 cid=00000000", KPNP_ANSWER_ABANDON, 0u, 0u);
	ANSWER("client_connect kpnp=1 cid=5E01C2A7", KPNP_ANSWER_ABANDON, 0u, 0u);
	ANSWER("client_connect kpnp=1 cid=5e01c2a", KPNP_ANSWER_ABANDON, 0u, 0u);
	ANSWER("client_connect kpnp=1 cid=5e01c2a70", KPNP_ANSWER_ABANDON, 0u, 0u);
	ANSWER("client_connect kpnp=1 cid=5e01c2ag", KPNP_ANSWER_ABANDON, 0u, 0u);
	ANSWER("client_connect kpnp=1", KPNP_ANSWER_ABANDON, 0u, 0u);
	ANSWER("client_connect cid=5e01c2a7", KPNP_ANSWER_ABANDON, 0u, 0u);
	ANSWER("client_connect cid=5e01c2a7 kpnp=1", KPNP_ANSWER_ABANDON, 0u, 0u);
	ANSWER("client_connect kpnp=1 cid=5e01c2a7 extra", KPNP_ANSWER_ABANDON, 0u, 0u);
	ANSWER("client_connect extra kpnp=1 cid=5e01c2a7", KPNP_ANSWER_ABANDON, 0u, 0u);
	ANSWER("client_connect kpnp=1,2 cid=5e01c2a7", KPNP_ANSWER_ABANDON, 0u, 0u);
	ANSWER("client_connect kpnp=01 cid=5e01c2a7", KPNP_ANSWER_ABANDON, 0u, 0u);
	ANSWER("client_connect kpnp= cid=5e01c2a7", KPNP_ANSWER_ABANDON, 0u, 0u);
	ANSWER("client_connect kpnp=1 kpnp=1", KPNP_ANSWER_ABANDON, 0u, 0u);
}

/* 4.3: an answer whose first word is not client_connect (a print, a challenge) is not an answer to read. */
static void classify_other(void)
{
	ANSWER("print\nThis server needs a newer Kingpin client (kpnp=1)\n", KPNP_ANSWER_OTHER, 0u, 0u);
	ANSWER("", KPNP_ANSWER_OTHER, 0u, 0u);
	ANSWER("\n", KPNP_ANSWER_OTHER, 0u, 0u);
	ANSWER("Client_connect", KPNP_ANSWER_OTHER, 0u, 0u);
	ANSWER("xclient_connect kpnp=1 cid=5e01c2a7", KPNP_ANSWER_OTHER, 0u, 0u);
	ANSWER("challenge 12345", KPNP_ANSWER_OTHER, 0u, 0u);
}

/* 4.3, 4.1.1: readings 1 and 3 read the line as a protocol 32 client does: the arguments of the argument split
   (separators 0x01 to 0x20, quotes, "//"), the line ending at the first line feed, zero byte or 0xFF. Reading 2
   takes the accept-line byte for byte (4.2) in the line so cut, so a line a protocol 32 client would read the same
   way but that is not that line is abandoned, and what follows the end of the line is not read (B.35, B.39). */
static void answer_split(void)
{
	/* a stock answer with other separators, quotes or a comment is still one */
	ANSWER("client_connect\tfoo", KPNP_ANSWER_P32, 0u, 0u);
	ANSWER("  \"client_connect\"  foo", KPNP_ANSWER_P32, 0u, 0u);
	ANSWER("client_connect // kpnp=1", KPNP_ANSWER_P32, 0u, 0u);
	ANSWER("client_connect\nkpnp=1 cid=5e01c2a7", KPNP_ANSWER_P32, 0u, 0u);
	ANSWER("client_connect\xff kpnp=1 cid=5e01c2a7", KPNP_ANSWER_P32, 0u, 0u);
	ANSWER("client_connect\0 kpnp=1 cid=5e01c2a7", KPNP_ANSWER_P32, 0u, 0u);
	/* the same words with anything but a single space between them, are not the accept-line */
	ANSWER("client_connect\tkpnp=1\x01 cid=5e01c2a7", KPNP_ANSWER_ABANDON, 0u, 0u);
	ANSWER("client_connect  kpnp=1  cid=5e01c2a7", KPNP_ANSWER_ABANDON, 0u, 0u);
	ANSWER("  client_connect kpnp=1 cid=5e01c2a7", KPNP_ANSWER_ABANDON, 0u, 0u);
	ANSWER("client_connect kpnp=1 cid=5e01c2a7  ", KPNP_ANSWER_ABANDON, 0u, 0u);
	ANSWER("client_connect \"kpnp=1\" \"cid=5e01c2a7\"", KPNP_ANSWER_ABANDON, 0u, 0u);
	ANSWER("\"client_connect\" kpnp=1 cid=5e01c2a7", KPNP_ANSWER_ABANDON, 0u, 0u);
	ANSWER("client_connect \"kpnp=1 cid=5e01c2a7\"", KPNP_ANSWER_ABANDON, 0u, 0u);
	ANSWER("client_connect kpnp=1 cid=5e01c2a7 //x", KPNP_ANSWER_ABANDON, 0u, 0u);
	ANSWER("client_connect kpnp=1 cid=5e01c2a7\nextra", KPNP_ANSWER_KPNP, 1u, 0x5e01c2a7u);
	ANSWER("client_connect kpnp=1 cid=5e01c2a7\n\n", KPNP_ANSWER_KPNP, 1u, 0x5e01c2a7u);
	ANSWER("client_connect kpnp=1 cid=5e01c2a7\xff" "extra", KPNP_ANSWER_KPNP, 1u, 0x5e01c2a7u);
	ANSWER("client_connect kpnp=1 cid=5e01c2a7\0" "extra", KPNP_ANSWER_KPNP, 1u, 0x5e01c2a7u);
}

/* 4.3: the list sent decides which version is one the client listed, and holds 1 to 8 versions. */
static void classify_sent(void)
{
	static const char line[] = "client_connect kpnp=2 cid=00000007";
	kpnp_answer_read out;
	VERS(sent21, 2u, 1u);
	VERS(sent1, 1u);
	VERS(sent_none, 1u);
	VERS(sent_nine, 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u);

	sent_none.count = 0u;
	sent_nine.count = 9u;
	memset(&out, 0, sizeof out);
	out.size = (uint32_t)sizeof out;
	TEST_CHECK(kpnp_answer_classify(kpnp_span_of(line, sizeof line - 1u), &sent_none, &out) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_answer_classify(kpnp_span_of(line, sizeof line - 1u), &sent_nine, &out) == KPNP_E_INVALID);

	memset(&out, 0, sizeof out);
	out.size = (uint32_t)sizeof out;
	TEST_CHECK(kpnp_answer_classify(kpnp_span_of(line, sizeof line - 1u), &sent21, &out) == KPNP_OK);
	TEST_CHECK(out.kind == KPNP_ANSWER_KPNP && out.version.v == 2u && out.conn.v == 7u);
	TEST_CHECK(kpnp_answer_classify(kpnp_span_of(line, sizeof line - 1u), &sent1, &out) == KPNP_OK);
	TEST_CHECK(out.kind == KPNP_ANSWER_ABANDON && out.version.v == 0u && out.conn.v == 0u);
}

/* The refusal bytes for text, the list {1} and a request of request_len bytes; the length written. */
static size_t refuse(const char *text, size_t text_len, size_t request_len, kpnp_mspan out, kpnp_result *r)
{
	VERS(server, 1u);
	size_t len = 99u;

	*r = kpnp_refusal_write(kpnp_span_of(text, text_len), &server, request_len, out, &len);
	return len;
}

/* A buffer for refuse, of cap bytes. */
#define ROOM(buf, cap) kpnp_mspan_of(buf, cap)

/* 4.3, REQ-FALLBACK-005, -006, -012 to -017 (negotiation:refusal): A.2's examples of the length arithmetic. */
static void refusal_a2(void)
{
	static const char text[] = "This server needs a newer Kingpin client";
	static const char want30[] = FF4 "print\nThis serve (kpnp=1)\n";
	uint8_t out[128];
	kpnp_result r;
	size_t len;

	len = refuse(text, sizeof text - 1u, 30u, ROOM(out, sizeof out), &r);
	TEST_CHECK(r == KPNP_OK && len == 30u && len == sizeof want30 - 1u && memcmp(out, want30, len) == 0);
	len = refuse(text, sizeof text - 1u, 19u, ROOM(out, sizeof out), &r);
	TEST_CHECK(r == KPNP_EMPTY && len == 0u);
	TEST_CHECK(KPNP_REFUSAL_HEAD_LEN == sizeof(FF4 "print\n") - 1u);
	/* 20 bytes: the head and the refusal-end, no text */
	len = refuse(text, sizeof text - 1u, 20u, ROOM(out, sizeof out), &r);
	TEST_CHECK(r == KPNP_OK && len == 20u && memcmp(out, FF4 "print\n (kpnp=1)\n", len) == 0);
	/* the whole text fits at 60 bytes (the same length as the request is sent), and one byte less cuts one byte */
	len = refuse(text, sizeof text - 1u, 60u, ROOM(out, sizeof out), &r);
	TEST_CHECK(r == KPNP_OK && len == 60u && memcmp(out + KPNP_REFUSAL_HEAD_LEN, text, sizeof text - 1u) == 0);
	len = refuse(text, sizeof text - 1u, 59u, ROOM(out, sizeof out), &r);
	TEST_CHECK(r == KPNP_OK && len == 59u && memcmp(out + KPNP_REFUSAL_HEAD_LEN, text, sizeof text - 2u) == 0);
	len = refuse(text, sizeof text - 1u, 1000u, ROOM(out, sizeof out), &r);
	TEST_CHECK(r == KPNP_OK && len == 60u);
}

/* 4.3, REQ-FALLBACK-010: a UTF-8 sequence is not cut; the text is cut back to the start of the sequence. Text that
   is not UTF-8 has no sequence to keep whole and is cut where the room ends. */
static void refusal_cut_not_utf8(void)
{
	static const char two[] = "abc\xc3\xa9" "def";            /* e acute */
	static const char three[] = "a\xe2\x82\xac" "bc";          /* euro sign */
	static const char four[] = "a\xf0\x9f\x98\x80" "bc";       /* an emoticon */
	static const char bad[] = "\x80\x80\x80\x80\x80\x80";     /* continuation bytes only */
	static const char stray[] = "ab\x80" "c";
	uint8_t out[128];
	kpnp_result r;
	size_t len;
	size_t room;

	/* room is the text bytes that fit: the request is 20 bytes plus room */
	len = refuse(two, sizeof two - 1u, 20u + 4u, ROOM(out, sizeof out), &r);
	TEST_CHECK(r == KPNP_OK && len == 20u + 3u && memcmp(out + 10, "abc (", 5u) == 0);
	len = refuse(two, sizeof two - 1u, 20u + 5u, ROOM(out, sizeof out), &r);
	TEST_CHECK(r == KPNP_OK && len == 20u + 5u && memcmp(out + 10, "abc\xc3\xa9 (", 7u) == 0);
	for (room = 0u; room <= sizeof three - 1u; room++) {
		len = refuse(three, sizeof three - 1u, 20u + room, ROOM(out, sizeof out), &r);
		TEST_CHECK_(r == KPNP_OK && len == 20u + (room < 2u ? room : room < 4u ? 1u : room), "euro, room %u: %u",
		            (unsigned)room, (unsigned)len);
	}
	for (room = 1u; room <= sizeof four - 1u; room++) {
		len = refuse(four, sizeof four - 1u, 20u + room, ROOM(out, sizeof out), &r);
		TEST_CHECK_(r == KPNP_OK && len == 20u + (room < 2u ? room : room < 5u ? 1u : room), "emoticon, room %u: %u",
		            (unsigned)room, (unsigned)len);
	}
	len = refuse(bad, sizeof bad - 1u, 20u + 3u, ROOM(out, sizeof out), &r);
	TEST_CHECK(r == KPNP_OK && len == 23u);
	/* a stray continuation byte after an ASCII byte: nothing starts a sequence, so 'b' stays */
	len = refuse(stray, sizeof stray - 1u, 20u + 2u, ROOM(out, sizeof out), &r);
	TEST_CHECK(r == KPNP_OK && len == 22u && memcmp(out + 10, "ab (", 4u) == 0);
}

/* 4.3, REQ-FALLBACK-008: the text is written as given, whatever its encoding: a server that writes non-ASCII text
   gets those bytes (the choice of ASCII is the server's). */
static void refusal_text_as_given(void)
{
	static const char text[] = "caf\xc3\xa9 \xe2\x82\xac";
	uint8_t out[64];
	kpnp_result r;
	size_t len = refuse(text, sizeof text - 1u, 100u, ROOM(out, sizeof out), &r);

	TEST_CHECK(r == KPNP_OK && len == 20u + sizeof text - 1u && memcmp(out + 10, text, sizeof text - 1u) == 0);
}

/* 4.3, REQ-FALLBACK-005: a server list that cannot be written as a connect word (a repeat, a version out of range,
   a count of 0 or 9) refuses the whole refusal. */
static void refusal_server_list(void)
{
	uint8_t out[64];
	size_t len = 0u;
	VERS(repeated, 1u, 1u);
	VERS(zero, 0u);
	VERS(none, 1u);

	none.count = 0u;
	TEST_CHECK(kpnp_refusal_write(kpnp_span_of("x", 1u), &repeated, 100u, ROOM(out, sizeof out), &len) ==
	           KPNP_E_INVALID);
	TEST_CHECK(kpnp_refusal_write(kpnp_span_of("x", 1u), &zero, 100u, ROOM(out, sizeof out), &len) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_refusal_write(kpnp_span_of("x", 1u), &none, 100u, ROOM(out, sizeof out), &len) == KPNP_E_INVALID);
}

/* 4.3, REQ-FALLBACK-014: a byte 0xFF or 0x00 in the text is refused; a buffer too tight is KPNP_E_BUFFER. */
static void refusal_checks(void)
{
	static const char with_ff[] = "ab\xff" "c";
	static const char with_zero[] = "ab\0c";
	uint8_t out[128];
	uint8_t tight[25];
	kpnp_result r;
	size_t len;

	(void)refuse(with_ff, sizeof with_ff - 1u, 100u, ROOM(out, sizeof out), &r);
	TEST_CHECK(r == KPNP_E_INVALID);
	(void)refuse(with_zero, sizeof with_zero - 1u, 100u, ROOM(out, sizeof out), &r);
	TEST_CHECK(r == KPNP_E_INVALID);
	len = refuse("abcdefghij", 10u, 100u, ROOM(tight, sizeof tight), &r);
	TEST_CHECK(r == KPNP_E_BUFFER && len == 0u);
	len = refuse("abc", 3u, 100u, ROOM(tight, sizeof tight), &r);
	TEST_CHECK(r == KPNP_OK && len == 23u);
	len = refuse("", 0u, 100u, ROOM(out, sizeof out), &r);
	TEST_CHECK(r == KPNP_OK && len == 20u);
	/* a line feed in the text is allowed by the grammar (x01-FE) */
	len = refuse("a\nb", 3u, 100u, ROOM(out, sizeof out), &r);
	TEST_CHECK(r == KPNP_OK && len == 23u && memcmp(out + 10, "a\nb (kpnp=1)\n", 3u + 10u) == 0);
}

static void expect_read(const char *text, size_t len, const uint32_t *want, uint32_t n)
{
	kpnp_versions got = versions_of(NULL, 0u);
	kpnp_result r = kpnp_refusal_read(kpnp_span_of(text, len), &got);

	if (n == 0u) {
		TEST_CHECK_(r == KPNP_EMPTY && got.count == 0u, "no versions in [%s]", text);
	} else {
		TEST_CHECK_(r == KPNP_OK && same_list(&got, want, n), "versions of [%s]", text);
	}
}

#define READ_NONE(text) expect_read(text, sizeof(text) - 1u, NULL, 0u)
#define READ_LIST(text, ...) \
	do { \
		static const uint32_t want_[] = {__VA_ARGS__}; \
		expect_read(text, sizeof(text) - 1u, want_, (uint32_t)(COUNT_OF(want_))); \
	} while (0)

/* 4.3: the refusal-end may arrive without its line feed; the reader accepts it. */
static void refusal_without_lf(void)
{
	READ_LIST("This serve (kpnp=1)", 1u);
	READ_LIST("text (kpnp=2,1)", 2u, 1u);
	READ_NONE("text (kpnp=1)\n\n");
	READ_NONE("text (kpnp=1) ");
}

/* 4.3: the refusal-end of a print text: " (" word ")" and a line feed. */
static void refusal_read(void)
{
	READ_LIST("This serve (kpnp=1)\n", 1u);
	READ_LIST("text (kpnp=2,1)\n", 2u, 1u);
	READ_LIST(" (kpnp=999)\n", 999u);
	READ_LIST("a (b) (kpnp=3)\n", 3u);
	READ_LIST("see (kpnp=9) now (kpnp=1)\n", 1u);
	READ_NONE("");
	READ_NONE("\n");
	READ_NONE("no versions here\n");
	READ_NONE("text(kpnp=1)\n");
	READ_NONE("(kpnp=1)\n");
	READ_NONE("text (kpnp=1\n");
	READ_NONE("text (kpnp=)\n");
	READ_NONE("text (kpnp=0)\n");
	READ_NONE("text (KPNP=1)\n");
	READ_NONE("text (kpnp=1) \n");
	READ_NONE("text (kpnp=1)\n\n");
	READ_NONE("text (");
	READ_NONE(")");
}

/* What the writer wrote reads back as the list that was given (REQ-FALLBACK-005). */
static void refusal_round_trip(void)
{
	uint8_t out[128];
	size_t len = 0u;
	kpnp_versions back = versions_of(NULL, 0u);
	VERS(server, 3u, 1u, 2u);

	TEST_ASSERT(kpnp_refusal_write(kpnp_span_of("Needs newer", 11u), &server, 100u, kpnp_mspan_of(out, sizeof out),
	                               &len) == KPNP_OK);
	TEST_CHECK(len == 10u + 11u + 2u + 10u + 2u && memcmp(out, FF4 "print\n", 10u) == 0);
	TEST_CHECK(kpnp_refusal_read(kpnp_span_of(out + 10, len - 10u), &back) == KPNP_OK);
	TEST_CHECK(same_list(&back, server_list, 3u));
}

/* TB2: a refusal and an answer are sized by the request that asked: a request of any length gives a refusal no
   longer than it. */
static void refusal_never_longer(void)
{
	static const char text[] = "This server needs a newer Kingpin client";
	uint8_t out[128];
	size_t request_len;

	for (request_len = 0u; request_len < 80u; request_len++) {
		kpnp_result r;
		size_t len = refuse(text, sizeof text - 1u, request_len, ROOM(out, sizeof out), &r);

		TEST_CHECK_(len <= request_len && (r == KPNP_OK) == (request_len >= 20u), "request of %u", (unsigned)request_len);
	}
}

TEST_LIST = {
	{"word_grammar", word_grammar},
	{"repeated_version_once", repeated_version_once},
	{"connect_prefix_lower_case", connect_prefix_lower_case},
	{"word_write", word_write},
	{"word_round_trip", word_round_trip},
	{"append_544", append_544},
	{"append_a2", append_a2},
	{"version_choice", version_choice},
	{"accept_bytes", accept_bytes},
	{"classify_p32", classify_p32},
	{"classify_kpnp", classify_kpnp},
	{"classify_abandon", classify_abandon},
	{"classify_other", classify_other},
	{"accept_line_no_lf", accept_line_no_lf},
	{"answer_split", answer_split},
	{"classify_sent", classify_sent},
	{"refusal_a2", refusal_a2},
	{"refusal_cut_not_utf8", refusal_cut_not_utf8},
	{"refusal_text_as_given", refusal_text_as_given},
	{"refusal_server_list", refusal_server_list},
	{"refusal_checks", refusal_checks},
	{"refusal_read", refusal_read},
	{"refusal_without_lf", refusal_without_lf},
	{"refusal_round_trip", refusal_round_trip},
	{"refusal_never_longer", refusal_never_longer},
	{"separators", separators},
	{"comments", comments},
	{"quotes", quotes},
	{"ordinary_bytes", ordinary_bytes},
	{"comment_at_start", comment_at_start},
	{"iterator_checks", iterator_checks},
	{"connect_lines", connect_lines},
	{"empty_connect_request", empty_connect_request},
	{"connect_words", connect_words},
	{NULL, NULL}
};
