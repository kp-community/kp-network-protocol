/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Private to the declaration codecs (kpnp_decl.c, kpnp_decl_class.c, kpnp_decl_write.c): not part of the library's interface. */

#ifndef KPNP_DECL_PRIVATE_H
#define KPNP_DECL_PRIVATE_H

#include <stdint.h>

#include "kpnp/codec/class.h"

/* 7.2: the CLASSDEF body of a compiled class, written from the class itself with no array of fields between; *len
   is 0 after any error. KPNP_E_INVALID: a NULL argument or a span with a length and no pointer; KPNP_E_BUFFER: the
   room is too small. */
kpnp_result kpnp_class_write(const kpnp_class *c, kpnp_mspan out, size_t *len);

/* 12.1, REQ-MANIFEST-006: adds n to *total when the sum stays within max_manifest, without overflow; else
   KPNP_E_LIMIT with *total unchanged (also when *total is already over). */
kpnp_result kpnp_manifest_total_add(uint64_t *total, uint64_t n, uint64_t max_manifest);

#endif /* KPNP_DECL_PRIVATE_H */
