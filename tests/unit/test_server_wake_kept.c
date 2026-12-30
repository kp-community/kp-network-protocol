/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.server_wake_kept: what the server keeps between calls of each connection's wake time (5.5) gives the same
   answers as a scan of every connection. On one server, seeded sequences of connects, cancels, a pending connection's
   expiry, a connect that replaces a connection, datagrams from real clients joined in memory and from clients played
   by hand, polls at and before the wake time, ticks, snapshots, events and units sent, parameter changes, levels sent
   to the hand clients with a file their FILEREQ asks for and the game answers or fails, closes, events taken while
   the queue is full and not, and level changes; the answers of kpnp_server_wake and kpnp_server_due are compared with
   the scan (kpnp_test_wake_oracle.h) at a cadence each seed picks: after every step, after a number of steps, or only
   where a server loop calls the two, so that the changes of several steps wait for one refresh, and a seed that
   batches them must have met a slot that holds another live connection than at the comparison before. Directed
   cases: a slot cancelled and taken again with no refresh between, a slot marked twice before one refresh, and the
   slot of the least wake ended while others remain. And the count of slots the keeper works out again: one
   connection's datagram marks one slot, and a pass of the two calls with no call between marks none. */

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
#include "kpnp_test_files.h"
#include "kpnp_test_rand.h"
#include "kpnp_test_repl.h"
#include "kpnp_test_wake_oracle.h"
#include "server_harness.h"

#define SEEDS 8u
#define STEPS 10000u
#define REAL 3u         /* clients of the library, joined in memory */
#define HAND 4u         /* clients played by hand */
#define CONNS 6u        /* max_connections: fewer than the clients, so that some connects are refused */
#define OPS 23u
#define EVERY_MAX 49u   /* a comparison every 2 to 50 steps */
#define DUE_ROOM 8u
#define HAND_PORT 3000u
#define REAL_PORT 27901u
#define POLL_ROUNDS 4u
#define S5 UINT64_C(5000000)
#define REPRO_CONNS 16u
#define SLOTS_MAX 64u   /* slots a run's server may have (CONNS live and pending, as the server takes them) */
#define FILE_SEED 11u
#define FILE_BYTES 3000u
#define FILEREQ_MAX 30u /* a FILEREQ body of small numbers */
#define ROOT_CONNS 12u  /* pending connections in the heap: four levels */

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
	uint64_t hand_serial[HAND]; /* the serial of the latest level sent to the hand client's connection (0: none) */
	kc_world *world;
	kpnp_test_rand rnd;
	unsigned mode;     /* 0: compare after every step, 1: every `every` steps, 2: at a server loop's calls */
	unsigned every;
	unsigned since;
	bool loop;         /* this step made a server loop's calls */
	uint32_t held[SLOTS_MAX]; /* the connection each live slot held at the last comparison (0: not live) */
	size_t retaken;    /* comparisons at which a slot held another live connection than at the one before */
	bool failed;
} run;

static run g_run;
static kpnp_test_alloc g_alloc[REAL];
static size_t g_file_needs; /* file needs the game answered, over every seed: the file step was driven */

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

/* The level's one file, sent in band (entry 0): what a hand client's FILEREQ asks for. */
static kpnp_result give_manifest(sh *h)
{
	kpnp_test_file f;
	kpnp_manifest_entry e;
	char text[KPNP_PATH_MAX + 1u];

	memset(&f, 0, sizeof f);
	f.seed = FILE_SEED;
	f.size = FILE_BYTES;
	f.flags = KPNP_MANIFEST_IN_BAND;
	if (kpnp_test_file_entry(&f, text, &e) != KPNP_OK) {
		return KPNP_E_INVALID;
	}
	return kpnp_server_manifest(h->s, &e, 1u);
}

/* The next level: its tables, classes and file, and the level sent to each client of the library. */
static void op_level(run *g, uint32_t pick)
{
	const kc_profile *p = krepl_profile();
	kpnp_level_desc d = p->level;
	size_t k;

	(void)pick;
	if (kpnp_server_level_begin(g->h.s, &d) != KPNP_OK || kpnp_server_tables(g->h.s, p->table, KC_TABLES) != KPNP_OK ||
		kpnp_server_classes(g->h.s, p->cls, KC_CLASSES) != KPNP_OK || give_manifest(&g->h) != KPNP_OK) {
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
	g->hand_serial[j] = 0u;
}

static void op_hand_connected(run *g, uint32_t pick)
{
	size_t j = pick % HAND;

	(void)sh_connected(&g->h, &g->hand[j], (uint8_t)(40u + j), (uint16_t)(HAND_PORT + j));
	g->hand_on[j] = g->hand[j].cid.v != 0u;
	g->hand_serial[j] = 0u;
}

static void op_hand_cancel(run *g, uint32_t pick)
{
	size_t j = pick % HAND;

	if (g->hand_on[j]) {
		(void)kpnp_server_cancel(g->h.s, g->hand[j].cid);
		g->hand_on[j] = false;
	}
}

/* USERINFO messages of a hand client, each an event the server queues at once: the queue fills. */
static void op_hand_userinfo(run *g, uint32_t pick)
{
	static const char text[] = "\\name\\x";
	uint8_t body[64];
	size_t len = 0u;
	size_t j = pick % HAND;
	size_t n = 1u + pick / HAND % 6u;

	if (g->hand_on[j] &&
		kpnp_userinfo_write(kpnp_span_of(text, sizeof text - 1u), kpnp_mspan_of(body, sizeof body), &len) == KPNP_OK) {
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

/* The current level sent to a hand client's connection (refused until it is connected, or when sent already). */
static void op_hand_level(run *g, uint32_t pick)
{
	size_t j = pick % HAND;

	if (g->hand_on[j] && kpnp_server_level(g->h.s, g->hand[j].cid, kpnp_entity_of(0u)) == KPNP_OK) {
		g->hand_serial[j]++;
	}
}

/* A hand client's FILEREQ for the level's file from an offset; one for a level it was not sent is discarded. */
static void op_hand_filereq(run *g, uint32_t pick)
{
	size_t j = pick % HAND;
	uint8_t body[FILEREQ_MAX];
	size_t len = 0u;
	kpnp_filereq rq;

	if (!g->hand_on[j]) {
		return;
	}
	memset(&rq, 0, sizeof rq);
	rq.size = (uint32_t)sizeof rq;
	rq.serial = kpnp_level_serial_of(g->hand_serial[j]);
	rq.offset = kpnp_file_off_of(pick / HAND % 2u == 0u ? 0u : pick / (2u * HAND) % FILE_BYTES);
	if (kpnp_filereq_write(&rq, kpnp_mspan_of(body, sizeof body), &len) == KPNP_OK) {
		(void)sh_send(&g->h, &g->hand[j], KPNP_MSG_FILEREQ, body, len);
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

/* A rate, a snapshot interval of whole ticks, or both, for one connection. */
static void op_param(run *g, uint32_t pick)
{
	kpnp_conn_id c;
	kpnp_param_change pc;

	if (!conn_of(g, pick, &c)) {
		return;
	}
	memset(&pc, 0, sizeof pc);
	pc.size = (uint32_t)sizeof pc;
	pc.has_rate = pick / 7u % 3u != 1u;
	pc.rate = kpnp_rate_of(20000u + pick / 21u % 100000u);
	pc.has_snap_interval = pick / 7u % 3u != 0u;
	pc.snap_interval = kpnp_dur_of(krepl_profile()->level.tick_len.v * (1u + pick / 21u % 3u));
	(void)kpnp_server_param(g->h.s, c, &pc);
}

static void op_close(run *g, uint32_t pick)
{
	kpnp_conn_id c;

	if (conn_of(g, pick, &c)) {
		(void)kpnp_server_close(g->h.s, c, kpnp_close_reason_of(KPNP_CLOSE_FINISHED), "bye");
	}
}

/* The game's answer to the file need of h's event: the bytes it asks for, or a failure. */
static void answer_need(sh *h, uint32_t pick)
{
	static uint8_t bytes[KPNP_FILEDATA_MAX];
	const kpnp_server_event *e = &h->ev;
	size_t n = e->u.file_need.max_bytes < sizeof bytes ? e->u.file_need.max_bytes : sizeof bytes;
	kpnp_file_chunk ck;
	kpnp_file_ref f;

	if (pick % 5u == 0u) {
		memset(&f, 0, sizeof f);
		f.size = (uint32_t)sizeof f;
		f.serial = e->u.file_need.serial;
		f.entry = e->u.file_need.entry;
		(void)kpnp_server_file_fail(h->s, e->conn, &f);
		return;
	}
	kpnp_test_file_bytes(FILE_SEED, 0u, e->u.file_need.offset.v, bytes, n);
	memset(&ck, 0, sizeof ck);
	ck.size = (uint32_t)sizeof ck;
	ck.serial = e->u.file_need.serial;
	ck.entry = e->u.file_need.entry;
	ck.offset = e->u.file_need.offset;
	ck.data = kpnp_span_of(bytes, n);
	(void)kpnp_server_file_bytes(h->s, e->conn, &ck);
}

/* Events taken: none, a few, or many, so that the queue is full at some steps and not at others; a file need is
   answered (now and then with a failure). */
static void op_events(run *g, uint32_t pick)
{
	size_t n = pick % 3u == 0u ? 64u : pick % 7u;

	while (n-- > 0u && sh_next(&g->h) == KPNP_OK) {
		if (g->h.ev.kind == KPNP_SEV_FILE_NEED) {
			answer_need(&g->h, pick);
			g_file_needs++;
		}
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
	op_real_connect, op_real_pump,    op_level,          op_real_level,  op_tick,          op_snapshot,
	op_send,         op_close,        op_hand_accept,    op_hand_connected, op_hand_cancel, op_hand_userinfo,
	op_hand_close,   op_advance,      op_to_wake,        op_before_wake, op_expire,        op_poll,
	op_loop,         op_events,       op_hand_level,     op_hand_filereq, op_param,
};

/* ---- the comparison ---- */

/* Whether a slot holds another live connection than at the comparison before; what each holds now kept. */
static bool slots_retaken(run *g)
{
	const kpnp_server *s = g->h.s;
	bool any = false;
	size_t i;

	for (i = 0u; i < s->n_slots; i++) {
		const kpnp_srv_slot *x = &s->slot[i];
		uint32_t now = x->state == KPNP_SLOT_PENDING || x->state == KPNP_SLOT_ACTIVE ? x->cid.v : 0u;

		any = any || (now != 0u && g->held[i] != 0u && now != g->held[i]);
		g->held[i] = now;
	}
	return any;
}

static void compare(run *g, uint32_t seed, unsigned step)
{
	char why[160];

	if (!kto_compare(g->h.s, g->h.now, why, sizeof why) && !g->failed) {
		g->failed = true;
		TEST_CHECK_(false, "seed %u step %u: %s", (unsigned)seed, step, why);
	}
	g->retaken += slots_retaken(g) ? 1u : 0u;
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
	g->h.lim.max_manifest = 65536u;
	if (g->world == NULL || sh_create(&g->h, KPNP_LEVEL_OPEN) != KPNP_OK ||
		kc_server_level(krepl_profile(), g->h.s) != KPNP_OK || give_manifest(&g->h) != KPNP_OK) {
		return false;
	}
	TEST_ASSERT(g->h.s->n_slots <= SLOTS_MAX);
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
	if (g->mode != 0u) { /* the seeds that batch the changes of several steps for one refresh */
		TEST_CHECK_(g->retaken > 0u, "seed %u: a slot held another live connection at a comparison (%llu)",
			(unsigned)seed, (unsigned long long)g->retaken);
	}
	close_run(g);
}

static void kept_matches_scan(void)
{
	uint32_t seed;

	g_file_needs = 0u;
	for (seed = 0u; seed < SEEDS; seed++) {
		run_seed(seed);
	}
	TEST_CHECK_(g_file_needs > 0u, "file needs answered (%llu)", (unsigned long long)g_file_needs);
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
	TEST_ASSERT(kpnp_userinfo_write(kpnp_span_of(text, sizeof text - 1u), kpnp_mspan_of(body, sizeof body), &len) ==
		KPNP_OK);
	TEST_ASSERT(sh_send(&h, &c[5], KPNP_MSG_USERINFO, body, len) == KPNP_OK);
	loop_calls(&h);
	TEST_CHECK(kpnp_srv_wake_computed(h.s) == before + 1u);
	loop_calls(&h);
	TEST_CHECK(kpnp_srv_wake_computed(h.s) == before + 1u);
	TEST_CHECK_(kto_compare(h.s, h.now, why, sizeof why), "%s", why);
	TEST_CHECK(sh_destroy(&h));
}

/* ---- directed cases ---- */

/* The keeper's answers against the scan at h's time. */
static void kept_is_scan(sh *h)
{
	char why[160];

	TEST_CHECK_(kto_compare(h->s, h->now, why, sizeof why), "%s", why);
}

/* A pending connection cancelled and its slot taken by a new one, with no wake or due call between: the slot is
   worked out from what it holds now, and the wake is the new connection's five seconds, not the old one's. */
static void cancel_and_retake_with_no_refresh(void)
{
	static sh h;
	sh_client a;
	sh_client b;
	kpnp_time_us old;

	sh_config(&h, 2u);
	TEST_ASSERT(sh_create(&h, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_accept(&h, &a, 1u, 1000u) == KPNP_OK);
	TEST_ASSERT(h.s->slot[0].cid.v == a.cid.v);
	old = h.s->slot[0].deadline;
	kept_is_scan(&h);
	sh_at(&h, 1000u);
	TEST_ASSERT(kpnp_server_cancel(h.s, a.cid) == KPNP_OK);
	TEST_ASSERT(sh_accept(&h, &b, 2u, 1000u) == KPNP_OK);
	TEST_CHECK(h.s->slot[0].cid.v == b.cid.v && b.cid.v != a.cid.v);
	TEST_CHECK(h.s->slot[0].deadline.v != old.v);
	TEST_CHECK(kpnp_server_wake(h.s).v == h.s->slot[0].deadline.v);
	kept_is_scan(&h);
	TEST_CHECK(sh_destroy(&h));
}

/* A connection marked by two datagrams and a poll before one refresh is worked out once. */
static void marked_twice_one_refresh(void)
{
	static sh h;
	static sh_client c[3];
	static const char text[] = "\\name\\x";
	uint8_t body[64];
	size_t len = 0u;
	uint64_t before;
	size_t k;

	sh_config(&h, 3u);
	TEST_ASSERT(sh_create(&h, KPNP_LEVEL_OPEN) == KPNP_OK);
	for (k = 0u; k < 3u; k++) {
		TEST_ASSERT(sh_connected(&h, &c[k], (uint8_t)(1u + k), 1000u) == KPNP_OK);
		(void)sh_poll_all(&h, c[k].cid);
	}
	(void)sh_drain(&h, 0u);
	loop_calls(&h);
	before = kpnp_srv_wake_computed(h.s);
	TEST_ASSERT(kpnp_userinfo_write(kpnp_span_of(text, sizeof text - 1u), kpnp_mspan_of(body, sizeof body), &len) ==
		KPNP_OK);
	TEST_ASSERT(sh_send(&h, &c[1], KPNP_MSG_USERINFO, body, len) == KPNP_OK);
	TEST_ASSERT(sh_send(&h, &c[1], KPNP_MSG_USERINFO, body, len) == KPNP_OK);
	(void)sh_poll_all(&h, c[1].cid);
	loop_calls(&h);
	TEST_CHECK(kpnp_srv_wake_computed(h.s) == before + 1u);
	kept_is_scan(&h);
	TEST_CHECK(sh_destroy(&h));
}

/* ROOT_CONNS pending connections, each five seconds from its own time: the least wake is the first one's; when it
   ends, the next one's, and an end in the middle of the heap leaves that answer. */
static void least_wake_ended(void)
{
	static sh h;
	static sh_client c[ROOT_CONNS];
	size_t k;

	sh_config(&h, ROOT_CONNS);
	TEST_ASSERT(sh_create(&h, KPNP_LEVEL_OPEN) == KPNP_OK);
	for (k = 0u; k < ROOT_CONNS; k++) {
		TEST_ASSERT(sh_accept(&h, &c[k], (uint8_t)(1u + k), 1000u) == KPNP_OK);
		TEST_ASSERT(h.s->slot[k].cid.v == c[k].cid.v);
		sh_at(&h, 1000u);
	}
	TEST_CHECK(kpnp_server_wake(h.s).v == h.s->slot[0].deadline.v);
	kept_is_scan(&h);
	TEST_ASSERT(kpnp_server_cancel(h.s, c[0].cid) == KPNP_OK);
	TEST_CHECK(kpnp_server_wake(h.s).v == h.s->slot[1].deadline.v);
	kept_is_scan(&h);
	TEST_ASSERT(kpnp_server_cancel(h.s, c[ROOT_CONNS / 2u].cid) == KPNP_OK);
	TEST_CHECK(kpnp_server_wake(h.s).v == h.s->slot[1].deadline.v);
	kept_is_scan(&h);
	TEST_CHECK(sh_destroy(&h));
}

TEST_LIST = {
	{"kept_matches_scan", kept_matches_scan},
	{"marks_only_what_changed", marks_only_what_changed},
	{"cancel_and_retake_with_no_refresh", cancel_and_retake_with_no_refresh},
	{"marked_twice_one_refresh", marked_twice_one_refresh},
	{"least_wake_ended", least_wake_ended},
	{NULL, NULL},
};
