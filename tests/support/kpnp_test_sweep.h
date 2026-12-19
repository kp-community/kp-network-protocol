/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The failure sweeps: run a scenario over and over, failing the 1st, then the 2nd, then the 3rd call of one port
   and so on, until a run completes without reaching the call to fail. kpnp_test_sweep_alloc fails allocate calls
   of port K2 in turn, kpnp_test_sweep_random fill calls of port K3. After every run the sweep checks what a clean
   failure is: no block left live and no misuse of the allocator, and a result the scenario's expect function
   accepts. The tests of the endpoints and of the levels below them run their scenarios through these. Not part of
   the library.

   The scenario must be deterministic: run twice on the same adapters, it makes the same calls in the same order
   (so call N of one run is call N of the next). It takes its random bytes only from the K3 adapter it is given
   (a seeded test generator, started from the same seed every run) and its time only from fixed values, never
   from a clock.

   Each run uses the counting allocator of kpnp_test_alloc.h, whose allocate and release scan its table: a
   scenario of N allocations costs about N runs of N calls each, each call up to KPNP_TEST_ALLOC_SLOTS steps. */

#ifndef KPNP_TEST_SWEEP_H
#define KPNP_TEST_SWEEP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "kpnp/ports.h"
#include "kpnp/types.h"
#include "kpnp_test_alloc.h"
#include "kpnp_test_check.h"

/* One run of the scenario on the adapters it is given. Whatever it returns, it has released every block it took
   by the time it returns (what is still live then is a leak). */
typedef kpnp_result (*kpnp_test_sweep_run)(void *ctx, const kpnp_allocator *a, const kpnp_random *r);

/* Whether result is right for a run in which call failed_call of the swept port failed (counting from 1), or for
   a run that completed without a failure when failed_call is 0. A scenario may give up on a failure, try again,
   or report it in some other way and carry on: this says which. */
typedef bool (*kpnp_test_sweep_expect)(void *ctx, size_t failed_call, kpnp_result result);

/* What to sweep. */
typedef struct kpnp_test_sweep_case {
	kpnp_test_sweep_run run;
	kpnp_test_sweep_expect expect;
	void *ctx;       /* passed to run and expect */
	uint64_t seed;   /* the seed of the random source every run starts from */
	size_t limit;    /* the most calls to fail; a scenario that does not complete within it is a failure */
} kpnp_test_sweep_case;

typedef struct kpnp_test_sweep_result {
	size_t runs;             /* runs made, the completing one included */
	size_t injected;         /* runs in which the failure was injected */
	size_t calls_to_finish;  /* calls of the swept port the completing run made (0 when none completed) */
	kpnp_test_check check;   /* what failed, with the number of the call that was failed */
} kpnp_test_sweep_result;

/* scratch is storage for the counting allocator (it is large, so the caller keeps it static or on the heap; all
   zero before its first use). The sweep drains it after each run. */
void kpnp_test_sweep_alloc(kpnp_test_alloc *scratch, const kpnp_test_sweep_case *sweep, kpnp_test_sweep_result *out);
void kpnp_test_sweep_random(kpnp_test_alloc *scratch, const kpnp_test_sweep_case *sweep, kpnp_test_sweep_result *out);

#endif /* KPNP_TEST_SWEEP_H */
