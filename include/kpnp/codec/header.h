/* SPDX-License-Identifier: MIT */
/*
 * Copyright (c) 2026 the libkpnp authors
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS
 * OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
 * FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS
 * IN THE SOFTWARE.
 */

#ifndef KPNP_CODEC_HEADER_H
#define KPNP_CODEC_HEADER_H

/* 5.1: the datagram header. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "kpnp/export.h"
#include "kpnp/types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct kpnp_header {
	uint32_t size;
	uint32_t flags;
	kpnp_conn_id conn;
	kpnp_seq16 seq;
	kpnp_seq16 ack;
	uint32_t has_ack;
	uint32_t ack_bits;
	uint32_t ack_delay_ms;
} kpnp_header;

/* 5.1: reads the header at the start of d; *header_len is its length. sealing_active tells whether the connection
   seals its datagrams (the header is then followed by the seal). The caller sets h->size. */
KPNP_API kpnp_result kpnp_header_decode(kpnp_span d, bool sealing_active, kpnp_header *h, size_t *header_len);
/* 5.1: writes h at the start of out; *len is the bytes written. */
KPNP_API kpnp_result kpnp_header_encode(const kpnp_header *h, kpnp_mspan out, size_t *len);

#ifdef __cplusplus
}
#endif

#endif /* KPNP_CODEC_HEADER_H */
