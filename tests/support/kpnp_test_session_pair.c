/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Two sessions joined in memory (kpnp_test_session_pair.h). Not part of the library. */

#include "kpnp_test_session_pair.h"

#include <string.h>

#include "base/kpnp_names.h"
#include "kpnp_test_arena.h"

/* The connection arena holds kpnp_session_need(cfg) bytes, no more, so that every pair shows that bound. */
static kpnp_result side_create(kpnp_test_pair_side *x, const kpnp_params_config *cfg, kpnp_time_us now)
{
	size_t need = kpnp_session_need(cfg);
	kpnp_arena_config c;
	kpnp_result r;

	memset(x, 0, sizeof *x);
	x->rx_result = KPNP_OK;
	x->take_result = KPNP_OK;
	if (need > sizeof x->conn_mem) {
		return KPNP_E_LIMIT;
	}
	c = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(x->conn_mem, need), NULL);
	kpnp_test_arena_start(&x->conn);
	r = kpnp_arena_init(&x->conn, &c);
	if (r != KPNP_OK) {
		return r;
	}
	c = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(x->level_mem, sizeof x->level_mem), NULL);
	kpnp_test_arena_start(&x->level);
	r = kpnp_arena_init(&x->level, &c);
	if (r != KPNP_OK) {
		return r;
	}
	return kpnp_session_create(&x->conn, &x->level, cfg, now, &x->s);
}

kpnp_params_config kpnp_test_pair_config(kpnp_reg_from side)
{
	kpnp_params_config c;

	memset(&c, 0, sizeof c);
	c.side = side;
	c.own.mtu = 1200u;
	c.own.rate = kpnp_rate_of(25000u);
	c.own.window = 65536u;
	c.own.max_message = 65536u;
	c.own.max_table_bytes = 4194304u;
	c.own.max_manifest = 1048576u;
	c.own.ack_delay = kpnp_dur_of(25000u);
	c.own.max_entities = 2048u;
	c.own.max_classes = 256u;
	c.own.max_tables = 64u;
	c.own.max_table_entries = 65536u;
	c.own.history = 32u;
	c.own.max_parts = 32u;
	c.offered[0] = kpnp_proto_ver_of(1u);
	c.offered_count = 1u;
	c.chosen = kpnp_proto_ver_of(1u);
	return c;
}

kpnp_result kpnp_test_session_pair_create(kpnp_test_session_pair *p, const kpnp_params_config *client,
	const kpnp_params_config *server, kpnp_time_us now)
{
	kpnp_result r = side_create(&p->client, client, now);

	p->now = now;
	if (r != KPNP_OK) {
		return r;
	}
	return side_create(&p->server, server, now);
}

kpnp_result kpnp_test_session_pair_connect(kpnp_test_session_pair *p, const kpnp_params_config *client,
	const kpnp_params_config *server, kpnp_time_us now)
{
	kpnp_result r = kpnp_test_session_pair_create(p, client, server, now);

	if (r == KPNP_OK) {
		r = kpnp_session_start(p->client.s, now);
	}
	if (r == KPNP_OK) {
		r = kpnp_session_start(p->server.s, now);
	}
	if (r != KPNP_OK) {
		return r;
	}
	kpnp_test_session_pair_pump(p);
	if (kpnp_test_pair_events(&p->client, KPNP_SESEV_CONNECTED) != 1u ||
	    kpnp_test_pair_events(&p->server, KPNP_SESEV_CONNECTED) != 1u) {
		return KPNP_E_STATE;
	}
	kpnp_test_session_pair_clear(p);
	return KPNP_OK;
}

/* ---- draining ---- */

static kpnp_reg_place place_of(kpnp_session_action_kind kind)
{
	if (kind == KPNP_SACT_SEND_S1) {
		return KPNP_PLACE_S1;
	}
	return kind == KPNP_SACT_SEND_DIRECT ? KPNP_PLACE_D : KPNP_PLACE_S0;
}

static void outbox_put(kpnp_test_pair_side *x, const kpnp_session_action *a)
{
	kpnp_test_pair_msg *m;

	if (x->sent_n < KPNP_TEST_PAIR_LOG) {
		x->sent[x->sent_n++] = a->msg_type;
	} else {
		x->overflow = true;
	}
	if (x->out_head + x->out_n >= KPNP_TEST_PAIR_OUTBOX || a->body.n > sizeof x->out_bytes - x->out_used) {
		x->overflow = true;
		return;
	}
	m = &x->out[x->out_head + x->out_n];
	x->out_n++;
	m->place = place_of(a->kind);
	m->type = a->msg_type;
	m->off = x->out_used;
	m->len = a->body.n;
	if (a->body.n > 0u) {
		memcpy(&x->out_bytes[x->out_used], a->body.p, a->body.n);
	}
	x->out_used += a->body.n;
}

static void log_action(kpnp_test_pair_side *x, const kpnp_session_action *a)
{
	if (a->kind == KPNP_SACT_SEND_S0 || a->kind == KPNP_SACT_SEND_S1 || a->kind == KPNP_SACT_SEND_DIRECT) {
		outbox_put(x, a);
	} else if (x->act_n < KPNP_TEST_PAIR_LOG) {
		x->acts[x->act_n++] = *a;
	} else {
		x->overflow = true;
	}
}

static void log_event(kpnp_test_pair_side *x, const kpnp_session_event *e)
{
	kpnp_test_pair_event *l;
	size_t n = e->text.n < KPNP_TEST_PAIR_TEXT ? e->text.n : KPNP_TEST_PAIR_TEXT;

	if (x->ev_n >= KPNP_TEST_PAIR_LOG) {
		x->overflow = true;
		return;
	}
	l = &x->evs[x->ev_n++];
	l->e = *e;
	if (n > 0u) {
		memcpy(l->text, e->text.p, n);
	}
	l->e.text = kpnp_span_of(l->text, n);
}

void kpnp_test_session_pair_drain(kpnp_test_pair_side *x)
{
	kpnp_session_action a;
	kpnp_session_event e;
	kpnp_result r;

	for (;;) {
		r = kpnp_session_next_action(x->s, &a);
		if (r != KPNP_OK) {
			break;
		}
		log_action(x, &a);
	}
	if (r != KPNP_E_STATE && x->take_result == KPNP_OK) {
		x->take_result = r;
	}
	while (kpnp_session_next_event(x->s, &e) == KPNP_OK) {
		log_event(x, &e);
	}
}

/* ---- pumping ---- */

kpnp_result kpnp_test_session_pair_recv(kpnp_test_session_pair *p, kpnp_test_pair_side *x, kpnp_reg_place place,
	kpnp_msg_type type, kpnp_span body)
{
	kpnp_result r = kpnp_session_recv(x->s, place, type, body, p->now);

	if (r != KPNP_OK && x->rx_result == KPNP_OK) {
		x->rx_result = r;
	}
	kpnp_test_session_pair_drain(x);
	return r;
}

/* Hands from's oldest queued message to to; false when from has none. */
static bool deliver_one(kpnp_test_session_pair *p, kpnp_test_pair_side *from, kpnp_test_pair_side *to)
{
	const kpnp_test_pair_msg *m;

	if (from->out_n == 0u) {
		return false;
	}
	m = &from->out[from->out_head];
	from->out_head++;
	from->out_n--;
	(void)kpnp_test_session_pair_recv(p, to, m->place, m->type, kpnp_span_of(&from->out_bytes[m->off], m->len));
	if (from->out_n == 0u) {
		from->out_head = 0u;
		from->out_used = 0u;
	}
	return true;
}

void kpnp_test_session_pair_pump(kpnp_test_session_pair *p)
{
	kpnp_test_session_pair_drain(&p->client);
	kpnp_test_session_pair_drain(&p->server);
	while (deliver_one(p, &p->client, &p->server) || deliver_one(p, &p->server, &p->client)) {
		kpnp_test_session_pair_drain(&p->client);
		kpnp_test_session_pair_drain(&p->server);
	}
}

static void side_clear(kpnp_test_pair_side *x)
{
	x->sent_n = 0u;
	x->act_n = 0u;
	x->ev_n = 0u;
	x->overflow = false;
	x->rx_result = KPNP_OK;
	x->take_result = KPNP_OK;
}

void kpnp_test_session_pair_clear(kpnp_test_session_pair *p)
{
	side_clear(&p->client);
	side_clear(&p->server);
}

/* ---- the logs ---- */

size_t kpnp_test_pair_events(const kpnp_test_pair_side *x, kpnp_session_ev_kind kind)
{
	size_t n = 0u;
	size_t i;

	for (i = 0u; i < x->ev_n; i++) {
		n += x->evs[i].e.kind == kind ? 1u : 0u;
	}
	return n;
}

const kpnp_session_event *kpnp_test_pair_last_event(const kpnp_test_pair_side *x, kpnp_session_ev_kind kind)
{
	size_t i;

	for (i = x->ev_n; i > 0u; i--) {
		if (x->evs[i - 1u].e.kind == kind) {
			return &x->evs[i - 1u].e;
		}
	}
	return NULL;
}

size_t kpnp_test_pair_diags(const kpnp_test_pair_side *x, uint32_t diag)
{
	size_t n = 0u;
	size_t i;

	for (i = 0u; i < x->act_n; i++) {
		n += x->acts[i].kind == KPNP_SACT_DIAG && x->acts[i].diag == diag ? 1u : 0u;
	}
	return n;
}

uint32_t kpnp_test_pair_proto_error(const kpnp_test_pair_side *x)
{
	size_t i;

	for (i = 0u; i < x->act_n; i++) {
		if (x->acts[i].kind == KPNP_SACT_PROTO_ERROR) {
			return x->acts[i].diag;
		}
	}
	return 0u;
}

/* ---- a server's level ---- */

static kpnp_result file_at(void *user, size_t i, kpnp_manifest_item *out)
{
	const kpnp_test_pair_level *l = user;

	*out = l->files[i];
	return KPNP_OK;
}

static kpnp_result class_at(void *user, size_t i, const kpnp_class **out)
{
	const kpnp_test_pair_level *l = user;

	*out = l->classes[i];
	return KPNP_OK;
}

static kpnp_result table_at(void *user, size_t i, kpnp_tabledef *out)
{
	const kpnp_test_pair_level *l = user;

	*out = l->tables[i];
	return KPNP_OK;
}

static kpnp_result no_table(void *user, kpnp_table_id id, kpnp_tabledef *out)
{
	(void)user;
	(void)id;
	(void)out;
	return KPNP_EMPTY;
}

static const kpnp_table_env no_tables = {(uint32_t)sizeof(kpnp_table_env), 0u, NULL, no_table};

static kpnp_span cstr(const char *s)
{
	return kpnp_span_of(s, strlen(s));
}

void kpnp_test_pair_level_init(kpnp_test_pair_level *l, uint64_t serial, const char *game)
{
	kpnp_arena_config c = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(l->mem, sizeof l->mem), NULL);

	kpnp_test_arena_start(&l->arena);
	(void)kpnp_arena_init(&l->arena, &c);
	memset(&l->level, 0, sizeof l->level);
	l->level.size = (uint32_t)sizeof l->level;
	l->level.serial = kpnp_level_serial_of(serial);
	l->level.tick_usec = KPNP_TEST_PAIR_TICK;
	l->level.map = cstr("m1");
	l->level.title = cstr("Level");
	(void)kpnp_gamedir_parse(cstr(game), &l->level.game);
	(void)kpnp_name_from_cstr("kp.pmove", &l->level.movement);
	l->tables = NULL;
	memset(&l->set, 0, sizeof l->set);
	l->set.size = (uint32_t)sizeof l->set;
	l->set.level = &l->level;
	l->set.user = l;
	l->set.manifest_at = file_at;
	l->set.class_at = class_at;
}

kpnp_result kpnp_test_pair_level_classdef(kpnp_test_pair_level *l, const kpnp_classdef *d)
{
	kpnp_result r;

	if (l->set.class_count >= KPNP_TEST_PAIR_CLASSES) {
		return KPNP_E_LIMIT;
	}
	r = kpnp_class_compile(d, &no_tables, &l->arena, &l->classes[l->set.class_count]);
	if (r == KPNP_OK) {
		l->set.class_count++;
	}
	return r;
}

kpnp_result kpnp_test_pair_level_compiled(kpnp_test_pair_level *l, const kpnp_class *c)
{
	if (l->set.class_count >= KPNP_TEST_PAIR_CLASSES) {
		return KPNP_E_LIMIT;
	}
	l->classes[l->set.class_count++] = c;
	return KPNP_OK;
}

void kpnp_test_pair_level_tables(kpnp_test_pair_level *l, const kpnp_tabledef *t, size_t n)
{
	l->tables = t;
	l->set.table_count = n;
	l->set.table_at = n != 0u ? table_at : NULL;
}

kpnp_result kpnp_test_pair_level_class(kpnp_test_pair_level *l, uint32_t id, uint64_t kind, const char *name)
{
	kpnp_classdef d;
	kpnp_result r;

	memset(&d, 0, sizeof d);
	d.size = (uint32_t)sizeof d;
	d.id.v = id;
	d.kind = kind;
	r = kpnp_name_from_cstr(name, &d.name);
	return r == KPNP_OK ? kpnp_test_pair_level_classdef(l, &d) : r;
}

kpnp_result kpnp_test_pair_level_file(kpnp_test_pair_level *l, const char *path)
{
	kpnp_manifest_item *f;
	kpnp_result r;

	if (l->set.manifest_count >= KPNP_TEST_PAIR_FILES) {
		return KPNP_E_LIMIT;
	}
	f = &l->files[l->set.manifest_count];
	memset(f, 0, sizeof *f);
	f->size = (uint32_t)sizeof *f;
	r = kpnp_manifest_path_parse(cstr(path), &f->path);
	if (r == KPNP_OK) {
		l->set.manifest_count++;
	}
	return r;
}

kpnp_result kpnp_test_pair_level_min(kpnp_test_pair_level *l, uint64_t serial, const char *game)
{
	kpnp_result r;

	kpnp_test_pair_level_init(l, serial, game);
	r = kpnp_test_pair_level_class(l, 1u, KPNP_KIND_PLAYER, "kp.player");
	if (r == KPNP_OK) {
		r = kpnp_test_pair_level_class(l, 2u, KPNP_KIND_INPUT, "kp.input");
	}
	return r;
}
