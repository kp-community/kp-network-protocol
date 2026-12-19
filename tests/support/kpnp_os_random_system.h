/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The half of the OS random adapter that differs by system: kpnp_os_random_win32.c or kpnp_os_random_posix.c,
   whichever the build chooses (tests/cmake/contract.cmake). Not part of the library. */

#ifndef KPNP_OS_RANDOM_SYSTEM_H
#define KPNP_OS_RANDOM_SYSTEM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Fills p[0..n) (n at least 1) from the system's random source; false when the source failed. */
bool kpnp_os_random_system(uint8_t *p, size_t n);

#endif /* KPNP_OS_RANDOM_SYSTEM_H */
