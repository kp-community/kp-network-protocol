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
	{3u, "kp.level", 32u, KC_ENTRY_MAX},
	{KC_TABLE_IMAGES, "kp.images", 256u, 63u},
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

/* The flags field f of class k is declared with: its own, and KPNP_FIELD_FRESH on the entity class's old origin
   with KC_OPT_FRESH_OLD_ORIGIN. */
static uint64_t field_flags(size_t k, const kc_field *f, uint32_t opts)
{
	bool fresh = (opts & KC_OPT_FRESH_OLD_ORIGIN) != 0u && k == KC_ENTITY &&
	             strncmp(f->name, "old_origin.", 11u) == 0;

	return f->flags | (fresh ? (uint64_t)KPNP_FIELD_FRESH : 0u);
}

/* Field i of class k in every shape. */
static void field_init(kc_profile *p, size_t k, size_t i, uint32_t opts)
{
	const kc_field *f = &classes[k].fields[i];
	uint64_t flags = field_flags(k, f, opts);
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
	d->flags = flags;
	d->bind = b;
	fd->size = sizeof *fd;
	fd->form = f->form;
	fd->enc = f->enc;
	fd->param = f->param;
	fd->flags = flags;
	name_set(&fd->name, f->name);
	(void)snprintf(rf->name, sizeof rf->name, "%s", f->name);
	rf->form = f->form;
	rf->enc = f->enc;
	rf->param = f->param;
	rf->flags = flags;
	p->member[k][i].ctype = ref_ctype(f->ctype);
	p->member[k][i].scale = f->scale;
	p->member[k][i].offset = f->offset;
}

static void class_init(kc_profile *p, size_t k, uint32_t opts)
{
	const class_src *c = &classes[k];
	size_t i;

	for (i = 0u; i < c->count; i++) {
		field_init(p, k, i, opts);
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
	kc_profile_init_opts(p, 0u);
}

void kc_profile_init_opts(kc_profile *p, uint32_t opts)
{
	size_t k;

	memset(p, 0, sizeof *p);
	for (k = 0u; k < KC_CLASSES; k++) {
		class_init(p, k, opts);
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

/* ---- the play world (kc_scene) ----
   Most entities stand. A mover walks one of 32 directions (11.25 degrees apart) a tenth of a second a step, turns
   to a neighbouring direction now and then, and turns back at the edge of the world. A player who moves turns by
   small steps and walks where it faces. Each client sees what lies within the scene's radius of its player, and
   the areas it sees are the cells of an 8 by 8 grid that the radius reaches. Every position is a whole number of
   eighths of a unit, every sum of positions is made on integers, and the draws are one to a statement, so the
   world is the same on every compiler. */

#define PLAY_HALF 16384 /* the world is 2048 units each way from the middle, in eighths of a unit */
#define PLAY_TICKS 10u  /* a step is a tenth of a second */
#define PLAY_CROWD 4096 /* a crowd starts within 512 units of the middle, in eighths */
#define PLAY_DIRS 32u
#define PLAY_CELL 4096  /* the grid cell: 512 units, in eighths */
#define PLAY_REACH 2896 /* from a cell's middle to its corner: 362 units, in eighths */
#define PLAY_ANIMATE_EVERY 40 /* an animated entity flashes an effect once in this many frames */
#define PLAY_FRAMES 200        /* an animated entity's frames, in a cycle */
#define PLAY_TURN_PM 300u      /* the per mille chance a mover turns to a neighbouring direction at a tick */
#define PLAY_MODELS 32u        /* the models a level's entities take, from 1 */
#define PLAY_SKINS 4u
#define PLAY_SOUND_PM 200u     /* the per mille of entities born with a looping sound */
#define PLAY_GUN_FRAMES 40     /* a moving player's gun frames, in a cycle */
#define PLAY_STAT_PM 50u       /* the per mille chance one of a player's stats changes at a tick */
#define ENTRY_LEN_DEFAULT 16u /* a table entry's mean length when the scene gives none */

static const int16_t DIR_COS[PLAY_DIRS] = {1024, 1004, 946, 851, 724, 568, 391, 199, 0, -199, -391, -568, -724, -851,
	-946, -1004, -1024, -1004, -946, -851, -724, -568, -391, -199, 0, 199, 391, 568, 724, 851, 946, 1004};
static const int16_t DIR_SIN[PLAY_DIRS] = {0, 199, 391, 568, 724, 851, 946, 1004, 1024, 1004, 946, 851, 724, 568, 391,
	199, 0, -199, -391, -568, -724, -851, -946, -1004, -1024, -1004, -946, -851, -724, -568, -391, -199};

static bool permille(kc_world *w, uint32_t pm)
{
	return draw(w, 1000u) < pm;
}

/* Axis k of the origin, in eighths of a unit (every origin of the play world is a whole number of them). */
static int32_t eighths_of(const kc_estate *s, unsigned k)
{
	return (int32_t)(s->origin[k] * 8.0f);
}

/* A step of speed units a second in direction dir: the move on x and y, in eighths. */
static void step_vector(uint32_t speed, uint32_t dir, int32_t d[2])
{
	int32_t step = (int32_t)(speed * 8u / PLAY_TICKS);

	d[0] = step * DIR_COS[dir] / 1024;
	d[1] = step * DIR_SIN[dir] / 1024;
}

/* The move d, unless it would leave the world: then nothing moves and the direction is turned back. */
static bool slide(kc_estate *s, const int32_t d[2], uint32_t *dir)
{
	int32_t next[2];
	unsigned k;

	for (k = 0u; k < 2u; k++) {
		next[k] = eighths_of(s, k) + d[k];
		if (next[k] < -PLAY_HALF || next[k] > PLAY_HALF) {
			*dir = (*dir + PLAY_DIRS / 2u) % PLAY_DIRS;
			return false;
		}
	}
	for (k = 0u; k < 2u; k++) {
		s->origin[k] = (float)next[k] / 8.0f;
	}
	return true;
}

/* A place for an entity: anywhere in the world, or within the crowd's disc at the middle. */
static void scene_place(kc_world *w, kc_estate *s, bool crowd)
{
	int32_t lim = crowd ? PLAY_CROWD : PLAY_HALF;
	int32_t x;
	int32_t y;
	unsigned tries = 0u;

	do {
		x = (int32_t)draw(w, 2u * (uint32_t)lim + 1u) - lim;
		y = (int32_t)draw(w, 2u * (uint32_t)lim + 1u) - lim;
		tries++;
	} while (crowd && tries < 16u && x * x + y * y > PLAY_CROWD * PLAY_CROWD);
	if (crowd && x * x + y * y > PLAY_CROWD * PLAY_CROWD) {
		x = 0;
		y = 0;
	}
	s->origin[0] = (float)x / 8.0f;
	s->origin[1] = (float)y / 8.0f;
	s->origin[2] = (float)((int32_t)draw(w, 513u) - 256) / 8.0f;
	memcpy(s->old_origin, s->origin, sizeof s->origin);
}

/* An entity as a level holds one: a model of a small set, a frame, a skin, upright (no pitch or roll), and none of the
   stress world's random bytes, effects or render flags; its place is the caller's. */
static void scene_plain(kc_world *w, uint32_t e)
{
	kc_estate *s = &w->ent[e].s;

	memset(&w->ent[e], 0, sizeof w->ent[e]);
	w->ent[e].inuse = 1;
	s->scale = 1.0f;
	s->modelindex = (int32_t)(1u + draw(w, PLAY_MODELS));
	s->frame = (int32_t)draw(w, (uint32_t)PLAY_FRAMES);
	s->skinnum = (int32_t)draw(w, PLAY_SKINS);
	s->solid = (int32_t)draw(w, 32u);
	s->sound = permille(w, PLAY_SOUND_PM) ? (int32_t)(1u + draw(w, 383u)) : 0;
	s->angles[1] = angle8(w);
}

static void scene_birth(kc_world *w, uint32_t e, bool crowd)
{
	const kc_scene *sc = &w->cfg.scene;

	scene_plain(w, e);
	w->mover[e] = permille(w, sc->movers_pm) ? 1u : 0u;
	w->animated[e] = (w->mover[e] != 0u || permille(w, sc->animated_pm)) ? 1u : 0u;
	w->heading[e] = (uint8_t)draw(w, PLAY_DIRS);
	scene_place(w, &w->ent[e].s, crowd && w->mover[e] != 0u);
	if (w->mover[e] != 0u) {
		w->ent[e].s.angles[1] = (float)w->heading[e] * 11.25f;
	}
}

/* Client i's player as the game keeps it: the entity's angles and the player row follow the place and the yaw; d is
   the move of the tick, on x and y, in eighths. */
static void scene_player_sync(kc_world *w, uint32_t i, const int32_t d[2])
{
	gs_player *p = &w->player[i];
	kc_estate *s = &w->ent[kc_player_entity(i)].s;
	unsigned k;

	for (k = 0u; k < 3u; k++) {
		p->pm_origin[k] = (int16_t)(s->origin[k] * 8.0f);
	}
	p->pm_velocity[0] = (int16_t)(d[0] * (int32_t)PLAY_TICKS);
	p->pm_velocity[1] = (int16_t)(d[1] * (int32_t)PLAY_TICKS);
	p->viewangles[1] = (float)w->yaw[i] * (360.0f / 65536.0f);
	s->angles[1] = (float)(w->yaw[i] >> 8) * (360.0f / 256.0f);
}

static void scene_player_birth(kc_world *w, uint32_t i)
{
	static const int32_t still[2] = {0, 0};
	uint32_t e = kc_player_entity(i);
	gs_player *p = &w->player[i];

	memset(p, 0, sizeof *p);
	p->pm_gravity = 800;
	p->fov = 90.0f;
	p->gunindex = (int32_t)(1u + draw(w, 255u));
	p->viewoffset[2] = 22.0f;
	scene_plain(w, e);
	w->ent[e].s.modelindex = 255;
	w->mover[e] = permille(w, w->cfg.scene.players_moving_pm) ? 1u : 0u;
	w->yaw[i] = (uint16_t)draw(w, 65536u);
	scene_place(w, &w->ent[e].s, w->cfg.scene.crowd);
	scene_player_sync(w, i, still);
}

/* An event now and then, as the scene says. */
static void scene_event(kc_world *w, kc_estate *s)
{
	if (permille(w, w->cfg.scene.event_pm)) {
		s->event = (int32_t)(1u + draw(w, 12u));
		w->counts.events++;
	}
}

/* A player who moves turns by up to turn_deg and walks where it faces; one who does not changes nothing. */
static void scene_player_think(kc_world *w, uint32_t i)
{
	const kc_scene *sc = &w->cfg.scene;
	kc_estate *s = &w->ent[kc_player_entity(i)].s;
	int32_t d[2] = {0, 0};

	memcpy(s->old_origin, s->origin, sizeof s->origin);
	s->event = 0;
	if (w->mover[kc_player_entity(i)] != 0u) {
		int32_t turn = (int32_t)(sc->turn_deg * 65536u / 360u);
		uint32_t dir;

		w->yaw[i] = (uint16_t)((int32_t)w->yaw[i] + (int32_t)draw(w, 2u * (uint32_t)turn + 1u) - turn);
		dir = (uint32_t)w->yaw[i] >> 11;
		step_vector(sc->speed, dir, d);
		if (slide(s, d, &dir)) {
			w->counts.moves += d[0] != 0 || d[1] != 0 ? 1u : 0u;
		} else {
			w->yaw[i] = (uint16_t)(w->yaw[i] + 32768u);
			d[0] = 0;
			d[1] = 0;
		}
		w->player[i].gunframe = (w->player[i].gunframe + 1) % PLAY_GUN_FRAMES;
	}
	if (permille(w, PLAY_STAT_PM)) {
		uint32_t at = draw(w, 32u);

		w->player[i].stats[at] = (int16_t)draw(w, 200u);
	}
	scene_event(w, s);
	scene_player_sync(w, i, d);
	w->input[i]++;
}

/* One entity's tick: a mover walks (and sometimes turns), an animated one advances its frame. */
static void scene_entity_think(kc_world *w, uint32_t e)
{
	kc_estate *s = &w->ent[e].s;
	uint32_t dir = w->heading[e];
	int32_t d[2];

	memcpy(s->old_origin, s->origin, sizeof s->origin);
	s->event = 0;
	if (w->mover[e] != 0u) {
		bool slid;

		if (permille(w, PLAY_TURN_PM)) {
			dir = (dir + (draw(w, 2u) != 0u ? 1u : PLAY_DIRS - 1u)) % PLAY_DIRS;
		}
		step_vector(w->cfg.scene.speed, dir, d);
		slid = slide(s, d, &dir);
		w->counts.moves += slid && (d[0] != 0 || d[1] != 0) ? 1u : 0u;
		w->heading[e] = (uint8_t)dir;
		s->angles[1] = (float)dir * 11.25f;
	}
	if (w->animated[e] != 0u) {
		s->frame = (s->frame + 1) % PLAY_FRAMES;
		s->effects = s->frame % PLAY_ANIMATE_EVERY == 0 ? 4u : 0u;
	}
	scene_event(w, s);
}

/* The lowest entity number free for a birth, as an engine takes it; edicts when none is. */
static uint32_t lowest_free(const kc_world *w)
{
	uint32_t e = w->cfg.clients + 1u;

	while (e < w->cfg.edicts && w->ent[e].inuse != 0) {
		e++;
	}
	return e;
}

/* Births and removals: the scene's churn a second, spread over the ticks, keeping the world near its size. A birth
   takes the lowest free number; a removal is of an entity drawn at random. */
static void scene_churn(kc_world *w)
{
	uint32_t n = in_use(w);
	uint32_t ops;

	w->churn_acc += w->cfg.present * w->cfg.scene.churn_pm;
	ops = w->churn_acc / (1000u * PLAY_TICKS);
	w->churn_acc %= 1000u * PLAY_TICKS;
	for (; ops > 0u; ops--) {
		uint32_t e = lowest_free(w);
		unsigned tries;

		if (n < w->cfg.present && e < w->cfg.edicts) {
			scene_birth(w, e, false);
			w->counts.births++;
			n++;
			continue;
		}
		for (tries = 0u; n >= w->cfg.present && tries < 8u; tries++) {
			e = w->cfg.clients + 1u + draw(w, w->cfg.edicts - w->cfg.clients - 1u);
			if (w->ent[e].inuse != 0) {
				w->ent[e].inuse = 0;
				w->counts.removals++;
				n--;
				break;
			}
		}
	}
}

/* The next tick of a play world, without staging it. */
static void scene_think(kc_world *w)
{
	uint32_t e;
	uint32_t i;

	w->tick++;
	for (e = w->cfg.clients + 1u; e < w->cfg.edicts; e++) {
		if (w->ent[e].inuse != 0) {
			scene_entity_think(w, e);
		}
	}
	scene_churn(w);
	for (i = 0u; i < w->cfg.clients; i++) {
		scene_player_think(w, i);
	}
}

/* Whether b lies within r8 eighths of a. */
static bool within(const kc_estate *a, const kc_estate *b, int64_t r8)
{
	int64_t sum = 0;
	unsigned k;

	for (k = 0u; k < 3u; k++) {
		int64_t d = (int64_t)eighths_of(a, k) - (int64_t)eighths_of(b, k);

		sum += d * d;
	}
	return sum <= r8 * r8;
}

/* The grid cells the radius reaches from the player, as the client's area bits (all of them for radius 0). */
static void scene_areas(kc_world *w, uint32_t i, const kc_estate *me)
{
	int64_t reach = (int64_t)w->cfg.scene.radius * 8 + PLAY_REACH;
	uint32_t cell;

	_Static_assert(KC_VIS_BYTES == 8u, "the areas are an 8 by 8 grid, a byte a row");
	memset(w->vis[i], 0, KC_VIS_BYTES);
	for (cell = 0u; cell < 8u * KC_VIS_BYTES; cell++) {
		int64_t dx = (int64_t)(cell % 8u) * PLAY_CELL + PLAY_CELL / 2 - PLAY_HALF - eighths_of(me, 0);
		int64_t dy = (int64_t)(cell / 8u) * PLAY_CELL + PLAY_CELL / 2 - PLAY_HALF - eighths_of(me, 1);

		if (w->cfg.scene.radius == 0u || dx * dx + dy * dy <= reach * reach) {
			w->vis[i][cell / 8u] = (uint8_t)(w->vis[i][cell / 8u] | (1u << (cell % 8u)));
		}
	}
}

/* Client i sees the entities in use within the radius of its player (all of them for radius 0), at most "visible",
   in rising order, and the areas the radius reaches. */
static void scene_sees(kc_world *w, uint32_t i)
{
	const kc_estate *me = &w->ent[kc_player_entity(i)].s;
	int64_t r8 = (int64_t)w->cfg.scene.radius * 8;
	size_t k = 0u;
	uint32_t e;

	for (e = 1u; e < w->cfg.edicts && k < w->cfg.visible; e++) {
		if (w->ent[e].inuse != 0 && (r8 == 0 || within(me, &w->ent[e].s, r8))) {
			w->visible[i][k++] = kpnp_entity_of(e);
		}
	}
	w->visible_count[i] = k;
	scene_areas(w, i, me);
}

/* The players and the entities of a new play world. */
static void scene_populate(kc_world *w)
{
	uint32_t n = w->cfg.clients;
	uint32_t e;
	uint32_t i;

	for (i = 0u; i < w->cfg.clients; i++) {
		scene_player_birth(w, i);
	}
	for (e = w->cfg.clients + 1u; e < w->cfg.edicts && n < w->cfg.present; e++) {
		scene_birth(w, e, w->cfg.scene.crowd);
		n++;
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
		if (w->cfg.scene.kind == KC_SCENE_PLAY) {
			scene_sees(w, i);
		} else {
			client_sees(w, i);
		}
	}
}

/* A 64-bit mix of x (the finalizer of splitmix64): the table entries come from it, not from the world's draws. */
static uint64_t mix(uint64_t x)
{
	x = (x ^ (x >> 30)) * UINT64_C(0xBF58476D1CE4E5B9);
	x = (x ^ (x >> 27)) * UINT64_C(0x94D049BB133111EB);
	return x ^ (x >> 31);
}

/* The first index of table i a scene sets: 1 for the models, sounds and images, whose index 0 an engine keeps
   empty, else 0. */
static uint32_t table_first(size_t i)
{
	uint32_t n = tables[i].number;

	return n == KC_TABLE_MODELS || n == KC_TABLE_SOUNDS || n == KC_TABLE_IMAGES ? 1u : 0u;
}

/* The entries of table i a scene can set. */
static uint32_t table_room(size_t i)
{
	return (uint32_t)tables[i].entries - table_first(i);
}

uint32_t kc_scene_entries_max(void)
{
	uint32_t n = 0u;
	size_t i;

	for (i = 0u; i < KC_TABLES; i++) {
		n += table_room(i);
	}
	return n;
}

/* How many of a scene's n entries table i takes: its share of the room, rounded down, and one more for each of the
   first tables (in their order) that has room left, until the shares add up to n. */
static uint32_t table_share(uint32_t n, size_t i)
{
	uint32_t total = kc_scene_entries_max();
	uint32_t left = n;
	size_t j;

	for (j = 0u; j < KC_TABLES; j++) {
		left -= n * table_room(j) / total;
	}
	for (j = 0u; j < i; j++) {
		left -= left != 0u && n * table_room(j) / total < table_room(j) ? 1u : 0u;
	}
	return n * table_room(i) / total + (left != 0u && n * table_room(i) / total < table_room(i) ? 1u : 0u);
}

bool kc_scene_entry(const kc_world *w, uint32_t k, kpnp_table_id *t, kpnp_table_ix *ix, uint8_t *value, size_t cap,
	size_t *len)
{
	const kc_scene *sc = &w->cfg.scene;
	uint32_t at = k;
	uint64_t h;
	size_t mean = sc->entry_len != 0u ? sc->entry_len : ENTRY_LEN_DEFAULT;
	size_t n;
	size_t i = 0u;
	size_t j;

	if (sc->kind != KC_SCENE_PLAY || k >= sc->entries) {
		return false;
	}
	while (i < KC_TABLES && at >= table_share(sc->entries, i)) {
		at -= table_share(sc->entries, i);
		i++;
	}
	if (i == KC_TABLES) {
		return false;
	}
	h = mix(w->cfg.seed ^ ((uint64_t)k << 24) ^ UINT64_C(0x7AB1E));
	n = 1u + (size_t)(h % (2u * mean - 1u));
	n = n > tables[i].length ? (size_t)tables[i].length : n;
	if (n > cap) {
		return false;
	}
	for (j = 0u; j < n; j++) {
		uint64_t c = mix(h + j);

		value[j] = (uint8_t)(j % 9u == 8u ? '/' : 'a' + c % 26u);
	}
	*t = kpnp_table_id_of(tables[i].number);
	*ix = kpnp_table_ix_of(table_first(i) + at);
	*len = n;
	return true;
}

/* Whether a play world's scene holds values it can play. */
static bool scene_ok(const kc_world_config *cfg)
{
	const kc_scene *sc = &cfg->scene;

	return cfg->present >= cfg->clients && cfg->present < cfg->edicts && cfg->visible >= cfg->present &&
	       sc->movers_pm <= 1000u && sc->animated_pm <= 1000u && sc->event_pm <= 1000u && sc->churn_pm <= 1000u &&
	       sc->players_moving_pm <= 1000u && sc->speed <= KC_SCENE_SPEED_MAX && sc->turn_deg <= KC_SCENE_TURN_MAX &&
	       sc->entries <= kc_scene_entries_max() && sc->entry_len <= KC_ENTRY_MAX;
}

/* Whether the configuration is one a world can be made of: the limits of the fixture, and for a play world the scene's
   values within what it can play. */
static bool config_ok(const kc_world_config *cfg)
{
	if (cfg->clients < 1u || cfg->clients > KC_MAX_CLIENTS || cfg->edicts > KC_MAX_EDICTS ||
	    cfg->edicts < cfg->clients + 2u) {
		return false;
	}
	if (cfg->scene.kind == KC_SCENE_STRESS) {
		return cfg->present <= kc_world_present_max(cfg->clients, cfg->edicts);
	}
	return cfg->scene.kind == KC_SCENE_PLAY && scene_ok(cfg);
}

uint32_t kc_world_present_max(uint32_t clients, uint32_t edicts)
{
	if (edicts < clients + 2u) {
		return 0u;
	}
	return clients + (uint32_t)((uint64_t)(edicts - 1u - clients) * 8u / 9u); /* below edicts: fits */
}

/* The players and the entities of a new stress world. */
static void stress_populate(kc_world *w)
{
	uint32_t i;

	for (i = 0u; i < w->cfg.clients; i++) {
		player_birth(w, i);
		memset(w->vis[i], 0xFF, KC_VIS_BYTES);
	}
	while (in_use(w) < w->cfg.present && in_use(w) < w->cfg.edicts - 1u) {
		world_population(w);
	}
}

kc_world *kc_world_create(const kc_world_config *cfg)
{
	kc_world *w;

	if (!config_ok(cfg)) {
		return NULL;
	}
	w = calloc(1u, sizeof *w);
	if (w == NULL) {
		return NULL;
	}
	w->cfg = *cfg;
	w->rng = kpnp_test_rand_seed(cfg->seed);
	if (cfg->scene.kind == KC_SCENE_PLAY) {
		scene_populate(w);
	} else {
		stress_populate(w);
	}
	w->counts.births = 0u;
	world_stage(w);
	return w;
}

void kc_world_destroy(kc_world *w)
{
	free(w);
}

/* The next tick of a stress world, without staging it. */
static void stress_think(kc_world *w)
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
}

void kc_world_step(kc_world *w)
{
	if (w->cfg.scene.kind == KC_SCENE_PLAY) {
		scene_think(w);
	} else {
		stress_think(w);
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
