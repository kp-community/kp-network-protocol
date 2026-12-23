/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The fuzz target of files at level 2 (sm/kpnp_files.h): one input drives a client's table and fetch and a
   server's table and send, joined, against a model of 12.1-12.5 written here from the RFC alone (varints of 6.1,
   its own ASCII fold and duplicate test, its own reading of FILEREQ and FILEDATA, its own source order).

   The first byte sets the level up: max_manifest (bits 0-1: 35, 36, 512 or 4096) and the base URLs (bits 2-4, 0 to
   4). Each table lives in a fixed arena of kpnp_files_table_need(cap) bytes, so KPNP_E_NOMEM is a failure. Then
   operations follow, each a selector byte (modulo OPS) and its operands:

     0  a MANIFEST body from the input (a length byte, then that many bytes) for the client
     1  a MANIFEST body the target writes from varints (0-3 entries: a path, a size of 0-20000, flags), each with
        the true SHA-256 of the file its entry number stands for
     2  an entry for the server (a path, a size, flags; the true hash)
     3  the client offers its next entry
     4  an answer (entry, HAVE / SKIP / FETCH, from)
     5  the client's next fetch          6  the FILEREQ it writes
     7  a FILEREQ for the server: from the input (bit 0), or the fetch's own; bits 1-3 all set: judged against
        the serial none (the level not yet sent to the connection)
     8  the server asks the game (room)  9  the game's piece (length, a skew of its offset or entry, room)
     10 the game cannot read the file, or the refusal of an entry that is not in-band
     11 a FILEDATA for the client: from the input, or what the send wrote
     12 bytes the client is given (HTTP, or the held part of a resume), right or corrupted, at the right offset or not
     13 the HTTP fetch is done, or failed
     14 the level changes

   Checked after every call: the result is the model's; a refused call changes nothing; the tables' entries, every
   client entry's state and cause, and both transfers' phase and next offset are the model's; every FILEREQ written,
   read back with kpnp_filereq_read, is the model's; every FILEDATA written, read back with kpnp_filedata_read,
   carries the model's serial, entry, offset and status and the file's bytes; a fetch is DONE only when the bytes it
   accepted, in order from 0 (the held part included), have the entry's length and hash.

   The same entry point is linked into the libFuzzer binary fuzz_files (clang-fuzz) and into the smoke test every
   preset runs (fuzz_smoke_main.c). A broken rule aborts, which the fuzzer reports as a crash. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define FUZZ_TARGET "fuzz_files"
#include "base/kpnp_names.h"
#include "base/kpnp_sha256.h"
#include "fuzz_check.h"
#include "kpnp/arena.h"
#include "kpnp/codec/payload.h"
#include "kpnp_test_arena.h"
#include "sm/kpnp_files.h"

#define MAX_INPUT 4096u
#define CAP_MAX 4096u
#define MAX_ENTRIES (CAP_MAX / 35u)
#define SIZE_MAX_GEN 20000u
#define FILE_CAP 65536u
#define DATA_MAX 16384u
#define URLS 4u
#define OPS 15u
#define MSG_CAP (KPNP_FILES_DATA_HEAD_MAX + DATA_MAX + 64u)
#define MEM_CAP 65536u

/* ---- the input ---- */

typedef struct cursor {
	const uint8_t *p;
	size_t n;
	size_t at;
} cursor;

static uint8_t take8(cursor *c)
{
	return c->at < c->n ? c->p[c->at++] : 0u;
}

static uint32_t take16(cursor *c)
{
	uint32_t hi = take8(c);

	return (hi << 8) | take8(c);
}

/* Up to n bytes of the input (fewer at its end). */
static kpnp_span take_run(cursor *c, size_t n)
{
	size_t left = c->n - c->at;
	kpnp_span s = kpnp_span_of(c->p + c->at, n < left ? n : left);

	c->at += s.n;
	return s;
}

/* ---- the files: byte k of the file entry number i stands for, the same on both sides ---- */

#define KINDS 4u

static uint8_t content_byte(uint32_t i, uint64_t k)
{
	return (uint8_t)((k * 131u) ^ (k >> 9) ^ ((i % KINDS) * 0x55u));
}

static void content(uint32_t i, uint64_t off, uint8_t *out, size_t n)
{
	size_t k;

	for (k = 0u; k < n; k++) {
		out[k] = content_byte(i, off + k);
	}
}

/* The hash of every file a size of 0 to SIZE_MAX_GEN, made once. */
static kpnp_sha256 content_hash(uint32_t i, uint64_t size)
{
	static kpnp_sha256 table[KINDS][SIZE_MAX_GEN + 1u];
	static bool made;

	if (!made) {
		uint32_t v;

		for (v = 0u; v < KINDS; v++) {
			kpnp_sha256_ctx c;
			uint64_t k;

			kpnp_sha256_init(&c);
			for (k = 0u; k <= SIZE_MAX_GEN; k++) {
				kpnp_sha256_ctx end = c;
				uint8_t b = content_byte(v, k);

				table[v][k] = kpnp_sha256_final(&end);
				kpnp_sha256_update(&c, kpnp_span_of(&b, 1u));
			}
		}
		made = true;
	}
	return table[i % KINDS][size];
}

/* ---- the model's reading (6.1) ---- */

typedef struct mreader {
	const uint8_t *p;
	size_t n;
	size_t at;
} mreader;

/* 6.1: a varint in its shortest form; false when malformed or cut short. */
static bool m_varint(mreader *r, uint64_t *v)
{
	uint64_t x = 0u;
	size_t i;

	for (i = 0u; i < 10u; i++) {
		uint8_t b;

		if (r->at >= r->n) {
			return false;
		}
		b = r->p[r->at++];
		if (i == 9u && b > 1u) {
			return false;
		}
		x |= (uint64_t)(b & 0x7Fu) << (7u * i);
		if ((b & 0x80u) == 0u) {
			if (i > 0u && b == 0u) {
				return false;
			}
			*v = x;
			return true;
		}
	}
	return false;
}

static size_t m_varint_size(uint64_t v)
{
	size_t n = 1u;

	while (v >= 0x80u) {
		v >>= 7;
		n++;
	}
	return n;
}

static void w_varint(uint8_t *out, size_t *n, uint64_t v)
{
	while (v >= 0x80u) {
		out[(*n)++] = (uint8_t)(0x80u | (v & 0x7Fu));
		v >>= 7;
	}
	out[(*n)++] = (uint8_t)v;
}

/* ---- the model's state ---- */

typedef struct m_entry {
	uint8_t path[128];
	uint8_t len;
	uint8_t flags;
	uint8_t state;
	uint8_t cause;
	uint64_t size;
	uint64_t from;
	kpnp_sha256 hash;
} m_entry;

typedef struct m_side {
	m_entry e[MAX_ENTRIES];
	size_t count;
	uint64_t tally;
} m_side;

typedef struct m_fetch {
	uint32_t phase;
	uint32_t url;
	uint32_t entry;
	bool in_band;
	uint64_t next;
	uint64_t end;
	uint64_t from;
} m_fetch;

typedef struct m_send {
	uint32_t phase;
	uint32_t entry;
	uint64_t next;
	uint64_t end;
} m_send;

static struct world {
	uint64_t cap;
	uint32_t urls;
	uint64_t serial;
	uint8_t cmem[MEM_CAP];
	uint8_t smem[MEM_CAP];
	kpnp_arena ca;
	kpnp_arena sa;
	kpnp_files_table *ct;
	kpnp_files_table *st;
	kpnp_files_fetch f;
	kpnp_files_send s;
	m_side mc;
	m_side ms;
	uint32_t queue[MAX_ENTRIES];
	size_t qhead;
	size_t qn;
	size_t offered;
	m_fetch mf;
	m_send mss;
	uint8_t acc[FILE_CAP];
	uint8_t req[KPNP_FILES_REQ_MAX];
	size_t req_n;
	uint8_t data[MSG_CAP];
	size_t data_n;
	uint8_t scratch[MSG_CAP];
} W;

static unsigned fold(uint8_t c)
{
	return c >= 'A' && c <= 'Z' ? (unsigned)c + 32u : (unsigned)c;
}

static bool same_path(const uint8_t *a, size_t an, const uint8_t *b, size_t bn)
{
	size_t i;

	if (an != bn) {
		return false;
	}
	for (i = 0u; i < an; i++) {
		if (fold(a[i]) != fold(b[i])) {
			return false;
		}
	}
	return true;
}

/* An entry of side's first n whose path equals p's when ASCII letter case is ignored (O(n^2) over the table). */
static bool m_dup(const m_entry *e, size_t n, const uint8_t *p, size_t len)
{
	size_t i;

	for (i = 0u; i < n; i++) {
		if (same_path(e[i].path, e[i].len, p, len)) {
			return true;
		}
	}
	return false;
}

/* ---- the level ---- */

static void arena_over(kpnp_arena *a, uint8_t *mem)
{
	size_t need = kpnp_files_table_need(W.cap);
	kpnp_arena_config cfg;

	CHECK(need <= MEM_CAP);
	cfg = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(mem, need), NULL);
	kpnp_test_arena_start(a);
	CHECK(kpnp_arena_init(a, &cfg) == KPNP_OK);
}

/* 11.2, 12.3: a new level: both transfers end, and each side has a new, empty table. */
static void level_start(void)
{
	W.serial++;
	arena_over(&W.ca, W.cmem);
	arena_over(&W.sa, W.smem);
	CHECK(kpnp_files_table_create(&W.ca, W.cap, &W.ct) == KPNP_OK);
	CHECK(kpnp_files_table_create(&W.sa, W.cap, &W.st) == KPNP_OK);
	kpnp_files_fetch_reset(&W.f);
	kpnp_files_send_reset(&W.s);
	memset(&W.mc, 0, sizeof W.mc);
	memset(&W.ms, 0, sizeof W.ms);
	memset(&W.mf, 0, sizeof W.mf);
	memset(&W.mss, 0, sizeof W.mss);
	W.qhead = 0u;
	W.qn = 0u;
	W.offered = 0u;
	W.req_n = 0u;
	W.data_n = 0u;
}

/* ---- the checks after every call ---- */

static void check_side(const kpnp_files_table *t, const m_side *m, bool client)
{
	size_t i;

	CHECK(kpnp_files_table_count(t) == m->count);
	for (i = 0u; i < m->count; i++) {
		kpnp_manifest_item it;
		kpnp_files_state st;
		kpnp_files_cause cs;
		kpnp_entry_ix e = kpnp_entry_ix_of((uint32_t)i);

		CHECK(kpnp_files_table_item(t, e, &it) == KPNP_OK);
		CHECK(it.path.len == m->e[i].len && memcmp(it.path.text, m->e[i].path, it.path.len) == 0);
		CHECK(it.file_size == m->e[i].size && it.flags == m->e[i].flags);
		CHECK(kpnp_sha256_eq(&it.hash, &m->e[i].hash));
		if (client) {
			CHECK(kpnp_files_state_get(t, e, &st) == KPNP_OK && (uint32_t)st == m->e[i].state);
			CHECK(kpnp_files_cause_get(t, e, &cs) == KPNP_OK && (uint32_t)cs == m->e[i].cause);
		}
	}
}

static void check_all(void)
{
	check_side(W.ct, &W.mc, true);
	check_side(W.st, &W.ms, false);
	CHECK(W.f.phase == W.mf.phase);
	if (W.mf.phase != (uint32_t)KPNP_FILES_IDLE && W.mf.phase != (uint32_t)KPNP_FILES_ENDED) {
		CHECK(W.f.next.v == W.mf.next && W.f.entry.v == W.mf.entry && W.f.url == W.mf.url);
	}
	CHECK(W.s.phase == W.mss.phase);
	if (W.mss.phase != (uint32_t)KPNP_FILES_SEND_IDLE) {
		CHECK(W.s.next.v == W.mss.next && W.s.entry.v == W.mss.entry);
	}
}

/* ---- the tables (12.1) ---- */

/* 12.1: one MANIFEST entry as the model reads it into e; false when it does not read. */
static bool m_entry_read(mreader *r, m_entry *e)
{
	uint64_t len = 0u;
	uint64_t flags = 0u;
	size_t i;

	memset(e, 0, sizeof *e);
	if (!m_varint(r, &len) || len > 127u || len > r->n - r->at) {
		return false;
	}
	for (i = 0u; i < (size_t)len; i++) {
		e->path[i] = r->p[r->at++];
		if (e->path[i] == 0u) {
			return false;
		}
	}
	e->len = (uint8_t)len;
	if (!m_varint(r, &e->size) || r->n - r->at < 32u) {
		return false;
	}
	memcpy(e->hash.b, r->p + r->at, 32u);
	r->at += 32u;
	if (!m_varint(r, &flags)) {
		return false;
	}
	e->flags = (uint8_t)(flags & 3u);
	e->state = (uint8_t)KPNP_FILES_LISTED;
	return true;
}

/* 12.1: whether the client takes body; its entries are then appended to the model. */
static bool m_take(kpnp_span body)
{
	static m_entry fresh[MAX_ENTRIES];
	mreader r = {body.p, body.n, 0u};
	uint64_t count = 0u;
	size_t i;

	if (W.mc.tally > W.cap || body.n > W.cap - W.mc.tally || !m_varint(&r, &count)) {
		return false;
	}
	/* no count rule of its own: a count the body cannot hold makes it end before an entry */
	for (i = 0u; i < count; i++) {
		CHECK(i < MAX_ENTRIES);
		if (!m_entry_read(&r, &fresh[i]) || m_dup(W.mc.e, W.mc.count, fresh[i].path, fresh[i].len) ||
		    m_dup(fresh, i, fresh[i].path, fresh[i].len)) {
			return false;
		}
	}
	CHECK(W.mc.count + count <= MAX_ENTRIES); /* max_manifest bounds the entries: 35 bytes each at least */
	memcpy(&W.mc.e[W.mc.count], fresh, (size_t)count * sizeof fresh[0]);
	W.mc.count += (size_t)count;
	W.mc.tally += body.n;
	return true;
}

static void do_take(kpnp_span body)
{
	bool ok = m_take(body);
	kpnp_result r = kpnp_files_table_take(W.ct, &W.ca, body);

	CHECK(r != KPNP_E_NOMEM);
	CHECK(r == (ok ? KPNP_OK : KPNP_E_PROTOCOL));
}

static void op_manifest_raw(cursor *c)
{
	size_t n = take8(c);

	do_take(take_run(c, n));
}

/* A MANIFEST body written here, each entry with the true hash of its file. */
static void op_manifest_written(cursor *c)
{
	uint32_t k = take8(c) % 4u;
	size_t n = 0u;
	uint32_t j;

	w_varint(W.scratch, &n, k);
	for (j = 0u; j < k; j++) {
		size_t len = take8(c) % 9u;
		kpnp_span path = take_run(c, len);
		uint64_t size = take16(c) % (SIZE_MAX_GEN + 1u);
		kpnp_sha256 h = content_hash((uint32_t)W.mc.count + j, size);

		w_varint(W.scratch, &n, path.n);
		if (path.n != 0u) {
			memcpy(W.scratch + n, path.p, path.n);
		}
		n += path.n;
		w_varint(W.scratch, &n, size);
		memcpy(W.scratch + n, h.b, sizeof h.b);
		n += sizeof h.b;
		w_varint(W.scratch, &n, take8(c));
	}
	do_take(kpnp_span_of(W.scratch, n));
}

/* 12.1: what the server's add of e should give. */
static kpnp_result m_add(const m_entry *e, uint64_t flags)
{
	uint64_t bytes = m_varint_size(e->len) + e->len + m_varint_size(e->size) + 32u + m_varint_size(flags);

	if ((flags & ~(uint64_t)3u) != 0u) {
		return KPNP_E_INVALID;
	}
	if (W.ms.tally + bytes > W.cap) {
		return KPNP_E_LIMIT;
	}
	if (m_dup(W.ms.e, W.ms.count, e->path, e->len)) {
		return KPNP_E_INVALID;
	}
	W.ms.e[W.ms.count++] = *e;
	W.ms.tally += bytes;
	return KPNP_OK;
}

static void op_add(cursor *c)
{
	size_t len = take8(c) % 128u;
	kpnp_span path = take_run(c, len);
	kpnp_manifest_item it;
	m_entry e;

	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	it.file_size = take16(c) % (SIZE_MAX_GEN + 1u);
	it.flags = take8(c) & 7u;
	it.hash = content_hash((uint32_t)W.ms.count, it.file_size);
	if (kpnp_manifest_path_parse(path, &it.path) != KPNP_OK) {
		return;
	}
	memset(&e, 0, sizeof e);
	memcpy(e.path, it.path.text, it.path.len);
	e.len = it.path.len;
	e.size = it.file_size;
	e.flags = (uint8_t)(it.flags & 3u);
	e.hash = it.hash;
	CHECK(kpnp_files_table_add(W.st, &W.sa, &it) == m_add(&e, it.flags));
}

/* ---- the client's entries (12.2, 12.5) ---- */

static void op_offer(void)
{
	kpnp_entry_ix e;
	kpnp_result r = kpnp_files_offer_next(W.ct, &e);

	if (W.offered < W.mc.count) {
		CHECK(r == KPNP_OK && e.v == W.offered);
		W.mc.e[W.offered++].state = (uint8_t)KPNP_FILES_OFFERED;
	} else {
		CHECK(r == KPNP_EMPTY);
	}
}

/* 12.5: the path may be used (the checks of kpnp_path_check, the one place the library and its users share). */
static bool m_path_ok(const m_entry *e)
{
	kpnp_manifest_path mp;
	kpnp_path p;

	return kpnp_manifest_path_parse(kpnp_span_of(e->path, e->len), &mp) == KPNP_OK &&
	       kpnp_path_check(&mp, &p) == KPNP_OK;
}

static void m_fail(m_entry *e, kpnp_files_cause cause)
{
	e->state = (uint8_t)KPNP_FILES_FAILED;
	e->cause = (uint8_t)cause;
}

/* 12.2: what an answer of kind (0 HAVE, 1 SKIP, 2 FETCH) to entry i should give. */
static kpnp_result m_answer(size_t i, unsigned kind, uint64_t from)
{
	m_entry *e;

	if (i >= W.mc.count || (kind == 2u && from > W.mc.e[i].size)) {
		return KPNP_E_INVALID;
	}
	e = &W.mc.e[i];
	if (e->state != (uint8_t)KPNP_FILES_OFFERED) {
		return KPNP_E_STATE;
	}
	if (kind == 1u) {
		e->state = (uint8_t)KPNP_FILES_SKIPPED;
	} else if (!m_path_ok(e)) {
		m_fail(e, KPNP_FILES_CAUSE_PATH);
	} else if (kind == 0u) {
		e->state = (uint8_t)KPNP_FILES_HELD;
	} else if (W.urls == 0u && (e->flags & 2u) == 0u) {
		m_fail(e, KPNP_FILES_CAUSE_NO_SOURCE);
	} else {
		e->state = (uint8_t)KPNP_FILES_QUEUED;
		e->from = from;
		W.queue[(W.qhead + W.qn++) % MAX_ENTRIES] = (uint32_t)i;
	}
	return KPNP_OK;
}

static void op_answer(cursor *c)
{
	size_t i = take8(c) % (W.mc.count + 2u);
	unsigned kind = take8(c) % 3u;
	uint64_t from = take16(c) % (SIZE_MAX_GEN + 2u);
	kpnp_entry_ix e = kpnp_entry_ix_of((uint32_t)i);
	kpnp_result want = m_answer(i, kind, from);
	kpnp_result r;

	if (kind == 0u) {
		r = kpnp_files_have(W.ct, e);
	} else if (kind == 1u) {
		r = kpnp_files_skip(W.ct, e);
	} else {
		r = kpnp_files_queue(W.ct, e, kpnp_file_off_of(from), W.urls);
	}
	CHECK(r == want);
}

/* ---- the client's fetch (12.3-12.5) ---- */

static void m_end(kpnp_files_cause cause)
{
	m_entry *e = &W.mc.e[W.mf.entry];

	if (cause == KPNP_FILES_CAUSE_NONE) {
		e->state = (uint8_t)KPNP_FILES_DONE;
	} else {
		m_fail(e, cause);
	}
	W.mf.phase = (uint32_t)KPNP_FILES_ENDED;
}

/* 12.5: every byte came: DONE only when the bytes accepted from 0 have the entry's hash. */
static void m_judge(void)
{
	kpnp_sha256 h = kpnp_sha256_of(kpnp_span_of(W.acc, (size_t)W.mf.next));

	m_end(kpnp_sha256_eq(&h, &W.mc.e[W.mf.entry].hash) ? KPNP_FILES_CAUSE_NONE : KPNP_FILES_CAUSE_HASH);
}

static void m_restart(uint32_t phase)
{
	W.mf.next = 0u;
	W.mf.phase = phase;
}

/* 12.4: the next base URL, then in-band, else no source is left. */
static void m_next_source(void)
{
	if (W.mf.url + 1u < W.urls) {
		W.mf.url++;
		m_restart((uint32_t)KPNP_FILES_HTTP);
	} else if (W.mf.in_band) {
		W.mf.from = 0u;
		m_restart((uint32_t)KPNP_FILES_REQUEST);
	} else {
		m_end(KPNP_FILES_CAUSE_SOURCES);
	}
}

/* 12.3, 12.4: the model's fetch of the first entry queued. */
static kpnp_result m_fetch_next(void)
{
	const m_entry *e;

	if (W.mf.phase != (uint32_t)KPNP_FILES_IDLE && W.mf.phase != (uint32_t)KPNP_FILES_ENDED) {
		return KPNP_E_STATE;
	}
	memset(&W.mf, 0, sizeof W.mf);
	if (W.qn == 0u) {
		return KPNP_EMPTY;
	}
	W.mf.entry = W.queue[W.qhead];
	W.qhead = (W.qhead + 1u) % MAX_ENTRIES;
	W.qn--;
	e = &W.mc.e[W.mf.entry];
	W.mc.e[W.mf.entry].state = (uint8_t)KPNP_FILES_ACTIVE;
	W.mf.end = e->size;
	W.mf.from = e->from;
	W.mf.in_band = (e->flags & 2u) != 0u;
	if (e->size == 0u) {
		m_judge();
	} else if (W.urls == 0u && !W.mf.in_band) {
		m_end(KPNP_FILES_CAUSE_NO_SOURCE);
	} else if (W.mf.from != 0u && W.mf.in_band) {
		W.mf.phase = (uint32_t)KPNP_FILES_PREFIX;
	} else {
		W.mf.from = 0u;
		W.mf.phase = (uint32_t)(W.urls != 0u ? KPNP_FILES_HTTP : KPNP_FILES_REQUEST);
	}
	return KPNP_OK;
}

static void op_fetch_next(void)
{
	kpnp_files_fetch before = W.f;
	kpnp_result want = m_fetch_next();
	kpnp_result r = kpnp_files_fetch_next(&W.f, W.ct, kpnp_level_serial_of(W.serial), W.urls);

	CHECK(r == want);
	if (r == KPNP_E_STATE) {
		CHECK(memcmp(&before, &W.f, sizeof before) == 0);
	}
}

static void op_request(void)
{
	kpnp_filereq m;
	kpnp_result r = kpnp_files_fetch_request(&W.f, kpnp_mspan_of(W.req, sizeof W.req), &W.req_n);

	if (W.mf.phase != (uint32_t)KPNP_FILES_REQUEST) {
		CHECK(r == KPNP_E_STATE);
		return;
	}
	CHECK(r == KPNP_OK);
	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	CHECK(kpnp_filereq_read(kpnp_span_of(W.req, W.req_n), &m) == KPNP_OK);
	CHECK(m.serial.v == W.serial && m.entry == W.mf.entry && m.offset.v == W.mf.from);
	W.mf.phase = (uint32_t)KPNP_FILES_IN_BAND;
	W.mf.next = W.mf.from;
}

/* A FILEDATA as the model reads it. */
typedef struct m_data {
	uint64_t serial;
	uint64_t entry;
	uint64_t offset;
	uint64_t status;
	kpnp_span data;
} m_data;

static bool m_data_read(kpnp_span body, m_data *d)
{
	mreader r = {body.p, body.n, 0u};

	if (!m_varint(&r, &d->serial) || !m_varint(&r, &d->entry) || !m_varint(&r, &d->offset) ||
	    !m_varint(&r, &d->status)) {
		return false;
	}
	d->data = kpnp_span_of(body.p + r.at, body.n - r.at);
	return d->data.n <= DATA_MAX;
}

/* 12.3: what the client should do with a FILEDATA. */
static kpnp_result m_fetch_data(kpnp_span body, size_t *took)
{
	m_data d;

	*took = 0u;
	if (!m_data_read(body, &d)) {
		return KPNP_E_PROTOCOL;
	}
	if (W.mf.phase != (uint32_t)KPNP_FILES_IN_BAND || d.serial != W.serial || d.entry != W.mf.entry ||
	    d.offset != W.mf.next) {
		return KPNP_DISCARDED;
	}
	if (d.status != 0u) {
		m_end(KPNP_FILES_CAUSE_STATUS);
	} else if (d.data.n != 0u && d.data.n > W.mf.end - W.mf.next) {
		m_end(KPNP_FILES_CAUSE_PAST_SIZE);
	} else if (d.data.n != 0u) {
		memcpy(W.acc + W.mf.next, d.data.p, d.data.n);
		W.mf.next += d.data.n;
		*took = d.data.n;
		if (W.mf.next == W.mf.end) {
			m_judge();
		}
	}
	return KPNP_OK;
}

static void op_data(cursor *c)
{
	kpnp_files_fetch before = W.f;
	kpnp_files_piece got;
	kpnp_span body;
	size_t took = 0u;
	kpnp_result want;
	kpnp_result r;

	if ((take8(c) & 1u) != 0u || W.data_n == 0u) {
		size_t n = take16(c);

		body = take_run(c, n);
	} else {
		body = kpnp_span_of(W.data, W.data_n);
	}
	want = m_fetch_data(body, &took);
	r = kpnp_files_fetch_data(&W.f, W.ct, body, &got);
	CHECK(r == want);
	if (r != KPNP_OK) {
		CHECK(memcmp(&before, &W.f, sizeof before) == 0);
		return;
	}
	CHECK(got.data.n == took && got.entry.v == W.f.entry.v);
	CHECK(took == 0u || memcmp(got.data.p, W.acc + (W.mf.next - took), took) == 0);
}

/* 12.4, 12.5: bytes the caller gives at off in phase HTTP or PREFIX. */
static kpnp_result m_bytes(uint64_t off, kpnp_span data)
{
	bool http = W.mf.phase == (uint32_t)KPNP_FILES_HTTP;

	if (!http && W.mf.phase != (uint32_t)KPNP_FILES_PREFIX) {
		return KPNP_E_STATE;
	}
	if (off != W.mf.next) {
		return KPNP_E_INVALID;
	}
	if (data.n > (http ? W.mf.end : W.mf.from) - W.mf.next) {
		if (!http) {
			return KPNP_E_INVALID;
		}
		m_next_source();
		return KPNP_DISCARDED;
	}
	if (data.n != 0u) {
		memcpy(W.acc + W.mf.next, data.p, data.n);
	}
	W.mf.next += data.n;
	if (!http && W.mf.next == W.mf.from) {
		if (W.mf.from == W.mf.end) {
			m_judge();
		} else {
			W.mf.phase = (uint32_t)KPNP_FILES_REQUEST;
		}
	}
	return KPNP_OK;
}

static void op_bytes(cursor *c)
{
	size_t n = take16(c) % (SIZE_MAX_GEN + 2u);
	uint8_t how = take8(c);
	kpnp_files_fetch before = W.f;
	kpnp_files_piece p;
	kpnp_result want;
	kpnp_result r;

	if (n > DATA_MAX) {
		n = DATA_MAX;
	}
	if (W.mf.next > FILE_CAP - DATA_MAX - 1u) {
		return; /* an entry of a size from the input: the bytes accepted are kept up to FILE_CAP */
	}
	memset(&p, 0, sizeof p);
	p.serial = kpnp_level_serial_of(W.serial);
	p.entry = kpnp_entry_ix_of(W.mf.entry);
	p.offset = kpnp_file_off_of(W.mf.next + ((how & 2u) != 0u ? 1u : 0u));
	content(W.mf.entry, p.offset.v, W.scratch, n);
	if ((how & 1u) != 0u && n != 0u) {
		W.scratch[n - 1u] ^= 0x5Au;
	}
	p.data = kpnp_span_of(W.scratch, n);
	want = m_bytes(p.offset.v, p.data);
	r = kpnp_files_fetch_bytes(&W.f, W.ct, &p);
	CHECK(r == want);
	if (r != KPNP_OK && r != KPNP_DISCARDED) {
		CHECK(memcmp(&before, &W.f, sizeof before) == 0);
	}
}

static void op_http_end(cursor *c)
{
	bool done = (take8(c) & 1u) == 0u;
	kpnp_level_serial serial = kpnp_level_serial_of(W.serial);
	kpnp_entry_ix e = kpnp_entry_ix_of(W.mf.entry);
	kpnp_result want = KPNP_OK;
	kpnp_result r;

	if (W.mf.phase == (uint32_t)KPNP_FILES_HTTP) {
		kpnp_sha256 h = kpnp_sha256_of(kpnp_span_of(W.acc, (size_t)W.mf.next));

		if (done && W.mf.next == W.mf.end && kpnp_sha256_eq(&h, &W.mc.e[W.mf.entry].hash)) {
			m_end(KPNP_FILES_CAUSE_NONE);
		} else {
			m_next_source();
		}
	} else if (W.mf.phase == (uint32_t)KPNP_FILES_PREFIX && !done) {
		W.mf.from = 0u;
		m_restart((uint32_t)KPNP_FILES_REQUEST);
	} else {
		want = KPNP_E_STATE;
	}
	r = done ? kpnp_files_fetch_http_done(&W.f, W.ct, serial, e) : kpnp_files_fetch_http_fail(&W.f, W.ct, serial, e);
	CHECK(r == want);
}

/* ---- the server's send (12.3) ---- */

/* 12.3: what the server should do with a FILEREQ. */
static kpnp_result m_send_request(kpnp_span body, uint64_t given)
{
	mreader r = {body.p, body.n, 0u};
	uint64_t serial = 0u;
	uint64_t entry = 0u;
	uint64_t off = 0u;
	const m_entry *e;

	if (!m_varint(&r, &serial) || !m_varint(&r, &entry) || !m_varint(&r, &off)) {
		return KPNP_E_PROTOCOL;
	}
	if (given == 0u || serial != given) {
		return KPNP_DISCARDED;
	}
	if (entry >= W.ms.count || off > W.ms.e[entry].size) {
		return KPNP_E_PROTOCOL;
	}
	e = &W.ms.e[entry];
	W.mss.entry = (uint32_t)entry;
	W.mss.next = off;
	W.mss.end = e->size;
	if (off == e->size) {
		W.mss.phase = (uint32_t)KPNP_FILES_SEND_IDLE;
	} else if ((e->flags & 2u) == 0u) {
		W.mss.phase = (uint32_t)KPNP_FILES_SEND_REFUSE;
	} else {
		W.mss.phase = (uint32_t)KPNP_FILES_SEND_ACTIVE;
	}
	return KPNP_OK;
}

static void op_send_request(cursor *c)
{
	kpnp_files_send before = W.s;
	kpnp_span body;
	kpnp_result r;
	uint8_t how = take8(c);
	uint64_t given = (how & 0x0Eu) == 0x0Eu ? 0u : W.serial; /* 0: the level not yet sent to the connection */

	if ((how & 1u) != 0u || W.req_n == 0u) {
		size_t n = take8(c) % 32u;

		body = take_run(c, n);
	} else {
		body = kpnp_span_of(W.req, W.req_n);
	}
	r = kpnp_files_send_request(&W.s, W.st, kpnp_level_serial_of(given), body);
	CHECK(r == m_send_request(body, given));
	if (r != KPNP_OK) {
		CHECK(memcmp(&before, &W.s, sizeof before) == 0);
	}
}

static size_t m_head(void)
{
	return m_varint_size(W.serial) + m_varint_size(W.mss.entry) + m_varint_size(W.mss.next) + 1u;
}

static void op_ask(cursor *c)
{
	size_t room = take16(c);
	size_t max = 0u;
	kpnp_result r = kpnp_files_send_ask(&W.s, room, &max);
	size_t most;

	if (W.mss.phase != (uint32_t)KPNP_FILES_SEND_ACTIVE || room <= m_head()) {
		CHECK(r == KPNP_EMPTY);
		return;
	}
	most = room - m_head();
	most = most < DATA_MAX ? most : DATA_MAX;
	most = W.mss.end - W.mss.next < most ? (size_t)(W.mss.end - W.mss.next) : most;
	CHECK(r == KPNP_OK && max == most);
	W.mss.phase = (uint32_t)KPNP_FILES_SEND_ASKED;
}

/* A FILEDATA the send wrote: the model's serial, entry, offset and status, and the file's bytes. */
static void check_written(uint64_t off, uint64_t status, size_t n)
{
	kpnp_filedata m;
	size_t k;

	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	CHECK(kpnp_filedata_read(kpnp_span_of(W.data, W.data_n), &m) == KPNP_OK);
	CHECK(m.serial.v == W.serial && m.entry == W.mss.entry && m.offset.v == off && m.status == status);
	CHECK(m.data.n == n && n <= DATA_MAX);
	for (k = 0u; k < n; k++) {
		CHECK(m.data.p[k] == content_byte(W.mss.entry, off + k));
	}
}

/* 12.3: what the game's piece of n bytes at off for entry should give. */
static kpnp_result m_piece(uint64_t off, uint32_t entry, size_t n, size_t room)
{
	bool sending = W.mss.phase == (uint32_t)KPNP_FILES_SEND_ACTIVE || W.mss.phase == (uint32_t)KPNP_FILES_SEND_ASKED;

	if (!sending || off != W.mss.next || entry != W.mss.entry) {
		return KPNP_E_STATE;
	}
	if (n == 0u || n > W.mss.end - W.mss.next) {
		return KPNP_E_INVALID;
	}
	return n > DATA_MAX || m_head() + n > room ? KPNP_E_BUFFER : KPNP_OK;
}

static void op_piece(cursor *c)
{
	size_t n = take16(c) % (DATA_MAX + 2u);
	uint8_t skew = take8(c);
	size_t room = take16(c) + ((skew & 4u) != 0u ? 20000u : 0u);
	kpnp_files_send before = W.s;
	kpnp_files_piece p;
	kpnp_result want;
	kpnp_result r;

	memset(&p, 0, sizeof p);
	p.serial = kpnp_level_serial_of(W.serial);
	p.entry = kpnp_entry_ix_of(W.mss.entry + ((skew & 2u) != 0u ? 1u : 0u));
	p.offset = kpnp_file_off_of(W.mss.next + ((skew & 1u) != 0u ? 1u : 0u));
	content(p.entry.v, p.offset.v, W.scratch, n);
	p.data = kpnp_span_of(W.scratch, n);
	want = m_piece(p.offset.v, p.entry.v, n, room);
	r = kpnp_files_send_bytes(&W.s, &p, room, kpnp_mspan_of(W.data, sizeof W.data), &W.data_n);
	CHECK(r == want);
	if (r != KPNP_OK) {
		CHECK(memcmp(&before, &W.s, sizeof before) == 0);
		W.data_n = 0u;
		return;
	}
	check_written(p.offset.v, 0u, n);
	W.mss.next += n;
	W.mss.phase = (uint32_t)(W.mss.next == W.mss.end ? KPNP_FILES_SEND_IDLE : KPNP_FILES_SEND_ACTIVE);
}

static void op_send_end(cursor *c)
{
	bool refusal = (take8(c) & 1u) != 0u;
	kpnp_mspan out = kpnp_mspan_of(W.data, sizeof W.data);
	bool ok;
	kpnp_result r;

	if (refusal) {
		ok = W.mss.phase == (uint32_t)KPNP_FILES_SEND_REFUSE;
		r = kpnp_files_send_refusal(&W.s, out, &W.data_n);
	} else {
		ok = W.mss.phase == (uint32_t)KPNP_FILES_SEND_ACTIVE || W.mss.phase == (uint32_t)KPNP_FILES_SEND_ASKED;
		r = kpnp_files_send_fail(&W.s, kpnp_level_serial_of(W.serial), kpnp_entry_ix_of(W.mss.entry), out,
			&W.data_n);
	}
	CHECK(r == (ok ? KPNP_OK : KPNP_E_STATE));
	if (ok) {
		check_written(W.mss.next, 1u, 0u);
		W.mss.phase = (uint32_t)KPNP_FILES_SEND_IDLE;
	} else {
		W.data_n = 0u;
	}
}

/* ---- the run ---- */

static void step(cursor *c)
{
	switch (take8(c) % OPS) {
	case 0u: op_manifest_raw(c); break;
	case 1u: op_manifest_written(c); break;
	case 2u: op_add(c); break;
	case 3u: op_offer(); break;
	case 4u: op_answer(c); break;
	case 5u: op_fetch_next(); break;
	case 6u: op_request(); break;
	case 7u: op_send_request(c); break;
	case 8u: op_ask(c); break;
	case 9u: op_piece(c); break;
	case 10u: op_send_end(c); break;
	case 11u: op_data(c); break;
	case 12u: op_bytes(c); break;
	case 13u: op_http_end(c); break;
	default: level_start(); break;
	}
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	static const uint64_t caps[] = {35u, 36u, 512u, CAP_MAX};
	cursor c = {data, size, 0u};
	uint8_t setup;

	if (size == 0u || size > MAX_INPUT) {
		return 0;
	}
	setup = take8(&c);
	W.cap = caps[setup & 3u];
	W.urls = ((uint32_t)setup >> 2) % (URLS + 1u);
	W.serial = 0u;
	level_start();
	while (c.at < c.n) {
		step(&c);
		check_all();
	}
	return 0;
}
