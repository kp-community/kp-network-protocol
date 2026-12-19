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

#ifndef KPNP_CODEC_FRAME_H
#define KPNP_CODEC_FRAME_H

/* 6.2: messages in a datagram or a stream run: a type, a length and a body, one after the other. */

#include <stddef.h>
#include <stdint.h>

#include "kpnp/export.h"
#include "kpnp/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* One message: its type and its body, which points into the bytes that were framed. */
typedef struct kpnp_msg_view {
	uint32_t size;
	uint32_t pad;
	kpnp_msg_type type;
	kpnp_span body;
} kpnp_msg_view;

/* A walk over the messages of one run of bytes: rest is what is left to read. The walk has the same form as
   kpnp_stuffed_iter's. */
typedef struct kpnp_frame_iter {
	uint32_t size;
	uint32_t pad;
	kpnp_span rest;
} kpnp_frame_iter;

/* 6.2: checks the whole run before anything in it is applied; *count is the number of messages. */
KPNP_API kpnp_result kpnp_frame_check(kpnp_span messages, size_t *count);
/* Starts a walk over messages. The caller sets it->size and it->pad (zero); begin checks them as every function
   checks a struct, and sets rest. */
KPNP_API kpnp_result kpnp_frame_begin(kpnp_frame_iter *it, kpnp_span messages);
/* The next message, or KPNP_EMPTY at the end. The caller sets m->size. */
KPNP_API kpnp_result kpnp_frame_next(kpnp_frame_iter *it, kpnp_msg_view *m);
/* 6.2: writes one message at the start of out; *len is the bytes written. */
KPNP_API kpnp_result kpnp_frame_write(kpnp_msg_type t, kpnp_span body, kpnp_mspan out, size_t *len);

#ifdef __cplusplus
}
#endif

#endif /* KPNP_CODEC_FRAME_H */
