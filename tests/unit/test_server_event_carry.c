/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.server_event_carry: the "event" a server gives a client sent fewer snapshots than ticks (16), through a real
   server and real clients joined in memory, signed on to a level of the classic profile (kpnp_test_classic.h): the
   greatest of the events since the client's last snapshot, not the newest; none again in the snapshot after; the
   event of a record held back lost and not carried later (the server's encoder read white-box for the count); two
   clients at different intervals given the same rows in one tick, each its own; a connection that takes a slot in
   which a connection left events kept; a level change; each tick's event at an interval of one tick; and events
   below zero compared signed. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "client_harness.h"
#include "endpoint/kpnp_server_impl.h"
#include "kpnp_test_alloc.h"
#include "kpnp_test_classic.h"
#include "kpnp_test_result.h"
#include "server_harness.h"
#include "sm/kpnp_snapenc.h"

#define CLIENTS 2u
#define STEP_US UINT64_C(10000)
#define EDICTS 64u
#define PRESENT 24u
#define NONE_SEEN INT32_MIN /* the entity is not in the snapshot */

/* A client of the pair: its harness, its address and connection, and what its events said. */
typedef struct ec_client {
	ch h;
	kpnp_addr from;
	kpnp_conn_id cid;
	bool has_cid;
	size_t ready;             /* KPNP_CEV_READY events */
	size_t closed;            /* KPNP_CEV_CLOSED events */
	kpnp_level_serial level;  /* of its latest KPNP_CEV_LEVEL */
	kpnp_snap_num snap;       /* its latest KPNP_CEV_SNAPSHOT */
	size_t snaps;             /* KPNP_CEV_SNAPSHOT events */
	size_t entered;           /* the server's KPNP_SEV_ENTER events for it */
	size_t server_closed;     /* the server's KPNP_SEV_CLOSED events for it */
} ec_client;

static sh g_s;
static ec_client g_c[CLIENTS];
static kpnp_test_alloc g_alloc1; /* the second client's allocator (the first has the harness's) */
static kc_profile g_p;
static kc_world *g_w;
static uint32_t g_ent; /* the entity whose events a test sets */

static const char request[] = "\xff\xff\xff\xff"
                              "connect 32 1234 5678 \"\\name\\x\" kpnp=1\n";

/* ---- the pair ---- */

static ec_client *client_of(kpnp_conn_id id)
{
	size_t i;

	for (i = 0u; i < CLIENTS; i++) {
		if (g_c[i].has_cid && g_c[i].cid.v == id.v) {
			return &g_c[i];
		}
	}
	return NULL;
}

static void take_events(void)
{
	size_t i;

	while (sh_next(&g_s) == KPNP_OK) {
		ec_client *c = client_of(g_s.ev.conn);

		if (c != NULL && g_s.ev.kind == KPNP_SEV_ENTER) {
			c->entered++;
		} else if (c != NULL && g_s.ev.kind == KPNP_SEV_CLOSED) {
			c->server_closed++;
		}
	}
	for (i = 0u; i < CLIENTS; i++) {
		ec_client *c = &g_c[i];

		while (c->h.c != NULL && ch_next(&c->h) == KPNP_OK) {
			const kpnp_client_event *e = &c->h.ev;

			c->ready += e->kind == KPNP_CEV_READY ? 1u : 0u;
			c->closed += e->kind == KPNP_CEV_CLOSED ? 1u : 0u;
			c->level = e->kind == KPNP_CEV_LEVEL ? e->u.level.serial : c->level;
			c->snaps += e->kind == KPNP_CEV_SNAPSHOT ? 1u : 0u;
			c->snap = e->kind == KPNP_CEV_SNAPSHOT ? e->u.snapshot.number : c->snap;
		}
	}
}

/* rounds steps of 10 ms: every datagram each side has is given to the other, then the events are taken. */
static void pump(size_t rounds)
{
	size_t k;
	size_t i;

	for (k = 0u; k < rounds; k++) {
		for (i = 0u; i < CLIENTS; i++) {
			ec_client *c = &g_c[i];
			sh_out o;

			while (c->h.c != NULL && ch_poll(&c->h, &o) == KPNP_OK) {
				(void)sh_dgram(&g_s, &c->from, kpnp_span_of(o.b, o.n));
			}
			while (c->h.c != NULL && c->has_cid && sh_poll(&g_s, c->cid, &o) == KPNP_OK) {
				(void)ch_dgram(&c->h, kpnp_span_of(o.b, o.n));
			}
		}
		take_events();
		for (i = 0u; i < CLIENTS; i++) {
			ch_at(&g_c[i].h, STEP_US);
		}
		sh_at(&g_s, STEP_US);
	}
}

/* Pumps until *count moves from before, at most a second. */
static bool pump_until(const size_t *count, size_t before)
{
	size_t k;

	for (k = 0u; k < 100u && *count == before; k++) {
		pump(1u);
	}
	return *count != before;
}

/* Client i made: the harness's limits with mtu and max_parts (0: the harness's), on its allocator, the profile's
   bindings given, port 27901 + i + 10 x generation. */
static void client_make(size_t i, uint32_t mtu, uint32_t max_parts, uint16_t generation)
{
	ec_client *c = &g_c[i];

	c->h.lim.mtu = mtu != 0u ? mtu : c->h.lim.mtu;
	c->h.lim.max_parts = max_parts != 0u ? max_parts : c->h.lim.max_parts;
	c->h.cfg.level_arena_budget = 0u;
	c->h.cfg.alloc = i == 0u ? &ch_alloc()->port : &g_alloc1.port;
	c->from.size = (uint32_t)sizeof c->from;
	c->from.family = KPNP_AF_LOCAL;
	c->from.port = (uint16_t)(27901u + i + 10u * generation);
	CHECK_R(ch_create(&c->h), KPNP_OK);
	CHECK_R(kc_client_bind(&g_p, c->h.c), KPNP_OK);
}

/* Client i's connect exchange, its CONNECTED, the server's current level sent to it, READY, ENTER. */
static void client_join(size_t i)
{
	ec_client *c = &g_c[i];
	char line[KPNP_ANSWER_TEXT_MAX + 16u];
	kpnp_connect_req q;
	kpnp_connect_ans ans;
	size_t ready = c->ready;
	size_t entered = c->entered;

	CHECK_R(ch_word(&c->h, sizeof request - 1u), KPNP_OK);
	memset(&q, 0, sizeof q);
	q.size = (uint32_t)sizeof q;
	q.request = kpnp_span_of(request, sizeof request - 1u);
	q.from = &c->from;
	memset(&ans, 0, sizeof ans);
	ans.size = (uint32_t)sizeof ans;
	CHECK_R(kpnp_server_connect(g_s.s, &q, g_s.now, &ans), KPNP_OK);
	TEST_ASSERT(ans.kind == KPNP_ANS_ACCEPT);
	c->cid = ans.conn;
	c->has_cid = true;
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): the next copy adds the tokens and the zero */
	memcpy(line, "client_connect", 14u);
	memcpy(line + 14u, ans.text, (size_t)ans.len + 1u);
	CHECK_R(ch_answer(&c->h, KPNP_AIN_CLIENT_CONNECT, line), KPNP_OK);
	pump(10u);
	CHECK_R(kpnp_server_level(g_s.s, c->cid, kpnp_entity_of(kc_player_entity((uint32_t)i))), KPNP_OK);
	TEST_ASSERT(pump_until(&c->ready, ready));
	CHECK_R(kpnp_client_enter(c->h.c, c->level), KPNP_OK);
	TEST_ASSERT(pump_until(&c->entered, entered));
}

/* The entity the tests set events on: the lowest present above the players. */
static uint32_t first_entity(void)
{
	uint32_t e;

	for (e = CLIENTS + 1u; e < EDICTS; e++) {
		if (g_w->class_of[e].v != 0u) {
			return e;
		}
	}
	return 0u;
}

/* A server of conns connections on the classic level, clients clients joined with mtu and max_parts (0: the
   harness's), a still world of PRESENT entities that each client sees whole, with no event of its own. */
static void open_pair(size_t conns, size_t clients, uint32_t mtu, uint32_t max_parts)
{
	kc_world_config wc;
	size_t i;

	memset(g_c, 0, sizeof g_c);
	kc_profile_init(&g_p);
	memset(&wc, 0, sizeof wc);
	wc.seed = 0x5EED0E17u;
	wc.clients = CLIENTS;
	wc.present = PRESENT;
	wc.visible = PRESENT;
	wc.edicts = EDICTS;
	wc.scene.kind = KC_SCENE_PLAY; /* nothing moves, fires or is born; radius 0: every client sees all */
	g_w = kc_world_create(&wc);
	TEST_ASSERT(g_w != NULL);
	kc_world_step(g_w);
	g_ent = first_entity();
	TEST_ASSERT(g_ent != 0u);
	sh_config(&g_s, conns);
	CHECK_R(sh_create(&g_s, KPNP_LEVEL_OPEN), KPNP_OK);
	CHECK_R(kc_server_level(&g_p, g_s.s), KPNP_OK);
	ch_config(&g_c[0].h);
	ch_config(&g_c[1].h); /* both before either client is made: each resets the harness's allocator */
	kpnp_test_alloc_init(&g_alloc1, 0u, 0u);
	for (i = 0u; i < clients; i++) {
		client_make(i, mtu, max_parts, 0u);
		client_join(i);
	}
}

static void close_pair(void)
{
	bool clean0;

	kpnp_client_destroy(g_c[1].h.c);
	g_c[1].h.c = NULL;
	TEST_CHECK(kpnp_test_alloc_clean(&g_alloc1) && kpnp_test_alloc_drain(&g_alloc1) == 0u);
	clean0 = ch_destroy(&g_c[0].h);
	TEST_CHECK(clean0);
	TEST_CHECK(sh_destroy(&g_s));
	kc_world_destroy(g_w);
	g_w = NULL;
}

/* ---- ticks and snapshots ---- */

/* The world's next tick given to the server, entity g_ent with event v (0: none), and a step of pumping. */
static void tick(int32_t v)
{
	kpnp_rows rows;

	kc_world_step(g_w);
	g_w->stage[g_ent].s.event = v;
	kc_world_rows(g_w, &rows);
	CHECK_R(kpnp_server_tick(g_s.s, kpnp_tick_of(g_w->tick), &rows), KPNP_OK);
	pump(1u);
}

/* Client i's snapshot of the newest tick made and taken by it. */
static void snapshot(size_t i)
{
	kpnp_view v;
	size_t before = g_c[i].snaps;

	kc_world_view(g_w, (uint32_t)i, &v);
	CHECK_R(kpnp_server_snapshot(g_s.s, g_c[i].cid, &v), KPNP_OK);
	TEST_CHECK(pump_until(&g_c[i].snaps, before));
	pump(2u); /* its acknowledgement back */
}

static gs_entity g_rows[EDICTS];
static kpnp_entity g_ents[EDICTS];
static kpnp_class_id g_cls[EDICTS];

/* Client i's newest snapshot read into g_rows, the player's row left out: how many entities. */
static size_t read_rows(size_t i)
{
	kpnp_rows_out out;

	memset(&out, 0, sizeof out);
	out.size = (uint32_t)sizeof out;
	out.entities = g_ents;
	out.class_of = g_cls;
	out.rows = g_rows;
	out.row_stride = sizeof g_rows[0];
	out.capacity = EDICTS;
	CHECK_R(kpnp_client_snapshot_read(g_c[i].h.c, g_c[i].snap, &out), KPNP_OK);
	return out.count;
}

/* The "event" of entity e in client i's newest snapshot; NONE_SEEN when e is not in it. */
static int32_t event_of(size_t i, uint32_t e)
{
	size_t n = read_rows(i);
	size_t k;

	for (k = 0u; k < n; k++) {
		if (g_ents[k].v == e) {
			return g_rows[k].event;
		}
	}
	return NONE_SEEN;
}

#define EVENT_IS(i, want)                                                                                            \
	do {                                                                                                         \
		int32_t got_ = event_of(i, g_ent);                                                                   \
		TEST_CHECK_(got_ == (want), "client %u: event %d, want %d", (unsigned)(i), (int)got_, (int)(want));  \
	} while (0)

static uint64_t events_lost(void)
{
	kpnp_snapenc_stats st;

	memset(&st, 0, sizeof st);
	kpnp_snapenc_stats_get(g_s.s->enc, &st);
	return st.events_lost;
}

/* ---- the tests ---- */

/* REQ-REG-025: at an interval of three ticks, 7 at a skipped tick and 5 at the snapshot's: 7; 5 then 7: 7; and the
   snapshot after, with no new event, carries none. */
static void greatest_at_three_ticks(void)
{
	open_pair(CLIENTS, 1u, 0u, 0u);
	tick(0);
	snapshot(0u);
	tick(0);
	tick(7);
	tick(5);
	snapshot(0u);
	EVENT_IS(0u, 7);
	tick(5);
	tick(7);
	tick(0);
	snapshot(0u);
	EVENT_IS(0u, 7);
	tick(0);
	tick(0);
	tick(0);
	snapshot(0u);
	EVENT_IS(0u, 0);
	close_pair();
}

/* REQ-REG-025: at an interval of six ticks with 9, 8, 7, 6 and 5 at five of them: 9. */
static void greatest_at_six_ticks(void)
{
	open_pair(CLIENTS, 1u, 0u, 0u);
	tick(0);
	snapshot(0u);
	tick(9);
	tick(8);
	tick(0);
	tick(7);
	tick(6);
	tick(5);
	snapshot(0u);
	EVENT_IS(0u, 9);
	close_pair();
}

/* REQ-REG-021: a record held back by a one-part limit loses its event, and the snapshot after does not carry it;
   the records sent carry theirs. Every entity changes its bytes and fires an event at one tick. */
static void held_back_loses_its_event(void)
{
	uint64_t lost;
	size_t n;
	size_t k;
	size_t carried = 0u;
	size_t fired = 0u;
	uint32_t e;

	open_pair(CLIENTS, 1u, KPNP_MTU_MIN, 1u);
	tick(0);
	snapshot(0u);
	tick(0);
	snapshot(0u); /* with a base */
	lost = events_lost();
	kc_world_step(g_w);
	for (e = CLIENTS + 1u; e < EDICTS; e++) {
		if (g_w->class_of[e].v != 0u) {
			g_w->stage[e].s.event = 3;
			g_w->stage[e].s.lighting.len = GS_BYTES_CAP;
			memset(g_w->stage[e].s.lighting.data, (int)(0x30u + e), GS_BYTES_CAP);
			fired++;
		}
	}
	{
		kpnp_rows rows;

		kc_world_rows(g_w, &rows);
		CHECK_R(kpnp_server_tick(g_s.s, kpnp_tick_of(g_w->tick), &rows), KPNP_OK);
	}
	snapshot(0u);
	n = read_rows(0u);
	for (k = 0u; k < n; k++) {
		carried += g_rows[k].event == 3 ? 1u : 0u;
	}
	TEST_CHECK_(carried > 0u && carried < fired && events_lost() == lost + (fired - carried),
	            "fired %u, carried %u, lost %llu", (unsigned)fired, (unsigned)carried,
	            (unsigned long long)(events_lost() - lost));
	tick(0);
	snapshot(0u);
	n = read_rows(0u);
	carried = 0u;
	for (k = 0u; k < n; k++) {
		carried += g_rows[k].event != 0 ? 1u : 0u;
	}
	TEST_CHECK_(carried == 0u, "%u events carried after", (unsigned)carried);
	close_pair();
}

/* REQ-REG-025: two clients given the same rows in one tick, at intervals of one and three ticks: the first gets 7,
   then 5, the second 7 in its one snapshot. */
static void two_clients_two_windows(void)
{
	open_pair(CLIENTS, 2u, 0u, 0u);
	tick(0);
	snapshot(0u);
	snapshot(1u);
	tick(0);
	snapshot(0u);
	EVENT_IS(0u, 0);
	tick(7);
	snapshot(0u);
	EVENT_IS(0u, 7);
	tick(5);
	snapshot(0u);
	snapshot(1u);
	EVENT_IS(0u, 5);
	EVENT_IS(1u, 7);
	close_pair();
}

/* REQ-REG-025, REQ-REG-026: a connection that leaves with events kept, and a new one in the same slot in the same
   level: its first snapshot carries the event of its tick (none); its second the greatest since the first (4, not
   the newest, 2, nor the left connection's 9); its third none. */
static void new_connection_in_a_used_slot(void)
{
	size_t closed;

	open_pair(1u, 1u, 0u, 0u);
	tick(0);
	snapshot(0u);
	tick(7);
	tick(9);
	closed = g_c[0].server_closed;
	CHECK_R(kpnp_client_close(g_c[0].h.c, kpnp_close_reason_of(KPNP_CLOSE_FINISHED), "bye"), KPNP_OK);
	TEST_CHECK(pump_until(&g_c[0].server_closed, closed));
	pump(10u);
	TEST_CHECK(ch_destroy(&g_c[0].h));
	memset(&g_c[0], 0, sizeof g_c[0]);
	ch_config(&g_c[0].h);
	client_make(0u, 0u, 0u, 1u);
	client_join(0u);
	tick(0);
	snapshot(0u);
	EVENT_IS(0u, 0);
	tick(4);
	tick(2);
	snapshot(0u);
	EVENT_IS(0u, 4);
	tick(0);
	snapshot(0u);
	EVENT_IS(0u, 0);
	close_pair();
}

/* REQ-REG-026: 7 at a skipped tick, then the level changes: the first snapshot of the new level carries none; the
   next, after 3 and then 1, the greatest (3); the one after, with no event since, none. */
static void level_change_clears(void)
{
	kpnp_level_desc d;
	size_t ready;
	size_t entered;

	open_pair(CLIENTS, 1u, 0u, 0u);
	tick(0);
	snapshot(0u);
	tick(7);
	d = g_p.level;
	CHECK_R(kpnp_server_level_begin(g_s.s, &d), KPNP_OK);
	CHECK_R(kpnp_server_tables(g_s.s, g_p.table, KC_TABLES), KPNP_OK);
	CHECK_R(kpnp_server_classes(g_s.s, g_p.cls, KC_CLASSES), KPNP_OK);
	ready = g_c[0].ready;
	entered = g_c[0].entered;
	CHECK_R(kpnp_server_level(g_s.s, g_c[0].cid, kpnp_entity_of(kc_player_entity(0u))), KPNP_OK);
	TEST_ASSERT(pump_until(&g_c[0].ready, ready));
	CHECK_R(kpnp_client_enter(g_c[0].h.c, g_c[0].level), KPNP_OK);
	TEST_ASSERT(pump_until(&g_c[0].entered, entered));
	tick(0);
	snapshot(0u);
	EVENT_IS(0u, 0);
	tick(3);
	tick(1);
	snapshot(0u);
	EVENT_IS(0u, 3);
	tick(0);
	snapshot(0u);
	EVENT_IS(0u, 0);
	close_pair();
}

/* REQ-REG-025: "event" of the classic entity class compares signed through kpnp_server_tick: -3 at a skipped tick
   and none at the snapshot's gives -3; 2 then -3 gives 2 (read unsigned, -3 would be the greater). */
static void below_zero_compared_signed(void)
{
	open_pair(CLIENTS, 1u, 0u, 0u);
	tick(0);
	snapshot(0u);
	tick(-3);
	tick(0);
	snapshot(0u);
	EVENT_IS(0u, -3);
	tick(2);
	tick(-3);
	snapshot(0u);
	EVENT_IS(0u, 2);
	close_pair();
}

/* At an interval of one tick each tick's event as given. */
static void each_tick_at_one_tick(void)
{
	static const int32_t ev[6] = {3, 0, 5, 2, -4, 0};
	size_t k;

	open_pair(CLIENTS, 1u, 0u, 0u);
	tick(0);
	snapshot(0u);
	for (k = 0u; k < 6u; k++) {
		tick(ev[k]);
		snapshot(0u);
		EVENT_IS(0u, ev[k]);
	}
	close_pair();
}

TEST_LIST = {
	{"greatest_at_three_ticks", greatest_at_three_ticks},
	{"greatest_at_six_ticks", greatest_at_six_ticks},
	{"held_back_loses_its_event", held_back_loses_its_event},
	{"two_clients_two_windows", two_clients_two_windows},
	{"new_connection_in_a_used_slot", new_connection_in_a_used_slot},
	{"level_change_clears", level_change_clears},
	{"each_tick_at_one_tick", each_tick_at_one_tick},
	{"below_zero_compared_signed", below_zero_compared_signed},
	{NULL, NULL}
};
