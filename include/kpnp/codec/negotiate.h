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

#ifndef KPNP_CODEC_NEGOTIATE_H
#define KPNP_CODEC_NEGOTIATE_H

/* 4.1, 4.1.1: the connect request as a KPNP server reads it. The argument split is this library's one
   implementation of 4.1.1: the server's handling of a connect request (kpnp_server_connect of kpnp/kpnp.h) uses
   it, the splitter of the stuffed text of 9.4 will use it, and a tool can. Every span these functions give points
   into the bytes they were given. */

#include <stddef.h>
#include <stdint.h>

#include "kpnp/export.h"
#include "kpnp/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* A walk over the arguments of one line: rest is what is left to split. The walk has the same form as
   kpnp_frame_iter's. */
typedef struct kpnp_split_iter {
	uint32_t size;
	uint32_t pad;
	kpnp_span rest;
} kpnp_split_iter;

/* 4.1.1: starts a walk over the arguments of line. The caller sets it->size and it->pad (zero); begin checks them as
   every function checks a struct, and sets rest. */
KPNP_API kpnp_result kpnp_split_begin(kpnp_split_iter *it, kpnp_span line);

/* 4.1.1: the next argument, or KPNP_EMPTY at the end of the line. The bytes 0x01 to 0x20 separate arguments; "//"
   where an argument would begin ends the line; an argument that begins with a double quote runs to the next double
   quote (or to the end of the line) and *arg holds the bytes between them, so that two double quotes in a row are an
   empty argument, and the byte after the closing quote begins the next argument; any other argument runs to the
   next separator, a double quote inside it being an ordinary byte. Every other byte, 0x00 and 0x80 to 0xFF
   included, is an ordinary byte of an argument. */
KPNP_API kpnp_result kpnp_split_next(kpnp_split_iter *it, kpnp_span *arg);

/* 4.1: the connect word of a request (the UDP payload, a connectionless packet of protocol 32). Its line is the
   bytes after the four bytes of all ones that begin request, up to the first line feed, zero byte or byte 0xFF, or
   to the end of the payload when it holds none of them; the word is the first argument of the line, from the fifth
   onward, that begins with "kpnp=" (the command name "connect" is not counted: the protocol number is the first
   argument and the user information string the fourth). KPNP_OK with *word that argument, "kpnp=" included;
   KPNP_EMPTY when there is none; KPNP_E_MALFORMED when request does not begin with four bytes of all ones.
   Whether the word matches the grammar of 4.1 is not judged here: a word that does not is treated as absent by the
   server, and any later argument that begins with "kpnp=" is ignored all the same. */
KPNP_API kpnp_result kpnp_connect_word_find(kpnp_span request, kpnp_span *word);

#ifdef __cplusplus
}
#endif

#endif /* KPNP_CODEC_NEGOTIATE_H */
