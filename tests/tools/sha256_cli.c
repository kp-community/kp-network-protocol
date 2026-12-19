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

/* The value of one hex digit, or -1. */
static int hex_value(char ch)
{
	if (ch >= '0' && ch <= '9') {
		return ch - '0';
	}
	if (ch >= 'a' && ch <= 'f') {
		return ch - 'a' + 10;
	}
	if (ch >= 'A' && ch <= 'F') {
		return ch - 'A' + 10;
	}
	return -1;
}

/* Decodes text into bytes; false when the length is odd or a character is not a hex digit. */
static int decode_hex(const char *text, uint8_t *out, size_t *out_len)
{
	size_t n = strlen(text);
	size_t i;

	if (n % 2u != 0) {
		return 0;
	}
	for (i = 0; i < n / 2u; i++) {
		int hi = hex_value(text[2u * i]);
		int lo = hex_value(text[2u * i + 1u]);

		if (hi < 0 || lo < 0) {
			return 0;
		}
		out[i] = (uint8_t)(hi * 16 + lo);
	}
	*out_len = n / 2u;
	return 1;
}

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
	if (!decode_hex(text, bytes, &len)) {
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
