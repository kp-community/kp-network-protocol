/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.files: the manifest table of a level and the client's answers (sm/kpnp_files.h), white-box: entries taken
   from MANIFEST bodies built here byte by byte (kpnp_test_body.h) and added as a server's game gives them, the
   flags kept, the refusals that leave the table as it was, mark and rewind, the memory a table of cap needs, the
   height of the duplicate tree (kpnp_files_impl.h) after rising, falling and shuffled paths, and the offers,
   answers and causes of the client's entries (12.1, 12.2, 12.5). */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_names.h"
#include "kpnp/arena.h"
#include "kpnp_test_arena.h"
#include "kpnp_test_body.h"
#include "kpnp_test_rand.h"
#include "sm/kpnp_files.h"
#include "sm/kpnp_files_impl.h"

#define MEM_BYTES (1024u * 1024u)
#define CAP 65536u
#define HEIGHT_PATHS 30000u
#define HEIGHT_CAP (8u * 1024u * 1024u)

static uint8_t g_mem[MEM_BYTES];
static kpnp_arena g_arena;
static body g_body;

/* A fixed arena over block. */
static void arena_over(kpnp_arena *a, uint8_t *block, size_t n)
{
	kpnp_arena_config cfg = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(block, n), NULL);

	kpnp_test_arena_start(a);
	TEST_ASSERT(kpnp_arena_init(a, &cfg) == KPNP_OK);
}

/* A table of cap in a fresh g_arena. */
static kpnp_files_table *fresh(uint64_t cap)
{
	kpnp_files_table *t = NULL;

	arena_over(&g_arena, g_mem, sizeof g_mem);
	TEST_ASSERT(kpnp_files_table_create(&g_arena, cap, &t) == KPNP_OK);
	TEST_ASSERT(t != NULL);
	return t;
}

static kpnp_entry_ix ix(uint32_t v)
{
	return kpnp_entry_ix_of(v);
}

/* ---- bodies (12.1) ---- */

static void body_start(uint64_t count)
{
	memset(&g_body, 0, sizeof g_body);
	put_varint(&g_body, count);
}

/* One entry: path (len bytes), size, a hash of 32 bytes h, flags. */
static void put_entry_n(const char *path, size_t len, uint64_t size, uint8_t h, uint64_t flags)
{
	uint8_t hash[32];

	memset(hash, h, sizeof hash);
	put_varint(&g_body, len);
	put_bytes(&g_body, path, len);
	put_varint(&g_body, size);
	put_bytes(&g_body, hash, sizeof hash);
	put_varint(&g_body, flags);
}

static void put_entry(const char *path, uint64_t size, uint8_t h, uint64_t flags)
{
	put_entry_n(path, strlen(path), size, h, flags);
}

static kpnp_result take(kpnp_files_table *t)
{
	return kpnp_files_table_take(t, &g_arena, kpnp_span_of(g_body.b, g_body.n));
}

/* An item as a server's game gives it. */
static kpnp_manifest_item item_n(const char *path, size_t len, uint64_t size, uint64_t flags)
{
	kpnp_manifest_item it;

	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	it.file_size = size;
	it.flags = flags;
	memset(it.hash.b, 0x5A, sizeof it.hash.b);
	TEST_ASSERT(kpnp_manifest_path_parse(kpnp_span_of(path, len), &it.path) == KPNP_OK);
	return it;
}

static kpnp_result add(kpnp_files_table *t, const char *path, uint64_t size, uint64_t flags)
{
	kpnp_manifest_item it = item_n(path, strlen(path), size, flags);

	return kpnp_files_table_add(t, &g_arena, &it);
}

/* Entry e's path is p. */
static bool path_is(const kpnp_files_table *t, uint32_t e, const char *p)
{
	kpnp_manifest_item it;

	return kpnp_files_table_item(t, ix(e), &it) == KPNP_OK && it.path.len == strlen(p) &&
	       memcmp(it.path.text, p, it.path.len) == 0;
}

static kpnp_files_state state_of(const kpnp_files_table *t, uint32_t e)
{
	kpnp_files_state s = KPNP_FILES_LISTED;

	TEST_ASSERT(kpnp_files_state_get(t, ix(e), &s) == KPNP_OK);
	return s;
}

static kpnp_files_cause cause_of(const kpnp_files_table *t, uint32_t e)
{
	kpnp_files_cause c = KPNP_FILES_CAUSE_NONE;

	TEST_ASSERT(kpnp_files_cause_get(t, ix(e), &c) == KPNP_OK);
	return c;
}

/* Offers every entry not offered yet. */
static void offer_all(kpnp_files_table *t)
{
	kpnp_entry_ix e;

	while (kpnp_files_offer_next(t, &e) == KPNP_OK) {
	}
}

/* ---- take (client) ---- */

/* 12.1: entries are numbered across a level's bodies, and each reads back as the body carried it. */
static void take_numbers_entries(void)
{
	kpnp_files_table *t = fresh(CAP);
	kpnp_manifest_item it;

	body_start(2u);
	put_entry("maps/a.bsp", 1000u, 0x11u, 1u);
	put_entry("maps/b.bsp", 2u, 0x22u, 2u);
	TEST_ASSERT(take(t) == KPNP_OK);
	body_start(1u);
	put_entry("sound/c.wav", 300000u, 0x33u, 3u);
	TEST_ASSERT(take(t) == KPNP_OK);
	TEST_CHECK(kpnp_files_table_count(t) == 3u);
	TEST_CHECK(path_is(t, 0u, "maps/a.bsp"));
	TEST_CHECK(path_is(t, 1u, "maps/b.bsp"));
	TEST_ASSERT(kpnp_files_table_item(t, ix(2u), &it) == KPNP_OK);
	TEST_CHECK(path_is(t, 2u, "sound/c.wav"));
	TEST_CHECK(it.file_size == 300000u);
	TEST_CHECK(it.flags == 3u);
	TEST_CHECK(it.hash.b[0] == 0x33u && it.hash.b[31] == 0x33u);
	TEST_CHECK(kpnp_files_table_item(t, ix(3u), &it) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_files_table_item(NULL, ix(0u), &it) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_files_table_count(NULL) == 0u);
}

/* 12.1, REQ-MANIFEST-001: flag bits other than NEEDED and IN_BAND are dropped; IN_BAND kept is what a FETCH uses. */
static void take_keeps_known_flags(void)
{
	kpnp_files_table *t = fresh(CAP);
	kpnp_manifest_item it;

	body_start(3u);
	put_entry("maps/a.bsp", 10u, 1u, 0xFFu);
	put_entry("maps/b.bsp", 10u, 2u, 0xFCu);
	put_entry("maps/c.bsp", 10u, 3u, 0xFEu);
	TEST_ASSERT(take(t) == KPNP_OK);
	TEST_ASSERT(kpnp_files_table_item(t, ix(0u), &it) == KPNP_OK);
	TEST_CHECK(it.flags == 3u);
	TEST_ASSERT(kpnp_files_table_item(t, ix(1u), &it) == KPNP_OK);
	TEST_CHECK(it.flags == 0u);
	TEST_ASSERT(kpnp_files_table_item(t, ix(2u), &it) == KPNP_OK);
	TEST_CHECK(it.flags == 2u);
	offer_all(t);
	TEST_CHECK(kpnp_files_queue(t, ix(2u), kpnp_file_off_of(0u), 0u) == KPNP_OK);
	TEST_CHECK(state_of(t, 2u) == KPNP_FILES_QUEUED);
	TEST_CHECK(kpnp_files_queue(t, ix(1u), kpnp_file_off_of(0u), 0u) == KPNP_OK);
	TEST_CHECK(state_of(t, 1u) == KPNP_FILES_FAILED);
	TEST_CHECK(cause_of(t, 1u) == KPNP_FILES_CAUSE_NO_SOURCE);
}

/* 12.1, REQ-MANIFEST-002: a path of 128 bytes, and a body cut short, are protocol errors; the table is as it was,
   the good entry before the bad one in the same body included. */
static void take_refuses_malformed(void)
{
	char longp[129];
	kpnp_files_table *t = fresh(CAP);

	memset(longp, 'a', sizeof longp);
	body_start(1u);
	put_entry("maps/a.bsp", 1u, 1u, 0u);
	TEST_ASSERT(take(t) == KPNP_OK);
	body_start(2u);
	put_entry("maps/x.bsp", 1u, 1u, 0u);
	put_entry_n(longp, 128u, 1u, 1u, 0u);
	TEST_CHECK(take(t) == KPNP_E_PROTOCOL);
	TEST_CHECK(kpnp_files_table_count(t) == 1u);
	body_start(2u);
	put_entry("maps/x.bsp", 1u, 1u, 0u);
	put_entry("maps/y.bsp", 1u, 1u, 0u);
	g_body.n--; /* the last entry's flags are cut */
	TEST_CHECK(take(t) == KPNP_E_PROTOCOL);
	TEST_CHECK(kpnp_files_table_count(t) == 1u);
	body_start(1u);
	put_entry_n(longp, 127u, 1u, 1u, 0u);
	put_entry("maps/x.bsp", 1u, 1u, 0u); /* after the count: ignored */
	TEST_CHECK(take(t) == KPNP_OK);
	body_start(1u);
	put_entry("maps/x.bsp", 1u, 1u, 0u);
	TEST_CHECK(take(t) == KPNP_OK);
	TEST_CHECK(kpnp_files_table_count(t) == 3u);
	TEST_CHECK(path_is(t, 2u, "maps/x.bsp"));
}

/* 12.1, REQ-MANIFEST-008: bodies that together take max_manifest bytes are accepted; one more byte is a protocol
   error, and the table is as it was. */
static void take_within_max_manifest(void)
{
	kpnp_files_table *t;
	size_t first;
	size_t second;

	body_start(1u);
	put_entry("maps/a.bsp", 1u, 1u, 0u);
	first = g_body.n;
	body_start(2u);
	put_entry("maps/b.bsp", 1u, 1u, 0u);
	put_entry("maps/c.bsp", 1u, 1u, 0u);
	second = g_body.n;
	t = fresh(first + second);
	body_start(1u);
	put_entry("maps/a.bsp", 1u, 1u, 0u);
	TEST_ASSERT(take(t) == KPNP_OK);
	body_start(2u);
	put_entry("maps/b.bsp", 1u, 1u, 0u);
	put_entry("maps/c.bsp", 1u, 1u, 0u);
	TEST_ASSERT(take(t) == KPNP_OK);
	TEST_CHECK(kpnp_files_table_count(t) == 3u);
	body_start(0u);
	TEST_CHECK(take(t) == KPNP_E_PROTOCOL);
	TEST_CHECK(kpnp_files_table_count(t) == 3u);
	t = fresh(first + second - 1u);
	body_start(1u);
	put_entry("maps/a.bsp", 1u, 1u, 0u);
	TEST_ASSERT(take(t) == KPNP_OK);
	body_start(2u);
	put_entry("maps/b.bsp", 1u, 1u, 0u);
	put_entry("maps/c.bsp", 1u, 1u, 0u);
	TEST_CHECK(take(t) == KPNP_E_PROTOCOL);
	TEST_CHECK(kpnp_files_table_count(t) == 1u);
}

/* 12.1, REQ-MANIFEST-009: equal paths when ASCII letter case is ignored, within one body or across bodies, are a
   protocol error and the count is unchanged; bytes from 0x80 are not folded. */
static void take_refuses_duplicates(void)
{
	kpnp_files_table *t = fresh(CAP);
	kpnp_manifest_path a;
	kpnp_manifest_path b;
	bool equal = true;

	body_start(2u);
	put_entry("maps/a.bsp", 1u, 1u, 0u);
	put_entry("MAPS/A.BSP", 1u, 1u, 0u);
	TEST_CHECK(take(t) == KPNP_E_PROTOCOL);
	TEST_CHECK(kpnp_files_table_count(t) == 0u);
	body_start(1u);
	put_entry("maps/a.bsp", 1u, 1u, 0u);
	TEST_ASSERT(take(t) == KPNP_OK);
	body_start(1u);
	put_entry("Maps/A.bsp", 1u, 1u, 0u);
	TEST_CHECK(take(t) == KPNP_E_PROTOCOL);
	TEST_CHECK(kpnp_files_table_count(t) == 1u);
	body_start(2u);
	put_entry("maps/\xC3\x80", 1u, 1u, 0u);
	put_entry("maps/\xC3\xA0", 1u, 1u, 0u);
	TEST_CHECK(take(t) == KPNP_OK);
	TEST_CHECK(kpnp_files_table_count(t) == 3u);
	TEST_ASSERT(kpnp_manifest_path_parse(kpnp_span_of("maps/\xC3\x80", 7u), &a) == KPNP_OK);
	TEST_ASSERT(kpnp_manifest_path_parse(kpnp_span_of("maps/\xC3\xA0", 7u), &b) == KPNP_OK);
	TEST_ASSERT(kpnp_manifest_path_eq_nocase(&a, &b, &equal) == KPNP_OK);
	TEST_CHECK(!equal);
}

/* 12.1: an arena that fills in the middle of a body gives KPNP_E_NOMEM and the table as it was; a smaller body
   then fits. */
static void take_nomem_leaves_table(void)
{
	static uint8_t tight[sizeof(kpnp_files_table) + sizeof(struct kpnp_files_page) + 512u];
	kpnp_files_table *t = NULL;
	char p[8];
	uint32_t i;

	arena_over(&g_arena, tight, sizeof tight);
	TEST_ASSERT(kpnp_files_table_create(&g_arena, CAP, &t) == KPNP_OK);
	body_start(70u);
	for (i = 0u; i < 70u; i++) {
		(void)snprintf(p, sizeof p, "p/%02u", (unsigned)i);
		put_entry(p, 1u, 1u, 0u);
	}
	TEST_CHECK(take(t) == KPNP_E_NOMEM);
	TEST_CHECK(kpnp_files_table_count(t) == 0u);
	body_start(10u);
	for (i = 0u; i < 10u; i++) {
		(void)snprintf(p, sizeof p, "p/%02u", (unsigned)i);
		put_entry(p, 1u, 1u, 0u);
	}
	TEST_CHECK(take(t) == KPNP_OK);
	TEST_CHECK(kpnp_files_table_count(t) == 10u);
	TEST_CHECK(path_is(t, 9u, "p/09"));
}

/* ---- add (server) ---- */

/* 12.1: a server's path equal to another's when letter case is ignored is refused, and the next is numbered on;
   bytes from 0x80 are not folded. */
static void add_refuses_duplicates(void)
{
	kpnp_files_table *t = fresh(CAP);

	TEST_ASSERT(add(t, "maps/a.BSP", 5u, 0u) == KPNP_OK);
	TEST_CHECK(add(t, "Maps/A.bsp", 5u, 0u) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_files_table_count(t) == 1u);
	TEST_CHECK(path_is(t, 0u, "maps/a.BSP"));
	TEST_CHECK(add(t, "maps/b.bsp", 5u, 0u) == KPNP_OK);
	TEST_CHECK(path_is(t, 1u, "maps/b.bsp"));
	TEST_CHECK(add(t, "maps/\xC3\x80", 5u, 0u) == KPNP_OK);
	TEST_CHECK(add(t, "maps/\xC3\xA0", 5u, 0u) == KPNP_OK);
	TEST_CHECK(kpnp_files_table_count(t) == 4u);
}

/* 12.1: a server gives only the two flag bits 12.1 defines. */
static void add_refuses_unknown_flags(void)
{
	kpnp_files_table *t = fresh(CAP);

	TEST_CHECK(add(t, "maps/a.bsp", 5u, 4u) == KPNP_E_INVALID);
	TEST_CHECK(add(t, "maps/a.bsp", 5u, 0x100u) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_files_table_count(t) == 0u);
	TEST_CHECK(add(t, "maps/a.bsp", 5u, 3u) == KPNP_OK);
	TEST_CHECK(kpnp_files_table_add(t, &g_arena, NULL) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_files_table_add(NULL, &g_arena, NULL) == KPNP_E_INVALID);
}

/* 12.1: entries may take cap bytes of MANIFEST bodies: a path of 1 byte with a size of 1 varint byte takes 36, a
   path of 127 bytes with a size of 10 takes 171. */
static void add_limit(void)
{
	char longp[128];
	kpnp_manifest_item it;
	kpnp_files_table *t = fresh(36u + 171u);

	memset(longp, 'b', sizeof longp);
	it = item_n(longp, 127u, UINT64_MAX, 0u);
	TEST_ASSERT(add(t, "a", 0u, 0u) == KPNP_OK);
	TEST_CHECK(kpnp_files_table_add(t, &g_arena, &it) == KPNP_OK);
	TEST_CHECK(add(t, "c", 0u, 0u) == KPNP_E_LIMIT);
	TEST_CHECK(kpnp_files_table_count(t) == 2u);
	t = fresh(36u + 170u);
	TEST_ASSERT(add(t, "a", 0u, 0u) == KPNP_OK);
	TEST_CHECK(kpnp_files_table_add(t, &g_arena, &it) == KPNP_E_LIMIT);
	TEST_CHECK(kpnp_files_table_count(t) == 1u);
	TEST_CHECK(add(t, "c", 0u, 0u) == KPNP_OK);
}

/* ---- mark and rewind ---- */

/* A server's "all of them, or none": back to the mark, the entries since are gone and the tree is rebuilt. */
static void mark_and_rewind(void)
{
	kpnp_files_table *t = fresh(CAP);
	kpnp_files_mark m = kpnp_files_table_mark(t, &g_arena);
	kpnp_files_mark two;

	TEST_ASSERT(add(t, "a", 1u, 0u) == KPNP_OK);
	TEST_ASSERT(add(t, "b", 1u, 0u) == KPNP_OK);
	TEST_ASSERT(add(t, "c", 1u, 0u) == KPNP_OK);
	TEST_CHECK(add(t, "B", 1u, 0u) == KPNP_E_INVALID);
	TEST_ASSERT(add(t, "e", 1u, 0u) == KPNP_OK);
	TEST_CHECK(kpnp_files_table_rewind(t, &g_arena, &m) == KPNP_OK);
	TEST_CHECK(kpnp_files_table_count(t) == 0u);
	TEST_CHECK(add(t, "a", 1u, 0u) == KPNP_OK);
	TEST_CHECK(add(t, "e", 1u, 0u) == KPNP_OK);
	TEST_CHECK(add(t, "E", 1u, 0u) == KPNP_E_INVALID);
	two = kpnp_files_table_mark(t, &g_arena);
	TEST_ASSERT(add(t, "f", 1u, 0u) == KPNP_OK);
	TEST_ASSERT(add(t, "g", 1u, 0u) == KPNP_OK);
	TEST_CHECK(kpnp_files_table_rewind(t, &g_arena, &two) == KPNP_OK);
	TEST_CHECK(kpnp_files_table_count(t) == 2u);
	TEST_CHECK(add(t, "A", 1u, 0u) == KPNP_E_INVALID);
	TEST_CHECK(add(t, "G", 1u, 0u) == KPNP_OK);
	TEST_CHECK(path_is(t, 2u, "G"));
}

/* A mark whose count is above the table's present count is not this table's: nothing changes. */
static void rewind_foreign_mark(void)
{
	kpnp_files_table *t = fresh(CAP);
	kpnp_files_table *u = NULL;
	kpnp_files_mark m;

	TEST_ASSERT(kpnp_files_table_create(&g_arena, CAP, &u) == KPNP_OK);
	TEST_ASSERT(add(t, "a", 1u, 0u) == KPNP_OK);
	TEST_ASSERT(add(t, "b", 1u, 0u) == KPNP_OK);
	TEST_ASSERT(add(t, "c", 1u, 0u) == KPNP_OK);
	m = kpnp_files_table_mark(t, &g_arena);
	TEST_ASSERT(add(u, "a", 1u, 0u) == KPNP_OK);
	TEST_CHECK(kpnp_files_table_rewind(u, &g_arena, &m) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_files_table_count(u) == 1u);
	TEST_CHECK(add(u, "A", 1u, 0u) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_files_table_rewind(NULL, &g_arena, &m) == KPNP_E_INVALID);
}

/* When the arena refuses the mark (it was rewound past it), the table is still back at the mark and the result is
   the arena's. */
static void rewind_when_arena_refuses(void)
{
	kpnp_files_table *t = fresh(CAP);
	kpnp_arena_mark before = kpnp_arena_mark_now(&g_arena);
	kpnp_files_mark m;
	void *pad = NULL;

	TEST_ASSERT(kpnp_arena_alloc(&g_arena, 16u, 1u, &pad) == KPNP_OK);
	m = kpnp_files_table_mark(t, &g_arena);
	TEST_ASSERT(add(t, "a", 1u, 0u) == KPNP_OK);
	TEST_ASSERT(add(t, "b", 1u, 0u) == KPNP_OK);
	TEST_ASSERT(kpnp_arena_rewind(&g_arena, before) == KPNP_OK);
	TEST_CHECK(kpnp_files_table_rewind(t, &g_arena, &m) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_files_table_count(t) == 0u);
	TEST_CHECK(add(t, "b", 1u, 0u) == KPNP_OK);
	TEST_CHECK(path_is(t, 0u, "b"));
}

/* An entry of a server whose path is name + number (a 4-byte path for numbers below 1000), size 0. */
static kpnp_result add_numbered(kpnp_files_table *t, kpnp_arena *a, char name, uint32_t i)
{
	char p[8];
	kpnp_manifest_item it;

	(void)snprintf(p, sizeof p, "%c%03u", name, (unsigned)i);
	it = item_n(p, strlen(p), 0u, 0u);
	return kpnp_files_table_add(t, a, &it);
}

/* A rewind across directory growth: the entries kept and their tree are whole, and the memory taken back serves
   the entries added again, in an arena of need bytes. */
static void rewind_across_directory(void)
{
	const uint64_t cap = 39u * 600u;
	size_t need = kpnp_files_table_need(cap);
	uint8_t *mem = (uint8_t *)malloc(need);
	kpnp_files_table *t = NULL;
	kpnp_files_mark m;
	kpnp_arena a;
	uint32_t i;

	TEST_ASSERT(mem != NULL);
	arena_over(&a, mem, need);
	TEST_ASSERT(kpnp_files_table_create(&a, cap, &t) == KPNP_OK);
	for (i = 0u; i < 300u; i++) {
		TEST_ASSERT(add_numbered(t, &a, 'e', i) == KPNP_OK);
	}
	m = kpnp_files_table_mark(t, &a);
	for (i = 300u; i < 600u; i++) {
		TEST_ASSERT(add_numbered(t, &a, 'e', i) == KPNP_OK);
	}
	TEST_CHECK(t->dir_slots == 16u);
	TEST_CHECK(kpnp_files_table_rewind(t, &a, &m) == KPNP_OK);
	TEST_CHECK(kpnp_files_table_count(t) == 300u);
	TEST_CHECK(t->dir_slots == 8u);
	TEST_CHECK(path_is(t, 0u, "e000") && path_is(t, 299u, "e299"));
	TEST_CHECK(add_numbered(t, &a, 'E', 10u) == KPNP_E_INVALID);
	TEST_CHECK(add_numbered(t, &a, 'E', 300u) == KPNP_OK);
	for (i = 1u; i < 300u; i++) {
		if (!TEST_CHECK(add_numbered(t, &a, 'g', i) == KPNP_OK)) {
			break;
		}
	}
	TEST_CHECK(kpnp_files_table_count(t) == 600u);
	TEST_CHECK(path_is(t, 300u, "E300") && path_is(t, 599u, "g299"));
	kpnp_arena_release(&a);
	free(mem);
}

/* A body of n entries with 2-byte paths from 0x80 on, numbered from first. */
static void body_of(uint32_t first, uint32_t n)
{
	uint32_t i;

	body_start(n);
	for (i = first; i < first + n; i++) {
		char p[2] = {(char)(0x80u + (i >> 6)), (char)(0x80u + (i & 63u))};

		put_entry_n(p, 2u, 1u, 1u, 0u);
	}
}

/* 12.1: a take that runs out of memory at the 257th entry, after the directory grew for its page: the table is
   back at 256 entries with its tree whole. */
static void take_nomem_after_growth(void)
{
	size_t used;
	kpnp_files_table *t = fresh(CAP);

	body_of(0u, 200u);
	TEST_ASSERT(take(t) == KPNP_OK);
	body_of(200u, 56u);
	TEST_ASSERT(take(t) == KPNP_OK);
	used = kpnp_arena_used(&g_arena);
	TEST_ASSERT(t->dir_slots == 4u);
	arena_over(&g_arena, g_mem, used + 8u * sizeof(void *) + 16u);
	TEST_ASSERT(kpnp_files_table_create(&g_arena, CAP, &t) == KPNP_OK);
	body_of(0u, 200u);
	TEST_ASSERT(take(t) == KPNP_OK);
	body_of(200u, 56u);
	TEST_ASSERT(take(t) == KPNP_OK);
	body_of(256u, 10u);
	TEST_CHECK(take(t) == KPNP_E_NOMEM);
	TEST_CHECK(kpnp_files_table_count(t) == 256u);
	TEST_CHECK(t->dir_slots == 4u);
	body_of(5u, 1u);
	TEST_CHECK(take(t) == KPNP_E_PROTOCOL); /* entry 5's path: the tree is whole */
	body_start(0u);
	TEST_CHECK(take(t) == KPNP_OK);
	{
		kpnp_manifest_item it;

		TEST_CHECK(kpnp_files_table_item(t, ix(255u), &it) == KPNP_OK && it.path.len == 2u);
	}
}

/* A client's rewind: the entries offered and queued since the mark are gone from the offers and the queue. */
static void rewind_client_entries(void)
{
	kpnp_files_table *t = fresh(CAP);
	kpnp_files_fetch f;
	kpnp_files_mark m;
	kpnp_entry_ix e;

	body_start(2u);
	put_entry("maps/a.bsp", 10u, 1u, 2u);
	put_entry("maps/b.bsp", 10u, 1u, 2u);
	TEST_ASSERT(take(t) == KPNP_OK);
	offer_all(t);
	TEST_ASSERT(kpnp_files_queue(t, ix(0u), kpnp_file_off_of(0u), 0u) == KPNP_OK);
	m = kpnp_files_table_mark(t, &g_arena);
	body_start(2u);
	put_entry("maps/c.bsp", 10u, 1u, 2u);
	put_entry("maps/d.bsp", 10u, 1u, 2u);
	TEST_ASSERT(take(t) == KPNP_OK);
	offer_all(t);
	TEST_ASSERT(kpnp_files_queue(t, ix(3u), kpnp_file_off_of(0u), 0u) == KPNP_OK);
	TEST_ASSERT(kpnp_files_queue(t, ix(1u), kpnp_file_off_of(0u), 0u) == KPNP_OK);
	TEST_CHECK(kpnp_files_table_rewind(t, &g_arena, &m) == KPNP_OK);
	TEST_CHECK(kpnp_files_table_count(t) == 2u);
	TEST_CHECK(kpnp_files_offer_next(t, &e) == KPNP_EMPTY);
	kpnp_files_fetch_reset(&f);
	TEST_ASSERT(kpnp_files_fetch_next(&f, t, kpnp_level_serial_of(1u), 0u) == KPNP_OK);
	TEST_CHECK(f.entry.v == 0u);
	f.phase = (uint32_t)KPNP_FILES_ENDED; /* as if it had ended */
	TEST_ASSERT(kpnp_files_fetch_next(&f, t, kpnp_level_serial_of(1u), 0u) == KPNP_OK);
	TEST_CHECK(f.entry.v == 1u);
	f.phase = (uint32_t)KPNP_FILES_ENDED;
	TEST_CHECK(kpnp_files_fetch_next(&f, t, kpnp_level_serial_of(1u), 0u) == KPNP_EMPTY);
	body_start(1u);
	put_entry("maps/c.bsp", 10u, 1u, 2u);
	TEST_ASSERT(take(t) == KPNP_OK);
	TEST_CHECK(kpnp_files_offer_next(t, &e) == KPNP_OK && e.v == 2u);
}

/* The descent's last slot: the tree's links made by hand into a right spine of 64 entries, which no balanced tree
   has; a greater path is refused before anything changes. */
static void rig_spine(kpnp_files_table *t)
{
	uint32_t e;

	for (e = 0u; e < 64u; e++) {
		kpnp_files_rec *r = kpnp_files_rec_at(t, e);

		r->left = 0u;
		r->right = e + 1u < 64u ? e + 2u : 0u;
		r->level = 1u;
	}
	t->root = 1u;
}

static void descent_last_slot(void)
{
	kpnp_files_table *t = fresh(CAP);
	char p[8];
	uint32_t i;

	for (i = 0u; i < 64u; i++) {
		TEST_ASSERT(add_numbered(t, &g_arena, 's', i) == KPNP_OK);
	}
	rig_spine(t);
	TEST_CHECK(add(t, "z", 1u, 0u) == KPNP_E_LIMIT);
	TEST_CHECK(kpnp_files_table_count(t) == 64u);
	t = fresh(CAP);
	body_start(64u);
	for (i = 0u; i < 64u; i++) {
		(void)snprintf(p, sizeof p, "s%03u", (unsigned)i);
		put_entry(p, 0u, 1u, 0u);
	}
	TEST_ASSERT(take(t) == KPNP_OK);
	rig_spine(t);
	body_start(1u);
	put_entry("z", 1u, 1u, 0u);
	TEST_CHECK(take(t) == KPNP_E_PROTOCOL);
	TEST_CHECK(kpnp_files_table_count(t) == 64u);
}

/* ---- the memory bound ---- */

/* 12.1: cap 37 x 2048 holds 2048 entries of 2-byte paths and 1-byte sizes, in an arena of need bytes; the next is
   over cap. */
static void need_holds_a_full_table(void)
{
	const uint64_t cap = 37u * 2048u;
	size_t need = kpnp_files_table_need(cap);
	kpnp_files_table *t = NULL;
	kpnp_arena a;
	uint8_t *mem;
	uint32_t i;

	TEST_ASSERT(need != SIZE_MAX);
	mem = (uint8_t *)malloc(need);
	TEST_ASSERT(mem != NULL);
	arena_over(&a, mem, need);
	TEST_ASSERT(kpnp_files_table_create(&a, cap, &t) == KPNP_OK);
	for (i = 0u; i < 2048u; i++) {
		char p[2] = {(char)(0x80u + (i >> 6)), (char)(0x80u + (i & 63u))};
		kpnp_manifest_item it = item_n(p, 2u, i & 127u, 0u);

		if (!TEST_CHECK(kpnp_files_table_add(t, &a, &it) == KPNP_OK)) {
			break;
		}
	}
	TEST_CHECK(kpnp_files_table_count(t) == 2048u);
	{
		kpnp_manifest_item z = item_n("z", 1u, 0u, 0u);

		TEST_CHECK(kpnp_files_table_add(t, &a, &z) == KPNP_E_LIMIT);
	}
	TEST_MSG("need %u, used %u", (unsigned)need, (unsigned)kpnp_arena_used(&a));
	kpnp_arena_release(&a);
	free(mem);
}

/* 12.1, 4.5: cap is a max_manifest, 1 to 4294967295. */
static void need_edges(void)
{
	kpnp_files_table *t = NULL;
	size_t top = kpnp_files_table_need(KPNP_CLIENT_LIMIT_MAX);

	arena_over(&g_arena, g_mem, sizeof g_mem);
	TEST_CHECK(kpnp_files_table_need(0u) == SIZE_MAX);
	TEST_CHECK(kpnp_files_table_need((uint64_t)KPNP_CLIENT_LIMIT_MAX + 1u) == SIZE_MAX);
	TEST_CHECK(kpnp_files_table_create(&g_arena, 0u, &t) == KPNP_E_INVALID);
	TEST_CHECK(t == NULL);
	TEST_CHECK(kpnp_files_table_create(&g_arena, (uint64_t)KPNP_CLIENT_LIMIT_MAX + 1u, &t) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_files_table_create(NULL, 1u, &t) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_files_table_create(&g_arena, 1u, NULL) == KPNP_E_INVALID);
#if SIZE_MAX <= UINT32_MAX
	TEST_CHECK(top == SIZE_MAX);
#else
	TEST_CHECK(top != SIZE_MAX);
	TEST_CHECK(top / 2u > (size_t)KPNP_CLIENT_LIMIT_MAX); /* no wrap: about 2.3 x cap */
#endif
	TEST_CHECK(kpnp_files_table_need(1u) != SIZE_MAX);
	TEST_CHECK(kpnp_files_table_need(1u) >= sizeof(kpnp_files_table));
}

/* ---- the cost bound ---- */

/* The tree's height under entry id (number + 1). */
static unsigned height(const kpnp_files_table *t, uint32_t id)
{
	const kpnp_files_rec *r;
	unsigned l;
	unsigned h;

	if (id == 0u) {
		return 0u;
	}
	r = kpnp_files_rec_at(t, id - 1u);
	l = height(t, r->left);
	h = height(t, r->right);
	return 1u + (l > h ? l : h);
}

static unsigned floor_log2(size_t n)
{
	unsigned k = 0u;

	while (n > 1u) {
		n >>= 1;
		k++;
	}
	return k;
}

/* The path of number i: 120 bytes in common, then five digits. */
static void height_path(uint32_t i, char *p)
{
	memset(p, 'q', 120u);
	(void)snprintf(p + 120u, 6u, "%05u", (unsigned)i);
}

/* 12.1: HEIGHT_PATHS paths in order (0 rising, 1 falling, 2 shuffled), then the height and a folded duplicate. */
static void height_after(const uint32_t *order, uint8_t *mem, size_t n)
{
	kpnp_files_table *t = NULL;
	kpnp_arena a;
	char p[128];
	uint32_t i;
	unsigned h;

	arena_over(&a, mem, n);
	TEST_ASSERT(kpnp_files_table_create(&a, HEIGHT_CAP, &t) == KPNP_OK);
	for (i = 0u; i < HEIGHT_PATHS; i++) {
		kpnp_manifest_item it;

		height_path(order[i], p);
		it = item_n(p, 125u, 1u, 0u);
		TEST_ASSERT(kpnp_files_table_add(t, &a, &it) == KPNP_OK);
	}
	h = height(t, t->root);
	TEST_CHECK_(h <= 2u * floor_log2(HEIGHT_PATHS + 1u), "height %u", h);
	height_path(order[HEIGHT_PATHS - 1u], p);
	memset(p, 'Q', 120u);
	{
		kpnp_manifest_item it = item_n(p, 125u, 1u, 0u);

		TEST_CHECK(kpnp_files_table_add(t, &a, &it) == KPNP_E_INVALID);
	}
	kpnp_arena_release(&a);
}

static void tree_height_bound(void)
{
	size_t n = kpnp_files_table_need(HEIGHT_CAP);
	uint32_t *order = (uint32_t *)malloc(HEIGHT_PATHS * sizeof *order);
	uint8_t *mem = (uint8_t *)malloc(n);
	kpnp_test_rand r = kpnp_test_rand_seed(UINT64_C(0x46494C45));
	uint32_t i;

	TEST_ASSERT(order != NULL && mem != NULL);
	for (i = 0u; i < HEIGHT_PATHS; i++) {
		order[i] = i;
	}
	height_after(order, mem, n);
	for (i = 0u; i < HEIGHT_PATHS; i++) {
		order[i] = HEIGHT_PATHS - 1u - i;
	}
	height_after(order, mem, n);
	for (i = HEIGHT_PATHS - 1u; i > 0u; i--) {
		uint32_t j = (uint32_t)(kpnp_test_rand_next(&r) % (i + 1u));
		uint32_t x = order[i];

		order[i] = order[j];
		order[j] = x;
	}
	height_after(order, mem, n);
	free(mem);
	free(order);
}

/* ---- the client's entries ---- */

/* 12.2: entries are offered once each, in order, a later body's after. */
static void offer_in_order(void)
{
	kpnp_files_table *t = fresh(CAP);
	kpnp_entry_ix e;
	uint32_t i;

	body_start(3u);
	put_entry("a", 1u, 1u, 0u);
	put_entry("b", 1u, 1u, 0u);
	put_entry("c", 1u, 1u, 0u);
	TEST_ASSERT(take(t) == KPNP_OK);
	for (i = 0u; i < 3u; i++) {
		TEST_ASSERT(kpnp_files_offer_next(t, &e) == KPNP_OK);
		TEST_CHECK(e.v == i);
		TEST_CHECK(state_of(t, i) == KPNP_FILES_OFFERED);
	}
	TEST_CHECK(kpnp_files_offer_next(t, &e) == KPNP_EMPTY);
	body_start(2u);
	put_entry("d", 1u, 1u, 0u);
	put_entry("e", 1u, 1u, 0u);
	TEST_ASSERT(take(t) == KPNP_OK);
	TEST_CHECK(state_of(t, 3u) == KPNP_FILES_LISTED);
	TEST_ASSERT(kpnp_files_offer_next(t, &e) == KPNP_OK);
	TEST_CHECK(e.v == 3u);
	TEST_ASSERT(kpnp_files_offer_next(t, &e) == KPNP_OK);
	TEST_CHECK(e.v == 4u);
	TEST_CHECK(kpnp_files_offer_next(t, &e) == KPNP_EMPTY);
	TEST_CHECK(kpnp_files_offer_next(NULL, &e) == KPNP_EMPTY);
}

/* 12.2: HAVE, SKIP and FETCH, and the misuses. */
static void answers(void)
{
	kpnp_files_table *t = fresh(CAP);
	kpnp_entry_ix e;

	body_start(5u);
	put_entry("maps/a.bsp", 10u, 1u, 2u);
	put_entry("maps/b.bsp", 10u, 1u, 2u);
	put_entry("maps/c.bsp", 10u, 1u, 2u);
	put_entry("maps/d.bsp", 10u, 1u, 2u);
	put_entry("maps/e.bsp", 10u, 1u, 2u);
	TEST_ASSERT(take(t) == KPNP_OK);
	TEST_CHECK(kpnp_files_have(t, ix(0u)) == KPNP_E_STATE);
	TEST_ASSERT(kpnp_files_offer_next(t, &e) == KPNP_OK);
	TEST_ASSERT(kpnp_files_offer_next(t, &e) == KPNP_OK);
	TEST_ASSERT(kpnp_files_offer_next(t, &e) == KPNP_OK);
	TEST_ASSERT(kpnp_files_offer_next(t, &e) == KPNP_OK);
	TEST_CHECK(kpnp_files_have(t, ix(0u)) == KPNP_OK);
	TEST_CHECK(kpnp_files_skip(t, ix(1u)) == KPNP_OK);
	TEST_CHECK(kpnp_files_queue(t, ix(2u), kpnp_file_off_of(10u), 0u) == KPNP_OK);
	TEST_CHECK(state_of(t, 0u) == KPNP_FILES_HELD);
	TEST_CHECK(state_of(t, 1u) == KPNP_FILES_SKIPPED);
	TEST_CHECK(state_of(t, 2u) == KPNP_FILES_QUEUED);
	TEST_CHECK(kpnp_files_have(t, ix(0u)) == KPNP_E_STATE);
	TEST_CHECK(kpnp_files_skip(t, ix(0u)) == KPNP_E_STATE);
	TEST_CHECK(kpnp_files_queue(t, ix(1u), kpnp_file_off_of(0u), 0u) == KPNP_E_STATE);
	TEST_CHECK(kpnp_files_have(t, ix(5u)) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_files_skip(NULL, ix(0u)) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_files_queue(NULL, ix(0u), kpnp_file_off_of(0u), 0u) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_files_skip(t, ix(4u)) == KPNP_E_STATE); /* not offered yet */
	TEST_CHECK(kpnp_files_queue(t, ix(3u), kpnp_file_off_of(11u), 0u) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_files_queue(t, ix(3u), kpnp_file_off_of(0u), 5u) == KPNP_E_INVALID);
	TEST_CHECK(state_of(t, 3u) == KPNP_FILES_OFFERED);
	TEST_CHECK(kpnp_files_queue(t, ix(3u), kpnp_file_off_of(0u), 4u) == KPNP_OK);
	TEST_CHECK(kpnp_files_state_get(t, ix(5u), NULL) == KPNP_E_INVALID);
}

/* 12.2-12.4: a FETCH with no base URL of an entry without IN_BAND cannot be had (NO_SOURCE); a needed entry that is
   lost closes the connection. */
static void queue_without_source_fails(void)
{
	kpnp_files_table *t = fresh(CAP);

	body_start(4u);
	put_entry("maps/a.bsp", 10u, 1u, KPNP_MANIFEST_NEEDED);
	put_entry("maps/b.bsp", 10u, 1u, 0u);
	put_entry("maps/c.bsp", 10u, 1u, KPNP_MANIFEST_NEEDED);
	put_entry("maps/d.bsp", 10u, 1u, KPNP_MANIFEST_NEEDED);
	TEST_ASSERT(take(t) == KPNP_OK);
	offer_all(t);
	TEST_CHECK(kpnp_files_queue(t, ix(0u), kpnp_file_off_of(0u), 0u) == KPNP_OK);
	TEST_CHECK(kpnp_files_queue(t, ix(1u), kpnp_file_off_of(0u), 0u) == KPNP_OK);
	TEST_CHECK(state_of(t, 0u) == KPNP_FILES_FAILED);
	TEST_CHECK(cause_of(t, 0u) == KPNP_FILES_CAUSE_NO_SOURCE);
	TEST_CHECK(cause_of(t, 1u) == KPNP_FILES_CAUSE_NO_SOURCE);
	TEST_CHECK(kpnp_files_lost_needed(t, ix(0u)));
	TEST_CHECK(!kpnp_files_lost_needed(t, ix(1u)));
	TEST_CHECK(kpnp_files_skip(t, ix(2u)) == KPNP_OK);
	TEST_CHECK(kpnp_files_lost_needed(t, ix(2u)));
	TEST_CHECK(kpnp_files_have(t, ix(3u)) == KPNP_OK);
	TEST_CHECK(!kpnp_files_lost_needed(t, ix(3u)));
	TEST_CHECK(!kpnp_files_lost_needed(t, ix(4u)));
	TEST_CHECK(!kpnp_files_lost_needed(NULL, ix(0u)));
	TEST_CHECK(kpnp_files_queue(t, ix(3u), kpnp_file_off_of(0u), 1u) == KPNP_E_STATE);
}

/* 12.5, REQ-CHECK-001, REQ-CHECK-010: content is never used for a path that fails the checks, however it would
   come: HAVE and FETCH end FAILED (PATH); SKIP uses nothing and is SKIPPED. */
static void answers_refuse_unsafe_paths(void)
{
	static const char *const paths[] = {"../a.bsp", "", "con.txt", "a b.bsp"};
	unsigned answer;
	uint32_t i;

	for (answer = 0u; answer < 3u; answer++) {
		kpnp_files_table *t = fresh(CAP);

		body_start(4u);
		for (i = 0u; i < 4u; i++) {
			put_entry(paths[i], 10u, 1u, KPNP_MANIFEST_IN_BAND);
		}
		TEST_ASSERT(take(t) == KPNP_OK);
		offer_all(t);
		for (i = 0u; i < 4u; i++) {
			kpnp_result r = answer == 0u   ? kpnp_files_have(t, ix(i))
			                : answer == 1u ? kpnp_files_queue(t, ix(i), kpnp_file_off_of(0u), 1u)
			                               : kpnp_files_skip(t, ix(i));

			TEST_CHECK(r == KPNP_OK);
			TEST_CHECK_(state_of(t, i) == (answer == 2u ? KPNP_FILES_SKIPPED : KPNP_FILES_FAILED), "%u %u",
				answer, (unsigned)i);
			TEST_CHECK(cause_of(t, i) == (answer == 2u ? KPNP_FILES_CAUSE_NONE : KPNP_FILES_CAUSE_PATH));
		}
	}
}

/* An entry's cause is NONE until it is FAILED. */
static void cause_none_until_failed(void)
{
	kpnp_files_table *t = fresh(CAP);
	kpnp_files_cause c;
	kpnp_entry_ix e;

	body_start(2u);
	put_entry("maps/a.bsp", 10u, 1u, 0u);
	put_entry("maps/b.bsp", 10u, 1u, 2u);
	TEST_ASSERT(take(t) == KPNP_OK);
	TEST_CHECK(cause_of(t, 0u) == KPNP_FILES_CAUSE_NONE);
	TEST_ASSERT(kpnp_files_offer_next(t, &e) == KPNP_OK);
	TEST_ASSERT(kpnp_files_offer_next(t, &e) == KPNP_OK);
	TEST_CHECK(cause_of(t, 0u) == KPNP_FILES_CAUSE_NONE);
	TEST_CHECK(kpnp_files_queue(t, ix(1u), kpnp_file_off_of(0u), 0u) == KPNP_OK);
	TEST_CHECK(cause_of(t, 1u) == KPNP_FILES_CAUSE_NONE);
	TEST_CHECK(kpnp_files_queue(t, ix(0u), kpnp_file_off_of(0u), 0u) == KPNP_OK);
	TEST_CHECK(cause_of(t, 0u) == KPNP_FILES_CAUSE_NO_SOURCE);
	TEST_CHECK(kpnp_files_cause_get(t, ix(2u), &c) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_files_cause_get(NULL, ix(0u), &c) == KPNP_E_INVALID);
}

TEST_LIST = {
	{"take_numbers_entries", take_numbers_entries},
	{"take_keeps_known_flags", take_keeps_known_flags},
	{"take_refuses_malformed", take_refuses_malformed},
	{"take_within_max_manifest", take_within_max_manifest},
	{"take_refuses_duplicates", take_refuses_duplicates},
	{"take_nomem_leaves_table", take_nomem_leaves_table},
	{"add_refuses_duplicates", add_refuses_duplicates},
	{"add_refuses_unknown_flags", add_refuses_unknown_flags},
	{"add_limit", add_limit},
	{"mark_and_rewind", mark_and_rewind},
	{"rewind_foreign_mark", rewind_foreign_mark},
	{"rewind_when_arena_refuses", rewind_when_arena_refuses},
	{"rewind_across_directory", rewind_across_directory},
	{"take_nomem_after_growth", take_nomem_after_growth},
	{"rewind_client_entries", rewind_client_entries},
	{"descent_last_slot", descent_last_slot},
	{"need_holds_a_full_table", need_holds_a_full_table},
	{"need_edges", need_edges},
	{"tree_height_bound", tree_height_bound},
	{"offer_in_order", offer_in_order},
	{"answers", answers},
	{"queue_without_source_fails", queue_without_source_fails},
	{"answers_refuse_unsafe_paths", answers_refuse_unsafe_paths},
	{"cause_none_until_failed", cause_none_until_failed},
	{NULL, NULL}
};
