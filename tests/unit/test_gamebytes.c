/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.gamebytes: the stuffed-text splitter (9.4, 16), the first-byte test of a game unit (9.2, 9.3) and the items of a
   GAMEDATA body (9.3), through the public header kpnp/codec/gamebytes.h.

   The tables whose rule rests on a policy choice of Appendix B (B.32, B.36, B.38, B.40) are marked, each in its own
   case, so that a reversal of the owner's confirmation changes one table. */

#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_count.h"
#include "kpnp/codec/gamebytes.h"
#include "kpnp/codec/negotiate.h"

/* ---- the splitter ---- */

#define RENDER_CAP 4096u

/* One command as text: a letter for the action (P play, C cmd, D disconnect, X discarded), the first word in
   brackets and the arg in braces. */
static char action_letter(uint32_t action)
{
	switch (action) {
	case KPNP_STUFF_PLAY:
		return 'P';
	case KPNP_STUFF_CMD:
		return 'C';
	case KPNP_STUFF_DISCONNECT:
		return 'D';
	case KPNP_STUFF_DISCARDED:
		return 'X';
	default:
		return '?';
	}
}

static bool within(kpnp_span inner, kpnp_span outer)
{
	return inner.n == 0u || (inner.p >= outer.p && inner.p + inner.n <= outer.p + outer.n);
}

/* The commands of text, rendered; every span must lie in the text (the contract of the walk). */
static void render(const void *text, size_t n, char *out, size_t cap)
{
	kpnp_stuffed_iter it;
	kpnp_stuffed_cmd c;
	kpnp_span all = kpnp_span_of(text, n);
	size_t used = 0u;
	size_t count = 0u;

	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	memset(&c, 0, sizeof c);
	c.size = (uint32_t)sizeof c;
	out[0] = '\0';
	TEST_ASSERT(kpnp_stuffed_begin(&it, all) == KPNP_OK);
	while (kpnp_stuffed_next(&it, &c) == KPNP_OK) {
		size_t need = c.command.n + c.arg.n + 8u;

		TEST_CHECK(within(c.command, all) && within(c.arg, all));
		TEST_ASSERT(used + need < cap);
		if (count != 0u) {
			out[used++] = ' ';
		}
		out[used++] = action_letter(c.action);
		out[used++] = '[';
		memcpy(out + used, c.command.p, c.command.n);
		used += c.command.n;
		out[used++] = ']';
		out[used++] = '{';
		if (c.arg.n != 0u) {
			memcpy(out + used, c.arg.p, c.arg.n);
		}
		used += c.arg.n;
		out[used++] = '}';
		out[used] = '\0';
		count++;
		TEST_ASSERT(count <= n + 1u);
	}
	TEST_CHECK(it.rest.n == 0u);
}

/* The text splits into the commands that want renders (an empty string for none). */
static void expect_commands(const char *text, size_t n, const char *want)
{
	char got[RENDER_CAP];

	render(text, n, got, sizeof got);
	TEST_CHECK_(strcmp(got, want) == 0, "[%s]: got [%s], want [%s]", text, got, want);
}

#define CMDS(text, want) expect_commands(text, sizeof(text) - 1u, want)

/* A.2, Section 16: "cmd //x" sends nothing (a CMD with no text), and cmd followed by two double quotes sends 22 22
   (a CMD whose text is the two quotes). REQ-REG-009, REQ-REG-010. */
static void a2_stuffed(void)
{
	kpnp_stuffed_iter it;
	kpnp_stuffed_cmd c;
	static const char text[] = "cmd \"\"";

	CMDS("cmd //x", "C[cmd]{}");
	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	memset(&c, 0, sizeof c);
	c.size = (uint32_t)sizeof c;
	TEST_ASSERT(kpnp_stuffed_begin(&it, kpnp_span_of(text, sizeof text - 1u)) == KPNP_OK);
	TEST_ASSERT(kpnp_stuffed_next(&it, &c) == KPNP_OK);
	TEST_CHECK(c.action == KPNP_STUFF_CMD && c.arg.n == 2u && c.arg.p[0] == 0x22u && c.arg.p[1] == 0x22u);
	TEST_CHECK(kpnp_stuffed_next(&it, &c) == KPNP_EMPTY);
}

/* 9.4 step 2, REQ-STUFF-009 to REQ-STUFF-013: where a command ends. */
static void cut_rules(void)
{
	/* line feed, semicolon, end of text */
	CMDS("play a;play b\nplay c", "P[play]{a} P[play]{b} P[play]{c}");
	/* a semicolon after an even number of quotes ends it; inside quotes it does not (REQ-STUFF-011) */
	CMDS("play a;cmd say \"x;y\"\nDISCONNECT now", "P[play]{a} C[cmd]{say \"x;y\"} D[DISCONNECT]{}");
	CMDS("cmd \"a\" ; play b", "C[cmd]{\"a\"} P[play]{b}");
	/* the quotes count wherever they stand in a word */
	CMDS("cmd a\"b;play c", "C[cmd]{a\"b;play c}");
	CMDS("cmd a\"b\"c;play d", "C[cmd]{a\"b\"c} P[play]{d}");
	/* an unclosed quote keeps every later semicolon (REQ-STUFF-012), but not a line feed */
	CMDS("cmd say \"a;play b;disconnect", "C[cmd]{say \"a;play b;disconnect}");
	CMDS("cmd \"a;b\nplay c;d", "C[cmd]{\"a;b} P[play]{c} X[d]{d}");
	/* the count is of the command, so it starts again after each end */
	CMDS("cmd \"a\nplay b;play c", "C[cmd]{\"a} P[play]{b} P[play]{c}");
	/* a carriage return does not end a command (REQ-STUFF-013); it separates words (REQ-STUFF-015) */
	CMDS("cmd a\rplay b", "C[cmd]{a\rplay b}");
	CMDS("play\ra\rb", "P[play]{a\rb}");
	CMDS("disconnect\r\nplay x", "D[disconnect]{} P[play]{x}");
	/* no command crosses the end of the text: the last ends with it */
	CMDS("play a;", "P[play]{a}");
	CMDS("play a\n", "P[play]{a}");
}

/* 9.4 steps 3 and 4, REQ-STUFF-014 to REQ-STUFF-017: words, expansion, a command with no word. */
static void word_rules(void)
{
	CMDS("", "");
	CMDS(";;", "");
	CMDS(";;play a;;", "P[play]{a}");
	CMDS("\n\n", "");
	CMDS("  ;  \t\r ; \n", "");
	CMDS("//x", "");
	CMDS("// play a", "");
	CMDS("   // play a;play b", "P[play]{b}");
	/* the argument split of 4.1.1: quotes group, a quoted first word is the word without its quotes */
	CMDS("\"play\" a", "P[play]{a}");
	CMDS("\"play\"a", "P[play]{a}");
	CMDS("\x01play\x01" "a", "P[play]{a}");
	CMDS("play //x", "P[play]{//x}");
	/* a quoted empty first word is a word: no registered word is empty */
	CMDS("\"\" a", "X[]{\"\" a}");
	/* nothing is expanded (REQ-STUFF-016): "$" is an ordinary byte, in a first word and in text */
	CMDS("$x", "X[$x]{$x}");
	CMDS("cmd $x", "C[cmd]{$x}");
	CMDS("play $x", "P[play]{$x}");
	/* the high bytes are ordinary bytes of a word */
	CMDS("\x80" "x", "X[\x80" "x]{\x80" "x}");
}

/* A zero byte is an ordinary byte of a word too (a protocol 32 string holds none, so only a hostile text does). */
static void zero_byte_in_text(void)
{
	static const char text[] = "play a\0b;x\0y";
	kpnp_stuffed_iter it;
	kpnp_stuffed_cmd c;

	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	memset(&c, 0, sizeof c);
	c.size = (uint32_t)sizeof c;
	TEST_ASSERT(kpnp_stuffed_begin(&it, kpnp_span_of(text, sizeof text - 1u)) == KPNP_OK);
	TEST_ASSERT(kpnp_stuffed_next(&it, &c) == KPNP_OK);
	TEST_CHECK(c.action == KPNP_STUFF_PLAY && c.arg.n == 3u && memcmp(c.arg.p, "a\0b", 3u) == 0);
	TEST_ASSERT(kpnp_stuffed_next(&it, &c) == KPNP_OK);
	TEST_CHECK(c.action == KPNP_STUFF_DISCARDED && c.command.n == 3u && c.arg.n == 3u);
	TEST_CHECK(kpnp_stuffed_next(&it, &c) == KPNP_EMPTY);
}

/* 9.4 step 5, REQ-STUFF-018, REQ-STUFF-002, REQ-STUFF-005; 16, REQ-REG-003 to REQ-REG-010, B.38: the actions and the
   arg of each. */
static void registry_actions(void)
{
	/* case-blind on the first word only (REQ-STUFF-018) */
	CMDS("Play a b", "P[Play]{a b}");
	CMDS("PLAY a", "P[PLAY]{a}");
	CMDS("pLaY a", "P[pLaY]{a}");
	CMDS("CMD x", "C[CMD]{x}");
	CMDS("DiScOnNeCt", "D[DiScOnNeCt]{}");
	/* "play": the bytes after the first word, separators at both ends removed; none gives an empty arg (REQ-REG-007) */
	CMDS("play", "P[play]{}");
	CMDS("play   ", "P[play]{}");
	CMDS("play   a  b   ", "P[play]{a  b   }");
	CMDS("play a b;cmd x", "P[play]{a b} C[cmd]{x}");
	/* nothing at its end is removed: an unclosed quote runs to the end of the command */
	CMDS("play \"boom\r", "P[play]{\"boom\r}");
	CMDS("play a \r", "P[play]{a \r}");
	/* "cmd": the text keeps its quotes and every other byte; no further word gives an empty arg */
	CMDS("cmd", "C[cmd]{}");
	CMDS("cmd   ", "C[cmd]{}");
	CMDS("cmd //x", "C[cmd]{}");
	CMDS("cmd   //x", "C[cmd]{}");
	CMDS("cmd \"\"", "C[cmd]{\"\"}");
	CMDS("cmd  \"a b\"  c  ", "C[cmd]{\"a b\"  c}");
	CMDS("cmd a //b", "C[cmd]{a //b}");
	CMDS("cmd \"open", "C[cmd]{\"open}");
	/* "disconnect": further words are ignored, the arg is empty (REQ-REG-003) */
	CMDS("disconnect", "D[disconnect]{}");
	CMDS("disconnect a b", "D[disconnect]{}");
	/* any other first word is discarded with the whole command (REQ-STUFF-002, REQ-STUFF-005) */
	CMDS("foo bar", "X[foo]{foo bar}");
	CMDS("echo hi;play x", "X[echo]{echo hi} P[play]{x}");
	CMDS("  quit  ", "X[quit]{  quit  }");
	CMDS("plays a", "X[plays]{plays a}");
	CMDS("pla a", "X[pla]{pla a}");
	CMDS("precache", "X[precache]{precache}");
}

/* The same as CMDS, for a text built at run time. */
static void expect_built(const char *text, const char *want)
{
	expect_commands(text, strlen(text), want);
}

/* 16 "cmd", REQ-REG-015, B.45: some protocol 32 servers read every byte from 0x80 on as a separator, so "\xff"
   before "begin" does not hide it: the command is discarded and its arg is the whole command. */
static void stuffed_signon_after_high_byte(void)
{
	static const char text[] = "cmd \xff" "begin";
	kpnp_stuffed_iter it;
	kpnp_stuffed_cmd c;

	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	memset(&c, 0, sizeof c);
	c.size = (uint32_t)sizeof c;
	TEST_ASSERT(kpnp_stuffed_begin(&it, kpnp_span_of(text, sizeof text - 1u)) == KPNP_OK);
	TEST_ASSERT(kpnp_stuffed_next(&it, &c) == KPNP_OK);
	TEST_CHECK(c.action == KPNP_STUFF_DISCARDED && c.arg.n == sizeof text - 1u);
	TEST_CHECK(c.command.n == 3u && memcmp(c.command.p, "cmd", 3u) == 0);
	TEST_CHECK(kpnp_stuffed_next(&it, &c) == KPNP_EMPTY);
}

/* 10, 16 "cmd", REQ-REG-015, B.45: a "cmd" whose text's first word, found with every byte from 0x80 on separating as
   well (before the word and at its end, not inside double quotes), is one of the eight sign-on words, letter case
   included, is a discarded command (its arg is the whole command); any other text is sent. */
static void stuffed_signon_command(void)
{
	static const char *const words[] = {"new",      "configstrings", "baselines", "begin",
	                                    "download", "nextdl",        "download5", "nextdl2"};
	size_t i;

	for (i = 0u; i < COUNT_OF(words); i++) {
		char text[96];
		char want[160];
		const char *w = words[i];

		(void)snprintf(text, sizeof text, "cmd %s", w);
		(void)snprintf(want, sizeof want, "X[cmd]{%s}", text);
		expect_built(text, want);
		(void)snprintf(text, sizeof text, "cmd %s 1 0", w);
		(void)snprintf(want, sizeof want, "X[cmd]{%s}", text);
		expect_built(text, want);
		/* a word that begins or ends with one more byte is an ordinary command */
		(void)snprintf(text, sizeof text, "cmd %sx", w);
		(void)snprintf(want, sizeof want, "C[cmd]{%sx}", w);
		expect_built(text, want);
		(void)snprintf(text, sizeof text, "cmd x%s", w);
		(void)snprintf(want, sizeof want, "C[cmd]{x%s}", w);
		expect_built(text, want);
		/* the quotes of a quoted word are removed by the split, so the word is still the sign-on word */
		(void)snprintf(text, sizeof text, "cmd \"%s\"", w);
		(void)snprintf(want, sizeof want, "X[cmd]{%s}", text);
		expect_built(text, want);
		/* the command is cut at ";" before the test, and a second command is tested alone */
		(void)snprintf(text, sizeof text, "cmd %s;cmd y", w);
		(void)snprintf(want, sizeof want, "X[cmd]{cmd %s} C[cmd]{y}", w);
		expect_built(text, want);
		/* the word is the first of the text, not any word of it */
		(void)snprintf(text, sizeof text, "cmd y %s", w);
		(void)snprintf(want, sizeof want, "C[cmd]{y %s}", w);
		expect_built(text, want);
	}
	/* letter case counts, as a protocol 32 server compares the words */
	CMDS("cmd Begin", "C[cmd]{Begin}");
	CMDS("cmd BEGIN", "C[cmd]{BEGIN}");
	CMDS("cmd NEW", "C[cmd]{NEW}");
	CMDS("cmd Download", "C[cmd]{Download}");
	/* a sign-on word with more words after it, or after separators, is still the first word */
	CMDS("cmd begin x", "X[cmd]{cmd begin x}");
	CMDS("cmd   begin", "X[cmd]{cmd   begin}");
	CMDS("cmd begin;", "X[cmd]{cmd begin}");
	/* a quoted group is one word, so "begin x" is no sign-on word */
	CMDS("cmd echo begin", "C[cmd]{echo begin}");
	CMDS("cmd \"begin x\"", "C[cmd]{\"begin x\"}");
	/* a quoted "cmd" is the word cmd, and its text is tested as an unquoted one's is */
	CMDS("\"cmd\" begin", "X[cmd]{\"cmd\" begin}");
	CMDS("\"cmd\" \"begin\"", "X[cmd]{\"cmd\" \"begin\"}");
	CMDS("\"cmd\"begin", "X[cmd]{\"cmd\"begin}");
	CMDS("\"cmd\" say hi", "C[cmd]{say hi}");
	stuffed_signon_after_high_byte();
	/* the words the server stuffs on protocol 32 for sign-on and level change are not registered */
	CMDS("precache 1", "X[precache]{precache 1}");
	CMDS("changing", "X[changing]{changing}");
	CMDS("reconnect", "X[reconnect]{reconnect}");
	/* a sign-on word as the command itself is an unregistered word like any other */
	CMDS("begin 1", "X[begin]{begin 1}");
}

/* 16 "cmd", REQ-REG-012, B.40: a text of 1023 bytes is sent, a text of 1024 is a discarded command. */
static void cmd_text_limit(void)
{
	static char text[KPNP_COMMAND_TEXT_MAX + 64u];
	kpnp_stuffed_iter it;
	kpnp_stuffed_cmd c;
	size_t n;
	size_t head = 4u;
	size_t trail;

	memcpy(text, "cmd ", head);
	for (trail = 0u; trail < 3u; trail++) {
		for (n = KPNP_COMMAND_TEXT_MAX - 1u; n <= KPNP_COMMAND_TEXT_MAX + 1u; n++) {
			size_t total = head + n + trail * 5u;

			memset(text + head, 'a', n);
			memset(text + head + n, ' ', trail * 5u); /* separators after the text do not count */
			memset(&it, 0, sizeof it);
			it.size = (uint32_t)sizeof it;
			memset(&c, 0, sizeof c);
			c.size = (uint32_t)sizeof c;
			TEST_ASSERT(kpnp_stuffed_begin(&it, kpnp_span_of(text, total)) == KPNP_OK);
			TEST_ASSERT(kpnp_stuffed_next(&it, &c) == KPNP_OK);
			if (n <= KPNP_COMMAND_TEXT_MAX) {
				TEST_CHECK_(c.action == KPNP_STUFF_CMD && c.arg.n == n, "text of %u: action %u, arg %u", (unsigned)n,
				            (unsigned)c.action, (unsigned)c.arg.n);
			} else {
				TEST_CHECK_(c.action == KPNP_STUFF_DISCARDED && c.arg.n == total, "text of %u: action %u", (unsigned)n,
				            (unsigned)c.action);
				TEST_CHECK(c.command.n == 3u && memcmp(c.command.p, "cmd", 3u) == 0);
			}
			TEST_CHECK(kpnp_stuffed_next(&it, &c) == KPNP_EMPTY);
		}
	}
	/* the text counts its quotes and its separators inside it */
	text[0] = 'c';
	text[1] = 'm';
	text[2] = 'd';
	text[3] = ' ';
	text[4] = '"';
	memset(text + 5, ' ', KPNP_COMMAND_TEXT_MAX - 2u);
	text[5u + KPNP_COMMAND_TEXT_MAX - 2u] = '"';
	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	memset(&c, 0, sizeof c);
	c.size = (uint32_t)sizeof c;
	TEST_ASSERT(kpnp_stuffed_begin(&it, kpnp_span_of(text, 5u + KPNP_COMMAND_TEXT_MAX - 1u)) == KPNP_OK);
	TEST_ASSERT(kpnp_stuffed_next(&it, &c) == KPNP_OK);
	TEST_CHECK(c.action == KPNP_STUFF_CMD && c.arg.n == KPNP_COMMAND_TEXT_MAX);
}

/* 9.4 step 1, REQ-STUFF-006, REQ-STUFF-007, B.32: the text of each message is walked on its own; a command that a
   message boundary cuts in two is two fragments, each classified alone. */
static void message_texts_alone(void)
{
	CMDS("cmd say \"hello", "C[cmd]{say \"hello}");
	CMDS("there\"", "X[there\"]{there\"}");
	CMDS("play a", "P[play]{a}");
	CMDS("b", "X[b]{b}");
	/* an open quote in one message does not reach the next */
	CMDS("cmd \"a;b", "C[cmd]{\"a;b}");
	CMDS("play c;play d", "P[play]{c} P[play]{d}");
}

/* 9.4: the walk's argument checks, and its end. */
static void walk_args(void)
{
	kpnp_stuffed_iter it;
	kpnp_stuffed_cmd c;
	static const char text[] = "play a";

	memset(&it, 0, sizeof it);
	memset(&c, 0, sizeof c);
	TEST_CHECK(kpnp_stuffed_begin(&it, kpnp_span_of(text, 6u)) == KPNP_E_STRUCT_SIZE);
	it.size = (uint32_t)sizeof it;
	it.pad = 1u;
	TEST_CHECK(kpnp_stuffed_begin(&it, kpnp_span_of(text, 6u)) == KPNP_E_INVALID);
	it.pad = 0u;
	TEST_CHECK(kpnp_stuffed_begin(NULL, kpnp_span_of(text, 6u)) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_stuffed_begin(&it, kpnp_span_of(NULL, 1u)) == KPNP_E_INVALID);
	TEST_ASSERT(kpnp_stuffed_begin(&it, kpnp_span_of(text, 6u)) == KPNP_OK);
	TEST_CHECK(kpnp_stuffed_next(&it, NULL) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_stuffed_next(NULL, &c) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_stuffed_next(&it, &c) == KPNP_E_STRUCT_SIZE);
	c.size = (uint32_t)sizeof c;
	it.pad = 1u;
	TEST_CHECK(kpnp_stuffed_next(&it, &c) == KPNP_E_INVALID);
	it.pad = 0u;
	it.size = 0u;
	TEST_CHECK(kpnp_stuffed_next(&it, &c) == KPNP_E_STRUCT_SIZE);
	it.size = (uint32_t)sizeof it;
	TEST_CHECK(kpnp_stuffed_next(&it, &c) == KPNP_OK && c.action == KPNP_STUFF_PLAY);
	TEST_CHECK(kpnp_stuffed_next(&it, &c) == KPNP_EMPTY);
	TEST_CHECK(kpnp_stuffed_next(&it, &c) == KPNP_EMPTY);
	TEST_ASSERT(kpnp_stuffed_begin(&it, kpnp_span_of(NULL, 0u)) == KPNP_OK);
	TEST_CHECK(kpnp_stuffed_next(&it, &c) == KPNP_EMPTY);
}

/* ---- kpnp_stuffed_sound ---- */

typedef struct sound_case {
	const char *word;
	size_t n;
	const char *path; /* the result, or NULL when the checks of 12.5 refuse the name */
} sound_case;

#define SOUND(w, p) {w, sizeof(w) - 1u, p}

/* 16 "play", REQ-REG-018, B.36: ".wav" is added to a name with no "."; then 12.5 decides. */
static void play_sound_names(void)
{
	static const sound_case cases[] = {
	    SOUND("foo", "foo.wav"),
	    SOUND("foo.ogg", "foo.ogg"),
	    SOUND("foo.wav", "foo.wav"),
	    SOUND("a/b", "a/b.wav"),
	    SOUND("a-b_c9/d.x", "a-b_c9/d.x"),
	    SOUND("Foo.WAV", "Foo.WAV"),
	    SOUND("../x", NULL),
	    SOUND("./x", NULL),
	    SOUND("a/../x", NULL),
	    SOUND("/abs", NULL),
	    SOUND("a//b", NULL),
	    SOUND("foo.", NULL),
	    SOUND("a b", NULL),
	    SOUND("a\\b", NULL),
	    SOUND("a:b", NULL),
	    SOUND("a\x80", NULL),
	    SOUND("a\0b", NULL),
	    SOUND("con", NULL),
	    SOUND("CON", NULL),
	    SOUND("nul.x", NULL),
	    SOUND("aux", NULL),
	    SOUND("prn", NULL),
	    SOUND("com1", NULL),
	    SOUND("lpt9", NULL),
	    SOUND("sounds/con", NULL),
	    SOUND("con.x/y", NULL),
	    SOUND("console", "console.wav"),
	    SOUND("com", "com.wav"),
	    SOUND("boom\r", NULL),
	};
	size_t i;

	for (i = 0u; i < COUNT_OF(cases); i++) {
		kpnp_path p;
		kpnp_result r;

		memset(&p, 0x55, sizeof p);
		r = kpnp_stuffed_sound(kpnp_span_of(cases[i].word, cases[i].n), &p);
		if (cases[i].path != NULL) {
			TEST_CHECK_(r == KPNP_OK && p.len == strlen(cases[i].path) && memcmp(p.text, cases[i].path, p.len) == 0,
			            "sound [%s]: result %d", cases[i].word, (int)r);
		} else {
			TEST_CHECK_(r == KPNP_E_MALFORMED, "sound [%s]: result %d", cases[i].word, (int)r);
		}
	}
}

/* 16, 12.5, REQ-REG-014: an empty word, and a word that ends with "/", are not played; a name with a further part
   is. */
static void play_empty_or_dir_word(void)
{
	static const char *const refused[] = {"", "/", "a/", "a/b/", "sounds/", "x.wav/", "a.b/"};
	static const char *const played[] = {"a", "a/b", "a/b.wav", "x.wav"};
	kpnp_path p;
	size_t i;

	for (i = 0u; i < COUNT_OF(refused); i++) {
		memset(&p, 0x55, sizeof p);
		TEST_CHECK_(kpnp_stuffed_sound(kpnp_span_of(refused[i], strlen(refused[i])), &p) == KPNP_E_MALFORMED,
		            "word [%s] is not played", refused[i]);
	}
	TEST_CHECK(kpnp_stuffed_sound(kpnp_span_of(NULL, 0u), &p) == KPNP_E_MALFORMED);
	for (i = 0u; i < COUNT_OF(played); i++) {
		TEST_CHECK_(kpnp_stuffed_sound(kpnp_span_of(played[i], strlen(played[i])), &p) == KPNP_OK,
		            "word [%s] is played", played[i]);
	}
}

/* 16 "play", B.36: the words of an arg are those of the split of 4.1.1; an unclosed quote keeps its separators, so
   the word is not a name the checks of 12.5 accept. */
static void play_unclosed_quote(void)
{
	static const char text[] = "play \"boom\r";
	kpnp_stuffed_iter it;
	kpnp_stuffed_cmd c;
	kpnp_split_iter sp;
	kpnp_span word = kpnp_span_of(NULL, 0u);
	kpnp_path p;

	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	memset(&c, 0, sizeof c);
	c.size = (uint32_t)sizeof c;
	TEST_ASSERT(kpnp_stuffed_begin(&it, kpnp_span_of(text, sizeof text - 1u)) == KPNP_OK);
	TEST_ASSERT(kpnp_stuffed_next(&it, &c) == KPNP_OK && c.action == KPNP_STUFF_PLAY);
	memset(&sp, 0, sizeof sp);
	sp.size = (uint32_t)sizeof sp;
	TEST_ASSERT(kpnp_split_begin(&sp, c.arg) == KPNP_OK && kpnp_split_next(&sp, &word) == KPNP_OK);
	TEST_CHECK(word.n == 5u && memcmp(word.p, "boom\r", 5u) == 0);
	TEST_CHECK(kpnp_stuffed_sound(word, &p) == KPNP_E_MALFORMED);
}

/* 12.1, 12.5: a name that is 127 bytes with its suffix passes; one byte more does not. */
static void sound_name_limits(void)
{
	char word[200];
	kpnp_path p;

	memset(word, 'a', sizeof word);
	TEST_CHECK(kpnp_stuffed_sound(kpnp_span_of(word, 123u), &p) == KPNP_OK && p.len == 127u);
	TEST_CHECK(kpnp_stuffed_sound(kpnp_span_of(word, 124u), &p) == KPNP_E_MALFORMED);
	word[10] = '.';
	TEST_CHECK(kpnp_stuffed_sound(kpnp_span_of(word, 127u), &p) == KPNP_OK && p.len == 127u);
	TEST_CHECK(kpnp_stuffed_sound(kpnp_span_of(word, 128u), &p) == KPNP_E_MALFORMED);
	TEST_CHECK(kpnp_stuffed_sound(kpnp_span_of(word, 200u), &p) == KPNP_E_MALFORMED);
	TEST_CHECK(kpnp_stuffed_sound(kpnp_span_of(NULL, 0u), &p) == KPNP_E_MALFORMED);
	TEST_CHECK(kpnp_stuffed_sound(kpnp_span_of("x", 1u), NULL) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_stuffed_sound(kpnp_span_of(NULL, 1u), &p) == KPNP_E_INVALID);
}

/* ---- the first byte of a unit ---- */

static uint32_t table_verdict(unsigned n)
{
	static const unsigned send[] = {1u, 2u, 3u, 4u, 5u, 6u, 7u, 12u, 13u, 17u};
	size_t i;

	for (i = 0u; i < COUNT_OF(send); i++) {
		if (send[i] == n) {
			return KPNP_UNIT_SEND;
		}
	}
	return n == 9u ? KPNP_UNIT_CLOSE_FINISHED : n == 10u ? KPNP_UNIT_CLOSE_RESTART : KPNP_UNIT_NEVER;
}

/* 9.2, REQ-LEGACY-001: every first byte 0 to 255, against the table of 9.2. */
static void legacy_first_bytes(void)
{
	static const uint8_t a2_print[] = {0x0Cu, 0x02u, 0x68u, 0x69u, 0x0Au, 0x00u}; /* A.2's LEGACY body after its serial */
	unsigned b;
	uint32_t v = 0u;

	for (b = 0u; b < 256u; b++) {
		uint8_t unit[3];

		unit[0] = (uint8_t)b;
		unit[1] = 0x09u; /* later bytes are not looked at */
		unit[2] = 0xFFu;
		v = 0u;
		TEST_CHECK_(kpnp_legacy_unit_test(kpnp_span_of(unit, 3u), &v) == KPNP_OK && v == table_verdict(b),
		            "first byte %u: verdict %u", b, (unsigned)v);
		v = 0u;
		TEST_CHECK_(kpnp_legacy_unit_test(kpnp_span_of(unit, 1u), &v) == KPNP_OK && v == table_verdict(b),
		            "one byte %u: verdict %u", b, (unsigned)v);
	}
	TEST_CHECK(kpnp_legacy_unit_test(kpnp_span_of(a2_print, sizeof a2_print), &v) == KPNP_OK && v == KPNP_UNIT_SEND);
}

/* The item as the bytes of its kind and value, from the writer. */
static size_t item_bytes(const kpnp_gamedata_item *g, uint8_t *buf, size_t cap)
{
	size_t len = 0u;

	TEST_ASSERT(kpnp_gamedata_write(g, kpnp_mspan_of(buf, cap), &len) == KPNP_OK);
	return len;
}

static kpnp_gamedata_item item_of(uint32_t kind)
{
	kpnp_gamedata_item g;

	memset(&g, 0, sizeof g);
	g.size = (uint32_t)sizeof g;
	g.kind = kind;
	return g;
}

/* 9.3, REQ-LEGACY-001: the test of a GAMEDATA unit's first item, one row for each case: the bytes, the result and the
   verdict. A first item of kind 1, 2 or 3 gives the low eight bits of its integer (and a first item that does not read
   is that item's error); a unit whose first byte is any other kind, zero and kinds above 3 included, is never sent,
   whatever follows it. */
static void gamedata_first_item(void)
{
	static const struct {
		const char *bytes;
		size_t n;
		kpnp_result result;
		uint32_t verdict;
	} rows[] = {
	    {"\x01\x08", 2u, KPNP_OK, KPNP_UNIT_SEND},                    /* byte 4 */
	    {"\x01\x14", 2u, KPNP_OK, KPNP_UNIT_CLOSE_RESTART},           /* byte 10 */
	    {"\x01\x12", 2u, KPNP_OK, KPNP_UNIT_CLOSE_FINISHED},          /* byte 9 */
	    {"\x01\x98\x04", 3u, KPNP_OK, KPNP_UNIT_SEND},                /* byte 268: low eight bits 12 */
	    {"\x02\xE7\x03", 3u, KPNP_OK, KPNP_UNIT_SEND},                /* short -244: 12 */
	    {"\x03\x92\x04", 3u, KPNP_OK, KPNP_UNIT_CLOSE_FINISHED},      /* long 265: 9 */
	    {"\x02\x01", 2u, KPNP_OK, KPNP_UNIT_NEVER},                   /* short -1: 255 */
	    {"\x03\x01", 2u, KPNP_OK, KPNP_UNIT_NEVER},                   /* long -1: 255 */
	    {"\x01\x08\x01\x14\x06\x80", 6u, KPNP_OK, KPNP_UNIT_SEND},    /* later items are not looked at */
	    {"\x00", 1u, KPNP_OK, KPNP_UNIT_NEVER},                       /* kind 0 */
	    {"\x00\x01\x08", 3u, KPNP_OK, KPNP_UNIT_NEVER},               /* kind 0, then a byte item */
	    {"\x04\x00\x00\x80\x3F", 5u, KPNP_OK, KPNP_UNIT_NEVER},       /* float */
	    {"\x04\x00", 2u, KPNP_OK, KPNP_UNIT_NEVER},                   /* a cut float is another kind too */
	    {"\x05\x09\x00", 3u, KPNP_OK, KPNP_UNIT_NEVER},               /* string */
	    {"\x06\x12", 2u, KPNP_OK, KPNP_UNIT_NEVER},                   /* a cut position */
	    {"\x07\x09", 2u, KPNP_OK, KPNP_UNIT_NEVER},                   /* direction */
	    {"\x08\x09", 2u, KPNP_OK, KPNP_UNIT_NEVER},                   /* angle */
	    {"\x09\x00", 2u, KPNP_OK, KPNP_UNIT_NEVER},                   /* a kind the table lacks */
	    {"\xFF", 1u, KPNP_OK, KPNP_UNIT_NEVER},
	    {"\x01", 1u, KPNP_E_SHORT, 0u},                               /* kinds 1 to 3 that do not read */
	    {"\x02", 1u, KPNP_E_SHORT, 0u},
	    {"\x03\x80", 2u, KPNP_E_SHORT, 0u},
	    {"\x01\x80\x00", 3u, KPNP_E_MALFORMED, 0u},
	    {"\x02\xFF\xFF\xFF\xFF\xFF\xFF\xFF\xFF\xFF\xFF\x01", 12u, KPNP_E_MALFORMED, 0u},
	};
	size_t i;

	for (i = 0u; i < COUNT_OF(rows); i++) {
		uint32_t v = 77u;
		kpnp_result r = kpnp_gamedata_unit_test(kpnp_span_of(rows[i].bytes, rows[i].n), &v);

		TEST_CHECK_(r == rows[i].result && (r != KPNP_OK || v == rows[i].verdict), "row %u: result %d, verdict %u",
		            (unsigned)i, (int)r, (unsigned)v);
	}
}

/* 9.3, REQ-LEGACY-001: kinds 1, 2 and 3 read the integer the same way, whatever its size: the verdict is the table's
   for the low eight bits. */
static void gamedata_first_item_sweep(void)
{
	static const int64_t edges[] = {INT64_MIN + 10, INT64_MAX - 0xF6, INT64_MIN, INT64_MAX, -1, 0};
	uint8_t buf[32];
	uint32_t v;
	int64_t n;
	unsigned k;
	size_t i;

	for (k = KPNP_GD_BYTE; k <= KPNP_GD_LONG; k++) {
		for (n = -70000; n <= 70000; n += (k == KPNP_GD_BYTE ? 1 : 7)) {
			kpnp_gamedata_item g = item_of(k);
			size_t len;

			g.num = n;
			len = item_bytes(&g, buf, sizeof buf);
			v = 0u;
			TEST_CHECK_(kpnp_gamedata_unit_test(kpnp_span_of(buf, len), &v) == KPNP_OK &&
			                v == table_verdict((unsigned)((uint64_t)n & 0xFFu)),
			            "kind %u number %d: verdict %u", k, (int)n, (unsigned)v);
		}
		for (i = 0u; i < COUNT_OF(edges); i++) {
			kpnp_gamedata_item g = item_of(k);
			size_t len;

			g.num = edges[i];
			len = item_bytes(&g, buf, sizeof buf);
			v = 0u;
			TEST_CHECK_(kpnp_gamedata_unit_test(kpnp_span_of(buf, len), &v) == KPNP_OK &&
			                v == table_verdict((unsigned)((uint64_t)edges[i] & 0xFFu)),
			            "kind %u edge %u: verdict %u", k, (unsigned)i, (unsigned)v);
		}
	}
}

/* 9.2, 9.3, REQ-LEGACY-001, REQ-LEGACY-007: a send call with no byte makes no unit; the server sends nothing, so the
   verdict of an empty LEGACY or GAMEDATA unit is "never". */
static void empty_unit_never(void)
{
	uint32_t v = 77u;

	TEST_CHECK(kpnp_legacy_unit_test(kpnp_span_of(NULL, 0u), &v) == KPNP_OK && v == KPNP_UNIT_NEVER);
	v = 77u;
	TEST_CHECK(kpnp_legacy_unit_test(kpnp_span_of("x", 0u), &v) == KPNP_OK && v == KPNP_UNIT_NEVER);
	v = 77u;
	TEST_CHECK(kpnp_gamedata_unit_test(kpnp_span_of(NULL, 0u), &v) == KPNP_OK && v == KPNP_UNIT_NEVER);
	v = 77u;
	TEST_CHECK(kpnp_gamedata_unit_test(kpnp_span_of("x", 0u), &v) == KPNP_OK && v == KPNP_UNIT_NEVER);
	/* a span that cannot be read is still an invalid argument */
	TEST_CHECK(kpnp_legacy_unit_test(kpnp_span_of(NULL, 1u), &v) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_gamedata_unit_test(kpnp_span_of(NULL, 1u), &v) == KPNP_E_INVALID);
}

/* ---- the items ---- */

/* The item that bytes hold, and the bytes it takes back to. */
static void expect_roundtrip(const uint8_t *bytes, size_t n, const kpnp_gamedata_item *want)
{
	kpnp_gamedata_item g = item_of(0u);
	uint8_t back[64];
	size_t used = 0u;
	size_t len = 0u;

	g.kind = 77u; /* the reader overwrites every member */
	TEST_ASSERT(kpnp_gamedata_read(kpnp_span_of(bytes, n), &g, &used) == KPNP_OK);
	TEST_CHECK(used == n);
	TEST_CHECK(g.size == want->size && g.kind == want->kind && g.num == want->num && g.pos[0] == want->pos[0] &&
	           g.pos[1] == want->pos[1] && g.pos[2] == want->pos[2] && g.f32 == want->f32 && g.pad == 0u);
	TEST_CHECK(g.text.n == want->text.n && (g.text.n == 0u || memcmp(g.text.p, want->text.p, g.text.n) == 0));
	TEST_ASSERT(n <= sizeof back);
	TEST_ASSERT(kpnp_gamedata_write(want, kpnp_mspan_of(back, sizeof back), &len) == KPNP_OK);
	TEST_CHECK_(len == n && memcmp(back, bytes, n) == 0, "kind %u written back", (unsigned)want->kind);
}

#define ROUNDTRIP(item, ...) \
	do { \
		static const uint8_t b_[] = {__VA_ARGS__}; \
		expect_roundtrip(b_, sizeof b_, &(item)); \
	} while (0)

/* A.2's GAMEDATA items both ways: the body is 01 (the serial) and the items 01 08, 01 14, 06 80 A6 1D 0F C0 01,
   07 05. */
static void gamedata_a2(void)
{
	kpnp_gamedata_item g;

	g = item_of(KPNP_GD_BYTE);
	g.num = 4;
	ROUNDTRIP(g, 0x01, 0x08);
	g.num = 10;
	ROUNDTRIP(g, 0x01, 0x14);
	g = item_of(KPNP_GD_POSITION);
	g.pos[0] = 240000;
	g.pos[1] = -8;
	g.pos[2] = 96;
	ROUNDTRIP(g, 0x06, 0x80, 0xA6, 0x1D, 0x0F, 0xC0, 0x01);
	g = item_of(KPNP_GD_DIRECTION);
	g.num = 5;
	ROUNDTRIP(g, 0x07, 0x05);
}

/* 9.3: every kind's edge values, both ways. */
static void gamedata_edges(void)
{
	kpnp_gamedata_item g;

	/* kinds 1 to 3: a zigzag varint of the integer passed, whatever its size */
	g = item_of(KPNP_GD_BYTE);
	ROUNDTRIP(g, 0x01, 0x00);
	g.num = -1;
	ROUNDTRIP(g, 0x01, 0x01);
	g.num = INT64_MAX;
	ROUNDTRIP(g, 0x01, 0xFE, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01);
	g.num = INT64_MIN;
	ROUNDTRIP(g, 0x01, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01);
	g.num = 255;
	ROUNDTRIP(g, 0x01, 0xFE, 0x03);
	g = item_of(KPNP_GD_SHORT);
	g.num = 32767;
	ROUNDTRIP(g, 0x02, 0xFE, 0xFF, 0x03);
	g.num = -32768;
	ROUNDTRIP(g, 0x02, 0xFF, 0xFF, 0x03);
	g.num = 65536; /* the value the module passed, before any narrowing */
	ROUNDTRIP(g, 0x02, 0x80, 0x80, 0x08);
	g = item_of(KPNP_GD_LONG);
	g.num = 2147483647;
	ROUNDTRIP(g, 0x03, 0xFE, 0xFF, 0xFF, 0xFF, 0x0F);
	g.num = -2147483648LL;
	ROUNDTRIP(g, 0x03, 0xFF, 0xFF, 0xFF, 0xFF, 0x0F);
	g.num = INT64_MIN;
	ROUNDTRIP(g, 0x03, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01);
	/* kind 4: the four bytes of the binary32 value, little-endian; the bits are kept whatever they hold */
	g = item_of(KPNP_GD_FLOAT);
	ROUNDTRIP(g, 0x04, 0x00, 0x00, 0x00, 0x00);
	g.f32 = 0x3F800000u;
	ROUNDTRIP(g, 0x04, 0x00, 0x00, 0x80, 0x3F);
	g.f32 = 0x7FC00000u;
	ROUNDTRIP(g, 0x04, 0x00, 0x00, 0xC0, 0x7F);
	g.f32 = 0xFFFFFFFFu;
	ROUNDTRIP(g, 0x04, 0xFF, 0xFF, 0xFF, 0xFF);
	g.f32 = 0x80000000u;
	ROUNDTRIP(g, 0x04, 0x00, 0x00, 0x00, 0x80);
	/* kind 5: the bytes then a zero byte; every other byte is allowed */
	g = item_of(KPNP_GD_STRING);
	ROUNDTRIP(g, 0x05, 0x00);
	g.text = kpnp_span_of("abc", 3u);
	ROUNDTRIP(g, 0x05, 0x61, 0x62, 0x63, 0x00);
	g.text = kpnp_span_of("\x01\x80\xFF\x7F", 4u);
	ROUNDTRIP(g, 0x05, 0x01, 0x80, 0xFF, 0x7F, 0x00);
	/* kind 6: three zigzag varints, each the coordinate in eighths */
	g = item_of(KPNP_GD_POSITION);
	ROUNDTRIP(g, 0x06, 0x00, 0x00, 0x00);
	g.pos[0] = INT64_MIN;
	g.pos[1] = INT64_MAX;
	g.pos[2] = -1;
	ROUNDTRIP(g, 0x06, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01, 0xFE, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
	          0xFF, 0xFF, 0xFF, 0x01, 0x01);
	/* kinds 7 and 8: one byte, 0 to 255 */
	g = item_of(KPNP_GD_DIRECTION);
	ROUNDTRIP(g, 0x07, 0x00);
	g.num = 255;
	ROUNDTRIP(g, 0x07, 0xFF);
	g = item_of(KPNP_GD_ANGLE);
	g.num = 128;
	ROUNDTRIP(g, 0x08, 0x80);
	g.num = 255;
	ROUNDTRIP(g, 0x08, 0xFF);
}

/* 9.3: items read one after another from a body, each leaving the bytes after it (*used). */
static void gamedata_sequence(void)
{
	static const uint8_t items[] = {0x01, 0x08, 0x05, 'h', 'i', 0x00, 0x07, 0x05, 0x04, 0x00, 0x00, 0x80, 0x3F};
	static const uint32_t kinds[] = {KPNP_GD_BYTE, KPNP_GD_STRING, KPNP_GD_DIRECTION, KPNP_GD_FLOAT};
	kpnp_span rest = kpnp_span_of(items, sizeof items);
	size_t i;

	for (i = 0u; i < 4u; i++) {
		kpnp_gamedata_item g = item_of(0u);
		size_t used = 0u;

		TEST_ASSERT(kpnp_gamedata_read(rest, &g, &used) == KPNP_OK);
		TEST_CHECK(g.kind == kinds[i]);
		TEST_ASSERT(used >= 1u && used <= rest.n);
		rest = kpnp_span_of(rest.p + used, rest.n - used);
	}
	TEST_CHECK(rest.n == 0u);
}

/* 9.3: the reader's refusals: an unknown kind and a varint not in its one form are MALFORMED; an input that ends
   inside the item, a string with no zero byte included, is SHORT. */
static void gamedata_cut_and_malformed(void)
{
	static const uint8_t whole[][14] = {
	    {0x01, 0xFF, 0xFF, 0x03},
	    {0x02, 0xAC, 0x02},
	    {0x03, 0xFE, 0xFF, 0xFF, 0xFF, 0x0F},
	    {0x04, 0x00, 0x00, 0x80, 0x3F},
	    {0x05, 'a', 'b', 'c', 0x00},
	    {0x06, 0x80, 0xA6, 0x1D, 0x0F, 0xC0, 0x01},
	    {0x07, 0x05},
	    {0x08, 0xFF},
	};
	static const size_t whole_len[] = {4u, 3u, 6u, 5u, 5u, 7u, 2u, 2u};
	static const struct {
		uint8_t b[12];
		size_t n;
	} bad[] = {
	    {{0x00, 0x00}, 2u},                                                         /* kind 0 */
	    {{0x09, 0x00}, 2u},                                                         /* kind 9 */
	    {{0xFF, 0x00}, 2u},                                                         /* kind 255 */
	    {{0x01, 0x80, 0x00}, 3u},                                                   /* a zero last byte */
	    {{0x02, 0x80, 0x80, 0x00}, 4u},                                             /* the same, longer */
	    {{0x03, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x02}, 11u}, /* ten bytes, the last 02 */
	    {{0x06, 0x00, 0x00, 0x80, 0x00}, 5u},                                       /* the third coordinate */
	};
	static const uint8_t eleven[] = {0x01, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x01};
	kpnp_gamedata_item g = item_of(0u);
	size_t used = 99u;
	size_t i;
	size_t m;

	for (i = 0u; i < 8u; i++) {
		TEST_CHECK_(kpnp_gamedata_read(kpnp_span_of(whole[i], whole_len[i]), &g, &used) == KPNP_OK && used == whole_len[i],
		            "whole item %u", (unsigned)i);
		for (m = 0u; m < whole_len[i]; m++) {
			g = item_of(0u);
			used = 99u;
			TEST_CHECK_(kpnp_gamedata_read(kpnp_span_of(whole[i], m), &g, &used) == KPNP_E_SHORT,
			            "item %u cut to %u bytes", (unsigned)i, (unsigned)m);
			TEST_CHECK(g.kind == 0u && used == 99u); /* a refusal leaves the item and *used alone */
		}
	}
	TEST_CHECK(kpnp_gamedata_read(kpnp_span_of(NULL, 0u), &g, &used) == KPNP_E_SHORT);
	for (i = 0u; i < COUNT_OF(bad); i++) {
		TEST_CHECK_(kpnp_gamedata_read(kpnp_span_of(bad[i].b, bad[i].n), &g, &used) == KPNP_E_MALFORMED, "bad item %u",
		            (unsigned)i);
	}
	TEST_CHECK(kpnp_gamedata_read(kpnp_span_of(eleven, sizeof eleven), &g, &used) == KPNP_E_MALFORMED);
	/* a kind byte is judged before the bytes after it exist */
	TEST_CHECK(kpnp_gamedata_read(kpnp_span_of(bad[0].b, 1u), &g, &used) == KPNP_E_MALFORMED);
	/* a string takes the bytes up to its first zero byte, and no more */
	{
		static const uint8_t two[] = {0x05, 'a', 0x00, 'b', 0x00};

		TEST_CHECK(kpnp_gamedata_read(kpnp_span_of(two, sizeof two), &g, &used) == KPNP_OK && used == 3u && g.text.n == 1u);
	}
	/* the argument checks */
	TEST_CHECK(kpnp_gamedata_read(kpnp_span_of(whole[0], 4u), NULL, &used) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_gamedata_read(kpnp_span_of(whole[0], 4u), &g, NULL) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_gamedata_read(kpnp_span_of(NULL, 1u), &g, &used) == KPNP_E_INVALID);
	g.size = 0u;
	TEST_CHECK(kpnp_gamedata_read(kpnp_span_of(whole[0], 4u), &g, &used) == KPNP_E_STRUCT_SIZE);
	g.size = (uint32_t)sizeof g + 1u;
	TEST_CHECK(kpnp_gamedata_read(kpnp_span_of(whole[0], 4u), &g, &used) == KPNP_E_STRUCT_SIZE);
}

/* 9.3: the writer's refusals (KPNP_E_INVALID), and an out too small (KPNP_E_BUFFER, nothing written). */
static void gamedata_write_checks(void)
{
	uint8_t buf[32];
	size_t len = 99u;
	kpnp_gamedata_item g;
	kpnp_mspan out = kpnp_mspan_of(buf, sizeof buf);

	g = item_of(0u);
	TEST_CHECK(kpnp_gamedata_write(&g, out, &len) == KPNP_E_INVALID);
	g = item_of(9u);
	TEST_CHECK(kpnp_gamedata_write(&g, out, &len) == KPNP_E_INVALID);
	g = item_of(KPNP_GD_DIRECTION);
	g.num = 256;
	TEST_CHECK(kpnp_gamedata_write(&g, out, &len) == KPNP_E_INVALID);
	g.num = -1;
	TEST_CHECK(kpnp_gamedata_write(&g, out, &len) == KPNP_E_INVALID);
	g = item_of(KPNP_GD_ANGLE);
	g.num = 256;
	TEST_CHECK(kpnp_gamedata_write(&g, out, &len) == KPNP_E_INVALID);
	g = item_of(KPNP_GD_STRING);
	g.text = kpnp_span_of("a\0b", 3u);
	TEST_CHECK(kpnp_gamedata_write(&g, out, &len) == KPNP_E_INVALID);
	g.text = kpnp_span_of(NULL, 1u);
	TEST_CHECK(kpnp_gamedata_write(&g, out, &len) == KPNP_E_INVALID);
	/* a member the kind does not use is set */
	g = item_of(KPNP_GD_BYTE);
	g.f32 = 1u;
	TEST_CHECK(kpnp_gamedata_write(&g, out, &len) == KPNP_E_INVALID);
	g = item_of(KPNP_GD_BYTE);
	g.pos[1] = 1;
	TEST_CHECK(kpnp_gamedata_write(&g, out, &len) == KPNP_E_INVALID);
	g = item_of(KPNP_GD_BYTE);
	g.text = kpnp_span_of("a", 1u);
	TEST_CHECK(kpnp_gamedata_write(&g, out, &len) == KPNP_E_INVALID);
	g = item_of(KPNP_GD_BYTE);
	g.pad = 1u;
	TEST_CHECK(kpnp_gamedata_write(&g, out, &len) == KPNP_E_INVALID);
	g = item_of(KPNP_GD_POSITION);
	g.num = 1;
	TEST_CHECK(kpnp_gamedata_write(&g, out, &len) == KPNP_E_INVALID);
	g = item_of(KPNP_GD_STRING);
	g.f32 = 1u;
	TEST_CHECK(kpnp_gamedata_write(&g, out, &len) == KPNP_E_INVALID);
	g = item_of(KPNP_GD_FLOAT);
	g.num = 1;
	TEST_CHECK(kpnp_gamedata_write(&g, out, &len) == KPNP_E_INVALID);
	/* the argument checks */
	g = item_of(KPNP_GD_BYTE);
	TEST_CHECK(kpnp_gamedata_write(NULL, out, &len) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_gamedata_write(&g, out, NULL) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_gamedata_write(&g, kpnp_mspan_of(NULL, 1u), &len) == KPNP_E_INVALID);
	g.size = 0u;
	TEST_CHECK(kpnp_gamedata_write(&g, out, &len) == KPNP_E_STRUCT_SIZE);
	TEST_CHECK(len == 99u);
}

/* 9.3: every smaller out is KPNP_E_BUFFER, and no byte of it is touched. */
static void gamedata_buffer(void)
{
	kpnp_gamedata_item items[8];
	size_t k;

	for (k = 0u; k < 8u; k++) {
		items[k] = item_of((uint32_t)k + 1u);
	}
	items[0].num = -300;
	items[1].num = 70000;
	items[2].num = INT64_MIN;
	items[3].f32 = 0x12345678u;
	items[4].text = kpnp_span_of("hello", 5u);
	items[5].pos[0] = 1234567;
	items[5].pos[1] = -1;
	items[5].pos[2] = INT64_MAX;
	items[6].num = 200;
	items[7].num = 17;
	for (k = 0u; k < 8u; k++) {
		uint8_t full[64];
		uint8_t out[64];
		size_t need = item_bytes(&items[k], full, sizeof full);
		size_t m;

		for (m = 0u; m < need; m++) {
			size_t len = 99u;

			memset(out, 0xEE, sizeof out);
			TEST_CHECK_(kpnp_gamedata_write(&items[k], kpnp_mspan_of(out, m), &len) == KPNP_E_BUFFER && len == 99u,
			            "kind %u in %u of %u bytes", (unsigned)items[k].kind, (unsigned)m, (unsigned)need);
			{
				size_t j;
				bool untouched = true;

				for (j = 0u; j < sizeof out; j++) {
					untouched = untouched && out[j] == 0xEEu;
				}
				TEST_CHECK_(untouched, "kind %u in %u bytes wrote something", (unsigned)items[k].kind, (unsigned)m);
			}
		}
		memset(out, 0xEE, sizeof out);
		TEST_CHECK(kpnp_gamedata_write(&items[k], kpnp_mspan_of(out, need), &need) == KPNP_OK);
		TEST_CHECK(out[need] == 0xEEu);
	}
}

TEST_LIST = {
	{"a2_stuffed", a2_stuffed},
	{"cut_rules", cut_rules},
	{"word_rules", word_rules},
	{"zero_byte_in_text", zero_byte_in_text},
	{"registry_actions", registry_actions},
	{"stuffed_signon_command", stuffed_signon_command},
	{"cmd_text_limit", cmd_text_limit},
	{"message_texts_alone", message_texts_alone},
	{"walk_args", walk_args},
	{"play_sound_names", play_sound_names},
	{"play_empty_or_dir_word", play_empty_or_dir_word},
	{"play_unclosed_quote", play_unclosed_quote},
	{"sound_name_limits", sound_name_limits},
	{"legacy_first_bytes", legacy_first_bytes},
	{"gamedata_first_item", gamedata_first_item},
	{"gamedata_first_item_sweep", gamedata_first_item_sweep},
	{"empty_unit_never", empty_unit_never},
	{"gamedata_a2", gamedata_a2},
	{"gamedata_edges", gamedata_edges},
	{"gamedata_sequence", gamedata_sequence},
	{"gamedata_cut_and_malformed", gamedata_cut_and_malformed},
	{"gamedata_write_checks", gamedata_write_checks},
	{"gamedata_buffer", gamedata_buffer},
	{NULL, NULL}
};
