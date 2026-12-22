/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The declarations of a level (7.1, 7.2, 11.1, 12.1): on a client, LEVEL, CLASSDEF and MANIFEST as they arrive,
   with the bindings each class is judged against; on a server, the level batch, checked whole before its first
   body is sent. */

#include "conn/kpnp_session_impl.h"

#include <string.h>

#include "base/kpnp_arith.h"
#include "base/kpnp_bytes.h"
#include "codec/kpnp_decl_set.h"
#include "kpnp/codec/payload.h"

/* ---- a client's LEVEL ---- */

static kpnp_span copy_into(uint8_t *dst, kpnp_span src)
{
	if (src.n > 0u) {
		memcpy(dst, src.p, src.n);
	}
	return kpnp_span_of(dst, src.n);
}

/* 7.1, REQ-LEVEL-006: a new level: the classes and manifest of the one before are gone, and the level is kept with
   its texts in the session. The reader bounds each text below its array. */
static void level_begin(kpnp_session *s, const kpnp_level *lv)
{
	kpnp_arena_reset(s->level_arena);
	s->first = NULL;
	s->last = NULL;
	s->class_n = 0u;
	s->manifest_total = 0u;
	s->level = *lv;
	s->level.map = copy_into(s->map, lv->map);
	s->level.title = copy_into(s->title, lv->title);
	s->level.move_id = copy_into(s->move_id, lv->move_id);
	kpnp_params_on_level(s->params, kpnp_dur_of(lv->tick_usec));
}

/* 7.1: LEVEL (REQ-LEVEL-007, -008, -014). */
kpnp_result kpnp_session_rx_level(kpnp_session *s, kpnp_msg_type t, kpnp_span body)
{
	kpnp_level lv;
	kpnp_session_event *e;
	uint32_t diag = 0u;
	kpnp_result r;

	memset(&lv, 0, sizeof lv);
	lv.size = (uint32_t)sizeof lv;
	if (kpnp_level_read(body, s->own.max_entities, &lv) != KPNP_OK) {
		return kpnp_session_fail(s, KPNP_DIAG_LEVEL_BAD, t);
	}
	r = kpnp_signon_on_level(s->signon, lv.serial, &lv.game, &diag);
	if (r == KPNP_E_PROTOCOL) {
		return kpnp_session_fail(s, diag, t);
	}
	if (r != KPNP_OK) {
		return r;
	}
	level_begin(s, &lv);
	e = kpnp_session_event_push(s, KPNP_SESEV_LEVEL);
	e->serial = lv.serial;
	e->level = &s->level;
	return KPNP_OK;
}

/* ---- the classes of a level, on either side ---- */

/* 7.2: what tells a declared class apart, its kind as the session keeps it: one this document does not define is
   KPNP_KIND_NONE, which no binding names and READY does not count. */
static kpnp_session_class_key key_of(const kpnp_classdef *d)
{
	kpnp_session_class_key k;
	bool defined = d->kind >= KPNP_KIND_ENTITY && d->kind <= KPNP_KIND_CLIENT_EVENT;

	memset(&k, 0, sizeof k);
	k.id = d->id;
	k.kind = defined ? (kpnp_class_kind)d->kind : KPNP_KIND_NONE;
	k.name = d->name;
	return k;
}

/* 7.2, REQ-CLASS-006, -007, -009: whether two classes of one level clash: one number, one name, or both of kind 4.
   The rule for the classes a client reads and for those a server sends. */
static bool keys_clash(const kpnp_session_class_key *a, const kpnp_session_class_key *b)
{
	return a->id.v == b->id.v || kpnp_name_eq(&a->name, &b->name) ||
	       (a->kind == KPNP_KIND_INPUT && b->kind == KPNP_KIND_INPUT);
}

/* ---- a client's CLASSDEF ---- */

/* The session keeps no table, so a class whose field names a table is refused by the compiler. */
static kpnp_result no_table(void *user, kpnp_table_id id, kpnp_tabledef *out)
{
	(void)user;
	(void)id;
	(void)out;
	return KPNP_EMPTY;
}

static const kpnp_table_env no_tables = {(uint32_t)sizeof(kpnp_table_env), 0u, NULL, no_table};

/* 7.2, 7.6: within the client's max_classes, and no clash with a class declared before in the level. */
static bool class_fits(const kpnp_session *s, const kpnp_session_class_key *k)
{
	const kpnp_session_class *c;

	if (s->class_n >= s->own.max_classes) {
		return false;
	}
	for (c = s->first; c != NULL; c = c->next) {
		if (keys_clash(&c->key, k)) {
			return false;
		}
	}
	return true;
}

/* 7.2: the binding that names the class's kind and name, else the one of its kind for any name. */
static const kpnp_session_class_bind *bind_of(const kpnp_session *s, const kpnp_session_class *c)
{
	const kpnp_session_class_bind *any = NULL;
	size_t i;

	for (i = 0u; i < s->bind_n; i++) {
		const kpnp_session_class_bind *b = &s->binds[i];

		if (b->kind != c->key.kind) {
			continue;
		}
		if (!b->any_name && kpnp_name_eq(&b->class_name, &c->key.name)) {
			return b;
		}
		if (b->any_name && any == NULL) {
			any = b;
		}
	}
	return any;
}

/* 7.2: a class the binding cannot hold is kept unbound, with KPNP_DIAG_CANNOT_HOLD_CLASS and the code
   KPNP_E_CANNOT_HOLD; it is not a protocol error. So is a class whose binding the compiler refuses for another
   reason (the host's binding, not the server, is at fault). Only KPNP_E_NOMEM is passed on. */
static kpnp_result class_bind(kpnp_session *s, kpnp_session_class *c, kpnp_msg_type t)
{
	const kpnp_session_class_bind *b = bind_of(s, c);
	kpnp_arena_mark mark = kpnp_arena_mark_now(s->level_arena);
	kpnp_bind_src src;
	kpnp_result r;

	if (b == NULL) {
		return KPNP_OK;
	}
	src.elems = b->elems;
	src.count = b->count;
	src.row_size = b->row_size;
	src.max_entities = s->own.max_entities;
	src.client = true;
	r = kpnp_bind_compile(c->cls, &src, s->level_arena, &c->binding);
	if (r == KPNP_OK || r == KPNP_E_NOMEM) {
		return r;
	}
	(void)kpnp_arena_rewind(s->level_arena, mark); /* what the compiler took before it refused */
	c->binding = NULL;
	kpnp_session_note(s, KPNP_DIAG_CANNOT_HOLD_CLASS, t)->code = KPNP_E_CANNOT_HOLD;
	return KPNP_OK;
}

/* The class as a node of the level's list, bound when a binding holds it; nothing is kept on a failure. */
static kpnp_result class_node(kpnp_session *s, const kpnp_class *cls, const kpnp_session_class_key *k,
	kpnp_msg_type t, kpnp_session_class **out)
{
	kpnp_session_class *c;
	void *p = NULL;
	kpnp_result r = kpnp_arena_alloc(s->level_arena, sizeof *c, _Alignof(kpnp_session_class), &p);

	if (r != KPNP_OK) {
		return r;
	}
	c = p;
	c->cls = cls;
	c->key = *k;
	*out = c;
	return class_bind(s, c, t);
}

static void class_append(kpnp_session *s, kpnp_session_class *c)
{
	if (s->last != NULL) {
		s->last->next = c;
	} else {
		s->first = c;
	}
	s->last = c;
	s->class_n++;
	kpnp_signon_note_class(s->signon, c->key.kind);
}

/* 7.2: CLASSDEF, after the LEVEL it belongs to. */
kpnp_result kpnp_session_rx_classdef(kpnp_session *s, kpnp_msg_type t, kpnp_span body)
{
	kpnp_arena_mark mark = kpnp_arena_mark_now(s->level_arena);
	const kpnp_class *cls = NULL;
	kpnp_session_class *c = NULL;
	kpnp_session_class_key k = {{0u}, KPNP_KIND_NONE, {0u, {0}}};
	kpnp_session_event *e;
	kpnp_classdef d;
	kpnp_result r;

	if (kpnp_signon_phase_of(s->signon) < KPNP_PHASE_DECLARING) {
		return kpnp_session_fail(s, KPNP_DIAG_CLASS_BAD, t);
	}
	r = kpnp_classdef_read(body, &no_tables, s->level_arena, &cls);
	if (r == KPNP_E_NOMEM) {
		return r;
	}
	d.size = (uint32_t)sizeof d;
	if (r == KPNP_OK) {
		r = kpnp_class_info(cls, &d);
	}
	if (r == KPNP_OK) {
		k = key_of(&d);
		r = class_fits(s, &k) ? KPNP_OK : KPNP_E_INVALID;
	}
	if (r != KPNP_OK) {
		(void)kpnp_arena_rewind(s->level_arena, mark);
		return kpnp_session_fail(s, KPNP_DIAG_CLASS_BAD, t);
	}
	r = class_node(s, cls, &k, t, &c);
	if (r != KPNP_OK) {
		(void)kpnp_arena_rewind(s->level_arena, mark);
		return r;
	}
	class_append(s, c);
	e = kpnp_session_event_push(s, KPNP_SESEV_CLASS);
	e->cls = cls;
	e->bound = c->binding != NULL;
	return KPNP_OK;
}

/* ---- a client's MANIFEST ---- */

/* 12.1, REQ-MANIFEST-002, -008: every entry read, and the level's bodies within the client's max_manifest. The
   session does not keep the entries. */
kpnp_result kpnp_session_rx_manifest(kpnp_session *s, kpnp_msg_type t, kpnp_span body)
{
	kpnp_manifest_iter it;
	kpnp_manifest_item item;
	kpnp_result r;

	if (kpnp_signon_phase_of(s->signon) < KPNP_PHASE_DECLARING) {
		return kpnp_session_fail(s, KPNP_DIAG_MANIFEST_BAD, t);
	}
	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	r = kpnp_manifest_begin(&it, body);
	while (r == KPNP_OK) {
		item.size = (uint32_t)sizeof item;
		r = kpnp_manifest_next(&it, &item);
	}
	if (r != KPNP_EMPTY || kpnp_manifest_tally(&s->manifest_total, body, s->own.max_manifest) != KPNP_OK) {
		return kpnp_session_fail(s, KPNP_DIAG_MANIFEST_BAD, t);
	}
	return KPNP_OK;
}

/* ---- a server's level ---- */

/* Whether the body the dry run stopped at is one the peer could take but the scratch cannot: written again from the
   same cursor at the peer's own max_message, it does not fit the scratch. */
static bool over_scratch(kpnp_session *s, const kpnp_decl_set *set, const kpnp_decl_cursor *cur)
{
	kpnp_decl_set at_peer = *set;
	kpnp_decl_cursor c = *cur;
	kpnp_msg_type type;
	size_t len = 0u;

	at_peer.max_message = kpnp_params_peer_limits(s->params)->max_message;
	return at_peer.max_message > s->scratch_cap &&
	       kpnp_decl_write_next(&at_peer, &c, &type, kpnp_session_scratch(s), &len) == KPNP_E_BUFFER;
}

/* The set written to its end into the scratch, at the peer's limits (and the scratch's), which *out takes; nothing
   is sent. *need is set once the end is reached (every body framed, READY included), and left as it was before. */
static kpnp_result level_dry_run(kpnp_session *s, const kpnp_decl_set *set, kpnp_decl_set *out, uint64_t *need)
{
	const kpnp_param_limits *peer = kpnp_params_peer_limits(s->params);
	kpnp_msg_type type = kpnp_msg_type_of(0u);
	kpnp_decl_cursor cur;
	uint64_t sum = 0u;
	size_t len = 0u;
	kpnp_result r;

	*out = *set;
	out->max_message = peer->max_message < s->scratch_cap ? peer->max_message : s->scratch_cap;
	out->max_manifest = peer->max_manifest;
	cur.size = (uint32_t)sizeof cur;
	r = kpnp_decl_cursor_init(&cur);
	while (r == KPNP_OK) {
		r = kpnp_decl_write_next(out, &cur, &type, kpnp_session_scratch(s), &len);
		sum += r == KPNP_OK ? kpnp_framed_size(type, len) : 0u;
	}
	if (r == KPNP_E_LIMIT && over_scratch(s, out, &cur)) {
		return KPNP_E_NOMEM;
	}
	if (r != KPNP_EMPTY) {
		return r;
	}
	*need = sum + kpnp_framed_size(kpnp_msg_type_of(KPNP_MSG_READY), kpnp_varint_size(set->level->serial.v));
	return set->level->player.v >= peer->max_entities ? KPNP_E_LIMIT : KPNP_OK;
}

static kpnp_result class_at(const kpnp_decl_set *set, size_t i, kpnp_classdef *d)
{
	const kpnp_class *c = NULL;
	kpnp_result r = set->class_at(set->user, i, &c);

	d->size = (uint32_t)sizeof *d;
	return r == KPNP_OK ? kpnp_class_info(c, d) : r;
}

/* Whether class i of the set clashes with one before it: KPNP_E_INVALID. */
static kpnp_result class_repeats(const kpnp_decl_set *set, size_t i, const kpnp_session_class_key *k)
{
	kpnp_classdef e;
	size_t j;

	for (j = 0u; j < i; j++) {
		kpnp_session_class_key before;
		kpnp_result r = class_at(set, j, &e);

		if (r != KPNP_OK) {
			return r;
		}
		before = key_of(&e);
		if (keys_clash(&before, k)) {
			return KPNP_E_INVALID;
		}
	}
	return KPNP_OK;
}

/* 7.2, REQ-CLASS-017: the classes, none clashing with one before it, then what READY needs. */
static kpnp_result level_check_classes(const kpnp_decl_set *set)
{
	uint64_t kind2 = 0u;
	uint64_t kind4 = 0u;
	kpnp_classdef d;
	size_t i;

	for (i = 0u; i < set->class_count; i++) {
		kpnp_session_class_key k;
		kpnp_result r = class_at(set, i, &d);

		if (r != KPNP_OK) {
			return r;
		}
		k = key_of(&d);
		r = class_repeats(set, i, &k);
		if (r != KPNP_OK) {
			return r;
		}
		kind2 += k.kind == KPNP_KIND_PLAYER ? 1u : 0u;
		kind4 += k.kind == KPNP_KIND_INPUT ? 1u : 0u;
	}
	return kpnp_signon_classes_ready(kind2, kind4) ? KPNP_OK : KPNP_E_STATE;
}

/* 7.1, 11.1: the level is the server's current one, its classes counted, READY due at the end of the batch. The
   checks before it hold the sign-on state's rules; should the state still refuse READY once the LEVEL is taken (a
   set whose classes changed between the checks and now), the session is dead: KPNP_E_CLOSED, the sign-on state's
   counters already on the new level. */
static kpnp_result level_commit(kpnp_session *s, const kpnp_decl_set *set)
{
	const kpnp_level *lv = set->level;
	uint32_t diag = 0u;
	kpnp_classdef d;
	size_t i;
	kpnp_result r = kpnp_signon_on_level(s->signon, lv->serial, &lv->game, &diag);

	if (r != KPNP_OK) {
		return r;
	}
	for (i = 0u; i < set->class_count; i++) {
		if (class_at(set, i, &d) == KPNP_OK) {
			kpnp_signon_note_class(s->signon, key_of(&d).kind);
		}
	}
	r = kpnp_signon_on_ready(s->signon, lv->serial, &diag);
	if (r != KPNP_OK) {
		s->dead = true;
		return KPNP_E_CLOSED;
	}
	kpnp_params_on_level(s->params, kpnp_dur_of(lv->tick_usec));
	s->batch.set = *set;
	s->batch.cur.size = (uint32_t)sizeof s->batch.cur;
	(void)kpnp_decl_cursor_init(&s->batch.cur);
	s->batch.ready_left = true;
	s->batch.on = true;
	return KPNP_OK;
}

/* 7.1, 7.6: what leaves the connection as it was is judged before the client's limits: the set, its classes, and
   the serial and game directory the sign-on state takes (REQ-LEVEL-004, REQ-LEVEL-007); then max_classes (7.6),
   before the dry run judges the other limits. */
static kpnp_result level_judge(const kpnp_session *s, const kpnp_decl_set *set)
{
	uint32_t diag = 0u;
	kpnp_result r = set->size == (uint32_t)sizeof *set ? kpnp_decl_set_check(set) : KPNP_E_INVALID;

	if (r == KPNP_OK) {
		r = level_check_classes(set);
	}
	if (r == KPNP_OK) {
		r = kpnp_signon_level_check(s->signon, set->level->serial, &set->level->game, &diag);
	}
	if (r == KPNP_OK && set->class_count > kpnp_params_peer_limits(s->params)->max_classes) {
		r = KPNP_E_LIMIT;
	}
	return r;
}

kpnp_result kpnp_session_send_level(kpnp_session *s, const kpnp_decl_set *set, uint64_t room, kpnp_time_us now,
	uint64_t *need)
{
	kpnp_decl_set peer_set;
	uint64_t bytes = 0u;
	kpnp_result r = kpnp_session_gate(s, now);

	if (r != KPNP_OK) {
		return r;
	}
	if (set == NULL || s->side != KPNP_FROM_SERVER) {
		return KPNP_E_INVALID;
	}
	if (kpnp_signon_phase_of(s->signon) == KPNP_PHASE_INIT) {
		return KPNP_E_STATE;
	}
	memset(&peer_set, 0, sizeof peer_set);
	r = level_judge(s, set);
	if (r == KPNP_OK) {
		r = level_dry_run(s, set, &peer_set, &bytes);
	}
	if (need != NULL && bytes != 0u) {
		*need = bytes; /* the dry run reached the end, whatever it then said of the player */
	}
	if (r == KPNP_OK && bytes > room) {
		r = KPNP_E_BUFFER;
	}
	if (r == KPNP_OK) {
		r = level_commit(s, &peer_set);
		s->now = now;
	}
	return r;
}

/* The batch's next body, READY after the last of the set. */
static kpnp_result batch_body(kpnp_session *s, kpnp_msg_type *type, size_t *len)
{
	kpnp_result r = kpnp_decl_write_next(&s->batch.set, &s->batch.cur, type, kpnp_session_scratch(s), len);

	if (r != KPNP_EMPTY) {
		return r;
	}
	*type = kpnp_msg_type_of(KPNP_MSG_READY);
	s->batch.ready_left = false;
	return kpnp_serial_body_write(s->batch.set.level->serial, kpnp_span_of(NULL, 0u), kpnp_session_scratch(s), len);
}

kpnp_result kpnp_session_batch_next(kpnp_session *s, kpnp_session_action *out)
{
	kpnp_msg_type type = kpnp_msg_type_of(0u);
	size_t len = 0u;
	kpnp_result r;

	if (!s->batch.on) {
		return KPNP_E_STATE;
	}
	r = batch_body(s, &type, &len);
	if (r != KPNP_OK || !s->batch.ready_left) {
		s->batch.on = false;
	}
	if (r != KPNP_OK) {
		s->dead = true; /* the sign-on state has the level READY already: the peer cannot have it now */
		return KPNP_E_CLOSED;
	}
	memset(out, 0, sizeof *out);
	out->kind = KPNP_SACT_SEND_S0;
	out->msg_type = type;
	out->has_msg_type = true;
	out->body = kpnp_span_of(s->scratch, len);
	out->expires = kpnp_time_never();
	return KPNP_OK;
}

/* ---- bindings and fields ---- */

bool kpnp_session_bind_same_target(const kpnp_session_class_bind *a, const kpnp_session_class_bind *b)
{
	if (a->kind != b->kind || a->any_name != b->any_name) {
		return false;
	}
	return a->any_name || kpnp_name_eq(&a->class_name, &b->class_name);
}

static bool binds_ok(const kpnp_session_class_bind *binds, size_t n)
{
	size_t i;
	size_t j;

	for (i = 0u; i < n; i++) {
		if ((uint32_t)binds[i].kind < KPNP_KIND_ENTITY || (uint32_t)binds[i].kind > KPNP_KIND_CLIENT_EVENT) {
			return false; /* a kind 7.2 does not define is KPNP_KIND_NONE in a class's key: it would match any */
		}
		if (binds[i].count > KPNP_CLASS_MAX_FIELDS || (binds[i].count != 0u && binds[i].elems == NULL)) {
			return false;
		}
		for (j = 0u; j < i; j++) {
			if (kpnp_session_bind_same_target(&binds[i], &binds[j])) {
				return false;
			}
		}
	}
	return true;
}

kpnp_result kpnp_session_set_binds(kpnp_session *s, const kpnp_session_class_bind *binds, size_t n)
{
	if (s == NULL) {
		return KPNP_E_INVALID;
	}
	if (s->dead) {
		return KPNP_E_CLOSED;
	}
	if (kpnp_session_waiting(s) || kpnp_signon_levels_count(s->signon) > 0u) {
		return KPNP_E_STATE;
	}
	if (s->side != KPNP_FROM_CLIENT || (n != 0u && binds == NULL) || !binds_ok(binds, n)) {
		return KPNP_E_INVALID;
	}
	s->binds = binds;
	s->bind_n = n;
	return KPNP_OK;
}

kpnp_result kpnp_session_class_field(const kpnp_session *s, kpnp_class_id cls, size_t index,
	kpnp_session_field_info *out)
{
	const kpnp_session_class *c;
	kpnp_classdef d;

	if (s == NULL || out == NULL) {
		return KPNP_E_INVALID;
	}
	for (c = s->first; c != NULL && c->key.id.v != cls.v; c = c->next) {
	}
	if (c == NULL) {
		return KPNP_E_STATE;
	}
	d.size = (uint32_t)sizeof d;
	(void)kpnp_class_info(c->cls, &d);
	if (index >= d.field_count) {
		return KPNP_EMPTY;
	}
	memset(out, 0, sizeof *out);
	out->def.size = (uint32_t)sizeof out->def;
	(void)kpnp_class_field(c->cls, index, &out->def);
	out->bound = kpnp_binding_holds(c->binding, index);
	return KPNP_OK;
}
