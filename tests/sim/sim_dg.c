/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The simulator's own reader of datagrams (declared in sim_oracle.h). It is written from Sections 5.1, 6.1, 6.2 and
   6.4 and shares nothing with the library's codecs, so that an oracle built on it checks the library and does not
   repeat it. */

#include <stddef.h>
#include <stdint.h>

#include "sim_oracle.h"

#define HEADER_BYTES 7u
#define ACK_BYTES 7u
#define FLAG_ACK 0x01u
#define VARINT_MAX_BYTES 10u
#define LOW_SEVEN 0x7Fu
#define MORE_BIT 0x80u

/* A varint as 6.1 gives it: the fewest bytes, at most ten, the tenth at most one. 1 and the value, or 0 when the
   bytes are malformed or the end cuts them short. */
static int get_varint(const uint8_t *p, size_t n, size_t *pos, uint64_t *v)
{
	uint64_t value = 0u;
	size_t used = 0u;

	while (*pos + used < n && used < VARINT_MAX_BYTES) {
		uint8_t b = p[*pos + used];

		if (used == VARINT_MAX_BYTES - 1u && b > 1u) {
			return 0;
		}
		value |= (uint64_t)(b & LOW_SEVEN) << (7u * used);
		used++;
		if ((b & MORE_BIT) == 0u) {
			if (used > 1u && b == 0u) {
				return 0;
			}
			*pos += used;
			*v = value;
			return 1;
		}
	}
	return 0;
}

size_t sim_varint_put(uint8_t *out, uint64_t v)
{
	size_t n = 0u;

	while (v >= MORE_BIT) {
		out[n++] = (uint8_t)((v & LOW_SEVEN) | MORE_BIT);
		v >>= 7u;
	}
	out[n++] = (uint8_t)v;
	return n;
}

static uint32_t le32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint16_t le16(const uint8_t *p)
{
	return (uint16_t)(p[0] | p[1] << 8);
}

int sim_dg_open(sim_dg *d, const uint8_t *p, size_t n)
{
	d->p = p;
	d->n = n;
	d->has_ack = 0;
	d->ack = 0u;
	d->bits = 0u;
	d->delay = 0u;
	if (n < HEADER_BYTES) {
		return 0;
	}
	d->flags = p[0];
	d->conn = le32(p + 1);
	d->seq = le16(p + 5);
	d->pos = HEADER_BYTES;
	if ((d->flags & FLAG_ACK) != 0u) {
		if (n < HEADER_BYTES + ACK_BYTES) {
			return 0;
		}
		d->has_ack = 1;
		d->ack = le16(p + 7);
		d->bits = le32(p + 9);
		d->delay = p[13];
		d->pos = HEADER_BYTES + ACK_BYTES;
	}
	return 1;
}

int sim_dg_next(sim_dg *d, sim_msg *m)
{
	uint64_t len;
	size_t pos = d->pos;

	if (pos >= d->n) {
		return 0;
	}
	if (!get_varint(d->p, d->n, &pos, &m->type) || !get_varint(d->p, d->n, &pos, &len)) {
		return -1;
	}
	if (len > d->n - pos) {
		return -1;
	}
	m->body = d->p + pos;
	m->len = (size_t)len;
	d->pos = pos + m->len;
	return 1;
}

int sim_msg_head(const uint8_t *p, size_t n, size_t *pos, uint64_t *type, uint64_t *len)
{
	size_t at = *pos;

	if (!get_varint(p, n, &at, type) || !get_varint(p, n, &at, len)) {
		return 0;
	}
	*pos = at;
	return 1;
}

int sim_stream_body(const sim_msg *m, uint64_t *stream, uint64_t *off, const uint8_t **data, size_t *n)
{
	size_t pos = 0u;

	if (!get_varint(m->body, m->len, &pos, stream) || !get_varint(m->body, m->len, &pos, off)) {
		return 0;
	}
	*data = m->body + pos;
	*n = m->len - pos;
	return 1;
}

int sim_close_text(const sim_msg *m, size_t *text_len)
{
	size_t pos = 0u;
	uint64_t reason;

	if (!get_varint(m->body, m->len, &pos, &reason)) {
		return 0;
	}
	*text_len = m->len - pos;
	return 1;
}
