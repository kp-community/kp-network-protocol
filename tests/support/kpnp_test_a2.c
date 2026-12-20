/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The context of RFC Appendix A.2 (kpnp_test_a2.h). */

#include <string.h>

#include "base/kpnp_count.h"
#include "base/kpnp_names.h"
#include "kpnp_test_a2.h"

typedef struct class_spec {
	uint32_t id;
	uint64_t kind;
	const char *name;
	uint64_t rate;
	const kpnp_a2_field *fields;
	size_t count;
} class_spec;

/* Class 1, "kp.entity": origin.x, origin.y, origin.z (encoding 2, divisor 8), angles.y (encoding 3, 16 bits),
   modelindex (encoding 4, table 1), frame (encoding 0), scale (form 1), parts (form 2, greatest length 64). */
static const kpnp_a2_field entity_fields[] = {
	{"origin.x", 0u, 2u, 8u, 0u},  {"origin.y", 0u, 2u, 8u, 0u}, {"origin.z", 0u, 2u, 8u, 0u},
	{"angles.y", 0u, 3u, 16u, 0u}, {"modelindex", 0u, 4u, 1u, 0u}, {"frame", 0u, 0u, 0u, 0u},
	{"scale", 1u, 0u, 0u, 0u},     {"parts", 2u, 0u, 64u, 0u}};

/* Class 2, "kp.player": pm.origin.x, .y, .z (encoding 2, divisor 8, exact), viewangles.y (encoding 3, 16 bits), fov
   (encoding 0). */
static const kpnp_a2_field player_fields[] = {
	{"pm.origin.x", 0u, 2u, 8u, KPNP_FIELD_EXACT}, {"pm.origin.y", 0u, 2u, 8u, KPNP_FIELD_EXACT},
	{"pm.origin.z", 0u, 2u, 8u, KPNP_FIELD_EXACT}, {"viewangles.y", 0u, 3u, 16u, 0u},
	{"fov", 0u, 0u, 0u, 0u}};

/* Class 3, "kp.sound": index (encoding 4, table 2), entity (encoding 5), channel (encoding 0), volume (encoding 1,
   divisor 255), attenuation (encoding 1, divisor 64). */
static const kpnp_a2_field sound_fields[] = {{"index", 0u, 4u, 2u, 0u},   {"entity", 0u, 5u, 0u, 0u},
                                             {"channel", 0u, 0u, 0u, 0u}, {"volume", 0u, 1u, 255u, 0u},
                                             {"attenuation", 0u, 1u, 64u, 0u}};

/* Class 4, "kp.usercmd": msec, buttons (encoding 0), angles.y (encoding 3, 16 bits), forwardmove (encoding 1); every
   field is exact (7.4). */
static const kpnp_a2_field usercmd_fields[] = {
	{"msec", 0u, 0u, 0u, KPNP_FIELD_EXACT},        {"buttons", 0u, 0u, 0u, KPNP_FIELD_EXACT},
	{"angles.y", 0u, 3u, 16u, KPNP_FIELD_EXACT},   {"forwardmove", 0u, 1u, 0u, KPNP_FIELD_EXACT}};

/* Class 5, "MYMOD_hello", a client event class with a rate of 2: MYMOD_version (encoding 0), MYMOD_data (form 2,
   encoding 0, greatest length 16). */
static const kpnp_a2_field hello_fields[] = {{"MYMOD_version", 0u, 0u, 0u, 0u}, {"MYMOD_data", 2u, 0u, 16u, 0u}};

/* Class 6, "MYMOD_entity": the class of A.2's last example (an entity record on its own), as class 1 without "parts"
   and with "frame" after "scale", so that origin.x is field 0 and frame is field 6. */
static const kpnp_a2_field mymod_entity_fields[] = {
	{"origin.x", 0u, 2u, 8u, 0u},  {"origin.y", 0u, 2u, 8u, 0u}, {"origin.z", 0u, 2u, 8u, 0u},
	{"angles.y", 0u, 3u, 16u, 0u}, {"modelindex", 0u, 4u, 1u, 0u}, {"scale", 1u, 0u, 0u, 0u},
	{"frame", 0u, 0u, 0u, 0u}};

static const class_spec classes[] = {
	{1u, KPNP_KIND_ENTITY, "kp.entity", 0u, entity_fields, COUNT_OF(entity_fields)},
	{2u, KPNP_KIND_PLAYER, "kp.player", 0u, player_fields, COUNT_OF(player_fields)},
	{3u, KPNP_KIND_EVENT, "kp.sound", 0u, sound_fields, COUNT_OF(sound_fields)},
	{4u, KPNP_KIND_INPUT, "kp.usercmd", 0u, usercmd_fields, COUNT_OF(usercmd_fields)},
	{5u, KPNP_KIND_CLIENT_EVENT, "MYMOD_hello", 2u, hello_fields, COUNT_OF(hello_fields)},
	{6u, KPNP_KIND_ENTITY, "MYMOD_entity", 0u, mymod_entity_fields, COUNT_OF(mymod_entity_fields)}};

/* The CLASSDEF bodies, as the test vectors give them (A.2 gives classes 1, 2 and 5 and the rest of the context in
   words). */
static const uint8_t body_class1[] = {
	0x01, 0x01, 0x09, 0x6B, 0x70, 0x2E, 0x65, 0x6E, 0x74, 0x69, 0x74, 0x79, 0x00, 0x08,
	0x08, 0x6F, 0x72, 0x69, 0x67, 0x69, 0x6E, 0x2E, 0x78, 0x00, 0x02, 0x08, 0x00,
	0x08, 0x6F, 0x72, 0x69, 0x67, 0x69, 0x6E, 0x2E, 0x79, 0x00, 0x02, 0x08, 0x00,
	0x08, 0x6F, 0x72, 0x69, 0x67, 0x69, 0x6E, 0x2E, 0x7A, 0x00, 0x02, 0x08, 0x00,
	0x08, 0x61, 0x6E, 0x67, 0x6C, 0x65, 0x73, 0x2E, 0x79, 0x00, 0x03, 0x10, 0x00,
	0x0A, 0x6D, 0x6F, 0x64, 0x65, 0x6C, 0x69, 0x6E, 0x64, 0x65, 0x78, 0x00, 0x04, 0x01, 0x00,
	0x05, 0x66, 0x72, 0x61, 0x6D, 0x65, 0x00, 0x00, 0x00, 0x00,
	0x05, 0x73, 0x63, 0x61, 0x6C, 0x65, 0x01, 0x00, 0x00, 0x00,
	0x05, 0x70, 0x61, 0x72, 0x74, 0x73, 0x02, 0x00, 0x40, 0x00};
static const uint8_t body_class2[] = {
	0x02, 0x02, 0x09, 0x6B, 0x70, 0x2E, 0x70, 0x6C, 0x61, 0x79, 0x65, 0x72, 0x00, 0x05,
	0x0B, 0x70, 0x6D, 0x2E, 0x6F, 0x72, 0x69, 0x67, 0x69, 0x6E, 0x2E, 0x78, 0x00, 0x02, 0x08, 0x01,
	0x0B, 0x70, 0x6D, 0x2E, 0x6F, 0x72, 0x69, 0x67, 0x69, 0x6E, 0x2E, 0x79, 0x00, 0x02, 0x08, 0x01,
	0x0B, 0x70, 0x6D, 0x2E, 0x6F, 0x72, 0x69, 0x67, 0x69, 0x6E, 0x2E, 0x7A, 0x00, 0x02, 0x08, 0x01,
	0x0C, 0x76, 0x69, 0x65, 0x77, 0x61, 0x6E, 0x67, 0x6C, 0x65, 0x73, 0x2E, 0x79, 0x00, 0x03, 0x10, 0x00,
	0x03, 0x66, 0x6F, 0x76, 0x00, 0x00, 0x00, 0x00};
static const uint8_t body_class3[] = {
	0x03, 0x03, 0x08, 0x6B, 0x70, 0x2E, 0x73, 0x6F, 0x75, 0x6E, 0x64, 0x00, 0x05,
	0x05, 0x69, 0x6E, 0x64, 0x65, 0x78, 0x00, 0x04, 0x02, 0x00,
	0x06, 0x65, 0x6E, 0x74, 0x69, 0x74, 0x79, 0x00, 0x05, 0x00, 0x00,
	0x07, 0x63, 0x68, 0x61, 0x6E, 0x6E, 0x65, 0x6C, 0x00, 0x00, 0x00, 0x00,
	0x06, 0x76, 0x6F, 0x6C, 0x75, 0x6D, 0x65, 0x00, 0x01, 0xFF, 0x01, 0x00,
	0x0B, 0x61, 0x74, 0x74, 0x65, 0x6E, 0x75, 0x61, 0x74, 0x69, 0x6F, 0x6E, 0x00, 0x01, 0x40, 0x00};
static const uint8_t body_class4[] = {
	0x04, 0x04, 0x0A, 0x6B, 0x70, 0x2E, 0x75, 0x73, 0x65, 0x72, 0x63, 0x6D, 0x64, 0x00, 0x04,
	0x04, 0x6D, 0x73, 0x65, 0x63, 0x00, 0x00, 0x00, 0x01,
	0x07, 0x62, 0x75, 0x74, 0x74, 0x6F, 0x6E, 0x73, 0x00, 0x00, 0x00, 0x01,
	0x08, 0x61, 0x6E, 0x67, 0x6C, 0x65, 0x73, 0x2E, 0x79, 0x00, 0x03, 0x10, 0x01,
	0x0B, 0x66, 0x6F, 0x72, 0x77, 0x61, 0x72, 0x64, 0x6D, 0x6F, 0x76, 0x65, 0x00, 0x01, 0x00, 0x01};
static const uint8_t body_class5[] = {
	0x05, 0x05, 0x0B, 0x4D, 0x59, 0x4D, 0x4F, 0x44, 0x5F, 0x68, 0x65, 0x6C, 0x6C, 0x6F, 0x02, 0x02,
	0x0D, 0x4D, 0x59, 0x4D, 0x4F, 0x44, 0x5F, 0x76, 0x65, 0x72, 0x73, 0x69, 0x6F, 0x6E, 0x00, 0x00, 0x00, 0x00,
	0x0A, 0x4D, 0x59, 0x4D, 0x4F, 0x44, 0x5F, 0x64, 0x61, 0x74, 0x61, 0x02, 0x00, 0x10, 0x00};
static const uint8_t body_class6[] = {
	0x06, 0x01, 0x0C, 0x4D, 0x59, 0x4D, 0x4F, 0x44, 0x5F, 0x65, 0x6E, 0x74, 0x69, 0x74, 0x79, 0x00, 0x07,
	0x08, 0x6F, 0x72, 0x69, 0x67, 0x69, 0x6E, 0x2E, 0x78, 0x00, 0x02, 0x08, 0x00,
	0x08, 0x6F, 0x72, 0x69, 0x67, 0x69, 0x6E, 0x2E, 0x79, 0x00, 0x02, 0x08, 0x00,
	0x08, 0x6F, 0x72, 0x69, 0x67, 0x69, 0x6E, 0x2E, 0x7A, 0x00, 0x02, 0x08, 0x00,
	0x08, 0x61, 0x6E, 0x67, 0x6C, 0x65, 0x73, 0x2E, 0x79, 0x00, 0x03, 0x10, 0x00,
	0x0A, 0x6D, 0x6F, 0x64, 0x65, 0x6C, 0x69, 0x6E, 0x64, 0x65, 0x78, 0x00, 0x04, 0x01, 0x00,
	0x05, 0x73, 0x63, 0x61, 0x6C, 0x65, 0x01, 0x00, 0x00, 0x00,
	0x05, 0x66, 0x72, 0x61, 0x6D, 0x65, 0x00, 0x00, 0x00, 0x00};
/* The TABLEDEF bodies: "kp.models" and "kp.sounds", 8 entries, length 63. */
static const uint8_t body_table1[] = {0x01, 0x09, 0x6B, 0x70, 0x2E, 0x6D, 0x6F, 0x64, 0x65, 0x6C, 0x73, 0x08, 0x3F};
static const uint8_t body_table2[] = {0x02, 0x09, 0x6B, 0x70, 0x2E, 0x73, 0x6F, 0x75, 0x6E, 0x64, 0x73, 0x08, 0x3F};

/* A name from text that is one; an empty name (which no compile accepts) for text that is not. */
static void set_name(kpnp_name *n, const char *text)
{
	if (kpnp_name_from_cstr(text, n) != KPNP_OK) {
		memset(n, 0, sizeof *n);
	}
}

static void init_class(kpnp_a2 *a, const class_spec *c)
{
	kpnp_classdef *d = &a->def[c->id];
	size_t i;

	for (i = 0u; i < c->count; i++) {
		kpnp_fielddef *f = &a->fields[c->id][i];

		f->size = (uint32_t)sizeof *f;
		f->form = c->fields[i].form;
		f->enc = c->fields[i].enc;
		f->param = c->fields[i].param;
		f->flags = c->fields[i].flags;
		set_name(&f->name, c->fields[i].name);
	}
	d->size = (uint32_t)sizeof *d;
	d->id = kpnp_class_id_of(c->id);
	d->kind = c->kind;
	d->rate = c->rate;
	d->fields = a->fields[c->id];
	d->field_count = c->count;
	set_name(&d->name, c->name);
}

static void init_table(kpnp_tabledef *t, uint32_t id, const char *name)
{
	t->size = (uint32_t)sizeof *t;
	t->id = kpnp_table_id_of(id);
	t->entries = 8u;
	t->length = 63u;
	set_name(&t->name, name);
}

void kpnp_a2_init(kpnp_a2 *a)
{
	size_t i;

	memset(a, 0, sizeof *a);
	for (i = 0u; i < COUNT_OF(classes); i++) {
		init_class(a, &classes[i]);
	}
	init_table(&a->table[1], 1u, "kp.models");
	init_table(&a->table[2], 2u, "kp.sounds");
	a->env.size = (uint32_t)sizeof a->env;
	a->env.user = a;
	a->env.table_of = kpnp_a2_table_of;
	/* the baseline of entity 5: origin 800, 40 and 96, modelindex 1 */
	a->baseline[0].v = 800u;
	a->baseline[1].v = 40u;
	a->baseline[2].v = 96u;
	a->baseline[4].v = 1u;
}

void kpnp_a2_hold(kpnp_a2 *a, uint32_t e, uint32_t cls, size_t n, const uint64_t *values)
{
	size_t i;

	if (e >= KPNP_A2_BASE_ENTITIES || n > KPNP_A2_MAX_FIELDS) {
		return;
	}
	memset(a->base_row[e], 0, sizeof a->base_row[e]);
	a->base_held[e] = true;
	a->base_cls[e] = kpnp_class_id_of(cls);
	for (i = 0u; i < n; i++) {
		a->base_row[e][i].v = values[i];
	}
}

void kpnp_a2_drop(kpnp_a2 *a, uint32_t e)
{
	if (e < KPNP_A2_BASE_ENTITIES) {
		a->base_held[e] = false;
	}
}

void kpnp_a2_hold_snapshot1(kpnp_a2 *a)
{
	static const uint64_t player[] = {800u, 40u, 96u, 16384u, 90u};
	static const uint64_t ent5[] = {804u, 40u, 96u, 0u, 1u, 31u};
	static const uint64_t ent9[] = {1600u, 80u, 0u, 0u, 2u, 0u, 0x3FC00000u};

	kpnp_a2_hold(a, 0u, 2u, COUNT_OF(player), player);
	kpnp_a2_hold(a, 5u, 1u, COUNT_OF(ent5), ent5);
	kpnp_a2_hold(a, 9u, 1u, COUNT_OF(ent9), ent9);
}

void kpnp_a2_hold_nothing(kpnp_a2 *a)
{
	memset(a->base_held, 0, sizeof a->base_held);
}

const kpnp_wval *kpnp_a2_base_row(const kpnp_a2 *a, uint32_t e)
{
	return e < KPNP_A2_BASE_ENTITIES && a->base_held[e] ? a->base_row[e] : NULL;
}

kpnp_result kpnp_a2_compile(kpnp_a2 *a, kpnp_arena *arena)
{
	kpnp_result r = KPNP_OK;
	uint32_t id;

	for (id = 1u; id <= KPNP_A2_CLASSES && r == KPNP_OK; id++) {
		r = kpnp_class_compile(&a->def[id], &a->env, arena, &a->cls[id]);
	}
	return r;
}

kpnp_span kpnp_a2_classdef_body(uint32_t class_number)
{
	switch (class_number) {
	case 1u:
		return kpnp_span_of(body_class1, sizeof body_class1);
	case 2u:
		return kpnp_span_of(body_class2, sizeof body_class2);
	case 3u:
		return kpnp_span_of(body_class3, sizeof body_class3);
	case 4u:
		return kpnp_span_of(body_class4, sizeof body_class4);
	case 5u:
		return kpnp_span_of(body_class5, sizeof body_class5);
	case 6u:
		return kpnp_span_of(body_class6, sizeof body_class6);
	default:
		return kpnp_span_of(NULL, 0u);
	}
}

static const uint8_t body_level[] = {0x01, 0x02, 0xA0, 0x8D, 0x06, 0x01, 0x04, 'm', 'a', 'i', 'n', 0x03, 's', 'r', '1',
                                     0x07, 'S',  'k',  'i',  'd',  'r',  'o',  'w', 0x08, 'k', 'p', '.', 'p', 'm', 'o',
                                     'v',  'e',  0x00};
static const uint8_t body_manifest[] = {
	0x01, 0x0C, 'm', 'a', 'p', 's', '/', 's', 'r', '1', '.', 'b', 's', 'p', 0x87, 0xAD, 0x4B,
	0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F,
	0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F, 0x03};

static const uint8_t body_tableset[] = {0x01, 0x01, 'm', 'o', 'd', 'e', 'l', 's', '/', 'a', 'k', '.', 'm', 'd', '3'};
static const uint8_t body_baseline[] = {0x05, 0x01, 0x5C, 0xC0, 0x0C, 0x50, 0xC0, 0x01, 0x01};

kpnp_span kpnp_a2_tableset_body(void)
{
	return kpnp_span_of(body_tableset, sizeof body_tableset);
}

kpnp_span kpnp_a2_baseline_body(void)
{
	return kpnp_span_of(body_baseline, sizeof body_baseline);
}

kpnp_span kpnp_a2_level_body(void)
{
	return kpnp_span_of(body_level, sizeof body_level);
}

kpnp_span kpnp_a2_manifest_body(void)
{
	return kpnp_span_of(body_manifest, sizeof body_manifest);
}

kpnp_span kpnp_a2_tabledef_body(uint32_t table_number)
{
	switch (table_number) {
	case 1u:
		return kpnp_span_of(body_table1, sizeof body_table1);
	case 2u:
		return kpnp_span_of(body_table2, sizeof body_table2);
	default:
		return kpnp_span_of(NULL, 0u);
	}
}

kpnp_result kpnp_a2_table_of(void *user, kpnp_table_id id, kpnp_tabledef *out)
{
	const kpnp_a2 *a = (const kpnp_a2 *)user;

	if (id.v < 1u || id.v > KPNP_A2_TABLES) {
		return KPNP_EMPTY;
	}
	*out = a->table[id.v];
	return KPNP_OK;
}

const kpnp_class *kpnp_a2_class_of(void *user, kpnp_class_id id)
{
	const kpnp_a2 *a = (const kpnp_a2 *)user;

	return id.v >= 1u && id.v <= KPNP_A2_CLASSES ? a->cls[id.v] : NULL;
}

kpnp_result kpnp_a2_start_of(void *user, uint32_t start, kpnp_entity e, kpnp_class_id want, kpnp_class_id *cls,
                             const kpnp_wval **row)
{
	const kpnp_a2 *a = (const kpnp_a2 *)user;

	if (start == KPNP_START_BASE && e.v < KPNP_A2_BASE_ENTITIES && a->base_held[e.v]) {
		*cls = a->base_cls[e.v];
		*row = a->base_row[e.v];
		return KPNP_OK;
	}
	if (start == KPNP_START_BASELINE && e.v == 5u && want.v == 1u) {
		*cls = kpnp_class_id_of(1u);
		*row = a->baseline;
		return KPNP_OK;
	}
	return KPNP_EMPTY;
}
