/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.session_snap_tx: the snap_tx area of a server's session (conn/kpnp_session_snap_tx.h), white-box, through a
   pair of sessions joined in memory and the encoder fixture's tick store, encoder and classes
   (kpnp_test_snapenc.h): whether a snapshot is due, counted in ticks; the refusals of a snapshot; its parts checked
   against the figures, part 0 that does not fit forgotten and counted; the records held back counted in
   entities_held; the numbers running on across levels, an acknowledgement naming the base, and one of the level
   before ignored. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "conn/kpnp_session_decl.h"
#include "conn/kpnp_session_impl.h"
#include "conn/kpnp_session_snap_tx.h"
#include "kpnp/codec/payload.h"
#include "kpnp/diag.h"
#include "kpnp_test_body.h"
#include "kpnp_test_session_pair.h"
#include "kpnp_test_snapenc.h"

#define T0 UINT64_C(1000000)
#define BUDGET ((size_t)8 << 20)
#define ENTITIES 256u
#define INTERVAL UINT64_C(100000)

static kpnp_test_session_pair g_pair;
static kpnp_test_pair_level g_level;
static kts *g_t;
static kpnp_snapenc_out g_made;
static kpnp_table_env g_env;
static body g_body;

static kpnp_test_pair_side *cli(void)
{
	return &g_pair.client;
}

static kpnp_test_pair_side *srv(void)
{
	return &g_pair.server;
}

static kpnp_result no_table(void *user, kpnp_table_id id, kpnp_tabledef *out)
{
	(void)user;
	(void)id;
	(void)out;
	return KPNP_EMPTY;
}

/* The fixture's store and encoder for one client, and the pair connected. */
static void open_all(void)
{
	kts_config c = {BUDGET, 1u, ENTITIES, ENTITIES, 1024u, (size_t)1 << 16};
	kpnp_params_config pc = kpnp_test_pair_config(KPNP_FROM_CLIENT);
	kpnp_params_config ps = kpnp_test_pair_config(KPNP_FROM_SERVER);

	TEST_ASSERT(kts_open(&g_t, &c));
	memset(&g_env, 0, sizeof g_env);
	g_env.size = (uint32_t)sizeof g_env;
	g_env.table_of = no_table;
	TEST_ASSERT(kpnp_test_session_pair_connect(&g_pair, &pc, &ps, kpnp_time_of(T0)) == KPNP_OK);
}

static void close_all(void)
{
	TEST_CHECK(kts_close());
}

/* The server sends level serial with the fixture's classes as its context; the client reads it. */
static void level(uint64_t serial)
{
	TEST_ASSERT(kpnp_test_pair_level_min(&g_level, serial, "main") == KPNP_OK);
	TEST_ASSERT(kpnp_session_set_level_ctx(srv()->s, &g_t->ctx, &g_env) == KPNP_OK);
	TEST_ASSERT(kpnp_session_decl_set_batch(srv()->s, 3u) == KPNP_OK); /* as an endpoint numbers them */
	TEST_ASSERT(kpnp_session_send_level(srv()->s, &g_level.set, UINT64_MAX, g_pair.now, NULL) == KPNP_OK);
	kpnp_test_session_pair_pump(&g_pair);
}

static void enter(uint64_t serial)
{
	TEST_ASSERT(kpnp_session_send_enter(cli()->s, kpnp_level_serial_of(serial), g_pair.now) == KPNP_OK);
	kpnp_test_session_pair_pump(&g_pair);
}

/* Stream 0 acknowledged to its end: the level batch is acknowledged. */
static void batch_acked(void)
{
	TEST_ASSERT(kpnp_session_note_s0_acked(srv()->s, srv()->s->s0_end) == KPNP_OK);
}

/* A level the client has entered and whose batch it has acknowledged, the store reset for it. */
static void playing(uint64_t serial)
{
	kpnp_tickstore_reset(g_t->ts);
	kpnp_snapenc_level(g_t->enc);
	TEST_ASSERT(kpnp_tickstore_client_reset(g_t->ts, 0u, KPNP_TICKSTORE_HISTORY_MAX) == KPNP_OK);
	level(serial);
	enter(serial);
	batch_acked();
}

static void tick(uint64_t t)
{
	kts_tick(g_t, t, g_t->cls[KC_ENTITY + 1u], 6u, t);
}

static kpnp_session_send_room room_of(uint64_t credit, uint64_t room)
{
	kpnp_session_send_room r;

	memset(&r, 0, sizeof r);
	r.credit = credit;
	r.room = room;
	r.direct_max = 1200u;
	r.header = 14u;
	r.entry = 32u;
	return r;
}

static kpnp_session_snap_in in_of(const kpnp_session_send_room *r)
{
	kpnp_session_snap_in in;

	memset(&in, 0, sizeof in);
	in.room = r;
	in.enc = g_t->enc;
	in.ts = g_t->ts;
	in.client = 0u;
	in.player.cls = g_t->cls[KC_PLAYER + 1u];
	in.player.row = g_t->player;
	in.interval = kpnp_dur_of(INTERVAL);
	in.out = kpnp_mspan_of(g_t->out, sizeof g_t->out);
	in.made = &g_made;
	return in;
}

static kpnp_result begin_with(uint64_t credit, uint64_t room)
{
	kpnp_session_send_room r = room_of(credit, room);
	kpnp_session_snap_in in = in_of(&r);

	return kpnp_session_snap_tx_begin(srv()->s, &in, g_pair.now);
}

static kpnp_result begin(void)
{
	return begin_with(UINT64_C(1) << 30, UINT64_C(1) << 30);
}

/* Takes every action the server's session has waiting: how many parts, and the last DIAG's code (0: none). */
static size_t take(uint32_t *diag)
{
	kpnp_session_action a;
	size_t parts = 0u;

	*diag = 0u;
	while (kpnp_session_next_action(srv()->s, &a) == KPNP_OK) {
		if (a.kind == KPNP_SACT_SEND_DIRECT) {
			parts++;
		} else if (a.kind == KPNP_SACT_DIAG) {
			*diag = a.diag;
		}
	}
	return parts;
}

static bool due(uint64_t newest, uint64_t interval)
{
	bool d = true;

	TEST_CHECK(kpnp_session_snap_tx_due(srv()->s, kpnp_tick_of(newest), interval, &d) == KPNP_OK);
	return d;
}

/* The head of the snapshot made last, from its part 0. */
static kpnp_snap_head head(void)
{
	kpnp_body_iter it;
	kpnp_snap_head h;

	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	memset(&h, 0, sizeof h);
	h.size = (uint32_t)sizeof h;
	TEST_CHECK(kpnp_snap_begin(&it, &h, kpnp_span_of(g_t->out, g_made.part_end[0]), KPNP_MAX_PARTS_MAX) == KPNP_OK);
	return h;
}

/* An INPUT of the client with no command, naming snapshot snap, given to the server's session. */
static kpnp_result input(uint64_t serial, uint64_t snap)
{
	memset(&g_body, 0, sizeof g_body);
	put_varint(&g_body, serial);
	put_varint(&g_body, snap);
	put_varint(&g_body, 0u);
	put_varint(&g_body, 0u);
	return kpnp_test_session_pair_recv(&g_pair, srv(), KPNP_PLACE_D, kpnp_msg_type_of(KPNP_MSG_INPUT),
		kpnp_span_of(g_body.b, g_body.n));
}

static kpnp_session_snap_counts counts(void)
{
	kpnp_session_snap_counts n;

	kpnp_session_snap_tx_counts(srv()->s, &n);
	return n;
}

/* 8.1, 4.6, 11.1, REQ-CLASS-015: a snapshot is due once the client has entered and acknowledged the level batch,
   at once for the first of the level, then interval ticks after the tick of the last one made; ticks skipped
   count. A level begun forgets the last one. */
static void due_counts_ticks(void)
{
	uint32_t diag = 0u;
	bool d = true;

	open_all();
	level(1u);
	tick(5u);
	TEST_CHECK(!due(5u, 1u) && !kpnp_session_snap_tx_ready(srv()->s));
	enter(1u);
	TEST_CHECK(!due(5u, 1u)); /* the batch is not acknowledged */
	batch_acked();
	TEST_CHECK(due(5u, 1u) && due(5u, 3u) && !kpnp_session_snap_tx_made(srv()->s));
	TEST_CHECK(begin() == KPNP_OK);
	TEST_CHECK(take(&diag) == 1u && diag == 0u);
	TEST_CHECK(kpnp_session_snap_tx_made(srv()->s));
	TEST_CHECK(!due(5u, 1u) && due(6u, 1u));
	TEST_CHECK(!due(6u, 2u) && due(7u, 2u));
	TEST_CHECK(!due(7u, 3u) && due(8u, 3u) && due(40u, 3u)); /* ticks skipped */
	TEST_CHECK(kpnp_session_snap_tx_due(NULL, kpnp_tick_of(5u), 1u, &d) == KPNP_E_INVALID && !d);
	TEST_CHECK(kpnp_session_snap_tx_due(cli()->s, kpnp_tick_of(5u), 1u, &d) == KPNP_E_INVALID && !d);
	TEST_CHECK(kpnp_session_snap_tx_due(srv()->s, kpnp_tick_of(5u), 1u, NULL) == KPNP_E_INVALID);
	level(2u);
	TEST_CHECK(!kpnp_session_snap_tx_made(srv()->s) && !due(40u, 1u));
	close_all();
}

/* The refusals before a snapshot is made: a NULL input or member and a client are KPNP_E_INVALID; before ENTER or
   the batch acknowledged, and while the parts of one wait, KPNP_E_STATE; nothing is made. */
static void begin_refusals(void)
{
	kpnp_session_send_room r = room_of(UINT64_MAX, UINT64_MAX);
	kpnp_session_snap_in in;
	uint32_t diag = 0u;

	open_all();
	level(1u);
	tick(1u);
	in = in_of(&r);
	TEST_CHECK(kpnp_session_snap_tx_begin(srv()->s, NULL, g_pair.now) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_session_snap_tx_begin(cli()->s, &in, g_pair.now) == KPNP_E_INVALID);
	TEST_CHECK(begin() == KPNP_E_STATE);
	enter(1u);
	TEST_CHECK(begin() == KPNP_E_STATE);
	batch_acked();
	in.made = NULL;
	TEST_CHECK(kpnp_session_snap_tx_begin(srv()->s, &in, g_pair.now) == KPNP_E_INVALID);
	in = in_of(&r);
	in.player.cls = NULL;
	TEST_CHECK(kpnp_session_snap_tx_begin(srv()->s, &in, g_pair.now) == KPNP_E_INVALID);
	TEST_CHECK(counts().made == 0u);
	TEST_CHECK(begin() == KPNP_OK);
	TEST_CHECK(kpnp_session_snap_tx_waiting(srv()->s));
	TEST_CHECK(begin() == KPNP_E_STATE); /* the draining rule: a part waits */
	TEST_CHECK(take(&diag) == 1u && !kpnp_session_snap_tx_waiting(srv()->s));
	TEST_CHECK(counts().made == 1u);
	close_all();
}

/* 8.4: each part is checked against what is left of the figures; part 0, which the encoder writes whatever they
   say, is forgotten when it does not fit: a DIAG action KPNP_DIAG_SNAP_DROPPED, counted in snaps_dropped, nothing
   sent, and an INPUT naming that snapshot is ahead of what was sent (KPNP_DIAG_ACK_AHEAD). A part that fits goes
   as a SEND_DIRECT action of the snapshot's group, expiring one interval later. */
static void part_zero_that_does_not_fit(void)
{
	kpnp_session_action a;
	kpnp_conn_stats st;
	kpnp_time_us want;
	uint32_t diag = 0u;

	open_all();
	playing(1u);
	tick(1u);
	TEST_CHECK(begin_with(UINT64_MAX, 40u) == KPNP_OK); /* room for the entry and 8 bytes */
	TEST_CHECK(take(&diag) == 0u && diag == (uint32_t)KPNP_DIAG_SNAP_DROPPED);
	TEST_CHECK(counts().sent == 0u && counts().dropped == 1u && counts().made == 1u);
	tick(2u);
	TEST_CHECK(begin_with(20u, UINT64_MAX) == KPNP_OK); /* credit for the header and 6 bytes */
	TEST_CHECK(take(&diag) == 0u && diag == (uint32_t)KPNP_DIAG_SNAP_DROPPED);
	TEST_CHECK(counts().dropped == 2u);
	tick(3u);
	TEST_CHECK(begin() == KPNP_OK);
	TEST_ASSERT(kpnp_session_next_action(srv()->s, &a) == KPNP_OK);
	TEST_CHECK(a.kind == KPNP_SACT_SEND_DIRECT && a.msg_type.v == KPNP_MSG_SNAP && a.group.v == 3u);
	TEST_CHECK(a.body.p == g_t->out && a.body.n == g_made.part_end[0]);
	TEST_CHECK(kpnp_time_add(g_pair.now, kpnp_dur_of(INTERVAL), &want) && kpnp_time_eq(a.expires, want));
	TEST_CHECK(take(&diag) == 0u && diag == 0u);
	TEST_CHECK(counts().sent == 1u && counts().dropped == 2u);
	kpnp_session_snap_tx_note_dropped(srv()->s, 3u);
	memset(&st, 0, sizeof st);
	kpnp_session_fill_stats(srv()->s, &st);
	TEST_CHECK(st.snaps_sent == 1u && st.snaps_dropped == 5u);
	close_all();
	/* 8.3: a snapshot whose part 0 was forgotten was never sent: an INPUT naming it is ahead */
	open_all();
	playing(1u);
	tick(1u);
	TEST_CHECK(begin_with(UINT64_MAX, 40u) == KPNP_OK && take(&diag) == 0u);
	TEST_CHECK(input(1u, 1u) == KPNP_E_PROTOCOL);
	TEST_CHECK(kpnp_test_pair_proto_error(srv()) == (uint32_t)KPNP_DIAG_ACK_AHEAD);
	close_all();
}

/* 8.4: the records left out of the snapshots made are the connection's entities_held, each counted in every
   snapshot that leaves it out: the six entities of a tick sent, then the room four bytes short of them. */
static void entities_held_counted(void)
{
	kpnp_entity vis[6];
	kpnp_session_send_room r = room_of(UINT64_C(1) << 30, UINT64_C(1) << 30);
	kpnp_session_snap_in in;
	kpnp_conn_stats st;
	uint32_t diag = 0u;
	size_t all;
	uint32_t e;

	open_all();
	in = in_of(&r);
	for (e = 0u; e < 6u; e++) {
		vis[e] = kpnp_entity_of(e + 1u);
	}
	in.visible = vis;
	in.visible_count = 6u;
	playing(1u);
	tick(1u);
	TEST_CHECK(kpnp_session_snap_tx_begin(srv()->s, &in, g_pair.now) == KPNP_OK && take(&diag) == 1u);
	TEST_CHECK(g_made.records == 6u && g_made.held == 0u);
	all = g_made.part_end[0];
	tick(2u);
	r = room_of(UINT64_C(1) << 30, 32u + all - 4u);
	TEST_CHECK(kpnp_session_snap_tx_begin(srv()->s, &in, g_pair.now) == KPNP_OK && take(&diag) == 1u);
	TEST_CHECK_(g_made.held != 0u && g_made.records != 0u, "held %llu, records %llu",
	            (unsigned long long)g_made.held, (unsigned long long)g_made.records);
	memset(&st, 0, sizeof st);
	kpnp_session_fill_stats(srv()->s, &st);
	TEST_CHECK_(st.entities_held == g_made.held && st.entities_held == counts().held, "entities_held %llu",
	            (unsigned long long)st.entities_held);
	close_all();
}

/* 8.1, 8.3: numbers run on across levels; an INPUT naming a snapshot made gives the base, one naming a snapshot
   not made yet is a protocol error, and one of the current level naming a number of the level before is no
   acknowledgement here (no base, and no KPNP_DIAG_SNAP_NO_BASE). */
static void numbers_and_acknowledgements(void)
{
	uint32_t diag = 0u;

	open_all();
	playing(1u);
	tick(1u);
	TEST_CHECK(begin() == KPNP_OK && take(&diag) == 1u);
	TEST_CHECK(head().number.v == 1u && g_made.base.v == 0u);
	TEST_CHECK(input(1u, 1u) == KPNP_OK);
	tick(2u);
	TEST_CHECK(begin() == KPNP_OK && take(&diag) == 1u);
	TEST_CHECK(head().number.v == 2u && g_made.base.v == 1u && head().base_back.v == 1u);
	playing(2u);
	TEST_CHECK(input(2u, 2u) == KPNP_OK); /* 2 was sent, at the level before */
	tick(1u);
	TEST_CHECK(begin() == KPNP_OK && take(&diag) == 1u && diag == 0u);
	TEST_CHECK(head().number.v == 3u && g_made.base.v == 0u && head().level.v == 2u);
	TEST_CHECK(counts().no_base == 0u && counts().made == 3u);
	TEST_CHECK(input(2u, 4u) == KPNP_E_PROTOCOL); /* 8.3: ahead of the newest sent */
	TEST_CHECK(kpnp_test_pair_proto_error(srv()) == (uint32_t)KPNP_DIAG_ACK_AHEAD);
	close_all();
}

TEST_LIST = {
	{"due_counts_ticks", due_counts_ticks},
	{"begin_refusals", begin_refusals},
	{"part_zero_that_does_not_fit", part_zero_that_does_not_fit},
	{"numbers_and_acknowledgements", numbers_and_acknowledgements},
	{"entities_held_counted", entities_held_counted},
	{NULL, NULL}
};
