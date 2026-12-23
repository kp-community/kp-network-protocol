/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.names: names, extension names, game directories, manifest paths and the checks of Section 12.5
   (src/base/kpnp_names.h). */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_count.h"
#include "base/kpnp_names.h"

/* A span over a C string literal's visible bytes. */
static kpnp_span sp(const char *s)
{
	return kpnp_span_of(s, strlen(s));
}

/* n copies of the letter c, in a buffer of the test (the span points into it). */
static kpnp_span letters(char *buf, size_t n, char c)
{
	memset(buf, c, n);
	buf[n] = '\0';
	return kpnp_span_of(buf, n);
}

static void names_accept(void)
{
	static const char *const good[] = { "a", "kp.entity", "origin.x", "stats.31", "MYMOD_hello", "Z9_._.", "a." };
	char buf[80];
	kpnp_name n;
	size_t i;

	for (i = 0; i < COUNT_OF(good); i++) {
		memset(&n, 0, sizeof n);
		TEST_CHECK_(kpnp_name_parse(sp(good[i]), &n) == KPNP_OK, "%s", good[i]);
		TEST_CHECK_(n.len == strlen(good[i]) && strcmp(n.text, good[i]) == 0, "%s kept", good[i]);
		TEST_CHECK(kpnp_span_eq(kpnp_name_span(&n), sp(good[i])));
	}
	TEST_CHECK(kpnp_name_parse(letters(buf, 63, 'x'), &n) == KPNP_OK && n.len == 63u && n.text[63] == '\0');
	TEST_CHECK(kpnp_name_from_cstr("kp.pmove", &n) == KPNP_OK && n.len == 8u);
}

static void names_reject(void)
{
	static const struct {
		const char *text;
		size_t len;
		kpnp_result expect;
	} bad[] = {
		{ "", 0, KPNP_E_RANGE },
		{ "1abc", 4, KPNP_E_MALFORMED },
		{ "_x", 2, KPNP_E_MALFORMED },
		{ ".x", 2, KPNP_E_MALFORMED },
		{ "a-b", 3, KPNP_E_MALFORMED },
		{ "a b", 3, KPNP_E_MALFORMED },
		{ "\xC3\xA9", 2, KPNP_E_MALFORMED },
		{ "a\0b", 3, KPNP_E_MALFORMED },
		{ "\0", 1, KPNP_E_MALFORMED },
	};
	char buf[80];
	kpnp_name n;
	size_t i;

	memset(&n, 'Q', sizeof n);
	for (i = 0; i < COUNT_OF(bad); i++) {
		kpnp_result r = kpnp_name_parse(kpnp_span_of(bad[i].text, bad[i].len), &n);

		TEST_CHECK_(r == bad[i].expect, "case %u: %s", (unsigned)i, kpnp_result_name(r));
	}
	TEST_CHECK(kpnp_name_parse(letters(buf, 64, 'x'), &n) == KPNP_E_RANGE);
	/* a zero byte is MALFORMED even when the length is also out of range */
	(void)letters(buf, 70, 'x');
	buf[30] = '\0';
	TEST_CHECK(kpnp_name_parse(kpnp_span_of(buf, 70), &n) == KPNP_E_MALFORMED);
	/* a refusal leaves the result alone */
	TEST_CHECK(n.len == (uint8_t)'Q' && n.text[0] == 'Q');
}

static void names_arguments(void)
{
	kpnp_name n;

	TEST_CHECK(kpnp_name_parse(sp("a"), NULL) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_name_parse(kpnp_span_of(NULL, 3), &n) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_name_parse(kpnp_span_of(NULL, 0), &n) == KPNP_E_RANGE);
	TEST_CHECK(kpnp_name_from_cstr(NULL, &n) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_name_from_cstr("a", NULL) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_name_from_cstr("1", &n) == KPNP_E_MALFORMED);
}

static void registry_form(void)
{
	kpnp_name n;

	TEST_CHECK(kpnp_name_from_cstr("kp.pmove", &n) == KPNP_OK && kpnp_name_is_registry_form(&n));
	TEST_CHECK(kpnp_name_from_cstr("MYMOD_x", &n) == KPNP_OK && !kpnp_name_is_registry_form(&n));
	TEST_CHECK(kpnp_name_from_cstr("a", &n) == KPNP_OK && kpnp_name_is_registry_form(&n));
	TEST_CHECK(kpnp_name_from_cstr("Z", &n) == KPNP_OK && !kpnp_name_is_registry_form(&n));
}

static void ext_names_accept(void)
{
	/* 4.7: the text, its draft flag and its prefix length */
	static const struct {
		const char *text;
		uint8_t draft;
		uint8_t prefix_len;
	} good[] = {
		{ "KP_SEAL_V1", 0, 2 },
		{ "MYMOD_DRAFT_RAGDOLL_2", 1, 5 },
		{ "AB_C_V10", 0, 2 },
		{ "ABCDEFGH_X_V1", 0, 8 },
		{ "KP_A_V2_V1", 0, 2 },     /* a final name with body A_V2 */
		{ "XY_DRAFT_V1", 0, 2 },    /* a final name with body DRAFT */
		{ "KP_DRAFT_A_V2", 0, 2 },  /* a final name with body DRAFT_A */
		{ "AB1_X_V1", 0, 3 },       /* a digit in the prefix */
		{ "KP_A1_B2_V9", 0, 2 },
		{ "KP_DRAFT_A_B_12", 1, 2 },
	};
	kpnp_ext_name n;
	size_t i;

	for (i = 0; i < COUNT_OF(good); i++) {
		memset(&n, 0, sizeof n);
		TEST_CHECK_(kpnp_ext_name_parse(sp(good[i].text), &n) == KPNP_OK, "%s", good[i].text);
		TEST_CHECK_(strcmp(n.text, good[i].text) == 0 && n.len == strlen(good[i].text), "%s kept", good[i].text);
		TEST_CHECK_(n.draft == good[i].draft, "%s draft %u", good[i].text, (unsigned)n.draft);
		TEST_CHECK_(n.prefix_len == good[i].prefix_len, "%s prefix %u", good[i].text, (unsigned)n.prefix_len);
	}
}

static void ext_names_reject(void)
{
	static const char *const bad[] = {
		"X_DRAFT_V1",       /* prefix of one letter: the prefix is 2 to 8 characters */
		"A_X_V1",
		"ABCDEFGHI_X_V1",   /* nine */
		"KP_1A_V1",         /* body starts with a digit */
		"KP_SEAL_V0", "KP_SEAL_V01", "KP_seal_V1", "KP__SEAL_V1", "KP_SEAL_", "KP_DRAFT_X_0", "KP_DRAFT_X_01",
		"KP", "KP_", "KP_V1", "KP_SEAL", "KP_SEAL_V", "KP_SEAL_1", "KP_A__V1", "KP_A_V1_", "kp_SEAL_V1",
		"KP_SEAL_V1 ", "K-P_SEAL_V1", "KP_DRAFT__1", "KP_DRAFT_X_V1X",
	};
	char buf[80];
	kpnp_ext_name n;
	size_t i;

	for (i = 0; i < COUNT_OF(bad); i++) {
		TEST_CHECK_(kpnp_ext_name_parse(sp(bad[i]), &n) == KPNP_E_MALFORMED, "%s", bad[i]);
	}
	TEST_CHECK(kpnp_ext_name_parse(sp(""), &n) == KPNP_E_RANGE);
	TEST_CHECK(kpnp_ext_name_parse(letters(buf, 64, 'A'), &n) == KPNP_E_RANGE);
	/* 63 bytes is the longest allowed: KP_ + 57 letters + _V1 */
	memset(buf, 'A', 63);
	buf[2] = '_';
	buf[60] = '_';
	buf[61] = 'V';
	buf[62] = '1';
	buf[0] = 'K';
	buf[1] = 'P';
	TEST_CHECK(kpnp_ext_name_parse(kpnp_span_of(buf, 63), &n) == KPNP_OK && n.len == 63u);
	TEST_CHECK(kpnp_ext_name_parse(kpnp_span_of("KP_A\0_V1", 8), &n) == KPNP_E_MALFORMED);
	TEST_CHECK(kpnp_ext_name_parse(sp("KP_SEAL_V1"), NULL) == KPNP_E_INVALID);
}

static void gamedirs(void)
{
	char buf[80];
	kpnp_gamedir g;

	TEST_CHECK(kpnp_gamedir_parse(sp("main"), &g) == KPNP_OK && g.len == 4u && strcmp(g.text, "main") == 0);
	TEST_CHECK(kpnp_gamedir_parse(sp("my-mod_2"), &g) == KPNP_OK && g.len == 8u);
	TEST_CHECK(kpnp_gamedir_parse(letters(buf, 63, 'm'), &g) == KPNP_OK && g.len == 63u);
	TEST_CHECK(kpnp_gamedir_parse(sp(""), &g) == KPNP_E_RANGE);
	TEST_CHECK(kpnp_gamedir_parse(letters(buf, 64, 'm'), &g) == KPNP_E_RANGE);
	TEST_CHECK(kpnp_gamedir_parse(sp("a/b"), &g) == KPNP_E_MALFORMED);
	TEST_CHECK(kpnp_gamedir_parse(sp("a.b"), &g) == KPNP_E_MALFORMED);
	TEST_CHECK(kpnp_gamedir_parse(sp("a b"), &g) == KPNP_E_MALFORMED);
	TEST_CHECK(kpnp_gamedir_parse(kpnp_span_of("a\0b", 3), &g) == KPNP_E_MALFORMED);
	TEST_CHECK(kpnp_gamedir_parse(sp("main"), NULL) == KPNP_E_INVALID);
}

static void manifest_paths(void)
{
	char buf[200];
	kpnp_manifest_path m;

	/* 12.1, REQ-MANIFEST-002: 127 bytes and any non-zero bytes; empty is accepted, as 12.1 gives only an upper
	   bound */
	TEST_CHECK(kpnp_manifest_path_parse(letters(buf, 127, 'p'), &m) == KPNP_OK && m.len == 127u);
	TEST_CHECK(m.text[127] == '\0');
	TEST_CHECK(kpnp_manifest_path_parse(sp("a b"), &m) == KPNP_OK && m.len == 3u);
	TEST_CHECK(kpnp_manifest_path_parse(sp("a\\b"), &m) == KPNP_OK && m.len == 3u);
	TEST_CHECK(kpnp_manifest_path_parse(sp("\xC3\xA9"), &m) == KPNP_OK && m.len == 2u);
	TEST_CHECK(kpnp_manifest_path_parse(sp(""), &m) == KPNP_OK && m.len == 0u && m.text[0] == '\0');
	TEST_CHECK(kpnp_manifest_path_parse(kpnp_span_of(NULL, 0), &m) == KPNP_OK && m.len == 0u);
	TEST_CHECK(kpnp_manifest_path_parse(letters(buf, 128, 'p'), &m) == KPNP_E_RANGE);
	TEST_CHECK(kpnp_manifest_path_parse(kpnp_span_of("a\0b", 3), &m) == KPNP_E_MALFORMED);
	/* a zero byte first, even in a path that is also too long */
	(void)letters(buf, 150, 'p');
	buf[10] = '\0';
	TEST_CHECK(kpnp_manifest_path_parse(kpnp_span_of(buf, 150), &m) == KPNP_E_MALFORMED);
	TEST_CHECK(kpnp_manifest_path_parse(sp("a"), NULL) == KPNP_E_INVALID);
}

static kpnp_manifest_path mp(const char *s)
{
	kpnp_manifest_path m;

	memset(&m, 0, sizeof m);
	TEST_CHECK_(kpnp_manifest_path_parse(sp(s), &m) == KPNP_OK, "%s", s);
	return m;
}

static void path_check_accept(void)
{
	static const char *const good[] = {
		"maps/sr1.bsp", "models/ak.md3", "a", "a.b.c", "com", "comx.txt", "console.cfg", "aux_file", "A-B_c/d.e",
		".x", "x.d/y", "lpt", "lpt.txt", "co", "nul_", "conx", "prnt/aux1",
	};
	kpnp_manifest_path m;
	kpnp_path p;
	size_t i;

	for (i = 0; i < COUNT_OF(good); i++) {
		m = mp(good[i]);
		memset(&p, 0, sizeof p);
		TEST_CHECK_(kpnp_path_check(&m, &p) == KPNP_OK, "%s", good[i]);
		TEST_CHECK_(p.len == strlen(good[i]) && strcmp(p.text, good[i]) == 0, "%s kept", good[i]);
	}
	/* 12.5, REQ-CHECK-010: COM or LPT followed by one digit from 0 to 9; longer runs such as COM10, and stems such
	   as com1x, are not asserted here. */
}

static void path_check_refuse(void)
{
	static const char *const bad[] = {
		"/maps/x", "maps//x", "./x", "a/../b", "a/.", "x.", "maps/x./y", "a\\b", "a:b", "a b", "con", "CON.txt",
		"maps/aux.bsp", "nul", "com1.txt", "COM0", "LPT9", "a/", "..", ".", "Prn", "maps/NUL.x", "x/lpt1",
		"\xC3\xA9", "a*b", "a?b", "a\"b", "a|b",
	};
	kpnp_manifest_path m;
	kpnp_path p;
	size_t i;

	memset(&p, 'Q', sizeof p);
	for (i = 0; i < COUNT_OF(bad); i++) {
		m = mp(bad[i]);
		TEST_CHECK_(kpnp_path_check(&m, &p) == KPNP_E_MALFORMED, "%s", bad[i]);
	}
	/* a refusal leaves the result alone */
	TEST_CHECK(p.len == (uint8_t)'Q' && p.text[0] == 'Q');
	/* the empty path, which 12.1 allows (it gives only an upper bound), is refused by the 12.5 checks as a length
	   outside the range */
	m = mp("");
	TEST_CHECK(kpnp_path_check(&m, &p) == KPNP_E_RANGE);
	TEST_CHECK(kpnp_path_check(NULL, &p) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_path_check(&m, NULL) == KPNP_E_INVALID);
}

/* A value built by hand with a length beyond the type's largest is refused before any byte is read or copied. */
static void hand_built_lengths(void)
{
	kpnp_manifest_path m = mp("maps/a.bsp");
	kpnp_manifest_path ok = mp("maps/a.bsp");
	kpnp_path p;
	kpnp_span t = kpnp_span_of("x", 1);
	bool equal = true;

	memset(&p, 'Q', sizeof p);
	m.len = (uint8_t)(KPNP_PATH_MAX + 1u);
	TEST_CHECK(kpnp_path_check(&m, &p) == KPNP_E_INVALID);
	m.len = 255u;
	TEST_CHECK(kpnp_path_check(&m, &p) == KPNP_E_INVALID);
	TEST_CHECK(p.len == (uint8_t)'Q' && p.text[0] == 'Q');
	TEST_CHECK(kpnp_manifest_path_eq_nocase(&m, &ok, &equal) == KPNP_E_INVALID && equal);
	TEST_CHECK(kpnp_manifest_path_eq_nocase(&ok, &m, &equal) == KPNP_E_INVALID && equal);
	/* values from the parser are accepted */
	m = mp("maps/a.bsp");
	TEST_CHECK(kpnp_manifest_path_eq_nocase(&m, &ok, &equal) == KPNP_OK && equal);
	TEST_CHECK(kpnp_path_check(&ok, &p) == KPNP_OK);
	/* the same for a kpnp_path: *out untouched */
	p.len = (uint8_t)(KPNP_PATH_MAX + 1u);
	TEST_CHECK(kpnp_path_file_type(&p, &t) == KPNP_E_INVALID && t.n == 1u);
}

static bool eq_nocase(const kpnp_manifest_path *a, const kpnp_manifest_path *b)
{
	bool equal = false;

	TEST_CHECK(kpnp_manifest_path_eq_nocase(a, b, &equal) == KPNP_OK);
	return equal;
}

static void manifest_path_eq_nocase(void)
{
	kpnp_manifest_path a = mp("Maps/SR1.bsp");
	kpnp_manifest_path b = mp("maps/sr1.BSP");
	kpnp_manifest_path c = mp("maps/sr1.bs");
	kpnp_manifest_path e1 = mp("\xC3\xA9");
	kpnp_manifest_path e2 = mp("\xC3\x89");
	kpnp_manifest_path e3 = mp("\xC3\xA9");
	kpnp_manifest_path m1 = mp("a[");
	kpnp_manifest_path m2 = mp("A{");

	bool equal;

	/* 12.1, REQ-MANIFEST-007, REQ-MANIFEST-009 */
	TEST_CHECK(eq_nocase(&a, &b));
	TEST_CHECK(eq_nocase(&a, &a));
	TEST_CHECK(!eq_nocase(&a, &c));
	/* 12.1: letters are folded for ASCII only; bytes 0x80 and up are compared as they are */
	TEST_CHECK(!eq_nocase(&e1, &e2));
	TEST_CHECK(eq_nocase(&e1, &e3));
	/* the bytes between Z and a are not letters: "[" is not "{" */
	TEST_CHECK(!eq_nocase(&m1, &m2));
	TEST_CHECK(kpnp_manifest_path_eq_nocase(NULL, &b, &equal) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_manifest_path_eq_nocase(&a, NULL, &equal) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_manifest_path_eq_nocase(&a, &b, NULL) == KPNP_E_INVALID);
}

/* The sign of a comparison. */
static int sign_of(int c)
{
	return c < 0 ? -1 : (c > 0 ? 1 : 0);
}

static int cmp_nocase(const char *a, const char *b)
{
	kpnp_manifest_path x = mp(a);
	kpnp_manifest_path y = mp(b);

	return sign_of(kpnp_manifest_path_cmp_nocase(&x, &y));
}

/* 12.1: the order of paths: the bytes with A-Z folded to a-z, then the length; bytes from 0x80 as they are. */
static void manifest_path_order(void)
{
	static const struct {
		const char *a;
		const char *b;
		int want;
	} cases[] = {
		{ "", "", 0 }, { "", "a", -1 }, { "a", "", 1 }, { "Maps/A.bsp", "maps/a.BSP", 0 },
		{ "a", "B", -1 }, { "B", "a", 1 },
		/* the length comes after the bytes: a shorter path with a greater byte is greater */
		{ "ab", "b", -1 }, { "b", "ab", 1 }, { "ab", "abc", -1 }, { "ABC", "ab", 1 },
		/* "[" (0x5B) lies between Z and a: it is not a letter, so it stays below "a" and "A" (folded to a) */
		{ "[", "a", -1 }, { "[", "A", -1 }, { "Z", "[", 1 }, { "a[", "A{", -1 },
		/* bytes from 0x80 are not folded, and compare as unsigned values */
		{ "\xC3\xA9", "\xC3\x89", 1 }, { "\xC3\xA9", "\xC3\xA9", 0 }, { "\x80", "z", 1 }, { "\xFF", "\x80", 1 },
		/* a pair 0x20 apart above 0x80, which a wider fold would make equal */
		{ "\xC9", "\xE9", -1 },
	};
	kpnp_manifest_path a = mp("Maps/A.bsp");
	kpnp_manifest_path b = mp("maps/a.bsp");
	kpnp_manifest_path hand = mp("a");
	size_t i;

	for (i = 0; i < COUNT_OF(cases); i++) {
		TEST_CHECK_(cmp_nocase(cases[i].a, cases[i].b) == cases[i].want, "%s against %s", cases[i].a, cases[i].b);
	}
	/* the order the span form gives is the same, and a NULL path is the empty one */
	TEST_CHECK(kpnp_path_span_cmp_nocase(sp("Maps/A"), sp("maps/a")) == 0);
	TEST_CHECK(sign_of(kpnp_path_span_cmp_nocase(sp("a"), sp("B"))) == -1);
	TEST_CHECK(kpnp_path_span_cmp_nocase(kpnp_span_of(NULL, 0u), kpnp_span_of(NULL, 0u)) == 0);
	TEST_CHECK(sign_of(kpnp_path_span_cmp_nocase(kpnp_span_of(NULL, 0u), sp("a"))) == -1);
	TEST_CHECK(kpnp_manifest_path_cmp_nocase(&a, &b) == 0);
	TEST_CHECK(sign_of(kpnp_manifest_path_cmp_nocase(&a, &hand)) == 1);
	TEST_CHECK(sign_of(kpnp_manifest_path_cmp_nocase(&hand, &a)) == -1);
}

static void file_type(void)
{
	static const struct {
		const char *path;
		const char *type;
	} cases[] = {
		{ "maps/sr1.bsp", "bsp" }, { "a", "" }, { "a.b.c", "c" }, { "x.d/y", "" }, { "x.d/y.zz", "zz" },
		{ ".x", "x" }, { "maps/x", "" }, { ".hidden", "hidden" }, { "maps/.hidden", "hidden" },
		{ ".hidden.cfg", "cfg" },
	};
	kpnp_manifest_path m;
	kpnp_path p;
	kpnp_span t;
	size_t i;

	for (i = 0; i < COUNT_OF(cases); i++) {
		m = mp(cases[i].path);
		TEST_CHECK_(kpnp_path_check(&m, &p) == KPNP_OK, "%s", cases[i].path);
		TEST_CHECK(kpnp_path_file_type(&p, &t) == KPNP_OK);
		TEST_CHECK_(kpnp_span_eq(t, sp(cases[i].type)), "%s: type of length %u", cases[i].path, (unsigned)t.n);
		if (cases[i].type[0] == '\0') {
			TEST_CHECK(t.n == 0u);
		}
	}
	TEST_CHECK(kpnp_path_file_type(NULL, &t) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_path_file_type(&p, NULL) == KPNP_E_INVALID);
}

TEST_LIST = {
	{ "names_accept", names_accept },
	{ "names_reject", names_reject },
	{ "names_arguments", names_arguments },
	{ "registry_form", registry_form },
	{ "ext_names_accept", ext_names_accept },
	{ "ext_names_reject", ext_names_reject },
	{ "gamedirs", gamedirs },
	{ "manifest_paths", manifest_paths },
	{ "path_check_accept", path_check_accept },
	{ "path_check_refuse", path_check_refuse },
	{ "hand_built_lengths", hand_built_lengths },
	{ "manifest_path_eq_nocase", manifest_path_eq_nocase },
	{ "manifest_path_order", manifest_path_order },
	{ "file_type", file_type },
	{ NULL, NULL }
};
