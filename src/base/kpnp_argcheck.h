/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Argument checks that every public function shares: the size member of a versioned struct, arrays of versioned
   structs, flags and text the caller gives. It knows a versioned struct only by its first member, a uint32_t size,
   so it sits below the codecs and the endpoints and serves both. Each check returns a kpnp_result or a bool and
   writes nothing the caller owns. */

#ifndef KPNP_ARGCHECK_H
#define KPNP_ARGCHECK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "kpnp/types.h"

/* The size member of a struct that begins with one. */
static inline uint32_t kpnp_arg_size_of(const void *s)
{
	uint32_t size;

	memcpy(&size, s, sizeof size);
	return size;
}

/* Element i of an array of versioned structs: at base + i * the first element's size (kpnp/kpnp.h states the
   rule). The array has passed kpnp_arg_array. */
static inline const void *kpnp_arg_elem(const void *base, size_t i)
{
	return (const unsigned char *)base + i * (size_t)kpnp_arg_size_of(base);
}

/* An array of n versioned structs: NULL only when n is 0; the first element's size accepted by kpnp_check_size;
   every later element of the same size. */
static inline kpnp_result kpnp_arg_array(const void *base, size_t n, size_t v1_size, size_t now_size)
{
	uint32_t stride;
	size_t i;
	kpnp_result r;

	if (n == 0u) {
		return KPNP_OK;
	}
	if (base == NULL) {
		return KPNP_E_INVALID;
	}
	stride = kpnp_arg_size_of(base);
	r = kpnp_check_size(stride, v1_size, now_size);
	for (i = 1u; i < n && r == KPNP_OK; i++) {
		if (kpnp_arg_size_of(kpnp_arg_elem(base, i)) != stride) {
			r = KPNP_E_STRUCT_SIZE;
		}
	}
	return r;
}

/* Copies a versioned struct the caller gave into one of the library's own size: the members a smaller (older)
   caller's struct lacks read as zero. src has passed its size check. */
static inline void kpnp_arg_load(void *dst, size_t dst_size, const void *src)
{
	size_t n = kpnp_arg_size_of(src);

	if (n > dst_size) {
		n = dst_size;
	}
	memset(dst, 0, dst_size);
	memcpy(dst, src, n);
}

/* A flag in a public struct: zero or one. */
static inline bool kpnp_arg_flag(uint32_t f)
{
	return f <= 1u;
}

/* Text the caller gives: not NULL, and from min to max bytes before its terminating zero. At most max + 1 bytes
   are read. */
static inline bool kpnp_arg_text(const char *s, size_t min, size_t max)
{
	size_t n = 0u;

	if (s == NULL) {
		return false;
	}
	while (n <= max && s[n] != '\0') {
		n++;
	}
	return n >= min && n <= max;
}

/* 7.2, 7.6: a class number is 1 to 65535. */
static inline bool kpnp_arg_class(kpnp_class_id c)
{
	return c.v >= 1u && c.v <= KPNP_CLASS_NUM_MAX;
}

/* 7.5, 7.6: a table number is 1 to 65535. */
static inline bool kpnp_arg_table(kpnp_table_id t)
{
	return t.v >= 1u && t.v <= KPNP_TABLE_NUM_MAX;
}

/* Until the stage that implements a function: the result of its checks, or KPNP_E_NOT_IMPLEMENTED when they
   passed. */
static inline kpnp_result kpnp_arg_stub(kpnp_result checked)
{
	return checked != KPNP_OK ? checked : KPNP_E_NOT_IMPLEMENTED;
}

#endif /* KPNP_ARGCHECK_H */
