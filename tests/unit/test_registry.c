/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.registry: the registry of Section 16 read through its functions. The library's tables are generated from
   tests/data/rfc-tables.json; the expected rows here are typed from the specification's text, so every number a
   codec relies on is checked without the tables file. py.registry_rfc compares the tables file with the text. */

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_count.h"
#include "kpnp/registry.h"


static bool same_text(const char *a, const char *b)
{
	return (a == NULL && b == NULL) || (a != NULL && b != NULL && strcmp(a, b) == 0);
}

/* ---- 6.5, 6.3 ---- */

typedef struct msg_row {
	uint64_t type;
	const char *name;
	kpnp_reg_from from;
	uint32_t places;
	kpnp_reg_body body;
	bool level_prefixed;
	const char *section;
} msg_row;

#define D KPNP_PLACE_D
#define S0 KPNP_PLACE_S0
#define S1 KPNP_PLACE_S1

/* the table of Section 6.5, and its paragraph on the level serial */
static const msg_row core_types[] = {
	{ 0, "PAD", KPNP_FROM_EITHER, D, KPNP_BODY_NONE, false, "6.5" },
	{ 1, "STREAM", KPNP_FROM_EITHER, D, KPNP_BODY_REST, false, "6.4" },
	{ 2, "EVENT", KPNP_FROM_SERVER, D | S0, KPNP_BODY_RUN, true, "9.1" },
	{ 3, "SNAP", KPNP_FROM_SERVER, D, KPNP_BODY_RUN, true, "8.1" },
	{ 5, "INPUT", KPNP_FROM_CLIENT, D, KPNP_BODY_RUN, true, "10" },
	{ 7, "CLOSE", KPNP_FROM_EITHER, D, KPNP_BODY_REST, false, "5.6" },
	{ 9, "HELLO", KPNP_FROM_EITHER, S0, KPNP_BODY_PARAMS, false, "4.5" },
	{ 11, "LEVEL", KPNP_FROM_SERVER, S0, KPNP_BODY_FIXED, false, "7.1" },
	{ 13, "CLASSDEF", KPNP_FROM_SERVER, S0, KPNP_BODY_COUNTED, false, "7.2" },
	{ 15, "TABLEDEF", KPNP_FROM_SERVER, S0, KPNP_BODY_FIXED, false, "7.5" },
	{ 17, "TABLESET", KPNP_FROM_SERVER, S0, KPNP_BODY_REST, false, "7.5" },
	{ 19, "BASELINE", KPNP_FROM_SERVER, S0, KPNP_BODY_RUN, false, "8.5" },
	{ 21, "MANIFEST", KPNP_FROM_SERVER, S0, KPNP_BODY_COUNTED, false, "12.1" },
	{ 23, "READY", KPNP_FROM_SERVER, S0, KPNP_BODY_FIXED, false, "11.1" },
	{ 25, "ENTER", KPNP_FROM_CLIENT, S0, KPNP_BODY_FIXED, false, "11.1" },
	{ 27, "LEGACY", KPNP_FROM_SERVER, D | S0, KPNP_BODY_RUN, true, "9.2" },
	{ 29, "COMMAND", KPNP_FROM_CLIENT, S0, KPNP_BODY_REST, false, "10" },
	{ 31, "USERINFO", KPNP_FROM_CLIENT, S0, KPNP_BODY_REST, false, "10" },
	{ 33, "FILEREQ", KPNP_FROM_CLIENT, S0, KPNP_BODY_FIXED, false, "12.3" },
	{ 35, "FILEDATA", KPNP_FROM_SERVER, S1, KPNP_BODY_REST, false, "12.3" },
	{ 37, "PARAM", KPNP_FROM_EITHER, S0, KPNP_BODY_PARAMS, false, "4.6" },
	{ 39, "GAMEDATA", KPNP_FROM_SERVER, D | S0, KPNP_BODY_RUN, true, "9.3" },
	{ 41, "CEVENT", KPNP_FROM_CLIENT, D | S0, KPNP_BODY_RUN, true, "9.5" },
};

#undef D
#undef S0
#undef S1

static void msg_count_23(void)
{
	TEST_CHECK(kpnp_reg_msg_count() == 23);
	TEST_CHECK(COUNT_OF(core_types) == 23);
	TEST_CHECK(kpnp_reg_msg_at(22) != NULL);
	TEST_CHECK(kpnp_reg_msg_at(23) == NULL);
	TEST_CHECK(KPNP_FROM_EITHER == (KPNP_FROM_CLIENT | KPNP_FROM_SERVER));   /* a mask */
}

static void find_each_core_type(void)
{
	for (size_t i = 0; i < COUNT_OF(core_types); i++) {
		const msg_row *r = &core_types[i];
		const kpnp_reg_msg *m = kpnp_reg_msg_find(kpnp_msg_type_of(r->type));

		TEST_CHECK_(m != NULL, "type %u is a core type", (unsigned)r->type);
		if (m == NULL) {
			continue;
		}
		TEST_CHECK_(strcmp(m->name, r->name) == 0, "type %u: %s", (unsigned)r->type, m->name);
		TEST_CHECK_(m->from == (uint32_t)r->from, "%s: sender", r->name);
		TEST_CHECK_(m->places == r->places, "%s: places", r->name);
		TEST_CHECK_(m->body == (uint32_t)r->body, "%s: body kind %u", r->name, (unsigned)m->body);
		TEST_CHECK_((m->level_prefixed != 0u) == r->level_prefixed, "%s: level serial", r->name);
		TEST_CHECK_(same_text(m->section, r->section), "%s: section %s", r->name, m->section);
		TEST_CHECK(m->size == sizeof(kpnp_reg_msg));
		TEST_CHECK(kpnp_msg_type_eq(m->type, kpnp_msg_type_of(r->type)));
		TEST_CHECK(kpnp_reg_msg_at(i) == m);   /* the table's order is the specification's */
	}
}

static void unknown_core_types(void)
{
	static const uint64_t unknown[] = { 4, 6, 8, 43, 47, 63, 64, 1000, UINT64_MAX };

	for (size_t i = 0; i < COUNT_OF(unknown); i++) {
		TEST_CHECK_(kpnp_reg_msg_find(kpnp_msg_type_of(unknown[i])) == NULL, "type %u", (unsigned)unknown[i]);
	}
}

static void reserved_types(void)
{
	for (uint64_t t = 0; t < 100; t++) {
		bool expect = t >= 48 && t <= 62 && t % 2 == 0;

		TEST_CHECK_(kpnp_reg_msg_reserved(kpnp_msg_type_of(t)) == expect, "type %u", (unsigned)t);
	}
	TEST_CHECK(!kpnp_reg_msg_reserved(kpnp_msg_type_of(UINT64_MAX)));
	/* a reserved type is never also a core type, and a receiver may skip it */
	for (uint64_t t = 48; t <= 62; t += 2) {
		TEST_CHECK(kpnp_reg_msg_find(kpnp_msg_type_of(t)) == NULL);
		TEST_CHECK(kpnp_msg_type_may_skip(kpnp_msg_type_of(t)));
	}
}

/* 4.7, 16: the numbers this document defines in the spaces it shares with extensions are below KPNP_CORE_SPACE */
static void core_space(void)
{
	static const kpnp_reg_space shared[] = { KPNP_SPACE_CLOSE, KPNP_SPACE_DEMO_KIND, KPNP_SPACE_GAMEDATA_ITEM };

	TEST_CHECK(KPNP_CORE_SPACE == 64u);
	for (size_t i = 0; i < kpnp_reg_msg_count(); i++) {
		TEST_CHECK(kpnp_reg_msg_at(i)->type.v < KPNP_CORE_SPACE);
	}
	for (size_t i = 0; i < kpnp_reg_encoding_count(); i++) {
		TEST_CHECK(kpnp_reg_encoding_at(i)->enc < KPNP_CORE_SPACE);
	}
	for (size_t s = 0; s < COUNT_OF(shared); s++) {
		for (size_t i = 0; i < kpnp_reg_value_count(shared[s]); i++) {
			TEST_CHECK(kpnp_reg_value_at(shared[s], i)->value < KPNP_CORE_SPACE);
		}
	}
}

/* ---- 4.5, 4.6 ---- */

typedef struct param_row {
	uint64_t id;
	const char *name;
	kpnp_reg_from from;
	kpnp_reg_from param_from;
	kpnp_reg_pvalue value_kind;
	bool has_def, has_min, has_max, has_floor, has_max_bytes, repeatable;
	uint64_t def, min, max, floor;
	uint32_t max_bytes;
} param_row;

#define U32MAX UINT64_C(4294967295)

/* the table of 4.5 with each parameter's range from its definition, and who may send it in a PARAM (4.6); the range
   of "offered" is that of each version it lists (Draft -12, REQ-HELLO-023) */
static const param_row param_rows[] = {
	{ 1, "offered", KPNP_FROM_EITHER, KPNP_FROM_NONE, KPNP_PV_VARINTS,
	  false, true, true, false, false, false, 0, 1, 999, 0, 0 },
	{ 2, "mtu", KPNP_FROM_EITHER, KPNP_FROM_NONE, KPNP_PV_VARINT,
	  true, true, true, false, false, false, 1200, 576, 1392, 0, 0 },
	{ 3, "rate", KPNP_FROM_EITHER, KPNP_FROM_EITHER, KPNP_PV_VARINT,
	  true, false, true, true, false, false, 25000, 0, U32MAX, 2500, 0 },
	{ 4, "window", KPNP_FROM_EITHER, KPNP_FROM_NONE, KPNP_PV_VARINT,
	  true, true, true, false, false, false, 65536, 4096, U32MAX, 0, 0 },
	{ 5, "max_message", KPNP_FROM_EITHER, KPNP_FROM_NONE, KPNP_PV_VARINT,
	  true, true, true, false, false, false, 65536, 4096, U32MAX, 0, 0 },
	{ 6, "max_entities", KPNP_FROM_CLIENT, KPNP_FROM_NONE, KPNP_PV_VARINT,
	  true, true, true, false, false, false, 2048, 1, U32MAX, 0, 0 },
	{ 7, "max_classes", KPNP_FROM_CLIENT, KPNP_FROM_NONE, KPNP_PV_VARINT,
	  true, true, true, false, false, false, 256, 1, U32MAX, 0, 0 },
	{ 8, "max_table_bytes", KPNP_FROM_CLIENT, KPNP_FROM_NONE, KPNP_PV_VARINT,
	  true, true, true, false, false, false, 4194304, 1, U32MAX, 0, 0 },
	{ 9, "max_table_entries", KPNP_FROM_CLIENT, KPNP_FROM_NONE, KPNP_PV_VARINT,
	  true, true, true, false, false, false, 65536, 1, U32MAX, 0, 0 },
	{ 10, "ext", KPNP_FROM_EITHER, KPNP_FROM_NONE, KPNP_PV_EXT,
	  false, false, false, false, false, true, 0, 0, 0, 0, 0 },
	{ 12, "snap_usec", KPNP_FROM_CLIENT, KPNP_FROM_EITHER, KPNP_PV_VARINT,
	  true, true, true, false, false, false, 0, 0, 1000000, 0, 0 },
	{ 13, "software", KPNP_FROM_EITHER, KPNP_FROM_NONE, KPNP_PV_TEXT,
	  false, false, false, false, true, false, 0, 0, 0, 0, 64 },
	{ 14, "max_tables", KPNP_FROM_CLIENT, KPNP_FROM_NONE, KPNP_PV_VARINT,
	  true, true, true, false, false, false, 64, 1, U32MAX, 0, 0 },
	{ 15, "history", KPNP_FROM_CLIENT, KPNP_FROM_NONE, KPNP_PV_VARINT,
	  true, true, true, false, false, false, 32, 16, 1024, 0, 0 },
	{ 16, "max_parts", KPNP_FROM_CLIENT, KPNP_FROM_NONE, KPNP_PV_VARINT,
	  true, true, true, false, false, false, 32, 1, 255, 0, 0 },
	{ 17, "max_manifest", KPNP_FROM_CLIENT, KPNP_FROM_NONE, KPNP_PV_VARINT,
	  true, true, true, false, false, false, 1048576, 1, U32MAX, 0, 0 },
	{ 18, "ack_delay", KPNP_FROM_EITHER, KPNP_FROM_NONE, KPNP_PV_VARINT,
	  true, true, true, false, false, false, 25, 0, 100, 0, 0 },
};

/* One parameter against its row: every has_ flag, and the number only where the flag is set. */
static void check_param(const param_row *r, const kpnp_reg_param *p)
{
	TEST_CHECK_(strcmp(p->name, r->name) == 0, "id %u: %s", (unsigned)r->id, p->name);
	TEST_CHECK_(p->from == (uint32_t)r->from && p->param_from == (uint32_t)r->param_from, "%s: senders", r->name);
	TEST_CHECK_(p->value_kind == (uint32_t)r->value_kind && (p->repeatable != 0u) == r->repeatable, "%s: value", r->name);
	TEST_CHECK_((p->has_def != 0u) == r->has_def && (!r->has_def || p->def == r->def), "%s: default", r->name);
	TEST_CHECK_((p->has_min != 0u) == r->has_min && (!r->has_min || p->min == r->min), "%s: minimum", r->name);
	TEST_CHECK_((p->has_max != 0u) == r->has_max && (!r->has_max || p->max == r->max), "%s: maximum", r->name);
	TEST_CHECK_((p->has_read_floor != 0u) == r->has_floor && (!r->has_floor || p->read_floor == r->floor), "%s: floor",
	            r->name);
	TEST_CHECK_((p->has_max_bytes != 0u) == r->has_max_bytes && (!r->has_max_bytes || p->max_bytes == r->max_bytes),
	            "%s: length limit", r->name);
	TEST_CHECK(p->size == sizeof(kpnp_reg_param));
}

static void params(void)
{
	TEST_CHECK(kpnp_reg_param_count() == COUNT_OF(param_rows));
	for (size_t i = 0; i < COUNT_OF(param_rows); i++) {
		const kpnp_reg_param *p = kpnp_reg_param_find(kpnp_param_id_of(param_rows[i].id));

		TEST_CHECK_(p != NULL, "id %u", (unsigned)param_rows[i].id);
		if (p == NULL) {
			continue;
		}
		check_param(&param_rows[i], p);
		TEST_CHECK(kpnp_param_id_eq(p->id, kpnp_param_id_of(param_rows[i].id)));
		TEST_CHECK(kpnp_reg_param_at(i) == p);   /* the table's order */
	}
	TEST_CHECK(kpnp_reg_param_at(COUNT_OF(param_rows)) == NULL);
}

static void param_ids(void)
{
	size_t defined = 0;

	for (uint64_t id = 0; id < 200; id++) {
		const kpnp_reg_param *p = kpnp_reg_param_find(kpnp_param_id_of(id));

		defined += p != NULL ? 1u : 0u;
		if (p != NULL) {
			TEST_CHECK(!kpnp_reg_param_reserved(p->id) && !kpnp_reg_param_retired(p->id));
		}
	}
	TEST_CHECK(defined == 17);
	TEST_CHECK(kpnp_reg_param_find(kpnp_param_id_of(11)) == NULL);
	TEST_CHECK(kpnp_reg_param_retired(kpnp_param_id_of(11)));
	TEST_CHECK(!kpnp_reg_param_retired(kpnp_param_id_of(10)) && !kpnp_reg_param_retired(kpnp_param_id_of(12)));
	TEST_CHECK(kpnp_reg_param_reserved(kpnp_param_id_of(27)) && kpnp_reg_param_reserved(kpnp_param_id_of(58)));
	TEST_CHECK(kpnp_reg_param_reserved(kpnp_param_id_of(89)));
	TEST_CHECK(kpnp_reg_param_reserved(kpnp_param_id_of(31u * 1000u + 27u)));
	TEST_CHECK(kpnp_reg_param_reserved(kpnp_param_id_of(UINT64_C(31) * 4000000000u + 27u)));
	TEST_CHECK(!kpnp_reg_param_reserved(kpnp_param_id_of(26)) && !kpnp_reg_param_reserved(kpnp_param_id_of(28)));
	TEST_CHECK(!kpnp_reg_param_reserved(kpnp_param_id_of(0)));
	TEST_CHECK(kpnp_reg_param_find(kpnp_param_id_of(27)) == NULL);
	TEST_CHECK(kpnp_reg_param_find(kpnp_param_id_of(UINT64_MAX)) == NULL);
}

/* 4.5: the pre-HELLO limits are the smallest "mtu" and "window" a peer can declare; types.h names them once */
static void param_constants(void)
{
	const kpnp_reg_param *mtu = kpnp_reg_param_find(kpnp_param_id_of(2));
	const kpnp_reg_param *rate = kpnp_reg_param_find(kpnp_param_id_of(3));
	const kpnp_reg_param *window = kpnp_reg_param_find(kpnp_param_id_of(4));
	const kpnp_reg_param *max_message = kpnp_reg_param_find(kpnp_param_id_of(5));
	const kpnp_reg_param *software = kpnp_reg_param_find(kpnp_param_id_of(13));

	if (mtu == NULL || rate == NULL || window == NULL || max_message == NULL || software == NULL) {
		TEST_CHECK_(false, "a parameter is missing");
		return;
	}
	TEST_CHECK(mtu->min == KPNP_PRE_HELLO_MTU);
	TEST_CHECK(window->min == KPNP_PRE_HELLO_STREAM_OFFSET);
	TEST_CHECK(max_message->min == KPNP_HELLO_BODY_MAX);
	TEST_CHECK(max_message->min == KPNP_PRE_HELLO_MESSAGE_BODY);
	TEST_CHECK(rate->def == KPNP_PRE_HELLO_RATE);
	TEST_CHECK(software->max_bytes == KPNP_SOFTWARE_MAX);
}

static void defaults_in_range(void)
{
	for (size_t i = 0; i < kpnp_reg_param_count(); i++) {
		const kpnp_reg_param *p = kpnp_reg_param_at(i);

		if (p->has_def && p->has_min) {
			TEST_CHECK_(p->def >= p->min, "%s: default below the minimum", p->name);
		}
		if (p->has_def && p->has_max) {
			TEST_CHECK_(p->def <= p->max, "%s: default above the maximum", p->name);
		}
		if (p->has_min && p->has_max) {
			TEST_CHECK_(p->min <= p->max, "%s: minimum above the maximum", p->name);
		}
		if (p->has_read_floor) {
			TEST_CHECK_(p->def >= p->read_floor, "%s: default below the read floor", p->name);
		}
	}
}

/* ---- value spaces ---- */

typedef struct value_row {
	kpnp_reg_space space;
	uint64_t value;
	const char *name;
} value_row;

/* 5.6, 13, 9.3, 7.2, 16, 7.3, in each space's order */
static const value_row value_rows[] = {
	{ KPNP_SPACE_CLOSE, 0, NULL }, { KPNP_SPACE_CLOSE, 1, NULL }, { KPNP_SPACE_CLOSE, 2, NULL },
	{ KPNP_SPACE_CLOSE, 3, NULL }, { KPNP_SPACE_CLOSE, 4, NULL }, { KPNP_SPACE_CLOSE, 5, NULL },
	{ KPNP_SPACE_CLOSE, 6, NULL }, { KPNP_SPACE_CLOSE, 7, NULL },
	{ KPNP_SPACE_DEMO_KIND, 1, NULL }, { KPNP_SPACE_DEMO_KIND, 2, NULL }, { KPNP_SPACE_DEMO_KIND, 3, NULL },
	{ KPNP_SPACE_DEMO_KIND, 4, NULL }, { KPNP_SPACE_DEMO_KIND, 5, NULL },
	{ KPNP_SPACE_GAMEDATA_ITEM, 1, NULL }, { KPNP_SPACE_GAMEDATA_ITEM, 2, NULL },
	{ KPNP_SPACE_GAMEDATA_ITEM, 3, NULL }, { KPNP_SPACE_GAMEDATA_ITEM, 4, NULL },
	{ KPNP_SPACE_GAMEDATA_ITEM, 5, NULL }, { KPNP_SPACE_GAMEDATA_ITEM, 6, NULL },
	{ KPNP_SPACE_GAMEDATA_ITEM, 7, NULL }, { KPNP_SPACE_GAMEDATA_ITEM, 8, NULL },
	{ KPNP_SPACE_CLASS_KIND, KPNP_KIND_ENTITY, "entity" }, { KPNP_SPACE_CLASS_KIND, KPNP_KIND_PLAYER, "player" },
	{ KPNP_SPACE_CLASS_KIND, KPNP_KIND_EVENT, "event" }, { KPNP_SPACE_CLASS_KIND, KPNP_KIND_INPUT, "input" },
	{ KPNP_SPACE_CLASS_KIND, KPNP_KIND_CLIENT_EVENT, "client event" },
	{ KPNP_SPACE_FIELD_FLAG, 0, "exact" }, { KPNP_SPACE_FIELD_FLAG, 1, "fresh" },
	{ KPNP_SPACE_BUTTON_BIT, 0, "attack" }, { KPNP_SPACE_BUTTON_BIT, 1, "use" },
	{ KPNP_SPACE_BUTTON_BIT, 7, "any key" },
	{ KPNP_SPACE_PROTO_VERSION, 1, NULL },
	{ KPNP_SPACE_FORM, 0, NULL }, { KPNP_SPACE_FORM, 1, NULL }, { KPNP_SPACE_FORM, 2, NULL },
};

static const kpnp_reg_space all_spaces[] = {
	KPNP_SPACE_CLOSE, KPNP_SPACE_DEMO_KIND, KPNP_SPACE_GAMEDATA_ITEM, KPNP_SPACE_CLASS_KIND,
	KPNP_SPACE_FIELD_FLAG, KPNP_SPACE_BUTTON_BIT, KPNP_SPACE_PROTO_VERSION, KPNP_SPACE_FORM,
};

static void value_spaces(void)
{
	size_t seen[COUNT_OF(all_spaces)] = { 0 };

	for (size_t i = 0; i < COUNT_OF(value_rows); i++) {
		const value_row *r = &value_rows[i];
		const kpnp_reg_value *v = kpnp_reg_value_find(r->space, r->value);
		size_t s = 0;

		while (s < COUNT_OF(all_spaces) && all_spaces[s] != r->space) {
			s++;
		}
		if (s == COUNT_OF(all_spaces)) {
			TEST_CHECK_(false, "space %d is not listed", (int)r->space);
			return;
		}
		TEST_CHECK_(v != NULL, "space %d value %u", (int)r->space, (unsigned)r->value);
		if (v == NULL) {
			continue;
		}
		TEST_CHECK_(same_text(v->name, r->name), "space %d value %u: name", (int)r->space, (unsigned)r->value);
		TEST_CHECK(v->size == sizeof(kpnp_reg_value));
		TEST_CHECK(kpnp_reg_value_at(r->space, seen[s]) == v);   /* the specification's order */
		seen[s]++;
	}
	for (size_t s = 0; s < COUNT_OF(all_spaces); s++) {
		TEST_CHECK_(kpnp_reg_value_count(all_spaces[s]) == seen[s], "space %d: count", (int)all_spaces[s]);
		TEST_CHECK(kpnp_reg_value_at(all_spaces[s], seen[s]) == NULL);
	}
}

static void value_lookups(void)
{
	TEST_CHECK(kpnp_reg_value_at(KPNP_SPACE_CLOSE, 8) == NULL);
	/* a value is found in its own space only */
	TEST_CHECK(kpnp_reg_value_find(KPNP_SPACE_CLOSE, 8) == NULL);
	TEST_CHECK(kpnp_reg_value_find(KPNP_SPACE_PROTO_VERSION, 2) == NULL);
	TEST_CHECK(kpnp_reg_value_find(KPNP_SPACE_DEMO_KIND, 0) == NULL);
	TEST_CHECK(kpnp_reg_value_find(KPNP_SPACE_FORM, 3) == NULL);
	TEST_CHECK(kpnp_reg_value_find(KPNP_SPACE_BUTTON_BIT, 2) == NULL);
	TEST_CHECK(kpnp_reg_value_find(KPNP_SPACE_CLASS_KIND, KPNP_KIND_NONE) == NULL);
	TEST_CHECK(kpnp_reg_value_find(KPNP_SPACE_GAMEDATA_ITEM, 9) == NULL);
}

/* ---- 7.3 ---- */

typedef struct enc_row {
	uint64_t form;
	uint64_t enc;
	kpnp_reg_eparam param_kind;
	bool has_range;
	uint64_t param_min;
	uint64_t param_max;
} enc_row;

/* the table of 7.3; 7.3: "a "bits" outside 8 to 32" is a protocol error, and so is
   a greatest length above 4294967295 (REQ-FORM-017) */
static const enc_row enc_table[] = {
	{ 0, 0, KPNP_EP_DIVISOR, false, 0, 0 }, { 0, 1, KPNP_EP_DIVISOR, false, 0, 0 },
	{ 0, 2, KPNP_EP_DIVISOR, false, 0, 0 }, { 0, 3, KPNP_EP_BITS, true, 8, 32 },
	{ 0, 4, KPNP_EP_TABLE, false, 0, 0 },   { 0, 5, KPNP_EP_ZERO, false, 0, 0 },
	{ 1, 0, KPNP_EP_ZERO, false, 0, 0 },    { 2, 0, KPNP_EP_LENGTH, true, 0, UINT64_C(4294967295) },
	{ 2, 1, KPNP_EP_LENGTH, true, 0, UINT64_C(4294967295) },
};

static void encodings_9(void)
{
	TEST_CHECK(kpnp_reg_encoding_count() == COUNT_OF(enc_table));
	for (size_t i = 0; i < COUNT_OF(enc_table); i++) {
		const enc_row *r = &enc_table[i];
		const kpnp_reg_encoding *e = kpnp_reg_encoding_find(r->form, r->enc);

		TEST_CHECK_(e != NULL, "form %u enc %u", (unsigned)r->form, (unsigned)r->enc);
		if (e == NULL) {
			continue;
		}
		TEST_CHECK(e->param_kind == (uint32_t)r->param_kind);
		TEST_CHECK((e->has_param_range != 0u) == r->has_range);
		TEST_CHECK(!r->has_range || (e->param_min == r->param_min && e->param_max == r->param_max));
		TEST_CHECK(e->size == sizeof(kpnp_reg_encoding));
		TEST_CHECK(kpnp_reg_encoding_at(i) == e);
	}
	/* encodings are numbered in each form */
	TEST_CHECK(kpnp_reg_encoding_find(1, 1) == NULL && kpnp_reg_encoding_find(0, 6) == NULL);
	TEST_CHECK(kpnp_reg_encoding_find(2, 2) == NULL && kpnp_reg_encoding_find(3, 0) == NULL);
	TEST_CHECK(kpnp_reg_encoding_find(UINT64_C(1) << 32, 0) == NULL);
	TEST_CHECK(kpnp_reg_encoding_at(COUNT_OF(enc_table)) == NULL);
}

/* ---- 7.4: the declarations each type accepts ---- */

typedef struct accept_row {
	kpnp_field_type type;
	uint64_t form, enc, param;
	bool accepted;
} accept_row;

/* 7.4's table, case by case: integer: form 0, enc 0-2, divisor 0. real: form 0, enc 0-2, any divisor; or form 1.
   angle: form 0, enc 3 with 8 to 32 bits; or as a real. index: form 0, enc 4. entity: form 0, enc 5. bytes: form
   2, enc 0 or 1. */
static const accept_row accept_rows[] = {
	{ KPNP_FT_INTEGER, 0, 0, 0, true },    { KPNP_FT_INTEGER, 0, 1, 0, true },   { KPNP_FT_INTEGER, 0, 2, 0, true },
	{ KPNP_FT_INTEGER, 0, 0, 8, false },   { KPNP_FT_INTEGER, 0, 3, 16, false }, { KPNP_FT_INTEGER, 1, 0, 0, false },
	{ KPNP_FT_INTEGER, 0, 5, 0, false },   { KPNP_FT_INTEGER, 2, 0, 0, false },
	{ KPNP_FT_REAL, 0, 0, 0, true },       { KPNP_FT_REAL, 0, 1, 8, true },      { KPNP_FT_REAL, 0, 2, 255, true },
	{ KPNP_FT_REAL, 1, 0, 0, true },       { KPNP_FT_REAL, 0, 3, 16, false },    { KPNP_FT_REAL, 2, 0, 0, false },
	{ KPNP_FT_REAL, 1, 1, 0, false },      { KPNP_FT_REAL, 0, 4, 1, false },
	{ KPNP_FT_ANGLE, 0, 3, 8, true },      { KPNP_FT_ANGLE, 0, 3, 16, true },    { KPNP_FT_ANGLE, 0, 3, 32, true },
	{ KPNP_FT_ANGLE, 0, 3, 7, false },     { KPNP_FT_ANGLE, 0, 3, 33, false },   { KPNP_FT_ANGLE, 0, 3, 0, false },
	{ KPNP_FT_ANGLE, 0, 0, 0, true },      { KPNP_FT_ANGLE, 0, 2, 8, true },     { KPNP_FT_ANGLE, 1, 0, 0, true },
	{ KPNP_FT_ANGLE, 0, 4, 1, false },     { KPNP_FT_ANGLE, 2, 1, 0, false },
	{ KPNP_FT_INDEX, 0, 4, 1, true },      { KPNP_FT_INDEX, 0, 4, 65535, true }, { KPNP_FT_INDEX, 0, 0, 0, false },
	{ KPNP_FT_INDEX, 0, 5, 0, false },
	{ KPNP_FT_ENTITY, 0, 5, 0, true },     { KPNP_FT_ENTITY, 0, 5, 7, true },    { KPNP_FT_ENTITY, 0, 4, 0, false },
	{ KPNP_FT_ENTITY, 0, 0, 0, false },
	{ KPNP_FT_BYTES, 2, 0, 0, true },      { KPNP_FT_BYTES, 2, 1, 100, true },   { KPNP_FT_BYTES, 2, 2, 0, false },
	{ KPNP_FT_BYTES, 0, 0, 0, false },     { KPNP_FT_BYTES, 1, 0, 0, false },
};

static void type_accepts(void)
{
	for (size_t i = 0; i < COUNT_OF(accept_rows); i++) {
		const accept_row *r = &accept_rows[i];

		TEST_CHECK_(kpnp_reg_type_accepts(r->type, r->form, r->enc, r->param) == r->accepted,
		            "type %d, form %u enc %u param %u", (int)r->type, (unsigned)r->form, (unsigned)r->enc,
		            (unsigned)r->param);
	}
}

/* ---- 7.4, 16: names ---- */

typedef struct field_row {
	kpnp_class_kind kind;
	const char *of_class;
	const char *name;
	kpnp_field_type type;
	bool is_flags;
	const char *table;
} field_row;

/* the field lists of Section 16, but for stats.0 to stats.31, which stats_fields checks */
static const field_row field_rows[] = {
	{ KPNP_KIND_ENTITY, NULL, "origin.x", KPNP_FT_REAL, false, NULL },
	{ KPNP_KIND_ENTITY, NULL, "origin.y", KPNP_FT_REAL, false, NULL },
	{ KPNP_KIND_ENTITY, NULL, "origin.z", KPNP_FT_REAL, false, NULL },
	{ KPNP_KIND_ENTITY, NULL, "old_origin.x", KPNP_FT_REAL, false, NULL },
	{ KPNP_KIND_ENTITY, NULL, "old_origin.y", KPNP_FT_REAL, false, NULL },
	{ KPNP_KIND_ENTITY, NULL, "old_origin.z", KPNP_FT_REAL, false, NULL },
	{ KPNP_KIND_ENTITY, NULL, "scale", KPNP_FT_REAL, false, NULL },
	{ KPNP_KIND_ENTITY, NULL, "angles.x", KPNP_FT_ANGLE, false, NULL },
	{ KPNP_KIND_ENTITY, NULL, "angles.y", KPNP_FT_ANGLE, false, NULL },
	{ KPNP_KIND_ENTITY, NULL, "angles.z", KPNP_FT_ANGLE, false, NULL },
	{ KPNP_KIND_ENTITY, NULL, "frame", KPNP_FT_INTEGER, false, NULL },
	{ KPNP_KIND_ENTITY, NULL, "skinnum", KPNP_FT_INTEGER, false, NULL },
	{ KPNP_KIND_ENTITY, NULL, "solid", KPNP_FT_INTEGER, false, NULL },
	{ KPNP_KIND_ENTITY, NULL, "event", KPNP_FT_INTEGER, false, NULL },
	{ KPNP_KIND_ENTITY, NULL, "effects", KPNP_FT_INTEGER, true, NULL },
	{ KPNP_KIND_ENTITY, NULL, "renderfx", KPNP_FT_INTEGER, true, NULL },
	{ KPNP_KIND_ENTITY, NULL, "renderfx2", KPNP_FT_INTEGER, true, NULL },
	{ KPNP_KIND_ENTITY, NULL, "modelindex", KPNP_FT_INDEX, false, "kp.models" },
	{ KPNP_KIND_ENTITY, NULL, "sound", KPNP_FT_INDEX, false, "kp.sounds" },
	{ KPNP_KIND_ENTITY, NULL, "parts", KPNP_FT_BYTES, false, NULL },
	{ KPNP_KIND_ENTITY, NULL, "lighting", KPNP_FT_BYTES, false, NULL },

	{ KPNP_KIND_PLAYER, NULL, "pm.origin.x", KPNP_FT_REAL, false, NULL },
	{ KPNP_KIND_PLAYER, NULL, "pm.origin.y", KPNP_FT_REAL, false, NULL },
	{ KPNP_KIND_PLAYER, NULL, "pm.origin.z", KPNP_FT_REAL, false, NULL },
	{ KPNP_KIND_PLAYER, NULL, "pm.velocity.x", KPNP_FT_REAL, false, NULL },
	{ KPNP_KIND_PLAYER, NULL, "pm.velocity.y", KPNP_FT_REAL, false, NULL },
	{ KPNP_KIND_PLAYER, NULL, "pm.velocity.z", KPNP_FT_REAL, false, NULL },
	{ KPNP_KIND_PLAYER, NULL, "viewoffset.x", KPNP_FT_REAL, false, NULL },
	{ KPNP_KIND_PLAYER, NULL, "viewoffset.y", KPNP_FT_REAL, false, NULL },
	{ KPNP_KIND_PLAYER, NULL, "viewoffset.z", KPNP_FT_REAL, false, NULL },
	{ KPNP_KIND_PLAYER, NULL, "kick_angles.x", KPNP_FT_REAL, false, NULL },
	{ KPNP_KIND_PLAYER, NULL, "kick_angles.y", KPNP_FT_REAL, false, NULL },
	{ KPNP_KIND_PLAYER, NULL, "kick_angles.z", KPNP_FT_REAL, false, NULL },
	{ KPNP_KIND_PLAYER, NULL, "gunangles.x", KPNP_FT_REAL, false, NULL },
	{ KPNP_KIND_PLAYER, NULL, "gunangles.y", KPNP_FT_REAL, false, NULL },
	{ KPNP_KIND_PLAYER, NULL, "gunangles.z", KPNP_FT_REAL, false, NULL },
	{ KPNP_KIND_PLAYER, NULL, "gunoffset.x", KPNP_FT_REAL, false, NULL },
	{ KPNP_KIND_PLAYER, NULL, "gunoffset.y", KPNP_FT_REAL, false, NULL },
	{ KPNP_KIND_PLAYER, NULL, "gunoffset.z", KPNP_FT_REAL, false, NULL },
	{ KPNP_KIND_PLAYER, NULL, "blend.r", KPNP_FT_REAL, false, NULL },
	{ KPNP_KIND_PLAYER, NULL, "blend.g", KPNP_FT_REAL, false, NULL },
	{ KPNP_KIND_PLAYER, NULL, "blend.b", KPNP_FT_REAL, false, NULL },
	{ KPNP_KIND_PLAYER, NULL, "blend.a", KPNP_FT_REAL, false, NULL },
	{ KPNP_KIND_PLAYER, NULL, "fov", KPNP_FT_REAL, false, NULL },
	{ KPNP_KIND_PLAYER, NULL, "pm.delta_angles.x", KPNP_FT_ANGLE, false, NULL },
	{ KPNP_KIND_PLAYER, NULL, "pm.delta_angles.y", KPNP_FT_ANGLE, false, NULL },
	{ KPNP_KIND_PLAYER, NULL, "pm.delta_angles.z", KPNP_FT_ANGLE, false, NULL },
	{ KPNP_KIND_PLAYER, NULL, "viewangles.x", KPNP_FT_ANGLE, false, NULL },
	{ KPNP_KIND_PLAYER, NULL, "viewangles.y", KPNP_FT_ANGLE, false, NULL },
	{ KPNP_KIND_PLAYER, NULL, "viewangles.z", KPNP_FT_ANGLE, false, NULL },
	{ KPNP_KIND_PLAYER, NULL, "pm.type", KPNP_FT_INTEGER, false, NULL },
	{ KPNP_KIND_PLAYER, NULL, "pm.time", KPNP_FT_INTEGER, false, NULL },
	{ KPNP_KIND_PLAYER, NULL, "pm.gravity", KPNP_FT_INTEGER, false, NULL },
	{ KPNP_KIND_PLAYER, NULL, "gunframe", KPNP_FT_INTEGER, false, NULL },
	{ KPNP_KIND_PLAYER, NULL, "pm.flags", KPNP_FT_INTEGER, true, NULL },
	{ KPNP_KIND_PLAYER, NULL, "rdflags", KPNP_FT_INTEGER, true, NULL },
	{ KPNP_KIND_PLAYER, NULL, "gunindex", KPNP_FT_INDEX, false, "kp.models" },
	{ KPNP_KIND_PLAYER, NULL, "parts", KPNP_FT_BYTES, false, NULL },

	{ KPNP_KIND_INPUT, NULL, "angles.x", KPNP_FT_ANGLE, false, NULL },
	{ KPNP_KIND_INPUT, NULL, "angles.y", KPNP_FT_ANGLE, false, NULL },
	{ KPNP_KIND_INPUT, NULL, "angles.z", KPNP_FT_ANGLE, false, NULL },
	{ KPNP_KIND_INPUT, NULL, "msec", KPNP_FT_INTEGER, false, NULL },
	{ KPNP_KIND_INPUT, NULL, "forwardmove", KPNP_FT_INTEGER, false, NULL },
	{ KPNP_KIND_INPUT, NULL, "sidemove", KPNP_FT_INTEGER, false, NULL },
	{ KPNP_KIND_INPUT, NULL, "upmove", KPNP_FT_INTEGER, false, NULL },
	{ KPNP_KIND_INPUT, NULL, "impulse", KPNP_FT_INTEGER, false, NULL },
	{ KPNP_KIND_INPUT, NULL, "lightlevel", KPNP_FT_INTEGER, false, NULL },
	{ KPNP_KIND_INPUT, NULL, "buttons", KPNP_FT_INTEGER, true, NULL },

	{ KPNP_KIND_EVENT, NULL, "index", KPNP_FT_INDEX, false, "kp.sounds" },
	{ KPNP_KIND_EVENT, NULL, "entity", KPNP_FT_ENTITY, false, NULL },
	{ KPNP_KIND_EVENT, NULL, "channel", KPNP_FT_INTEGER, false, NULL },
	{ KPNP_KIND_EVENT, NULL, "flags", KPNP_FT_INTEGER, true, NULL },
	{ KPNP_KIND_EVENT, NULL, "origin.x", KPNP_FT_REAL, false, NULL },
	{ KPNP_KIND_EVENT, NULL, "origin.y", KPNP_FT_REAL, false, NULL },
	{ KPNP_KIND_EVENT, NULL, "origin.z", KPNP_FT_REAL, false, NULL },
	{ KPNP_KIND_EVENT, NULL, "volume", KPNP_FT_REAL, false, NULL },
	{ KPNP_KIND_EVENT, NULL, "attenuation", KPNP_FT_REAL, false, NULL },
	{ KPNP_KIND_EVENT, NULL, "offset", KPNP_FT_REAL, false, NULL },
};

enum { STATS_COUNT = 32 };

static void check_field(const field_row *r, const kpnp_reg_name *n)
{
	TEST_CHECK_(n->kind == (uint32_t)r->kind && n->what == (uint32_t)KPNP_NAME_FIELD, "%s: kind", r->name);
	TEST_CHECK_(n->type == (uint32_t)r->type, "%s (kind %d): type", r->name, (int)r->kind);
	TEST_CHECK_((n->is_flags != 0u) == r->is_flags, "%s (kind %d): flags", r->name, (int)r->kind);
	TEST_CHECK_(same_text(n->table, r->table), "%s (kind %d): table", r->name, (int)r->kind);
	TEST_CHECK_(same_text(n->of_class, r->of_class), "%s (kind %d): class", r->name, (int)r->kind);
	TEST_CHECK(n->size == sizeof(kpnp_reg_name));
}

static void field_types(void)
{
	size_t fields = 0;

	for (size_t i = 0; i < COUNT_OF(field_rows); i++) {
		const field_row *r = &field_rows[i];
		const kpnp_reg_name *n = kpnp_reg_name_find(KPNP_NAME_FIELD, r->kind, r->of_class, r->name);

		TEST_CHECK_(n != NULL, "%s (kind %d) is registered", r->name, (int)r->kind);
		if (n != NULL) {
			check_field(r, n);
		}
	}
	for (size_t i = 0; i < kpnp_reg_name_count(); i++) {
		fields += kpnp_reg_name_at(i)->what == (uint32_t)KPNP_NAME_FIELD ? 1u : 0u;
	}
	/* 16 lists 110 field names: those above and stats.0 to stats.31 */
	TEST_CHECK(COUNT_OF(field_rows) + STATS_COUNT == 110);
	TEST_CHECK_(fields == 110, "%u field names", (unsigned)fields);
}

static void stats_fields(void)
{
	char name[16];

	for (int k = 0; k < STATS_COUNT; k++) {
		const kpnp_reg_name *n;

		snprintf(name, sizeof(name), "stats.%d", k);
		n = kpnp_reg_name_find(KPNP_NAME_FIELD, KPNP_KIND_PLAYER, NULL, name);
		TEST_CHECK_(n != NULL, "%s", name);
		if (n != NULL) {
			TEST_CHECK(n->type == (uint32_t)KPNP_FT_INTEGER && !n->is_flags && n->table == NULL);
		}
	}
	TEST_CHECK(kpnp_reg_name_find(KPNP_NAME_FIELD, KPNP_KIND_PLAYER, NULL, "stats.32") == NULL);
}

/* Every field entry: the same name twice for one kind and class is an error of the table. */
static void field_names_unique(void)
{
	for (size_t i = 0; i < kpnp_reg_name_count(); i++) {
		const kpnp_reg_name *a = kpnp_reg_name_at(i);

		if (a->what != (uint32_t)KPNP_NAME_FIELD) {
			continue;
		}
		for (size_t k = i + 1; k < kpnp_reg_name_count(); k++) {
			const kpnp_reg_name *b = kpnp_reg_name_at(k);

			if (b->what == (uint32_t)KPNP_NAME_FIELD && a->kind == b->kind && same_text(a->of_class, b->of_class)) {
				TEST_CHECK_(strcmp(a->name, b->name) != 0, "kind %u: %s twice", (unsigned)a->kind, a->name);
			}
		}
	}
}

static void name_lookup(void)
{
	const kpnp_reg_name *c = kpnp_reg_name_find(KPNP_NAME_CLASS, KPNP_KIND_EVENT, NULL, "kp.sound");

	if (c == NULL) {
		TEST_CHECK_(false, "kp.sound is a class of kind 3");
		return;
	}
	TEST_CHECK(c->kind == (uint32_t)KPNP_KIND_EVENT);
	TEST_CHECK(kpnp_reg_name_find(KPNP_NAME_CLASS, KPNP_KIND_ENTITY, NULL, "kp.sound") == NULL);
	TEST_CHECK(kpnp_reg_name_find(KPNP_NAME_CLASS, KPNP_KIND_CLIENT_EVENT, NULL, "kp.sound") == NULL);
	TEST_CHECK(kpnp_reg_name_find(KPNP_NAME_TABLE, KPNP_KIND_NONE, NULL, "kp.models") != NULL);
	TEST_CHECK(kpnp_reg_name_find(KPNP_NAME_TABLE, KPNP_KIND_NONE, NULL, "kp.model") == NULL);
	TEST_CHECK(kpnp_reg_name_find(KPNP_NAME_TABLE, KPNP_KIND_NONE, NULL, "KP.MODELS") == NULL);   /* byte for byte */
	TEST_CHECK(kpnp_reg_name_find(KPNP_NAME_MOVEMENT, KPNP_KIND_NONE, NULL, "kp.pmove") != NULL);
	TEST_CHECK(kpnp_reg_name_find(KPNP_NAME_STUFF_WORD, KPNP_KIND_NONE, NULL, "disconnect") != NULL);
	TEST_CHECK(kpnp_reg_name_find(KPNP_NAME_STUFF_WORD, KPNP_KIND_NONE, NULL, "quit") == NULL);
	TEST_CHECK(kpnp_reg_name_find(KPNP_NAME_FIELD, KPNP_KIND_ENTITY, NULL, NULL) == NULL);
	TEST_CHECK(kpnp_reg_name_find(KPNP_NAME_TABLE, KPNP_KIND_NONE, NULL, "kp.entity") == NULL);   /* a class */
	TEST_CHECK(kpnp_reg_name_at(kpnp_reg_name_count()) == NULL);
}

/* 7.2, 16: a class name's kind, whatever kind a CLASSDEF gives it */
static void class_kinds(void)
{
	TEST_CHECK(kpnp_reg_class_kind("kp.entity") == KPNP_KIND_ENTITY);
	TEST_CHECK(kpnp_reg_class_kind("kp.beam") == KPNP_KIND_ENTITY);
	TEST_CHECK(kpnp_reg_class_kind("kp.player") == KPNP_KIND_PLAYER);
	TEST_CHECK(kpnp_reg_class_kind("kp.sound") == KPNP_KIND_EVENT);
	TEST_CHECK(kpnp_reg_class_kind("kp.usercmd") == KPNP_KIND_INPUT);
	TEST_CHECK(kpnp_reg_class_kind("kp.nothing") == KPNP_KIND_NONE);
	TEST_CHECK(kpnp_reg_class_kind("KP.SOUND") == KPNP_KIND_NONE);
	TEST_CHECK(kpnp_reg_class_kind("kp.models") == KPNP_KIND_NONE);   /* a table name, not a class name */
	TEST_CHECK(kpnp_reg_class_kind(NULL) == KPNP_KIND_NONE);
}

/* a field registered for every class of a kind is found with any class name of that kind, or none */
static void field_lookup_class_then_kind(void)
{
	const kpnp_reg_name *vol = kpnp_reg_name_find(KPNP_NAME_FIELD, KPNP_KIND_EVENT, "kp.sound", "volume");
	const kpnp_reg_name *att = kpnp_reg_name_find(KPNP_NAME_FIELD, KPNP_KIND_EVENT, "kp.sound", "attenuation");
	const kpnp_reg_name *ox = kpnp_reg_name_find(KPNP_NAME_FIELD, KPNP_KIND_ENTITY, NULL, "origin.x");
	const kpnp_reg_name *ax_in = kpnp_reg_name_find(KPNP_NAME_FIELD, KPNP_KIND_INPUT, NULL, "angles.x");

	if (vol == NULL || att == NULL || ox == NULL || ax_in == NULL) {
		TEST_CHECK_(false, "a field is missing");
		return;
	}
	/* 16: "volume" and "attenuation" have the default 1 */
	TEST_CHECK(vol->has_default && vol->default_num == 1 && vol->default_den == 1);
	TEST_CHECK(att->has_default && att->default_num == 1 && att->default_den == 1);
	TEST_CHECK(ox->of_class == NULL && !ox->has_default);
	/* a field registered for every class of a kind is found with any class name, or none */
	TEST_CHECK(kpnp_reg_name_find(KPNP_NAME_FIELD, KPNP_KIND_ENTITY, "kp.entity", "origin.x") == ox);
	TEST_CHECK(kpnp_reg_name_find(KPNP_NAME_FIELD, KPNP_KIND_ENTITY, "MONKEY_thing", "origin.x") == ox);
	TEST_CHECK(vol->of_class == NULL && att->of_class == NULL);
	/* 7.4: a field name has one meaning within a kind; the same name in another kind is another entry */
	TEST_CHECK(kpnp_reg_name_find(KPNP_NAME_FIELD, KPNP_KIND_PLAYER, NULL, "origin.x") == NULL);
	TEST_CHECK(ax_in != kpnp_reg_name_find(KPNP_NAME_FIELD, KPNP_KIND_ENTITY, NULL, "angles.x"));
	TEST_CHECK(kpnp_reg_name_find(KPNP_NAME_FIELD, KPNP_KIND_ENTITY, "kp.sound", "volume") == NULL);
}

/* 16: the names of the sound event are registered for every class of kind 3, with the same type, range and
   default in each: an event class a mod declares finds the same entries */
static void event_fields_every_class(void)
{
	static const char *const event_classes[] = { "kp.sound", "kp.explosion", "MONKEY_boom", NULL };
	static const char *const sound_fields[] = {
		"index", "entity", "channel", "flags", "origin.x", "origin.y", "origin.z", "volume", "attenuation", "offset",
	};

	for (size_t f = 0; f < COUNT_OF(sound_fields); f++) {
		const kpnp_reg_name *n = kpnp_reg_name_find(KPNP_NAME_FIELD, KPNP_KIND_EVENT, NULL, sound_fields[f]);

		TEST_CHECK_(n != NULL && n->of_class == NULL, "%s: for every class of kind 3", sound_fields[f]);
		for (size_t c = 0; c < COUNT_OF(event_classes); c++) {
			TEST_CHECK_(kpnp_reg_name_find(KPNP_NAME_FIELD, KPNP_KIND_EVENT, event_classes[c], sound_fields[f]) == n,
			            "%s in %s", sound_fields[f], event_classes[c] != NULL ? event_classes[c] : "no class");
		}
		/* 7.4: in a class of another kind it is a name the registry does not define, or another entry */
		TEST_CHECK(kpnp_reg_name_find(KPNP_NAME_FIELD, KPNP_KIND_CLIENT_EVENT, NULL, sound_fields[f]) == NULL);
		TEST_CHECK(kpnp_reg_name_find(KPNP_NAME_FIELD, KPNP_KIND_ENTITY, "kp.sound", sound_fields[f]) != n);
	}
}

typedef struct range_row {
	kpnp_class_kind kind;
	const char *name;
	int32_t min;
	int32_t max;
} range_row;

/* 16: the ranges the field lists state; no other field name has one */
static const range_row ranges[] = {
	{ KPNP_KIND_EVENT, "channel", 0, 7 },
	{ KPNP_KIND_EVENT, "volume", 0, 1 },
};

static void field_ranges(void)
{
	size_t ranged = 0;

	for (size_t i = 0; i < COUNT_OF(ranges); i++) {
		const kpnp_reg_name *n = kpnp_reg_name_find(KPNP_NAME_FIELD, ranges[i].kind, NULL, ranges[i].name);

		TEST_CHECK_(n != NULL, "%s", ranges[i].name);
		if (n != NULL) {
			TEST_CHECK_(n->has_min && n->min == ranges[i].min, "%s: min %d", n->name, (int)n->min);
			TEST_CHECK_(n->has_max && n->max == ranges[i].max, "%s: max %d", n->name, (int)n->max);
		}
	}
	for (size_t i = 0; i < kpnp_reg_name_count(); i++) {
		const kpnp_reg_name *n = kpnp_reg_name_at(i);

		ranged += n->has_min || n->has_max ? 1u : 0u;
		TEST_CHECK_((n->has_min != 0u) == (n->has_max != 0u), "%s: a range has both ends", n->name);
		TEST_CHECK_(n->what == (uint32_t)KPNP_NAME_FIELD || (!n->has_min && !n->has_max), "%s", n->name);
	}
	TEST_CHECK_(ranged == COUNT_OF(ranges), "%u names with a range", (unsigned)ranged);
}

static const kpnp_reg_name *event_field(const char *name)
{
	return kpnp_reg_name_find(KPNP_NAME_FIELD, KPNP_KIND_EVENT, NULL, name);
}

/* 7.4: a form 0 field is in range when min * d <= I <= max * d, I read as its encoding reads it */
static void range_int(void)
{
	const kpnp_reg_name *channel = event_field("channel");
	const kpnp_reg_name *volume = event_field("volume");
	const kpnp_reg_name *entity = event_field("entity");

	if (channel == NULL || volume == NULL || entity == NULL) {
		TEST_CHECK_(false, "an event field is missing");
		return;
	}
	/* "channel", 0 to 7, encoding 0 with divisor 0 (read as 1) */
	TEST_CHECK(kpnp_reg_in_range_int(channel, 0, 0, 0));
	TEST_CHECK(kpnp_reg_in_range_int(channel, 0, 7, 0));
	TEST_CHECK(!kpnp_reg_in_range_int(channel, 0, 8, 0));
	TEST_CHECK(!kpnp_reg_in_range_int(channel, 0, UINT64_MAX, 0));
	/* encoding 1 reads the 64 bits as two's complement: all ones is -1, below 0 */
	TEST_CHECK(!kpnp_reg_in_range_int(channel, 1, UINT64_MAX, 0));
	TEST_CHECK(kpnp_reg_in_range_int(channel, 1, 7, 1));
	TEST_CHECK(!kpnp_reg_in_range_int(channel, 2, UINT64_C(0x8000000000000000), 0));
	/* with divisor 2, 0 to 7 is the integers 0 to 14 */
	TEST_CHECK(kpnp_reg_in_range_int(channel, 0, 14, 2));
	TEST_CHECK(!kpnp_reg_in_range_int(channel, 0, 15, 2));
	/* A.2: volume 0.6 at divisor 255, the default of 1 added as 255: the integer 153 lies in 0 * 255 to 1 * 255 */
	TEST_CHECK(kpnp_reg_in_range_int(volume, 1, 153, 255));
	TEST_CHECK(kpnp_reg_in_range_int(volume, 1, 255, 255));
	TEST_CHECK(!kpnp_reg_in_range_int(volume, 1, 256, 255));
	TEST_CHECK(!kpnp_reg_in_range_int(volume, 1, UINT64_MAX, 255));   /* -1 */
	/* max * d does not fit in 64 bits for a large divisor, and is compared without overflow */
	TEST_CHECK(kpnp_reg_in_range_int(channel, 0, UINT64_MAX, UINT64_C(1) << 62));
	TEST_CHECK(!kpnp_reg_in_range_int(volume, 0, UINT64_MAX, (UINT64_C(1) << 63) + 1u));
	TEST_CHECK(kpnp_reg_in_range_int(volume, 0, (UINT64_C(1) << 63) + 1u, (UINT64_C(1) << 63) + 1u));
	TEST_CHECK(!kpnp_reg_in_range_int(volume, 0, (UINT64_C(1) << 63) + 2u, (UINT64_C(1) << 63) + 1u));
	/* a field with no stated range, and no field, take any value */
	TEST_CHECK(kpnp_reg_in_range_int(entity, 0, UINT64_MAX, 0));
	TEST_CHECK(kpnp_reg_in_range_int(NULL, 1, UINT64_MAX, 0));
}

/* 7.4: a form 1 field is in range when its binary32 value, the default added, lies from min to max */
static void range_real(void)
{
	const kpnp_reg_name *volume = event_field("volume");
	const kpnp_reg_name *attenuation = event_field("attenuation");
	volatile float zero = 0.0f;

	if (volume == NULL || attenuation == NULL) {
		TEST_CHECK_(false, "an event field is missing");
		return;
	}
	TEST_CHECK(kpnp_reg_in_range_real(volume, 0.0f));
	TEST_CHECK(kpnp_reg_in_range_real(volume, -0.0f));
	TEST_CHECK(kpnp_reg_in_range_real(volume, 0.6f));
	TEST_CHECK(kpnp_reg_in_range_real(volume, 1.0f));
	TEST_CHECK(!kpnp_reg_in_range_real(volume, 1.0000001f));
	TEST_CHECK(!kpnp_reg_in_range_real(volume, -1e-30f));
	TEST_CHECK(!kpnp_reg_in_range_real(volume, 1.0f / zero));
	TEST_CHECK(!kpnp_reg_in_range_real(volume, zero / zero));
	/* "attenuation" states no range */
	TEST_CHECK(kpnp_reg_in_range_real(attenuation, -1e30f));
	TEST_CHECK(kpnp_reg_in_range_real(NULL, 2.0f));
}

static void index_fields_name_tables(void)
{
	for (size_t i = 0; i < kpnp_reg_name_count(); i++) {
		const kpnp_reg_name *n = kpnp_reg_name_at(i);

		if (n->what != (uint32_t)KPNP_NAME_FIELD) {
			continue;
		}
		TEST_CHECK_((n->type == (uint32_t)KPNP_FT_INDEX) == (n->table != NULL), "%s: a table iff an index", n->name);
		if (n->table != NULL) {
			TEST_CHECK_(kpnp_reg_name_find(KPNP_NAME_TABLE, KPNP_KIND_NONE, NULL, n->table) != NULL, "%s: %s",
			            n->name, n->table);
		}
	}
}

static void names_counts(void)
{
	size_t counts[KPNP_NAME_STUFF_WORD + 1] = { 0 };
	size_t other = 0;

	for (size_t i = 0; i < kpnp_reg_name_count(); i++) {
		uint32_t what = kpnp_reg_name_at(i)->what;

		if (what < COUNT_OF(counts)) {
			counts[what]++;
		} else {
			other++;
		}
	}
	TEST_CHECK(counts[KPNP_NAME_CLASS] == 5);
	TEST_CHECK(counts[KPNP_NAME_TABLE] == 11);
	TEST_CHECK(counts[KPNP_NAME_FIELD] == 110);
	TEST_CHECK(counts[KPNP_NAME_MOVEMENT] == 1);
	TEST_CHECK(counts[KPNP_NAME_STUFF_WORD] == 3);
	TEST_CHECK(counts[0] == 0 && other == 0);
}

/* 9.4: the first word of a command is compared with the registry's words without regard to ASCII case */
static void stuff_words(void)
{
	static const char *const found[] = { "play", "PLAY", "Play", "cmd", "CmD", "disconnect", "DISCONNECT" };
	static const char *const not_found[] = { "pla", "plays", "quit", "", "kp.pmove", "cmd ", "dis connect" };
	static const uint8_t high[] = { 0xD0, 'l', 'a', 'y' };   /* 'P' with the top bit set is not 'p' */

	for (size_t i = 0; i < COUNT_OF(found); i++) {
		const kpnp_reg_name *w = kpnp_reg_stuff_word_find(kpnp_span_of(found[i], strlen(found[i])));

		TEST_CHECK_(w != NULL && w->what == (uint32_t)KPNP_NAME_STUFF_WORD, "%s", found[i]);
	}
	for (size_t i = 0; i < COUNT_OF(not_found); i++) {
		TEST_CHECK_(kpnp_reg_stuff_word_find(kpnp_span_of(not_found[i], strlen(not_found[i]))) == NULL, "'%s'",
		            not_found[i]);
	}
	TEST_CHECK(kpnp_reg_stuff_word_find(kpnp_span_of(high, sizeof(high))) == NULL);
	TEST_CHECK(kpnp_reg_stuff_word_find(kpnp_span_of(NULL, 0)) == NULL);
	TEST_CHECK(kpnp_reg_stuff_word_find(kpnp_span_of("play", 3)) == NULL);
}

typedef struct word_row {
	const char *word;
	kpnp_reg_takes takes;
} word_row;

/* 16: each stuffed-text word and the further words it takes */
static const word_row words[] = {
	{ "play", KPNP_TAKES_SOUND_NAMES },
	{ "cmd", KPNP_TAKES_TEXT },
	{ "disconnect", KPNP_TAKES_IGNORED },
};

static void stuff_word_takes(void)
{
	for (size_t i = 0; i < COUNT_OF(words); i++) {
		const kpnp_reg_name *w = kpnp_reg_stuff_word_find(kpnp_span_of(words[i].word, strlen(words[i].word)));

		TEST_CHECK_(w != NULL && w->takes == (uint32_t)words[i].takes, "%s", words[i].word);
	}
	for (size_t i = 0; i < kpnp_reg_name_count(); i++) {
		const kpnp_reg_name *n = kpnp_reg_name_at(i);

		TEST_CHECK_((n->what == (uint32_t)KPNP_NAME_STUFF_WORD) == (n->takes != (uint32_t)KPNP_TAKES_NONE), "%s",
		            n->name);
	}
}

/* ---- 16: recommended orders ---- */

static const char *const order_entity[] = {
	"frame", "angles.y", "origin.y", "origin.x", "effects", "origin.z", "renderfx2", "old_origin.x", "old_origin.y",
	"old_origin.z", "angles.z", "lighting", "angles.x", "event", "modelindex", "parts", "solid", "renderfx",
	"skinnum", "sound", "scale",
};

/* and then the remaining fields in any order */
static const char *const order_player[] = {
	"gunframe", "viewangles.y", "viewoffset.z", "pm.origin.x", "pm.velocity.x", "pm.velocity.y", "pm.origin.y",
	"viewangles.x", "pm.velocity.z", "kick_angles.x", "kick_angles.z", "blend.a", "stats.18", "viewoffset.x",
	"stats.3", "stats.23", "kick_angles.y", "viewoffset.y", "blend.r", "pm.origin.z", "parts", "blend.g", "blend.b",
	"stats.11", "pm.flags", "rdflags", "stats.17", "gunindex", "stats.2", "stats.1", "stats.12", "fov",
	"pm.gravity", "pm.delta_angles.y", "stats.21", "stats.4", "stats.15", "stats.7", "stats.8", "stats.31",
	"pm.type", "stats.0", "stats.16", "stats.30", "viewangles.z",
};

static const char *const order_sound[] = {
	"entity", "index", "channel", "flags", "origin.x", "origin.y", "origin.z", "volume", "attenuation", "offset",
};

static const char *const order_usercmd[] = {
	"msec", "angles.y", "angles.x", "forwardmove", "sidemove", "buttons", "upmove", "angles.z", "impulse",
	"lightlevel",
};

static bool name_in(const char *const *list, size_t count, const char *name)
{
	for (size_t i = 0; i < count; i++) {
		if (strcmp(list[i], name) == 0) {
			return true;
		}
	}
	return false;
}

/* The order of a class is the typed sequence, each name a registered field of the class, and the "*" marker gone. */
static void check_order(const char *class_name, const char *const *expect, size_t expect_count, bool rest_any)
{
	size_t count = 0;
	bool rest = !rest_any;
	const char *const *order = kpnp_reg_order(class_name, &count, &rest);

	if (order == NULL) {
		TEST_CHECK_(false, "%s has an order", class_name);
		return;
	}
	TEST_CHECK_(count == expect_count, "%s: %u entries", class_name, (unsigned)count);
	TEST_CHECK_(rest == rest_any, "%s: remaining fields in any order", class_name);
	for (size_t i = 0; i < count && i < expect_count; i++) {
		TEST_CHECK_(strcmp(order[i], expect[i]) == 0, "%s[%u]: %s, not %s", class_name, (unsigned)i, order[i],
		            expect[i]);
		TEST_CHECK_(kpnp_reg_name_find(KPNP_NAME_FIELD, kpnp_reg_class_kind(class_name), class_name, order[i]) !=
		            NULL, "%s: %s", class_name, order[i]);
	}
}

/* An order without the any-order marker names every field registered for its class. */
static void check_order_complete(const char *class_name)
{
	size_t count = 0;
	bool rest = true;
	const char *const *order = kpnp_reg_order(class_name, &count, &rest);
	kpnp_class_kind kind = kpnp_reg_class_kind(class_name);

	if (order == NULL || rest) {
		TEST_CHECK_(false, "%s: an order that lists every field", class_name);
		return;
	}
	for (size_t i = 0; i < kpnp_reg_name_count(); i++) {
		const kpnp_reg_name *n = kpnp_reg_name_at(i);
		bool of_this = n->what == (uint32_t)KPNP_NAME_FIELD && n->kind == (uint32_t)kind &&
		               (n->of_class == NULL || strcmp(n->of_class, class_name) == 0);

		if (of_this) {
			TEST_CHECK_(name_in(order, count, n->name), "%s: %s is not in the order", class_name, n->name);
		}
	}
}

static void recommended_orders(void)
{
	size_t count = 99;
	bool rest = true;

	check_order("kp.entity", order_entity, COUNT_OF(order_entity), false);
	check_order("kp.beam", order_entity, COUNT_OF(order_entity), false); /* 16: "as kp.entity" */
	check_order("kp.player", order_player, COUNT_OF(order_player), true);
	check_order("kp.sound", order_sound, COUNT_OF(order_sound), false);
	check_order("kp.usercmd", order_usercmd, COUNT_OF(order_usercmd), false);
	check_order_complete("kp.entity");
	check_order_complete("kp.beam");
	check_order_complete("kp.sound");
	check_order_complete("kp.usercmd");
	TEST_CHECK(!name_in(order_player, COUNT_OF(order_player), "*"));
	TEST_CHECK(kpnp_reg_order("kp.nothing", &count, &rest) == NULL && count == 0 && !rest);
	count = 99;
	rest = true;
	TEST_CHECK(kpnp_reg_order(NULL, &count, &rest) == NULL && count == 0 && !rest);
	TEST_CHECK(kpnp_reg_order("kp.sound", NULL, NULL) != NULL);
}

/* ---- R6: every entry carries its size ---- */

static void struct_size_members(void)
{
	for (size_t i = 0; i < kpnp_reg_msg_count(); i++) {
		TEST_CHECK(kpnp_reg_msg_at(i)->size == sizeof(kpnp_reg_msg));
	}
	for (size_t i = 0; i < kpnp_reg_param_count(); i++) {
		TEST_CHECK(kpnp_reg_param_at(i)->size == sizeof(kpnp_reg_param));
	}
	for (size_t i = 0; i < kpnp_reg_encoding_count(); i++) {
		TEST_CHECK(kpnp_reg_encoding_at(i)->size == sizeof(kpnp_reg_encoding));
	}
	for (size_t i = 0; i < kpnp_reg_name_count(); i++) {
		TEST_CHECK(kpnp_reg_name_at(i)->size == sizeof(kpnp_reg_name));
	}
	for (size_t s = 0; s < COUNT_OF(all_spaces); s++) {
		for (size_t i = 0; i < kpnp_reg_value_count(all_spaces[s]); i++) {
			TEST_CHECK(kpnp_reg_value_at(all_spaces[s], i)->size == sizeof(kpnp_reg_value));
		}
	}
	/* the library's size rule accepts the size it states (R6) */
	TEST_CHECK(kpnp_check_size(kpnp_reg_msg_at(0)->size, sizeof(kpnp_reg_msg), sizeof(kpnp_reg_msg)) == KPNP_OK);
}

TEST_LIST = {
	{ "msg_count_23", msg_count_23 },
	{ "find_each_core_type", find_each_core_type },
	{ "unknown_core_types", unknown_core_types },
	{ "reserved_types", reserved_types },
	{ "core_space", core_space },
	{ "params", params },
	{ "param_ids", param_ids },
	{ "param_constants", param_constants },
	{ "defaults_in_range", defaults_in_range },
	{ "value_spaces", value_spaces },
	{ "value_lookups", value_lookups },
	{ "encodings_9", encodings_9 },
	{ "type_accepts", type_accepts },
	{ "field_types", field_types },
	{ "stats_fields", stats_fields },
	{ "field_names_unique", field_names_unique },
	{ "name_lookup", name_lookup },
	{ "class_kinds", class_kinds },
	{ "field_lookup_class_then_kind", field_lookup_class_then_kind },
	{ "event_fields_every_class", event_fields_every_class },
	{ "field_ranges", field_ranges },
	{ "range_int", range_int },
	{ "range_real", range_real },
	{ "index_fields_name_tables", index_fields_name_tables },
	{ "names_counts", names_counts },
	{ "stuff_words", stuff_words },
	{ "stuff_word_takes", stuff_word_takes },
	{ "recommended_orders", recommended_orders },
	{ "struct_size_members", struct_size_members },
	{ NULL, NULL }
};
