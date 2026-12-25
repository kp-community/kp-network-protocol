/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.session_input: the input area of a session (conn/kpnp_session_input.h), white-box, through a pair of
   sessions joined in memory (kpnp_test_session_pair.h) whose level declares A.2's "kp.usercmd": the client's
   commands numbered and repeated, the server's commands given once and oldest first, the newest INPUT by datagram
   (8.3), the held COMMAND released after the command it follows (10), INPUT before ENTER, and the faults. The
   server reads with A.2's classes; bodies the client did not write are built here byte by byte. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_bytes.h"
#include "conn/kpnp_session_input.h"
#include "kpnp/codec/payload.h"
#include "kpnp/diag.h"
#include "kpnp_test_a2.h"
#include "kpnp_test_arena.h"
#include "kpnp_test_body.h"
#include "kpnp_test_session_pair.h"
#include "sm/kpnp_input.h"

#define T0 UINT64_C(1000000)
#define FIELDS 4u
#define MAX_ENTITIES 1024u

static kpnp_test_session_pair g_pair;
static kpnp_test_pair_level g_level;
static body g_body;
static uint8_t g_a2_mem[KPNP_A2_ARENA_BYTES];
static kpnp_arena g_a2_arena;
static kpnp_a2 g_a2;
static kpnp_rec_ctx g_ctx;
static uint8_t g_block_mem[8192];
static kpnp_arena g_block;

/* A.2's INPUT after its serial: snap 3, newest 12, commands 10 to 12, and their values. */
static const uint8_t a2_rest[] = {0x03, 0x0C, 0x03, 0x2C, 0x32, 0x01, 0xC8, 0x01, 0x10, 0x80, 0x01, 0x18, 0x00,
	0x80, 0x01};
static const uint64_t a2_rows[3][FIELDS] = {{50u, 1u, 0u, 100u}, {50u, 1u, 64u, 100u}, {50u, 0u, 128u, 100u}};

static kpnp_test_pair_side *cli(void)
{
	return &g_pair.client;
}

static kpnp_test_pair_side *srv(void)
{
	return &g_pair.server;
}

static kpnp_arena_config fixed(uint8_t *mem, size_t n)
{
	return kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(mem, n), NULL);
}

/* The pair connected, A.2's classes compiled for the server's context. */
static void setup(void)
{
	kpnp_params_config c = kpnp_test_pair_config(KPNP_FROM_CLIENT);
	kpnp_params_config s = kpnp_test_pair_config(KPNP_FROM_SERVER);
	kpnp_arena_config a = fixed(g_a2_mem, sizeof g_a2_mem);
	kpnp_arena_config b = fixed(g_block_mem, sizeof g_block_mem);

	kpnp_test_arena_start(&g_a2_arena);
	TEST_ASSERT(kpnp_arena_init(&g_a2_arena, &a) == KPNP_OK);
	kpnp_a2_init(&g_a2);
	TEST_ASSERT(kpnp_a2_compile(&g_a2, &g_a2_arena) == KPNP_OK);
	memset(&g_ctx, 0, sizeof g_ctx);
	g_ctx.size = (uint32_t)sizeof g_ctx;
	g_ctx.max_entities = MAX_ENTITIES;
	g_ctx.user = &g_a2;
	g_ctx.class_of = kpnp_a2_class_of;
	g_ctx.start_of = kpnp_a2_start_of;
	g_ctx.input_class = g_a2.cls[4];
	kpnp_test_arena_start(&g_block);
	TEST_ASSERT(kpnp_arena_init(&g_block, &b) == KPNP_OK);
	TEST_ASSERT(kpnp_test_session_pair_connect(&g_pair, &c, &s, kpnp_time_of(T0)) == KPNP_OK);
}

/* The server sends level serial (a player class and A.2's "kp.usercmd"), with its classes and block given unless
   bare; the client reads it. */
static void give_level_as(uint64_t serial, bool bare)
{
	kpnp_test_pair_level_init(&g_level, serial, "main");
	TEST_ASSERT(kpnp_test_pair_level_class(&g_level, 1u, KPNP_KIND_PLAYER, "kp.player") == KPNP_OK);
	TEST_ASSERT(kpnp_test_pair_level_classdef(&g_level, &g_a2.def[4]) == KPNP_OK);
	if (!bare) {
		kpnp_arena_reset(&g_block);
		TEST_ASSERT(kpnp_session_set_level_ctx(srv()->s, &g_ctx, &g_a2.env) == KPNP_OK);
		TEST_ASSERT(kpnp_session_level_block(srv()->s, &g_block) == KPNP_OK);
	}
	TEST_ASSERT(kpnp_session_send_level(srv()->s, &g_level.set, UINT64_MAX, g_pair.now, NULL) == KPNP_OK);
	kpnp_test_session_pair_pump(&g_pair);
}

static void give_level(uint64_t serial)
{
	give_level_as(serial, false);
}

static void enter(uint64_t serial)
{
	TEST_ASSERT(kpnp_session_send_enter(cli()->s, kpnp_level_serial_of(serial), g_pair.now) == KPNP_OK);
	kpnp_test_session_pair_pump(&g_pair);
	kpnp_test_session_pair_clear(&g_pair);
}

static kpnp_session_send_room big_room(void)
{
	kpnp_session_send_room r;

	memset(&r, 0, sizeof r);
	r.credit = UINT64_MAX;
	r.room = UINT64_MAX;
	r.direct_max = 1200u;
	r.entry = 32u;
	return r;
}

/* The client's next command, msec m and the other fields zero, queued in its outbox; its number. */
static uint64_t command(uint64_t m)
{
	kpnp_session_send_room room = big_room();
	kpnp_wval row[FIELDS];
	kpnp_cmd_num num = kpnp_cmd_num_of(0u);

	memset(row, 0, sizeof row);
	row[0].v = m;
	TEST_CHECK(kpnp_session_input_command(cli()->s, row, &room, g_pair.now, &num) == KPNP_OK);
	kpnp_test_session_pair_drain(cli());
	return num.v;
}

/* The client's latest message is lost. */
static void lose(void)
{
	TEST_ASSERT(cli()->out_n > 0u);
	cli()->out_n--;
}

/* The latest message the client queued, as sent. */
static kpnp_span last_sent(void)
{
	const kpnp_test_pair_msg *m;

	TEST_ASSERT(cli()->out_n > 0u);
	m = &cli()->out[cli()->out_head + cli()->out_n - 1u];
	return kpnp_span_of(&cli()->out_bytes[m->off], m->len);
}

/* The numbers of the server's INPUT events logged, in order, into out (at most cap); how many. */
static size_t given(uint64_t *out, size_t cap)
{
	size_t i;
	size_t n = 0u;

	for (i = 0u; i < srv()->ev_n; i++) {
		if (srv()->evs[i].e.kind == KPNP_SESEV_INPUT && n < cap) {
			out[n++] = srv()->evs[i].e.cmd.v;
		}
	}
	return n;
}

/* The server's INPUT and COMMAND events logged, in order, into out (at most cap): an INPUT as its number, a
   COMMAND as 1000 plus its "after"; how many. */
static size_t order(uint64_t *out, size_t cap)
{
	size_t i;
	size_t n = 0u;

	for (i = 0u; i < srv()->ev_n && n < cap; i++) {
		const kpnp_session_event *e = &srv()->evs[i].e;

		if (e->kind == KPNP_SESEV_INPUT) {
			out[n++] = e->cmd.v;
		} else if (e->kind == KPNP_SESEV_COMMAND) {
			out[n++] = 1000u + e->after.v;
		}
	}
	return n;
}

/* An INPUT body: serial, snap, newest, count, then the commands' bytes. */
static kpnp_span input(uint64_t serial, uint64_t snap, uint64_t newest, uint64_t count, const uint8_t *cmds, size_t n)
{
	memset(&g_body, 0, sizeof g_body);
	put_varint(&g_body, serial);
	put_varint(&g_body, snap);
	put_varint(&g_body, newest);
	put_varint(&g_body, count);
	put_bytes(&g_body, cmds, n);
	return kpnp_span_of(g_body.b, g_body.n);
}

/* An INPUT of count commands with no field present ("00" each). */
static kpnp_span empty_commands(uint64_t serial, uint64_t snap, uint64_t newest, uint64_t count)
{
	static const uint8_t zeros[KPNP_INPUT_COUNT_MAX] = {0};

	return input(serial, snap, newest, count, zeros, (size_t)count);
}

static kpnp_result to_server(kpnp_span b)
{
	return kpnp_test_session_pair_recv(&g_pair, srv(), KPNP_PLACE_D, kpnp_msg_type_of(KPNP_MSG_INPUT), b);
}

static uint64_t acked(void)
{
	kpnp_snap_num n = kpnp_snap_num_of(0u);

	return kpnp_session_input_acked(srv()->s, &n) ? n.v : 0u;
}

/* 10, REQ-INPUT-002, -003: each command is given once, oldest first, though each INPUT repeats two before it. */
static void commands_given_once_oldest_first(void)
{
	uint64_t got[16];
	kpnp_cmd_num g;
	uint64_t i;

	setup();
	give_level(1u);
	enter(1u);
	for (i = 1u; i <= 5u; i++) {
		TEST_CHECK(command(i) == i);
		kpnp_test_session_pair_pump(&g_pair);
	}
	TEST_CHECK(given(got, 16u) == 5u);
	for (i = 0u; i < 5u; i++) {
		TEST_CHECK(got[i] == i + 1u);
	}
	TEST_CHECK(kpnp_session_input_given(srv()->s, &g) && g.v == 5u);
	TEST_CHECK(srv()->rx_result == KPNP_OK && kpnp_test_pair_proto_error(srv()) == 0u);
}

/* 10, REQ-INPUT-002: one and two lost datagrams cost no command, the two before the newest being in every INPUT;
   three lost cost the oldest of them. */
static void lost_datagrams_resent_by_the_repeats(void)
{
	static const uint64_t want[] = {1u, 2u, 3u, 4u, 5u, 6u, 8u, 9u, 10u};
	static const bool lost[11] = {false, false, true, false, true, true, false, true, true, true, false};
	uint64_t got[16];
	size_t n;
	size_t i;

	setup();
	give_level(1u);
	enter(1u);
	for (i = 1u; i <= 10u; i++) {
		(void)command(i);
		if (lost[i]) {
			lose();
		}
		kpnp_test_session_pair_pump(&g_pair);
	}
	n = given(got, 16u);
	TEST_CHECK(n == sizeof want / sizeof want[0]);
	for (i = 0u; i < n && i < sizeof want / sizeof want[0]; i++) {
		TEST_CHECK_(got[i] == want[i], "event %u: command %u", (unsigned)i, (unsigned)got[i]);
	}
}

/* 10: each command's record in its event starts from zero: read alone it gives the command's values. */
static void records_read_alone(void)
{
	uint8_t b[sizeof a2_rest + 1u];
	kpnp_session_event e;
	size_t n = 0u;

	setup();
	give_level(1u);
	enter(1u);
	kpnp_session_input_note_sent(srv()->s, kpnp_snap_num_of(3u));
	b[0] = 0x01u;
	memcpy(b + 1u, a2_rest, sizeof a2_rest);
	TEST_ASSERT(kpnp_session_recv(srv()->s, KPNP_PLACE_D, kpnp_msg_type_of(KPNP_MSG_INPUT), kpnp_span_of(b, sizeof b),
		g_pair.now) == KPNP_OK);
	while (kpnp_session_next_event(srv()->s, &e) == KPNP_OK) {
		kpnp_record rec;
		kpnp_wval row[FIELDS];
		size_t used = 0u;

		TEST_CHECK(e.kind == KPNP_SESEV_INPUT && n < 3u);
		if (e.kind != KPNP_SESEV_INPUT || n >= 3u) {
			break;
		}
		memset(&rec, 0, sizeof rec);
		rec.size = (uint32_t)sizeof rec;
		rec.shape = KPNP_SHAPE_COMMAND;
		rec.start = KPNP_START_ZERO;
		memset(row, 0, sizeof row);
		TEST_CHECK(kpnp_record_read(e.record, &g_ctx, &rec, row, &used) == KPNP_OK && used == e.record.n);
		TEST_CHECK(e.cmd.v == 10u + n && row[0].v == a2_rows[n][0] && row[1].v == a2_rows[n][1] &&
		           row[2].v == a2_rows[n][2] && row[3].v == a2_rows[n][3]);
		n++;
	}
	kpnp_test_session_pair_drain(srv());
	TEST_CHECK(n == 3u && acked() == 3u);
}

/* 10: a "newest" lower than before is not an error, and the commands at or below the newest given are not given
   again. */
static void lower_newest_is_no_error(void)
{
	uint64_t got[40];

	setup();
	give_level(1u);
	enter(1u);
	TEST_CHECK(to_server(empty_commands(1u, 0u, 12u, 3u)) == KPNP_OK);
	TEST_CHECK(to_server(empty_commands(1u, 0u, 5u, 1u)) == KPNP_OK);
	TEST_CHECK(to_server(empty_commands(1u, 0u, 13u, 3u)) == KPNP_OK);
	TEST_CHECK(given(got, 40u) == 4u && got[0] == 10u && got[2] == 12u && got[3] == 13u);
	TEST_CHECK(srv()->rx_result == KPNP_OK);
}

/* 8.3, REQ-BASE-005: of reordered datagrams the newer's "snap" holds and the older's is ignored and counted; the
   older one's new commands are still given. */
static void reordered_datagrams_keep_the_newer_snap(void)
{
	uint64_t got[8];

	setup();
	give_level(1u);
	enter(1u);
	kpnp_session_input_note_sent(srv()->s, kpnp_snap_num_of(5u));
	TEST_CHECK(kpnp_session_note_datagram(srv()->s, kpnp_seq_of(10u)) == KPNP_OK);
	TEST_CHECK(to_server(empty_commands(1u, 4u, 2u, 2u)) == KPNP_OK);
	TEST_CHECK(kpnp_session_note_datagram(srv()->s, kpnp_seq_of(9u)) == KPNP_OK);
	TEST_CHECK(to_server(empty_commands(1u, 3u, 3u, 3u)) == KPNP_OK);
	TEST_CHECK(acked() == 4u && kpnp_test_pair_diags(srv(), KPNP_DIAG_INPUT_OLD) == 1u);
	TEST_CHECK(given(got, 8u) == 3u && got[2] == 3u);
	TEST_CHECK(kpnp_session_note_datagram(srv()->s, kpnp_seq_of(11u)) == KPNP_OK);
	TEST_CHECK(to_server(empty_commands(1u, 5u, 3u, 0u)) == KPNP_OK);
	TEST_CHECK(acked() == 5u && kpnp_test_pair_diags(srv(), KPNP_DIAG_INPUT_OLD) == 1u);
	/* 8.3: 0 asks for snapshots with no base */
	TEST_CHECK(to_server(empty_commands(1u, 0u, 3u, 0u)) == KPNP_OK);
	TEST_CHECK(acked() == 0u);
}

/* 10, 8.3: a command's event carries the "snap" of the INPUT it was taken from first: of a repeated command the
   earlier INPUT's, of one that arrives behind a newer INPUT its own, and 0 when the INPUT named none. */
static void event_carries_the_snap_of_its_input(void)
{
	static const uint64_t want_cmd[] = {1u, 2u, 3u, 4u, 5u};
	static const uint64_t want_snap[] = {4u, 4u, 3u, 5u, 0u};
	size_t n = 0u;
	size_t i;

	setup();
	give_level(1u);
	enter(1u);
	kpnp_session_input_note_sent(srv()->s, kpnp_snap_num_of(5u));
	TEST_CHECK(kpnp_session_note_datagram(srv()->s, kpnp_seq_of(10u)) == KPNP_OK);
	TEST_CHECK(to_server(empty_commands(1u, 4u, 2u, 2u)) == KPNP_OK);
	TEST_CHECK(kpnp_session_note_datagram(srv()->s, kpnp_seq_of(9u)) == KPNP_OK);
	TEST_CHECK(to_server(empty_commands(1u, 3u, 3u, 3u)) == KPNP_OK); /* repeats 1 and 2: not given again */
	TEST_CHECK(kpnp_session_note_datagram(srv()->s, kpnp_seq_of(11u)) == KPNP_OK);
	TEST_CHECK(to_server(empty_commands(1u, 5u, 4u, 2u)) == KPNP_OK); /* repeats 3, creates 4 */
	TEST_CHECK(kpnp_session_note_datagram(srv()->s, kpnp_seq_of(12u)) == KPNP_OK);
	TEST_CHECK(to_server(empty_commands(1u, 0u, 5u, 1u)) == KPNP_OK);
	for (i = 0u; i < srv()->ev_n; i++) {
		const kpnp_session_event *e = &srv()->evs[i].e;

		if (e->kind != KPNP_SESEV_INPUT) {
			continue;
		}
		TEST_CHECK_(n < 5u && e->cmd.v == want_cmd[n] && e->snap.v == want_snap[n], "event %u: command %llu snap %llu",
			(unsigned)n, (unsigned long long)e->cmd.v, (unsigned long long)e->snap.v);
		n++;
	}
	TEST_CHECK(n == 5u);
}

/* 8.3: of two INPUT messages in one datagram the later is the newer. */
static void two_inputs_in_one_datagram(void)
{
	setup();
	give_level(1u);
	enter(1u);
	kpnp_session_input_note_sent(srv()->s, kpnp_snap_num_of(2u));
	TEST_CHECK(kpnp_session_note_datagram(srv()->s, kpnp_seq_of(20u)) == KPNP_OK);
	TEST_CHECK(to_server(empty_commands(1u, 2u, 0u, 0u)) == KPNP_OK);
	TEST_CHECK(to_server(empty_commands(1u, 1u, 0u, 0u)) == KPNP_OK);
	TEST_CHECK(acked() == 1u && kpnp_test_pair_diags(srv(), KPNP_DIAG_INPUT_OLD) == 0u);
}

/* 8.3: INPUT counted while no datagram was noted, then a datagram noted: the numbers counted do not make the
   noted one old. */
static void datagram_noted_after_counting(void)
{
	kpnp_seq q = kpnp_seq_of(0u);
	size_t i;

	setup();
	give_level(1u);
	enter(1u);
	kpnp_session_input_note_sent(srv()->s, kpnp_snap_num_of(2u));
	for (i = 0u; i < 3u; i++) {
		TEST_CHECK(to_server(empty_commands(1u, 1u, 0u, 0u)) == KPNP_OK);
	}
	TEST_CHECK(kpnp_session_input_newest(srv()->s, &q) && q.v == 3u);
	TEST_CHECK(kpnp_session_note_datagram(srv()->s, kpnp_seq_of(2u)) == KPNP_OK);
	TEST_CHECK(to_server(empty_commands(1u, 2u, 0u, 0u)) == KPNP_OK);
	TEST_CHECK(kpnp_session_input_newest(srv()->s, &q) && q.v == 2u);
	TEST_CHECK(acked() == 2u && kpnp_test_pair_diags(srv(), KPNP_DIAG_INPUT_OLD) == 0u);
}

/* 8.3: a "snap" above the newest snapshot sent is a protocol error; snapshots noted as sent only rise. */
static void ack_ahead_is_a_protocol_error(void)
{
	setup();
	give_level(1u);
	enter(1u);
	kpnp_session_input_note_sent(srv()->s, kpnp_snap_num_of(2u));
	kpnp_session_input_note_sent(srv()->s, kpnp_snap_num_of(1u));
	TEST_CHECK(to_server(empty_commands(1u, 2u, 0u, 0u)) == KPNP_OK);
	TEST_CHECK(to_server(empty_commands(1u, 3u, 0u, 0u)) == KPNP_E_PROTOCOL);
	TEST_CHECK(kpnp_test_pair_proto_error(srv()) == KPNP_DIAG_ACK_AHEAD);
}

/* An INPUT body after its serial, as a test gives it. */
typedef struct bad_input {
	const char *what;
	uint8_t b[8];
	size_t n;
} bad_input;

/* 10, REQ-INPUT-009 to -012: protocol errors, each closing the session with KPNP_DIAG_INPUT_BAD. */
static const bad_input bad_inputs[] = {
	{"ends in the head", {0x00, 0x01}, 2u},
	{"count above 32", {0x00, 0x40, 0x21}, 3u},
	{"count above newest", {0x00, 0x01, 0x02, 0x00, 0x00}, 5u},
	{"a byte after count 0", {0x00, 0x00, 0x00, 0x00}, 4u},
	{"a byte after the last command", {0x00, 0x01, 0x01, 0x00, 0x00}, 5u},
	{"head bit 0 of a command", {0x00, 0x01, 0x01, 0x01}, 4u},
	{"one command short", {0x00, 0x02, 0x02, 0x00}, 4u},
};

static void bad_bodies_are_protocol_errors(void)
{
	size_t i;

	for (i = 0u; i < sizeof bad_inputs / sizeof bad_inputs[0]; i++) {
		uint8_t b[9];

		setup();
		give_level(1u);
		enter(1u);
		b[0] = 0x01u;
		memcpy(b + 1u, bad_inputs[i].b, bad_inputs[i].n);
		TEST_CHECK_(to_server(kpnp_span_of(b, bad_inputs[i].n + 1u)) == KPNP_E_PROTOCOL, "%s", bad_inputs[i].what);
		TEST_CHECK(kpnp_test_pair_proto_error(srv()) == KPNP_DIAG_INPUT_BAD);
	}
}

/* The client's COMMAND after command `after`, carried to the server. */
static void console_after(uint64_t after)
{
	TEST_ASSERT(kpnp_session_send_command(cli()->s, kpnp_cmd_num_of(after), kpnp_span_of("say hi", 6u),
		g_pair.now) == KPNP_OK);
	kpnp_test_session_pair_pump(&g_pair);
}

/* 10, REQ-INPUT-015, REQ-INPUT-008: an INPUT before ENTER is read and checked and its commands are not given; one
   that carries none releases the COMMAND that waits for its "newest", which the client created before and will not
   send again; a bad one is still a protocol error. */
static void before_enter_checked_then_dropped(void)
{
	setup();
	give_level(1u);
	kpnp_test_session_pair_clear(&g_pair);
	console_after(7u);
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_COMMAND) == 0u);
	TEST_CHECK(to_server(empty_commands(1u, 0u, 7u, 1u)) == KPNP_OK);
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_INPUT) == 0u);
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_COMMAND) == 0u); /* command 7 may still come */
	TEST_CHECK(to_server(empty_commands(1u, 0u, 7u, 0u)) == KPNP_OK);
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_INPUT) == 0u);
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_COMMAND) == 1u);
	TEST_CHECK(to_server(input(1u, 0u, 8u, 1u, (const uint8_t *)"\x01", 1u)) == KPNP_E_PROTOCOL);
	TEST_CHECK(kpnp_test_pair_proto_error(srv()) == KPNP_DIAG_INPUT_BAD);
}

/* 10, REQ-INPUT-008: a COMMAND after command 3 waits for it, and comes right after the event of command 3; one
   after command 5 keeps waiting. */
static void command_released_after_its_input(void)
{
	size_t i;
	size_t at_cmd = 0u;

	setup();
	give_level(1u);
	enter(1u);
	console_after(3u);
	console_after(5u);
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_COMMAND) == 0u);
	TEST_CHECK(to_server(empty_commands(1u, 0u, 3u, 3u)) == KPNP_OK);
	TEST_CHECK(srv()->ev_n == 4u && kpnp_test_pair_events(srv(), KPNP_SESEV_COMMAND) == 1u);
	for (i = 0u; i < srv()->ev_n; i++) {
		if (srv()->evs[i].e.kind == KPNP_SESEV_COMMAND) {
			at_cmd = i;
		}
	}
	TEST_CHECK(at_cmd == 3u && srv()->evs[2].e.cmd.v == 3u && srv()->evs[3].e.after.v == 3u);
	TEST_CHECK(to_server(empty_commands(1u, 0u, 5u, 2u)) == KPNP_OK);
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_COMMAND) == 2u);
}

/* 10, REQ-INPUT-008: a COMMAND after command 1 goes right after that command's event, before the commands after
   it in the same INPUT. */
static void command_released_inside_an_input(void)
{
	uint64_t got[8];

	setup();
	give_level(1u);
	enter(1u);
	console_after(1u);
	TEST_CHECK(to_server(empty_commands(1u, 0u, 3u, 3u)) == KPNP_OK);
	TEST_CHECK(order(got, 8u) == 4u && got[0] == 1u && got[1] == 1001u && got[2] == 2u && got[3] == 3u);
}

/* 10, REQ-INPUT-008, REQ-INPUT-015: an INPUT that overtakes the ENTER before it carries commands the client may
   send again after it: a COMMAND after one of them waits for its event, which a later INPUT gives. */
static void input_overtaking_enter_releases_nothing_it_carries(void)
{
	uint64_t got[8];

	setup();
	give_level(1u);
	kpnp_test_session_pair_clear(&g_pair);
	TEST_ASSERT(kpnp_session_send_enter(cli()->s, kpnp_level_serial_of(1u), g_pair.now) == KPNP_OK);
	kpnp_test_session_pair_drain(cli()); /* the ENTER waits in the client's outbox */
	TEST_CHECK(to_server(empty_commands(1u, 0u, 3u, 3u)) == KPNP_OK);
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_INPUT) == 0u);
	kpnp_test_session_pair_pump(&g_pair); /* the ENTER arrives */
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_ENTER) == 1u);
	console_after(3u);
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_COMMAND) == 0u);
	TEST_CHECK(to_server(empty_commands(1u, 0u, 4u, 3u)) == KPNP_OK);
	TEST_CHECK(order(got, 8u) == 4u && got[0] == 2u && got[1] == 3u && got[2] == 1003u && got[3] == 4u);
}

/* 10: command numbers do not wrap: the two largest numbers are given, in order, and nothing after them. */
static void the_largest_command_numbers(void)
{
	uint64_t got[4];

	setup();
	give_level(1u);
	enter(1u);
	TEST_CHECK(to_server(empty_commands(1u, 0u, UINT64_MAX, 2u)) == KPNP_OK);
	TEST_CHECK(given(got, 4u) == 2u && got[0] == UINT64_MAX - 1u && got[1] == UINT64_MAX);
	TEST_CHECK(to_server(empty_commands(1u, 0u, UINT64_MAX, 1u)) == KPNP_OK);
	TEST_CHECK(given(got, 4u) == 2u && srv()->rx_result == KPNP_OK);
}

/* 10: 32 commands in one INPUT, more than the session's event ring holds, each an event from the cursor. */
static void thirty_two_commands(void)
{
	uint64_t got[40];
	size_t i;

	setup();
	give_level(1u);
	enter(1u);
	TEST_CHECK(to_server(empty_commands(1u, 0u, 40u, KPNP_INPUT_COUNT_MAX)) == KPNP_OK);
	TEST_CHECK(given(got, 40u) == KPNP_INPUT_COUNT_MAX);
	for (i = 0u; i < KPNP_INPUT_COUNT_MAX; i++) {
		TEST_CHECK(got[i] == 9u + i);
	}
}

/* 10: the numbers go on across a level change; the new level's first INPUT repeats nothing of the level before,
   and acknowledges nothing of it. */
static void numbers_go_on_across_levels(void)
{
	uint64_t got[16];
	kpnp_input_cursor c;
	kpnp_span b;

	setup();
	give_level(1u);
	enter(1u);
	kpnp_session_input_note_sent(srv()->s, kpnp_snap_num_of(1u));
	TEST_CHECK(to_server(empty_commands(1u, 1u, 0u, 0u)) == KPNP_OK && acked() == 1u);
	(void)command(1u);
	(void)command(2u);
	kpnp_test_session_pair_pump(&g_pair);
	give_level(2u);
	TEST_CHECK(acked() == 0u);
	enter(2u);
	TEST_CHECK(command(3u) == 3u);
	b = last_sent();
	TEST_ASSERT(b.n > 1u && b.p[0] == 0x02u);
	TEST_ASSERT(kpnp_input_cursor_begin(&c, kpnp_span_of(b.p + 1u, b.n - 1u)) == KPNP_OK);
	TEST_CHECK(c.count == 1u && c.newest.v == 3u);
	kpnp_test_session_pair_pump(&g_pair);
	TEST_CHECK(given(got, 16u) == 1u && got[0] == 3u);
}

/* 10, REQ-INPUT-014: before ENTER the client's INPUT carries no command, its number still taken. */
static void client_sends_count_zero_before_enter(void)
{
	static const uint8_t want[] = {0x01, 0x00, 0x01, 0x00};
	kpnp_span b;

	setup();
	give_level(1u);
	TEST_CHECK(command(9u) == 1u);
	b = last_sent();
	TEST_CHECK(b.n == sizeof want && memcmp(b.p, want, sizeof want) == 0);
	kpnp_test_session_pair_pump(&g_pair);
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_INPUT) == 0u);
	enter(1u);
	TEST_CHECK(command(9u) == 2u);
	b = last_sent();
	TEST_CHECK(b.n > 4u && b.p[2] == 0x02u && b.p[3] == 0x01u); /* newest 2, count 1 */
	kpnp_test_session_pair_pump(&g_pair);
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_INPUT) == 1u);
}

/* 10: what the client refuses, with nothing changed: no level, a server, a full queue, a datagram too small. */
static void client_refusals_change_nothing(void)
{
	kpnp_session_send_room room = big_room();
	kpnp_wval row[FIELDS];
	kpnp_cmd_num num = kpnp_cmd_num_of(0u);

	setup();
	memset(row, 0, sizeof row);
	TEST_CHECK(kpnp_session_input_command(cli()->s, row, &room, g_pair.now, &num) == KPNP_E_STATE);
	give_level(1u);
	enter(1u);
	TEST_CHECK(kpnp_session_input_command(srv()->s, row, &room, g_pair.now, &num) == KPNP_E_INVALID);
	room.room = 32u + 4u;
	TEST_CHECK(kpnp_session_input_command(cli()->s, row, &room, g_pair.now, &num) == KPNP_E_BUFFER);
	room = big_room();
	room.direct_max = 4u;
	TEST_CHECK(kpnp_session_input_command(cli()->s, row, &room, g_pair.now, &num) == KPNP_E_LIMIT);
	TEST_CHECK(kpnp_session_input_command(cli()->s, row, &room, kpnp_time_of(0u), &num) == KPNP_E_INVALID);
	TEST_CHECK(command(1u) == 1u); /* none of them took a number */
}

/* 8.3, 10: an INPUT that only acknowledges creates no command: its "newest" is the newest created, and the next
   command takes the number after it. */
static void client_ack_creates_no_command(void)
{
	static const uint8_t want[] = {0x01, 0x00, 0x02, 0x00};
	kpnp_session_send_room room = big_room();
	kpnp_span b;

	static const uint8_t first[] = {0x01, 0x00, 0x00, 0x00};

	setup();
	TEST_CHECK(kpnp_session_input_ack(cli()->s, &room, g_pair.now) == KPNP_E_STATE);
	give_level(1u);
	enter(1u);
	TEST_CHECK(kpnp_session_input_ack(cli()->s, &room, g_pair.now) == KPNP_OK); /* before any command: newest 0 */
	kpnp_test_session_pair_drain(cli());
	b = last_sent();
	TEST_CHECK(b.n == sizeof first && memcmp(b.p, first, sizeof first) == 0);
	TEST_CHECK(kpnp_session_input_ack(cli()->s, NULL, g_pair.now) == KPNP_E_INVALID);
	(void)command(1u);
	(void)command(2u);
	TEST_CHECK(kpnp_session_input_ack(cli()->s, &room, g_pair.now) == KPNP_OK);
	kpnp_test_session_pair_drain(cli());
	b = last_sent();
	TEST_CHECK(b.n == sizeof want && memcmp(b.p, want, sizeof want) == 0);
	TEST_CHECK(command(3u) == 3u);
	room.direct_max = 3u;
	TEST_CHECK(kpnp_session_input_ack(cli()->s, &room, g_pair.now) == KPNP_E_LIMIT);
	TEST_CHECK(kpnp_session_input_ack(srv()->s, &room, g_pair.now) == KPNP_E_INVALID);
}

/* 10: a server level taken without its classes or block cannot give commands: an INPUT that carries one is
   refused with KPNP_E_STATE (the caller's fault, not the peer's) and not taken; one that carries none is read. */
static void no_classes_no_commands(void)
{
	kpnp_seq q;

	setup();
	give_level_as(1u, true);
	enter(1u);
	TEST_CHECK(kpnp_session_recv(srv()->s, KPNP_PLACE_D, kpnp_msg_type_of(KPNP_MSG_INPUT),
		empty_commands(1u, 0u, 1u, 1u), g_pair.now) == KPNP_E_STATE);
	TEST_CHECK(!kpnp_session_input_newest(srv()->s, &q)); /* not taken: no INPUT is the newest */
	TEST_CHECK(to_server(empty_commands(1u, 0u, 1u, 0u)) == KPNP_OK);
	TEST_CHECK(kpnp_session_input_newest(srv()->s, &q));
}

/* 10: a command is a record of the input class the server declared: one on a level whose classes answer no input
   class is the peer's protocol error. */
static void no_input_class_is_a_protocol_error(void)
{
	setup();
	g_ctx.input_class = NULL;
	give_level(1u);
	enter(1u);
	TEST_CHECK(to_server(empty_commands(1u, 0u, 0u, 0u)) == KPNP_OK);
	TEST_CHECK(to_server(empty_commands(1u, 0u, 1u, 1u)) == KPNP_E_PROTOCOL);
	TEST_CHECK(kpnp_test_pair_proto_error(srv()) == KPNP_DIAG_INPUT_BAD);
}

/* A SNAP of level serial numbered number with no base, holding the player record of the level's "kp.player"
   (no field) alone; its body in g_body. */
static kpnp_span player_snap(uint64_t serial, uint64_t number)
{
	kpnp_body_writer bw;
	kpnp_snap_head h;
	kpnp_record rec;
	kpnp_wval none[1];

	memset(&h, 0, sizeof h);
	h.size = (uint32_t)sizeof h;
	h.level = kpnp_level_serial_of(serial);
	h.number = kpnp_snap_num_of(number);
	h.tick = kpnp_tick_of(number);
	memset(&rec, 0, sizeof rec);
	rec.size = (uint32_t)sizeof rec;
	rec.shape = KPNP_SHAPE_PLAYER;
	rec.class_id = kpnp_class_id_of(1u);
	rec.ref = 2u; /* class 1 from zero */
	kpnp_bits_set(&rec.head, 1u);
	memset(none, 0, sizeof none);
	memset(&bw, 0, sizeof bw);
	bw.size = (uint32_t)sizeof bw;
	TEST_ASSERT(kpnp_body_writer_init(&bw, kpnp_mspan_of(g_body.b, sizeof g_body.b)) == KPNP_OK);
	TEST_ASSERT(kpnp_snap_write_head(&bw, &h) == KPNP_OK);
	TEST_ASSERT(kpnp_snap_write_player(&bw, &rec, g_level.classes[0], NULL, none) == KPNP_OK);
	TEST_ASSERT(kpnp_snap_write_vis(&bw, kpnp_span_of(NULL, 0u)) == KPNP_OK);
	TEST_ASSERT(kpnp_snap_mark_last(&bw) == KPNP_OK);
	return kpnp_span_of(g_body.b, bw.len);
}

static bool told(uint64_t *out)
{
	kpnp_snap_num n = kpnp_snap_num_of(0u);
	bool r = kpnp_session_input_snap_told(cli()->s, &n);

	*out = n.v;
	return r;
}

/* 8.3: the "snap" the newest INPUT queued named, a command's or an acknowledgement's: none while no snapshot is held
   or no INPUT has named one since, the newest held once one has; none again on a new level; none on a server. */
static void snap_told_follows_the_inputs(void)
{
	kpnp_session_send_room room = big_room();
	uint64_t n = 0u;

	setup();
	give_level(1u);
	TEST_CHECK(!told(&n));
	(void)command(1u);
	TEST_CHECK(!told(&n)); /* the INPUT named no snapshot */
	TEST_CHECK(kpnp_test_session_pair_recv(&g_pair, cli(), KPNP_PLACE_D, kpnp_msg_type_of(KPNP_MSG_SNAP),
		player_snap(1u, 1u)) == KPNP_OK);
	TEST_CHECK(!told(&n)); /* held, not yet named */
	TEST_CHECK(kpnp_session_input_ack(cli()->s, &room, g_pair.now) == KPNP_OK);
	kpnp_test_session_pair_drain(cli());
	TEST_CHECK(told(&n) && n == 1u);
	TEST_CHECK(kpnp_test_session_pair_recv(&g_pair, cli(), KPNP_PLACE_D, kpnp_msg_type_of(KPNP_MSG_SNAP),
		player_snap(1u, 2u)) == KPNP_OK);
	TEST_CHECK(told(&n) && n == 1u);
	(void)command(2u);
	TEST_CHECK(told(&n) && n == 2u);
	TEST_CHECK(!kpnp_session_input_snap_told(srv()->s, &(kpnp_snap_num){0u}));
	kpnp_session_input_note_sent(srv()->s, kpnp_snap_num_of(2u)); /* the server sent them, as far as it knows */
	kpnp_test_session_pair_pump(&g_pair);
	give_level(2u);
	TEST_CHECK(!told(&n));
}

TEST_LIST = {
	{"commands_given_once_oldest_first", commands_given_once_oldest_first},
	{"lost_datagrams_resent_by_the_repeats", lost_datagrams_resent_by_the_repeats},
	{"records_read_alone", records_read_alone},
	{"lower_newest_is_no_error", lower_newest_is_no_error},
	{"reordered_datagrams_keep_the_newer_snap", reordered_datagrams_keep_the_newer_snap},
	{"event_carries_the_snap_of_its_input", event_carries_the_snap_of_its_input},
	{"two_inputs_in_one_datagram", two_inputs_in_one_datagram},
	{"datagram_noted_after_counting", datagram_noted_after_counting},
	{"ack_ahead_is_a_protocol_error", ack_ahead_is_a_protocol_error},
	{"bad_bodies_are_protocol_errors", bad_bodies_are_protocol_errors},
	{"before_enter_checked_then_dropped", before_enter_checked_then_dropped},
	{"command_released_after_its_input", command_released_after_its_input},
	{"command_released_inside_an_input", command_released_inside_an_input},
	{"input_overtaking_enter_releases_nothing_it_carries", input_overtaking_enter_releases_nothing_it_carries},
	{"the_largest_command_numbers", the_largest_command_numbers},
	{"thirty_two_commands", thirty_two_commands},
	{"numbers_go_on_across_levels", numbers_go_on_across_levels},
	{"client_sends_count_zero_before_enter", client_sends_count_zero_before_enter},
	{"client_refusals_change_nothing", client_refusals_change_nothing},
	{"client_ack_creates_no_command", client_ack_creates_no_command},
	{"no_classes_no_commands", no_classes_no_commands},
	{"no_input_class_is_a_protocol_error", no_input_class_is_a_protocol_error},
	{"snap_told_follows_the_inputs", snap_told_follows_the_inputs},
	{NULL, NULL}
};
