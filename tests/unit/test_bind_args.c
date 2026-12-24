/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.bind_args: the judgement of a binding is one rule, kpnp_bind_compile's (src/codec/kpnp_bind.h), and the
   server's declaration of a class (kpnp_server_classes) gives its verdict through the endpoint's expansion of the
   public binding structs. Over every field of the classes of game_shapes.h, bound to each C type at several scales
   (and to a BYTES member of two rooms), with the field exact and not, the server declaring the class alone and
   kpnp_bind_compile on the same class give the same verdict: held, invalid, or KPNP_E_CANNOT_HOLD. The index
   fields (encoding 4) name the tables of A.2, which the server declares in each level as kpnp_test_a2.h has them
   (REQ-FNAME-004); a server judges no client's limit. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_count.h"
#include "base/kpnp_ctype.h"
#include "base/kpnp_names.h"
#include "codec/kpnp_bind.h"
#include "game_shapes.h"
#include "kpnp/kpnp.h"
#include "kpnp_malloc_alloc.h"
#include "kpnp_test_a2.h"
#include "kpnp_test_arena.h"
#include "kpnp_test_random.h"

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
static kpnp_server *g_server;

static const kpnp_level_desc g_level = {sizeof(kpnp_level_desc), 0u, 0u, {100000u}, "main", "m1", "Level", "kp.pmove",
	{NULL, 0u}, 0u, 0u};

/* A server of one connection over the malloc adapter. */
static void server_up(void)
{
	static kpnp_allocator alloc;
	static kpnp_test_random rnd;
	static kpnp_limits lim;
	kpnp_server_config c;

	kpnp_malloc_alloc_init(&alloc);
	kpnp_test_random_init(&rnd, 1u, 0u);
	memset(&lim, 0, sizeof lim);
	lim.size = (uint32_t)sizeof lim;
	lim.mtu = 1200u;
	lim.rate = kpnp_rate_of(25000u);
	lim.window = 65536u;
	lim.max_message = 65536u;
	lim.max_table_bytes = 65536u;
	lim.max_manifest = 4096u;
	lim.ack_delay = kpnp_dur_of_ms(25u);
	memset(&c, 0, sizeof c);
	c.size = (uint32_t)sizeof c;
	c.limits = &lim;
	c.alloc = &alloc;
	c.random = &rnd.port;
	c.max_connections = 1u;
	c.level_arena_budget = 0u; /* the default: the floor counts the table values */
	TEST_ASSERT(kpnp_server_create(&c, &g_server) == KPNP_OK);
}

/* A.2's tables 1 and 2 declared in the server's level, as kpnp_test_a2.h holds them. */
static void server_tables(void)
{
	static const char *const names[] = {"", "kp.models", "kp.sounds"};
	kpnp_table_desc t[KPNP_A2_TABLES];
	size_t i;

	memset(t, 0, sizeof t);
	for (i = 0u; i < KPNP_A2_TABLES; i++) {
		t[i].size = (uint32_t)sizeof t[i];
		t[i].id = g_a2.table[i + 1u].id;
		t[i].entries = g_a2.table[i + 1u].entries;
		t[i].length = g_a2.table[i + 1u].length;
		t[i].name = names[i + 1u];
	}
	TEST_ASSERT(kpnp_server_tables(g_server, t, KPNP_A2_TABLES) == KPNP_OK);
}

/* The server's verdict: the class of the one field d, bound to m at offset 0, declared alone in a new level with
   A.2's tables. */
static kpnp_result server_verdict(const shape *s, const kpnp_field_desc *d, const kpnp_field_bind *m)
{
	kpnp_field_bind b = *m;
	kpnp_field_desc f = *d;
	kpnp_class_desc c;

	b.size = (uint32_t)sizeof b;
	b.offset = 0u;
	b.count = 1u;
	b.stride = 0u;
	f.size = (uint32_t)sizeof f;
	f.bind = &b;
	memset(&c, 0, sizeof c);
	c.size = (uint32_t)sizeof c;
	c.id = kpnp_class_id_of(1u);
	c.kind = s->kind;
	c.name = s->name;
	c.row_size = ROW_BYTES;
	c.fields = &f;
	c.field_count = 1u;
	TEST_ASSERT(kpnp_server_level_begin(g_server, &g_level) == KPNP_OK);
	server_tables();
	return kpnp_server_classes(g_server, &c, 1u);
}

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
	kpnp_bind_elem e;
	kpnp_bind_src src;
	const kpnp_binding *bound = NULL;
	kpnp_result server;
	kpnp_result bind;

	server = server_verdict(s, d, m);
	memset(&e, 0, sizeof e);
	e.ctype = m->ctype;
	e.scale = m->scale;
	e.capacity = m->capacity;
	TEST_ASSERT(kpnp_name_from_cstr(m->name, &e.name) == KPNP_OK);
	memset(&src, 0, sizeof src);
	src.elems = &e;
	src.count = 1u;
	src.row_size = ROW_BYTES;
	src.client = false;
	bind = kpnp_bind_compile(cls, &src, &g_arena, &bound);
	TEST_CHECK_(server == bind,
	            "%s %s: form %u enc %u param %u flags %u, member %u scale %u room %u: server %s, bind %s", s->name,
	            m->name, (unsigned)d->form, (unsigned)d->enc, (unsigned)d->param, (unsigned)d->flags,
	            (unsigned)m->ctype, (unsigned)m->scale, (unsigned)m->capacity, kpnp_result_name(server),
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
	size_t indexed = 0u;

	kpnp_a2_init(&g_a2);
	server_up();
	for (i = 0u; i < COUNT_OF(shapes); i++) {
		for (j = 0u; j < shapes[i].count; j++) {
			const kpnp_field_bind *b = &shapes[i].binds[j];
			kpnp_field_desc d = shapes[i].descs[j];
			uint64_t flags;

			if (b->count != 1u) {
				continue;
			}
			indexed += d.form == GS_FORM_INT && d.enc == GS_ENC_INDEX ? 1u : 0u;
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
	TEST_CHECK_(indexed >= 2u, "%u index fields", (unsigned)indexed);
	kpnp_server_destroy(g_server);
	g_server = NULL;
}

TEST_LIST = {
	{"judgements_agree", judgements_agree},
	{NULL, NULL}};
