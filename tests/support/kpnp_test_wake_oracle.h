/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The scan of a server's connections for its wake time and its due list, and the comparison of that scan with the
   answers kpnp_server_wake and kpnp_server_due give from what the server keeps between calls (5.5). The scan works
   out each live slot's wake with kpnp_srv_slot_wake and calls nothing of the interface, so it can run at any step
   without changing what the server keeps; the comparison calls the interface, which refreshes what the server
   keeps, so a test that wants several changes to wait for one refresh compares at a cadence, not at every step.
   INTERNAL users only: it reads the server's struct. Not part of the library. */

#ifndef KPNP_TEST_WAKE_ORACLE_H
#define KPNP_TEST_WAKE_ORACLE_H

#include <stdbool.h>
#include <stddef.h>

#include "kpnp/kpnp.h"

/* The due identifiers a scan keeps (a count above it is kept, the identifiers past it are not). */
#define KTO_IDS 64u

typedef struct kto_answer {
	kpnp_time_us wake;         /* the least wake of the live slots; never when there is none */
	size_t n;                  /* the slots due at the time asked */
	kpnp_conn_id ids[KTO_IDS]; /* the first min(n, KTO_IDS) of them, in slot order */
} kto_answer;

/* The wake and the slots due at now, by a scan of every live slot. Pure. */
void kto_scan(const kpnp_server *s, kpnp_time_us now, kto_answer *out);

/* The scan against kpnp_server_wake and kpnp_server_due at now, at the wake time and one microsecond before it and
   at KPNP_TIME_NEVER, each with a capacity of the full count (at most KTO_IDS) and with 0, 1 and one less than the
   full count; the places of the list past the capacity must be left as they were. A time before the server's is
   not asked (kpnp_server_due refuses it, which unit.server_wake's argument case shows). True when every answer is
   the scan's; else false, and the first difference as text in why (when why_n is above 0). */
bool kto_compare(const kpnp_server *s, kpnp_time_us now, char *why, size_t why_n);

/* kto_compare with its first difference printed on stderr, for a harness that only stops on false (a fuzz target's
   CHECK). */
bool kto_check(const kpnp_server *s, kpnp_time_us now);

#endif /* KPNP_TEST_WAKE_ORACLE_H */
