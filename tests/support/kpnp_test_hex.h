/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The one hex digit decoder of the tests, the test tools and the fuzz smoke driver. tests/support holds the helpers
   that more than one kind of test program shares. */

#ifndef KPNP_TEST_HEX_H
#define KPNP_TEST_HEX_H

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

#endif /* KPNP_TEST_HEX_H */
