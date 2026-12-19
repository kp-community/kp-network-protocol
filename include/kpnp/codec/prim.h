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

#ifndef KPNP_CODEC_PRIM_H
#define KPNP_CODEC_PRIM_H

/* 6.1: the primitives of the wire format, for tools. A value that is not in the one accepted form is an error, not
   a different value. */

#include <stddef.h>
#include <stdint.h>

#include "kpnp/export.h"
#include "kpnp/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 6.1: reads one varint from the start of in; *used is the bytes it took. */
KPNP_API kpnp_result kpnp_varint_decode(kpnp_span in, uint64_t *v, size_t *used);
/* 6.1: writes v as a varint at the start of out; *len is the bytes written. */
KPNP_API kpnp_result kpnp_varint_encode(uint64_t v, kpnp_mspan out, size_t *len);
/* 6.1: reads one zigzag varint from the start of in. */
KPNP_API kpnp_result kpnp_zigzag_decode(kpnp_span in, int64_t *v, size_t *used);
/* 6.1: writes v as a zigzag varint at the start of out. */
KPNP_API kpnp_result kpnp_zigzag_encode(int64_t v, kpnp_mspan out, size_t *len);

#ifdef __cplusplus
}
#endif

#endif /* KPNP_CODEC_PRIM_H */
