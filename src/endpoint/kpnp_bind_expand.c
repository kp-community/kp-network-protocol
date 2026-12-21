/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Expands public kpnp_field_bind and kpnp_class_desc arrays into flat kpnp_bind_elem arrays for kpnp_bind_compile. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "base/kpnp_argcheck.h"
#include "base/kpnp_ctype.h"
#include "base/kpnp_names.h"
#include "endpoint/kpnp_bind_expand.h"

static size_t decimal_digits(size_t v)
{
	size_t n = 1u;

	while (v >= 10u) {
		v /= 10u;
		n++;
	}
	return n;
}

static bool capacity_ok(const kpnp_field_bind *b)
{
	if (b->ctype == KPNP_CT_BYTES) {
		return b->capacity >= 1u && b->capacity <= UINT32_MAX;
	}
	return b->capacity == 0u;
}

static bool array_ok(const kpnp_field_bind *b, size_t elem_size)
{
	size_t len = strlen(b->name);

	if (b->count == 1u) {
		return true;
	}
	if (b->count > KPNP_CLASS_MAX_FIELDS || b->stride < elem_size || b->name[len - 1u] != '.') {
		return false;
	}
	return len + decimal_digits(b->count - 1u) <= KPNP_NAME_MAX;
}

static bool in_row(const kpnp_field_bind *b, size_t elem_size, size_t row_size)
{
	size_t room;

	if (elem_size > row_size || b->offset > row_size - elem_size) {
		return false;
	}
	room = row_size - elem_size - b->offset;
	return b->count == 1u || b->stride <= room / (b->count - 1u);
}

static kpnp_result check_one_bind(const kpnp_field_bind *b, size_t row_size, size_t *elem_size)
{
	size_t sz = kpnp_ct_size(b->ctype, b->capacity);

	if (!kpnp_arg_pad_zero(&b->pad, sizeof b->pad) || sz == 0u || b->count == 0u) {
		return KPNP_E_INVALID;
	}
	if (!capacity_ok(b) || (b->scale != 0u && !kpnp_ct_is_int(b->ctype))) {
		return KPNP_E_INVALID;
	}
	if (!kpnp_arg_text(b->name, 1u, KPNP_NAME_MAX) || !array_ok(b, sz) || !in_row(b, sz, row_size)) {
		return KPNP_E_INVALID;
	}
	*elem_size = sz;
	return KPNP_OK;
}

static void format_elem_name(const kpnp_field_bind *b, size_t ix, char *buf)
{
	size_t n = strlen(b->name);

	memcpy(buf, b->name, n);
	if (b->count > 1u) {
		size_t d = decimal_digits(ix);
		size_t k;

		for (k = d; k > 0u; k--) {
			buf[n + k - 1u] = (char)('0' + (int)(ix % 10u));
			ix /= 10u;
		}
		n += d;
	}
	buf[n] = '\0';
}

static kpnp_result append_bind(const kpnp_field_bind *b, size_t row_size, kpnp_bind_elem *out, size_t *total)
{
	size_t elem_size = 0u;
	size_t i;
	kpnp_result r = check_one_bind(b, row_size, &elem_size);

	if (r != KPNP_OK) {
		return r;
	}
	if (b->count > KPNP_CLASS_MAX_FIELDS - *total) {
		return KPNP_E_INVALID;
	}
	for (i = 0u; i < b->count; i++) {
		char name_buf[KPNP_NAME_MAX + 1u];
		kpnp_bind_elem *dst = &out[*total];

		format_elem_name(b, i, name_buf);
		memset(dst, 0, sizeof *dst);
		if (kpnp_name_from_cstr(name_buf, &dst->name) != KPNP_OK) {
			return KPNP_E_INVALID;
		}
		dst->ctype = b->ctype;
		dst->scale = b->scale;
		dst->offset = b->offset + i * b->stride;
		dst->capacity = b->capacity;
		(*total)++;
	}
	return KPNP_OK;
}

static bool elems_clash(const kpnp_bind_elem *a, const kpnp_bind_elem *b)
{
	size_t la = kpnp_ct_size(a->ctype, a->capacity);
	size_t lb = kpnp_ct_size(b->ctype, b->capacity);

	if (kpnp_name_eq(&a->name, &b->name)) {
		return true;
	}
	return a->offset < b->offset + lb && b->offset < a->offset + la;
}

static kpnp_result check_pairwise(const kpnp_bind_elem *elems, size_t total)
{
	size_t i;
	size_t j;

	for (i = 0u; i < total; i++) {
		for (j = i + 1u; j < total; j++) {
			if (elems_clash(&elems[i], &elems[j])) {
				return KPNP_E_INVALID;
			}
		}
	}
	return KPNP_OK;
}

kpnp_result kpnp_bind_expand_binds(const kpnp_field_bind *binds, size_t bind_count, size_t row_size,
	kpnp_bind_elem *out, size_t *out_count)
{
	kpnp_result r;
	size_t total = 0u;
	size_t i;

	if (out == NULL || out_count == NULL) {
		return KPNP_E_INVALID;
	}
	*out_count = 0u;
	r = kpnp_arg_array(binds, bind_count, sizeof *binds, sizeof *binds);
	for (i = 0u; i < bind_count && r == KPNP_OK; i++) {
		kpnp_field_bind one;

		kpnp_arg_load(&one, sizeof one, kpnp_strided_at(binds, i));
		r = append_bind(&one, row_size, out, &total);
	}
	if (r == KPNP_OK) {
		r = check_pairwise(out, total);
	}
	if (r == KPNP_OK) {
		*out_count = total;
	}
	return r;
}

static kpnp_result load_desc_bind(const kpnp_field_desc *fd, kpnp_field_bind *out)
{
	kpnp_result r;

	if (!kpnp_arg_pad_zero(&fd->pad, sizeof fd->pad) || !kpnp_arg_pad_zero(&fd->pad_end, sizeof fd->pad_end) ||
	    fd->bind == NULL) {
		return KPNP_E_INVALID;
	}
	r = kpnp_check_size(fd->bind->size, sizeof *out, sizeof *out);
	if (r == KPNP_OK) {
		kpnp_arg_load(out, sizeof *out, fd->bind);
	}
	return r;
}

kpnp_result kpnp_bind_expand_class(const kpnp_class_desc *desc, kpnp_bind_elem *out, size_t *out_count)
{
	kpnp_result r;
	size_t total = 0u;
	size_t i;

	if (desc == NULL || out == NULL || out_count == NULL) {
		return KPNP_E_INVALID;
	}
	*out_count = 0u;
	r = kpnp_arg_array(desc->fields, desc->field_count, sizeof *desc->fields, sizeof *desc->fields);
	for (i = 0u; i < desc->field_count && r == KPNP_OK; i++) {
		kpnp_field_desc fd;
		kpnp_field_bind fb;

		kpnp_arg_load(&fd, sizeof fd, kpnp_strided_at(desc->fields, i));
		r = load_desc_bind(&fd, &fb);
		if (r == KPNP_OK) {
			r = append_bind(&fb, desc->row_size, out, &total);
		}
	}
	if (r == KPNP_OK) {
		r = check_pairwise(out, total);
	}
	if (r == KPNP_OK) {
		*out_count = total;
	}
	return r;
}
