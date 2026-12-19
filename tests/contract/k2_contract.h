/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The contract of port K2 (kpnp/ports.h, kpnp_allocator): checks of what the library may assume of any allocator
   it is given. The suite runs on the test adapters and on the plain malloc adapter here; the engine's adapter must
   pass the same suite. It checks:

   - the struct: size is sizeof(kpnp_allocator), pad is 0, allocate and release are set;
   - blocks of 1 to 65536 bytes at each alignment of 1, 2, 4, 8 and 16, all live at once: each is returned (never
     NULL), its address is a multiple of its alignment, every byte of it can be written and read back, and no two
     overlap;
   - those blocks released in three orders (as taken, reverse, shuffled), each with the size it was taken with,
     and taken again after each release;
   - a run of blocks taken and released one at a time, a few kept live throughout and intact at the end;
   - a request above KPNP_ALLOC_MAX returns NULL (the guard every allocator keeps);
   - with a fail hook (below): an allocation the hook makes fail returns NULL, the blocks live stay intact, and
     the next allocation succeeds and overlaps none of them.

   Not checked: calls from several threads at once (kpnp/ports.h requires them of a shared adapter), and that a
   failure the allocator reports of its own accord, when memory runs out, behaves as the hooked one does.

   The suite asks only what the library asks: never 0 bytes, never an alignment above KPNP_ALIGN_MAX or one that
   is not a power of two, never a release of NULL. It assumes nothing of the contents of a new block. */

#ifndef KPNP_K2_CONTRACT_H
#define KPNP_K2_CONTRACT_H

#include "kpnp/ports.h"
#include "kpnp_test_check.h"

/* An adapter that can be made to fail on demand supplies this, so that the suite runs its failure path: after
   fail_next(ctx), the adapter's next allocate call returns NULL. */
typedef struct kpnp_k2_fail_hook {
	void *ctx;
	void (*fail_next)(void *ctx);
} kpnp_k2_fail_hook;

/* Runs the suite on *a, counting into *out (initialised here). hook may be NULL: the failure checks are then not
   run. */
void kpnp_k2_contract(const kpnp_allocator *a, const kpnp_k2_fail_hook *hook, kpnp_test_check *out);

#endif /* KPNP_K2_CONTRACT_H */
