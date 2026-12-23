/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The classic-level profile and world of kpnp_test_classic.h. Not part of the library. */

#include "kpnp_test_classic.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kpnp_test_count.h"

/* ---- the profile (14.3, 16) ---- */

enum { F_INT = 0, F_F32 = 1, F_BYTES = 2 };                       /* 7.3 forms */
enum { E_UINT = 0, E_SINT = 1, E_DELTA = 2, E_ANGLE = 3, E_INDEX = 4, E_ENTITY = 5 }; /* 7.3, form 0 */
enum { EXACT = KPNP_FIELD_EXACT };

/* A member of a row, one element of a member array, and a BYTES member. */
#define ONE(row, name, form, enc, param, flags, ct, sc, m) \
	{name, form, enc, param, flags, ct, sc, offsetof(row, m), 0u}
#define AT(row, name, form, enc, param, flags, ct, sc, m, i, T) \
	{name, form, enc, param, flags, ct, sc, offsetof(row, m) + (i) * sizeof(T), 0u}
#define BYTES(row, name, m) \
	{name, F_BYTES, 0u, GS_BYTES_CAP, 0u, KPNP_CT_BYTES, 0u, offsetof(row, m), GS_BYTES_CAP}

/* 14.3: origins at divisor 8, entity angles of 8 bits; 16: the recommended order. */
#define E_POS(name, i) AT(gs_entity, name, F_INT, E_DELTA, 8u, 0u, KPNP_CT_F32, 0u, origin, i, float)
#define E_OLD(name, i) AT(gs_entity, name, F_INT, E_DELTA, 8u, 0u, KPNP_CT_F32, 0u, old_origin, i, float)
#define E_ANG(name, i) AT(gs_entity, name, F_INT, E_ANGLE, 8u, 0u, KPNP_CT_F32_DEG, 0u, angles, i, float)
#define E_I32(name, enc, param, m) ONE(gs_entity, name, F_INT, enc, param, 0u, KPNP_CT_I32, 0u, m)
#define E_U32(name, m) ONE(gs_entity, name, F_INT, E_UINT, 0u, 0u, KPNP_CT_U32, 0u, m)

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
	BYTES(gs_entity, "lighting", lighting),
	E_ANG("angles.x", 0u),
	E_I32("event", E_SINT, 0u, event),
	E_I32("modelindex", E_INDEX, KC_TABLE_MODELS, modelindex),
	BYTES(gs_entity, "parts", parts),
	E_I32("solid", E_SINT, 0u, solid),
	E_U32("renderfx", renderfx),
	E_I32("skinnum", E_SINT, 0u, skinnum),
	E_I32("sound", E_INDEX, KC_TABLE_SOUNDS, sound),
	ONE(gs_entity, "scale", F_F32, 0u, 0u, 0u, KPNP_CT_F32, 0u, scale),
};

/* 14.3: the movement fields exact at divisor 8 and 16 bits, held at those steps; view angles of 16 bits; divisor
   4 for the view offset's x and y, the kick angles, the gun angles and offset; 8192 for the view offset's z; 255
   for the blend; 1 for the field of view. */
#define P_PM(name, m, i, enc) AT(gs_player, name, F_INT, enc, 8u, EXACT, KPNP_CT_I16, 8u, m, i, int16_t)
#define P_DA(name, i) AT(gs_player, name, F_INT, E_ANGLE, 16u, EXACT, KPNP_CT_I16, 16u, pm_delta_angles, i, int16_t)
#define P_VA(name, i) AT(gs_player, name, F_INT, E_ANGLE, 16u, 0u, KPNP_CT_F32_DEG, 0u, viewangles, i, float)
#define P_R(name, m, i, d) AT(gs_player, name, F_INT, E_SINT, d, 0u, KPNP_CT_F32, 0u, m, i, float)
#define P_BL(name, i) AT(gs_player, name, F_INT, E_UINT, 255u, 0u, KPNP_CT_F32, 0u, blend, i, float)
#define P_ST(name, i) AT(gs_player, name, F_INT, E_SINT, 0u, 0u, KPNP_CT_I16, 0u, stats, i, int16_t)
#define P_U8X(name, m) ONE(gs_player, name, F_INT, E_UINT, 0u, EXACT, KPNP_CT_U8, 0u, m)

static const kc_field player_fields[] = {
	ONE(gs_player, "gunframe", F_INT, E_SINT, 0u, 0u, KPNP_CT_I32, 0u, gunframe),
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
	BYTES(gs_player, "parts", parts),
	P_BL("blend.g", 1u),
	P_BL("blend.b", 2u),
	P_ST("stats.11", 11u),
	P_U8X("pm.flags", pm_flags),
	ONE(gs_player, "rdflags", F_INT, E_UINT, 0u, 0u, KPNP_CT_U32, 0u, rdflags),
	P_ST("stats.17", 17u),
	ONE(gs_player, "gunindex", F_INT, E_INDEX, KC_TABLE_MODELS, 0u, KPNP_CT_I32, 0u, gunindex),
	P_ST("stats.2", 2u),
	P_ST("stats.1", 1u),
	P_ST("stats.12", 12u),
	P_R("fov", fov, 0u, 1u),
	ONE(gs_player, "pm.gravity", F_INT, E_SINT, 0u, EXACT, KPNP_CT_I16, 0u, pm_gravity),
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
	/* 16: "and then the remaining fields in any order" */
	P_DA("pm.delta_angles.x", 0u),
	P_DA("pm.delta_angles.z", 2u),
	P_U8X("pm.time", pm_time),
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

/* 16: the sound event; origins at divisor 8, the volume at 1/255 and the attenuation at 1/64 as protocol 32 sends
   them, the offset at a step of 1/64000 of a second, which holds both thousandths and sixty-fourths. Signed encodings, because the registered default of 1 is added to
   the value sent (7.4). */
#define S_R(name, m, d) ONE(gs_sound, name, F_INT, E_SINT, d, 0u, KPNP_CT_F32, 0u, m)

static const kc_field sound_fields[] = {
	ONE(gs_sound, "entity", F_INT, E_ENTITY, 0u, 0u, KPNP_CT_U32, 0u, entity),
	ONE(gs_sound, "index", F_INT, E_INDEX, KC_TABLE_SOUNDS, 0u, KPNP_CT_U32, 0u, index),
	ONE(gs_sound, "channel", F_INT, E_UINT, 0u, 0u, KPNP_CT_U8, 0u, channel),
	ONE(gs_sound, "flags", F_INT, E_UINT, 0u, 0u, KPNP_CT_U8, 0u, flags),
	AT(gs_sound, "origin.x", F_INT, E_SINT, 8u, 0u, KPNP_CT_F32, 0u, origin, 0u, float),
	AT(gs_sound, "origin.y", F_INT, E_SINT, 8u, 0u, KPNP_CT_F32, 0u, origin, 1u, float),
	AT(gs_sound, "origin.z", F_INT, E_SINT, 8u, 0u, KPNP_CT_F32, 0u, origin, 2u, float),
	S_R("volume", volume, 255u),
	S_R("attenuation", attenuation, 64u),
	S_R("offset", offset, 64000u),
};

/* 7.4, 14.3: every field of an input class is exact; the angles of 16 bits held at 16 bits. */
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
	const char *name;
	uint64_t kind;
	size_t row_size;
	const kc_field *fields;
	size_t count;
} class_src;

static const class_src classes[KC_CLASSES] = {
	{"kp.entity", KPNP_KIND_ENTITY, sizeof(gs_entity), entity_fields, COUNT_OF(entity_fields)},
	{"kp.player", KPNP_KIND_PLAYER, sizeof(gs_player), player_fields, COUNT_OF(player_fields)},
	{"kp.sound", KPNP_KIND_EVENT, sizeof(gs_sound), sound_fields, COUNT_OF(sound_fields)},
	{"kp.usercmd", KPNP_KIND_INPUT, sizeof(gs_usercmd), usercmd_fields, COUNT_OF(usercmd_fields)},
};

/* 16: one table for each range of configuration strings. The entries are the sizes of the ranges of the original
   game; the lengths are the fixture's choice (a path of 63 bytes; the level's own strings, the status bar among
   them, longer). */
typedef struct table_src {
	uint32_t number;
	const char *name;
	uint64_t entries;
	uint64_t length;
} table_src;

static const table_src tables[KC_TABLES] = {
	{KC_TABLE_MODELS, "kp.models", 256u, 63u},
	{KC_TABLE_SOUNDS, "kp.sounds", 384u, 63u},
	{3u, "kp.level", 32u, 2047u},
	{4u, "kp.images", 256u, 63u},
	{5u, "kp.modelskins", 256u, 63u},
	{6u, "kp.lightstyles", 256u, 63u},
	{7u, "kp.items", 256u, 63u},
	{8u, "kp.playerskins", 256u, 63u},
	{9u, "kp.lightflares", 128u, 63u},
	{10u, "kp.juniors", 512u, 63u},
	{11u, "kp.general", 512u, 63u},
};

const kc_field *kc_fields(size_t k, size_t *count)
{
	if (k >= KC_CLASSES) {
		*count = 0u;
		return NULL;
	}
	*count = classes[k].count;
	return classes[k].fields;
}

/* The public interface has no checked kpnp_name from a C string, so the fixture fills one; a name longer than a
   name can be is left empty rather than cut, and the codec refuses the declaration. */
static void name_set(kpnp_name *n, const char *s)
{
	size_t len = strlen(s);

	memset(n, 0, sizeof *n);
	if (len > KPNP_NAME_MAX) {
		return;
	}
	memcpy(n->text, s, len);
	n->len = (uint8_t)len;
}

/* The member type of the reference model for a KPNP_CT_* value. */
static kref_ctype ref_ctype(uint32_t ct)
{
	static const kref_ctype map[] = {
		[KPNP_CT_I8] = KREF_CT_I8,   [KPNP_CT_U8] = KREF_CT_U8,   [KPNP_CT_I16] = KREF_CT_I16,
		[KPNP_CT_U16] = KREF_CT_U16, [KPNP_CT_I32] = KREF_CT_I32, [KPNP_CT_U32] = KREF_CT_U32,
		[KPNP_CT_I64] = KREF_CT_I64, [KPNP_CT_U64] = KREF_CT_U64, [KPNP_CT_F32] = KREF_CT_F32,
		[KPNP_CT_F32_DEG] = KREF_CT_F32_DEG, [KPNP_CT_BYTES] = KREF_CT_BYTES,
	};

	return ct < COUNT_OF(map) && map[ct] != 0 ? map[ct] : KREF_CT_BYTES;
}

/* Field i of class k in every shape. */
static void field_init(kc_profile *p, size_t k, size_t i)
{
	const kc_field *f = &classes[k].fields[i];
	kpnp_field_bind *b = &p->bind[k][i];
	kpnp_field_desc *d = &p->desc[k][i];
	kpnp_fielddef *fd = &p->fdef[k][i];
	kref_field *rf = &p->ref[k].field[i];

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
	d->flags = f->flags;
	d->bind = b;
	fd->size = sizeof *fd;
	fd->form = f->form;
	fd->enc = f->enc;
	fd->param = f->param;
	fd->flags = f->flags;
	name_set(&fd->name, f->name);
	(void)snprintf(rf->name, sizeof rf->name, "%s", f->name);
	rf->form = f->form;
	rf->enc = f->enc;
	rf->param = f->param;
	rf->flags = f->flags;
	p->member[k][i].ctype = ref_ctype(f->ctype);
	p->member[k][i].scale = f->scale;
	p->member[k][i].offset = f->offset;
}

static void class_init(kc_profile *p, size_t k)
{
	const class_src *c = &classes[k];
	size_t i;

	for (i = 0u; i < c->count; i++) {
		field_init(p, k, i);
	}
	p->cls[k].size = sizeof p->cls[k];
	p->cls[k].id = kpnp_class_id_of((uint32_t)k + 1u);
	p->cls[k].kind = c->kind;
	p->cls[k].name = c->name;
	p->cls[k].row_size = c->row_size;
	p->cls[k].fields = p->desc[k];
	p->cls[k].field_count = c->count;
	p->cbind[k].size = sizeof p->cbind[k];
	p->cbind[k].kind = c->kind;
	p->cbind[k].class_name = c->name;
	p->cbind[k].row_size = c->row_size;
	p->cbind[k].fields = p->bind[k];
	p->cbind[k].field_count = c->count;
	p->def[k].size = sizeof p->def[k];
	p->def[k].id = p->cls[k].id;
	p->def[k].kind = c->kind;
	p->def[k].fields = p->fdef[k];
	p->def[k].field_count = c->count;
	name_set(&p->def[k].name, c->name);
	p->ref[k].number = (uint32_t)k + 1u;
	p->ref[k].field_count = (uint32_t)c->count;
	p->ref[k].kind = c->kind;
	(void)snprintf(p->ref[k].name, sizeof p->ref[k].name, "%s", c->name);
}

static kpnp_result table_of(void *user, kpnp_table_id id, kpnp_tabledef *out)
{
	const kc_profile *p = user;
	size_t i;

	for (i = 0u; i < KC_TABLES; i++) {
		if (p->tdef[i].id.v == id.v) {
			uint32_t size = out->size;

			*out = p->tdef[i];
			out->size = size;
			return KPNP_OK;
		}
	}
	return KPNP_EMPTY;
}

static void tables_init(kc_profile *p)
{
	size_t i;

	for (i = 0u; i < KC_TABLES; i++) {
		p->table[i].size = sizeof p->table[i];
		p->table[i].id = kpnp_table_id_of(tables[i].number);
		p->table[i].entries = tables[i].entries;
		p->table[i].length = tables[i].length;
		p->table[i].name = tables[i].name;
		p->tdef[i].size = sizeof p->tdef[i];
		p->tdef[i].id = p->table[i].id;
		p->tdef[i].entries = tables[i].entries;
		p->tdef[i].length = tables[i].length;
		name_set(&p->tdef[i].name, tables[i].name);
	}
	p->env.size = sizeof p->env;
	p->env.user = p;
	p->env.table_of = table_of;
}

void kc_profile_init(kc_profile *p)
{
	size_t k;

	memset(p, 0, sizeof *p);
	for (k = 0u; k < KC_CLASSES; k++) {
		class_init(p, k);
	}
	tables_init(p);
	/* 14.3: "kp.pmove" with an empty move_id; 7.1: an open level */
	p->level.size = sizeof p->level;
	p->level.flags = KPNP_LEVEL_OPEN;
	p->level.tick_len = kpnp_dur_of(100000u);
	p->level.game = "main";
	p->level.map = "kpdm1";
	p->level.title = "Classic level";
	p->level.movement = "kp.pmove";
}

kpnp_result kc_server_level(const kc_profile *p, kpnp_server *s)
{
	kpnp_result r = kpnp_server_level_begin(s, &p->level);

	if (r == KPNP_OK) {
		r = kpnp_server_tables(s, p->table, KC_TABLES);
	}
	if (r == KPNP_OK) {
		r = kpnp_server_classes(s, p->cls, KC_CLASSES);
	}
	return r;
}

kpnp_result kc_client_bind(const kc_profile *p, kpnp_client *c)
{
	return kpnp_client_bind(c, p->cbind, KC_CLASSES);
}

kref_result kc_ref_level(const kc_profile *p, kref_model *m, uint64_t serial)
{
	kref_result r = KREF_OK;
	size_t i;

	kref_level(m, serial);
	for (i = 0u; i < KC_TABLES && r == KREF_OK; i++) {
		r = kref_table_add(m, tables[i].number, tables[i].name, tables[i].entries, tables[i].length);
	}
	for (i = 0u; i < KC_CLASSES && r == KREF_OK; i++) {
		r = kref_class_add(m, &p->ref[i]);
	}
	return r;
}

/* ---- the world ---- */

/* A draw from 0 to n - 1 (n at least 1). One draw a statement: the order in which C evaluates two is unspecified,
   and compilers differ. */
static uint32_t draw(kc_world *w, uint32_t n)
{
	return (uint32_t)(kpnp_test_rand_next(&w->rng) % n);
}

static bool chance(kc_world *w, uint32_t percent)
{
	return draw(w, 100u) < percent;
}

/* A value on a step of 1/8 from -lim to lim units. */
static float eighths(kc_world *w, uint32_t lim)
{
	return (float)((int32_t)draw(w, 16u * lim + 1u) - (int32_t)(8u * lim)) / 8.0f;
}

/* An angle of 8 bits, in degrees. */
static float angle8(kc_world *w)
{
	return (float)draw(w, 256u) * (360.0f / 256.0f);
}

static void bytes_fill(kc_world *w, uint8_t *p, uint8_t *len)
{
	uint8_t n = (uint8_t)draw(w, GS_BYTES_CAP + 1u);
	uint8_t i;

	for (i = 0u; i < n; i++) {
		p[i] = (uint8_t)draw(w, 256u);
	}
	*len = n;
}

static void entity_birth(kc_world *w, uint32_t e)
{
	kc_estate *s = &w->ent[e].s;
	unsigned i;

	memset(&w->ent[e], 0, sizeof w->ent[e]);
	w->ent[e].inuse = 1;
	w->ent[e].area = (int32_t)draw(w, 64u);
	for (i = 0u; i < 3u; i++) {
		s->origin[i] = eighths(w, 2048u);
		s->old_origin[i] = s->origin[i];
		s->angles[i] = angle8(w);
	}
	s->scale = 1.0f;
	s->modelindex = (int32_t)(1u + draw(w, 255u));
	s->frame = (int32_t)draw(w, 200u);
	s->skinnum = (int32_t)draw(w, 8u);
	s->solid = (int32_t)draw(w, 32u);
	s->sound = chance(w, 20u) ? (int32_t)(1u + draw(w, 383u)) : 0;
	s->effects = chance(w, 30u) ? (uint32_t)1u << draw(w, 32u) : 0u;
	s->renderfx = chance(w, 30u) ? (uint32_t)1u << draw(w, 32u) : 0u;
	s->renderfx2 = chance(w, 10u) ? (uint32_t)1u << draw(w, 32u) : 0u;
	bytes_fill(w, s->parts, &s->parts_len);
	if (chance(w, 50u)) {
		bytes_fill(w, s->lighting, &s->lighting_len);
	}
}

/* A move of up to two units on each axis, kept within 4000 units. */
static void entity_move(kc_world *w, kc_estate *s)
{
	unsigned i;

	for (i = 0u; i < 3u; i++) {
		float next = s->origin[i] + eighths(w, 2u);

		if (next > -4000.0f && next < 4000.0f) {
			s->origin[i] = next;
		}
	}
	w->counts.moves++;
}

/* One entity's tick: it moves, turns, animates, and now and then fires an event or changes its bytes. */
static void entity_think(kc_world *w, kc_estate *s)
{
	memcpy(s->old_origin, s->origin, sizeof s->origin);
	s->event = 0;
	if (chance(w, 60u)) {
		entity_move(w, s);
	}
	if (chance(w, 30u)) {
		s->angles[1] = angle8(w);
	}
	if (chance(w, 70u)) {
		s->frame = (s->frame + 1) % 200;
	}
	if (chance(w, 5u)) {
		s->event = (int32_t)(1u + draw(w, 12u));
		w->counts.events++;
	}
	if (chance(w, 3u)) {
		bytes_fill(w, s->parts, &s->parts_len);
		bytes_fill(w, s->lighting, &s->lighting_len);
		w->counts.bytes_changes++;
	}
}

static uint32_t in_use(const kc_world *w)
{
	uint32_t e;
	uint32_t n = 0u;

	for (e = 1u; e < w->cfg.edicts; e++) {
		n += w->ent[e].inuse != 0 ? 1u : 0u;
	}
	return n;
}

/* Births and removals keep the world near its configured size; players are never removed. */
static void world_population(kc_world *w)
{
	uint32_t n = in_use(w);
	uint32_t tries;

	for (tries = 0u; tries < 4u; tries++) {
		uint32_t e = w->cfg.clients + 1u + draw(w, w->cfg.edicts - w->cfg.clients - 1u);
		bool want_more = n < w->cfg.present;

		if (w->ent[e].inuse == 0 && (want_more || chance(w, 10u))) {
			entity_birth(w, e);
			w->counts.births++;
			n++;
		} else if (w->ent[e].inuse != 0 && (!want_more || chance(w, 10u))) {
			w->ent[e].inuse = 0;
			w->counts.removals++;
			n--;
		}
	}
}

/* A value on the step of 1/4. */
static float quarters(kc_world *w, uint32_t lim)
{
	return (float)((int32_t)draw(w, 8u * lim + 1u) - (int32_t)(4u * lim)) / 4.0f;
}

/* An angle of 16 bits, in degrees. */
static float angle16(kc_world *w)
{
	return (float)draw(w, 65536u) * (360.0f / 65536.0f);
}

static int16_t small16(kc_world *w, uint32_t lim)
{
	return (int16_t)((int32_t)draw(w, 2u * lim + 1u) - (int32_t)lim);
}

/* Client i's player: the movement state, the view, and now and then the stats and the bytes. */
static void player_think(kc_world *w, uint32_t i)
{
	gs_player *p = &w->player[i];
	const kc_estate *s = &w->ent[kc_player_entity(i)].s;
	uint32_t whole;
	unsigned k;

	for (k = 0u; k < 3u; k++) {
		p->pm_origin[k] = (int16_t)(s->origin[k] * 8.0f);
		p->pm_velocity[k] = small16(w, 3200u);
		p->kick_angles[k] = quarters(w, 8u);
	}
	p->pm_flags = (uint8_t)draw(w, 256u);
	p->pm_time = (uint8_t)draw(w, 256u);
	p->pm_delta_angles[1] = small16(w, 32767u);
	p->viewangles[0] = angle16(w);
	p->viewangles[1] = angle16(w);
	whole = draw(w, 32u);
	p->viewoffset[2] = (float)whole + (float)draw(w, 8192u) / 8192.0f;
	p->blend[3] = (float)draw(w, 2u);
	p->gunframe = (p->gunframe + 1) % 40;
	if (chance(w, 10u)) {
		uint32_t at = draw(w, 32u);

		p->stats[at] = small16(w, 999u);
	}
	if (chance(w, 3u)) {
		uint8_t len;

		bytes_fill(w, p->parts.data, &len);
		p->parts.len = len;
	}
	w->input[i]++;
}

static void player_birth(kc_world *w, uint32_t i)
{
	gs_player *p = &w->player[i];

	memset(p, 0, sizeof *p);
	p->pm_type = 0u;
	p->pm_gravity = 800;
	p->fov = 90.0f;
	p->gunindex = (int32_t)(1u + draw(w, 255u));
	p->viewoffset[2] = 22.0f;
	entity_birth(w, kc_player_entity(i));
	w->ent[kc_player_entity(i)].s.modelindex = 255;
}

/* The game's state into the rows the library reads: the staging copy a BYTES binding makes necessary. */
static void stage_entity(kc_world *w, uint32_t e)
{
	const kc_estate *s = &w->ent[e].s;
	gs_entity *g = &w->stage[e].s;

	memset(&w->stage[e], 0, sizeof w->stage[e]);
	w->class_of[e] = kpnp_class_id_of(w->ent[e].inuse != 0 ? (uint32_t)(KC_ENTITY + 1) : 0u);
	if (w->ent[e].inuse == 0) {
		return;
	}
	memcpy(g->origin, s->origin, sizeof g->origin);
	memcpy(g->old_origin, s->old_origin, sizeof g->old_origin);
	memcpy(g->angles, s->angles, sizeof g->angles);
	g->scale = s->scale;
	g->modelindex = s->modelindex;
	g->frame = s->frame;
	g->skinnum = s->skinnum;
	g->solid = s->solid;
	g->sound = s->sound;
	g->event = s->event;
	g->effects = s->effects;
	g->renderfx = s->renderfx;
	g->renderfx2 = s->renderfx2;
	g->parts.len = s->parts_len;
	memcpy(g->parts.data, s->parts, s->parts_len);
	g->lighting.len = s->lighting_len;
	memcpy(g->lighting.data, s->lighting, s->lighting_len);
}

/* Client i sees a window of the entities in use, from a place that moves with the client and the tick, in rising
   order: the window's wrapped end, which holds the lowest numbers, then its start. */
static void client_sees(kc_world *w, uint32_t i)
{
	uint32_t use[KC_MAX_EDICTS];
	uint32_t n = 0u;
	uint32_t e;
	uint32_t first;
	uint32_t take;
	uint32_t at;
	size_t k = 0u;

	for (e = 1u; e < w->cfg.edicts; e++) {
		if (w->ent[e].inuse != 0) {
			use[n++] = e;
		}
	}
	take = w->cfg.visible < n ? w->cfg.visible : n;
	first = n > 0u ? (uint32_t)((i * 13u + w->tick) % n) : 0u;
	for (at = 0u; first + take > n && at < first + take - n; at++) {
		w->visible[i][k++] = kpnp_entity_of(use[at]);
	}
	for (at = first; at < n && at < first + take; at++) {
		w->visible[i][k++] = kpnp_entity_of(use[at]);
	}
	w->visible_count[i] = k;
	if (chance(w, 5u)) {
		uint32_t byte = draw(w, KC_VIS_BYTES);

		w->vis[i][byte] = (uint8_t)draw(w, 256u);
	}
}

static void world_stage(kc_world *w)
{
	uint32_t e;
	uint32_t i;

	for (e = 0u; e < w->cfg.edicts; e++) {
		stage_entity(w, e);
	}
	for (i = 0u; i < w->cfg.clients; i++) {
		client_sees(w, i);
	}
}

bool kc_scene_entry(const kc_world *w, uint32_t k, kpnp_table_id *t, kpnp_table_ix *ix, uint8_t *value, size_t cap,
	size_t *len)
{
	(void)w;
	(void)k;
	(void)t;
	(void)ix;
	(void)value;
	(void)cap;
	(void)len;
	return false;
}

kc_world *kc_world_create(const kc_world_config *cfg)
{
	kc_world *w;
	uint32_t i;

	if (cfg->clients < 1u || cfg->clients > KC_MAX_CLIENTS || cfg->edicts > KC_MAX_EDICTS ||
	    cfg->edicts < cfg->clients + 2u || cfg->scene.kind != KC_SCENE_STRESS) {
		return NULL;
	}
	w = calloc(1u, sizeof *w);
	if (w == NULL) {
		return NULL;
	}
	w->cfg = *cfg;
	w->rng = kpnp_test_rand_seed(cfg->seed);
	for (i = 0u; i < cfg->clients; i++) {
		player_birth(w, i);
		memset(w->vis[i], 0xFF, KC_VIS_BYTES);
	}
	while (in_use(w) < cfg->present && in_use(w) < cfg->edicts - 1u) {
		world_population(w);
	}
	w->counts.births = 0u;
	world_stage(w);
	return w;
}

void kc_world_destroy(kc_world *w)
{
	free(w);
}

void kc_world_step(kc_world *w)
{
	uint32_t e;
	uint32_t i;

	w->tick++;
	for (e = 1u; e < w->cfg.edicts; e++) {
		if (w->ent[e].inuse != 0) {
			entity_think(w, &w->ent[e].s);
		}
	}
	world_population(w);
	for (i = 0u; i < w->cfg.clients; i++) {
		player_think(w, i);
	}
	world_stage(w);
}

uint32_t kc_player_entity(uint32_t i)
{
	return i + 1u;
}

void kc_world_rows(const kc_world *w, kpnp_rows *out)
{
	memset(out, 0, sizeof *out);
	out->size = sizeof *out;
	out->base = &w->stage[0].s;
	out->stride = sizeof(gs_edict);
	out->class_of = w->class_of;
	out->count = w->cfg.edicts;
}

void kc_world_view(const kc_world *w, uint32_t i, kpnp_view *out)
{
	memset(out, 0, sizeof *out);
	out->size = sizeof *out;
	out->player_class = kpnp_class_id_of((uint32_t)(KC_PLAYER + 1));
	out->input_applied.v = w->input[i];
	out->player_row = &w->player[i];
	out->vis.p = w->vis[i];
	out->vis.n = KC_VIS_BYTES;
	out->visible = w->visible[i];
	out->visible_count = w->visible_count[i];
}

kref_result kc_world_wire(const kc_world *w, const kc_profile *p, kref_map *out)
{
	uint32_t e;
	kref_result r = KREF_OK;

	kref_map_clear(out);
	out->tick = w->tick;
	for (e = 1u; e < w->cfg.edicts && r == KREF_OK; e++) {
		if (w->class_of[e].v != 0u) {
			r = kref_map_set_row(out, e, &p->ref[KC_ENTITY], p->member[KC_ENTITY], &w->stage[e].s);
		}
	}
	return r;
}

kref_result kc_client_wire(const kc_world *w, const kc_profile *p, uint32_t i, kref_map *out)
{
	kref_bytes vis;
	size_t k;
	kref_result r;

	kref_map_clear(out);
	out->tick = w->tick;
	out->input = w->input[i];
	r = kref_map_set_row(out, 0u, &p->ref[KC_PLAYER], p->member[KC_PLAYER], &w->player[i]);
	for (k = 0u; k < w->visible_count[i] && r == KREF_OK; k++) {
		uint32_t e = w->visible[i][k].v;

		r = kref_map_set_row(out, e, &p->ref[KC_ENTITY], p->member[KC_ENTITY], &w->stage[e].s);
	}
	vis.p = w->vis[i];
	vis.n = KC_VIS_BYTES;
	return r == KREF_OK ? kref_map_set_vis(out, vis) : r;
}
