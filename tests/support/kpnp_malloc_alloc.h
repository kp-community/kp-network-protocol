/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The plain adapter of port K2 over malloc and free: no state, no counting, no checks. A minimal reference of what
   an adapter is (the simulator and the peer tools use it); it honours any align the port allows whatever malloc
   gives, and returns NULL for a request above KPNP_ALLOC_MAX. Not part of the library. */

#ifndef KPNP_MALLOC_ALLOC_H
#define KPNP_MALLOC_ALLOC_H

#include "kpnp/ports.h"

/* Sets up *a; one such value may be shared by any number of endpoints, on any threads (malloc and free accept
   calls from several threads at once). */
void kpnp_malloc_alloc_init(kpnp_allocator *a);

#endif /* KPNP_MALLOC_ALLOC_H */
