/* SPDX-License-Identifier: GPL-2.0-or-later */
/* sha256_cli: prints the SHA-256 digest of each message given on its command line, one line each in the order given,
   for the cross-check against another implementation (tests/unit/sha256_cross.py).
     sha256_cli HEX...     each argument is a message, the bytes its hex digits spell (an empty argument is the empty
                           message)
   Never reads standard input, which is text mode on Windows. Exit status 0 on success; 2 for no argument, an
   argument that is not hex, or a failed allocation, with a message on standard error. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "base/kpnp_sha256.h"
#include "kpnp_test_hex.h"

/* Prints the digest of the message one argument spells; 0, or 2 after a message on standard error. */
static int hash_hex(const char *text)
{
	uint8_t *bytes = malloc(strlen(text) / 2u + 1u);
	char hex[KPNP_SHA256_HEX_SIZE];
	size_t len = 0;
	kpnp_sha256 d;

	if (bytes == NULL) {
		fprintf(stderr, "sha256_cli: out of memory for a message\n");
		return 2;
	}
	if (!kpnp_test_unhex(text, strlen(text), bytes, strlen(text) / 2u + 1u, &len)) {
		fprintf(stderr, "sha256_cli: not hex: an odd number of digits or a character other than 0-9, a-f, A-F\n");
		free(bytes);
		return 2;
	}
	d = kpnp_sha256_of(kpnp_span_of(bytes, len));
	free(bytes);
	kpnp_sha256_hex(&d, hex);
	printf("%s\n", hex);
	return 0;
}

int main(int argc, char **argv)
{
	int i;

	if (argc < 2) {
		fprintf(stderr, "usage: sha256_cli HEX...\n");
		return 2;
	}
	for (i = 1; i < argc; i++) {
		int status = hash_hex(argv[i]);

		if (status != 0) {
			return status;
		}
	}
	return 0;
}
