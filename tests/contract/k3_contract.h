/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The contract of port K3 (kpnp/ports.h, kpnp_random): checks of what the library may assume of any random
   source it is given. The suite runs on the seeded test generator and on the operating system's source here; the
   engine's adapter must pass the same suite. It checks:

   - the struct: size is sizeof(kpnp_random), pad is 0, fill is set;
   - fill of an empty span returns KPNP_OK;
   - fill returns KPNP_OK and writes every byte of a span of 1, 4, 16, 255 and 4096 bytes, and nothing before or
     after the span. A byte fill never writes would stay what it was, so the suite fills the same span from eight
     different starting patterns and looks for a byte that equals its pattern every time. A source that writes
     every byte can fail this too, when it happens to draw each pattern at one place: for uniform bytes the
     chance is 4372 times 2^-64 in a run of the suite, below 2^-51;
   - two draws of 16 bytes differ, and so do two draws of 4096 bytes (for uniform bytes the chance that they are
     the same is 2^-128 or less).

   Passing does not show that a source is unpredictable, which 4.2 of KP-RFC 0003 requires: a counter, or the
   seeded test generator, passes. No test can show it. The engine's adapter therefore uses the system's
   cryptographic random source (as the plain OS adapter here does), and its integration is reviewed for that.

   The seeded checks (kpnp_k3_seeded below) are of a property of the seeded test adapter, which the sweeps rely
   on, and not of the port: two generators started with one seed give the same stream (draws of different
   lengths included, as long as both are drawn alike), and generators started with different seeds give
   different streams.

   The library passes a valid span (a NULL pointer only with a length of 0) and treats any result but KPNP_OK as a
   failure of its own call. */

#ifndef KPNP_K3_CONTRACT_H
#define KPNP_K3_CONTRACT_H

#include <stdint.h>

#include "kpnp/ports.h"
#include "kpnp_test_check.h"

/* A maker of seeded test generators: start sets up generator number slot (0 to 3) from seed in *out, which the
   suite then uses and never frees. */
typedef struct kpnp_k3_seeded {
	void *ctx;
	void (*start)(void *ctx, unsigned slot, uint64_t seed, kpnp_random *out);
} kpnp_k3_seeded;

/* Runs the suite on *r, counting into *out (initialised here). seeded may be NULL: the seeded checks are then not
   run (a source that is not a seeded test generator). */
void kpnp_k3_contract(const kpnp_random *r, const kpnp_k3_seeded *seeded, kpnp_test_check *out);

#endif /* KPNP_K3_CONTRACT_H */
