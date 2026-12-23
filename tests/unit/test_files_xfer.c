/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.files_xfer: a connection's one transfer of a file (sm/kpnp_files.h), white-box. The client's fetch in-band
   (FILEREQ read back with kpnp_filereq_read, FILEDATA bodies written by the test with kpnp_filedata_write or byte by
   byte), over HTTP with its source order, and resumed through the held part; the server's send judged against its
   table and the room it is given; the two joined over files of many sizes and rooms; and a level change
   (12.3-12.5). */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

static void setup(void);
#define TEST_INIT setup();
#include "acutest.h"
#include "base/kpnp_names.h"
#include "base/kpnp_sha256.h"
#include "kpnp/arena.h"
#include "kpnp/codec/decl.h"
#include "kpnp/codec/payload.h"
#include "kpnp_test_arena.h"
#include "kpnp_test_rand.h"
#include "sm/kpnp_files.h"

#define MEM_BYTES (1024u * 1024u)
#define CAP 65536u
#define FILE_MAX 100000u
#define MSG_MAX (KPNP_FILES_DATA_HEAD_MAX + KPNP_FILEDATA_MAX + 16u)
#define SERIAL 7u

static uint8_t g_mem[MEM_BYTES];
static kpnp_arena g_arena;
static uint8_t g_file[FILE_MAX];
static uint8_t g_other[FILE_MAX];
static uint8_t g_got[FILE_MAX];
static uint8_t g_msg[MSG_MAX];

static kpnp_level_serial ser(uint64_t v)
{
	return kpnp_level_serial_of(v);
}

static kpnp_entry_ix ix(uint32_t v)
{
	return kpnp_entry_ix_of(v);
}

static void gen(uint8_t *p, size_t n, uint64_t seed)
{
	kpnp_test_rand r = kpnp_test_rand_seed(seed);
	size_t i;

	for (i = 0u; i < n; i++) {
		p[i] = (uint8_t)kpnp_test_rand_next(&r);
	}
}

static void setup(void)
{
	kpnp_arena_config cfg = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_mem, sizeof g_mem), NULL);

	kpnp_test_arena_start(&g_arena);
	TEST_ASSERT(kpnp_arena_init(&g_arena, &cfg) == KPNP_OK);
	gen(g_file, sizeof g_file, UINT64_C(0x6B706E70));
	gen(g_other, sizeof g_other, UINT64_C(0x66696C65));
}

/* An entry whose file is the first size bytes of g_file. */
static kpnp_manifest_item mk(const char *path, uint64_t size, uint64_t flags)
{
	kpnp_manifest_item it;

	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	it.file_size = size;
	it.flags = flags;
	it.hash = kpnp_sha256_of(kpnp_span_of(g_file, size <= FILE_MAX ? (size_t)size : 0u));
	TEST_ASSERT(kpnp_manifest_path_parse(kpnp_span_of(path, strlen(path)), &it.path) == KPNP_OK);
	return it;
}

/* A client's table of items, taken from one MANIFEST body; every entry offered. */
static kpnp_files_table *client_of(const kpnp_manifest_item *items, size_t n)
{
	static uint8_t body[4096];
	kpnp_files_table *t = NULL;
	kpnp_entry_ix e;
	size_t len = 0u;

	TEST_ASSERT(kpnp_manifest_write(items, n, kpnp_mspan_of(body, sizeof body), &len) == KPNP_OK);
	TEST_ASSERT(kpnp_files_table_create(&g_arena, CAP, &t) == KPNP_OK);
	TEST_ASSERT(kpnp_files_table_take(t, &g_arena, kpnp_span_of(body, len)) == KPNP_OK);
	while (kpnp_files_offer_next(t, &e) == KPNP_OK) {
	}
	return t;
}

static kpnp_files_table *server_of(const kpnp_manifest_item *items, size_t n)
{
	kpnp_files_table *t = NULL;
	size_t i;

	TEST_ASSERT(kpnp_files_table_create(&g_arena, CAP, &t) == KPNP_OK);
	for (i = 0u; i < n; i++) {
		TEST_ASSERT(kpnp_files_table_add(t, &g_arena, &items[i]) == KPNP_OK);
	}
	return t;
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

static void queue(kpnp_files_table *t, uint32_t e, uint64_t from, uint32_t urls)
{
	TEST_ASSERT(kpnp_files_queue(t, ix(e), kpnp_file_off_of(from), urls) == KPNP_OK);
}

/* The next fetch, of entry e. */
static void next(kpnp_files_fetch *f, kpnp_files_table *t, uint32_t urls, uint32_t e)
{
	TEST_ASSERT(kpnp_files_fetch_next(f, t, ser(SERIAL), urls) == KPNP_OK);
	TEST_CHECK(f->entry.v == e);
}

/* A FILEDATA body, written with the codec's writer. */
static kpnp_span filedata(uint64_t serial, uint64_t entry, uint64_t off, uint64_t status, kpnp_span data)
{
	kpnp_filedata m;
	size_t len = 0u;

	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	m.serial = ser(serial);
	m.entry = entry;
	m.offset = kpnp_file_off_of(off);
	m.status = status;
	m.data = data;
	TEST_ASSERT(kpnp_filedata_write(&m, kpnp_mspan_of(g_msg, sizeof g_msg), &len) == KPNP_OK);
	return kpnp_span_of(g_msg, len);
}

/* A FILEDATA of status 0. */
static kpnp_span data_body(uint64_t serial, uint64_t entry, uint64_t off, kpnp_span data)
{
	return filedata(serial, entry, off, 0u, data);
}

/* A FILEDATA of status with no data. */
static kpnp_span status_body(uint64_t serial, uint64_t entry, uint64_t off, uint64_t status)
{
	return filedata(serial, entry, off, status, kpnp_span_of(NULL, 0u));
}

static kpnp_span file_at(uint64_t off, size_t n)
{
	return kpnp_span_of(g_file + off, n);
}

static kpnp_span other(size_t n)
{
	return kpnp_span_of(g_other, n);
}

/* The FILEREQ the fetch writes, read back: its serial and entry are the fetch's; its offset is returned. */
static uint64_t request(kpnp_files_fetch *f)
{
	uint8_t buf[KPNP_FILES_REQ_MAX];
	kpnp_filereq m;
	size_t len = 0u;

	TEST_ASSERT(kpnp_files_fetch_request(f, kpnp_mspan_of(buf, sizeof buf), &len) == KPNP_OK);
	TEST_CHECK(f->phase == (uint32_t)KPNP_FILES_IN_BAND);
	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	TEST_ASSERT(kpnp_filereq_read(kpnp_span_of(buf, len), &m) == KPNP_OK);
	TEST_CHECK(m.serial.v == f->serial.v);
	TEST_CHECK(m.entry == f->entry.v);
	return m.offset.v;
}

/* FILEDATA of status 0 with bytes off to off + n of src. */
static kpnp_result feed_from(kpnp_files_fetch *f, kpnp_files_table *t, const uint8_t *src, uint64_t off, size_t n)
{
	kpnp_files_piece got;

	return kpnp_files_fetch_data(f, t, data_body(f->serial.v, f->entry.v, off, kpnp_span_of(src + off, n)), &got);
}

/* Every byte from off to size, in pieces of KPNP_FILEDATA_MAX. */
static void feed_all(kpnp_files_fetch *f, kpnp_files_table *t, const uint8_t *src, uint64_t off, uint64_t size)
{
	while (off < size) {
		size_t n = size - off < KPNP_FILEDATA_MAX ? (size_t)(size - off) : KPNP_FILEDATA_MAX;

		TEST_ASSERT(feed_from(f, t, src, off, n) == KPNP_OK);
		off += n;
	}
}

/* Bytes the caller gives (HTTP, or the held part). */
static kpnp_result give(kpnp_files_fetch *f, kpnp_files_table *t, const uint8_t *src, uint64_t off, size_t n)
{
	kpnp_files_piece p;

	memset(&p, 0, sizeof p);
	p.serial = f->serial;
	p.entry = f->entry;
	p.offset = kpnp_file_off_of(off);
	p.data = kpnp_span_of(src + off, n);
	return kpnp_files_fetch_bytes(f, t, &p);
}

/* ---- the client's fetch ---- */

/* 12.3: FILEREQ from 0, FILEDATA pieces in order, DONE. */
static void fetch_in_band_whole(void)
{
	kpnp_manifest_item it = mk("maps/a.bsp", 40000u, KPNP_MANIFEST_IN_BAND);
	kpnp_files_table *t = client_of(&it, 1u);
	kpnp_files_fetch f;
	kpnp_files_piece got;

	kpnp_files_fetch_reset(&f);
	queue(t, 0u, 0u, 0u);
	next(&f, t, 0u, 0u);
	TEST_CHECK(f.phase == (uint32_t)KPNP_FILES_REQUEST);
	TEST_CHECK(state_of(t, 0u) == KPNP_FILES_ACTIVE);
	TEST_CHECK(request(&f) == 0u);
	TEST_ASSERT(kpnp_files_fetch_data(&f, t, data_body(SERIAL, 0u, 0u, file_at(0u, 16384u)), &got) == KPNP_OK);
	TEST_CHECK(got.offset.v == 0u && got.data.n == 16384u && got.entry.v == 0u && got.serial.v == SERIAL);
	TEST_CHECK(memcmp(got.data.p, g_file, 16384u) == 0);
	feed_all(&f, t, g_file, 16384u, 40000u);
	TEST_CHECK(f.phase == (uint32_t)KPNP_FILES_ENDED);
	TEST_CHECK(state_of(t, 0u) == KPNP_FILES_DONE);
	TEST_CHECK(kpnp_files_fetch_next(&f, t, ser(SERIAL), 0u) == KPNP_EMPTY);
	TEST_CHECK(f.phase == (uint32_t)KPNP_FILES_IDLE);
}

/* 12.5: every byte came and the SHA-256 differs: FAILED (HASH). */
static void fetch_hash_mismatch(void)
{
	kpnp_manifest_item it = mk("maps/a.bsp", 20000u, KPNP_MANIFEST_IN_BAND);
	kpnp_files_table *t;
	kpnp_files_fetch f;

	it.hash.b[0] ^= 1u;
	t = client_of(&it, 1u);
	kpnp_files_fetch_reset(&f);
	queue(t, 0u, 0u, 0u);
	next(&f, t, 0u, 0u);
	TEST_CHECK(request(&f) == 0u);
	feed_all(&f, t, g_file, 0u, 20000u);
	TEST_CHECK(f.phase == (uint32_t)KPNP_FILES_ENDED);
	TEST_CHECK(state_of(t, 0u) == KPNP_FILES_FAILED);
	TEST_CHECK(cause_of(t, 0u) == KPNP_FILES_CAUSE_HASH);
}

/* 12.3, REQ-FETCH-002: a FILEDATA of another serial, entry or offset, and the tail of the request before the
   newest, are ignored: the fetch is as it was, and the file is still DONE at the end. */
static void fetch_ignores_tails(void)
{
	kpnp_manifest_item it[2] = {mk("maps/a.bsp", 30000u, KPNP_MANIFEST_IN_BAND),
		mk("maps/b.bsp", 30000u, KPNP_MANIFEST_IN_BAND)};
	kpnp_files_table *t = client_of(it, 2u);
	kpnp_files_fetch f;
	kpnp_files_fetch before;
	kpnp_files_piece got;

	kpnp_files_fetch_reset(&f);
	queue(t, 0u, 0u, 0u);
	queue(t, 1u, 0u, 0u);
	next(&f, t, 0u, 0u);
	TEST_ASSERT(request(&f) == 0u);
	TEST_ASSERT(kpnp_files_fetch_data(&f, t, status_body(SERIAL, 0u, 0u, 1u), &got) == KPNP_OK);
	TEST_ASSERT(cause_of(t, 0u) == KPNP_FILES_CAUSE_STATUS);
	next(&f, t, 0u, 1u);
	TEST_ASSERT(request(&f) == 0u);
	TEST_ASSERT(feed_from(&f, t, g_file, 0u, 1000u) == KPNP_OK);
	before = f;
	TEST_CHECK(kpnp_files_fetch_data(&f, t, data_body(SERIAL + 1u, 1u, 1000u, other(10u)), &got) ==
		KPNP_DISCARDED);
	TEST_CHECK(kpnp_files_fetch_data(&f, t, data_body(SERIAL - 1u, 1u, 1000u, other(10u)), &got) ==
		KPNP_DISCARDED);
	TEST_CHECK(kpnp_files_fetch_data(&f, t, data_body(SERIAL, 0u, 1000u, other(10u)), &got) ==
		KPNP_DISCARDED);
	TEST_CHECK(kpnp_files_fetch_data(&f, t, data_body(SERIAL, 1u, 0u, other(10u)), &got) == KPNP_DISCARDED);
	TEST_CHECK(kpnp_files_fetch_data(&f, t, data_body(SERIAL, 1u, 1001u, other(10u)), &got) ==
		KPNP_DISCARDED);
	TEST_CHECK(kpnp_files_fetch_data(&f, t, data_body(SERIAL, 0u, 0u, other(10u)), &got) == KPNP_DISCARDED);
	TEST_CHECK(kpnp_files_fetch_data(&f, t, status_body(SERIAL, 1u, 999u, 1u), &got) == KPNP_DISCARDED);
	TEST_CHECK(memcmp(&f, &before, sizeof f) == 0);
	TEST_CHECK(state_of(t, 1u) == KPNP_FILES_ACTIVE);
	feed_all(&f, t, g_file, 1000u, 30000u);
	TEST_CHECK(state_of(t, 1u) == KPNP_FILES_DONE);
}

/* 12.3, REQ-FETCH-004: a status other than 0 ends the transfer; an unknown status is read as 1. */
static void fetch_status_ends(void)
{
	kpnp_manifest_item it[2] = {mk("maps/a.bsp", 100u, KPNP_MANIFEST_IN_BAND),
		mk("maps/b.bsp", 100u, KPNP_MANIFEST_IN_BAND)};
	kpnp_files_table *t = client_of(it, 2u);
	kpnp_files_fetch f;
	kpnp_files_piece got;
	uint32_t e;

	kpnp_files_fetch_reset(&f);
	queue(t, 0u, 0u, 0u);
	queue(t, 1u, 0u, 0u);
	for (e = 0u; e < 2u; e++) {
		next(&f, t, 0u, e);
		TEST_ASSERT(request(&f) == 0u);
		TEST_CHECK(kpnp_files_fetch_data(&f, t, status_body(SERIAL, e, 0u, e == 0u ? 1u : 7u), &got) ==
			KPNP_OK);
		TEST_CHECK(got.data.n == 0u);
		TEST_CHECK(f.phase == (uint32_t)KPNP_FILES_ENDED);
		TEST_CHECK(state_of(t, e) == KPNP_FILES_FAILED);
		TEST_CHECK(cause_of(t, e) == KPNP_FILES_CAUSE_STATUS);
	}
}

/* 12.3, REQ-FETCH-005: status 0 with no data is valid and changes nothing. */
static void fetch_empty_data(void)
{
	kpnp_manifest_item it = mk("maps/a.bsp", 100u, KPNP_MANIFEST_IN_BAND);
	kpnp_files_table *t = client_of(&it, 1u);
	kpnp_files_fetch f;
	kpnp_files_fetch before;
	kpnp_files_piece got;

	kpnp_files_fetch_reset(&f);
	queue(t, 0u, 0u, 0u);
	next(&f, t, 0u, 0u);
	TEST_ASSERT(request(&f) == 0u);
	TEST_ASSERT(feed_from(&f, t, g_file, 0u, 10u) == KPNP_OK);
	before = f;
	TEST_CHECK(kpnp_files_fetch_data(&f, t, data_body(SERIAL, 0u, 10u, kpnp_span_of(NULL, 0u)), &got) == KPNP_OK);
	TEST_CHECK(got.data.n == 0u && got.offset.v == 10u);
	TEST_CHECK(memcmp(&f, &before, sizeof f) == 0);
	TEST_CHECK(state_of(t, 0u) == KPNP_FILES_ACTIVE);
	feed_all(&f, t, g_file, 10u, 100u);
	TEST_CHECK(state_of(t, 0u) == KPNP_FILES_DONE);
}

/* A FILEDATA body of serial, entry 0 and offset 0, status 0, with n bytes of data (past what the writer allows). */
static kpnp_span long_body(uint64_t serial, size_t n)
{
	TEST_ASSERT(n + 4u <= sizeof g_msg);
	g_msg[0] = (uint8_t)serial;
	g_msg[1] = 0u;
	g_msg[2] = 0u;
	g_msg[3] = 0u;
	memcpy(g_msg + 4u, g_file, n);
	return kpnp_span_of(g_msg, n + 4u);
}

/* 12.3, REQ-FETCH-008: more than 16384 bytes of data is a protocol error, whatever the serial; nothing changes. */
static void fetch_data_over_max(void)
{
	kpnp_manifest_item it = mk("maps/a.bsp", 50000u, KPNP_MANIFEST_IN_BAND);
	kpnp_files_table *t = client_of(&it, 1u);
	kpnp_files_fetch f;
	kpnp_files_fetch before;
	kpnp_files_piece got;

	kpnp_files_fetch_reset(&f);
	queue(t, 0u, 0u, 0u);
	next(&f, t, 0u, 0u);
	TEST_ASSERT(request(&f) == 0u);
	before = f;
	TEST_CHECK(kpnp_files_fetch_data(&f, t, long_body(SERIAL, 16385u), &got) == KPNP_E_PROTOCOL);
	TEST_CHECK(kpnp_files_fetch_data(&f, t, long_body(SERIAL + 1u, 16385u), &got) == KPNP_E_PROTOCOL);
	TEST_CHECK(memcmp(&f, &before, sizeof f) == 0);
	TEST_CHECK(kpnp_files_fetch_data(&f, t, long_body(SERIAL, 16384u), &got) == KPNP_OK);
	TEST_CHECK(f.next.v == 16384u);
}

/* 12.3: a FILEDATA cut short is a protocol error even with another serial. */
static void fetch_malformed_stale(void)
{
	static const uint8_t cut[] = {SERIAL + 1u, 0x00u, 0x80u};
	static const uint8_t overlong[] = {SERIAL + 1u, 0x80u, 0x00u, 0x00u, 0x00u};
	kpnp_manifest_item it = mk("maps/a.bsp", 100u, KPNP_MANIFEST_IN_BAND);
	kpnp_files_table *t = client_of(&it, 1u);
	kpnp_files_fetch f;
	kpnp_files_piece got;

	kpnp_files_fetch_reset(&f);
	queue(t, 0u, 0u, 0u);
	next(&f, t, 0u, 0u);
	TEST_ASSERT(request(&f) == 0u);
	TEST_CHECK(kpnp_files_fetch_data(&f, t, kpnp_span_of(cut, sizeof cut), &got) == KPNP_E_PROTOCOL);
	TEST_CHECK(kpnp_files_fetch_data(&f, t, kpnp_span_of(overlong, sizeof overlong), &got) == KPNP_E_PROTOCOL);
	TEST_CHECK(kpnp_files_fetch_data(&f, t, kpnp_span_of(cut, 1u), &got) == KPNP_E_PROTOCOL);
	TEST_CHECK(state_of(t, 0u) == KPNP_FILES_ACTIVE);
}

/* 12.3, 12.5: data that would pass the entry's size fails the fetch (PAST_SIZE), with none of it taken. */
static void fetch_past_size(void)
{
	kpnp_manifest_item it[2] = {mk("maps/a.bsp", 10u, KPNP_MANIFEST_IN_BAND),
		mk("maps/b.bsp", 10u, KPNP_MANIFEST_IN_BAND)};
	kpnp_files_table *t = client_of(it, 2u);
	kpnp_files_fetch f;
	kpnp_files_piece got;

	kpnp_files_fetch_reset(&f);
	queue(t, 0u, 0u, 0u);
	queue(t, 1u, 0u, 0u);
	next(&f, t, 0u, 0u);
	TEST_ASSERT(request(&f) == 0u);
	TEST_CHECK(kpnp_files_fetch_data(&f, t, data_body(SERIAL, 0u, 0u, file_at(0u, 11u)), &got) == KPNP_OK);
	TEST_CHECK(got.data.n == 0u);
	TEST_CHECK(f.next.v == 0u);
	TEST_CHECK(cause_of(t, 0u) == KPNP_FILES_CAUSE_PAST_SIZE);
	next(&f, t, 0u, 1u);
	TEST_ASSERT(request(&f) == 0u);
	TEST_ASSERT(feed_from(&f, t, g_file, 0u, 5u) == KPNP_OK);
	TEST_CHECK(kpnp_files_fetch_data(&f, t, data_body(SERIAL, 1u, 5u, file_at(5u, 6u)), &got) == KPNP_OK);
	TEST_CHECK(got.data.n == 0u);
	TEST_CHECK(f.phase == (uint32_t)KPNP_FILES_ENDED);
	TEST_CHECK(cause_of(t, 1u) == KPNP_FILES_CAUSE_PAST_SIZE);
}

/* 12.3: an entry of size 0 is never requested: DONE for the hash of no bytes, FAILED (HASH) for another. */
static void fetch_zero_size(void)
{
	kpnp_manifest_item it[2] = {mk("maps/a.bsp", 0u, KPNP_MANIFEST_IN_BAND),
		mk("maps/b.bsp", 0u, KPNP_MANIFEST_IN_BAND)};
	kpnp_files_table *t;
	kpnp_files_fetch f;
	uint8_t buf[KPNP_FILES_REQ_MAX];
	size_t len = 0u;

	it[1].hash.b[5] ^= 0x40u;
	t = client_of(it, 2u);
	kpnp_files_fetch_reset(&f);
	queue(t, 0u, 0u, 1u);
	queue(t, 1u, 0u, 0u);
	next(&f, t, 1u, 0u);
	TEST_CHECK(f.phase == (uint32_t)KPNP_FILES_ENDED);
	TEST_CHECK(kpnp_files_fetch_request(&f, kpnp_mspan_of(buf, sizeof buf), &len) == KPNP_E_STATE);
	TEST_CHECK(state_of(t, 0u) == KPNP_FILES_DONE);
	next(&f, t, 0u, 1u);
	TEST_CHECK(f.phase == (uint32_t)KPNP_FILES_ENDED);
	TEST_CHECK(cause_of(t, 1u) == KPNP_FILES_CAUSE_HASH);
}

/* 12.3: entries are fetched one at a time, in the order they were queued. */
static void fetch_fifo_order(void)
{
	kpnp_manifest_item it[3] = {mk("a", 0u, 2u), mk("b", 0u, 2u), mk("c", 0u, 2u)};
	kpnp_files_table *t = client_of(it, 3u);
	kpnp_files_fetch f;

	kpnp_files_fetch_reset(&f);
	queue(t, 2u, 0u, 0u);
	queue(t, 0u, 0u, 0u);
	queue(t, 1u, 0u, 0u);
	next(&f, t, 0u, 2u);
	next(&f, t, 0u, 0u);
	next(&f, t, 0u, 1u);
	TEST_CHECK(kpnp_files_fetch_next(&f, t, ser(SERIAL), 0u) == KPNP_EMPTY);
	TEST_CHECK(kpnp_files_fetch_next(&f, NULL, ser(SERIAL), 0u) == KPNP_EMPTY);
	TEST_CHECK(kpnp_files_fetch_next(&f, t, ser(SERIAL), 5u) == KPNP_E_INVALID);
}

/* 12.3, 12.4: an entry without IN_BAND queued when there were base URLs, taken when there are none: NO_SOURCE. A
   fetch in progress refuses another. */
static void fetch_no_source_at_next(void)
{
	kpnp_manifest_item it[2] = {mk("maps/a.bsp", 10u, 0u), mk("maps/b.bsp", 10u, 0u)};
	kpnp_files_table *t = client_of(it, 2u);
	kpnp_files_fetch f;

	kpnp_files_fetch_reset(&f);
	queue(t, 0u, 0u, 1u);
	queue(t, 1u, 0u, 1u);
	next(&f, t, 0u, 0u);
	TEST_CHECK(f.phase == (uint32_t)KPNP_FILES_ENDED);
	TEST_CHECK(cause_of(t, 0u) == KPNP_FILES_CAUSE_NO_SOURCE);
	next(&f, t, 1u, 1u);
	TEST_CHECK(f.phase == (uint32_t)KPNP_FILES_HTTP);
	TEST_CHECK(kpnp_files_fetch_next(&f, t, ser(SERIAL), 1u) == KPNP_E_STATE);
}

/* 12.4, REQ-HTTP-007: the web host is not trusted: bytes past the size end that source; a right length with a
   wrong hash, and a short response, are not DONE; the next source follows, in-band last; the right file is DONE. */
static void fetch_http_checks(void)
{
	kpnp_manifest_item it[3] = {mk("maps/a.bsp", 1000u, KPNP_MANIFEST_IN_BAND), mk("maps/b.bsp", 1000u, 0u),
		mk("maps/c.bsp", 1000u, 0u)};
	kpnp_files_table *t = client_of(it, 3u);
	kpnp_files_fetch f;

	kpnp_files_fetch_reset(&f);
	queue(t, 0u, 0u, 2u);
	queue(t, 1u, 0u, 2u);
	queue(t, 2u, 0u, 2u);
	next(&f, t, 2u, 0u);
	TEST_CHECK(f.phase == (uint32_t)KPNP_FILES_HTTP && f.url == 0u);
	TEST_CHECK(give(&f, t, g_file, 0u, 1001u) == KPNP_DISCARDED);
	TEST_CHECK(f.phase == (uint32_t)KPNP_FILES_HTTP && f.url == 1u && f.next.v == 0u);
	TEST_CHECK(give(&f, t, g_other, 0u, 1000u) == KPNP_OK);
	TEST_CHECK(kpnp_files_fetch_http_done(&f, t, ser(SERIAL), ix(0u)) == KPNP_OK);
	TEST_CHECK(f.phase == (uint32_t)KPNP_FILES_REQUEST);
	TEST_CHECK(state_of(t, 0u) == KPNP_FILES_ACTIVE);
	TEST_CHECK(give(&f, t, g_file, 0u, 10u) == KPNP_E_STATE);
	TEST_CHECK(request(&f) == 0u);
	feed_all(&f, t, g_file, 0u, 1000u);
	TEST_CHECK(state_of(t, 0u) == KPNP_FILES_DONE);
	next(&f, t, 2u, 1u);
	TEST_CHECK(give(&f, t, g_file, 0u, 999u) == KPNP_OK);
	TEST_CHECK(give(&f, t, g_file, 0u, 1u) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_files_fetch_http_done(&f, t, ser(SERIAL + 1u), ix(1u)) == KPNP_E_STATE);
	TEST_CHECK(kpnp_files_fetch_http_done(&f, t, ser(SERIAL), ix(1u)) == KPNP_OK);
	TEST_CHECK(f.phase == (uint32_t)KPNP_FILES_HTTP && f.url == 1u);
	TEST_CHECK(state_of(t, 1u) == KPNP_FILES_ACTIVE);
	TEST_CHECK(give(&f, t, g_file, 0u, 600u) == KPNP_OK);
	TEST_CHECK(give(&f, t, g_file, 600u, 400u) == KPNP_OK);
	TEST_CHECK(kpnp_files_fetch_http_done(&f, t, ser(SERIAL), ix(1u)) == KPNP_OK);
	TEST_CHECK(state_of(t, 1u) == KPNP_FILES_DONE);
	next(&f, t, 2u, 2u);
	TEST_CHECK(kpnp_files_fetch_http_fail(&f, t, ser(SERIAL), ix(2u)) == KPNP_OK);
	TEST_CHECK(give(&f, t, g_other, 0u, 1000u) == KPNP_OK);
	TEST_CHECK(kpnp_files_fetch_http_done(&f, t, ser(SERIAL), ix(2u)) == KPNP_OK);
	TEST_CHECK(f.phase == (uint32_t)KPNP_FILES_ENDED);
	TEST_CHECK(cause_of(t, 2u) == KPNP_FILES_CAUSE_SOURCES);
	TEST_CHECK(kpnp_files_fetch_http_fail(&f, t, ser(SERIAL), ix(2u)) == KPNP_E_STATE);
}

/* 12.3, 12.5: a resume hashes the held part first: PREFIX, then REQUEST from from, then DONE; from equal to the
   size ends with the last held byte; a wrong held part fails (HASH); a held part the caller cannot give drops the
   resume; held bytes past from are refused. */
static void fetch_resume(void)
{
	kpnp_manifest_item it[4] = {mk("a", 40000u, 2u), mk("b", 40000u, 2u), mk("c", 40000u, 2u), mk("d", 40000u, 2u)};
	kpnp_files_table *t = client_of(it, 4u);
	kpnp_files_fetch f;
	uint8_t buf[KPNP_FILES_REQ_MAX];
	size_t len = 0u;

	kpnp_files_fetch_reset(&f);
	queue(t, 0u, 20000u, 2u);
	queue(t, 1u, 40000u, 0u);
	queue(t, 2u, 20000u, 0u);
	queue(t, 3u, 20000u, 0u);
	next(&f, t, 2u, 0u);
	TEST_CHECK(f.phase == (uint32_t)KPNP_FILES_PREFIX && f.from.v == 20000u);
	TEST_CHECK(give(&f, t, g_file, 0u, 10000u) == KPNP_OK);
	TEST_CHECK(give(&f, t, g_file, 10000u, 10001u) == KPNP_E_INVALID);
	TEST_CHECK(give(&f, t, g_file, 10000u, 10000u) == KPNP_OK);
	TEST_CHECK(request(&f) == 20000u);
	feed_all(&f, t, g_file, 20000u, 40000u);
	TEST_CHECK(state_of(t, 0u) == KPNP_FILES_DONE);
	next(&f, t, 0u, 1u);
	TEST_CHECK(give(&f, t, g_file, 0u, 39999u) == KPNP_OK);
	TEST_CHECK(f.phase == (uint32_t)KPNP_FILES_PREFIX);
	TEST_CHECK(give(&f, t, g_file, 39999u, 1u) == KPNP_OK);
	TEST_CHECK(f.phase == (uint32_t)KPNP_FILES_ENDED);
	TEST_CHECK(kpnp_files_fetch_request(&f, kpnp_mspan_of(buf, sizeof buf), &len) == KPNP_E_STATE);
	TEST_CHECK(state_of(t, 1u) == KPNP_FILES_DONE);
	next(&f, t, 0u, 2u);
	TEST_CHECK(give(&f, t, g_other, 0u, 20000u) == KPNP_OK);
	TEST_CHECK(request(&f) == 20000u);
	feed_all(&f, t, g_file, 20000u, 40000u);
	TEST_CHECK(f.phase == (uint32_t)KPNP_FILES_ENDED);
	TEST_CHECK(cause_of(t, 2u) == KPNP_FILES_CAUSE_HASH);
	TEST_CHECK(kpnp_files_fetch_next(&f, t, ser(SERIAL), 0u) == KPNP_OK);
	TEST_CHECK(give(&f, t, g_file, 0u, 100u) == KPNP_OK);
	TEST_CHECK(kpnp_files_fetch_http_fail(&f, t, ser(SERIAL), ix(3u)) == KPNP_OK);
	TEST_CHECK(f.phase == (uint32_t)KPNP_FILES_REQUEST && f.next.v == 0u);
	TEST_CHECK(request(&f) == 0u);
	feed_all(&f, t, g_file, 0u, 40000u);
	TEST_CHECK(state_of(t, 3u) == KPNP_FILES_DONE);
}

/* 12.3, 12.5: from equal to the size with a wrong held part: FAILED (HASH) at the last held byte, with no
   FILEREQ. */
static void fetch_resume_whole_wrong(void)
{
	kpnp_manifest_item it = mk("maps/a.bsp", 1000u, KPNP_MANIFEST_IN_BAND);
	kpnp_files_table *t = client_of(&it, 1u);
	kpnp_files_fetch f;
	uint8_t buf[KPNP_FILES_REQ_MAX];
	size_t len = 0u;

	kpnp_files_fetch_reset(&f);
	queue(t, 0u, 1000u, 0u);
	next(&f, t, 0u, 0u);
	TEST_CHECK(f.phase == (uint32_t)KPNP_FILES_PREFIX);
	TEST_CHECK(give(&f, t, g_other, 0u, 999u) == KPNP_OK);
	TEST_CHECK(state_of(t, 0u) == KPNP_FILES_ACTIVE);
	TEST_CHECK(give(&f, t, g_other, 999u, 1u) == KPNP_OK);
	TEST_CHECK(f.phase == (uint32_t)KPNP_FILES_ENDED);
	TEST_CHECK(cause_of(t, 0u) == KPNP_FILES_CAUSE_HASH);
	TEST_CHECK(kpnp_files_fetch_request(&f, kpnp_mspan_of(buf, sizeof buf), &len) == KPNP_E_STATE);
}

/* 12.4: only an in-band fetch resumes: an entry without IN_BAND queued with from above 0 is fetched over HTTP
   from offset 0. */
static void fetch_resume_needs_in_band(void)
{
	kpnp_manifest_item it = mk("maps/a.bsp", 1000u, 0u);
	kpnp_files_table *t = client_of(&it, 1u);
	kpnp_files_fetch f;

	kpnp_files_fetch_reset(&f);
	queue(t, 0u, 500u, 1u);
	next(&f, t, 1u, 0u);
	TEST_CHECK(f.phase == (uint32_t)KPNP_FILES_HTTP && f.url == 0u);
	TEST_CHECK(f.from.v == 0u && f.next.v == 0u);
	TEST_CHECK(give(&f, t, g_file, 0u, 1000u) == KPNP_OK);
	TEST_CHECK(kpnp_files_fetch_http_done(&f, t, ser(SERIAL), ix(0u)) == KPNP_OK);
	TEST_CHECK(state_of(t, 0u) == KPNP_FILES_DONE);
}

/* 12.4: bytes past the size on the last base URL of an entry without IN_BAND: KPNP_DISCARDED, and no source is
   left (SOURCES). */
static void fetch_http_past_size_last(void)
{
	kpnp_manifest_item it = mk("maps/a.bsp", 1000u, 0u);
	kpnp_files_table *t = client_of(&it, 1u);
	kpnp_files_fetch f;

	kpnp_files_fetch_reset(&f);
	queue(t, 0u, 0u, 2u);
	next(&f, t, 2u, 0u);
	TEST_CHECK(kpnp_files_fetch_http_fail(&f, t, ser(SERIAL), ix(0u)) == KPNP_OK);
	TEST_CHECK(f.phase == (uint32_t)KPNP_FILES_HTTP && f.url == 1u);
	TEST_CHECK(give(&f, t, g_file, 0u, 600u) == KPNP_OK);
	TEST_CHECK(give(&f, t, g_file, 600u, 401u) == KPNP_DISCARDED);
	TEST_CHECK(f.phase == (uint32_t)KPNP_FILES_ENDED);
	TEST_CHECK(state_of(t, 0u) == KPNP_FILES_FAILED);
	TEST_CHECK(cause_of(t, 0u) == KPNP_FILES_CAUSE_SOURCES);
}

/* 12.3: offsets are 64-bit on every build: a FILEDATA at 2^64-2 with 2 bytes passes the size 2^64-1 without a
   wrap. */
static void fetch_offsets_near_the_top(void)
{
	kpnp_manifest_item it = mk("maps/a.bsp", UINT64_MAX, KPNP_MANIFEST_IN_BAND);
	kpnp_files_table *t = client_of(&it, 1u);
	kpnp_files_fetch f;
	kpnp_files_piece got;

	kpnp_files_fetch_reset(&f);
	queue(t, 0u, 0u, 0u);
	next(&f, t, 0u, 0u);
	TEST_CHECK(f.end.v == UINT64_MAX);
	TEST_ASSERT(request(&f) == 0u);
	f.next = kpnp_file_off_of(UINT64_MAX - 1u); /* as if 2^64-2 bytes had come */
	TEST_CHECK(kpnp_files_fetch_data(&f, t, data_body(SERIAL, 0u, UINT64_MAX - 1u, file_at(0u, 2u)), &got) ==
		KPNP_OK);
	TEST_CHECK(got.data.n == 0u);
	TEST_CHECK(cause_of(t, 0u) == KPNP_FILES_CAUSE_PAST_SIZE);
}

/* ---- the server's send ---- */

/* A FILEREQ body. */
static kpnp_span req_body(uint64_t serial, uint64_t entry, uint64_t off)
{
	static uint8_t buf[KPNP_FILES_REQ_MAX];
	kpnp_filereq m;
	size_t len = 0u;

	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	m.serial = ser(serial);
	m.entry = entry;
	m.offset = kpnp_file_off_of(off);
	TEST_ASSERT(kpnp_filereq_write(&m, kpnp_mspan_of(buf, sizeof buf), &len) == KPNP_OK);
	return kpnp_span_of(buf, len);
}

/* The FILEDATA a send wrote, read back. */
static kpnp_filedata read_data(size_t len)
{
	kpnp_filedata m;

	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	TEST_ASSERT(kpnp_filedata_read(kpnp_span_of(g_msg, len), &m) == KPNP_OK);
	return m;
}

static kpnp_files_piece piece(uint64_t serial, uint32_t e, uint64_t off, size_t n)
{
	kpnp_files_piece p;

	memset(&p, 0, sizeof p);
	p.serial = ser(serial);
	p.entry = ix(e);
	p.offset = kpnp_file_off_of(off);
	p.data = kpnp_span_of(g_file + off, n);
	return p;
}

/* A server of level 2 with two entries: 0 in-band of 1000 bytes, 1 not in-band of 50000. */
static kpnp_files_table *server_two(void)
{
	kpnp_manifest_item it[2] = {mk("maps/a.bsp", 1000u, KPNP_MANIFEST_IN_BAND), mk("maps/b.bsp", 50000u, 0u)};

	return server_of(it, 2u);
}

/* 12.3, REQ-FETCH-001: a FILEREQ of another level is ignored, even for an entry past the count. */
static void send_ignores_other_serial(void)
{
	kpnp_files_table *t = server_two();
	kpnp_files_send s;
	kpnp_files_send before;

	kpnp_files_send_reset(&s);
	TEST_ASSERT(kpnp_files_send_request(&s, t, ser(2u), req_body(2u, 0u, 0u)) == KPNP_OK);
	TEST_CHECK(s.phase == (uint32_t)KPNP_FILES_SEND_ACTIVE);
	before = s;
	TEST_CHECK(kpnp_files_send_request(&s, t, ser(2u), req_body(1u, 0u, 10u)) == KPNP_DISCARDED);
	TEST_CHECK(kpnp_files_send_request(&s, t, ser(2u), req_body(1u, 99u, 0u)) == KPNP_DISCARDED);
	TEST_CHECK(memcmp(&s, &before, sizeof s) == 0);
}

/* 12.3, REQ-FETCH-001: no level has been sent to the connection (the serial given is none): a well-formed FILEREQ
   of serial 0 is discarded, with a table and without, for an entry in the manifest and one past it, and a transfer
   already begun is not touched. A body that does not read is still a protocol error. */
static void send_none_serial(void)
{
	kpnp_files_table *t = server_two();
	kpnp_files_send s;
	kpnp_files_send before;
	static const uint8_t cut[] = {0u, 0u};

	kpnp_files_send_reset(&s);
	before = s;
	TEST_CHECK(kpnp_files_send_request(&s, t, ser(0u), req_body(0u, 0u, 0u)) == KPNP_DISCARDED);
	TEST_CHECK(kpnp_files_send_request(&s, t, ser(0u), req_body(0u, 2u, 0u)) == KPNP_DISCARDED);
	TEST_CHECK(kpnp_files_send_request(&s, t, ser(0u), req_body(0u, 0u, UINT64_MAX)) == KPNP_DISCARDED);
	TEST_CHECK(kpnp_files_send_request(&s, NULL, ser(0u), req_body(0u, 0u, 0u)) == KPNP_DISCARDED);
	TEST_CHECK(kpnp_files_send_request(&s, t, ser(0u), req_body(2u, 0u, 0u)) == KPNP_DISCARDED);
	TEST_CHECK(memcmp(&s, &before, sizeof s) == 0);
	TEST_CHECK(kpnp_files_send_request(&s, t, ser(0u), kpnp_span_of(cut, sizeof cut)) == KPNP_E_PROTOCOL);
	TEST_CHECK(memcmp(&s, &before, sizeof s) == 0);
	TEST_ASSERT(kpnp_files_send_request(&s, t, ser(2u), req_body(2u, 0u, 0u)) == KPNP_OK);
	before = s;
	TEST_CHECK(kpnp_files_send_request(&s, t, ser(0u), req_body(0u, 0u, 0u)) == KPNP_DISCARDED);
	TEST_CHECK(memcmp(&s, &before, sizeof s) == 0);
}

/* 12.3, REQ-FETCH-006, REQ-FETCH-007: an entry not in the manifest, or an offset past the entry's size, is a
   protocol error and changes nothing; an offset equal to the size asks for nothing. */
static void send_judges_request(void)
{
	kpnp_files_table *t = server_two();
	kpnp_files_send s;
	kpnp_files_send before;

	kpnp_files_send_reset(&s);
	TEST_ASSERT(kpnp_files_send_request(&s, t, ser(2u), req_body(2u, 0u, 100u)) == KPNP_OK);
	before = s;
	TEST_CHECK(kpnp_files_send_request(&s, t, ser(2u), req_body(2u, 2u, 0u)) == KPNP_E_PROTOCOL);
	TEST_CHECK(kpnp_files_send_request(&s, t, ser(2u), req_body(2u, UINT64_C(1) << 32, 0u)) == KPNP_E_PROTOCOL);
	TEST_CHECK(kpnp_files_send_request(&s, t, ser(2u), req_body(2u, UINT64_MAX, 0u)) == KPNP_E_PROTOCOL);
	TEST_CHECK(kpnp_files_send_request(&s, t, ser(2u), req_body(2u, 0u, 1001u)) == KPNP_E_PROTOCOL);
	TEST_CHECK(memcmp(&s, &before, sizeof s) == 0);
	TEST_CHECK(kpnp_files_send_request(&s, t, ser(2u), req_body(2u, 0u, 1000u)) == KPNP_OK);
	TEST_CHECK(s.phase == (uint32_t)KPNP_FILES_SEND_IDLE);
	TEST_CHECK(kpnp_files_send_request(&s, t, ser(2u), req_body(2u, 1u, 50000u)) == KPNP_OK);
	TEST_CHECK(s.phase == (uint32_t)KPNP_FILES_SEND_IDLE);
}

/* 12.3: a FILEREQ cut short is a protocol error even with another serial. */
static void send_malformed_stale(void)
{
	static const uint8_t cut[] = {0x01u, 0x00u};
	static const uint8_t overlong[] = {0x01u, 0x80u, 0x00u, 0x00u};
	kpnp_files_table *t = server_two();
	kpnp_files_send s;

	kpnp_files_send_reset(&s);
	TEST_CHECK(kpnp_files_send_request(&s, t, ser(2u), kpnp_span_of(cut, sizeof cut)) == KPNP_E_PROTOCOL);
	TEST_CHECK(kpnp_files_send_request(&s, t, ser(2u), kpnp_span_of(overlong, sizeof overlong)) ==
		KPNP_E_PROTOCOL);
	TEST_CHECK(s.phase == (uint32_t)KPNP_FILES_SEND_IDLE);
}

/* 12.3: an entry without IN_BAND is answered with status 1 at the request's offset, with no data. */
static void send_refuses_not_in_band(void)
{
	kpnp_files_table *t = server_two();
	kpnp_files_send s;
	kpnp_filedata m;
	size_t len = 0u;

	kpnp_files_send_reset(&s);
	TEST_CHECK(kpnp_files_send_refusal(&s, kpnp_mspan_of(g_msg, sizeof g_msg), &len) == KPNP_E_STATE);
	TEST_ASSERT(kpnp_files_send_request(&s, t, ser(2u), req_body(2u, 1u, 300u)) == KPNP_OK);
	TEST_CHECK(s.phase == (uint32_t)KPNP_FILES_SEND_REFUSE);
	TEST_CHECK(kpnp_files_send_refusal(&s, kpnp_mspan_of(g_msg, 3u), &len) == KPNP_E_BUFFER);
	TEST_CHECK(s.phase == (uint32_t)KPNP_FILES_SEND_REFUSE);
	TEST_ASSERT(kpnp_files_send_refusal(&s, kpnp_mspan_of(g_msg, KPNP_FILES_DATA_HEAD_MAX), &len) == KPNP_OK);
	m = read_data(len);
	TEST_CHECK(m.serial.v == 2u && m.entry == 1u && m.offset.v == 300u && m.status == 1u && m.data.n == 0u);
	TEST_CHECK(s.phase == (uint32_t)KPNP_FILES_SEND_IDLE);
	TEST_CHECK(kpnp_files_send_refusal(&s, kpnp_mspan_of(g_msg, sizeof g_msg), &len) == KPNP_E_STATE);
}

/* 12.3: a new FILEREQ replaces the transfer before, which places nothing more. */
static void send_replaced(void)
{
	kpnp_files_table *t = server_two();
	kpnp_files_send s;
	kpnp_files_piece p;
	size_t max = 0u;
	size_t len = 0u;

	kpnp_files_send_reset(&s);
	TEST_ASSERT(kpnp_files_send_request(&s, t, ser(2u), req_body(2u, 0u, 0u)) == KPNP_OK);
	TEST_ASSERT(kpnp_files_send_ask(&s, 2000u, &max) == KPNP_OK);
	TEST_CHECK(s.phase == (uint32_t)KPNP_FILES_SEND_ASKED && max == 1000u);
	TEST_ASSERT(kpnp_files_send_request(&s, t, ser(2u), req_body(2u, 0u, 500u)) == KPNP_OK);
	TEST_CHECK(s.phase == (uint32_t)KPNP_FILES_SEND_ACTIVE && s.next.v == 500u);
	p = piece(2u, 0u, 0u, 1000u);
	TEST_CHECK(kpnp_files_send_bytes(&s, &p, 2000u, kpnp_mspan_of(g_msg, sizeof g_msg), &len) == KPNP_E_STATE);
	TEST_CHECK(len == 0u);
	p = piece(2u, 0u, 500u, 500u);
	TEST_CHECK(kpnp_files_send_bytes(&s, &p, 2000u, kpnp_mspan_of(g_msg, sizeof g_msg), &len) == KPNP_OK);
	TEST_CHECK(read_data(len).offset.v == 500u);
	TEST_CHECK(s.phase == (uint32_t)KPNP_FILES_SEND_IDLE);
}

/* An ACTIVE send of entry 0 of a table of one in-band entry of size bytes, from off. */
static void send_from(kpnp_files_send *s, const kpnp_files_table *t, uint64_t off)
{
	kpnp_files_send_reset(s);
	TEST_ASSERT(kpnp_files_send_request(s, t, ser(2u), req_body(2u, 0u, off)) == KPNP_OK);
	TEST_ASSERT(s->phase == (uint32_t)KPNP_FILES_SEND_ACTIVE);
}

/* 12.3, 4.5: room is one message's body bytes; the data is the least of 16384, what is left and room less the
   head (4 bytes here). */
static void send_ask_room(void)
{
	kpnp_manifest_item it = mk("maps/a.bsp", 50000u, KPNP_MANIFEST_IN_BAND);
	kpnp_files_table *t = server_of(&it, 1u);
	kpnp_files_send s;
	size_t max = 0u;

	send_from(&s, t, 0u);
	TEST_CHECK(kpnp_files_send_ask(&s, 0u, &max) == KPNP_EMPTY);
	TEST_CHECK(kpnp_files_send_ask(&s, 4u, &max) == KPNP_EMPTY);
	TEST_CHECK(s.phase == (uint32_t)KPNP_FILES_SEND_ACTIVE);
	TEST_CHECK(kpnp_files_send_ask(&s, 5u, &max) == KPNP_OK && max == 1u);
	TEST_CHECK(kpnp_files_send_ask(&s, 5u, &max) == KPNP_EMPTY); /* asked already */
	send_from(&s, t, 0u);
	TEST_CHECK(kpnp_files_send_ask(&s, 4096u, &max) == KPNP_OK && max == 4092u);
	send_from(&s, t, 0u);
	TEST_CHECK(kpnp_files_send_ask(&s, 1000000u, &max) == KPNP_OK && max == KPNP_FILEDATA_MAX);
	send_from(&s, t, 49990u); /* the offset takes 3 bytes: a head of 6 */
	TEST_CHECK(kpnp_files_send_ask(&s, 1000000u, &max) == KPNP_OK && max == 10u);
	send_from(&s, t, 49990u);
	TEST_CHECK(kpnp_files_send_ask(&s, 7u, &max) == KPNP_OK && max == 1u);
}

/* 12.3, REQ-FETCH-008: a piece of no bytes, of 16385, or of more than is left is refused and never written; one
   that does not fit room or out changes nothing. */
static void send_bytes_limits(void)
{
	kpnp_manifest_item it = mk("maps/a.bsp", 50000u, KPNP_MANIFEST_IN_BAND);
	kpnp_files_table *t = server_of(&it, 1u);
	kpnp_files_send s;
	kpnp_files_send before;
	kpnp_files_piece p;
	kpnp_mspan out = kpnp_mspan_of(g_msg, sizeof g_msg);
	size_t len = 7u;

	send_from(&s, t, 0u);
	before = s;
	p = piece(2u, 0u, 0u, 0u);
	TEST_CHECK(kpnp_files_send_bytes(&s, &p, 100000u, out, &len) == KPNP_E_INVALID);
	TEST_CHECK(len == 0u);
	p = piece(2u, 0u, 0u, 16385u); /* more than a piece may be: give fewer */
	TEST_CHECK(kpnp_files_send_bytes(&s, &p, 100000u, out, &len) == KPNP_E_BUFFER);
	TEST_CHECK(memcmp(&s, &before, sizeof s) == 0 && len == 0u);
	p = piece(2u, 0u, 0u, 100u);
	TEST_CHECK(kpnp_files_send_bytes(&s, &p, 103u, out, &len) == KPNP_E_BUFFER);
	TEST_CHECK(kpnp_files_send_bytes(&s, &p, 104u, kpnp_mspan_of(g_msg, 103u), &len) == KPNP_E_BUFFER);
	TEST_CHECK(memcmp(&s, &before, sizeof s) == 0 && len == 0u);
	TEST_CHECK(kpnp_files_send_bytes(&s, &p, 104u, kpnp_mspan_of(g_msg, 104u), &len) == KPNP_OK && len == 104u);
	send_from(&s, t, 49990u);
	p = piece(2u, 0u, 49990u, 11u);
	TEST_CHECK(kpnp_files_send_bytes(&s, &p, 100000u, out, &len) == KPNP_E_INVALID);
	p = piece(2u, 0u, 49990u, 10u);
	TEST_CHECK(kpnp_files_send_bytes(&s, &p, 100000u, out, &len) == KPNP_OK);
	TEST_CHECK(s.phase == (uint32_t)KPNP_FILES_SEND_IDLE);
	TEST_CHECK(read_data(len).data.n == 10u);
}

/* 12.3: the game cannot read the file: status 1 at the next offset, then IDLE. */
static void send_fail(void)
{
	kpnp_manifest_item it = mk("maps/a.bsp", 50000u, KPNP_MANIFEST_IN_BAND);
	kpnp_files_table *t = server_of(&it, 1u);
	kpnp_files_send s;
	kpnp_files_piece p;
	kpnp_filedata m;
	kpnp_mspan out = kpnp_mspan_of(g_msg, sizeof g_msg);
	size_t len = 0u;

	send_from(&s, t, 0u);
	p = piece(2u, 0u, 0u, 300u);
	TEST_ASSERT(kpnp_files_send_bytes(&s, &p, 100000u, out, &len) == KPNP_OK);
	TEST_CHECK(kpnp_files_send_fail(&s, ser(1u), ix(0u), out, &len) == KPNP_E_STATE);
	TEST_CHECK(kpnp_files_send_fail(&s, ser(2u), ix(1u), out, &len) == KPNP_E_STATE);
	TEST_ASSERT(kpnp_files_send_fail(&s, ser(2u), ix(0u), out, &len) == KPNP_OK);
	m = read_data(len);
	TEST_CHECK(m.status == 1u && m.offset.v == 300u && m.data.n == 0u);
	TEST_CHECK(s.phase == (uint32_t)KPNP_FILES_SEND_IDLE);
	TEST_CHECK(kpnp_files_send_fail(&s, ser(2u), ix(0u), out, &len) == KPNP_E_STATE);
}

/* 12.3: a level with no manifest has no entry: every FILEREQ of its serial names an entry past the count. */
static void send_no_table(void)
{
	kpnp_files_send s;

	kpnp_files_send_reset(&s);
	TEST_CHECK(kpnp_files_send_request(&s, NULL, ser(2u), req_body(2u, 0u, 0u)) == KPNP_E_PROTOCOL);
	TEST_CHECK(kpnp_files_send_request(&s, NULL, ser(2u), req_body(1u, 0u, 0u)) == KPNP_DISCARDED);
	TEST_CHECK(kpnp_files_send_request(NULL, NULL, ser(2u), req_body(2u, 0u, 0u)) == KPNP_E_INVALID);
}

/* ---- the two joined ---- */

/* The client fetches entry e in-band from the server, room bytes a message; true when its bytes equal the file. */
static bool pair_one(kpnp_files_fetch *f, kpnp_files_table *ct, kpnp_files_send *s, const kpnp_files_table *st,
	size_t room)
{
	kpnp_files_piece got;
	uint8_t req[KPNP_FILES_REQ_MAX];
	size_t len = 0u;

	if (f->phase == (uint32_t)KPNP_FILES_ENDED) {
		return true;
	}
	TEST_ASSERT(kpnp_files_fetch_request(f, kpnp_mspan_of(req, sizeof req), &len) == KPNP_OK);
	TEST_ASSERT(kpnp_files_send_request(s, st, f->serial, kpnp_span_of(req, len)) == KPNP_OK);
	while (f->phase == (uint32_t)KPNP_FILES_IN_BAND) {
		size_t max = 0u;
		kpnp_files_piece p;

		TEST_ASSERT(kpnp_files_send_ask(s, room, &max) == KPNP_OK);
		p = piece(s->serial.v, s->entry.v, s->next.v, max);
		TEST_ASSERT(kpnp_files_send_bytes(s, &p, room, kpnp_mspan_of(g_msg, sizeof g_msg), &len) == KPNP_OK);
		TEST_ASSERT(len <= room);
		TEST_ASSERT(kpnp_files_fetch_data(f, ct, kpnp_span_of(g_msg, len), &got) == KPNP_OK);
		TEST_ASSERT(got.data.n == max);
		memcpy(g_got + got.offset.v, got.data.p, got.data.n);
	}
	return memcmp(g_got, g_file, (size_t)f->end.v) == 0;
}

/* 12.3: a server and a client tables of the same items; every FILEDATA the send writes goes to the fetch. */
static void pair_transfers(void)
{
	static const uint64_t sizes[] = {0u, 1u, 16383u, 16384u, 16385u, FILE_MAX};
	static const size_t rooms[] = {40u, 1000u, 4096u, 20000u};
	kpnp_manifest_item it[6];
	char name[8];
	size_t r;
	uint32_t i;

	for (i = 0u; i < 6u; i++) {
		name[0] = 'f';
		name[1] = (char)('0' + i);
		name[2] = '\0';
		it[i] = mk(name, sizes[i], KPNP_MANIFEST_IN_BAND);
	}
	for (r = 0u; r < 4u; r++) {
		kpnp_files_table *st = server_of(it, 6u);
		kpnp_files_table *ct = client_of(it, 6u);
		kpnp_files_fetch f;
		kpnp_files_send s;

		kpnp_files_fetch_reset(&f);
		kpnp_files_send_reset(&s);
		for (i = 0u; i < 6u; i++) {
			queue(ct, i, 0u, 0u);
		}
		for (i = 0u; i < 6u; i++) {
			memset(g_got, 0, sizeof g_got);
			next(&f, ct, 0u, i);
			TEST_CHECK_(pair_one(&f, ct, &s, st, rooms[r]), "size %u room %u", (unsigned)sizes[i],
				(unsigned)rooms[r]);
			TEST_CHECK(state_of(ct, i) == KPNP_FILES_DONE);
		}
	}
}

/* 11.2, 12.3: a level change ends a transfer on both sides; what comes of the old level later is ignored (client)
   or refused (server). */
static void reset_at_level(void)
{
	kpnp_manifest_item it = mk("maps/a.bsp", 1000u, KPNP_MANIFEST_IN_BAND);
	kpnp_files_table *ct = client_of(&it, 1u);
	kpnp_files_table *st = server_of(&it, 1u);
	kpnp_files_fetch f;
	kpnp_files_send s;
	kpnp_files_piece got;
	kpnp_files_piece p;
	size_t len = 0u;

	kpnp_files_fetch_reset(&f);
	queue(ct, 0u, 0u, 0u);
	next(&f, ct, 0u, 0u);
	TEST_ASSERT(request(&f) == 0u);
	send_from(&s, st, 0u);
	kpnp_files_fetch_reset(&f);
	kpnp_files_send_reset(&s);
	TEST_CHECK(f.phase == (uint32_t)KPNP_FILES_IDLE);
	TEST_CHECK(s.phase == (uint32_t)KPNP_FILES_SEND_IDLE);
	TEST_CHECK(kpnp_files_fetch_data(&f, ct, data_body(SERIAL, 0u, 0u, file_at(0u, 10u)), &got) == KPNP_DISCARDED);
	TEST_CHECK(give(&f, ct, g_file, 0u, 10u) == KPNP_E_STATE);
	p = piece(2u, 0u, 0u, 10u);
	TEST_CHECK(kpnp_files_send_bytes(&s, &p, 1000u, kpnp_mspan_of(g_msg, sizeof g_msg), &len) == KPNP_E_STATE);
	TEST_CHECK(kpnp_files_send_request(&s, st, ser(3u), req_body(2u, 0u, 0u)) == KPNP_DISCARDED);
	TEST_CHECK(s.phase == (uint32_t)KPNP_FILES_SEND_IDLE);
}

TEST_LIST = {
	{"fetch_in_band_whole", fetch_in_band_whole},
	{"fetch_hash_mismatch", fetch_hash_mismatch},
	{"fetch_ignores_tails", fetch_ignores_tails},
	{"fetch_status_ends", fetch_status_ends},
	{"fetch_empty_data", fetch_empty_data},
	{"fetch_data_over_max", fetch_data_over_max},
	{"fetch_malformed_stale", fetch_malformed_stale},
	{"fetch_past_size", fetch_past_size},
	{"fetch_zero_size", fetch_zero_size},
	{"fetch_fifo_order", fetch_fifo_order},
	{"fetch_no_source_at_next", fetch_no_source_at_next},
	{"fetch_http_checks", fetch_http_checks},
	{"fetch_resume", fetch_resume},
	{"fetch_resume_whole_wrong", fetch_resume_whole_wrong},
	{"fetch_resume_needs_in_band", fetch_resume_needs_in_band},
	{"fetch_http_past_size_last", fetch_http_past_size_last},
	{"fetch_offsets_near_the_top", fetch_offsets_near_the_top},
	{"send_ignores_other_serial", send_ignores_other_serial},
	{"send_none_serial", send_none_serial},
	{"send_judges_request", send_judges_request},
	{"send_malformed_stale", send_malformed_stale},
	{"send_refuses_not_in_band", send_refuses_not_in_band},
	{"send_replaced", send_replaced},
	{"send_ask_room", send_ask_room},
	{"send_bytes_limits", send_bytes_limits},
	{"send_fail", send_fail},
	{"send_no_table", send_no_table},
	{"pair_transfers", pair_transfers},
	{"reset_at_level", reset_at_level},
	{NULL, NULL}
};
