/* SPDX-License-Identifier: MIT */
#ifndef KPNP_TYPES_H
#define KPNP_TYPES_H

#include <stddef.h>
#include <stdint.h>

typedef enum kpnp_result { KPNP_OK = 0, KPNP_E_SHORT = -6 } kpnp_result;
typedef struct kpnp_span { const uint8_t *p; size_t n; } kpnp_span;
typedef struct kpnp_name { uint8_t len; char text[64]; } kpnp_name;

static inline kpnp_span kpnp_span_of(const void *p, size_t n)
{
	kpnp_span s;

	s.p = (const uint8_t *)p;
	s.n = n;
	return s;
}

#endif
