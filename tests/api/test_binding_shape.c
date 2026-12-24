/* SPDX-License-Identifier: GPL-2.0-or-later */
/* api.binding_shape: the binding structs of kpnp/kpnp.h (kpnp_field_bind, kpnp_field_desc, kpnp_class_desc,
   kpnp_class_bind, kpnp_rows, kpnp_view, kpnp_rows_out) describe rows shaped as RFC Section 16 describes the classes
   (game_shapes.h), without any engine header. Every field the registry (kpnp/registry.h) gives the four classes is
   bound once, by name, through offset, count, stride and scale; the compile-time proofs of game_shapes.h place each
   member in its row. The calls refuse broken bindings with KPNP_E_INVALID and declarations a binding cannot hold
   with KPNP_E_CANNOT_HOLD. The server's declarations go to a real server (api_real_server), each in a level of its
   own, and the client's bindings to a fresh real client (api_real_client_fresh); the calls not built yet answer
   API_PASSED (api_test.h), and those of the replication areas, on a real server or client, their real result. The
   conversion of a value between the wire and a row belongs to the decoder and is not tested here. */

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "acutest.h"
#include "api_test.h"
#include "kpnp_test_count.h"
#include "game_shapes.h"
#include "kpnp/kpnp.h"
#include "kpnp/ports.h"
#include "kpnp/registry.h"
#include "kpnp_malloc_alloc.h"


/* ---- the classes, expanded from the lists of game_shapes.h ---- */

GS_ENTITY(GS_PROOF)
GS_PLAYER(GS_PROOF)
GS_USERCMD(GS_PROOF)
GS_SOUND(GS_PROOF)
GS_PLAYER_STATS(GS_PROOF)

/* The descriptions as declared; their bind pointers are set where they are copied (reset, link). */
static const kpnp_field_desc entity_descs[] = {GS_ENTITY(GS_DESC)};
static const kpnp_field_bind entity_binds[] = {GS_ENTITY(GS_BIND)};
static const kpnp_field_desc player_descs[] = {GS_PLAYER(GS_DESC)};
static const kpnp_field_bind player_binds[] = {GS_PLAYER(GS_BIND)};
static const kpnp_field_desc usercmd_descs[] = {GS_USERCMD(GS_DESC)};
static const kpnp_field_bind usercmd_binds[] = {GS_USERCMD(GS_BIND)};
static const kpnp_field_desc sound_descs[] = {GS_SOUND(GS_DESC)};
static const kpnp_field_bind sound_binds[] = {GS_SOUND(GS_BIND)};
static const kpnp_field_desc stats_descs[] = {GS_PLAYER_STATS(GS_DESC)};
static const kpnp_field_bind stats_binds[] = {GS_PLAYER_STATS(GS_BIND)};

/* Points each of n descriptions to the binding at the same index. */
static void link_binds(kpnp_field_desc *d, const kpnp_field_bind *b, size_t n)
{
	size_t i;

	for (i = 0u; i < n; i++) {
		d[i].bind = &b[i];
	}
}

/* The most bindings a class of this test has; the mutable copies below have room for them. */
#define MAX_BINDS 64u

_Static_assert(MAX_BINDS <= KPNP_CLASS_MAX_FIELDS, "the copies stay within a class's limit");
#define SAME_LIST(d, b) \
	_Static_assert(sizeof(d) / sizeof(kpnp_field_desc) == sizeof(b) / sizeof(kpnp_field_bind) && \
	                   sizeof(d) <= sizeof(kpnp_field_desc[MAX_BINDS]), \
	               "descriptions and bindings list the same members, within the room of the copies")
SAME_LIST(entity_descs, entity_binds);
SAME_LIST(player_descs, player_binds);
SAME_LIST(usercmd_descs, usercmd_binds);
SAME_LIST(sound_descs, sound_binds);
SAME_LIST(stats_descs, stats_binds);

/* The rows of a tick inside a longer record are strided by the record, not by the state. */
_Static_assert(sizeof(gs_edict) != sizeof(gs_entity), "the record is longer than the state");
/* The stats of gs_player_stats are strided by a struct larger than one element. */
_Static_assert(sizeof(gs_stat) > GS_CT_SIZE(KPNP_CT_I16, 0u), "the stride is larger than an element");

typedef struct shape {
	const char *name;
	uint32_t id;
	uint64_t kind;
	size_t row_size;
	const kpnp_field_desc *descs;
	const kpnp_field_bind *binds;
	size_t count;
} shape;

#define SHAPE(cname, cid, ckind, row, prefix) \
	{cname, cid, ckind, sizeof(row), prefix##_descs, prefix##_binds, COUNT_OF(prefix##_descs)}

static const shape shapes[] = {
	SHAPE("kp.entity", 1u, KPNP_KIND_ENTITY, gs_entity, entity),
	SHAPE("kp.player", 2u, KPNP_KIND_PLAYER, gs_player, player),
	SHAPE("kp.sound", 3u, KPNP_KIND_EVENT, gs_sound, sound),
	SHAPE("kp.usercmd", 4u, KPNP_KIND_INPUT, gs_usercmd, usercmd),
};

enum { ENTITY = 0, PLAYER = 1, SOUND = 2, USERCMD = 3, SHAPES = (int)COUNT_OF(shapes) };

/* 7.4: the number of a table of the registry, as the declarations of game_shapes.h give it. */
typedef struct table_name {
	const char *name;
	uint64_t number;
} table_name;

static const table_name tables[] = {{"kp.models", GS_TABLE_MODELS}, {"kp.sounds", GS_TABLE_SOUNDS}};

/* ---- looking fields up ---- */

/* The name of element i of a binding: the name itself, or the name and the decimal i for an array (7.2). */
static void elem_name(const kpnp_field_bind *b, size_t i, char *out, size_t cap)
{
	if (b->count == 1u) {
		snprintf(out, cap, "%s", b->name);
	} else {
		snprintf(out, cap, "%s%u", b->name, (unsigned)i);
	}
}

typedef struct found {
	const kpnp_field_desc *desc;
	const kpnp_field_bind *bind;
	unsigned times;
} found;

/* How often a shape binds the field of this name, and the description and binding that do. */
static found find_field(const shape *s, const char *name)
{
	found f;
	size_t i;
	size_t e;
	char buf[KPNP_NAME_MAX + 8u];

	memset(&f, 0, sizeof f);
	for (i = 0u; i < s->count; i++) {
		for (e = 0u; e < s->binds[i].count; e++) {
			elem_name(&s->binds[i], e, buf, sizeof buf);
			if (strcmp(buf, name) == 0) {
				f.desc = &s->descs[i];
				f.bind = &s->binds[i];
				f.times++;
			}
		}
	}
	return f;
}

/* Whether a registry entry is a field of the shape's class: registered for its kind, for every class of the kind
   or for this one (7.4, 16). */
static bool field_of(const kpnp_reg_name *r, const shape *s)
{
	return r->what == KPNP_NAME_FIELD && r->kind == s->kind &&
	       (r->of_class == NULL || strcmp(r->of_class, s->name) == 0);
}

static size_t registered_count(const shape *s)
{
	size_t n = 0u;
	size_t i;

	for (i = 0u; i < kpnp_reg_name_count(); i++) {
		n += field_of(kpnp_reg_name_at(i), s) ? 1u : 0u;
	}
	return n;
}

static size_t elements_of(const shape *s)
{
	size_t n = 0u;
	size_t i;

	for (i = 0u; i < s->count; i++) {
		n += s->binds[i].count;
	}
	return n;
}

/* The index of the binding of this name in a list; the count when there is none. */
static size_t bind_index(const kpnp_field_bind *b, size_t n, const char *name)
{
	size_t i;

	for (i = 0u; i < n; i++) {
		if (strcmp(b[i].name, name) == 0) {
			return i;
		}
	}
	return n;
}

static bool is_integer_ctype(uint32_t ct)
{
	return ct >= KPNP_CT_I8 && ct <= KPNP_CT_U64;
}

/* ---- every registered field of a class is bound once, and nothing else ---- */

static void every_registered_field_has_a_binding(void)
{
	size_t k;
	size_t i;

	for (k = 0u; k < COUNT_OF(shapes); k++) {
		size_t want = registered_count(&shapes[k]);

		TEST_CHECK_(want > 0u, "the registry has fields for %s", shapes[k].name);
		for (i = 0u; i < kpnp_reg_name_count(); i++) {
			const kpnp_reg_name *r = kpnp_reg_name_at(i);
			found f;

			if (!field_of(r, &shapes[k])) {
				continue;
			}
			f = find_field(&shapes[k], r->name);
			TEST_CHECK_(f.times == 1u, "%s: field %s is bound %u times", shapes[k].name, r->name, f.times);
		}
		TEST_CHECK_(elements_of(&shapes[k]) == want, "%s binds %u elements, the registry has %u", shapes[k].name,
		            (unsigned)elements_of(&shapes[k]), (unsigned)want);
	}
}

/* ---- each declaration is one its registered type allows (7.4), in a member that suits the type ---- */

static bool table_matches(uint64_t number, const char *name)
{
	size_t i;

	for (i = 0u; i < COUNT_OF(tables); i++) {
		if (tables[i].number == number) {
			return name != NULL && strcmp(tables[i].name, name) == 0;
		}
	}
	return false;
}

/* The binding's part of the question: a C type that suits the registered type, the table of an index field (7.4:
   the caller checks it), and the room of a bytes member. */
static bool member_suits(const kpnp_reg_name *r, const kpnp_field_desc *d, const kpnp_field_bind *b)
{
	bool whole = is_integer_ctype(b->ctype);

	switch (r->type) {
	case KPNP_FT_INTEGER:
	case KPNP_FT_ENTITY:
		return whole;
	case KPNP_FT_REAL:
		return whole || b->ctype == KPNP_CT_F32;
	case KPNP_FT_ANGLE:
		return whole || b->ctype == KPNP_CT_F32_DEG;
	case KPNP_FT_INDEX:
		return whole && table_matches(d->param, r->table);
	case KPNP_FT_BYTES:
		return b->ctype == KPNP_CT_BYTES && d->param <= b->capacity;
	default:
		return false;
	}
}

static void declarations_fit_the_registered_types(void)
{
	size_t k;
	size_t i;

	for (k = 0u; k < COUNT_OF(shapes); k++) {
		for (i = 0u; i < kpnp_reg_name_count(); i++) {
			const kpnp_reg_name *r = kpnp_reg_name_at(i);
			found f;

			if (!field_of(r, &shapes[k])) {
				continue;
			}
			f = find_field(&shapes[k], r->name);
			if (f.desc == NULL) {
				continue; /* reported by every_registered_field_has_a_binding */
			}
			TEST_CHECK_(kpnp_reg_type_accepts((kpnp_field_type)r->type, f.desc->form, f.desc->enc, f.desc->param),
			            "%s: %s is declared form %u enc %u param %u", shapes[k].name, r->name, (unsigned)f.desc->form,
			            (unsigned)f.desc->enc, (unsigned)f.desc->param);
			TEST_CHECK_(member_suits(r, f.desc, f.bind), "%s: %s is bound as C type %u", shapes[k].name, r->name,
			            (unsigned)f.bind->ctype);
		}
	}
}

/* ---- the steps of 14.3 ---- */

typedef struct step {
	uint64_t kind;
	const char *name;
	uint64_t enc_lo;
	uint64_t enc_hi;
	uint64_t param;
	uint64_t flags;
} step;

/* Divisors and bits as the text of 14.3 lists them, all of form 0; an integer encoding is any of 0, 1 and 2 where
   the text does not say which. */
#define DIV(k, n, d, fl) {KPNP_KIND_##k, n, GS_ENC_UINT, GS_ENC_DELTA, d, fl}
#define BITS(k, n, b, fl) {KPNP_KIND_##k, n, GS_ENC_ANGLE, GS_ENC_ANGLE, b, fl}

static const step steps[] = {
	DIV(ENTITY, "origin.x", 8u, 0u),
	DIV(ENTITY, "origin.z", 8u, 0u),
	DIV(ENTITY, "old_origin.y", 8u, 0u),
	BITS(ENTITY, "angles.x", 8u, 0u),
	BITS(ENTITY, "angles.z", 8u, 0u),
	BITS(PLAYER, "viewangles.x", 16u, 0u),
	BITS(PLAYER, "viewangles.y", 16u, 0u),
	DIV(PLAYER, "viewoffset.x", 4u, 0u),
	DIV(PLAYER, "viewoffset.y", 4u, 0u),
	DIV(PLAYER, "viewoffset.z", 8192u, 0u),
	DIV(PLAYER, "kick_angles.y", 4u, 0u),
	DIV(PLAYER, "gunangles.z", 4u, 0u),
	DIV(PLAYER, "gunoffset.x", 4u, 0u),
	DIV(PLAYER, "blend.r", 255u, 0u),
	DIV(PLAYER, "blend.a", 255u, 0u),
	DIV(PLAYER, "fov", 1u, 0u),
	DIV(PLAYER, "pm.origin.y", 8u, GS_EXACT),
	DIV(PLAYER, "pm.velocity.z", 8u, GS_EXACT),
	BITS(PLAYER, "pm.delta_angles.x", 16u, GS_EXACT),
	DIV(PLAYER, "pm.type", 0u, GS_EXACT),
	DIV(PLAYER, "pm.flags", 0u, GS_EXACT),
	DIV(PLAYER, "pm.time", 0u, GS_EXACT),
	DIV(PLAYER, "pm.gravity", 0u, GS_EXACT),
	BITS(INPUT, "angles.x", 16u, 0u),
	BITS(INPUT, "angles.z", 16u, 0u),
	DIV(INPUT, "forwardmove", 0u, 0u),
	DIV(INPUT, "msec", 0u, 0u),
};

static const shape *shape_of_kind(uint64_t kind)
{
	size_t k;

	for (k = 0u; k < COUNT_OF(shapes); k++) {
		if (shapes[k].kind == kind) {
			return &shapes[k];
		}
	}
	return NULL;
}

static void the_steps_of_14_3(void)
{
	size_t i;

	for (i = 0u; i < COUNT_OF(steps); i++) {
		found f = find_field(shape_of_kind(steps[i].kind), steps[i].name);

		TEST_CHECK_(f.times == 1u, "step field %s", steps[i].name);
		if (f.desc == NULL) {
			continue;
		}
		TEST_CHECK_(f.desc->form == GS_FORM_INT && f.desc->enc >= steps[i].enc_lo && f.desc->enc <= steps[i].enc_hi &&
		                f.desc->param == steps[i].param && f.desc->flags == steps[i].flags,
		            "%s: form %u enc %u param %u flags %u", steps[i].name, (unsigned)f.desc->form,
		            (unsigned)f.desc->enc, (unsigned)f.desc->param, (unsigned)f.desc->flags);
	}
}

/* 7.4: the movement state (the player's "pm." fields and every field of the input class) is held in integer
   members at the scale it is declared at, so the library holds the wire's integer as it is. */
static void movement_state_is_held_as_it_is(void)
{
	size_t k;
	size_t i;

	for (k = 0u; k < COUNT_OF(shapes); k++) {
		const shape *s = &shapes[k];

		for (i = 0u; i < s->count; i++) {
			const kpnp_field_desc *d = &s->descs[i];
			const kpnp_field_bind *b = &s->binds[i];
			bool movement = s->kind == KPNP_KIND_INPUT ||
			                (s->kind == KPNP_KIND_PLAYER && strncmp(b->name, "pm.", 3u) == 0);
			uint64_t declared = d->enc == GS_ENC_ANGLE || d->param != 0u ? d->param : 1u;
			uint64_t held = b->scale != 0u ? b->scale : 1u;

			if (!movement) {
				continue;
			}
			TEST_CHECK_(is_integer_ctype(b->ctype) && held == declared, "%s %s: C type %u at scale %u, declared %u",
			            s->name, b->name, (unsigned)b->ctype, (unsigned)b->scale, (unsigned)d->param);
			TEST_CHECK_(s->kind == KPNP_KIND_INPUT || (d->flags & GS_EXACT) != 0u, "%s is not marked exact",
			            b->name);
		}
	}
}

/* ---- arrays and stride ---- */

static void array_and_stride(void)
{
	const shape *p = &shapes[PLAYER];
	size_t at = bind_index(p->binds, p->count, "stats.");
	const kpnp_field_bind *b;
	size_t i;

	TEST_CHECK(at < p->count);
	if (at >= p->count) {
		return;
	}
	b = &p->binds[at];
	TEST_CHECK(b->count == 32u && b->stride == GS_CT_SIZE(KPNP_CT_I16, 0u) && b->ctype == KPNP_CT_I16);
	/* the thirty-two registered names stats.0 to stats.31 come from one binding, and nothing else makes them */
	for (i = 0u; i < 32u; i++) {
		char name[16];

		snprintf(name, sizeof name, "stats.%u", (unsigned)i);
		TEST_CHECK_(find_field(p, name).times == 1u, "%s", name);
	}
	TEST_CHECK(find_field(p, "stats.32").times == 0u);
}

/* ---- each bound byte belongs to one field ---- */

#define SEEN_MAX 512u /* room for the largest row of the test */

static void mark(unsigned char seen[SEEN_MAX], size_t row_size, size_t off, size_t len, const char *what)
{
	size_t end = off + len;
	size_t i;

	TEST_CHECK_(end <= row_size, "%s lies in its row", what);
	if (end > row_size || end > SEEN_MAX) {
		return;
	}
	for (i = off; i < end; i++) {
		TEST_CHECK_(seen[i] == 0u, "%s overlaps another field at byte %u", what, (unsigned)i);
		seen[i] = 1u;
	}
}

static void no_two_fields_share_a_byte(void)
{
	size_t k;
	size_t i;
	size_t e;

	for (k = 0u; k < COUNT_OF(shapes); k++) {
		unsigned char seen[SEEN_MAX];

		memset(seen, 0, sizeof seen);
		TEST_CHECK(shapes[k].row_size <= sizeof seen);
		if (shapes[k].row_size > sizeof seen) {
			continue;
		}
		for (i = 0u; i < shapes[k].count; i++) {
			const kpnp_field_bind *b = &shapes[k].binds[i];

			for (e = 0u; e < b->count; e++) {
				mark(seen, shapes[k].row_size, b->offset + e * b->stride, GS_CT_SIZE(b->ctype, b->capacity),
				     b->name);
			}
		}
	}
}

/* ---- the bytes members: a length, then the bytes (7.3, form 2) ---- */

static void bytes_members(void)
{
	found f = find_field(&shapes[ENTITY], "lighting");

	TEST_CHECK(f.desc != NULL);
	if (f.desc == NULL) {
		return;
	}
	TEST_CHECK(f.bind->ctype == KPNP_CT_BYTES && f.bind->capacity == GS_BYTES_CAP);
	TEST_CHECK(f.desc->form == GS_FORM_BYTES && f.desc->enc == GS_ENC_BYTES && f.desc->param == GS_BYTES_CAP);
}

/* ---- the class descriptions and bindings against the calls ---- */

/* Mutable copies of the four classes: the server's descriptions and the client's bindings. */
typedef struct world {
	kpnp_class_desc cd[SHAPES];
	kpnp_class_bind cb[SHAPES];
	kpnp_field_desc fd[SHAPES][MAX_BINDS];
	kpnp_field_bind fb[SHAPES][MAX_BINDS];
} world;

/* 7.2, 8.2: the server declares each class; a client binds the kinds by class name, and the entity kind for every
   class that has it. */
static void reset(world *w)
{
	size_t k;

	memset(w, 0, sizeof *w);
	for (k = 0u; k < COUNT_OF(shapes); k++) {
		const shape *s = &shapes[k];

		memcpy(w->fd[k], s->descs, s->count * sizeof s->descs[0]);
		memcpy(w->fb[k], s->binds, s->count * sizeof s->binds[0]);
		link_binds(w->fd[k], w->fb[k], s->count);
		w->cd[k].size = sizeof w->cd[k];
		w->cd[k].id = kpnp_class_id_of(s->id);
		w->cd[k].kind = s->kind;
		w->cd[k].name = s->name;
		w->cd[k].row_size = s->row_size;
		w->cd[k].fields = w->fd[k];
		w->cd[k].field_count = s->count;
		w->cb[k].size = sizeof w->cb[k];
		w->cb[k].kind = s->kind;
		w->cb[k].class_name = k == ENTITY ? NULL : s->name;
		w->cb[k].row_size = s->row_size;
		w->cb[k].fields = w->fb[k];
		w->cb[k].field_count = s->count;
	}
}

/* The level every declaration of this test starts: a level of its own, so that each class is declared once in it. */
static const kpnp_level_desc g_level = {sizeof(kpnp_level_desc), 0u, 0u, {100000u}, "main", "m1", "Level", "kp.pmove",
	{NULL, 0u}, 0u, 0u};

/* n classes declared by a real server in a level of their own, after the tables the index fields name (7.4, 7.5:
   256 entries of up to 63 bytes each) when with_tables. */
static kpnp_result declare_in(const kpnp_class_desc *cd, size_t n, bool with_tables)
{
	kpnp_server *s = api_real_server();
	kpnp_table_desc t[COUNT_OF(tables)];
	kpnp_result r = KPNP_OK;
	size_t i;

	TEST_ASSERT(s != NULL && kpnp_server_level_begin(s, &g_level) == KPNP_OK);
	memset(t, 0, sizeof t);
	for (i = 0u; i < COUNT_OF(tables); i++) {
		t[i].size = (uint32_t)sizeof t[i];
		t[i].id = kpnp_table_id_of((uint32_t)tables[i].number);
		t[i].entries = 256u;
		t[i].length = 63u;
		t[i].name = tables[i].name;
	}
	if (with_tables) {
		r = kpnp_server_tables(s, t, COUNT_OF(tables));
	}
	if (r == KPNP_OK) {
		r = kpnp_server_classes(s, cd, n);
	}
	api_real_server_end();
	return r;
}

static kpnp_result declare(const kpnp_class_desc *cd, size_t n)
{
	return declare_in(cd, n, true);
}

/* The world as the server declares it, its index fields (form 0, encoding 4) with the tables they name
   (REQ-FNAME-004); a description whose count is broken is passed on as it is. */
static kpnp_result server(const world *w)
{
	return declare(w->cd, COUNT_OF(shapes));
}

/* Class k of the world alone, as server() declares it. */
static kpnp_result server_one(const world *w, size_t k)
{
	return declare(&w->cd[k], 1u);
}

/* n bindings given to a fresh real client: a kind and class name is bound once in a client. */
static kpnp_result client_bind(const kpnp_class_bind *cb, size_t n)
{
	kpnp_client *c = api_real_client_fresh();
	kpnp_result r;

	TEST_ASSERT(c != NULL);
	r = kpnp_client_bind(c, cb, n);
	api_real_client_end();
	return r;
}

static kpnp_result client(const world *w)
{
	return client_bind(w->cb, COUNT_OF(shapes));
}

/* The bindings given to a real demo player, which is made over the malloc adapter and destroyed with the call. */
static kpnp_result player_bind(const kpnp_class_bind *cb, size_t n)
{
	kpnp_allocator alloc;
	kpnp_limits lim;
	kpnp_demo_player_config cfg;
	kpnp_demo_player *p = NULL;
	kpnp_result r;

	kpnp_malloc_alloc_init(&alloc);
	memset(&lim, 0, sizeof lim);
	lim.size = (uint32_t)sizeof lim;
	lim.max_table_bytes = 4194304u;
	lim.max_manifest = 1048576u;
	lim.max_entities = 2048u;
	lim.max_classes = 256u;
	lim.max_tables = 64u;
	lim.max_table_entries = 65536u;
	lim.history = 32u;
	lim.max_parts = 32u;
	memset(&cfg, 0, sizeof cfg);
	cfg.size = (uint32_t)sizeof cfg;
	cfg.limits = &lim;
	cfg.alloc = &alloc;
	TEST_ASSERT(kpnp_demo_player_create(&cfg, &p) == KPNP_OK);
	r = kpnp_demo_player_bind(p, cb, n);
	kpnp_demo_player_destroy(p);
	return r;
}

/* The binding of a name in class k of the world (its description is w->fd[k] at the same index). */
static size_t at(const world *w, int k, const char *name)
{
	size_t i = bind_index(w->fb[k], shapes[k].count, name);

	TEST_ASSERT_(i < shapes[k].count, "%s binds %s", shapes[k].name, name);
	return i;
}

static void the_descriptions_pass_the_checks(void)
{
	world w;
	size_t k;

	reset(&w);
	EXPECT(server(&w), KPNP_OK);
	EXPECT(client(&w), KPNP_OK);
	EXPECT(player_bind(w.cb, COUNT_OF(shapes)), KPNP_OK);
	for (k = 0u; k < COUNT_OF(shapes); k++) {
		EXPECT(server_one(&w, k), KPNP_OK);
		EXPECT(client_bind(&w.cb[k], 1u), KPNP_OK);
	}
}

/* An array whose stride is larger than its element: the stats of gs_player_stats, one field per struct of an
   array, and a second array over the other member of the same structs. Both are accepted; the elements are apart. */
static void array_of_structs_stride(void)
{
	kpnp_field_desc fd[COUNT_OF(stats_descs) + 1u];
	kpnp_field_bind fb[COUNT_OF(stats_binds) + 1u];
	kpnp_class_desc cd;
	kpnp_class_bind cb;
	size_t s = bind_index(stats_binds, COUNT_OF(stats_binds), "stats.");

	TEST_CHECK(s < COUNT_OF(stats_binds));
	if (s >= COUNT_OF(stats_binds)) {
		return;
	}
	TEST_CHECK(stats_binds[s].stride == sizeof(gs_stat) && stats_binds[s].count == 32u);
	memcpy(fd, stats_descs, sizeof stats_descs);
	memcpy(fb, stats_binds, sizeof stats_binds);
	fb[COUNT_OF(stats_binds)] = stats_binds[s];
	fb[COUNT_OF(stats_binds)].name = "MONKEY_shown.";
	fb[COUNT_OF(stats_binds)].ctype = KPNP_CT_U8;
	fb[COUNT_OF(stats_binds)].offset = offsetof(gs_player_stats, stat) + offsetof(gs_stat, shown);
	fd[COUNT_OF(stats_descs)] = stats_descs[s];
	fd[COUNT_OF(stats_descs)].enc = GS_ENC_UINT;
	link_binds(fd, fb, COUNT_OF(fd));
	memset(&cd, 0, sizeof cd);
	cd.size = sizeof cd;
	cd.id = kpnp_class_id_of(2u);
	cd.kind = KPNP_KIND_PLAYER;
	cd.name = "kp.player";
	cd.row_size = sizeof(gs_player_stats);
	cd.fields = fd;
	cd.field_count = COUNT_OF(fd);
	memset(&cb, 0, sizeof cb);
	cb.size = sizeof cb;
	cb.kind = KPNP_KIND_PLAYER;
	cb.row_size = sizeof(gs_player_stats);
	cb.fields = fb;
	cb.field_count = COUNT_OF(fb);
	EXPECT(declare(&cd, 1u), KPNP_OK);
	EXPECT(client_bind(&cb, 1u), KPNP_OK);
	/* the second array one byte lower, over the high byte of each value: refused */
	fb[COUNT_OF(stats_binds)].offset -= 1u; /* the description points to the same binding */
	EXPECT(declare(&cd, 1u), KPNP_E_INVALID);
	EXPECT(client_bind(&cb, 1u), KPNP_E_INVALID);
}

/* An array is strided by the size of its first element and every element has that size (kpnp/kpnp.h). Each
   refusal starts from descriptions that pass, and changes one size. */
static void arrays_are_strided_by_the_first_size(void)
{
	world w;

	reset(&w);
	w.cd[0].size += 8u; /* the first element of a size the library does not take */
	EXPECT(server(&w), KPNP_E_STRUCT_SIZE);
	reset(&w);
	w.cd[3].size += 8u; /* a later element that differs from the first */
	EXPECT(server(&w), KPNP_E_STRUCT_SIZE);
	reset(&w);
	w.cb[2].size -= 4u;
	EXPECT(client(&w), KPNP_E_STRUCT_SIZE);
	reset(&w);
	w.fd[PLAYER][shapes[PLAYER].count - 1u].size = 0u; /* the last field description of one class */
	EXPECT(server(&w), KPNP_E_STRUCT_SIZE);
	reset(&w);
	w.fb[PLAYER][2].size = 0u; /* the binding a description points to */
	EXPECT(server(&w), KPNP_E_STRUCT_SIZE);
	reset(&w);
	w.fb[PLAYER][5].size -= 4u;
	EXPECT(client(&w), KPNP_E_STRUCT_SIZE);
	reset(&w);
	EXPECT(server(&w), KPNP_OK);
	EXPECT(client(&w), KPNP_OK);
}

/* A broken binding is refused by the server's declaration (whose descriptions point to the same bindings) and by
   the client's binding alike. */
static void refused(world *w, const char *what)
{
	TEST_CHECK_(server(w) == KPNP_E_INVALID, "server: %s", what);
	TEST_CHECK_(client(w) == KPNP_E_INVALID, "client: %s", what);
	reset(w);
}

/* Broken bindings are refused, each alone, so that the descriptions above pass for a reason. */
static void broken_bindings_are_refused(void)
{
	static char long_name[KPNP_NAME_MAX + 2u];
	world w;
	kpnp_field_bind *p;
	size_t stats;
	size_t parts;

	memset(long_name, 'a', sizeof long_name - 1u);
	reset(&w);
	p = w.fb[PLAYER];
	stats = at(&w, PLAYER, "stats.");
	parts = at(&w, PLAYER, "parts");
	p[3].count = 0u;
	refused(&w, "count 0");
	p[4].ctype = 0u;
	refused(&w, "C type 0");
	p[4].ctype = KPNP_CT_BYTES + 1u;
	refused(&w, "an unknown C type");
	p[5].name = NULL;
	refused(&w, "no name");
	p[5].name = "";
	refused(&w, "an empty name");
	p[5].name = long_name; /* 64 bytes: one more than a name may have */
	refused(&w, "a name too long");
	p[stats].stride = 0u;
	refused(&w, "an array with stride 0");
	p[stats].stride = 1u;
	refused(&w, "an array whose stride is less than an element");
	p[stats].name = "stats";
	refused(&w, "an array whose name does not end in '.'");
	p[parts].capacity = 0u;
	refused(&w, "a bytes member with no room");
	p[parts].offset = shapes[PLAYER].row_size - GS_CT_SIZE(KPNP_CT_BYTES, GS_BYTES_CAP) + 1u;
	refused(&w, "a member that ends past the row");
	p[stats].count = 33u;
	refused(&w, "an array that runs into the next member");
	p[1].name = p[0].name;
	refused(&w, "two fields with one name");
	p[parts].name = "stats.7";
	refused(&w, "a field with the name of an element of an array");
	p[1].offset = p[0].offset;
	refused(&w, "two names on one member");
	p[0].ctype = KPNP_CT_I32;
	refused(&w, "a member that covers its neighbour");
	p[at(&w, PLAYER, "fov")].scale = 8u;
	refused(&w, "a scale on a float member");
	w.cb[PLAYER].field_count = KPNP_CLASS_MAX_FIELDS + 1u;
	w.cd[PLAYER].field_count = KPNP_CLASS_MAX_FIELDS + 1u;
	refused(&w, "more fields than a class may have");
	w.cb[PLAYER].kind = KPNP_KIND_NONE;
	w.cd[PLAYER].kind = KPNP_KIND_NONE;
	refused(&w, "kind 0");
	EXPECT(server(&w), KPNP_OK);
	EXPECT(client(&w), KPNP_OK);
}

/* kpnp/kpnp.h, kpnp_field_bind: the scale of an integer member against the declaration. Equal: held as it is (the
   descriptions above). Different in a field that is not exact: the library converts, so the declaration is
   accepted. Different in an exact field: refused when the class is declared. Each case starts from descriptions
   that pass. */
static void the_scale_rule(void)
{
	world w;
	size_t i;

	reset(&w);
	i = at(&w, PLAYER, "pm.origin.x");
	w.fb[PLAYER][i].scale = 16u; /* exact, declared at divisor 8 */
	EXPECT(server(&w), KPNP_E_CANNOT_HOLD);
	w.fd[PLAYER][i].flags = 0u; /* the same field, not exact: converted */
	EXPECT(server(&w), KPNP_OK);
	reset(&w);
	i = at(&w, PLAYER, "pm.origin.x");
	w.fb[PLAYER][i].scale = 16u; /* a client's binding is judged against the CLASSDEF it reads, not when bound */
	EXPECT(client(&w), KPNP_OK);
	reset(&w);
	i = at(&w, PLAYER, "pm.origin.x");
	w.fb[PLAYER][i].scale = 16u; /* a misuse in another class is reported before a binding that cannot hold */
	w.cd[SOUND].rate = 1u;
	EXPECT(server(&w), KPNP_E_INVALID);
	reset(&w);
	i = at(&w, USERCMD, "angles.y");
	w.fb[USERCMD][i].scale = 12u; /* an input field is exact whatever its flags (7.4) */
	EXPECT(server(&w), KPNP_E_CANNOT_HOLD);
	reset(&w);
	i = at(&w, PLAYER, "viewoffset.x");
	w.fd[PLAYER][i].flags = GS_EXACT; /* an exact field in a float member (7.4) */
	EXPECT(server(&w), KPNP_E_CANNOT_HOLD);
	reset(&w);
	i = at(&w, ENTITY, "scale");
	w.fb[ENTITY][i].ctype = KPNP_CT_I32; /* a float of form 1 into an integer member at 1/100: converted */
	w.fb[ENTITY][i].scale = 100u;
	EXPECT(server(&w), KPNP_OK);
}

/* An angle in an integer member: held at its scale's bits, at most the member's width; with fewer bits than the
   width, sign-extended. */
static void angles_in_integer_members(void)
{
	world w;
	size_t i;

	reset(&w);
	i = at(&w, ENTITY, "angles.x"); /* declared with 8 bits, not exact */
	w.fb[ENTITY][i].ctype = KPNP_CT_I8;
	w.fb[ENTITY][i].scale = 8u; /* the member's width */
	EXPECT(server(&w), KPNP_OK);
	w.fb[ENTITY][i].ctype = KPNP_CT_I16; /* fewer bits than the width: sign-extended */
	EXPECT(server(&w), KPNP_OK);
	w.fb[ENTITY][i].scale = 16u; /* converted from 8 bits to 16 */
	EXPECT(server(&w), KPNP_OK);
	w.fb[ENTITY][i].ctype = KPNP_CT_I8; /* more bits than the member has */
	EXPECT(server(&w), KPNP_E_CANNOT_HOLD);
	w.fb[ENTITY][i].ctype = KPNP_CT_I16;
	w.fb[ENTITY][i].scale = 0u; /* no scale for an angle */
	EXPECT(server(&w), KPNP_E_CANNOT_HOLD);
}

/* kpnp/kpnp.h, Float members: an angle of encoding 3 is held in degrees (KPNP_CT_F32_DEG), never in a plain
   KPNP_CT_F32; a real field may be bound to either. */
static void angles_in_float_members(void)
{
	world w;
	size_t i;

	reset(&w);
	i = at(&w, ENTITY, "angles.y"); /* declared with 8 bits, bound in degrees */
	EXPECT(server(&w), KPNP_OK);
	w.fb[ENTITY][i].ctype = KPNP_CT_F32; /* a plain float cannot hold an angle of encoding 3 */
	EXPECT(server(&w), KPNP_E_CANNOT_HOLD);
	reset(&w);
	i = at(&w, ENTITY, "angles.y");
	w.fd[ENTITY][i].form = GS_FORM_F32; /* the same angle sent as a real (7.4: in degrees) */
	w.fd[ENTITY][i].enc = GS_ENC_F32;
	w.fd[ENTITY][i].param = 0u;
	EXPECT(server(&w), KPNP_OK);
	w.fb[ENTITY][i].ctype = KPNP_CT_F32;
	EXPECT(server(&w), KPNP_OK);
	reset(&w);
	i = at(&w, ENTITY, "origin.z"); /* a real field of form 0 in a member that holds degrees */
	w.fb[ENTITY][i].ctype = KPNP_CT_F32_DEG;
	EXPECT(server(&w), KPNP_OK);
}

/* What a member cannot hold is judged when the class is declared (7.2, 7.4), never on a later value. */
static void narrow_members(void)
{
	world w;
	size_t i;

	reset(&w);
	i = at(&w, PLAYER, "parts");
	w.fd[PLAYER][i].param = GS_BYTES_CAP + 1u; /* a greatest length beyond the room */
	EXPECT(server(&w), KPNP_E_CANNOT_HOLD);
	reset(&w);
	i = at(&w, SOUND, "volume"); /* registered from 0 to 1; declared at divisor 255 */
	w.fb[SOUND][i].ctype = KPNP_CT_U8;
	w.fb[SOUND][i].scale = 255u; /* 0 to 255 fits a byte */
	EXPECT(server(&w), KPNP_OK);
	w.fb[SOUND][i].scale = 1000u; /* 0 to 1000 does not */
	EXPECT(server(&w), KPNP_E_CANNOT_HOLD);
	reset(&w);
	i = at(&w, SOUND, "channel"); /* registered from 0 to 7 */
	w.fb[SOUND][i].ctype = KPNP_CT_I8;
	EXPECT(server(&w), KPNP_OK);
	w.fb[SOUND][i].scale = 32u; /* 0 to 224 is beyond a signed byte */
	EXPECT(server(&w), KPNP_E_CANNOT_HOLD);
	reset(&w);
	EXPECT(declare_in(w.cd, COUNT_OF(shapes), false), KPNP_E_INVALID); /* index fields, and no table declared */
	EXPECT(declare(w.cd, COUNT_OF(shapes)), KPNP_OK);
}

/* ---- rows, a view, events and a snapshot read through the same shapes ---- */

/* Entity i of a tick is at base + i * stride, for rows of the plain state and for the state inside a longer record
   of the game (base at the first state, stride the record's size). The rows pass the call's checks; a real server
   with no level then refuses the tick with KPNP_E_STATE. */
static void rows_of_a_tick(void)
{
	gs_entity plain[4];
	gs_edict edicts[4];
	kpnp_class_id cls[4];
	kpnp_rows w;
	size_t i;

	memset(plain, 0, sizeof plain);
	memset(edicts, 0, sizeof edicts);
	for (i = 0u; i < 4u; i++) {
		cls[i] = kpnp_class_id_of(i == 2u ? 0u : 1u); /* class 0: not present */
	}
	memset(&w, 0, sizeof w);
	w.size = sizeof w;
	w.base = plain;
	w.stride = sizeof(gs_entity);
	w.class_of = cls;
	w.count = 4u;
	api_real_server_end(); /* a fresh server, with no level */
	EXPECT(kpnp_server_tick(api_real_server(), kpnp_tick_of(1u), &w), KPNP_E_STATE);
	w.base = &edicts[0].s;
	w.stride = sizeof(gs_edict);
	EXPECT(kpnp_server_tick(api_real_server(), kpnp_tick_of(2u), &w), KPNP_E_STATE);
	w.count = 0u;
	w.base = NULL;
	EXPECT(kpnp_server_tick(api_real_server(), kpnp_tick_of(3u), &w), KPNP_E_STATE);
	api_real_server_end();
}

/* A view, an event, a baseline and a snapshot read through the same shapes pass the calls' checks: on a real server
   with no connection and no level begun, and a real client waiting for its answer, each call gives its real
   result: KPNP_E_CLOSED for the connection the server does not have, KPNP_E_STATE for a baseline before a level
   and for a snapshot the client does not hold. */
static void the_view_the_events_and_the_snapshot(void)
{
	static const uint8_t vis_bytes[2] = {0x0Fu, 0x01u};
	gs_player player;
	gs_sound snd;
	gs_entity ents[2];
	kpnp_class_id cls[2];
	kpnp_entity visible[2];
	kpnp_entity seen[2];
	kpnp_view v;
	kpnp_event_out ev;
	kpnp_rows_out out;

	memset(&player, 0, sizeof player);
	memset(&snd, 0, sizeof snd);
	memset(ents, 0, sizeof ents);
	visible[0] = kpnp_entity_of(2u);
	visible[1] = kpnp_entity_of(5u);
	memset(&v, 0, sizeof v);
	v.size = sizeof v;
	v.player_class = kpnp_class_id_of(2u);
	v.input_applied = kpnp_cmd_num_of(7u);
	v.player_row = &player;
	v.vis = kpnp_span_of(vis_bytes, sizeof vis_bytes);
	v.visible = visible;
	v.visible_count = 2u;
	EXPECT(kpnp_server_snapshot(api_real_server(), kpnp_conn_id_of(1u), &v), KPNP_E_CLOSED);
	memset(&ev, 0, sizeof ev);
	ev.size = sizeof ev;
	ev.cls = kpnp_class_id_of(3u);
	ev.row = &snd;
	EXPECT(kpnp_server_send_event(api_real_server(), kpnp_conn_id_of(1u), &ev), KPNP_E_CLOSED);
	EXPECT(kpnp_server_baseline(api_real_server(), kpnp_entity_of(5u), kpnp_class_id_of(1u), &ents[0]), KPNP_E_STATE);
	api_real_server_end();
	/* kpnp_client_command reads its row through the client's binding: unit.client_input gives it one */
	memset(&out, 0, sizeof out);
	out.size = sizeof out;
	out.player_row = &player;
	out.entities = seen;
	out.class_of = cls;
	out.rows = ents;
	out.row_stride = sizeof ents[0];
	out.capacity = COUNT_OF(ents);
	/* a demo player's client too */
	EXPECT(kpnp_client_snapshot_read(api_real_client(), kpnp_snap_num_of(1u), &out), KPNP_E_STATE);
	api_real_client_end();
}

TEST_LIST = {
	{"every_registered_field_has_a_binding", every_registered_field_has_a_binding},
	{"declarations_fit_the_registered_types", declarations_fit_the_registered_types},
	{"the_steps_of_14_3", the_steps_of_14_3},
	{"movement_state_is_held_as_it_is", movement_state_is_held_as_it_is},
	{"array_and_stride", array_and_stride},
	{"array_of_structs_stride", array_of_structs_stride},
	{"no_two_fields_share_a_byte", no_two_fields_share_a_byte},
	{"bytes_members", bytes_members},
	{"the_descriptions_pass_the_checks", the_descriptions_pass_the_checks},
	{"arrays_are_strided_by_the_first_size", arrays_are_strided_by_the_first_size},
	{"broken_bindings_are_refused", broken_bindings_are_refused},
	{"the_scale_rule", the_scale_rule},
	{"angles_in_integer_members", angles_in_integer_members},
	{"angles_in_float_members", angles_in_float_members},
	{"narrow_members", narrow_members},
	{"rows_of_a_tick", rows_of_a_tick},
	{"the_view_the_events_and_the_snapshot", the_view_the_events_and_the_snapshot},
	{NULL, NULL}
};
