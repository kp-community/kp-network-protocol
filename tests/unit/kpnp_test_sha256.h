/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The one way the SHA-256 tests read an expected digest: its published hex form, decoded once into a kpnp_sha256 and
   compared with kpnp_sha256_eq. The other direction, digest to hex, is the library's kpnp_sha256_hex. */

#ifndef KPNP_TEST_SHA256_H
#define KPNP_TEST_SHA256_H

#include <stdlib.h>

#include "kpnp/types.h"

/* The value of one lower-case hex digit (the form the published digests use); a test with any other character in a
   digest is wrong and stops here. */
static inline uint8_t kpnp_test_hex_digit(char ch)
{
	if (ch >= '0' && ch <= '9') {
		return (uint8_t)(ch - '0');
	}
	if (ch >= 'a' && ch <= 'f') {
		return (uint8_t)(ch - 'a' + 10);
	}
	abort();
}

/* The digest that 64 hex digits spell. */
static inline kpnp_sha256 kpnp_test_digest(const char *hex)
{
	kpnp_sha256 d;
	size_t i;

	if (strlen(hex) != 2u * sizeof d.b) {
		abort();
	}
	for (i = 0; i < sizeof d.b; i++) {
		d.b[i] = (uint8_t)(kpnp_test_hex_digit(hex[2u * i]) << 4 | kpnp_test_hex_digit(hex[2u * i + 1u]));
	}
	return d;
}

#endif /* KPNP_TEST_SHA256_H */
