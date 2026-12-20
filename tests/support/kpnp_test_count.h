/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The number of elements of an array (not of a pointer), for tests that see the public headers only. Tests of the
   library's private functions take COUNT_OF from base/kpnp_count.h instead. */

#ifndef KPNP_TEST_COUNT_H
#define KPNP_TEST_COUNT_H

#include <stddef.h>

#ifndef COUNT_OF
#define COUNT_OF(a) (sizeof(a) / sizeof((a)[0]))
#endif

#endif /* KPNP_TEST_COUNT_H */
