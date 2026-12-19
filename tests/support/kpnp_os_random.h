/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The plain adapter of port K3 over the operating system's random source (rand_s on Windows, /dev/urandom
   elsewhere): a minimal reference of what an adapter is. Stateless; one value may serve any number of endpoints,
   on any threads. fill returns KPNP_E_RANDOM when the system source fails. Not part of the library. */

#ifndef KPNP_OS_RANDOM_H
#define KPNP_OS_RANDOM_H

#include "kpnp/ports.h"

void kpnp_os_random_init(kpnp_random *r);

#endif /* KPNP_OS_RANDOM_H */
