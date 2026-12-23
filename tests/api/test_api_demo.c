/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.api_demo: the demo player's calls (13) through the public interface alone: kpnp_demo_player_create, _destroy,
   _bind, _feed, _finish, _next_event and _client. The arguments each refuses before it looks at its object (NULL, a
   value out of range, a size member, a pad) are checked on objects that are no objects, and on a configuration for
   create; the results a call that passes those checks gives are checked on a player, one scenario at a time, each
   with its want below. What a player plays is unit.demo_play's. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "api_test.h"
#include "kpnp/kpnp.h"
#include "kpnp/ports.h"
#include "kpnp_malloc_alloc.h"

#define INVALID(call) EXPECT(call, KPNP_E_INVALID)

/* The result of a call whose arguments pass every check, in each scenario. Each is KPNP_E_NOT_IMPLEMENTED until the
   player is built; the result it gives then is in its comment. */
#define WANT_CREATE KPNP_E_NOT_IMPLEMENTED           /* a configuration that passes: KPNP_OK */
#define WANT_BIND_BEFORE_FEED KPNP_E_NOT_IMPLEMENTED /* bindings before the first feed: KPNP_OK */
#define WANT_FEED_FIRST KPNP_E_NOT_IMPLEMENTED       /* the first bytes of a file: KPNP_OK, *taken set */
#define WANT_FINISH KPNP_E_NOT_IMPLEMENTED           /* the end of the file: KPNP_OK */
#define WANT_NEXT_EVENT_NONE KPNP_E_NOT_IMPLEMENTED  /* a player that has been given nothing: KPNP_EMPTY */

/* One valid value of everything the calls are given, each with its size member set. */
typedef struct values {
	kpnp_limits lim;
	kpnp_allocator alloc;
	kpnp_demo_player_config cfg;
	kpnp_field_bind fbind[2];
	kpnp_class_bind cbind[2];
	kpnp_client_event cev;
	uint8_t bytes[8];
} values;

static void init_values(values *v)
{
	size_t i;

	memset(v, 0, sizeof *v);
	v->lim.size = SZ(v->lim);
	v->lim.max_table_bytes = 4194304u;
	v->lim.max_manifest = 1048576u;
	v->lim.max_entities = 2048u;
	v->lim.max_classes = 256u;
	v->lim.max_tables = 64u;
	v->lim.max_table_entries = 65536u;
	v->lim.history = 32u;
	v->lim.max_parts = 32u;
	kpnp_malloc_alloc_init(&v->alloc);
	v->cfg.size = SZ(v->cfg);
	v->cfg.limits = &v->lim;
	v->cfg.alloc = &v->alloc;
	v->cfg.level_arena_budget = (size_t)(v->lim.max_table_bytes + v->lim.max_manifest);
	for (i = 0u; i < 2u; i++) {
		v->fbind[i].size = SZ(v->fbind[i]);
		v->fbind[i].ctype = KPNP_CT_U32;
		v->fbind[i].name = i == 0u ? "health" : "armor";
		v->fbind[i].count = 1u;
		v->fbind[i].offset = i * sizeof(uint32_t);
		v->cbind[i].size = SZ(v->cbind[i]);
		v->cbind[i].kind = i == 0u ? KPNP_KIND_PLAYER : KPNP_KIND_INPUT;
		v->cbind[i].row_size = 16u;
		v->cbind[i].fields = v->fbind;
		v->cbind[i].field_count = 2u;
	}
	v->cev.size = SZ(v->cev);
}

/* kpnp/kpnp.h, Failure: an argument a call refuses is KPNP_E_INVALID or KPNP_E_STRUCT_SIZE before the object is read,
   so an object that is no object serves. */
static void arguments_refused_first(void)
{
	values v;
	kpnp_demo_player *p = api_demo();
	kpnp_demo_player *out = p;
	size_t taken = 1u;

	init_values(&v);
	INVALID(kpnp_demo_player_create(NULL, &out));
	TEST_CHECK(out == NULL);
	INVALID(kpnp_demo_player_create(&v.cfg, NULL));
	INVALID(kpnp_demo_player_bind(NULL, v.cbind, 2u));
	INVALID(kpnp_demo_player_bind(p, NULL, 1u));
	INVALID(kpnp_demo_player_feed(NULL, kpnp_span_of(v.bytes, 1u), &taken));
	INVALID(kpnp_demo_player_feed(p, kpnp_span_of(NULL, 1u), &taken));
	INVALID(kpnp_demo_player_feed(p, kpnp_span_of(v.bytes, 1u), NULL));
	INVALID(kpnp_demo_player_finish(NULL));
	INVALID(kpnp_demo_player_next_event(NULL, &v.cev));
	INVALID(kpnp_demo_player_next_event(p, NULL));
	TEST_CHECK(kpnp_demo_player_client(NULL) == NULL);
	kpnp_demo_player_destroy(NULL);
}

/* 13, 4.5: a player states only what it can hold: the members a client sends and a server sends are zero, the
   others within their ranges; an allocator is required and no random port is. */
static void create_arguments(void)
{
	values v;
	kpnp_demo_player *p = NULL;

	init_values(&v);
	/* NOLINTNEXTLINE(bugprone-sizeof-expression): the macro keeps the pointer member's own bytes */
	BAD_VALUE_CHECK(v.cfg, alloc, NULL, kpnp_demo_player_create(&v.cfg, &p), WANT_CREATE);
	/* NOLINTNEXTLINE(bugprone-sizeof-expression): the macro keeps the pointer member's own bytes */
	BAD_VALUE_CHECK(v.cfg, limits, NULL, kpnp_demo_player_create(&v.cfg, &p), WANT_CREATE);
	BAD_VALUE_CHECK(v.lim, mtu, 1200u, kpnp_demo_player_create(&v.cfg, &p), WANT_CREATE);
	BAD_VALUE_CHECK(v.lim, ack_delay, kpnp_dur_of_ms(25u), kpnp_demo_player_create(&v.cfg, &p), WANT_CREATE);
	BAD_VALUE_CHECK(v.lim, max_entities, 0u, kpnp_demo_player_create(&v.cfg, &p), WANT_CREATE);
	BAD_VALUE_CHECK(v.cfg, level_arena_budget, 1u, kpnp_demo_player_create(&v.cfg, &p), WANT_CREATE);
	BAD_VALUE_CHECK(v.cfg, pad, 1u, kpnp_demo_player_create(&v.cfg, &p), WANT_CREATE);
	SIZE_CHECK(v.cfg, kpnp_demo_player_create(&v.cfg, &p), WANT_CREATE);
	SIZE_CHECK(v.lim, kpnp_demo_player_create(&v.cfg, &p), WANT_CREATE);
	SIZE_CHECK(v.alloc, kpnp_demo_player_create(&v.cfg, &p), WANT_CREATE);
	kpnp_demo_player_destroy(p);
}

/* 7.2, 8.2: the bindings are checked as kpnp_client_bind checks them, before the object is read. */
static void bind_arguments(void)
{
	values v;
	kpnp_demo_player *p = api_demo();

	init_values(&v);
	BAD_VALUE_CHECK(v.cbind[1], class_name, "", kpnp_demo_player_bind(p, v.cbind, 2u), WANT_BIND_BEFORE_FEED);
	BAD_VALUE_CHECK(v.fbind[1], ctype, 0u, kpnp_demo_player_bind(p, v.cbind, 2u), WANT_BIND_BEFORE_FEED);
	BAD_VALUE_CHECK(v.fbind[1], pad, 1u, kpnp_demo_player_bind(p, v.cbind, 2u), WANT_BIND_BEFORE_FEED);
	SIZE_CHECK(v.fbind[1], kpnp_demo_player_bind(p, v.cbind, 2u), WANT_BIND_BEFORE_FEED);
}

/* 13: the size member of the event the caller gives next_event. */
static void next_event_arguments(void)
{
	values v;
	kpnp_demo_player *p = api_demo();

	init_values(&v);
	SIZE_CHECK(v.cev, kpnp_demo_player_next_event(p, &v.cev), WANT_NEXT_EVENT_NONE);
}

/* 13: on a player that has been given nothing, each call gives its want; the client inside it is NULL until the
   player is built. */
static void calls_on_a_new_player(void)
{
	values v;
	kpnp_demo_player *p = NULL;
	kpnp_demo_player *obj = api_demo();
	size_t taken = 0u;

	init_values(&v);
	EXPECT(kpnp_demo_player_create(&v.cfg, &p), WANT_CREATE);
	TEST_CHECK(p == NULL); /* until the player is built */
	EXPECT(kpnp_demo_player_bind(obj, v.cbind, 2u), WANT_BIND_BEFORE_FEED);
	EXPECT(kpnp_demo_player_feed(obj, kpnp_span_of(v.bytes, 4u), &taken), WANT_FEED_FIRST);
	EXPECT(kpnp_demo_player_finish(obj), WANT_FINISH);
	EXPECT(kpnp_demo_player_next_event(obj, &v.cev), WANT_NEXT_EVENT_NONE);
	TEST_CHECK(kpnp_demo_player_client(obj) == NULL);
	kpnp_demo_player_destroy(p);
}

TEST_LIST = {
	{"arguments_refused_first", arguments_refused_first},
	{"create_arguments", create_arguments},
	{"bind_arguments", bind_arguments},
	{"next_event_arguments", next_event_arguments},
	{"calls_on_a_new_player", calls_on_a_new_player},
	{NULL, NULL}
};
