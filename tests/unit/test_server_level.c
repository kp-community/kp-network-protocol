/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.server_level: the server's level (4.6, 7.1, 7.2, 11.1): the level begun, its classes, the level sent to a
   connection as LEVEL, CLASSDEF and READY, the client's ENTER, the snapshot interval, and a session that dies
   while its level is written. */

#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "conn/kpnp_delivery.h"
#include "endpoint/kpnp_server_impl.h"
#include "kpnp/codec/control.h"
#include "kpnp/codec/header.h"
#include "kpnp_test_dgram.h"
#include "server_harness.h"

static sh g;

#define NAME_FIELDS "F2345678901234567890123456789012345678901234567890123456789." /* 60 bytes: with "254", 63 */

/* ---- classes to declare ---- */

/* The row of the classes of these tests, unless a test sets another. */
#define ROW 32u

/* A class of kind 1 with fields bound as f gives them (descriptions d, n of them, each pointing to its binding), in
   a row of ROW bytes. */
static kpnp_class_desc entity_class(uint32_t id, const char *name, kpnp_field_desc *d, kpnp_field_bind *f, size_t n)
{
	kpnp_class_desc c;
	size_t i;

	for (i = 0u; i < n; i++) {
		d[i].size = (uint32_t)sizeof d[i];
		d[i].bind = &f[i];
		f[i].size = (uint32_t)sizeof f[i];
	}
	memset(&c, 0, sizeof c);
	c.size = (uint32_t)sizeof c;
	c.id = kpnp_class_id_of(id);
	c.kind = KPNP_KIND_ENTITY;
	c.name = name;
	c.row_size = ROW;
	c.fields = d;
	c.field_count = n;
	return c;
}

/* The fields the class tests use: "Count" (form 0, a U32), "Text" (form 2 of greatest length 100, in BYTES of
   room 8: the room cannot hold it) and "Model" (an index into table 1, which no level has). */
enum { F_COUNT = 0, F_TEXT = 1, F_MODEL = 2 };

static void fields_init(kpnp_field_desc *d, kpnp_field_bind *f)
{
	memset(d, 0, 3u * sizeof d[0]);
	memset(f, 0, 3u * sizeof f[0]);
	f[F_COUNT].ctype = KPNP_CT_U32;
	f[F_COUNT].name = "Count";
	f[F_COUNT].count = 1u;
	d[F_TEXT].form = 2u;
	d[F_TEXT].param = 100u;
	f[F_TEXT].ctype = KPNP_CT_BYTES;
	f[F_TEXT].name = "Text";
	f[F_TEXT].count = 1u;
	f[F_TEXT].offset = 4u;
	f[F_TEXT].capacity = 8u;
	d[F_MODEL].enc = 4u;
	d[F_MODEL].param = 1u;
	f[F_MODEL].ctype = KPNP_CT_U32;
	f[F_MODEL].name = "Model";
	f[F_MODEL].count = 1u;
	f[F_MODEL].offset = 16u;
}

/* A server with the harness's level and its least classes, and a connection that has said HELLO. */
static void connected_with_classes(sh_client *c)
{
	sh_config(&g, 2u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_classes_min(&g) == KPNP_OK);
	TEST_ASSERT(sh_connected(&g, c, 1u, 1000u) == KPNP_OK);
}

/* A new level of game directory game, with the least classes. */
static void next_level(const char *game)
{
	g.level.game = game;
	TEST_ASSERT(sh_level(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_classes_min(&g) == KPNP_OK);
}

/* The slot of connection c, or NULL. */
static kpnp_srv_slot *slot_of(kpnp_conn_id c)
{
	size_t i;

	for (i = 0u; i < g.s->n_slots; i++) {
		if (kpnp_conn_id_eq(g.s->slot[i].cid, c)) {
			return &g.s->slot[i];
		}
	}
	return NULL;
}

/* ---- the level begun ---- */

/* 7.1, REQ-LEVEL-010: a game directory or a movement name that LEVEL cannot carry is refused, and the level before
   stays with its classes. */
static void level_begin_names_invalid(void)
{
	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_classes_min(&g) == KPNP_OK);
	g.level.game = "a/b";
	TEST_CHECK(sh_level(&g, KPNP_LEVEL_OPEN) == KPNP_E_INVALID);
	g.level.game = "main";
	g.level.movement = "9pmove";
	TEST_CHECK(sh_level(&g, KPNP_LEVEL_OPEN) == KPNP_E_INVALID);
	TEST_CHECK(g.s->class_n == 2u && sh_classes_min(&g) == KPNP_E_INVALID); /* still declared */
	g.level.movement = "kp.pmove";
	TEST_CHECK(sh_level(&g, KPNP_LEVEL_OPEN) == KPNP_OK && g.s->class_n == 0u);
	TEST_CHECK(sh_destroy(&g));
}

/* ---- classes ---- */

/* 7.2: classes need a level. */
static void classes_before_level_state(void)
{
	sh_config(&g, 1u);
	TEST_ASSERT(kpnp_server_create(&g.cfg, &g.s) == KPNP_OK);
	TEST_CHECK(sh_classes_min(&g) == KPNP_E_STATE);
	TEST_CHECK(sh_destroy(&g));
}

/* 7.2, REQ-CLASS-006, REQ-CLASS-007, REQ-CLASS-009: a number or a name the level has, one given twice in a call,
   and a second class of kind 4 are refused, and the call declares nothing. */
static void classes_dup_id_name_kind4(void)
{
	kpnp_class_desc c[2];
	kpnp_field_desc d[3];
	kpnp_field_bind f[3];

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_classes_min(&g) == KPNP_OK);
	fields_init(d, f);
	c[0] = entity_class(1u, "Thing", d, f, 1u); /* the number of kp.player */
	TEST_CHECK(kpnp_server_classes(g.s, c, 1u) == KPNP_E_INVALID);
	c[0] = entity_class(9u, "kp.input", d, f, 1u); /* the name of kp.input */
	TEST_CHECK(kpnp_server_classes(g.s, c, 1u) == KPNP_E_INVALID);
	c[0] = entity_class(9u, "Thing", d, f, 1u);
	c[0].kind = KPNP_KIND_INPUT; /* a second class of kind 4 */
	TEST_CHECK(kpnp_server_classes(g.s, c, 1u) == KPNP_E_INVALID);
	c[0] = entity_class(9u, "Thing", d, f, 1u);
	c[1] = entity_class(10u, "Thing", d, f, 1u); /* one name twice in the call */
	TEST_CHECK(kpnp_server_classes(g.s, c, 2u) == KPNP_E_INVALID);
	c[1] = entity_class(9u, "Other", d, f, 1u); /* one number twice in the call */
	TEST_CHECK(kpnp_server_classes(g.s, c, 2u) == KPNP_E_INVALID);
	TEST_CHECK(g.s->class_n == 2u);
	c[1] = entity_class(10u, "Other", d, f, 1u);
	TEST_CHECK(kpnp_server_classes(g.s, c, 2u) == KPNP_OK && g.s->class_n == 4u);
	TEST_CHECK(sh_destroy(&g));
}

/* kpnp/kpnp.h, kpnp_field_bind: an index field names a table the level must declare: with none declared, a
   misuse. */
static void classes_enc4_invalid(void)
{
	kpnp_class_desc c;
	kpnp_field_desc d[3];
	kpnp_field_bind f[3];

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	fields_init(d, f);
	c = entity_class(5u, "Thing", &d[F_MODEL], &f[F_MODEL], 1u);
	TEST_CHECK(kpnp_server_classes(g.s, &c, 1u) == KPNP_E_INVALID);
	TEST_CHECK(sh_destroy(&g));
}

/* 7.2: every class is judged for misuse before any binding is judged: a class that cannot be held and one that
   is misused, in either order, are KPNP_E_INVALID; the first alone is KPNP_E_CANNOT_HOLD. */
static void classes_two_pass_invalid_before_cannot_hold(void)
{
	kpnp_class_desc c[2];
	kpnp_field_desc d[3];
	kpnp_field_bind f[3];

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	fields_init(d, f);
	c[0] = entity_class(5u, "Held", &d[F_TEXT], &f[F_TEXT], 1u);
	c[1] = entity_class(6u, "Misused", &d[F_MODEL], &f[F_MODEL], 1u);
	TEST_CHECK(kpnp_server_classes(g.s, c, 2u) == KPNP_E_INVALID);
	c[1] = c[0];
	c[0] = entity_class(6u, "Misused", &d[F_MODEL], &f[F_MODEL], 1u);
	TEST_CHECK(kpnp_server_classes(g.s, c, 2u) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_server_classes(g.s, &c[1], 1u) == KPNP_E_CANNOT_HOLD);
	TEST_CHECK(g.s->class_n == 0u);
	TEST_CHECK(sh_destroy(&g));
}

/* 7.2: all or none: a class that cannot be held takes the classes of its call with it, and the level arena is
   as the call found it. */
static void classes_atomic_rewind(void)
{
	kpnp_class_desc c[2];
	kpnp_field_desc d[3];
	kpnp_field_bind f[3];
	size_t used;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_classes_min(&g) == KPNP_OK);
	used = kpnp_arena_used(&g.s->level_arena);
	fields_init(d, f);
	c[0] = entity_class(5u, "Good", &d[F_COUNT], &f[F_COUNT], 1u);
	c[1] = entity_class(6u, "Held", &d[F_TEXT], &f[F_TEXT], 1u);
	TEST_CHECK(kpnp_server_classes(g.s, c, 2u) == KPNP_E_CANNOT_HOLD);
	TEST_CHECK(kpnp_arena_used(&g.s->level_arena) == used && g.s->class_n == 2u);
	TEST_CHECK(kpnp_server_classes(g.s, c, 1u) == KPNP_OK && g.s->class_n == 3u);
	TEST_CHECK(sh_destroy(&g));
}

/* ---- a level sent to a connection ---- */

/* 7.2, 11.1, REQ-CLASS-017: no level is sent before the class of kind 4 and a class of kind 2 are declared. */
static void level_needs_kind2_kind4(void)
{
	kpnp_class_desc c;
	sh_client a;

	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_connected(&g, &a, 1u, 1000u) == KPNP_OK);
	TEST_CHECK(kpnp_server_level(g.s, a.cid, kpnp_entity_of(0u)) == KPNP_E_STATE);
	memset(&c, 0, sizeof c);
	c.size = (uint32_t)sizeof c;
	c.id = kpnp_class_id_of(1u);
	c.kind = KPNP_KIND_PLAYER;
	c.name = "kp.player";
	TEST_ASSERT(kpnp_server_classes(g.s, &c, 1u) == KPNP_OK);
	TEST_CHECK(kpnp_server_level(g.s, a.cid, kpnp_entity_of(0u)) == KPNP_E_STATE);
	c.id = kpnp_class_id_of(2u);
	c.kind = KPNP_KIND_INPUT;
	c.name = "kp.input";
	TEST_ASSERT(kpnp_server_classes(g.s, &c, 1u) == KPNP_OK);
	TEST_CHECK(kpnp_server_level(g.s, a.cid, kpnp_entity_of(0u)) == KPNP_OK);
	TEST_CHECK(sh_destroy(&g));
}

/* 7.1, 11.1: a level is sent once to a connection, to a connection that has said HELLO, to a live id; a class
   after it is declared and reaches the connection after READY (unit.server_decl). */
static void level_once_per_conn_state(void)
{
	kpnp_class_desc c;
	kpnp_field_desc d[3];
	kpnp_field_bind f[3];
	sh_client a;
	sh_client p;

	connected_with_classes(&a);
	TEST_ASSERT(sh_accept(&g, &p, 2u, 1000u) == KPNP_OK);
	TEST_CHECK(kpnp_server_level(g.s, p.cid, kpnp_entity_of(0u)) == KPNP_E_STATE); /* pending */
	TEST_CHECK(kpnp_server_level(g.s, kpnp_conn_id_of(a.cid.v ^ 1u), kpnp_entity_of(0u)) == KPNP_E_CLOSED);
	TEST_CHECK(kpnp_server_level(g.s, a.cid, kpnp_entity_of(1u)) == KPNP_OK);
	TEST_CHECK(kpnp_server_level(g.s, a.cid, kpnp_entity_of(1u)) == KPNP_E_STATE);
	fields_init(d, f);
	c = entity_class(5u, "Later", &d[F_COUNT], &f[F_COUNT], 1u);
	TEST_CHECK(kpnp_server_classes(g.s, &c, 1u) == KPNP_OK && g.s->class_n == 3u);
	next_level("main");
	TEST_CHECK(kpnp_server_classes(g.s, &c, 1u) == KPNP_OK);
	TEST_CHECK(kpnp_server_level(g.s, a.cid, kpnp_entity_of(1u)) == KPNP_OK);
	TEST_CHECK(sh_destroy(&g));
}

/* The messages of c's stream 0 so far, counted by type, and the serial of the last LEVEL. */
typedef struct s0_tally {
	size_t level;
	size_t classdef;
	size_t ready;
	uint64_t serial;
} s0_tally;

static sh_s0 g_s0[2];

/* s0 keeps what the polls of c gave before: a byte is not sent again once it is sent. */
static s0_tally tally(sh_client *c, sh_s0 *s0)
{
	uint64_t types[64];
	s0_tally t;
	size_t n;
	size_t i;

	memset(&t, 0, sizeof t);
	sh_s0_collect(&g, c->cid, s0);
	n = sh_s0_messages(s0, types, 64u, &t.serial);
	for (i = 0u; i < n && i < 64u; i++) {
		t.level += types[i] == KPNP_MSG_LEVEL ? 1u : 0u;
		t.classdef += types[i] == KPNP_MSG_CLASSDEF ? 1u : 0u;
		t.ready += types[i] == KPNP_MSG_READY ? 1u : 0u;
	}
	return t;
}

/* 7.1, 11.1, REQ-LEVEL-007, REQ-SIGNON-001: each connection counts its own serials from 1: one that saw two levels
   is at 2, one that joined at the second is at 1. Each level is LEVEL, its classes and READY on stream 0. */
static void level_serial_per_connection(void)
{
	sh_client a;
	sh_client b;
	s0_tally t;

	memset(g_s0, 0, sizeof g_s0);
	connected_with_classes(&a);
	TEST_ASSERT(kpnp_server_level(g.s, a.cid, kpnp_entity_of(1u)) == KPNP_OK);
	t = tally(&a, &g_s0[0]);
	TEST_CHECK(t.level == 1u && t.classdef == 2u && t.ready == 1u && t.serial == 1u);
	next_level("main");
	TEST_ASSERT(sh_connected(&g, &b, 2u, 1000u) == KPNP_OK);
	TEST_CHECK(kpnp_server_level(g.s, a.cid, kpnp_entity_of(1u)) == KPNP_OK);
	TEST_CHECK(kpnp_server_level(g.s, b.cid, kpnp_entity_of(2u)) == KPNP_OK);
	t = tally(&a, &g_s0[0]);
	TEST_CHECK(t.level == 2u && t.classdef == 4u && t.ready == 2u && t.serial == 2u);
	t = tally(&b, &g_s0[1]);
	TEST_CHECK(t.level == 1u && t.classdef == 2u && t.ready == 1u && t.serial == 1u);
	TEST_CHECK(sh_destroy(&g));
}

/* 7.1, REQ-LEVEL-004: a connection keeps its game directory: a level of another is refused for it, and sent to a
   connection that has none yet. */
static void level_gamedir_change_invalid(void)
{
	sh_client a;
	sh_client b;

	connected_with_classes(&a);
	TEST_ASSERT(kpnp_server_level(g.s, a.cid, kpnp_entity_of(0u)) == KPNP_OK);
	next_level("other");
	TEST_ASSERT(sh_connected(&g, &b, 2u, 1000u) == KPNP_OK);
	TEST_CHECK(kpnp_server_level(g.s, a.cid, kpnp_entity_of(0u)) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_server_level(g.s, b.cid, kpnp_entity_of(0u)) == KPNP_OK);
	TEST_CHECK(sh_destroy(&g));
}

/* 5.6, 7.1: a player at or beyond the client's max_entities is a level its limits cannot hold: the connection
   closes with reason 2, its three CLOSE datagrams go first, and its ending event has cause CANNOT_HOLD. */
static void level_limit_closes_reason2(void)
{
	sh_out o;
	size_t closes = 0u;
	sh_client a;
	size_t i;

	connected_with_classes(&a);
	TEST_CHECK(kpnp_server_level(g.s, a.cid, kpnp_entity_of(2048u)) == KPNP_E_CLOSED);
	TEST_CHECK(kpnp_server_level(g.s, a.cid, kpnp_entity_of(0u)) == KPNP_E_CLOSED);
	for (i = 0u; i < 3u; i++) {
		TEST_CHECK(sh_poll(&g, a.cid, &o) == KPNP_OK);
		closes += sh_count(&o, a.cid, KPNP_MSG_CLOSE);
		sh_at(&g, 1000000u);
	}
	TEST_CHECK(closes == 3u);
	TEST_CHECK(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_CLOSED);
	TEST_CHECK(g.ev.u.closed.cause == KPNP_CAUSE_CANNOT_HOLD && g.ev.u.closed.reason.v == KPNP_CLOSE_LIMITS);
	TEST_CHECK(sh_destroy(&g));
}

/* Accepted from host at port 1000 with a HELLO that states mtu (parameter 2), and CONNECTED taken. */
static void connected_mtu(sh_client *c, uint8_t host, uint64_t mtu)
{
	uint8_t body[64];
	size_t len = 0u;
	kpnp_hello m;

	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	m.offered_count = 1u;
	m.offered[0] = kpnp_proto_ver_of(1u);
	m.present = UINT64_C(1) << 2;
	m.mtu = mtu;
	TEST_ASSERT(kpnp_hello_write(&m, KPNP_FROM_CLIENT, kpnp_mspan_of(body, sizeof body), &len) == KPNP_OK);
	TEST_ASSERT(sh_accept(&g, c, host, 1000u) == KPNP_OK);
	TEST_ASSERT(sh_send(&g, c, KPNP_MSG_HELLO, body, len) == KPNP_OK);
	TEST_ASSERT(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_CONNECTED && kpnp_conn_id_eq(g.ev.conn, c->cid));
}

/* Whether c's stream 0, from offset 0, holds a LEVEL (its serial in *serial). */
static bool sent_level(const sh_client *c, uint64_t *serial)
{
	static sh_s0 s0;
	uint64_t types[64];

	memset(&s0, 0, sizeof s0);
	sh_s0_collect(&g, c->cid, &s0);
	(void)sh_s0_messages(&s0, types, 64u, serial);
	return *serial != 0u;
}

/* Whether span t holds the bytes of text. */
static bool holds_text(kpnp_span t, const char *text)
{
	size_t n = strlen(text);
	size_t i;

	for (i = 0u; i + n <= t.n; i++) {
		if (memcmp(t.p + i, text, n) == 0) {
			return true;
		}
	}
	return false;
}

/* 7.6, 8.1: a level that states vis_bytes closes, at kpnp_server_level, a connection whose part 0 of a snapshot
   cannot hold that run even with the shortest head and a player record of one byte: reason 2, cause CANNOT_HOLD, a
   CLOSE text that names the length, and no LEVEL; a client of a larger mtu is sent the level. With vis_bytes 0 the
   client of the small mtu is sent the level as before. */
static void level_vis_bytes_closes_reason2(void)
{
	uint64_t serial = 0u;
	sh_client a;
	sh_client b;

	sh_config(&g, 2u);
	g.level.vis_bytes = 600u;
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_classes_min(&g) == KPNP_OK);
	connected_mtu(&a, 1u, KPNP_MTU_MIN);
	connected_mtu(&b, 2u, 1200u);
	TEST_CHECK(kpnp_server_level(g.s, a.cid, kpnp_entity_of(1u)) == KPNP_E_CLOSED);
	TEST_CHECK(!sent_level(&a, &serial));
	TEST_CHECK(kpnp_server_level(g.s, b.cid, kpnp_entity_of(1u)) == KPNP_OK);
	TEST_CHECK(sent_level(&b, &serial) && serial == 1u);
	sh_at(&g, 5000000u);
	(void)sh_poll_all(&g, a.cid);
	TEST_ASSERT(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_CLOSED && kpnp_conn_id_eq(g.ev.conn, a.cid));
	TEST_CHECK(g.ev.u.closed.cause == KPNP_CAUSE_CANNOT_HOLD && g.ev.u.closed.reason.v == KPNP_CLOSE_LIMITS);
	TEST_CHECK(holds_text(g.ev.u.closed.text, "600 vis bytes"));
	TEST_MSG("text: %.*s", (int)g.ev.u.closed.text.n, (const char *)g.ev.u.closed.text.p);
	g.level.vis_bytes = 0u;
	TEST_ASSERT(sh_level(&g, KPNP_LEVEL_OPEN) == KPNP_OK && sh_classes_min(&g) == KPNP_OK);
	connected_mtu(&a, 3u, KPNP_MTU_MIN);
	TEST_CHECK(kpnp_server_level(g.s, a.cid, kpnp_entity_of(1u)) == KPNP_OK);
	TEST_CHECK(sent_level(&a, &serial) && serial == 1u);
	TEST_CHECK(sh_destroy(&g));
}

/* The longest run part 0 of a snapshot to c can carry after its least seven bytes (one each of level, number,
   base, tick, pf and input, and a player head), the run's length included, from the client's direct_max. */
static size_t vis_most(const sh_client *c)
{
	size_t room = kpnp_delivery_direct_max(kpnp_srv_lookup(g.s, c->cid)->conn.d) - 7u;
	size_t v = room;

	while (v > 0u && v + (v < 128u ? 1u : 2u) > room) {
		v--;
	}
	return v;
}

/* 7.6, 8.1: the bound itself: a level whose vis_bytes is that run is sent; one byte more closes the connection. */
static void level_vis_bytes_boundary(void)
{
	uint64_t serial = 0u;
	size_t most;
	sh_client a;
	sh_client b;

	sh_config(&g, 2u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	connected_mtu(&a, 1u, KPNP_MTU_MIN);
	connected_mtu(&b, 2u, KPNP_MTU_MIN);
	most = vis_most(&a);
	TEST_CHECK(most > 500u && most < KPNP_MTU_MIN);
	g.level.vis_bytes = most + 1u;
	TEST_ASSERT(sh_level(&g, KPNP_LEVEL_OPEN) == KPNP_OK && sh_classes_min(&g) == KPNP_OK);
	TEST_CHECK(kpnp_server_level(g.s, a.cid, kpnp_entity_of(1u)) == KPNP_E_CLOSED);
	g.level.vis_bytes = most;
	TEST_ASSERT(sh_level(&g, KPNP_LEVEL_OPEN) == KPNP_OK && sh_classes_min(&g) == KPNP_OK);
	TEST_CHECK(kpnp_server_level(g.s, b.cid, kpnp_entity_of(1u)) == KPNP_OK);
	TEST_CHECK(sent_level(&b, &serial) && serial == 1u);
	TEST_CHECK(sh_destroy(&g));
}

/* 7.1: a vis_bytes above KPNP_MTU_MAX is refused when the level begins, and the level before stays. */
static void level_begin_vis_bytes_invalid(void)
{
	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	g.level.vis_bytes = KPNP_MTU_MAX + 1u;
	TEST_CHECK(sh_level(&g, 0u) == KPNP_E_INVALID && (g.s->level.flags & KPNP_LEVEL_OPEN) != 0u);
	g.level.vis_bytes = KPNP_MTU_MAX;
	TEST_CHECK(sh_level(&g, 0u) == KPNP_OK && g.s->vis_bytes == KPNP_MTU_MAX);
	TEST_CHECK(sh_destroy(&g));
}

/* The least connection budget create accepts for the harness's configuration. */
static size_t least_budget(void)
{
	size_t lo = 1u;
	size_t hi = (size_t)1u << 22;
	kpnp_server *probe = NULL;

	while (lo < hi) {
		size_t mid = lo + (hi - lo) / 2u;

		g.cfg.conn_arena_budget = mid;
		if (kpnp_server_create(&g.cfg, &probe) == KPNP_OK) {
			kpnp_server_destroy(probe);
			hi = mid;
		} else {
			lo = mid + 1u;
		}
	}
	return lo;
}

/* 7.1: a level is queued whole or not at all: with stream 0 full, KPNP_E_BUFFER and nothing queued. */
static void level_atomic_room(void)
{
	kpnp_param_change p;
	kpnp_srv_slot *x;
	sh_client a;
	size_t room;
	size_t k;

	sh_config(&g, 1u);
	g.cfg.conn_arena_budget = least_budget();
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_classes_min(&g) == KPNP_OK);
	TEST_ASSERT(sh_connected(&g, &a, 1u, 1000u) == KPNP_OK);
	memset(&p, 0, sizeof p);
	p.size = (uint32_t)sizeof p;
	p.has_rate = 1u;
	for (k = 0u; k < 100000u; k++) {
		p.rate = kpnp_rate_of(30000u + (uint32_t)(k % 2u));
		if (kpnp_server_param(g.s, a.cid, &p) != KPNP_OK) {
			break;
		}
	}
	TEST_ASSERT(kpnp_server_param(g.s, a.cid, &p) == KPNP_E_BUFFER);
	x = slot_of(a.cid);
	TEST_CHECK(x != NULL);
	if (x == NULL) {
		return;
	}
	room = kpnp_delivery_stream_room(x->conn.d, kpnp_stream_id_of(0u));
	TEST_CHECK(kpnp_server_level(g.s, a.cid, kpnp_entity_of(0u)) == KPNP_E_BUFFER);
	TEST_CHECK(kpnp_delivery_stream_room(x->conn.d, kpnp_stream_id_of(0u)) == room && x->level_gen == 0u);
	TEST_CHECK(kpnp_signon_levels_count(kpnp_session_signon(x->conn.sess)) == 0u);
	TEST_CHECK(sh_destroy(&g));
}

/* The least classes and three classes of 255 fields with long names: a level of about 52 KiB. */
static void big_classes(void)
{
	static kpnp_field_desc d[1];
	static kpnp_field_bind f[1];
	kpnp_class_desc c[3];
	uint32_t i;

	TEST_ASSERT(sh_classes_min(&g) == KPNP_OK);
	memset(d, 0, sizeof d);
	memset(f, 0, sizeof f);
	f[0].ctype = KPNP_CT_U8;
	f[0].name = NAME_FIELDS;
	f[0].count = KPNP_CLASS_MAX_FIELDS;
	f[0].stride = 1u;
	c[0] = entity_class(10u, "Big0", d, f, 1u);
	c[0].row_size = KPNP_CLASS_MAX_FIELDS;
	for (i = 1u; i < 3u; i++) {
		c[i] = c[0];
		c[i].id = kpnp_class_id_of(10u + i);
	}
	c[1].name = "Big1";
	c[2].name = "Big2";
	TEST_ASSERT(kpnp_server_classes(g.s, c, 3u) == KPNP_OK);
}

/* A server of budget (0: the default) with the big level, and a connection that has said HELLO. */
static kpnp_srv_slot *big_level(size_t budget, sh_client *a)
{
	sh_config(&g, 1u);
	g.cfg.conn_arena_budget = budget;
	g.cfg.level_arena_budget = 0u; /* the default: the floor counts the table values (kpnp/kpnp.h) */
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	big_classes();
	TEST_ASSERT(sh_connected(&g, a, 1u, 1000u) == KPNP_OK);
	return slot_of(a->cid);
}

/* Polls a until it has nothing to send and acknowledges every datagram it was given, so that stream 0 is empty. */
static void ack_all(sh_client *a)
{
	kpnp_header h;
	kpnp_dg d;
	sh_out o;
	size_t len = 0u;
	uint16_t top = 0u;
	size_t n = 0u;

	while (n < 64u && sh_poll(&g, a->cid, &o) == KPNP_OK) {
		memset(&h, 0, sizeof h);
		h.size = (uint32_t)sizeof h;
		if (kpnp_header_decode(kpnp_span_of(o.b, o.n), false, &h, &len) == KPNP_OK) {
			top = h.seq.v;
			n++;
		}
	}
	TEST_ASSERT(n >= 1u && n <= 32u);
	kpnp_dg_start(&d, a->cid.v, a->seq++);
	kpnp_dg_acking(&d, top, n >= 2u ? (uint32_t)((UINT64_C(1) << (n - 1u)) - 1u) : 0u, 0u);
	TEST_ASSERT(sh_dgram(&g, &a->addr, kpnp_dg_span(&d)) == KPNP_OK);
}

/* 7.1: a level is measured against stream 0's whole queue: one of the queue's size is KPNP_E_BUFFER while the
   HELLO answer is in the queue and goes once that is acknowledged; one a byte larger never fits, KPNP_E_NOMEM,
   and the connection stays. The level's size is measured on a server of the default budget. */
static void level_need_against_queue(void)
{
	size_t least;
	size_t need;
	size_t s0;
	size_t room;
	kpnp_srv_slot *x;
	sh_client a;

	sh_config(&g, 1u);
	least = least_budget();
	x = big_level(0u, &a);
	TEST_CHECK(x != NULL);
	if (x == NULL) {
		return;
	}
	room = kpnp_delivery_stream_room(x->conn.d, kpnp_stream_id_of(0u));
	TEST_ASSERT(kpnp_server_level(g.s, a.cid, kpnp_entity_of(0u)) == KPNP_OK);
	need = room - kpnp_delivery_stream_room(x->conn.d, kpnp_stream_id_of(0u));
	TEST_CHECK(sh_destroy(&g));
	TEST_ASSERT(need > (size_t)34816u); /* beyond the least queue */
	(void)big_level(least, &a);
	s0 = g.s->s0_queue; /* the least queue */
	TEST_CHECK(sh_destroy(&g));
	x = big_level(least + need - s0, &a); /* a queue of need bytes */
	TEST_CHECK(x != NULL && g.s->s0_queue == need);
	if (x == NULL) {
		return;
	}
	TEST_CHECK(kpnp_server_level(g.s, a.cid, kpnp_entity_of(0u)) == KPNP_E_BUFFER);
	ack_all(&a);
	TEST_CHECK(kpnp_delivery_stream_room(x->conn.d, kpnp_stream_id_of(0u)) == need);
	TEST_CHECK(kpnp_server_level(g.s, a.cid, kpnp_entity_of(0u)) == KPNP_OK);
	TEST_CHECK(sh_destroy(&g));
	x = big_level(least + need - 1u - s0, &a);
	TEST_CHECK(x != NULL && g.s->s0_queue == need - 1u);
	TEST_CHECK(kpnp_server_level(g.s, a.cid, kpnp_entity_of(0u)) == KPNP_E_NOMEM);
	TEST_CHECK(sh_send(&g, &a, KPNP_MSG_USERINFO, "\\a\\b", 4u) == KPNP_OK);
	TEST_CHECK(sh_drain(&g, KPNP_SEV_CLOSED) == 0u);
	TEST_CHECK(sh_destroy(&g));
}

/* ---- ENTER ---- */

/* 11.1, REQ-SIGNON-006: ENTER of the serial sent is an event; ENTER of another serial is ignored; ENTER before
   any level is ignored too (no serial is current), and the connection stays. */
static void enter_after_ready_event(void)
{
	sh_client a;

	connected_with_classes(&a);
	TEST_CHECK(sh_send(&g, &a, KPNP_MSG_ENTER, "\x01", 1u) == KPNP_OK);
	TEST_CHECK(sh_drain(&g, 0u) == 0u);
	TEST_ASSERT(kpnp_server_level(g.s, a.cid, kpnp_entity_of(1u)) == KPNP_OK);
	TEST_CHECK(sh_send(&g, &a, KPNP_MSG_ENTER, "\x02", 1u) == KPNP_OK);
	TEST_CHECK(sh_drain(&g, 0u) == 0u);
	TEST_CHECK(sh_send(&g, &a, KPNP_MSG_ENTER, "\x01", 1u) == KPNP_OK);
	TEST_CHECK(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_ENTER && g.ev.u.enter.serial.v == 1u);
	TEST_CHECK(kpnp_conn_id_eq(g.ev.conn, a.cid));
	TEST_CHECK(sh_drain(&g, 0u) == 0u);
	TEST_CHECK(sh_destroy(&g));
}

/* ---- the snapshot interval ---- */

/* 4.6: a server's interval waits for the connection's level, and is a whole number of its ticks. */
static void param_snap_multiple_of_tick(void)
{
	kpnp_param_change p;
	sh_client a;

	connected_with_classes(&a);
	memset(&p, 0, sizeof p);
	p.size = (uint32_t)sizeof p;
	p.has_snap_interval = 1u;
	p.snap_interval = kpnp_dur_of(150000u);
	TEST_CHECK(kpnp_server_param(g.s, a.cid, &p) == KPNP_E_STATE);
	TEST_ASSERT(kpnp_server_level(g.s, a.cid, kpnp_entity_of(0u)) == KPNP_OK);
	TEST_CHECK(kpnp_server_param(g.s, a.cid, &p) == KPNP_E_INVALID);
	p.snap_interval = kpnp_dur_of(200000u);
	TEST_CHECK(kpnp_server_param(g.s, a.cid, &p) == KPNP_OK);
	TEST_CHECK(sh_destroy(&g));
}

/* ---- a session that dies writing its level ---- */

static kpnp_result list_class_at(void *user, size_t i, const kpnp_class **out)
{
	const kpnp_srv_class *k = ((const kpnp_server *)user)->first;

	for (; i > 0u && k != NULL; i--) {
		k = k->next;
	}
	if (k == NULL) {
		return KPNP_E_INVALID;
	}
	*out = k->cls;
	return KPNP_OK;
}

/* A level batch whose LEVEL can no longer be written once it is taken: the session is dead with no protocol error
   to report, and the server's drain closes the connection with reason 1 for its own fault (cause FAULT). White-box:
   the set is the test's, since the server's own set cannot change while its batch is written, so neither this nor
   kpnp_server_level's E_CLOSED results can be reached through the public calls. */
static void dead_batch_closes_reason1(void)
{
	kpnp_decl_set set;
	kpnp_level lv;
	kpnp_srv_slot *x;
	size_t closes = 0u;
	sh_out o;
	sh_client a;
	size_t i;

	connected_with_classes(&a);
	x = slot_of(a.cid);
	TEST_CHECK(x != NULL);
	if (x == NULL) {
		return;
	}
	lv = g.s->level;
	lv.serial = kpnp_level_serial_of(1u);
	memset(&set, 0, sizeof set);
	set.size = (uint32_t)sizeof set;
	set.level = &lv;
	set.user = g.s;
	set.class_count = g.s->class_n;
	set.class_at = list_class_at;
	TEST_ASSERT(kpnp_session_send_level(x->conn.sess, &set, UINT64_MAX, g.now, NULL) == KPNP_OK);
	lv.tick_usec = 5u; /* the LEVEL writer refuses it now */
	kpnp_srv_drain(g.s, x);
	TEST_CHECK(kpnp_srv_ending(x));
	for (i = 0u; i < 3u; i++) {
		TEST_CHECK(sh_poll(&g, a.cid, &o) == KPNP_OK);
		closes += sh_count(&o, a.cid, KPNP_MSG_CLOSE);
		sh_at(&g, 1000000u);
	}
	TEST_CHECK(closes == 3u);
	g.diags = true; /* the diagnostic of this side's own fault comes just before the CLOSED event */
	TEST_CHECK(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_DIAGNOSTIC);
	TEST_CHECK(g.ev.u.diagnostic.diag == KPNP_DIAG_OWN_FAULT && g.ev.u.diagnostic.code == KPNP_E_CLOSED);
	TEST_CHECK(g.ev.u.diagnostic.has_msg_type == 0u && kpnp_conn_id_eq(g.ev.conn, a.cid));
	TEST_CHECK(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_CLOSED);
	TEST_CHECK(g.ev.u.closed.reason.v == KPNP_CLOSE_PROTOCOL && g.ev.u.closed.cause == KPNP_CAUSE_FAULT);
	TEST_CHECK(g.ev.u.closed.summary != NULL && g.ev.u.closed.summary->close_diag == KPNP_DIAG_OWN_FAULT);
	TEST_CHECK(sh_destroy(&g));
}

TEST_LIST = {
	{"level_begin_names_invalid", level_begin_names_invalid},
	{"classes_before_level_state", classes_before_level_state},
	{"classes_dup_id_name_kind4", classes_dup_id_name_kind4},
	{"classes_enc4_invalid", classes_enc4_invalid},
	{"classes_two_pass_invalid_before_cannot_hold", classes_two_pass_invalid_before_cannot_hold},
	{"classes_atomic_rewind", classes_atomic_rewind},
	{"level_needs_kind2_kind4", level_needs_kind2_kind4},
	{"level_once_per_conn_state", level_once_per_conn_state},
	{"level_serial_per_connection", level_serial_per_connection},
	{"level_gamedir_change_invalid", level_gamedir_change_invalid},
	{"level_limit_closes_reason2", level_limit_closes_reason2},
	{"level_vis_bytes_closes_reason2", level_vis_bytes_closes_reason2},
	{"level_vis_bytes_boundary", level_vis_bytes_boundary},
	{"level_begin_vis_bytes_invalid", level_begin_vis_bytes_invalid},
	{"level_atomic_room", level_atomic_room},
	{"level_need_against_queue", level_need_against_queue},
	{"enter_after_ready_event", enter_after_ready_event},
	{"param_snap_multiple_of_tick", param_snap_multiple_of_tick},
	{"dead_batch_closes_reason1", dead_batch_closes_reason1},
	{NULL, NULL}
};
