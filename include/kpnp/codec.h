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

#ifndef KPNP_CODEC_H
#define KPNP_CODEC_H

/* The codecs, for tools that read or write bytes without a connection: test vector generators, packet dumpers,
   fuzzers. Each codec has its own header under kpnp/codec/; this one includes them all. The functions check their
   arguments as the endpoint functions of kpnp/kpnp.h do and return a kpnp_result. */

#include "kpnp/codec/prim.h"
#include "kpnp/codec/header.h"
#include "kpnp/codec/frame.h"
#include "kpnp/codec/gamebytes.h"
#include "kpnp/codec/negotiate.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Declarations that belong to no single codec go here, between the guards; each codec header has its own. */

#ifdef __cplusplus
}
#endif

#endif /* KPNP_CODEC_H */
