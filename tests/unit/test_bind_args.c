/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.bind_args: the judgement of a binding is one rule, kept in two places: kpnp_bind_compile (src/codec/
   kpnp_bind.h) and the endpoint's argument check kpnp_args_holds (src/endpoint/kpnp_endargs.h). Over every field of
   the classes of game_shapes.h, bound to each C type at several scales (and to a BYTES member of two rooms), with
   the field exact and not, the two give the same verdict: held, or KPNP_E_CANNOT_HOLD. What needs a level's tables
   or a client's limit is not judged by the endpoint, so the tables have entries every member can count to and the
   client's limit is not given. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_count.h"
#include "base/kpnp_ctype.h"
#include "base/kpnp_names.h"
#include "codec/kpnp_bind.h"
#include "endpoint/kpnp_endargs.h"
#include "game_shapes.h"
#include "kpnp_test_a2.h"
#include "kpnp_test_arena.h"

#define ROW_BYTES 256u
#define ARENA_BYTES 65536u

static const kpnp_field_desc entity_descs[] = {GS_ENTITY(GS_DESC)};
static const kpnp_field_bind entity_binds[] = {GS_ENTITY(GS_BIND)};
static const kpnp_field_desc player_descs[] = {GS_PLAYER(GS_DESC)};
static const kpnp_field_bind player_binds[] = {GS_PLAYER(GS_BIND)};
static const kpnp_field_desc usercmd_descs[] = {GS_USERCMD(GS_DESC)};
static const kpnp_field_bind usercmd_binds[] = {GS_USERCMD(GS_BIND)};
static const kpnp_field_desc sound_descs[] = {GS_SOUND(GS_DESC)};
static const kpnp_field_bind sound_binds[] = {GS_SOUND(GS_BIND)};

typedef struct shape {
	const char *name;
	uint64_t kind;
	const kpnp_field_desc *descs;
	const kpnp_field_bind *binds;
	size_t count;
} shape;

#define SHAPE(cname, ckind, prefix) {cname, ckind, prefix##_descs, prefix##_binds, COUNT_OF(prefix##_descs)}

static const shape shapes[] = {
	SHAPE("kp.entity", KPNP_KIND_ENTITY, entity),
	SHAPE("kp.player", KPNP_KIND_PLAYER, player),
	SHAPE("kp.sound", KPNP_KIND_EVENT, sound),
	SHAPE("kp.usercmd", KPNP_KIND_INPUT, usercmd),
};

static const uint64_t scales[] = {0u, 1u, 8u, 16u, 255u, 8192u};
static const size_t rooms[] = {GS_BYTES_CAP, 8u};

static uint8_t g_block[ARENA_BYTES];
static kpnp_arena g_arena;
static kpnp_a2 g_a2;

/* The class of one field, declared as d says with the flags given; false when it does not compile. */
static bool compile_one(const shape *s, const kpnp_field_desc *d, const kpnp_field_bind *b, uint64_t flags,
                        const kpnp_class **out)
{
	kpnp_fielddef f;
	kpnp_classdef c;
	kpnp_arena_config cfg = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_block, sizeof g_block), NULL);

	memset(&f, 0, sizeof f);
	f.size = (uint32_t)sizeof f;
	f.form = d->form;
	f.enc = d->enc;
	f.param = d->param;
	f.flags = flags;
	TEST_ASSERT(kpnp_name_from_cstr(b->name, &f.name) == KPNP_OK);
	memset(&c, 0, sizeof c);
	c.size = (uint32_t)sizeof c;
	c.id = kpnp_class_id_of(1u);
	c.kind = s->kind;
	c.fields = &f;
	c.field_count = 1u;
	TEST_ASSERT(kpnp_name_from_cstr(s->name, &c.name) == KPNP_OK);
	kpnp_test_arena_start(&g_arena);
	TEST_ASSERT(kpnp_arena_init(&g_arena, &cfg) == KPNP_OK);
	return kpnp_class_compile(&c, &g_a2.env, &g_arena, out) == KPNP_OK;
}

/* The two judgements of one field in one member. */
static void agree(const shape *s, const kpnp_field_desc *d, const kpnp_class *cls, const kpnp_field_bind *m)
{
	kpnp_class_desc cd;
	kpnp_bind_elem e;
	kpnp_bind_src src;
	const kpnp_binding *bound = NULL;
	kpnp_result args;
	kpnp_result bind;

	memset(&cd, 0, sizeof cd);
	cd.kind = s->kind;
	cd.name = s->name;
	args = kpnp_args_holds(&cd, d, m);
	memset(&e, 0, sizeof e);
	e.ctype = m->ctype;
	e.scale = m->scale;
	e.capacity = m->capacity;
	TEST_ASSERT(kpnp_name_from_cstr(m->name, &e.name) == KPNP_OK);
	memset(&src, 0, sizeof src);
	src.elems = &e;
	src.count = 1u;
	src.row_size = ROW_BYTES;
	src.client = true;
	bind = kpnp_bind_compile(cls, &src, &g_arena, &bound);
	TEST_CHECK_(args == bind, "%s %s: form %u enc %u param %u flags %u, member %u scale %u room %u: args %s, bind %s",
	            s->name, m->name, (unsigned)d->form, (unsigned)d->enc, (unsigned)d->param, (unsigned)d->flags,
	            (unsigned)m->ctype, (unsigned)m->scale, (unsigned)m->capacity, kpnp_result_name(args),
	            kpnp_result_name(bind));
}

/* Each member the field could be bound to: a C type, a scale on an integer, a room on BYTES. */
static void agree_members(const shape *s, const kpnp_field_desc *d, const kpnp_class *cls, const kpnp_field_bind *b0)
{
	uint32_t ct;
	size_t k;

	for (ct = KPNP_CT_I8; ct <= KPNP_CT_BYTES; ct++) {
		for (k = 0u; k < COUNT_OF(scales); k++) {
			kpnp_field_bind m = *b0;

			m.ctype = ct;
			m.scale = kpnp_ct_is_int(ct) ? scales[k] : 0u;
			m.capacity = ct == KPNP_CT_BYTES ? rooms[k % COUNT_OF(rooms)] : 0u;
			if (!kpnp_ct_is_int(ct) && k >= COUNT_OF(rooms)) {
				continue;
			}
			agree(s, d, cls, &m);
		}
	}
}

static void judgements_agree(void)
{
	size_t i;
	size_t j;
	size_t compiled = 0u;

	kpnp_a2_init(&g_a2);
	for (i = 0u; i < COUNT_OF(shapes); i++) {
		for (j = 0u; j < shapes[i].count; j++) {
			const kpnp_field_bind *b = &shapes[i].binds[j];
			kpnp_field_desc d = shapes[i].descs[j];
			uint64_t flags;

			if (b->count != 1u) {
				continue;
			}
			for (flags = 0u; flags <= KPNP_FIELD_EXACT; flags++) {
				const kpnp_class *cls = NULL;

				d.flags = flags;
				if (!compile_one(&shapes[i], &d, b, flags, &cls)) {
					continue;
				}
				compiled++;
				agree_members(&shapes[i], &d, cls, b);
			}
		}
	}
	TEST_CHECK_(compiled > 100u, "%u fields compiled", (unsigned)compiled);
}

TEST_LIST = {
	{"judgements_agree", judgements_agree},
	{NULL, NULL}};
