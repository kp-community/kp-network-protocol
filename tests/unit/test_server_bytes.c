/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.server_bytes: kpnp_server_game_bytes (9.2, 9.3, 11.1) on a real server: with a real client joined in memory
   (kpnp_test_repl.h), the units reach the client as KPNP_CEV_GAME_BYTES in the order of each way, those of one type
   sent one way between two polls joined in one event, 9 and 10 close the connection with reasons 0 and 6, and an
   unlisted first byte is refused and reported, and a stuffed text whose command has an empty arg is sent; with a client
   played by hand (server_harness.h), no unreliable unit before ENTER and a reliable one on stream 0 after READY, and
   the states in which the call refuses. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "kpnp/diag.h"
#include "kpnp/kpnp.h"
#include "kpnp_test_repl.h"

#define STEP_US UINT64_C(10000)
#define UNITS 16u
#define UNIT_MAX 32u

/* A unit as the client's event gave it. */
typedef struct got_unit {
	uint32_t kind;
	uint8_t b[UNIT_MAX];
	size_t n;
} got_unit;

/* What the pump saw. */
typedef struct seen {
	got_unit unit[UNITS];
	size_t units;
	bool client_closed;
	uint64_t client_reason;
	bool server_closed;
	size_t refused;           /* KPNP_SEV_DIAGNOSTIC events of KPNP_DIAG_UNIT_REFUSED */
} seen;

static krepl g_r;
static seen g_seen;
static sh g_h;
static sh_s0 g_s0;

static void server_events(krepl *r)
{
	while (sh_next(&r->s) == KPNP_OK) {
		if (r->s.ev.kind == KPNP_SEV_CLOSED) {
			g_seen.server_closed = true;
		} else if (r->s.ev.kind == KPNP_SEV_DIAGNOSTIC && r->s.ev.u.diagnostic.diag == KPNP_DIAG_UNIT_REFUSED) {
			g_seen.refused++;
		}
	}
}

static void client_events(krepl *r)
{
	while (ch_next(&r->c) == KPNP_OK) {
		const kpnp_client_event *e = &r->c.ev;

		if (e->kind == KPNP_CEV_CLOSED) {
			g_seen.client_closed = true;
			g_seen.client_reason = e->u.closed.reason.v;
		} else if (e->kind == KPNP_CEV_GAME_BYTES && g_seen.units < UNITS && e->u.game_bytes.unit.n <= UNIT_MAX) {
			got_unit *u = &g_seen.unit[g_seen.units++];

			u->kind = e->u.game_bytes.kind;
			u->n = e->u.game_bytes.unit.n;
			if (u->n != 0u) {
				memcpy(u->b, e->u.game_bytes.unit.p, u->n);
			}
		}
	}
}

/* rounds steps: every datagram each side has goes to the other, then the events are taken. */
static void pump(krepl *r, size_t rounds)
{
	size_t k;

	for (k = 0u; k < rounds; k++) {
		sh_out o;

		while (ch_poll(&r->c, &o) == KPNP_OK) {
			(void)sh_dgram(&r->s, &r->from, kpnp_span_of(o.b, o.n));
		}
		while (sh_poll(&r->s, r->cid, &o) == KPNP_OK) {
			(void)ch_dgram(&r->c, kpnp_span_of(o.b, o.n));
		}
		server_events(r);
		client_events(r);
		ch_at(&r->c, STEP_US);
		sh_at(&r->s, STEP_US);
	}
}

static bool open_pair(void)
{
	memset(&g_seen, 0, sizeof g_seen);
	if (krepl_open(&g_r, 7u) != KPNP_OK) {
		return false;
	}
	g_r.s.diags = true;
	g_r.c.diags = false;
	return true;
}

static kpnp_game_bytes unit_of(uint32_t kind, const uint8_t *b, size_t n, bool reliable)
{
	kpnp_game_bytes g;

	memset(&g, 0, sizeof g);
	g.size = (uint32_t)sizeof g;
	g.kind = kind;
	g.unit = kpnp_span_of(b, n);
	g.reliable = reliable ? 1u : 0u;
	return g;
}

static bool got(const got_unit *u, uint32_t kind, const uint8_t *b, size_t n)
{
	return u->kind == kind && u->n == n && memcmp(u->b, b, n) == 0;
}

/* The index in g_seen of the unit b, or UNITS. */
static size_t index_of(const uint8_t *b, size_t n)
{
	size_t i;

	for (i = 0u; i < g_seen.units; i++) {
		if (g_seen.unit[i].n == n && memcmp(g_seen.unit[i].b, b, n) == 0) {
			return i;
		}
	}
	return UNITS;
}

/* The bytes of a and then b, in a buffer of the test's (the next call writes it again). */
static const uint8_t *cat(const uint8_t *a, size_t an, const uint8_t *b, size_t bn)
{
	static uint8_t buf[UNIT_MAX];

	TEST_ASSERT(an + bn <= sizeof buf);
	memcpy(buf, a, an);
	memcpy(buf + an, b, bn);
	return buf;
}

/* 9.2, 9.3, REQ-LEGACY-003, REQ-GAMEDATA-003: LEGACY and GAMEDATA units on an open level, sent reliably and
   unreliably in turn before one poll, each reach the client once, whole, with their kind: the reliable ones L, G, L
   in the order they were sent, each a message of its own since the type changes; the unreliable ones in their
   order too, the two LEGACY ones in a row joined in one event (REQ-LEGACY-002). */
static void units_reach_client_in_order(void)
{
	static const uint8_t r1[] = {12u, 'a', 0u};
	static const uint8_t u1[] = {1u, 2u};
	static const uint8_t r2[] = {1u, 10u}; /* GAMEDATA: kind 1, 5 */
	static const uint8_t u2[] = {17u, 'b', 0u};
	static const uint8_t r3[] = {5u, 'c', 0u};
	static const uint8_t u3[] = {2u, 0x98u, 0x04u}; /* GAMEDATA: kind 2, 268 */
	const kpnp_game_bytes g[] = {unit_of(KPNP_GB_LEGACY, r1, sizeof r1, true),
		unit_of(KPNP_GB_LEGACY, u1, sizeof u1, false), unit_of(KPNP_GB_GAMEDATA, r2, sizeof r2, true),
		unit_of(KPNP_GB_LEGACY, u2, sizeof u2, false), unit_of(KPNP_GB_LEGACY, r3, sizeof r3, true),
		unit_of(KPNP_GB_GAMEDATA, u3, sizeof u3, false)};
	size_t i;

	TEST_ASSERT(open_pair());
	for (i = 0u; i < sizeof g / sizeof g[0]; i++) {
		TEST_CHECK(kpnp_server_game_bytes(g_r.s.s, g_r.cid, &g[i]) == KPNP_OK);
		TEST_MSG("unit %u", (unsigned)i);
	}
	pump(&g_r, 20u);
	TEST_CHECK(g_seen.units == 5u && !g_seen.client_closed);
	for (i = 0u; i < sizeof g / sizeof g[0]; i++) {
		size_t at = index_of(g[i].unit.p, g[i].unit.n);

		if (g[i].unit.p == u1 || g[i].unit.p == u2) {
			continue; /* joined: below */
		}
		TEST_CHECK(at < UNITS && got(&g_seen.unit[at], g[i].kind, g[i].unit.p, g[i].unit.n));
		TEST_MSG("unit %u", (unsigned)i);
	}
	TEST_CHECK(index_of(r1, sizeof r1) < index_of(r2, sizeof r2) && index_of(r2, sizeof r2) < index_of(r3, sizeof r3));
	i = index_of(cat(u1, sizeof u1, u2, sizeof u2), sizeof u1 + sizeof u2);
	TEST_CHECK(i < UNITS && g_seen.unit[i].kind == KPNP_GB_LEGACY && i < index_of(u3, sizeof u3));
	TEST_CHECK(krepl_close(&g_r));
}

/* 9.2, 9.3, REQ-LEGACY-002: the units of one type sent one way between two polls reach the client as one body, in
   the order of the calls; a unit of the other type between them parts them: L1, L2, G1, G2, L3 sent reliably are
   three events, L1 L2, then G1 G2, then L3. */
static void joined_units_one_event_a_batch(void)
{
	static const uint8_t l1[] = {12u, '1', 0u};
	static const uint8_t l2[] = {17u, '2', 0u};
	static const uint8_t g1[] = {1u, 10u};
	static const uint8_t g2[] = {2u, 0x98u, 0x04u};
	static const uint8_t l3[] = {5u, '3', 0u};
	const kpnp_game_bytes g[] = {unit_of(KPNP_GB_LEGACY, l1, sizeof l1, true),
		unit_of(KPNP_GB_LEGACY, l2, sizeof l2, true), unit_of(KPNP_GB_GAMEDATA, g1, sizeof g1, true),
		unit_of(KPNP_GB_GAMEDATA, g2, sizeof g2, true), unit_of(KPNP_GB_LEGACY, l3, sizeof l3, true)};
	size_t i;

	TEST_ASSERT(open_pair());
	for (i = 0u; i < sizeof g / sizeof g[0]; i++) {
		TEST_CHECK(kpnp_server_game_bytes(g_r.s.s, g_r.cid, &g[i]) == KPNP_OK);
		TEST_MSG("unit %u", (unsigned)i);
	}
	pump(&g_r, 20u);
	TEST_CHECK(g_seen.units == 3u && !g_seen.client_closed);
	TEST_CHECK(got(&g_seen.unit[0], KPNP_GB_LEGACY, cat(l1, sizeof l1, l2, sizeof l2), sizeof l1 + sizeof l2));
	TEST_CHECK(got(&g_seen.unit[1], KPNP_GB_GAMEDATA, cat(g1, sizeof g1, g2, sizeof g2), sizeof g1 + sizeof g2));
	TEST_CHECK(got(&g_seen.unit[2], KPNP_GB_LEGACY, l3, sizeof l3));
	TEST_CHECK(krepl_close(&g_r));
}

/* 9.2, 9.3: a unit whose first byte is 9 closes the connection with reason 0, and 10 with reason 6, LEGACY and
   GAMEDATA (its first item holding the number) alike; the call returns KPNP_OK, the client reads the reason, and
   the server's connection ends. */
static void first_byte_9_and_10_close(void)
{
	static const uint8_t nine[] = {9u};
	static const uint8_t ten[] = {10u, 0u};
	static const uint8_t gd_nine[] = {1u, 18u}; /* kind 1, 9 */
	const kpnp_game_bytes g[] = {unit_of(KPNP_GB_LEGACY, nine, sizeof nine, true),
		unit_of(KPNP_GB_LEGACY, ten, sizeof ten, false), unit_of(KPNP_GB_GAMEDATA, gd_nine, sizeof gd_nine, true)};
	const uint64_t reason[] = {KPNP_CLOSE_FINISHED, KPNP_CLOSE_RESTART, KPNP_CLOSE_FINISHED};
	size_t i;

	for (i = 0u; i < 3u; i++) {
		TEST_ASSERT(open_pair());
		TEST_CHECK(kpnp_server_game_bytes(g_r.s.s, g_r.cid, &g[i]) == KPNP_OK);
		pump(&g_r, 20u);
		TEST_CHECK(g_seen.client_closed && g_seen.client_reason == reason[i]);
		TEST_CHECK(g_seen.server_closed && g_seen.units == 0u);
		TEST_CHECK(kpnp_server_game_bytes(g_r.s.s, g_r.cid, &g[i]) == KPNP_E_CLOSED);
		TEST_CHECK(krepl_close(&g_r));
		TEST_MSG("unit %u", (unsigned)i);
	}
}

/* 9.2, 9.3, REQ-LEGACY-001: a unit whose first byte 9.2 does not list, LEGACY or GAMEDATA, is not sent:
   KPNP_E_INVALID, reported as KPNP_DIAG_UNIT_REFUSED, and the connection lives on. */
static void unlisted_refused_and_reported(void)
{
	static const uint8_t eight[] = {8u, 1u};
	static const uint8_t gd_eight[] = {3u, 16u}; /* kind 3, 8 */
	static const uint8_t fine[] = {12u, 'x', 0u};
	kpnp_game_bytes g = unit_of(KPNP_GB_LEGACY, eight, sizeof eight, true);

	TEST_ASSERT(open_pair());
	TEST_CHECK(kpnp_server_game_bytes(g_r.s.s, g_r.cid, &g) == KPNP_E_INVALID);
	pump(&g_r, 110u); /* past the second within which a diagnostic is given once */
	g = unit_of(KPNP_GB_GAMEDATA, gd_eight, sizeof gd_eight, true);
	TEST_CHECK(kpnp_server_game_bytes(g_r.s.s, g_r.cid, &g) == KPNP_E_INVALID);
	g = unit_of(KPNP_GB_LEGACY, fine, sizeof fine, true);
	TEST_CHECK(kpnp_server_game_bytes(g_r.s.s, g_r.cid, &g) == KPNP_OK);
	pump(&g_r, 20u);
	TEST_CHECK(g_seen.refused == 2u && !g_seen.client_closed && !g_seen.server_closed);
	TEST_CHECK(g_seen.units == 1u && got(&g_seen.unit[0], KPNP_GB_LEGACY, fine, sizeof fine));
	TEST_CHECK(krepl_close(&g_r));
}

/* 9.2, 9.4, 16: a stuffed text whose command has an empty arg is no sign-on text: "disconnect" (an arg of none,
   REQ-REG-003) and "cmd" alone (no further word, REQ-REG-009) are sent reliably as LEGACY, the call returns KPNP_OK
   with nothing refused, and the client gets each unit whole. */
static void stuffed_empty_arg_sent(void)
{
	static const uint8_t disconnect[] = {13u, 'd', 'i', 's', 'c', 'o', 'n', 'n', 'e', 'c', 't', 0u};
	static const uint8_t cmd_alone[] = {13u, 'c', 'm', 'd', 0u};
	const kpnp_game_bytes g[] = {unit_of(KPNP_GB_LEGACY, disconnect, sizeof disconnect, true),
		unit_of(KPNP_GB_LEGACY, cmd_alone, sizeof cmd_alone, true)};
	size_t i;

	for (i = 0u; i < sizeof g / sizeof g[0]; i++) {
		TEST_ASSERT(open_pair());
		TEST_CHECK(kpnp_server_game_bytes(g_r.s.s, g_r.cid, &g[i]) == KPNP_OK);
		pump(&g_r, 20u);
		TEST_CHECK(g_seen.refused == 0u && !g_seen.client_closed && !g_seen.server_closed);
		TEST_CHECK(g_seen.units == 1u && got(&g_seen.unit[0], KPNP_GB_LEGACY, g[i].unit.p, g[i].unit.n));
		TEST_CHECK(krepl_close(&g_r));
		TEST_MSG("unit %u", (unsigned)i);
	}
}

/* The LEGACY messages in the datagrams the server gives c now, sent directly (not in stream 0). */
static size_t direct_legacy(kpnp_conn_id c)
{
	sh_out o;
	size_t n = 0u;
	size_t k;

	for (k = 0u; k < 64u && sh_poll(&g_h, c, &o) == KPNP_OK; k++) {
		n += sh_count(&o, c, KPNP_MSG_LEGACY);
	}
	return n;
}

/* 11.1, REQ-SIGNON-002: after READY and before ENTER an unreliable unit is not sent at all, and a reliable one goes
   on stream 0 after READY; after ENTER an unreliable unit goes directly in a datagram. */
static void no_unreliable_bytes_before_enter(void)
{
	static const uint8_t u[] = {12u, 'h', 'i', 0u};
	kpnp_game_bytes g = unit_of(KPNP_GB_LEGACY, u, sizeof u, false);
	uint64_t types[32];
	uint64_t serial = 0u;
	sh_client c;
	size_t n;
	size_t i;
	size_t ready = 32u;

	memset(&c, 0, sizeof c);
	memset(&g_s0, 0, sizeof g_s0);
	sh_config(&g_h, 1u);
	TEST_ASSERT(sh_create(&g_h, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_classes_min(&g_h) == KPNP_OK);
	TEST_ASSERT(sh_connected(&g_h, &c, 1u, 1000u) == KPNP_OK);
	TEST_ASSERT(kpnp_server_level(g_h.s, c.cid, kpnp_entity_of(1u)) == KPNP_OK);
	sh_s0_collect(&g_h, c.cid, &g_s0);
	TEST_CHECK(kpnp_server_game_bytes(g_h.s, c.cid, &g) == KPNP_OK);
	TEST_CHECK(direct_legacy(c.cid) == 0u);
	g.reliable = 1u;
	TEST_CHECK(kpnp_server_game_bytes(g_h.s, c.cid, &g) == KPNP_OK);
	sh_s0_collect(&g_h, c.cid, &g_s0);
	n = sh_s0_messages(&g_s0, types, 32u, &serial);
	for (i = 0u; i < n && i < 32u; i++) {
		ready = types[i] == KPNP_MSG_READY ? i : ready;
	}
	TEST_CHECK(n >= 2u && n <= 32u && ready < n - 1u && types[n - 1u] == KPNP_MSG_LEGACY);
	TEST_CHECK(sh_send(&g_h, &c, KPNP_MSG_ENTER, "\x01", 1u) == KPNP_OK);
	(void)sh_drain(&g_h, 0u);
	g.reliable = 0u;
	TEST_CHECK(kpnp_server_game_bytes(g_h.s, c.cid, &g) == KPNP_OK);
	TEST_CHECK(direct_legacy(c.cid) == 1u);
	TEST_CHECK(sh_destroy(&g_h));
}

/* KPNP_E_STATE before the connection is sent the current level, pending or active; KPNP_E_CLOSED for an id that
   names no connection. */
static void state_before_level_and_closed(void)
{
	static const uint8_t u[] = {12u, 0u};
	const kpnp_game_bytes g = unit_of(KPNP_GB_LEGACY, u, sizeof u, true);
	sh_client p;
	sh_client c;

	memset(&p, 0, sizeof p);
	memset(&c, 0, sizeof c);
	sh_config(&g_h, 2u);
	TEST_ASSERT(sh_create(&g_h, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_ASSERT(sh_classes_min(&g_h) == KPNP_OK);
	TEST_ASSERT(sh_accept(&g_h, &p, 2u, 1000u) == KPNP_OK);
	TEST_CHECK(kpnp_server_game_bytes(g_h.s, p.cid, &g) == KPNP_E_STATE);
	TEST_ASSERT(sh_connected(&g_h, &c, 1u, 1000u) == KPNP_OK);
	TEST_CHECK(kpnp_server_game_bytes(g_h.s, c.cid, &g) == KPNP_E_STATE);
	TEST_CHECK(kpnp_server_game_bytes(g_h.s, kpnp_conn_id_of(0x7777u), &g) == KPNP_E_CLOSED);
	TEST_CHECK(sh_level(&g_h, KPNP_LEVEL_OPEN) == KPNP_OK && sh_classes_min(&g_h) == KPNP_OK);
	TEST_CHECK(kpnp_server_level(g_h.s, c.cid, kpnp_entity_of(1u)) == KPNP_OK);
	TEST_CHECK(kpnp_server_game_bytes(g_h.s, c.cid, &g) == KPNP_OK);
	TEST_CHECK(sh_level(&g_h, KPNP_LEVEL_OPEN) == KPNP_OK);
	TEST_CHECK(kpnp_server_game_bytes(g_h.s, c.cid, &g) == KPNP_E_STATE);
	TEST_CHECK(sh_destroy(&g_h));
}

TEST_LIST = {
	{"units_reach_client_in_order", units_reach_client_in_order},
	{"joined_units_one_event_a_batch", joined_units_one_event_a_batch},
	{"first_byte_9_and_10_close", first_byte_9_and_10_close},
	{"unlisted_refused_and_reported", unlisted_refused_and_reported},
	{"stuffed_empty_arg_sent", stuffed_empty_arg_sent},
	{"no_unreliable_bytes_before_enter", no_unreliable_bytes_before_enter},
	{"state_before_level_and_closed", state_before_level_and_closed},
	{NULL, NULL}
};
