/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.signon: the level sign-on state machine (sm/kpnp_signon.h; 4.5, 7.1, 7.2, 11.1, 11.2), white-box. Each case
   drives the phases with the calls a session makes and checks results, diagnostic codes and the send gates. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_count.h"
#include "base/kpnp_names.h"
#include "kpnp/diag.h"
#include "kpnp_test_arena.h"
#include "sm/kpnp_signon.h"

#define ARENA_BYTES 4096u
#define NO_DIAG 0u
#define STALE 99u /* a value no call leaves in *diag, to show that a call set it */

static uint8_t g_storage[ARENA_BYTES];
static kpnp_arena g_arena;

static void arena_of(size_t bytes)
{
	kpnp_arena_config c = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_storage, bytes), NULL);

	kpnp_test_arena_start(&g_arena);
	TEST_ASSERT(kpnp_arena_init(&g_arena, &c) == KPNP_OK);
}

static kpnp_level_serial ser(uint64_t v)
{
	return kpnp_level_serial_of(v);
}

static kpnp_gamedir dir(const char *text)
{
	kpnp_gamedir g;

	TEST_ASSERT(kpnp_gamedir_parse(kpnp_span_of(text, strlen(text)), &g) == KPNP_OK);
	return g;
}

static kpnp_signon *fresh(kpnp_reg_from side)
{
	kpnp_signon *s = NULL;

	arena_of(sizeof g_storage);
	TEST_ASSERT(kpnp_signon_create(&g_arena, side, &s) == KPNP_OK);
	TEST_ASSERT(s != NULL);
	return s;
}

/* Both HELLOs done, in the order the side meets them. */
static kpnp_signon *connected(kpnp_reg_from side)
{
	kpnp_signon *s = fresh(side);
	uint32_t diag = STALE;

	if (side == KPNP_FROM_CLIENT) {
		TEST_ASSERT(kpnp_signon_on_own_hello(s) == KPNP_OK);
	}
	TEST_ASSERT(kpnp_signon_on_peer_hello(s, &diag) == KPNP_OK && diag == NO_DIAG);
	if (side == KPNP_FROM_SERVER) {
		TEST_ASSERT(kpnp_signon_on_own_hello(s) == KPNP_OK);
	}
	TEST_ASSERT(kpnp_signon_phase_of(s) == KPNP_PHASE_CONNECTED);
	return s;
}

static kpnp_result level(kpnp_signon *s, uint64_t serial, const char *game, uint32_t *diag)
{
	kpnp_gamedir g = dir(game);

	*diag = STALE;
	return kpnp_signon_on_level(s, ser(serial), &g, diag);
}

static void level_ok(kpnp_signon *s, uint64_t serial)
{
	uint32_t diag;

	TEST_ASSERT(level(s, serial, "main", &diag) == KPNP_OK && diag == NO_DIAG);
}

static kpnp_result ready(kpnp_signon *s, uint64_t serial, uint32_t *diag)
{
	*diag = STALE;
	return kpnp_signon_on_ready(s, ser(serial), diag);
}

static kpnp_result enter(kpnp_signon *s, uint64_t serial, uint32_t *diag)
{
	*diag = STALE;
	return kpnp_signon_on_enter(s, ser(serial), diag);
}

static void classes(kpnp_signon *s)
{
	kpnp_signon_note_class(s, KPNP_KIND_PLAYER);
	kpnp_signon_note_class(s, KPNP_KIND_INPUT);
}

/* LEVEL serial with its classes and READY, done. */
static void level_ready(kpnp_signon *s, uint64_t serial)
{
	uint32_t diag;

	level_ok(s, serial);
	classes(s);
	TEST_ASSERT(ready(s, serial, &diag) == KPNP_OK && diag == NO_DIAG);
	TEST_ASSERT(kpnp_signon_phase_of(s) == KPNP_PHASE_READY);
}

/* ---- HELLO (4.5) ---- */

/* 4.5, REQ-HELLO-017: before the peer's HELLO, any other first message on stream 0 is a protocol error. */
static void hello_first_required(void)
{
	static const kpnp_reg_from sides[] = {KPNP_FROM_CLIENT, KPNP_FROM_SERVER};
	static const uint64_t others[] = {KPNP_MSG_PARAM, KPNP_MSG_LEVEL, KPNP_MSG_ENTER, KPNP_MSG_COMMAND};
	size_t i;
	size_t j;
	uint32_t diag;

	for (i = 0u; i < COUNT_OF(sides); i++) {
		kpnp_signon *s = fresh(sides[i]);

		if (sides[i] == KPNP_FROM_CLIENT) {
			TEST_CHECK(kpnp_signon_on_own_hello(s) == KPNP_OK);
		}
		for (j = 0u; j < COUNT_OF(others); j++) {
			diag = STALE;
			TEST_CHECK(kpnp_signon_rx_s0_check(s, kpnp_msg_type_of(others[j]), &diag) == KPNP_E_PROTOCOL);
			TEST_CHECK(diag == KPNP_DIAG_HELLO_FIRST);
		}
		diag = STALE;
		TEST_CHECK(kpnp_signon_rx_s0_check(s, kpnp_msg_type_of(KPNP_MSG_HELLO), &diag) == KPNP_OK);
		TEST_CHECK(diag == NO_DIAG);
		TEST_CHECK(kpnp_signon_on_peer_hello(s, &diag) == KPNP_OK);
		TEST_CHECK(kpnp_signon_rx_s0_check(s, kpnp_msg_type_of(KPNP_MSG_PARAM), &diag) == KPNP_OK);
		TEST_CHECK(diag == NO_DIAG);
	}
}

/* 4.5, REQ-HELLO-019: a second HELLO is a protocol error, both at the stream 0 check and as a second peer HELLO;
   this side's own HELLO is queued once. */
static void hello_second_refused(void)
{
	kpnp_signon *s = connected(KPNP_FROM_SERVER);
	uint32_t diag = STALE;

	TEST_CHECK(kpnp_signon_rx_s0_check(s, kpnp_msg_type_of(KPNP_MSG_HELLO), &diag) == KPNP_E_PROTOCOL);
	TEST_CHECK(diag == KPNP_DIAG_HELLO_SECOND);
	diag = STALE;
	TEST_CHECK(kpnp_signon_on_peer_hello(s, &diag) == KPNP_E_PROTOCOL);
	TEST_CHECK(diag == KPNP_DIAG_HELLO_SECOND);
	TEST_CHECK(kpnp_signon_on_own_hello(s) == KPNP_E_STATE);
	TEST_CHECK(kpnp_signon_phase_of(s) == KPNP_PHASE_CONNECTED);
}

/* 4.5, REQ-HELLO-016: the gate for this side's stream 0 sends opens with its own HELLO. The server, which answers
   the client's HELLO, stays in INIT until its own is queued, and no level can start before. */
static void own_hello_gate(void)
{
	kpnp_signon *s = fresh(KPNP_FROM_SERVER);
	uint32_t diag = STALE;

	TEST_CHECK(!kpnp_signon_own_hello_sent(s));
	TEST_CHECK(kpnp_signon_on_peer_hello(s, &diag) == KPNP_OK);
	TEST_CHECK(!kpnp_signon_own_hello_sent(s));
	TEST_CHECK(kpnp_signon_phase_of(s) == KPNP_PHASE_INIT);
	TEST_CHECK(level(s, 1u, "main", &diag) == KPNP_E_STATE);
	TEST_CHECK(kpnp_signon_serial(s).v == 0u && kpnp_signon_levels_count(s) == 0u);
	TEST_CHECK(kpnp_signon_on_own_hello(s) == KPNP_OK);
	TEST_CHECK(kpnp_signon_own_hello_sent(s));
	TEST_CHECK(kpnp_signon_phase_of(s) == KPNP_PHASE_CONNECTED);

	s = fresh(KPNP_FROM_CLIENT);
	TEST_CHECK(!kpnp_signon_own_hello_sent(s));
	TEST_CHECK(kpnp_signon_on_own_hello(s) == KPNP_OK);
	TEST_CHECK(kpnp_signon_own_hello_sent(s));
	TEST_CHECK(kpnp_signon_phase_of(s) == KPNP_PHASE_INIT);
	TEST_CHECK(kpnp_signon_on_peer_hello(s, &diag) == KPNP_OK);
	TEST_CHECK(kpnp_signon_phase_of(s) == KPNP_PHASE_CONNECTED);
	TEST_CHECK(!kpnp_signon_own_hello_sent(NULL));
}

/* ---- LEVEL (7.1) ---- */

/* 7.1, REQ-LEVEL-007: the first serial is 1 and each next one more; 0, an equal serial and a jump are protocol
   errors that change nothing. The server's own LEVEL with such a serial is the caller's mistake. */
static void level_serial_succession(void)
{
	static const uint64_t bad_first[] = {0u, 2u, UINT64_MAX};
	static const uint64_t bad_next[] = {0u, 1u, 3u};
	kpnp_signon *s = connected(KPNP_FROM_CLIENT);
	uint32_t diag;
	size_t i;

	for (i = 0u; i < COUNT_OF(bad_first); i++) {
		TEST_CHECK(level(s, bad_first[i], "main", &diag) == KPNP_E_PROTOCOL);
		TEST_CHECK(diag == KPNP_DIAG_LEVEL_SERIAL);
	}
	TEST_CHECK(kpnp_signon_phase_of(s) == KPNP_PHASE_CONNECTED && kpnp_signon_levels_count(s) == 0u);
	level_ok(s, 1u);
	for (i = 0u; i < COUNT_OF(bad_next); i++) {
		TEST_CHECK(level(s, bad_next[i], "main", &diag) == KPNP_E_PROTOCOL);
		TEST_CHECK(diag == KPNP_DIAG_LEVEL_SERIAL);
	}
	TEST_CHECK(kpnp_signon_serial(s).v == 1u && kpnp_signon_levels_count(s) == 1u);
	level_ok(s, 2u);
	TEST_CHECK(kpnp_signon_serial(s).v == 2u && kpnp_signon_phase_of(s) == KPNP_PHASE_DECLARING);

	s = connected(KPNP_FROM_SERVER);
	TEST_CHECK(level(s, 2u, "main", &diag) == KPNP_E_INVALID);
	TEST_CHECK(diag == KPNP_DIAG_LEVEL_SERIAL && kpnp_signon_levels_count(s) == 0u);
	level_ok(s, 1u);
	TEST_CHECK(level(s, 1u, "main", &diag) == KPNP_E_INVALID);
	TEST_CHECK(diag == KPNP_DIAG_LEVEL_SERIAL && kpnp_signon_serial(s).v == 1u);
}

/* 13: a demo reader takes the first LEVEL's serial as it stands, whatever it is other than zero; the serial after
   that follows 7.1, and a reader can no longer be set once a LEVEL has been taken. A server's sign-on is no reader's. */
static void reader_first_serial(void)
{
	kpnp_signon *s = connected(KPNP_FROM_CLIENT);
	uint32_t diag;

	TEST_CHECK(kpnp_signon_set_reader(NULL) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_signon_set_reader(s) == KPNP_OK);
	TEST_CHECK(level(s, 0u, "main", &diag) == KPNP_E_PROTOCOL && diag == KPNP_DIAG_LEVEL_SERIAL);
	TEST_CHECK(kpnp_signon_levels_count(s) == 0u);
	level_ok(s, 7u);
	TEST_CHECK(kpnp_signon_serial(s).v == 7u && kpnp_signon_levels_count(s) == 1u);
	TEST_CHECK(kpnp_signon_set_reader(s) == KPNP_E_STATE);
	TEST_CHECK(level(s, 9u, "main", &diag) == KPNP_E_PROTOCOL && diag == KPNP_DIAG_LEVEL_SERIAL);
	TEST_CHECK(level(s, 7u, "main", &diag) == KPNP_E_PROTOCOL && diag == KPNP_DIAG_LEVEL_SERIAL);
	level_ok(s, 8u);
	TEST_CHECK(kpnp_signon_serial(s).v == 8u);

	s = connected(KPNP_FROM_CLIENT);
	level_ok(s, 1u); /* not a reader: LEVEL 1 stays the first */
	TEST_CHECK(kpnp_signon_set_reader(s) == KPNP_E_STATE);
	s = connected(KPNP_FROM_CLIENT);
	TEST_CHECK(level(s, 7u, "main", &diag) == KPNP_E_PROTOCOL && diag == KPNP_DIAG_LEVEL_SERIAL);
}

/* 7.1, REQ-LEVEL-004, REQ-LEVEL-014: every LEVEL of a connection names the first one's game directory. A client
   refuses another; the server's own LEVEL with another is the caller's mistake. Letter case counts. */
static void level_gamedir_invariant(void)
{
	kpnp_signon *s = connected(KPNP_FROM_CLIENT);
	uint32_t diag;

	TEST_CHECK(level(s, 1u, "main", &diag) == KPNP_OK);
	TEST_CHECK(level(s, 2u, "other", &diag) == KPNP_E_PROTOCOL);
	TEST_CHECK(diag == KPNP_DIAG_LEVEL_GAMEDIR);
	TEST_CHECK(level(s, 2u, "Main", &diag) == KPNP_E_PROTOCOL);
	TEST_CHECK(diag == KPNP_DIAG_LEVEL_GAMEDIR);
	TEST_CHECK(kpnp_signon_serial(s).v == 1u && kpnp_signon_levels_count(s) == 1u);
	TEST_CHECK(level(s, 2u, "main", &diag) == KPNP_OK && diag == NO_DIAG);

	s = connected(KPNP_FROM_SERVER);
	TEST_CHECK(level(s, 1u, "crime", &diag) == KPNP_OK);
	TEST_CHECK(level(s, 2u, "main", &diag) == KPNP_E_INVALID);
	TEST_CHECK(diag == KPNP_DIAG_LEVEL_GAMEDIR && kpnp_signon_serial(s).v == 1u);
	TEST_CHECK(level(s, 2u, "crime", &diag) == KPNP_OK);
}

/* ---- READY (7.2, 11.1) ---- */

/* 11.1, REQ-SIGNON-005: a client ignores a READY of another serial, and tests the serial before the classes: with
   no class declared, a stale READY is ignored, not refused. */
static void ready_wrong_serial_ignored_before_classes(void)
{
	static const uint64_t others[] = {0u, 2u, 3u};
	kpnp_signon *s = connected(KPNP_FROM_CLIENT);
	uint32_t diag;
	size_t i;

	level_ok(s, 1u);
	for (i = 0u; i < COUNT_OF(others); i++) {
		TEST_CHECK(ready(s, others[i], &diag) == KPNP_DISCARDED);
		TEST_CHECK(diag == KPNP_DIAG_STALE_SIGNON);
	}
	TEST_CHECK(kpnp_signon_phase_of(s) == KPNP_PHASE_DECLARING);
	TEST_CHECK(ready(s, 1u, &diag) == KPNP_E_PROTOCOL && diag == KPNP_DIAG_READY_CLASSES);
}

/* 7.2, REQ-CLASS-017, REQ-CLASS-018: READY needs one kind 4 class and at least one of kind 2; other kinds do not
   count, and the counts start again at each LEVEL. A repeated READY is ignored. The server's own READY without
   them is the caller's mistake. */
static void ready_needs_kind2_and_kind4(void)
{
	kpnp_signon *s = connected(KPNP_FROM_CLIENT);
	uint32_t diag;

	level_ok(s, 1u);
	kpnp_signon_note_class(s, KPNP_KIND_ENTITY);
	kpnp_signon_note_class(s, KPNP_KIND_EVENT);
	kpnp_signon_note_class(s, KPNP_KIND_CLIENT_EVENT);
	kpnp_signon_note_class(s, KPNP_KIND_INPUT);
	TEST_CHECK(ready(s, 1u, &diag) == KPNP_E_PROTOCOL && diag == KPNP_DIAG_READY_CLASSES);
	TEST_CHECK(kpnp_signon_phase_of(s) == KPNP_PHASE_DECLARING);

	level_ok(s, 2u);
	kpnp_signon_note_class(s, KPNP_KIND_PLAYER);
	kpnp_signon_note_class(s, KPNP_KIND_PLAYER);
	TEST_CHECK(ready(s, 2u, &diag) == KPNP_E_PROTOCOL && diag == KPNP_DIAG_READY_CLASSES);
	kpnp_signon_note_class(s, KPNP_KIND_INPUT);
	TEST_CHECK(ready(s, 2u, &diag) == KPNP_OK && diag == NO_DIAG);
	TEST_CHECK(kpnp_signon_phase_of(s) == KPNP_PHASE_READY);
	TEST_CHECK(ready(s, 2u, &diag) == KPNP_DISCARDED && diag == KPNP_DIAG_STALE_SIGNON);
	TEST_CHECK(kpnp_signon_phase_of(s) == KPNP_PHASE_READY);

	level_ok(s, 3u);
	kpnp_signon_note_class(s, KPNP_KIND_INPUT);
	TEST_CHECK(ready(s, 3u, &diag) == KPNP_E_PROTOCOL && diag == KPNP_DIAG_READY_CLASSES);

	s = connected(KPNP_FROM_SERVER);
	level_ok(s, 1u);
	kpnp_signon_note_class(s, KPNP_KIND_PLAYER);
	TEST_CHECK(ready(s, 1u, &diag) == KPNP_E_STATE && diag == KPNP_DIAG_READY_CLASSES);
	kpnp_signon_note_class(s, KPNP_KIND_INPUT);
	TEST_CHECK(ready(s, 2u, &diag) == KPNP_E_INVALID);
	TEST_CHECK(ready(s, 1u, &diag) == KPNP_OK && kpnp_signon_phase_of(s) == KPNP_PHASE_READY);
	TEST_CHECK(ready(s, 1u, &diag) == KPNP_E_STATE);
}

/* 7.2, REQ-CLASS-017, REQ-CLASS-018: the rule by the counts, as a server's level is judged before it is sent: a
   class of kind 4 and at least one of kind 2. */
static void classes_ready_by_counts(void)
{
	TEST_CHECK(!kpnp_signon_classes_ready(0u, 0u));
	TEST_CHECK(!kpnp_signon_classes_ready(1u, 0u) && !kpnp_signon_classes_ready(UINT64_MAX, 0u));
	TEST_CHECK(!kpnp_signon_classes_ready(0u, 1u));
	TEST_CHECK(kpnp_signon_classes_ready(1u, 1u) && kpnp_signon_classes_ready(3u, 1u));
}

/* ---- ENTER (11.1) ---- */

/* 11.1, REQ-SIGNON-006: the server ignores an ENTER of another serial, in any phase, and a repeated one. */
static void enter_wrong_serial_ignored(void)
{
	static const uint64_t others[] = {0u, 2u, UINT64_MAX};
	kpnp_signon *s = connected(KPNP_FROM_SERVER);
	uint32_t diag;
	size_t i;

	level_ok(s, 1u);
	for (i = 0u; i < COUNT_OF(others); i++) {
		TEST_CHECK(enter(s, others[i], &diag) == KPNP_DISCARDED);
		TEST_CHECK(diag == KPNP_DIAG_STALE_SIGNON);
	}
	classes(s);
	TEST_CHECK(ready(s, 1u, &diag) == KPNP_OK);
	for (i = 0u; i < COUNT_OF(others); i++) {
		TEST_CHECK(enter(s, others[i], &diag) == KPNP_DISCARDED);
		TEST_CHECK(diag == KPNP_DIAG_STALE_SIGNON);
	}
	TEST_CHECK(kpnp_signon_phase_of(s) == KPNP_PHASE_READY);
	TEST_CHECK(enter(s, 1u, &diag) == KPNP_OK && diag == NO_DIAG);
	TEST_CHECK(kpnp_signon_phase_of(s) == KPNP_PHASE_PLAYING);
	TEST_CHECK(enter(s, 1u, &diag) == KPNP_DISCARDED && diag == KPNP_DIAG_STALE_SIGNON);
	TEST_CHECK(kpnp_signon_phase_of(s) == KPNP_PHASE_PLAYING);
}

/* 11.1, REQ-SIGNON-007: an ENTER with the right serial before the server sent READY is a protocol error while the
   level is declared. Before any LEVEL no serial is current (6.5: no level has the serial zero), so ENTER 0 is
   ignored as any other serial is. */
static void enter_before_ready_refused(void)
{
	kpnp_signon *s = connected(KPNP_FROM_SERVER);
	uint32_t diag;

	TEST_CHECK(enter(s, 0u, &diag) == KPNP_DISCARDED && diag == KPNP_DIAG_STALE_SIGNON);
	TEST_CHECK(kpnp_signon_phase_of(s) == KPNP_PHASE_CONNECTED);
	level_ok(s, 1u);
	classes(s);
	TEST_CHECK(enter(s, 1u, &diag) == KPNP_E_PROTOCOL && diag == KPNP_DIAG_ENTER_EARLY);
	TEST_CHECK(kpnp_signon_phase_of(s) == KPNP_PHASE_DECLARING);
}

/* 6.5, 11.1, REQ-SIGNON-005, REQ-SIGNON-006: no level has the serial zero, so before the first LEVEL a READY 0 or
   ENTER 0 that arrives is ignored, and this side's own is the caller's mistake (KPNP_E_INVALID); nothing changes. */
static void serial_zero_before_any_level(void)
{
	kpnp_signon *s = connected(KPNP_FROM_CLIENT);
	uint32_t diag;

	TEST_CHECK(ready(s, 0u, &diag) == KPNP_DISCARDED && diag == KPNP_DIAG_STALE_SIGNON);
	TEST_CHECK(enter(s, 0u, &diag) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_signon_phase_of(s) == KPNP_PHASE_CONNECTED);

	s = connected(KPNP_FROM_SERVER);
	classes(s);
	TEST_CHECK(ready(s, 0u, &diag) == KPNP_E_INVALID);
	TEST_CHECK(enter(s, 0u, &diag) == KPNP_DISCARDED && diag == KPNP_DIAG_STALE_SIGNON);
	TEST_CHECK(kpnp_signon_phase_of(s) == KPNP_PHASE_CONNECTED && kpnp_signon_levels_count(s) == 0u);
}

/* 11.1, REQ-SIGNON-003: a client may send ENTER only after it read the READY of the current level, and only with
   its serial; its own ENTER out of turn is the caller's mistake, never a protocol error. */
static void client_enter_gate(void)
{
	kpnp_signon *s = connected(KPNP_FROM_CLIENT);
	uint32_t diag;

	TEST_CHECK(!kpnp_signon_may_send_enter(s, ser(0u)));
	TEST_CHECK(enter(s, 0u, &diag) == KPNP_E_INVALID);
	level_ok(s, 1u);
	classes(s);
	TEST_CHECK(!kpnp_signon_may_send_enter(s, ser(1u)));
	TEST_CHECK(enter(s, 1u, &diag) == KPNP_E_STATE);
	TEST_CHECK(ready(s, 1u, &diag) == KPNP_OK);
	TEST_CHECK(kpnp_signon_may_send_enter(s, ser(1u)));
	TEST_CHECK(!kpnp_signon_may_send_enter(s, ser(2u)) && !kpnp_signon_may_send_enter(s, ser(0u)));
	TEST_CHECK(enter(s, 2u, &diag) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_signon_phase_of(s) == KPNP_PHASE_READY);
	TEST_CHECK(enter(s, 1u, &diag) == KPNP_OK && kpnp_signon_phase_of(s) == KPNP_PHASE_PLAYING);
	TEST_CHECK(!kpnp_signon_may_send_enter(s, ser(1u)));
	TEST_CHECK(enter(s, 1u, &diag) == KPNP_E_STATE);
}

/* 7.1, 11.2, REQ-SIGNON-005, REQ-SIGNON-006: each LEVEL moves the current serial on and counts one level; after
   a level change, the READY and ENTER of the level before are discarded by their serial. */
static void counters(void)
{
	kpnp_signon *s = connected(KPNP_FROM_SERVER);
	kpnp_gamedir g = dir("main");
	uint32_t diag;

	TEST_CHECK(kpnp_signon_serial(s).v == 0u && kpnp_signon_levels_count(s) == 0u);
	level_ready(s, 1u);
	TEST_CHECK(enter(s, 1u, &diag) == KPNP_OK);
	TEST_CHECK(kpnp_signon_on_level(s, ser(2u), &g, &diag) == KPNP_OK);
	TEST_CHECK(kpnp_signon_serial(s).v == 2u && kpnp_signon_levels_count(s) == 2u);
	TEST_CHECK(enter(s, 1u, &diag) == KPNP_DISCARDED && diag == KPNP_DIAG_STALE_SIGNON);
	TEST_CHECK(kpnp_signon_phase_of(s) == KPNP_PHASE_DECLARING);

	s = connected(KPNP_FROM_CLIENT);
	level_ready(s, 1u);
	level_ok(s, 2u);
	TEST_CHECK(ready(s, 1u, &diag) == KPNP_DISCARDED && diag == KPNP_DIAG_STALE_SIGNON);
	TEST_CHECK(kpnp_signon_levels_count(s) == 2u);
	TEST_CHECK(kpnp_signon_serial(NULL).v == 0u && kpnp_signon_levels_count(NULL) == 0u);
	TEST_CHECK(kpnp_signon_phase_of(NULL) == KPNP_PHASE_INIT);
}

/* 7.1: the judgement of a LEVEL alone gives on_level's results and changes nothing. */
static void level_check_changes_nothing(void)
{
	kpnp_signon *s = fresh(KPNP_FROM_CLIENT);
	kpnp_gamedir g = dir("main");
	kpnp_gamedir other = dir("other");
	uint32_t diag = STALE;

	TEST_CHECK(kpnp_signon_level_check(s, ser(1u), &g, &diag) == KPNP_E_STATE);
	s = connected(KPNP_FROM_CLIENT);
	TEST_CHECK(kpnp_signon_level_check(s, ser(1u), &g, &diag) == KPNP_OK && diag == NO_DIAG);
	TEST_CHECK(kpnp_signon_level_check(s, ser(2u), &g, &diag) == KPNP_E_PROTOCOL && diag == KPNP_DIAG_LEVEL_SERIAL);
	TEST_CHECK(kpnp_signon_phase_of(s) == KPNP_PHASE_CONNECTED && kpnp_signon_serial(s).v == 0u);
	level_ok(s, 1u);
	TEST_CHECK(kpnp_signon_level_check(s, ser(2u), &other, &diag) == KPNP_E_PROTOCOL);
	TEST_CHECK(diag == KPNP_DIAG_LEVEL_GAMEDIR);
	TEST_CHECK(kpnp_signon_serial(s).v == 1u && kpnp_signon_levels_count(s) == 1u);

	s = connected(KPNP_FROM_SERVER);
	TEST_CHECK(kpnp_signon_level_check(s, ser(2u), &g, &diag) == KPNP_E_INVALID && diag == KPNP_DIAG_LEVEL_SERIAL);
	TEST_CHECK(kpnp_signon_level_check(NULL, ser(1u), &g, &diag) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_signon_level_check(s, ser(1u), NULL, &diag) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_signon_level_check(s, ser(1u), &g, NULL) == KPNP_E_INVALID);
}

/* The state fits an arena of kpnp_signon_need() bytes, at any of 16 places in the storage. */
static void need_holds_the_state(void)
{
	size_t skew;

	for (skew = 0u; skew < 16u; skew++) {
		kpnp_arena_config c = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_storage + skew, kpnp_signon_need()),
			NULL);
		kpnp_signon *s = NULL;

		kpnp_test_arena_start(&g_arena);
		TEST_ASSERT(kpnp_arena_init(&g_arena, &c) == KPNP_OK);
		TEST_CHECK_(kpnp_signon_create(&g_arena, KPNP_FROM_SERVER, &s) == KPNP_OK && s != NULL, "skew %u",
			(unsigned)skew);
	}
}

/* ---- create and arguments ---- */

/* The arena too small: KPNP_E_NOMEM, nothing taken, *out NULL. */
static void create_nomem(void)
{
	kpnp_signon *s = fresh(KPNP_FROM_CLIENT);

	arena_of(8u);
	TEST_CHECK(kpnp_signon_create(&g_arena, KPNP_FROM_SERVER, &s) == KPNP_E_NOMEM);
	TEST_CHECK(s == NULL && kpnp_arena_used(&g_arena) == 0u);
}

static void null_arguments(void)
{
	kpnp_signon *s = NULL;
	kpnp_gamedir g = dir("main");
	uint32_t diag;

	arena_of(sizeof g_storage);
	TEST_CHECK(kpnp_signon_create(NULL, KPNP_FROM_CLIENT, &s) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_signon_create(&g_arena, KPNP_FROM_CLIENT, NULL) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_signon_create(&g_arena, KPNP_FROM_NONE, &s) == KPNP_E_INVALID && s == NULL);
	TEST_CHECK(kpnp_signon_create(&g_arena, KPNP_FROM_EITHER, &s) == KPNP_E_INVALID && s == NULL);
	TEST_CHECK(kpnp_arena_used(&g_arena) == 0u);
	TEST_CHECK(kpnp_signon_rx_s0_check(NULL, kpnp_msg_type_of(KPNP_MSG_HELLO), &diag) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_signon_on_peer_hello(NULL, &diag) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_signon_on_own_hello(NULL) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_signon_on_level(NULL, ser(1u), &g, &diag) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_signon_on_ready(NULL, ser(1u), &diag) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_signon_on_enter(NULL, ser(1u), &diag) == KPNP_E_INVALID);
	kpnp_signon_note_class(NULL, KPNP_KIND_PLAYER);
	s = connected(KPNP_FROM_CLIENT);
	TEST_CHECK(kpnp_signon_rx_s0_check(s, kpnp_msg_type_of(KPNP_MSG_HELLO), NULL) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_signon_on_peer_hello(s, NULL) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_signon_on_level(s, ser(1u), NULL, &diag) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_signon_on_level(s, ser(1u), &g, NULL) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_signon_on_ready(s, ser(1u), NULL) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_signon_on_enter(s, ser(1u), NULL) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_signon_phase_of(s) == KPNP_PHASE_CONNECTED && kpnp_signon_levels_count(s) == 0u);
	TEST_CHECK(!kpnp_signon_may_send_enter(NULL, ser(0u)));
}

/* Before the HELLO exchange is done, no LEVEL, READY or ENTER is taken. */
static void nothing_before_hello(void)
{
	kpnp_signon *s = fresh(KPNP_FROM_CLIENT);
	uint32_t diag;

	TEST_CHECK(kpnp_signon_on_own_hello(s) == KPNP_OK);
	TEST_CHECK(level(s, 1u, "main", &diag) == KPNP_E_STATE);
	TEST_CHECK(ready(s, 0u, &diag) == KPNP_E_STATE);
	TEST_CHECK(enter(s, 0u, &diag) == KPNP_E_STATE);
	TEST_CHECK(kpnp_signon_phase_of(s) == KPNP_PHASE_INIT && kpnp_signon_levels_count(s) == 0u);
}

TEST_LIST = {
	{"hello_first_required", hello_first_required},
	{"hello_second_refused", hello_second_refused},
	{"own_hello_gate", own_hello_gate},
	{"level_serial_succession", level_serial_succession},
	{"reader_first_serial", reader_first_serial},
	{"level_gamedir_invariant", level_gamedir_invariant},
	{"ready_wrong_serial_ignored_before_classes", ready_wrong_serial_ignored_before_classes},
	{"ready_needs_kind2_and_kind4", ready_needs_kind2_and_kind4},
	{"classes_ready_by_counts", classes_ready_by_counts},
	{"enter_wrong_serial_ignored", enter_wrong_serial_ignored},
	{"enter_before_ready_refused", enter_before_ready_refused},
	{"serial_zero_before_any_level", serial_zero_before_any_level},
	{"client_enter_gate", client_enter_gate},
	{"counters", counters},
	{"level_check_changes_nothing", level_check_changes_nothing},
	{"need_holds_the_state", need_holds_the_state},
	{"create_nomem", create_nomem},
	{"null_arguments", null_arguments},
	{"nothing_before_hello", nothing_before_hello},
	{NULL, NULL}
};
