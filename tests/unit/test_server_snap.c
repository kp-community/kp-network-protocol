/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.server_snap: kpnp_server_snapshot and kpnp_server_snapshot_due on a real server with a client played by hand
   (server_harness.h), white-box where a count is read: no snapshot before ENTER or before the level batch is
   acknowledged; the PARAM that tells the interval before the first snapshot and after a level of another tick
   length, and staying queued when the snapshot then fails; stream 0 full; the player row judged; an entity at the
   client's max_entities closing with reason 2; the base from the client's acknowledgement, and none beyond its
   history; an acknowledgement ahead of what was sent; older parts replaced in the direct queue; the interval in
   ticks; a client's "snap_usec" in the middle of a level and the application's interval across levels; an entity
   field at max_entities; the applied command in the head; one part a datagram, and the parts the credit leaves at
   the call's end; a store too small for a snapshot; a base given up at the budget, seen by its own client; an
   unreliable unit accepted before a snapshot going out ahead of its parts, with no fault and no drop; and a chain
   of snapshots applied by the reference model and dumped for the second codec. */

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_bytes.h"
#include "codec/kpnp_control.h"
#include "conn/kpnp_session_snap_tx.h"
#include "endpoint/kpnp_server_impl.h"
#include "kpnp/codec/control.h"
#include "kpnp/codec/frame.h"
#include "kpnp/codec/header.h"
#include "kpnp/codec/payload.h"
#include "kpnp_test_dgram.h"
#include "kpnp_test_refmodel.h"
#include "server_harness.h"

static sh g;
static sh_client g_a;
static uint32_t g_rate = 1000000u;  /* the "rate" the client's HELLO states */
static size_t g_tick_budget;        /* the server's tick_store_budget (0: the default) */

/* ---- the classes ---- */

#define PLY_CLASS 1u
#define IN_CLASS 2u
#define ENT_CLASS 3u
#define FIELDS 2u

typedef struct ply_row {
	uint32_t health;
	float speed;
} ply_row;

typedef struct ent_row {
	uint32_t frame;
	uint32_t owner; /* an entity number (7.3, encoding 5) */
} ent_row;

/* The player's fields, then the entity's. */
static kpnp_field_desc g_fd[2u * FIELDS];
static kpnp_field_bind g_fb[2u * FIELDS];
static bool g_ply_bare; /* the player class has no fields and rows of no bytes */

/* Field i: of form 1 for a float member, else of form 0 and encoding enc. */
static void field(size_t i, const char *name, uint64_t enc, uint32_t ctype, size_t offset)
{
	memset(&g_fd[i], 0, sizeof g_fd[i]);
	memset(&g_fb[i], 0, sizeof g_fb[i]);
	g_fd[i].size = (uint32_t)sizeof g_fd[i];
	g_fd[i].form = ctype == KPNP_CT_F32 ? 1u : 0u;
	g_fd[i].enc = enc;
	g_fd[i].bind = &g_fb[i];
	g_fb[i].size = (uint32_t)sizeof g_fb[i];
	g_fb[i].ctype = ctype;
	g_fb[i].name = name;
	g_fb[i].offset = offset;
	g_fb[i].count = 1u;
}

static kpnp_result classes(void)
{
	kpnp_class_desc c[3];

	field(0u, "health", 0u, KPNP_CT_U32, offsetof(ply_row, health));
	field(1u, "speed", 0u, KPNP_CT_F32, offsetof(ply_row, speed));
	field(2u, "frame", 0u, KPNP_CT_U32, offsetof(ent_row, frame));
	field(3u, "owner", 5u, KPNP_CT_U32, offsetof(ent_row, owner));
	memset(c, 0, sizeof c);
	c[0].size = c[1].size = c[2].size = (uint32_t)sizeof c[0];
	c[0].id = kpnp_class_id_of(PLY_CLASS);
	c[0].kind = KPNP_KIND_PLAYER;
	c[0].name = "kp.player";
	c[0].row_size = sizeof(ply_row);
	c[0].fields = g_fd;
	c[0].field_count = FIELDS;
	if (g_ply_bare) {
		c[0].row_size = 0u;
		c[0].fields = NULL;
		c[0].field_count = 0u;
	}
	c[1].id = kpnp_class_id_of(IN_CLASS);
	c[1].kind = KPNP_KIND_INPUT;
	c[1].name = "kp.input";
	c[2].id = kpnp_class_id_of(ENT_CLASS);
	c[2].kind = KPNP_KIND_ENTITY;
	c[2].name = "kp.entity";
	c[2].row_size = sizeof(ent_row);
	c[2].fields = g_fd + FIELDS;
	c[2].field_count = FIELDS;
	return kpnp_server_classes(g.s, c, 3u);
}

/* ---- the client ---- */

/* What the client's HELLO states beside "offered" (0: the default of 4.5). */
typedef struct lims {
	uint64_t max_entities;
	uint64_t history;
	uint64_t snap_usec;
} lims;

static kpnp_result hello(const lims *l)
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
	m.rate = kpnp_rate_of(g_rate);
	m.present |= l->max_entities != 0u ? kpnp_pid_bit(KPNP_PID_MAX_ENTITIES) : 0u;
	m.max_entities = l->max_entities;
	m.present |= l->history != 0u ? kpnp_pid_bit(KPNP_PID_HISTORY) : 0u;
	m.history = l->history;
	m.present |= l->snap_usec != 0u ? kpnp_pid_bit(KPNP_PID_SNAP_USEC) : 0u;
	m.snap_usec = l->snap_usec;
	if (kpnp_hello_write(&m, KPNP_FROM_CLIENT, kpnp_mspan_of(body, sizeof body), &len) != KPNP_OK) {
		return KPNP_E_INVALID;
	}
	return sh_dgram(&g, &g_a.addr, sh_stream_dg(&g_a, KPNP_MSG_HELLO, body, len));
}

/* The vis_bytes of the level connect_with begins (0 unless a test states one). */
static size_t g_vis_stated;

/* A server with the classes above and one connection whose client stated l, CONNECTED taken. */
static void connect_with(const lims *l)
{
	sh_config(&g, 1u);
	g.cfg.tick_store_budget = g_tick_budget;
	g.level.vis_bytes = g_vis_stated;
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(classes() == KPNP_OK);
	TEST_ASSERT(sh_accept(&g, &g_a, 1u, 1000u) == KPNP_OK);
	TEST_ASSERT(hello(l) == KPNP_OK);
	TEST_ASSERT(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_CONNECTED);
}

static void connect_default(void)
{
	lims l = {0u, 0u, 0u};

	connect_with(&l);
}

static kpnp_srv_slot *slot(void)
{
	return kpnp_srv_lookup(g.s, g_a.cid);
}

static kpnp_session_snap_counts counts(void)
{
	kpnp_session_snap_counts n;

	kpnp_session_snap_tx_counts(slot()->conn.sess, &n);
	return n;
}

/* ---- what the server sends ---- */

#define SNAPS 64u
#define PART_BYTES 1400u

/* The SNAP parts given since the last clear, and stream 0 from offset 0. */
static struct {
	uint8_t b[SNAPS][PART_BYTES];
	size_t n[SNAPS];
	size_t count;
} g_parts;

static sh_s0 g_s0;
static size_t g_snaps_in_dgram_most; /* the most SNAP parts one datagram held */

static void s0_put(kpnp_span stream)
{
	kpnp_reader r;
	uint64_t id;
	uint64_t off;

	kpnp_reader_init(&r, stream);
	id = kpnp_read_varint(&r);
	off = kpnp_read_varint(&r);
	if (kpnp_reader_result(&r) != KPNP_OK || id != 0u || off >= sizeof g_s0.b ||
	    kpnp_reader_left(&r) > sizeof g_s0.b - off) {
		return;
	}
	if (kpnp_reader_left(&r) != 0u) {
		memcpy(g_s0.b + off, stream.p + kpnp_reader_pos(&r), kpnp_reader_left(&r));
	}
	if (off + kpnp_reader_left(&r) > g_s0.n) {
		g_s0.n = (size_t)off + kpnp_reader_left(&r);
	}
}

/* One datagram of the server: its SNAP parts kept, its stream 0 bytes placed; its sequence. */
static uint16_t take_dgram(const sh_out *o)
{
	kpnp_header h;
	kpnp_frame_iter it;
	kpnp_msg_view m;
	size_t len = 0u;
	size_t snaps = 0u;

	memset(&h, 0, sizeof h);
	h.size = (uint32_t)sizeof h;
	TEST_ASSERT(kpnp_header_decode(kpnp_span_of(o->b, o->n), false, &h, &len) == KPNP_OK);
	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	TEST_ASSERT(kpnp_frame_begin(&it, kpnp_span_of(o->b + len, o->n - len)) == KPNP_OK);
	while (kpnp_frame_next(&it, &m) == KPNP_OK) {
		snaps += m.type.v == KPNP_MSG_SNAP ? 1u : 0u;
		if (m.type.v == KPNP_MSG_SNAP && g_parts.count < SNAPS && m.body.n != 0u && m.body.n <= PART_BYTES) {
			memcpy(g_parts.b[g_parts.count], m.body.p, m.body.n);
			g_parts.n[g_parts.count++] = m.body.n;
		} else if (m.type.v == KPNP_MSG_STREAM) {
			s0_put(m.body);
		}
	}
	g_snaps_in_dgram_most = snaps > g_snaps_in_dgram_most ? snaps : g_snaps_in_dgram_most;
	return h.seq.v;
}

/* Polls every datagram the server has for the client and acknowledges them all. */
static void pump(void)
{
	sh_out o;
	kpnp_dg d;
	uint16_t top = 0u;
	size_t n = 0u;

	while (n < 32u && sh_poll(&g, g_a.cid, &o) == KPNP_OK) {
		top = take_dgram(&o);
		n++;
	}
	if (n == 0u) {
		return;
	}
	kpnp_dg_start(&d, g_a.cid.v, g_a.seq++);
	kpnp_dg_acking(&d, top, n >= 2u ? (uint32_t)((UINT64_C(1) << (n - 1u)) - 1u) : 0u, 0u);
	TEST_CHECK(sh_dgram(&g, &g_a.addr, kpnp_dg_span(&d)) == KPNP_OK);
	sh_at(&g, 10000u);
}

/* The PARAM messages on stream 0 so far, and the "snap_usec" of the last. */
static size_t params(uint64_t *snap_usec)
{
	kpnp_frame_iter it;
	kpnp_msg_view m;
	size_t n = 0u;

	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	TEST_ASSERT(kpnp_frame_begin(&it, kpnp_span_of(g_s0.b, g_s0.n)) == KPNP_OK);
	while (kpnp_frame_next(&it, &m) == KPNP_OK) {
		kpnp_param p;

		if (m.type.v != KPNP_MSG_PARAM) {
			continue;
		}
		memset(&p, 0, sizeof p);
		p.size = (uint32_t)sizeof p;
		TEST_CHECK(kpnp_param_read(m.body, KPNP_FROM_SERVER, &p) == KPNP_OK);
		*snap_usec = p.snap_usec;
		n++;
	}
	return n;
}

static kpnp_snap_head head_of(size_t i)
{
	kpnp_body_iter it;
	kpnp_snap_head h;

	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	memset(&h, 0, sizeof h);
	h.size = (uint32_t)sizeof h;
	TEST_CHECK(kpnp_snap_begin(&it, &h, kpnp_span_of(g_parts.b[i], g_parts.n[i]), KPNP_MAX_PARTS_MAX) == KPNP_OK);
	return h;
}

/* The input number of part i, a part 0: the varint that follows its head (8.1). */
static uint64_t part0_input(size_t i)
{
	kpnp_body_iter it;
	kpnp_snap_head h;
	kpnp_reader r;

	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	memset(&h, 0, sizeof h);
	h.size = (uint32_t)sizeof h;
	TEST_ASSERT(kpnp_snap_begin(&it, &h, kpnp_span_of(g_parts.b[i], g_parts.n[i]), KPNP_MAX_PARTS_MAX) == KPNP_OK);
	kpnp_reader_init(&r, it.rest);
	return kpnp_read_varint(&r);
}

/* The head of the last part given. */
static kpnp_snap_head last_head(void)
{
	TEST_ASSERT(g_parts.count != 0u);
	return head_of(g_parts.count - 1u);
}

/* ---- the level, ENTER and INPUT ---- */

/* The level sent to the connection (player entity 1) and every datagram acknowledged. */
static void level_acked(void)
{
	TEST_ASSERT(kpnp_server_level(g.s, g_a.cid, kpnp_entity_of(1u)) == KPNP_OK);
	pump();
}

static void enter(uint8_t serial)
{
	TEST_ASSERT(sh_send(&g, &g_a, KPNP_MSG_ENTER, &serial, 1u) == KPNP_OK);
	(void)sh_drain(&g, 0u);
}

/* A new level of the server (tick tick_len), sent, acknowledged and entered as serial. */
static void next_level(uint64_t tick_len, uint8_t serial)
{
	g.level.tick_len = kpnp_dur_of(tick_len);
	TEST_ASSERT(sh_level(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(classes() == KPNP_OK);
	level_acked();
	enter(serial);
}

/* An INPUT with no command naming snapshot snap, direct in the client's next datagram. */
static kpnp_result input(uint64_t serial, uint64_t snap)
{
	uint8_t b[32];
	kpnp_dg d;
	size_t n = 0u;
	uint64_t v[4];
	size_t i;

	v[0] = serial;
	v[1] = snap;
	v[2] = 0u;
	v[3] = 0u;
	for (i = 0u; i < 4u; i++) {
		uint64_t x = v[i];

		while (x >= 0x80u) {
			b[n++] = (uint8_t)(0x80u | (x & 0x7Fu));
			x >>= 7;
		}
		b[n++] = (uint8_t)x;
	}
	kpnp_dg_start(&d, g_a.cid.v, g_a.seq++);
	kpnp_dg_msg(&d, KPNP_MSG_INPUT, b, n);
	return sh_dgram(&g, &g_a.addr, kpnp_dg_span(&d));
}

/* ---- the world and the view ---- */

#define WORLD 32u
#define VIS_MAX 1024u

static ent_row g_row[WORLD];
static kpnp_class_id g_cls[WORLD];
static ply_row g_ply;
static kpnp_entity g_vis[WORLD];
static size_t g_vis_n;
static uint8_t g_vis_bytes[VIS_MAX];
static size_t g_vis_len;

static void world_clear(void)
{
	memset(g_row, 0, sizeof g_row);
	memset(g_cls, 0, sizeof g_cls);
	memset(&g_ply, 0, sizeof g_ply);
	g_vis_n = 0u;
	g_vis_len = 0u;
}

/* Entity e present with frame f and owner o, and visible. */
static void put(uint32_t e, uint32_t f, uint32_t o)
{
	g_cls[e] = kpnp_class_id_of(ENT_CLASS);
	g_row[e].frame = f;
	g_row[e].owner = o;
}

/* The visible list: every present entity, in rising order. */
static void all_visible(void)
{
	uint32_t e;

	g_vis_n = 0u;
	for (e = 1u; e < WORLD; e++) {
		if (g_cls[e].v != 0u) {
			g_vis[g_vis_n++] = kpnp_entity_of(e);
		}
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
	v.input_applied = kpnp_cmd_num_of(0u);
	v.player_row = &g_ply;
	v.vis = kpnp_span_of(g_vis_bytes, g_vis_len);
	v.visible = g_vis;
	v.visible_count = g_vis_n;
	return kpnp_server_snapshot(g.s, g_a.cid, &v);
}

static bool due(void)
{
	bool d = false;

	TEST_CHECK(kpnp_server_snapshot_due(g.s, g_a.cid, &d) == KPNP_OK);
	return d;
}

/* The text of a CLOSE for the client's limits, before what it names. */
#define SNAP_TEXT_WANT "the snapshot needs more than the client's limits: "

static bool text_is(kpnp_span t, const char *want)
{
	return t.n == strlen(want) && memcmp(t.p, want, t.n) == 0;
}

static uint64_t diag_count(uint32_t diag)
{
	size_t n = 0u;
	const uint64_t *c = kpnp_delivery_diag_counts(slot()->conn.d, &n);

	return c != NULL && diag < n ? c[diag] : 0u;
}

static void reset_out(void)
{
	memset(&g_parts, 0, sizeof g_parts);
	memset(&g_s0, 0, sizeof g_s0);
}

/* A connection with the default limits, the level acknowledged, the world at tick 1 with entities 1 to 3. */
static void playing_default(void)
{
	reset_out();
	world_clear();
	connect_default();
	level_acked();
	enter(1u);
	put(1u, 10u, 0u);
	put(2u, 20u, 1u);
	put(3u, 30u, 0u);
	all_visible();
	TEST_ASSERT(tick(1u) == KPNP_OK);
}

/* playing_default with its tick's result in *r (NULL: asserted). */
static void playing_default_ticked(kpnp_result *r)
{
	kpnp_result t;

	reset_out();
	world_clear();
	connect_default();
	level_acked();
	enter(1u);
	put(1u, 10u, 0u);
	put(2u, 20u, 1u);
	put(3u, 30u, 0u);
	all_visible();
	t = tick(1u);
	if (r != NULL) {
		*r = t;
	} else {
		TEST_ASSERT(t == KPNP_OK);
	}
}

/* ---- the cases ---- */

/* 11.1, REQ-SIGNON-002: no snapshot before the client's ENTER of the level (KPNP_E_STATE, not due), nor before a
   tick of it is stored; after both, one is due and made, and its part goes in a datagram. */
static void no_snap_before_enter(void)
{
	kpnp_conn_stats st;

	reset_out();
	world_clear();
	connect_default();
	TEST_CHECK(snap() == KPNP_E_STATE && !due()); /* no level sent */
	level_acked();
	TEST_CHECK(snap() == KPNP_E_STATE && !due()); /* no tick */
	put(1u, 10u, 0u);
	all_visible();
	TEST_ASSERT(tick(1u) == KPNP_OK);
	TEST_CHECK(snap() == KPNP_E_STATE && !due()); /* no ENTER */
	enter(1u);
	TEST_CHECK(due());
	TEST_CHECK(snap() == KPNP_OK && counts().made == 1u);
	pump();
	TEST_CHECK(g_parts.count == 1u && last_head().number.v == 1u && last_head().level.v == 1u);
	memset(&st, 0, sizeof st);
	st.size = (uint32_t)sizeof st;
	TEST_CHECK(kpnp_server_conn_stats(g.s, g_a.cid, &st) == KPNP_OK && st.snaps_sent == 1u);
	TEST_CHECK(sh_destroy(&g));
}

/* 7.2, REQ-CLASS-015: a client that entered but has not acknowledged the level batch gets no snapshot. */
static void no_snap_before_batch_acknowledged(void)
{
	reset_out();
	world_clear();
	connect_default();
	TEST_ASSERT(kpnp_server_level(g.s, g_a.cid, kpnp_entity_of(1u)) == KPNP_OK);
	enter(1u);
	put(1u, 10u, 0u);
	all_visible();
	TEST_ASSERT(tick(1u) == KPNP_OK);
	TEST_CHECK(snap() == KPNP_E_STATE && !due());
	pump();
	TEST_CHECK(due() && snap() == KPNP_OK);
	TEST_CHECK(sh_destroy(&g));
}

/* 4.6, REQ-PARAM-001, REQ-PARAM-004: the PARAM that tells the interval in whole ticks goes on stream 0 with the
   first snapshot, not with the next, nor after a level of the same tick length; a level of another tick length
   sends it again. */
static void param_before_first_snapshot(void)
{
	lims l = {0u, 0u, 250000u}; /* 2.5 ticks of 100 ms: 3 ticks */
	uint64_t usec = 0u;

	reset_out();
	world_clear();
	connect_with(&l);
	level_acked();
	enter(1u);
	put(1u, 10u, 0u);
	all_visible();
	TEST_ASSERT(tick(1u) == KPNP_OK);
	TEST_CHECK(params(&usec) == 0u);
	TEST_CHECK(snap() == KPNP_OK);
	pump();
	TEST_CHECK(params(&usec) == 1u && usec == 300000u);
	TEST_ASSERT(tick(4u) == KPNP_OK);
	TEST_CHECK(snap() == KPNP_OK);
	pump();
	TEST_CHECK(params(&usec) == 1u);
	next_level(100000u, 2u);
	TEST_ASSERT(tick(1u) == KPNP_OK);
	TEST_CHECK(snap() == KPNP_OK);
	pump();
	TEST_CHECK(params(&usec) == 1u);
	next_level(50000u, 3u);
	TEST_ASSERT(tick(1u) == KPNP_OK);
	TEST_CHECK(snap() == KPNP_OK);
	pump();
	TEST_CHECK(params(&usec) == 2u && usec == 250000u);
	TEST_CHECK(g_parts.count == 4u && last_head().number.v == 4u && last_head().level.v == 3u);
	TEST_CHECK(sh_destroy(&g));
}

/* 4.6, 7.6: a PARAM queued by the call stays queued when the snapshot then closes the connection: an entity at the
   client's max_entities, reason 2, whose ending event has cause KPNP_CAUSE_CANNOT_HOLD and names the limit; one
   below the limit is sent. */
static void entity_at_max_entities_closes(void)
{
	lims l = {8u, 0u, 0u};
	size_t i;

	reset_out();
	world_clear();
	connect_with(&l);
	level_acked();
	enter(1u);
	put(7u, 70u, 0u);
	put(8u, 80u, 0u);
	TEST_ASSERT(tick(1u) == KPNP_OK);
	g_vis[0] = kpnp_entity_of(7u);
	g_vis_n = 1u;
	TEST_CHECK(snap() == KPNP_OK);
	g_vis[0] = kpnp_entity_of(8u);
	TEST_CHECK(snap() == KPNP_E_CLOSED);
	TEST_CHECK(snap() == KPNP_E_CLOSED);
	for (i = 0u; i < 3u; i++) {
		(void)sh_poll_all(&g, g_a.cid);
		sh_at(&g, 1000000u);
	}
	TEST_CHECK(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_CLOSED);
	TEST_CHECK(g.ev.u.closed.cause == KPNP_CAUSE_CANNOT_HOLD && g.ev.u.closed.reason.v == KPNP_CLOSE_LIMITS);
	TEST_CHECK(g.ev.u.closed.text.n > 0u && memchr(g.ev.u.closed.text.p, '8', g.ev.u.closed.text.n) != NULL);
	TEST_CHECK(sh_destroy(&g));
	/* the first snapshot fails: its PARAM was queued all the same */
	reset_out();
	world_clear();
	connect_with(&l);
	level_acked();
	enter(1u);
	put(8u, 80u, 0u);
	all_visible();
	TEST_ASSERT(tick(1u) == KPNP_OK);
	TEST_CHECK(kpnp_params_snap_usec_due(kpnp_session_params(slot()->conn.sess)));
	TEST_CHECK(snap() == KPNP_E_CLOSED);
	TEST_CHECK(slot() != NULL && !kpnp_params_snap_usec_due(kpnp_session_params(slot()->conn.sess)));
	TEST_CHECK(sh_destroy(&g));
}

/* 4.6: stream 0 too full for the PARAM of the first snapshot: KPNP_E_BUFFER and nothing made; once it has room,
   the snapshot is made. */
static void stream0_full_is_buffer(void)
{
	kpnp_param_change p;
	size_t i;

	playing_default();
	memset(&p, 0, sizeof p);
	p.size = (uint32_t)sizeof p;
	p.rate = kpnp_rate_of(30000u);
	p.has_rate = 1u;
	for (i = 0u; i < 100000u && kpnp_server_param(g.s, g_a.cid, &p) == KPNP_OK; i++) {
	}
	TEST_CHECK(kpnp_server_param(g.s, g_a.cid, &p) == KPNP_E_BUFFER);
	TEST_CHECK(snap() == KPNP_E_BUFFER && counts().made == 0u);
	for (i = 0u; i < 64u && snap() == KPNP_E_BUFFER; i++) {
		pump();
	}
	TEST_CHECK(counts().made == 1u);
	TEST_CHECK(sh_destroy(&g));
}

/* 14.3: a player row whose value its field cannot carry is KPNP_E_RANGE: no snapshot, no PARAM; a player class
   that is not the level's player class is KPNP_E_INVALID. */
static void player_row_judged(void)
{
	kpnp_view v;

	playing_default();
	g_ply.speed = (float)NAN;
	TEST_CHECK(snap() == KPNP_E_RANGE && counts().made == 0u);
	TEST_CHECK(kpnp_params_snap_usec_due(kpnp_session_params(slot()->conn.sess)));
	g_ply.speed = 1.5f;
	memset(&v, 0, sizeof v);
	v.size = (uint32_t)sizeof v;
	v.player_class = kpnp_class_id_of(ENT_CLASS);
	v.player_row = &g_ply;
	TEST_CHECK(kpnp_server_snapshot(g.s, g_a.cid, &v) == KPNP_E_INVALID);
	v.player_class = kpnp_class_id_of(PLY_CLASS);
	v.player_row = NULL;
	TEST_CHECK(kpnp_server_snapshot(g.s, g_a.cid, &v) == KPNP_E_INVALID);
	TEST_CHECK(snap() == KPNP_OK && counts().made == 1u);
	TEST_CHECK(sh_destroy(&g));
}

/* 8.1: a player class with no fields takes a NULL player row: the snapshot is made and its part goes. */
static void player_row_null_without_bytes(void)
{
	kpnp_view v;

	g_ply_bare = true;
	playing_default();
	g_ply_bare = false; /* the level is declared: a failed check below leaves no bare class to later cases */
	memset(&v, 0, sizeof v);
	v.size = (uint32_t)sizeof v;
	v.player_class = kpnp_class_id_of(PLY_CLASS);
	v.player_row = NULL;
	v.visible = g_vis;
	v.visible_count = g_vis_n;
	TEST_CHECK(kpnp_server_snapshot(g.s, g_a.cid, &v) == KPNP_OK && counts().made == 1u);
	pump();
	TEST_CHECK(g_parts.count == 1u && last_head().number.v == 1u);
	TEST_CHECK(sh_destroy(&g));
}

/* 8.1: a level that states vis_bytes refuses a view whose "vis" is longer (KPNP_E_INVALID, no snapshot made); a
   view at the stated length is made. */
static void vis_over_stated_invalid(void)
{
	g_vis_stated = 4u;
	playing_default();
	g_vis_stated = 0u;
	g_vis_len = 5u;
	TEST_CHECK(snap() == KPNP_E_INVALID && counts().made == 0u);
	g_vis_len = 4u;
	TEST_CHECK(snap() == KPNP_OK && counts().made == 1u);
	TEST_CHECK(sh_destroy(&g));
}

/* 8.3, REQ-BASE-001, REQ-BASE-002: the client's acknowledgement names the base of the next snapshot; one beyond
   its history is not used (no base, KPNP_DIAG_SNAP_NO_BASE); an acknowledgement of a snapshot not sent is a
   protocol error (KPNP_DIAG_ACK_AHEAD). */
static void base_from_acknowledgement(void)
{
	lims l = {0u, KPNP_HISTORY_MIN, 0u};
	uint64_t t;

	reset_out();
	world_clear();
	connect_with(&l);
	level_acked();
	enter(1u);
	put(1u, 10u, 0u);
	all_visible();
	TEST_ASSERT(tick(1u) == KPNP_OK);
	TEST_CHECK(snap() == KPNP_OK);
	pump();
	TEST_CHECK(last_head().base_back.v == 0u);
	TEST_CHECK(input(1u, 1u) == KPNP_OK);
	put(1u, 11u, 0u);
	TEST_ASSERT(tick(2u) == KPNP_OK);
	TEST_CHECK(snap() == KPNP_OK);
	pump();
	TEST_CHECK(last_head().number.v == 2u && last_head().base_back.v == 1u);
	TEST_CHECK(counts().no_base == 0u);
	/* no acknowledgement since 1: once 1 is more than the history back, no base */
	for (t = 3u; t <= 2u + KPNP_HISTORY_MIN; t++) {
		TEST_ASSERT(tick(t) == KPNP_OK);
		TEST_CHECK(snap() == KPNP_OK);
		pump();
	}
	TEST_CHECK(last_head().number.v == 2u + KPNP_HISTORY_MIN && last_head().base_back.v == 0u);
	TEST_CHECK(counts().no_base >= 1u && diag_count((uint32_t)KPNP_DIAG_SNAP_NO_BASE) == counts().no_base);
	TEST_CHECK(input(1u, 3u + KPNP_HISTORY_MIN) == KPNP_OK);
	TEST_CHECK(diag_count((uint32_t)KPNP_DIAG_ACK_AHEAD) == 1u);
	TEST_CHECK(snap() == KPNP_E_CLOSED);
	TEST_CHECK(sh_destroy(&g));
}

/* 8.4, REQ-PART-008: with the direct queue full of older snapshots' parts, a new snapshot's parts make them give
   way: each counted KPNP_DIAG_SNAP_DROPPED and in snaps_dropped. */
static void older_parts_replaced(void)
{
	kpnp_conn_stats st;
	uint64_t t;

	playing_default();
	g_vis_len = 1000u; /* each snapshot one part of about a kilobyte */
	memset(g_vis_bytes, 0x11, g_vis_len);
	for (t = 1u; t <= 16u; t++) {
		TEST_CHECK(snap() == KPNP_OK); /* the credit does not count what is queued: each is made whole */
	}
	TEST_CHECK(kpnp_delivery_parts_replaced(slot()->conn.d) >= 4u);
	TEST_CHECK(counts().dropped == kpnp_delivery_parts_replaced(slot()->conn.d));
	TEST_CHECK(diag_count((uint32_t)KPNP_DIAG_SNAP_DROPPED) == counts().dropped);
	memset(&st, 0, sizeof st);
	st.size = (uint32_t)sizeof st;
	TEST_CHECK(kpnp_server_conn_stats(g.s, g_a.cid, &st) == KPNP_OK);
	TEST_CHECK(st.snaps_sent == 16u && st.snaps_dropped == counts().dropped);
	pump();
	TEST_CHECK(g_parts.count >= 1u && g_parts.count <= 12u);
	TEST_CHECK(sh_destroy(&g));
}

/* 8.1, 4.6: due counts the client's interval in ticks of the level (1, 2 and 3 ticks) from the tick of the last
   snapshot made; ticks skipped count. */
static void due_at_intervals(void)
{
	uint64_t k;

	for (k = 1u; k <= 3u; k++) {
		lims l = {0u, 0u, 100000u * k};

		reset_out();
		world_clear();
		connect_with(&l);
		level_acked();
		enter(1u);
		TEST_ASSERT(tick(1u) == KPNP_OK);
		TEST_CHECK(due() && snap() == KPNP_OK && !due());
		if (k > 1u) {
			TEST_ASSERT(tick(k) == KPNP_OK);
			TEST_CHECK(!due());
		}
		TEST_ASSERT(tick(1u + k) == KPNP_OK);
		TEST_CHECK(due());
		TEST_CHECK(snap() == KPNP_OK && !due());
		TEST_ASSERT(tick(40u) == KPNP_OK); /* ticks skipped */
		TEST_CHECK(due());
		TEST_CHECK(sh_destroy(&g));
	}
}

/* ---- the interval told ---- */

/* The client's PARAM with "snap_usec" v, on its stream 0. */
static void client_param(uint64_t v)
{
	uint8_t body[32];
	size_t len = 0u;
	kpnp_param m;

	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	m.present = kpnp_pid_bit(KPNP_PID_SNAP_USEC);
	m.snap_usec = v;
	TEST_ASSERT(kpnp_param_write(&m, KPNP_FROM_CLIENT, kpnp_mspan_of(body, sizeof body), &len) == KPNP_OK);
	TEST_ASSERT(sh_send(&g, &g_a, KPNP_MSG_PARAM, body, len) == KPNP_OK);
	(void)sh_drain(&g, 0u);
}

/* The application's interval of v microseconds for the connection. */
static kpnp_result server_param(uint64_t v)
{
	kpnp_param_change p;

	memset(&p, 0, sizeof p);
	p.size = (uint32_t)sizeof p;
	p.has_snap_interval = 1u;
	p.snap_interval = kpnp_dur_of(v);
	return kpnp_server_param(g.s, g_a.cid, &p);
}

/* 4.6, REQ-PARAM-004: a client's "snap_usec" in the middle of a level changes the interval in use: the snapshot
   that follows tells it in a PARAM before the SNAP, and due counts it from then on; the same interval again tells
   nothing. */
static void client_param_mid_level(void)
{
	lims l = {0u, 0u, 200000u}; /* 2 ticks of 100 ms */
	uint64_t usec = 0u;

	reset_out();
	world_clear();
	connect_with(&l);
	level_acked();
	enter(1u);
	TEST_ASSERT(tick(1u) == KPNP_OK);
	TEST_CHECK(snap() == KPNP_OK);
	pump();
	TEST_CHECK(params(&usec) == 1u && usec == 200000u);
	client_param(300000u); /* 3 ticks */
	TEST_ASSERT(tick(3u) == KPNP_OK);
	TEST_CHECK(!due());
	TEST_ASSERT(tick(4u) == KPNP_OK);
	TEST_CHECK(due() && snap() == KPNP_OK);
	pump();
	TEST_CHECK(params(&usec) == 2u && usec == 300000u);
	client_param(300000u);
	TEST_ASSERT(tick(7u) == KPNP_OK);
	TEST_CHECK(due() && snap() == KPNP_OK);
	pump();
	TEST_CHECK(params(&usec) == 2u);
	TEST_CHECK(sh_destroy(&g));
}

/* 4.6: the interval kpnp_server_param tells is the one due counts, not the client's "snap_usec"; a client's
   "snap_usec" after it changes nothing. */
static void server_param_counts(void)
{
	lims l = {0u, 0u, 100000u}; /* 1 tick */
	uint64_t usec = 0u;

	reset_out();
	world_clear();
	connect_with(&l);
	level_acked();
	enter(1u);
	TEST_ASSERT(tick(1u) == KPNP_OK);
	TEST_CHECK(snap() == KPNP_OK);
	TEST_CHECK(server_param(300000u) == KPNP_OK);
	pump();
	TEST_CHECK(params(&usec) == 2u && usec == 300000u);
	TEST_ASSERT(tick(2u) == KPNP_OK);
	TEST_CHECK(!due());
	TEST_ASSERT(tick(3u) == KPNP_OK);
	TEST_CHECK(!due());
	TEST_ASSERT(tick(4u) == KPNP_OK);
	TEST_CHECK(due() && snap() == KPNP_OK);
	client_param(100000u);
	TEST_ASSERT(tick(5u) == KPNP_OK);
	TEST_CHECK(!due());
	pump();
	TEST_CHECK(params(&usec) == 2u);
	TEST_CHECK(sh_destroy(&g));
}

/* 4.6, REQ-PARAM-004: the application's interval stands across levels, taken up to whole ticks of a level of
   another tick length and told again there; the client's "snap_usec" does not take its place. */
static void server_param_across_levels(void)
{
	lims l = {0u, 0u, 100000u};
	uint64_t usec = 0u;

	reset_out();
	world_clear();
	connect_with(&l);
	level_acked();
	enter(1u);
	TEST_ASSERT(tick(1u) == KPNP_OK);
	TEST_CHECK(snap() == KPNP_OK);
	TEST_CHECK(server_param(300000u) == KPNP_OK);
	pump();
	next_level(70000u, 2u); /* 300 ms is 4.3 ticks of 70 ms: 5 ticks */
	TEST_ASSERT(tick(1u) == KPNP_OK);
	TEST_CHECK(snap() == KPNP_OK);
	pump();
	TEST_CHECK(params(&usec) == 3u && usec == 350000u);
	TEST_ASSERT(tick(5u) == KPNP_OK);
	TEST_CHECK(!due());
	TEST_ASSERT(tick(6u) == KPNP_OK);
	TEST_CHECK(due());
	next_level(100000u, 3u); /* the application's 300 ms again, not 350 taken up */
	TEST_ASSERT(tick(1u) == KPNP_OK);
	TEST_CHECK(snap() == KPNP_OK);
	pump();
	TEST_CHECK(params(&usec) == 4u && usec == 300000u);
	TEST_CHECK(sh_destroy(&g));
}

/* ---- the client's limits and the parts ---- */

/* 7.6, 7.3: an entity field (encoding 5) whose value is an entity number at or above the client's max_entities
   closes the connection with reason 2; the text names the value and the limit. */
static void field_at_max_entities_closes(void)
{
	lims l = {8u, 0u, 0u};
	size_t i;

	reset_out();
	world_clear();
	connect_with(&l);
	level_acked();
	enter(1u);
	put(1u, 10u, 7u);
	all_visible();
	TEST_ASSERT(tick(1u) == KPNP_OK);
	TEST_CHECK(snap() == KPNP_OK);
	put(1u, 10u, 8u);
	TEST_ASSERT(tick(2u) == KPNP_OK);
	TEST_CHECK(snap() == KPNP_E_CLOSED);
	for (i = 0u; i < 3u; i++) {
		(void)sh_poll_all(&g, g_a.cid);
		sh_at(&g, 1000000u);
	}
	TEST_CHECK(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_CLOSED);
	TEST_CHECK(g.ev.u.closed.cause == KPNP_CAUSE_CANNOT_HOLD && g.ev.u.closed.reason.v == KPNP_CLOSE_LIMITS);
	TEST_CHECK(text_is(g.ev.u.closed.text, SNAP_TEXT_WANT "entity field value 8, max_entities 8"));
	TEST_CHECK(sh_destroy(&g));
}

/* ---- a baseline left out for a client (7.6, 8.5) ---- */

static const kpnp_class *ctx_class(void *user, kpnp_class_id id)
{
	const kpnp_srv_class *k = kpnp_srv_class_of(user, id);

	return k != NULL ? k->cls : NULL;
}

/* Any baseline row: the values do not matter, only where the first record starts. */
static kpnp_result ctx_start(void *user, uint32_t start, kpnp_entity e, kpnp_class_id want, kpnp_class_id *cls,
                             const kpnp_wval **row)
{
	static kpnp_wval zero[KPNP_CLASS_MAX_FIELDS]; /* all 0 */

	(void)user;
	(void)e;
	if (start != KPNP_START_BASELINE) {
		return KPNP_EMPTY;
	}
	*cls = want;
	*row = zero;
	return KPNP_OK;
}

/* The start (KPNP_START_*) of the first entity record of the last snapshot's part 0, as its client reads it. */
static uint32_t first_start(void)
{
	static kpnp_wval row[KPNP_CLASS_MAX_FIELDS];
	kpnp_rec_ctx ctx;
	kpnp_body_iter it;
	kpnp_snap_head h;
	kpnp_record rec;

	memset(&ctx, 0, sizeof ctx);
	ctx.size = (uint32_t)sizeof ctx;
	ctx.max_entities = 64u;
	ctx.user = g.s;
	ctx.class_of = ctx_class;
	ctx.start_of = ctx_start;
	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	memset(&h, 0, sizeof h);
	h.size = (uint32_t)sizeof h;
	memset(&rec, 0, sizeof rec);
	rec.size = (uint32_t)sizeof rec;
	TEST_ASSERT(g_parts.count != 0u);
	TEST_ASSERT(kpnp_snap_begin(&it, &h, kpnp_span_of(g_parts.b[g_parts.count - 1u], g_parts.n[g_parts.count - 1u]),
	                            KPNP_MAX_PARTS_MAX) == KPNP_OK);
	TEST_ASSERT(kpnp_snap_player(&it, &ctx, &h, &rec, row) == KPNP_OK);
	memset(&rec, 0, sizeof rec);
	rec.size = (uint32_t)sizeof rec;
	TEST_ASSERT(kpnp_snap_next(&it, &ctx, &rec, row) == KPNP_OK);
	return rec.start;
}

/* Entity 2 has a baseline of frame 10 and Owner base_owner, declared with the level, which the client (max_entities
   8, or none stated for 0) has acknowledged; it then enters the view with frame 10 and Owner live. */
static void baseline_then_live(uint64_t max_entities, uint32_t base_owner, uint32_t live)
{
	lims l = {0u, 0u, 0u};
	ent_row b;

	l.max_entities = max_entities;
	reset_out();
	world_clear();
	connect_with(&l);
	b.frame = 10u;
	b.owner = base_owner;
	TEST_ASSERT(kpnp_server_baseline(g.s, kpnp_entity_of(2u), kpnp_class_id_of(ENT_CLASS), &b) == KPNP_OK);
	level_acked();
	enter(1u);
	put(2u, 10u, live);
	all_visible();
	TEST_ASSERT(tick(1u) == KPNP_OK);
}

/* 7.6, 8.5, REQ-LIMIT-001: the baseline of an entity whose Owner is at or above the client's max_entities was not
   sent to it, so no record starts from it: with a live Owner the client can hold the record starts from zero and the
   connection stays; with one it cannot hold the connection closes with reason 2. */
static void left_out_baseline_starts_from_zero(void)
{
	size_t i;

	baseline_then_live(8u, 9u, 3u);
	TEST_CHECK(snap() == KPNP_OK);
	pump();
	TEST_CHECK(first_start() == KPNP_START_ZERO);
	TEST_CHECK(sh_destroy(&g));
	baseline_then_live(8u, 9u, 9u);
	TEST_CHECK(snap() == KPNP_E_CLOSED);
	for (i = 0u; i < 3u; i++) {
		(void)sh_poll_all(&g, g_a.cid);
		sh_at(&g, 1000000u);
	}
	TEST_CHECK(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_CLOSED);
	TEST_CHECK(g.ev.u.closed.cause == KPNP_CAUSE_CANNOT_HOLD && g.ev.u.closed.reason.v == KPNP_CLOSE_LIMITS);
	TEST_CHECK(text_is(g.ev.u.closed.text, SNAP_TEXT_WANT "entity field value 9, max_entities 8"));
	TEST_CHECK(sh_destroy(&g));
}

/* The baselines that were sent still serve: Owner 7 below a limit of 8, and a client that states no limit. */
static void held_baseline_starts_from_it(void)
{
	baseline_then_live(8u, 7u, 7u);
	TEST_CHECK(snap() == KPNP_OK);
	pump();
	TEST_CHECK(first_start() == KPNP_START_BASELINE);
	TEST_CHECK(sh_destroy(&g));
	baseline_then_live(0u, 9u, 9u);
	TEST_CHECK(snap() == KPNP_OK);
	pump();
	TEST_CHECK(first_start() == KPNP_START_BASELINE);
	TEST_CHECK(sh_destroy(&g));
}

/* 8.1: the SNAP's "input" is the command the view says was applied last. */
static void input_applied_in_the_head(void)
{
	kpnp_view v;

	playing_default();
	memset(&v, 0, sizeof v);
	v.size = (uint32_t)sizeof v;
	v.player_class = kpnp_class_id_of(PLY_CLASS);
	v.input_applied = kpnp_cmd_num_of(41u);
	v.player_row = &g_ply;
	v.visible = g_vis;
	v.visible_count = g_vis_n;
	TEST_CHECK(kpnp_server_snapshot(g.s, g_a.cid, &v) == KPNP_OK);
	pump();
	TEST_CHECK(g_parts.count == 1u && part0_input(0u) == 41u);
	TEST_CHECK(sh_destroy(&g));
}

/* 8.4, REQ-PART-001: a snapshot of several parts goes one part a datagram. */
static void parts_one_a_datagram(void)
{
	uint32_t e;

	playing_default();
	for (e = 1u; e < WORLD; e++) {
		put(e, 0x7FFFFFF0u + e, 0u);
	}
	all_visible();
	g_vis_len = VIS_MAX;
	memset(g_vis_bytes, 0x5A, g_vis_len);
	TEST_ASSERT(tick(2u) == KPNP_OK);
	TEST_CHECK(snap() == KPNP_OK);
	g_snaps_in_dgram_most = 0u;
	pump();
	TEST_CHECK(g_parts.count >= 2u && g_snaps_in_dgram_most == 1u);
	TEST_CHECK(sh_destroy(&g));
}

/* 8.4: the parts the credit leaves no room for when the call ends are forgotten, each counted in snaps_dropped and
   by KPNP_DIAG_SNAP_DROPPED: no part outlives the call. */
static void parts_left_at_the_call_end(void)
{
	uint32_t e;

	g_rate = 2500u; /* the least rate (4.5) */
	playing_default();
	g_rate = 1000000u;
	for (e = 1u; e < WORLD; e++) {
		put(e, 0x7FFFFFF0u + e, 0u);
	}
	all_visible();
	g_vis_len = VIS_MAX;
	memset(g_vis_bytes, 0x5A, g_vis_len);
	TEST_ASSERT(tick(2u) == KPNP_OK);
	TEST_CHECK(snap() == KPNP_OK);
	pump(); /* its parts take the credit the least rate gives */
	TEST_ASSERT(tick(3u) == KPNP_OK);
	TEST_CHECK(snap() == KPNP_OK);
	TEST_CHECK_(counts().dropped >= 1u, "%llu dropped", (unsigned long long)counts().dropped);
	TEST_CHECK(diag_count((uint32_t)KPNP_DIAG_SNAP_DROPPED) == counts().dropped);
	TEST_CHECK(!kpnp_session_snap_tx_waiting(slot()->conn.sess));
	TEST_CHECK(sh_destroy(&g));
}

/* kpnp/kpnp.h, kpnp_server_snapshot: a store too small to keep a client's snapshot beside the tick is
   KPNP_E_NOMEM: none is made, and the connection stays open. The budget is the least that stores the tick. */
static void nomem_at_snapshot_keeps_the_connection(void)
{
	size_t lo = 1u;
	size_t hi = (size_t)1u << 24;

	while (lo < hi) { /* the least budget whose store takes the first tick */
		size_t mid = lo + (hi - lo) / 2u;
		kpnp_result r;

		g_tick_budget = mid;
		playing_default_ticked(&r);
		if (r == KPNP_OK) {
			hi = mid;
		} else {
			lo = mid + 1u;
		}
		TEST_CHECK(sh_destroy(&g));
	}
	g_tick_budget = lo;
	playing_default_ticked(NULL);
	g_tick_budget = 0u;
	TEST_CHECK_(snap() == KPNP_E_NOMEM, "budget %llu", (unsigned long long)lo);
	TEST_CHECK(counts().made == 0u && !kpnp_srv_ending(slot()));
	TEST_CHECK(sh_destroy(&g));
}

/* A second client B beside A on a server of two connections whose store takes budget bytes, both at level 1,
   entered; the client the helpers drive is A (g_a), B kept in *b. The first tick's result. */
static kpnp_result two_clients(size_t budget, sh_client *b)
{
	lims l = {0u, KPNP_HISTORY_MIN, 0u};
	sh_client a;

	reset_out();
	world_clear();
	sh_config(&g, 2u);
	g.cfg.tick_store_budget = budget;
	TEST_ASSERT(sh_create(&g, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(classes() == KPNP_OK);
	TEST_ASSERT(sh_accept(&g, &g_a, 1u, 1000u) == KPNP_OK && hello(&l) == KPNP_OK);
	TEST_ASSERT(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_CONNECTED);
	a = g_a;
	TEST_ASSERT(sh_accept(&g, &g_a, 2u, 1000u) == KPNP_OK && hello(&l) == KPNP_OK);
	TEST_ASSERT(sh_next(&g) == KPNP_OK && g.ev.kind == KPNP_SEV_CONNECTED);
	level_acked();
	enter(1u);
	*b = g_a;
	g_a = a;
	level_acked();
	enter(1u);
	put(1u, 10u, 0u);
	all_visible();
	return tick(1u);
}

/* Client c's snapshot of the newest tick, its parts polled and acknowledged with an INPUT naming it when ack. */
static kpnp_result snap_of(sh_client *c, bool ack)
{
	sh_client a = g_a;
	kpnp_result r;

	g_a = *c;
	r = snap();
	pump();
	if (r == KPNP_OK && ack && g_parts.count != 0u) {
		r = input(1u, last_head().number.v);
	}
	*c = g_a;
	g_a = a;
	return r;
}

/* What one run of the eviction scenario counted for each client: snapshots whose base the store gave up, and the
   KPNP_DIAG_BASE_EVICTED its delivery counted. */
typedef struct evict_run {
	bool ran;
	uint64_t evicted[2];
	uint64_t diags[2];
} evict_run;

static uint64_t base_evicted_diags(const sh_client *c)
{
	size_t n = 0u;
	const uint64_t *d = kpnp_delivery_diag_counts(kpnp_srv_lookup(g.s, c->cid)->conn.d, &n);

	return d != NULL && (size_t)KPNP_DIAG_BASE_EVICTED < n ? d[KPNP_DIAG_BASE_EVICTED] : 0u;
}

/* A and B acknowledge their first snapshots; then B alone is sent snapshots, which it does not acknowledge, while
   the world changes every tick, and A is sent one at the end. */
static evict_run evict_at(size_t budget)
{
	evict_run run;
	sh_client c[2];
	uint64_t t;
	uint32_t e;
	size_t i;

	memset(&run, 0, sizeof run);
	if (two_clients(budget, &c[1]) != KPNP_OK) {
		TEST_CHECK(sh_destroy(&g));
		return run;
	}
	c[0] = g_a;
	run.ran = snap_of(&c[0], true) == KPNP_OK && snap_of(&c[1], true) == KPNP_OK;
	for (t = 2u; run.ran && t <= 400u; t++) {
		for (e = 1u; e < WORLD; e++) {
			put(e, (uint32_t)(t * 1000u) + e, 0u);
		}
		all_visible();
		run.ran = tick(t) == KPNP_OK && snap_of(&c[1], false) == KPNP_OK;
	}
	run.ran = run.ran && snap_of(&c[0], false) == KPNP_OK;
	for (i = 0u; run.ran && i < 2u; i++) {
		kpnp_session_snap_counts n;

		kpnp_session_snap_tx_counts(kpnp_srv_lookup(g.s, c[i].cid)->conn.sess, &n);
		run.evicted[i] = n.evicted;
		run.diags[i] = base_evicted_diags(&c[i]);
	}
	g_a = c[0];
	TEST_CHECK(sh_destroy(&g));
	return run;
}

/* 8.3, REQ-BASE-002: a store at its budget gives up the snapshot a client's acknowledgement named: that client's
   next snapshot has no base and counts KPNP_DIAG_BASE_EVICTED on its own connection, and the other client counts
   none. Budgets are tried from small to large, since the room each takes differs between 32 and 64 bits: at some
   budget B's base alone is given up; at every one each client's count is its own diagnostics'. The store's fixed
   part holds each client slot's kept events (16), so the budgets at which B's base alone goes span about 14 KB
   from about 544000: they are tried in steps of 4000. */
static void base_evicted_seen_by_its_client(void)
{
	bool seen = false;
	size_t budget;

	for (budget = 500000u; budget <= 640000u; budget += 4000u) {
		evict_run run = evict_at(budget);

		if (!run.ran) {
			continue;
		}
		TEST_CHECK_(run.evicted[0] == run.diags[0] && run.evicted[1] == run.diags[1], "budget %u",
		            (unsigned)budget);
		seen = seen || (run.evicted[1] >= 1u && run.evicted[0] == 0u);
	}
	TEST_CHECK(seen);
}

/* ---- end to end against the reference model ---- */

#define E2E_TICKS 12u
#define E2E_MAX 64u

static kref_model *g_model;
static kref_map *g_maps[E2E_TICKS + 1u];

static void hex(FILE *f, const uint8_t *p, size_t n)
{
	size_t i;

	if (n == 0u) {
		fputc('-', f);
	}
	for (i = 0u; i < n; i++) {
		fprintf(f, "%02x", (unsigned)p[i]);
	}
}

/* The CLASSDEF bodies on stream 0 declared to the model, and written to the dump. */
static void declare(FILE *f)
{
	kpnp_frame_iter it;
	kpnp_msg_view m;

	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	TEST_ASSERT(kpnp_frame_begin(&it, kpnp_span_of(g_s0.b, g_s0.n)) == KPNP_OK);
	while (kpnp_frame_next(&it, &m) == KPNP_OK) {
		kref_bytes b;

		if (m.type.v != KPNP_MSG_CLASSDEF) {
			continue;
		}
		b.p = m.body.p;
		b.n = m.body.n;
		TEST_CHECK(kref_classdef(g_model, b) == KREF_OK);
		if (f != NULL) {
			fprintf(f, "classdef ");
			hex(f, m.body.p, m.body.n);
			fputc('\n', f);
		}
	}
}

/* The dump for the second codec (tests/xcodec/xcodec_repl.py), or NULL. */
static FILE *dump_open(void)
{
#ifdef KPNP_SNAP_TX_DUMP_DIR
	FILE *f = fopen(KPNP_SNAP_TX_DUMP_DIR "/snapenc-tx-chain.txt", "w");

	if (f != NULL) {
		fprintf(f, "level 1\nlimits %u %u\n", (unsigned)E2E_MAX, (unsigned)KPNP_MAX_PARTS_MAX);
	}
	return f;
#else
	return NULL;
#endif
}

/* "snap <number> <base>" and the parts, then "expect" and the values of each entity the model holds. */
static void dump_snap(FILE *f, const kpnp_snap_head *h, const kref_map *m)
{
	uint32_t e;
	size_t i;

	if (f == NULL) {
		return;
	}
	fprintf(f, "snap %llu %llu", (unsigned long long)h->number.v,
	        (unsigned long long)(h->base_back.v != 0u ? h->number.v - h->base_back.v : 0u));
	for (i = 0u; i < g_parts.count; i++) {
		fputc(' ', f);
		hex(f, g_parts.b[i], g_parts.n[i]);
	}
	fputc('\n', f);
	for (e = 0u; e < E2E_MAX; e++) {
		const kref_class *c = m->held[e] ? kref_class_of(g_model, m->cls[e]) : NULL;
		uint32_t k;

		if (c == NULL) {
			continue;
		}
		fprintf(f, "expect %llu %u %u", (unsigned long long)m->number, (unsigned)e, (unsigned)m->cls[e]);
		for (k = 0u; k < c->field_count; k++) {
			const kref_val *v = kref_map_get(m, e, k);

			if (v == NULL) {
				fprintf(f, " ?");
			} else if (c->field[k].form == 2u) {
				kref_bytes b = kref_map_bytes(m, v);

				fputc(' ', f);
				hex(f, b.p, b.n);
			} else {
				fprintf(f, " %llu", (unsigned long long)v->v);
			}
		}
		fputc('\n', f);
	}
}

/* The map of a snapshot against the world: every present entity held, of its class and with its values, no other
   held; the player's health. */
static void same_as_world(const kref_map *m)
{
	uint32_t e;

	for (e = 1u; e < WORLD; e++) {
		bool present = g_cls[e].v != 0u;

		TEST_CHECK_(m->held[e] == present, "entity %u held %d", (unsigned)e, (int)m->held[e]);
		if (present && m->held[e]) {
			TEST_CHECK(m->cls[e] == ENT_CLASS);
			TEST_CHECK(kref_map_get(m, e, 0u) != NULL && kref_map_get(m, e, 0u)->v == g_row[e].frame);
			TEST_CHECK(kref_map_get(m, e, 1u) != NULL && kref_map_get(m, e, 1u)->v == g_row[e].owner);
		}
	}
	TEST_CHECK(m->held[0] && kref_map_get(m, 0u, 0u) != NULL && kref_map_get(m, 0u, 0u)->v == g_ply.health);
}

/* Tick t of the chain's world: entities 1 to 19 present but those with (e + t) % 5 == 0, frames changing but
   those of every fourth entity, an owner on every third. */
static void chain_world(uint64_t t)
{
	uint32_t e;

	memset(g_cls, 0, sizeof g_cls);
	for (e = 1u; e < 20u; e++) {
		if ((e + t) % 5u != 0u) {
			put(e, e % 4u == 0u ? e : (uint32_t)(t * 100u) + e, e % 3u == 0u ? e - 1u : 0u);
		}
	}
	g_ply.health = (uint32_t)(100u - t);
	all_visible();
}

/* 8.1 to 8.3, REQ-SNAP-001: a chain of snapshots, each applied by the reference model over the base its head names
   (the client acknowledging every other one), holds the world of its tick; the bodies are dumped for the second
   codec. */
static void end_to_end_against_model(void)
{
	lims l = {E2E_MAX, KPNP_HISTORY_MIN, 0u};
	kref_bytes parts[KREF_MAX_PARTS];
	FILE *f;
	uint64_t t;
	size_t i;

	reset_out();
	world_clear();
	connect_with(&l);
	level_acked();
	enter(1u);
	g_model = kref_model_create(E2E_MAX, FIELDS);
	TEST_ASSERT(g_model != NULL);
	kref_level(g_model, 1u);
	f = dump_open();
	declare(f);
	for (i = 0u; i <= E2E_TICKS; i++) {
		g_maps[i] = kref_map_create(E2E_MAX, FIELDS, 4096u);
		TEST_ASSERT(g_maps[i] != NULL);
	}
	g_vis_len = 8u;
	memset(g_vis_bytes, 0xA5, g_vis_len);
	for (t = 1u; t <= E2E_TICKS; t++) {
		kpnp_snap_head h;
		const kref_map *base;

		chain_world(t);
		TEST_ASSERT(tick(t) == KPNP_OK);
		memset(&g_parts, 0, sizeof g_parts);
		TEST_CHECK(snap() == KPNP_OK);
		pump();
		TEST_ASSERT(g_parts.count >= 1u && g_parts.count <= KREF_MAX_PARTS);
		h = head_of(0u);
		TEST_CHECK(h.number.v == t && h.tick.v == t);
		for (i = 0u; i < g_parts.count; i++) {
			parts[i].p = g_parts.b[i];
			parts[i].n = g_parts.n[i];
		}
		base = h.base_back.v != 0u && h.base_back.v < t ? g_maps[t - h.base_back.v] : NULL;
		TEST_CHECK(kref_snap_apply(g_model, base, parts, g_parts.count, g_maps[t]) == KREF_OK);
		TEST_MSG("snapshot %llu: %s", (unsigned long long)t, g_model->why != NULL ? g_model->why : "");
		same_as_world(g_maps[t]);
		dump_snap(f, &h, g_maps[t]);
		TEST_CHECK(t < 3u || h.base_back.v != 0u);
		if (t % 2u == 1u) {
			TEST_CHECK(input(1u, t) == KPNP_OK);
		}
	}
	TEST_CHECK(counts().made == E2E_TICKS && counts().no_base == 0u);
	if (f != NULL) {
		fclose(f);
	}
	for (i = 0u; i <= E2E_TICKS; i++) {
		kref_map_destroy(g_maps[i]);
		g_maps[i] = NULL;
	}
	kref_model_destroy(g_model);
	g_model = NULL;
	TEST_CHECK(sh_destroy(&g));
}

/* 9.1, 8.4: an unreliable unit the server accepted goes out, whatever snapshots are taken before the poll. With
   the direct queue's free bytes down to what the unit takes, a smaller snapshot fits them without making an older
   one give way; if the unit stayed held until the poll, it would then find no room and the connection would close
   for a fault. The unit is queued first, as the order of the calls is: it goes in the datagram of the newest
   snapshot's part (8.4: other messages can share a part's datagram) or an earlier one. */
static void accepted_unit_survives_a_snapshot(void)
{
	static uint8_t body[1024];
	kpnp_game_bytes u;
	kpnp_conn_stats st;
	kpnp_srv_slot *x;
	sh_out o;
	size_t legacy = 0u;
	size_t legacy_at = 0u; /* the poll that carried the unit, counted from 1 */
	size_t snap_at = 0u;   /* the last poll that carried a SNAP part: the newest snapshot's */
	size_t polls = 0u;
	size_t at;
	size_t free_bytes;
	uint64_t dropped;
	uint32_t t;
	size_t n;

	playing_default();
	x = slot();
	TEST_ASSERT(x != NULL);
	/* snapshots of about 60 bytes, never polled: the free bytes fall below two of them */
	for (t = 2u; t < 1000u; t++) {
		g_row[1].frame += 1000u;
		TEST_ASSERT(tick(t) == KPNP_OK);
		TEST_ASSERT(snap() == KPNP_OK);
		if (kpnp_delivery_direct_room_for(x->conn.d, kpnp_snap_num_of(0u)) < 2u * 64u) {
			break;
		}
	}
	free_bytes = kpnp_delivery_direct_room_for(x->conn.d, kpnp_snap_num_of(0u));
	TEST_CHECK(free_bytes < 2u * 64u);
	/* a unit whose entry and body take every free byte left, then a snapshot of one entity that fits them */
	at = KPNP_DELIVERY_DIRECT_ENTRY + kpnp_varint_size(kpnp_signon_serial(kpnp_session_signon(x->conn.sess)).v);
	TEST_ASSERT(free_bytes > at + 2u);
	memset(&u, 0, sizeof u);
	u.size = (uint32_t)sizeof u;
	u.kind = KPNP_GB_LEGACY;
	n = free_bytes - at < sizeof body ? free_bytes - at : sizeof body;
	memset(body, 'x', n);
	body[0] = 12u;
	body[n - 1u] = 0u;
	u.unit = kpnp_span_of(body, n);
	TEST_CHECK(kpnp_server_game_bytes(g.s, g_a.cid, &u) == KPNP_OK);
	g_row[1].frame += 1000u;
	g_vis_n = 1u;
	TEST_ASSERT(tick(t + 1u) == KPNP_OK);
	TEST_CHECK(snap() == KPNP_OK);
	memset(&st, 0, sizeof st);
	st.size = (uint32_t)sizeof st;
	TEST_CHECK(kpnp_server_conn_stats(g.s, g_a.cid, &st) == KPNP_OK);
	dropped = st.direct_dropped;
	while (polls < 4096u && sh_poll(&g, g_a.cid, &o) == KPNP_OK) {
		size_t k = sh_count(&o, g_a.cid, KPNP_MSG_LEGACY);

		polls++;
		legacy += k;
		legacy_at = k != 0u && legacy_at == 0u ? polls : legacy_at;
		snap_at = sh_count(&o, g_a.cid, KPNP_MSG_SNAP) != 0u ? polls : snap_at;
	}
	TEST_CHECK(legacy == 1u);
	TEST_CHECK_(legacy_at != 0u && legacy_at <= snap_at, "the unit in poll %llu, the newest SNAP part in %llu",
	            (unsigned long long)legacy_at, (unsigned long long)snap_at);
	TEST_CHECK(!kpnp_srv_ending(x));
	TEST_CHECK(kpnp_server_conn_stats(g.s, g_a.cid, &st) == KPNP_OK && st.direct_dropped == dropped);
	TEST_CHECK(sh_destroy(&g));
}

TEST_LIST = {
	{"no_snap_before_enter", no_snap_before_enter},
	{"accepted_unit_survives_a_snapshot", accepted_unit_survives_a_snapshot},
	{"no_snap_before_batch_acknowledged", no_snap_before_batch_acknowledged},
	{"param_before_first_snapshot", param_before_first_snapshot},
	{"entity_at_max_entities_closes", entity_at_max_entities_closes},
	{"stream0_full_is_buffer", stream0_full_is_buffer},
	{"player_row_judged", player_row_judged},
	{"player_row_null_without_bytes", player_row_null_without_bytes},
	{"vis_over_stated_invalid", vis_over_stated_invalid},
	{"base_from_acknowledgement", base_from_acknowledgement},
	{"older_parts_replaced", older_parts_replaced},
	{"due_at_intervals", due_at_intervals},
	{"client_param_mid_level", client_param_mid_level},
	{"server_param_counts", server_param_counts},
	{"server_param_across_levels", server_param_across_levels},
	{"field_at_max_entities_closes", field_at_max_entities_closes},
	{"left_out_baseline_starts_from_zero", left_out_baseline_starts_from_zero},
	{"held_baseline_starts_from_it", held_baseline_starts_from_it},
	{"input_applied_in_the_head", input_applied_in_the_head},
	{"parts_one_a_datagram", parts_one_a_datagram},
	{"parts_left_at_the_call_end", parts_left_at_the_call_end},
	{"nomem_at_snapshot_keeps_the_connection", nomem_at_snapshot_keeps_the_connection},
	{"base_evicted_seen_by_its_client", base_evicted_seen_by_its_client},
	{"end_to_end_against_model", end_to_end_against_model},
	{NULL, NULL}
};
