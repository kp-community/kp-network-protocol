/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The replication pair (kpnp_test_repl.h). */

#include "kpnp_test_repl.h"

#include <stdio.h>
#include <string.h>

#define STEP_US UINT64_C(10000)
#define ROUNDS 10u

/* A protocol 32 connect request with the word kpnp=1. */
static const char request[] = "\xff\xff\xff\xff"
                              "connect 32 1234 5678 \"\\name\\x\" kpnp=1\n";

static kc_profile g_profile;
static bool g_profile_set;

const kc_profile *krepl_profile(void)
{
	if (!g_profile_set) {
		kc_profile_init(&g_profile);
		g_profile_set = true;
	}
	return &g_profile;
}

/* The connect exchange: the server's answer given to the client as its engine reads it. */
static kpnp_result pair_connect(krepl *r)
{
	char line[KPNP_ANSWER_TEXT_MAX + 16u];
	kpnp_connect_req q;
	kpnp_connect_ans ans;
	kpnp_result res = ch_word(&r->c, sizeof request - 1u);

	memset(&q, 0, sizeof q);
	q.size = (uint32_t)sizeof q;
	q.request = kpnp_span_of(request, sizeof request - 1u);
	q.from = &r->from;
	memset(&ans, 0, sizeof ans);
	ans.size = (uint32_t)sizeof ans;
	if (res == KPNP_OK) {
		res = kpnp_server_connect(r->s.s, &q, r->s.now, &ans);
	}
	if (res != KPNP_OK || ans.kind != KPNP_ANS_ACCEPT) {
		return res != KPNP_OK ? res : KPNP_E_STATE;
	}
	r->cid = ans.conn;
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): the next copy adds the tokens and the zero */
	memcpy(line, "client_connect", 14u);
	memcpy(line + 14u, ans.text, (size_t)ans.len + 1u);
	return ch_answer(&r->c, KPNP_AIN_CLIENT_CONNECT, line);
}

/* What the client's event e gives the pair beyond its count. */
static void client_event(krepl *r, const kpnp_client_event *e)
{
	size_t kind = e->kind < KREPL_CEV ? e->kind : 0u;

	r->cev[kind]++;
	r->cev_at[kind] = ++r->cev_n;
	if (e->kind == KPNP_CEV_SNAPSHOT) {
		r->snap = e->u.snapshot.number;
		r->entities = e->u.snapshot.entities;
	} else if (e->kind == KPNP_CEV_LEVEL) {
		r->level = e->u.level.serial;
	} else if (e->kind == KPNP_CEV_PARAM) {
		r->param = e->u.param;
	} else if (e->kind == KPNP_CEV_CLOSED) {
		r->closed = e->u.closed;
		r->closed.text = kpnp_span_of(NULL, 0u);
		r->closed.summary = NULL;
	}
}

static void take_events(krepl *r)
{
	while (sh_next(&r->s) == KPNP_OK) {
		r->sev[r->s.ev.kind < KREPL_SEV ? r->s.ev.kind : 0u]++;
		if (r->s.ev.kind == KPNP_SEV_CLOSED) {
			r->server_closed = r->s.ev.u.closed;
			r->server_closed.text = kpnp_span_of(NULL, 0u);
			r->server_closed.summary = NULL;
		}
	}
	while (ch_next(&r->c) == KPNP_OK) {
		client_event(r, &r->c.ev);
	}
}

/* The server's datagram o to the client, or kept when the test asked for the next to be held. */
static void to_client(krepl *r, const sh_out *o)
{
	if (r->hold) {
		r->held = *o;
		r->has_held = true;
		r->hold = false;
		return;
	}
	(void)ch_dgram(&r->c, kpnp_span_of(o->b, o->n));
	r->datagrams++;
	if (r->each) {
		take_events(r);
	}
}

void krepl_pump(krepl *r, size_t rounds)
{
	size_t k;

	for (k = 0u; k < rounds; k++) {
		sh_out o;

		while (ch_poll(&r->c, &o) == KPNP_OK) {
			(void)sh_dgram(&r->s, &r->from, kpnp_span_of(o.b, o.n));
			r->datagrams++;
		}
		while (sh_poll(&r->s, r->cid, &o) == KPNP_OK) {
			to_client(r, &o);
		}
		take_events(r);
		ch_at(&r->c, STEP_US);
		sh_at(&r->s, STEP_US);
	}
}

void krepl_hold_next(krepl *r)
{
	r->hold = true;
}

kpnp_result krepl_release(krepl *r)
{
	kpnp_result res;

	if (!r->has_held) {
		return KPNP_EMPTY;
	}
	r->has_held = false;
	res = ch_dgram(&r->c, kpnp_span_of(r->held.b, r->held.n));
	r->datagrams++;
	take_events(r);
	return res;
}

/* The client as pair_create makes it: the library's default level arena (the classic level and its snapshots, with
   the reserve), the pair's mtu, max_parts and allocator, the profile's bindings given. */
static kpnp_result client_make(krepl *r)
{
	kpnp_result res;

	ch_config(&r->c);
	r->c.cfg.level_arena_budget = 0u;
	r->c.lim.mtu = r->mtu != 0u ? r->mtu : r->c.lim.mtu;
	r->c.lim.max_parts = r->max_parts != 0u ? r->max_parts : r->c.lim.max_parts;
	r->c.cfg.alloc = r->alloc != NULL ? r->alloc->port : r->c.cfg.alloc;
	res = ch_create(&r->c);
	return res == KPNP_OK ? kc_client_bind(krepl_profile(), r->c.c) : res;
}

/* Both sides and the world created, the client's bindings given, the server's level begun with its classes. The
   client's mtu and max_parts and the allocator are set already (krepl_open_alloc). */
static kpnp_result pair_create(krepl *r, uint64_t seed)
{
	kc_world_config cfg;
	kpnp_result res;

	r->from.size = (uint32_t)sizeof r->from;
	r->from.family = KPNP_AF_LOCAL;
	r->from.port = 27901u;
	memset(&cfg, 0, sizeof cfg);
	cfg.seed = seed;
	cfg.clients = 1u;
	cfg.present = 20u;
	cfg.visible = 8u;
	cfg.edicts = 64u;
	r->world = kc_world_create(&cfg);
	if (r->world == NULL) {
		return KPNP_E_NOMEM;
	}
	sh_config(&r->s, 1u);
	r->s.cfg.alloc = r->alloc != NULL ? r->alloc->port : r->s.cfg.alloc;
	r->s.cfg.level_arena_budget = r->level_default ? 0u : r->s.cfg.level_arena_budget;
	res = sh_create(&r->s, KPNP_LEVEL_OPEN);
	if (res == KPNP_OK) {
		res = kc_server_level(krepl_profile(), r->s.s);
	}
	return res == KPNP_OK ? client_make(r) : res;
}

/* The server's current level sent to the connection, the client's READY taken, entered, and the server's ENTER
   taken. */
static kpnp_result level_enter(krepl *r)
{
	size_t ready = r->cev[KPNP_CEV_READY];
	size_t enter = r->sev[KPNP_SEV_ENTER];
	kpnp_result res = kpnp_server_level(r->s.s, r->cid, kpnp_entity_of(kc_player_entity(0u)));

	if (res != KPNP_OK) {
		return res;
	}
	krepl_pump(r, ROUNDS);
	if (r->cev[KPNP_CEV_READY] == ready) {
		return KPNP_E_STATE;
	}
	res = kpnp_client_enter(r->c.c, r->level);
	if (res != KPNP_OK) {
		return res;
	}
	krepl_pump(r, ROUNDS);
	return r->sev[KPNP_SEV_ENTER] != enter ? KPNP_OK : KPNP_E_STATE;
}

/* The connect exchange, then the connection's HELLOs, the level and the ENTER. */
static kpnp_result pair_join(krepl *r)
{
	kpnp_result res = pair_connect(r);

	if (res != KPNP_OK) {
		return res;
	}
	krepl_pump(r, ROUNDS);
	return level_enter(r);
}

kpnp_result krepl_open_alloc(krepl *r, uint64_t seed, uint32_t mtu, uint32_t max_parts, const krepl_alloc *a)
{
	kpnp_result res;

	memset(r, 0, sizeof *r);
	r->mtu = mtu;
	r->max_parts = max_parts;
	r->alloc = a;
	res = pair_create(r, seed);
	return res == KPNP_OK ? pair_join(r) : res;
}

kpnp_result krepl_open_mtu(krepl *r, uint64_t seed, uint32_t mtu)
{
	return krepl_open_alloc(r, seed, mtu, 0u, NULL);
}

kpnp_result krepl_open(krepl *r, uint64_t seed)
{
	return krepl_open_mtu(r, seed, 0u);
}

kpnp_result krepl_open_level_default(krepl *r, uint64_t seed)
{
	kpnp_result res;

	memset(r, 0, sizeof *r);
	r->level_default = true;
	res = pair_create(r, seed);
	return res == KPNP_OK ? pair_join(r) : res;
}

kpnp_result krepl_level(krepl *r, uint64_t tick_usec)
{
	const kc_profile *p = krepl_profile();
	kpnp_level_desc d = p->level;
	kpnp_result res;

	d.tick_len = tick_usec != 0u ? kpnp_dur_of(tick_usec) : p->level.tick_len;
	res = kpnp_server_level_begin(r->s.s, &d);
	if (res == KPNP_OK) {
		res = kpnp_server_tables(r->s.s, p->table, KC_TABLES);
	}
	if (res == KPNP_OK) {
		res = kpnp_server_classes(r->s.s, p->cls, KC_CLASSES);
	}
	return res == KPNP_OK ? level_enter(r) : res;
}

kpnp_result krepl_reconnect(krepl *r)
{
	kpnp_result res;

	if (!ch_destroy(&r->c)) {
		return KPNP_E_STATE;
	}
	r->has_held = false;
	res = client_make(r);
	return res == KPNP_OK ? pair_join(r) : res;
}

kpnp_result krepl_tick(krepl *r)
{
	kpnp_rows rows;

	kc_world_step(r->world);
	kc_world_rows(r->world, &rows);
	return kpnp_server_tick(r->s.s, kpnp_tick_of(r->world->tick), &rows);
}

kpnp_result krepl_snapshot(krepl *r)
{
	kpnp_view v;

	kc_world_view(r->world, 0u, &v);
	return kpnp_server_snapshot(r->s.s, r->cid, &v);
}

bool krepl_close(krepl *r)
{
	bool c = r->c.c == NULL || ch_destroy(&r->c);
	bool s = r->s.s == NULL || sh_destroy(&r->s);
	bool a = r->alloc == NULL || r->alloc->clean(r->alloc->ctx);

	kc_world_destroy(r->world);
	r->world = NULL;
	return c && s && a;
}

bool krepl_dump(const char *dir, const char *name, uint64_t n, kpnp_span body)
{
	char path[1024];
	FILE *f;
	size_t put;
	int len = snprintf(path, sizeof path, "%s/%s-%llu.bin", dir, name, (unsigned long long)n);

	if (len < 0 || (size_t)len >= sizeof path) {
		return false;
	}
	f = fopen(path, "wb");
	if (f == NULL) {
		return false;
	}
	put = body.n != 0u ? fwrite(body.p, 1u, body.n, f) : 0u;
	return fclose(f) == 0 && put == body.n;
}
