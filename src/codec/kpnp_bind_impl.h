/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The inside of a compiled binding (kpnp_bind.h), shared by the files of the layout component that read it:
   kpnp_bind.c (the judgement and the conversions) and kpnp_bind_keep.c (the held members' bytes). Private to the
   layout component; nothing outside it includes this header. A binding holds one bind_field for each field of its
   class, in field order; a field with no member (mode MODE_NONE) holds nothing. */

#ifndef KPNP_BIND_IMPL_H
#define KPNP_BIND_IMPL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "codec/kpnp_bind.h"
#include "codec/kpnp_layout.h"

/* How one held field converts. */
typedef enum bind_mode {
	MODE_NONE,      /* not held */
	MODE_BYTES,     /* form 2: a length and the bytes */
	MODE_FLOAT_INT, /* form 0 (encodings 0 to 2, and an angle in degrees) in a float member */
	MODE_FLOAT_RAW, /* form 1 in a float member: the bits as they are */
	MODE_SCALED,    /* form 0, encodings 0 to 2, in an integer member: the divisor and the scale */
	MODE_ANGLE,     /* form 0, encoding 3, in an integer member */
	MODE_PLAIN,     /* form 0, encodings 4 and 5: an index or an entity number */
	MODE_F32_INT    /* form 1 in an integer member: times the scale */
} bind_mode;

typedef struct bind_field {
	const kpnp_lfield *f;
	bind_mode mode;
	bool wire_signed; /* the value on the wire is a two's complement number (encodings 1 and 2) */
	uint32_t ctype;
	uint64_t scale;   /* MODE_SCALED, MODE_F32_INT: the scale the member holds the field at; MODE_ANGLE: its bits */
	uint64_t divisor; /* MODE_SCALED, MODE_ANGLE: the scale the field is declared at (an angle: its bits) */
	size_t offset;
	size_t capacity;
} bind_field;

/* A binding: the fields of its class, count of them, in field order, and the bytes its held fields' members take
   in the caller's row (kpnp_bind_member_bytes), summed when it is compiled. */
struct kpnp_binding {
	size_t count;
	size_t held;
	bind_field *fields;
};

#endif /* KPNP_BIND_IMPL_H */
