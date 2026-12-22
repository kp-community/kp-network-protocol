/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.bind_expand: public kpnp_field_bind and kpnp_class_desc expansion into kpnp_bind_elem lists
   (endpoint/kpnp_bind_expand.h) and integration with kpnp_bind_compile. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_names.h"
#include "codec/kpnp_bind.h"
#include "endpoint/kpnp_bind_expand.h"
#include "kpnp/codec/class.h"
#include "kpnp_test_arena.h"

#define SZ(x) ((uint32_t)sizeof(x))

static void expand_scalar_and_array(void)
{
	kpnp_field_bind binds[3];
	kpnp_bind_elem elems[KPNP_CLASS_MAX_FIELDS];
	size_t count = 99u;
	kpnp_name expected;

	memset(binds, 0, sizeof binds);
	binds[0].size = SZ(binds[0]);
	binds[0].ctype = KPNP_CT_I16;
	binds[0].scale = 8u;
	binds[0].name = "health";
	binds[0].offset = 0u;
	binds[0].count = 1u;

	binds[1].size = SZ(binds[1]);
	binds[1].ctype = KPNP_CT_I32;
	binds[1].name = "origin.";
	binds[1].offset = 4u;
	binds[1].count = 3u;
	binds[1].stride = 8u;

	binds[2].size = SZ(binds[2]);
	binds[2].ctype = KPNP_CT_BYTES;
	binds[2].name = "tag";
	binds[2].offset = 28u;
	binds[2].count = 1u;
	binds[2].capacity = 12u;

	TEST_ASSERT(kpnp_bind_expand_binds(binds, 3u, 44u, elems, &count) == KPNP_OK);
	TEST_ASSERT(count == 5u);

	TEST_ASSERT(kpnp_name_from_cstr("health", &expected) == KPNP_OK);
	TEST_CHECK(kpnp_name_eq(&elems[0].name, &expected));
	TEST_CHECK(elems[0].ctype == KPNP_CT_I16 && elems[0].scale == 8u && elems[0].offset == 0u);
	TEST_CHECK(elems[0].capacity == 0u);

	TEST_ASSERT(kpnp_name_from_cstr("origin.0", &expected) == KPNP_OK);
	TEST_CHECK(kpnp_name_eq(&elems[1].name, &expected) && elems[1].offset == 4u);
	TEST_ASSERT(kpnp_name_from_cstr("origin.1", &expected) == KPNP_OK);
	TEST_CHECK(kpnp_name_eq(&elems[2].name, &expected) && elems[2].offset == 12u);
	TEST_ASSERT(kpnp_name_from_cstr("origin.2", &expected) == KPNP_OK);
	TEST_CHECK(kpnp_name_eq(&elems[3].name, &expected) && elems[3].offset == 20u);

	TEST_ASSERT(kpnp_name_from_cstr("tag", &expected) == KPNP_OK);
	TEST_CHECK(kpnp_name_eq(&elems[4].name, &expected) && elems[4].offset == 28u && elems[4].capacity == 12u);

	/* Empty binding list is accepted. */
	TEST_CHECK(kpnp_bind_expand_binds(NULL, 0u, 0u, elems, &count) == KPNP_OK && count == 0u);
}

static void reject_one(const kpnp_field_bind *b, size_t n, size_t row_size)
{
	kpnp_bind_elem elems[KPNP_CLASS_MAX_FIELDS];
	size_t count = 7u;

	TEST_CHECK(kpnp_bind_expand_binds(b, n, row_size, elems, &count) == KPNP_E_INVALID);
	TEST_CHECK(count == 0u);
}

static void expand_rejects_misuse(void)
{
	kpnp_field_bind b[2];
	kpnp_bind_elem elems[KPNP_CLASS_MAX_FIELDS];
	size_t count = 0u;

	TEST_CHECK(kpnp_bind_expand_binds(NULL, 1u, 16u, NULL, &count) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_bind_expand_binds(NULL, 0u, 16u, elems, NULL) == KPNP_E_INVALID);

	memset(b, 0, sizeof b);
	b[0].size = SZ(b[0]);
	b[0].ctype = KPNP_CT_U32;
	b[0].name = "hp";
	b[0].count = 1u;

	/* Non-BYTES with non-zero capacity. */
	b[0].capacity = 1u;
	reject_one(b, 1u, 16u);
	b[0].capacity = 0u;

	/* BYTES with zero capacity or capacity above UINT32_MAX. */
	b[0].ctype = KPNP_CT_BYTES;
	reject_one(b, 1u, 16u);
#if SIZE_MAX > UINT32_MAX
	b[0].capacity = (size_t)UINT32_MAX + 1u;
	reject_one(b, 1u, SIZE_MAX);
#endif
	b[0].ctype = KPNP_CT_U32;
	b[0].capacity = 0u;

	/* Non-zero pad and scale on float. */
	b[0].pad = 1u;
	reject_one(b, 1u, 16u);
	b[0].pad = 0u;
	b[0].ctype = KPNP_CT_F32;
	b[0].scale = 2u;
	reject_one(b, 1u, 16u);
	b[0].ctype = KPNP_CT_U32;
	b[0].scale = 0u;

	/* Array without trailing dot, bad stride, row overflow. */
	b[0].count = 2u;
	b[0].stride = 4u;
	reject_one(b, 1u, 16u);
	b[0].name = "arr.";
	b[0].stride = 2u;
	reject_one(b, 1u, 16u);
	b[0].stride = 4u;
	reject_one(b, 1u, 7u);
	b[0].stride = SIZE_MAX;
	reject_one(b, 1u, 16u);

	/* Overlapping bytes and duplicate names. */
	b[0].count = 1u;
	b[0].stride = 0u;
	b[0].offset = 0u;
	b[1] = b[0];
	b[1].name = "other";
	b[1].offset = 3u;
	reject_one(b, 2u, 16u);
	b[1].name = "arr.";
	b[1].offset = 4u;
	reject_one(b, 2u, 16u);

	/* A name off the rules of 6.1, alone and as an array's. */
	b[0].name = "9lives";
	reject_one(b, 1u, 16u);
	b[0].name = "two words";
	reject_one(b, 1u, 16u);
	b[0].name = "bad-arr.";
	b[0].count = 2u;
	b[0].stride = 4u;
	reject_one(b, 1u, 16u);
}

static kpnp_result no_tables(void *user, kpnp_table_id id, kpnp_tabledef *out)
{
	(void)user;
	(void)id;
	(void)out;
	return KPNP_EMPTY;
}

static void init_sample_class_desc(kpnp_field_bind *fb, kpnp_field_desc *fd, kpnp_class_desc *cd)
{
	memset(fb, 0, 2u * sizeof *fb);
	memset(fd, 0, 2u * sizeof *fd);
	memset(cd, 0, sizeof *cd);
	fb[0].size = SZ(fb[0]);
	fb[0].ctype = KPNP_CT_I32;
	fb[0].name = "health";
	fb[0].offset = 0u;
	fb[0].count = 1u;
	fb[1].size = SZ(fb[1]);
	fb[1].ctype = KPNP_CT_U16;
	fb[1].name = "ammo";
	fb[1].offset = 4u;
	fb[1].count = 1u;
	fd[0].size = SZ(fd[0]);
	fd[0].bind = &fb[0];
	fd[1].size = SZ(fd[1]);
	fd[1].bind = &fb[1];
	cd->size = SZ(*cd);
	cd->row_size = 8u;
	cd->fields = fd;
	cd->field_count = 2u;
}

static void expand_class_and_compile_integration(void)
{
	uint8_t storage[8192];
	kpnp_arena arena;
	kpnp_arena_config ac = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(storage, sizeof storage), NULL);
	kpnp_table_env env;
	kpnp_field_bind fb[2];
	kpnp_field_desc fd[2];
	kpnp_class_desc cd;
	kpnp_bind_elem elems[KPNP_CLASS_MAX_FIELDS];
	size_t count = 0u;
	kpnp_fielddef wire_fields[2];
	kpnp_classdef def;
	const kpnp_class *cls = NULL;
	kpnp_bind_src src;
	const kpnp_binding *binding = NULL;

	init_sample_class_desc(fb, fd, &cd);
	TEST_ASSERT(kpnp_bind_expand_class(NULL, elems, &count) == KPNP_E_INVALID);
	TEST_ASSERT(kpnp_bind_expand_class(&cd, elems, &count) == KPNP_OK);
	TEST_ASSERT(count == 2u);

	memset(wire_fields, 0, sizeof wire_fields);
	wire_fields[0].size = SZ(wire_fields[0]);
	wire_fields[0].form = 0u;
	wire_fields[0].enc = 1u;
	TEST_ASSERT(kpnp_name_from_cstr("health", &wire_fields[0].name) == KPNP_OK);
	wire_fields[1].size = SZ(wire_fields[1]);
	wire_fields[1].form = 0u;
	wire_fields[1].enc = 0u;
	TEST_ASSERT(kpnp_name_from_cstr("ammo", &wire_fields[1].name) == KPNP_OK);

	memset(&def, 0, sizeof def);
	def.size = SZ(def);
	def.id = kpnp_class_id_of(1u);
	def.kind = KPNP_KIND_ENTITY;
	def.fields = wire_fields;
	def.field_count = 2u;
	TEST_ASSERT(kpnp_name_from_cstr("kp.entity", &def.name) == KPNP_OK);

	kpnp_test_arena_start(&arena);
	TEST_ASSERT(kpnp_arena_init(&arena, &ac) == KPNP_OK);
	memset(&env, 0, sizeof env);
	env.size = SZ(env);
	env.table_of = no_tables;
	TEST_ASSERT(kpnp_class_compile(&def, &env, &arena, &cls) == KPNP_OK);

	memset(&src, 0, sizeof src);
	src.elems = elems;
	src.count = count;
	src.row_size = cd.row_size;
	src.client = false;
	TEST_CHECK(kpnp_bind_compile(cls, &src, &arena, &binding) == KPNP_OK);
	TEST_CHECK(binding != NULL);
}

static void fill_bind(kpnp_field_bind *b, const char *name, uint32_t ctype, size_t offset, size_t count, size_t stride)
{
	memset(b, 0, sizeof *b);
	b->size = SZ(*b);
	b->ctype = ctype;
	b->name = name;
	b->offset = offset;
	b->count = count;
	b->stride = stride;
}

/* 7.6: at most KPNP_CLASS_MAX_FIELDS elements in all, whether in one bind or summed over binds. */
static void expand_element_cap(void)
{
	kpnp_field_bind b[3];
	kpnp_bind_elem elems[KPNP_CLASS_MAX_FIELDS];
	size_t count = 0u;
	kpnp_name expected;
	size_t n = KPNP_CLASS_MAX_FIELDS;

	/* Exactly the cap is accepted. */
	fill_bind(&b[0], "a.", KPNP_CT_U8, 0u, n, 1u);
	TEST_ASSERT(kpnp_bind_expand_binds(b, 1u, 512u, elems, &count) == KPNP_OK && count == n);
	TEST_ASSERT(kpnp_name_from_cstr("a.254", &expected) == KPNP_OK);
	TEST_CHECK(kpnp_name_eq(&elems[n - 1u].name, &expected) && elems[n - 1u].offset == n - 1u);

	/* One bind above the cap. */
	fill_bind(&b[0], "a.", KPNP_CT_U8, 0u, n + 1u, 1u);
	reject_one(b, 1u, 512u);

	/* Sum over binds above the cap, though each is within it. */
	fill_bind(&b[0], "a.", KPNP_CT_U8, 0u, 200u, 1u);
	fill_bind(&b[1], "b.", KPNP_CT_U8, 200u, 56u, 1u);
	reject_one(b, 2u, 512u);
	fill_bind(&b[1], "b.", KPNP_CT_U8, 200u, 55u, 1u);
	TEST_CHECK(kpnp_bind_expand_binds(b, 2u, 512u, elems, &count) == KPNP_OK && count == n);
	fill_bind(&b[2], "c", KPNP_CT_U8, 255u, 1u, 0u);
	reject_one(b, 3u, 512u);
}

static void expand_index_names(void)
{
	kpnp_field_bind b;
	kpnp_bind_elem elems[KPNP_CLASS_MAX_FIELDS];
	size_t count = 0u;
	kpnp_name expected;
	char longname[KPNP_NAME_MAX + 2u];
	size_t i;

	fill_bind(&b, "name.", KPNP_CT_U8, 0u, 12u, 1u);
	TEST_ASSERT(kpnp_bind_expand_binds(&b, 1u, 16u, elems, &count) == KPNP_OK && count == 12u);
	TEST_ASSERT(kpnp_name_from_cstr("name.9", &expected) == KPNP_OK);
	TEST_CHECK(kpnp_name_eq(&elems[9].name, &expected));
	TEST_ASSERT(kpnp_name_from_cstr("name.10", &expected) == KPNP_OK);
	TEST_CHECK(kpnp_name_eq(&elems[10].name, &expected) && elems[10].offset == 10u);
	TEST_ASSERT(kpnp_name_from_cstr("name.11", &expected) == KPNP_OK);
	TEST_CHECK(kpnp_name_eq(&elems[11].name, &expected));
	/* every byte of an element's name past its length is zero, the base name's included */
	for (i = 0u; i < count; i++) {
		size_t k;

		for (k = elems[i].name.len; k < sizeof elems[i].name.text; k++) {
			TEST_CHECK_(elems[i].name.text[k] == '\0', "element %u byte %u", (unsigned)i, (unsigned)k);
		}
	}

	/* A name that fits for the indexes 0 to 9 but not once index 10 adds a digit. */
	memset(longname, 'x', sizeof longname);
	longname[KPNP_NAME_MAX - 2u] = '.';
	longname[KPNP_NAME_MAX - 1u] = '\0';
	fill_bind(&b, longname, KPNP_CT_U8, 0u, 10u, 1u);
	TEST_CHECK(kpnp_bind_expand_binds(&b, 1u, 16u, elems, &count) == KPNP_OK && count == 10u);
	b.count = 11u;
	reject_one(&b, 1u, 16u);

	/* A name already above KPNP_NAME_MAX. */
	memset(longname, 'x', sizeof longname);
	longname[KPNP_NAME_MAX + 1u] = '\0';
	fill_bind(&b, longname, KPNP_CT_U8, 0u, 1u, 0u);
	reject_one(&b, 1u, 16u);
}

static void expand_class_misuse(void)
{
	kpnp_field_bind fb[2];
	kpnp_field_desc fd[2];
	kpnp_class_desc cd;
	kpnp_bind_elem elems[KPNP_CLASS_MAX_FIELDS];
	size_t count = 5u;

	init_sample_class_desc(fb, fd, &cd);
	TEST_CHECK(kpnp_bind_expand_class(&cd, NULL, &count) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_bind_expand_class(&cd, elems, NULL) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_bind_expand_class(&cd, elems, &count) == KPNP_OK && count == 2u);

	/* NULL bind in a field. */
	fd[1].bind = NULL;
	TEST_CHECK(kpnp_bind_expand_class(&cd, elems, &count) == KPNP_E_INVALID && count == 0u);
	init_sample_class_desc(fb, fd, &cd);

	/* Wrong bind size. */
	fb[0].size = SZ(fb[0]) - 1u;
	TEST_CHECK(kpnp_bind_expand_class(&cd, elems, &count) == KPNP_E_STRUCT_SIZE && count == 0u);
	fb[0].size = SZ(fb[0]) + 1u;
	TEST_CHECK(kpnp_bind_expand_class(&cd, elems, &count) == KPNP_E_STRUCT_SIZE && count == 0u);
	init_sample_class_desc(fb, fd, &cd);

	/* Non-zero pads of the field descriptor and of the bind. */
	fd[0].pad = 1u;
	TEST_CHECK(kpnp_bind_expand_class(&cd, elems, &count) == KPNP_E_INVALID && count == 0u);
	init_sample_class_desc(fb, fd, &cd);
	fd[1].pad_end = 1u;
	TEST_CHECK(kpnp_bind_expand_class(&cd, elems, &count) == KPNP_E_INVALID && count == 0u);
	init_sample_class_desc(fb, fd, &cd);
	fb[1].pad = 1u;
	TEST_CHECK(kpnp_bind_expand_class(&cd, elems, &count) == KPNP_E_INVALID && count == 0u);
	init_sample_class_desc(fb, fd, &cd);

	/* Wrong field descriptor size and a row too small for the second bind. */
	fd[1].size = SZ(fd[1]) - 1u;
	TEST_CHECK(kpnp_bind_expand_class(&cd, elems, &count) == KPNP_E_STRUCT_SIZE && count == 0u);
	init_sample_class_desc(fb, fd, &cd);
	cd.row_size = 5u;
	TEST_CHECK(kpnp_bind_expand_class(&cd, elems, &count) == KPNP_E_INVALID && count == 0u);
}

/* A member the class cannot hold is KPNP_E_CANNOT_HOLD from kpnp_bind_compile, not an expansion error. */
static void compile_rejects_unholdable_member(void)
{
	uint8_t storage[8192];
	kpnp_arena arena;
	kpnp_arena_config ac = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(storage, sizeof storage), NULL);
	kpnp_table_env env;
	kpnp_field_bind fb;
	kpnp_bind_elem elems[KPNP_CLASS_MAX_FIELDS];
	size_t count = 0u;
	kpnp_fielddef wire_field;
	kpnp_classdef def;
	const kpnp_class *cls = NULL;
	kpnp_bind_src src;
	const kpnp_binding *binding = NULL;

	fill_bind(&fb, "health", KPNP_CT_U8, 0u, 1u, 0u);
	TEST_ASSERT(kpnp_bind_expand_binds(&fb, 1u, 4u, elems, &count) == KPNP_OK && count == 1u);

	memset(&wire_field, 0, sizeof wire_field);
	wire_field.size = SZ(wire_field);
	wire_field.form = 2u;
	wire_field.enc = 0u;
	TEST_ASSERT(kpnp_name_from_cstr("health", &wire_field.name) == KPNP_OK);
	memset(&def, 0, sizeof def);
	def.size = SZ(def);
	def.id = kpnp_class_id_of(1u);
	def.kind = KPNP_KIND_ENTITY;
	def.fields = &wire_field;
	def.field_count = 1u;
	TEST_ASSERT(kpnp_name_from_cstr("kp.entity", &def.name) == KPNP_OK);

	kpnp_test_arena_start(&arena);
	TEST_ASSERT(kpnp_arena_init(&arena, &ac) == KPNP_OK);
	memset(&env, 0, sizeof env);
	env.size = SZ(env);
	env.table_of = no_tables;
	TEST_ASSERT(kpnp_class_compile(&def, &env, &arena, &cls) == KPNP_OK);

	memset(&src, 0, sizeof src);
	src.elems = elems;
	src.count = count;
	src.row_size = 4u;
	/* A form 2 field (a byte string) in an integer member cannot be held. */
	TEST_CHECK(kpnp_bind_compile(cls, &src, &arena, &binding) == KPNP_E_CANNOT_HOLD);
	TEST_CHECK(binding == NULL);
}

TEST_LIST = {
	{"expand_scalar_and_array", expand_scalar_and_array},
	{"expand_rejects_misuse", expand_rejects_misuse},
	{"expand_class_and_compile_integration", expand_class_and_compile_integration},
	{"expand_element_cap", expand_element_cap},
	{"expand_index_names", expand_index_names},
	{"expand_class_misuse", expand_class_misuse},
	{"compile_rejects_unholdable_member", compile_rejects_unholdable_member},
	{NULL, NULL}
};
