/* SPDX-License-Identifier: GPL-2.0-or-later */
/* kpnp_test_demo.h: a demo file for tests, written and read through the codec of kpnp/codec/demofmt.h. */

#include "kpnp_test_demo.h"

#include <string.h>

#include "kpnp/codec/prim.h"

/* The most a record's header takes: three varints of at most KPNP_VARINT_MAX_BYTES bytes. */
#define HEAD_MAX (3u * KPNP_VARINT_MAX_BYTES)

/* The most the HELLO of a side takes (4.5). */
#define HELLO_MAX KPNP_HELLO_BODY_MAX

static kpnp_mspan room(const kpnp_test_demo *d)
{
	return kpnp_mspan_of(d->buf + d->len, d->cap - d->len);
}

void kpnp_test_demo_init(kpnp_test_demo *d, uint8_t *buf, size_t cap)
{
	size_t n = 0u;

	memset(d, 0, sizeof *d);
	d->buf = buf;
	d->cap = cap;
	d->failed = kpnp_demo_signature_write(kpnp_mspan_of(buf, cap), &n) != KPNP_OK;
	d->len = d->failed ? 0u : n;
}

void kpnp_test_demo_record(kpnp_test_demo *d, uint64_t kind, uint64_t time_us, kpnp_span body)
{
	kpnp_demo_record r;
	size_t n = 0u;

	if (d->failed) {
		return;
	}
	memset(&r, 0, sizeof r);
	r.size = (uint32_t)sizeof r;
	r.kind = kind;
	r.time_us = time_us;
	r.body = body;
	if (kpnp_demo_record_write(&r, room(d), &n) != KPNP_OK) {
		d->failed = true;
		return;
	}
	d->len += n;
}

void kpnp_test_demo_hellos(kpnp_test_demo *d, const kpnp_hello *client, const kpnp_hello *server)
{
	uint8_t body[HELLO_MAX];
	size_t n = 0u;

	if (kpnp_hello_write(client, KPNP_FROM_CLIENT, kpnp_mspan_of(body, sizeof body), &n) != KPNP_OK) {
		d->failed = true;
		return;
	}
	kpnp_test_demo_record(d, 1u, 0u, kpnp_span_of(body, n));
	if (kpnp_hello_write(server, KPNP_FROM_SERVER, kpnp_mspan_of(body, sizeof body), &n) != KPNP_OK) {
		d->failed = true;
		return;
	}
	kpnp_test_demo_record(d, 2u, 0u, kpnp_span_of(body, n));
}

/* The messages framed into the room after where a header goes, so that the record needs no second buffer: *n is
   their bytes. */
static bool frame_all(const kpnp_test_demo *d, const kpnp_test_msg *m, size_t count, size_t *n)
{
	size_t at = HEAD_MAX;
	size_t i;

	if (d->cap - d->len < HEAD_MAX) {
		return false;
	}
	for (i = 0u; i < count; i++) {
		size_t used = 0u;

		if (kpnp_frame_write(m[i].type, m[i].body, kpnp_mspan_of(d->buf + d->len + at, d->cap - d->len - at), &used) !=
		    KPNP_OK) {
			return false;
		}
		at += used;
	}
	*n = at - HEAD_MAX;
	return true;
}

void kpnp_test_demo_msgs(kpnp_test_demo *d, uint64_t kind, uint64_t time_us, const kpnp_test_msg *m, size_t n)
{
	uint8_t head[HEAD_MAX];
	size_t used = 0u;
	size_t body = 0u;
	size_t one;

	if (d->failed) {
		return;
	}
	if (!frame_all(d, m, n, &body)) {
		d->failed = true;
		return;
	}
	one = 0u;
	(void)kpnp_varint_encode(kind, kpnp_mspan_of(head, sizeof head), &one);
	used = one;
	(void)kpnp_varint_encode(time_us, kpnp_mspan_of(head + used, sizeof head - used), &one);
	used += one;
	(void)kpnp_varint_encode(body, kpnp_mspan_of(head + used, sizeof head - used), &one);
	used += one;
	memmove(d->buf + d->len + used, d->buf + d->len + HEAD_MAX, body);
	memcpy(d->buf + d->len, head, used);
	d->len += used + body;
}

void kpnp_test_demo_end(kpnp_test_demo *d, uint64_t time_us)
{
	kpnp_test_demo_record(d, KPNP_DEMO_KIND_END, time_us, kpnp_span_of(NULL, 0u));
}

bool kpnp_test_demo_at(kpnp_span file, size_t i, kpnp_demo_record *out)
{
	kpnp_demo_iter it;
	size_t k;

	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	if (kpnp_demo_begin(&it, file) != KPNP_OK) {
		return false;
	}
	out->size = (uint32_t)sizeof *out;
	for (k = 0u; k <= i; k++) {
		if (kpnp_demo_next(&it, out) != KPNP_OK) {
			return false;
		}
	}
	return true;
}

size_t kpnp_test_demo_count(kpnp_span file)
{
	kpnp_demo_iter it;
	kpnp_demo_record r;
	size_t n = 0u;

	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	memset(&r, 0, sizeof r);
	r.size = (uint32_t)sizeof r;
	if (kpnp_demo_begin(&it, file) != KPNP_OK) {
		return 0u;
	}
	while (kpnp_demo_next(&it, &r) == KPNP_OK) {
		n++;
	}
	return n;
}

size_t kpnp_test_demo_msgs_of(const kpnp_demo_record *r, uint64_t max_message, kpnp_test_msg *out, size_t cap)
{
	kpnp_span rest = r->body;
	size_t n = 0u;

	while (n < cap && rest.n > 0u) {
		kpnp_msg_view v;
		size_t used = 0u;

		memset(&v, 0, sizeof v);
		v.size = (uint32_t)sizeof v;
		if (kpnp_frame_stream_next(rest, max_message, &v, &used) != KPNP_OK) {
			break;
		}
		out[n].type = v.type;
		out[n].body = v.body;
		n++;
		rest = kpnp_span_of(rest.p + used, rest.n - used);
	}
	return n;
}
