/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A counting allocator (port K2) over malloc and free, for timing and for memory figures: it counts calls, releases
   and failures and the bytes live and at their peak, and does nothing else (no fill, no canaries, no table), so
   that an allocation costs what it costs in an engine. The test adapter (kpnp_test_alloc.h) fills, guards and
   quarantines blocks and scans a table of 4096 slots: right for oracles, wrong for timing.

   Used by: the endpoint simulator's lab mode (one for the server and one for each client), the micro benches and
   the lab's own test. Single-threaded, like the adapter. Not part of the library. */

#ifndef LAB_ALLOC_H
#define LAB_ALLOC_H

#include <stddef.h>
#include <stdint.h>

#include "kpnp/ports.h"

typedef struct lab_alloc {
	kpnp_allocator port; /* hand &a->port to the library */
	uint64_t calls, releases, failed;
	size_t live_bytes, peak_bytes;
	uint64_t calls_at_mark;
} lab_alloc;

/* Nothing live and nothing counted; honours any align the port allows. */
void lab_alloc_init(lab_alloc *a);

/* Starts counting calls anew: lab_alloc_since_mark counts from here (the steady window). */
void lab_alloc_mark(lab_alloc *a);

/* The allocate calls since lab_alloc_mark (since init when it was never called), failed ones included. */
uint64_t lab_alloc_since_mark(const lab_alloc *a);

#endif /* LAB_ALLOC_H */
