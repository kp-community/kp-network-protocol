/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.session: the session of one connection (conn/kpnp_session.h; 4.5, 4.6, 5.6, 6.5, 7.1, 7.2, 10, 11.1),
   white-box. Each case connects a pair (kpnp_test_session_pair.h) and hands one side messages whose bodies are
   built here byte by byte (kpnp_test_body.h), so that a case does not rest on the codecs the session uses. */

#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_count.h"
#include "base/kpnp_names.h"
#include "conn/kpnp_session_impl.h"
#include "kpnp/diag.h"
#include "kpnp_alloc_source.h"
#include "kpnp_test_arena.h"
#include "kpnp_test_body.h"
#include "kpnp_test_session_pair.h"
#include "kpnp_test_sweep.h"

#define T0 UINT64_C(1000000)
#define SECOND UINT64_C(1000000)

static kpnp_test_session_pair g_pair;
static kpnp_test_pair_level g_level;
static body g_body;

/* ---- time, sides, bodies ---- */

static kpnp_time_us at(uint64_t us)
{
	return kpnp_time_of(T0 + us);
}

/* The time of the next calls: the pump's too. */
static kpnp_time_us step(uint64_t us)
{
	g_pair.now = at(us);
	return g_pair.now;
}

static kpnp_msg_type ty(uint64_t v)
{
	return kpnp_msg_type_of(v);
}

static kpnp_class_id cid(uint32_t v)
{
	kpnp_class_id c;

	c.v = v;
	return c;
}

static kpnp_test_pair_side *cli(void)
{
	return &g_pair.client;
}

static kpnp_test_pair_side *srv(void)
{
	return &g_pair.server;
}

static body *fresh(void)
{
	memset(&g_body, 0, sizeof g_body);
	return &g_body;
}

static kpnp_span sp(const body *o)
{
	return kpnp_span_of(o->b, o->n);
}

static void put_cstr(body *o, const char *s)
{
	put_bytes(o, s, strlen(s));
}

/* 7.1 LEVEL: serial, flags 0, tick, player 0, game, map, title, movement, an empty move_id. */
static kpnp_span level_body(uint64_t serial, const char *game, uint64_t tick)
{
	body *o = fresh();

	put_varint(o, serial);
	put_varint(o, 0u);
	put_varint(o, tick);
	put_varint(o, 0u);
	put_text(o, game);
	put_text(o, "m1");
	put_text(o, "Level");
	put_text(o, "kp.pmove");
	put_varint(o, 0u);
	return sp(o);
}

static void class_head(body *o, uint64_t id, uint64_t kind, const char *name, size_t n)
{
	put_varint(o, id);
	put_varint(o, kind);
	put_text(o, name);
	put_varint(o, 0u);
	put_varint(o, n);
}

/* 7.2 CLASSDEF without fields. */
static kpnp_span class_body(uint64_t id, uint64_t kind, const char *name)
{
	body *o = fresh();

	class_head(o, id, kind, name, 0u);
	return sp(o);
}

/* 7.2 CLASSDEF of a class of kind 1 with n fields named names[i]: form 0, encoding 0, param 0, or with form2 form
   2, encoding 0, param 64; no flag. */
static kpnp_span entity_body(uint64_t id, const char *name, const char *const *names, size_t n, bool form2)
{
	body *o = fresh();
	size_t i;

	class_head(o, id, KPNP_KIND_ENTITY, name, n);
	for (i = 0u; i < n; i++) {
		put_text(o, names[i]);
		put_varint(o, form2 ? 2u : 0u);
		put_varint(o, 0u);
		put_varint(o, form2 ? 64u : 0u);
		put_varint(o, 0u);
	}
	return sp(o);
}

/* The class "my.thing", number 5, as entity_body writes it. */
static kpnp_span thing_body(const char *const *names, size_t n, bool form2)
{
	return entity_body(5u, "my.thing", names, n, form2);
}

static kpnp_span serial_body(uint64_t serial)
{
	body *o = fresh();

	put_varint(o, serial);
	return sp(o);
}

/* 10 COMMAND: after, then the text. */
static kpnp_span command_body(uint64_t after, const char *text)
{
	body *o = fresh();

	put_varint(o, after);
	put_cstr(o, text);
	return sp(o);
}

/* n bytes of c, after a COMMAND's "after" of 0 when after_first. */
static kpnp_span filled(size_t n, char c, bool after_first)
{
	body *o = fresh();

	if (after_first) {
		put_varint(o, 0u);
	}
	while (n-- > 0u) {
		put_byte(o, (uint8_t)c);
	}
	return sp(o);
}

/* 12.1 MANIFEST of one entry whose path is n bytes of ch. */
static kpnp_span manifest_body_of(size_t path_len, char ch)
{
	body *o = fresh();
	size_t i;

	put_varint(o, 1u);
	put_varint(o, path_len);
	for (i = 0u; i < path_len; i++) {
		put_byte(o, (uint8_t)ch);
	}
	put_varint(o, 0u);
	for (i = 0u; i < 32u; i++) {
		put_byte(o, 0u);
	}
	put_varint(o, 0u);
	return sp(o);
}

/* The same with a path of 'a'. */
static kpnp_span manifest_body(size_t path_len)
{
	return manifest_body_of(path_len, 'a');
}

/* ---- connecting ---- */

static void connect_with(const kpnp_params_config *c, const kpnp_params_config *s)
{
	TEST_ASSERT(kpnp_test_session_pair_connect(&g_pair, c, s, at(0u)) == KPNP_OK);
}

static void connect_pair(void)
{
	kpnp_params_config c = kpnp_test_pair_config(KPNP_FROM_CLIENT);
	kpnp_params_config s = kpnp_test_pair_config(KPNP_FROM_SERVER);

	connect_with(&c, &s);
}

static kpnp_result to_client(kpnp_reg_place place, uint64_t type, kpnp_span b)
{
	return kpnp_test_session_pair_recv(&g_pair, cli(), place, ty(type), b);
}

static kpnp_result to_server(kpnp_reg_place place, uint64_t type, kpnp_span b)
{
	return kpnp_test_session_pair_recv(&g_pair, srv(), place, ty(type), b);
}

/* The client has read LEVEL serial 1 (game "main") and the two classes READY needs. */
static void client_on_level_one(void)
{
	connect_pair();
	TEST_ASSERT(to_client(KPNP_PLACE_S0, KPNP_MSG_LEVEL, level_body(1u, "main", 100000u)) == KPNP_OK);
	TEST_ASSERT(to_client(KPNP_PLACE_S0, KPNP_MSG_CLASSDEF, class_body(1u, 2u, "kp.player")) ==
		KPNP_OK);
	TEST_ASSERT(to_client(KPNP_PLACE_S0, KPNP_MSG_CLASSDEF, class_body(2u, 4u, "kp.input")) ==
		KPNP_OK);
}

/* The server has sent level serial: the batch taken by its peer. */
static void server_sends_level(uint64_t serial)
{
	TEST_ASSERT(kpnp_test_pair_level_min(&g_level, serial, "main") == KPNP_OK);
	TEST_ASSERT(kpnp_session_send_level(srv()->s, &g_level.set, UINT64_MAX, g_pair.now, NULL) == KPNP_OK);
	kpnp_test_session_pair_pump(&g_pair);
}

/* x's session closed for diag: its recv said KPNP_E_PROTOCOL and a PROTO_ERROR action names diag. */
static void check_proto(const kpnp_test_pair_side *x, uint32_t diag)
{
	TEST_CHECK(x->rx_result == KPNP_E_PROTOCOL);
	TEST_CHECK_(kpnp_test_pair_proto_error(x) == diag, "diag %u, want %u", (unsigned)kpnp_test_pair_proto_error(x),
		(unsigned)diag);
}

/* ---- HELLO and PARAM ---- */

/* 4.5, REQ-HELLO-017: a first message on stream 0 that is not HELLO; a type skipped is absent and does not count. */
static void proto_hello_first(void)
{
	kpnp_params_config c = kpnp_test_pair_config(KPNP_FROM_CLIENT);
	kpnp_params_config s = kpnp_test_pair_config(KPNP_FROM_SERVER);
	const kpnp_session_action *a;
	body *o;

	TEST_ASSERT(kpnp_test_session_pair_create(&g_pair, &c, &s, at(0u)) == KPNP_OK);
	TEST_ASSERT(kpnp_session_start(srv()->s, at(0u)) == KPNP_OK);
	TEST_CHECK(to_server(KPNP_PLACE_S0, 48u, filled(3u, 'x', false)) == KPNP_OK);
	TEST_CHECK(srv()->act_n == 0u);
	o = fresh();
	put_varint(o, 3u);
	put_varint(o, 2u);
	put_varint(o, 3000u);
	TEST_CHECK(to_server(KPNP_PLACE_S0, KPNP_MSG_PARAM, sp(o)) == KPNP_E_PROTOCOL);
	check_proto(srv(), KPNP_DIAG_HELLO_FIRST);
	a = &srv()->acts[0];
	TEST_CHECK(a->code == KPNP_E_PROTOCOL && a->has_msg_type && a->msg_type.v == KPNP_MSG_PARAM);
	TEST_CHECK(a->body.n == kpnp_diag_info_of(KPNP_DIAG_HELLO_FIRST)->text.n);
}

/* 4.5, REQ-HELLO-019: a second HELLO. */
static void proto_hello_second(void)
{
	body *o;

	connect_pair();
	o = fresh();
	put_varint(o, 1u);
	put_varint(o, 1u);
	put_varint(o, 1u);
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_HELLO, sp(o)) == KPNP_E_PROTOCOL);
	check_proto(cli(), KPNP_DIAG_HELLO_SECOND);
}

/* 4.5, REQ-HELLO-018: a HELLO body over 4096 bytes. */
static void proto_hello_size(void)
{
	kpnp_params_config c = kpnp_test_pair_config(KPNP_FROM_CLIENT);
	kpnp_params_config s = kpnp_test_pair_config(KPNP_FROM_SERVER);
	body *o;

	TEST_ASSERT(kpnp_test_session_pair_create(&g_pair, &c, &s, at(0u)) == KPNP_OK);
	TEST_ASSERT(kpnp_session_start(srv()->s, at(0u)) == KPNP_OK);
	o = fresh();
	put_varint(o, 1u);
	put_varint(o, 1u);
	put_varint(o, 1u);
	while (o->n < KPNP_HELLO_BODY_MAX + 1u) {
		put_byte(o, 'a');
	}
	TEST_CHECK(to_server(KPNP_PLACE_S0, KPNP_MSG_HELLO, sp(o)) == KPNP_E_PROTOCOL);
	check_proto(srv(), KPNP_DIAG_HELLO_SIZE);
}

/* 4.6, REQ-TERM-001: a PARAM the reader refuses (rate twice). */
static void proto_param_bad(void)
{
	body *o;

	connect_pair();
	o = fresh();
	put_varint(o, 3u);
	put_varint(o, 2u);
	put_varint(o, 3000u);
	put_varint(o, 3u);
	put_varint(o, 2u);
	put_varint(o, 3000u);
	TEST_CHECK(to_server(KPNP_PLACE_S0, KPNP_MSG_PARAM, sp(o)) == KPNP_E_PROTOCOL);
	check_proto(srv(), KPNP_DIAG_PARAM_BAD);
}

static const kpnp_session_action *action_of(const kpnp_test_pair_side *x, kpnp_session_action_kind kind)
{
	size_t i;

	for (i = 0u; i < x->act_n; i++) {
		if (x->acts[i].kind == kind) {
			return &x->acts[i];
		}
	}
	return NULL;
}

/* 4.5, 4.6, REQ-RATE-010: the peer's HELLO and each new rate go to delivery; a rate below 2500 reads as 2500. */
static void param_peer_rate_action(void)
{
	kpnp_params_config c = kpnp_test_pair_config(KPNP_FROM_CLIENT);
	kpnp_params_config s = kpnp_test_pair_config(KPNP_FROM_SERVER);
	const kpnp_session_action *a;
	const kpnp_session_event *ev;
	body *o;

	c.own.mtu = 1000u;
	TEST_ASSERT(kpnp_test_session_pair_create(&g_pair, &c, &s, at(0u)) == KPNP_OK);
	TEST_ASSERT(kpnp_session_start(cli()->s, at(0u)) == KPNP_OK && kpnp_session_start(srv()->s, at(0u)) == KPNP_OK);
	kpnp_test_session_pair_pump(&g_pair);
	a = action_of(srv(), KPNP_SACT_PEER_HELLO);
	TEST_ASSERT(a != NULL);
	TEST_CHECK(a->peer_limits.mtu == 1000u && !a->has_msg_type);
	TEST_CHECK(action_of(cli(), KPNP_SACT_PEER_HELLO) != NULL);
	kpnp_test_session_pair_clear(&g_pair);
	o = fresh();
	put_varint(o, 3u);
	put_varint(o, 2u);
	put_varint(o, 2000u);
	TEST_CHECK(to_server(KPNP_PLACE_S0, KPNP_MSG_PARAM, sp(o)) == KPNP_OK);
	a = action_of(srv(), KPNP_SACT_PEER_RATE);
	TEST_ASSERT(a != NULL);
	TEST_CHECK(a->peer_rate.v == 2500u);
	ev = kpnp_test_pair_last_event(srv(), KPNP_SESEV_PARAM);
	TEST_ASSERT(ev != NULL);
	TEST_CHECK(ev->param.has_rate && !ev->param.has_snap_interval);
}

/* ---- LEVEL ---- */

/* 7.1, REQ-LEVEL-007: the first serial is 1, each next one more. */
static void proto_level_serial(void)
{
	connect_pair();
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_LEVEL, level_body(2u, "main", 100000u)) == KPNP_E_PROTOCOL);
	check_proto(cli(), KPNP_DIAG_LEVEL_SERIAL);
	connect_pair();
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_LEVEL, level_body(1u, "main", 100000u)) == KPNP_OK);
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_LEVEL, level_body(1u, "main", 100000u)) == KPNP_E_PROTOCOL);
	check_proto(cli(), KPNP_DIAG_LEVEL_SERIAL);
}

/* 7.1, REQ-LEVEL-014: the game directory of every LEVEL is that of the first. */
static void proto_level_gamedir(void)
{
	connect_pair();
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_LEVEL, level_body(1u, "main", 100000u)) == KPNP_OK);
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_LEVEL, level_body(2u, "main", 50000u)) == KPNP_OK);
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_LEVEL, level_body(3u, "other", 50000u)) == KPNP_E_PROTOCOL);
	check_proto(cli(), KPNP_DIAG_LEVEL_GAMEDIR);
}

/* 7.1, REQ-LEVEL-008: a tick outside 1000 to 1000000, and a body cut short. */
static void proto_level_bad(void)
{
	connect_pair();
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_LEVEL, level_body(1u, "main", 999u)) == KPNP_E_PROTOCOL);
	check_proto(cli(), KPNP_DIAG_LEVEL_BAD);
	connect_pair();
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_LEVEL, level_body(1u, "main", 1000001u)) == KPNP_E_PROTOCOL);
	check_proto(cli(), KPNP_DIAG_LEVEL_BAD);
	connect_pair();
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_LEVEL, serial_body(1u)) == KPNP_E_PROTOCOL);
	check_proto(cli(), KPNP_DIAG_LEVEL_BAD);
}

/* 7.1, REQ-LEVEL-006: a LEVEL drops the classes of the level before, and their storage. */
static void level_resets_level_arena(void)
{
	kpnp_session_field_info info;
	const kpnp_session_event *ev;
	const kpnp_level *lv;

	client_on_level_one();
	TEST_CHECK(kpnp_arena_used(&cli()->level) > 0u);
	TEST_CHECK(kpnp_session_class_field(cli()->s, cid(2u), 0u, &info) == KPNP_EMPTY);
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_LEVEL, level_body(2u, "main", 100000u)) == KPNP_OK);
	TEST_CHECK(kpnp_arena_used(&cli()->level) == 0u);
	TEST_CHECK(kpnp_session_class_field(cli()->s, cid(2u), 0u, &info) == KPNP_E_STATE);
	ev = kpnp_test_pair_last_event(cli(), KPNP_SESEV_LEVEL);
	TEST_ASSERT(ev != NULL);
	lv = ev->level;
	TEST_CHECK(ev->serial.v == 2u && lv != NULL && lv->title.n == 5u && memcmp(lv->title.p, "Level", 5u) == 0);
	/* the numbers and names are free again */
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_CLASSDEF, class_body(2u, 4u, "kp.input")) ==
		KPNP_OK);
}

/* ---- CLASSDEF ---- */

typedef struct classdef_case {
	uint64_t id;
	uint64_t kind;
	const char *name;
} classdef_case;

/* 7.2, 7.6, REQ-CLASS-006, -007, -009, REQ-LIMIT-007, REQ-TERM-001: a number twice, a name twice, a second kind
   4, a number of zero, a CLASSDEF before any LEVEL and one past the client's max_classes. */
static void proto_classdef(void)
{
	static const classdef_case cases[] = {
		{1u, 1u, "my.other"},  /* the number of kp.player */
		{9u, 1u, "kp.player"}, /* its name */
		{9u, 4u, "my.input"},  /* a second class of kind 4 */
		{0u, 1u, "my.zero"},
	};
	kpnp_params_config c = kpnp_test_pair_config(KPNP_FROM_CLIENT);
	kpnp_params_config s = kpnp_test_pair_config(KPNP_FROM_SERVER);
	size_t i;

	for (i = 0u; i < COUNT_OF(cases); i++) {
		client_on_level_one();
		TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_CLASSDEF, class_body(cases[i].id, cases[i].kind,
			cases[i].name)) == KPNP_E_PROTOCOL);
		check_proto(cli(), KPNP_DIAG_CLASS_BAD);
		TEST_MSG("case %u", (unsigned)i);
	}
	connect_pair();
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_CLASSDEF, class_body(1u, 2u, "kp.player")) ==
		KPNP_E_PROTOCOL);
	check_proto(cli(), KPNP_DIAG_CLASS_BAD);
	c.own.max_classes = 1u;
	connect_with(&c, &s);
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_LEVEL, level_body(1u, "main", 100000u)) == KPNP_OK);
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_CLASSDEF, class_body(1u, 2u, "kp.player")) ==
		KPNP_OK);
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_CLASSDEF, class_body(2u, 4u, "kp.input")) ==
		KPNP_E_PROTOCOL);
	check_proto(cli(), KPNP_DIAG_DECL_LIMIT); /* 7.6: a limit the client stated */
}

static kpnp_bind_elem g_elems[2];
static kpnp_session_class_bind g_binds[2];

static kpnp_bind_elem elem(const char *name, uint32_t ctype, size_t offset, size_t capacity)
{
	kpnp_bind_elem e;

	memset(&e, 0, sizeof e);
	e.ctype = ctype;
	e.offset = offset;
	e.capacity = capacity;
	TEST_ASSERT(kpnp_name_from_cstr(name, &e.name) == KPNP_OK);
	return e;
}

/* A binding of every class of kind 1 to one member, field xa, at offset 0. */
static void bind_kind1(uint32_t ctype, size_t capacity)
{
	g_elems[0] = elem("xa", ctype, 0u, capacity);
	memset(g_binds, 0, sizeof g_binds);
	g_binds[0].kind = KPNP_KIND_ENTITY;
	g_binds[0].any_name = true;
	g_binds[0].elems = g_elems;
	g_binds[0].count = 1u;
	g_binds[0].row_size = 64u;
	TEST_ASSERT(kpnp_session_set_binds(cli()->s, g_binds, 1u) == KPNP_OK);
}

/* kpnp/kpnp.h "Cannot hold, on a client": a class the binding cannot hold is kept unbound, with a DIAG, the level
   arena holding no more than for an unbound class, and the session goes on. */
static void classdef_cannot_hold_diag(void)
{
	static const char *const names[] = {"xa"};
	const kpnp_session_event *ev;
	const kpnp_session_action *a;
	size_t used;

	connect_pair();
	bind_kind1(KPNP_CT_BYTES, 10u); /* form 2 of up to 64 bytes in 10 */
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_LEVEL, level_body(1u, "main", 100000u)) == KPNP_OK);
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_CLASSDEF, thing_body(names, 1u, true)) ==
		KPNP_OK);
	a = action_of(cli(), KPNP_SACT_DIAG);
	TEST_ASSERT(a != NULL);
	TEST_CHECK(a->diag == KPNP_DIAG_CANNOT_HOLD_CLASS && a->code == KPNP_E_CANNOT_HOLD &&
		a->msg_type.v == KPNP_MSG_CLASSDEF);
	ev = kpnp_test_pair_last_event(cli(), KPNP_SESEV_CLASS);
	TEST_ASSERT(ev != NULL);
	TEST_CHECK(!ev->bound && ev->cls != NULL && cli()->rx_result == KPNP_OK);
	/* bindings are fixed once a LEVEL is read */
	TEST_CHECK(kpnp_session_set_binds(cli()->s, g_binds, 1u) == KPNP_E_STATE);
	/* what the compiler took before it refused is given back: the class takes what it takes with no binding */
	used = kpnp_arena_used(&cli()->level);
	connect_pair();
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_LEVEL, level_body(1u, "main", 100000u)) == KPNP_OK);
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_CLASSDEF, thing_body(names, 1u, true)) == KPNP_OK);
	TEST_CHECK(kpnp_arena_used(&cli()->level) == used);
	/* a binding the compiler refuses for the host's fault (two members on one byte): unbound too, the same code */
	connect_pair();
	bind_kind1(KPNP_CT_U8, 0u);
	g_elems[1] = elem("xb", KPNP_CT_U8, 0u, 0u);
	g_binds[0].count = 2u;
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_LEVEL, level_body(1u, "main", 100000u)) == KPNP_OK);
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_CLASSDEF, thing_body(names, 1u, false)) == KPNP_OK);
	a = action_of(cli(), KPNP_SACT_DIAG);
	TEST_ASSERT(a != NULL);
	TEST_CHECK(a->diag == KPNP_DIAG_CANNOT_HOLD_CLASS && a->code == KPNP_E_CANNOT_HOLD && cli()->rx_result == KPNP_OK);
	ev = kpnp_test_pair_last_event(cli(), KPNP_SESEV_CLASS);
	TEST_ASSERT(ev != NULL);
	TEST_CHECK(!ev->bound);
}

/* 7.2: each field of a declared class with whether the binding holds it; past the last field KPNP_EMPTY, a class
   not declared KPNP_E_STATE. */
static void class_field_reports_bound(void)
{
	static const char *const names[] = {"xa", "xb"};
	kpnp_session_field_info info;
	const kpnp_session_event *ev;

	connect_pair();
	bind_kind1(KPNP_CT_U8, 0u);
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_LEVEL, level_body(1u, "main", 100000u)) == KPNP_OK);
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_CLASSDEF, thing_body(names, 2u, false)) ==
		KPNP_OK);
	ev = kpnp_test_pair_last_event(cli(), KPNP_SESEV_CLASS);
	TEST_ASSERT(ev != NULL);
	TEST_CHECK(ev->bound);
	TEST_CHECK(kpnp_session_class_field(cli()->s, cid(5u), 0u, &info) == KPNP_OK);
	TEST_CHECK(info.bound && info.def.name.len == 2u && memcmp(info.def.name.text, "xa", 2u) == 0);
	TEST_CHECK(kpnp_session_class_field(cli()->s, cid(5u), 1u, &info) == KPNP_OK);
	TEST_CHECK(!info.bound && info.def.form == 0u);
	TEST_CHECK(kpnp_session_class_field(cli()->s, cid(5u), 2u, &info) == KPNP_EMPTY);
	TEST_CHECK(kpnp_session_class_field(cli()->s, cid(6u), 0u, &info) == KPNP_E_STATE);
	TEST_CHECK(kpnp_session_class_field(srv()->s, cid(5u), 0u, &info) == KPNP_E_STATE);
}

/* ---- MANIFEST ---- */

/* 12.1, REQ-MANIFEST-002: a path of 127 bytes is read, one of 128 is a protocol error. */
static void proto_manifest_path_128(void)
{
	connect_pair();
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_LEVEL, level_body(1u, "main", 100000u)) == KPNP_OK);
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_MANIFEST, manifest_body(127u)) == KPNP_OK);
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_MANIFEST, manifest_body(128u)) == KPNP_E_PROTOCOL);
	check_proto(cli(), KPNP_DIAG_MANIFEST_BAD);
	/* before any LEVEL */
	connect_pair();
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_MANIFEST, manifest_body(1u)) == KPNP_E_PROTOCOL);
	check_proto(cli(), KPNP_DIAG_MANIFEST_BAD);
}

/* 12.1, REQ-MANIFEST-008: the MANIFEST bodies of one level within the client's max_manifest; a LEVEL starts the
   count again. */
static void manifest_over_max(void)
{
	kpnp_params_config c = kpnp_test_pair_config(KPNP_FROM_CLIENT);
	kpnp_params_config s = kpnp_test_pair_config(KPNP_FROM_SERVER);
	size_t one = manifest_body(10u).n;

	c.own.max_manifest = (uint32_t)(2u * one);
	connect_with(&c, &s);
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_LEVEL, level_body(1u, "main", 100000u)) == KPNP_OK);
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_MANIFEST, manifest_body(10u)) == KPNP_OK);
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_LEVEL, level_body(2u, "main", 100000u)) == KPNP_OK);
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_MANIFEST, manifest_body_of(10u, 'b')) == KPNP_OK);
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_MANIFEST, manifest_body_of(10u, 'c')) == KPNP_OK);
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_MANIFEST, manifest_body_of(10u, 'd')) == KPNP_E_PROTOCOL);
	check_proto(cli(), KPNP_DIAG_MANIFEST_BAD);
}

/* ---- READY and ENTER ---- */

/* 11.1, REQ-SIGNON-005: a READY of another serial is ignored, tested before the classes; so is a repeat. */
static void ready_stale_ignored(void)
{
	connect_pair();
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_LEVEL, level_body(1u, "main", 100000u)) == KPNP_OK);
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_READY, serial_body(2u)) == KPNP_OK);
	TEST_CHECK(kpnp_test_pair_diags(cli(), KPNP_DIAG_STALE_SIGNON) == 1u);
	TEST_CHECK(kpnp_test_pair_events(cli(), KPNP_SESEV_READY) == 0u && cli()->rx_result == KPNP_OK);
	client_on_level_one();
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_READY, serial_body(1u)) == KPNP_OK);
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_READY, serial_body(1u)) == KPNP_OK);
	TEST_CHECK(kpnp_test_pair_events(cli(), KPNP_SESEV_READY) == 1u);
	TEST_CHECK(kpnp_test_pair_diags(cli(), KPNP_DIAG_STALE_SIGNON) == 1u);
}

/* 7.2, REQ-CLASS-018: a READY of the current level without a class of kind 2 and one of kind 4. */
static void proto_ready_without_classes(void)
{
	connect_pair();
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_LEVEL, level_body(1u, "main", 100000u)) == KPNP_OK);
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_CLASSDEF, class_body(2u, 4u, "kp.input")) ==
		KPNP_OK);
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_READY, serial_body(1u)) == KPNP_E_PROTOCOL);
	check_proto(cli(), KPNP_DIAG_READY_CLASSES);
	/* a serial cut short: code 16 */
	connect_pair();
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_READY, kpnp_span_of(NULL, 0u)) == KPNP_E_PROTOCOL);
	check_proto(cli(), KPNP_DIAG_STREAM_MALFORMED);
}

/* 11.1, REQ-SIGNON-006: an ENTER of another serial is ignored, and so is a repeat. */
static void enter_stale_ignored(void)
{
	connect_pair();
	server_sends_level(1u);
	TEST_CHECK(to_server(KPNP_PLACE_S0, KPNP_MSG_ENTER, serial_body(2u)) == KPNP_OK);
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_ENTER) == 0u);
	TEST_CHECK(to_server(KPNP_PLACE_S0, KPNP_MSG_ENTER, serial_body(1u)) == KPNP_OK);
	TEST_CHECK(to_server(KPNP_PLACE_S0, KPNP_MSG_ENTER, serial_body(1u)) == KPNP_OK);
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_ENTER) == 1u);
	TEST_CHECK(kpnp_test_pair_diags(srv(), KPNP_DIAG_STALE_SIGNON) == 2u && srv()->rx_result == KPNP_OK);
}

/* 6.5, 11.1, REQ-SIGNON-006: before the first LEVEL no serial is current, so the server ignores ENTER 0 and a
   client may not send it; a serial that is not a varint is a protocol error. A server's own READY is sent with the
   whole level, so an ENTER before it is the sign-on state's case alone. */
static void enter_zero_ignored(void)
{
	connect_pair();
	TEST_CHECK(kpnp_session_send_enter(cli()->s, kpnp_level_serial_of(0u), step(1u)) == KPNP_E_STATE);
	TEST_CHECK(to_server(KPNP_PLACE_S0, KPNP_MSG_ENTER, serial_body(0u)) == KPNP_OK);
	TEST_CHECK(kpnp_test_pair_diags(srv(), KPNP_DIAG_STALE_SIGNON) == 1u && srv()->ev_n == 0u);
	connect_pair();
	TEST_CHECK(to_server(KPNP_PLACE_S0, KPNP_MSG_ENTER, kpnp_span_of("\x80", 1u)) == KPNP_E_PROTOCOL);
	check_proto(srv(), KPNP_DIAG_STREAM_MALFORMED);
}

/* ---- level-prefixed messages ---- */

static kpnp_span prefixed(uint64_t serial)
{
	body *o = fresh();

	put_varint(o, serial);
	put_byte(o, 7u);
	return sp(o);
}

/* 6.5, REQ-MSG-006: before the first LEVEL every level-prefixed message is discarded, whatever its serial. */
static void stale_before_first_level(void)
{
	static const uint64_t types[] = {KPNP_MSG_SNAP, KPNP_MSG_EVENT, KPNP_MSG_LEGACY, KPNP_MSG_GAMEDATA};
	size_t i;

	connect_pair();
	for (i = 0u; i < COUNT_OF(types); i++) {
		TEST_CHECK(to_client(KPNP_PLACE_D, types[i], prefixed(0u)) == KPNP_OK);
		TEST_CHECK(to_client(KPNP_PLACE_D, types[i], prefixed(1u)) == KPNP_OK);
	}
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_EVENT, prefixed(1u)) == KPNP_OK);
	TEST_CHECK(kpnp_test_pair_diags(cli(), KPNP_DIAG_STALE_LEVEL) == 2u * COUNT_OF(types) + 1u);
	TEST_CHECK(cli()->ev_n == 0u && cli()->rx_result == KPNP_OK);
	/* a malformed serial is not discarded: code 16, before the first LEVEL too */
	TEST_CHECK(to_client(KPNP_PLACE_D, KPNP_MSG_SNAP, kpnp_span_of("\x80\x00", 2u)) == KPNP_E_PROTOCOL);
	check_proto(cli(), KPNP_DIAG_STREAM_MALFORMED);
}

/* 10, 9.5, REQ-INPUT-004, REQ-CEVENT-002: a server discards INPUT and CEVENT not of the last LEVEL it sent. */
static void server_discards_stale_input_cevent(void)
{
	connect_pair();
	server_sends_level(1u);
	server_sends_level(2u);
	kpnp_test_session_pair_clear(&g_pair);
	TEST_CHECK(to_server(KPNP_PLACE_D, KPNP_MSG_INPUT, prefixed(1u)) == KPNP_OK);
	TEST_CHECK(to_server(KPNP_PLACE_D, KPNP_MSG_CEVENT, prefixed(1u)) == KPNP_OK);
	TEST_CHECK(to_server(KPNP_PLACE_S0, KPNP_MSG_CEVENT, prefixed(3u)) == KPNP_OK);
	TEST_CHECK(kpnp_test_pair_diags(srv(), KPNP_DIAG_STALE_LEVEL) == 3u);
	TEST_CHECK(to_server(KPNP_PLACE_D, KPNP_MSG_INPUT, kpnp_span_of("\x02\x00\x00\x00", 4u)) == KPNP_OK);
	TEST_CHECK(to_server(KPNP_PLACE_D, KPNP_MSG_CEVENT, prefixed(2u)) == KPNP_OK);
	TEST_CHECK(kpnp_test_pair_diags(srv(), KPNP_DIAG_STALE_LEVEL) == 3u && srv()->rx_result == KPNP_OK);
}

/* ---- side, place, unknown types ---- */

typedef struct refuse_case {
	bool to_cli;
	kpnp_reg_place place;
	uint64_t type;
	uint32_t diag;
} refuse_case;

/* 6.5, REQ-MSG-004, -005: a core type from the wrong side or in the wrong place is a protocol error with the
   diagnostic the frame rule gives. The unknown types (an odd one refused, an even one skipped) show the session
   takes the frame rule's answer; the rule itself, REQ-UNKNOWN-001 and -002, is unit.frame's and unit.delivery's. */
static void proto_wrong_side_place_unknown(void)
{
	static const refuse_case cases[] = {
		{true, KPNP_PLACE_D, KPNP_MSG_INPUT, KPNP_DIAG_WRONG_SIDE},
		{false, KPNP_PLACE_S0, KPNP_MSG_LEVEL, KPNP_DIAG_WRONG_SIDE},
		{true, KPNP_PLACE_S0, KPNP_MSG_SNAP, KPNP_DIAG_WRONG_PLACE},
		{false, KPNP_PLACE_D, KPNP_MSG_COMMAND, KPNP_DIAG_WRONG_PLACE},
		{true, KPNP_PLACE_S0, 43u, KPNP_DIAG_UNKNOWN_TYPE},
		{false, KPNP_PLACE_D, 65u, KPNP_DIAG_UNKNOWN_TYPE},
	};
	size_t i;

	for (i = 0u; i < COUNT_OF(cases); i++) {
		kpnp_test_pair_side *x = cases[i].to_cli ? cli() : srv();

		connect_pair();
		TEST_CHECK(kpnp_test_session_pair_recv(&g_pair, x, cases[i].place, ty(cases[i].type), prefixed(1u)) ==
			KPNP_E_PROTOCOL);
		check_proto(x, cases[i].diag);
		TEST_MSG("case %u", (unsigned)i);
	}
	connect_pair();
	TEST_CHECK(to_client(KPNP_PLACE_S0, 48u, prefixed(1u)) == KPNP_OK);
	TEST_CHECK(to_client(KPNP_PLACE_D, 64u, prefixed(1u)) == KPNP_OK);
	TEST_CHECK(cli()->act_n == 0u && cli()->ev_n == 0u);
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_STREAM, prefixed(1u)) == KPNP_E_INVALID);
	TEST_CHECK(to_client((kpnp_reg_place)3, KPNP_MSG_SNAP, prefixed(1u)) == KPNP_E_INVALID);
}

/* ---- COMMAND and USERINFO ---- */

/* 10, REQ-INPUT-005: a COMMAND text over 1023 bytes, a USERINFO over 511, a zero byte. */
static void proto_command_long(void)
{
	connect_pair();
	TEST_CHECK(to_server(KPNP_PLACE_S0, KPNP_MSG_COMMAND, filled(1023u, 'a', true)) == KPNP_OK);
	TEST_CHECK(to_server(KPNP_PLACE_S0, KPNP_MSG_COMMAND, filled(1024u, 'a', true)) == KPNP_E_PROTOCOL);
	check_proto(srv(), KPNP_DIAG_CONTROL_BAD);
	connect_pair();
	TEST_CHECK(to_server(KPNP_PLACE_S0, KPNP_MSG_COMMAND, kpnp_span_of("\x00" "a\x00" "b", 4u)) == KPNP_E_PROTOCOL);
	check_proto(srv(), KPNP_DIAG_CONTROL_BAD);
}

static void proto_userinfo_long(void)
{
	connect_pair();
	TEST_CHECK(to_server(KPNP_PLACE_S0, KPNP_MSG_USERINFO, filled(511u, 'u', false)) == KPNP_OK);
	TEST_CHECK(to_server(KPNP_PLACE_S0, KPNP_MSG_USERINFO, filled(512u, 'u', false)) == KPNP_E_PROTOCOL);
	check_proto(srv(), KPNP_DIAG_CONTROL_BAD);
}

static size_t texts_are(const char *const *want, size_t n)
{
	size_t i;
	size_t k = 0u;

	for (i = 0u; i < srv()->ev_n && k < n; i++) {
		const kpnp_session_event *e = &srv()->evs[i].e;

		if ((e->kind == KPNP_SESEV_COMMAND || e->kind == KPNP_SESEV_USERINFO) && e->text.n == strlen(want[k]) &&
		    memcmp(e->text.p, want[k], e->text.n) == 0) {
			k++;
		}
	}
	return k;
}

/* 10, REQ-INPUT-008: a COMMAND waits for its "after" command; one after 0 is acted on at once. */
static void command_hold_after(void)
{
	const kpnp_session_event *ev;

	connect_pair();
	TEST_CHECK(to_server(KPNP_PLACE_S0, KPNP_MSG_COMMAND, command_body(0u, "now")) == KPNP_OK);
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_COMMAND) == 1u);
	TEST_CHECK(to_server(KPNP_PLACE_S0, KPNP_MSG_COMMAND, command_body(5u, "later")) == KPNP_OK);
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_COMMAND) == 1u);
	TEST_CHECK(kpnp_session_note_applied(srv()->s, kpnp_cmd_num_of(4u), step(10u)) == KPNP_OK);
	kpnp_test_session_pair_drain(srv());
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_COMMAND) == 1u);
	TEST_CHECK(kpnp_session_note_applied(srv()->s, kpnp_cmd_num_of(5u), step(20u)) == KPNP_OK);
	kpnp_test_session_pair_drain(srv());
	ev = kpnp_test_pair_last_event(srv(), KPNP_SESEV_COMMAND);
	TEST_ASSERT(ev != NULL);
	TEST_CHECK(ev->after.v == 5u && ev->text.n == 5u && memcmp(ev->text.p, "later", 5u) == 0);
	/* applied only rises */
	TEST_CHECK(kpnp_session_note_applied(srv()->s, kpnp_cmd_num_of(1u), step(30u)) == KPNP_OK);
	TEST_CHECK(to_server(KPNP_PLACE_S0, KPNP_MSG_COMMAND, command_body(5u, "again")) == KPNP_OK);
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_COMMAND) == 3u);
	TEST_CHECK(kpnp_session_note_applied(cli()->s, kpnp_cmd_num_of(1u), step(40u)) == KPNP_E_INVALID);
}

/* 10, REQ-INPUT-008: a wait ends at one second: held at 0.999999 s, released at 1.000000 s. */
static void command_hold_deadline(void)
{
	connect_pair();
	TEST_CHECK(kpnp_session_wake(srv()->s).v == UINT64_MAX);
	(void)step(100u);
	TEST_CHECK(to_server(KPNP_PLACE_S0, KPNP_MSG_COMMAND, command_body(9u, "wait")) == KPNP_OK);
	TEST_CHECK(kpnp_session_wake(srv()->s).v == at(100u + SECOND).v);
	TEST_CHECK(kpnp_session_tick(srv()->s, step(100u + SECOND - 1u)) == KPNP_OK);
	kpnp_test_session_pair_drain(srv());
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_COMMAND) == 0u);
	TEST_CHECK(kpnp_session_tick(srv()->s, step(100u + SECOND)) == KPNP_OK);
	kpnp_test_session_pair_drain(srv());
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_COMMAND) == 1u);
	TEST_CHECK(kpnp_session_wake(srv()->s).v == UINT64_MAX);
}

/* 10: stream 0 in its order: a held COMMAND holds back the USERINFO and the COMMAND after 0 behind it. */
static void command_fifo_order(void)
{
	static const char *const want[] = {"first", "\\name\\b", "third"};
	body *o;

	connect_pair();
	TEST_CHECK(to_server(KPNP_PLACE_S0, KPNP_MSG_COMMAND, command_body(9u, "first")) == KPNP_OK);
	o = fresh();
	put_cstr(o, "\\name\\b");
	TEST_CHECK(to_server(KPNP_PLACE_S0, KPNP_MSG_USERINFO, sp(o)) == KPNP_OK);
	TEST_CHECK(to_server(KPNP_PLACE_S0, KPNP_MSG_COMMAND, command_body(0u, "third")) == KPNP_OK);
	TEST_CHECK(srv()->ev_n == 0u);
	TEST_CHECK(kpnp_session_note_applied(srv()->s, kpnp_cmd_num_of(9u), step(5u)) == KPNP_OK);
	kpnp_test_session_pair_drain(srv());
	TEST_CHECK(srv()->ev_n == 3u && texts_are(want, 3u) == 3u);
	TEST_CHECK(srv()->evs[1].e.kind == KPNP_SESEV_USERINFO && srv()->evs[1].e.after.v == 0u);
}

/* 10: a full queue lets its head go early; nothing is dropped, and the texts stay whole. */
static void command_fifo_overflow_releases_head(void)
{
	char text[8];
	size_t i;

	connect_pair();
	for (i = 0u; i < 16u; i++) {
		(void)snprintf(text, sizeof text, "c%02u", (unsigned)i);
		TEST_CHECK(to_server(KPNP_PLACE_S0, KPNP_MSG_COMMAND, command_body(100u, text)) == KPNP_OK);
	}
	TEST_CHECK(srv()->ev_n == 0u);
	TEST_CHECK(to_server(KPNP_PLACE_S0, KPNP_MSG_COMMAND, command_body(100u, "c16")) == KPNP_OK);
	TEST_CHECK(srv()->ev_n == 1u && srv()->evs[0].e.text.n == 3u && memcmp(srv()->evs[0].text, "c00", 3u) == 0);
	TEST_CHECK(kpnp_test_pair_diags(srv(), KPNP_DIAG_COMMAND_RATE) == 0u);
	TEST_CHECK(kpnp_session_note_applied(srv()->s, kpnp_cmd_num_of(100u), step(5u)) == KPNP_OK);
	kpnp_test_session_pair_drain(srv());
	TEST_ASSERT(srv()->ev_n == 17u);
	for (i = 0u; i < 17u; i++) {
		(void)snprintf(text, sizeof text, "c%02u", (unsigned)i);
		TEST_CHECK(srv()->evs[i].e.text.n == 3u && memcmp(srv()->evs[i].text, text, 3u) == 0);
		TEST_MSG("event %u", (unsigned)i);
	}
}

/* 10, REQ-INPUT-007: at most KPNP_SESSION_CMD_PER_SEC COMMAND messages a second; more are ignored with a DIAG;
   USERINFO does not count. */
static void command_rate_cap(void)
{
	size_t i;

	connect_pair();
	for (i = 0u; i < KPNP_SESSION_CMD_PER_SEC + 1u; i++) {
		TEST_CHECK(to_server(KPNP_PLACE_S0, KPNP_MSG_USERINFO, filled(3u, 'u', false)) == KPNP_OK);
		TEST_CHECK(to_server(KPNP_PLACE_S0, KPNP_MSG_COMMAND, command_body(0u, "say x")) == KPNP_OK);
	}
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_COMMAND) == KPNP_SESSION_CMD_PER_SEC);
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_USERINFO) == KPNP_SESSION_CMD_PER_SEC + 1u);
	TEST_CHECK(kpnp_test_pair_diags(srv(), KPNP_DIAG_COMMAND_RATE) == 1u && srv()->rx_result == KPNP_OK);
	(void)step(SECOND);
	TEST_CHECK(to_server(KPNP_PLACE_S0, KPNP_MSG_COMMAND, command_body(0u, "say y")) == KPNP_OK);
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_COMMAND) == KPNP_SESSION_CMD_PER_SEC + 1u);
}

/* 10: the text of a COMMAND is game text. A client sends the commands of protocol 32's sign-on and file transfer,
   with a byte from 0x80 on before the word or quotes around it, like any other text (KPNP_OK), and the server gives
   each to its game as a COMMAND event with the text byte for byte, counting nothing. A server does not send a
   COMMAND (KPNP_E_INVALID). */
static void command_text_any_words(void)
{
	static const char *const texts[] = {"new", "configstrings", "baselines 1", "begin 3", "download a.bsp", "nextdl",
		"download5 x", "nextdl2", ("\xff" "begin 5"), "\"begin\"", "New"};
	size_t i;

	connect_pair();
	for (i = 0u; i < COUNT_OF(texts); i++) {
		kpnp_span t = kpnp_span_of(texts[i], strlen(texts[i]));

		TEST_CHECK(kpnp_session_send_command(cli()->s, kpnp_cmd_num_of(0u), t, step(1u + i)) == KPNP_OK);
		kpnp_test_session_pair_pump(&g_pair);
	}
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_COMMAND) == COUNT_OF(texts));
	TEST_CHECK(srv()->ev_n == COUNT_OF(texts) && texts_are(texts, COUNT_OF(texts)) == COUNT_OF(texts));
	TEST_CHECK(kpnp_test_pair_diags(srv(), KPNP_DIAG_FORBIDDEN_CMD) == 0u && srv()->rx_result == KPNP_OK);
	/* the same time is fine for the client, so the server's refusal is for its side, not for the time */
	TEST_CHECK(kpnp_session_send_command(cli()->s, kpnp_cmd_num_of(0u), kpnp_span_of("say", 3u),
		step(COUNT_OF(texts) + 1u)) == KPNP_OK);
	TEST_CHECK(kpnp_session_send_command(srv()->s, kpnp_cmd_num_of(0u), kpnp_span_of("say", 3u),
		step(COUNT_OF(texts) + 1u)) == KPNP_E_INVALID);
}

/* 10, REQ-INPUT-007: the rate limit counts every COMMAND, whatever its words: of KPNP_SESSION_CMD_PER_SEC + 1
   COMMANDs of "begin" in one second the last is ignored with a DIAG. */
static void command_rate_any_words(void)
{
	size_t i;

	connect_pair();
	for (i = 0u; i < KPNP_SESSION_CMD_PER_SEC + 1u; i++) {
		TEST_CHECK(to_server(KPNP_PLACE_S0, KPNP_MSG_COMMAND, command_body(0u, "begin")) == KPNP_OK);
	}
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_COMMAND) == KPNP_SESSION_CMD_PER_SEC);
	TEST_CHECK(kpnp_test_pair_diags(srv(), KPNP_DIAG_COMMAND_RATE) == 1u && srv()->rx_result == KPNP_OK);
	TEST_CHECK(kpnp_test_pair_diags(srv(), KPNP_DIAG_FORBIDDEN_CMD) == 0u);
}

/* ---- close reasons ---- */

static kpnp_close_reason why(uint64_t v)
{
	return kpnp_close_reason_of(v);
}

/* 5.6, 4.7: the reasons 5.6 defines, and those of an active extension's block. */
static void close_reason_allowed(void)
{
	kpnp_params_config c = kpnp_test_pair_config(KPNP_FROM_CLIENT);
	kpnp_params_config s = kpnp_test_pair_config(KPNP_FROM_SERVER);
	kpnp_param_ext ext;
	uint64_t v;

	memset(&ext, 0, sizeof ext);
	TEST_ASSERT(kpnp_ext_name_parse(kpnp_span_of("KP_DRAFT_BEE_1", 14u), &ext.name) == KPNP_OK);
	ext.needs_block = true;
	c.ext = &ext;
	c.ext_count = 1u;
	s.ext = &ext;
	s.ext_count = 1u;
	connect_with(&c, &s);
	for (v = 0u; v <= KPNP_CLOSE_CANNOT_HOLD; v++) {
		TEST_CHECK(kpnp_session_close_reason_allowed(cli()->s, why(v)));
	}
	TEST_CHECK(!kpnp_session_close_reason_allowed(cli()->s, why(8u)));
	TEST_CHECK(!kpnp_session_close_reason_allowed(srv()->s, why(63u)));
	TEST_CHECK(kpnp_session_close_reason_allowed(srv()->s, why(64u)));
	TEST_CHECK(kpnp_session_close_reason_allowed(cli()->s, why(95u)));
	TEST_CHECK(!kpnp_session_close_reason_allowed(cli()->s, why(96u)));
	connect_pair();
	TEST_CHECK(!kpnp_session_close_reason_allowed(srv()->s, why(64u)));
}

/* 5.6, REQ-CLOSE-009: a client reads a reason it does not know as 1; a server reports what it read. */
static void map_peer_close(void)
{
	connect_pair();
	TEST_CHECK(kpnp_session_map_peer_close(cli()->s, why(6u)).v == 6u);
	TEST_CHECK(kpnp_session_map_peer_close(cli()->s, why(7u)).v == 7u);
	TEST_CHECK(kpnp_session_map_peer_close(cli()->s, why(8u)).v == KPNP_CLOSE_PROTOCOL);
	TEST_CHECK(kpnp_session_map_peer_close(cli()->s, why(64u)).v == KPNP_CLOSE_PROTOCOL);
	TEST_CHECK(kpnp_session_map_peer_close(cli()->s, why(UINT64_MAX)).v == KPNP_CLOSE_PROTOCOL);
	TEST_CHECK(kpnp_session_map_peer_close(srv()->s, why(8u)).v == 8u);
}

/* ---- the rules of the interface ---- */

/* Draining: a call while an action, event or batch waits is KPNP_E_STATE and changes nothing; time only goes
   forward. */
static void drain_contract(void)
{
	kpnp_session_action a;
	kpnp_param_update u;

	memset(&u, 0, sizeof u);
	u.has_rate = true;
	u.rate = kpnp_rate_of(30000u);
	connect_pair();
	TEST_CHECK(kpnp_session_send_param(cli()->s, &u, step(1u)) == KPNP_OK);
	TEST_CHECK(kpnp_session_send_param(cli()->s, &u, step(2u)) == KPNP_E_STATE);
	TEST_CHECK(kpnp_session_tick(cli()->s, step(2u)) == KPNP_E_STATE);
	TEST_CHECK(kpnp_session_next_action(cli()->s, &a) == KPNP_OK && a.kind == KPNP_SACT_SEND_S0);
	TEST_CHECK(kpnp_session_next_action(cli()->s, &a) == KPNP_E_STATE);
	TEST_CHECK(kpnp_session_send_param(cli()->s, &u, step(3u)) == KPNP_OK);
	kpnp_test_session_pair_drain(cli());
	/* the server's batch waits like an action */
	TEST_ASSERT(kpnp_test_pair_level_min(&g_level, 1u, "main") == KPNP_OK);
	TEST_CHECK(kpnp_session_send_level(srv()->s, &g_level.set, UINT64_MAX, step(4u), NULL) == KPNP_OK);
	TEST_CHECK(kpnp_session_recv(srv()->s, KPNP_PLACE_S0, ty(KPNP_MSG_ENTER), serial_body(1u), step(5u)) ==
		KPNP_E_STATE);
	kpnp_test_session_pair_drain(srv());
	TEST_CHECK(srv()->sent_n == 4u && srv()->sent[3].v == KPNP_MSG_READY);
	TEST_CHECK(kpnp_session_tick(srv()->s, step(3u)) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_session_tick(srv()->s, step(6u)) == KPNP_OK);
	TEST_CHECK(kpnp_session_start(srv()->s, step(6u)) == KPNP_E_STATE);
	/* a refused call takes no time */
	TEST_CHECK(kpnp_session_send_param(cli()->s, NULL, step(10u)) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_session_tick(cli()->s, step(5u)) == KPNP_OK);
}

/* REQ-TERM-001: after a protocol error the session takes nothing more; its actions can still be taken. */
static void dead_after_proto_error(void)
{
	kpnp_session_action a;
	kpnp_param_update u;

	memset(&u, 0, sizeof u);
	u.has_rate = true;
	u.rate = kpnp_rate_of(30000u);
	connect_pair();
	TEST_CHECK(to_server(KPNP_PLACE_S0, KPNP_MSG_COMMAND, command_body(9u, "held")) == KPNP_OK);
	TEST_CHECK(kpnp_session_recv(srv()->s, KPNP_PLACE_S0, ty(KPNP_MSG_LEVEL), serial_body(1u), step(1u)) ==
		KPNP_E_PROTOCOL);
	TEST_CHECK(kpnp_session_next_action(srv()->s, &a) == KPNP_OK && a.kind == KPNP_SACT_PROTO_ERROR);
	TEST_CHECK(a.diag == KPNP_DIAG_WRONG_SIDE && a.code == KPNP_E_PROTOCOL);
	TEST_CHECK(kpnp_session_next_action(srv()->s, &a) == KPNP_E_STATE);
	TEST_CHECK(kpnp_session_recv(srv()->s, KPNP_PLACE_S0, ty(KPNP_MSG_ENTER), serial_body(0u), step(2u)) ==
		KPNP_E_CLOSED);
	TEST_CHECK(kpnp_session_tick(srv()->s, step(2u + SECOND)) == KPNP_E_CLOSED);
	TEST_CHECK(kpnp_session_send_param(srv()->s, &u, step(2u + SECOND)) == KPNP_E_CLOSED);
	TEST_CHECK(kpnp_session_note_applied(srv()->s, kpnp_cmd_num_of(9u), step(2u + SECOND)) == KPNP_E_CLOSED);
	TEST_CHECK(kpnp_session_wake(srv()->s).v == UINT64_MAX);
	TEST_CHECK(kpnp_session_params(srv()->s) != NULL && kpnp_session_signon(srv()->s) != NULL);
}

/* 7.1, 7.2, 7.6, REQ-CLASS-017, REQ-LEVEL-004: what a server's level may not be, refused before anything is sent.
   A refusal that leaves the connection as it was (a kind twice, a serial or game directory off) comes before the
   client's limits (KPNP_E_LIMIT, which the endpoint turns into a close). */
static void send_level_refusals(void)
{
	kpnp_params_config c = kpnp_test_pair_config(KPNP_FROM_CLIENT);
	kpnp_params_config s = kpnp_test_pair_config(KPNP_FROM_SERVER);

	c.own.max_classes = 2u;
	connect_with(&c, &s);
	kpnp_test_pair_level_init(&g_level, 1u, "main");
	TEST_ASSERT(kpnp_test_pair_level_class(&g_level, 2u, KPNP_KIND_INPUT, "kp.input") == KPNP_OK);
	TEST_CHECK(kpnp_session_send_level(srv()->s, &g_level.set, UINT64_MAX, step(1u), NULL) == KPNP_E_STATE);
	TEST_ASSERT(kpnp_test_pair_level_class(&g_level, 3u, KPNP_KIND_INPUT, "my.input") == KPNP_OK);
	TEST_ASSERT(kpnp_test_pair_level_class(&g_level, 1u, KPNP_KIND_PLAYER, "kp.player") == KPNP_OK);
	/* three classes over max_classes 2, two of them of kind 4: the kinds are judged first */
	TEST_CHECK(kpnp_session_send_level(srv()->s, &g_level.set, UINT64_MAX, step(1u), NULL) == KPNP_E_INVALID);
	g_level.set.class_count = 2u;
	TEST_CHECK(kpnp_session_send_level(srv()->s, &g_level.set, UINT64_MAX, step(1u), NULL) == KPNP_E_INVALID);
	TEST_ASSERT(kpnp_test_pair_level_min(&g_level, 2u, "main") == KPNP_OK);
	TEST_CHECK(kpnp_session_send_level(srv()->s, &g_level.set, UINT64_MAX, step(1u), NULL) == KPNP_E_INVALID);
	TEST_ASSERT(kpnp_test_pair_level_class(&g_level, 3u, KPNP_KIND_ENTITY, "my.thing") == KPNP_OK);
	TEST_CHECK(kpnp_session_send_level(srv()->s, &g_level.set, UINT64_MAX, step(1u), NULL) == KPNP_E_INVALID);
	TEST_ASSERT(kpnp_test_pair_level_min(&g_level, 1u, "main") == KPNP_OK);
	TEST_ASSERT(kpnp_test_pair_level_class(&g_level, 3u, KPNP_KIND_ENTITY, "my.thing") == KPNP_OK);
	TEST_CHECK(kpnp_session_send_level(srv()->s, &g_level.set, UINT64_MAX, step(1u), NULL) == KPNP_E_LIMIT);
	TEST_ASSERT(kpnp_test_pair_level_min(&g_level, 1u, "main") == KPNP_OK);
	g_level.level.player.v = 2048u;
	TEST_CHECK(kpnp_session_send_level(srv()->s, &g_level.set, UINT64_MAX, step(1u), NULL) == KPNP_E_LIMIT);
	TEST_CHECK(kpnp_session_send_level(cli()->s, &g_level.set, UINT64_MAX, step(1u), NULL) == KPNP_E_INVALID);
	/* a set the declaration writer refuses is refused before anything reads through it */
	TEST_ASSERT(kpnp_test_pair_level_min(&g_level, 1u, "main") == KPNP_OK);
	g_level.set.level = NULL;
	TEST_CHECK(kpnp_session_send_level(srv()->s, &g_level.set, UINT64_MAX, step(1u), NULL) == KPNP_E_INVALID);
	g_level.set.level = &g_level.level;
	g_level.set.class_at = NULL;
	TEST_CHECK(kpnp_session_send_level(srv()->s, &g_level.set, UINT64_MAX, step(1u), NULL) == KPNP_E_INVALID);
	TEST_ASSERT(kpnp_test_pair_level_min(&g_level, 1u, "main") == KPNP_OK);
	g_level.set.size++;
	TEST_CHECK(kpnp_session_send_level(srv()->s, &g_level.set, UINT64_MAX, step(1u), NULL) == KPNP_E_INVALID);
	TEST_CHECK(srv()->act_n == 0u && kpnp_signon_levels_count(kpnp_session_signon(srv()->s)) == 0u);
	server_sends_level(1u);
	TEST_ASSERT(kpnp_test_pair_level_min(&g_level, 2u, "other") == KPNP_OK);
	TEST_CHECK(kpnp_session_send_level(srv()->s, &g_level.set, UINT64_MAX, step(2u), NULL) == KPNP_E_INVALID);
}

/* ---- more of a level ---- */

/* 11.1, REQ-SIGNON-003: a client that has read LEVEL but not READY may not send ENTER, nor one of another serial,
   nor a second one; a refused ENTER queues nothing and leaves the sign-on state as it was. */
static void client_enter_waits_for_ready(void)
{
	const kpnp_signon *so;
	kpnp_session_action a;

	client_on_level_one();
	so = kpnp_session_signon(cli()->s);
	TEST_CHECK(kpnp_session_send_enter(cli()->s, kpnp_level_serial_of(1u), step(1u)) == KPNP_E_STATE);
	TEST_CHECK(kpnp_signon_phase_of(so) == KPNP_PHASE_DECLARING);
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_READY, serial_body(1u)) == KPNP_OK);
	TEST_CHECK(kpnp_session_send_enter(cli()->s, kpnp_level_serial_of(2u), step(2u)) == KPNP_E_STATE);
	TEST_CHECK(kpnp_signon_phase_of(so) == KPNP_PHASE_READY);
	TEST_CHECK(kpnp_session_next_action(cli()->s, &a) == KPNP_E_STATE);
	TEST_CHECK(kpnp_session_send_enter(cli()->s, kpnp_level_serial_of(1u), step(3u)) == KPNP_OK);
	TEST_CHECK(kpnp_signon_phase_of(so) == KPNP_PHASE_PLAYING);
	kpnp_test_session_pair_drain(cli());
	TEST_CHECK(kpnp_session_send_enter(cli()->s, kpnp_level_serial_of(1u), step(4u)) == KPNP_E_STATE);
}

/* 7.2, REQ-CLASS-013: a class declared after READY is taken. */
static void classdef_after_ready(void)
{
	client_on_level_one();
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_READY, serial_body(1u)) == KPNP_OK);
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_CLASSDEF, entity_body(7u, "my.late", NULL, 0u, false)) ==
		KPNP_OK);
	TEST_CHECK(kpnp_test_pair_events(cli(), KPNP_SESEV_CLASS) == 3u && cli()->rx_result == KPNP_OK);
}

static kpnp_bind_elem g_named[1];

/* A pair whose client has the bindings g_binds[0..n) from before its start. */
static void connect_bound(size_t n)
{
	kpnp_params_config c = kpnp_test_pair_config(KPNP_FROM_CLIENT);
	kpnp_params_config s = kpnp_test_pair_config(KPNP_FROM_SERVER);

	TEST_ASSERT(kpnp_test_session_pair_create(&g_pair, &c, &s, at(0u)) == KPNP_OK);
	TEST_ASSERT(kpnp_session_set_binds(cli()->s, g_binds, n) == KPNP_OK);
	TEST_ASSERT(kpnp_session_start(cli()->s, at(0u)) == KPNP_OK && kpnp_session_start(srv()->s, at(0u)) == KPNP_OK);
	kpnp_test_session_pair_pump(&g_pair);
	kpnp_test_session_pair_clear(&g_pair);
}

static uint32_t bound_of(uint32_t cls, size_t field)
{
	kpnp_session_field_info info;

	TEST_ASSERT(kpnp_session_class_field(cli()->s, cid(cls), field, &info) == KPNP_OK);
	return info.bound ? 1u : 0u;
}

/* 7.2: the binding that names a class goes before the one for any name of its kind. */
static void binds_named_first(void)
{
	static const char *const names[] = {"xa", "xb"};

	g_elems[0] = elem("xa", KPNP_CT_U8, 0u, 0u);
	g_named[0] = elem("xb", KPNP_CT_U8, 0u, 0u);
	memset(g_binds, 0, sizeof g_binds);
	g_binds[0].kind = KPNP_KIND_ENTITY;
	g_binds[0].any_name = true;
	g_binds[0].elems = g_elems;
	g_binds[0].count = 1u;
	g_binds[0].row_size = 64u;
	g_binds[1] = g_binds[0];
	g_binds[1].any_name = false;
	g_binds[1].elems = g_named;
	TEST_ASSERT(kpnp_name_from_cstr("my.thing", &g_binds[1].class_name) == KPNP_OK);
	connect_bound(2u);
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_LEVEL, level_body(1u, "main", 100000u)) == KPNP_OK);
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_CLASSDEF, thing_body(names, 2u, false)) == KPNP_OK);
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_CLASSDEF, entity_body(6u, "my.other", names, 2u, false)) ==
		KPNP_OK);
	TEST_CHECK(bound_of(5u, 0u) == 0u && bound_of(5u, 1u) == 1u);
	TEST_CHECK(bound_of(6u, 0u) == 1u && bound_of(6u, 1u) == 0u);
}

/* 7.2: the bindings set_binds refuses, before any LEVEL. */
static void set_binds_refusals(void)
{
	connect_pair();
	bind_kind1(KPNP_CT_U8, 0u);
	g_binds[1] = g_binds[0];
	TEST_CHECK(kpnp_session_set_binds(cli()->s, g_binds, 2u) == KPNP_E_INVALID);
	g_binds[1].kind = KPNP_KIND_PLAYER;
	TEST_CHECK(kpnp_session_set_binds(cli()->s, g_binds, 2u) == KPNP_OK);
	g_binds[1] = g_binds[0];
	g_binds[1].any_name = false;
	TEST_ASSERT(kpnp_name_from_cstr("my.thing", &g_binds[1].class_name) == KPNP_OK);
	g_binds[0] = g_binds[1];
	TEST_CHECK(kpnp_session_set_binds(cli()->s, g_binds, 2u) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_session_set_binds(cli()->s, NULL, 1u) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_session_set_binds(cli()->s, NULL, 0u) == KPNP_OK);
	g_binds[0].count = KPNP_CLASS_MAX_FIELDS + 1u;
	TEST_CHECK(kpnp_session_set_binds(cli()->s, g_binds, 1u) == KPNP_E_INVALID);
	g_binds[0].count = 1u;
	g_binds[0].elems = NULL;
	TEST_CHECK(kpnp_session_set_binds(cli()->s, g_binds, 1u) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_session_set_binds(srv()->s, NULL, 0u) == KPNP_E_INVALID);
	g_binds[0].elems = g_elems;
	g_binds[0].kind = KPNP_KIND_NONE; /* a kind 7.2 does not define */
	TEST_CHECK(kpnp_session_set_binds(cli()->s, g_binds, 1u) == KPNP_E_INVALID);
}

/* 7.2: set_binds is legal before start, and like every other call waits while an action is to be taken. */
static void set_binds_waits_for_drain(void)
{
	kpnp_params_config c = kpnp_test_pair_config(KPNP_FROM_CLIENT);
	kpnp_params_config s = kpnp_test_pair_config(KPNP_FROM_SERVER);

	TEST_ASSERT(kpnp_test_session_pair_create(&g_pair, &c, &s, at(0u)) == KPNP_OK);
	bind_kind1(KPNP_CT_U8, 0u); /* before start */
	TEST_ASSERT(kpnp_session_start(cli()->s, at(0u)) == KPNP_OK); /* its HELLO waits */
	TEST_CHECK(kpnp_session_set_binds(cli()->s, g_binds, 1u) == KPNP_E_STATE);
	kpnp_test_session_pair_drain(cli());
	TEST_CHECK(kpnp_session_set_binds(cli()->s, g_binds, 1u) == KPNP_OK);
}

/* ---- a server's level: limits, room, changes ---- */

static kpnp_tabledef g_table;
static uint8_t g_big[40000];

static kpnp_result big_table_at(void *user, size_t i, kpnp_tabledef *out)
{
	(void)user;
	(void)i;
	*out = g_table;
	return KPNP_OK;
}

static kpnp_result big_value_at(void *user, size_t i, kpnp_tableset *out)
{
	(void)user;
	(void)i;
	out->table.v = 1u;
	out->index = 0u;
	out->value = kpnp_span_of(g_big, sizeof g_big);
	return KPNP_OK;
}

/* The minimal level 1 with a table whose one value is 40000 bytes: a TABLESET body above the scratch. */
static void level_with_big_value(void)
{
	TEST_ASSERT(kpnp_test_pair_level_min(&g_level, 1u, "main") == KPNP_OK);
	memset(&g_table, 0, sizeof g_table);
	g_table.size = (uint32_t)sizeof g_table;
	g_table.id.v = 1u;
	g_table.entries = 1u;
	g_table.length = sizeof g_big;
	TEST_ASSERT(kpnp_name_from_cstr("my.big", &g_table.name) == KPNP_OK);
	memset(g_big, 'a', sizeof g_big);
	g_level.set.table_count = 1u;
	g_level.set.table_at = big_table_at;
	g_level.set.value_count = 1u;
	g_level.set.value_at = big_value_at;
}

static kpnp_result level_out(uint64_t room, uint64_t *need)
{
	return kpnp_session_send_level(srv()->s, &g_level.set, room, step(1u), need);
}

/* 6.2, 12.1, REQ-FRAME-003, REQ-MANIFEST-006: a body over the peer's max_message, and a manifest over its
   max_manifest, are E_LIMIT; a body the peer could take but the session's scratch cannot is E_NOMEM. Nothing is
   sent. */
static void send_level_dry_run_limits(void)
{
	kpnp_params_config c = kpnp_test_pair_config(KPNP_FROM_CLIENT);
	kpnp_params_config s = kpnp_test_pair_config(KPNP_FROM_SERVER);

	c.own.max_message = 4096u;
	connect_with(&c, &s);
	level_with_big_value();
	TEST_CHECK(level_out(UINT64_MAX, NULL) == KPNP_E_LIMIT);
	connect_pair();
	level_with_big_value();
	TEST_CHECK(level_out(UINT64_MAX, NULL) == KPNP_E_NOMEM);
	c = kpnp_test_pair_config(KPNP_FROM_CLIENT);
	c.own.max_manifest = 60u;
	connect_with(&c, &s);
	TEST_ASSERT(kpnp_test_pair_level_min(&g_level, 1u, "main") == KPNP_OK);
	TEST_ASSERT(kpnp_test_pair_level_file(&g_level, "maps/m1.bsp") == KPNP_OK);
	TEST_ASSERT(kpnp_test_pair_level_file(&g_level, "maps/m2.bsp") == KPNP_OK);
	TEST_CHECK(level_out(UINT64_MAX, NULL) == KPNP_E_LIMIT);
	TEST_CHECK(kpnp_signon_levels_count(kpnp_session_signon(srv()->s)) == 0u);
	g_level.set.manifest_count = 1u;
	TEST_CHECK(level_out(UINT64_MAX, NULL) == KPNP_OK);
}

static uint64_t vlen(uint64_t v)
{
	uint64_t n = 1u;

	while (v >= 0x80u) {
		v >>= 7;
		n++;
	}
	return n;
}

/* need is every body of the batch framed as 6.2 frames it, READY included; a room below it is E_BUFFER with
   nothing changed, and the batch writes the bytes counted. */
static void send_level_need_and_room(void)
{
	kpnp_session_action a;
	uint64_t need = 0u;
	uint64_t again = 0u;
	uint64_t sum = 0u;
	uint64_t last = 0u;

	connect_pair();
	TEST_ASSERT(kpnp_test_pair_level_min(&g_level, 1u, "main") == KPNP_OK);
	TEST_ASSERT(kpnp_test_pair_level_file(&g_level, "maps/m1.bsp") == KPNP_OK);
	TEST_CHECK(level_out(0u, &need) == KPNP_E_BUFFER && need > 0u);
	TEST_CHECK(level_out(need - 1u, &again) == KPNP_E_BUFFER && again == need);
	TEST_CHECK(kpnp_session_next_action(srv()->s, &a) == KPNP_E_STATE);
	TEST_CHECK(kpnp_signon_levels_count(kpnp_session_signon(srv()->s)) == 0u);
	TEST_CHECK(level_out(need, &again) == KPNP_OK && again == need);
	while (kpnp_session_next_action(srv()->s, &a) == KPNP_OK) {
		sum += vlen(a.msg_type.v) + vlen(a.body.n) + a.body.n;
		last = a.msg_type.v;
	}
	TEST_CHECK(sum == need && last == KPNP_MSG_READY);
	/* a refusal before the end of the dry run leaves need alone */
	g_level.set.size = 0u;
	TEST_CHECK(kpnp_session_send_level(srv()->s, &g_level.set, UINT64_MAX, step(2u), &again) == KPNP_E_INVALID);
	TEST_CHECK(again == need);
}

/* A set changed after send_level so that a body can no longer be written: next_action gives KPNP_E_CLOSED, the
   batch ends, and the session is dead, since the level is READY on this side. */
static void batch_set_changed(void)
{
	kpnp_param_update u;
	kpnp_session_action a;
	kpnp_result r;

	memset(&u, 0, sizeof u);
	u.has_rate = true;
	u.rate = kpnp_rate_of(30000u);
	connect_pair();
	TEST_ASSERT(kpnp_test_pair_level_min(&g_level, 1u, "main") == KPNP_OK);
	TEST_CHECK(level_out(UINT64_MAX, NULL) == KPNP_OK);
	TEST_CHECK(kpnp_session_send_param(srv()->s, &u, step(2u)) == KPNP_E_STATE);
	g_level.level.tick_usec = 5u;
	r = kpnp_session_next_action(srv()->s, &a);
	TEST_CHECK(r == KPNP_E_CLOSED);
	TEST_CHECK(kpnp_session_next_action(srv()->s, &a) == KPNP_E_STATE);
	TEST_CHECK(kpnp_session_send_param(srv()->s, &u, step(3u)) == KPNP_E_CLOSED);
	TEST_CHECK(kpnp_session_tick(srv()->s, step(3u)) == KPNP_E_CLOSED);
}

/* A class_at that answers with the class of kind 4 until its switch_at-th call, and then with another class in
   its place: a set that changes while send_level reads it. */
typedef struct turning_set {
	const kpnp_test_pair_level *l;
	size_t calls;
	size_t switch_at;
} turning_set;

static turning_set g_turn;

static kpnp_result turning_class_at(void *user, size_t i, const kpnp_class **out)
{
	turning_set *t = user;

	*out = t->l->classes[i == 1u && t->calls >= t->switch_at ? 2u : i];
	t->calls++;
	return KPNP_OK;
}

/* The minimal level 1, with a class of kind 1 kept back (classes[2]) and the set read through turning_class_at. */
static void level_turning(size_t switch_at)
{
	TEST_ASSERT(kpnp_test_pair_level_min(&g_level, 1u, "main") == KPNP_OK);
	TEST_ASSERT(kpnp_test_pair_level_class(&g_level, 3u, KPNP_KIND_ENTITY, "kp.thing") == KPNP_OK);
	g_level.set.class_count = 2u;
	g_turn.l = &g_level;
	g_turn.calls = 0u;
	g_turn.switch_at = switch_at;
	g_level.set.user = &g_turn;
	g_level.set.class_at = turning_class_at;
}

/* 7.2, 11.1: the class of kind 4 gone between send_level's checks and its commit: the sign-on state refuses READY
   once the LEVEL is taken, so the session is dead and says so (KPNP_E_CLOSED), and nothing is sent. The calls the
   checks make are counted on a first run that does not turn. */
static void send_level_dead_on_refused_ready(void)
{
	kpnp_session_action a;
	size_t checks;

	connect_pair();
	level_turning(SIZE_MAX);
	TEST_ASSERT(level_out(UINT64_MAX, NULL) == KPNP_OK);
	checks = g_turn.calls - 2u; /* the commit reads each class once more */
	connect_pair();
	level_turning(checks);
	TEST_CHECK(level_out(UINT64_MAX, NULL) == KPNP_E_CLOSED);
	TEST_CHECK(kpnp_session_next_action(srv()->s, &a) == KPNP_E_STATE);
	TEST_CHECK(kpnp_session_tick(srv()->s, step(2u)) == KPNP_E_CLOSED);
	/* the sign-on counters had moved on to the level before READY was refused */
	TEST_CHECK(kpnp_signon_levels_count(kpnp_session_signon(srv()->s)) == 1u);
	TEST_CHECK(kpnp_signon_serial(kpnp_session_signon(srv()->s)).v == 1u);
}

/* A CLASSDEF the level arena cannot hold: KPNP_E_NOMEM, the message not taken and no time taken, so a later call
   may give an earlier now than the refused one. */
static void recv_nomem_takes_no_time(void)
{
	kpnp_arena_config c = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(cli()->level_mem, 16u), NULL);

	connect_pair();
	kpnp_test_arena_start(&cli()->level);
	TEST_ASSERT(kpnp_arena_init(&cli()->level, &c) == KPNP_OK);
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_LEVEL, level_body(1u, "main", 100000u)) == KPNP_OK);
	TEST_CHECK(kpnp_session_recv(cli()->s, KPNP_PLACE_S0, ty(KPNP_MSG_CLASSDEF), class_body(1u, 2u, "kp.player"),
		step(5u)) == KPNP_E_NOMEM);
	TEST_CHECK(kpnp_session_tick(cli()->s, step(3u)) == KPNP_OK);
	TEST_CHECK(kpnp_test_pair_events(cli(), KPNP_SESEV_CLASS) == 0u);
}

/* A CLASSDEF refused for KPNP_E_NOMEM was not taken: given the room, the same CLASSDEF is taken as if it came
   first, so the level's classes are whole and its READY is read. The level arena is set up again over the same
   bytes: it held nothing then, since LEVEL keeps its texts in the session and the refused CLASSDEF was rewound. */
static void recv_nomem_retaken(void)
{
	kpnp_arena_config c = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(cli()->level_mem, 16u), NULL);
	kpnp_span player = class_body(1u, 2u, "kp.player");
	uint8_t copy[256];

	TEST_ASSERT(player.n <= sizeof copy);
	memcpy(copy, player.p, player.n);
	player = kpnp_span_of(copy, player.n);
	connect_pair();
	kpnp_test_arena_start(&cli()->level);
	TEST_ASSERT(kpnp_arena_init(&cli()->level, &c) == KPNP_OK);
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_LEVEL, level_body(1u, "main", 100000u)) == KPNP_OK);
	TEST_CHECK(kpnp_session_recv(cli()->s, KPNP_PLACE_S0, ty(KPNP_MSG_CLASSDEF), player, step(5u)) == KPNP_E_NOMEM);
	c = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(cli()->level_mem, sizeof cli()->level_mem), NULL);
	kpnp_test_arena_start(&cli()->level);
	TEST_ASSERT(kpnp_arena_init(&cli()->level, &c) == KPNP_OK);
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_CLASSDEF, player) == KPNP_OK);
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_CLASSDEF, class_body(2u, 4u, "kp.input")) == KPNP_OK);
	TEST_CHECK(kpnp_test_pair_events(cli(), KPNP_SESEV_CLASS) == 2u);
	TEST_CHECK(to_client(KPNP_PLACE_S0, KPNP_MSG_READY, serial_body(1u)) == KPNP_OK);
	TEST_CHECK(kpnp_test_pair_events(cli(), KPNP_SESEV_READY) == 1u && cli()->rx_result == KPNP_OK);
}

/* 10, REQ-INPUT-008: a message of a type the frame rule skips still lets the held messages whose wait is over go. */
static void skipped_type_releases_held(void)
{
	connect_pair();
	(void)step(100u);
	TEST_CHECK(to_server(KPNP_PLACE_S0, KPNP_MSG_COMMAND, command_body(9u, "wait")) == KPNP_OK);
	(void)step(100u + SECOND);
	TEST_CHECK(to_server(KPNP_PLACE_D, 64u, kpnp_span_of(NULL, 0u)) == KPNP_OK);
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_COMMAND) == 1u);
}

/* The draining rule keeps every ring from filling; were one full, the session would be dead and nothing queued
   overwritten. */
static void full_ring_overwrites_nothing(void)
{
	kpnp_session_action a;
	uint32_t i;

	connect_pair();
	for (i = 0u; i <= KPNP_SESSION_ACTIONS; i++) {
		(void)kpnp_session_note(srv()->s, i == 0u ? KPNP_DIAG_STALE_LEVEL : KPNP_DIAG_STALE_SIGNON, ty(KPNP_MSG_SNAP));
	}
	TEST_CHECK(kpnp_session_tick(srv()->s, step(1u)) == KPNP_E_CLOSED);
	TEST_CHECK(kpnp_session_next_action(srv()->s, &a) == KPNP_OK && a.diag == KPNP_DIAG_STALE_LEVEL);
	for (i = 1u; i < KPNP_SESSION_ACTIONS; i++) {
		TEST_CHECK(kpnp_session_next_action(srv()->s, &a) == KPNP_OK && a.diag == KPNP_DIAG_STALE_SIGNON);
	}
	TEST_CHECK(kpnp_session_next_action(srv()->s, &a) == KPNP_E_STATE);
}

/* The same for the event ring: one event past it goes nowhere, the session is dead, and every event queued
   before comes out as it was. */
static void full_event_ring_overwrites_nothing(void)
{
	kpnp_session_event e;
	uint32_t i;

	connect_pair();
	for (i = 0u; i <= KPNP_SESSION_EVENTS; i++) {
		kpnp_session_event_push(srv()->s, KPNP_SESEV_ENTER)->serial = kpnp_level_serial_of(i + 1u);
	}
	TEST_CHECK(kpnp_session_tick(srv()->s, step(1u)) == KPNP_E_CLOSED);
	for (i = 0u; i < KPNP_SESSION_EVENTS; i++) {
		TEST_CHECK(kpnp_session_next_event(srv()->s, &e) == KPNP_OK && e.serial.v == i + 1u);
	}
	TEST_CHECK(kpnp_session_next_event(srv()->s, &e) == KPNP_E_STATE);
}

/* ---- the hold queue by time ---- */

/* 10, REQ-INPUT-008: each held message waits its own second: the head goes, the next stays. */
static void command_fifo_mixed_deadlines(void)
{
	connect_pair();
	(void)step(100u);
	TEST_CHECK(to_server(KPNP_PLACE_S0, KPNP_MSG_COMMAND, command_body(9u, "a")) == KPNP_OK);
	(void)step(500000u);
	TEST_CHECK(to_server(KPNP_PLACE_S0, KPNP_MSG_COMMAND, command_body(9u, "b")) == KPNP_OK);
	TEST_CHECK(kpnp_session_tick(srv()->s, step(100u + SECOND)) == KPNP_OK);
	kpnp_test_session_pair_drain(srv());
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_COMMAND) == 1u && memcmp(srv()->evs[0].text, "a", 1u) == 0);
	TEST_CHECK(kpnp_session_wake(srv()->s).v == at(500000u + SECOND).v);
	TEST_CHECK(kpnp_session_tick(srv()->s, step(500000u + SECOND - 1u)) == KPNP_OK);
	kpnp_test_session_pair_drain(srv());
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_COMMAND) == 1u);
	TEST_CHECK(kpnp_session_tick(srv()->s, step(500000u + SECOND)) == KPNP_OK);
	kpnp_test_session_pair_drain(srv());
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_COMMAND) == 2u);
}

static void commands_at(uint64_t us, size_t n)
{
	size_t i;

	(void)step(us);
	for (i = 0u; i < n; i++) {
		TEST_CHECK(to_server(KPNP_PLACE_S0, KPNP_MSG_COMMAND, command_body(0u, "say x")) == KPNP_OK);
	}
}

/* 10, REQ-INPUT-007: at most 32 in any one second: refused at 0.999999 s after the oldest, taken at 1.000000 s;
   and the second slides: 16 at 0 s and 16 at 0.5 s leave room for 16 at 1 s, not 32. */
static void command_rate_window(void)
{
	connect_pair();
	commands_at(0u, 32u);
	commands_at(SECOND - 1u, 1u);
	TEST_CHECK(kpnp_test_pair_diags(srv(), KPNP_DIAG_COMMAND_RATE) == 1u);
	commands_at(SECOND, 1u);
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_COMMAND) == 33u);
	connect_pair();
	commands_at(0u, 16u);
	commands_at(SECOND / 2u, 16u);
	commands_at(SECOND, 17u);
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_COMMAND) == 48u);
	TEST_CHECK(kpnp_test_pair_diags(srv(), KPNP_DIAG_COMMAND_RATE) == 1u);
}

/* ---- memory ---- */

static kpnp_test_alloc g_scratch;
static kpnp_test_session_pair g_hello_src;

typedef struct sweep_arena {
	kpnp_alloc_source src;
	kpnp_arena arena;
} sweep_arena;

static void sweep_arena_init(sweep_arena *x, const kpnp_allocator *al)
{
	kpnp_arena_config cfg;

	kpnp_alloc_source_init(&x->src, al);
	cfg = kpnp_test_arena_config(1u << 20, 0u, kpnp_mspan_of(NULL, 0u), &x->src.source);
	kpnp_test_arena_start(&x->arena);
	TEST_ASSERT(kpnp_arena_init(&x->arena, &cfg) == KPNP_OK);
}

static uint8_t g_level_one[64];
static size_t g_level_one_n;
static uint8_t g_thing[64];
static size_t g_thing_n;

static void drain_all(kpnp_session *s)
{
	kpnp_session_action a;
	kpnp_session_event e;

	while (kpnp_session_next_action(s, &a) == KPNP_OK) {
	}
	while (kpnp_session_next_event(s, &e) == KPNP_OK) {
	}
}

static kpnp_span msg_body(const kpnp_test_pair_side *x)
{
	return kpnp_span_of(&x->out_bytes[x->out[0].off], x->out[0].len);
}

/* A server session: created, started, and given the client's HELLO, its answer taken. */
static kpnp_result server_steps(const kpnp_allocator *al)
{
	kpnp_params_config cfg = kpnp_test_pair_config(KPNP_FROM_SERVER);
	sweep_arena conn;
	sweep_arena level;
	kpnp_session *s = NULL;
	kpnp_result r;

	sweep_arena_init(&conn, al);
	sweep_arena_init(&level, al);
	r = kpnp_session_create(&conn.arena, &level.arena, &cfg, at(0u), &s);
	if (r == KPNP_OK) {
		r = kpnp_session_start(s, at(0u));
	}
	if (r == KPNP_OK) {
		r = kpnp_session_recv(s, KPNP_PLACE_S0, ty(KPNP_MSG_HELLO), msg_body(&g_hello_src.client), at(1u));
		drain_all(s);
	}
	kpnp_arena_release(&level.arena);
	kpnp_arena_release(&conn.arena);
	return r;
}

/* A bound CLASSDEF that does not fit leaves the level arena as it was (KPNP_E_STATE when it does not). */
static kpnp_result classdef_step(kpnp_session *s, kpnp_arena *level)
{
	size_t before = kpnp_arena_used(level);
	kpnp_result r = kpnp_session_recv(s, KPNP_PLACE_S0, ty(KPNP_MSG_CLASSDEF), kpnp_span_of(g_thing, g_thing_n),
		at(3u));

	drain_all(s);
	return r == KPNP_E_NOMEM && kpnp_arena_used(level) != before ? KPNP_E_STATE : r;
}

/* A client session: created with a binding, started, given the server's HELLO, LEVEL 1 and a bound CLASSDEF. */
static kpnp_result client_steps(const kpnp_allocator *al)
{
	kpnp_params_config cfg = kpnp_test_pair_config(KPNP_FROM_CLIENT);
	sweep_arena conn;
	sweep_arena level;
	kpnp_session *s = NULL;
	kpnp_result r;

	sweep_arena_init(&conn, al);
	sweep_arena_init(&level, al);
	r = kpnp_session_create(&conn.arena, &level.arena, &cfg, at(0u), &s);
	if (r == KPNP_OK && kpnp_session_set_binds(s, g_binds, 1u) == KPNP_OK) {
		r = kpnp_session_start(s, at(0u));
		drain_all(s);
	}
	if (r == KPNP_OK) {
		r = kpnp_session_recv(s, KPNP_PLACE_S0, ty(KPNP_MSG_HELLO), msg_body(&g_hello_src.server), at(1u));
		drain_all(s);
	}
	if (r == KPNP_OK) {
		r = kpnp_session_recv(s, KPNP_PLACE_S0, ty(KPNP_MSG_LEVEL), kpnp_span_of(g_level_one, g_level_one_n),
			at(2u));
		drain_all(s);
	}
	if (r == KPNP_OK) {
		r = classdef_step(s, &level.arena);
	}
	kpnp_arena_release(&level.arena);
	kpnp_arena_release(&conn.arena);
	return r;
}

static kpnp_result session_scenario(void *ctx, const kpnp_allocator *al, const kpnp_random *rnd)
{
	kpnp_result r = server_steps(al);

	(void)ctx;
	(void)rnd;
	return r == KPNP_OK ? client_steps(al) : r;
}

static bool gives_up(void *ctx, size_t failed_call, kpnp_result r)
{
	(void)ctx;
	return r == (failed_call == 0u ? KPNP_OK : KPNP_E_NOMEM);
}

/* Every allocation of a server's and a client's sessions fails in its turn, through creation, the HELLOs, LEVEL and
   a bound CLASSDEF, and leaves nothing behind; a CLASSDEF that does not fit leaves the level arena as it was. */
static void create_sweep_alloc(void)
{
	static const char *const names[] = {"xa"};
	kpnp_params_config c = kpnp_test_pair_config(KPNP_FROM_CLIENT);
	kpnp_params_config s = kpnp_test_pair_config(KPNP_FROM_SERVER);
	kpnp_test_sweep_case sweep;
	kpnp_test_sweep_result res;
	kpnp_span b;

	TEST_ASSERT(kpnp_test_session_pair_create(&g_hello_src, &c, &s, at(0u)) == KPNP_OK);
	TEST_ASSERT(kpnp_session_start(g_hello_src.client.s, at(0u)) == KPNP_OK);
	TEST_ASSERT(kpnp_session_start(g_hello_src.server.s, at(0u)) == KPNP_OK);
	kpnp_test_session_pair_drain(&g_hello_src.client);
	TEST_ASSERT(g_hello_src.client.out_n == 1u);
	TEST_ASSERT(kpnp_test_session_pair_recv(&g_hello_src, &g_hello_src.server, KPNP_PLACE_S0, ty(KPNP_MSG_HELLO),
		msg_body(&g_hello_src.client)) == KPNP_OK);
	TEST_ASSERT(g_hello_src.server.out_n == 1u);
	b = level_body(1u, "main", 100000u);
	memcpy(g_level_one, b.p, b.n);
	g_level_one_n = b.n;
	b = thing_body(names, 1u, false);
	memcpy(g_thing, b.p, b.n);
	g_thing_n = b.n;
	g_elems[0] = elem("xa", KPNP_CT_U8, 0u, 0u);
	memset(g_binds, 0, sizeof g_binds);
	g_binds[0].kind = KPNP_KIND_ENTITY;
	g_binds[0].any_name = true;
	g_binds[0].elems = g_elems;
	g_binds[0].count = 1u;
	g_binds[0].row_size = 64u;
	memset(&sweep, 0, sizeof sweep);
	sweep.run = session_scenario;
	sweep.expect = gives_up;
	sweep.seed = 1u;
	sweep.limit = 128u;
	kpnp_test_sweep_alloc(&g_scratch, &sweep, &res);
	TEST_CHECK_(res.check.failed == 0u, "%" PRIu64 " checks failed, the first: %s", (uint64_t)res.check.failed,
		res.check.first);
	TEST_CHECK(res.calls_to_finish >= 8u && res.injected == res.calls_to_finish);
	/* no arena: nothing made */
	TEST_CHECK(kpnp_session_create(NULL, &g_pair.client.level, &c, at(0u), &g_pair.client.s) == KPNP_E_INVALID);
	TEST_CHECK(g_pair.client.s == NULL);
}

TEST_LIST = {
	{"proto_hello_first", proto_hello_first},
	{"proto_hello_second", proto_hello_second},
	{"proto_hello_size", proto_hello_size},
	{"proto_param_bad", proto_param_bad},
	{"param_peer_rate_action", param_peer_rate_action},
	{"proto_level_serial", proto_level_serial},
	{"proto_level_gamedir", proto_level_gamedir},
	{"proto_level_bad", proto_level_bad},
	{"level_resets_level_arena", level_resets_level_arena},
	{"proto_classdef", proto_classdef},
	{"classdef_cannot_hold_diag", classdef_cannot_hold_diag},
	{"class_field_reports_bound", class_field_reports_bound},
	{"proto_manifest_path_128", proto_manifest_path_128},
	{"manifest_over_max", manifest_over_max},
	{"ready_stale_ignored", ready_stale_ignored},
	{"proto_ready_without_classes", proto_ready_without_classes},
	{"enter_stale_ignored", enter_stale_ignored},
	{"enter_zero_ignored", enter_zero_ignored},
	{"stale_before_first_level", stale_before_first_level},
	{"server_discards_stale_input_cevent", server_discards_stale_input_cevent},
	{"proto_wrong_side_place_unknown", proto_wrong_side_place_unknown},
	{"proto_command_long", proto_command_long},
	{"proto_userinfo_long", proto_userinfo_long},
	{"command_hold_after", command_hold_after},
	{"command_hold_deadline", command_hold_deadline},
	{"command_fifo_order", command_fifo_order},
	{"command_fifo_overflow_releases_head", command_fifo_overflow_releases_head},
	{"command_rate_cap", command_rate_cap},
	{"command_text_any_words", command_text_any_words},
	{"command_rate_any_words", command_rate_any_words},
	{"close_reason_allowed", close_reason_allowed},
	{"map_peer_close", map_peer_close},
	{"drain_contract", drain_contract},
	{"dead_after_proto_error", dead_after_proto_error},
	{"send_level_refusals", send_level_refusals},
	{"create_sweep_alloc", create_sweep_alloc},
	{"client_enter_waits_for_ready", client_enter_waits_for_ready},
	{"classdef_after_ready", classdef_after_ready},
	{"binds_named_first", binds_named_first},
	{"set_binds_refusals", set_binds_refusals},
	{"set_binds_waits_for_drain", set_binds_waits_for_drain},
	{"send_level_dry_run_limits", send_level_dry_run_limits},
	{"send_level_need_and_room", send_level_need_and_room},
	{"batch_set_changed", batch_set_changed},
	{"send_level_dead_on_refused_ready", send_level_dead_on_refused_ready},
	{"full_event_ring_overwrites_nothing", full_event_ring_overwrites_nothing},
	{"recv_nomem_takes_no_time", recv_nomem_takes_no_time},
	{"recv_nomem_retaken", recv_nomem_retaken},
	{"skipped_type_releases_held", skipped_type_releases_held},
	{"full_ring_overwrites_nothing", full_ring_overwrites_nothing},
	{"command_fifo_mixed_deadlines", command_fifo_mixed_deadlines},
	{"command_rate_window", command_rate_window},
	{NULL, NULL}
};
