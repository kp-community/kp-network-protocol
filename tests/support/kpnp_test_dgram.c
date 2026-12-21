/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Datagram builders for the tests of the delivery layer (kpnp_test_dgram.h). */

#include "kpnp_test_dgram.h"

#include <string.h>

/* 6.1: a varint, seven bits at a time with the high bit set on all but the last byte; the shortest form. */
static size_t put_varint(uint8_t *out, uint64_t v)
{
	size_t n = 0u;

	while (v >= 0x80u) {
		out[n++] = (uint8_t)(v | 0x80u);
		v >>= 7;
	}
	out[n++] = (uint8_t)v;
	return n;
}

static void put_room(kpnp_dg *g, const void *bytes, size_t n)
{
	if (n > KPNP_DG_MAX - g->msgs_n) {
		n = KPNP_DG_MAX - g->msgs_n;
	}
	if (n > 0u) {
		memcpy(g->msgs + g->msgs_n, bytes, n);
	}
	g->msgs_n += n;
}

void kpnp_dg_start(kpnp_dg *g, uint32_t conn, uint16_t seq)
{
	memset(g, 0, sizeof *g);
	g->flags = 0x40u;
	g->conn = conn;
	g->seq = seq;
}

void kpnp_dg_acking(kpnp_dg *g, uint16_t ack, uint32_t bits, uint32_t delay_ms)
{
	g->flags = (uint8_t)(g->flags | 0x01u);
	g->ack = ack;
	g->ack_bits = bits;
	g->ack_delay_ms = delay_ms;
}

void kpnp_dg_flags(kpnp_dg *g, uint8_t flags)
{
	g->flags = flags;
}

size_t kpnp_dg_frame(uint8_t *out, uint64_t type, const void *body, size_t n)
{
	size_t at = put_varint(out, type);

	at += put_varint(out + at, n);
	if (n > 0u) {
		memcpy(out + at, body, n);
	}
	return at + n;
}

void kpnp_dg_msg(kpnp_dg *g, uint64_t type, const void *body, size_t n)
{
	uint8_t head[20];
	size_t h = put_varint(head, type);

	h += put_varint(head + h, n);
	put_room(g, head, h);
	put_room(g, body, n);
}

void kpnp_dg_stream(kpnp_dg *g, uint64_t stream, uint64_t off, const void *data, size_t n)
{
	uint8_t body[KPNP_DG_MAX];
	size_t at = put_varint(body, stream);

	at += put_varint(body + at, off);
	if (n > sizeof body - at) {
		n = sizeof body - at;
	}
	if (n > 0u) {
		memcpy(body + at, data, n);
	}
	kpnp_dg_msg(g, 1u, body, at + n);
}

void kpnp_dg_close(kpnp_dg *g, uint64_t reason, const void *text, size_t n)
{
	uint8_t body[KPNP_DG_MAX];
	size_t at = put_varint(body, reason);

	if (n > sizeof body - at) {
		n = sizeof body - at;
	}
	if (n > 0u) {
		memcpy(body + at, text, n);
	}
	kpnp_dg_msg(g, 7u, body, at + n);
}

void kpnp_dg_raw(kpnp_dg *g, const void *bytes, size_t n)
{
	put_room(g, bytes, n);
}

kpnp_span kpnp_dg_span(kpnp_dg *g)
{
	size_t n = 0u;

	g->out[n++] = g->flags;
	for (size_t i = 0u; i < 4u; i++) {
		g->out[n++] = (uint8_t)(g->conn >> (8u * i));
	}
	g->out[n++] = (uint8_t)g->seq;
	g->out[n++] = (uint8_t)(g->seq >> 8);
	if ((g->flags & 0x01u) != 0u) {
		g->out[n++] = (uint8_t)g->ack;
		g->out[n++] = (uint8_t)(g->ack >> 8);
		for (size_t i = 0u; i < 4u; i++) {
			g->out[n++] = (uint8_t)(g->ack_bits >> (8u * i));
		}
		g->out[n++] = (uint8_t)g->ack_delay_ms;
	}
	memcpy(g->out + n, g->msgs, g->msgs_n);
	return kpnp_span_of(g->out, n + g->msgs_n);
}
