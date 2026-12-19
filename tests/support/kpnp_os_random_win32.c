/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The system half of the OS random adapter on Windows: rand_s, which the build declares by defining _CRT_RAND_S
   for this file (tests/cmake/contract.cmake). */

#include "kpnp_os_random_system.h"

#include <stdlib.h>

bool kpnp_os_random_system(uint8_t *p, size_t n)
{
	size_t done = 0u;

	while (done < n) {
		unsigned int v;
		size_t i;

		if (rand_s(&v) != 0) {
			return false;
		}
		for (i = 0; i < sizeof v && done < n; i++) {
			p[done++] = (uint8_t)(v & 0xFFu);
			v >>= 8;
		}
	}
	return true;
}
