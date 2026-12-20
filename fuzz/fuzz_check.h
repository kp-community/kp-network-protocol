/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The rule check every fuzz target shares: CHECK(c) aborts, which the fuzzer reports as a crash, and says which
   target, which line and which condition. The including file defines FUZZ_TARGET (a string) first. */

#ifndef KPNP_FUZZ_CHECK_H
#define KPNP_FUZZ_CHECK_H

#include <stdio.h>
#include <stdlib.h>

#ifndef FUZZ_TARGET
#error "define FUZZ_TARGET before including fuzz_check.h"
#endif

#define CHECK(c) \
	do { \
		if (!(c)) { \
			fuzz_check_failed(__LINE__, #c); \
		} \
	} while (0)

static inline void fuzz_check_failed(int line, const char *what)
{
	(void)fprintf(stderr, "%s: line %d: %s\n", FUZZ_TARGET, line, what);
	abort();
}

#endif /* KPNP_FUZZ_CHECK_H */
