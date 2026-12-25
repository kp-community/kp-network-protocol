/* SPDX-License-Identifier: GPL-2.0-or-later */
/* kpnp-peer's class profiles (peer_roles.h): the classic level's (kpnp_test_classic.h), whose rows are the world's
   own, and the classes Community Kingpin's server declares (kpnp_test_kpclasses.h), whose rows are made from the
   world's at each tick. Not part of the library. */

#include <string.h>

#include "peer_roles.h"

static void classic_entity(const gs_entity *s, void *out)
{
	memcpy(out, s, sizeof *s);
}

static void classic_player(const gs_player *p, void *out)
{
	memcpy(out, p, sizeof *p);
}

static void kingpin_entity(const gs_entity *s, void *out)
{
	kk_entity_of(s, out);
}

static void kingpin_player(const gs_player *p, void *out)
{
	kk_player_of(p, out);
}

static const peer_classes *classic(void)
{
	static kc_profile profile;
	static peer_classes pc;
	static bool made;

	if (!made) {
		kc_profile_init(&profile);
		pc.cls = profile.cls;
		pc.cbind = profile.cbind;
		pc.class_count = KC_CLASSES;
		pc.table = profile.table;
		pc.table_count = KC_TABLES;
		pc.level = &profile.level;
		pc.entity_class = kpnp_class_id_of((uint32_t)KC_ENTITY + 1u);
		pc.player_class = kpnp_class_id_of((uint32_t)KC_PLAYER + 1u);
		pc.entity_size = sizeof(gs_entity);
		pc.fields = kc_fields;
		pc.entity_row = classic_entity;
		pc.player_row = classic_player;
		made = true;
	}
	return &pc;
}

static const peer_classes *kingpin(void)
{
	static kk_profile profile;
	static peer_classes pc;
	static bool made;

	if (!made) {
		kk_profile_init(&profile);
		pc.cls = profile.cls;
		pc.cbind = profile.cbind;
		pc.class_count = KK_CLASSES;
		pc.table = profile.table;
		pc.table_count = KK_TABLES;
		pc.level = &profile.level;
		pc.entity_class = kpnp_class_id_of(KK_CLASS_ENTITY);
		pc.beam_class = kpnp_class_id_of(KK_CLASS_BEAM);
		pc.fresh_old_origin = true;
		pc.player_class = kpnp_class_id_of(KK_CLASS_PLAYER);
		pc.entity_size = sizeof(kk_entity);
		pc.fields = kk_fields;
		pc.entity_row = kingpin_entity;
		pc.player_row = kingpin_player;
		made = true;
	}
	return &pc;
}

const peer_classes *peer_classes_of(peer_classes_kind kind)
{
	return kind == PEER_CLASSES_KINGPIN ? kingpin() : classic();
}

/* Whether entity e is a mover: in a play world the one that walks, in a stress world, where every entity changes
   at its ticks, any entity that is not a player. */
static bool is_mover(const kc_world *w, uint32_t e)
{
	if (e <= w->cfg.clients) {
		return false;
	}
	return w->cfg.scene.kind != KC_SCENE_PLAY || w->mover[e] != 0u;
}

/* Whether the seed picks entity e to be drawn as a beam at tick t: one in eight, picked again every BEAM_SPAN ticks,
   so that an entity in view becomes a beam and stops being one. */
#define BEAM_SPAN 8u
static bool beam_picked(uint64_t seed, uint64_t t, uint32_t e)
{
	uint64_t h = (seed + t / BEAM_SPAN * UINT64_C(0xC2B2AE3D27D4EB4F)) ^ ((uint64_t)e * UINT64_C(0x9E3779B97F4A7C15));

	h ^= h >> 31;
	h *= UINT64_C(0xD6E8FEB86659FD93);
	h ^= h >> 29;
	return (h & 7u) == 0u;
}

kpnp_class_id peer_entity_class(const peer_classes *pc, const kc_world *w, uint32_t e)
{
	if (w->class_of[e].v == 0u) {
		return kpnp_class_id_of(0u);
	}
	if (pc->beam_class.v != 0u && is_mover(w, e) && beam_picked(w->cfg.seed, w->tick, e)) {
		return pc->beam_class;
	}
	return pc->entity_class;
}

void peer_stage_rows(peer_stage *st, const peer_classes *pc, const kc_world *w, kpnp_rows *out)
{
	uint32_t e;

	kc_world_rows(w, out);
	if (pc == classic()) {
		return;
	}
	for (e = 0u; e < w->cfg.edicts; e++) {
		st->class_of[e] = peer_entity_class(pc, w, e);
		pc->entity_row(&w->stage[e].s, &st->entity[e]);
	}
	out->base = st->entity;
	out->stride = sizeof st->entity[0];
	out->class_of = st->class_of;
}

void peer_stage_view(peer_stage *st, const peer_classes *pc, const kc_world *w, uint32_t i, kpnp_view *out)
{
	kc_world_view(w, i, out);
	if (pc == classic()) {
		return;
	}
	pc->player_row(&w->player[i], &st->player[i]);
	out->player_class = pc->player_class;
	out->player_row = &st->player[i];
}
