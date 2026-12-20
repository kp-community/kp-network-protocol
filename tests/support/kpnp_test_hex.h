/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The one hex digit decoder of the tests, the test tools and the fuzz smoke driver. tests/support holds the helpers
   that more than one kind of test program shares. */

#ifndef KPNP_TEST_HEX_H
#define KPNP_TEST_HEX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The value of one hex digit, upper or lower case; -1 for any other character. */
static inline int kpnp_test_hex_value(int ch)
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

/* The len hex digits of text as bytes in out (room for cap bytes), their count in *n; false, with *n untouched,
   when len is odd, a character is not a hex digit, or the bytes do not fit. */
static inline bool kpnp_test_unhex(const char *text, size_t len, uint8_t *out, size_t cap, size_t *n)
{
	size_t i;

	if (len % 2u != 0u || len / 2u > cap) {
		return false;
	}
	for (i = 0; i < len / 2u; i++) {
		int hi = kpnp_test_hex_value((unsigned char)text[2u * i]);
		int lo = kpnp_test_hex_value((unsigned char)text[2u * i + 1u]);

		if (hi < 0 || lo < 0) {
			return false;
		}
		out[i] = (uint8_t)(hi * 16 + lo);
	}
	*n = len / 2u;
	return true;
}

#endif /* KPNP_TEST_HEX_H */
