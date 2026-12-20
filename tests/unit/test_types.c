/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.types: the result codes, the domain types and their helpers (kpnp/types.h). */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "kpnp_test_count.h"
#include "kpnp/types.h"
#include "kpnp_test_rand.h"

/* The sizes, proved where they are compiled: the one-member types are as big as their member, and each checked
   string is its length bytes and its text, with no padding (every member is a byte or an array of char): one byte
   and 64 for a name and a game directory, three bytes and 64 for an extension name (len, draft, prefix_len), one
   byte and 128 for both paths. The text is the longest value the RFC allows and its NUL. */
_Static_assert(sizeof(kpnp_result) == 4, "kpnp_result is 32 bits");
_Static_assert(sizeof(kpnp_conn_id) == sizeof(uint32_t), "kpnp_conn_id is its member");
_Static_assert(sizeof(kpnp_seq16) == sizeof(uint16_t), "kpnp_seq16 is its member");
_Static_assert(sizeof(kpnp_seq) == sizeof(uint64_t), "kpnp_seq is its member");
_Static_assert(sizeof(kpnp_stream_id) == sizeof(uint32_t), "kpnp_stream_id is its member");
_Static_assert(sizeof(kpnp_stream_off) == sizeof(uint64_t), "kpnp_stream_off is its member");
_Static_assert(sizeof(kpnp_level_serial) == sizeof(uint64_t), "kpnp_level_serial is its member");
_Static_assert(sizeof(kpnp_snap_num) == sizeof(uint64_t), "kpnp_snap_num is its member");
_Static_assert(sizeof(kpnp_tick) == sizeof(uint64_t), "kpnp_tick is its member");
_Static_assert(sizeof(kpnp_cmd_num) == sizeof(uint64_t), "kpnp_cmd_num is its member");
_Static_assert(sizeof(kpnp_time_us) == sizeof(uint64_t), "kpnp_time_us is its member");
_Static_assert(sizeof(kpnp_dur_us) == sizeof(uint64_t), "kpnp_dur_us is its member");
_Static_assert(sizeof(kpnp_entity) == sizeof(uint32_t), "kpnp_entity is its member");
_Static_assert(sizeof(kpnp_class_id) == sizeof(uint32_t), "kpnp_class_id is its member");
_Static_assert(sizeof(kpnp_table_id) == sizeof(uint32_t), "kpnp_table_id is its member");
_Static_assert(sizeof(kpnp_table_ix) == sizeof(uint32_t), "kpnp_table_ix is its member");
_Static_assert(sizeof(kpnp_field_ix) == sizeof(uint32_t), "kpnp_field_ix is its member");
_Static_assert(sizeof(kpnp_entry_ix) == sizeof(uint32_t), "kpnp_entry_ix is its member");
_Static_assert(sizeof(kpnp_file_off) == sizeof(uint64_t), "kpnp_file_off is its member");
_Static_assert(sizeof(kpnp_msg_type) == sizeof(uint64_t), "kpnp_msg_type is its member");
_Static_assert(sizeof(kpnp_close_reason) == sizeof(uint64_t), "kpnp_close_reason is its member");
_Static_assert(sizeof(kpnp_rate) == sizeof(uint64_t), "kpnp_rate is its member");
_Static_assert(sizeof(kpnp_param_id) == sizeof(uint64_t), "kpnp_param_id is its member");
_Static_assert(sizeof(kpnp_proto_ver) == sizeof(uint32_t), "kpnp_proto_ver is its member");
_Static_assert(sizeof(kpnp_sha256) == 32, "kpnp_sha256 is 32 bytes");
_Static_assert(sizeof(kpnp_span) == sizeof(const uint8_t *) + sizeof(size_t), "kpnp_span is pointer and length");
_Static_assert(sizeof(kpnp_mspan) == sizeof(uint8_t *) + sizeof(size_t), "kpnp_mspan is pointer and length");
_Static_assert(sizeof(kpnp_name) == 65, "kpnp_name is a length and 64 bytes of text");
_Static_assert(sizeof(kpnp_ext_name) == 67, "kpnp_ext_name is three bytes and 64 bytes of text");
_Static_assert(sizeof(kpnp_gamedir) == 65, "kpnp_gamedir is a length and 64 bytes of text");
_Static_assert(sizeof(kpnp_manifest_path) == 129, "kpnp_manifest_path is a length and 128 bytes of text");
_Static_assert(sizeof(kpnp_path) == 129, "kpnp_path is a length and 128 bytes of text");
_Static_assert(sizeof(((kpnp_ext_name *)0)->text) == 64, "an extension name of 63 bytes and its NUL fit (4.7)");
_Static_assert(sizeof(((kpnp_gamedir *)0)->text) == 64, "a game directory of 63 bytes and its NUL fit (7.1)");

static void struct_sizes(void)
{
	/* the proof is the _Static_asserts above: this case passes when the file compiles */
}

static void seq16_newer_table(void)
{
	/* 5.3: (s - h) modulo 65536 in 1..32767 is newer */
	static const struct {
		uint16_t s, h;
		bool newer;
	} cases[] = {
		{ 1, 0, true }, { 32767, 0, true }, { 32768, 0, false }, { 0, 65535, true },
		{ 0, 0, false }, { 65535, 32767, false }, { 65535, 32768, true },
	};
	size_t i;
	uint32_t s;
	uint32_t newer = 0;

	for (i = 0; i < COUNT_OF(cases); i++) {
		TEST_CHECK_(kpnp_seq16_newer(kpnp_seq16_of(cases[i].s), kpnp_seq16_of(cases[i].h)) == cases[i].newer,
			"newer(%u, %u)", (unsigned)cases[i].s, (unsigned)cases[i].h);
	}
	/* from any highest, 32767 of the 65536 values are newer */
	for (s = 0; s < 65536u; s++) {
		if (kpnp_seq16_newer(kpnp_seq16_of((uint16_t)s), kpnp_seq16_of(12345u))) {
			newer++;
		}
	}
	TEST_CHECK(newer == 32767u);
}

static void seq16_next_wraps(void)
{
	TEST_CHECK(kpnp_seq16_next(kpnp_seq16_of(0u)).v == 1u);
	TEST_CHECK(kpnp_seq16_next(kpnp_seq16_of(65534u)).v == 65535u);
	TEST_CHECK(kpnp_seq16_next(kpnp_seq16_of(65535u)).v == 0u);
}

/* One extension against its properties: the low 16 bits are w, the distance is at most 32768, a newer w lands above
   ref and any other at or below it, and ref extends to itself. Only a ref within 32768 of either end of the
   range may fail. False after reporting the first broken property. */
static bool extend_holds(kpnp_seq16 w, kpnp_seq ref)
{
	kpnp_seq got = kpnp_seq_of(0u);
	bool newer = kpnp_seq16_newer(w, kpnp_seq_low16(ref));
	uint64_t d;

	if (!kpnp_seq_extend(w, ref, &got)) {
		return TEST_CHECK_(ref.v < 32768u || ref.v > UINT64_MAX - 32768u, "extend(%u, %llu) failed",
			(unsigned)w.v, (unsigned long long)ref.v) != 0;
	}
	d = got.v > ref.v ? got.v - ref.v : ref.v - got.v;
	if (TEST_CHECK_(kpnp_seq_low16(got).v == w.v && d <= 32768u, "extend(%u, %llu) = %llu", (unsigned)w.v,
		    (unsigned long long)ref.v, (unsigned long long)got.v) == 0) {
		return false;
	}
	/* newer: above ref; otherwise ref itself or below it */
	if (TEST_CHECK_(newer ? got.v > ref.v : got.v <= ref.v, "extend(%u, %llu) on the wrong side",
		    (unsigned)w.v, (unsigned long long)ref.v) == 0) {
		return false;
	}
	return TEST_CHECK_(kpnp_seq_extend(kpnp_seq_low16(ref), ref, &got) && got.v == ref.v, "self extend of %llu",
		(unsigned long long)ref.v) != 0;
}

static void seq_extend(void)
{
	kpnp_seq out = kpnp_seq_of(77u);
	kpnp_seq near_top = kpnp_seq_of(UINT64_MAX - 100u);
	kpnp_test_rand rng = kpnp_test_rand_seed(UINT64_C(0x5EED0001));
	uint32_t i;

	TEST_CHECK(kpnp_seq_extend(kpnp_seq16_of(2u), kpnp_seq_of(65534u), &out) && out.v == 65538u);
	TEST_CHECK(kpnp_seq_extend(kpnp_seq16_of(65534u), kpnp_seq_of(65538u), &out) && out.v == 65534u);
	TEST_CHECK(kpnp_seq_extend(kpnp_seq16_of(3u), kpnp_seq_of(3u), &out) && out.v == 3u);

	/* 5.3's boundaries: 32767 ahead is newer, 32768 ahead is older */
	TEST_CHECK(kpnp_seq_extend(kpnp_seq16_of(32767u), kpnp_seq_of(0u), &out) && out.v == 32767u);
	TEST_CHECK(kpnp_seq_extend(kpnp_seq16_of(32768u), kpnp_seq_of(65536u), &out) && out.v == 32768u);
	TEST_CHECK(kpnp_seq_extend(kpnp_seq16_of(0u), kpnp_seq_of(65535u), &out) && out.v == 65536u);
	TEST_CHECK(kpnp_seq_extend(kpnp_seq16_of(65535u), kpnp_seq_of(65536u), &out) && out.v == 65535u);

	/* below zero: false, *out unchanged */
	out = kpnp_seq_of(77u);
	TEST_CHECK(!kpnp_seq_extend(kpnp_seq16_of(32768u), kpnp_seq_of(0u), &out));
	TEST_CHECK(!kpnp_seq_extend(kpnp_seq16_of(65535u), kpnp_seq_of(3u), &out));
	TEST_CHECK(out.v == 77u);
	/* above 2^64-1: false too, nothing wraps */
	TEST_CHECK(!kpnp_seq_extend(kpnp_seq16_of(0x1000u), near_top, &out));
	TEST_CHECK(out.v == 77u);

	TEST_CHECK(kpnp_seq_low16(kpnp_seq_of(65538u)).v == 2u);
	TEST_CHECK(kpnp_seq_wraps(kpnp_seq_of(65538u)) == 1u);
	TEST_CHECK(kpnp_seq_wraps(kpnp_seq_of(65535u)) == 0u);

	for (i = 0; i < 100000u; i++) {
		uint64_t bits = kpnp_test_rand_next(&rng);
		uint64_t shift = kpnp_test_rand_next(&rng) % 64u;
		uint64_t wire = kpnp_test_rand_next(&rng);

		if (!extend_holds(kpnp_seq16_of((uint16_t)wire), kpnp_seq_of(bits >> shift))) {
			break;
		}
	}
}

static void msg_type_may_skip(void)
{
	/* 6.3: the lowest bit zero means skippable */
	TEST_CHECK(kpnp_msg_type_may_skip(kpnp_msg_type_of(0u)));
	TEST_CHECK(kpnp_msg_type_may_skip(kpnp_msg_type_of(2u)));
	TEST_CHECK(kpnp_msg_type_may_skip(kpnp_msg_type_of(48u)));
	TEST_CHECK(!kpnp_msg_type_may_skip(kpnp_msg_type_of(1u)));
	TEST_CHECK(!kpnp_msg_type_may_skip(kpnp_msg_type_of(9u)));
	TEST_CHECK(!kpnp_msg_type_may_skip(kpnp_msg_type_of(41u)));
}

/* 6.5: each name is the number of the table, written out here from the RFC. */
static void msg_type_names(void)
{
	TEST_CHECK(KPNP_MSG_PAD == 0u && KPNP_MSG_STREAM == 1u && KPNP_MSG_EVENT == 2u && KPNP_MSG_SNAP == 3u);
	TEST_CHECK(KPNP_MSG_INPUT == 5u && KPNP_MSG_CLOSE == 7u && KPNP_MSG_HELLO == 9u && KPNP_MSG_LEVEL == 11u);
	TEST_CHECK(KPNP_MSG_CLASSDEF == 13u && KPNP_MSG_TABLEDEF == 15u && KPNP_MSG_TABLESET == 17u);
	TEST_CHECK(KPNP_MSG_BASELINE == 19u && KPNP_MSG_MANIFEST == 21u && KPNP_MSG_READY == 23u);
	TEST_CHECK(KPNP_MSG_ENTER == 25u && KPNP_MSG_LEGACY == 27u && KPNP_MSG_COMMAND == 29u);
	TEST_CHECK(KPNP_MSG_USERINFO == 31u && KPNP_MSG_FILEREQ == 33u && KPNP_MSG_FILEDATA == 35u);
	TEST_CHECK(KPNP_MSG_PARAM == 37u && KPNP_MSG_GAMEDATA == 39u && KPNP_MSG_CEVENT == 41u);
}

static void time_arith(void)
{
	kpnp_time_us out = kpnp_time_of(1u);
	kpnp_dur_us dout = kpnp_dur_of(1u);

	TEST_CHECK(kpnp_time_add(kpnp_time_of(10u), kpnp_dur_of(5u), &out) && out.v == 15u);
	TEST_CHECK(kpnp_time_add(kpnp_time_of(UINT64_MAX - 1u), kpnp_dur_of(1u), &out) && out.v == UINT64_MAX);
	out = kpnp_time_of(99u);
	TEST_CHECK(!kpnp_time_add(kpnp_time_of(UINT64_MAX), kpnp_dur_of(1u), &out));
	TEST_CHECK(out.v == 99u);

	/* since never goes below zero */
	TEST_CHECK(kpnp_time_since(kpnp_time_of(20u), kpnp_time_of(5u)).v == 15u);
	TEST_CHECK(kpnp_time_since(kpnp_time_of(5u), kpnp_time_of(20u)).v == 0u);
	TEST_CHECK(kpnp_time_since(kpnp_time_of(5u), kpnp_time_of(5u)).v == 0u);
	TEST_CHECK(kpnp_time_since(kpnp_time_of(UINT64_MAX), kpnp_time_of(0u)).v == UINT64_MAX);

	TEST_CHECK(kpnp_time_lt(kpnp_time_of(5u), kpnp_time_of(20u)));
	TEST_CHECK(!kpnp_time_lt(kpnp_time_of(20u), kpnp_time_of(5u)));
	TEST_CHECK(!kpnp_time_lt(kpnp_time_of(5u), kpnp_time_of(5u)));
	TEST_CHECK(kpnp_time_eq(kpnp_time_of(5u), kpnp_time_of(5u)));
	TEST_CHECK(!kpnp_time_eq(kpnp_time_of(5u), kpnp_time_of(6u)));

	TEST_CHECK(kpnp_dur_of_ms(1500u).v == 1500000u);
	TEST_CHECK(kpnp_dur_of_ms(0u).v == 0u);
	TEST_CHECK(kpnp_dur_of_ms(UINT32_MAX).v == (uint64_t)UINT32_MAX * 1000u);
	TEST_CHECK(kpnp_dur_lt(kpnp_dur_of(1u), kpnp_dur_of(2u)));
	TEST_CHECK(!kpnp_dur_lt(kpnp_dur_of(2u), kpnp_dur_of(2u)));
	TEST_CHECK(kpnp_dur_add(kpnp_dur_of(3u), kpnp_dur_of(4u), &dout) && dout.v == 7u);
	dout = kpnp_dur_of(99u);
	TEST_CHECK(!kpnp_dur_add(kpnp_dur_of(UINT64_MAX), kpnp_dur_of(1u), &dout));
	TEST_CHECK(dout.v == 99u);
	TEST_CHECK(kpnp_dur_add(kpnp_dur_of(UINT64_MAX - 1u), kpnp_dur_of(1u), &dout) && dout.v == UINT64_MAX);
}

/* one case function per counter type: _lt, _dist, _next and the equality every type has */
#define COUNTER_CASE(T, S) \
	static void counter_##S(void) \
	{ \
		T a = kpnp_##S##_of(5u); \
		T b = kpnp_##S##_of(9u); \
		T out = kpnp_##S##_of(77u); \
		TEST_CHECK(kpnp_##S##_lt(a, b)); \
		TEST_CHECK(!kpnp_##S##_lt(b, a)); \
		TEST_CHECK(!kpnp_##S##_lt(a, a)); \
		TEST_CHECK(kpnp_##S##_dist(a, b) == 4u); \
		TEST_CHECK(kpnp_##S##_dist(b, a) == 0u); \
		TEST_CHECK(kpnp_##S##_dist(a, a) == 0u); \
		TEST_CHECK(kpnp_##S##_eq(a, kpnp_##S##_of(5u)) && !kpnp_##S##_eq(a, b)); \
		TEST_CHECK(kpnp_##S##_next(a, &out) && out.v == 6u); \
		TEST_CHECK(kpnp_##S##_next(kpnp_##S##_of(UINT64_MAX - 1u), &out) && out.v == UINT64_MAX); \
		out = kpnp_##S##_of(77u); \
		TEST_CHECK(!kpnp_##S##_next(kpnp_##S##_of(UINT64_MAX), &out)); \
		TEST_CHECK(out.v == 77u); \
	}

COUNTER_CASE(kpnp_seq, seq)
COUNTER_CASE(kpnp_level_serial, level_serial)
COUNTER_CASE(kpnp_snap_num, snap_num)
COUNTER_CASE(kpnp_tick, tick)
COUNTER_CASE(kpnp_cmd_num, cmd_num)

/* one case function per offset type: _lt, _dist, _eq and the checked _add, up to the largest size_t */
#define OFFSET_CASE(T, S) \
	static void offset_##S(void) \
	{ \
		T a = kpnp_##S##_of(5u); \
		T b = kpnp_##S##_of(9u); \
		T out = kpnp_##S##_of(77u); \
		TEST_CHECK(kpnp_##S##_lt(a, b)); \
		TEST_CHECK(!kpnp_##S##_lt(b, a)); \
		TEST_CHECK(!kpnp_##S##_lt(a, a)); \
		TEST_CHECK(kpnp_##S##_dist(a, b) == 4u); \
		TEST_CHECK(kpnp_##S##_dist(b, a) == 0u); \
		TEST_CHECK(kpnp_##S##_eq(a, kpnp_##S##_of(5u)) && !kpnp_##S##_eq(a, b)); \
		TEST_CHECK(kpnp_##S##_add(kpnp_##S##_of(10u), 5u, &out) && out.v == 15u); \
		TEST_CHECK(kpnp_##S##_add(kpnp_##S##_of(UINT64_MAX - 5u), 5u, &out) && out.v == UINT64_MAX); \
		TEST_CHECK(kpnp_##S##_add(kpnp_##S##_of(UINT64_MAX - (uint64_t)SIZE_MAX), SIZE_MAX, &out) \
			&& out.v == UINT64_MAX); \
		out = kpnp_##S##_of(77u); \
		TEST_CHECK(!kpnp_##S##_add(kpnp_##S##_of(UINT64_MAX - 5u), 6u, &out)); \
		TEST_CHECK(!kpnp_##S##_add(kpnp_##S##_of(UINT64_MAX - (uint64_t)SIZE_MAX + 1u), SIZE_MAX, &out)); \
		TEST_CHECK(out.v == 77u); \
	}

OFFSET_CASE(kpnp_stream_off, stream_off)
OFFSET_CASE(kpnp_file_off, file_off)

static void counter_set(void)
{
	counter_seq();
	counter_level_serial();
	counter_snap_num();
	counter_tick();
	counter_cmd_num();
	offset_stream_off();
	offset_file_off();

	/* 7.1, 8.3, 10: zero is none for a level serial, a snapshot number and a command number */
	TEST_CHECK(kpnp_level_serial_is_none(kpnp_level_serial_of(0u)));
	TEST_CHECK(!kpnp_level_serial_is_none(kpnp_level_serial_of(1u)));
	TEST_CHECK(kpnp_snap_num_is_none(kpnp_snap_num_of(0u)));
	TEST_CHECK(!kpnp_snap_num_is_none(kpnp_snap_num_of(1u)));
	TEST_CHECK(kpnp_cmd_num_is_none(kpnp_cmd_num_of(0u)));
	TEST_CHECK(!kpnp_cmd_num_is_none(kpnp_cmd_num_of(1u)));
}

static void domain_helpers(void)
{
	TEST_CHECK(!kpnp_conn_id_valid(kpnp_conn_id_of(0u)));
	TEST_CHECK(kpnp_conn_id_valid(kpnp_conn_id_of(0x5e01c2a7u)));

	TEST_CHECK(!kpnp_conn_id_eq(kpnp_conn_id_of(7u), kpnp_conn_id_of(8u)));
	TEST_CHECK(kpnp_seq16_eq(kpnp_seq16_of(7u), kpnp_seq16_of(7u)));
	TEST_CHECK(kpnp_stream_id_eq(kpnp_stream_id_of(7u), kpnp_stream_id_of(7u)));
	TEST_CHECK(!kpnp_entity_eq(kpnp_entity_of(7u), kpnp_entity_of(8u)));
	TEST_CHECK(kpnp_class_id_eq(kpnp_class_id_of(7u), kpnp_class_id_of(7u)));
	TEST_CHECK(!kpnp_table_id_eq(kpnp_table_id_of(7u), kpnp_table_id_of(8u)));
	TEST_CHECK(kpnp_table_ix_eq(kpnp_table_ix_of(7u), kpnp_table_ix_of(7u)));
	TEST_CHECK(!kpnp_field_ix_eq(kpnp_field_ix_of(7u), kpnp_field_ix_of(8u)));
	TEST_CHECK(kpnp_entry_ix_eq(kpnp_entry_ix_of(7u), kpnp_entry_ix_of(7u)));
	TEST_CHECK(!kpnp_msg_type_eq(kpnp_msg_type_of(7u), kpnp_msg_type_of(8u)));
	TEST_CHECK(kpnp_close_reason_eq(kpnp_close_reason_of(7u), kpnp_close_reason_of(7u)));
	TEST_CHECK(!kpnp_rate_eq(kpnp_rate_of(7u), kpnp_rate_of(8u)));
	TEST_CHECK(kpnp_param_id_eq(kpnp_param_id_of(7u), kpnp_param_id_of(7u)));
	TEST_CHECK(!kpnp_param_id_eq(kpnp_param_id_of(7u), kpnp_param_id_of(8u)));
	TEST_CHECK(kpnp_proto_ver_eq(kpnp_proto_ver_of(32u), kpnp_proto_ver_of(32u)));
	TEST_CHECK(kpnp_dur_eq(kpnp_dur_of(7u), kpnp_dur_of(7u)));
}

/* sets the text of a checked string the way its parser would: bytes, a NUL, then zeros */
static void set_text(char *dst, size_t cap, const char *src)
{
	memset(dst, 0, cap);
	memcpy(dst, src, strlen(src) + 1u);
}

static void span_helpers(void)
{
	static const uint8_t one[] = { 1, 2, 3 };
	uint8_t copy[3] = { 1, 2, 3 };
	uint8_t other[3] = { 1, 2, 4 };
	kpnp_mspan m = kpnp_mspan_of(copy, sizeof copy);
	kpnp_span s = kpnp_span_of(one, sizeof one);
	kpnp_span none = kpnp_span_of(NULL, 0u);
	kpnp_mspan mnone = kpnp_mspan_of(NULL, 0u);

	TEST_CHECK(s.p == one && s.n == 3u);
	TEST_CHECK(kpnp_span_eq(s, kpnp_span_of(copy, sizeof copy)));
	TEST_CHECK(!kpnp_span_eq(s, kpnp_span_of(other, sizeof other)));
	TEST_CHECK(!kpnp_span_eq(s, kpnp_span_of(one, 2u)));
	TEST_CHECK(none.p == NULL && none.n == 0u);
	TEST_CHECK(kpnp_span_eq(none, kpnp_span_of(one, 0u)));
	TEST_CHECK(kpnp_span_eq(none, none));
	TEST_CHECK(m.p == copy && m.n == 3u);
	TEST_CHECK(kpnp_mspan_const(m).p == copy && kpnp_mspan_const(m).n == 3u);
	TEST_CHECK(mnone.p == NULL && mnone.n == 0u);
	TEST_CHECK(kpnp_span_eq(kpnp_mspan_const(mnone), none));
}

static void sha256_helpers(void)
{
	uint8_t bytes[33];
	kpnp_sha256 d1;
	kpnp_sha256 d2;
	kpnp_sha256 out;

	memset(d1.b, 7, sizeof d1.b);
	memset(d2.b, 7, sizeof d2.b);
	TEST_CHECK(kpnp_sha256_eq(&d1, &d2));
	d2.b[31] = 8;
	TEST_CHECK(!kpnp_sha256_eq(&d1, &d2));
	d2.b[31] = 7;
	d2.b[0] = 0;
	TEST_CHECK(!kpnp_sha256_eq(&d1, &d2));

	/* 12.1: a digest is 32 bytes; any other length leaves *out untouched */
	memset(bytes, 7, sizeof bytes);
	memset(out.b, 0, sizeof out.b);
	TEST_CHECK(kpnp_sha256_from_span(kpnp_span_of(bytes, 32u), &out));
	TEST_CHECK(kpnp_sha256_eq(&out, &d1));
	memset(out.b, 0xAA, sizeof out.b);
	memcpy(&d2, &out, sizeof d2);
	TEST_CHECK(!kpnp_sha256_from_span(kpnp_span_of(bytes, 31u), &out));
	TEST_CHECK(!kpnp_sha256_from_span(kpnp_span_of(bytes, 33u), &out));
	TEST_CHECK(!kpnp_sha256_from_span(kpnp_span_of(NULL, 0u), &out));
	TEST_CHECK(kpnp_sha256_eq(&out, &d2));
}

static void checked_strings(void)
{
	kpnp_name a = { 8, { 0 } };
	kpnp_name b = { 8, { 0 } };
	kpnp_ext_name x = { 21, 1, 5, { 0 } };
	kpnp_ext_name y = { 21, 1, 5, { 0 } };

	set_text(a.text, sizeof a.text, "kp.sound");
	set_text(b.text, sizeof b.text, "kp.sound");
	TEST_CHECK(kpnp_name_eq(&a, &b));
	TEST_CHECK(kpnp_name_span(&a).n == 8u && kpnp_name_span(&a).p == (const uint8_t *)a.text);
	b.text[7] = 'e';
	TEST_CHECK(!kpnp_name_eq(&a, &b));
	b.text[7] = 'd';
	b.len = 7;
	TEST_CHECK(!kpnp_name_eq(&a, &b));

	/* 4.7's example of a draft name: prefix "MYMOD" (5 bytes), 21 bytes in all */
	set_text(x.text, sizeof x.text, "MYMOD_DRAFT_RAGDOLL_2");
	set_text(y.text, sizeof y.text, "MYMOD_DRAFT_RAGDOLL_2");
	TEST_CHECK(kpnp_ext_name_eq(&x, &y));
	TEST_CHECK(kpnp_ext_name_span(&x).n == 21u);
	y.text[20] = '3';
	TEST_CHECK(!kpnp_ext_name_eq(&x, &y));
	y.text[20] = '2';
	y.len = 20;
	TEST_CHECK(!kpnp_ext_name_eq(&x, &y));
}

static void checked_paths(void)
{
	kpnp_gamedir g = { 4, { 0 } };
	kpnp_gamedir h = { 4, { 0 } };
	kpnp_manifest_path mp = { 8, { 0 } };
	kpnp_manifest_path mq = { 8, { 0 } };
	kpnp_manifest_path empty = { 0, { 0 } };
	kpnp_path p = { 8, { 0 } };
	kpnp_path q = { 8, { 0 } };

	set_text(g.text, sizeof g.text, "main");
	set_text(h.text, sizeof h.text, "main");
	TEST_CHECK(kpnp_gamedir_eq(&g, &h));
	TEST_CHECK(kpnp_gamedir_span(&g).n == 4u);
	h.text[3] = 'm';
	TEST_CHECK(!kpnp_gamedir_eq(&g, &h));
	h.text[3] = 'n';
	h.len = 3;
	TEST_CHECK(!kpnp_gamedir_eq(&g, &h));

	set_text(mp.text, sizeof mp.text, "pak0.pak");
	set_text(mq.text, sizeof mq.text, "pak0.pak");
	TEST_CHECK(kpnp_manifest_path_eq(&mp, &mq));
	mq.text[3] = '1';
	TEST_CHECK(!kpnp_manifest_path_eq(&mp, &mq));
	mq.text[3] = '0';
	mq.len = 7;
	TEST_CHECK(!kpnp_manifest_path_eq(&mp, &mq));
	/* the empty manifest path is a value (12.1 gives only an upper bound): it has no bytes and differs from any other */
	TEST_CHECK(kpnp_manifest_path_eq(&empty, &empty));
	TEST_CHECK(kpnp_manifest_path_span(&empty).n == 0u);
	TEST_CHECK(!kpnp_manifest_path_eq(&empty, &mp));

	set_text(p.text, sizeof p.text, "pak0.pak");
	set_text(q.text, sizeof q.text, "pak0.pak");
	TEST_CHECK(kpnp_path_eq(&p, &q));
	TEST_CHECK(kpnp_path_span(&p).n == 8u);
	q.text[3] = '1';
	TEST_CHECK(!kpnp_path_eq(&p, &q));
	q.text[3] = '0';
	q.len = 7;
	TEST_CHECK(!kpnp_path_eq(&p, &q));
}

static void check_size_rule(void)
{
	/* a struct whose first version is 16 bytes and whose present size is 32 */
	TEST_CHECK(kpnp_check_size(15u, 16u, 32u) == KPNP_E_STRUCT_SIZE);
	TEST_CHECK(kpnp_check_size(0u, 16u, 32u) == KPNP_E_STRUCT_SIZE);
	TEST_CHECK(kpnp_check_size(16u, 16u, 32u) == KPNP_OK);
	TEST_CHECK(kpnp_check_size(24u, 16u, 32u) == KPNP_OK);
	TEST_CHECK(kpnp_check_size(32u, 16u, 32u) == KPNP_OK);
	TEST_CHECK(kpnp_check_size(33u, 16u, 32u) == KPNP_E_STRUCT_SIZE);
	TEST_CHECK(kpnp_check_size(UINT32_MAX, 16u, 32u) == KPNP_E_STRUCT_SIZE);
	/* a struct that has had one size so far */
	TEST_CHECK(kpnp_check_size(8u, 8u, 8u) == KPNP_OK);
	TEST_CHECK(kpnp_check_size(9u, 8u, 8u) == KPNP_E_STRUCT_SIZE);
}

static void result_names(void)
{
	/* each code once, with its name; the names in this table differ, so the library's names differ too */
	static const struct {
		kpnp_result code;
		const char *name;
		bool ok;
	} codes[] = {
		{ KPNP_OK, "KPNP_OK", true },
		{ KPNP_NOT_MINE, "KPNP_NOT_MINE", true },
		{ KPNP_EMPTY, "KPNP_EMPTY", true },
		{ KPNP_DISCARDED, "KPNP_DISCARDED", true },
		{ KPNP_WAIT, "KPNP_WAIT", true },
		{ KPNP_E_INVALID, "KPNP_E_INVALID", false },
		{ KPNP_E_STRUCT_SIZE, "KPNP_E_STRUCT_SIZE", false },
		{ KPNP_E_STATE, "KPNP_E_STATE", false },
		{ KPNP_E_NOMEM, "KPNP_E_NOMEM", false },
		{ KPNP_E_BUFFER, "KPNP_E_BUFFER", false },
		{ KPNP_E_SHORT, "KPNP_E_SHORT", false },
		{ KPNP_E_MALFORMED, "KPNP_E_MALFORMED", false },
		{ KPNP_E_RANGE, "KPNP_E_RANGE", false },
		{ KPNP_E_TRAILING, "KPNP_E_TRAILING", false },
		{ KPNP_E_LIMIT, "KPNP_E_LIMIT", false },
		{ KPNP_E_PROTOCOL, "KPNP_E_PROTOCOL", false },
		{ KPNP_E_CLOSED, "KPNP_E_CLOSED", false },
		{ KPNP_E_RANDOM, "KPNP_E_RANDOM", false },
		{ KPNP_E_NOT_IMPLEMENTED, "KPNP_E_NOT_IMPLEMENTED", false },
		{ KPNP_E_CANNOT_HOLD, "KPNP_E_CANNOT_HOLD", false },
	};
	size_t i;

	for (i = 0; i < COUNT_OF(codes); i++) {
		TEST_CHECK_(strcmp(kpnp_result_name(codes[i].code), codes[i].name) == 0, "name of %d", (int)codes[i].code);
		TEST_CHECK_(kpnp_ok(codes[i].code) == codes[i].ok, "kpnp_ok(%d)", (int)codes[i].code);
	}
	TEST_CHECK(strcmp(kpnp_result_name((kpnp_result)99), "KPNP_UNKNOWN") == 0);
	TEST_CHECK(strcmp(kpnp_result_name((kpnp_result)-99), "KPNP_UNKNOWN") == 0);
	TEST_CHECK(strcmp(kpnp_result_name((kpnp_result)5), "KPNP_UNKNOWN") == 0);
	TEST_CHECK(strcmp(kpnp_result_name((kpnp_result)-16), "KPNP_UNKNOWN") == 0);
}

TEST_LIST = {
	{ "struct_sizes", struct_sizes },
	{ "seq16_newer_table", seq16_newer_table },
	{ "seq16_next_wraps", seq16_next_wraps },
	{ "seq_extend", seq_extend },
	{ "msg_type_may_skip", msg_type_may_skip },
	{ "msg_type_names", msg_type_names },
	{ "time_arith", time_arith },
	{ "counter_set", counter_set },
	{ "domain_helpers", domain_helpers },
	{ "span_helpers", span_helpers },
	{ "sha256_helpers", sha256_helpers },
	{ "checked_strings", checked_strings },
	{ "checked_paths", checked_paths },
	{ "check_size_rule", check_size_rule },
	{ "result_names", result_names },
	{ NULL, NULL }
};
