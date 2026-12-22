/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A server's level (7.1, 7.2, 11.1): the level begun for every connection, its classes, and the level sent to one
   connection (LEVEL, CLASSDEF and READY).

   A level begun discards the classes of the one before: the level arena is reset. That is safe because no
   connection's level batch reads them afterwards: kpnp_server_level drains the session, which writes the batch to
   its end, before it returns. The set it gives the session points at a LEVEL on its stack for the same reason.

   Classes. All the classes of one call, or none. Every class is checked for misuse alone first, then against the
   others and the level (a number or a name twice, a second class of kind 4), then each is compiled with no
   tables (an index field names a table, which this server cannot declare yet: KPNP_E_INVALID), and only then is
   each binding judged against its class (KPNP_E_CANNOT_HOLD), so that a misuse is never reported as a class the
   server cannot hold. On a refusal the level arena is rewound to where the call found it. Classes given once a
   connection has been sent the level would reach it after READY, which this library does not do yet: until the
   next level they are KPNP_E_NOT_IMPLEMENTED. */

#include <string.h>

#include "base/kpnp_argcheck.h"
#include "base/kpnp_names.h"
#include "endpoint/kpnp_bind_expand.h"
#include "endpoint/kpnp_server_impl.h"

/* 5.6: the text of the CLOSE when the client's limits cannot hold the level. */
#define LIMITS_TEXT "the level needs more than the client's limits"

/* ---- the level ---- */

/* The caller's text (checked: at most the array's room) into dst, as the bytes of a span: LEVEL carries a length,
   not a terminating zero. */
static kpnp_span text_into(uint8_t *dst, const char *src)
{
	kpnp_span t = kpnp_span_of(src, strlen(src));

	if (t.n != 0u) {
		/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): a span's bytes, with no zero after them */
		memcpy(dst, t.p, t.n);
	}
	return kpnp_span_of(dst, t.n);
}

/* The level d describes, its texts in the server; the serial and the player are each connection's. */
static void level_take(kpnp_server *s, const kpnp_level_desc *d, const kpnp_gamedir *game, const kpnp_name *movement)
{
	memset(&s->level, 0, sizeof s->level);
	s->level.size = (uint32_t)sizeof s->level;
	s->level.flags = d->flags;
	s->level.tick_usec = d->tick_len.v;
	s->level.map = text_into(s->map, d->map);
	s->level.title = text_into(s->title, d->title);
	if (d->move_id.n != 0u) {
		memcpy(s->move_id, d->move_id.p, d->move_id.n);
	}
	s->level.move_id = kpnp_span_of(s->move_id, d->move_id.n);
	s->level.game = *game;
	s->level.movement = *movement;
}

/* 7.1 */
kpnp_result kpnp_server_level_begin(kpnp_server *s, const kpnp_level_desc *d)
{
	kpnp_gamedir game;
	kpnp_name movement;
	kpnp_result r;

	if (s == NULL || d == NULL) {
		return KPNP_E_INVALID;
	}
	r = kpnp_srv_check_level_desc(d);
	if (r != KPNP_OK) {
		return r;
	}
	/* REQ-LEVEL-010: a game directory and a movement name as LEVEL carries them */
	if (kpnp_gamedir_parse(kpnp_span_of(d->game, strlen(d->game)), &game) != KPNP_OK ||
	    kpnp_name_from_cstr(d->movement, &movement) != KPNP_OK) {
		return KPNP_E_INVALID;
	}
	kpnp_srv_settle(s);
	kpnp_arena_reset(&s->level_arena);
	level_take(s, d, &game, &movement);
	s->have_level = true;
	s->level_gen++;
	s->level_sent = false;
	s->first = NULL;
	s->last = NULL;
	s->class_n = 0u;
	s->kind2 = 0u;
	s->kind4 = 0u;
	s->at = NULL;
	s->at_i = 0u;
	return KPNP_OK;
}

/* ---- classes ---- */

static void desc_at(const kpnp_class_desc *c, size_t i, kpnp_class_desc *out)
{
	kpnp_arg_load(out, sizeof *out, kpnp_strided_at(c, i));
}

/* Whether a class of the level has the number id or the name. */
static bool level_has(const kpnp_server *s, kpnp_class_id id, const kpnp_name *name)
{
	const kpnp_srv_class *k;

	for (k = s->first; k != NULL; k = k->next) {
		if (k->id.v == id.v || kpnp_name_eq(&k->name, name)) {
			return true;
		}
	}
	return false;
}

/* Whether class i of the call repeats the number or the name of one before it in the call. */
static bool call_has(const kpnp_class_desc *c, size_t i, kpnp_class_id id, const kpnp_name *name)
{
	size_t j;

	for (j = 0u; j < i; j++) {
		kpnp_class_desc b;
		kpnp_name nb;

		desc_at(c, j, &b);
		if (b.id.v == id.v || (kpnp_name_from_cstr(b.name, &nb) == KPNP_OK && kpnp_name_eq(&nb, name))) {
			return true;
		}
	}
	return false;
}

/* 7.2, REQ-CLASS-006, REQ-CLASS-007, REQ-CLASS-009: a name as the names rules have it, no class number or name
   twice in the level, and one class of kind 4 at most. */
static kpnp_result classes_dups(const kpnp_server *s, const kpnp_class_desc *c, size_t n)
{
	size_t kind4 = s->kind4;
	size_t i;

	for (i = 0u; i < n; i++) {
		kpnp_class_desc a;
		kpnp_name name;

		desc_at(c, i, &a);
		if (kpnp_name_from_cstr(a.name, &name) != KPNP_OK || level_has(s, a.id, &name) ||
		    call_has(c, i, a.id, &name)) {
			return KPNP_E_INVALID;
		}
		kind4 += a.kind == KPNP_KIND_INPUT ? 1u : 0u;
	}
	return kind4 > 1u ? KPNP_E_INVALID : KPNP_OK;
}

/* The fields of class d as its CLASSDEF declares them, into s->fd: one for each element of its bindings, named as
   kpnp_bind_expand_class named the elements in s->el, in the same order. */
static void fielddefs_from_descs(kpnp_server *s, const kpnp_class_desc *d)
{
	size_t k = 0u;
	size_t i;

	for (i = 0u; i < d->field_count; i++) {
		kpnp_field_desc f;
		kpnp_field_bind b;
		size_t e;

		kpnp_arg_load(&f, sizeof f, kpnp_strided_at(d->fields, i));
		kpnp_arg_load(&b, sizeof b, f.bind);
		for (e = 0u; e < b.count; e++, k++) {
			kpnp_fielddef *o = &s->fd[k];

			memset(o, 0, sizeof *o);
			o->size = (uint32_t)sizeof *o;
			o->form = f.form;
			o->enc = f.enc;
			o->param = f.param;
			o->flags = f.flags;
			o->name = s->el[k].name;
		}
	}
}

/* No table is declared yet: a class with an index field is refused. */
static kpnp_result no_table(void *user, kpnp_table_id id, kpnp_tabledef *out)
{
	(void)user;
	(void)id;
	(void)out;
	return KPNP_EMPTY;
}

static const kpnp_table_env no_tables = {(uint32_t)sizeof(kpnp_table_env), 0u, NULL, no_table};

/* 7.2: class d compiled into the level arena as a node of the level, not yet in its list. KPNP_E_RANGE of the
   compiler is a declaration the caller should not have given: KPNP_E_INVALID. */
static kpnp_result class_compile(kpnp_server *s, const kpnp_class_desc *d, kpnp_srv_class **out)
{
	kpnp_classdef def;
	kpnp_srv_class *k;
	void *p = NULL;
	size_t n = 0u;
	kpnp_result r = kpnp_bind_expand_class(d, s->el, &n);

	if (r != KPNP_OK) {
		return r;
	}
	fielddefs_from_descs(s, d);
	memset(&def, 0, sizeof def);
	def.size = (uint32_t)sizeof def;
	def.id = d->id;
	def.kind = d->kind;
	def.rate = d->rate;
	def.fields = s->fd;
	def.field_count = n;
	r = kpnp_name_from_cstr(d->name, &def.name); /* classes_dups read it once already: KPNP_OK */
	if (r == KPNP_OK) {
		r = kpnp_arena_alloc(&s->level_arena, sizeof *k, _Alignof(kpnp_srv_class), &p);
	}
	if (r != KPNP_OK) {
		return r;
	}
	k = p;
	memset(k, 0, sizeof *k);
	k->id = d->id;
	k->kind = (kpnp_class_kind)d->kind; /* 1 to 5: the argument checks */
	k->name = def.name;
	k->row_size = d->row_size;
	*out = k;
	r = kpnp_class_compile(&def, &no_tables, &s->level_arena, &k->cls);
	return r == KPNP_E_RANGE ? KPNP_E_INVALID : r;
}

/* kpnp/kpnp.h, kpnp_field_bind: the binding of class d to the server's rows, judged against the class k compiled
   from it (the elements expanded again, as they were for the class). */
static kpnp_result class_bind(kpnp_server *s, const kpnp_class_desc *d, kpnp_srv_class *k)
{
	kpnp_bind_src src;
	size_t n = 0u;
	kpnp_result r = kpnp_bind_expand_class(d, s->el, &n);

	if (r != KPNP_OK) {
		return r;
	}
	memset(&src, 0, sizeof src);
	src.elems = s->el;
	src.count = n;
	src.row_size = d->row_size;
	src.client = false;
	return kpnp_bind_compile(k->cls, &src, &s->level_arena, &k->binding);
}

/* Every class of the call compiled, then every binding judged, as a chain from *head. */
static kpnp_result classes_build(kpnp_server *s, const kpnp_class_desc *c, size_t n, kpnp_srv_class **head)
{
	kpnp_srv_class *tail = NULL;
	kpnp_srv_class *k = NULL;
	kpnp_class_desc d;
	kpnp_result r = KPNP_OK;
	size_t i;

	*head = NULL;
	for (i = 0u; i < n && r == KPNP_OK; i++) {
		desc_at(c, i, &d);
		r = class_compile(s, &d, &k);
		if (r == KPNP_OK) {
			*(tail != NULL ? &tail->next : head) = k;
			tail = k;
		}
	}
	k = *head;
	for (i = 0u; i < n && r == KPNP_OK; i++, k = k->next) {
		desc_at(c, i, &d);
		r = class_bind(s, &d, k);
	}
	return r;
}

/* The chain from head joins the level's classes. */
static void classes_join(kpnp_server *s, kpnp_srv_class *head)
{
	kpnp_srv_class *k;

	if (head == NULL) {
		return;
	}
	*(s->last != NULL ? &s->last->next : &s->first) = head;
	for (k = head; k != NULL; k = k->next) {
		s->last = k;
		s->class_n++;
		s->kind2 += k->kind == KPNP_KIND_PLAYER ? 1u : 0u;
		s->kind4 += k->kind == KPNP_KIND_INPUT ? 1u : 0u;
	}
}

/* 7.2 */
kpnp_result kpnp_server_classes(kpnp_server *s, const kpnp_class_desc *c, size_t n)
{
	kpnp_srv_class *head = NULL;
	kpnp_arena_mark mark;
	kpnp_result r;

	if (s == NULL) {
		return KPNP_E_INVALID;
	}
	r = kpnp_srv_check_classes(c, n);
	if (r != KPNP_OK) {
		return r;
	}
	kpnp_srv_settle(s);
	if (!s->have_level) {
		return KPNP_E_STATE;
	}
	if (s->level_sent) {
		return KPNP_E_NOT_IMPLEMENTED; /* 7.2: after READY; a later stage */
	}
	r = classes_dups(s, c, n);
	if (r != KPNP_OK) {
		return r;
	}
	mark = kpnp_arena_mark_now(&s->level_arena);
	r = classes_build(s, c, n, &head);
	if (r != KPNP_OK) {
		(void)kpnp_arena_rewind(&s->level_arena, mark);
		return r;
	}
	classes_join(s, head);
	return KPNP_OK;
}

/* ---- the level sent to a connection ---- */

/* kpnp_decl_set's class_at over the level's list. The writer asks for the classes in order, so the walk goes on
   from the index asked for last. */
static kpnp_result class_at(void *user, size_t i, const kpnp_class **out)
{
	kpnp_server *s = user;

	if (i >= s->class_n) {
		return KPNP_E_INVALID;
	}
	if (s->at == NULL || i < s->at_i) {
		s->at = s->first;
		s->at_i = 0u;
	}
	while (s->at_i < i) {
		s->at = s->at->next;
		s->at_i++;
	}
	*out = s->at->cls;
	return KPNP_OK;
}

/* 7.1, 11.1, REQ-CLASS-017: a connection that has exchanged HELLOs and was not sent this level, and a level with
   its class of kind 4 and a class of kind 2. */
static kpnp_result level_gate(kpnp_server *s, kpnp_conn_id c, kpnp_srv_slot **out)
{
	kpnp_result r = kpnp_srv_open_conn(s, c, out);

	if (r != KPNP_OK) {
		return r;
	}
	if (!(*out)->connected || !s->have_level || s->kind4 == 0u || s->kind2 == 0u ||
	    (*out)->level_gen == s->level_gen) {
		return KPNP_E_STATE;
	}
	return KPNP_OK;
}

/* What the session's answer to the level makes of the connection and of the call. */
static kpnp_result level_result(kpnp_server *s, kpnp_srv_slot *x, kpnp_result r, uint64_t need)
{
	switch (r) {
	case KPNP_OK:
		kpnp_srv_drain(s, x);
		if (kpnp_srv_ending(x)) {
			kpnp_srv_check_end(s, x); /* the session died writing the batch: closed with reason 1 */
			return KPNP_E_CLOSED;
		}
		kpnp_srv_check_end(s, x); /* the diagnostics the batch left, as kpnp_server_param does */
		x->level_gen = s->level_gen;
		s->level_sent = true;
		return KPNP_OK;
	case KPNP_E_BUFFER:
		/* nothing queued; a level larger than the empty stream 0 queue never fits */
		return need > s->s0_queue ? KPNP_E_NOMEM : KPNP_E_BUFFER;
	case KPNP_E_LIMIT:
		/* 5.6: the level needs more than the client's limits */
		if (kpnp_delivery_close(x->conn.d, kpnp_close_reason_of(KPNP_CLOSE_LIMITS),
			kpnp_span_of(LIMITS_TEXT, sizeof LIMITS_TEXT - 1u), s->now) == KPNP_OK) {
			x->close_cause = (uint32_t)KPNP_CAUSE_CANNOT_HOLD;
		} else {
			kpnp_srv_fault(s, x);
		}
		kpnp_srv_check_end(s, x);
		return KPNP_E_CLOSED;
	case KPNP_E_CLOSED:
		/* the session died inside the call: no protocol error of the peer's to report */
		kpnp_srv_fault(s, x);
		kpnp_srv_check_end(s, x);
		return KPNP_E_CLOSED;
	default:
		return r; /* KPNP_E_STATE, KPNP_E_INVALID (REQ-LEVEL-004), KPNP_E_NOMEM: nothing changed */
	}
}

/* 7.1, 11.1 */
kpnp_result kpnp_server_level(kpnp_server *s, kpnp_conn_id c, kpnp_entity player)
{
	kpnp_decl_set set;
	kpnp_level lv;
	kpnp_srv_slot *x = NULL;
	uint64_t need = 0u;
	size_t room;
	kpnp_result r;

	if (s == NULL || !kpnp_conn_id_valid(c)) {
		return KPNP_E_INVALID;
	}
	kpnp_srv_settle(s);
	r = level_gate(s, c, &x);
	if (r != KPNP_OK) {
		return r;
	}
	lv = s->level;
	/* REQ-LEVEL-007: one more than the serial this connection was sent last */
	lv.serial = kpnp_level_serial_of(kpnp_signon_serial(kpnp_session_signon(x->conn.sess)).v + 1u);
	lv.player = player;
	memset(&set, 0, sizeof set);
	set.size = (uint32_t)sizeof set;
	set.level = &lv;
	set.user = s;
	set.class_count = s->class_n;
	set.class_at = class_at;
	room = kpnp_delivery_stream_room(x->conn.d, kpnp_stream_id_of(0u));
	r = kpnp_session_send_level(x->conn.sess, &set, (uint64_t)room, s->now, &need);
	return level_result(s, x, r, need);
}
