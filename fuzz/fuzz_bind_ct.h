/* SPDX-License-Identifier: GPL-2.0-or-later */
/* What the two fuzz targets of the bindings share (fuzz_bind.c: a binding of one field; fuzz_bind_rec.c: bindings of
   records read from the input): the members read as their C types, the numbers the wire values are, and the start of
   an arena. */

#ifndef KPNP_FUZZ_BIND_CT_H
#define KPNP_FUZZ_BIND_CT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "codec/kpnp_bind.h"
#include "codec/kpnp_layout.h"
#include "kpnp_test_arena.h"

#define U64_BITS 64u

static inline kpnp_result arena_start(kpnp_arena *a, uint8_t *block, size_t bytes)
{
	kpnp_arena_config cfg = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(block, bytes), NULL);

	kpnp_test_arena_start(a);
	return kpnp_arena_init(a, &cfg);
}

/* ---- the members, read as their C types ---- */

static inline unsigned ct_bits(uint32_t ct)
{
	switch (ct) {
	case KPNP_CT_I8:
	case KPNP_CT_U8:
		return 8u;
	case KPNP_CT_I16:
	case KPNP_CT_U16:
		return 16u;
	case KPNP_CT_I32:
	case KPNP_CT_U32:
		return 32u;
	default:
		return U64_BITS;
	}
}

static inline bool ct_signed(uint32_t ct)
{
	return ct == KPNP_CT_I8 || ct == KPNP_CT_I16 || ct == KPNP_CT_I32 || ct == KPNP_CT_I64;
}

static inline bool ct_is_int(uint32_t ct)
{
	return ct >= KPNP_CT_I8 && ct <= KPNP_CT_U64;
}

/* The member at p as its C type reads it, as 64 bits: sign-extended for a signed type, zero-extended for an
   unsigned one. */
static inline uint64_t member_read(const uint8_t *p, uint32_t ct)
{
	switch (ct) {
	case KPNP_CT_I8: {
		int8_t t;
		memcpy(&t, p, sizeof t);
		return (uint64_t)(int64_t)t;
	}
	case KPNP_CT_U8: {
		uint8_t t;
		memcpy(&t, p, sizeof t);
		return t;
	}
	case KPNP_CT_I16: {
		int16_t t;
		memcpy(&t, p, sizeof t);
		return (uint64_t)(int64_t)t;
	}
	case KPNP_CT_U16: {
		uint16_t t;
		memcpy(&t, p, sizeof t);
		return t;
	}
	case KPNP_CT_I32: {
		int32_t t;
		memcpy(&t, p, sizeof t);
		return (uint64_t)(int64_t)t;
	}
	case KPNP_CT_U32: {
		uint32_t t;
		memcpy(&t, p, sizeof t);
		return t;
	}
	default: {
		uint64_t t;
		memcpy(&t, p, sizeof t);
		return t;
	}
	}
}

static inline uint64_t low_bits(unsigned bits)
{
	return bits >= U64_BITS ? UINT64_MAX : (((uint64_t)1 << bits) - 1u);
}

/* The member holds the number n (an unsigned one when neg is false, else the negative of mag). */
static inline bool member_holds(uint32_t ct, bool neg, uint64_t mag)
{
	unsigned bits = ct_bits(ct);
	uint64_t half = (uint64_t)1 << (bits - 1u);

	if (ct_signed(ct)) {
		return neg ? mag <= half : mag <= half - 1u;
	}
	return (!neg || mag == 0u) && mag <= low_bits(bits);
}

/* The wire value of a form 0 field of encoding 0, 1 or 2 as a number: unsigned for encoding 0, else two's
   complement. */
static inline bool wire_is_signed(const kpnp_lfield *f)
{
	return f->form == 0u && (f->enc == 1u || f->enc == 2u);
}

static inline bool wire_fits(const kpnp_lfield *f, uint32_t ct, uint64_t v)
{
	if (wire_is_signed(f) && (v >> (U64_BITS - 1u)) != 0u) {
		return member_holds(ct, true, (uint64_t)0 - v);
	}
	return member_holds(ct, false, v);
}

#endif /* KPNP_FUZZ_BIND_CT_H */
