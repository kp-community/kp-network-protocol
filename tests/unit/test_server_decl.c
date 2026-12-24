/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.server_decl: the server's declarations (7.2, 7.5, 7.6, 8.5): tables, entries and baselines in a connection's
   level batch, and with classes and tables after its READY on one and two connections; the declaration numbers of a
   level and what a connection has acknowledged of them; each limit a client states at its value and one past it, at
   the level and after it; a baseline a client cannot hold left out; a connection whose stream 0 is full; one whose
   events wait for room; units and records held going before a declaration; refusals that change nothing; a baseline
   too far to number; the numbers' end; the memory of the numbers; a superseded level's context; an index field judged
   in a tick; an allocation sweep over every declare call and one over tables declared during play; the numbers
   against a model; tables after READY two in a call, against a client's max_tables and max_table_entries, and while a
   level change is in flight; the room of the table values, tables declared after READY included. The clients are
   played by hand (server_harness.h); their stream 0 is read with the framing codec. */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "acutest.h"
#include "codec/kpnp_control.h"
#include "conn/kpnp_session_impl.h"
#include "endpoint/kpnp_endevents.h"
#include "endpoint/kpnp_endpump.h"
#include "endpoint/kpnp_server_impl.h"
#include "kpnp/codec/control.h"
#include "kpnp/codec/frame.h"
#include "kpnp_malloc_alloc.h"
#include "kpnp_test_rand.h"
#include "kpnp_test_sweep.h"
#include "server_harness.h"

static sh g;

/* ---- clients ---- */

/* The limits a hand-played client states in its HELLO; 0: not stated (the default). */
typedef struct lims {
	uint64_t entities;
	uint64_t classes;
	uint64_t tables;
	uint64_t entries;
	uint64_t bytes;
} lims;

static void hello_limit(kpnp_hello *m, uint64_t pid, uint64_t v, uint64_t *member)
{
	if (v != 0u) {
		m->present |= kpnp_pid_bit(pid);
		*member = v;
	}
}

/* An active connection of a client at 10.0.0.host stating l (NULL: nothing). */
static void conn_with(sh_client *c, uint8_t host, const lims *l)
{
	uint8_t body[128];
	size_t len = 0u;
	kpnp_hello m;

	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	m.offered_count = 1u;
	m.offered[0] = kpnp_proto_ver_of(1u);
	if (l != NULL) {
		hello_limit(&m, KPNP_PID_MAX_ENTITIES, l->entities, &m.max_entities);
		hello_limit(&m, KPNP_PID_MAX_CLASSES, l->classes, &m.max_classes);
		hello_limit(&m, KPNP_PID_MAX_TABLES, l->tables, &m.max_tables);
		hello_limit(&m, KPNP_PID_MAX_TABLE_ENTRIES, l->entries, &m.max_table_entries);
		hello_limit(&m, KPNP_PID_MAX_TABLE_BYTES, l->bytes, &m.max_table_bytes);
	}
	TEST_ASSERT(sh_accept(&g, c, host, 1000u) == KPNP_OK);
	TEST_ASSERT(kpnp_hello_write(&m, KPNP_FROM_CLIENT, kpnp_mspan_of(body, sizeof body), &len) == KPNP_OK);
	TEST_ASSERT(sh_dgram(&g, &c->addr, sh_stream_dg(c, KPNP_MSG_HELLO, body, len)) == KPNP_OK);
	TEST_ASSERT(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_CONNECTED);
}

static kpnp_srv_slot *slot_of(const sh_client *c)
{
	size_t i;

	for (i = 0u; i < g.s->n_slots; i++) {
		if (kpnp_conn_id_eq(g.s->slot[i].cid, c->cid)) {
			return &g.s->slot[i];
		}
	}
	TEST_ASSERT(false);
	return NULL;
}

static kpnp_session *sess_of(const sh_client *c)
{
	return slot_of(c)->conn.sess;
}

/* A message of a client's stream 0. */
typedef struct msg {
	uint64_t type;
	kpnp_span body;
} msg;

#define MSGS 64u

/* The messages of c's stream 0 so far (s0 keeps what the polls gave before), in order; how many. */
static size_t s0_msgs(const sh_client *c, sh_s0 *s0, msg *out)
{
	kpnp_span rest;
	kpnp_msg_view m;
	size_t used = 0u;
	size_t n = 0u;

	sh_s0_collect(&g, c->cid, s0);
	rest = kpnp_span_of(s0->b, s0->n);
	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	while (rest.n != 0u && n < MSGS && kpnp_frame_stream_next(rest, 65536u, &m, &used) == KPNP_OK) {
		out[n].type = m.type.v;
		out[n].body = m.body;
		n++;
		rest = kpnp_span_of(rest.p + used, rest.n - used);
	}
	return n;
}

/* Whether the n messages of m have the k types t. */
static bool types_are(const msg *m, size_t n, const uint64_t *t, size_t k)
{
	size_t i;

	if (n != k) {
		return false;
	}
	for (i = 0u; i < n; i++) {
		if (m[i].type != t[i]) {
			return false;
		}
	}
	return true;
}

/* The CLOSE of a connection this side closed: its datagrams polled, then its KPNP_SEV_CLOSED event. */
static kpnp_ev_closed closed_of(const sh_client *c)
{
	kpnp_ev_closed none;
	size_t i;

	for (i = 0u; i < 3u; i++) {
		(void)sh_poll_all(&g, c->cid);
		sh_at(&g, 1000000u);
	}
	while (sh_next(&g) == KPNP_OK) {
		if (g.ev.kind == KPNP_SEV_CLOSED && kpnp_conn_id_eq(g.ev.conn, c->cid)) {
			return g.ev.u.closed;
		}
	}
	memset(&none, 0, sizeof none);
	return none;
}

static bool text_is(kpnp_span t, const char *want)
{
	return t.n == strlen(want) && memcmp(t.p, want, t.n) == 0;
}

/* ---- declarations ---- */

/* The rows of class "Thing": Count, a U32, and Model, an index into table 1 (7.5), in a row of 16 bytes. */
typedef struct thing {
	uint32_t count;
	uint32_t model;
	uint64_t pad;
} thing;

static kpnp_field_desc g_fd[2];
static kpnp_field_bind g_fb[2];

static kpnp_class_desc thing_class(uint32_t id, const char *name)
{
	kpnp_class_desc c;

	memset(g_fd, 0, sizeof g_fd);
	memset(g_fb, 0, sizeof g_fb);
	g_fb[0].size = g_fb[1].size = (uint32_t)sizeof g_fb[0];
	g_fd[0].size = g_fd[1].size = (uint32_t)sizeof g_fd[0];
	g_fb[0].ctype = KPNP_CT_U32;
	g_fb[0].name = "Count";
	g_fb[0].count = 1u;
	g_fb[1].ctype = KPNP_CT_U32;
	g_fb[1].name = "Model";
	g_fb[1].count = 1u;
	g_fb[1].offset = 4u;
	g_fd[1].enc = 4u;
	g_fd[1].param = 1u;
	g_fd[0].bind = &g_fb[0];
	g_fd[1].bind = &g_fb[1];
	memset(&c, 0, sizeof c);
	c.size = (uint32_t)sizeof c;
	c.id = kpnp_class_id_of(id);
	c.kind = KPNP_KIND_ENTITY;
	c.name = name;
	c.row_size = sizeof(thing);
	c.fields = g_fd;
	c.field_count = 2u;
	return c;
}

static kpnp_result add_thing(uint32_t id, const char *name)
{
	kpnp_class_desc c = thing_class(id, name);

	return kpnp_server_classes(g.s, &c, 1u);
}

/* Tables 1 ("kp.models": entries, length) and, with entries2 not 0, 2 ("kp.sounds": entries2, 8). */
static kpnp_result add_tables(uint64_t entries, uint64_t length, uint64_t entries2)
{
	kpnp_table_desc t[2];

	memset(t, 0, sizeof t);
	t[0].size = t[1].size = (uint32_t)sizeof t[0];
	t[0].id = kpnp_table_id_of(1u);
	t[0].entries = entries;
	t[0].length = length;
	t[0].name = "kp.models";
	t[1].id = kpnp_table_id_of(2u);
	t[1].entries = entries2;
	t[1].length = 8u;
	t[1].name = "kp.sounds";
	return kpnp_server_tables(g.s, t, entries2 != 0u ? 2u : 1u);
}

/* Table id ("kp.sounds" with id 2, else "TST_t<id>"): entries entries of length bytes. */
static kpnp_result add_table(uint32_t id, uint64_t entries, uint64_t length)
{
	static char name[16];
	kpnp_table_desc t;

	(void)snprintf(name, sizeof name, id == 2u ? "kp.sounds" : "TST_t%u", (unsigned)id);
	memset(&t, 0, sizeof t);
	t.size = (uint32_t)sizeof t;
	t.id = kpnp_table_id_of(id);
	t.entries = entries;
	t.length = length;
	t.name = name;
	return kpnp_server_tables(g.s, &t, 1u);
}

static kpnp_result set(uint32_t table, uint32_t index, const char *v)
{
	return kpnp_server_table_set(g.s, kpnp_table_id_of(table), kpnp_table_ix_of(index), kpnp_span_of(v, strlen(v)));
}

static kpnp_result base(uint32_t e, uint32_t cls, uint32_t count, uint32_t model)
{
	thing t;

	memset(&t, 0, sizeof t);
	t.count = count;
	t.model = model;
	return kpnp_server_baseline(g.s, kpnp_entity_of(e), kpnp_class_id_of(cls), &t);
}

/* A server of two connections with the level begun, its least classes, table 1 (4 entries of 16 bytes) and class
   5 "Thing": declarations 2 and 3 (classes), 4 (the table), 5 (Thing). */
static void level_with_thing(void)
{
	sh_config(&g, 2u);
	g.cfg.level_arena_budget = 0u; /* the default: the floor counts the table values (kpnp/kpnp.h) */
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_classes_min(&g) == KPNP_OK);
	TEST_ASSERT(add_tables(4u, 16u, 0u) == KPNP_OK);
	TEST_ASSERT(add_thing(5u, "Thing") == KPNP_OK);
}

static uint32_t class_num(uint32_t id)
{
	kpnp_srv_decl_nums n;

	kpnp_srv_decl_nums_of(g.s, &n);
	return id < n.class_count ? n.class_decl[id] : 0u;
}

static uint32_t base_num(uint32_t e)
{
	kpnp_srv_decl_nums n;

	kpnp_srv_decl_nums_of(g.s, &n);
	return e < n.baseline_count ? n.baseline_decl[e] : 0u;
}

/* The bytes of a TABLESET of table, index and value (each number below 128). */
static bool tableset_is(kpnp_span b, uint8_t table, uint8_t index, const char *v)
{
	return b.n == 2u + strlen(v) && b.p[0] == table && b.p[1] == index && memcmp(b.p + 2, v, strlen(v)) == 0;
}

/* ---- the level batch ---- */

static sh_s0 g_s0[2];

/* 7.1, 7.2, 7.5, 8.5, 11.1, REQ-TABLE-001, REQ-CLASS-013, REQ-BASELINE-002: a level's tables, classes, values and
   baselines reach a connection in its batch as 11.1 orders them (TABLEDEF, CLASSDEF, TABLESET by table and index,
   BASELINE in the order given), each declaration numbered at its call from 2 (the LEVEL is 1); the batch is
   acknowledged as a whole up to the newest number. */
static void batch_holds_every_declaration(void)
{
	static const uint64_t want[] = {KPNP_MSG_HELLO, KPNP_MSG_LEVEL, KPNP_MSG_TABLEDEF, KPNP_MSG_TABLEDEF, KPNP_MSG_CLASSDEF,
		KPNP_MSG_CLASSDEF, KPNP_MSG_CLASSDEF, KPNP_MSG_TABLESET, KPNP_MSG_TABLESET, KPNP_MSG_BASELINE,
		KPNP_MSG_BASELINE, KPNP_MSG_READY};
	msg m[MSGS];
	sh_client a;
	size_t n;

	memset(g_s0, 0, sizeof g_s0);
	sh_config(&g, 1u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(add_tables(4u, 16u, 2u) == KPNP_OK);             /* 2, 3 */
	TEST_ASSERT(set(1u, 2u, "abc") == KPNP_OK);                    /* 4 */
	TEST_ASSERT(set(1u, 0u, "x") == KPNP_OK);                      /* 5 */
	TEST_ASSERT(sh_classes_min(&g) == KPNP_OK);                    /* 6, 7 */
	TEST_ASSERT(add_thing(5u, "Thing") == KPNP_OK);                /* 8 */
	TEST_ASSERT(base(3u, 5u, 7u, 1u) == KPNP_OK);                  /* 9 */
	TEST_ASSERT(base(1u, 5u, 8u, 3u) == KPNP_OK);                  /* 10 */
	TEST_CHECK(class_num(1u) == 6u && class_num(2u) == 7u && class_num(5u) == 8u && class_num(3u) == 0u);
	TEST_CHECK(base_num(3u) == 9u && base_num(1u) == 10u && base_num(2u) == 0u && g.s->decl_n == 10u);
	conn_with(&a, 1u, NULL);
	TEST_ASSERT(kpnp_server_level(g.s, a.cid, kpnp_entity_of(1u)) == KPNP_OK);
	n = s0_msgs(&a, &g_s0[0], m);
	TEST_CHECK(types_are(m, n, want, sizeof want / sizeof want[0]));
	if (n == sizeof want / sizeof want[0]) {
		TEST_CHECK(tableset_is(m[7].body, 1u, 0u, "x") && tableset_is(m[8].body, 1u, 2u, "abc"));
		TEST_CHECK(m[9].body.p[0] == 3u && m[10].body.p[0] == 1u); /* the entities, in the order given */
	}
	TEST_CHECK(kpnp_session_decl_acked(sess_of(&a)) == 0u);
	TEST_CHECK(kpnp_session_note_s0_acked(sess_of(&a), sess_of(&a)->s0_end) == KPNP_OK);
	TEST_CHECK(kpnp_session_decl_acked(sess_of(&a)) == 10u);
	TEST_CHECK(sh_destroy(&g));
}

/* ---- after READY ---- */

/* 7.2, 7.5, 8.5, REQ-CLASS-013, REQ-CLASS-015, REQ-TABLE-001: classes, entries and baselines given once a
   connection has the level reach it after READY in the order of the calls; a second connection sent the level
   later finds them in its batch, the entry set twice with its newest value only; the first connection's
   acknowledgement reaches the class's number, the second's batch covers it. */
static void after_ready_on_two_connections(void)
{
	static const uint64_t after[] = {KPNP_MSG_TABLESET, KPNP_MSG_CLASSDEF, KPNP_MSG_TABLESET, KPNP_MSG_BASELINE};
	static const uint64_t later[] = {KPNP_MSG_HELLO, KPNP_MSG_LEVEL, KPNP_MSG_TABLEDEF, KPNP_MSG_CLASSDEF, KPNP_MSG_CLASSDEF,
		KPNP_MSG_CLASSDEF, KPNP_MSG_CLASSDEF, KPNP_MSG_TABLESET, KPNP_MSG_BASELINE, KPNP_MSG_READY};
	msg m[MSGS];
	sh_client a;
	sh_client b;
	size_t ready;
	size_t n;

	memset(g_s0, 0, sizeof g_s0);
	level_with_thing();
	conn_with(&a, 1u, NULL);
	conn_with(&b, 2u, NULL);
	TEST_ASSERT(kpnp_server_level(g.s, a.cid, kpnp_entity_of(1u)) == KPNP_OK);
	ready = s0_msgs(&a, &g_s0[0], m);
	TEST_CHECK(set(1u, 0u, "old") == KPNP_OK);  /* 6 */
	TEST_CHECK(add_thing(6u, "Later") == KPNP_OK); /* 7 */
	TEST_CHECK(set(1u, 0u, "new") == KPNP_OK);  /* 8 */
	TEST_CHECK(base(4u, 6u, 2u, 3u) == KPNP_OK); /* 9 */
	n = s0_msgs(&a, &g_s0[0], m);
	TEST_CHECK(n == ready + 4u && types_are(m + ready, n - ready, after, 4u));
	if (n == ready + 4u) {
		TEST_CHECK(tableset_is(m[ready].body, 1u, 0u, "old") && tableset_is(m[ready + 2u].body, 1u, 0u, "new"));
		TEST_CHECK(m[ready + 1u].body.p[0] == 6u && m[ready + 3u].body.p[0] == 4u);
	}
	TEST_CHECK(class_num(6u) == 7u && base_num(4u) == 9u);
	TEST_CHECK(kpnp_session_note_s0_acked(sess_of(&a), sess_of(&a)->s0_end) == KPNP_OK);
	TEST_CHECK(kpnp_session_decl_acked(sess_of(&a)) == 9u);
	TEST_ASSERT(kpnp_server_level(g.s, b.cid, kpnp_entity_of(2u)) == KPNP_OK);
	n = s0_msgs(&b, &g_s0[1], m);
	TEST_CHECK(types_are(m, n, later, sizeof later / sizeof later[0]));
	if (n == sizeof later / sizeof later[0]) {
		TEST_CHECK(tableset_is(m[7].body, 1u, 0u, "new") && m[8].body.p[0] == 4u);
	}
	TEST_CHECK(kpnp_session_note_s0_acked(sess_of(&b), sess_of(&b)->s0_end) == KPNP_OK);
	TEST_CHECK(kpnp_session_decl_acked(sess_of(&b)) == 9u);
	TEST_CHECK(sh_destroy(&g));
}

/* Tables first and first + 1 ("TST_t<id>", entries entries of 8 bytes each), in one call. */
static kpnp_result add_two_tables(uint32_t first, uint64_t entries)
{
	static char names[2][16];
	kpnp_table_desc t[2];
	size_t i;

	memset(t, 0, sizeof t);
	for (i = 0u; i < 2u; i++) {
		(void)snprintf(names[i], sizeof names[i], "TST_t%u", (unsigned)(first + i));
		t[i].size = (uint32_t)sizeof t[i];
		t[i].id = kpnp_table_id_of(first + (uint32_t)i);
		t[i].entries = entries;
		t[i].length = 8u;
		t[i].name = names[i];
	}
	return kpnp_server_tables(g.s, t, 2u);
}

/* Whether message m is the TABLEDEF of table id with entries entries. */
static bool tabledef_is(const msg *m, uint32_t id, uint64_t entries)
{
	kpnp_tabledef def;

	memset(&def, 0, sizeof def);
	def.size = (uint32_t)sizeof def;
	return m->type == KPNP_MSG_TABLEDEF && kpnp_tabledef_read(m->body, KPNP_CLIENT_LIMIT_MAX, &def) == KPNP_OK &&
	       def.id.v == id && def.entries == entries;
}

/* 7.2, 7.5, REQ-TABLE-013: two tables declared in one call once a connection has the level reach it after READY as
   two TABLEDEFs in the order given, numbered at the call one after the other; a class declared after them names one
   in an index field, and an entry of it follows. A second connection sent the level later finds the tables in its
   batch. The first connection's acknowledgement reaches the entry's number. */
static void table_after_ready(void)
{
	static const uint64_t after[] = {KPNP_MSG_TABLEDEF, KPNP_MSG_TABLEDEF, KPNP_MSG_CLASSDEF, KPNP_MSG_TABLESET};
	static const uint64_t later[] = {KPNP_MSG_HELLO, KPNP_MSG_LEVEL, KPNP_MSG_TABLEDEF, KPNP_MSG_TABLEDEF,
		KPNP_MSG_TABLEDEF, KPNP_MSG_CLASSDEF, KPNP_MSG_CLASSDEF, KPNP_MSG_CLASSDEF, KPNP_MSG_CLASSDEF, KPNP_MSG_TABLESET,
		KPNP_MSG_READY};
	kpnp_class_desc c;
	msg m[MSGS];
	sh_client a;
	sh_client b;
	size_t ready;
	size_t n;

	memset(g_s0, 0, sizeof g_s0);
	level_with_thing();
	conn_with(&a, 1u, NULL);
	conn_with(&b, 2u, NULL);
	TEST_ASSERT(kpnp_server_level(g.s, a.cid, kpnp_entity_of(1u)) == KPNP_OK);
	ready = s0_msgs(&a, &g_s0[0], m);
	TEST_CHECK(add_two_tables(2u, 8u) == KPNP_OK); /* 6, 7 */
	TEST_CHECK(g.s->decl_n == 7u);
	c = thing_class(6u, "Later");
	g_fd[1].param = 3u; /* its Model names table 3 */
	TEST_CHECK(kpnp_server_classes(g.s, &c, 1u) == KPNP_OK); /* 8 */
	TEST_CHECK(set(3u, 7u, "snd") == KPNP_OK);                /* 9 */
	n = s0_msgs(&a, &g_s0[0], m);
	TEST_CHECK(n == ready + 4u && types_are(m + ready, n - ready, after, 4u));
	if (n == ready + 4u) {
		TEST_CHECK(tabledef_is(&m[ready], 2u, 8u) && tabledef_is(&m[ready + 1u], 3u, 8u));
		TEST_CHECK(m[ready + 2u].body.p[0] == 6u && tableset_is(m[ready + 3u].body, 3u, 7u, "snd"));
	}
	TEST_CHECK(class_num(6u) == 8u && g.s->decl_n == 9u);
	TEST_CHECK(kpnp_session_note_s0_acked(sess_of(&a), sess_of(&a)->s0_end) == KPNP_OK);
	TEST_CHECK(kpnp_session_decl_acked(sess_of(&a)) == 9u);
	TEST_ASSERT(kpnp_server_level(g.s, b.cid, kpnp_entity_of(2u)) == KPNP_OK);
	n = s0_msgs(&b, &g_s0[1], m);
	TEST_CHECK(types_are(m, n, later, sizeof later / sizeof later[0]));
	TEST_CHECK(sh_destroy(&g));
}

/* One connection stating tight and one stating nothing, both given the level; then late, which must return KPNP_OK
   and close the first with reason 2 and the text want, the second going on. */
static void late_table_closes(const lims *tight, kpnp_result (*late)(void), const char *want)
{
	kpnp_ev_closed e;
	sh_client a;
	sh_client b;

	level_with_thing();
	conn_with(&a, 1u, tight);
	conn_with(&b, 2u, NULL);
	TEST_ASSERT(kpnp_server_level(g.s, a.cid, kpnp_entity_of(1u)) == KPNP_OK);
	TEST_ASSERT(kpnp_server_level(g.s, b.cid, kpnp_entity_of(2u)) == KPNP_OK);
	TEST_CHECK(late() == KPNP_OK);
	TEST_CHECK(kpnp_srv_ending(slot_of(&a)) && !kpnp_srv_ending(slot_of(&b)));
	e = closed_of(&a);
	TEST_CHECK(e.reason.v == KPNP_CLOSE_LIMITS && e.cause == KPNP_CAUSE_CANNOT_HOLD);
	TEST_CHECK_(text_is(e.text, want), "text %.*s", (int)e.text.n, (const char *)e.text.p);
	TEST_CHECK(sh_destroy(&g));
}

static kpnp_result late_one(void)
{
	return add_table(2u, 8u, 8u);
}

static kpnp_result late_two(void)
{
	return add_two_tables(2u, 2u);
}

/* 7.6, REQ-LIMIT-003, REQ-TABLE-013: a table declared after READY that passes a connection's max_tables, or tables
   whose entries pass its max_table_entries (the level's table 1 has 4; two more of 2 make 8 against 7), close that
   connection with reason 2 and say what was needed; the call returns KPNP_OK and the other connection goes on. */
static void late_table_limits(void)
{
	lims tight;

	memset(&tight, 0, sizeof tight);
	tight.tables = 1u;
	late_table_closes(&tight, late_one, "the level needs 2 tables; the client holds 1");
	memset(&tight, 0, sizeof tight);
	tight.entries = 7u;
	late_table_closes(&tight, late_two, "the level needs 8 table entries; the client holds 7");
}

/* 7.5, 11.2, REQ-TABLE-013: a table declared while a level change is in flight, the next level begun and sent to one
   connection while the other still has the level before, reaches the first after its READY and not the second,
   which finds it once, in the batch of its kpnp_server_level. */
static void table_during_a_level_change(void)
{
	msg m[MSGS];
	sh_client a;
	sh_client b;
	size_t na;
	size_t nb;
	size_t k;
	size_t found = 0u;

	memset(g_s0, 0, sizeof g_s0);
	level_with_thing();
	conn_with(&a, 1u, NULL);
	conn_with(&b, 2u, NULL);
	TEST_ASSERT(kpnp_server_level(g.s, a.cid, kpnp_entity_of(1u)) == KPNP_OK);
	TEST_ASSERT(kpnp_server_level(g.s, b.cid, kpnp_entity_of(2u)) == KPNP_OK);
	TEST_ASSERT(sh_level(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_classes_min(&g) == KPNP_OK);
	TEST_ASSERT(kpnp_server_level(g.s, b.cid, kpnp_entity_of(2u)) == KPNP_OK);
	na = s0_msgs(&a, &g_s0[0], m);
	nb = s0_msgs(&b, &g_s0[1], m);
	TEST_CHECK(add_table(9u, 4u, 8u) == KPNP_OK);
	TEST_CHECK(s0_msgs(&a, &g_s0[0], m) == na); /* the level before: nothing of the next */
	TEST_CHECK(s0_msgs(&b, &g_s0[1], m) == nb + 1u && tabledef_is(&m[nb], 9u, 4u));
	TEST_ASSERT(kpnp_server_level(g.s, a.cid, kpnp_entity_of(1u)) == KPNP_OK);
	na = s0_msgs(&a, &g_s0[0], m);
	for (k = 0u; k < na; k++) {
		found += tabledef_is(&m[k], 9u, 4u) ? 1u : 0u;
	}
	TEST_CHECK_(found == 1u, "the table is %u times on the stream of the connection that changed level late",
	            (unsigned)found);
	TEST_CHECK(sh_destroy(&g));
}

/* ---- acknowledgement ---- */

/* The stream-0 end after each of n entries set on a's connection (index i % 4 of table 1). */
static void sets_with_ends(const sh_client *a, size_t n, uint64_t *end)
{
	size_t i;

	for (i = 0u; i < n; i++) {
		TEST_CHECK(set(1u, (uint32_t)(i % 4u), i % 2u == 0u ? "ab" : "c") == KPNP_OK);
		end[i] = sess_of(a)->s0_end.v;
	}
}

static uint32_t acked_at(const sh_client *a, uint64_t off)
{
	TEST_CHECK(kpnp_session_note_s0_acked(sess_of(a), kpnp_stream_off_of(off)) == KPNP_OK);
	return kpnp_session_decl_acked(sess_of(a));
}

/* 7.5, 8.5, REQ-CLASS-015: nothing is acknowledged before the batch; then the batch, and each declaration after
   READY once stream 0 is acknowledged to its end, not a byte before. */
static void acked_rises_with_stream0(void)
{
	uint64_t end[3];
	uint64_t batch;
	sh_client a;

	level_with_thing();
	conn_with(&a, 1u, NULL);
	TEST_ASSERT(kpnp_server_level(g.s, a.cid, kpnp_entity_of(1u)) == KPNP_OK);
	batch = sess_of(&a)->s0_end.v;
	sets_with_ends(&a, 3u, end); /* 6, 7, 8 */
	TEST_CHECK(acked_at(&a, batch - 1u) == 0u);
	TEST_CHECK(acked_at(&a, batch) == 5u);
	TEST_CHECK(acked_at(&a, end[0] - 1u) == 5u);
	TEST_CHECK(acked_at(&a, end[0]) == 6u);
	TEST_CHECK(acked_at(&a, end[2] - 1u) == 7u);
	TEST_CHECK(acked_at(&a, end[2]) == 8u);
	TEST_CHECK(acked_at(&a, end[1]) == 8u); /* an older offset changes nothing */
	TEST_CHECK(sh_destroy(&g));
}

/* REQ-CLASS-015: with more declarations unacknowledged than the ring holds, the newest entry takes each newer
   number: the number it held is answered late, with the next, and no number is ever answered before stream 0
   covers it. */
static void ring_full_late_never_early(void)
{
	uint64_t end[KPNP_SESSION_DECL_RING + 3u];
	sh_client a;
	size_t i;

	level_with_thing();
	conn_with(&a, 1u, NULL);
	TEST_ASSERT(kpnp_server_level(g.s, a.cid, kpnp_entity_of(1u)) == KPNP_OK);
	sets_with_ends(&a, KPNP_SESSION_DECL_RING + 3u, end); /* numbers 6 to 24 */
	for (i = 0u; i < KPNP_SESSION_DECL_RING + 3u; i++) {
		uint32_t k = acked_at(&a, end[i]);

		TEST_CHECK_(k <= 6u + i, "after %u: %u", (unsigned)i, (unsigned)k); /* never early */
		if (i + 1u < KPNP_SESSION_DECL_RING) {
			TEST_CHECK(k == 6u + i); /* in the ring: at once */
		} else if (i < KPNP_SESSION_DECL_RING + 2u) {
			TEST_CHECK(k == 6u + KPNP_SESSION_DECL_RING - 2u); /* the replaced entries: late */
		}
	}
	TEST_CHECK(acked_at(&a, end[KPNP_SESSION_DECL_RING + 2u]) == 6u + KPNP_SESSION_DECL_RING + 2u);
	TEST_CHECK(sh_destroy(&g));
}

/* ---- the client's limits ---- */

/* 5.6, 7.6, REQ-LIMIT-002 to -004: a level that needs a client's limit is sent to the client that states it, and
   closes the connection of the client that states one less with reason 2, cause CANNOT_HOLD, its text naming the
   limit. kind: 0 classes, 1 tables, 2 table entries, 3 table bytes. */
static void limit_at_level(int kind, const char *text)
{
	lims at;
	lims below;
	kpnp_ev_closed e;
	sh_client a;
	sh_client b;

	memset(&at, 0, sizeof at);
	at.classes = kind == 0 ? 3u : 0u; /* the least classes and Thing */
	at.tables = kind == 1 ? 2u : 0u;
	at.entries = kind == 2 ? 5u : 0u;
	at.bytes = kind == 3 ? 6u : 0u;
	below = at;
	below.classes -= below.classes != 0u ? 1u : 0u;
	below.tables -= below.tables != 0u ? 1u : 0u;
	below.entries -= below.entries != 0u ? 1u : 0u;
	below.bytes -= below.bytes != 0u ? 1u : 0u;
	sh_config(&g, 2u);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_classes_min(&g) == KPNP_OK && add_tables(4u, 16u, 1u) == KPNP_OK);
	TEST_ASSERT(add_thing(5u, "Thing") == KPNP_OK && set(1u, 0u, "abcd") == KPNP_OK && set(2u, 0u, "ef") == KPNP_OK);
	conn_with(&a, 1u, &at);
	conn_with(&b, 2u, &below);
	TEST_CHECK(kpnp_server_level(g.s, a.cid, kpnp_entity_of(1u)) == KPNP_OK);
	TEST_CHECK(kpnp_server_level(g.s, b.cid, kpnp_entity_of(1u)) == KPNP_E_CLOSED);
	e = closed_of(&b);
	TEST_CHECK_(e.reason.v == KPNP_CLOSE_LIMITS && e.cause == KPNP_CAUSE_CANNOT_HOLD, "limit %d", kind);
	TEST_CHECK_(text_is(e.text, text), "limit %d: %.*s", kind, (int)e.text.n, (const char *)e.text.p);
	TEST_CHECK(slot_of(&a)->level_gen == g.s->level_gen);
	TEST_CHECK(sh_destroy(&g));
}

static void limits_at_the_level(void)
{
	limit_at_level(0, "the level needs 3 classes; the client holds 2");
	limit_at_level(1, "the level needs 2 tables; the client holds 1");
	limit_at_level(2, "the level needs 5 table entries; the client holds 4");
	limit_at_level(3, "the level needs 6 table bytes; the client holds 5");
}

/* 5.6, 7.6, REQ-LIMIT-002, REQ-LIMIT-004: after READY a class and a value that a client's max_classes and
   max_table_bytes still hold reach it; the next one that passes a limit closes that connection with reason 2,
   another connection has it, and the call returns KPNP_OK. */
static void limits_after_ready(void)
{
	lims tight;
	kpnp_ev_closed e;
	msg m[MSGS];
	sh_client a;
	sh_client b;
	size_t n;

	memset(g_s0, 0, sizeof g_s0);
	memset(&tight, 0, sizeof tight);
	tight.classes = 4u;
	tight.bytes = 3u;
	level_with_thing();
	conn_with(&a, 1u, &tight);
	conn_with(&b, 2u, NULL);
	TEST_ASSERT(kpnp_server_level(g.s, a.cid, kpnp_entity_of(1u)) == KPNP_OK);
	TEST_ASSERT(kpnp_server_level(g.s, b.cid, kpnp_entity_of(1u)) == KPNP_OK);
	TEST_CHECK(add_thing(6u, "Fourth") == KPNP_OK && set(1u, 1u, "abc") == KPNP_OK);
	TEST_CHECK(!kpnp_srv_ending(slot_of(&a)));
	TEST_CHECK(set(1u, 2u, "d") == KPNP_OK); /* 4 bytes */
	TEST_CHECK(kpnp_srv_ending(slot_of(&a)) && !kpnp_srv_ending(slot_of(&b)));
	e = closed_of(&a);
	TEST_CHECK(e.reason.v == KPNP_CLOSE_LIMITS && e.cause == KPNP_CAUSE_CANNOT_HOLD);
	TEST_CHECK(text_is(e.text, "the level needs 4 table bytes; the client holds 3"));
	n = s0_msgs(&b, &g_s0[1], m);
	TEST_CHECK(n >= 3u && m[n - 1u].type == KPNP_MSG_TABLESET && tableset_is(m[n - 1u].body, 1u, 2u, "d"));
	TEST_CHECK(sh_destroy(&g));
	level_with_thing();
	conn_with(&a, 1u, &tight);
	TEST_ASSERT(kpnp_server_level(g.s, a.cid, kpnp_entity_of(1u)) == KPNP_OK);
	TEST_CHECK(add_thing(6u, "Fourth") == KPNP_OK && !kpnp_srv_ending(slot_of(&a)));
	TEST_CHECK(add_thing(7u, "Fifth") == KPNP_OK && kpnp_srv_ending(slot_of(&a))); /* 5 classes */
	e = closed_of(&a);
	TEST_CHECK(text_is(e.text, "the level needs 5 classes; the client holds 4"));
	TEST_CHECK(sh_destroy(&g));
}

/* 8.5: a baseline is optional: one for an entity at a client's max_entities is left out for it, in its batch and
   after READY, and sent to a client that holds the entity; the one at max_entities - 1 reaches both. */
static void baseline_beyond_max_entities_left_out(void)
{
	lims few;
	msg m[MSGS];
	size_t na;
	size_t nb;
	sh_client a;
	sh_client b;

	memset(g_s0, 0, sizeof g_s0);
	memset(&few, 0, sizeof few);
	few.entities = 8u;
	level_with_thing();
	TEST_ASSERT(base(8u, 5u, 1u, 0u) == KPNP_OK && base(7u, 5u, 1u, 0u) == KPNP_OK);
	conn_with(&a, 1u, &few);
	conn_with(&b, 2u, NULL);
	TEST_ASSERT(kpnp_server_level(g.s, a.cid, kpnp_entity_of(1u)) == KPNP_OK);
	TEST_ASSERT(kpnp_server_level(g.s, b.cid, kpnp_entity_of(1u)) == KPNP_OK);
	TEST_CHECK(base(9u, 5u, 1u, 0u) == KPNP_OK);
	na = s0_msgs(&a, &g_s0[0], m);
	TEST_CHECK(na >= 2u && m[na - 2u].type == KPNP_MSG_BASELINE && m[na - 2u].body.p[0] == 7u);
	TEST_CHECK(na >= 1u && m[na - 1u].type == KPNP_MSG_READY);
	nb = s0_msgs(&b, &g_s0[1], m);
	TEST_CHECK(nb == na + 2u && m[nb - 1u].type == KPNP_MSG_BASELINE && m[nb - 1u].body.p[0] == 9u);
	TEST_CHECK(!kpnp_srv_ending(slot_of(&a)));
	TEST_CHECK(sh_destroy(&g));
}

/* The BASELINE messages of m[0..n): how many, and the entity numbers (each below 128) in a string of bytes. */
static size_t baseline_entities(const msg *m, size_t n, uint8_t *out, size_t room)
{
	size_t i;
	size_t k = 0u;

	for (i = 0u; i < n; i++) {
		if (m[i].type == KPNP_MSG_BASELINE && k < room) {
			out[k++] = m[i].body.p[0];
		}
	}
	return k;
}

/* Class 6 "Owned": one field, Owner, a U32 that names an entity (7.3, encoding 5). */
static kpnp_result add_owned(void)
{
	kpnp_field_desc fd;
	kpnp_field_bind fb;
	kpnp_class_desc c;

	memset(&fd, 0, sizeof fd);
	memset(&fb, 0, sizeof fb);
	fd.size = (uint32_t)sizeof fd;
	fb.size = (uint32_t)sizeof fb;
	fb.ctype = KPNP_CT_U32;
	fb.name = "Owner";
	fb.count = 1u;
	fd.enc = 5u;
	fd.bind = &fb;
	memset(&c, 0, sizeof c);
	c.size = (uint32_t)sizeof c;
	c.id = kpnp_class_id_of(6u);
	c.kind = KPNP_KIND_ENTITY;
	c.name = "Owned";
	c.row_size = sizeof(uint32_t);
	c.fields = &fd;
	c.field_count = 1u;
	return kpnp_server_classes(g.s, &c, 1u);
}

static kpnp_result base_owned(uint32_t e, uint32_t owner)
{
	return kpnp_server_baseline(g.s, kpnp_entity_of(e), kpnp_class_id_of(6u), &owner);
}

/* 7.6, REQ-LIMIT-001: the entity bound covers the value of an entity field. A baseline whose Owner is at a client's
   max_entities, or above it, is left out for that client, in its batch and after READY (8.5: a baseline is
   optional; unit.server_snap shows what a snapshot does after it); Owner 7 (max_entities - 1) and 0 are sent; a client
   that holds the value has all of them. */
static void baseline_field_beyond_max_entities_left_out(void)
{
	lims few;
	msg m[MSGS];
	uint8_t got[8];
	size_t na;
	size_t nb;
	sh_client a;
	sh_client b;

	memset(g_s0, 0, sizeof g_s0);
	memset(&few, 0, sizeof few);
	few.entities = 8u;
	level_with_thing();
	TEST_ASSERT(add_owned() == KPNP_OK);
	TEST_ASSERT(base_owned(1u, 7u) == KPNP_OK && base_owned(2u, 8u) == KPNP_OK && base_owned(3u, 9u) == KPNP_OK);
	TEST_ASSERT(base_owned(7u, 0u) == KPNP_OK); /* no entity named: sent */
	conn_with(&a, 1u, &few);
	conn_with(&b, 2u, NULL);
	TEST_ASSERT(kpnp_server_level(g.s, a.cid, kpnp_entity_of(1u)) == KPNP_OK);
	TEST_ASSERT(kpnp_server_level(g.s, b.cid, kpnp_entity_of(1u)) == KPNP_OK);
	TEST_CHECK(base_owned(4u, 7u) == KPNP_OK && base_owned(5u, 8u) == KPNP_OK && base_owned(6u, 9u) == KPNP_OK);
	na = s0_msgs(&a, &g_s0[0], m);
	TEST_CHECK(baseline_entities(m, na, got, sizeof got) == 3u && memcmp(got, "\x01\x07\x04", 3u) == 0);
	nb = s0_msgs(&b, &g_s0[1], m);
	TEST_CHECK(baseline_entities(m, nb, got, sizeof got) == 7u && memcmp(got, "\x01\x02\x03\x07\x04\x05\x06", 7u) == 0);
	TEST_CHECK(!kpnp_srv_ending(slot_of(&a)) && !kpnp_srv_ending(slot_of(&b)));
	TEST_CHECK(sh_destroy(&g));
}

/* ---- stream 0 full ---- */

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

/* 7.6: a declaration after READY that a connection's stream 0 cannot take now closes that connection for a fault
   of this side (reason 1, cause FAULT); the other connection has it, and the call returns KPNP_OK. */
static void stream0_full_closes_that_one(void)
{
	kpnp_param_change p;
	kpnp_ev_closed e;
	sh_client a;
	sh_client b;
	size_t k;

	sh_config(&g, 2u);
	g.cfg.conn_arena_budget = least_budget();
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_classes_min(&g) == KPNP_OK && add_tables(4u, 16u, 0u) == KPNP_OK);
	conn_with(&a, 1u, NULL);
	conn_with(&b, 2u, NULL);
	TEST_ASSERT(kpnp_server_level(g.s, a.cid, kpnp_entity_of(1u)) == KPNP_OK);
	TEST_ASSERT(kpnp_server_level(g.s, b.cid, kpnp_entity_of(1u)) == KPNP_OK);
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
	TEST_CHECK(add_thing(5u, "Thing") == KPNP_OK);
	TEST_CHECK(kpnp_srv_ending(slot_of(&a)) && !kpnp_srv_ending(slot_of(&b)));
	e = closed_of(&a);
	TEST_CHECK(e.reason.v == KPNP_CLOSE_PROTOCOL && e.cause == KPNP_CAUSE_FAULT);
	TEST_CHECK(sh_destroy(&g));
}

/* kpnp_endpump.h, Room: a connection whose events wait for room in the server's event store takes a declaration
   after READY all the same: it stays open, the TABLESET on its stream 0, and its event comes once the store has
   room. */
static void events_waiting_take_a_declaration(void)
{
	static uint8_t big[262144];
	kpnp_endev_ref held[2];
	kpnp_command c;
	uint8_t body[64];
	msg m[MSGS];
	size_t len = 0u;
	size_t n;
	sh_client a;
	kpnp_srv_slot *x;

	memset(g_s0, 0, sizeof g_s0);
	level_with_thing();
	conn_with(&a, 1u, NULL);
	TEST_ASSERT(kpnp_server_level(g.s, a.cid, kpnp_entity_of(1u)) == KPNP_OK);
	x = slot_of(&a);
	TEST_ASSERT(x != NULL && g.s->store.largest <= sizeof big);
	if (x == NULL) {
		return;
	}
	TEST_CHECK(kpnp_endevents_put(&g.s->store, kpnp_span_of(big, g.s->store.largest), &held[0]));
	TEST_CHECK(kpnp_endevents_put(&g.s->store, kpnp_span_of(big, g.s->store.largest), &held[1]));
	memset(&c, 0, sizeof c);
	c.size = (uint32_t)sizeof c;
	c.text = kpnp_span_of("say hi", 6u);
	TEST_ASSERT(kpnp_command_write(&c, kpnp_mspan_of(body, sizeof body), &len) == KPNP_OK);
	TEST_CHECK(sh_send(&g, &a, KPNP_MSG_COMMAND, body, len) == KPNP_OK);
	sh_at(&g, 1000000u); /* 10: the hold of a second is over at the next poll */
	(void)s0_msgs(&a, &g_s0[0], m);
	TEST_CHECK(x->conn.events_wait);
	TEST_CHECK(set(1u, 0u, "busy") == KPNP_OK);
	TEST_CHECK(!kpnp_srv_ending(x) && x->conn.events_wait);
	n = s0_msgs(&a, &g_s0[0], m);
	TEST_CHECK(n >= 1u && m[n - 1u].type == KPNP_MSG_TABLESET && tableset_is(m[n - 1u].body, 1u, 0u, "busy"));
	kpnp_endevents_pop(&g.s->store, held[0]);
	kpnp_endevents_pop(&g.s->store, held[1]);
	TEST_CHECK(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_COMMAND);
	TEST_CHECK(sh_destroy(&g));
}

/* 9.1, 9.2: what was given to a connection before a declaration after its READY goes before it on stream 0: the
   units and records held for the next flush go out first, so a reliable LEGACY, a TABLESET and a LEGACY reach it
   in the order of the calls, and so do an EVENT, a TABLESET and an EVENT. */
static void held_bytes_go_before_a_declaration(void)
{
	static const uint8_t u[] = {12u, 'l', 0u};
	static const uint64_t units[] = {KPNP_MSG_LEGACY, KPNP_MSG_TABLESET, KPNP_MSG_LEGACY};
	static const uint64_t events[] = {KPNP_MSG_EVENT, KPNP_MSG_TABLESET, KPNP_MSG_EVENT};
	kpnp_class_desc ev;
	kpnp_game_bytes gb;
	kpnp_event_out e;
	msg m[MSGS];
	size_t before;
	size_t n;
	sh_client a;

	memset(g_s0, 0, sizeof g_s0);
	level_with_thing();
	memset(&ev, 0, sizeof ev);
	ev.size = (uint32_t)sizeof ev;
	ev.id = kpnp_class_id_of(6u);
	ev.kind = KPNP_KIND_EVENT;
	ev.name = "MYMOD_ev";
	TEST_ASSERT(kpnp_server_classes(g.s, &ev, 1u) == KPNP_OK);
	conn_with(&a, 1u, NULL);
	TEST_ASSERT(kpnp_server_level(g.s, a.cid, kpnp_entity_of(1u)) == KPNP_OK);
	before = s0_msgs(&a, &g_s0[0], m);
	memset(&gb, 0, sizeof gb);
	gb.size = (uint32_t)sizeof gb;
	gb.kind = KPNP_GB_LEGACY;
	gb.unit = kpnp_span_of(u, sizeof u);
	gb.reliable = 1u;
	TEST_CHECK(kpnp_server_game_bytes(g.s, a.cid, &gb) == KPNP_OK);
	TEST_CHECK(set(1u, 0u, "x") == KPNP_OK);
	TEST_CHECK(kpnp_server_game_bytes(g.s, a.cid, &gb) == KPNP_OK);
	n = s0_msgs(&a, &g_s0[0], m);
	TEST_CHECK(n == before + 3u && types_are(m + before, n - before, units, 3u));
	before = n;
	memset(&e, 0, sizeof e);
	e.size = (uint32_t)sizeof e;
	e.cls = kpnp_class_id_of(6u);
	e.tick = kpnp_tick_of(1u);
	e.reliable = 1u;
	TEST_CHECK(kpnp_server_send_event(g.s, a.cid, &e) == KPNP_OK);
	TEST_CHECK(set(1u, 1u, "y") == KPNP_OK);
	TEST_CHECK(kpnp_server_send_event(g.s, a.cid, &e) == KPNP_OK);
	n = s0_msgs(&a, &g_s0[0], m);
	TEST_CHECK(n == before + 3u && types_are(m + before, n - before, events, 3u));
	TEST_CHECK(!kpnp_srv_ending(slot_of(&a)));
	TEST_CHECK(sh_destroy(&g));
}

/* ---- refusals ---- */

/* What a refusal must leave as it was. */
typedef struct held {
	uint32_t decl_n;
	size_t classes;
	size_t tables;
	uint64_t values;
	uint64_t bytes;
	size_t baselines;
	size_t used;
} held;

static held held_now(void)
{
	held h;

	h.decl_n = g.s->decl_n;
	h.classes = g.s->class_n;
	h.tables = kpnp_schema_table_count(g.s->schema);
	h.values = kpnp_schema_value_count(g.s->schema);
	h.bytes = kpnp_schema_value_bytes(g.s->schema);
	h.baselines = kpnp_schema_baseline_count(g.s->schema);
	h.used = kpnp_arena_used(&g.s->level_arena);
	return h;
}

/* Whether the server holds what it held before. */
static bool unchanged(const held *before)
{
	held b = held_now();

	return before->decl_n == b.decl_n && before->classes == b.classes && before->tables == b.tables &&
	       before->values == b.values && before->bytes == b.bytes && before->baselines == b.baselines &&
	       before->used == b.used;
}

/* 7.2, 7.5, 8.5, REQ-TABLE-003 to -006, -008, -009, REQ-BASELINE-005 to -007: each misuse of a declare call is
   refused and changes nothing (numbers, schema and level arena): a table number the level has or given twice in a
   call, a table number of zero, also after a connection has the level; an entry of a table not declared, at its
   entries, a value longer than the length or with a zero byte; a baseline of entity 0, of a class not declared or
   not of kind 1, a second one for an entity, no row for a class with one, a value its field cannot carry (an index
   at its table's entries); a class of kind 2 after READY. */
static void refusals_change_nothing(void)
{
	static const char zero[] = {'a', '\0', 'b'};
	kpnp_table_desc t0;
	kpnp_class_desc c;
	sh_client a;
	held before;

	level_with_thing();
	TEST_ASSERT(set(1u, 0u, "keep") == KPNP_OK && base(3u, 5u, 1u, 1u) == KPNP_OK);
	before = held_now();
	TEST_CHECK(add_tables(4u, 16u, 0u) == KPNP_E_INVALID);
	memset(&t0, 0, sizeof t0);
	t0.size = (uint32_t)sizeof t0;
	t0.id = kpnp_table_id_of(0u);
	t0.entries = 4u;
	t0.length = 8u;
	t0.name = "kp.sounds";
	TEST_CHECK(kpnp_server_tables(g.s, &t0, 1u) == KPNP_E_INVALID);
	TEST_CHECK(set(2u, 0u, "a") == KPNP_E_INVALID);
	TEST_CHECK(set(1u, 4u, "a") == KPNP_E_INVALID);
	TEST_CHECK(set(1u, 0u, "0123456789abcdefg") == KPNP_E_INVALID);
	TEST_CHECK(kpnp_server_table_set(g.s, kpnp_table_id_of(1u), kpnp_table_ix_of(0u), kpnp_span_of(zero, 3u)) ==
		KPNP_E_INVALID);
	TEST_CHECK(base(0u, 5u, 1u, 1u) == KPNP_E_INVALID && base(4u, 9u, 1u, 1u) == KPNP_E_INVALID);
	TEST_CHECK(base(4u, 1u, 1u, 1u) == KPNP_E_INVALID && base(3u, 5u, 1u, 1u) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_server_baseline(g.s, kpnp_entity_of(4u), kpnp_class_id_of(5u), NULL) == KPNP_E_INVALID);
	TEST_CHECK(base(4u, 5u, 1u, 4u) == KPNP_E_RANGE); /* table 1 has 4 entries */
	TEST_CHECK(unchanged(&before));
	TEST_CHECK(kpnp_schema_value_len(g.s->schema, kpnp_table_id_of(1u), kpnp_table_ix_of(0u)) == 4u);
	TEST_CHECK(base(4u, 5u, 1u, 3u) == KPNP_OK);
	before = held_now();
	TEST_CHECK(kpnp_server_tables(g.s, NULL, 0u) == KPNP_OK && unchanged(&before));
	conn_with(&a, 1u, NULL);
	TEST_ASSERT(kpnp_server_level(g.s, a.cid, kpnp_entity_of(1u)) == KPNP_OK);
	before = held_now();
	TEST_CHECK(add_tables(4u, 16u, 0u) == KPNP_E_INVALID && kpnp_server_tables(g.s, NULL, 0u) == KPNP_OK);
	c = thing_class(9u, "Player2");
	c.kind = KPNP_KIND_PLAYER;
	c.field_count = 0u;
	c.fields = NULL;
	TEST_CHECK(kpnp_server_classes(g.s, &c, 1u) == KPNP_E_STATE);
	TEST_CHECK(unchanged(&before));
	TEST_CHECK(sh_destroy(&g));
}

/* kpnp/kpnp.h, kpnp_server_baseline: a baseline of the highest entity a client can state needs its number kept
   by entity that far: KPNP_E_NOMEM, nothing changed, on 32 bits and 64 alike. */
static void baseline_far_entity_is_nomem(void)
{
	held before;

	level_with_thing();
	before = held_now();
	TEST_CHECK(base(KPNP_CLIENT_LIMIT_MAX - 1u, 5u, 1u, 1u) == KPNP_E_NOMEM);
	TEST_CHECK(unchanged(&before));
	TEST_CHECK(base(3u, 5u, 1u, 1u) == KPNP_OK);
	TEST_CHECK(sh_destroy(&g));
}

/* The declare calls before the first level are KPNP_E_STATE. */
static void no_level_is_state(void)
{
	kpnp_class_desc c;

	sh_config(&g, 1u);
	TEST_ASSERT(kpnp_server_create(&g.cfg, &g.s) == KPNP_OK);
	c = thing_class(5u, "Thing");
	TEST_CHECK(add_tables(4u, 16u, 0u) == KPNP_E_STATE && set(1u, 0u, "a") == KPNP_E_STATE);
	TEST_CHECK(base(1u, 5u, 0u, 0u) == KPNP_E_STATE && kpnp_server_classes(g.s, &c, 1u) == KPNP_E_STATE);
	TEST_CHECK(sh_destroy(&g));
}

/* kpnp/kpnp.h, the declare calls: the level's last number is UINT32_MAX; a call that would pass it is KPNP_E_LIMIT
   and changes nothing. White-box: the counter set near its end. */
static void numbers_end_at_uint32_max(void)
{
	held before;

	level_with_thing();
	g.s->decl_n = UINT32_MAX - 1u;
	TEST_CHECK(set(1u, 0u, "a") == KPNP_OK && g.s->decl_n == UINT32_MAX);
	before = held_now();
	TEST_CHECK(set(1u, 0u, "b") == KPNP_E_LIMIT);
	TEST_CHECK(base(1u, 5u, 0u, 0u) == KPNP_E_LIMIT && add_tables(4u, 16u, 2u) == KPNP_E_LIMIT);
	TEST_CHECK(add_thing(6u, "Late") == KPNP_E_LIMIT);
	TEST_CHECK(unchanged(&before));
	g.s->decl_n = UINT32_MAX - 1u;
	TEST_CHECK(add_tables(4u, 16u, 2u) == KPNP_E_LIMIT); /* one more table than numbers left */
	TEST_CHECK(sh_destroy(&g));
}

/* The numbers' arrays: the classes' grows to the highest class number and no further, the baselines' to the
   highest entity given one (2048 baselines given in rising order take 4096 entries, 32704 bytes in all with the
   arrays before), never to a client's limit. The baselines are of a class of no field, which packs to no bytes, so
   that each takes one block of the counting allocator (the level arena takes a chunk a block, and the allocator's
   table holds 4096). */
static void number_memory_for_2048_baselines(void)
{
	kpnp_class_desc c;
	size_t one;
	size_t used;
	uint32_t e;

	level_with_thing();
	c = thing_class(7u, "Plain");
	c.fields = NULL;
	c.field_count = 0u;
	c.row_size = 0u;
	TEST_ASSERT(kpnp_server_classes(g.s, &c, 1u) == KPNP_OK);
	TEST_CHECK(g.s->class_decl_n == 16u);
	TEST_ASSERT(kpnp_server_baseline(g.s, kpnp_entity_of(1u), kpnp_class_id_of(7u), NULL) == KPNP_OK);
	used = kpnp_arena_used(&g.s->level_arena);
	TEST_ASSERT(kpnp_server_baseline(g.s, kpnp_entity_of(2u), kpnp_class_id_of(7u), NULL) == KPNP_OK);
	one = kpnp_arena_used(&g.s->level_arena) - used; /* a baseline and no array */
	for (e = 3u; e <= 2048u; e++) {
		TEST_ASSERT(kpnp_server_baseline(g.s, kpnp_entity_of(e), kpnp_class_id_of(7u), NULL) == KPNP_OK);
	}
	TEST_CHECK(g.s->base_decl_n == 4096u && base_num(2048u) == g.s->decl_n);
	TEST_CHECK_(kpnp_arena_used(&g.s->level_arena) - used <= 2047u * one + 32704u - 16u * 4u + 8u * 16u,
		"%u bytes", (unsigned)(kpnp_arena_used(&g.s->level_arena) - used));
	TEST_CHECK(sh_destroy(&g));
}

/* ---- the level's context ---- */

/* 7.2, 7.5, 8.5: a connection's context answers the level's classes, tables and baselines while the level is the
   server's, and none of them once a level is begun: a superseded level's context answers no class. */
static void superseded_context_answers_nothing(void)
{
	const kpnp_rec_ctx *ctx;
	const kpnp_table_env *env;
	const kpnp_wval *row = NULL;
	kpnp_class_id cls = kpnp_class_id_of(0u);
	kpnp_tabledef t;
	kpnp_srv_slot *x;
	sh_client a;

	level_with_thing();
	TEST_ASSERT(base(3u, 5u, 9u, 2u) == KPNP_OK);
	conn_with(&a, 1u, NULL);
	TEST_ASSERT(kpnp_server_level(g.s, a.cid, kpnp_entity_of(1u)) == KPNP_OK);
	x = slot_of(&a);
	ctx = kpnp_session_decl_rec_ctx(x->conn.sess);
	env = kpnp_session_decl_tables(x->conn.sess);
	TEST_ASSERT(ctx != NULL && env != NULL);
	if (ctx == NULL || env == NULL) {
		return;
	}
	memset(&t, 0, sizeof t);
	t.size = (uint32_t)sizeof t;
	TEST_CHECK(ctx->class_of(ctx->user, kpnp_class_id_of(5u)) != NULL);
	TEST_CHECK(env->table_of(env->user, kpnp_table_id_of(1u), &t) == KPNP_OK && t.entries == 4u);
	TEST_CHECK(ctx->start_of(ctx->user, KPNP_START_BASELINE, kpnp_entity_of(3u), kpnp_class_id_of(5u), &cls, &row) ==
		KPNP_OK);
	TEST_CHECK(cls.v == 5u && row != NULL && row[0].v == 9u && row[1].v == 2u);
	TEST_CHECK(ctx->start_of(ctx->user, KPNP_START_BASE, kpnp_entity_of(3u), kpnp_class_id_of(5u), &cls, &row) ==
		KPNP_EMPTY);
	TEST_ASSERT(sh_level(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_CHECK(ctx->class_of(ctx->user, kpnp_class_id_of(5u)) == NULL && ctx->input_class == NULL);
	TEST_CHECK(env->table_of(env->user, kpnp_table_id_of(1u), &t) == KPNP_EMPTY);
	TEST_CHECK(ctx->start_of(ctx->user, KPNP_START_BASELINE, kpnp_entity_of(3u), kpnp_class_id_of(5u), &cls, &row) ==
		KPNP_EMPTY);
	TEST_CHECK(sh_destroy(&g));
}

/* ---- an index field judged in a tick ---- */

/* 7.3, 7.4, REQ-FORM-001, REQ-FNAME-030, REQ-FNAME-031: a class of the server names a table its level declares;
   a tick's index at the table's entries - 1 is taken, one at its entries is KPNP_E_RANGE, and 0 (none) is
   taken. */
static void index_field_judged_by_its_table(void)
{
	kpnp_class_id cls[3];
	thing rows[3];
	kpnp_rows w;

	level_with_thing();
	memset(rows, 0, sizeof rows);
	cls[0] = kpnp_class_id_of(0u);
	cls[1] = cls[2] = kpnp_class_id_of(5u);
	memset(&w, 0, sizeof w);
	w.size = (uint32_t)sizeof w;
	w.base = rows;
	w.stride = sizeof rows[0];
	w.class_of = cls;
	w.count = 3u;
	rows[1].model = 3u;
	TEST_CHECK(kpnp_server_tick(g.s, kpnp_tick_of(1u), &w) == KPNP_OK);
	rows[2].model = 4u;
	TEST_CHECK(kpnp_server_tick(g.s, kpnp_tick_of(2u), &w) == KPNP_E_RANGE);
	rows[2].model = 0u;
	TEST_CHECK(kpnp_server_tick(g.s, kpnp_tick_of(3u), &w) == KPNP_OK);
	TEST_CHECK(sh_destroy(&g));
}

/* ---- the allocation sweep ---- */

/* A refusal that changed what the server holds is KPNP_E_STATE, which expect refuses. */
static kpnp_result kept(kpnp_result r, const held *before)
{
	return r != KPNP_OK && !unchanged(before) ? KPNP_E_STATE : r;
}

/* Each declare call, several times: the level arena takes a block of the allocator inside each (one chunk a
   block); a refusal of any changes nothing. */

static kpnp_result declare_all(kpnp_server *s)
{
	kpnp_result r = KPNP_OK;
	held before;
	uint32_t e;

	for (e = 1u; e <= 12u && r == KPNP_OK; e++) {
		thing t;

		memset(&t, 0, sizeof t);
		t.count = e;
		before = held_now();
		r = kept(kpnp_server_baseline(s, kpnp_entity_of(e * 3u), kpnp_class_id_of(5u), &t), &before);
		if (r == KPNP_OK) {
			before = held_now();
			r = kept(set(1u, e % 4u, e % 2u != 0u ? "abcdefghijklmno" : "p"), &before);
		}
		if (r == KPNP_OK && e % 4u == 0u) {
			kpnp_class_desc c = thing_class(100u + e, e == 4u ? "A" : e == 8u ? "B" : "C");

			before = held_now();
			r = kept(kpnp_server_classes(s, &c, 1u), &before);
		}
	}
	return r;
}

static kpnp_result sweep_run(void *ctx, const kpnp_allocator *a, const kpnp_random *r)
{
	kpnp_result res;

	(void)ctx;
	sh_config(&g, 1u);
	g.cfg.alloc = a;
	g.cfg.random = r;
	res = kpnp_server_create(&g.cfg, &g.s);
	if (res != KPNP_OK) {
		return res;
	}
	res = sh_level(&g, KPNP_LEVEL_OPEN);
	if (res == KPNP_OK) {
		res = sh_classes_min(&g);
	}
	if (res == KPNP_OK) {
		res = add_tables(4u, 16u, 0u);
	}
	if (res == KPNP_OK) {
		res = add_thing(5u, "Thing");
	}
	if (res == KPNP_OK) {
		res = declare_all(g.s);
	}
	kpnp_server_destroy(g.s);
	g.s = NULL;
	return res;
}

static bool expect_nomem(void *ctx, size_t failed_call, kpnp_result result)
{
	(void)ctx;
	return failed_call == 0u ? result == KPNP_OK : result == KPNP_E_NOMEM;
}

static kpnp_test_alloc g_sweep;

/* Every allocation the declare calls make fails in turn: KPNP_E_NOMEM each time, nothing changed, nothing left. */
static void sweep_alloc_declare_calls(void)
{
	kpnp_test_sweep_case k;
	kpnp_test_sweep_result res;

	memset(&k, 0, sizeof k);
	k.run = sweep_run;
	k.expect = expect_nomem;
	k.seed = 7u;
	k.limit = 400u;
	kpnp_test_sweep_alloc(&g_sweep, &k, &res);
	TEST_CHECK(res.check.failed == 0u && res.injected >= 4u);
	TEST_MSG("%s (runs %llu, calls %llu)", res.check.first, (unsigned long long)res.runs,
		(unsigned long long)res.calls_to_finish);
}

/* A connection from 10.0.0.1 given the level, made without asserting: KPNP_E_NOMEM when any step does not go as it
   does with every allocation granted. */
static kpnp_result late_conn(sh_client *c)
{
	uint8_t body[64];
	size_t len = 0u;
	kpnp_hello m;

	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	m.offered_count = 1u;
	m.offered[0] = kpnp_proto_ver_of(1u);
	if (sh_accept(&g, c, 1u, 1000u) != KPNP_OK ||
	    kpnp_hello_write(&m, KPNP_FROM_CLIENT, kpnp_mspan_of(body, sizeof body), &len) != KPNP_OK ||
	    sh_dgram(&g, &c->addr, sh_stream_dg(c, KPNP_MSG_HELLO, body, len)) != KPNP_OK || sh_next(&g) != KPNP_OK ||
	    g.ev.kind != KPNP_SEV_CONNECTED || kpnp_server_level(g.s, c->cid, kpnp_entity_of(1u)) != KPNP_OK) {
		return KPNP_E_NOMEM;
	}
	return KPNP_OK;
}

/* The declare calls of a table during play: two tables in one call once a connection has the level, a class that
   names one and an entry of it, each a refusal that changes nothing. */
static kpnp_result late_sweep_run(void *ctx, const kpnp_allocator *a, const kpnp_random *r)
{
	sh_client c;
	held before;
	kpnp_class_desc k;
	kpnp_result res;

	(void)ctx;
	memset(&c, 0, sizeof c);
	sh_config(&g, 1u);
	g.cfg.alloc = a;
	g.cfg.random = r;
	res = kpnp_server_create(&g.cfg, &g.s);
	if (res != KPNP_OK) {
		return res;
	}
	res = sh_level(&g, KPNP_LEVEL_OPEN);
	res = res == KPNP_OK ? sh_classes_min(&g) : res;
	res = res == KPNP_OK ? add_tables(4u, 16u, 0u) : res;
	res = res == KPNP_OK ? late_conn(&c) : res;
	if (res == KPNP_OK) {
		before = held_now();
		res = kept(add_two_tables(2u, 8u), &before);
	}
	if (res == KPNP_OK) {
		k = thing_class(6u, "Later");
		g_fd[1].param = 3u;
		before = held_now();
		res = kept(kpnp_server_classes(g.s, &k, 1u), &before);
	}
	if (res == KPNP_OK) {
		before = held_now();
		res = kept(set(3u, 7u, "snd"), &before);
	}
	(void)sh_poll_all(&g, c.cid);
	kpnp_server_destroy(g.s);
	g.s = NULL;
	return res;
}

/* A connection's failure is closed for this side's fault and the call still returns KPNP_OK, so an injected failure
   gives KPNP_OK or KPNP_E_NOMEM; one with none gives KPNP_OK. */
static bool expect_ok_or_nomem(void *ctx, size_t failed_call, kpnp_result result)
{
	(void)ctx;
	return result == KPNP_OK || (failed_call != 0u && result == KPNP_E_NOMEM);
}

/* kpnp/kpnp.h, kpnp_server_tables: every allocation of a run that declares tables during
   play fails in turn: nothing leaks, nothing is misused, and a refused declare call changes nothing. */
static void sweep_alloc_late_tables(void)
{
	kpnp_test_sweep_case k;
	kpnp_test_sweep_result res;

	memset(&k, 0, sizeof k);
	k.run = late_sweep_run;
	k.expect = expect_ok_or_nomem;
	k.seed = 9u;
	k.limit = 600u;
	kpnp_test_sweep_alloc(&g_sweep, &k, &res);
	TEST_CHECK(res.check.failed == 0u && res.injected >= 4u);
	TEST_MSG("%s (runs %llu, calls %llu)", res.check.first, (unsigned long long)res.runs,
		(unsigned long long)res.calls_to_finish);
}

/* ---- the numbers against a model ---- */

/* kpnp_srv_decl_nums_of against a model of the numbers: a run of seeded declare calls, refused ones among them,
   each taken one numbered one above the last, a class's by its number and a baseline's by its entity; tables
   among them, after the level's first, as a server may declare them during the level. */
static void numbers_against_a_model(void)
{
	static uint32_t cls_model[320];
	static uint32_t base_model[600];
	static bool table_model[40];
	kpnp_test_rand rnd = kpnp_test_rand_seed(11u);
	uint32_t next = 5u;
	size_t i;

	memset(cls_model, 0, sizeof cls_model);
	memset(base_model, 0, sizeof base_model);
	memset(table_model, 0, sizeof table_model);
	cls_model[1] = 2u;
	cls_model[2] = 3u;
	cls_model[5] = 5u;
	level_with_thing();
	for (i = 0u; i < 1000u; i++) {
		uint32_t pick = (uint32_t)(kpnp_test_rand_next(&rnd) % 4u);
		uint32_t v = (uint32_t)(kpnp_test_rand_next(&rnd) % 300u);
		kpnp_result r;

		if (pick == 0u) {
			r = base(v + 1u, 5u, 1u, 0u);
			TEST_CHECK(r == (base_model[v + 1u] == 0u ? KPNP_OK : KPNP_E_INVALID));
			base_model[v + 1u] = r == KPNP_OK ? ++next : base_model[v + 1u];
		} else if (pick == 1u) {
			kpnp_class_desc c = thing_class(v + 10u, "X");
			char name[8] = {'C', (char)('a' + v % 26u), (char)('a' + v / 26u % 26u), '\0'};

			c.name = name;
			r = kpnp_server_classes(g.s, &c, 1u);
			TEST_CHECK(r == (cls_model[v + 10u] == 0u ? KPNP_OK : KPNP_E_INVALID));
			if (r == KPNP_OK) {
				cls_model[v + 10u] = ++next;
			}
		} else if (pick == 2u) {
			r = set(1u, v % 4u, "v");
			next += r == KPNP_OK ? 1u : 0u;
		} else {
			r = add_table(10u + v % 40u, 1u, 4u); /* a number given before is refused */
			TEST_CHECK(r == (table_model[v % 40u] ? KPNP_E_INVALID : KPNP_OK));
			table_model[v % 40u] = true;
			next += r == KPNP_OK ? 1u : 0u;
		}
		TEST_CHECK(g.s->decl_n == next);
	}
	for (i = 0u; i < 320u; i++) {
		TEST_CHECK_(class_num((uint32_t)i) == cls_model[i], "class %u", (unsigned)i);
	}
	for (i = 0u; i < 600u; i++) {
		TEST_CHECK_(base_num((uint32_t)i) == base_model[i], "entity %u", (unsigned)i);
	}
	TEST_CHECK(sh_destroy(&g));
}

/* ---- the room of the table values ---- */

/* Table 1 of entries entries of length bytes, filled to max_table_bytes in steps: each entry's value grows from one
   byte to length, doubling, so the entries' blocks take the room they take at most (kpnp_schema_values_need). */
static kpnp_result fill_tables(uint64_t entries, uint64_t length)
{
	static uint8_t v[256];
	uint64_t len;
	uint64_t e;
	kpnp_result r = add_tables(entries, length, 0u);

	memset(v, 'v', sizeof v);
	for (len = 1u; r == KPNP_OK && len <= length; len *= 2u) {
		for (e = 0u; r == KPNP_OK && e < entries; e++) {
			r = kpnp_server_table_set(g.s, kpnp_table_id_of(1u), kpnp_table_ix_of((uint32_t)e),
			                          kpnp_span_of(v, (size_t)len));
		}
	}
	return r;
}

/* kpnp/kpnp.h, the server's configuration: the level arena holds the table values the server keeps beside its
   tables and manifest, whatever its budget: at the default, and at the floor (max_table_bytes + max_manifest and the
   room of kpnp_endpump_arena_room), tables filled to max_table_bytes, by many short entries or by fewer long ones,
   take every TABLESET with no KPNP_E_NOMEM; a byte below the floor is KPNP_E_INVALID. */
static void table_values_fit_default_and_floor(void)
{
	/* entries, length: 64 KiB each. The last ones reach the bound: the values grow from one byte by doubling, so each
	   entry takes a block for every step, and the entries are many (kpnp_schema_values_need). */
	static const uint64_t shape[8][2] = {{4096u, 16u}, {65536u, 1u}, {256u, 256u}, {32768u, 2u},
	                                     {16384u, 4u}, {8192u, 8u}, {1024u, 64u}, {512u, 128u}};
	size_t floor;
	kpnp_allocator malloc_port;
	size_t pass;
	size_t k;
	kpnp_result r;

	kpnp_malloc_alloc_init(&malloc_port);
	sh_config(&g, 1u);
	floor = (size_t)(g.lim.max_table_bytes + g.lim.max_manifest) + kpnp_endpump_arena_room(&g.lim, KPNP_ROOM_SERVER);
	TEST_ASSERT(floor > (size_t)(g.lim.max_table_bytes + g.lim.max_manifest) + 4u * (size_t)g.lim.max_table_bytes);
	g.cfg.level_arena_budget = floor - 1u;
	TEST_CHECK(kpnp_server_create(&g.cfg, &g.s) == KPNP_E_INVALID);
	for (pass = 0u; pass < 2u; pass++) {
		for (k = 0u; k < sizeof shape / sizeof shape[0]; k++) {
			sh_config(&g, 1u);
			g.cfg.alloc = &malloc_port; /* the harness's adapter holds 4096 blocks, and each value is one */
			g.cfg.level_arena_budget = pass == 0u ? 0u : floor;
			TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
			TEST_ASSERT(sh_classes_min(&g) == KPNP_OK);
			r = fill_tables(shape[k][0], shape[k][1]);
			TEST_CHECK_(r == KPNP_OK, "%s, entries %u of %u bytes: %d", pass == 0u ? "default" : "floor",
			            (unsigned)shape[k][0], (unsigned)shape[k][1], (int)r);
			TEST_CHECK(sh_destroy(&g));
		}
	}
}

/* 7.5, kpnp/kpnp.h, the server's configuration: the room of the table values counts the tables of a level whenever
   they are declared: at the floor, with a connection given the level first, a table declared after READY and filled
   to max_table_bytes takes every TABLESET with no KPNP_E_NOMEM. */
static void table_values_after_ready_within_the_floor(void)
{
	static const uint64_t shape[3][2] = {{4096u, 16u}, {65536u, 1u}, {512u, 128u}};
	kpnp_allocator malloc_port;
	size_t floor;
	sh_client a;
	size_t k;
	kpnp_result r;

	kpnp_malloc_alloc_init(&malloc_port);
	for (k = 0u; k < sizeof shape / sizeof shape[0]; k++) {
		sh_config(&g, 1u);
		g.cfg.alloc = &malloc_port;
		floor = (size_t)(g.lim.max_table_bytes + g.lim.max_manifest) +
		        kpnp_endpump_arena_room(&g.lim, KPNP_ROOM_SERVER);
		g.cfg.level_arena_budget = floor;
		TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
		TEST_ASSERT(sh_classes_min(&g) == KPNP_OK);
		conn_with(&a, 1u, NULL);
		TEST_ASSERT(kpnp_server_level(g.s, a.cid, kpnp_entity_of(1u)) == KPNP_OK);
		r = fill_tables(shape[k][0], shape[k][1]);
		TEST_CHECK_(r == KPNP_OK, "entries %u of %u bytes after READY: %d", (unsigned)shape[k][0],
		            (unsigned)shape[k][1], (int)r);
		TEST_CHECK(kpnp_schema_value_bytes(g.s->schema) == g.lim.max_table_bytes);
		TEST_CHECK(sh_destroy(&g));
	}
}

/* kpnp/kpnp.h, the server's configuration: the room of the table values is not set aside from the level's other
   declarations. A server at the floor with 16 bytes of tables, whose manifest has filled what the arena holds
   (KPNP_E_NOMEM), then declares a table and sets 16 bytes within every limit: KPNP_E_NOMEM, as the header says. */
static void manifest_first_then_values_nomem(void)
{
	static char text[4000][8];
	kpnp_allocator malloc_port;
	kpnp_manifest_entry e;
	kpnp_result r = KPNP_OK;
	size_t i;

	kpnp_malloc_alloc_init(&malloc_port);
	sh_config(&g, 1u);
	g.cfg.alloc = &malloc_port;
	g.lim.max_table_bytes = 16u;
	g.lim.max_manifest = 65536u;
	g.cfg.level_arena_budget = (size_t)(g.lim.max_table_bytes + g.lim.max_manifest) +
	                           kpnp_endpump_arena_room(&g.lim, KPNP_ROOM_SERVER);
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	memset(&e, 0, sizeof e);
	e.size = (uint32_t)sizeof e;
	for (i = 0u; i < sizeof text / sizeof text[0] && r == KPNP_OK; i++) {
		(void)snprintf(text[i], sizeof text[i], "%x", (unsigned)i);
		e.path = text[i];
		r = kpnp_server_manifest(g.s, &e, 1u);
	}
	TEST_CHECK_(r == KPNP_E_NOMEM, "the manifest ends in %d after %u entries", (int)r, (unsigned)i);
	TEST_CHECK(add_tables(1u, 16u, 0u) == KPNP_E_NOMEM || fill_tables(1u, 16u) == KPNP_E_NOMEM);
	TEST_CHECK(sh_destroy(&g));
}

TEST_LIST = {
	{"manifest_first_then_values_nomem", manifest_first_then_values_nomem},
	{"table_values_fit_default_and_floor", table_values_fit_default_and_floor},
	{"table_values_after_ready_within_the_floor", table_values_after_ready_within_the_floor},
	{"batch_holds_every_declaration", batch_holds_every_declaration},
	{"after_ready_on_two_connections", after_ready_on_two_connections},
	{"table_after_ready", table_after_ready},
	{"late_table_limits", late_table_limits},
	{"table_during_a_level_change", table_during_a_level_change},
	{"acked_rises_with_stream0", acked_rises_with_stream0},
	{"ring_full_late_never_early", ring_full_late_never_early},
	{"limits_at_the_level", limits_at_the_level},
	{"limits_after_ready", limits_after_ready},
	{"baseline_beyond_max_entities_left_out", baseline_beyond_max_entities_left_out},
	{"baseline_field_beyond_max_entities_left_out", baseline_field_beyond_max_entities_left_out},
	{"stream0_full_closes_that_one", stream0_full_closes_that_one},
	{"events_waiting_take_a_declaration", events_waiting_take_a_declaration},
	{"held_bytes_go_before_a_declaration", held_bytes_go_before_a_declaration},
	{"refusals_change_nothing", refusals_change_nothing},
	{"baseline_far_entity_is_nomem", baseline_far_entity_is_nomem},
	{"no_level_is_state", no_level_is_state},
	{"numbers_end_at_uint32_max", numbers_end_at_uint32_max},
	{"number_memory_for_2048_baselines", number_memory_for_2048_baselines},
	{"superseded_context_answers_nothing", superseded_context_answers_nothing},
	{"index_field_judged_by_its_table", index_field_judged_by_its_table},
	{"sweep_alloc_declare_calls", sweep_alloc_declare_calls},
	{"sweep_alloc_late_tables", sweep_alloc_late_tables},
	{"numbers_against_a_model", numbers_against_a_model},
	{NULL, NULL}
};
