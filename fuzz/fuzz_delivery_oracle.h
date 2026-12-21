/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Shared independent oracle helpers for the delivery fuzz targets (fuzz_ackwin, fuzz_streams, fuzz_pacing,
   fuzz_delivery, fuzz_delivery_pair). Nothing here calls libkpnp's codecs or state machines: the bytes, varints,
   bounds, and sliding receive window are implemented directly from KP-RFC 0003. */

#ifndef KPNP_FUZZ_DELIVERY_ORACLE_H
#define KPNP_FUZZ_DELIVERY_ORACLE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "base/kpnp_seq.h"

#define FZ_ACK_BITS 32u

typedef struct fz_cursor {
	const uint8_t *p;
	size_t n;
	size_t at;
} fz_cursor;

static inline bool fz_cur_u8(fz_cursor *c, uint8_t *out)
{
	if (c->at >= c->n) {
		return false;
	}
	*out = c->p[c->at++];
	return true;
}

static inline bool fz_cur_u16(fz_cursor *c, uint16_t *out)
{
	uint8_t lo;
	uint8_t hi;

	if (!fz_cur_u8(c, &lo) || !fz_cur_u8(c, &hi)) {
		return false;
	}
	*out = (uint16_t)((uint32_t)lo | ((uint32_t)hi << 8));
	return true;
}

static inline uint64_t fz_sat_add(uint64_t a, uint64_t b)
{
	return b > UINT64_MAX - a ? UINT64_MAX : a + b;
}

static inline size_t fz_put_varint(uint8_t *out, uint64_t v)
{
	size_t n = 0u;

	while (v >= 0x80u) {
		out[n++] = (uint8_t)((v & 0x7Fu) | 0x80u);
		v >>= 7;
	}
	out[n++] = (uint8_t)v;
	return n;
}

static inline bool fz_get_varint(const uint8_t *p, size_t n, size_t *pos, uint64_t *out)
{
	uint64_t v = 0u;
	uint32_t shift = 0u;
	size_t start = *pos;

	while (*pos < n && shift <= 63u) {
		uint8_t b = p[(*pos)++];

		if (shift == 63u && b > 1u) {
			return false;
		}
		v |= (uint64_t)(b & 0x7Fu) << shift;
		if (b < 0x80u) {
			if (*pos - start > 1u && b == 0u) {
				return false;
			}
			*out = v;
			return true;
		}
		shift += 7u;
	}
	return false;
}

static inline uint16_t fz_get_u16le(const uint8_t *p)
{
	return (uint16_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8));
}

static inline uint32_t fz_get_u32le(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline void fz_put_u16le(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)(v & 0xFFu);
	p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static inline void fz_put_u32le(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v & 0xFFu);
	p[1] = (uint8_t)((v >> 8) & 0xFFu);
	p[2] = (uint8_t)((v >> 16) & 0xFFu);
	p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

/* Independent sliding receive-window model (Section 5.3). */
typedef struct fz_rx_win {
	bool any;
	uint64_t highest;
	uint32_t bits; /* bit i set iff (highest - 1 - i) was received */
} fz_rx_win;

static inline kpnp_rx_class fz_rx_classify(const fz_rx_win *m, uint16_t s)
{
	uint16_t diff;

	if (!m->any) {
		return KPNP_RX_NEWER;
	}
	diff = (uint16_t)(s - (uint16_t)(m->highest & 0xFFFFu));
	if (diff == 0u) {
		return KPNP_RX_DUPLICATE;
	}
	if (diff < 0x8000u) {
		return KPNP_RX_NEWER;
	}
	diff = (uint16_t)((uint16_t)(m->highest & 0xFFFFu) - s);
	if (diff > FZ_ACK_BITS) {
		return KPNP_RX_TOO_OLD;
	}
	return ((m->bits >> (diff - 1u)) & 1u) != 0u ? KPNP_RX_DUPLICATE : KPNP_RX_OLDER;
}

static inline void fz_rx_record(fz_rx_win *m, uint16_t s)
{
	kpnp_rx_class cls = fz_rx_classify(m, s);
	uint16_t diff;

	if (!m->any) {
		m->any = true;
		m->highest = s;
		m->bits = 0u;
		return;
	}
	if (cls == KPNP_RX_DUPLICATE || cls == KPNP_RX_TOO_OLD) {
		return;
	}
	if (cls == KPNP_RX_NEWER) {
		diff = (uint16_t)(s - (uint16_t)(m->highest & 0xFFFFu));
		if (diff >= 32u) {
			m->bits = diff == 32u ? (UINT32_C(1) << 31) : 0u;
		} else {
			m->bits = (m->bits << diff) | (UINT32_C(1) << (diff - 1u));
		}
		m->highest += diff;
		return;
	}
	diff = (uint16_t)((uint16_t)(m->highest & 0xFFFFu) - s);
	if (diff >= 1u && diff <= FZ_ACK_BITS) {
		m->bits |= UINT32_C(1) << (diff - 1u);
	}
}

/* Simple grow-position buffer writer for building test datagrams and messages. */
typedef struct fz_buf {
	uint8_t *p;
	size_t pos;
	size_t cap;
} fz_buf;

static inline bool fz_buf_append(fz_buf *b, const void *src, size_t len)
{
	if (len > b->cap - b->pos) {
		return false;
	}
	if (len > 0u) {
		memcpy(b->p + b->pos, src, len);
	}
	b->pos += len;
	return true;
}

#endif /* KPNP_FUZZ_DELIVERY_ORACLE_H */
