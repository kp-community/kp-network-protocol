/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Values and rows for the tests and the fuzz targets of the codecs: a number as a wire value, and two rows of one class
   compared field by field. Include after kpnp/codec/class.h. Not part of the library. */

#ifndef KPNP_TEST_ROW_H
#define KPNP_TEST_ROW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "kpnp/codec/class.h"

/* A wire value of form 0 or 1 holding v. */
static inline kpnp_wval kpnp_test_num(uint64_t v)
{
	kpnp_wval w;

	w.v = v;
	w.bytes = kpnp_span_of(NULL, 0u);
	return w;
}

/* Whether the rows a and b of class cls hold the same value in every field (a form 2 field by its bytes). */
static inline bool kpnp_test_rows_equal(const kpnp_class *cls, const kpnp_wval *a, const kpnp_wval *b)
{
	kpnp_classdef def;
	size_t i;

	memset(&def, 0, sizeof def);
	def.size = (uint32_t)sizeof def;
	if (kpnp_class_info(cls, &def) != KPNP_OK) {
		return false;
	}
	for (i = 0u; i < def.field_count; i++) {
		if (a[i].v != b[i].v || !kpnp_span_eq(a[i].bytes, b[i].bytes)) {
			return false;
		}
	}
	return true;
}

#endif /* KPNP_TEST_ROW_H */
