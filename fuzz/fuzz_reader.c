/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The fuzz target of the bounded reader (src/base/kpnp_bytes.h). The input drives the whole run, so that libFuzzer
   can mutate and trace every choice:

     data | op 1 ... op k | k

   The last byte is the number of operations k (at most MAX_OPS, and at most the bytes before it); the k bytes
   before it are the operations, in order; everything before them is the data. In an operation byte the low nibble
   names the operation (g_ops) and the high nibble is its argument: the index of run_max's limit (g_limits), of
   bytes' count (g_counts), or the kind and size of a value written back.

   Each read is checked against the contract of kpnp_bytes.h, worked out apart from the reader (model):
     - its result: u8, u16le, u32le and bytes fail when, and only when, fewer bytes are left than they need, with
       KPNP_E_SHORT; a varint, zigzag or bit string gives what the contract's reading of its groups gives;
       run_max gives KPNP_E_LIMIT when, and only when, its length decodes (kpnp_read_varint on a copy of the
       reader) and passes the limit, whether the bytes are there or not; a string gives KPNP_E_MALFORMED when, and
       only when, its run reads and holds a zero byte; rest never fails on a live reader;
     - on success, the bytes consumed and the value: the value read from them, a run's span starting after its
       length, bytes' span of the count asked for; and the value written back gives the bytes consumed;
     - on failure, a zero value, the position where it was, and a reader that stays frozen;
     - the prefix rule a stream relies on to read again when more bytes arrive: for a read that consumed k bytes,
       a reader over the first m < k of them gives KPNP_E_SHORT at position 0; a prefix never succeeds where the
       whole fails, and a prefix that gives KPNP_E_MALFORMED or KPNP_E_LIMIT gives the same as the whole.
   The write-back operation draws a value of each kind from the data, writes it, reads it back and must get it
   again; with one byte less room the write must fail and write nothing.

   After a read fails, a new reader starts over the rest of the data so that later operations still run: at the
   same position after KPNP_E_SHORT (a smaller read may still fit), one byte on after KPNP_E_MALFORMED or
   KPNP_E_LIMIT. A broken rule aborts, which the fuzzer reports as a crash.

   The same entry point is linked into the libFuzzer binary fuzz_reader (clang-fuzz) and into the smoke test every
   preset runs (fuzz_smoke_main.c). */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "base/kpnp_bytes.h"

#define MAX_INPUT 4096u
#define MAX_OPS 64u
#define PREFIX_MAX 40u /* prefixes tried after a failed read: past the longest group form, 37 bytes */
#define WRITE_RUN_MAX 600u
#define WRITE_BITS_BYTES 33u /* 264 bits drawn: past the 259 a bit string holds */
#define GROUP_MASK 0x7Fu
#define GROUP_MORE 0x80u

#define CHECK(c) \
	do { \
		if (!(c)) { \
			check_failed(__LINE__, #c); \
		} \
	} while (0)

static void check_failed(int line, const char *what)
{
	(void)fprintf(stderr, "fuzz_reader: line %d: %s\n", line, what);
	abort();
}

enum op {
	OP_U8, OP_U16, OP_U32, OP_VARINT, OP_ZIGZAG, OP_BITS, OP_RUN, OP_RUN_MAX, OP_STRING, OP_BYTES, OP_REST, OP_WRITE
};

/* The operation of each low nibble. The weights are explicit: the reads every message is built from (varint for
   type and length, run_max for the body, bit strings for record heads) and the write-back appear twice. */
static const uint8_t g_ops[16] = {
	OP_U8, OP_U16, OP_U32, OP_VARINT, OP_ZIGZAG, OP_BITS, OP_RUN, OP_RUN_MAX,
	OP_STRING, OP_BYTES, OP_REST, OP_WRITE, OP_VARINT, OP_RUN_MAX, OP_BITS, OP_WRITE,
};

/* run_max's limit for each high nibble: the edges of one and two length bytes, and none. */
static const uint64_t g_limits[16] = {
	0u, 1u, 2u, 3u, 4u, 7u, 8u, 15u, 16u, 31u, 127u, 128u, 255u, 300u, 4096u, UINT64_MAX,
};

/* bytes' count for each high nibble. */
static const size_t g_counts[16] = {0u, 1u, 2u, 3u, 4u, 5u, 7u, 8u, 9u, 15u, 16u, 17u, 31u, 64u, 255u, 4096u};

/* What a read gave: its result, the reader's position after it, and its value. */
typedef struct outcome {
	kpnp_result err;
	size_t pos;
	uint64_t v;
	int64_t z;
	kpnp_span s;
	kpnp_bits b;
} outcome;

/* A read: the operation and its argument, at p[0..left) (the reader's position and the bytes after it). */
typedef struct read_at {
	const uint8_t *p;
	size_t left;
	unsigned op;
	unsigned arg;
} read_at;

/* What the contract says a read at p[0..left) gives: the result, the bytes consumed, and the varint's value or the
   run's length. */
typedef struct expect {
	kpnp_result err;
	size_t used;
	uint64_t len;
} expect;

/* The bytes a read consumed, written again (MAX_INPUT: no read consumes more than the input). */
static uint8_t g_again[MAX_INPUT];
/* The value the write-back drew, written, and the same write with one byte less room. */
static uint8_t g_wrote[WRITE_RUN_MAX + KPNP_VARINT_MAX_BYTES];
static uint8_t g_short[WRITE_RUN_MAX + KPNP_VARINT_MAX_BYTES];
static uint8_t g_text[WRITE_RUN_MAX];

/* ---- the contract, apart from the reader ---- */

/* Seven-bit groups at p[0..left) as 6.1 and kpnp_bytes.h read them: the number of bytes, or the error. A form that
   needs a byte past max_bytes, a last allowed byte with value bits above last_max, and a zero byte after the first
   are KPNP_E_MALFORMED; input that ends while the continuation bit is set is KPNP_E_SHORT. */
static kpnp_result model_groups(const uint8_t *p, size_t left, size_t max_bytes, unsigned last_max, size_t *len)
{
	size_t k;

	*len = 0;
	for (k = 0; k < max_bytes; k++) {
		if (k == left) {
			return KPNP_E_SHORT;
		}
		if ((k + 1u == max_bytes && (p[k] & GROUP_MASK) > last_max) || (k > 0u && p[k] == 0u)) {
			return KPNP_E_MALFORMED;
		}
		if ((p[k] & GROUP_MORE) == 0u) {
			*len = k + 1u;
			return KPNP_OK;
		}
	}
	return KPNP_E_MALFORMED;
}

static uint64_t model_varint(const uint8_t *p, size_t len)
{
	uint64_t v = 0;
	size_t k;

	for (k = 0; k < len; k++) {
		v |= (uint64_t)(p[k] & GROUP_MASK) << (7u * k);
	}
	return v;
}

/* The 64-bit integer of the same bits as u, without a conversion the language leaves to the implementation. */
static int64_t signed_of(uint64_t u)
{
	if (u <= (uint64_t)INT64_MAX) {
		return (int64_t)u;
	}
	return -(int64_t)(~u) - 1;
}

/* 6.1: the integer whose zigzag form is u: u >> 1, with every bit flipped when u is odd. */
static int64_t model_zigzag(uint64_t u)
{
	uint64_t m = u >> 1;

	return signed_of((u & 1u) != 0u ? ~m : m);
}

static size_t need_of(unsigned op, unsigned arg)
{
	switch (op) {
	case OP_U8:
		return 1u;
	case OP_U16:
		return 2u;
	case OP_U32:
		return 4u;
	default:
		return g_counts[arg];
	}
}

/* A run, run_max or string: the length comes from kpnp_read_varint on a copy of the reader. */
static expect model_run(const kpnp_reader *r, const read_at *a)
{
	expect e = {KPNP_OK, 0u, 0u};
	kpnp_reader copy = *r;
	size_t head;

	e.len = kpnp_read_varint(&copy);
	e.err = kpnp_reader_result(&copy);
	if (e.err != KPNP_OK) {
		return e;
	}
	head = kpnp_reader_pos(&copy) - kpnp_reader_pos(r);
	if (a->op == OP_RUN_MAX && e.len > g_limits[a->arg]) {
		e.err = KPNP_E_LIMIT;
	} else if (e.len > a->left - head) {
		e.err = KPNP_E_SHORT;
	} else if (a->op == OP_STRING && e.len > 0u && memchr(a->p + head, 0, (size_t)e.len) != NULL) {
		e.err = KPNP_E_MALFORMED;
	} else {
		e.used = head + (size_t)e.len;
	}
	return e;
}

static expect model(const kpnp_reader *r, const read_at *a)
{
	expect e = {KPNP_OK, 0u, 0u};

	switch (a->op) {
	case OP_VARINT:
	case OP_ZIGZAG:
		e.err = model_groups(a->p, a->left, KPNP_VARINT_MAX_BYTES, 1u, &e.used);
		e.len = model_varint(a->p, e.used);
		return e;
	case OP_BITS:
		e.err = model_groups(a->p, a->left, KPNP_BITSTR_MAX_BYTES, GROUP_MASK, &e.used);
		return e;
	case OP_RUN:
	case OP_RUN_MAX:
	case OP_STRING:
		return model_run(r, a);
	case OP_REST:
		e.used = a->left;
		return e;
	default:
		e.used = need_of(a->op, a->arg);
		if (a->left < e.used) {
			e.err = KPNP_E_SHORT;
			e.used = 0u;
		}
		return e;
	}
}

/* ---- the reads ---- */

static void read_op(kpnp_reader *r, unsigned op, unsigned arg, outcome *o)
{
	o->v = 0u;
	o->z = 0;
	o->s = kpnp_span_of(NULL, 0u);
	memset(&o->b, op == OP_BITS ? 0xA5 : 0, sizeof o->b);
	switch (op) {
	case OP_U8:
		o->v = kpnp_read_u8(r);
		break;
	case OP_U16:
		o->v = kpnp_read_u16le(r);
		break;
	case OP_U32:
		o->v = kpnp_read_u32le(r);
		break;
	case OP_VARINT:
		o->v = kpnp_read_varint(r);
		break;
	case OP_ZIGZAG:
		o->z = kpnp_read_zigzag(r);
		break;
	case OP_BITS:
		kpnp_read_bits(r, &o->b);
		break;
	case OP_RUN:
		o->s = kpnp_read_run(r);
		break;
	case OP_RUN_MAX:
		o->s = kpnp_read_run_max(r, g_limits[arg]);
		break;
	case OP_STRING:
		o->s = kpnp_read_string(r);
		break;
	case OP_BYTES:
		o->s = kpnp_read_bytes(r, g_counts[arg]);
		break;
	default:
		o->s = kpnp_read_rest(r);
		break;
	}
	o->err = kpnp_reader_result(r);
	o->pos = kpnp_reader_pos(r);
}

static bool bits_zero(const kpnp_bits *b)
{
	size_t i;

	for (i = 0; i < KPNP_BITS_WORDS; i++) {
		if (b->w[i] != 0u) {
			return false;
		}
	}
	return true;
}

/* A read that failed gives nothing. */
static void check_nothing(const outcome *o)
{
	CHECK(o->v == 0u && o->z == 0);
	CHECK(o->s.n == 0u);
	CHECK(bits_zero(&o->b));
}

/* The reader's own state after a read that began at pos0 over n bytes. */
static void check_bounds(const kpnp_reader *r, size_t n, size_t pos0)
{
	CHECK(r->n == n);
	CHECK(r->pos <= n && r->pos >= pos0);
	CHECK(kpnp_reader_pos(r) == r->pos);
	CHECK(kpnp_reader_left(r) == n - r->pos);
	CHECK(kpnp_reader_at_end(r) == (r->pos == n));
	if (kpnp_reader_result(r) != KPNP_OK) {
		CHECK(r->pos == pos0);
	}
}

/* An error stays and freezes the reader: the same read again, a byte, and the rest all give nothing. */
static void check_frozen(kpnp_reader *r, const read_at *a, kpnp_result err, size_t pos0)
{
	static const uint8_t after[] = {OP_U8, OP_REST};
	outcome o;
	size_t i;

	read_op(r, a->op, a->arg, &o);
	CHECK(o.err == err && o.pos == pos0);
	check_nothing(&o);
	for (i = 0; i < sizeof after; i++) {
		read_op(r, after[i], 0u, &o);
		CHECK(o.err == err && o.pos == pos0);
		check_nothing(&o);
	}
}

/* The bits of a bit string of len bytes at p, as 6.1 numbers them. */
static void check_bits_value(const uint8_t *p, size_t len, const kpnp_bits *b)
{
	size_t i;
	size_t high = kpnp_bits_highest(b);

	for (i = 0; i < KPNP_BITSTR_MAX_BITS; i++) {
		bool sent = i / 7u < len && ((p[i / 7u] >> (i % 7u)) & 1u) != 0u;

		CHECK(kpnp_bits_test(b, i) == sent);
	}
	CHECK(high <= KPNP_BITSTR_MAX_BITS);
	CHECK(high == 0u || kpnp_bits_test(b, high - 1u));
	CHECK(!kpnp_bits_test(b, high) && !kpnp_bits_test(b, KPNP_BITSTR_MAX_BITS));
}

/* The value written again must give the bytes the read consumed, p[0..used). */
static void check_again(const uint8_t *p, size_t used, unsigned op, const outcome *o)
{
	kpnp_writer w;

	kpnp_writer_init(&w, kpnp_mspan_of(g_again, used));
	switch (op) {
	case OP_U16:
		kpnp_write_u16le(&w, (uint16_t)o->v);
		break;
	case OP_U32:
		kpnp_write_u32le(&w, (uint32_t)o->v);
		break;
	case OP_VARINT:
		kpnp_write_varint(&w, o->v);
		break;
	case OP_ZIGZAG:
		kpnp_write_zigzag(&w, o->z);
		break;
	case OP_BITS:
		kpnp_write_bits(&w, &o->b);
		break;
	case OP_STRING:
		kpnp_write_string(&w, o->s);
		break;
	case OP_RUN:
	case OP_RUN_MAX:
		kpnp_write_run(&w, o->s);
		break;
	default:
		return; /* u8, bytes and rest: the value is the bytes, checked by check_value */
	}
	CHECK(kpnp_writer_result(&w) == KPNP_OK);
	CHECK(kpnp_writer_written(&w).n == used);
	CHECK(used == 0u || memcmp(g_again, p, used) == 0);
}

/* A span a read gave: n bytes starting at `at`, or empty. */
static void check_span(kpnp_span s, const uint8_t *at, size_t n)
{
	CHECK(s.n == n);
	if (n > 0u) {
		CHECK(s.p == at);
	}
}

/* A read that succeeded: the value is the one the consumed bytes p[0..e->used) hold. */
static void check_value(const read_at *a, const outcome *o, const expect *e)
{
	const uint8_t *p = a->p;

	switch (a->op) {
	case OP_U8:
		CHECK(o->v == p[0]);
		break;
	case OP_U16:
		CHECK(o->v == ((uint64_t)p[0] | (uint64_t)p[1] << 8));
		break;
	case OP_U32:
		CHECK(o->v == ((uint64_t)p[0] | (uint64_t)p[1] << 8 | (uint64_t)p[2] << 16 | (uint64_t)p[3] << 24));
		break;
	case OP_VARINT:
		CHECK(o->v == e->len);
		break;
	case OP_ZIGZAG:
		CHECK(o->z == model_zigzag(e->len));
		break;
	case OP_BITS:
		check_bits_value(p, e->used, &o->b);
		break;
	case OP_RUN:
	case OP_RUN_MAX:
	case OP_STRING:
		check_span(o->s, p + kpnp_varint_size(e->len), (size_t)e->len);
		CHECK(a->op != OP_RUN_MAX || o->s.n <= g_limits[a->arg]);
		CHECK(a->op != OP_STRING || !kpnp_span_has_zero(o->s));
		break;
	default: /* bytes and rest */
		check_span(o->s, p, e->used);
		break;
	}
}

/* The prefix rule (see the top of the file), for the read a whose whole gave `whole`, having consumed `used` bytes
   when it succeeded. */
static void check_prefixes(const read_at *a, const outcome *whole, size_t used)
{
	size_t top = a->left < PREFIX_MAX ? a->left : PREFIX_MAX;
	size_t m;

	if (a->op == OP_REST) {
		return; /* rest takes what there is: every prefix succeeds */
	}
	if (whole->err == KPNP_OK) {
		top = used;
	}
	for (m = 0; m < top; m++) {
		kpnp_reader r;
		outcome o;

		kpnp_reader_init(&r, kpnp_span_of(a->p, m));
		read_op(&r, a->op, a->arg, &o);
		CHECK(whole->err != KPNP_OK || o.err == KPNP_E_SHORT);
		CHECK(o.err != KPNP_OK || whole->err == KPNP_OK);
		CHECK(o.err == KPNP_OK || o.pos == 0u);
		if (o.err == KPNP_E_MALFORMED || o.err == KPNP_E_LIMIT) {
			CHECK(whole->err == o.err);
		}
	}
}

/* One read at the reader's position, whose bytes from there on are a->p[0..a->left); true when it succeeded. */
static bool one_read(kpnp_reader *r, const read_at *a)
{
	size_t pos0 = kpnp_reader_pos(r);
	size_t n = pos0 + a->left;
	expect e = model(r, a);
	outcome o;

	read_op(r, a->op, a->arg, &o);
	check_bounds(r, n, pos0);
	CHECK(o.err == e.err);
	if (o.err == KPNP_OK) {
		CHECK(o.pos - pos0 == e.used);
		check_value(a, &o, &e);
		check_again(a->p, e.used, a->op, &o);
	} else {
		check_nothing(&o);
		check_frozen(r, a, o.err, pos0);
	}
	check_prefixes(a, &o, e.used);
	return o.err == KPNP_OK;
}

/* ---- the write-back ---- */

/* A value drawn from the data p[0..left): little-endian, missing bytes zero. */
typedef struct drawn {
	unsigned kind;
	uint64_t v;
	kpnp_bits b;
	kpnp_span s;
} drawn;

static void draw(const read_at *a, drawn *d)
{
	const uint8_t *p = a->p;
	size_t left = a->left;
	size_t i;
	size_t bit_bytes = WRITE_BITS_BYTES;
	unsigned shift = left > 8u ? p[8] % 64u : 0u;

	d->kind = a->arg & 7u;
	d->v = 0u;
	for (i = 0; i < 8u && i < left; i++) {
		d->v |= (uint64_t)p[i] << (8u * i);
	}
	if ((a->arg & 8u) != 0u) {
		d->v >>= shift; /* smaller values, for the shorter forms */
		bit_bytes = shift % (WRITE_BITS_BYTES + 1u);
	}
	memset(&d->b, 0, sizeof d->b);
	for (i = 0; i < 8u * bit_bytes && i / 8u < left; i++) {
		if (((p[i / 8u] >> (i % 8u)) & 1u) != 0u) {
			kpnp_bits_set(&d->b, i);
		}
	}
	d->s = kpnp_span_of(p, (size_t)(d->v % WRITE_RUN_MAX) < left ? (size_t)(d->v % WRITE_RUN_MAX) : left);
	if (d->kind == 7u && d->s.n > 0u) {
		memcpy(g_text, d->s.p, d->s.n);
		for (i = 0; i < d->s.n; i++) {
			g_text[i] = g_text[i] == 0u ? 0x20u : g_text[i]; /* a string holds no zero byte */
		}
		d->s = kpnp_span_of(g_text, d->s.n);
	}
}

static const uint8_t g_read_of_kind[8] = {OP_U8, OP_U16, OP_U32, OP_VARINT, OP_ZIGZAG, OP_BITS, OP_RUN, OP_STRING};

static void write_drawn(kpnp_writer *w, const drawn *d)
{
	switch (d->kind) {
	case 0:
		kpnp_write_u8(w, (uint8_t)d->v);
		break;
	case 1:
		kpnp_write_u16le(w, (uint16_t)d->v);
		break;
	case 2:
		kpnp_write_u32le(w, (uint32_t)d->v);
		break;
	case 3:
		kpnp_write_varint(w, d->v);
		break;
	case 4:
		kpnp_write_zigzag(w, signed_of(d->v));
		break;
	case 5:
		kpnp_write_bits(w, &d->b);
		break;
	case 6:
		kpnp_write_run(w, d->s);
		break;
	default:
		kpnp_write_string(w, d->s);
		break;
	}
}

/* The value read back is the one drawn. */
static void check_back(const drawn *d, const outcome *o)
{
	static const uint64_t masks[3] = {0xFFu, 0xFFFFu, 0xFFFFFFFFu};

	switch (d->kind) {
	case 0:
	case 1:
	case 2:
		CHECK(o->v == (d->v & masks[d->kind]));
		break;
	case 3:
		CHECK(o->v == d->v);
		break;
	case 4:
		CHECK(o->z == signed_of(d->v));
		break;
	case 5:
		CHECK(memcmp(&o->b, &d->b, sizeof d->b) == 0);
		break;
	default:
		CHECK(o->s.n == d->s.n && (d->s.n == 0u || memcmp(o->s.p, d->s.p, d->s.n) == 0));
		break;
	}
}

/* Completeness: every value of each kind can be written, and reads back as itself; one byte less room fails and
   writes nothing. */
static void write_back(const read_at *a)
{
	kpnp_writer w;
	kpnp_reader r;
	kpnp_span wrote;
	outcome o;
	drawn d;

	draw(a, &d);
	kpnp_writer_init(&w, kpnp_mspan_of(g_wrote, sizeof g_wrote));
	write_drawn(&w, &d);
	CHECK(kpnp_writer_result(&w) == KPNP_OK);
	wrote = kpnp_writer_written(&w);
	CHECK(wrote.n > 0u);
	kpnp_reader_init(&r, wrote);
	read_op(&r, g_read_of_kind[d.kind], 0u, &o);
	CHECK(o.err == KPNP_OK && kpnp_reader_at_end(&r));
	check_back(&d, &o);

	kpnp_writer_init(&w, kpnp_mspan_of(g_short, wrote.n - 1u));
	write_drawn(&w, &d);
	CHECK(kpnp_writer_result(&w) == KPNP_E_BUFFER && kpnp_writer_written(&w).n == 0u);
}

/* ---- the run ---- */

static void run_ops(const uint8_t *data, size_t ndata, const uint8_t *ops, size_t nops)
{
	size_t base = 0;
	size_t i;
	kpnp_reader r;

	kpnp_reader_init(&r, kpnp_span_of(data, ndata));
	for (i = 0; i < nops; i++) {
		size_t pos0 = kpnp_reader_pos(&r);
		read_at a;

		a.p = data + base + pos0;
		a.left = kpnp_reader_left(&r);
		a.op = g_ops[ops[i] & 0x0Fu];
		a.arg = ops[i] >> 4;
		if (a.op == OP_WRITE) {
			write_back(&a);
			continue;
		}
		if (one_read(&r, &a)) {
			continue;
		}
		/* a new reader over the rest: the same position after KPNP_E_SHORT, one byte on after the others */
		base += pos0 + (kpnp_reader_result(&r) == KPNP_E_SHORT ? 0u : 1u);
		CHECK(base <= ndata);
		kpnp_reader_init(&r, kpnp_span_of(data + base, ndata - base));
	}
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	size_t nops;

	if (size == 0u || size > MAX_INPUT) {
		return 0;
	}
	nops = data[size - 1u];
	if (nops > MAX_OPS) {
		nops = MAX_OPS;
	}
	if (nops > size - 1u) {
		nops = size - 1u;
	}
	run_ops(data, size - 1u - nops, data + (size - 1u - nops), nops);
	return 0;
}
