/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The trace of the simulator (sim_trace.h). */

#include "sim_trace.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sim_expect.h"
#include "sim_oracle.h"

#define LINE_MAX_BYTES 600u
#define FIRST_CAP 4096u

void sim_trace_init(sim_trace *t)
{
	memset(t, 0, sizeof *t);
	kpnp_sha256_init(&t->ctx);
}

void sim_trace_free(sim_trace *t)
{
	free(t->buf);
	t->buf = NULL;
	t->len = 0u;
	t->cap = 0u;
}

/* Hashes and keeps n bytes. */
static void append(sim_trace *t, const char *text, size_t n)
{
	kpnp_span s;

	if (t->len + n > t->cap) {
		size_t cap = t->cap == 0u ? FIRST_CAP : t->cap;
		uint8_t *grown;

		while (cap < t->len + n) {
			cap *= 2u;
		}
		grown = realloc(t->buf, cap);
		if (grown == NULL) {
			t->failed = 1;
			return;
		}
		t->buf = grown;
		t->cap = cap;
	}
	memcpy(t->buf + t->len, text, n);
	t->len += n;
	s.p = (const uint8_t *)text;
	s.n = n;
	kpnp_sha256_update(&t->ctx, s);
}

void sim_trace_line(sim_trace *t, const char *fmt, ...)
{
	char line[LINE_MAX_BYTES];
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vsnprintf(line, sizeof line - 1u, fmt, ap);
	va_end(ap);
	if (n < 0) {
		t->failed = 1;
		return;
	}
	if ((size_t)n > sizeof line - 2u) {
		n = (int)(sizeof line - 2u);
	}
	line[n] = '\n';
	append(t, line, (size_t)n + 1u);
	t->lines++;
}

/* The messages of a datagram as the trace shows them, into text of at most size bytes. */
static size_t describe_messages(sim_dg *dg, char *text, size_t size)
{
	size_t used = 0u;
	sim_msg m;
	int r;

	text[0] = '\0';
	while ((r = sim_dg_next(dg, &m)) == 1 && used + 48u < size) {
		uint64_t stream, off;
		const uint8_t *data;
		size_t n;
		int w;

		if (m.type == 1u && sim_stream_body(&m, &stream, &off, &data, &n)) {
			w = snprintf(text + used, size - used, " S%" PRIu64 " %" PRIu64 "+%zu", stream, off, n);
		} else {
			w = snprintf(text + used, size - used, " D%" PRIu64 "/%zu", m.type, m.len);
		}
		used += w > 0 ? (size_t)w : 0u;
	}
	if (r < 0) {
		snprintf(text + used, size - used, " MALFORMED");
	}
	return used;
}

void sim_trace_datagram(sim_trace *t, uint64_t at, char from, const uint8_t *p, size_t n)
{
	sim_dg dg;
	char msgs[LINE_MAX_BYTES - 120u];
	char ack[40];

	if (!sim_dg_open(&dg, p, n)) {
		sim_trace_line(t, "t=%" PRIu64 " %c>%c len=%zu SHORT", at, from, from == 'c' ? 's' : 'c', n);
		return;
	}
	if (dg.has_ack) {
		snprintf(ack, sizeof ack, "ack=%u bits=%08" PRIx32 " delay=%u", (unsigned)dg.ack, dg.bits, (unsigned)dg.delay);
	} else {
		snprintf(ack, sizeof ack, "ack=-");
	}
	describe_messages(&dg, msgs, sizeof msgs);
	sim_trace_line(t, "t=%" PRIu64 " %c>%c seq=%u %s len=%zu%s", at, from, from == 'c' ? 's' : 'c', (unsigned)dg.seq, ack, n,
		msgs);
}

void sim_trace_summary(sim_trace *t, char side, const kpnp_conn_stats *st)
{
	uint32_t i;

	if (st == NULL) {
		return;
	}
	for (i = 0u; i < sim_stat_delivery_count(); i++) {
		sim_trace_line(t, "stats.%c.%s = %" PRIu64, side, sim_stat_name(i), sim_stat_value(st, i));
	}
}

void sim_trace_hash(sim_trace *t, char out[KPNP_SHA256_HEX_SIZE])
{
	kpnp_sha256 d = kpnp_sha256_final(&t->ctx);

	kpnp_sha256_hex(&d, out);
}

/* The next line of buf from pos: its end, or the end of buf. */
static size_t line_end(const uint8_t *buf, size_t len, size_t pos)
{
	while (pos < len && buf[pos] != '\n') {
		pos++;
	}
	return pos;
}

int sim_trace_first_diff(const uint8_t *a, size_t alen, const uint8_t *b, size_t blen, size_t *n)
{
	size_t pa = 0u;
	size_t pb = 0u;
	size_t line = 1u;

	while (pa < alen || pb < blen) {
		size_t ea = line_end(a, alen, pa);
		size_t eb = line_end(b, blen, pb);
		int same = pa < alen && pb < blen && ea - pa == eb - pb && memcmp(a + pa, b + pb, ea - pa) == 0;

		if (!same) {
			*n = line;
			return 1;
		}
		pa = ea + 1u;
		pb = eb + 1u;
		line++;
	}
	return 0;
}
