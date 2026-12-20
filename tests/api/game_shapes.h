/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Rows shaped as RFC Section 16 describes the classes, written for the binding test: the entity state, the player
   state, the movement command and the sound event. From RFC Section 14.3: the steps at which a classic module's
   values are sent, a movement position and velocity held as 16 bits at one eighth of a unit, and angles of 16 bits
   for the movement state and the command. Every other width, and the order of the members, is this test's own
   choice, made so that the compiler pads between members of different alignment (bytes between 16-bit integers, a
   length with a byte array behind it). No engine header is used or copied.

   Each class is one list, GS_<CLASS>(X), that names every bound member once. The test expands it into the field
   descriptions a server declares, into the bindings a client keeps, and into compile-time proofs that every bound
   member lies inside its row, is aligned for its C type and has the size its binding gives that type. X is called
   as

       X(row, name, ctype, type, offset, count, stride, capacity, scale, form, enc, param, flags)

   with the C type of one element, the offset of the first, for a BYTES member the room behind its length, and for
   an integer member the scale it holds its field at (kpnp/kpnp.h, kpnp_field_bind). */

#ifndef KPNP_TESTS_GAME_SHAPES_H
#define KPNP_TESTS_GAME_SHAPES_H

#include <stddef.h>
#include <stdint.h>

#include "kpnp/kpnp.h"

/* A byte array with its length in front, as a BYTES binding has it (7.3, form 2): len, then the bytes. */
#define GS_BYTES_CAP 64u
typedef struct gs_bytes {
	uint32_t len;
	uint8_t data[GS_BYTES_CAP];
} gs_bytes;

/* 16: kp.entity */
typedef struct gs_entity {
	float origin[3];
	float old_origin[3];
	float angles[3];
	float scale;
	int32_t modelindex;
	int32_t frame;
	int32_t skinnum;
	uint32_t effects;
	uint32_t renderfx;
	uint32_t renderfx2;
	int32_t solid;
	int32_t sound;
	int32_t event;
	gs_bytes parts;
	gs_bytes lighting;
} gs_entity;

/* 16: kp.player. The movement members are 16-bit integers and bytes, which leaves the compiler to pad. */
typedef struct gs_player {
	int16_t pm_origin[3];
	int16_t pm_velocity[3];
	uint8_t pm_type;
	uint8_t pm_flags;
	uint8_t pm_time;
	int16_t pm_gravity;
	int16_t pm_delta_angles[3];
	float viewangles[3];
	float viewoffset[3];
	float kick_angles[3];
	float gunangles[3];
	float gunoffset[3];
	float blend[4];
	float fov;
	int32_t gunindex;
	int32_t gunframe;
	uint32_t rdflags;
	int16_t stats[32];
	gs_bytes parts;
} gs_player;

/* 16: kp.usercmd */
typedef struct gs_usercmd {
	uint8_t msec;
	uint8_t buttons;
	uint8_t impulse;
	uint8_t lightlevel;
	int16_t angles[3];
	int16_t forwardmove;
	int16_t sidemove;
	int16_t upmove;
} gs_usercmd;

/* 16: kp.sound, an event class. */
typedef struct gs_sound {
	uint32_t index;
	uint32_t entity;
	uint8_t channel;
	uint8_t flags;
	float origin[3];
	float volume;
	float attenuation;
	float offset;
} gs_sound;

/* An entity row inside a larger record of the game: the state is not at the start and the record is longer, so
   the rows of a tick are strided by sizeof(gs_edict) from &first.s. */
typedef struct gs_edict {
	int32_t link[3];
	gs_entity s;
	uint8_t game_private[21];
} gs_edict;

/* A player row that keeps its stats in an array of structs: element i of "stats." is stat[i].value, strided by
   the struct, with a byte of the game's own between the elements. */
typedef struct gs_stat {
	int16_t value;
	uint8_t shown;
} gs_stat;

typedef struct gs_player_stats {
	uint32_t rdflags;
	gs_stat stat[32];
} gs_player_stats;

/* 7.3, 7.4: the forms, encodings and tables of the declarations below; the exact flag is flags bit 0 (7.2). */
enum { GS_FORM_INT = 0, GS_FORM_F32 = 1, GS_FORM_BYTES = 2 };
enum { GS_ENC_UINT = 0, GS_ENC_SINT = 1, GS_ENC_DELTA = 2, GS_ENC_ANGLE = 3, GS_ENC_INDEX = 4, GS_ENC_ENTITY = 5 };
enum { GS_ENC_F32 = 0, GS_ENC_BYTES = 0, GS_ENC_TEXT = 1 };
enum { GS_TABLE_MODELS = 1, GS_TABLE_SOUNDS = 2 };
enum { GS_EXACT = 1 };

/* The bytes one element of a binding of this C type takes; BYTES is the length member and its room. The one size
   table of the test. */
#define GS_CT_SIZE(ct, cap) \
	((ct) == KPNP_CT_I8 || (ct) == KPNP_CT_U8 \
	     ? 1u \
	     : ((ct) == KPNP_CT_I16 || (ct) == KPNP_CT_U16 \
	            ? 2u \
	            : ((ct) == KPNP_CT_I32 || (ct) == KPNP_CT_U32 || (ct) == KPNP_CT_F32 || (ct) == KPNP_CT_F32_DEG \
	                   ? 4u \
	                   : ((ct) == KPNP_CT_I64 || (ct) == KPNP_CT_U64 \
	                          ? 8u \
	                          : ((ct) == KPNP_CT_BYTES ? 4u + (cap) : 0u)))))

/* One member of the row, one element of a member array, the three of a vector of x, y and z (or the four of r, g, b
   and a), a member array bound as an array, and a BYTES member. sc is the scale (kpnp_field_bind). */
#define GS_ONE(X, row, name, ct, T, m, sc, form, enc, param, flags) \
	X(row, name, ct, T, offsetof(row, m), 1u, 0u, 0u, sc, form, enc, param, flags)
#define GS_ELEM(X, row, name, ct, T, m, i, sc, form, enc, param, flags) \
	X(row, name, ct, T, offsetof(row, m) + (i) * sizeof(T), 1u, 0u, 0u, sc, form, enc, param, flags)
#define GS_XYZ(X, row, base, ct, T, m, sc, form, enc, param, flags) \
	GS_ELEM(X, row, base "x", ct, T, m, 0u, sc, form, enc, param, flags) \
	GS_ELEM(X, row, base "y", ct, T, m, 1u, sc, form, enc, param, flags) \
	GS_ELEM(X, row, base "z", ct, T, m, 2u, sc, form, enc, param, flags)
#define GS_RGBA(X, row, base, ct, T, m, form, enc, param, flags) \
	GS_ELEM(X, row, base "r", ct, T, m, 0u, 0u, form, enc, param, flags) \
	GS_ELEM(X, row, base "g", ct, T, m, 1u, 0u, form, enc, param, flags) \
	GS_ELEM(X, row, base "b", ct, T, m, 2u, 0u, form, enc, param, flags) \
	GS_ELEM(X, row, base "a", ct, T, m, 3u, 0u, form, enc, param, flags)
#define GS_ARRAY(X, row, base, ct, T, m, n, form, enc, param, flags) \
	X(row, base, ct, T, offsetof(row, m), n, sizeof(T), 0u, 0u, form, enc, param, flags)
#define GS_BYTES(X, row, name, m) \
	X(row, name, KPNP_CT_BYTES, gs_bytes, offsetof(row, m), 1u, 0u, GS_BYTES_CAP, 0u, GS_FORM_BYTES, GS_ENC_BYTES, \
	  GS_BYTES_CAP, 0u)

/* 14.3: origins in eighths of a unit, entity angles of 8 bits. */
#define GS_ENTITY(X) \
	GS_XYZ(X, gs_entity, "origin.", KPNP_CT_F32, float, origin, 0u, GS_FORM_INT, GS_ENC_SINT, 8u, 0u) \
	GS_XYZ(X, gs_entity, "old_origin.", KPNP_CT_F32, float, old_origin, 0u, GS_FORM_INT, GS_ENC_SINT, 8u, 0u) \
	GS_ONE(X, gs_entity, "scale", KPNP_CT_F32, float, scale, 0u, GS_FORM_F32, GS_ENC_F32, 0u, 0u) \
	GS_XYZ(X, gs_entity, "angles.", KPNP_CT_F32_DEG, float, angles, 0u, GS_FORM_INT, GS_ENC_ANGLE, 8u, 0u) \
	GS_ONE(X, gs_entity, "frame", KPNP_CT_I32, int32_t, frame, 0u, GS_FORM_INT, GS_ENC_SINT, 0u, 0u) \
	GS_ONE(X, gs_entity, "skinnum", KPNP_CT_I32, int32_t, skinnum, 0u, GS_FORM_INT, GS_ENC_SINT, 0u, 0u) \
	GS_ONE(X, gs_entity, "solid", KPNP_CT_I32, int32_t, solid, 0u, GS_FORM_INT, GS_ENC_SINT, 0u, 0u) \
	GS_ONE(X, gs_entity, "event", KPNP_CT_I32, int32_t, event, 0u, GS_FORM_INT, GS_ENC_SINT, 0u, 0u) \
	GS_ONE(X, gs_entity, "effects", KPNP_CT_U32, uint32_t, effects, 0u, GS_FORM_INT, GS_ENC_UINT, 0u, 0u) \
	GS_ONE(X, gs_entity, "renderfx", KPNP_CT_U32, uint32_t, renderfx, 0u, GS_FORM_INT, GS_ENC_UINT, 0u, 0u) \
	GS_ONE(X, gs_entity, "renderfx2", KPNP_CT_U32, uint32_t, renderfx2, 0u, GS_FORM_INT, GS_ENC_UINT, 0u, 0u) \
	GS_ONE(X, gs_entity, "modelindex", KPNP_CT_I32, int32_t, modelindex, 0u, GS_FORM_INT, GS_ENC_INDEX, \
	       GS_TABLE_MODELS, 0u) \
	GS_ONE(X, gs_entity, "sound", KPNP_CT_I32, int32_t, sound, 0u, GS_FORM_INT, GS_ENC_INDEX, GS_TABLE_SOUNDS, 0u) \
	GS_BYTES(X, gs_entity, "parts", parts) \
	GS_BYTES(X, gs_entity, "lighting", lighting)

/* 7.4, 14.3: every field of the movement state carries the exact flag, held at the scale it is declared at:
   positions and velocities at divisor 8, the delta angles at 16 bits. The view offset z is the one fractional
   field with a divisor of 8192. */
#define GS_PLAYER(X) \
	GS_XYZ(X, gs_player, "pm.origin.", KPNP_CT_I16, int16_t, pm_origin, 8u, GS_FORM_INT, GS_ENC_SINT, 8u, GS_EXACT) \
	GS_XYZ(X, gs_player, "pm.velocity.", KPNP_CT_I16, int16_t, pm_velocity, 8u, GS_FORM_INT, GS_ENC_SINT, 8u, \
	       GS_EXACT) \
	GS_XYZ(X, gs_player, "pm.delta_angles.", KPNP_CT_I16, int16_t, pm_delta_angles, 16u, GS_FORM_INT, \
	       GS_ENC_ANGLE, 16u, GS_EXACT) \
	GS_ONE(X, gs_player, "pm.type", KPNP_CT_U8, uint8_t, pm_type, 0u, GS_FORM_INT, GS_ENC_UINT, 0u, GS_EXACT) \
	GS_ONE(X, gs_player, "pm.flags", KPNP_CT_U8, uint8_t, pm_flags, 0u, GS_FORM_INT, GS_ENC_UINT, 0u, GS_EXACT) \
	GS_ONE(X, gs_player, "pm.time", KPNP_CT_U8, uint8_t, pm_time, 0u, GS_FORM_INT, GS_ENC_UINT, 0u, GS_EXACT) \
	GS_ONE(X, gs_player, "pm.gravity", KPNP_CT_I16, int16_t, pm_gravity, 0u, GS_FORM_INT, GS_ENC_SINT, 0u, \
	       GS_EXACT) \
	GS_XYZ(X, gs_player, "viewangles.", KPNP_CT_F32_DEG, float, viewangles, 0u, GS_FORM_INT, GS_ENC_ANGLE, 16u, \
	       0u) \
	GS_ELEM(X, gs_player, "viewoffset.x", KPNP_CT_F32, float, viewoffset, 0u, 0u, GS_FORM_INT, GS_ENC_SINT, 4u, 0u) \
	GS_ELEM(X, gs_player, "viewoffset.y", KPNP_CT_F32, float, viewoffset, 1u, 0u, GS_FORM_INT, GS_ENC_SINT, 4u, 0u) \
	GS_ELEM(X, gs_player, "viewoffset.z", KPNP_CT_F32, float, viewoffset, 2u, 0u, GS_FORM_INT, GS_ENC_SINT, 8192u, \
	        0u) \
	GS_XYZ(X, gs_player, "kick_angles.", KPNP_CT_F32, float, kick_angles, 0u, GS_FORM_INT, GS_ENC_SINT, 4u, 0u) \
	GS_XYZ(X, gs_player, "gunangles.", KPNP_CT_F32, float, gunangles, 0u, GS_FORM_INT, GS_ENC_SINT, 4u, 0u) \
	GS_XYZ(X, gs_player, "gunoffset.", KPNP_CT_F32, float, gunoffset, 0u, GS_FORM_INT, GS_ENC_SINT, 4u, 0u) \
	GS_RGBA(X, gs_player, "blend.", KPNP_CT_F32, float, blend, GS_FORM_INT, GS_ENC_UINT, 255u, 0u) \
	GS_ONE(X, gs_player, "fov", KPNP_CT_F32, float, fov, 0u, GS_FORM_INT, GS_ENC_SINT, 1u, 0u) \
	GS_ONE(X, gs_player, "gunindex", KPNP_CT_I32, int32_t, gunindex, 0u, GS_FORM_INT, GS_ENC_INDEX, \
	       GS_TABLE_MODELS, 0u) \
	GS_ONE(X, gs_player, "gunframe", KPNP_CT_I32, int32_t, gunframe, 0u, GS_FORM_INT, GS_ENC_SINT, 0u, 0u) \
	GS_ONE(X, gs_player, "rdflags", KPNP_CT_U32, uint32_t, rdflags, 0u, GS_FORM_INT, GS_ENC_UINT, 0u, 0u) \
	GS_ARRAY(X, gs_player, "stats.", KPNP_CT_I16, int16_t, stats, 32u, GS_FORM_INT, GS_ENC_SINT, 0u, 0u) \
	GS_BYTES(X, gs_player, "parts", parts)

/* 7.4, 14.3: every field of an input class is exact, whatever its flags; the angles are angles of 16 bits, held at
   16 bits, the others integers. */
#define GS_USERCMD(X) \
	GS_XYZ(X, gs_usercmd, "angles.", KPNP_CT_I16, int16_t, angles, 16u, GS_FORM_INT, GS_ENC_ANGLE, 16u, 0u) \
	GS_ONE(X, gs_usercmd, "msec", KPNP_CT_U8, uint8_t, msec, 0u, GS_FORM_INT, GS_ENC_UINT, 0u, 0u) \
	GS_ONE(X, gs_usercmd, "buttons", KPNP_CT_U8, uint8_t, buttons, 0u, GS_FORM_INT, GS_ENC_UINT, 0u, 0u) \
	GS_ONE(X, gs_usercmd, "impulse", KPNP_CT_U8, uint8_t, impulse, 0u, GS_FORM_INT, GS_ENC_UINT, 0u, 0u) \
	GS_ONE(X, gs_usercmd, "lightlevel", KPNP_CT_U8, uint8_t, lightlevel, 0u, GS_FORM_INT, GS_ENC_UINT, 0u, 0u) \
	GS_ONE(X, gs_usercmd, "forwardmove", KPNP_CT_I16, int16_t, forwardmove, 0u, GS_FORM_INT, GS_ENC_SINT, 0u, 0u) \
	GS_ONE(X, gs_usercmd, "sidemove", KPNP_CT_I16, int16_t, sidemove, 0u, GS_FORM_INT, GS_ENC_SINT, 0u, 0u) \
	GS_ONE(X, gs_usercmd, "upmove", KPNP_CT_I16, int16_t, upmove, 0u, GS_FORM_INT, GS_ENC_SINT, 0u, 0u)

/* 16: the sound event; the volume is a fraction of one, sent at a step of 1/255, and the others are floats that
   need the whole range. */
#define GS_SOUND(X) \
	GS_ONE(X, gs_sound, "index", KPNP_CT_U32, uint32_t, index, 0u, GS_FORM_INT, GS_ENC_INDEX, GS_TABLE_SOUNDS, 0u) \
	GS_ONE(X, gs_sound, "entity", KPNP_CT_U32, uint32_t, entity, 0u, GS_FORM_INT, GS_ENC_ENTITY, 0u, 0u) \
	GS_ONE(X, gs_sound, "channel", KPNP_CT_U8, uint8_t, channel, 0u, GS_FORM_INT, GS_ENC_UINT, 0u, 0u) \
	GS_ONE(X, gs_sound, "flags", KPNP_CT_U8, uint8_t, flags, 0u, GS_FORM_INT, GS_ENC_UINT, 0u, 0u) \
	GS_XYZ(X, gs_sound, "origin.", KPNP_CT_F32, float, origin, 0u, GS_FORM_INT, GS_ENC_SINT, 8u, 0u) \
	GS_ONE(X, gs_sound, "volume", KPNP_CT_F32, float, volume, 0u, GS_FORM_INT, GS_ENC_UINT, 255u, 0u) \
	GS_ONE(X, gs_sound, "attenuation", KPNP_CT_F32, float, attenuation, 0u, GS_FORM_F32, GS_ENC_F32, 0u, 0u) \
	GS_ONE(X, gs_sound, "offset", KPNP_CT_F32, float, offset, 0u, GS_FORM_F32, GS_ENC_F32, 0u, 0u)

/* The player row with its stats in an array of structs: the stride is the struct's size, larger than an element. */
#define GS_PLAYER_STATS(X) \
	GS_ONE(X, gs_player_stats, "rdflags", KPNP_CT_U32, uint32_t, rdflags, 0u, GS_FORM_INT, GS_ENC_UINT, 0u, 0u) \
	X(gs_player_stats, "stats.", KPNP_CT_I16, int16_t, offsetof(gs_player_stats, stat), 32u, sizeof(gs_stat), 0u, \
	  0u, GS_FORM_INT, GS_ENC_SINT, 0u, 0u)

/* The compile-time proof for one bound member (a declaration; the list expands it at file scope). */
#define GS_PROOF(row, name, ct, T, off, count, stride, cap, sc, form, enc, param, flags) \
	_Static_assert(((off) % _Alignof(T)) == 0u && ((count) - 1u) * (stride) >= ((count) - 1u) * sizeof(T) && \
	                   (off) + ((count) - 1u) * (stride) + sizeof(T) <= sizeof(row) && \
	                   sizeof(T) == GS_CT_SIZE(ct, cap), \
	               "a bound member lies in its row, aligned, with the size its C type has");

/* The field description a server declares, and the binding a client keeps, of one bound member. A description
   points to its binding (kpnp_field_desc.bind); the test links the two lists, which name the same members in the
   same order, before it uses them. */
#define GS_DESC(row, name, ct, T, off, count, stride, cap, sc, form, enc, param, flags) \
	{sizeof(kpnp_field_desc), 0u, form, enc, param, flags, NULL, 0u},
#define GS_BIND(row, name, ct, T, off, count, stride, cap, sc, form, enc, param, flags) \
	{sizeof(kpnp_field_bind), ct, sc, name, off, count, stride, cap, 0u},

#endif /* KPNP_TESTS_GAME_SHAPES_H */
