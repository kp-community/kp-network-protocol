/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The connect request as a KPNP server reads it (kpnp/codec/negotiate.h): the line of 4.1 and the argument split of
   4.1.1, the library's one implementation of it. */

#include "base/kpnp_argcheck.h"
#include "kpnp/codec/negotiate.h"

/* 4.1: the four bytes of all ones that begin a connectionless packet, and the argument the word is looked for from
   (the fifth, "connect" being argument zero). */
#define CONNECTIONLESS_LEN 4u
#define WORD_FIRST_ARG 5u
#define WORD_PREFIX "kpnp="
#define WORD_PREFIX_LEN 5u

/* The walk's own size and pad, as every function checks a struct. */
static kpnp_result check_iter(const kpnp_split_iter *it)
{
	kpnp_result r = kpnp_check_size(it->size, sizeof *it, sizeof *it);

	if (r != KPNP_OK) {
		return r;
	}
	return it->pad != 0u ? KPNP_E_INVALID : KPNP_OK;
}

/* 4.1.1: the bytes 0x01 to 0x20 separate arguments. */
static bool is_separator(uint8_t b)
{
	return b >= 0x01u && b <= 0x20u;
}

/* The bytes of s from offset at on (at is at most s.n); an empty span keeps its pointer, which may be NULL. */
static kpnp_span after(kpnp_span s, size_t at)
{
	return at == 0u ? s : kpnp_span_of(s.p + at, s.n - at);
}

/* 4.1.1: the walk starts at the first byte of the line. */
kpnp_result kpnp_split_begin(kpnp_split_iter *it, kpnp_span line)
{
	kpnp_result r;

	if (it == NULL || !kpnp_span_valid(line)) {
		return KPNP_E_INVALID;
	}
	r = check_iter(it);
	if (r == KPNP_OK) {
		it->rest = line;
	}
	return r;
}

/* 4.1.1: an argument that begins with a double quote runs to the next one, or to the end of the line. */
static kpnp_span quoted(kpnp_split_iter *it)
{
	kpnp_span s = after(it->rest, 1u);
	size_t n = 0u;

	while (n < s.n && s.p[n] != '"') {
		n++;
	}
	it->rest = n < s.n ? after(s, n + 1u) : after(s, s.n);
	return kpnp_span_of(s.p, n);
}

/* 4.1.1: any other argument runs to the next separator. */
static kpnp_span plain(kpnp_split_iter *it)
{
	kpnp_span s = it->rest;
	size_t n = 0u;

	while (n < s.n && !is_separator(s.p[n])) {
		n++;
	}
	it->rest = after(s, n);
	return kpnp_span_of(s.p, n);
}

/* 4.1.1 */
kpnp_result kpnp_split_next(kpnp_split_iter *it, kpnp_span *arg)
{
	kpnp_result r;
	size_t k = 0u;

	if (it == NULL || arg == NULL) {
		return KPNP_E_INVALID;
	}
	r = check_iter(it);
	if (r != KPNP_OK || !kpnp_span_valid(it->rest)) {
		return r != KPNP_OK ? r : KPNP_E_INVALID;
	}
	while (k < it->rest.n && is_separator(it->rest.p[k])) {
		k++;
	}
	it->rest = after(it->rest, k);
	if (it->rest.n == 0u || (it->rest.n >= 2u && it->rest.p[0] == '/' && it->rest.p[1] == '/')) {
		it->rest = after(it->rest, it->rest.n);
		return KPNP_EMPTY;
	}
	*arg = it->rest.p[0] == '"' ? quoted(it) : plain(it);
	return KPNP_OK;
}

/* 4.1: the line of a connect request, after the four bytes of all ones; it ends at the first line feed, zero byte
   or byte 0xFF. */
static kpnp_result connect_line(kpnp_span request, kpnp_span *line)
{
	kpnp_span s;
	size_t n = 0u;
	size_t i;

	if (!kpnp_span_valid(request)) {
		return KPNP_E_INVALID;
	}
	if (request.n < CONNECTIONLESS_LEN) {
		return KPNP_E_MALFORMED;
	}
	for (i = 0u; i < CONNECTIONLESS_LEN; i++) {
		if (request.p[i] != 0xFFu) {
			return KPNP_E_MALFORMED;
		}
	}
	s = after(request, CONNECTIONLESS_LEN);
	while (n < s.n && s.p[n] != 0x0Au && s.p[n] != 0x00u && s.p[n] != 0xFFu) {
		n++;
	}
	*line = kpnp_span_of(s.p, n);
	return KPNP_OK;
}

static bool begins_with_word_prefix(kpnp_span a)
{
	return a.n >= WORD_PREFIX_LEN && memcmp(a.p, WORD_PREFIX, WORD_PREFIX_LEN) == 0;
}

/* 4.1: the first argument from the fifth on that begins with "kpnp=". */
kpnp_result kpnp_connect_word_find(kpnp_span request, kpnp_span *word)
{
	kpnp_split_iter it;
	kpnp_span line;
	kpnp_span arg;
	size_t index = 0u;
	kpnp_result r;

	if (word == NULL) {
		return KPNP_E_INVALID;
	}
	r = connect_line(request, &line);
	if (r != KPNP_OK) {
		return r;
	}
	it.size = (uint32_t)sizeof it;
	it.pad = 0u;
	it.rest = line;
	while (kpnp_split_next(&it, &arg) == KPNP_OK) {
		if (index >= WORD_FIRST_ARG && begins_with_word_prefix(arg)) {
			*word = arg;
			return KPNP_OK;
		}
		index++;
	}
	return KPNP_EMPTY;
}
