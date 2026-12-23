/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.repl_sweep: a real server and a real client joined in memory on the classic level (kpnp_test_repl.h), through
   a life of replication: create, bindings, tables, classes, sign-on, ticks, snapshots and their reads, an EVENT, a
   unit, a baseline declared mid-level, a level change and a close. The allocation sweep fails each call of the
   allocator both sides share in turn: the call that meets it gives KPNP_E_NOMEM, where kpnp/kpnp.h names it, and is
   taken when given again, or the client's connection closes for a fault of its own (reason 1, KPNP_CAUSE_FAULT);
   nothing is left allocated and the pair goes on, or ends cleanly. And the allocator by phase: once a level runs,
   a snapshot, the read of one, a tick after the level's first and the next level sent to the connection take
   nothing from it, and a reliable EVENT arrives. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "acutest.h"
#include "kpnp_test_repl.h"
#include "kpnp_test_sweep.h"

#define ROUNDS 10u
#define SEED 21u
#define BASELINE_ENTITY 40u

static krepl g_r;
static kpnp_test_alloc g_sweep;   /* the sweep's allocator */
static kpnp_test_alloc g_count;   /* the phase test's */
static bool g_failed;             /* a call of the life met the failure and was given again */
static bool g_misused;            /* a call gave KPNP_E_NOMEM where kpnp.h does not name it, or a second time */
static kpnp_result g_why;         /* the first result the life did not expect */

static bool alloc_clean(void *ctx)
{
	return kpnp_test_alloc_clean(ctx);
}

/* ---- the life ---- */

/* A step of the life: KPNP_OK goes on; KPNP_E_NOMEM, from a call whose text in kpnp/kpnp.h names it (nomem), is a
   failure that left the pair as it was (Failure, kpnp.h), so the call is made again and must then be taken. The
   allocator fails one call only, so KPNP_E_NOMEM a second time, or from a call whose text does not name it, is a
   fault of the library: the run is KPNP_E_STATE whatever follows. */
typedef kpnp_result (*step_fn)(void);

static bool step(step_fn f, bool nomem)
{
	kpnp_result r = f();

	if (r == KPNP_E_NOMEM) {
		g_misused = g_misused || !nomem || g_failed;
		g_failed = true;
		r = f();
		g_misused = g_misused || r == KPNP_E_NOMEM;
	}
	if (r != KPNP_OK && g_why == KPNP_OK) {
		g_why = r;
	}
	return r == KPNP_OK;
}

/* 5.6: a close for a fault of the side's own: reason 1, KPNP_CAUSE_FAULT, by_peer 0 (kpnp.h, the causes). */
static bool fault(const kpnp_ev_closed *c)
{
	return c->cause == KPNP_CAUSE_FAULT && c->reason.v == KPNP_CLOSE_PROTOCOL && c->by_peer == 0u;
}

/* The connection ended, once the time a closed event may wait for has passed, for a fault of one side's own: the
   client's (kpnp.h, the client's configuration and kpnp_client_datagram) or the server's (kpnp.h, Failure). */
static bool closed_for_fault(void)
{
	krepl_pump(&g_r, 100u * ROUNDS); /* a side's closed event follows its CLOSE datagrams, or five seconds */
	return (g_r.cev[KPNP_CEV_CLOSED] != 0u && fault(&g_r.closed)) ||
	       (g_r.sev[KPNP_SEV_CLOSED] != 0u && fault(&g_r.server_closed));
}

static kpnp_result tick_snapshot(void)
{
	size_t snaps = g_r.cev[KPNP_CEV_SNAPSHOT];
	kpnp_result r = krepl_tick(&g_r);

	if (r == KPNP_OK) {
		r = krepl_snapshot(&g_r);
	}
	if (r != KPNP_OK) {
		return r;
	}
	krepl_pump(&g_r, ROUNDS);
	return g_r.cev[KPNP_CEV_SNAPSHOT] == snaps + 1u ? KPNP_OK : KPNP_E_STATE;
}

static kpnp_result read_latest(void)
{
	static gs_edict rows[KC_MAX_EDICTS];
	static kpnp_entity ents[KC_MAX_EDICTS];
	static kpnp_class_id cls[KC_MAX_EDICTS];
	gs_player player;
	kpnp_rows_out out;
	kpnp_result r;

	memset(&out, 0, sizeof out);
	out.size = (uint32_t)sizeof out;
	out.player_row = &player;
	out.entities = ents;
	out.class_of = cls;
	out.rows = rows;
	out.row_stride = sizeof rows[0];
	out.capacity = KC_MAX_EDICTS;
	r = kpnp_client_snapshot_read(g_r.c.c, g_r.snap, &out);
	return r == KPNP_OK && out.count != g_r.entities ? KPNP_E_STATE : r;
}

/* 9.1: a reliable EVENT of the sound class, which the client gives. */
static kpnp_result event(void)
{
	size_t events = g_r.cev[KPNP_CEV_EVENT];
	gs_sound row;
	kpnp_event_out e;
	kpnp_result r;

	memset(&row, 0, sizeof row);
	row.entity = kc_player_entity(0u);
	memset(&e, 0, sizeof e);
	e.size = (uint32_t)sizeof e;
	e.cls = kpnp_class_id_of(KC_SOUND + 1u);
	e.tick = kpnp_tick_of(g_r.world->tick);
	e.row = &row;
	e.reliable = 1u;
	r = kpnp_server_send_event(g_r.s.s, g_r.cid, &e);
	if (r != KPNP_OK) {
		return r;
	}
	krepl_pump(&g_r, ROUNDS);
	return g_r.cev[KPNP_CEV_EVENT] == events + 1u ? KPNP_OK : KPNP_E_STATE;
}

/* 9.2: a reliable LEGACY unit (a print), which the client gives. */
static kpnp_result unit(void)
{
	static const uint8_t print[] = {12u, 2u, 'h', 'i', '\n', 0u};
	size_t units = g_r.cev[KPNP_CEV_GAME_BYTES];
	kpnp_game_bytes g;
	kpnp_result r;

	memset(&g, 0, sizeof g);
	g.size = (uint32_t)sizeof g;
	g.kind = KPNP_GB_LEGACY;
	g.unit = kpnp_span_of(print, sizeof print);
	g.reliable = 1u;
	r = kpnp_server_game_bytes(g_r.s.s, g_r.cid, &g);
	if (r != KPNP_OK) {
		return r;
	}
	krepl_pump(&g_r, ROUNDS);
	return g_r.cev[KPNP_CEV_GAME_BYTES] == units + 1u ? KPNP_OK : KPNP_E_STATE;
}

/* 8.5: a baseline declared mid-level, which reaches the client after READY. */
static kpnp_result baseline(void)
{
	static gs_entity zero; /* all zero */
	size_t baselines = g_r.cev[KPNP_CEV_BASELINE];
	kpnp_result r = kpnp_server_baseline(g_r.s.s, kpnp_entity_of(BASELINE_ENTITY), kpnp_class_id_of(KC_ENTITY + 1u),
		&zero);

	if (r != KPNP_OK) {
		return r;
	}
	krepl_pump(&g_r, ROUNDS);
	return g_r.cev[KPNP_CEV_BASELINE] == baselines + 1u ? KPNP_OK : KPNP_E_STATE;
}

static kpnp_result next_level(void)
{
	return krepl_level(&g_r, 0u);
}

/* 5.6: the client leaves; both sides give their closed event. */
static kpnp_result leave(void)
{
	kpnp_result r = kpnp_client_close(g_r.c.c, kpnp_close_reason_of(KPNP_CLOSE_FINISHED), "bye");

	if (r != KPNP_OK) {
		return r;
	}
	krepl_pump(&g_r, 10u * ROUNDS);
	return g_r.cev[KPNP_CEV_CLOSED] == 1u && g_r.sev[KPNP_SEV_CLOSED] == 1u ? KPNP_OK : KPNP_E_STATE;
}

/* The life after the pair is open, step by step. The calls of each step name KPNP_E_NOMEM in kpnp.h, but the read's
   (kpnp_client_snapshot_read), the unit's (kpnp_server_game_bytes) and the close's (kpnp_client_close). A failure met
   inside a pump, where no call returns it, ends the connection for a fault of one side's own or leaves every step's
   effect to come. */
static void life(void)
{
	(void)(step(tick_snapshot, true) && step(read_latest, false) && step(event, true) && step(unit, false) &&
	       step(baseline, true) && step(tick_snapshot, true) && step(read_latest, false) && step(next_level, true) &&
	       step(tick_snapshot, true) && step(read_latest, false) && step(leave, false));
}

/* ---- the sweep ---- */

/* kpnp.h, kpnp_server_datagram: the first datagram of a pending connection met the failure, so the connection
   stayed pending; a later datagram (the client's HELLO sent again) is taken and both sides connect. */
static kpnp_result pending_goes_on(void)
{
	krepl_pump(&g_r, 100u * ROUNDS);
	return g_r.sev[KPNP_SEV_CONNECTED] == 1u && g_r.cev[KPNP_CEV_CONNECTED] == 1u ? KPNP_E_NOMEM : KPNP_E_STATE;
}

/* One run on the sweep's allocator: KPNP_OK when the whole life was taken; KPNP_E_NOMEM when a call met the failure
   and was then taken; KPNP_E_CLOSED when the connection closed for a fault of one side's own (the life stops
   there); else the first result the life did not expect. */
static kpnp_result scenario(void *ctx, const kpnp_allocator *a, const kpnp_random *rnd)
{
	krepl_alloc al = {a, alloc_clean, ctx};
	kpnp_result r;

	(void)rnd; /* the server harness's own seeded port */
	g_failed = false;
	g_misused = false;
	g_why = KPNP_OK;
	r = krepl_open_alloc(&g_r, SEED, 0u, 0u, &al);
	if (r == KPNP_E_STATE && g_r.sev[KPNP_SEV_CONNECTED] == 0u) {
		r = pending_goes_on();
	} else if (r == KPNP_OK) {
		life();
		r = g_why;
	}
	if (r != KPNP_OK && closed_for_fault()) {
		r = KPNP_E_CLOSED;
	} else if (r == KPNP_OK && g_failed) {
		r = KPNP_E_NOMEM;
	}
	if (g_misused) {
		r = KPNP_E_STATE; /* KPNP_E_NOMEM where kpnp.h does not name it, or twice */
	}
	if (!krepl_close(&g_r)) {
		r = KPNP_E_STATE; /* something left allocated: the sweep reports it too */
	}
	return r;
}

static bool expect(void *ctx, size_t failed_call, kpnp_result result)
{
	(void)ctx;
	/* with a failure: KPNP_OK too, when the library took its memory another way and every step's effect came */
	return failed_call == 0u ? result == KPNP_OK
	                         : (result == KPNP_OK || result == KPNP_E_NOMEM || result == KPNP_E_CLOSED);
}

/* kpnp.h Failure: every allocation of either endpoint over the life fails in turn: each is KPNP_E_NOMEM
   at a call whose text names it, which then succeeds, or the connection closes for a fault of one side's own, or
   the life goes on with every step's effect seen; nothing is left allocated or misused. */
static void sweep_alloc_repl_life(void)
{
	kpnp_test_sweep_case k;
	kpnp_test_sweep_result res;

	memset(&k, 0, sizeof k);
	k.run = scenario;
	k.expect = expect;
	k.ctx = &g_sweep;
	k.seed = SEED;
	k.limit = 400u;
	kpnp_test_sweep_alloc(&g_sweep, &k, &res);
	TEST_CHECK(res.check.failed == 0u && res.injected == res.calls_to_finish && res.calls_to_finish >= 10u);
	TEST_MSG("%s (runs %u, calls %u)", res.check.first, (unsigned)res.runs, (unsigned)res.calls_to_finish);
	printf("repl life: %u allocations swept, %u runs\n", (unsigned)res.calls_to_finish, (unsigned)res.runs);
}

/* ---- by phase ---- */

/* The allocate calls fn makes. */
static size_t calls_of(step_fn fn, kpnp_result *r)
{
	size_t before = g_count.calls;

	*r = fn();
	return g_count.calls - before;
}

static kpnp_result tick_only(void)
{
	return krepl_tick(&g_r);
}

static kpnp_result snapshot_only(void)
{
	return krepl_snapshot(&g_r);
}

/* The level begun with its tables and classes (which may take memory), then sent to the connection. */
static kpnp_result level_sent(void)
{
	return kpnp_server_level(g_r.s.s, g_r.cid, kpnp_entity_of(kc_player_entity(0u)));
}

/* On a running level kpnp_server_snapshot, kpnp_client_snapshot_read, a tick after the level's first and the
   second kpnp_server_level (the next level, sent to the connection once begun) take nothing from the allocator. */
static void k2_running_level_takes_nothing(void)
{
	krepl_alloc al = {&g_count.port, alloc_clean, &g_count};
	kpnp_result r = KPNP_OK;
	size_t n;

	kpnp_test_alloc_init(&g_count, 0u, 0u);
	TEST_ASSERT(krepl_open_alloc(&g_r, SEED, 0u, 0u, &al) == KPNP_OK);
	TEST_ASSERT(tick_snapshot() == KPNP_OK); /* the level's first tick and snapshot */
	n = calls_of(tick_only, &r);
	TEST_CHECK_(r == KPNP_OK && n == 0u, "a later tick: %s, %u allocations", kpnp_result_name(r), (unsigned)n);
	n = calls_of(snapshot_only, &r);
	TEST_CHECK_(r == KPNP_OK && n == 0u, "a snapshot: %s, %u allocations", kpnp_result_name(r), (unsigned)n);
	krepl_pump(&g_r, ROUNDS);
	n = calls_of(read_latest, &r);
	TEST_CHECK_(r == KPNP_OK && n == 0u, "a read: %s, %u allocations", kpnp_result_name(r), (unsigned)n);
	TEST_CHECK(event() == KPNP_OK);
	TEST_ASSERT(kc_server_level(krepl_profile(), g_r.s.s) == KPNP_OK);
	n = calls_of(level_sent, &r);
	TEST_CHECK_(r == KPNP_OK && n == 0u, "the next level sent: %s, %u allocations", kpnp_result_name(r),
		(unsigned)n);
	TEST_CHECK(krepl_close(&g_r));
	(void)kpnp_test_alloc_drain(&g_count);
}

TEST_LIST = {
	{"sweep_alloc_repl_life", sweep_alloc_repl_life},
	{"k2_running_level_takes_nothing", k2_running_level_takes_nothing},
	{NULL, NULL}
};
