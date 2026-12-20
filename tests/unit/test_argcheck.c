/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.argcheck: the argument checks every public function shares (src/base/kpnp_argcheck.h): arrays of
   versioned structs strided by their first element's size, loading a smaller caller's struct, flags and text. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_argcheck.h"

/* A versioned struct whose first version ended before c: a caller built against that version has a smaller one. */
typedef struct two_versions {
	uint32_t size;
	uint32_t a;
	uint32_t b;
	uint32_t c;
} two_versions;

typedef struct first_version {
	uint32_t size;
	uint32_t a;
	uint32_t b;
} first_version;

/* A caller built against a header newer than the library's: one member more. */
typedef struct newer_version {
	two_versions now;
	uint32_t d;
} newer_version;

#define V1 sizeof(first_version)
#define NOW sizeof(two_versions)

static void smaller_caller_strided(void)
{
	first_version old[3];
	two_versions got;
	size_t i;

	memset(old, 0, sizeof old);
	for (i = 0u; i < 3u; i++) {
		old[i].size = (uint32_t)V1;
		old[i].a = (uint32_t)(10u + i);
		old[i].b = (uint32_t)(20u + i);
	}
	TEST_CHECK(kpnp_arg_array(old, 3u, V1, NOW) == KPNP_OK);
	for (i = 0u; i < 3u; i++) {
		TEST_CHECK(kpnp_strided_at(old, i) == (const void *)&old[i]);
		memset(&got, 0xAB, sizeof got);
		kpnp_arg_load(&got, sizeof got, kpnp_strided_at(old, i));
		TEST_CHECK(got.a == 10u + i && got.b == 20u + i);
		TEST_CHECK_(got.c == 0u, "the member the caller's struct lacks reads as zero (element %u)", (unsigned)i);
	}
}

static void same_size_strided(void)
{
	two_versions now[2];

	memset(now, 0, sizeof now);
	now[0].size = (uint32_t)NOW;
	now[1].size = (uint32_t)NOW;
	TEST_CHECK(kpnp_arg_array(now, 2u, V1, NOW) == KPNP_OK);
	TEST_CHECK(kpnp_strided_at(now, 1u) == (const void *)&now[1]);
}

static void larger_caller_refused(void)
{
	newer_version newer[2];

	memset(newer, 0, sizeof newer);
	newer[0].now.size = (uint32_t)sizeof(newer_version);
	newer[1].now.size = (uint32_t)sizeof(newer_version);
	TEST_CHECK(kpnp_arg_array(newer, 2u, V1, NOW) == KPNP_E_STRUCT_SIZE);
}

static void sizes_must_agree(void)
{
	two_versions now[3];

	memset(now, 0, sizeof now);
	now[0].size = (uint32_t)NOW;
	now[1].size = (uint32_t)NOW;
	now[2].size = (uint32_t)V1;
	TEST_CHECK(kpnp_arg_array(now, 3u, V1, NOW) == KPNP_E_STRUCT_SIZE);
	now[0].size = 0u;
	TEST_CHECK(kpnp_arg_array(now, 1u, V1, NOW) == KPNP_E_STRUCT_SIZE);
}

static void empty_and_null_arrays(void)
{
	TEST_CHECK(kpnp_arg_array(NULL, 0u, V1, NOW) == KPNP_OK);
	TEST_CHECK(kpnp_arg_array(NULL, 1u, V1, NOW) == KPNP_E_INVALID);
}

static void load_never_reads_past_the_library_size(void)
{
	newer_version newer;
	two_versions got;

	memset(&newer, 0, sizeof newer);
	newer.now.size = (uint32_t)sizeof newer;
	newer.now.c = 7u;
	newer.d = 9u;
	kpnp_arg_load(&got, sizeof got, &newer);
	TEST_CHECK(got.c == 7u);
	TEST_CHECK(got.size == (uint32_t)sizeof newer);
}

static void flags_and_text(void)
{
	char longest[KPNP_NAME_MAX + 2u];

	TEST_CHECK(kpnp_arg_flag(0u) && kpnp_arg_flag(1u) && !kpnp_arg_flag(2u));
	TEST_CHECK(!kpnp_arg_text(NULL, 0u, 10u));
	TEST_CHECK(kpnp_arg_text("", 0u, 10u));
	TEST_CHECK(!kpnp_arg_text("", 1u, 10u));
	memset(longest, 'a', sizeof longest);
	longest[KPNP_NAME_MAX] = '\0';
	TEST_CHECK(kpnp_arg_text(longest, 1u, KPNP_NAME_MAX));
	longest[KPNP_NAME_MAX] = 'a';
	longest[KPNP_NAME_MAX + 1u] = '\0';
	TEST_CHECK(!kpnp_arg_text(longest, 1u, KPNP_NAME_MAX));
}

static void numbers_in_range(void)
{
	TEST_CHECK(!kpnp_arg_class(kpnp_class_id_of(0u)));
	TEST_CHECK(kpnp_arg_class(kpnp_class_id_of(1u)));
	TEST_CHECK(kpnp_arg_class(kpnp_class_id_of(KPNP_CLASS_NUM_MAX)));
	TEST_CHECK(!kpnp_arg_class(kpnp_class_id_of(KPNP_CLASS_NUM_MAX + 1u)));
	TEST_CHECK(!kpnp_arg_table(kpnp_table_id_of(0u)));
	TEST_CHECK(kpnp_arg_table(kpnp_table_id_of(KPNP_TABLE_NUM_MAX)));
	TEST_CHECK(!kpnp_arg_table(kpnp_table_id_of(KPNP_TABLE_NUM_MAX + 1u)));
	TEST_CHECK(kpnp_arg_stub(KPNP_OK) == KPNP_E_NOT_IMPLEMENTED);
	TEST_CHECK(kpnp_arg_stub(KPNP_E_INVALID) == KPNP_E_INVALID);
}

/* The pad of a struct the caller gives is zero, byte for byte; a struct the caller gives has its size and then its
   pad checked, the size first. */
static void pads_and_given_structs(void)
{
	uint8_t pad[7] = {0u, 0u, 0u, 0u, 0u, 0u, 0u};
	size_t i;

	TEST_CHECK(kpnp_arg_pad_zero(pad, sizeof pad));
	TEST_CHECK(kpnp_arg_pad_zero(NULL, 0u));
	for (i = 0u; i < sizeof pad; i++) {
		pad[i] = 1u;
		TEST_CHECK_(!kpnp_arg_pad_zero(pad, sizeof pad), "pad byte %u set", (unsigned)i);
		TEST_CHECK_(kpnp_arg_pad_zero(pad + i + 1u, sizeof pad - i - 1u), "bytes after %u", (unsigned)i);
		pad[i] = 0u;
	}
	TEST_CHECK(kpnp_arg_in(16u, 16u, 0u) == KPNP_OK);
	TEST_CHECK(kpnp_arg_in(16u, 16u, 1u) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_arg_in(15u, 16u, 1u) == KPNP_E_STRUCT_SIZE);
	TEST_CHECK(kpnp_arg_in(17u, 16u, 0u) == KPNP_E_STRUCT_SIZE);
	TEST_CHECK(kpnp_arg_in(0u, 16u, 0u) == KPNP_E_STRUCT_SIZE);
}

TEST_LIST = {
	{"smaller_caller_strided", smaller_caller_strided},
	{"same_size_strided", same_size_strided},
	{"larger_caller_refused", larger_caller_refused},
	{"sizes_must_agree", sizes_must_agree},
	{"empty_and_null_arrays", empty_and_null_arrays},
	{"load_never_reads_past_the_library_size", load_never_reads_past_the_library_size},
	{"flags_and_text", flags_and_text},
	{"numbers_in_range", numbers_in_range},
	{"pads_and_given_structs", pads_and_given_structs},
	{NULL, NULL}
};
