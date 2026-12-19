/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A tally of checks for the contract suites and the allocation sweep. A suite is run on adapters that keep the
   contract, where every check must pass, and on adapters broken on purpose, where the test asserts that some check
   failed. A failed check of the test framework would fail the test that runs a suite on a broken adapter, so the
   suites count into this tally instead, and the test that ran them decides what the count must be.

   One way to record: compute one bool for what is checked and pass it once (KPNP_TEST_CHECK, or
   kpnp_test_check_that when the failure needs its own text). Single-threaded. Not part of the library. */

#ifndef KPNP_TEST_CHECK_H
#define KPNP_TEST_CHECK_H

#include <stdbool.h>
#include <stddef.h>

typedef struct kpnp_test_check {
	size_t checks;
	size_t failed;
	char first[512];   /* the first failure: file, line and what was checked; empty while all passed */
} kpnp_test_check;

void kpnp_test_check_init(kpnp_test_check *c);

/* Counts one check that ok tells the outcome of; the first that fails is described by fmt and what follows. */
void kpnp_test_check_that(kpnp_test_check *c, bool ok, const char *file, int line, const char *fmt, ...);

#define KPNP_TEST_CHECK(c, cond) kpnp_test_check_that((c), (cond), __FILE__, __LINE__, "%s", #cond)

#endif /* KPNP_TEST_CHECK_H */
