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

#ifndef KPNP_CODEC_GAMEBYTES_H
#define KPNP_CODEC_GAMEBYTES_H

/* 9.4: the stuffed text of protocol 32 (message 13) that a KPNP connection carries as game bytes, split into the
   commands it holds.

   The input contract of the splitter: text is the string of ONE protocol 32 stuffed-text message exactly as the
   engine's protocol 32 reader returns it, without its terminating zero byte. The engine finds the message boundary,
   not the library. The splitter never joins text across two messages: a command cut in two by the message boundary
   is two fragments, and each is classified alone. It never runs anything; it only classifies. The parts of 9.4 that
   the RFC leaves open (what text a "cmd" carries, an unterminated quote, an empty command, a "play" with no or
   several names) are decided before the splitter is implemented. */

#include <stddef.h>
#include <stdint.h>

#include "kpnp/export.h"
#include "kpnp/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The class of one command (kpnp_stuffed_cmd.action). */
enum { KPNP_STUFF_PLAY = 1, KPNP_STUFF_CMD = 2, KPNP_STUFF_DISCONNECT = 3, KPNP_STUFF_DISCARDED = 4 };

/* A walk over the commands of one stuffed-text message: rest is the text not yet split. The walk has the same
   form as kpnp_frame_iter's. */
typedef struct kpnp_stuffed_iter {
	uint32_t size;
	uint32_t pad;
	kpnp_span rest;
} kpnp_stuffed_iter;

/* One command: its class, its first word and the rest. */
typedef struct kpnp_stuffed_cmd {
	uint32_t size;
	uint32_t action;
	kpnp_span command;
	kpnp_span arg;
} kpnp_stuffed_cmd;

/* Starts a walk over the text of one message (see the contract above). The caller sets it->size and it->pad
   (zero); begin checks them as every function checks a struct, and sets rest. */
KPNP_API kpnp_result kpnp_stuffed_begin(kpnp_stuffed_iter *it, kpnp_span text);
/* The next command, or KPNP_EMPTY at the end. The caller sets out->size. */
KPNP_API kpnp_result kpnp_stuffed_next(kpnp_stuffed_iter *it, kpnp_stuffed_cmd *out);

#ifdef __cplusplus
}
#endif

#endif /* KPNP_CODEC_GAMEBYTES_H */
