/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.sha256_long: messages of 2^32 bits and more, so the high 32 bits of the length field are not zero. The digests
   are NIST's, "SHA-2 Additional Examples", SHA-256:
     length_2_32_bits     #11: 0x20000000 bytes of 0x5a ("Z"), 2^32 bits: the high length word is 1, the low one 0.
     length_over_2_32     #12: 0x41000000 bytes of 0x00: the high length word is 2.
   Each message is fed in updates of 1 MiB from one buffer. A separate program from unit.sha256 because it hashes
   1.5 GiB and has a longer timeout. */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_sha256.h"
#include "kpnp_test_sha256.h"

#define MIB ((size_t)1 << 20)

/* The digest of `count` updates of the same MiB of `fill` bytes. */
static kpnp_sha256 hash_mib_of(uint8_t fill, size_t count)
{
	kpnp_sha256_ctx c;
	kpnp_sha256 d;
	uint8_t *buf = malloc(MIB);
	size_t i;

	memset(&d, 0, sizeof d);
	if (buf == NULL) {
		TEST_CHECK_(0, "a buffer of 1 MiB");
		return d;
	}
	memset(buf, fill, MIB);
	kpnp_sha256_init(&c);
	for (i = 0; i < count; i++) {
		kpnp_sha256_update(&c, kpnp_span_of(buf, MIB));
	}
	free(buf);
	return kpnp_sha256_final(&c);
}

static void length_2_32_bits(void)
{
	kpnp_sha256 want = kpnp_test_digest("15a1868c12cc53951e182344277447cd0979536badcc512ad24c67e9b2d4f3dd");
	kpnp_sha256 got = hash_mib_of((uint8_t)'Z', 0x20000000u / MIB);

	TEST_CHECK(kpnp_sha256_eq(&got, &want));
}

static void length_over_2_32(void)
{
	kpnp_sha256 want = kpnp_test_digest("461c19a93bd4344f9215f5ec64357090342bc66b15a148317d276e31cbc20b53");
	kpnp_sha256 got = hash_mib_of(0x00u, 0x41000000u / MIB);

	TEST_CHECK(kpnp_sha256_eq(&got, &want));
}

TEST_LIST = {
	{ "length_2_32_bits", length_2_32_bits },
	{ "length_over_2_32", length_over_2_32 },
	{ NULL, NULL }
};
