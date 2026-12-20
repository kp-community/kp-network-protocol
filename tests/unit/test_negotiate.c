/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.negotiate: the argument split of 4.1.1, the line of a connect request and its connect word (4.1), through
   the public codec header kpnp/codec/negotiate.h. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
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

/* 4.1: the line is the bytes after the four of all ones up to the first line feed, zero byte or 0xFF: a word after
   the end of the line is not found. A request that does not begin with four bytes of all ones is malformed. */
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

TEST_LIST = {
	{"separators", separators},
	{"comments", comments},
	{"quotes", quotes},
	{"ordinary_bytes", ordinary_bytes},
	{"comment_at_start", comment_at_start},
	{"iterator_checks", iterator_checks},
	{"connect_lines", connect_lines},
	{"connect_words", connect_words},
	{NULL, NULL}
};
