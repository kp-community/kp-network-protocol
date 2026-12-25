/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.server_acked: the snapshot a client had acknowledged when it sent a command (10, 8.3), as the server's
   KPNP_SEV_INPUT event gives it (acked, acked_tick, acked_known), on a real server with a client played by hand
   (server_harness.h), white-box where the tick store is read: the snapshot named by the INPUT a command was first
   taken from, with the tick it was made at; none named (no snapshot held yet); a command first given from a later
   INPUT when the datagram that carried it first was lost, and one repeated and given once; an INPUT that arrives
   after a newer one; a level change; a snapshot beyond the client's history and one the store gave up at its
   budget, still named but not known; a command that waited in the session for room and was given after the
   snapshot it names was dropped; a caller built with the first size of the event, or a size between, given only
   the members within it; and every other kind with the three at zero. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_bytes.h"
#include "conn/kpnp_session_snap_tx.h"
#include "endpoint/kpnp_server_impl.h"
#include "codec/kpnp_control.h"
#include "kpnp/codec/control.h"
#include "kpnp/codec/frame.h"
#include "kpnp/codec/header.h"
#include "kpnp_test_dgram.h"
#include "server_harness.h"
#include "sm/kpnp_tickstore.h"

static sh g;
static sh_client g_a;
static size_t g_tick_budget; /* the server's tick_store_budget (0: the default) */
static uint32_t g_history;   /* the "history" the client's HELLO states (0: the default) */
static bool g_backlog;       /* the server holds datagrams back while a command waits: an acknowledgement may be
                                discarded */

#define PLY_CLASS 1u
#define IN_CLASS 2u
#define ENT_CLASS 3u
#define WORLD 8u
#define SERIAL 1u

typedef struct ent_row {
	uint32_t frame;
} ent_row;

/* ---- the server, its level and its connection ---- */

static kpnp_field_desc g_fd;
static kpnp_field_bind g_fb;

/* The classes of the level: a player and an input of no fields, and an entity of one. */
static kpnp_result classes(void)
{
	kpnp_class_desc c[3];

	memset(&g_fd, 0, sizeof g_fd);
	memset(&g_fb, 0, sizeof g_fb);
	g_fd.size = (uint32_t)sizeof g_fd;
	g_fd.bind = &g_fb;
	g_fb.size = (uint32_t)sizeof g_fb;
	g_fb.ctype = KPNP_CT_U32;
	g_fb.name = "frame";
	g_fb.offset = offsetof(ent_row, frame);
	g_fb.count = 1u;
	memset(c, 0, sizeof c);
	c[0].size = c[1].size = c[2].size = (uint32_t)sizeof c[0];
	c[0].id = kpnp_class_id_of(PLY_CLASS);
	c[0].kind = KPNP_KIND_PLAYER;
	c[0].name = "kp.player";
	c[1].id = kpnp_class_id_of(IN_CLASS);
	c[1].kind = KPNP_KIND_INPUT;
	c[1].name = "kp.input";
	c[2].id = kpnp_class_id_of(ENT_CLASS);
	c[2].kind = KPNP_KIND_ENTITY;
	c[2].name = "kp.entity";
	c[2].row_size = sizeof(ent_row);
	c[2].fields = &g_fd;
	c[2].field_count = 1u;
	return kpnp_server_classes(g.s, c, 3u);
}

static kpnp_result hello(void)
{
	uint8_t body[128];
	size_t len = 0u;
	kpnp_hello m;

	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	m.offered_count = 1u;
	m.offered[0] = kpnp_proto_ver_of(1u);
	m.present = kpnp_pid_bit(KPNP_PID_MTU) | kpnp_pid_bit(KPNP_PID_RATE);
	m.mtu = 1200u;
	m.rate = kpnp_rate_of(1000000u);
	m.present |= g_history != 0u ? kpnp_pid_bit(KPNP_PID_HISTORY) : 0u;
	m.history = g_history;
	if (kpnp_hello_write(&m, KPNP_FROM_CLIENT, kpnp_mspan_of(body, sizeof body), &len) != KPNP_OK) {
		return KPNP_E_INVALID;
	}
	return sh_dgram(&g, &g_a.addr, sh_stream_dg(&g_a, KPNP_MSG_HELLO, body, len));
}

static kpnp_srv_slot *slot(void)
{
	return kpnp_srv_lookup(g.s, g_a.cid);
}

/* Polls every datagram the server has for the client and acknowledges them all. */
static void pump(void)
{
	sh_out o;
	kpnp_dg d;
	uint16_t top = 0u;
	size_t n = 0u;

	while (n < 32u && sh_poll(&g, g_a.cid, &o) == KPNP_OK) {
		kpnp_header h;
		size_t len = 0u;

		memset(&h, 0, sizeof h);
		h.size = (uint32_t)sizeof h;
		TEST_ASSERT(kpnp_header_decode(kpnp_span_of(o.b, o.n), false, &h, &len) == KPNP_OK);
		top = h.seq.v;
		n++;
	}
	if (n == 0u) {
		return;
	}
	kpnp_dg_start(&d, g_a.cid.v, g_a.seq++);
	kpnp_dg_acking(&d, top, n >= 2u ? (uint32_t)((UINT64_C(1) << (n - 1u)) - 1u) : 0u, 0u);
	{
		kpnp_result rr = sh_dgram(&g, &g_a.addr, kpnp_dg_span(&d));

		TEST_CHECK_(rr == KPNP_OK || (g_backlog && rr == KPNP_DISCARDED), "acknowledgement result %d", (int)rr);
	}
	sh_at(&g, 10000u);
}

/* The world: entities 1 to count present, each at frame f, all visible. */
static ent_row g_row[WORLD];
static kpnp_class_id g_cls[WORLD];
static kpnp_entity g_vis[WORLD];
static size_t g_vis_n;

static void world(size_t count, uint32_t f)
{
	size_t e;

	memset(g_row, 0, sizeof g_row);
	memset(g_cls, 0, sizeof g_cls);
	g_vis_n = 0u;
	for (e = 1u; e <= count && e < WORLD; e++) {
		g_cls[e] = kpnp_class_id_of(ENT_CLASS);
		g_row[e].frame = f + (uint32_t)e;
		g_vis[g_vis_n++] = kpnp_entity_of((uint32_t)e);
	}
}

static kpnp_result tick(uint64_t t)
{
	kpnp_rows w;

	memset(&w, 0, sizeof w);
	w.size = (uint32_t)sizeof w;
	w.base = g_row;
	w.stride = sizeof g_row[0];
	w.class_of = g_cls;
	w.count = WORLD;
	return kpnp_server_tick(g.s, kpnp_tick_of(t), &w);
}

static kpnp_result snap(void)
{
	kpnp_view v;

	memset(&v, 0, sizeof v);
	v.size = (uint32_t)sizeof v;
	v.player_class = kpnp_class_id_of(PLY_CLASS);
	v.vis = kpnp_span_of(NULL, 0u);
	v.visible = g_vis;
	v.visible_count = g_vis_n;
	return kpnp_server_snapshot(g.s, g_a.cid, &v);
}

/* The number of the newest snapshot made for the connection (numbers run on across levels). */
static uint64_t made(void)
{
	kpnp_session_snap_counts n;

	kpnp_session_snap_tx_counts(slot()->conn.sess, &n);
	return n.made;
}

/* A snapshot of the world at tick t made and sent; its number. */
static uint64_t snapshot_at(uint64_t t)
{
	TEST_ASSERT(tick(t) == KPNP_OK);
	TEST_ASSERT(snap() == KPNP_OK);
	pump();
	return made();
}

/* The server with one connection whose client entered level 1, CONNECTED and ENTER taken: every member of those
   events past the first size is zero though the event held other values before. */
static void playing(void)
{
	uint8_t serial = SERIAL;

	sh_config(&g, 1u);
	g.cfg.tick_store_budget = g_tick_budget;
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(classes() == KPNP_OK);
	TEST_ASSERT(sh_accept(&g, &g_a, 1u, 1000u) == KPNP_OK);
	TEST_ASSERT(hello() == KPNP_OK);
	g.ev.acked = kpnp_snap_num_of(99u);
	g.ev.acked_tick = kpnp_tick_of(99u);
	g.ev.acked_known = 99u;
	TEST_ASSERT(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_CONNECTED);
	TEST_CHECK(g.ev.acked.v == 0u && g.ev.acked_tick.v == 0u && g.ev.acked_known == 0u && g.ev.pad_end == 0u);
	TEST_ASSERT(kpnp_server_level(g.s, g_a.cid, kpnp_entity_of(1u)) == KPNP_OK);
	pump();
	TEST_ASSERT(sh_send(&g, &g_a, KPNP_MSG_ENTER, &serial, 1u) == KPNP_OK);
	g.ev.acked_known = 99u;
	TEST_ASSERT(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_ENTER);
	TEST_CHECK(g.ev.acked.v == 0u && g.ev.acked_tick.v == 0u && g.ev.acked_known == 0u);
	world(3u, 10u);
}

/* ---- the client's INPUT ---- */

static void put_varint(uint8_t *b, size_t *n, uint64_t x)
{
	while (x >= 0x80u) {
		b[(*n)++] = (uint8_t)(0x80u | (x & 0x7Fu));
		x >>= 7;
	}
	b[(*n)++] = (uint8_t)x;
}

/* An INPUT of level serial naming snapshot snap, whose newest command is newest and which carries the count
   before it, in the datagram numbered seq. The input class has no fields, so a command is one byte. */
static kpnp_result input_at(uint16_t seq, uint64_t serial, uint64_t snap_no, uint64_t newest, uint64_t count)
{
	uint8_t b[64];
	kpnp_dg d;
	size_t n = 0u;
	uint64_t i;

	put_varint(b, &n, serial);
	put_varint(b, &n, snap_no);
	put_varint(b, &n, newest);
	put_varint(b, &n, count);
	for (i = 0u; i < count; i++) {
		b[n++] = 0u;
	}
	kpnp_dg_start(&d, g_a.cid.v, seq);
	kpnp_dg_msg(&d, KPNP_MSG_INPUT, b, n);
	return sh_dgram(&g, &g_a.addr, kpnp_dg_span(&d));
}

static kpnp_result input(uint64_t snap_no, uint64_t newest, uint64_t count)
{
	return input_at(g_a.seq++, SERIAL, snap_no, newest, count);
}

#define GOT 100u

/* The INPUT events taken, in order. */
typedef struct got {
	uint64_t cmd[GOT];
	uint64_t acked[GOT];
	uint64_t tick[GOT];
	uint32_t known[GOT];
	size_t n;
	size_t other; /* the events of another kind */
} got;

static void take(got *o)
{
	memset(o, 0, sizeof *o);
	while (sh_next(&g) == KPNP_OK) {
		if (g.ev.kind != KPNP_SEV_INPUT || o->n >= GOT) {
			o->other++;
			continue;
		}
		o->cmd[o->n] = g.ev.u.input.cmd.v;
		o->acked[o->n] = g.ev.acked.v;
		o->tick[o->n] = g.ev.acked_tick.v;
		o->known[o->n] = g.ev.acked_known;
		o->n++;
	}
}

/* Event i is command cmd naming snapshot snap_no, known as given and made at tick t when known. */
static void expect(const got *o, size_t i, uint64_t cmd, uint64_t snap_no, uint32_t known, uint64_t t)
{
	if (i >= o->n) {
		TEST_CHECK_(false, "event %u: only %u taken", (unsigned)i, (unsigned)o->n);
		return;
	}
	TEST_CHECK_(o->cmd[i] == cmd && o->acked[i] == snap_no && o->known[i] == known && o->tick[i] == t,
		"event %u: cmd %llu acked %llu known %u tick %llu; want cmd %llu acked %llu known %u tick %llu", (unsigned)i,
		(unsigned long long)o->cmd[i], (unsigned long long)o->acked[i], (unsigned)o->known[i],
		(unsigned long long)o->tick[i], (unsigned long long)cmd, (unsigned long long)snap_no, (unsigned)known,
		(unsigned long long)t);
}

static void finish(void)
{
	TEST_CHECK(sh_destroy(&g));
	g_tick_budget = 0u;
	g_history = 0u;
	g_backlog = false;
}

/* ---- the cases ---- */

/* 10, 8.3: a command is given with the snapshot its INPUT named, and the tick that snapshot was made at. */
static void command_names_the_snapshot_held(void)
{
	got o;
	uint64_t n1;
	uint64_t n2;

	playing();
	n1 = snapshot_at(5u);
	TEST_CHECK(input(n1, 1u, 1u) == KPNP_OK);
	take(&o);
	TEST_CHECK(o.n == 1u && o.other == 0u);
	expect(&o, 0u, 1u, n1, 1u, 5u);
	n2 = snapshot_at(9u);
	TEST_CHECK(n2 == n1 + 1u);
	TEST_CHECK(input(n2, 2u, 2u) == KPNP_OK);
	take(&o);
	TEST_CHECK(o.n == 1u);
	expect(&o, 0u, 2u, n2, 1u, 9u);
	finish();
}

/* 8.3, 10: an INPUT that names no snapshot (none held yet, or snapshots asked for with no base) gives 0, 0, 0. */
static void no_snapshot_named(void)
{
	got o;
	uint64_t n1;

	playing();
	TEST_CHECK(input(0u, 1u, 1u) == KPNP_OK);
	take(&o);
	TEST_CHECK(o.n == 1u);
	expect(&o, 0u, 1u, 0u, 0u, 0u);
	n1 = snapshot_at(4u);
	TEST_CHECK(n1 == 1u);
	TEST_CHECK(input(0u, 2u, 1u) == KPNP_OK); /* a snapshot made, none held complete by the client */
	take(&o);
	TEST_CHECK(o.n == 1u);
	expect(&o, 0u, 2u, 0u, 0u, 0u);
	finish();
}

/* REQ-INPUT-019: a command that a client repeats is taken from the first INPUT that arrives with it. The INPUT
   with the command first is lost, so the command comes from the next, and carries that INPUT's snapshot; one that
   arrived is given once, with the snapshot of the INPUT it came in first. */
static void command_is_taken_from_the_first_input_that_arrives(void)
{
	got o;
	uint64_t n1;
	uint64_t n2;
	uint64_t n3;

	playing();
	n1 = snapshot_at(5u);
	TEST_CHECK(input(n1, 1u, 1u) == KPNP_OK);
	take(&o);
	expect(&o, 0u, 1u, n1, 1u, 5u);
	n2 = snapshot_at(7u);
	g_a.seq++; /* the INPUT with command 2 naming n2 is lost */
	n3 = snapshot_at(9u);
	TEST_CHECK(input(n3, 3u, 3u) == KPNP_OK); /* repeats commands 1 and 2, creates 3 */
	take(&o);
	TEST_CHECK(o.n == 2u);
	expect(&o, 0u, 2u, n3, 1u, 9u);
	expect(&o, 1u, 3u, n3, 1u, 9u);
	TEST_CHECK(n2 + 1u == n3);
	TEST_CHECK(input(n3, 4u, 3u) == KPNP_OK); /* repeats 2 and 3, creates 4 */
	take(&o);
	TEST_CHECK(o.n == 1u);
	expect(&o, 0u, 4u, n3, 1u, 9u);
	finish();
}

/* REQ-INPUT-019: a command repeated in a later INPUT keeps the snapshot of the INPUT it was first taken from; the
   later INPUT's own commands get its snapshot. */
static void repeated_command_is_given_once(void)
{
	got o;
	uint64_t n1;
	uint64_t n2;

	playing();
	n1 = snapshot_at(5u);
	TEST_CHECK(input(n1, 1u, 1u) == KPNP_OK);
	n2 = snapshot_at(8u);
	TEST_CHECK(input(n2, 2u, 2u) == KPNP_OK); /* repeats command 1 */
	take(&o);
	TEST_CHECK(o.n == 2u);
	expect(&o, 0u, 1u, n1, 1u, 5u);
	expect(&o, 1u, 2u, n2, 1u, 8u);
	finish();
}

/* 8.3: an INPUT that arrives behind a newer one (a later datagram came first) gives no command twice; a command
   only it carries is given with its own snapshot, known while the store keeps that snapshot. */
static void older_input_after_a_newer_one(void)
{
	got o;
	uint64_t n1;
	uint64_t n2;
	uint16_t first;
	uint16_t second;

	playing();
	n1 = snapshot_at(5u);
	n2 = snapshot_at(8u);
	first = g_a.seq++;
	second = g_a.seq++;
	TEST_CHECK(input_at(second, SERIAL, n2, 2u, 2u) == KPNP_OK);
	take(&o);
	TEST_CHECK(o.n == 2u);
	expect(&o, 0u, 1u, n2, 1u, 8u);
	expect(&o, 1u, 2u, n2, 1u, 8u);
	TEST_CHECK(input_at(first, SERIAL, n1, 3u, 3u) == KPNP_OK); /* the datagram that came late: command 3 is new */
	take(&o);
	TEST_CHECK(o.n == 1u);
	expect(&o, 0u, 3u, n1, 1u, 5u);
	TEST_CHECK(input(n2, 4u, 2u) == KPNP_OK);
	take(&o);
	TEST_CHECK(o.n == 1u);
	expect(&o, 0u, 4u, n2, 1u, 8u);
	finish();
}

/* 7.1, 10: after a level change the store is the new level's. A command of the new level naming a snapshot of the
   new level is known; one naming a snapshot of the level before, which an INPUT of the new level may not, is not. */
static void level_change(void)
{
	got o;
	uint64_t n1;
	uint64_t n2;
	uint8_t serial = SERIAL + 1u;

	playing();
	n1 = snapshot_at(5u);
	TEST_CHECK(input(n1, 1u, 1u) == KPNP_OK);
	take(&o);
	expect(&o, 0u, 1u, n1, 1u, 5u);
	TEST_ASSERT(sh_level(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(classes() == KPNP_OK);
	TEST_ASSERT(kpnp_server_level(g.s, g_a.cid, kpnp_entity_of(1u)) == KPNP_OK);
	pump();
	TEST_ASSERT(sh_send(&g, &g_a, KPNP_MSG_ENTER, &serial, 1u) == KPNP_OK);
	take(&o);
	TEST_CHECK(o.n == 0u && o.other >= 1u);
	n2 = snapshot_at(1u);
	TEST_CHECK(n2 == n1 + 1u);
	TEST_CHECK(input_at(g_a.seq++, serial, n2, 2u, 1u) == KPNP_OK);
	take(&o);
	TEST_CHECK(o.n == 1u);
	expect(&o, 0u, 2u, n2, 1u, 1u);
	TEST_CHECK(input_at(g_a.seq++, serial, n1, 3u, 1u) == KPNP_OK);
	take(&o);
	TEST_CHECK(o.n == 1u);
	expect(&o, 0u, 3u, n1, 0u, 0u);
	finish();
}

/* 8.3: the snapshots a client keeps are those of its history; a snapshot beyond it is named, not known. */
static void snapshot_beyond_the_history(void)
{
	got o;
	uint64_t n1;
	uint64_t t;
	uint64_t last = 0u;

	g_history = KPNP_HISTORY_MIN;
	playing();
	n1 = snapshot_at(1u);
	TEST_CHECK(input(n1, 1u, 1u) == KPNP_OK);
	take(&o);
	expect(&o, 0u, 1u, n1, 1u, 1u);
	for (t = 2u; t <= 2u * KPNP_HISTORY_MIN + 4u; t++) {
		world(3u, (uint32_t)(t * 100u));
		last = snapshot_at(t);
	}
	TEST_CHECK(input(n1, 2u, 1u) == KPNP_OK);
	take(&o);
	TEST_CHECK(o.n == 1u);
	expect(&o, 0u, 2u, n1, 0u, 0u);
	TEST_CHECK(input(last, 3u, 1u) == KPNP_OK);
	take(&o);
	TEST_CHECK(o.n == 1u && o.known[0] == 1u && o.acked[0] == last);
	finish();
}

/* One run of the memory case at tick_store_budget budget: the client names its first snapshot, which the next
   makes its base, and snapshots go on with none acknowledged while every entity changes, until the store gives the
   first up (the client's history of 1024 ticks is far from reached); a command then still names it. KPNP_OK when
   the run reached that; another result when the budget is too small to run or too large to reach it. */
static kpnp_result evict_at(size_t budget)
{
	got o;
	uint64_t n1;
	uint64_t t;
	kpnp_tickstore *ts;
	kpnp_tickstore_snap k;
	bool evicted = false;

	g_tick_budget = budget;
	g_history = KPNP_HISTORY_MAX;
	playing();
	world(WORLD - 1u, 100u);
	if (tick(1u) != KPNP_OK || snap() != KPNP_OK) {
		finish();
		return KPNP_E_NOMEM;
	}
	pump();
	n1 = made();
	TEST_CHECK(input(n1, 1u, 1u) == KPNP_OK);
	take(&o);
	for (t = 2u; t <= 300u && !evicted; t++) {
		world(WORLD - 1u, (uint32_t)(t * 1000u));
		if (tick(t) != KPNP_OK || snap() != KPNP_OK) {
			finish();
			return KPNP_E_NOMEM;
		}
		pump();
		ts = kpnp_srv_ticks(g.s);
		evicted = ts != NULL && kpnp_tickstore_get(ts, 0u, kpnp_snap_num_of(n1), &k) == KPNP_EMPTY;
	}
	if (evicted) {
		TEST_CHECK(input(n1, 2u, 1u) == KPNP_OK);
		take(&o);
		TEST_CHECK(o.n == 1u);
		expect(&o, 0u, 2u, n1, 0u, 0u);
	}
	finish();
	return evicted ? KPNP_OK : KPNP_E_STATE;
}

/* 8.3, REQ-BASE-001: a snapshot the store gave up at its budget is named by a later command and not known. The
   room a budget gives differs between 32 and 64 bits, so budgets are tried from small to large until one runs to
   the eviction. */
static void snapshot_evicted_at_the_budget(void)
{
	size_t budget;
	bool ran = false;

	for (budget = 16384u; budget <= 1048576u && !ran; budget += budget / 2u) {
		ran = evict_at(budget) == KPNP_OK;
	}
	TEST_CHECK(ran);
}

/* 10: commands that wait in the session for room in the event queue are given later with the snapshot their INPUT
   named, known while the store keeps it and not once it fell beyond the client's history. A second INPUT that
   arrives while the first one's commands fill the queue is taken once the caller has made room. */
static void commands_that_waited_for_room(void)
{
	got o;
	uint64_t n1;
	uint64_t t;
	size_t i;
	size_t known = 0u;
	size_t unknown = 0u;

	g_history = KPNP_HISTORY_MIN;
	g_backlog = true;
	playing();
	n1 = snapshot_at(1u);
	TEST_CHECK(input(n1, 32u, 32u) == KPNP_OK);
	TEST_CHECK(input(n1, 64u, 32u) == KPNP_OK);
	for (t = 2u; t <= 2u * KPNP_HISTORY_MIN + 4u; t++) {
		world(3u, (uint32_t)(t * 100u));
		(void)snapshot_at(t);
	}
	take(&o);
	TEST_CHECK_(o.n == 64u, "%u events", (unsigned)o.n);
	for (i = 0u; i < o.n; i++) {
		TEST_CHECK_(o.cmd[i] == i + 1u && o.acked[i] == n1, "event %u: cmd %llu acked %llu", (unsigned)i,
			(unsigned long long)o.cmd[i], (unsigned long long)o.acked[i]);
		TEST_CHECK_(o.known[i] == 1u ? o.tick[i] == 1u : o.tick[i] == 0u, "event %u: known %u tick %llu", (unsigned)i,
			(unsigned)o.known[i], (unsigned long long)o.tick[i]);
		known += o.known[i] == 1u ? 1u : 0u;
		unknown += o.known[i] == 0u ? 1u : 0u;
	}
	TEST_CHECK_(known >= 1u && unknown >= 1u, "known %u, unknown %u", (unsigned)known, (unsigned)unknown);
	for (i = 1u; i < o.n; i++) {
		TEST_CHECK_(o.known[i - 1u] >= o.known[i], "known again at event %u", (unsigned)i);
	}
	finish();
}

/* A caller of the first size of the event is given none of the new members, and one of a size between them only
   those within it; the library writes no byte past the size the caller set. */
static void older_caller_sizes(void)
{
	struct {
		kpnp_server_event ev;
		uint8_t tail[16];
	} w;
	uint8_t guard[sizeof w.ev + sizeof w.tail];
	uint64_t n1;
	const size_t first = offsetof(kpnp_server_event, acked);
	size_t off;

	playing();
	n1 = snapshot_at(5u);
	memset(guard, 0xA5, sizeof guard);
	TEST_CHECK(input(n1, 3u, 3u) == KPNP_OK);
	memcpy(&w, guard, sizeof w);
	w.ev.size = (uint32_t)first;
	TEST_CHECK(kpnp_server_next_event(g.s, &w.ev) == KPNP_OK);
	TEST_CHECK(w.ev.kind == KPNP_SEV_INPUT && w.ev.u.input.cmd.v == 1u && w.ev.size == first);
	for (off = first; off < sizeof w; off++) {
		TEST_CHECK_(((const uint8_t *)&w)[off] == 0xA5u, "byte %u past the first size changed", (unsigned)off);
	}
	memcpy(&w, guard, sizeof w);
	w.ev.size = (uint32_t)(first + 8u);
	TEST_CHECK(kpnp_server_next_event(g.s, &w.ev) == KPNP_OK);
	TEST_CHECK(w.ev.u.input.cmd.v == 2u && w.ev.acked.v == n1);
	for (off = first + 8u; off < sizeof w; off++) {
		TEST_CHECK_(((const uint8_t *)&w)[off] == 0xA5u, "byte %u past the second size changed", (unsigned)off);
	}
	memcpy(&w, guard, sizeof w);
	w.ev.size = (uint32_t)sizeof w.ev;
	TEST_CHECK(kpnp_server_next_event(g.s, &w.ev) == KPNP_OK);
	TEST_CHECK(w.ev.u.input.cmd.v == 3u && w.ev.acked.v == n1 && w.ev.acked_tick.v == 5u && w.ev.acked_known == 1u);
	for (off = sizeof w.ev; off < sizeof w; off++) {
		TEST_CHECK_(((const uint8_t *)&w)[off] == 0xA5u, "byte %u past the full size changed", (unsigned)off);
	}
	finish();
}

/* The other kinds of event give the three members as zero, whatever the caller's event held before: the client's
   CLOSE is given as CLOSED. */
static void other_kinds_are_zero(void)
{
	size_t seen = 0u;

	playing();
	TEST_CHECK(sh_send_close(&g, &g_a, 0u) == KPNP_OK);
	for (;;) {
		g.ev.acked = kpnp_snap_num_of(99u);
		g.ev.acked_tick = kpnp_tick_of(99u);
		g.ev.acked_known = 99u;
		if (sh_next(&g) != KPNP_OK) {
			break;
		}
		seen++;
		TEST_CHECK_(g.ev.acked.v == 0u && g.ev.acked_tick.v == 0u && g.ev.acked_known == 0u, "kind %u",
			(unsigned)g.ev.kind);
	}
	TEST_CHECK(seen >= 1u);
	finish();
}

TEST_LIST = {
	{"command_names_the_snapshot_held", command_names_the_snapshot_held},
	{"no_snapshot_named", no_snapshot_named},
	{"command_is_taken_from_the_first_input_that_arrives", command_is_taken_from_the_first_input_that_arrives},
	{"repeated_command_is_given_once", repeated_command_is_given_once},
	{"older_input_after_a_newer_one", older_input_after_a_newer_one},
	{"level_change", level_change},
	{"snapshot_beyond_the_history", snapshot_beyond_the_history},
	{"snapshot_evicted_at_the_budget", snapshot_evicted_at_the_budget},
	{"commands_that_waited_for_room", commands_that_waited_for_room},
	{"older_caller_sizes", older_caller_sizes},
	{"other_kinds_are_zero", other_kinds_are_zero},
	{NULL, NULL}
};
