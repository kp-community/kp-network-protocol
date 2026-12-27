/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The profile of kpnp_test_kpclasses.h: the classes Community Kingpin's server declares, and the classic world's
   rows in their shapes. Not part of the library. */

#include "kpnp_test_kpclasses.h"

#include <stdbool.h>
#include <string.h>

#include "kpnp_test_count.h"

/* ---- the declarations ---- */

enum { F_INT = 0, F_F32 = 1, F_BYTES = 2 };                                          /* 7.3 forms */
enum { E_UINT = 0, E_SINT = 1, E_DELTA = 2, E_ANGLE = 3, E_INDEX = 4, E_ENTITY = 5 }; /* 7.3, form 0 */
enum { EXACT = KPNP_FIELD_EXACT };
enum { T_MODELS = 1, T_SOUNDS = 2 };

/* A member of a row, one element of a member array, and a BYTES member. */
#define ONE(row, name, form, enc, param, flags, ct, sc, m) \
	{name, form, enc, param, flags, ct, sc, offsetof(row, m), 0u}
#define AT(row, name, form, enc, param, flags, ct, sc, m, i, T) \
	{name, form, enc, param, flags, ct, sc, offsetof(row, m) + (i) * sizeof(T), 0u}
#define RUN(row, name, m, cap) \
	{name, F_BYTES, 0u, cap, 0u, KPNP_CT_BYTES, 0u, offsetof(row, m), cap}

/* The entity at the steps protocol 32 sends it: origins at divisor 8 as differences from the record's start, angles
   of 8 bits. */
#define E_POS(name, i) AT(kk_entity, name, F_INT, E_DELTA, 8u, 0u, KPNP_CT_F32, 0u, s.origin, i, float)
#define E_OLD(name, i) AT(kk_entity, name, F_INT, E_DELTA, 8u, 0u, KPNP_CT_F32, 0u, s.old_origin, i, float)
#define E_ANG(name, i) AT(kk_entity, name, F_INT, E_ANGLE, 8u, 0u, KPNP_CT_F32_DEG, 0u, s.angles, i, float)
#define E_I32(name, enc, param, m) ONE(kk_entity, name, F_INT, enc, param, 0u, KPNP_CT_I32, 0u, s.m)
#define E_U32(name, m) ONE(kk_entity, name, F_INT, E_UINT, 0u, 0u, KPNP_CT_U32, 0u, s.m)

static const kc_field entity_fields[] = {
	E_I32("frame", E_SINT, 0u, frame),
	E_ANG("angles.y", 1u),
	E_POS("origin.y", 1u),
	E_POS("origin.x", 0u),
	E_U32("effects", effects),
	E_POS("origin.z", 2u),
	E_U32("renderfx2", renderfx2),
	E_OLD("old_origin.x", 0u),
	E_OLD("old_origin.y", 1u),
	E_OLD("old_origin.z", 2u),
	E_ANG("angles.z", 2u),
	RUN(kk_entity, "lighting", lighting, KK_LIGHTING_MAX),
	E_ANG("angles.x", 0u),
	E_I32("event", E_SINT, 0u, event),
	E_I32("modelindex", E_INDEX, T_MODELS, modelindex),
	RUN(kk_entity, "parts", parts, KK_PARTS_MAX),
	E_I32("solid", E_SINT, 0u, solid),
	E_U32("renderfx", renderfx),
	E_I32("skinnum", E_SINT, 0u, skinnum),
	E_I32("sound", E_INDEX, T_SOUNDS, sound),
	ONE(kk_entity, "scale", F_F32, 0u, 0u, 0u, KPNP_CT_F32, 0u, s.scale),
};

/* The player: the movement state exact at divisor 8 and 16 bits, held at those steps; the rest at the steps
   protocol 32 sends it. */
#define P_PM(name, m, i, enc) AT(kk_player, name, F_INT, enc, 8u, EXACT, KPNP_CT_I16, 8u, p.m, i, int16_t)
#define P_DA(name, i) AT(kk_player, name, F_INT, E_ANGLE, 16u, EXACT, KPNP_CT_I16, 16u, p.pm_delta_angles, i, int16_t)
#define P_VA(name, i) AT(kk_player, name, F_INT, E_ANGLE, 16u, 0u, KPNP_CT_F32_DEG, 0u, p.viewangles, i, float)
#define P_R(name, m, i, d) AT(kk_player, name, F_INT, E_SINT, d, 0u, KPNP_CT_F32, 0u, p.m, i, float)
#define P_BL(name, i) AT(kk_player, name, F_INT, E_UINT, 255u, 0u, KPNP_CT_F32, 0u, p.blend, i, float)
#define P_ST(name, i) AT(kk_player, name, F_INT, E_SINT, 0u, 0u, KPNP_CT_I16, 0u, p.stats, i, int16_t)
#define P_U8X(name, m) ONE(kk_player, name, F_INT, E_UINT, 0u, EXACT, KPNP_CT_U8, 0u, p.m)

static const kc_field player_fields[] = {
	ONE(kk_player, "gunframe", F_INT, E_SINT, 0u, 0u, KPNP_CT_I32, 0u, p.gunframe),
	P_VA("viewangles.y", 1u),
	P_R("viewoffset.z", viewoffset, 2u, 8192u),
	P_PM("pm.origin.x", pm_origin, 0u, E_DELTA),
	P_PM("pm.velocity.x", pm_velocity, 0u, E_SINT),
	P_PM("pm.velocity.y", pm_velocity, 1u, E_SINT),
	P_PM("pm.origin.y", pm_origin, 1u, E_DELTA),
	P_VA("viewangles.x", 0u),
	P_PM("pm.velocity.z", pm_velocity, 2u, E_SINT),
	P_R("kick_angles.x", kick_angles, 0u, 4u),
	P_R("kick_angles.z", kick_angles, 2u, 4u),
	P_BL("blend.a", 3u),
	P_ST("stats.18", 18u),
	P_R("viewoffset.x", viewoffset, 0u, 4u),
	P_ST("stats.3", 3u),
	P_ST("stats.23", 23u),
	P_R("kick_angles.y", kick_angles, 1u, 4u),
	P_R("viewoffset.y", viewoffset, 1u, 4u),
	P_BL("blend.r", 0u),
	P_PM("pm.origin.z", pm_origin, 2u, E_DELTA),
	RUN(kk_player, "parts", parts, KK_PARTS_MAX),
	P_BL("blend.g", 1u),
	P_BL("blend.b", 2u),
	P_ST("stats.11", 11u),
	P_U8X("pm.flags", pm_flags),
	ONE(kk_player, "rdflags", F_INT, E_UINT, 0u, 0u, KPNP_CT_U32, 0u, p.rdflags),
	P_ST("stats.17", 17u),
	ONE(kk_player, "gunindex", F_INT, E_INDEX, T_MODELS, 0u, KPNP_CT_I32, 0u, p.gunindex),
	P_ST("stats.2", 2u),
	P_ST("stats.1", 1u),
	P_ST("stats.12", 12u),
	P_R("fov", fov, 0u, 1u),
	ONE(kk_player, "pm.gravity", F_INT, E_SINT, 0u, EXACT, KPNP_CT_I16, 0u, p.pm_gravity),
	P_DA("pm.delta_angles.y", 1u),
	P_ST("stats.21", 21u),
	P_ST("stats.4", 4u),
	P_ST("stats.15", 15u),
	P_ST("stats.7", 7u),
	P_ST("stats.8", 8u),
	P_ST("stats.31", 31u),
	P_U8X("pm.type", pm_type),
	P_ST("stats.0", 0u),
	P_ST("stats.16", 16u),
	P_ST("stats.30", 30u),
	P_VA("viewangles.z", 2u),
	P_U8X("pm.time", pm_time),
	P_DA("pm.delta_angles.x", 0u),
	P_DA("pm.delta_angles.z", 2u),
	P_R("gunangles.x", gunangles, 0u, 4u),
	P_R("gunangles.y", gunangles, 1u, 4u),
	P_R("gunangles.z", gunangles, 2u, 4u),
	P_R("gunoffset.x", gunoffset, 0u, 4u),
	P_R("gunoffset.y", gunoffset, 1u, 4u),
	P_R("gunoffset.z", gunoffset, 2u, 4u),
	P_ST("stats.5", 5u),
	P_ST("stats.6", 6u),
	P_ST("stats.9", 9u),
	P_ST("stats.10", 10u),
	P_ST("stats.13", 13u),
	P_ST("stats.14", 14u),
	P_ST("stats.19", 19u),
	P_ST("stats.20", 20u),
	P_ST("stats.22", 22u),
	P_ST("stats.24", 24u),
	P_ST("stats.25", 25u),
	P_ST("stats.26", 26u),
	P_ST("stats.27", 27u),
	P_ST("stats.28", 28u),
	P_ST("stats.29", 29u),
};

/* The sound event as the classic profile has it: origins at divisor 8, the volume at 1/255, the attenuation at 1/64
   and the offset at 1/64000 of a second, signed because the registered default of 1 is added (7.4). */
#define S_R(name, m, d) ONE(gs_sound, name, F_INT, E_SINT, d, 0u, KPNP_CT_F32, 0u, m)

static const kc_field sound_fields[] = {
	ONE(gs_sound, "entity", F_INT, E_ENTITY, 0u, 0u, KPNP_CT_U32, 0u, entity),
	ONE(gs_sound, "index", F_INT, E_INDEX, T_SOUNDS, 0u, KPNP_CT_U32, 0u, index),
	ONE(gs_sound, "channel", F_INT, E_UINT, 0u, 0u, KPNP_CT_U8, 0u, channel),
	ONE(gs_sound, "flags", F_INT, E_UINT, 0u, 0u, KPNP_CT_U8, 0u, flags),
	AT(gs_sound, "origin.x", F_INT, E_SINT, 8u, 0u, KPNP_CT_F32, 0u, origin, 0u, float),
	AT(gs_sound, "origin.y", F_INT, E_SINT, 8u, 0u, KPNP_CT_F32, 0u, origin, 1u, float),
	AT(gs_sound, "origin.z", F_INT, E_SINT, 8u, 0u, KPNP_CT_F32, 0u, origin, 2u, float),
	S_R("volume", volume, 255u),
	S_R("attenuation", attenuation, 64u),
	S_R("offset", offset, 64000u),
};

/* 7.4: every field of an input class is exact; the angles of 16 bits held at 16 bits. */
#define U_ANG(name, i) AT(gs_usercmd, name, F_INT, E_ANGLE, 16u, EXACT, KPNP_CT_I16, 16u, angles, i, int16_t)
#define U_U8(name, m) ONE(gs_usercmd, name, F_INT, E_UINT, 0u, EXACT, KPNP_CT_U8, 0u, m)
#define U_I16(name, m) ONE(gs_usercmd, name, F_INT, E_SINT, 0u, EXACT, KPNP_CT_I16, 0u, m)

static const kc_field usercmd_fields[] = {
	U_U8("msec", msec),
	U_ANG("angles.y", 1u),
	U_ANG("angles.x", 0u),
	U_I16("forwardmove", forwardmove),
	U_I16("sidemove", sidemove),
	U_U8("buttons", buttons),
	U_I16("upmove", upmove),
	U_ANG("angles.z", 2u),
	U_U8("impulse", impulse),
	U_U8("lightlevel", lightlevel),
};

_Static_assert(COUNT_OF(player_fields) == KC_MAX_FIELDS, "the player class has the most fields");

typedef struct class_src {
	uint32_t number;
	const char *name;
	uint64_t kind;
	size_t row_size;
	const kc_field *fields;
	size_t count;
	bool fresh_old_origin; /* old_origin.x, .y and .z are declared fresh fields (8.2) */
} class_src;

/* By index: the classic profile's (KC_ENTITY ...), then the beam, which has the entity's fields with its old origin,
   the beam's other end, not fresh. */
static const class_src classes[KK_CLASSES] = {
	{KK_CLASS_ENTITY, "kp.entity", KPNP_KIND_ENTITY, sizeof(kk_entity), entity_fields, COUNT_OF(entity_fields), true},
	{KK_CLASS_PLAYER, "kp.player", KPNP_KIND_PLAYER, sizeof(kk_player), player_fields, COUNT_OF(player_fields), false},
	{4u, "kp.sound", KPNP_KIND_EVENT, sizeof(gs_sound), sound_fields, COUNT_OF(sound_fields), false},
	{1u, "kp.usercmd", KPNP_KIND_INPUT, sizeof(gs_usercmd), usercmd_fields, COUNT_OF(usercmd_fields), false},
	{KK_CLASS_BEAM, "kp.beam", KPNP_KIND_ENTITY, sizeof(kk_entity), entity_fields, COUNT_OF(entity_fields), false},
};

/* The order the classes are declared in, by index. */
static const size_t declared[KK_CLASSES] = {KC_USERCMD, KC_PLAYER, KC_ENTITY, KK_BEAM, KC_SOUND};

typedef struct table_src {
	uint32_t number;
	const char *name;
	uint64_t entries;
	uint64_t length;
} table_src;

/* One table for each range of configuration strings, each value a path of up to 63 bytes but the level's own. */
static const table_src tables[KK_TABLES] = {
	{T_MODELS, "kp.models", 256u, 63u},
	{T_SOUNDS, "kp.sounds", 384u, 63u},
	{3u, "kp.images", 256u, 63u},
	{4u, "kp.modelskins", 256u, 63u},
	{5u, "kp.lightstyles", 256u, 63u},
	{6u, "kp.items", 256u, 63u},
	{7u, "kp.playerskins", 256u, 63u},
	{8u, "kp.lightflares", 128u, 63u},
	{9u, "kp.juniors", 512u, 63u},
	{10u, "kp.general", 512u, 63u},
	{11u, "kp.level", 32u, KK_LEVEL_LENGTH},
};

const kc_field *kk_fields(size_t k, size_t *count)
{
	if (k >= KK_CLASSES) {
		*count = 0u;
		return NULL;
	}
	*count = classes[k].count;
	return classes[k].fields;
}

/* The flags field f of class c is declared with: its own, and KPNP_FIELD_FRESH on a fresh old origin. */
static uint64_t field_flags(const class_src *c, const kc_field *f)
{
	bool fresh = c->fresh_old_origin && strncmp(f->name, "old_origin.", 11u) == 0;

	return f->flags | (fresh ? (uint64_t)KPNP_FIELD_FRESH : 0u);
}

static void field_init(kk_profile *p, size_t k, size_t i)
{
	const kc_field *f = &classes[k].fields[i];
	kpnp_field_bind *b = &p->bind[k][i];
	kpnp_field_desc *d = &p->desc[k][i];

	b->size = sizeof *b;
	b->ctype = f->ctype;
	b->scale = f->scale;
	b->name = f->name;
	b->offset = f->offset;
	b->count = 1u;
	b->capacity = f->capacity;
	d->size = sizeof *d;
	d->form = f->form;
	d->enc = f->enc;
	d->param = f->param;
	d->flags = field_flags(&classes[k], f);
	d->bind = b;
}

/* Class k's binding, and its declaration at place at of the declared order. */
static void class_init(kk_profile *p, size_t k, size_t at)
{
	const class_src *c = &classes[k];
	size_t i;

	for (i = 0u; i < c->count; i++) {
		field_init(p, k, i);
	}
	p->cls[at].size = sizeof p->cls[at];
	p->cls[at].id = kpnp_class_id_of(c->number);
	p->cls[at].kind = c->kind;
	p->cls[at].name = c->name;
	p->cls[at].row_size = c->row_size;
	p->cls[at].fields = p->desc[k];
	p->cls[at].field_count = c->count;
	p->cbind[k].size = sizeof p->cbind[k];
	p->cbind[k].kind = c->kind;
	p->cbind[k].class_name = c->name;
	p->cbind[k].row_size = c->row_size;
	p->cbind[k].fields = p->bind[k];
	p->cbind[k].field_count = c->count;
}

void kk_profile_init(kk_profile *p)
{
	size_t at;
	size_t i;

	memset(p, 0, sizeof *p);
	for (at = 0u; at < KK_CLASSES; at++) {
		class_init(p, declared[at], at);
	}
	for (i = 0u; i < KK_TABLES; i++) {
		p->table[i].size = sizeof p->table[i];
		p->table[i].id = kpnp_table_id_of(tables[i].number);
		p->table[i].entries = tables[i].entries;
		p->table[i].length = tables[i].length;
		p->table[i].name = tables[i].name;
	}
	/* 14.3: "kp.pmove" with an empty move_id; 7.1: an open level */
	p->level.size = sizeof p->level;
	p->level.flags = KPNP_LEVEL_OPEN;
	p->level.tick_len = kpnp_dur_of(100000u);
	p->level.game = "main";
	p->level.map = "kpdm1";
	p->level.title = "Kingpin level";
	p->level.movement = "kp.pmove";
}

/* ---- the rows ---- */

#define PARTS 8u
#define PART_OBJECTS 8u
#define SUB_MODEL 1u
#define SUB_HIDDEN 2u
#define SUB_SKINS 4u
#define LIGHTS_MAX 3u
#define LIGHT_INDEXES 16u /* light indexes 0 to 15, sent as one more in ten bits */
#define LIGHT_BITS 10u

/* The classic bytes read round and round: one at each call. */
typedef struct bytes_in {
	const gs_bytes *b;
	uint32_t at;
} bytes_in;

static uint8_t next_byte(bytes_in *in)
{
	uint8_t v = in->b->data[in->at % in->b->len];

	in->at++;
	return v;
}

/* One part as it differs from an empty one: what differs, the model index, the hidden objects and, now and then, a
   mask of the skins and those skins. At most twelve bytes. */
static uint32_t part_put(bytes_in *in, uint8_t *out)
{
	uint8_t sub = (uint8_t)(SUB_MODEL | SUB_HIDDEN | (next_byte(in) & SUB_SKINS));
	uint32_t n = 0u;
	uint8_t skins;
	uint32_t j;

	out[n++] = sub;
	out[n++] = next_byte(in);
	out[n++] = next_byte(in);
	if ((sub & SUB_SKINS) == 0u) {
		return n;
	}
	skins = next_byte(in);
	out[n++] = skins;
	for (j = 0u; j < PART_OBJECTS; j++) {
		if ((skins & (1u << j)) != 0u) {
			out[n++] = next_byte(in);
		}
	}
	return n;
}

/* A part run from the classic bytes (with_count: an entity's, which begins with its part count); none for no
   bytes, and none for a run without a count whose part mask is empty. */
static void parts_of(const gs_bytes *b, bool with_count, kk_parts *out)
{
	bytes_in in;
	uint32_t n = 0u;
	uint8_t mask;
	uint32_t i;

	in.b = b;
	in.at = 0u;
	out->len = 0u;
	if (b->len == 0u || b->len > GS_BYTES_CAP) {
		return;
	}
	if (with_count) {
		out->data[n++] = (uint8_t)(1u + next_byte(&in) % PARTS);
	}
	mask = next_byte(&in);
	if (!with_count && mask == 0u) {
		return;
	}
	out->data[n++] = mask;
	for (i = 0u; i < PARTS; i++) {
		if ((mask & (1u << i)) != 0u) {
			n += part_put(&in, out->data + n);
		}
	}
	out->len = n;
}

/* A light run from the classic bytes: none for no bytes, else one to three light indexes, each sent as one more in
   ten bits, little-endian. */
static void lighting_of(const gs_bytes *b, kk_lighting *out)
{
	bytes_in in;
	uint32_t bits = 0u;
	uint32_t lights;
	uint32_t i;

	in.b = b;
	in.at = 0u;
	out->len = 0u;
	if (b->len == 0u || b->len > GS_BYTES_CAP) {
		return;
	}
	lights = 1u + next_byte(&in) % LIGHTS_MAX;
	for (i = 0u; i < lights; i++) {
		bits |= (1u + next_byte(&in) % LIGHT_INDEXES) << (i * LIGHT_BITS);
	}
	for (i = 0u; i < KK_LIGHTING_MAX; i++) {
		out->data[i] = (uint8_t)(bits >> (i * 8u));
	}
	out->len = KK_LIGHTING_MAX;
}

void kk_entity_of(const gs_entity *s, kk_entity *out)
{
	memset(out, 0, sizeof *out);
	out->s = *s;
	parts_of(&s->parts, true, &out->parts);
	lighting_of(&s->lighting, &out->lighting);
}

void kk_player_of(const gs_player *p, kk_player *out)
{
	memset(out, 0, sizeof *out);
	out->p = *p;
	parts_of(&p->parts, false, &out->parts);
}
