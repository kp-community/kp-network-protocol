/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The testee's literals and answers: the literals of vectors/README.md read from a request and written to a
   response, the lookups of a handler, and the mapping of a codec result to a status. */

#include <errno.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "testee.h"
#include "testee_io.h"

#define PATH_CHARS 160u
#define RUN_MAX (1u << 20)
#define SCRATCH_BYTES (1u << 20)

static const char digits[] = "0123456789ABCDEF";

struct tv_out {
	char *buf;
	size_t len;
	size_t cap;
	char prefix[64]; /* put before every path, with a slash; empty for none */
};

/* ---- reading a literal ---- */

static int digit_value(char c)
{
	const char *at = c == '\0' ? NULL : strchr(digits, c);

	return at == NULL ? -1 : (int)(at - digits);
}

/* An unsigned decimal number: digits only, and a value that fits. */
static bool parse_u64(const char *t, int base, uint64_t *v, const char **end)
{
	char *stop;
	unsigned long long n;
	int first = digit_value(t[0]);

	if (first < 0 || first >= base) {
		return false;
	}
	errno = 0;
	n = strtoull(t, &stop, base);
	if (errno != 0 || stop == t) {
		return false;
	}
	*v = n;
	*end = stop;
	return true;
}

/* Makes room for rep more bytes in *b, which holds n and has room for *cap. */
static bool grow(uint8_t **b, size_t *cap, size_t n, size_t rep)
{
	uint8_t *nb;

	if (n + rep > RUN_MAX) {
		return false;
	}
	if (n + rep <= *cap) {
		return true;
	}
	*cap = n + rep;
	nb = realloc(*b, *cap);
	if (nb == NULL) {
		return false;
	}
	*b = nb;
	return true;
}

static bool lit_hex(const char *t, tv_lit *l)
{
	size_t cap = strlen(t) / 2u + 1u;
	size_t n = 0;
	uint8_t *b = malloc(cap);

	l->form = TV_HEX;
	if (b == NULL) {
		return false;
	}
	for (t += 2; *t != '"'; t += (*t == ' ') ? 1 : 0) {
		int hi = digit_value(t[0]);
		int lo = hi < 0 ? -1 : digit_value(t[1]);
		uint64_t rep = 1;

		if (lo < 0 || hi > 15 || lo > 15) {
			break;
		}
		t += 2;
		if (*t == '*' && !parse_u64(t + 1, 10, &rep, &t)) {
			break;
		}
		if (rep == 0 || !grow(&b, &cap, n, (size_t)rep)) {
			break;
		}
		memset(b + n, hi * 16 + lo, (size_t)rep);
		n += (size_t)rep;
		if (*t != ' ' && *t != '"') {
			break;
		}
	}
	if (*t != '"' || t[1] != '\0') {
		free(b);
		return false;
	}
	l->bytes = b;
	l->n = n;
	return true;
}

static bool lit_str(const char *t, tv_lit *l)
{
	size_t n = 0;
	uint8_t *b = malloc(strlen(t) + 1u);

	if (b == NULL) {
		return false;
	}
	l->form = TV_STR;
	for (t++; *t != '"'; t++) {
		if (*t == '\0') {
			free(b);
			return false;
		}
		if (*t == '\\' && (t[1] == '"' || t[1] == '\\')) {
			b[n++] = (uint8_t)t[1];
			t++;
		} else if (*t == '\\' && t[1] == 'x' && digit_value(t[2]) >= 0 && digit_value(t[3]) >= 0) {
			b[n++] = (uint8_t)(digit_value(t[2]) * 16 + digit_value(t[3]));
			t += 3;
		} else {
			b[n++] = (uint8_t)*t;
		}
	}
	l->bytes = b;
	l->n = n;
	return t[1] == '\0';
}

/* A set of bit numbers, straight into the bit string; a member past its room is a fault. */
static bool lit_set(const char *t, tv_lit *l)
{
	l->form = TV_SET;
	for (t++; *t != '}'; t += (*t == ',') ? 1 : 0) {
		uint64_t m;

		if (!parse_u64(t, 10, &m, &t) || m >= (uint64_t)KPNP_BITS_WORDS * KPNP_BITS_WORD_BITS) {
			return false;
		}
		l->bits.w[m / KPNP_BITS_WORD_BITS] |= (uint64_t)1 << (m % KPNP_BITS_WORD_BITS);
		if (*t != ',' && *t != '}') {
			return false;
		}
	}
	return t[1] == '\0';
}

static bool lit_number(const char *t, tv_lit *l)
{
	const char *end;
	uint64_t mag;

	if (*t == '+' || *t == '-') {
		bool negative = *t == '-';

		if (!parse_u64(t + 1, 10, &mag, &end) || *end != '\0') {
			return false;
		}
		l->form = TV_SINT;
		l->s = negative ? (int64_t)(0 - mag) : (int64_t)mag;
		return true;
	}
	l->form = TV_UINT;
	if (t[0] == '0' && t[1] == 'x') { /* a 32-bit number of the delivery pipe: 0x and eight hex digits */
		return strlen(t) == 10u && parse_u64(t + 2, 16, &l->u, &end) && *end == '\0';
	}
	return parse_u64(t, 10, &l->u, &end) && *end == '\0';
}

bool tv_lit_parse(const char *t, tv_lit *l)
{
	const char *end;

	memset(l, 0, sizeof *l);
	if (strcmp(t, "none") == 0) {
		l->form = TV_NONE;
		return true;
	}
	if (t[0] == 'x' && t[1] == '"') {
		return lit_hex(t, l);
	}
	if (t[0] == '"') {
		return lit_str(t, l);
	}
	if (strncmp(t, "f32:", 4) == 0) {
		l->form = TV_F32;
		return strlen(t) == 12u && parse_u64(t + 4, 16, &l->u, &end) && *end == '\0';
	}
	if (t[0] == '{') {
		return lit_set(t, l);
	}
	if (t[0] == '+' || t[0] == '-' || (t[0] >= '0' && t[0] <= '9')) {
		return lit_number(t, l);
	}
	if (t[0] >= 'a' && t[0] <= 'z') {
		l->form = TV_SYM;
		l->n = strlen(t);
		l->bytes = malloc(l->n);
		if (l->bytes == NULL) {
			return false;
		}
		memcpy(l->bytes, t, l->n);
		return true;
	}
	return false;
}

void tv_lit_free(tv_lit *l)
{
	free(l->bytes);
	l->bytes = NULL;
	l->n = 0;
}

/* ---- lookups ---- */

const tv_param *tv_find(const tv_req *r, const char *path)
{
	size_t i;

	for (i = 0; i < r->nparams; i++) {
		if (strcmp(r->params[i].path, path) == 0) {
			return &r->params[i];
		}
	}
	return NULL;
}

static void vformat(char *buf, size_t n, const char *fmt, va_list ap)
{
	if (vsnprintf(buf, n, fmt, ap) < 0) {
		buf[0] = '\0';
	}
}

const tv_param *tv_findf(const tv_req *r, const char *fmt, ...)
{
	char path[PATH_CHARS];
	va_list ap;

	va_start(ap, fmt);
	vformat(path, sizeof path, fmt, ap);
	va_end(ap);
	return tv_find(r, path);
}

static bool get_u(const tv_param *p, uint64_t *v)
{
	if (p == NULL || p->lit.form != TV_UINT) {
		return false;
	}
	*v = p->lit.u;
	return true;
}

static bool get_bytes(const tv_param *p, kpnp_span *s)
{
	if (p == NULL || (p->lit.form != TV_HEX && p->lit.form != TV_STR)) {
		return false;
	}
	*s = kpnp_span_of(p->lit.bytes, p->lit.n);
	return true;
}

bool tv_get_u(const tv_req *r, const char *path, uint64_t *v)
{
	return get_u(tv_find(r, path), v);
}

bool tv_get_bytes(const tv_req *r, const char *path, kpnp_span *s)
{
	return get_bytes(tv_find(r, path), s);
}

#define PATHED(call)                                                                                                   \
	do {                                                                                                               \
		char path[PATH_CHARS];                                                                                         \
		va_list ap;                                                                                                    \
		va_start(ap, fmt);                                                                                             \
		vformat(path, sizeof path, fmt, ap);                                                                           \
		va_end(ap);                                                                                                    \
		call;                                                                                                          \
	} while (0)

bool tv_get_uf(const tv_req *r, uint64_t *v, const char *fmt, ...)
{
	bool found;

	PATHED(found = tv_get_u(r, path, v));
	return found;
}

bool tv_get_bytesf(const tv_req *r, kpnp_span *s, const char *fmt, ...)
{
	bool found;

	PATHED(found = tv_get_bytes(r, path, s));
	return found;
}

int tv_level_body_read(const tv_req *r, bool current_only, kpnp_span *body, kpnp_level_serial *level,
                       kpnp_span *rest, const char **outcome)
{
	int st = tv_need_bytes(r, body, outcome);
	kpnp_result res;

	if (st != TV_OK) {
		return st;
	}
	res = kpnp_serial_body_read(*body, level, rest);
	if (res == KPNP_OK && current_only && level->v != tv_level(r->ctx)) {
		*outcome = "ignore";
		return TV_REJECT;
	}
	return tv_status(res, KPNP_AT_BODY, outcome);
}

int tv_need_bytes(const tv_req *r, kpnp_span *s, const char **outcome)
{
	if (!tv_get_bytes(r, "bytes", s)) {
		return tv_errf(outcome, "the request has no bytes");
	}
	return TV_OK;
}

bool tv_from(const tv_req *r, kpnp_reg_from *from)
{
	if (r->from != NULL && strcmp(r->from, "client") == 0) {
		*from = KPNP_FROM_CLIENT;
		return true;
	}
	if (r->from != NULL && strcmp(r->from, "server") == 0) {
		*from = KPNP_FROM_SERVER;
		return true;
	}
	return false;
}

/* ---- the answer ---- */

tv_out *tv_out_open(void)
{
	return calloc(1, sizeof(tv_out));
}

void tv_out_close(tv_out *o)
{
	if (o != NULL) {
		free(o->buf);
		free(o);
	}
}

void tv_out_clear(tv_out *o)
{
	o->len = 0;
	o->prefix[0] = '\0';
}

int tv_out_prefix(tv_out *o, const char **outcome, const char *fmt, ...)
{
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vsnprintf(o->prefix, sizeof o->prefix, fmt, ap);
	va_end(ap);
	if (n < 0 || (size_t)n >= sizeof o->prefix) {
		o->prefix[0] = '\0';
		return tv_errf(outcome, "a path prefix of more than %u bytes", (unsigned)(sizeof o->prefix - 1u));
	}
	return TV_OK;
}

void tv_out_prefix_clear(tv_out *o)
{
	o->prefix[0] = '\0';
}

const char *tv_out_text(const tv_out *o, size_t *n)
{
	*n = o->len;
	return o->buf != NULL ? o->buf : "";
}

static void out_add(tv_out *o, const char *s, size_t n)
{
	if (o->len + n + 1u > o->cap) {
		size_t cap = o->cap == 0 ? 4096u : o->cap;
		char *nb;

		while (o->len + n + 1u > cap) {
			cap *= 2u;
		}
		nb = realloc(o->buf, cap);
		if (nb == NULL) {
			fputs("kpnp-testee: out of memory\n", stderr);
			exit(2);
		}
		o->buf = nb;
		o->cap = cap;
	}
	memcpy(o->buf + o->len, s, n);
	o->len += n;
	o->buf[o->len] = '\0';
}

static void out_str(tv_out *o, const char *s)
{
	out_add(o, s, strlen(s));
}

static void out_head(tv_out *o, const char *path)
{
	if (o->prefix[0] != '\0') {
		out_str(o, o->prefix);
		out_str(o, "/");
	}
	out_str(o, path);
	out_str(o, " = ");
}

static void out_line(tv_out *o, const char *path, const char *text)
{
	out_head(o, path);
	out_str(o, text);
	out_str(o, "\n");
}

void tv_put_uint(tv_out *o, const char *path, uint64_t v)
{
	char t[32];

	(void)snprintf(t, sizeof t, "%" PRIu64, v);
	out_line(o, path, t);
}

void tv_put_sint(tv_out *o, const char *path, int64_t v)
{
	char t[32];

	if (v < 0) {
		/* the magnitude, so that the lowest value needs no negation */
		(void)snprintf(t, sizeof t, "-%" PRIu64, (uint64_t)0 - (uint64_t)v);
	} else {
		(void)snprintf(t, sizeof t, "+%" PRIu64, (uint64_t)v);
	}
	out_line(o, path, t);
}

void tv_put_hex(tv_out *o, const char *path, kpnp_span s)
{
	size_t i;

	out_head(o, path);
	out_str(o, "x\"");
	for (i = 0; i < s.n; i++) {
		char t[3];

		t[0] = digits[s.p[i] >> 4];
		t[1] = digits[s.p[i] & 0xFu];
		t[2] = ' ';
		out_add(o, t, i + 1u < s.n ? 3u : 2u);
	}
	out_str(o, "\"\n");
}

void tv_put_str(tv_out *o, const char *path, kpnp_span s)
{
	size_t i;

	out_head(o, path);
	out_str(o, "\"");
	for (i = 0; i < s.n; i++) {
		uint8_t b = s.p[i];
		char t[4];

		if (b == '"' || b == '\\') {
			t[0] = '\\';
			t[1] = (char)b;
			out_add(o, t, 2u);
		} else if (b >= 0x20u && b <= 0x7Eu) {
			t[0] = (char)b;
			out_add(o, t, 1u);
		} else {
			t[0] = '\\';
			t[1] = 'x';
			t[2] = digits[b >> 4];
			t[3] = digits[b & 0xFu];
			out_add(o, t, 4u);
		}
	}
	out_str(o, "\"\n");
}

void tv_put_f32(tv_out *o, const char *path, uint32_t bits)
{
	char t[16];

	(void)snprintf(t, sizeof t, "f32:%08" PRIX32, bits);
	out_line(o, path, t);
}

void tv_put_set(tv_out *o, const char *path, const kpnp_bits *b)
{
	unsigned i;
	bool first = true;

	out_head(o, path);
	out_str(o, "{");
	for (i = 0; i < KPNP_BITS_WORDS * KPNP_BITS_WORD_BITS; i++) {
		if (tv_bit(b, i)) {
			char t[16];

			(void)snprintf(t, sizeof t, first ? "%u" : ",%u", i);
			out_str(o, t);
			first = false;
		}
	}
	out_str(o, "}\n");
}

void tv_put_sym(tv_out *o, const char *path, const char *word)
{
	out_line(o, path, word);
}

void tv_put_none(tv_out *o, const char *path)
{
	out_line(o, path, "none");
}

void tv_put_uintf(tv_out *o, uint64_t v, const char *fmt, ...)
{
	PATHED(tv_put_uint(o, path, v));
}

void tv_put_sintf(tv_out *o, int64_t v, const char *fmt, ...)
{
	PATHED(tv_put_sint(o, path, v));
}

void tv_put_hexf(tv_out *o, kpnp_span s, const char *fmt, ...)
{
	PATHED(tv_put_hex(o, path, s));
}

void tv_put_strf(tv_out *o, kpnp_span s, const char *fmt, ...)
{
	PATHED(tv_put_str(o, path, s));
}

void tv_put_f32f(tv_out *o, uint32_t bits, const char *fmt, ...)
{
	PATHED(tv_put_f32(o, path, bits));
}

void tv_put_symf(tv_out *o, const char *word, const char *fmt, ...)
{
	PATHED(tv_put_sym(o, path, word));
}

void tv_put_nonef(tv_out *o, const char *fmt, ...)
{
	PATHED(tv_put_none(o, path));
}

/* ---- results ---- */

int tv_errf(const char **outcome, const char *fmt, ...)
{
	static char text[256];
	va_list ap;

	va_start(ap, fmt);
	vformat(text, sizeof text, fmt, ap);
	va_end(ap);
	*outcome = text;
	return TV_ERROR;
}

int tv_status(kpnp_result r, uint32_t at, const char **outcome)
{
	kpnp_result o;

	if (r == KPNP_E_NOT_IMPLEMENTED) {
		return TV_UNSUPPORTED;
	}
	o = kpnp_codec_outcome(r, at);
	switch (o) {
	case KPNP_DISCARDED:
		*outcome = "discard";
		return TV_REJECT;
	case KPNP_WAIT:
		*outcome = "wait";
		return TV_REJECT;
	case KPNP_E_PROTOCOL:
		*outcome = "close 1";
		return TV_REJECT;
	default:
		break;
	}
	if (kpnp_ok(o)) {
		return TV_OK;
	}
	return tv_errf(outcome, "%s", kpnp_result_name(o));
}

int tv_enc_status(kpnp_result r, const char **outcome)
{
	if (r == KPNP_E_NOT_IMPLEMENTED) {
		return TV_UNSUPPORTED;
	}
	if (kpnp_ok(r)) {
		return TV_OK;
	}
	return tv_errf(outcome, "%s", kpnp_result_name(r));
}

int tv_answer_bytes(kpnp_result res, const uint8_t *buf, const size_t *len, tv_out *o,
                    const char **outcome)
{
	if (res != KPNP_OK) {
		return tv_enc_status(res, outcome);
	}
	tv_put_hex(o, "bytes", kpnp_span_of(buf, *len));
	return TV_OK;
}

uint8_t *tv_scratch(size_t *cap)
{
	static uint8_t block[SCRATCH_BYTES];

	*cap = sizeof block;
	return block;
}

int tv_encode_nothing(const tv_req *r, tv_out *o, const char **outcome)
{
	(void)r;
	(void)o;
	return tv_errf(outcome, "nothing to encode");
}
