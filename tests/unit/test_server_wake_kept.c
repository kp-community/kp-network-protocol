/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.server_wake_kept: what the server keeps between calls of each connection's wake time (5.5) gives the same
   answers as a scan of every connection. On one server, seeded sequences of connects, cancels, a pending connection's
   expiry, a connect that replaces a connection, datagrams from real clients joined in memory and from clients played
   by hand, polls at and before the wake time, ticks, snapshots, events and units sent, closes, events taken while the
   queue is full and not, and level changes; the answers of kpnp_server_wake and kpnp_server_due are compared with the
   scan (kpnp_test_wake_oracle.h) at a cadence each seed picks: after every step, after a number of steps, or only
   where a server loop calls the two, so that the changes of several steps wait for one refresh. And the count of
   slots the keeper works out again: one connection's datagram marks one slot, and a pass of the two calls with no
   call between marks none. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "client_harness.h"
#include "endpoint/kpnp_server_impl.h"
#include "exchange_harness.h"
#include "game_shapes.h"
#include "kpnp/codec/control.h"
#include "kpnp/codec/payload.h"
#include "kpnp_test_alloc.h"
#include "kpnp_test_classic.h"
#include "kpnp_test_rand.h"
#include "kpnp_test_repl.h"
#include "kpnp_test_wake_oracle.h"
#include "server_harness.h"

#define SEEDS 8u
#define STEPS 10000u
#define REAL 3u         /* clients of the library, joined in memory */
#define HAND 4u         /* clients played by hand */
#define CONNS 6u        /* max_connections: fewer than the clients, so that some connects are refused */
#define OPS 20u
#define EVERY_MAX 49u   /* a comparison every 2 to 50 steps */
#define DUE_ROOM 8u
#define HAND_PORT 3000u
#define REAL_PORT 27901u
#define POLL_ROUNDS 4u
#define S5 UINT64_C(5000000)
#define REPRO_CONNS 16u

typedef struct real {
	ch c;
	kpnp_addr from;
	kpnp_conn_id cid;
	kpnp_level_serial level; /* the latest LEVEL its client took */
	bool on;                 /* the client exists */
	bool joined;             /* the server accepted its connect request, and it has not been closed */
} real;

typedef struct run {
	sh h;
	real r[REAL];
	sh_client hand[HAND];
	bool hand_on[HAND];
	kc_world *world;
	kpnp_test_rand rnd;
	unsigned mode;     /* 0: compare after every step, 1: every `every` steps, 2: at a server loop's calls */
	unsigned every;
	unsigned since;
	bool loop;         /* this step made a server loop's calls */
	bool churn;        /* a connect, cancel, expiry or replace since the last comparison */
	size_t compares;
	size_t batched;    /* comparisons with a connect, cancel, expiry or replace between it and the one before */
	bool failed;
} run;

static run g_run;
static kpnp_test_alloc g_alloc[REAL];

static uint32_t draw(run *g, uint32_t n)
{
	return (uint32_t)(kpnp_test_rand_next(&g->rnd) % n);
}

/* ---- the clients of the library ---- */

static void real_drop(real *r, size_t k)
{
	if (r->on) {
		kpnp_client_destroy(r->c.c);
		TEST_CHECK(kpnp_test_alloc_clean(&g_alloc[k]) && kpnp_test_alloc_drain(&g_alloc[k]) == 0u);
	}
	r->on = false;
	r->joined = false;
}

static bool real_make(run *g, size_t k)
{
	real *r = &g->r[k];

	ch_config(&r->c);
	kpnp_test_alloc_init(&g_alloc[k], 0u, 0u);
	r->c.cfg.alloc = &g_alloc[k].port;
	r->c.cfg.level_arena_budget = 0u;
	r->c.now = g->h.now;
	r->from.size = (uint32_t)sizeof r->from;
	r->from.family = KPNP_AF_LOCAL;
	r->from.port = (uint16_t)(REAL_PORT + k);
	r->on = ch_create(&r->c) == KPNP_OK && kc_client_bind(krepl_profile(), r->c.c) == KPNP_OK;
	return r->on;
}

/* A new client of the library connects from its address: the one it had, if the server still holds it, is replaced. */
static void op_real_connect(run *g, uint32_t pick)
{
	size_t k = pick % REAL;
	real *r = &g->r[k];

	real_drop(r, k);
	if (real_make(g, k)) {
		r->joined = xh_connect(&g->h, &r->c, &r->from, &r->cid) == KPNP_OK;
	}
	g->churn = true;
}

/* A client event: the level it was sent is entered when its READY comes. */
static void real_event(real *r, const kpnp_client_event *e)
{
	if (e->kind == KPNP_CEV_LEVEL) {
		r->level = e->u.level.serial;
	} else if (e->kind == KPNP_CEV_READY) {
		(void)kpnp_client_enter(r->c.c, r->level);
	} else if (e->kind == KPNP_CEV_CLOSED) {
		r->joined = false;
	}
}

/* Datagrams both ways between the client and the server, the client's events taken. */
static void real_pump(run *g, size_t k)
{
	real *r = &g->r[k];
	sh_out o;
	size_t n;

	if (!r->on || !r->joined) {
		return;
	}
	r->c.now = g->h.now;
	for (n = 0u; n < POLL_ROUNDS && ch_poll(&r->c, &o) == KPNP_OK; n++) {
		(void)sh_dgram(&g->h, &r->from, kpnp_span_of(o.b, o.n));
	}
	for (n = 0u; n < POLL_ROUNDS && sh_poll(&g->h, r->cid, &o) == KPNP_OK; n++) {
		(void)ch_dgram(&r->c, kpnp_span_of(o.b, o.n));
	}
	while (ch_next(&r->c) == KPNP_OK) {
		real_event(r, &r->c.ev);
	}
}

static void op_real_pump(run *g, uint32_t pick)
{
	real_pump(g, pick % REAL);
}

static void op_real_level(run *g, uint32_t pick)
{
	size_t k = pick % REAL;

	if (g->r[k].joined) {
		(void)kpnp_server_level(g->h.s, g->r[k].cid, kpnp_entity_of(kc_player_entity((uint32_t)k)));
	}
}

static void op_snapshot(run *g, uint32_t pick)
{
	size_t k = pick % REAL;
	kpnp_view v;

	if (g->r[k].joined) {
		kc_world_view(g->world, (uint32_t)k, &v);
		(void)kpnp_server_snapshot(g->h.s, g->r[k].cid, &v);
	}
}

static void op_tick(run *g, uint32_t pick)
{
	kpnp_rows rows;

	(void)pick;
	kc_world_step(g->world);
	kc_world_rows(g->world, &rows);
	(void)kpnp_server_tick(g->h.s, kpnp_tick_of(g->world->tick), &rows);
}

/* The next level: its tables and classes, and the level sent to each client of the library. */
static void op_level(run *g, uint32_t pick)
{
	const kc_profile *p = krepl_profile();
	kpnp_level_desc d = p->level;
	size_t k;

	(void)pick;
	if (kpnp_server_level_begin(g->h.s, &d) != KPNP_OK || kpnp_server_tables(g->h.s, p->table, KC_TABLES) != KPNP_OK ||
		kpnp_server_classes(g->h.s, p->cls, KC_CLASSES) != KPNP_OK) {
		return;
	}
	for (k = 0u; k < REAL; k++) {
		op_real_level(g, (uint32_t)k);
	}
}

/* ---- the clients played by hand ---- */

static void op_hand_accept(run *g, uint32_t pick)
{
	size_t j = pick % HAND;

	g->hand_on[j] = sh_accept(&g->h, &g->hand[j], (uint8_t)(40u + j), (uint16_t)(HAND_PORT + j)) == KPNP_OK;
	g->churn = true;
}

static void op_hand_connected(run *g, uint32_t pick)
{
	size_t j = pick % HAND;

	(void)sh_connected(&g->h, &g->hand[j], (uint8_t)(40u + j), (uint16_t)(HAND_PORT + j));
	g->hand_on[j] = g->hand[j].cid.v != 0u;
	g->churn = true;
}

static void op_hand_cancel(run *g, uint32_t pick)
{
	size_t j = pick % HAND;

	if (g->hand_on[j]) {
		(void)kpnp_server_cancel(g->h.s, g->hand[j].cid);
		g->hand_on[j] = false;
	}
	g->churn = true;
}

/* USERINFO messages of a hand client, each an event the server queues at once: the queue fills. */
static void op_hand_userinfo(run *g, uint32_t pick)
{
	static const char text[] = "\\name\\x";
	uint8_t body[64];
	size_t len = 0u;
	size_t j = pick % HAND;
	size_t n = 1u + pick / HAND % 6u;

	if (g->hand_on[j] && kpnp_userinfo_write(kpnp_span_of(text, sizeof text - 1u), kpnp_mspan_of(body, sizeof body), &len) == KPNP_OK) {
		while (n-- > 0u) {
			(void)sh_send(&g->h, &g->hand[j], KPNP_MSG_USERINFO, body, len);
		}
	}
}

static void op_hand_close(run *g, uint32_t pick)
{
	size_t j = pick % HAND;

	if (g->hand_on[j]) {
		(void)sh_send_close(&g->h, &g->hand[j], 0u);
	}
}

/* ---- calls of the game ---- */

/* The identifier of connection pick: a client of the library when pick is below REAL, else one played by hand; false
   when it has none now. */
static bool conn_of(const run *g, uint32_t pick, kpnp_conn_id *c)
{
	size_t k = pick % (REAL + HAND);

	if (k < REAL) {
		*c = g->r[k].cid;
		return g->r[k].joined;
	}
	*c = g->hand[k - REAL].cid;
	return g->hand_on[k - REAL];
}

static void op_send(run *g, uint32_t pick)
{
	kpnp_conn_id c;
	gs_sound row;
	kpnp_event_out e;
	kpnp_game_bytes b;
	static const uint8_t unit[] = {12u, 'a', 0u};

	if (!conn_of(g, pick, &c)) {
		return;
	}
	memset(&row, 0, sizeof row);
	row.entity = kc_player_entity(0u);
	memset(&e, 0, sizeof e);
	e.size = (uint32_t)sizeof e;
	e.cls = kpnp_class_id_of(KC_SOUND + 1u);
	e.tick = kpnp_tick_of(g->world->tick);
	e.row = &row;
	e.reliable = (pick / (REAL + HAND)) % 2u;
	if (pick / (2u * (REAL + HAND)) % 2u == 0u) {
		(void)kpnp_server_send_event(g->h.s, c, &e);
		return;
	}
	memset(&b, 0, sizeof b);
	b.size = (uint32_t)sizeof b;
	b.kind = KPNP_GB_LEGACY;
	b.unit = kpnp_span_of(unit, sizeof unit);
	b.reliable = e.reliable;
	(void)kpnp_server_game_bytes(g->h.s, c, &b);
}

static void op_close(run *g, uint32_t pick)
{
	kpnp_conn_id c;

	if (conn_of(g, pick, &c)) {
		(void)kpnp_server_close(g->h.s, c, kpnp_close_reason_of(KPNP_CLOSE_FINISHED), "bye");
	}
}

/* Events taken: none, a few, or many, so that the queue is full at some steps and not at others. */
static void op_events(run *g, uint32_t pick)
{
	size_t n = pick % 3u == 0u ? 64u : pick % 7u;

	while (n-- > 0u && sh_next(&g->h) == KPNP_OK) {
	}
}

/* ---- time and the loop's calls ---- */

/* The wake time: at a server loop's calls the server's (the comparison follows), else the scan's, which keeps what
   the server holds marked. */
static kpnp_time_us wake_now(run *g)
{
	kto_answer a;

	if (g->mode == 2u) {
		g->loop = true;
		return kpnp_server_wake(g->h.s);
	}
	kto_scan(g->h.s, g->h.now, &a);
	return a.wake;
}

static void op_advance(run *g, uint32_t pick)
{
	sh_at(&g->h, 1u + pick % 30000u);
}

/* The time reaches the wake time, or the microsecond before it. */
static void advance_to_wake(run *g, uint64_t before)
{
	kpnp_time_us w = wake_now(g);

	if (w.v != KPNP_TIME_NEVER && w.v > g->h.now.v + before) {
		sh_at(&g->h, w.v - g->h.now.v - before);
	}
}

static void op_to_wake(run *g, uint32_t pick)
{
	(void)pick;
	advance_to_wake(g, 0u);
}

static void op_before_wake(run *g, uint32_t pick)
{
	(void)pick;
	advance_to_wake(g, 1u);
}

/* Five seconds and a little: the pending connections have expired by the next call. */
static void op_expire(run *g, uint32_t pick)
{
	sh_at(&g->h, S5 + pick % 1000u);
	g->churn = true;
}

/* A poll of one connection of the server, whether it is due or not. */
static void op_poll(run *g, uint32_t pick)
{
	kpnp_conn_id c;

	if (conn_of(g, pick, &c)) {
		(void)sh_poll_all(&g->h, c);
	}
}

/* A server loop's pass: the connections the due list names are polled. */
static void op_loop(run *g, uint32_t pick)
{
	kpnp_conn_id ids[DUE_ROOM];
	size_t n = 0u;
	size_t i;

	(void)pick;
	if (g->mode == 2u) {
		g->loop = true;
		(void)kpnp_server_due(g->h.s, g->h.now, ids, DUE_ROOM, &n);
	} else {
		kto_answer a;

		kto_scan(g->h.s, g->h.now, &a);
		n = a.n < DUE_ROOM ? a.n : DUE_ROOM;
		memcpy(ids, a.ids, n * sizeof ids[0]);
	}
	for (i = 0u; i < n && i < DUE_ROOM; i++) {
		(void)sh_poll_all(&g->h, ids[i]);
	}
}

typedef void (*op_fn)(run *g, uint32_t pick);

static const op_fn g_ops[OPS] = {
	op_real_connect, op_real_pump,  op_level,        op_real_level,   op_tick,        op_snapshot,   op_send,
	op_close,        op_hand_accept, op_hand_connected, op_hand_cancel, op_hand_userinfo, op_hand_close, op_advance,
	op_to_wake,      op_before_wake, op_expire,       op_poll,         op_loop,        op_events,
};

/* ---- the comparison ---- */

static void compare(run *g, uint32_t seed, unsigned step)
{
	char why[160];

	if (!kto_compare(g->h.s, g->h.now, why, sizeof why) && !g->failed) {
		g->failed = true;
		TEST_CHECK_(false, "seed %u step %u: %s", (unsigned)seed, step, why);
	}
	g->compares++;
	g->batched += g->churn ? 1u : 0u;
	g->churn = false;
	g->since = 0u;
	g->every = 2u + draw(g, EVERY_MAX);
}

/* Whether the cadence asks for a comparison after this step. */
static bool compare_now(const run *g)
{
	return g->mode == 0u || (g->mode == 1u && g->since >= g->every) || (g->mode == 2u && g->loop);
}

static bool open_run(run *g, uint32_t seed)
{
	kc_world_config cfg;
	size_t k;

	memset(g, 0, sizeof *g);
	g->rnd = kpnp_test_rand_seed(UINT64_C(0x5eed0000) + seed);
	g->mode = seed < 2u ? 0u : seed < 6u ? 1u : 2u;
	g->every = 2u + draw(g, EVERY_MAX);
	memset(&cfg, 0, sizeof cfg);
	cfg.seed = seed + 1u;
	cfg.clients = REAL;
	cfg.present = 20u;
	cfg.visible = 8u;
	cfg.edicts = 64u;
	g->world = kc_world_create(&cfg);
	sh_config(&g->h, CONNS);
	if (g->world == NULL || sh_create(&g->h, KPNP_LEVEL_OPEN) != KPNP_OK || kc_server_level(krepl_profile(), g->h.s) != KPNP_OK) {
		return false;
	}
	for (k = 0u; k < REAL; k++) {
		g->r[k].c.c = NULL;
	}
	return true;
}

static void close_run(run *g)
{
	size_t k;

	for (k = 0u; k < REAL; k++) {
		real_drop(&g->r[k], k);
	}
	TEST_CHECK(sh_destroy(&g->h));
	kc_world_destroy(g->world);
}

/* One seed: STEPS steps, each of an operation drawn, its comparison when the cadence asks. */
static void run_seed(uint32_t seed)
{
	run *g = &g_run;
	unsigned step;

	TEST_ASSERT(open_run(g, seed));
	for (step = 0u; step < STEPS && !g->failed; step++) {
		uint32_t op = draw(g, OPS);
		uint32_t pick = draw(g, UINT32_MAX);

		g->loop = false;
		g_ops[op](g, pick);
		g->since++;
		if (compare_now(g)) {
			compare(g, seed, step);
		}
	}
	compare(g, seed, step);
	TEST_CHECK_(g->batched > 0u, "seed %u: a connect, cancel, expiry or replace between two comparisons", (unsigned)seed);
	TEST_CHECK_(g->compares > 0u, "seed %u compared", (unsigned)seed);
	close_run(g);
}

static void kept_matches_scan(void)
{
	uint32_t seed;

	for (seed = 0u; seed < SEEDS; seed++) {
		run_seed(seed);
	}
}

/* ---- the connections the keeper works out again ---- */

/* The server's two calls, as a loop makes them: the wake, then the due list. */
static void loop_calls(sh *h)
{
	kpnp_conn_id ids[DUE_ROOM];
	size_t n = 0u;

	(void)kpnp_server_wake(h->s);
	(void)kpnp_server_due(h->s, h->now, ids, DUE_ROOM, &n);
}

/* 5.5: 16 active connections and a datagram for one only: the pass of the two calls after it works out that one
   connection again, a pass after no call none, and the scan agrees all through. */
static void marks_only_what_changed(void)
{
	static sh h;
	static sh_client c[REPRO_CONNS];
	static const char text[] = "\\name\\x";
	uint8_t body[64];
	size_t len = 0u;
	uint64_t before;
	char why[160];
	size_t k;

	sh_config(&h, REPRO_CONNS);
	TEST_ASSERT(sh_create(&h, KPNP_LEVEL_OPEN) == KPNP_OK);
	for (k = 0u; k < REPRO_CONNS; k++) {
		TEST_ASSERT(sh_connected(&h, &c[k], (uint8_t)(1u + k), 1000u) == KPNP_OK);
	}
	for (k = 0u; k < REPRO_CONNS; k++) {
		(void)sh_poll_all(&h, c[k].cid);
	}
	(void)sh_drain(&h, 0u);
	loop_calls(&h);
	before = kpnp_srv_wake_computed(h.s);
	loop_calls(&h);
	TEST_CHECK(kpnp_srv_wake_computed(h.s) == before);
	TEST_ASSERT(kpnp_userinfo_write(kpnp_span_of(text, sizeof text - 1u), kpnp_mspan_of(body, sizeof body), &len) == KPNP_OK);
	TEST_ASSERT(sh_send(&h, &c[5], KPNP_MSG_USERINFO, body, len) == KPNP_OK);
	loop_calls(&h);
	TEST_CHECK(kpnp_srv_wake_computed(h.s) == before + 1u);
	loop_calls(&h);
	TEST_CHECK(kpnp_srv_wake_computed(h.s) == before + 1u);
	TEST_CHECK_(kto_compare(h.s, h.now, why, sizeof why), "%s", why);
	TEST_CHECK(sh_destroy(&h));
}

TEST_LIST = {
	{"kept_matches_scan", kept_matches_scan},
	{"marks_only_what_changed", marks_only_what_changed},
	{NULL, NULL},
};
