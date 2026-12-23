/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The server's declarations beside its classes (7.5, 8.5): tables, their entries and baselines, kept in the
   level's schema (sm/kpnp_schema.h); the declaration numbers of the level; each connection's limits (7.6); a
   declaration sent after READY to every connection that has the level; and the level's declarations as the
   kpnp_decl_set a connection's level batch is written from.

   Numbers. The LEVEL is 1; each declaration a declare call takes is given the next number, for every connection
   at once, at the call (a TABLESET too, as the client counts it). A connection's batch holds every number given
   before it was sent the level (kpnp_session_decl_set_batch); what follows reaches it on stream 0 in the order of
   the calls, so that one number answers "acknowledged up to" (kpnp_session_decl_acked).

   A declare call judges what it is given (the arguments, the rules across declarations, the numbers left, the
   value through the binding) before any connection is touched: a refusal changes nothing. Then the schema takes
   it, and only then does it go to the connections; what one connection cannot take closes that connection, and the
   call returns KPNP_OK. */

#include <string.h>

#include "base/kpnp_argcheck.h"
#include "base/kpnp_arith.h"
#include "base/kpnp_names.h"
#include "codec/kpnp_bind.h"
#include "codec/kpnp_layout.h"
#include "conn/kpnp_session_decl.h"
#include "endpoint/kpnp_server_impl.h"
#include "sm/kpnp_schema.h"

/* The room a CLOSE text of the limits takes: "the level needs " and two 20-digit numbers with the longest name. */
#define NEED_TEXT 96u
/* 5.6: the text of the CLOSE when no limit is named. */
#define LIMITS_TEXT "the level needs more than the client's limits"

/* ---- numbers ---- */

void kpnp_srv_decl_nums_of(const kpnp_server *s, kpnp_srv_decl_nums *out)
{
	out->class_decl = s->class_decl;
	out->class_count = s->class_decl_n;
	out->baseline_decl = s->base_decl;
	out->baseline_count = s->base_decl_n;
	out->baseline_most = s->base_most;
	out->baseline_most_count = s->base_most_n;
}

bool kpnp_srv_decl_left(const kpnp_server *s, size_t n)
{
	return (uint64_t)n <= (uint64_t)(UINT32_MAX - s->decl_n);
}

kpnp_result kpnp_srv_schema(kpnp_server *s)
{
	kpnp_schema_limits lim;
	kpnp_schema *sc = NULL;
	kpnp_arena_mark mark;
	kpnp_result r;

	if (s->schema != NULL) {
		return KPNP_OK;
	}
	/* a server judges no client's limit here (kpnp_srv_limits_need does), only the rules across declarations */
	lim.max_entities = KPNP_CLIENT_LIMIT_MAX;
	lim.max_classes = KPNP_CLIENT_LIMIT_MAX;
	lim.max_tables = KPNP_CLIENT_LIMIT_MAX;
	lim.max_table_entries = KPNP_CLIENT_LIMIT_MAX;
	lim.max_table_bytes = KPNP_CLIENT_LIMIT_MAX;
	mark = kpnp_arena_mark_now(&s->level_arena);
	r = kpnp_schema_create(&s->level_arena, &lim, &sc);
	if (r == KPNP_OK) {
		r = kpnp_schema_keep_values(sc); /* new: no table yet */
	}
	if (r != KPNP_OK) {
		(void)kpnp_arena_rewind(&s->level_arena, mark);
		return r;
	}
	s->schema = sc;
	return KPNP_OK;
}

kpnp_result kpnp_srv_decl_hold(kpnp_server *s, uint32_t **nums, size_t *n, size_t i)
{
	size_t c = *n != 0u ? *n : 16u;
	void *p = NULL;
	kpnp_result r;

	if (i < *n) {
		return KPNP_OK;
	}
	while (c <= i) {
		c = kpnp_size_mul(c, 2u); /* SIZE_MAX at the most, which the arena refuses */
	}
	r = kpnp_arena_alloc_array(&s->level_arena, c, sizeof **nums, _Alignof(uint32_t), &p);
	if (r != KPNP_OK) {
		return r;
	}
	if (*n != 0u) {
		memcpy(p, *nums, *n * sizeof **nums);
	}
	*nums = p;
	*n = c;
	return KPNP_OK;
}

/* ---- the client's limits (7.6) ---- */

kpnp_result kpnp_srv_limits_need(const kpnp_server *s, const kpnp_param_limits *peer, kpnp_srv_need *need)
{
	static const char *const what[] = {"classes", "tables", "table entries", "table bytes"};
	uint64_t have[4];
	uint64_t most[4];
	size_t i;

	memset(need, 0, sizeof *need);
	if (peer == NULL) {
		return KPNP_OK;
	}
	have[0] = s->class_n;
	have[1] = kpnp_schema_table_count(s->schema);
	have[2] = kpnp_schema_entries(s->schema);
	have[3] = kpnp_schema_value_bytes(s->schema);
	most[0] = peer->max_classes;
	most[1] = peer->max_tables;
	most[2] = peer->max_table_entries;
	most[3] = peer->max_table_bytes;
	for (i = 0u; i < 4u; i++) {
		if (have[i] > most[i]) {
			need->what = what[i];
			need->needed = have[i];
			need->limit = most[i];
			return KPNP_E_LIMIT;
		}
	}
	return KPNP_OK;
}

/* v in decimal at at; how many digits. */
static size_t put_u64(uint8_t *at, uint64_t v)
{
	uint8_t d[20];
	size_t n = 0u;
	size_t i;

	do {
		d[n++] = (uint8_t)('0' + v % 10u);
		v /= 10u;
	} while (v != 0u);
	for (i = 0u; i < n; i++) {
		at[i] = d[n - 1u - i];
	}
	return n;
}

static size_t put_text(uint8_t *at, const char *t)
{
	size_t n = strlen(t);

	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): the bytes of a CLOSE text, with no zero after them */
	memcpy(at, t, n);
	return n;
}

/* "the level needs N <what>; the client holds L", or the text that names no limit. */
static kpnp_span need_text(const kpnp_srv_need *need, uint8_t *buf)
{
	size_t n = 0u;

	if (need == NULL || need->what == NULL) {
		return kpnp_span_of(LIMITS_TEXT, sizeof LIMITS_TEXT - 1u);
	}
	n += put_text(buf + n, "the level needs ");
	n += put_u64(buf + n, need->needed);
	n += put_text(buf + n, " ");
	n += put_text(buf + n, need->what);
	n += put_text(buf + n, "; the client holds ");
	n += put_u64(buf + n, need->limit);
	return kpnp_span_of(buf, n);
}

void kpnp_srv_close_need(kpnp_server *s, kpnp_srv_slot *x, const kpnp_srv_need *need)
{
	uint8_t buf[NEED_TEXT];

	kpnp_srv_close_limits(s, x, need_text(need, buf));
}

/* ---- a declaration after READY ---- */

/* 7.6, REQ-LIMIT-001: whether a client holding max_entities entities is sent the baseline of entity e: e, and the
   greatest entity field value of its row (kept at the declaration), are below the limit. A baseline is optional
   (8.5), so one that passes the limit is left out, where a snapshot with such a value closes the connection. */
static bool baseline_held(const kpnp_server *s, uint64_t max_entities, kpnp_entity e)
{
	if (e.v >= max_entities) {
		return false;
	}
	return e.v >= s->base_most_n || s->base_most[e.v] < max_entities;
}

static void decl_to_conn(kpnp_server *s, kpnp_srv_slot *x, const kpnp_session_decl_out *d)
{
	const kpnp_param_limits *peer = kpnp_params_peer_limits(kpnp_session_params(x->conn.sess));
	kpnp_session_decl_out one = *d;
	kpnp_srv_need need;
	kpnp_result r = kpnp_srv_limits_need(s, peer, &need);

	if (r == KPNP_OK && d->type.v == KPNP_MSG_BASELINE && peer != NULL &&
	    !baseline_held(s, peer->max_entities, d->entity)) {
		return;
	}
	if (r == KPNP_OK) {
		/* what was given before goes first on stream 0, in the order of the calls (9.1, 9.2) */
		r = kpnp_session_flush(x->conn.sess, s->now);
	}
	if (r == KPNP_OK) {
		kpnp_srv_drain(s, x);
		one.room = kpnp_endpump_s0_room(&x->conn);
		r = kpnp_session_decl_send(x->conn.sess, &one, s->now);
	}
	if (r == KPNP_OK) {
		kpnp_srv_drain(s, x);
	} else if (r == KPNP_E_LIMIT) {
		kpnp_srv_close_need(s, x, &need); /* a body above max_message names no limit of 7.6 */
	} else {
		kpnp_srv_fault(s, x); /* stream 0 cannot take it now: this side's failure (7.6) */
		kpnp_srv_check_end(s, x);
	}
}

void kpnp_srv_decl_to_conns(kpnp_server *s, const kpnp_session_decl_out *d)
{
	size_t i;

	for (i = 0u; i < s->n_slots; i++) {
		kpnp_srv_slot *x = &s->slot[i];

		if (x->state == KPNP_SLOT_ACTIVE && !kpnp_srv_ending(x) && x->level_gen == s->level_gen) {
			decl_to_conn(s, x, d);
		}
	}
}

/* ---- the level's declarations as a kpnp_decl_set ---- */

static kpnp_result set_class_at(void *user, size_t i, const kpnp_class **out)
{
	kpnp_srv_set *u = user;

	if (i >= u->s->class_n) {
		return KPNP_E_INVALID;
	}
	if (u->at == NULL || i < u->at_i) {
		u->at = u->s->first;
		u->at_i = 0u;
	}
	while (u->at_i < i) {
		u->at = u->at->next;
		u->at_i++;
	}
	*out = u->at->cls;
	return KPNP_OK;
}

/* A walk is begun again when the writer asks for an item behind it. */
static void walk_from(kpnp_schema_cursor *c, size_t *next, size_t i)
{
	if (i < *next) {
		memset(c, 0, sizeof *c);
		*next = 0u;
	}
}

static kpnp_result set_table_at(void *user, size_t i, kpnp_tabledef *out)
{
	kpnp_srv_set *u = user;
	kpnp_result r = KPNP_OK;

	walk_from(&u->tables, &u->tables_i, i);
	while (r == KPNP_OK && u->tables_i <= i) {
		r = kpnp_schema_table_next(u->s->schema, &u->tables, out);
		u->tables_i++;
	}
	return r == KPNP_OK ? r : KPNP_E_INVALID; /* past the count */
}

static kpnp_result set_value_at(void *user, size_t i, kpnp_tableset *out)
{
	kpnp_srv_set *u = user;
	kpnp_result r = KPNP_OK;

	walk_from(&u->values, &u->values_i, i);
	while (r == KPNP_OK && u->values_i <= i) {
		r = kpnp_schema_value_next(u->s->schema, &u->values, out);
		u->values_i++;
	}
	return r == KPNP_OK ? r : KPNP_E_INVALID;
}

/* The baselines this connection's max_entities lets through (baseline_held) only. */
static kpnp_result set_baseline_at(void *user, size_t i, kpnp_baseline_item *out)
{
	kpnp_srv_set *u = user;
	kpnp_result r = KPNP_OK;

	walk_from(&u->baselines, &u->baselines_i, i);
	while (r == KPNP_OK && u->baselines_i <= i) {
		r = kpnp_schema_baseline_next(u->s->schema, &u->baselines, out);
		u->baselines_i += r == KPNP_OK && baseline_held(u->s, u->max_entities, out->entity) ? 1u : 0u;
	}
	return r == KPNP_OK ? r : KPNP_E_INVALID;
}

/* The baselines max_entities lets through (baseline_held). */
static size_t baselines_held(const kpnp_server *s, uint64_t max_entities)
{
	size_t n = 0u;
	size_t e;

	for (e = 1u; e < s->base_decl_n && e < max_entities; e++) {
		n += s->base_decl[e] != 0u && baseline_held(s, max_entities, kpnp_entity_of((uint32_t)e)) ? 1u : 0u;
	}
	return n;
}

void kpnp_srv_decl_set(kpnp_server *s, kpnp_srv_set *u, uint64_t max_entities, kpnp_decl_set *set)
{
	memset(u, 0, sizeof *u);
	u->s = s;
	u->max_entities = max_entities;
	memset(set, 0, sizeof *set);
	set->size = (uint32_t)sizeof *set;
	set->user = u;
	set->table_count = kpnp_schema_table_count(s->schema);
	set->value_count = (size_t)kpnp_schema_value_count(s->schema); /* at most the entries of the tables taken */
	set->class_count = s->class_n;
	set->baseline_count = baselines_held(s, max_entities);
	set->table_at = set_table_at;
	set->value_at = set_value_at;
	set->class_at = set_class_at;
	set->baseline_at = set_baseline_at;
	kpnp_srv_files_decl_set(s, set);
}

/* ---- the calls ---- */

/* The level's numbers and schema for n declarations: KPNP_E_STATE before the first level, KPNP_E_LIMIT past the
   last number. */
static kpnp_result decl_gate(kpnp_server *s, size_t n)
{
	kpnp_srv_settle(s);
	if (!s->have_level) {
		return KPNP_E_STATE;
	}
	if (!kpnp_srv_decl_left(s, n)) {
		return KPNP_E_LIMIT;
	}
	return kpnp_srv_schema(s);
}

/* Table i of the call as the schema takes it, its name read by the names rules. */
static kpnp_result table_def(const kpnp_table_desc *t, size_t i, kpnp_tabledef *out)
{
	kpnp_table_desc one;

	kpnp_arg_load(&one, sizeof one, kpnp_strided_at(t, i));
	memset(out, 0, sizeof *out);
	out->size = (uint32_t)sizeof *out;
	out->id = one.id;
	out->entries = one.entries;
	out->length = one.length;
	return kpnp_name_from_cstr(one.name, &out->name) == KPNP_OK ? KPNP_OK : KPNP_E_INVALID;
}

/* Every table of the call into the schema, each with its number, or none. A number the level has or one given
   twice, and entries past what any client can state (4.5), are KPNP_E_INVALID. */
static kpnp_result tables_take(kpnp_server *s, const kpnp_table_desc *t, size_t n)
{
	kpnp_arena_mark mark = kpnp_arena_mark_now(&s->level_arena);
	size_t keep = kpnp_schema_table_count(s->schema);
	kpnp_tabledef def;
	kpnp_result r = KPNP_OK;
	size_t i;

	for (i = 0u; i < n && r == KPNP_OK; i++) {
		r = table_def(t, i, &def);
		if (r == KPNP_OK) {
			r = kpnp_schema_table_add(s->schema, &def, s->decl_n + 1u + (uint32_t)i);
		}
	}
	if (r == KPNP_OK) {
		s->decl_n += (uint32_t)n; /* within the numbers left: decl_gate */
		return KPNP_OK;
	}
	kpnp_schema_tables_keep(s->schema, keep);
	(void)kpnp_arena_rewind(&s->level_arena, mark);
	return r == KPNP_E_NOMEM ? r : KPNP_E_INVALID;
}

/* 7.5 */
kpnp_result kpnp_server_tables(kpnp_server *s, const kpnp_table_desc *t, size_t n)
{
	kpnp_result r;
	size_t i;

	if (s == NULL) {
		return KPNP_E_INVALID;
	}
	r = kpnp_arg_array(t, n, sizeof *t, sizeof *t);
	for (i = 0u; i < n && r == KPNP_OK; i++) {
		kpnp_table_desc one;

		kpnp_arg_load(&one, sizeof one, kpnp_strided_at(t, i));
		r = kpnp_srv_check_table_desc(&one);
	}
	if (r == KPNP_OK) {
		r = decl_gate(s, n);
	}
	if (r == KPNP_OK && s->level_sent) {
		r = KPNP_E_STATE; /* 7.5: a table is declared before READY */
	}
	return r == KPNP_OK ? tables_take(s, t, n) : r;
}

/* 7.5 */
kpnp_result kpnp_server_table_set(kpnp_server *s, kpnp_table_id t, kpnp_table_ix i, kpnp_span value)
{
	kpnp_session_decl_out d;
	kpnp_tableset m;
	kpnp_result r;

	if (s == NULL || !kpnp_arg_table(t) || !kpnp_span_valid(value)) {
		return KPNP_E_INVALID;
	}
	r = decl_gate(s, 1u);
	if (r != KPNP_OK) {
		return r;
	}
	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	m.table = t;
	m.index = i.v;
	m.value = value;
	r = kpnp_schema_set(s->schema, &m);
	if (r != KPNP_OK) {
		return r == KPNP_E_NOMEM ? r : KPNP_E_INVALID; /* REQ-TABLE-003 to -006, and past 4.5's range */
	}
	s->decl_n++;
	if (s->level_sent) {
		memset(&d, 0, sizeof d);
		d.type = kpnp_msg_type_of(KPNP_MSG_TABLESET);
		d.value = &m;
		d.number = s->decl_n;
		kpnp_srv_decl_to_conns(s, &d);
	}
	return KPNP_OK;
}

/* 8.5: the row through the binding, the one judge of a value (kpnp_bind_from_row), into the server's wire row. */
static kpnp_result baseline_row(kpnp_server *s, const kpnp_srv_class *k, const void *row)
{
	if (k == NULL || k->cls->kind != KPNP_KIND_ENTITY || (row == NULL && k->row_size != 0u)) {
		return KPNP_E_INVALID; /* REQ-BASELINE-007 */
	}
	memset(s->wire, 0, KPNP_CLASS_MAX_FIELDS * sizeof *s->wire); /* a field the binding does not hold is 0 */
	return row != NULL ? kpnp_bind_from_row(k->binding, row, s->wire) : KPNP_OK; /* a row of 0 bytes holds none */
}

/* The baseline in the schema with the next number, the number and the greatest entity field value of its row
   (saturated; only when not 0) by entity, or none of them. */
static kpnp_result baseline_take(kpnp_server *s, kpnp_entity e, const kpnp_class *cls)
{
	kpnp_arena_mark mark = kpnp_arena_mark_now(&s->level_arena);
	uint32_t *nums = s->base_decl;
	uint32_t *most = s->base_most;
	size_t n = s->base_decl_n;
	size_t most_n = s->base_most_n;
	uint64_t top = kpnp_class_entity_most(cls, s->wire);
	kpnp_result r = kpnp_srv_decl_hold(s, &nums, &n, e.v);

	if (r == KPNP_OK && top != 0u) {
		r = kpnp_srv_decl_hold(s, &most, &most_n, e.v);
	}
	if (r == KPNP_OK) {
		r = kpnp_schema_baseline_add(s->schema, e, cls->id, s->wire, s->decl_n + 1u);
	}
	if (r != KPNP_OK) {
		(void)kpnp_arena_rewind(&s->level_arena, mark);
		return r == KPNP_E_NOMEM ? r : KPNP_E_INVALID; /* REQ-BASELINE-005, a second baseline of e */
	}
	s->decl_n++;
	nums[e.v] = s->decl_n;
	s->base_decl = nums;
	s->base_decl_n = n;
	if (top != 0u) {
		most[e.v] = top < UINT32_MAX ? (uint32_t)top : UINT32_MAX;
		s->base_most = most;
		s->base_most_n = most_n;
	}
	return KPNP_OK;
}

/* 8.5: the row may be NULL (a class whose row size is 0); the library checks that against the class. */
kpnp_result kpnp_server_baseline(kpnp_server *s, kpnp_entity e, kpnp_class_id cls, const void *row)
{
	kpnp_session_decl_out d;
	const kpnp_srv_class *k;
	kpnp_result r;

	if (s == NULL || !kpnp_arg_class(cls) || e.v == 0u || e.v >= KPNP_CLIENT_LIMIT_MAX) {
		return KPNP_E_INVALID; /* REQ-BASELINE-005; no client states more entities (4.5) */
	}
	r = decl_gate(s, 1u);
	k = r == KPNP_OK ? kpnp_srv_class_of(s, cls) : NULL;
	if (r == KPNP_OK) {
		r = baseline_row(s, k, row);
	}
	if (r == KPNP_OK) {
		r = baseline_take(s, e, k->cls);
	}
	if (r != KPNP_OK || !s->level_sent) {
		return r;
	}
	memset(&d, 0, sizeof d);
	d.type = kpnp_msg_type_of(KPNP_MSG_BASELINE);
	d.cls = k->cls;
	d.entity = e;
	d.row = s->wire;
	d.number = s->decl_n;
	kpnp_srv_decl_to_conns(s, &d);
	return KPNP_OK;
}
