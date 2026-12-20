/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A message body under construction, for the acutest programs that build bodies byte by byte with a writer of their
   own, so that a case does not rest on the code it tests. Include it after acutest.h. Not part of the library. */

#ifndef KPNP_TEST_BODY_H
#define KPNP_TEST_BODY_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define KPNP_TEST_BODY_CAP 8192u

typedef struct body {
	uint8_t b[KPNP_TEST_BODY_CAP];
	size_t n;
} body;

static inline void put_byte(body *o, uint8_t v)
{
	TEST_ASSERT(o->n < KPNP_TEST_BODY_CAP);
	o->b[o->n++] = v;
}

static inline void put_bytes(body *o, const void *p, size_t n)
{
	TEST_ASSERT(n <= KPNP_TEST_BODY_CAP - o->n);
	if (n != 0u) {
		memcpy(o->b + o->n, p, n);
	}
	o->n += n;
}

/* The shortest varint of v. */
static inline void put_varint(body *o, uint64_t v)
{
	while (v >= 0x80u) {
		put_byte(o, (uint8_t)(0x80u | (v & 0x7Fu)));
		v >>= 7;
	}
	put_byte(o, (uint8_t)v);
}

/* A run: its length, then the bytes of the C string s. */
static inline void put_text(body *o, const char *s)
{
	put_varint(o, strlen(s));
	put_bytes(o, s, strlen(s));
}

#endif /* KPNP_TEST_BODY_H */
