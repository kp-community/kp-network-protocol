/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The fuzz target of the game bytes (kpnp/codec/gamebytes.h). The first byte of the input chooses what the rest is,
   by its low two bits:

     0  the text of one stuffed-text message (9.4): the walk of its commands is checked against rules worked out apart
        from the splitter: every span lies in the text, the words come in order and none crosses the end of the text,
        the commands are the cuts of the text that hold a word, the action follows a case-blind compare of the first
        word (a "cmd" text over 1023 bytes or whose first word is a sign-on word of Section 10, and an unregistered
        word, are discarded, with the whole command as arg), an
        arg obeys the rules of its action (16), and every word of a "play" arg goes through kpnp_stuffed_sound;
     1  GAMEDATA items (9.3): items are read one after another from the bytes; each one written back must give the
        bytes it was read from (the reader accepts only the one form), in exactly that room and not in one byte less, and
        the item cut one byte short is KPNP_E_SHORT;
        the first-item test of the unit gives the table's verdict for the low eight bits of an item of kind 1 to 3
        (the reader's result when it does not read), and never for no items or a first byte of another kind;
     2  a LEGACY unit (9.2): the verdict of its first byte against the table of 9.2;
     3  a sound name (16): the result is KPNP_OK or KPNP_E_MALFORMED, an empty name and a name that ends with "/" are
        refused, and a path it makes passes the checks again.

   The same entry point is linked into the libFuzzer binary fuzz_gamebytes (clang-fuzz) and into the smoke test every
   preset runs (fuzz_smoke_main.c). A broken rule aborts, which the fuzzer reports as a crash. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FUZZ_TARGET "fuzz_gamebytes"
#include "fuzz_check.h"
#include "base/kpnp_count.h"
#include "kpnp/codec/gamebytes.h"
#include "kpnp/codec/negotiate.h"

#define MAX_INPUT 4096u
#define ARG_MAX_WORDS 64u

static bool is_sep(uint8_t b)
{
	return b >= 0x01u && b <= 0x20u;
}

static bool inside(kpnp_span inner, kpnp_span outer)
{
	return inner.n == 0u || (inner.p >= outer.p && inner.p + inner.n <= outer.p + outer.n);
}

/* The model of 9.4 steps 2 to 4: the next command of text that holds a word, from *pos on. A command ends at a line
   feed, or at a semicolon after an even number of double quotes; it holds a word unless, after its separators, it is
   empty or begins with "//". */
static bool model_next(kpnp_span text, size_t *pos, kpnp_span *command)
{
	while (*pos < text.n) {
		size_t quotes = 0u;
		size_t start = *pos;
		size_t i = start;
		size_t k;

		while (i < text.n && !(text.p[i] == '\n' || (text.p[i] == ';' && (quotes & 1u) == 0u))) {
			quotes += text.p[i] == '"' ? 1u : 0u;
			i++;
		}
		*pos = i < text.n ? i + 1u : i;
		k = start;
		while (k < i && is_sep(text.p[k])) {
			k++;
		}
		if (k < i && !(i - k >= 2u && text.p[k] == '/' && text.p[k + 1u] == '/')) {
			*command = kpnp_span_of(text.p + start, i - start);
			return true;
		}
	}
	return false;
}

/* 9.4 step 5: the action of a first word by an ASCII case-blind compare with the three words of Section 16. */
static uint32_t model_action(kpnp_span word)
{
	static const struct {
		const char *name;
		uint32_t action;
	} words[] = {{"play", KPNP_STUFF_PLAY}, {"cmd", KPNP_STUFF_CMD}, {"disconnect", KPNP_STUFF_DISCONNECT}};
	size_t w;

	for (w = 0u; w < COUNT_OF(words); w++) {
		size_t n = strlen(words[w].name);
		size_t i = 0u;

		while (i < n && word.n == n) {
			uint8_t b = word.p[i];

			if ((b >= 'A' && b <= 'Z' ? b + 32u : b) != (uint8_t)words[w].name[i]) {
				break;
			}
			i++;
		}
		if (word.n == n && i == n) {
			return words[w].action;
		}
	}
	return KPNP_STUFF_DISCARDED;
}

/* 16 "play": the words of an arg, by the split of 4.1.1, go through kpnp_stuffed_sound one at a time. */
static void check_sounds(kpnp_span arg)
{
	kpnp_split_iter it;
	kpnp_span word;
	size_t words = 0u;

	it.size = (uint32_t)sizeof it;
	it.pad = 0u;
	CHECK(kpnp_split_begin(&it, arg) == KPNP_OK);
	while (words < ARG_MAX_WORDS && kpnp_split_next(&it, &word) == KPNP_OK) {
		kpnp_path p;
		kpnp_result r = kpnp_stuffed_sound(word, &p);

		CHECK(r == KPNP_OK || r == KPNP_E_MALFORMED);
		CHECK((word.n != 0u && word.p[word.n - 1u] != '/') || r == KPNP_E_MALFORMED);
		words++;
	}
}

/* 16 "cmd": the bytes of the command after its first word, without the separators at both ends. */
static kpnp_span model_cmd_text(kpnp_span whole, kpnp_span word)
{
	const uint8_t *end = word.p + word.n;
	const uint8_t *stop = whole.p + whole.n;

	if (end < stop && word.p > whole.p && word.p[-1] == '"' && *end == '"') {
		end++; /* the closing quote of a quoted word */
	}
	while (end < stop && is_sep(*end)) {
		end++;
	}
	while (stop > end && is_sep(stop[-1])) {
		stop--;
	}
	return kpnp_span_of(end, (size_t)(stop - end));
}

/* 16 "cmd": whether the text holds more than the limit; a text that begins with "//" is no word at all. */
static bool model_cmd_too_long(kpnp_span whole, kpnp_span word)
{
	kpnp_span t = model_cmd_text(whole, word);

	return t.n > KPNP_COMMAND_TEXT_MAX && !(t.n >= 2u && t.p[0] == '/' && t.p[1] == '/');
}

/* 16 "cmd", B.45, REQ-INPUT-016: some protocol 32 servers read every byte from 0x80 on as a separator. */
static bool is_signon_sep(uint8_t b)
{
	return is_sep(b) || b >= 0x80u;
}

/* 16 "cmd", B.45: whether the first word of the text, by the argument split with every byte from 0x80 on a separator
   as well, is one of the eight sign-on words of Section 10, letter case included. */
static bool model_cmd_signon(kpnp_span whole, kpnp_span word)
{
	static const char *const words[] = {"new",      "configstrings", "baselines", "begin",
	                                    "download", "nextdl",        "download5", "nextdl2"};
	kpnp_span t = model_cmd_text(whole, word);
	size_t at = 0u;
	size_t n = 0u;
	size_t i;

	while (at < t.n && is_signon_sep(t.p[at])) {
		at++;
	}
	if (at == t.n || (t.n - at >= 2u && t.p[at] == '/' && t.p[at + 1u] == '/')) {
		return false;
	}
	if (t.p[at] == '"') {
		at++;
		while (at + n < t.n && t.p[at + n] != '"') {
			n++;
		}
	} else {
		while (at + n < t.n && !is_signon_sep(t.p[at + n])) {
			n++;
		}
	}
	for (i = 0u; i < COUNT_OF(words); i++) {
		if (n == strlen(words[i]) && memcmp(t.p + at, words[i], n) == 0) {
			return true;
		}
	}
	return false;
}

static void check_command(const kpnp_stuffed_cmd *c, kpnp_span whole, kpnp_span text, const uint8_t *prev_end)
{
	uint32_t base = model_action(c->command);

	CHECK(inside(c->command, text) && inside(c->arg, text) && inside(c->command, whole));
	CHECK(c->command.p >= prev_end);
	if (base == KPNP_STUFF_CMD) {
		bool refused = model_cmd_too_long(whole, c->command) || model_cmd_signon(whole, c->command);

		CHECK((c->action == KPNP_STUFF_DISCARDED) == refused);
	}
	if (base == KPNP_STUFF_DISCARDED) {
		CHECK(c->action == KPNP_STUFF_DISCARDED);
	}
	if (c->action == KPNP_STUFF_DISCARDED) {
		CHECK(base == KPNP_STUFF_DISCARDED || base == KPNP_STUFF_CMD);
		CHECK(c->arg.p == whole.p && c->arg.n == whole.n);
		return;
	}
	CHECK(c->action == base);
	switch (c->action) {
	case KPNP_STUFF_PLAY:
		CHECK(c->arg.n == 0u || !is_sep(c->arg.p[0]));
		check_sounds(c->arg);
		break;
	case KPNP_STUFF_CMD:
		CHECK(c->arg.n <= KPNP_COMMAND_TEXT_MAX);
		CHECK(c->arg.n == 0u || (!is_sep(c->arg.p[0]) && !is_sep(c->arg.p[c->arg.n - 1u])));
		break;
	default:
		CHECK(c->action == KPNP_STUFF_DISCONNECT && c->arg.n == 0u);
		break;
	}
}

static void run_stuffed(kpnp_span text)
{
	kpnp_stuffed_iter it;
	kpnp_stuffed_cmd c;
	kpnp_span whole;
	size_t pos = 0u;
	const uint8_t *prev_end = text.p;

	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	memset(&c, 0, sizeof c);
	c.size = (uint32_t)sizeof c;
	CHECK(kpnp_stuffed_begin(&it, text) == KPNP_OK);
	while (kpnp_stuffed_next(&it, &c) == KPNP_OK) {
		CHECK(model_next(text, &pos, &whole));
		check_command(&c, whole, text, prev_end);
		prev_end = c.command.p + c.command.n;
	}
	CHECK(!model_next(text, &pos, &whole));
	CHECK(it.rest.n == 0u);
	CHECK(kpnp_stuffed_next(&it, &c) == KPNP_EMPTY);
}

/* 9.2: the table of 9.2, written again for the check. */
static uint32_t model_verdict(unsigned n)
{
	if ((n >= 1u && n <= 7u) || n == 12u || n == 13u || n == 17u) {
		return KPNP_UNIT_SEND;
	}
	return n == 9u ? KPNP_UNIT_CLOSE_FINISHED : n == 10u ? KPNP_UNIT_CLOSE_RESTART : KPNP_UNIT_NEVER;
}

static void run_items(kpnp_span data)
{
	kpnp_span rest = data;
	kpnp_gamedata_item g;
	uint8_t back[MAX_INPUT + 16u];
	uint32_t verdict = 0u;
	kpnp_result first;

	for (;;) {
		size_t used = 0u;
		size_t len = 0u;
		kpnp_result r;

		memset(&g, 0, sizeof g);
		g.size = (uint32_t)sizeof g;
		r = kpnp_gamedata_read(rest, &g, &used);
		if (r != KPNP_OK) {
			CHECK(r == KPNP_E_SHORT || r == KPNP_E_MALFORMED);
			CHECK(rest.n != 0u || r == KPNP_E_SHORT);
			break;
		}
		CHECK(used >= 1u && used <= rest.n);
		CHECK(g.kind >= KPNP_GD_BYTE && g.kind <= KPNP_GD_ANGLE && g.pad == 0u);
		CHECK(inside(g.text, rest));
		CHECK(kpnp_gamedata_write(&g, kpnp_mspan_of(back, sizeof back), &len) == KPNP_OK);
		CHECK(len == used && memcmp(back, rest.p, used) == 0);
		CHECK(kpnp_gamedata_write(&g, kpnp_mspan_of(back, used - 1u), &len) == KPNP_E_BUFFER);
		{
			kpnp_gamedata_item cut;
			size_t u2 = 0u;

			memset(&cut, 0, sizeof cut);
			cut.size = (uint32_t)sizeof cut;
			CHECK(kpnp_gamedata_read(kpnp_span_of(rest.p, used - 1u), &cut, &u2) == KPNP_E_SHORT);
		}
		rest = kpnp_span_of(rest.p + used, rest.n - used);
	}

	/* the test of the unit's first item: no items is a unit that is never sent; the number of an item of kind 1, 2 or 3
	   is the low eight bits of its integer, the table of 9.2 is the model; any other kind is never sent */
	memset(&g, 0, sizeof g);
	g.size = (uint32_t)sizeof g;
	verdict = 0u;
	first = kpnp_gamedata_unit_test(data, &verdict);
	if (data.n == 0u) {
		CHECK(first == KPNP_OK && verdict == KPNP_UNIT_NEVER);
	} else {
		size_t used = 0u;

		if (data.p[0] < KPNP_GD_BYTE || data.p[0] > KPNP_GD_LONG) {
			CHECK(first == KPNP_OK && verdict == KPNP_UNIT_NEVER);
		} else {
			kpnp_result r = kpnp_gamedata_read(data, &g, &used);

			CHECK(first == r);
			if (r == KPNP_OK) {
				CHECK(verdict == model_verdict((unsigned)((uint64_t)g.num & 0xFFu)));
			}
		}
	}
}

static void run_legacy(kpnp_span data)
{
	uint32_t verdict = 0u;
	kpnp_result r = kpnp_legacy_unit_test(data, &verdict);

	if (data.n == 0u) {
		CHECK(r == KPNP_OK && verdict == KPNP_UNIT_NEVER);
		return;
	}
	CHECK(r == KPNP_OK && verdict == model_verdict(data.p[0]));
}

static void run_sound(kpnp_span word)
{
	kpnp_path p;
	kpnp_manifest_path m;
	kpnp_path again;
	kpnp_result r = kpnp_stuffed_sound(word, &p);

	CHECK(r == KPNP_OK || r == KPNP_E_MALFORMED);
	CHECK((word.n != 0u && word.p[word.n - 1u] != '/') || r == KPNP_E_MALFORMED);
	if (r != KPNP_OK) {
		return;
	}
	CHECK(p.len <= KPNP_PATH_MAX);
	if (memchr(word.p, '.', word.n) == NULL) {
		CHECK(p.len == word.n + 4u && memcmp(p.text + word.n, ".wav", 4u) == 0);
	} else {
		CHECK(p.len == word.n && memcmp(p.text, word.p, word.n) == 0);
	}
	memset(&m, 0, sizeof m);
	m.len = p.len;
	memcpy(m.text, p.text, p.len);
	CHECK(kpnp_path_check(&m, &again) == KPNP_OK && kpnp_path_eq(&p, &again));
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	kpnp_span rest;

	if (size == 0u || size > MAX_INPUT) {
		return 0;
	}
	rest = kpnp_span_of(data + 1, size - 1u);
	switch (data[0] & 3u) {
	case 0u:
		run_stuffed(rest);
		break;
	case 1u:
		run_items(rest);
		break;
	case 2u:
		run_legacy(rest);
		break;
	default:
		run_sound(rest);
		break;
	}
	return 0;
}
