/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The library's own side of kpnp/diag.h: whether a code becomes an event, and the one place that checks and fills
   a kpnp_conn_stats the caller gave to be filled. */

#ifndef KPNP_DIAG_PRIV_H
#define KPNP_DIAG_PRIV_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "kpnp/diag.h"

/* The greatest code this library knows: kpnp_diag_count(), as a constant for arrays indexed by code. */
#define KPNP_DIAG_LAST KPNP_DIAG_OWN_FAULT

/* Whether a code becomes an event: every kind but KPNP_DIAGK_COUNT_ONLY; false for an unknown code. */
bool kpnp_diag_is_event(uint32_t diag);

/* The size of a kpnp_conn_stats the library accepts from a caller that was built with v1 to now bytes of it: the
   input rule (v1 <= size <= now, else KPNP_E_STRUCT_SIZE), and a multiple of 8, so that a member wholly within the
   size needs no code. */
kpnp_result kpnp_stats_size_ok(uint32_t size, size_t v1, size_t now);

/* kpnp_stats_size_ok for the first version of the struct (a multiple of 8) and the struct this library holds. */
kpnp_result kpnp_stats_check(uint32_t size);

/* Fills out from src, the library's own statistics, for a caller built with v1 to now bytes of the struct: the size
   bytes out->size names, and no byte beyond. A size the input rule refuses is its result and out is untouched; the
   size member stays what the caller set and the pad is zero. */
kpnp_result kpnp_stats_fill(kpnp_conn_stats *out, const kpnp_conn_stats *src, size_t v1, size_t now);

#endif /* KPNP_DIAG_PRIV_H */
