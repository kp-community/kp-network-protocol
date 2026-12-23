/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.session_decl: a client's declarations through its session (conn/kpnp_session_decl.h; 7.2, 7.5, 7.6, 8.5):
   the events of CLASSDEF, TABLEDEF, TABLESET and BASELINE, at sign-on and mid-level; the protocol error and the
   diagnostic of each rule broken and each limit passed; LEVEL dropping every declaration of the level before; a
   level arena that cannot hold a declaration; the staging scratch a client takes and a server does not; the binding
   of a class for its records, and the scratch row of an EVENT's record taken with its class. The bodies are
   written byte by byte here (kpnp_test_body.h). */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "conn/kpnp_session_decl.h"
#include "kpnp/diag.h"
#include "kpnp_test_body.h"
#include "kpnp_test_refmodel.h"
#include "kpnp_test_session_pair.h"

#define T0 UINT64_C(1000000)

static kpnp_test_session_pair g_pair;
static body g_body;

static kpnp_test_pair_side *cli(void)
{
	return &g_pair.client;
}

static void connect_with(const kpnp_params_config *c)
{
	kpnp_params_config s = kpnp_test_pair_config(KPNP_FROM_SERVER);

	TEST_ASSERT(kpnp_test_session_pair_connect(&g_pair, c, &s, kpnp_time_of(T0)) == KPNP_OK);
}

static void connect_pair(void)
{
	kpnp_params_config c = kpnp_test_pair_config(KPNP_FROM_CLIENT);

	connect_with(&c);
}

static kpnp_result to_client(uint64_t type, kpnp_span b)
{
	return kpnp_test_session_pair_recv(&g_pair, cli(), KPNP_PLACE_S0, kpnp_msg_type_of(type), b);
}

static kpnp_span body_span(void)
{
	return kpnp_span_of(g_body.b, g_body.n);
}

/* ---- bodies ---- */

/* 7.1: LEVEL serial, flags 0, tick 100 ms, player 1, game "main", map "m1", title "Level", movement "kp.pmove". */
static kpnp_span level_body(uint64_t serial)
{
	memset(&g_body, 0, sizeof g_body);
	put_varint(&g_body, serial);
	put_varint(&g_body, 0u);
	put_varint(&g_body, 100000u);
	put_varint(&g_body, 1u);
	put_text(&g_body, "main");
	put_text(&g_body, "m1");
	put_text(&g_body, "Level");
	put_text(&g_body, "kp.pmove");
	put_varint(&g_body, 0u);
	return body_span();
}

/* 7.2: a CLASSDEF of id, kind and name; with index_table not 0, one field "TST_ix", an index (encoding 4) into
   that table, else one field "TST_v" of form 0. */
static kpnp_span class_body(uint64_t id, uint64_t kind, const char *name, uint64_t index_table)
{
	memset(&g_body, 0, sizeof g_body);
	put_varint(&g_body, id);
	put_varint(&g_body, kind);
	put_text(&g_body, name);
	put_varint(&g_body, kind == KPNP_KIND_CLIENT_EVENT ? 1u : 0u);
	put_varint(&g_body, 1u);
	put_text(&g_body, index_table != 0u ? "TST_ix" : "TST_v");
	put_varint(&g_body, 0u);
	put_varint(&g_body, index_table != 0u ? 4u : 0u);
	put_varint(&g_body, index_table);
	put_varint(&g_body, 0u);
	return body_span();
}

/* 7.5: a TABLEDEF. */
static kpnp_span table_body(uint64_t id, uint64_t entries, uint64_t length)
{
	memset(&g_body, 0, sizeof g_body);
	put_varint(&g_body, id);
	put_text(&g_body, "TST_tab");
	put_varint(&g_body, entries);
	put_varint(&g_body, length);
	return body_span();
}

/* 7.5: a TABLESET of value text. */
static kpnp_span set_body(uint64_t id, uint64_t index, const char *value)
{
	memset(&g_body, 0, sizeof g_body);
	put_varint(&g_body, id);
	put_varint(&g_body, index);
	put_bytes(&g_body, value, strlen(value));
	return body_span();
}

/* 8.5: a BASELINE of entity e, class cls (of one form 0 field) and its field v. */
static kpnp_span baseline_body(uint64_t e, uint64_t cls, uint64_t v)
{
	memset(&g_body, 0, sizeof g_body);
	put_varint(&g_body, e);
	put_varint(&g_body, cls);
	put_byte(&g_body, 0x04u); /* head: bit 2, field 0 */
	put_varint(&g_body, v);
	return body_span();
}

/* 11.1: READY of serial. */
static kpnp_span ready_body(uint64_t serial)
{
	memset(&g_body, 0, sizeof g_body);
	put_varint(&g_body, serial);
	return body_span();
}

static void on_level(uint64_t serial)
{
	TEST_ASSERT(to_client(KPNP_MSG_LEVEL, level_body(serial)) == KPNP_OK);
}

/* The client's session took the message with one event of kind, and is not dead. */
static bool took(uint64_t type, kpnp_span b, kpnp_session_ev_kind kind)
{
	size_t before = kpnp_test_pair_events(cli(), kind);

	return to_client(type, b) == KPNP_OK && kpnp_test_pair_events(cli(), kind) == before + 1u &&
	       kpnp_test_pair_proto_error(cli()) == 0u;
}

/* The client's session refused the message as a protocol error with diag. */
static bool refused(uint64_t type, kpnp_span b, uint32_t diag)
{
	return to_client(type, b) == KPNP_E_PROTOCOL && kpnp_test_pair_proto_error(cli()) == diag;
}

/* ---- events ---- */

/* 7.2, 7.5, 8.5, REQ-CLASS-013, REQ-TABLE-001, REQ-TABLE-007: each declaration gives its event, the record of a
   table, a value and a baseline being the body; a class with an index field compiles against the table declared
   before it; classes and values come after READY too; the classes, tables and baselines are read through the
   context and the environment the session gives. */
static void declarations_give_events(void)
{
	const kpnp_session_event *e;
	const kpnp_rec_ctx *ctx;
	const kpnp_wval *row = NULL;
	kpnp_class_id id = kpnp_class_id_of(0u);
	kpnp_tabledef t;

	connect_pair();
	on_level(1u);
	TEST_CHECK(took(KPNP_MSG_TABLEDEF, table_body(1u, 4u, 8u), KPNP_SESEV_TABLE));
	e = kpnp_test_pair_last_event(cli(), KPNP_SESEV_TABLE);
	TEST_CHECK(e != NULL);
	if (e == NULL) {
		return;
	}
	TEST_CHECK(e->table.v == 1u && e->record.n == g_body.n);
	TEST_CHECK(took(KPNP_MSG_CLASSDEF, class_body(3u, KPNP_KIND_ENTITY, "TST_ent", 1u), KPNP_SESEV_CLASS));
	TEST_CHECK(took(KPNP_MSG_CLASSDEF, class_body(1u, KPNP_KIND_PLAYER, "TST_pl", 0u), KPNP_SESEV_CLASS));
	TEST_CHECK(took(KPNP_MSG_CLASSDEF, class_body(2u, KPNP_KIND_INPUT, "TST_in", 0u), KPNP_SESEV_CLASS));
	TEST_CHECK(took(KPNP_MSG_TABLESET, set_body(1u, 2u, "abc"), KPNP_SESEV_TABLE_SET));
	TEST_CHECK(took(KPNP_MSG_BASELINE, baseline_body(5u, 3u, 2u), KPNP_SESEV_BASELINE));
	e = kpnp_test_pair_last_event(cli(), KPNP_SESEV_BASELINE);
	TEST_CHECK(e != NULL);
	if (e == NULL) {
		return;
	}
	TEST_CHECK(e->class_id.v == 3u);
	TEST_ASSERT(to_client(KPNP_MSG_READY, ready_body(1u)) == KPNP_OK);
	TEST_CHECK(took(KPNP_MSG_CLASSDEF, class_body(4u, KPNP_KIND_EVENT, "TST_ev", 0u), KPNP_SESEV_CLASS));
	TEST_CHECK(took(KPNP_MSG_TABLESET, set_body(1u, 2u, ""), KPNP_SESEV_TABLE_SET));
	ctx = kpnp_session_decl_rec_ctx(cli()->s);
	TEST_CHECK(ctx != NULL);
	if (ctx == NULL) {
		return;
	}
	TEST_CHECK(ctx->class_of(ctx->user, kpnp_class_id_of(4u)) != NULL && ctx->input_class != NULL);
	TEST_CHECK(ctx->start_of(ctx->user, KPNP_START_BASELINE, kpnp_entity_of(5u), id, &id, &row) == KPNP_OK);
	TEST_CHECK(row != NULL);
	if (row == NULL) {
		return;
	}
	TEST_CHECK(id.v == 3u && row[0].v == 2u);
	memset(&t, 0, sizeof t);
	t.size = (uint32_t)sizeof t;
	TEST_CHECK(kpnp_session_decl_tables(cli()->s)->table_of(kpnp_session_decl_tables(cli()->s)->user,
		kpnp_table_id_of(1u), &t) == KPNP_OK && t.entries == 4u);
}

/* A kref_bytes of the body just written. */
static kref_bytes ref_body(void)
{
	kref_bytes b;

	b.p = g_body.b;
	b.n = g_body.n;
	return b;
}

/* 7.3, 8.5, REQ-FORM-001, REQ-FORM-005: a record with an index field (a BASELINE of a class whose field indexes a
   table of 300 entries) is read by the session as the reference model reads it: index 299 is the value both give,
   and 300, at the table's entries, is a protocol error to both. */
static void index_record_against_the_reference(void)
{
	kref_model *m = kref_model_create(2048u, KREF_MAX_FIELDS);
	const kpnp_rec_ctx *ctx;
	const kpnp_wval *row = NULL;
	const kref_val *v;
	kpnp_class_id id = kpnp_class_id_of(0u);

	TEST_CHECK(m != NULL);
	if (m == NULL) {
		return;
	}
	kref_level(m, 1u);
	connect_pair();
	on_level(1u);
	TEST_CHECK(took(KPNP_MSG_TABLEDEF, table_body(1u, 300u, 8u), KPNP_SESEV_TABLE));
	TEST_CHECK(kref_tabledef(m, ref_body()) == KREF_OK);
	TEST_CHECK(took(KPNP_MSG_CLASSDEF, class_body(3u, KPNP_KIND_ENTITY, "TST_ent", 1u), KPNP_SESEV_CLASS));
	TEST_CHECK(kref_classdef(m, ref_body()) == KREF_OK);
	TEST_CHECK(took(KPNP_MSG_BASELINE, baseline_body(5u, 3u, 299u), KPNP_SESEV_BASELINE));
	TEST_CHECK(kref_baseline(m, ref_body()) == KREF_OK);
	ctx = kpnp_session_decl_rec_ctx(cli()->s);
	TEST_CHECK(ctx != NULL);
	v = kref_map_get(m->baselines, 5u, 0u);
	TEST_CHECK(v != NULL);
	if (ctx != NULL && v != NULL) {
		TEST_CHECK(ctx->start_of(ctx->user, KPNP_START_BASELINE, kpnp_entity_of(5u), id, &id, &row) == KPNP_OK);
		TEST_CHECK(row != NULL && id.v == 3u);
		TEST_CHECK(row != NULL && row[0].v == v->v && v->v == 299u);
	}
	TEST_CHECK(refused(KPNP_MSG_BASELINE, baseline_body(6u, 3u, 300u), KPNP_DIAG_BASELINE_BAD));
	TEST_CHECK(kref_baseline(m, ref_body()) == KREF_PROTOCOL);
	kref_model_destroy(m);
}

/* ---- rules and limits ---- */

/* The declarations before a case: table 1 of 4 entries, classes 1 (kind 2, "TST_pl"), 2 (kind 4) and 3 (kind 1),
   a baseline for entity 5. */
static void level_with_declarations(void)
{
	connect_pair();
	on_level(1u);
	TEST_ASSERT(took(KPNP_MSG_TABLEDEF, table_body(1u, 4u, 8u), KPNP_SESEV_TABLE));
	TEST_ASSERT(took(KPNP_MSG_CLASSDEF, class_body(1u, KPNP_KIND_PLAYER, "TST_pl", 0u), KPNP_SESEV_CLASS));
	TEST_ASSERT(took(KPNP_MSG_CLASSDEF, class_body(2u, KPNP_KIND_INPUT, "TST_in", 0u), KPNP_SESEV_CLASS));
	TEST_ASSERT(took(KPNP_MSG_CLASSDEF, class_body(3u, KPNP_KIND_ENTITY, "TST_ent", 0u), KPNP_SESEV_CLASS));
	TEST_ASSERT(took(KPNP_MSG_BASELINE, baseline_body(5u, 3u, 1u), KPNP_SESEV_BASELINE));
}

/* 7.2, 7.3, 7.5, 8.5, REQ-CLASS-006, -007, -009, REQ-FORM-005, REQ-TABLE-003, -008, REQ-BASELINE-004: each rule
   across messages broken closes the connection with the diagnostic of its message. */
static void rules_close_with_their_diag(void)
{
	level_with_declarations(); /* a class number twice */
	TEST_CHECK(refused(KPNP_MSG_CLASSDEF, class_body(3u, KPNP_KIND_EVENT, "TST_x", 0u), KPNP_DIAG_CLASS_BAD));
	level_with_declarations(); /* a class name twice */
	TEST_CHECK(refused(KPNP_MSG_CLASSDEF, class_body(9u, KPNP_KIND_EVENT, "TST_ent", 0u), KPNP_DIAG_CLASS_BAD));
	level_with_declarations(); /* a second class of kind 4 */
	TEST_CHECK(refused(KPNP_MSG_CLASSDEF, class_body(9u, KPNP_KIND_INPUT, "TST_in2", 0u), KPNP_DIAG_CLASS_BAD));
	level_with_declarations(); /* an index into a table not declared */
	TEST_CHECK(refused(KPNP_MSG_CLASSDEF, class_body(9u, KPNP_KIND_ENTITY, "TST_x", 2u), KPNP_DIAG_CLASS_BAD));
	level_with_declarations(); /* a table number twice */
	TEST_CHECK(refused(KPNP_MSG_TABLEDEF, table_body(1u, 1u, 1u), KPNP_DIAG_TABLE_BAD));
	level_with_declarations(); /* a value of a table not declared */
	TEST_CHECK(refused(KPNP_MSG_TABLESET, set_body(2u, 0u, "a"), KPNP_DIAG_TABLE_BAD));
	level_with_declarations(); /* a second baseline for an entity */
	TEST_CHECK(refused(KPNP_MSG_BASELINE, baseline_body(5u, 3u, 2u), KPNP_DIAG_BASELINE_BAD));
}

/* 8.5: a BASELINE of entity e and class cls whose one value has head byte head (bit 2 is field 0). */
static kpnp_span baseline_head_body(uint64_t e, uint64_t cls, uint8_t head)
{
	memset(&g_body, 0, sizeof g_body);
	put_varint(&g_body, e);
	put_varint(&g_body, cls);
	put_byte(&g_body, head);
	put_varint(&g_body, 1u);
	return body_span();
}

/* 7.5, 8.5, REQ-TABLE-004 to -006, REQ-BASELINE-005 to -007: what one message's reader refuses closes the
   connection with the diagnostic of its message: an index at the table's entries, a value one byte longer than its
   length or with a zero byte; a baseline of entity 0, of an entity at the client's max_entities (2048), of a class
   not of kind 1, or with head bit 0 or 1 set. The value at its length and the entity at max_entities - 1 are
   taken. */
static void read_path_refusals(void)
{
	static const uint8_t zero[] = {0x01u, 0x00u, 'a', 0x00u, 'b'}; /* table 1, index 0, "a\0b" */

	level_with_declarations();
	TEST_CHECK(refused(KPNP_MSG_TABLESET, set_body(1u, 4u, "a"), KPNP_DIAG_TABLE_BAD));
	level_with_declarations();
	TEST_CHECK(took(KPNP_MSG_TABLESET, set_body(1u, 3u, "abcdefgh"), KPNP_SESEV_TABLE_SET));
	TEST_CHECK(refused(KPNP_MSG_TABLESET, set_body(1u, 3u, "abcdefghi"), KPNP_DIAG_TABLE_BAD));
	level_with_declarations();
	TEST_CHECK(refused(KPNP_MSG_TABLESET, kpnp_span_of(zero, sizeof zero), KPNP_DIAG_TABLE_BAD));
	level_with_declarations();
	TEST_CHECK(refused(KPNP_MSG_BASELINE, baseline_body(0u, 3u, 1u), KPNP_DIAG_BASELINE_BAD));
	level_with_declarations();
	TEST_CHECK(took(KPNP_MSG_BASELINE, baseline_body(2047u, 3u, 1u), KPNP_SESEV_BASELINE));
	TEST_CHECK(refused(KPNP_MSG_BASELINE, baseline_body(2048u, 3u, 1u), KPNP_DIAG_BASELINE_BAD));
	level_with_declarations();
	TEST_CHECK(refused(KPNP_MSG_BASELINE, baseline_body(6u, 1u, 1u), KPNP_DIAG_BASELINE_BAD));
	level_with_declarations();
	TEST_CHECK(refused(KPNP_MSG_BASELINE, baseline_head_body(6u, 3u, 0x05u), KPNP_DIAG_BASELINE_BAD));
	level_with_declarations();
	TEST_CHECK(refused(KPNP_MSG_BASELINE, baseline_head_body(6u, 3u, 0x06u), KPNP_DIAG_BASELINE_BAD));
	level_with_declarations();
	TEST_CHECK(took(KPNP_MSG_BASELINE, baseline_head_body(6u, 3u, 0x04u), KPNP_SESEV_BASELINE));
}

/* 7.6, REQ-LIMIT-002 to -004, REQ-LIMIT-007: each limit the client stated is held at its value, and one past it
   closes the connection with KPNP_DIAG_DECL_LIMIT. */
static void limits_close_with_decl_limit(void)
{
	kpnp_params_config c = kpnp_test_pair_config(KPNP_FROM_CLIENT);

	c.own.max_classes = 2u;
	c.own.max_tables = 2u;
	c.own.max_table_entries = 5u;
	c.own.max_table_bytes = 4u;
	connect_with(&c);
	on_level(1u);
	TEST_CHECK(took(KPNP_MSG_CLASSDEF, class_body(1u, KPNP_KIND_PLAYER, "TST_a", 0u), KPNP_SESEV_CLASS));
	TEST_CHECK(took(KPNP_MSG_CLASSDEF, class_body(2u, 9u, "TST_b", 0u), KPNP_SESEV_CLASS));
	TEST_CHECK(refused(KPNP_MSG_CLASSDEF, class_body(3u, KPNP_KIND_ENTITY, "TST_c", 0u), KPNP_DIAG_DECL_LIMIT));
	connect_with(&c);
	on_level(1u);
	TEST_CHECK(took(KPNP_MSG_TABLEDEF, table_body(1u, 3u, 8u), KPNP_SESEV_TABLE));
	TEST_CHECK(refused(KPNP_MSG_TABLEDEF, table_body(2u, 3u, 8u), KPNP_DIAG_DECL_LIMIT));
	connect_with(&c);
	on_level(1u);
	TEST_CHECK(took(KPNP_MSG_TABLEDEF, table_body(1u, 3u, 8u), KPNP_SESEV_TABLE));
	TEST_CHECK(took(KPNP_MSG_TABLEDEF, table_body(2u, 2u, 8u), KPNP_SESEV_TABLE));
	TEST_CHECK(refused(KPNP_MSG_TABLEDEF, table_body(3u, 0u, 8u), KPNP_DIAG_DECL_LIMIT));
	connect_with(&c);
	on_level(1u);
	TEST_CHECK(took(KPNP_MSG_TABLEDEF, table_body(1u, 3u, 8u), KPNP_SESEV_TABLE));
	TEST_CHECK(took(KPNP_MSG_TABLESET, set_body(1u, 0u, "abc"), KPNP_SESEV_TABLE_SET));
	TEST_CHECK(took(KPNP_MSG_TABLESET, set_body(1u, 1u, "d"), KPNP_SESEV_TABLE_SET));
	TEST_CHECK(refused(KPNP_MSG_TABLESET, set_body(1u, 2u, "e"), KPNP_DIAG_DECL_LIMIT));
}

/* 7.2, 7.5, 8.5: a declaration before the first LEVEL belongs to no level, a protocol error with its message's
   diagnostic. */
static void before_level_refused(void)
{
	connect_pair();
	TEST_CHECK(refused(KPNP_MSG_TABLEDEF, table_body(1u, 1u, 1u), KPNP_DIAG_TABLE_BAD));
	connect_pair();
	TEST_CHECK(refused(KPNP_MSG_TABLESET, set_body(1u, 0u, "a"), KPNP_DIAG_TABLE_BAD));
	connect_pair();
	TEST_CHECK(refused(KPNP_MSG_BASELINE, baseline_body(5u, 3u, 1u), KPNP_DIAG_BASELINE_BAD));
}

/* 7.1, REQ-LEVEL-006: LEVEL drops every class, table, value and baseline of the level before; the same numbers
   are declared again. */
static void level_resets_all(void)
{
	const kpnp_session_event *e;
	kpnp_session_field_info f;
	kpnp_tabledef t;

	level_with_declarations();
	TEST_ASSERT(took(KPNP_MSG_TABLESET, set_body(1u, 0u, "abc"), KPNP_SESEV_TABLE_SET));
	on_level(2u);
	memset(&t, 0, sizeof t);
	t.size = (uint32_t)sizeof t;
	TEST_CHECK(kpnp_session_class_field(cli()->s, kpnp_class_id_of(3u), 0u, &f) == KPNP_E_STATE);
	TEST_CHECK(kpnp_session_decl_tables(cli()->s)->table_of(kpnp_session_decl_tables(cli()->s)->user,
		kpnp_table_id_of(1u), &t) == KPNP_EMPTY);
	TEST_CHECK(kpnp_session_decl_rec_ctx(cli()->s)->input_class == NULL);
	TEST_CHECK(took(KPNP_MSG_TABLEDEF, table_body(1u, 4u, 8u), KPNP_SESEV_TABLE));
	TEST_CHECK(took(KPNP_MSG_CLASSDEF, class_body(3u, KPNP_KIND_ENTITY, "TST_ent", 1u), KPNP_SESEV_CLASS));
	TEST_CHECK(took(KPNP_MSG_BASELINE, baseline_body(5u, 3u, 3u), KPNP_SESEV_BASELINE));
	TEST_CHECK(took(KPNP_MSG_TABLESET, set_body(1u, 0u, "abc"), KPNP_SESEV_TABLE_SET));
	e = kpnp_test_pair_last_event(cli(), KPNP_SESEV_LEVEL);
	TEST_CHECK(e != NULL && e->serial.v == 2u);
}

/* A declaration that level_arena cannot hold is KPNP_E_NOMEM with nothing of it taken: no event, no error, and the
   same message taken once there is room. */
static void nomem_takes_nothing(void)
{
	kpnp_arena_mark mark;
	size_t events;
	void *p = NULL;

	connect_pair();
	on_level(1u);
	TEST_ASSERT(took(KPNP_MSG_TABLEDEF, table_body(1u, 4u, 8u), KPNP_SESEV_TABLE));
	mark = kpnp_arena_mark_now(&cli()->level);
	TEST_ASSERT(kpnp_arena_alloc(&cli()->level, KPNP_TEST_PAIR_LEVEL_BYTES - kpnp_arena_used(&cli()->level), 1u,
		&p) == KPNP_OK);
	events = kpnp_test_pair_events(cli(), KPNP_SESEV_CLASS);
	TEST_CHECK(to_client(KPNP_MSG_CLASSDEF, class_body(3u, KPNP_KIND_ENTITY, "TST_ent", 1u)) == KPNP_E_NOMEM);
	TEST_CHECK(to_client(KPNP_MSG_TABLEDEF, table_body(2u, 4u, 8u)) == KPNP_E_NOMEM);
	TEST_CHECK(kpnp_test_pair_events(cli(), KPNP_SESEV_CLASS) == events && kpnp_test_pair_proto_error(cli()) == 0u);
	TEST_ASSERT(kpnp_arena_rewind(&cli()->level, mark) == KPNP_OK);
	TEST_CHECK(took(KPNP_MSG_CLASSDEF, class_body(3u, KPNP_KIND_ENTITY, "TST_ent", 1u), KPNP_SESEV_CLASS));
	TEST_CHECK(took(KPNP_MSG_TABLEDEF, table_body(2u, 4u, 8u), KPNP_SESEV_TABLE));
}

/* 7.6: a client's session takes the staging scratch, a server's does not. */
static void server_takes_no_stage(void)
{
	kpnp_params_config c = kpnp_test_pair_config(KPNP_FROM_CLIENT);
	kpnp_params_config s = kpnp_test_pair_config(KPNP_FROM_SERVER);

	TEST_CHECK(kpnp_session_decl_need(&s) == KPNP_SESSION_DECL_NEED);
	TEST_CHECK(kpnp_session_decl_need(&c) == KPNP_SESSION_DECL_NEED + KPNP_SESSION_DECL_STAGE);
	TEST_CHECK(KPNP_SESSION_DECL_STAGE >= KPNP_CLASS_MAX_FIELDS * sizeof(kpnp_fielddef));
	connect_pair();
	TEST_CHECK(kpnp_arena_used(&g_pair.client.conn) >= KPNP_SCHEMA_STAGE);
	TEST_CHECK(kpnp_arena_used(&g_pair.server.conn) <= kpnp_session_need(&s));
}

/* 7.2, 9.1: the binding of a class bound by the caller, and the size of its rows, for the endpoint to make the
   caller's row of a record; none for a class no binding holds, nor on a server. */
static void binding_of_a_class(void)
{
	static kpnp_bind_elem elem;
	static kpnp_session_class_bind bind;
	const kpnp_session_event *e;
	size_t row = 9u;

	connect_pair();
	memset(&elem, 0, sizeof elem);
	elem.ctype = KPNP_CT_U32;
	elem.name.len = 5u;
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): a counted text, its length beside it, no zero needed */
	memcpy(elem.name.text, "TST_v", 5u);
	memset(&bind, 0, sizeof bind);
	bind.kind = KPNP_KIND_EVENT;
	bind.any_name = true;
	bind.elems = &elem;
	bind.count = 1u;
	bind.row_size = 4u;
	TEST_ASSERT(kpnp_session_set_binds(cli()->s, &bind, 1u) == KPNP_OK);
	on_level(1u);
	TEST_CHECK(took(KPNP_MSG_CLASSDEF, class_body(4u, KPNP_KIND_EVENT, "TST_ev", 0u), KPNP_SESEV_CLASS));
	e = kpnp_test_pair_last_event(cli(), KPNP_SESEV_CLASS);
	TEST_CHECK(e != NULL);
	if (e == NULL) {
		return;
	}
	TEST_CHECK(e->bound);
	TEST_CHECK(took(KPNP_MSG_CLASSDEF, class_body(3u, KPNP_KIND_ENTITY, "TST_ent", 0u), KPNP_SESEV_CLASS));
	TEST_CHECK(kpnp_session_decl_binding(cli()->s, kpnp_class_id_of(4u), &row) != NULL && row == 4u);
	TEST_CHECK(kpnp_session_decl_binding(cli()->s, kpnp_class_id_of(3u), &row) == NULL && row == 0u);
	TEST_CHECK(kpnp_session_decl_binding(cli()->s, kpnp_class_id_of(7u), NULL) == NULL);
	TEST_CHECK(kpnp_session_decl_binding(g_pair.server.s, kpnp_class_id_of(4u), NULL) == NULL);
}

/* A binding of kind 3 for the class named name (any name when name is NULL), of the one field "TST_v" (a U32 at
   offset 0) in rows of row_size bytes. */
static kpnp_session_class_bind event_bind(const kpnp_bind_elem *elem, const char *name, size_t row_size)
{
	kpnp_session_class_bind b;

	memset(&b, 0, sizeof b);
	b.kind = KPNP_KIND_EVENT;
	b.any_name = name == NULL;
	if (name != NULL) {
		b.class_name.len = (uint8_t)strlen(name);
		/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): a counted text, its length beside it */
		memcpy(b.class_name.text, name, b.class_name.len);
	}
	b.elems = elem;
	b.count = 1u;
	b.row_size = row_size;
	return b;
}

/* 9.1: the scratch row an EVENT's record is made into is taken with the CLASSDEF of a class of kind 3 a binding
   holds, as large as its rows, never with a class of another kind; a larger one declared after READY grows it. A
   CLASSDEF whose row level_arena cannot hold is KPNP_E_NOMEM with nothing taken and the row as it was, and is taken
   once there is room. A LEVEL leaves no row, and a server has none. */
static void event_row_with_the_class(void)
{
	static kpnp_bind_elem elem;
	static kpnp_session_class_bind bind[2];
	kpnp_arena_mark mark;
	size_t events;
	void *p = NULL;

	connect_pair();
	memset(&elem, 0, sizeof elem);
	elem.ctype = KPNP_CT_U32;
	elem.name.len = 5u;
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): a counted text, its length beside it, no zero needed */
	memcpy(elem.name.text, "TST_v", 5u);
	bind[0] = event_bind(&elem, "TST_ev", 4u);
	bind[1] = event_bind(&elem, NULL, 32u);
	TEST_ASSERT(kpnp_session_set_binds(cli()->s, bind, 2u) == KPNP_OK);
	TEST_CHECK(kpnp_session_decl_event_row(cli()->s).n == 0u);
	on_level(1u);
	TEST_CHECK(took(KPNP_MSG_CLASSDEF, class_body(3u, KPNP_KIND_ENTITY, "TST_ent", 0u), KPNP_SESEV_CLASS));
	TEST_CHECK(took(KPNP_MSG_CLASSDEF, class_body(1u, KPNP_KIND_PLAYER, "TST_pl", 0u), KPNP_SESEV_CLASS));
	TEST_CHECK(took(KPNP_MSG_CLASSDEF, class_body(2u, KPNP_KIND_INPUT, "TST_in", 0u), KPNP_SESEV_CLASS));
	TEST_CHECK(kpnp_session_decl_event_row(cli()->s).n == 0u);
	TEST_CHECK(took(KPNP_MSG_CLASSDEF, class_body(4u, KPNP_KIND_EVENT, "TST_ev", 0u), KPNP_SESEV_CLASS));
	TEST_CHECK(kpnp_session_decl_event_row(cli()->s).n == 4u && kpnp_session_decl_event_row(cli()->s).p != NULL);
	TEST_ASSERT(to_client(KPNP_MSG_READY, ready_body(1u)) == KPNP_OK);
	mark = kpnp_arena_mark_now(&cli()->level);
	TEST_ASSERT(kpnp_arena_alloc(&cli()->level, KPNP_TEST_PAIR_LEVEL_BYTES - kpnp_arena_used(&cli()->level), 1u,
		&p) == KPNP_OK);
	events = kpnp_test_pair_events(cli(), KPNP_SESEV_CLASS);
	TEST_CHECK(to_client(KPNP_MSG_CLASSDEF, class_body(5u, KPNP_KIND_EVENT, "TST_late", 0u)) == KPNP_E_NOMEM);
	TEST_CHECK(kpnp_test_pair_events(cli(), KPNP_SESEV_CLASS) == events && kpnp_test_pair_proto_error(cli()) == 0u);
	TEST_CHECK(kpnp_session_decl_event_row(cli()->s).n == 4u);
	TEST_CHECK(kpnp_session_decl_binding(cli()->s, kpnp_class_id_of(5u), NULL) == NULL);
	TEST_ASSERT(kpnp_arena_rewind(&cli()->level, mark) == KPNP_OK);
	TEST_CHECK(took(KPNP_MSG_CLASSDEF, class_body(5u, KPNP_KIND_EVENT, "TST_late", 0u), KPNP_SESEV_CLASS));
	TEST_CHECK(kpnp_session_decl_event_row(cli()->s).n == 32u);
	TEST_CHECK(took(KPNP_MSG_CLASSDEF, class_body(6u, KPNP_KIND_EVENT, "TST_ev2", 0u), KPNP_SESEV_CLASS));
	TEST_CHECK(kpnp_session_decl_event_row(cli()->s).n == 32u);
	on_level(2u);
	TEST_CHECK(kpnp_session_decl_event_row(cli()->s).n == 0u && kpnp_session_decl_event_row(cli()->s).p == NULL);
	TEST_CHECK(kpnp_session_decl_event_row(g_pair.server.s).n == 0u);
}

/* kpnp_session_decl_rx: the level's first declaration is a class of kind 3 a binding matches, and level_arena has
   room for the schema and the row of 32 bytes but not for the class: KPNP_E_NOMEM, level_arena as it was and no row
   ({NULL, 0}); the same message is taken once there is room, its row where the room was measured to end. The
   schema's bytes are measured first: a CLASSDEF that does not read takes the schema and nothing else. */
static void first_event_class_nomem(void)
{
	static kpnp_bind_elem elem;
	static kpnp_session_class_bind bind;
	kpnp_arena_mark mark;
	kpnp_mspan row;
	uintptr_t at;
	size_t used;
	size_t schema;
	size_t need;
	size_t events;
	void *p = NULL;

	connect_pair();
	on_level(1u);
	used = kpnp_arena_used(&cli()->level);
	TEST_ASSERT(to_client(KPNP_MSG_CLASSDEF, kpnp_span_of("", 0u)) == KPNP_E_PROTOCOL);
	schema = kpnp_arena_used(&cli()->level) - used;
	TEST_ASSERT(schema != 0u);
	connect_pair();
	memset(&elem, 0, sizeof elem);
	elem.ctype = KPNP_CT_U32;
	elem.name.len = 5u;
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): a counted text, its length beside it, no zero needed */
	memcpy(elem.name.text, "TST_v", 5u);
	bind = event_bind(&elem, NULL, 32u);
	TEST_ASSERT(kpnp_session_set_binds(cli()->s, &bind, 1u) == KPNP_OK);
	on_level(1u);
	TEST_ASSERT(kpnp_arena_used(&cli()->level) == used);
	mark = kpnp_arena_mark_now(&cli()->level);
	TEST_ASSERT(kpnp_arena_alloc(&cli()->level, 1u, 1u, &p) == KPNP_OK && p != NULL);
	at = (uintptr_t)p;
	TEST_ASSERT(kpnp_arena_rewind(&cli()->level, mark) == KPNP_OK);
	/* the schema from at, then the row at the next multiple of 16; the fill keeps at's place modulo 16 */
	need = (size_t)(((at + schema + 15u) & ~(uintptr_t)15u) + 32u - at);
	TEST_ASSERT(KPNP_TEST_PAIR_LEVEL_BYTES - used > need + 16u);
	TEST_ASSERT(kpnp_arena_alloc(&cli()->level, (KPNP_TEST_PAIR_LEVEL_BYTES - used - need) & ~(size_t)15u, 1u,
		&p) == KPNP_OK);
	events = kpnp_test_pair_events(cli(), KPNP_SESEV_CLASS);
	used = kpnp_arena_used(&cli()->level);
	TEST_CHECK(to_client(KPNP_MSG_CLASSDEF, class_body(4u, KPNP_KIND_EVENT, "TST_ev", 0u)) == KPNP_E_NOMEM);
	TEST_CHECK(kpnp_test_pair_events(cli(), KPNP_SESEV_CLASS) == events && kpnp_test_pair_proto_error(cli()) == 0u);
	TEST_CHECK(kpnp_arena_used(&cli()->level) == used);
	row = kpnp_session_decl_event_row(cli()->s);
	TEST_CHECK(row.p == NULL && row.n == 0u);
	TEST_ASSERT(kpnp_arena_rewind(&cli()->level, mark) == KPNP_OK);
	TEST_CHECK(took(KPNP_MSG_CLASSDEF, class_body(4u, KPNP_KIND_EVENT, "TST_ev", 0u), KPNP_SESEV_CLASS));
	row = kpnp_session_decl_event_row(cli()->s);
	TEST_CHECK(row.n == 32u && row.p != NULL);
	TEST_CHECK_(row.p != NULL && (uintptr_t)row.p + 32u - at == need, "the row ends %llu bytes on, measured %llu",
		(unsigned long long)((uintptr_t)row.p + 32u - at), (unsigned long long)need);
}

TEST_LIST = {
	{"declarations_give_events", declarations_give_events},
	{"index_record_against_the_reference", index_record_against_the_reference},
	{"rules_close_with_their_diag", rules_close_with_their_diag},
	{"read_path_refusals", read_path_refusals},
	{"limits_close_with_decl_limit", limits_close_with_decl_limit},
	{"before_level_refused", before_level_refused},
	{"level_resets_all", level_resets_all},
	{"nomem_takes_nothing", nomem_takes_nothing},
	{"server_takes_no_stage", server_takes_no_stage},
	{"binding_of_a_class", binding_of_a_class},
	{"event_row_with_the_class", event_row_with_the_class},
	{"first_event_class_nomem", first_event_class_nomem},
	{NULL, NULL}
};
