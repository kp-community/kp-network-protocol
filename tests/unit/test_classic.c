/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.classic: the classic-level fixture of kpnp_test_classic.h. Its classes compile with its tables; every field
   it declares is registered for its class's kind with a type that accepts the declaration, and every registered
   field of the four classes is declared once, in the order Section 16 recommends; the steps and the exact mark are
   those of Section 14.3; every binding lies in its row of tests/api/game_shapes.h; a real server and client take the
   declarations and bindings as an engine would give them. The world keeps its shape (state not at the start of the
   record, a staging row, players 1 to the number of clients, rising visible lists, births, removals, events) and
   its wire values over 100 ticks hash to a fixed value on every compiler. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "api_test.h"
#include "kpnp/arena.h"
#include "kpnp/registry.h"
#include "kpnp_test_arena.h"
#include "kpnp_test_classic.h"
#include "kpnp_test_count.h"

static kc_profile g_p;

#define ARENA_BYTES 262144u

static uint8_t g_block[ARENA_BYTES];

/* 7.2, 7.3, 7.4: each class compiles for the record codecs, its index fields finding their tables in the fixture's
   environment. */
static void classes_compile(void)
{
	kpnp_arena a;
	kpnp_arena_config cfg = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_block, sizeof g_block), NULL);
	size_t k;

	kc_profile_init(&g_p);
	kpnp_test_arena_start(&a);
	TEST_ASSERT(kpnp_arena_init(&a, &cfg) == KPNP_OK);
	for (k = 0u; k < KC_CLASSES; k++) {
		const kpnp_class *c = NULL;
		kpnp_classdef info;

		TEST_CHECK_(kpnp_class_compile(&g_p.def[k], &g_p.env, &a, &c) == KPNP_OK, "class %u", (unsigned)k + 1u);
		TEST_ASSERT(c != NULL);
		memset(&info, 0, sizeof info);
		info.size = sizeof info;
		TEST_CHECK(kpnp_class_info(c, &info) == KPNP_OK && info.field_count == g_p.def[k].field_count &&
		           info.kind == g_p.def[k].kind);
	}
}

/* The number of the fixture's table with this name; 0 when it has none. */
static uint64_t table_number(const char *name)
{
	size_t i;

	for (i = 0u; i < KC_TABLES; i++) {
		if (strcmp(g_p.table[i].name, name) == 0) {
			return g_p.table[i].id.v;
		}
	}
	return 0u;
}

/* How many fields of class k have this name. */
static unsigned declared(size_t k, const char *name)
{
	size_t n;
	const kc_field *f = kc_fields(k, &n);
	unsigned times = 0u;
	size_t i;

	for (i = 0u; i < n; i++) {
		times += strcmp(f[i].name, name) == 0 ? 1u : 0u;
	}
	return times;
}

/* Every field of class k is registered for its kind, with a type that accepts the declaration and, for an index, a
   table of the registered name. */
static void fields_registered(size_t k)
{
	size_t n;
	const kc_field *f = kc_fields(k, &n);
	const char *cname = g_p.cls[k].name;
	kpnp_class_kind kind = (kpnp_class_kind)g_p.cls[k].kind;
	size_t i;

	TEST_CHECK_(kpnp_reg_class_kind(cname) == kind, "%s is registered with its kind", cname);
	for (i = 0u; i < n; i++) {
		const kpnp_reg_name *r = kpnp_reg_name_find(KPNP_NAME_FIELD, kind, cname, f[i].name);

		TEST_ASSERT_(r != NULL, "%s: %s is registered", cname, f[i].name);
		TEST_CHECK_(kpnp_reg_type_accepts((kpnp_field_type)r->type, f[i].form, f[i].enc, f[i].param),
		            "%s: %s accepts its declaration", cname, f[i].name);
		TEST_CHECK_(r->type != KPNP_FT_INDEX || table_number(r->table) == f[i].param, "%s: %s names table %s",
		            cname, f[i].name, r->table);
		TEST_CHECK_(declared(k, f[i].name) == 1u, "%s: %s declared once", cname, f[i].name);
	}
}

/* Every field the registry gives class k's kind (or class k alone) is declared. */
static void registered_declared(size_t k)
{
	const char *cname = g_p.cls[k].name;
	size_t i;

	for (i = 0u; i < kpnp_reg_name_count(); i++) {
		const kpnp_reg_name *r = kpnp_reg_name_at(i);

		if (r->what != KPNP_NAME_FIELD || r->kind != g_p.cls[k].kind ||
		    (r->of_class != NULL && strcmp(r->of_class, cname) != 0)) {
			continue;
		}
		TEST_CHECK_(declared(k, r->name) == 1u, "%s: registered field %s declared", cname, r->name);
	}
}

/* 7.4, 16: the registry and the profile agree, field by field, and every table of Section 16 is declared once. */
static void registry_agreement(void)
{
	size_t k;
	size_t i;

	kc_profile_init(&g_p);
	for (k = 0u; k < KC_CLASSES; k++) {
		fields_registered(k);
		registered_declared(k);
	}
	for (i = 0u; i < kpnp_reg_name_count(); i++) {
		const kpnp_reg_name *r = kpnp_reg_name_at(i);

		if (r->what == KPNP_NAME_TABLE) {
			TEST_CHECK_(table_number(r->name) != 0u, "table %s declared", r->name);
		}
	}
	TEST_CHECK(table_number("kp.models") == KC_TABLE_MODELS && table_number("kp.sounds") == KC_TABLE_SOUNDS);
	TEST_CHECK(kpnp_reg_name_find(KPNP_NAME_MOVEMENT, KPNP_KIND_NONE, NULL, g_p.level.movement) != NULL);
}

/* 7.2, 16: each class declares its fields in the recommended order. */
static void recommended_order(void)
{
	size_t k;

	kc_profile_init(&g_p);
	for (k = 0u; k < KC_CLASSES; k++) {
		size_t count = 0u;
		bool rest = false;
		size_t n;
		const kc_field *f = kc_fields(k, &n);
		const char *const *order = kpnp_reg_order(g_p.cls[k].name, &count, &rest);
		size_t i;

		TEST_ASSERT_(order != NULL && count <= n, "%s has an order", g_p.cls[k].name);
		TEST_CHECK(rest || count == n);
		for (i = 0u; i < count; i++) {
			TEST_CHECK_(strcmp(f[i].name, order[i]) == 0, "%s: field %u is %s, want %s", g_p.cls[k].name,
			            (unsigned)i, f[i].name, order[i]);
		}
	}
}

/* 14.3: what a field whose name begins with prefix is declared as. any_enc: encoding 0, 1 or 2 (a real or an
   integer); otherwise enc itself. */
typedef struct step_rule {
	size_t k;
	const char *prefix;
	bool any_enc;
	uint64_t enc;
	uint64_t param;
	bool exact;
} step_rule;

static const step_rule step_rules[] = {
	{KC_PLAYER, "pm.origin.", true, 0u, 8u, true},
	{KC_PLAYER, "pm.velocity.", true, 0u, 8u, true},
	{KC_PLAYER, "pm.delta_angles.", false, 3u, 16u, true},
	{KC_PLAYER, "pm.type", true, 0u, 0u, true},
	{KC_PLAYER, "pm.flags", true, 0u, 0u, true},
	{KC_PLAYER, "pm.time", true, 0u, 0u, true},
	{KC_PLAYER, "pm.gravity", true, 0u, 0u, true},
	{KC_PLAYER, "viewangles.", false, 3u, 16u, false},
	{KC_PLAYER, "viewoffset.x", true, 0u, 4u, false},
	{KC_PLAYER, "viewoffset.y", true, 0u, 4u, false},
	{KC_PLAYER, "viewoffset.z", true, 0u, 8192u, false},
	{KC_PLAYER, "kick_angles.", true, 0u, 4u, false},
	{KC_PLAYER, "gunangles.", true, 0u, 4u, false},
	{KC_PLAYER, "gunoffset.", true, 0u, 4u, false},
	{KC_PLAYER, "blend.", true, 0u, 255u, false},
	{KC_PLAYER, "fov", true, 0u, 1u, false},
	{KC_ENTITY, "origin.", true, 0u, 8u, false},
	{KC_ENTITY, "old_origin.", true, 0u, 8u, false},
	{KC_ENTITY, "angles.", false, 3u, 8u, false},
	{KC_USERCMD, "angles.", false, 3u, 16u, true},
	{KC_USERCMD, "", true, 0u, 0u, true},
};

/* The first rule for field f of class k, or NULL. */
static const step_rule *rule_of(size_t k, const kc_field *f)
{
	size_t i;

	for (i = 0u; i < COUNT_OF(step_rules); i++) {
		const step_rule *s = &step_rules[i];

		if (s->k == k && strncmp(f->name, s->prefix, strlen(s->prefix)) == 0) {
			return s;
		}
	}
	return NULL;
}

/* 14.3, 7.4: the movement fields exact at the precision of the game interface, the other fractional fields at the
   steps of protocol 32, "kp.pmove" with no identity bytes in an open level; a player field is exact when, and only
   when, its name begins with "pm.". */
static void classic_steps(void)
{
	size_t k;
	unsigned matched = 0u;

	kc_profile_init(&g_p);
	for (k = 0u; k < KC_CLASSES; k++) {
		size_t n;
		const kc_field *f = kc_fields(k, &n);
		size_t i;

		for (i = 0u; i < n; i++) {
			const step_rule *s = rule_of(k, &f[i]);
			bool exact = (f[i].flags & KPNP_FIELD_EXACT) != 0u;

			if (k == KC_PLAYER) {
				TEST_CHECK_(exact == (strncmp(f[i].name, "pm.", 3u) == 0), "player %s exact", f[i].name);
			}
			if (s == NULL) {
				continue;
			}
			matched++;
			TEST_CHECK_(f[i].form == 0u && (s->any_enc ? f[i].enc <= 2u : f[i].enc == s->enc) &&
			                f[i].param == s->param && exact == s->exact,
			            "class %u field %s", (unsigned)k + 1u, f[i].name);
		}
	}
	TEST_CHECK_(matched == 33u + 9u + 10u, "fields under a rule: %u", matched);
	TEST_CHECK(strcmp(g_p.level.movement, "kp.pmove") == 0 && g_p.level.move_id.n == 0u);
	TEST_CHECK(g_p.level.flags == KPNP_LEVEL_OPEN);
}

/* The bytes a binding of this C type takes. */
static size_t bind_bytes(const kpnp_field_bind *b)
{
	return GS_CT_SIZE(b->ctype, b->capacity);
}

/* Every binding lies in its row and no two of one class share a byte; an integer member of a real or angle field
   is held at the field's own step. */
static void bindings_hold(void)
{
	size_t k;

	kc_profile_init(&g_p);
	for (k = 0u; k < KC_CLASSES; k++) {
		const kpnp_class_desc *c = &g_p.cls[k];
		size_t i;
		size_t j;

		for (i = 0u; i < c->field_count; i++) {
			const kpnp_field_bind *a = c->fields[i].bind;

			TEST_CHECK_(a->offset + bind_bytes(a) <= c->row_size && bind_bytes(a) > 0u, "%s: %s in its row",
			            c->name, a->name);
			TEST_CHECK_(a->ctype > KPNP_CT_U64 || a->scale == 0u || a->scale == c->fields[i].param,
			            "%s: %s held at its step", c->name, a->name);
			for (j = 0u; j < i; j++) {
				const kpnp_field_bind *b = c->fields[j].bind;

				TEST_CHECK_(a->offset + bind_bytes(a) <= b->offset || b->offset + bind_bytes(b) <= a->offset,
				            "%s: %s and %s apart", c->name, a->name, b->name);
			}
		}
	}
}

/* An engine's calls: a real client takes the bindings; a real server takes the level, its tables and classes, and
   a tick of the world's rows. Nothing is refused. */
static void engine_calls(void)
{
	kc_world_config cfg = {7u, 2u, 20u, 8u, 64u, {0}};
	kc_world *w;
	kpnp_server *s;
	kpnp_rows rows;
	kpnp_result level;
	kpnp_result r;

	kc_profile_init(&g_p);
	TEST_CHECK(kc_client_bind(&g_p, api_real_client_fresh()) == KPNP_OK);
	api_real_client_end();
	s = api_real_server();
	TEST_ASSERT(s != NULL);
	level = kc_server_level(&g_p, s);
	TEST_CHECK_(level == KPNP_OK, "level: %d", (int)level);
	w = kc_world_create(&cfg);
	TEST_ASSERT(w != NULL);
	kc_world_step(w);
	kc_world_rows(w, &rows);
	r = kpnp_server_tick(s, kpnp_tick_of(w->tick), &rows);
	/* the level's tables and classes are declared, so the world's rows name classes the level has */
	TEST_CHECK_(r == KPNP_OK, "tick: %d", (int)r);
	kc_world_destroy(w);
	api_real_server_end();
}

static uint32_t entities_in_use(const kc_world *w)
{
	uint32_t e;
	uint32_t n = 0u;

	for (e = 1u; e < w->cfg.edicts; e++) {
		n += w->class_of[e].v != 0u ? 1u : 0u;
	}
	return n;
}

/* What every tick of a world holds: players 1 to the number of clients present, each client's view a rising list
   within the entities in use, of the size asked. */
static void check_tick(const kc_world *w)
{
	uint32_t i;
	uint32_t in_use = entities_in_use(w);

	for (i = 0u; i < w->cfg.clients; i++) {
		kpnp_view v;
		size_t k;

		TEST_CHECK(w->class_of[kc_player_entity(i)].v == (uint32_t)KC_ENTITY + 1u);
		kc_world_view(w, i, &v);
		TEST_CHECK(v.player_class.v == (uint32_t)KC_PLAYER + 1u && v.player_row == &w->player[i]);
		TEST_CHECK(v.visible_count == (w->cfg.visible < in_use ? w->cfg.visible : in_use));
		for (k = 0u; k < v.visible_count; k++) {
			uint32_t e = v.visible[k].v;

			TEST_CHECK(e < w->cfg.edicts && w->class_of[e].v != 0u && (k == 0u || v.visible[k - 1u].v < e));
		}
	}
}

/* The world's shape over 100 ticks of 8 clients, and 10 ticks of 64 clients. */
static void world_shape(void)
{
	kc_world_config cfg = {3u, 8u, 200u, 64u, 512u, {0}};
	kc_world_config big = {4u, KC_MAX_CLIENTS, 600u, 128u, KC_MAX_EDICTS, {0}};
	kc_world *w = kc_world_create(&cfg);
	kpnp_rows rows;
	unsigned t;

	TEST_ASSERT(w != NULL);
	kc_world_rows(w, &rows);
	TEST_CHECK(offsetof(gs_edict, s) > 0u && rows.stride == sizeof(gs_edict) && rows.count == cfg.edicts);
	TEST_CHECK(rows.base == (const void *)&w->stage[0].s);
	TEST_CHECK(w->class_of[0].v == 0u && entities_in_use(w) >= cfg.present - 4u);
	for (t = 0u; t < 100u; t++) {
		kc_world_step(w);
		check_tick(w);
	}
	TEST_CHECK(w->tick == 100u && w->counts.births > 0u && w->counts.removals > 0u && w->counts.events > 0u);
	TEST_CHECK(w->counts.moves > 0u && w->counts.bytes_changes > 0u);
	kc_world_destroy(w);
	w = kc_world_create(&big);
	TEST_ASSERT(w != NULL);
	for (t = 0u; t < 10u; t++) {
		kc_world_step(w);
		check_tick(w);
	}
	kc_world_destroy(w);
	cfg.clients = 0u;
	TEST_CHECK(kc_world_create(&cfg) == NULL);
}

/* One float member converted three ways: cut toward zero in binary64 and in binary32, and rounded to nearest. */
static bool same_three_ways(float v, double num, double den)
{
	double x64 = (double)v * num / den;
	float x32 = v * (float)num / (float)den;

	double nearest = x64 + (x64 < 0.0 ? -0.5 : 0.5);

	return (int64_t)x64 == (int64_t)x32 && (int64_t)x64 == (int64_t)nearest;
}

/* Every float member of class k's row converts the same under each of those choices: the world's values lie on the
   steps of their fields, so the hash below does not depend on how the model rounds. */
static bool row_on_step(size_t k, const void *row)
{
	size_t n;
	const kc_field *f = kc_fields(k, &n);
	size_t i;

	for (i = 0u; i < n; i++) {
		float v;
		double num = f[i].enc == 3u ? (double)(UINT64_C(1) << f[i].param) : (double)(f[i].param ? f[i].param : 1u);
		double den = f[i].enc == 3u ? 360.0 : 1.0;

		if (f[i].form != 0u || (f[i].ctype != KPNP_CT_F32 && f[i].ctype != KPNP_CT_F32_DEG)) {
			continue;
		}
		memcpy(&v, (const uint8_t *)row + f[i].offset, sizeof v);
		if (!same_three_ways(v, num, den)) {
			TEST_MSG("class %u field %s value %.9g", (unsigned)k + 1u, f[i].name, (double)v);
			return false;
		}
	}
	return true;
}

static void world_on_step(const kc_world *w)
{
	uint32_t e;
	uint32_t i;

	for (e = 1u; e < w->cfg.edicts; e++) {
		TEST_CHECK(w->class_of[e].v == 0u || row_on_step(KC_ENTITY, &w->stage[e].s));
	}
	for (i = 0u; i < w->cfg.clients; i++) {
		TEST_CHECK(row_on_step(KC_PLAYER, &w->player[i]));
	}
}

/* The wire values of the world and of each client's view by the reference model, over 100 ticks, hash to the
   value pinned here; a change of the generator, of the profile or of the model's conversion changes it. */
#define WORLD_HASH UINT64_C(0x811E76F490A85C8E)

static void world_hash(void)
{
	kc_world_config cfg = {1u, 4u, 100u, 32u, 256u, {0}};
	kc_world *w = kc_world_create(&cfg);
	kref_model *m = kref_model_create(cfg.edicts, KC_MAX_FIELDS);
	kref_map *map = kref_map_create(cfg.edicts, KC_MAX_FIELDS, 65536u);
	uint64_t h = UINT64_C(0xCBF29CE484222325);
	unsigned t;

	kc_profile_init(&g_p);
	TEST_ASSERT(w != NULL && m != NULL && map != NULL);
	TEST_ASSERT(kc_ref_level(&g_p, m, 1u) == KREF_OK);
	for (t = 0u; t < 100u; t++) {
		uint32_t i;

		kc_world_step(w);
		world_on_step(w);
		TEST_ASSERT(kc_world_wire(w, &g_p, map) == KREF_OK);
		h = kref_map_hash(m, map, h);
		for (i = 0u; i < cfg.clients; i++) {
			TEST_ASSERT(kc_client_wire(w, &g_p, i, map) == KREF_OK);
			h = kref_map_hash(m, map, h);
		}
	}
	TEST_CHECK_(h == WORLD_HASH, "hash %016llx", (unsigned long long)h);
	kref_map_destroy(map);
	kref_model_destroy(m);
	kc_world_destroy(w);
}

/* 14.3: the model's wire value of an origin is the staged float times 8, and the player's movement origin is held
   at its own step, for every entity and client of a tick. */
static void world_wire_values(void)
{
	kc_world_config cfg = {9u, 3u, 50u, 16u, 128u, {0}};
	kc_world *w = kc_world_create(&cfg);
	kref_map *map = kref_map_create(cfg.edicts, KC_MAX_FIELDS, 65536u);
	uint32_t e;

	kc_profile_init(&g_p);
	TEST_ASSERT(w != NULL && map != NULL);
	kc_world_step(w);
	TEST_ASSERT(kc_world_wire(w, &g_p, map) == KREF_OK);
	for (e = 1u; e < cfg.edicts; e++) {
		const kref_val *x = kref_map_get(map, e, 3u); /* origin.x */

		TEST_CHECK((x != NULL) == (w->class_of[e].v != 0u));
		TEST_CHECK(x == NULL || (int64_t)x->v == (int64_t)(w->stage[e].s.origin[0] * 8.0f));
	}
	TEST_ASSERT(kc_client_wire(w, &g_p, 1u, map) == KREF_OK);
	TEST_CHECK((int64_t)kref_map_get(map, 0u, 3u)->v == w->player[1].pm_origin[0]); /* pm.origin.x */
	TEST_CHECK(map->vis_len == KC_VIS_BYTES && map->input == w->input[1]);
	kref_map_destroy(map);
	kc_world_destroy(w);
}

TEST_LIST = {
	{"classes_compile", classes_compile},
	{"registry_agreement", registry_agreement},
	{"recommended_order", recommended_order},
	{"classic_steps", classic_steps},
	{"bindings_hold", bindings_hold},
	{"engine_calls", engine_calls},
	{"world_shape", world_shape},
	{"world_hash", world_hash},
	{"world_wire_values", world_wire_values},
	{NULL, NULL}
};
