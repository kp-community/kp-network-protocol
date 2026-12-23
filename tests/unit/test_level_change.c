/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.level_change: a level change and a restart on a real server and a real client joined in memory
   (kpnp_test_repl.h), on the classic world. The server's side (11.2): once a connection's LEVEL is queued, the snapshot
   parts, the unreliable events and the unreliable units of the level before still waiting are dropped and counted in
   direct_dropped, a refused or failed call drops nothing, and a reliable event or unit given before the LEVEL goes
   before it. Across levels (11.2, 8.1, 8.3, 4.6): a datagram of the level before that arrives after the LEVEL is
   discarded, the first snapshot of the next level has no base and a higher number, command numbers run on, the first
   INPUT acknowledges nothing, the tick store's history of the client begins again, and the PARAM of the interval goes
   when the tick length changes it. The client's side (7.1): its snapshots of the level before cannot be read, one it
   was still building is counted incomplete, and the events of a record it had not taken are dropped and counted. A
   restart (11.3): reason 6 ends the connection and the client connects again with a new kpnp_client. White-box where a
   count has no public form: the server's slots, tick store and encoder, and the sessions. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "kpnp/codec/control.h"
#include "kpnp/codec/frame.h"
#include "kpnp/codec/header.h"
#include "conn/kpnp_session_input.h"
#include "conn/kpnp_session_snap_rx.h"
#include "conn/kpnp_session_snap_tx.h"
#include "endpoint/kpnp_client_impl.h"
#include "endpoint/kpnp_server_impl.h"
#include "kpnp_test_repl.h"

#define ROUNDS 10u
#define TICK_US UINT64_C(100000) /* the profile's tick */
#define SWEEP_LIMIT 64u
/* The table entries of the lab's level scene (a play world) and their mean length: about twelve datagrams of
   declarations. */
#define BURST_ENTRIES 440u
#define BURST_ENTRY_LEN 24u
/* The rounds of 10 ms a burst of declarations may take to READY on the clean link, and the most a test waits. */
#define BURST_ROUNDS 3u
#define BURST_WAIT 500u

static krepl g_r;
static gs_edict g_rows[KC_MAX_EDICTS];
static kpnp_entity g_ents[KC_MAX_EDICTS];
static kpnp_class_id g_cls[KC_MAX_EDICTS];

/* ---- helpers ---- */

static void open_pair(uint64_t seed)
{
	TEST_ASSERT(krepl_open(&g_r, seed) == KPNP_OK);
}

static void close_pair(void)
{
	TEST_CHECK(krepl_close(&g_r));
}

/* The next tick and the client's snapshot of it, made and queued (not yet given to the client). */
static void tick_snapshot(void)
{
	TEST_ASSERT(krepl_tick(&g_r) == KPNP_OK);
	TEST_ASSERT(krepl_snapshot(&g_r) == KPNP_OK);
}

/* A tick and its snapshot, carried to the client. */
static void tick_carried(void)
{
	tick_snapshot();
	krepl_pump(&g_r, ROUNDS);
}

static kpnp_conn_stats server_stats(void)
{
	kpnp_conn_stats st;

	memset(&st, 0, sizeof st);
	st.size = (uint32_t)sizeof st;
	TEST_CHECK(kpnp_server_conn_stats(g_r.s.s, g_r.cid, &st) == KPNP_OK);
	return st;
}

static kpnp_conn_stats client_stats(void)
{
	kpnp_conn_stats st;

	memset(&st, 0, sizeof st);
	st.size = (uint32_t)sizeof st;
	TEST_CHECK(kpnp_client_conn_stats(g_r.c.c, &st) == KPNP_OK);
	return st;
}

/* The server's encoder's counts, every snapshot; all 0 before it is made. */
static kpnp_snapenc_stats enc_stats(void)
{
	kpnp_snapenc_stats st;

	memset(&st, 0, sizeof st);
	if (g_r.s.s->enc != NULL) {
		kpnp_snapenc_stats_get(g_r.s.s->enc, &st); /* none before the first tick */
	}
	return st;
}

/* The parts the server's encoder has made, every snapshot. */
static uint64_t parts_made(void)
{
	return enc_stats().parts;
}

static const kpnp_srv_slot *server_slot(void)
{
	const kpnp_srv_slot *x = kpnp_srv_find(g_r.s.s, g_r.cid);

	TEST_ASSERT(x != NULL);
	return x;
}

static kpnp_session_snap_counts server_snap_counts(void)
{
	kpnp_session_snap_counts n;

	memset(&n, 0, sizeof n);
	kpnp_session_snap_tx_counts(server_slot()->conn.sess, &n);
	return n;
}

/* How often the client has discarded a message of another level (6.5). */
static uint64_t client_stale(void)
{
	size_t n = 0u;
	const uint64_t *d = kpnp_delivery_diag_counts(g_r.c.c->conn.d, &n);

	TEST_ASSERT(d != NULL && n > KPNP_DIAG_STALE_LEVEL);
	return d[KPNP_DIAG_STALE_LEVEL];
}

/* The server's next level, the profile's, begun and sent to the connection, with nothing carried yet. */
static kpnp_result level_sent(void)
{
	kpnp_result r = kc_server_level(krepl_profile(), g_r.s.s);

	return r == KPNP_OK ? kpnp_server_level(g_r.s.s, g_r.cid, kpnp_entity_of(kc_player_entity(0u))) : r;
}

/* The table entries of a play world of BURST_ENTRIES entries given to the server's current level. */
static kpnp_result burst_entries(void)
{
	uint8_t value[KC_ENTRY_MAX];
	kc_world_config cfg;
	kc_world *w;
	kpnp_table_id t;
	kpnp_table_ix ix;
	size_t len = 0u;
	uint32_t k;
	kpnp_result r = KPNP_OK;

	memset(&cfg, 0, sizeof cfg);
	cfg.seed = 5u;
	cfg.clients = 1u;
	cfg.present = 20u;
	cfg.visible = 20u;
	cfg.edicts = 64u;
	cfg.scene.kind = KC_SCENE_PLAY;
	cfg.scene.entries = BURST_ENTRIES;
	cfg.scene.entry_len = BURST_ENTRY_LEN;
	w = kc_world_create(&cfg);
	if (w == NULL) {
		return KPNP_E_NOMEM;
	}
	for (k = 0u; r == KPNP_OK && kc_scene_entry(w, k, &t, &ix, value, sizeof value, &len); k++) {
		r = kpnp_server_table_set(g_r.s.s, t, ix, kpnp_span_of(value, len));
	}
	kc_world_destroy(w);
	return r == KPNP_OK && k == BURST_ENTRIES ? KPNP_OK : KPNP_E_STATE;
}

/* The server's next level, the profile's with the lab's table entries and a baseline of every entity the world
   holds, begun and sent to the connection, with nothing carried yet. */
static kpnp_result burst_level_sent(void)
{
	const kc_profile *p = krepl_profile();
	kpnp_result r = kpnp_server_level_begin(g_r.s.s, &p->level);
	uint32_t e;

	if (r == KPNP_OK) {
		r = kpnp_server_tables(g_r.s.s, p->table, KC_TABLES);
	}
	if (r == KPNP_OK) {
		r = burst_entries();
	}
	if (r == KPNP_OK) {
		r = kpnp_server_classes(g_r.s.s, p->cls, KC_CLASSES);
	}
	for (e = 1u; r == KPNP_OK && e < g_r.world->cfg.edicts; e++) {
		if (g_r.world->class_of[e].v != 0u) {
			r = kpnp_server_baseline(g_r.s.s, kpnp_entity_of(e), kpnp_class_id_of(KC_ENTITY + 1u),
				&g_r.world->stage[e].s);
		}
	}
	return r == KPNP_OK ? kpnp_server_level(g_r.s.s, g_r.cid, kpnp_entity_of(kc_player_entity(0u))) : r;
}

/* An event of the profile's sound class for the client at the world's tick. */
static kpnp_result send_sound(bool reliable)
{
	gs_sound row;
	kpnp_event_out e;

	memset(&row, 0, sizeof row);
	row.entity = kc_player_entity(0u);
	memset(&e, 0, sizeof e);
	e.size = (uint32_t)sizeof e;
	e.cls = kpnp_class_id_of(KC_SOUND + 1u);
	e.tick = kpnp_tick_of(g_r.world->tick);
	e.row = &row;
	e.reliable = reliable ? 1u : 0u;
	return kpnp_server_send_event(g_r.s.s, g_r.cid, &e);
}

/* The messages of type in run, stream 0 bytes that begin at a message. */
static size_t s0_count(kpnp_span run, uint64_t type)
{
	kpnp_msg_view m;
	size_t used = 0u;
	size_t n = 0u;

	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	while (run.n != 0u && kpnp_frame_stream_next(run, 65536u, &m, &used) == KPNP_OK && used <= run.n) {
		n += m.type.v == type ? 1u : 0u;
		run = kpnp_span_of(run.p + used, run.n - used);
	}
	return n;
}

/* The messages of type in the stream 0 data the held datagram carries, each STREAM frame's data read from its
   start: what went before it was carried, so its data begins at a message. */
static size_t held_s0_count(uint64_t type)
{
	kpnp_header hd;
	kpnp_frame_iter it;
	kpnp_msg_view m;
	size_t len = 0u;
	size_t n = 0u;

	memset(&hd, 0, sizeof hd);
	hd.size = (uint32_t)sizeof hd;
	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	if (!g_r.has_held || kpnp_header_decode(kpnp_span_of(g_r.held.b, g_r.held.n), false, &hd, &len) != KPNP_OK ||
	    kpnp_frame_begin(&it, kpnp_span_of(g_r.held.b + len, g_r.held.n - len)) != KPNP_OK) {
		return 0u;
	}
	while (kpnp_frame_next(&it, &m) == KPNP_OK) {
		kpnp_stream st;

		memset(&st, 0, sizeof st);
		st.size = (uint32_t)sizeof st;
		if (m.type.v == KPNP_MSG_STREAM && kpnp_stream_read(m.body, KPNP_FROM_SERVER, &st) == KPNP_OK &&
		    st.stream.v == 0u) {
			n += s0_count(st.data, type);
		}
	}
	return n;
}

/* A LEGACY unit (not the reconnect message) for the client. */
static kpnp_result send_legacy(bool reliable)
{
	static const uint8_t unit[] = {12u, 'a', 0u};
	kpnp_game_bytes g;

	memset(&g, 0, sizeof g);
	g.size = (uint32_t)sizeof g;
	g.kind = KPNP_GB_LEGACY;
	g.unit = kpnp_span_of(unit, sizeof unit);
	g.reliable = reliable ? 1u : 0u;
	return kpnp_server_game_bytes(g_r.s.s, g_r.cid, &g);
}

/* The client's next command; its number. */
static uint64_t command(void)
{
	gs_usercmd cmd;
	kpnp_cmd_num num = kpnp_cmd_num_of(0u);

	memset(&cmd, 0, sizeof cmd);
	cmd.msec = 10u;
	TEST_CHECK(kpnp_client_command(g_r.c.c, &cmd, g_r.c.now, &num) == KPNP_OK);
	return num.v;
}

/* The server's datagrams given to the client, whose events are left untaken. */
static void carry_to_client(void)
{
	sh_out o;

	while (sh_poll(&g_r.s, g_r.cid, &o) == KPNP_OK) {
		(void)ch_dgram(&g_r.c, kpnp_span_of(o.b, o.n));
	}
}

/* kpnp_client_snapshot_read of snapshot n into room for every entity. */
static kpnp_result read_snapshot(kpnp_snap_num n)
{
	kpnp_rows_out out;
	gs_player player;

	memset(&out, 0, sizeof out);
	out.size = (uint32_t)sizeof out;
	out.player_row = &player;
	out.entities = g_ents;
	out.class_of = g_cls;
	out.rows = g_rows;
	out.row_stride = sizeof g_rows[0];
	out.capacity = KC_MAX_EDICTS;
	return kpnp_client_snapshot_read(g_r.c.c, n, &out);
}

/* ---- the server's side ---- */

/* 11.2, kpnp.h "A level": the parts of a snapshot, an unreliable event and an unreliable LEGACY unit the session
   holds, queued and not yet sent when the next level is sent to the connection, are dropped, counted in
   direct_dropped, and never reach the client; a reliable LEGACY unit held beside them goes on stream 0 and reaches
   the client, never discarded as of another level. */
static void waiting_direct_messages_dropped(void)
{
	uint64_t parts;
	uint64_t dropped;
	size_t snaps;
	size_t units;

	open_pair(3u);
	tick_carried();
	snaps = g_r.cev[KPNP_CEV_SNAPSHOT];
	units = g_r.cev[KPNP_CEV_GAME_BYTES];
	dropped = server_stats().direct_dropped;
	parts = parts_made();
	tick_snapshot();
	parts = parts_made() - parts;
	TEST_CHECK(send_sound(false) == KPNP_OK);
	TEST_CHECK(send_legacy(false) == KPNP_OK);
	TEST_CHECK(send_legacy(true) == KPNP_OK);
	TEST_ASSERT(level_sent() == KPNP_OK);
	TEST_CHECK_(server_stats().direct_dropped == dropped + parts + 2u, "dropped %llu, parts %llu",
		(unsigned long long)(server_stats().direct_dropped - dropped), (unsigned long long)parts);
	krepl_pump(&g_r, ROUNDS);
	TEST_CHECK(g_r.cev[KPNP_CEV_SNAPSHOT] == snaps && g_r.cev[KPNP_CEV_EVENT] == 0u);
	TEST_CHECK_(g_r.cev[KPNP_CEV_GAME_BYTES] == units + 1u, "units %llu",
		(unsigned long long)(g_r.cev[KPNP_CEV_GAME_BYTES] - units));
	TEST_CHECK(g_r.level.v == 2u && client_stale() == 0u);
	close_pair();
}

/* Reliable units on the connection's stream 0 until it has no room for one more; how many went. */
static size_t fill_stream0(void)
{
	static uint8_t unit[1024];
	kpnp_game_bytes g;
	size_t n = 0u;

	memset(unit, 'a', sizeof unit);
	unit[0] = 12u;
	unit[sizeof unit - 1u] = 0u;
	memset(&g, 0, sizeof g);
	g.size = (uint32_t)sizeof g;
	g.kind = KPNP_GB_LEGACY;
	g.unit = kpnp_span_of(unit, sizeof unit);
	g.reliable = 1u;
	while (n < 4096u && kpnp_server_game_bytes(g_r.s.s, g_r.cid, &g) == KPNP_OK) {
		n++;
	}
	return n;
}

/* 11.2, kpnp.h "A level": a call refused for room (KPNP_E_BUFFER) queues no LEVEL and drops nothing: the snapshot
   of the level before still reaches the client; once stream 0 has room the call is taken and drops what waits. */
static void refused_level_drops_nothing(void)
{
	uint64_t dropped;
	size_t snaps;

	open_pair(5u);
	tick_carried();
	tick_snapshot();
	snaps = g_r.cev[KPNP_CEV_SNAPSHOT];
	TEST_CHECK(fill_stream0() > 0u);
	dropped = server_stats().direct_dropped;
	TEST_ASSERT(level_sent() == KPNP_E_BUFFER);
	TEST_CHECK(server_stats().direct_dropped == dropped);
	krepl_pump(&g_r, 4u * ROUNDS);
	TEST_CHECK(g_r.cev[KPNP_CEV_SNAPSHOT] == snaps + 1u);
	TEST_CHECK(g_r.level.v == 1u);
	TEST_ASSERT(kpnp_server_level(g_r.s.s, g_r.cid, kpnp_entity_of(kc_player_entity(0u))) == KPNP_OK);
	krepl_pump(&g_r, ROUNDS);
	TEST_CHECK(g_r.level.v == 2u);
	close_pair();
}

/* 9.1, 11.2: a reliable event given before the next level is sent is not a direct message (nothing more is
   dropped) and goes on stream 0 before the LEVEL, in the same datagram: the client reads it as of the level
   before, in the datagram that ends that level, so it is dropped untaken with the level (kpnp.h "The end of a
   level"), counted in events_dropped; it is never discarded as of another level. */
static void reliable_event_goes_before_the_level(void)
{
	kpnp_conn_stats st;
	uint64_t dropped;
	size_t k;

	open_pair(7u);
	tick_carried();
	g_r.each = true;
	TEST_CHECK(send_sound(true) == KPNP_OK);
	dropped = server_stats().direct_dropped;
	TEST_ASSERT(level_sent() == KPNP_OK);
	TEST_CHECK(server_stats().direct_dropped == dropped);
	krepl_hold_next(&g_r);
	krepl_pump(&g_r, 1u);
	TEST_ASSERT(g_r.has_held);
	TEST_CHECK_(held_s0_count(KPNP_MSG_EVENT) == 1u && held_s0_count(KPNP_MSG_LEVEL) == 1u,
		"the held datagram: %u EVENT, %u LEVEL", (unsigned)held_s0_count(KPNP_MSG_EVENT),
		(unsigned)held_s0_count(KPNP_MSG_LEVEL));
	TEST_CHECK(krepl_release(&g_r) == KPNP_OK);
	for (k = 0u; k < ROUNDS && g_r.level.v != 2u; k++) {
		krepl_pump(&g_r, 1u);
	}
	krepl_pump(&g_r, ROUNDS);
	st = client_stats();
	TEST_CHECK(g_r.level.v == 2u && client_stale() == 0u);
	TEST_CHECK_(g_r.cev[KPNP_CEV_EVENT] == 0u && st.events_dropped == 1u, "events %llu, dropped %llu",
		(unsigned long long)g_r.cev[KPNP_CEV_EVENT], (unsigned long long)st.events_dropped);
	close_pair();
}

/* A failure of the allocator inside the second kpnp_server_level, call by call: a call that fails for memory drops
   nothing and is taken when called again; one that ends the connection leaves nothing allocated. The call takes
   no memory from the allocator today (the level's memory is taken when it begins, or later), so the sweep finds
   no call to fail and checks that it stays so: a call that comes to take memory is then swept as above. */
static bool sweep_one(size_t k, bool *done)
{
	kpnp_test_alloc *a = sh_alloc();
	size_t failed = a->failed;
	uint64_t dropped;
	kpnp_result res;

	open_pair(9u);
	tick_carried();
	tick_snapshot();
	TEST_ASSERT(kc_server_level(krepl_profile(), g_r.s.s) == KPNP_OK);
	dropped = server_stats().direct_dropped;
	a->fail_at = a->calls + k;
	res = kpnp_server_level(g_r.s.s, g_r.cid, kpnp_entity_of(kc_player_entity(0u)));
	a->fail_at = 0u;
	*done = a->failed == failed;
	if (*done) {
		TEST_CHECK(res == KPNP_OK);
	} else if (res == KPNP_E_NOMEM) {
		TEST_CHECK(server_stats().direct_dropped == dropped);
		TEST_CHECK(kpnp_server_level(g_r.s.s, g_r.cid, kpnp_entity_of(kc_player_entity(0u))) == KPNP_OK);
		krepl_pump(&g_r, ROUNDS);
		TEST_CHECK(g_r.level.v == 2u);
	} else {
		TEST_CHECK_(res == KPNP_E_CLOSED, "call %u: %s", (unsigned)k, kpnp_result_name(res));
	}
	return krepl_close(&g_r);
}

static void sweep_alloc_second_level(void)
{
	bool done = false;
	size_t k;

	for (k = 1u; k <= SWEEP_LIMIT && !done; k++) {
		TEST_CHECK_(sweep_one(k, &done), "call %u failed: something left allocated", (unsigned)k);
	}
	TEST_CHECK_(done, "the call did not complete within %u failures", SWEEP_LIMIT);
	TEST_CHECK_(k == 2u, "the call took memory: %u allocations", (unsigned)(k - 2u));
	TEST_MSG("allocations in the call: %u", (unsigned)(k - 2u));
}

/* ---- across levels ---- */

/* 6.4, 11.2: a level change whose declarations go in a burst of datagrams (the lab's level scene: 440 table entries
   and a baseline of every entity held), all given to the client before its engine takes events, reaches READY within
   a few round trips on a clean link. The first datagram's messages fill the client's event ring; the datagrams
   after it are carried beside the messages waiting and acknowledged, so the server sends nothing again. */
static void declaration_burst_within_round_trips(void)
{
	kpnp_conn_stats before;
	kpnp_conn_stats after;
	size_t ready;
	size_t sets;
	size_t k;

	TEST_ASSERT(krepl_open_level_default(&g_r, 29u) == KPNP_OK);
	tick_carried();
	before = server_stats();
	ready = g_r.cev[KPNP_CEV_READY];
	sets = g_r.cev[KPNP_CEV_TABLE_SET];
	TEST_ASSERT(burst_level_sent() == KPNP_OK);
	for (k = 0u; k < BURST_WAIT && g_r.cev[KPNP_CEV_READY] == ready; k++) {
		krepl_pump(&g_r, 1u);
	}
	after = server_stats();
	TEST_CHECK(g_r.cev[KPNP_CEV_READY] == ready + 1u && g_r.cev[KPNP_CEV_TABLE_SET] == sets + BURST_ENTRIES);
	TEST_CHECK_(k <= BURST_ROUNDS, "READY after %u rounds of 10 ms", (unsigned)k);
	/* a burst: more stream bytes than the ring's events take from one datagram, none of them sent again */
	TEST_CHECK(after.stream0_sent - before.stream0_sent > 8u * (uint64_t)KPNP_MTU_MAX);
	TEST_CHECK_(after.stream0_resent == before.stream0_resent, "%u stream bytes sent again",
		(unsigned)(after.stream0_resent - before.stream0_resent));
	close_pair();
}

/* 11.2, REQ-LCHANGE-001: a datagram of the level before held on its way and given after the LEVEL is discarded by
   its serial: no snapshot event, one STALE_LEVEL. */
static void old_level_datagram_discarded(void)
{
	size_t snaps;
	size_t k;

	open_pair(11u);
	tick_carried();
	tick_snapshot();
	krepl_hold_next(&g_r);
	krepl_pump(&g_r, 1u);
	TEST_ASSERT(g_r.has_held && sh_count(&g_r.held, g_r.cid, KPNP_MSG_SNAP) == 1u);
	snaps = g_r.cev[KPNP_CEV_SNAPSHOT];
	TEST_ASSERT(level_sent() == KPNP_OK);
	for (k = 0u; k < ROUNDS && g_r.level.v != 2u; k++) {
		krepl_pump(&g_r, 1u);
	}
	TEST_ASSERT(g_r.level.v == 2u);
	TEST_CHECK(krepl_release(&g_r) == KPNP_OK);
	TEST_CHECK(g_r.cev[KPNP_CEV_SNAPSHOT] == snaps && client_stale() == 1u);
	krepl_pump(&g_r, ROUNDS);
	TEST_CHECK(kpnp_client_enter(g_r.c.c, g_r.level) == KPNP_OK);
	krepl_pump(&g_r, ROUNDS);
	tick_carried();
	TEST_CHECK(g_r.cev[KPNP_CEV_SNAPSHOT] == snaps + 1u);
	close_pair();
}

/* 8.1, 8.3, REQ-BASE-001: the first snapshot of the next level has no base, though the client acknowledged one of
   the level before (and none is counted missing), and its number is above every number of that level. */
static void first_snapshot_no_base_higher_number(void)
{
	kpnp_session_snap_counts before;
	kpnp_snapdec_snap s;
	kpnp_snap_num last;
	size_t i;

	open_pair(13u);
	for (i = 0u; i < 4u; i++) {
		tick_carried();
	}
	last = g_r.snap;
	TEST_ASSERT(kpnp_session_snap_rx_get(g_r.c.c->conn.sess, last, &s) == KPNP_OK && s.base.v != 0u);
	before = server_snap_counts();
	TEST_ASSERT(krepl_level(&g_r, 0u) == KPNP_OK);
	tick_carried();
	TEST_CHECK_(g_r.snap.v > last.v, "snapshot %llu after %llu", (unsigned long long)g_r.snap.v,
		(unsigned long long)last.v);
	TEST_ASSERT(kpnp_session_snap_rx_get(g_r.c.c->conn.sess, g_r.snap, &s) == KPNP_OK);
	TEST_CHECK(s.base.v == 0u);
	TEST_CHECK(server_snap_counts().no_base == before.no_base);
	tick_carried();
	TEST_ASSERT(kpnp_session_snap_rx_get(g_r.c.c->conn.sess, g_r.snap, &s) == KPNP_OK);
	TEST_CHECK(s.base.v > last.v); /* the next one is based on a snapshot of this level */
	close_pair();
}

/* 10, kpnp.h "A level": command numbers run on across levels; the first INPUT of the next level, sent before any
   snapshot of it, acknowledges none (8.3: "snap" 0). */
static void commands_run_on_first_input_acks_nothing(void)
{
	kpnp_snap_num n;
	uint64_t last;

	open_pair(15u);
	tick_carried();
	(void)command();
	last = command();
	krepl_pump(&g_r, ROUNDS);
	TEST_CHECK(kpnp_session_input_acked(server_slot()->conn.sess, &n) && n.v != 0u);
	TEST_ASSERT(krepl_level(&g_r, 0u) == KPNP_OK);
	TEST_CHECK(command() == last + 1u);
	TEST_CHECK(!kpnp_session_input_snap_told(g_r.c.c->conn.sess, &n));
	krepl_pump(&g_r, ROUNDS);
	TEST_CHECK(g_r.sev[KPNP_SEV_INPUT] >= 3u);
	TEST_CHECK(!kpnp_session_input_acked(server_slot()->conn.sess, &n));
	close_pair();
}

/* Whether any of the first n bytes of p is not 0. */
static bool any_set(const uint8_t *p, size_t n)
{
	size_t i;

	for (i = 0u; i < n; i++) {
		if (p[i] != 0u) {
			return true;
		}
	}
	return false;
}

/* 8.3: the tick store's history of the client begins again with the level: the snapshots of the level before are
   gone and the first of the next level is kept. The hold-back states in the client's block, which the snapshots
   of the level before with a base set (an entity sent in them has a run, not 0), are all 0 after the first
   snapshot of the next level, which has no base and so is not counted as made by the rule with no base. */
static void history_and_ages_begin_again(void)
{
	kpnp_tickstore_snap snap;
	kpnp_snap_num old;
	const uint8_t *ages;
	uint64_t unranked;
	size_t client;
	size_t bytes;
	size_t i;

	open_pair(17u);
	tick_carried();
	client = (size_t)(server_slot() - g_r.s.s->slot);
	bytes = kpnp_snapenc_ages_bytes(g_r.s.s->ts_entities);
	TEST_ASSERT(bytes != 0u && bytes <= kpnp_tickstore_client_block_bytes(g_r.s.s->ts));
	ages = (const uint8_t *)kpnp_tickstore_client_block(g_r.s.s->ts, client);
	TEST_ASSERT(ages != NULL);
	for (i = 0u; i < 8u && !any_set(ages, bytes); i++) {
		tick_carried();
	}
	TEST_ASSERT_(any_set(ages, bytes), "no state set after %u ticks", (unsigned)i);
	old = g_r.snap;
	unranked = enc_stats().unranked;
	TEST_ASSERT(krepl_level(&g_r, 0u) == KPNP_OK);
	tick_carried();
	TEST_CHECK(kpnp_tickstore_get(g_r.s.s->ts, client, old, &snap) == KPNP_EMPTY);
	TEST_CHECK(kpnp_tickstore_get(g_r.s.s->ts, client, g_r.snap, &snap) == KPNP_OK && snap.num.v == g_r.snap.v);
	ages = (const uint8_t *)kpnp_tickstore_client_block(g_r.s.s->ts, client);
	TEST_ASSERT(ages != NULL);
	for (i = 0u; i < bytes; i++) {
		TEST_CHECK_(ages[i] == 0u, "age byte %u", (unsigned)i);
	}
	TEST_CHECK(enc_stats().unranked == unranked);
	close_pair();
}

/* REQ-PARAM-004, 4.6: a level of another tick length changes the interval in whole ticks: its PARAM goes before
   the first SNAP of that level. */
static void param_when_the_tick_changes(void)
{
	size_t params;

	open_pair(19u);
	tick_carried();
	TEST_CHECK(g_r.cev[KPNP_CEV_PARAM] == 1u && g_r.param.snap_interval.v == TICK_US);
	params = g_r.cev[KPNP_CEV_PARAM];
	TEST_ASSERT(krepl_level(&g_r, TICK_US / 2u) == KPNP_OK);
	TEST_CHECK(g_r.cev[KPNP_CEV_PARAM] == params); /* the LEVEL alone tells no interval */
	tick_carried();
	TEST_CHECK(g_r.cev[KPNP_CEV_PARAM] == params + 1u);
	TEST_CHECK(g_r.param.has_snap_interval == 1u && g_r.param.snap_interval.v == TICK_US / 2u);
	TEST_CHECK(g_r.cev_at[KPNP_CEV_PARAM] < g_r.cev_at[KPNP_CEV_SNAPSHOT]);
	close_pair();
}

/* REQ-PARAM-004: a level of the same tick length leaves the interval as it was: no PARAM. */
static void no_param_for_the_same_tick(void)
{
	size_t params;

	open_pair(21u);
	tick_carried();
	params = g_r.cev[KPNP_CEV_PARAM];
	TEST_ASSERT(krepl_level(&g_r, 0u) == KPNP_OK);
	tick_carried();
	tick_carried();
	TEST_CHECK(g_r.cev[KPNP_CEV_PARAM] == params);
	close_pair();
}

/* 4.6, kpnp.h kpnp_server_param: an interval the application gave is sent at the call, once: neither the first
   snapshot after it nor the first of a level of the same tick length sends it again. */
static void param_given_not_sent_again(void)
{
	kpnp_param_change p;
	size_t params;

	open_pair(23u);
	memset(&p, 0, sizeof p);
	p.size = (uint32_t)sizeof p;
	p.has_snap_interval = 1u;
	p.snap_interval = kpnp_dur_of(2u * TICK_US);
	TEST_ASSERT(kpnp_server_param(g_r.s.s, g_r.cid, &p) == KPNP_OK);
	tick_carried();
	TEST_CHECK(g_r.cev[KPNP_CEV_PARAM] == 1u && g_r.param.snap_interval.v == 2u * TICK_US);
	params = g_r.cev[KPNP_CEV_PARAM];
	TEST_ASSERT(krepl_level(&g_r, 0u) == KPNP_OK);
	tick_carried();
	TEST_CHECK(g_r.cev[KPNP_CEV_SNAPSHOT] >= 2u);
	TEST_CHECK(g_r.cev[KPNP_CEV_PARAM] == params);
	close_pair();
}

/* 7.1, 11.1: a connection sent a level it has not yet entered is sent the next one: it reads the LEVEL, enters
   that level and is sent its snapshots. */
static void level_sent_before_enter(void)
{
	size_t snaps;

	open_pair(25u);
	tick_carried();
	TEST_ASSERT(level_sent() == KPNP_OK);
	krepl_pump(&g_r, ROUNDS);
	TEST_CHECK(g_r.level.v == 2u && g_r.cev[KPNP_CEV_READY] == 2u);
	snaps = g_r.cev[KPNP_CEV_SNAPSHOT];
	TEST_ASSERT(krepl_level(&g_r, 0u) == KPNP_OK); /* level 3, entered */
	TEST_CHECK(g_r.level.v == 3u && g_r.sev[KPNP_SEV_ENTER] == 2u);
	tick_carried();
	TEST_CHECK(g_r.cev[KPNP_CEV_SNAPSHOT] == snaps + 1u);
	close_pair();
}

/* ---- the client's side ---- */

/* REQ-LEVEL-006, kpnp.h kpnp_client_snapshot_read: at a LEVEL the client drops its snapshots: one of the level
   before that it could read is KPNP_E_STATE once the LEVEL is read. */
static void old_snapshot_not_read(void)
{
	kpnp_snap_num n;

	open_pair(27u);
	tick_carried();
	n = g_r.snap;
	TEST_ASSERT(n.v != 0u && read_snapshot(n) == KPNP_OK);
	TEST_ASSERT(level_sent() == KPNP_OK);
	krepl_pump(&g_r, ROUNDS);
	TEST_ASSERT(g_r.level.v == 2u);
	TEST_CHECK(read_snapshot(n) == KPNP_E_STATE);
	close_pair();
}

/* Ticks until a snapshot of more than one part is made and queued; false when none comes. */
static bool multi_part_snapshot(void)
{
	size_t i;

	for (i = 0u; i < 64u; i++) {
		uint64_t parts = parts_made();

		tick_snapshot();
		if (parts_made() - parts > 1u) {
			return true;
		}
		krepl_pump(&g_r, ROUNDS);
	}
	return false;
}

/* REQ-LEVEL-006, kpnp.h kpnp_client_snapshot_read: a snapshot the client is still building when the LEVEL arrives
   (its first part lost on the way) is dropped and counted in snaps_incomplete. */
static void incomplete_snapshot_counted(void)
{
	uint64_t incomplete;
	size_t snaps;

	TEST_ASSERT(krepl_open_mtu(&g_r, 29u, KPNP_MTU_MIN) == KPNP_OK);
	TEST_ASSERT(multi_part_snapshot());
	snaps = g_r.cev[KPNP_CEV_SNAPSHOT];
	incomplete = client_stats().snaps_incomplete;
	krepl_hold_next(&g_r);
	krepl_pump(&g_r, ROUNDS);
	TEST_ASSERT(g_r.has_held && sh_count(&g_r.held, g_r.cid, KPNP_MSG_SNAP) >= 1u);
	TEST_ASSERT(g_r.cev[KPNP_CEV_SNAPSHOT] == snaps);
	TEST_CHECK(client_stats().snaps_incomplete == incomplete);
	TEST_ASSERT(level_sent() == KPNP_OK);
	krepl_pump(&g_r, ROUNDS);
	TEST_ASSERT(g_r.level.v == 2u);
	TEST_CHECK_(client_stats().snaps_incomplete == incomplete + 1u, "incomplete %llu",
		(unsigned long long)(client_stats().snaps_incomplete - incomplete));
	close_pair();
}

/* A LEVEL read after a snapshot of several parts was built in full counts none incomplete: once its last part is
   read the client is building none. */
static void built_snapshot_not_counted(void)
{
	uint64_t incomplete;
	size_t snaps;
	size_t k;

	TEST_ASSERT(krepl_open_mtu(&g_r, 39u, KPNP_MTU_MIN) == KPNP_OK);
	TEST_ASSERT(multi_part_snapshot());
	snaps = g_r.cev[KPNP_CEV_SNAPSHOT];
	for (k = 0u; k < ROUNDS && g_r.cev[KPNP_CEV_SNAPSHOT] == snaps; k++) {
		krepl_pump(&g_r, 1u);
	}
	TEST_ASSERT(g_r.cev[KPNP_CEV_SNAPSHOT] == snaps + 1u);
	incomplete = client_stats().snaps_incomplete;
	TEST_ASSERT(krepl_level(&g_r, 0u) == KPNP_OK);
	TEST_CHECK_(client_stats().snaps_incomplete == incomplete, "incomplete %llu",
		(unsigned long long)(client_stats().snaps_incomplete - incomplete));
	close_pair();
}

/* A LEVEL read when no snapshot is being built counts none incomplete. */
static void complete_snapshots_not_counted(void)
{
	uint64_t incomplete;

	open_pair(31u);
	tick_carried();
	tick_carried();
	incomplete = client_stats().snaps_incomplete;
	TEST_ASSERT(krepl_level(&g_r, 0u) == KPNP_OK);
	TEST_CHECK(client_stats().snaps_incomplete == incomplete);
	close_pair();
}

/* kpnp.h "The end of a level": an event of a record the client read and had not taken when the LEVEL arrived is
   dropped untaken and counted in events_dropped. */
static void old_record_events_dropped(void)
{
	kpnp_conn_stats st;

	open_pair(33u);
	tick_carried();
	TEST_CHECK(send_sound(true) == KPNP_OK);
	carry_to_client(); /* the EVENT read; its event waits untaken */
	TEST_ASSERT(level_sent() == KPNP_OK);
	carry_to_client();
	krepl_pump(&g_r, ROUNDS);
	st = client_stats();
	TEST_CHECK(g_r.level.v == 2u);
	TEST_CHECK(g_r.cev[KPNP_CEV_EVENT] == 0u && st.events_dropped == 1u);
	close_pair();
}

/* ---- restart ---- */

/* 11.3, 5.6: a server that restarts closes the connection with reason 6: the client's CLOSED gives the reason as
   its peer's (by_peer 1), the old client refuses every call after it, and a new client connects again, is sent
   the level and reads its snapshots. */
static void restart_and_connect_again(void)
{
	kpnp_conn_id old;
	size_t snaps;

	open_pair(35u);
	tick_carried();
	old = g_r.cid;
	TEST_ASSERT(kpnp_server_close(g_r.s.s, g_r.cid, kpnp_close_reason_of(KPNP_CLOSE_RESTART), "restart") ==
	            KPNP_OK);
	krepl_pump(&g_r, 3u * ROUNDS); /* the three CLOSE datagrams, then the server's event */
	TEST_ASSERT(g_r.cev[KPNP_CEV_CLOSED] == 1u);
	TEST_CHECK(g_r.closed.reason.v == KPNP_CLOSE_RESTART);
	TEST_CHECK(g_r.closed.cause == KPNP_CAUSE_PEER && g_r.closed.by_peer == 1u);
	TEST_CHECK(g_r.sev[KPNP_SEV_CLOSED] == 1u);
	TEST_CHECK(kpnp_client_enter(g_r.c.c, kpnp_level_serial_of(1u)) == KPNP_E_CLOSED);
	TEST_CHECK(kpnp_client_console(g_r.c.c, "x") == KPNP_E_CLOSED);
	snaps = g_r.cev[KPNP_CEV_SNAPSHOT];
	TEST_ASSERT(krepl_reconnect(&g_r) == KPNP_OK);
	TEST_CHECK(!kpnp_conn_id_eq(g_r.cid, old) && g_r.level.v == 1u);
	tick_carried();
	TEST_CHECK(g_r.cev[KPNP_CEV_SNAPSHOT] == snaps + 1u);
	close_pair();
}

/* 9.2, 11.3: a LEGACY unit whose first byte is 10 (the reconnect message of protocol 32) closes the connection
   with reason 6, and the client connects again as above. */
static void legacy_reconnect_unit(void)
{
	static const uint8_t ten[] = {10u, 0u};
	kpnp_game_bytes g;
	size_t snaps;

	open_pair(37u);
	tick_carried();
	memset(&g, 0, sizeof g);
	g.size = (uint32_t)sizeof g;
	g.kind = KPNP_GB_LEGACY;
	g.unit = kpnp_span_of(ten, sizeof ten);
	g.reliable = 1u;
	TEST_ASSERT(kpnp_server_game_bytes(g_r.s.s, g_r.cid, &g) == KPNP_OK);
	krepl_pump(&g_r, 3u * ROUNDS);
	TEST_ASSERT(g_r.cev[KPNP_CEV_CLOSED] == 1u);
	TEST_CHECK(g_r.closed.reason.v == KPNP_CLOSE_RESTART && g_r.closed.by_peer == 1u);
	snaps = g_r.cev[KPNP_CEV_SNAPSHOT];
	TEST_ASSERT(krepl_reconnect(&g_r) == KPNP_OK);
	tick_carried();
	TEST_CHECK(g_r.cev[KPNP_CEV_SNAPSHOT] == snaps + 1u);
	close_pair();
}

TEST_LIST = {
	{"waiting_direct_messages_dropped", waiting_direct_messages_dropped},
	{"refused_level_drops_nothing", refused_level_drops_nothing},
	{"reliable_event_goes_before_the_level", reliable_event_goes_before_the_level},
	{"sweep_alloc_second_level", sweep_alloc_second_level},
	{"declaration_burst_within_round_trips", declaration_burst_within_round_trips},
	{"old_level_datagram_discarded", old_level_datagram_discarded},
	{"first_snapshot_no_base_higher_number", first_snapshot_no_base_higher_number},
	{"commands_run_on_first_input_acks_nothing", commands_run_on_first_input_acks_nothing},
	{"history_and_ages_begin_again", history_and_ages_begin_again},
	{"param_when_the_tick_changes", param_when_the_tick_changes},
	{"no_param_for_the_same_tick", no_param_for_the_same_tick},
	{"param_given_not_sent_again", param_given_not_sent_again},
	{"level_sent_before_enter", level_sent_before_enter},
	{"old_snapshot_not_read", old_snapshot_not_read},
	{"incomplete_snapshot_counted", incomplete_snapshot_counted},
	{"built_snapshot_not_counted", built_snapshot_not_counted},
	{"complete_snapshots_not_counted", complete_snapshots_not_counted},
	{"old_record_events_dropped", old_record_events_dropped},
	{"restart_and_connect_again", restart_and_connect_again},
	{"legacy_reconnect_unit", legacy_reconnect_unit},
	{NULL, NULL}
};
