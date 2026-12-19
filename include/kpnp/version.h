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

#ifndef KPNP_VERSION_H
#define KPNP_VERSION_H

#include <stdint.h>

#include "kpnp/export.h"

#ifdef __cplusplus
extern "C" {
#endif

#define KPNP_VERSION_MAJOR 0u
#define KPNP_VERSION_MINOR 1u
#define KPNP_VERSION_PATCH 0u

/* Raised on every incompatible change of the interface. A caller built against one header checks that the library
   it runs with reports the same number. */
#define KPNP_API_VERSION 1u

/* The library's version: major << 16 | minor << 8 | patch. */
KPNP_API uint32_t kpnp_version(void);

/* The interface version the library was built with (KPNP_API_VERSION). */
KPNP_API uint32_t kpnp_api_version(void);

#ifdef __cplusplus
}
#endif

#endif /* KPNP_VERSION_H */
