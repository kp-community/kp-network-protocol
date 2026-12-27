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
#define KPNP_VERSION_MINOR 3u
#define KPNP_VERSION_PATCH 1u

/* The interface's two numbers. KPNP_API_VERSION is raised on every incompatible change of the interface (a member
   moved or retyped, a function removed or given another meaning), and KPNP_API_REVISION is then set back to zero.
   KPNP_API_REVISION is raised on every compatible addition (a function, a constant, a member at the end of a
   versioned struct, an event kind). A caller works with a library whose kpnp_api_version() equals the
   KPNP_API_VERSION it was built with and whose kpnp_api_revision() is at least the KPNP_API_REVISION it was built
   with; it makes that check once at start-up with kpnp_api_compatible (kpnp/kpnp.h). API v1 was frozen with
   KPNP_API_VERSION 1 and KPNP_API_REVISION 0, and the numbers count from that commit: kpnp/kpnp.h ("API v1") says
   which headers the promise covers and which parts are provisional, and tests/api/api_v1.lock.txt records what each
   revision holds. The library's version (KPNP_VERSION_MAJOR, _MINOR and _PATCH above) is separate and says nothing
   about the interface. KPNP_API_REVISION 2 adds the field flag KPNP_FIELD_FRESH (kpnp/types.h) and, at the end of
   kpnp_server_event, the snapshot the client held when it sent an INPUT (acked, acked_tick, acked_known); a level
   that states entity_capacity takes any count up to it. KPNP_API_REVISION 3 adds the messages of an extension's block
   (kpnp_server_ext_send, kpnp_client_ext_send, the EXT_MESSAGE events, the demo player's list of extensions), the
   mark of a row whose fresh fields changed (kpnp_rows.afresh), and states which calls change the connections due and
   the wake time. */
#define KPNP_API_VERSION 1u
#define KPNP_API_REVISION 3u

/* The library's version: major << 16 | minor << 8 | patch. */
KPNP_API uint32_t kpnp_version(void);

/* The interface version the library was built with (KPNP_API_VERSION). */
KPNP_API uint32_t kpnp_api_version(void);

/* The interface revision the library was built with (KPNP_API_REVISION). */
KPNP_API uint32_t kpnp_api_revision(void);

#ifdef __cplusplus
}
#endif

#endif /* KPNP_VERSION_H */
