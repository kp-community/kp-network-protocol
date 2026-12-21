/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The fuzz target of the negotiation text (kpnp/codec/negotiate.h, RFC 4.1 to 4.3). The input is

     k | bytes

   where k (the first byte) sets the length of the connect request a refusal answers (3 * k bytes) and the bytes are
   used as a connect request, an answer line, a print text and the text for the user of a refusal, all of them in
   one run. Each function is checked against its contract, worked out apart from it:
     - the connect word found lies inside the request and begins with "kpnp="; a word that parses lists 1 to 8
       versions of 1 to 999, none twice: the versions of the word in its order, a repeat dropped (a walk over the
       word's bytes decides), and the list writes back as "kpnp=" and those versions;
     - an answer line (the list sent is {1}) gives kind 1 to 4, and KPNP only with version 1 and a connection other
       than 0 (zero otherwise), and then the line is the accept-line rebuilt from them (with at most one line
       feed at the end);
     - the versions a print text lists are the ones its refusal-end gives, and write back to the same bytes;
     - a refusal is never longer than the request it answers, begins with the four bytes and "print", ends with the
       refusal-end, holds a prefix of the text that does not end inside a UTF-8 sequence, and is KPNP_EMPTY exactly
       when the request is under the refusal-end and head; a refusal that was written reads back as the list it
       gave;
     - a request with the word appended is at most 544 bytes, or is KPNP_EMPTY and unchanged; it is refused
       (KPNP_E_INVALID) when its line ends before the place of the word.
   A broken rule aborts, which the fuzzer reports as a crash. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FUZZ_TARGET "fuzz_connect"
#include "fuzz_check.h"
#include "kpnp/codec/negotiate.h"

#define MAX_INPUT 4096u
#define REQUEST_UNIT 3u
#define SLACK 64u
#define UTF8_CONT_MAX 3u

/* 4.3: the four bytes of all ones, "print" and a line feed; the refusal-end for the list {1}. */
static const uint8_t g_head[] = {0xFF, 0xFF, 0xFF, 0xFF, 'p', 'r', 'i', 'n', 't', '\n'};
static const char g_tail[] = " (kpnp=1)\n";
#define REFUSAL_MIN (sizeof g_head + sizeof g_tail - 1u)

static kpnp_versions fresh(void)
{
	kpnp_versions v;

	memset(&v, 0, sizeof v);
	v.size = (uint32_t)sizeof v;
	return v;
}

/* Whether a version appears twice in the list: a list a reader gives never does (4.1). */
static bool listed_twice(const kpnp_versions *v)
{
	uint32_t i;
	uint32_t j;

	for (i = 0u; i < v->count; i++) {
		for (j = 0u; j < i; j++) {
			if (v->v[i].v == v->v[j].v) {
				return true;
			}
		}
	}
	return false;
}

/* 4.1: the versions of a word that parsed, by a walk over its bytes: each number between the commas, a repeat of an
   earlier one dropped. Also builds the word the list is written as: "kpnp=" and the kept versions. */
static uint32_t walk_word(kpnp_span word, uint32_t *kept, char *written)
{
	uint32_t count = 0u;
	uint32_t n = 0u;
	size_t i;
	size_t w = 5u;

	memcpy(written, "kpnp=", 5u);
	for (i = 5u; i <= word.n; i++) {
		uint32_t j;
		bool seen = false;

		if (i < word.n && word.p[i] != ',') {
			n = n * 10u + (uint32_t)(word.p[i] - '0');
			continue;
		}
		for (j = 0u; j < count; j++) {
			seen = seen || kept[j] == n;
		}
		if (!seen) {
			w += (size_t)sprintf(written + w, count == 0u ? "%u" : ",%u", (unsigned)n);
			kept[count++] = n;
		}
		n = 0u;
	}
	written[w] = '\0';
	return count;
}

/* A list that parsed holds 1 to 8 versions of 1 to 999, none twice and in the order of first appearance in the word,
   and written back it is the word with its repeats dropped. */
static void check_list(kpnp_span word, const kpnp_versions *v)
{
	uint8_t buf[64];
	uint32_t kept[KPNP_CONNECT_VERSIONS_MAX];
	char written[64];
	size_t len = 0u;
	uint32_t count;
	uint32_t i;

	CHECK(v->count >= 1u && v->count <= KPNP_CONNECT_VERSIONS_MAX);
	for (i = 0u; i < v->count; i++) {
		CHECK(v->v[i].v >= 1u && v->v[i].v <= 999u);
	}
	count = walk_word(word, kept, written);
	CHECK(!listed_twice(v) && count == v->count);
	for (i = 0u; i < count; i++) {
		CHECK(kept[i] == v->v[i].v);
	}
	CHECK(kpnp_connect_word_write(v, kpnp_mspan_of(buf, sizeof buf), &len) == KPNP_OK);
	CHECK(len == strlen(written) && memcmp(buf, written, len) == 0);
}

/* Whether the request begins with four bytes of all ones. */
static bool begins_with_ones(kpnp_span request)
{
	return request.n >= 4u && request.p[0] == 0xFFu && request.p[1] == 0xFFu && request.p[2] == 0xFFu &&
	       request.p[3] == 0xFFu;
}

static void run_word(kpnp_span request)
{
	kpnp_span word;
	kpnp_versions v = fresh();
	kpnp_result r = kpnp_connect_word_find(request, &word);

	CHECK(r == KPNP_OK || r == KPNP_EMPTY || r == KPNP_E_MALFORMED);
	CHECK((r == KPNP_E_MALFORMED) == !begins_with_ones(request));
	/* 4.1 (REQ-CONNECT-020): a request with no "k" after the four bytes has no fifth argument, so no word */
	if (begins_with_ones(request) && memchr(request.p + 4, 'k', request.n - 4u) == NULL) {
		CHECK(r == KPNP_EMPTY);
	}
	if (r != KPNP_OK) {
		return;
	}
	CHECK(word.p >= request.p && word.p + word.n <= request.p + request.n && word.n >= 5u);
	CHECK(memcmp(word.p, "kpnp=", 5u) == 0);
	r = kpnp_connect_word_parse(word, &v);
	CHECK(r == KPNP_OK || (r == KPNP_E_MALFORMED && v.count == 0u));
	if (r == KPNP_OK) {
		check_list(word, &v);
	}
}

static void run_answer(kpnp_span line)
{
	kpnp_versions sent = fresh();
	kpnp_answer_read a;
	kpnp_result r;

	sent.count = 1u;
	sent.v[0] = kpnp_proto_ver_of(1u);
	memset(&a, 0, sizeof a);
	a.size = (uint32_t)sizeof a;
	r = kpnp_answer_classify(line, &sent, &a);
	CHECK(r == KPNP_OK && a.kind >= KPNP_ANSWER_P32 && a.kind <= KPNP_ANSWER_OTHER);
	if (a.kind == KPNP_ANSWER_KPNP) {
		static const char name[] = "client_connect";
		uint8_t buf[64];
		size_t len = 0u;

		CHECK(a.version.v == 1u && a.conn.v != 0u);
		memcpy(buf, name, sizeof name - 1u);
		CHECK(kpnp_accept_write(a.version, a.conn, kpnp_mspan_of(buf + sizeof name - 1u, sizeof buf - sizeof name + 1u),
		                        &len) == KPNP_OK);
		len += sizeof name - 1u;
		CHECK(line.n >= len && memcmp(line.p, buf, len) == 0);
		CHECK(line.n == len || line.p[len] == '\n' || line.p[len] == 0x00 || line.p[len] == 0xFF); /* 4.3: the line ends */
	} else {
		CHECK(a.version.v == 0u && a.conn.v == 0u);
	}
}

static void run_refusal_read(kpnp_span text)
{
	kpnp_versions v = fresh();
	kpnp_result r = kpnp_refusal_read(text, &v);
	uint8_t buf[64];
	size_t len = 0u;
	size_t end = text.n;

	CHECK(r == KPNP_OK || r == KPNP_EMPTY);
	if (r != KPNP_OK) {
		CHECK(v.count == 0u);
		return;
	}
	CHECK(v.count >= 1u && !listed_twice(&v));
	CHECK(kpnp_connect_word_write(&v, kpnp_mspan_of(buf, sizeof buf), &len) == KPNP_OK);
	if (end != 0u && text.p[end - 1u] == '\n') {
		end--;
	}
	/* the word in the text is the list written, unless it repeated a version, in which case it is longer */
	CHECK(end >= len + 3u && text.p[end - 1u] == ')');
	if (text.p[end - 2u - len] == '(') {
		CHECK(memcmp(text.p + end - 1u - len, buf, len) == 0 && text.p[end - 3u - len] == ' ');
	}
}

static bool has_bad_byte(kpnp_span s)
{
	size_t i;

	for (i = 0u; i < s.n; i++) {
		if (s.p[i] == 0x00u || s.p[i] == 0xFFu) {
			return true;
		}
	}
	return false;
}

/* The text was cut at kept inside a UTF-8 sequence: the first byte removed continues a sequence whose start byte
   (11xxxxxx) lies within the three bytes before the cut, through continuation bytes only. */
static bool cuts_utf8(kpnp_span text, size_t kept)
{
	size_t i = kept;
	size_t steps;

	if (kept >= text.n || (text.p[kept] & 0xC0u) != 0x80u) {
		return false;
	}
	for (steps = 0u; steps < UTF8_CONT_MAX && i != 0u; steps++) {
		i--;
		if (text.p[i] >= 0xC0u) {
			return true;
		}
		if ((text.p[i] & 0xC0u) != 0x80u) {
			return false;
		}
	}
	return false;
}

static void run_refusal_write(kpnp_span text, size_t request_len)
{
	uint8_t out[MAX_INPUT + SLACK];
	kpnp_versions server = fresh();
	kpnp_versions back = fresh();
	size_t len = 0u;
	size_t kept;
	kpnp_result r;

	server.count = 1u;
	server.v[0] = kpnp_proto_ver_of(1u);
	r = kpnp_refusal_write(text, &server, request_len, kpnp_mspan_of(out, sizeof out), &len);
	if (has_bad_byte(text)) {
		CHECK(r == KPNP_E_INVALID);
		return;
	}
	if (request_len < REFUSAL_MIN) {
		CHECK(r == KPNP_EMPTY && len == 0u);
		return;
	}
	CHECK(r == KPNP_OK && len <= request_len && len >= REFUSAL_MIN);
	CHECK(memcmp(out, g_head, sizeof g_head) == 0);
	CHECK(memcmp(out + len - (sizeof g_tail - 1u), g_tail, sizeof g_tail - 1u) == 0);
	kept = len - REFUSAL_MIN;
	CHECK(kept <= text.n && (kept == 0u || memcmp(out + sizeof g_head, text.p, kept) == 0));
	/* no more is cut than the length asks for, but a cut inside a UTF-8 sequence goes back up to three bytes */
	CHECK(kept == text.n || request_len - len <= UTF8_CONT_MAX);
	CHECK(!cuts_utf8(text, kept));
	CHECK(kpnp_refusal_read(kpnp_span_of(out + sizeof g_head, len - sizeof g_head), &back) == KPNP_OK &&
	      back.count == 1u && back.v[0].v == 1u);
}

/* 4.1: the request begins with four bytes of all ones, and no line feed, zero byte or byte 0xFF follows them before
   the place of the word (the end, or the line feed that ends the request). */
static bool word_reachable(kpnp_span request)
{
	size_t at = request.n;
	size_t i = 4u;

	if (request.n < 4u || memcmp(request.p, "\xff\xff\xff\xff", 4u) != 0) {
		return false;
	}
	if (request.p[at - 1u] == '\n') {
		at--;
	}
	while (i < request.n && request.p[i] != '\n' && request.p[i] != 0x00u && request.p[i] != 0xFFu) {
		i++;
	}
	return i == at;
}

static void run_append(kpnp_span request)
{
	uint8_t out[MAX_INPUT + SLACK];
	kpnp_versions v = fresh();
	size_t len = 0u;
	kpnp_result r;

	v.count = 2u;
	v.v[0] = kpnp_proto_ver_of(1u);
	v.v[1] = kpnp_proto_ver_of(2u);
	r = kpnp_connect_word_append(request, &v, kpnp_mspan_of(out, sizeof out), &len);
	if (!word_reachable(request)) {
		CHECK(r == KPNP_E_INVALID);
		return;
	}
	if (r == KPNP_EMPTY) {
		CHECK(request.n + 9u > KPNP_CONNECT_REQ_MAX && len == request.n && memcmp(out, request.p, len) == 0);
		return;
	}
	CHECK(r == KPNP_OK && len == request.n + 9u && len <= KPNP_CONNECT_REQ_MAX);
	CHECK(memcmp(out + len - 9u - (request.p[request.n - 1u] == '\n' ? 1u : 0u), " kpnp=1,2", 9u) == 0);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	kpnp_span body;

	if (size == 0u || size > MAX_INPUT) {
		return 0;
	}
	body = kpnp_span_of(data + 1u, size - 1u);
	run_word(body);
	run_answer(body);
	run_refusal_read(body);
	run_refusal_write(body, (size_t)data[0] * REQUEST_UNIT);
	run_append(body);
	return 0;
}
