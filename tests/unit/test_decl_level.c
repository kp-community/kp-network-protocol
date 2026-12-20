/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.decl_level: the LEVEL (7.1) and MANIFEST (12.1) bodies through kpnp/codec/decl.h. Bodies are built here byte
   by byte, apart from the library's writers, and A.2's come from the shared fixtures. Cases named open_* test a
   reading the RFC leaves open. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_count.h"
#include "kpnp/codec/decl.h"
#include "kpnp_test_a2.h"
#include "kpnp_test_body.h"
#include "kpnp_test_result.h"

#define BODY_MAX 2048u
#define MAX_ENTITIES 2048u
#define MAX_MANIFEST 1048576u

/* ---- a body being built: the bytes of the wire as a test writes them ---- */

/* n bytes of the value fill. */
static void put_fill(body *x, size_t n, uint8_t fill)
{
	size_t i;

	for (i = 0u; i < n; i++) {
		put_byte(x, fill);
	}
}

static void put_run(body *x, const char *s, size_t n)
{
	size_t i;

	put_varint(x, n);
	for (i = 0u; i < n; i++) {
		put_byte(x, (uint8_t)s[i]);
	}
}

static void put_filled_run(body *x, size_t n, uint8_t fill)
{
	put_varint(x, n);
	put_fill(x, n, fill);
}

static kpnp_span span_of(const body *x)
{
	return kpnp_span_of(x->b, x->n);
}

/* The fields of a LEVEL as a test chooses them; filled with those of A.2 first. */
typedef struct lv {
	uint64_t serial;
	uint64_t flags;
	uint64_t tick_usec;
	uint64_t player;
	const char *game;
	size_t game_n;
	size_t map_n;
	uint8_t map_fill;
	size_t title_n;
	const char *movement;
	size_t move_id_n;
	uint8_t move_id_fill;
} lv;

static lv a2_lv(void)
{
	lv v;

	v.serial = 1u;
	v.flags = 2u;
	v.tick_usec = 100000u;
	v.player = 1u;
	v.game = "main";
	v.game_n = 4u;
	v.map_n = 3u;
	v.map_fill = 'r';
	v.title_n = 7u;
	v.movement = "kp.pmove";
	v.move_id_n = 0u;
	v.move_id_fill = 0x5Au;
	return v;
}

static void build_level(body *x, const lv *v)
{
	x->n = 0u;
	put_varint(x, v->serial);
	put_varint(x, v->flags);
	put_varint(x, v->tick_usec);
	put_varint(x, v->player);
	put_run(x, v->game, v->game_n);
	put_filled_run(x, v->map_n, v->map_fill);
	put_filled_run(x, v->title_n, 'T');
	put_text(x, v->movement);
	put_filled_run(x, v->move_id_n, v->move_id_fill);
}

static kpnp_result read_level(const body *x, uint64_t max_entities, kpnp_level *m)
{
	memset(m, 0, sizeof *m);
	m->size = (uint32_t)sizeof *m;
	return kpnp_level_read(span_of(x), max_entities, m);
}

static kpnp_result read_lv(const lv *v, uint64_t max_entities)
{
	body x;
	kpnp_level m;

	build_level(&x, v);
	return read_level(&x, max_entities, &m);
}

static bool span_is(kpnp_span s, const char *want)
{
	return s.n == strlen(want) && (s.n == 0u || memcmp(s.p, want, s.n) == 0);
}

/* A.2's LEVEL both ways. */
static void a2_level_both_ways(void)
{
	kpnp_span a2 = kpnp_a2_level_body();
	kpnp_level m;
	uint8_t out[BODY_MAX];
	size_t len = 0u;

	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	CHECK_R(kpnp_level_read(a2, MAX_ENTITIES, &m), KPNP_OK);
	TEST_CHECK(m.serial.v == 1u && m.flags == 2u && m.tick_usec == 100000u && m.player.v == 1u);
	TEST_CHECK(kpnp_gamedir_span(&m.game).n == 4u && memcmp(m.game.text, "main", 5u) == 0);
	TEST_CHECK(span_is(m.map, "sr1") && span_is(m.title, "Skidrow") && m.move_id.n == 0u);
	TEST_CHECK(m.movement.len == 8u && strcmp(m.movement.text, "kp.pmove") == 0);
	TEST_CHECK(m.map.p == a2.p + 12u && m.title.p == a2.p + 16u);
	CHECK_R(kpnp_level_write(&m, kpnp_mspan_of(out, sizeof out), &len), KPNP_OK);
	TEST_CHECK(len == a2.n && memcmp(out, a2.p, len) == 0);
}

/* REQ-LEVEL-001: the serial is read and returned, whatever it is; the flags are kept, known or not. */
static void serial_and_flags(void)
{
	static const uint64_t values[] = {0u, 1u, 2u, 127u, 128u, UINT64_C(0xFFFFFFFF), UINT64_MAX};
	size_t i;

	for (i = 0u; i < COUNT_OF(values); i++) {
		lv v = a2_lv();
		body x;
		kpnp_level m;
		uint8_t out[BODY_MAX];
		size_t len = 0u;

		v.serial = values[i];
		v.flags = values[i];
		build_level(&x, &v);
		CHECK_R(read_level(&x, MAX_ENTITIES, &m), KPNP_OK);
		TEST_CHECK(m.serial.v == values[i] && m.flags == values[i]);
		CHECK_R(kpnp_level_write(&m, kpnp_mspan_of(out, sizeof out), &len), KPNP_OK);
		TEST_CHECK(len == x.n && memcmp(out, x.b, len) == 0);
	}
}

/* REQ-LEVEL-008: the tick length is 1000 to 1000000 microseconds. */
static void tick_usec(void)
{
	static const struct {
		uint64_t v;
		kpnp_result want;
	} rows[] = {{0u, KPNP_E_RANGE},          {999u, KPNP_E_RANGE},     {1000u, KPNP_OK},
	            {1001u, KPNP_OK},            {999999u, KPNP_OK},       {1000000u, KPNP_OK},
	            {1000001u, KPNP_E_RANGE},    {UINT64_MAX, KPNP_E_RANGE}};
	size_t i;

	for (i = 0u; i < COUNT_OF(rows); i++) {
		lv v = a2_lv();

		v.tick_usec = rows[i].v;
		TEST_CHECK_(read_lv(&v, MAX_ENTITIES) == rows[i].want, "tick_usec %llu", (unsigned long long)rows[i].v);
	}
}

/* REQ-LEVEL-009: "player" is below the client's max_entities; 0 is accepted. */
static void player(void)
{
	lv v = a2_lv();

	v.player = 0u;
	CHECK_R(read_lv(&v, MAX_ENTITIES), KPNP_OK);
	v.player = MAX_ENTITIES - 1u;
	CHECK_R(read_lv(&v, MAX_ENTITIES), KPNP_OK);
	v.player = MAX_ENTITIES;
	CHECK_R(read_lv(&v, MAX_ENTITIES), KPNP_E_RANGE);
	v.player = UINT64_MAX;
	CHECK_R(read_lv(&v, MAX_ENTITIES), KPNP_E_RANGE);
	v.player = 0u;
	CHECK_R(read_lv(&v, 1u), KPNP_OK);
	v.player = UINT64_C(0xFFFFFFFF);
	CHECK_R(read_lv(&v, KPNP_CLIENT_LIMIT_MAX), KPNP_E_RANGE);
	v.player = UINT64_C(0xFFFFFFFE);
	CHECK_R(read_lv(&v, KPNP_CLIENT_LIMIT_MAX), KPNP_OK);
}

/* max_entities is the caller's own limit: 1 to KPNP_CLIENT_LIMIT_MAX, else the call is misused. */
static void max_entities_argument(void)
{
	lv v = a2_lv();

	v.player = 0u;
	CHECK_R(read_lv(&v, 0u), KPNP_E_INVALID);
	CHECK_R(read_lv(&v, UINT64_C(0x100000000)), KPNP_E_INVALID);
	CHECK_R(read_lv(&v, UINT64_MAX), KPNP_E_INVALID);
	CHECK_R(read_lv(&v, 1u), KPNP_OK);
	CHECK_R(read_lv(&v, KPNP_CLIENT_LIMIT_MAX), KPNP_OK);
}

/* REQ-LEVEL-010: the game directory is 1 to 63 bytes from A-Z, a-z, 0-9, "_" and "-". */
static void game_directory(void)
{
	static const char sixty_four[] = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
	static const struct {
		const char *text;
		size_t n;
		kpnp_result want;
	} rows[] = {{"", 0u, KPNP_E_RANGE},
	            {"a", 1u, KPNP_OK},
	            {"A-z_09", 6u, KPNP_OK},
	            {sixty_four, 63u, KPNP_OK},
	            {sixty_four, 64u, KPNP_E_RANGE},
	            {"a b", 3u, KPNP_E_MALFORMED},
	            {"a.b", 3u, KPNP_E_MALFORMED},
	            {"a/b", 3u, KPNP_E_MALFORMED},
	            {"a\0b", 3u, KPNP_E_MALFORMED},
	            {"\xC3\xA9", 2u, KPNP_E_MALFORMED}};
	size_t i;

	for (i = 0u; i < COUNT_OF(rows); i++) {
		lv v = a2_lv();

		v.game = rows[i].text;
		v.game_n = rows[i].n;
		TEST_CHECK_(read_lv(&v, MAX_ENTITIES) == rows[i].want, "game directory %u", (unsigned)i);
	}
}

/* REQ-LEVEL-011: the map is at most 63 bytes, any byte but zero. */
static void map_name(void)
{
	lv v = a2_lv();
	body x;
	kpnp_level m;

	v.map_n = KPNP_MAP_MAX;
	CHECK_R(read_lv(&v, MAX_ENTITIES), KPNP_OK);
	v.map_n = KPNP_MAP_MAX + 1u;
	CHECK_R(read_lv(&v, MAX_ENTITIES), KPNP_E_RANGE);
	v.map_n = 4u;
	v.map_fill = 0x80u;
	build_level(&x, &v);
	CHECK_R(read_level(&x, MAX_ENTITIES, &m), KPNP_OK);
	TEST_CHECK(m.map.n == 4u && m.map.p[0] == 0x80u);
	v.map_fill = 0u;
	CHECK_R(read_lv(&v, MAX_ENTITIES), KPNP_E_MALFORMED);
	v.map_n = KPNP_MAP_MAX + 1u;
	CHECK_R(read_lv(&v, MAX_ENTITIES), KPNP_E_MALFORMED);
}

/* 7.1 gives the map name only an upper bound: an empty one is read. */
static void open_empty_map_name(void)
{
	lv v = a2_lv();
	body x;
	kpnp_level m;

	v.map_n = 0u;
	build_level(&x, &v);
	CHECK_R(read_level(&x, MAX_ENTITIES, &m), KPNP_OK);
	TEST_CHECK(m.map.n == 0u);
}

/* REQ-LEVEL-012: the title is at most 255 bytes. */
static void title(void)
{
	lv v = a2_lv();

	v.title_n = 0u;
	CHECK_R(read_lv(&v, MAX_ENTITIES), KPNP_OK);
	v.title_n = KPNP_TITLE_MAX;
	CHECK_R(read_lv(&v, MAX_ENTITIES), KPNP_OK);
	v.title_n = KPNP_TITLE_MAX + 1u;
	CHECK_R(read_lv(&v, MAX_ENTITIES), KPNP_E_RANGE);
}

/* 7.1, 7.4: the movement is a name. */
static void movement_name(void)
{
	static const char sixty_four[] = "Aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
	lv v = a2_lv();
	body x;
	kpnp_level m;

	v.movement = "";
	CHECK_R(read_lv(&v, MAX_ENTITIES), KPNP_E_RANGE);
	v.movement = "a b";
	CHECK_R(read_lv(&v, MAX_ENTITIES), KPNP_E_MALFORMED);
	v.movement = "mod.move_2";
	build_level(&x, &v);
	CHECK_R(read_level(&x, MAX_ENTITIES, &m), KPNP_OK);
	TEST_CHECK(strcmp(m.movement.text, "mod.move_2") == 0);
	v.movement = sixty_four;
	build_level(&x, &v);
	CHECK_R(read_level(&x, MAX_ENTITIES, &m), KPNP_E_RANGE);
}

/* 7.1 says a movement is a name, and a protocol error is not stated for one that is not: it is refused. */
static void open_bad_movement_name(void)
{
	lv v = a2_lv();

	v.movement = "1x";
	CHECK_R(read_lv(&v, MAX_ENTITIES), KPNP_E_MALFORMED);
}

/* REQ-LEVEL-013: "move_id" is at most 64 bytes of any value, the zero byte too. */
static void move_id(void)
{
	lv v = a2_lv();
	body x;
	kpnp_level m;

	v.move_id_n = KPNP_MOVE_ID_MAX;
	build_level(&x, &v);
	CHECK_R(read_level(&x, MAX_ENTITIES, &m), KPNP_OK);
	TEST_CHECK(m.move_id.n == KPNP_MOVE_ID_MAX && m.move_id.p[0] == 0x5Au);
	v.move_id_fill = 0u;
	CHECK_R(read_lv(&v, MAX_ENTITIES), KPNP_OK);
	v.move_id_n = KPNP_MOVE_ID_MAX + 1u;
	CHECK_R(read_lv(&v, MAX_ENTITIES), KPNP_E_RANGE);
}

/* Every strict prefix of a LEVEL is short; bytes after move_id are ignored; a refused body leaves the struct as it
   was; a malformed varint is malformed. */
static void shape(void)
{
	kpnp_level m;
	kpnp_level before;
	body x;
	size_t cut;

	kpnp_span a2 = kpnp_a2_level_body();

	for (cut = 0u; cut < a2.n; cut++) {
		memset(&m, 0, sizeof m);
		m.size = (uint32_t)sizeof m;
		CHECK_R(kpnp_level_read(kpnp_span_of(a2.p, cut), MAX_ENTITIES, &m), KPNP_E_SHORT);
	}
	memcpy(x.b, a2.p, a2.n);
	x.n = a2.n;
	put_fill(&x, 40u, 0xEEu);
	CHECK_R(read_level(&x, MAX_ENTITIES, &m), KPNP_OK);
	TEST_CHECK(m.serial.v == 1u && span_is(m.title, "Skidrow") && m.move_id.n == 0u);

	memset(&before, 0x7A, sizeof before);
	before.size = (uint32_t)sizeof before;
	m = before;
	x.n = 0u;
	put_varint(&x, 1u);
	put_varint(&x, 0u);
	put_varint(&x, 999u);
	put_varint(&x, 1u);
	CHECK_R(kpnp_level_read(span_of(&x), MAX_ENTITIES, &m), KPNP_E_RANGE);
	TEST_CHECK(memcmp(&m, &before, sizeof m) == 0);

	x.n = 0u;
	put_byte(&x, 0x80u);
	put_byte(&x, 0x00u);
	CHECK_R(read_level(&x, MAX_ENTITIES, &m), KPNP_E_MALFORMED);
}

/* The writer: any LEVEL the reader accepts is written back to the bytes read; a value the reader would refuse, and a
   buffer too small, are refused with nothing written. */
static void level_writer(void)
{
	lv v = a2_lv();
	body x;
	kpnp_level m;
	uint8_t out[BODY_MAX];
	size_t len = 99u;
	size_t room;
	static const char zero_map[] = "a\0b";

	v.move_id_n = 9u;
	v.title_n = 130u;
	build_level(&x, &v);
	CHECK_R(read_level(&x, MAX_ENTITIES, &m), KPNP_OK);
	CHECK_R(kpnp_level_write(&m, kpnp_mspan_of(out, sizeof out), &len), KPNP_OK);
	TEST_CHECK(len == x.n && memcmp(out, x.b, len) == 0);
	for (room = 0u; room < x.n; room++) {
		len = 99u;
		CHECK_R(kpnp_level_write(&m, kpnp_mspan_of(out, room), &len), KPNP_E_BUFFER);
		TEST_CHECK(len == 0u);
	}

	m.tick_usec = 999u;
	CHECK_R(kpnp_level_write(&m, kpnp_mspan_of(out, sizeof out), &len), KPNP_E_INVALID);
	m.tick_usec = 1000001u;
	CHECK_R(kpnp_level_write(&m, kpnp_mspan_of(out, sizeof out), &len), KPNP_E_INVALID);
	m.tick_usec = 1000u;
	CHECK_R(kpnp_level_write(&m, kpnp_mspan_of(out, sizeof out), &len), KPNP_OK);
	m.map = kpnp_span_of(x.b, KPNP_MAP_MAX + 1u);
	CHECK_R(kpnp_level_write(&m, kpnp_mspan_of(out, sizeof out), &len), KPNP_E_INVALID);
	m.map = kpnp_span_of(zero_map, 3u);
	CHECK_R(kpnp_level_write(&m, kpnp_mspan_of(out, sizeof out), &len), KPNP_E_INVALID);
	m.map = kpnp_span_of(NULL, 0u);
	CHECK_R(kpnp_level_write(&m, kpnp_mspan_of(out, sizeof out), &len), KPNP_OK);
	m.title = kpnp_span_of(x.b, KPNP_TITLE_MAX + 1u);
	CHECK_R(kpnp_level_write(&m, kpnp_mspan_of(out, sizeof out), &len), KPNP_E_INVALID);
	m.title = kpnp_span_of(NULL, 0u);
	m.move_id = kpnp_span_of(x.b, KPNP_MOVE_ID_MAX + 1u);
	CHECK_R(kpnp_level_write(&m, kpnp_mspan_of(out, sizeof out), &len), KPNP_E_INVALID);
	m.move_id = kpnp_span_of(x.b, KPNP_MOVE_ID_MAX);
	CHECK_R(kpnp_level_write(&m, kpnp_mspan_of(out, sizeof out), &len), KPNP_OK);
	m.movement.text[0] = '1';
	CHECK_R(kpnp_level_write(&m, kpnp_mspan_of(out, sizeof out), &len), KPNP_E_INVALID);
	m.movement.text[0] = 'k';
	m.movement.len = 0u;
	CHECK_R(kpnp_level_write(&m, kpnp_mspan_of(out, sizeof out), &len), KPNP_E_INVALID);
	m.movement.len = 8u;
	m.game.text[0] = ' ';
	CHECK_R(kpnp_level_write(&m, kpnp_mspan_of(out, sizeof out), &len), KPNP_E_INVALID);
	m.game.text[0] = 'm';
	m.game.len = 64u;
	CHECK_R(kpnp_level_write(&m, kpnp_mspan_of(out, sizeof out), &len), KPNP_E_INVALID);
	m.game.len = 0u;
	len = 99u;
	CHECK_R(kpnp_level_write(&m, kpnp_mspan_of(out, sizeof out), &len), KPNP_E_INVALID);
	TEST_CHECK(len == 0u);
}

/* ---- MANIFEST ---- */

/* One entry as a test writes it: path of n bytes (fill), size, hash bytes 0 to 31 plus seed, flags. */
static void put_entry(body *x, const char *path, size_t path_n, uint64_t size, uint8_t seed, uint64_t flags)
{
	size_t i;

	put_run(x, path, path_n);
	put_varint(x, size);
	for (i = 0u; i < 32u; i++) {
		put_byte(x, (uint8_t)(i + seed));
	}
	put_varint(x, flags);
}

static kpnp_result begin(kpnp_manifest_iter *it, const body *x)
{
	memset(it, 0, sizeof *it);
	it->size = (uint32_t)sizeof *it;
	return kpnp_manifest_begin(it, span_of(x));
}

static kpnp_result next(kpnp_manifest_iter *it, kpnp_manifest_item *e)
{
	memset(e, 0, sizeof *e);
	e->size = (uint32_t)sizeof *e;
	return kpnp_manifest_next(it, e);
}

/* A.2's MANIFEST both ways. */
static void a2_manifest_both_ways(void)
{
	kpnp_manifest_iter it;
	kpnp_manifest_item e;
	kpnp_manifest_item written[1];
	uint8_t out[BODY_MAX];
	size_t len = 0u;
	kpnp_span a2 = kpnp_a2_manifest_body();
	body x;
	size_t i;

	memcpy(x.b, a2.p, a2.n);
	x.n = a2.n;
	CHECK_R(begin(&it, &x), KPNP_OK);
	TEST_CHECK(it.left == 1u);
	CHECK_R(next(&it, &e), KPNP_OK);
	TEST_CHECK(e.path.len == 12u && memcmp(e.path.text, "maps/sr1.bsp", 13u) == 0);
	TEST_CHECK(e.file_size == 1234567u && e.flags == 3u);
	for (i = 0u; i < 32u; i++) {
		TEST_CHECK(e.hash.b[i] == i);
	}
	CHECK_R(next(&it, &e), KPNP_EMPTY);
	CHECK_R(next(&it, &e), KPNP_EMPTY);

	memset(&written[0], 0, sizeof written[0]);
	written[0].size = (uint32_t)sizeof written[0];
	written[0].file_size = 1234567u;
	written[0].flags = 3u;
	memcpy(written[0].hash.b, a2.p + 17, 32u);
	written[0].path.len = 12u;
	memcpy(written[0].path.text, "maps/sr1.bsp", 12u);
	CHECK_R(kpnp_manifest_write(written, 1u, kpnp_mspan_of(out, sizeof out), &len), KPNP_OK);
	TEST_CHECK(len == a2.n && memcmp(out, a2.p, len) == 0);
}

/* A count the rest of the body cannot hold is short before an entry is read; a count of none is an empty walk. */
static void manifest_count(void)
{
	kpnp_manifest_iter it;
	body x;

	x.n = 0u;
	put_varint(&x, UINT64_C(1) << 32);
	put_fill(&x, 34u, 0u);
	CHECK_R(begin(&it, &x), KPNP_E_SHORT);
	x.n = 0u;
	put_varint(&x, UINT64_MAX);
	CHECK_R(begin(&it, &x), KPNP_E_SHORT);
	x.n = 0u;
	put_varint(&x, 1u);
	put_fill(&x, 34u, 0u);
	CHECK_R(begin(&it, &x), KPNP_E_SHORT);
	put_byte(&x, 0u);
	CHECK_R(begin(&it, &x), KPNP_OK);
	x.n = 0u;
	put_varint(&x, 2u);
	put_fill(&x, 69u, 0u);
	CHECK_R(begin(&it, &x), KPNP_E_SHORT);
	put_byte(&x, 0u);
	CHECK_R(begin(&it, &x), KPNP_OK);
	x.n = 0u;
	put_byte(&x, 0u);
	CHECK_R(begin(&it, &x), KPNP_OK);
	{
		kpnp_manifest_item e;

		CHECK_R(next(&it, &e), KPNP_EMPTY);
	}
	x.n = 0u;
	CHECK_R(begin(&it, &x), KPNP_E_SHORT);
	x.n = 0u;
	put_byte(&x, 0x80u);
	put_byte(&x, 0x00u);
	CHECK_R(begin(&it, &x), KPNP_E_MALFORMED);
}

/* REQ-MANIFEST-002: a path is at most 127 bytes; the empty path is read (12.1 gives only an upper bound). */
static void manifest_path(void)
{
	static const char zero_path[] = "ab\0c";
	kpnp_manifest_iter it;
	kpnp_manifest_item e;
	body x;
	char long_path[KPNP_PATH_MAX + 1u];

	memset(long_path, 'p', sizeof long_path);
	x.n = 0u;
	put_byte(&x, 1u);
	put_entry(&x, long_path, KPNP_PATH_MAX, 5u, 0u, 0u);
	CHECK_R(begin(&it, &x), KPNP_OK);
	CHECK_R(next(&it, &e), KPNP_OK);
	TEST_CHECK(e.path.len == KPNP_PATH_MAX && e.path.text[KPNP_PATH_MAX] == '\0');
	x.n = 0u;
	put_byte(&x, 1u);
	put_entry(&x, long_path, KPNP_PATH_MAX + 1u, 5u, 0u, 0u);
	CHECK_R(begin(&it, &x), KPNP_OK);
	CHECK_R(next(&it, &e), KPNP_E_RANGE);
	TEST_CHECK(it.left == 1u);
	x.n = 0u;
	put_byte(&x, 1u);
	put_entry(&x, zero_path, 4u, 5u, 0u, 0u);
	CHECK_R(begin(&it, &x), KPNP_OK);
	CHECK_R(next(&it, &e), KPNP_E_MALFORMED);
}

/* 12.1 gives a path only an upper bound: an empty one is read. */
static void open_empty_manifest_path(void)
{
	kpnp_manifest_iter it;
	kpnp_manifest_item e;
	body x;

	x.n = 0u;
	put_byte(&x, 1u);
	put_entry(&x, "", 0u, 0u, 0u, 0u);
	CHECK_R(begin(&it, &x), KPNP_OK);
	CHECK_R(next(&it, &e), KPNP_OK);
	TEST_CHECK(e.path.len == 0u && e.file_size == 0u && e.flags == 0u);
}

/* REQ-MANIFEST-001: flags are kept, known or not; sizes of 0 and 2^64 - 1 are read; entries come in order; bytes
   after the last entry are ignored; an entry cut short is short, and the walk stays where it was. */
static void manifest_entries(void)
{
	kpnp_manifest_iter it;
	kpnp_manifest_item e;
	kpnp_manifest_item keep;
	body x;
	size_t cut;

	x.n = 0u;
	put_byte(&x, 3u);
	put_entry(&x, "a", 1u, 0u, 1u, UINT64_MAX);
	put_entry(&x, "bb", 2u, UINT64_MAX, 2u, 0x80u);
	put_entry(&x, "ccc", 3u, 7u, 3u, 1u);
	put_fill(&x, 20u, 0xEEu);
	CHECK_R(begin(&it, &x), KPNP_OK);
	CHECK_R(next(&it, &e), KPNP_OK);
	TEST_CHECK(e.path.len == 1u && e.file_size == 0u && e.flags == UINT64_MAX && e.hash.b[0] == 1u);
	CHECK_R(next(&it, &e), KPNP_OK);
	TEST_CHECK(e.path.len == 2u && e.file_size == UINT64_MAX && e.flags == 0x80u && e.hash.b[31] == 33u);
	CHECK_R(next(&it, &e), KPNP_OK);
	TEST_CHECK(e.path.len == 3u && e.file_size == 7u && e.flags == 1u && it.left == 0u);
	TEST_CHECK(it.rest.n == 20u);
	CHECK_R(next(&it, &e), KPNP_EMPTY);

	/* one entry cut at every byte: short before it is read while the count does not fit, short when it is read after */
	x.n = 0u;
	put_byte(&x, 1u);
	put_entry(&x, "abcdefgh", 8u, 300u, 0u, 1u);
	for (cut = 0u; cut < x.n; cut++) {
		body y;

		memcpy(y.b, x.b, cut);
		y.n = cut;
		if (cut < 1u + 35u) {
			CHECK_R(begin(&it, &y), KPNP_E_SHORT);
			continue;
		}
		CHECK_R(begin(&it, &y), KPNP_OK);
		CHECK_R(next(&it, &e), KPNP_E_SHORT);
	}

	/* an entry cut short, with a body long enough for the count: the walk does not move */
	x.n = 0u;
	put_byte(&x, 2u);
	put_entry(&x, "a", 1u, 1u, 0u, 0u);
	put_run(&x, "0123456789", 10u);
	put_fill(&x, 30u, 0u);
	CHECK_R(begin(&it, &x), KPNP_OK);
	CHECK_R(next(&it, &e), KPNP_OK);
	memset(&keep, 0x3C, sizeof keep);
	keep.size = (uint32_t)sizeof keep;
	e = keep;
	CHECK_R(kpnp_manifest_next(&it, &e), KPNP_E_SHORT);
	TEST_CHECK(memcmp(&e, &keep, sizeof e) == 0 && it.left == 1u);
	CHECK_R(kpnp_manifest_next(&it, &e), KPNP_E_SHORT);
}

static void fill_item(kpnp_manifest_item *e, const char *path, uint64_t size, uint64_t flags)
{
	memset(e, 0, sizeof *e);
	e->size = (uint32_t)sizeof *e;
	e->file_size = size;
	e->flags = flags;
	e->path.len = (uint8_t)strlen(path);
	memcpy(e->path.text, path, strlen(path));
	memset(e->hash.b, (int)size, sizeof e->hash.b);
}

/* The writer: entries strided by their own size, read back to the same values; a path the reader would refuse and a
   buffer too small are refused with nothing written. */
static void manifest_writer(void)
{
	kpnp_manifest_item items[3];
	kpnp_manifest_iter it;
	kpnp_manifest_item e;
	uint8_t out[BODY_MAX];
	size_t len = 99u;
	size_t room;
	body x;
	size_t i;

	fill_item(&items[0], "maps/a.bsp", 1u, 3u);
	fill_item(&items[1], "", 0u, 0u);
	fill_item(&items[2], "sound/b.wav", UINT64_MAX, UINT64_MAX);
	CHECK_R(kpnp_manifest_write(items, 3u, kpnp_mspan_of(out, sizeof out), &len), KPNP_OK);
	x.n = len;
	memcpy(x.b, out, len);
	CHECK_R(begin(&it, &x), KPNP_OK);
	for (i = 0u; i < 3u; i++) {
		CHECK_R(next(&it, &e), KPNP_OK);
		TEST_CHECK(e.path.len == items[i].path.len && e.file_size == items[i].file_size && e.flags == items[i].flags &&
		           memcmp(e.hash.b, items[i].hash.b, 32u) == 0 &&
		           memcmp(e.path.text, items[i].path.text, e.path.len) == 0);
	}
	CHECK_R(next(&it, &e), KPNP_EMPTY);
	for (room = 0u; room < len; room++) {
		size_t got = 99u;

		CHECK_R(kpnp_manifest_write(items, 3u, kpnp_mspan_of(out, room), &got), KPNP_E_BUFFER);
		TEST_CHECK(got == 0u);
	}
	CHECK_R(kpnp_manifest_write(NULL, 0u, kpnp_mspan_of(out, sizeof out), &len), KPNP_OK);
	TEST_CHECK(len == 1u && out[0] == 0u);

	items[1].path.len = 128u;
	CHECK_R(kpnp_manifest_write(items, 3u, kpnp_mspan_of(out, sizeof out), &len), KPNP_E_INVALID);
	items[1].path.len = 0u;
	items[2].path.text[2] = '\0';
	len = 99u;
	CHECK_R(kpnp_manifest_write(items, 3u, kpnp_mspan_of(out, sizeof out), &len), KPNP_E_INVALID);
	TEST_CHECK(len == 0u);
}

/* REQ-MANIFEST-008: the bodies of a level add up to at most max_manifest. */
static void manifest_tally(void)
{
	uint8_t bytes[100];
	uint64_t total = 0u;

	memset(bytes, 0, sizeof bytes);
	CHECK_R(kpnp_manifest_tally(&total, kpnp_span_of(bytes, 100u), 250u), KPNP_OK);
	CHECK_R(kpnp_manifest_tally(&total, kpnp_span_of(bytes, 100u), 250u), KPNP_OK);
	TEST_CHECK(total == 200u);
	CHECK_R(kpnp_manifest_tally(&total, kpnp_span_of(bytes, 50u), 250u), KPNP_OK);
	TEST_CHECK(total == 250u);
	CHECK_R(kpnp_manifest_tally(&total, kpnp_span_of(bytes, 1u), 250u), KPNP_E_LIMIT);
	TEST_CHECK(total == 250u);
	CHECK_R(kpnp_manifest_tally(&total, kpnp_span_of(NULL, 0u), 250u), KPNP_OK);
	total = 0u;
	CHECK_R(kpnp_manifest_tally(&total, kpnp_span_of(bytes, 100u), 99u), KPNP_E_LIMIT);
	TEST_CHECK(total == 0u);
	CHECK_R(kpnp_manifest_tally(&total, kpnp_span_of(bytes, 100u), 100u), KPNP_OK);
	total = 300u;
	CHECK_R(kpnp_manifest_tally(&total, kpnp_span_of(NULL, 0u), 250u), KPNP_E_LIMIT);
	total = UINT64_MAX - 5u;
	CHECK_R(kpnp_manifest_tally(&total, kpnp_span_of(bytes, 10u), UINT64_MAX), KPNP_E_LIMIT);
	TEST_CHECK(total == UINT64_MAX - 5u);
	total = 0u;
	CHECK_R(kpnp_manifest_tally(&total, kpnp_span_of(bytes, 10u), MAX_MANIFEST), KPNP_OK);
}

TEST_LIST = {
	{"a2_level_both_ways", a2_level_both_ways},
	{"serial_and_flags", serial_and_flags},
	{"tick_usec", tick_usec},
	{"player", player},
	{"max_entities_argument", max_entities_argument},
	{"game_directory", game_directory},
	{"map_name", map_name},
	{"open_empty_map_name", open_empty_map_name},
	{"title", title},
	{"movement_name", movement_name},
	{"open_bad_movement_name", open_bad_movement_name},
	{"move_id", move_id},
	{"shape", shape},
	{"level_writer", level_writer},
	{"a2_manifest_both_ways", a2_manifest_both_ways},
	{"manifest_count", manifest_count},
	{"manifest_path", manifest_path},
	{"open_empty_manifest_path", open_empty_manifest_path},
	{"manifest_entries", manifest_entries},
	{"manifest_writer", manifest_writer},
	{"manifest_tally", manifest_tally},
	{NULL, NULL},
};
