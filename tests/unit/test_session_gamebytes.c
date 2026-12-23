/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.session_gamebytes: the gamebytes area of a session (conn/kpnp_session_gamebytes.h), white-box, through a
   pair of sessions joined in memory: the server's test of each unit (9.2, 9.3), stuffed text of a sign-on (9.4),
   units before ENTER (11.1), room and limits, the units of one way joined until the flush (REQ-LEGACY-002) in the
   order of the calls, across types and event records too, the bytes held, and the client's event of a body. The
   numbers LEGACY lists are written here from 9.2's table, and bodies byte by byte (kpnp_test_body.h). */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_bytes.h"
#include "conn/kpnp_session_events.h"
#include "conn/kpnp_session_gamebytes.h"
#include "kpnp/codec/gamebytes.h"
#include "kpnp/diag.h"
#include "kpnp_test_arena.h"
#include "kpnp_test_body.h"
#include "kpnp_test_session_pair.h"

#define T0 UINT64_C(1000000)
#define BIG_UNIT 32768u
#define EV_CLASS 3u /* a class of kind 3 without fields, the level's third */
#define ENTRY 32u

static kpnp_test_session_pair g_pair;
static kpnp_test_pair_level g_level;
static body g_body;
static uint8_t g_big[BIG_UNIT];
static uint8_t g_block_mem[16384];
static size_t g_block_size = sizeof g_block_mem; /* the block the next level takes */
static kpnp_arena g_block;
static kpnp_rec_ctx g_ctx;
static kpnp_wval g_row[1];

/* What the actions of one call were: the sends in order, and the diagnostics. */
typedef struct taken {
	kpnp_session_action send[4];
	size_t sends;
	uint32_t diag[4];
	size_t diags;
	size_t other;
} taken;

static kpnp_test_pair_side *cli(void)
{
	return &g_pair.client;
}

static kpnp_test_pair_side *srv(void)
{
	return &g_pair.server;
}

static kpnp_msg_type legacy(void)
{
	return kpnp_msg_type_of(KPNP_MSG_LEGACY);
}

static kpnp_msg_type gamedata(void)
{
	return kpnp_msg_type_of(KPNP_MSG_GAMEDATA);
}

/* The unit of type t with room for anything, an unreliable one kept until 5 ms after T0. */
static kpnp_session_unit room_all(kpnp_msg_type t, kpnp_span bytes, bool reliable)
{
	kpnp_session_unit r;

	memset(&r, 0, sizeof r);
	r.type = t;
	r.bytes = bytes;
	r.reliable = reliable;
	r.s0 = UINT64_MAX;
	r.direct = UINT64_MAX;
	r.direct_max = 1100u;
	r.entry = ENTRY;
	r.expires = kpnp_time_of(T0 + 5000u);
	return r;
}

static void connect_with(uint64_t client_max_message)
{
	kpnp_params_config c = kpnp_test_pair_config(KPNP_FROM_CLIENT);
	kpnp_params_config s = kpnp_test_pair_config(KPNP_FROM_SERVER);

	c.own.max_message = client_max_message;
	TEST_ASSERT(kpnp_test_session_pair_connect(&g_pair, &c, &s, kpnp_time_of(T0)) == KPNP_OK);
}

/* The classes of the level by number: 1, 2 and 3 in the order they were added. */
static const kpnp_class *class_of(void *user, kpnp_class_id id)
{
	(void)user;
	return id.v >= 1u && id.v <= g_level.set.class_count ? g_level.classes[id.v - 1u] : NULL;
}

static kpnp_result start_of(void *user, uint32_t start, kpnp_entity e, kpnp_class_id want, kpnp_class_id *cls,
	const kpnp_wval **row)
{
	(void)user;
	(void)start;
	(void)e;
	(void)want;
	(void)cls;
	(void)row;
	return KPNP_EMPTY;
}

static kpnp_result no_table(void *user, kpnp_table_id id, kpnp_tabledef *out)
{
	(void)user;
	(void)id;
	(void)out;
	return KPNP_EMPTY;
}

static const kpnp_table_env g_no_tables = {(uint32_t)sizeof(kpnp_table_env), 0u, NULL, no_table};

/* The server sends level serial (with a class of kind 3) and the client reads it to its READY. block: the server
   gives the level its classes and a block, in which the bodies are joined; without one each unit goes alone. */
static void level_ready_with(uint64_t serial, bool block)
{
	kpnp_arena_config b = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_block_mem, g_block_size), NULL);

	TEST_ASSERT(kpnp_test_pair_level_min(&g_level, serial, "main") == KPNP_OK);
	TEST_ASSERT(kpnp_test_pair_level_class(&g_level, EV_CLASS, KPNP_KIND_EVENT, "MYMOD_ev") == KPNP_OK);
	if (block) {
		kpnp_test_arena_start(&g_block);
		TEST_ASSERT(kpnp_arena_init(&g_block, &b) == KPNP_OK);
		memset(&g_ctx, 0, sizeof g_ctx);
		g_ctx.size = (uint32_t)sizeof g_ctx;
		g_ctx.max_entities = 64u;
		g_ctx.class_of = class_of;
		g_ctx.start_of = start_of;
		g_ctx.input_class = g_level.classes[1];
		TEST_ASSERT(kpnp_session_set_level_ctx(srv()->s, &g_ctx, &g_no_tables) == KPNP_OK);
		TEST_ASSERT(kpnp_session_level_block(srv()->s, &g_block) == KPNP_OK);
	}
	TEST_ASSERT(kpnp_session_send_level(srv()->s, &g_level.set, UINT64_MAX, g_pair.now, NULL) == KPNP_OK);
	kpnp_test_session_pair_pump(&g_pair);
}

static void level_ready(uint64_t serial)
{
	level_ready_with(serial, true);
}

/* The client enters level serial. */
static void enter(uint64_t serial)
{
	TEST_ASSERT(kpnp_session_send_enter(cli()->s, kpnp_level_serial_of(serial), g_pair.now) == KPNP_OK);
	kpnp_test_session_pair_pump(&g_pair);
	kpnp_test_session_pair_clear(&g_pair);
}

static void entered_pair(void)
{
	connect_with(65536u);
	level_ready(1u);
	enter(1u);
}

/* Takes every action the server's session has after a call, keeping the sends and the diagnostics; flush: the
   bodies held are queued first (kpnp_session_flush), as the endpoint does before each poll. */
static taken take_with(bool flush)
{
	taken t;
	kpnp_session_action a;

	memset(&t, 0, sizeof t);
	if (flush) {
		TEST_CHECK(kpnp_session_flush(srv()->s, g_pair.now) == KPNP_OK);
	}
	while (kpnp_session_next_action(srv()->s, &a) == KPNP_OK) {
		if (a.kind == KPNP_SACT_SEND_S0 || a.kind == KPNP_SACT_SEND_DIRECT) {
			if (t.sends < 4u) {
				t.send[t.sends] = a;
			}
			t.sends++;
		} else if (a.kind == KPNP_SACT_DIAG) {
			if (t.diags < 4u) {
				t.diag[t.diags] = a.diag;
			}
			t.diags++;
		} else {
			t.other++;
		}
	}
	return t;
}

/* What a call queued and the flush after it. */
static taken take(void)
{
	return take_with(true);
}

/* What a call queued by itself, the bodies held left held. */
static taken take_now(void)
{
	return take_with(false);
}

static kpnp_session_held held(void)
{
	kpnp_session_held h;

	kpnp_session_flush_held(srv()->s, &h);
	return h;
}

static kpnp_result send_unit(kpnp_msg_type t, kpnp_span unit, bool reliable, uint32_t *verdict)
{
	kpnp_session_unit r = room_all(t, unit, reliable);

	return kpnp_session_gamebytes_send(srv()->s, &r, g_pair.now, verdict);
}

/* a and then b, in a buffer of the test's (the next call writes it again). */
static kpnp_span cat(kpnp_span a, kpnp_span b)
{
	static uint8_t buf[64];

	TEST_ASSERT(a.p != NULL && b.p != NULL && a.n + b.n <= sizeof buf);
	if (a.p == NULL || b.p == NULL) {
		return kpnp_span_of(NULL, 0u);
	}
	memcpy(buf, a.p, a.n);
	memcpy(buf + a.n, b.p, b.n);
	return kpnp_span_of(buf, a.n + b.n);
}

/* An event record of the level's class of kind 3 at tick, sent the way reliable asks, its largest direct body
   direct_max, with every other room there is. */
static kpnp_result event_with(uint64_t tick, bool reliable, size_t direct_max)
{
	kpnp_session_event_out e;

	memset(&e, 0, sizeof e);
	e.cls = kpnp_class_id_of(EV_CLASS);
	e.row = g_row;
	e.tick = kpnp_tick_of(tick);
	e.reliable = reliable;
	e.acked = true;
	e.s0 = UINT64_MAX;
	e.direct = UINT64_MAX;
	e.direct_max = direct_max;
	e.entry = ENTRY;
	e.expires = kpnp_time_of(T0 + 5000u);
	return kpnp_session_events_send(srv()->s, &e, g_pair.now);
}

/* body is the level's serial (one byte here) and then unit. */
static bool body_is(kpnp_span b, uint64_t serial, kpnp_span unit)
{
	return b.n == unit.n + 1u && b.p[0] == (uint8_t)serial && memcmp(b.p + 1u, unit.p, unit.n) == 0;
}

/* The client is given the message a and gives one GAME_BYTES event of its type whose record is want. */
static bool client_gets(const kpnp_session_action *a, kpnp_span want)
{
	size_t before = kpnp_test_pair_events(cli(), KPNP_SESEV_GAME_BYTES);
	kpnp_reg_place place = a->kind == KPNP_SACT_SEND_S0 ? KPNP_PLACE_S0 : KPNP_PLACE_D;
	const kpnp_session_event *e;

	if (kpnp_test_session_pair_recv(&g_pair, cli(), place, a->msg_type, a->body) != KPNP_OK ||
	    kpnp_test_pair_events(cli(), KPNP_SESEV_GAME_BYTES) != before + 1u) {
		return false;
	}
	e = kpnp_test_pair_last_event(cli(), KPNP_SESEV_GAME_BYTES);
	return e != NULL && kpnp_msg_type_eq(e->type, a->msg_type) && e->record.n == want.n &&
	       memcmp(e->record.p, want.p, want.n) == 0;
}

/* 9.2's table: the numbers LEGACY holds. */
static bool listed(unsigned b)
{
	return (b >= 1u && b <= 7u) || b == 12u || b == 13u || b == 17u;
}

/* 9.2, REQ-LEGACY-001: every first byte: a listed one is sent with the serial before it and reaches the client
   whole; 9 and 10 ask the caller to close (reasons 0 and 6) and send nothing; any other is refused and counted. */
static void legacy_every_first_byte(void)
{
	unsigned b;

	entered_pair();
	for (b = 0u; b < 256u; b++) {
		uint8_t u[2] = {(uint8_t)b, 0u};
		kpnp_span unit = kpnp_span_of(u, sizeof u);
		uint32_t verdict = 0u;
		kpnp_result r = send_unit(legacy(), unit, true, &verdict);
		taken t = take();

		if (listed(b)) {
			TEST_CHECK(r == KPNP_OK && verdict == KPNP_UNIT_SEND && t.sends == 1u && t.diags == 0u);
			TEST_CHECK(t.send[0].kind == KPNP_SACT_SEND_S0 && body_is(t.send[0].body, 1u, unit));
			TEST_CHECK(client_gets(&t.send[0], unit));
		} else if (b == 9u || b == 10u) {
			TEST_CHECK(r == KPNP_OK && t.sends == 0u && t.diags == 0u);
			TEST_CHECK(verdict == (b == 9u ? (uint32_t)KPNP_UNIT_CLOSE_FINISHED : (uint32_t)KPNP_UNIT_CLOSE_RESTART));
		} else {
			TEST_CHECK(r == KPNP_E_INVALID && verdict == KPNP_UNIT_NEVER && t.sends == 0u);
			TEST_CHECK(t.diags == 1u && t.diag[0] == KPNP_DIAG_UNIT_REFUSED);
		}
		TEST_CHECK(t.other == 0u);
		TEST_MSG("first byte %u", b);
	}
}

/* 9.3, REQ-GAMEDATA-008: a GAMEDATA unit is tested as 9.2 tests a LEGACY one, on the low eight bits of a first item
   of kind 1 to 3: a listed number is sent, 9 and 10 ask for the close, and any other number, a first item of another
   kind or none is refused and counted; a first item the reader refuses is refused and counted as nothing. */
static void gamedata_first_item(void)
{
	static const uint8_t send_byte[] = {1u, 10u};           /* kind 1, zigzag 10 = 5 */
	static const uint8_t send_short[] = {2u, 0x98u, 0x04u}; /* kind 2, zigzag 536 = 268, low byte 12 */
	static const uint8_t nine[] = {1u, 18u};                /* kind 1, 9 */
	static const uint8_t ten[] = {3u, 0x94u, 0x04u};        /* kind 3, zigzag 532 = 266, low byte 10 */
	static const uint8_t unlisted[] = {3u, 16u};            /* kind 3, 8 */
	static const uint8_t floats[] = {4u, 0u, 0u, 0u, 0u};
	static const uint8_t kind0[] = {0u};
	static const uint8_t cut[] = {3u, 0x80u};
	const kpnp_span counted[] = {kpnp_span_of(unlisted, sizeof unlisted), kpnp_span_of(floats, sizeof floats),
		kpnp_span_of(kind0, sizeof kind0)};
	uint32_t verdict = 0u;
	taken t;
	size_t i;

	entered_pair();
	TEST_CHECK(send_unit(gamedata(), kpnp_span_of(send_byte, sizeof send_byte), false, &verdict) == KPNP_OK);
	t = take();
	TEST_CHECK(verdict == KPNP_UNIT_SEND && t.sends == 1u && t.send[0].kind == KPNP_SACT_SEND_DIRECT);
	TEST_CHECK(kpnp_msg_type_eq(t.send[0].msg_type, gamedata()));
	TEST_CHECK(client_gets(&t.send[0], kpnp_span_of(send_byte, sizeof send_byte)));
	TEST_CHECK(send_unit(gamedata(), kpnp_span_of(send_short, sizeof send_short), true, &verdict) == KPNP_OK);
	t = take();
	TEST_CHECK(verdict == KPNP_UNIT_SEND && t.sends == 1u && t.send[0].kind == KPNP_SACT_SEND_S0);
	TEST_CHECK(send_unit(gamedata(), kpnp_span_of(nine, sizeof nine), true, &verdict) == KPNP_OK);
	t = take();
	TEST_CHECK(verdict == KPNP_UNIT_CLOSE_FINISHED && t.sends == 0u && t.diags == 0u);
	TEST_CHECK(send_unit(gamedata(), kpnp_span_of(ten, sizeof ten), false, &verdict) == KPNP_OK);
	t = take();
	TEST_CHECK(verdict == KPNP_UNIT_CLOSE_RESTART && t.sends == 0u && t.diags == 0u);
	for (i = 0u; i < sizeof counted / sizeof counted[0]; i++) {
		TEST_CHECK(send_unit(gamedata(), counted[i], true, &verdict) == KPNP_E_INVALID);
		t = take();
		TEST_CHECK(verdict == KPNP_UNIT_NEVER && t.sends == 0u);
		TEST_CHECK(t.diags == 1u && t.diag[0] == KPNP_DIAG_UNIT_REFUSED);
		TEST_MSG("refused unit %u", (unsigned)i);
	}
	TEST_CHECK(send_unit(gamedata(), kpnp_span_of(cut, sizeof cut), true, &verdict) == KPNP_E_INVALID);
	t = take();
	TEST_CHECK(verdict == KPNP_UNIT_NEVER && t.sends == 0u && t.diags == 0u);
}

/* 9.2: a send call that hands over no byte makes no unit: nothing is sent, of either type. */
static void empty_unit_sends_nothing(void)
{
	uint32_t verdict = 1u;

	entered_pair();
	TEST_CHECK(send_unit(legacy(), kpnp_span_of(NULL, 0u), true, &verdict) == KPNP_OK);
	TEST_CHECK(verdict == KPNP_UNIT_NEVER && take().sends == 0u);
	TEST_CHECK(send_unit(gamedata(), kpnp_span_of(NULL, 0u), false, NULL) == KPNP_OK);
	TEST_CHECK(take().sends == 0u);
}

/* 11.1, REQ-SIGNON-002: before READY no unit; between READY and ENTER reliable units go on stream 0, joined as
   after ENTER, and an unreliable one is not sent, nor held, but counted; after ENTER the unreliable one goes direct
   with the room's expiry. */
static void no_unreliable_bytes_before_enter(void)
{
	static const uint8_t u[] = {12u, 'h', 'i', 0u};
	const kpnp_span unit = kpnp_span_of(u, sizeof u);
	taken t;

	connect_with(65536u);
	TEST_CHECK(send_unit(legacy(), unit, true, NULL) == KPNP_E_STATE);
	TEST_CHECK(send_unit(legacy(), unit, false, NULL) == KPNP_E_STATE);
	TEST_CHECK(take().sends == 0u);
	level_ready(1u);
	TEST_CHECK(send_unit(legacy(), unit, false, NULL) == KPNP_OK);
	TEST_CHECK(held().direct == 0u && held().s0 == 0u);
	t = take();
	TEST_CHECK(t.sends == 0u && t.diags == 1u && t.diag[0] == KPNP_DIAG_NOT_ENTERED);
	TEST_CHECK(send_unit(gamedata(), kpnp_span_of((const uint8_t *)"\x01\x18", 2u), false, NULL) == KPNP_OK);
	t = take();
	TEST_CHECK(t.sends == 0u && t.diags == 1u && t.diag[0] == KPNP_DIAG_NOT_ENTERED);
	TEST_CHECK(send_unit(legacy(), unit, true, NULL) == KPNP_OK);
	TEST_CHECK(send_unit(legacy(), unit, true, NULL) == KPNP_OK);
	t = take();
	TEST_CHECK(t.sends == 1u && t.diags == 0u && t.send[0].kind == KPNP_SACT_SEND_S0);
	TEST_CHECK(client_gets(&t.send[0], cat(unit, unit)));
	enter(1u);
	TEST_CHECK(send_unit(legacy(), unit, false, NULL) == KPNP_OK);
	t = take();
	TEST_CHECK(t.sends == 1u && t.diags == 0u && t.send[0].kind == KPNP_SACT_SEND_DIRECT);
	TEST_CHECK(t.send[0].expires.v == T0 + 5000u && body_is(t.send[0].body, 1u, unit));
}

/* KPNP_E_BUFFER when the room has no place for the message, on stream 0 or in the direct queue as the unit goes;
   an unreliable unit above direct_max needs stream 0's room (delivery moves it there). Nothing is queued. */
static void room_refused_nothing_queued(void)
{
	static const uint8_t u[] = {5u, 'l', 'a', 'y', 'o', 'u', 't', 0u};
	const kpnp_span unit = kpnp_span_of(u, sizeof u);
	const size_t len = sizeof u + 1u; /* the serial, one byte */
	const uint64_t framed = 2u + len; /* type 27 and the length, one byte each */
	kpnp_session_unit r = room_all(legacy(), unit, true);
	taken t;

	entered_pair();
	r.s0 = framed - 1u;
	TEST_CHECK(kpnp_session_gamebytes_send(srv()->s, &r, g_pair.now, NULL) == KPNP_E_BUFFER);
	TEST_CHECK(take().sends == 0u);
	r.s0 = framed;
	TEST_CHECK(kpnp_session_gamebytes_send(srv()->s, &r, g_pair.now, NULL) == KPNP_OK);
	TEST_CHECK(take().sends == 1u);
	r = room_all(legacy(), unit, false);
	r.direct = len + r.entry - 1u;
	TEST_CHECK(kpnp_session_gamebytes_send(srv()->s, &r, g_pair.now, NULL) == KPNP_E_BUFFER);
	TEST_CHECK(take().sends == 0u);
	r.direct = len + r.entry;
	TEST_CHECK(kpnp_session_gamebytes_send(srv()->s, &r, g_pair.now, NULL) == KPNP_OK);
	TEST_CHECK(take().sends == 1u);
	r = room_all(legacy(), unit, false);
	r.direct_max = len - 1u;
	r.s0 = framed - 1u;
	TEST_CHECK(kpnp_session_gamebytes_send(srv()->s, &r, g_pair.now, NULL) == KPNP_E_BUFFER);
	TEST_CHECK(take().sends == 0u);
	r.s0 = framed;
	r.direct = 0u;
	TEST_CHECK(kpnp_session_gamebytes_send(srv()->s, &r, g_pair.now, NULL) == KPNP_OK);
	t = take();
	TEST_CHECK(t.sends == 1u && t.send[0].kind == KPNP_SACT_SEND_DIRECT);
}

/* KPNP_E_LIMIT: a body past the peer's max_message (6.2), or past the session's scratch. */
static void body_past_limits(void)
{
	memset(g_big, 0, sizeof g_big);
	g_big[0] = 12u;
	connect_with(4096u);
	level_ready(1u);
	enter(1u);
	TEST_CHECK(send_unit(legacy(), kpnp_span_of(g_big, 4096u), true, NULL) == KPNP_E_LIMIT);
	TEST_CHECK(take().sends == 0u);
	TEST_CHECK(send_unit(legacy(), kpnp_span_of(g_big, 4095u), true, NULL) == KPNP_OK);
	TEST_CHECK(take().sends == 1u);
	entered_pair();
	TEST_CHECK(send_unit(legacy(), kpnp_span_of(g_big, BIG_UNIT), true, NULL) == KPNP_E_LIMIT);
	TEST_CHECK(send_unit(legacy(), kpnp_span_of(g_big, BIG_UNIT - 1u), true, NULL) == KPNP_OK);
	TEST_CHECK(take().sends == 1u);
}

static kpnp_span stuffed(const char *text)
{
	memset(&g_body, 0, sizeof g_body);
	put_byte(&g_body, 13u);
	put_bytes(&g_body, text, strlen(text));
	put_byte(&g_body, 0u);
	return kpnp_span_of(g_body.b, g_body.n);
}

/* The same stuffed text as GAMEDATA: an item of kind 1 holding 13 (zigzag 26), then a string item. */
static kpnp_span stuffed_items(const char *text)
{
	memset(&g_body, 0, sizeof g_body);
	put_byte(&g_body, 1u);
	put_byte(&g_body, 26u);
	put_byte(&g_body, 5u);
	put_bytes(&g_body, text, strlen(text));
	put_byte(&g_body, 0u);
	return kpnp_span_of(g_body.b, g_body.n);
}

/* 9.4, REQ-STUFF-004: a stuffed text of a protocol 32 sign-on or level change is not sent, nor counted, as LEGACY or
   as GAMEDATA, whether the command, the "cmd" or its sign-on word is quoted or a byte from 0x80 on comes before the
   word or the word runs on from a closing quote (REQ-REG-015); one of other commands is, and so is a text whose
   sign-on word lies past its zero byte, and a "cmd", quoted or not, discarded only for its length (REQ-REG-012). A
   "cmd" over the length whose text is a sign-on is refused. */
static void signon_stuffed_text_refused(void)
{
	/* cmd "begin" and cmd 0xFF begin were refused before a quoted "cmd" was judged as the client parses it: they show
	   the sign-on word's own forms (REQ-REG-015); the quoted "cmd" forms show the quoted command word */
	static const char *const refused[] = {"precache\n", "cmd configstrings 1 0\n", "echo a;CHANGING\n", "Reconnect",
		"cmd baselines 1 0\n", "cmd new\n", "\"cmd\" begin\n", "\"cmd\" \"begin\"\n", "cmd \"begin\"\n",
		("cmd \xff" "begin\n"), ("cmd \xff" " begin\n"), "\"precache\"\n", "\"changing\"\n", "\"reconnect\"\n",
		"\"cmd\"begin\n"};
	static const char *const sent[] = {"play misc/talk\n", "echo precache\n", "cmd say hi\n", "\"cmd\" say hi\n", ""};
	static const uint8_t past_zero[] = {13u, 'p', 'l', 'a', 'y', ' ', 'x', 0u, 'c', 'h', 'a', 'n', 'g', 'i', 'n', 'g'};
	static char long_cmd[1100];
	uint32_t verdict = 0u;
	taken t;
	size_t i;

	entered_pair();
	for (i = 0u; i < sizeof refused / sizeof refused[0]; i++) {
		TEST_CHECK(send_unit(legacy(), stuffed(refused[i]), true, &verdict) == KPNP_E_INVALID);
		t = take();
		TEST_CHECK(verdict == KPNP_UNIT_NEVER && t.sends == 0u && t.diags == 0u);
		TEST_CHECK(send_unit(gamedata(), stuffed_items(refused[i]), true, &verdict) == KPNP_E_INVALID);
		t = take();
		TEST_CHECK(verdict == KPNP_UNIT_NEVER && t.sends == 0u && t.diags == 0u);
		TEST_MSG("refused: %s", refused[i]);
	}
	for (i = 0u; i < sizeof sent / sizeof sent[0]; i++) {
		TEST_CHECK(send_unit(legacy(), stuffed(sent[i]), true, &verdict) == KPNP_OK);
		TEST_CHECK(verdict == KPNP_UNIT_SEND && take().sends == 1u);
		TEST_CHECK(send_unit(gamedata(), stuffed_items(sent[i]), true, &verdict) == KPNP_OK);
		TEST_CHECK(verdict == KPNP_UNIT_SEND && take().sends == 1u);
		TEST_MSG("sent: %s", sent[i]);
	}
	TEST_CHECK(send_unit(legacy(), kpnp_span_of(past_zero, sizeof past_zero), false, NULL) == KPNP_OK);
	TEST_CHECK(take().sends == 1u);
	memset(long_cmd, 'a', sizeof long_cmd - 1u);
	memcpy(long_cmd, "cmd say ", 8u);
	long_cmd[sizeof long_cmd - 1u] = '\0';
	TEST_CHECK(send_unit(legacy(), stuffed(long_cmd), true, &verdict) == KPNP_OK);
	TEST_CHECK(verdict == KPNP_UNIT_SEND && take().sends == 1u);
	memcpy(long_cmd, "\"cmd\" say ", 10u);
	TEST_CHECK(send_unit(legacy(), stuffed(long_cmd), true, &verdict) == KPNP_OK);
	TEST_CHECK(verdict == KPNP_UNIT_SEND && take().sends == 1u);
	TEST_MSG("a quoted \"cmd\" over the length is sent");
	memcpy(long_cmd, "cmd begin ", 10u);
	TEST_CHECK(send_unit(legacy(), stuffed(long_cmd), true, &verdict) == KPNP_E_INVALID);
	t = take();
	TEST_CHECK(verdict == KPNP_UNIT_NEVER && t.sends == 0u && t.diags == 0u);
	TEST_MSG("a \"cmd\" over the length whose text is a sign-on is refused");
}

/* 9.2, REQ-LEGACY-003: units sent reliably and unreliably in turn, each flushed before the next, each go as a
   message of their own, queued in the order of the calls, and reach the client in it. */
static void order_kept_each_way(void)
{
	static const uint8_t a[] = {12u, 'a', 0u};
	static const uint8_t b[] = {1u, 7u};
	static const uint8_t c[] = {17u, 'c', 0u};
	static const uint8_t d[] = {4u, 1u, 2u};
	const kpnp_span units[] = {kpnp_span_of(a, sizeof a), kpnp_span_of(b, sizeof b), kpnp_span_of(c, sizeof c),
		kpnp_span_of(d, sizeof d)};
	size_t i;

	entered_pair();
	for (i = 0u; i < 4u; i++) {
		bool reliable = i % 2u == 0u;
		taken t;

		TEST_CHECK(send_unit(legacy(), units[i], reliable, NULL) == KPNP_OK);
		t = take();
		TEST_CHECK(t.sends == 1u);
		TEST_CHECK(t.send[0].kind == (reliable ? KPNP_SACT_SEND_S0 : KPNP_SACT_SEND_DIRECT));
		TEST_CHECK(client_gets(&t.send[0], units[i]));
		TEST_MSG("unit %u", (unsigned)i);
	}
	TEST_CHECK(kpnp_test_pair_events(cli(), KPNP_SESEV_GAME_BYTES) == 4u);
}

/* 9.2, REQ-LEGACY-002: the units sent one way until the flush are one message: nothing is queued at the calls, the
   bytes held are counted as the flush will queue them, and the flush gives one LEGACY on stream 0 and one direct,
   each with the units in the order of the calls; the direct one is dropped at the earliest expiry of its units. */
static void units_joined_until_the_flush(void)
{
	static const uint8_t a[] = {12u, 'a', 0u};
	static const uint8_t b[] = {17u, 'b', 0u};
	static const uint8_t c[] = {1u, 7u};
	static const uint8_t d[] = {4u, 1u, 2u};
	const kpnp_span ua = kpnp_span_of(a, sizeof a);
	const kpnp_span ub = kpnp_span_of(b, sizeof b);
	const kpnp_span uc = kpnp_span_of(c, sizeof c);
	const kpnp_span ud = kpnp_span_of(d, sizeof d);
	kpnp_session_unit r = room_all(legacy(), ud, false);
	kpnp_session_held h;
	taken t;

	entered_pair();
	TEST_CHECK(send_unit(legacy(), ua, true, NULL) == KPNP_OK);
	TEST_CHECK(send_unit(legacy(), uc, false, NULL) == KPNP_OK);
	TEST_CHECK(send_unit(legacy(), ub, true, NULL) == KPNP_OK);
	r.expires = kpnp_time_of(T0 + 3000u);
	TEST_CHECK(kpnp_session_gamebytes_send(srv()->s, &r, g_pair.now, NULL) == KPNP_OK);
	TEST_CHECK(take_now().sends == 0u);
	h = held();
	TEST_CHECK(h.s0 == kpnp_framed_size(legacy(), 1u + sizeof a + sizeof b));
	TEST_CHECK(h.direct == ENTRY + 1u + sizeof c + sizeof d);
	t = take();
	TEST_CHECK(t.sends == 2u && t.diags == 0u);
	TEST_CHECK(t.send[0].kind == KPNP_SACT_SEND_S0 && body_is(t.send[0].body, 1u, cat(ua, ub)));
	TEST_CHECK(t.send[1].kind == KPNP_SACT_SEND_DIRECT && body_is(t.send[1].body, 1u, cat(uc, ud)));
	TEST_CHECK(t.send[1].expires.v == T0 + 3000u);
	TEST_CHECK(client_gets(&t.send[0], cat(ua, ub)));
	TEST_CHECK(client_gets(&t.send[1], cat(uc, ud)));
	h = held();
	TEST_CHECK(h.s0 == 0u && h.direct == 0u && take().sends == 0u);
}

/* 9.2, 9.3, REQ-LEGACY-003, REQ-GAMEDATA-003: L1, G1, L2 sent reliably reach the client as L1, G1, L2: a unit of
   the other type makes the body held go first, and so does an event record (9.1), and a unit after a record. */
static void order_kept_across_types(void)
{
	static const uint8_t l1[] = {12u, '1', 0u};
	static const uint8_t g1[] = {1u, 10u}; /* kind 1, 5 */
	static const uint8_t l2[] = {12u, '2', 0u};
	static const uint8_t l3[] = {12u, '3', 0u};
	taken t;

	entered_pair();
	TEST_CHECK(send_unit(legacy(), kpnp_span_of(l1, sizeof l1), true, NULL) == KPNP_OK);
	TEST_CHECK(take_now().sends == 0u);
	TEST_CHECK(send_unit(gamedata(), kpnp_span_of(g1, sizeof g1), true, NULL) == KPNP_OK);
	t = take_now();
	TEST_CHECK(t.sends == 1u && kpnp_msg_type_eq(t.send[0].msg_type, legacy()));
	TEST_CHECK(client_gets(&t.send[0], kpnp_span_of(l1, sizeof l1)));
	TEST_CHECK(send_unit(legacy(), kpnp_span_of(l2, sizeof l2), true, NULL) == KPNP_OK);
	t = take_now();
	TEST_CHECK(t.sends == 1u && kpnp_msg_type_eq(t.send[0].msg_type, gamedata()));
	TEST_CHECK(client_gets(&t.send[0], kpnp_span_of(g1, sizeof g1)));
	t = take();
	TEST_CHECK(t.sends == 1u && kpnp_msg_type_eq(t.send[0].msg_type, legacy()));
	TEST_CHECK(client_gets(&t.send[0], kpnp_span_of(l2, sizeof l2)));
	TEST_CHECK(kpnp_test_pair_events(cli(), KPNP_SESEV_GAME_BYTES) == 3u);
	TEST_CHECK(event_with(1u, true, 1100u) == KPNP_OK && take_now().sends == 0u);
	TEST_CHECK(send_unit(legacy(), kpnp_span_of(l3, sizeof l3), true, NULL) == KPNP_OK);
	t = take_now();
	TEST_CHECK(t.sends == 1u && t.send[0].kind == KPNP_SACT_SEND_S0 && t.send[0].msg_type.v == KPNP_MSG_EVENT);
	TEST_CHECK(event_with(1u, true, 1100u) == KPNP_OK);
	t = take_now();
	TEST_CHECK(t.sends == 1u && body_is(t.send[0].body, 1u, kpnp_span_of(l3, sizeof l3)));
	t = take();
	TEST_CHECK(t.sends == 1u && t.send[0].msg_type.v == KPNP_MSG_EVENT);
}

/* A body is at most the largest direct body: a unit the body held cannot take makes it go first and begins the
   next; one no body can take goes alone, after the body held. */
static void full_body_goes_first(void)
{
	static const uint8_t u[] = {12u, 'x', 'x', 'x', 'x', 0u};
	kpnp_session_unit r = room_all(legacy(), kpnp_span_of(u, sizeof u), true);
	const kpnp_span one = kpnp_span_of(u, sizeof u);
	taken t;

	memset(g_big, 0, sizeof g_big);
	g_big[0] = 12u;
	entered_pair();
	r.direct_max = 1u + 2u * sizeof u + 2u; /* the serial and two units, not three */
	TEST_CHECK(kpnp_session_gamebytes_send(srv()->s, &r, g_pair.now, NULL) == KPNP_OK);
	TEST_CHECK(kpnp_session_gamebytes_send(srv()->s, &r, g_pair.now, NULL) == KPNP_OK);
	TEST_CHECK(take_now().sends == 0u);
	TEST_CHECK(kpnp_session_gamebytes_send(srv()->s, &r, g_pair.now, NULL) == KPNP_OK);
	t = take_now();
	TEST_CHECK(t.sends == 1u && body_is(t.send[0].body, 1u, cat(one, one)));
	r.bytes = kpnp_span_of(g_big, r.direct_max);
	TEST_CHECK(kpnp_session_gamebytes_send(srv()->s, &r, g_pair.now, NULL) == KPNP_OK);
	t = take_now();
	TEST_CHECK(t.sends == 2u && t.send[0].kind == KPNP_SACT_SEND_S0 && t.send[1].kind == KPNP_SACT_SEND_S0);
	TEST_CHECK(body_is(t.send[0].body, 1u, one));
	TEST_CHECK(t.send[1].body.n == 1u + r.direct_max);
	TEST_CHECK(take().sends == 0u);
}

/* KPNP_E_BUFFER for a unit joined counts only what it adds to the body held: on stream 0 its framed bytes' growth,
   in the direct queue its bytes. A unit of the other type needs room for its own new body (the body held is out of
   the room already). A refusal leaves the body held as it was. */
static void room_of_a_joined_unit(void)
{
	static const uint8_t a[] = {12u, 'a', 0u};
	static const uint8_t b[] = {17u, 'b', 'b', 0u};
	static const uint8_t g1[] = {1u, 10u};
	const size_t grows =
		kpnp_framed_size(legacy(), 1u + sizeof a + sizeof b) - kpnp_framed_size(legacy(), 1u + sizeof a);
	kpnp_session_unit r = room_all(legacy(), kpnp_span_of(b, sizeof b), true);
	kpnp_session_held h;

	entered_pair();
	TEST_CHECK(send_unit(legacy(), kpnp_span_of(a, sizeof a), true, NULL) == KPNP_OK);
	TEST_CHECK(send_unit(legacy(), kpnp_span_of(a, sizeof a), false, NULL) == KPNP_OK);
	h = held();
	r.s0 = grows - 1u;
	TEST_CHECK(kpnp_session_gamebytes_send(srv()->s, &r, g_pair.now, NULL) == KPNP_E_BUFFER);
	TEST_CHECK(take_now().sends == 0u && held().s0 == h.s0);
	r.s0 = grows;
	TEST_CHECK(kpnp_session_gamebytes_send(srv()->s, &r, g_pair.now, NULL) == KPNP_OK);
	r = room_all(legacy(), kpnp_span_of(b, sizeof b), false);
	r.direct = sizeof b - 1u;
	TEST_CHECK(kpnp_session_gamebytes_send(srv()->s, &r, g_pair.now, NULL) == KPNP_E_BUFFER);
	TEST_CHECK(take_now().sends == 0u && held().direct == h.direct);
	r.direct = sizeof b;
	TEST_CHECK(kpnp_session_gamebytes_send(srv()->s, &r, g_pair.now, NULL) == KPNP_OK);
	TEST_CHECK(held().direct == h.direct + sizeof b);
	r = room_all(gamedata(), kpnp_span_of(g1, sizeof g1), true);
	r.s0 = kpnp_framed_size(gamedata(), 1u + sizeof g1) - 1u;
	TEST_CHECK(kpnp_session_gamebytes_send(srv()->s, &r, g_pair.now, NULL) == KPNP_E_BUFFER);
	TEST_CHECK(take_now().sends == 0u);
	r.s0 += 1u;
	TEST_CHECK(kpnp_session_gamebytes_send(srv()->s, &r, g_pair.now, NULL) == KPNP_OK);
	TEST_CHECK(take_now().sends == 1u);
	TEST_CHECK(held().s0 == kpnp_framed_size(gamedata(), 1u + sizeof g1));
	TEST_CHECK(take().sends == 2u);
}

/* A level taken without a block has no memory for the bodies: each unit goes alone at its call, as nothing is held
   that it could pass. */
static void units_alone_without_a_block(void)
{
	static const uint8_t a[] = {12u, 'a', 0u};
	taken t;

	connect_with(65536u);
	level_ready_with(1u, false);
	enter(1u);
	TEST_CHECK(send_unit(legacy(), kpnp_span_of(a, sizeof a), true, NULL) == KPNP_OK);
	t = take_now();
	TEST_CHECK(t.sends == 1u && body_is(t.send[0].body, 1u, kpnp_span_of(a, sizeof a)));
	TEST_CHECK(send_unit(legacy(), kpnp_span_of(a, sizeof a), false, NULL) == KPNP_OK);
	t = take_now();
	TEST_CHECK(t.sends == 1u && t.send[0].kind == KPNP_SACT_SEND_DIRECT);
	TEST_CHECK(held().s0 == 0u && held().direct == 0u);
}

/* The bytes of the head of an EVENT body of tick: the serial (1 here) and the tick. */
static size_t event_head(uint64_t tick)
{
	return kpnp_varint_size(1u) + kpnp_varint_size(tick);
}

/* 9.1: a record that cannot join a body of units, because a body of its tick held before them leaves it with the
   room to join but a new body has no room for its head, goes alone: EVENT (tick 200, a head of three bytes), a
   unit of one byte, and an EVENT whose record would just fill the body the unit's would make are three messages,
   in order, no body held above the largest direct body. */
static void record_after_units_alone_at_the_cap(void)
{
	static const uint8_t one[] = {12u};
	const size_t h = event_head(200u);
	size_t rec;
	size_t cap;
	taken t;

	entered_pair();
	TEST_CHECK(h == 3u);
	TEST_CHECK(event_with(200u, true, 1100u) == KPNP_OK);
	TEST_CHECK(send_unit(legacy(), kpnp_span_of(one, sizeof one), true, NULL) == KPNP_OK);
	t = take_now();
	TEST_ASSERT(t.sends == 1u && t.send[0].msg_type.v == KPNP_MSG_EVENT && t.send[0].body.n > h);
	rec = t.send[0].body.n - h;
	cap = rec + 2u; /* the unit's body (the serial and the unit) and the record: the cap, with no room for a head */
	TEST_CHECK(held().s0 == kpnp_framed_size(legacy(), 2u));
	TEST_CHECK(event_with(200u, true, cap) == KPNP_OK);
	t = take_now();
	TEST_CHECK(t.sends == 2u && kpnp_msg_type_eq(t.send[0].msg_type, legacy()) && t.send[0].body.n == 2u);
	TEST_CHECK(t.send[1].msg_type.v == KPNP_MSG_EVENT && t.send[1].body.n == h + rec);
	TEST_CHECK(held().s0 == 0u && take().sends == 0u);
	TEST_CHECK(event_with(200u, true, h + rec) == KPNP_OK); /* the boundary: a new body takes it whole */
	TEST_CHECK(send_unit(legacy(), kpnp_span_of(one, sizeof one), true, NULL) == KPNP_OK);
	TEST_CHECK(take_now().sends == 1u);
	TEST_CHECK(event_with(200u, true, h + rec) == KPNP_OK);
	t = take_now();
	TEST_CHECK(t.sends == 1u && kpnp_msg_type_eq(t.send[0].msg_type, legacy()));
	TEST_CHECK(held().s0 == kpnp_framed_size(kpnp_msg_type_of(KPNP_MSG_EVENT), h + rec));
	TEST_CHECK(take().sends == 1u);
}

/* A level block too small for the two bodies: the units are not held but each goes alone at its call. */
static void block_too_small_units_alone(void)
{
	static const uint8_t a[] = {12u, 'a', 0u};

	g_block_size = 1024u;
	connect_with(65536u);
	level_ready(1u);
	enter(1u);
	g_block_size = sizeof g_block_mem;
	TEST_CHECK(send_unit(legacy(), kpnp_span_of(a, sizeof a), true, NULL) == KPNP_OK);
	TEST_CHECK(take_now().sends == 1u);
	TEST_CHECK(send_unit(legacy(), kpnp_span_of(a, sizeof a), false, NULL) == KPNP_OK);
	TEST_CHECK(take_now().sends == 1u);
	TEST_CHECK(held().s0 == 0u && held().direct == 0u);
}

/* An unreliable unit above direct_max while a direct body is held: the body goes first, and the unit, alone, needs
   stream 0's room (delivery moves it there), not the direct queue's. */
static void oversize_unreliable_after_a_direct_body(void)
{
	static const uint8_t a[] = {12u, 'a', 0u};
	static const uint8_t b[] = {12u, 'b', 'b', 'b', 'b', 0u};
	kpnp_session_unit r = room_all(legacy(), kpnp_span_of(b, sizeof b), false);
	const size_t len = 1u + sizeof b;
	taken t;

	entered_pair();
	TEST_CHECK(send_unit(legacy(), kpnp_span_of(a, sizeof a), false, NULL) == KPNP_OK);
	r.direct_max = len - 1u;
	r.direct = 0u;
	r.s0 = kpnp_framed_size(legacy(), len) - 1u;
	TEST_CHECK(kpnp_session_gamebytes_send(srv()->s, &r, g_pair.now, NULL) == KPNP_E_BUFFER);
	TEST_CHECK(take_now().sends == 0u && held().direct == ENTRY + 1u + sizeof a);
	r.s0 += 1u;
	TEST_CHECK(kpnp_session_gamebytes_send(srv()->s, &r, g_pair.now, NULL) == KPNP_OK);
	t = take_now();
	TEST_CHECK(t.sends == 2u && t.send[0].kind == KPNP_SACT_SEND_DIRECT && t.send[1].kind == KPNP_SACT_SEND_DIRECT);
	TEST_CHECK(body_is(t.send[0].body, 1u, kpnp_span_of(a, sizeof a)));
	TEST_CHECK(body_is(t.send[1].body, 1u, kpnp_span_of(b, sizeof b)));
	TEST_CHECK(held().direct == 0u);
}

/* A unit after an EVENT body held on the direct way: the record's body goes first, then the unit's at the flush. */
static void unit_after_a_direct_event_body(void)
{
	static const uint8_t a[] = {12u, 'a', 0u};
	taken t;

	entered_pair();
	TEST_CHECK(event_with(1u, false, 1100u) == KPNP_OK);
	TEST_CHECK(take_now().sends == 0u && held().direct != 0u);
	TEST_CHECK(send_unit(legacy(), kpnp_span_of(a, sizeof a), false, NULL) == KPNP_OK);
	t = take_now();
	TEST_CHECK(t.sends == 1u && t.send[0].kind == KPNP_SACT_SEND_DIRECT && t.send[0].msg_type.v == KPNP_MSG_EVENT);
	t = take();
	TEST_CHECK(t.sends == 1u && t.send[0].kind == KPNP_SACT_SEND_DIRECT);
	TEST_CHECK(kpnp_msg_type_eq(t.send[0].msg_type, legacy()));
}

/* A level-prefixed body: serial, then the bytes of rest. */
static kpnp_span prefixed(uint64_t serial, const void *rest, size_t n)
{
	memset(&g_body, 0, sizeof g_body);
	put_varint(&g_body, serial);
	put_bytes(&g_body, rest, n);
	return kpnp_span_of(g_body.b, g_body.n);
}

/* 9.2, 9.3, REQ-LEGACY-007: the client gives one event of a body, all its messages, with the message's type; a body
   with no message gives none, and the area waits for nothing after it. */
static void client_event_per_body(void)
{
	static const uint8_t joined[] = {12u, 'h', 'i', 0u, 17u, 'y', 'o', 0u};
	const kpnp_session_event *e;

	entered_pair();
	TEST_CHECK(kpnp_test_session_pair_recv(&g_pair, cli(), KPNP_PLACE_S0, legacy(),
		prefixed(1u, joined, sizeof joined)) == KPNP_OK);
	e = kpnp_test_pair_last_event(cli(), KPNP_SESEV_GAME_BYTES);
	TEST_CHECK(e != NULL);
	if (e == NULL) {
		return;
	}
	TEST_CHECK(e->record.n == sizeof joined && memcmp(e->record.p, joined, sizeof joined) == 0);
	TEST_CHECK(kpnp_msg_type_eq(e->type, legacy()));
	TEST_CHECK(kpnp_test_session_pair_recv(&g_pair, cli(), KPNP_PLACE_D, gamedata(), prefixed(1u, "\x01\x02", 2u)) ==
		KPNP_OK);
	e = kpnp_test_pair_last_event(cli(), KPNP_SESEV_GAME_BYTES);
	TEST_CHECK(e != NULL && kpnp_msg_type_eq(e->type, gamedata()) && e->record.n == 2u);
	TEST_CHECK(kpnp_test_session_pair_recv(&g_pair, cli(), KPNP_PLACE_D, legacy(), prefixed(1u, NULL, 0u)) == KPNP_OK);
	TEST_CHECK(kpnp_test_pair_events(cli(), KPNP_SESEV_GAME_BYTES) == 2u);
	TEST_CHECK(!kpnp_session_gamebytes_waiting(cli()->s) && cli()->rx_result == KPNP_OK);
}

/* The send is a server's, of LEGACY or GAMEDATA, with a room; anything else is KPNP_E_INVALID. */
static void send_arguments_refused(void)
{
	static const uint8_t u[] = {12u, 0u};
	const kpnp_span unit = kpnp_span_of(u, sizeof u);
	kpnp_session_unit r = room_all(legacy(), unit, true);

	entered_pair();
	TEST_CHECK(kpnp_session_gamebytes_send(cli()->s, &r, g_pair.now, NULL) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_session_gamebytes_send(srv()->s, NULL, g_pair.now, NULL) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_session_gamebytes_send(NULL, &r, g_pair.now, NULL) == KPNP_E_INVALID);
	r.type = kpnp_msg_type_of(KPNP_MSG_EVENT);
	TEST_CHECK(kpnp_session_gamebytes_send(srv()->s, &r, g_pair.now, NULL) == KPNP_E_INVALID);
	r = room_all(legacy(), kpnp_span_of(NULL, 2u), true);
	TEST_CHECK(kpnp_session_gamebytes_send(srv()->s, &r, g_pair.now, NULL) == KPNP_E_INVALID);
	TEST_CHECK(take().sends == 0u);
}

TEST_LIST = {
	{"legacy_every_first_byte", legacy_every_first_byte},
	{"gamedata_first_item", gamedata_first_item},
	{"empty_unit_sends_nothing", empty_unit_sends_nothing},
	{"no_unreliable_bytes_before_enter", no_unreliable_bytes_before_enter},
	{"room_refused_nothing_queued", room_refused_nothing_queued},
	{"body_past_limits", body_past_limits},
	{"signon_stuffed_text_refused", signon_stuffed_text_refused},
	{"order_kept_each_way", order_kept_each_way},
	{"units_joined_until_the_flush", units_joined_until_the_flush},
	{"order_kept_across_types", order_kept_across_types},
	{"full_body_goes_first", full_body_goes_first},
	{"room_of_a_joined_unit", room_of_a_joined_unit},
	{"units_alone_without_a_block", units_alone_without_a_block},
	{"record_after_units_alone_at_the_cap", record_after_units_alone_at_the_cap},
	{"block_too_small_units_alone", block_too_small_units_alone},
	{"oversize_unreliable_after_a_direct_body", oversize_unreliable_after_a_direct_body},
	{"unit_after_a_direct_event_body", unit_after_a_direct_event_body},
	{"client_event_per_body", client_event_per_body},
	{"send_arguments_refused", send_arguments_refused},
	{NULL, NULL}
};
