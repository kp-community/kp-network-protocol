/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.client_input: kpnp_client_command on a real client joined to a real server (kpnp_test_repl.h): each command
   reaches the server as one KPNP_SEV_INPUT event with its number and the caller's values, once; a console command
   follows the newest command sent; INPUT events still queued when the server begins another level are dropped and
   counted, read through no freed memory (the sanitizer preset runs this too); and the refusals. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "kpnp_test_repl.h"

#define GOT 16u

static krepl g_r;

/* What the server's events gave, in order. */
typedef struct server_got {
	uint64_t cmd[GOT];     /* the numbers of the INPUT events */
	uint8_t msec[GOT];     /* the msec of each one's row as the server's binding laid it out (0 for no row) */
	size_t n;
	size_t command_at;     /* the INPUT events before the latest COMMAND event */
	uint64_t after;        /* that COMMAND's "after" */
} server_got;

static void open_pair(void)
{
	TEST_ASSERT(krepl_open(&g_r, 7u) == KPNP_OK);
}

static void close_pair(void)
{
	TEST_CHECK(krepl_close(&g_r));
}

/* The client's next command, its msec m; its number. */
static uint64_t command(uint8_t m)
{
	gs_usercmd cmd;
	kpnp_cmd_num num = kpnp_cmd_num_of(0u);

	memset(&cmd, 0, sizeof cmd);
	cmd.msec = m;
	TEST_CHECK(kpnp_client_command(g_r.c.c, &cmd, g_r.c.now, &num) == KPNP_OK);
	return num.v;
}

/* The client's datagrams given to the server, whose events are left untaken. */
static void carry_to_server(void)
{
	sh_out o;

	while (ch_poll(&g_r.c, &o) == KPNP_OK) {
		(void)sh_dgram(&g_r.s, &g_r.from, kpnp_span_of(o.b, o.n));
	}
}

/* The server's events taken into g. */
static void server_events(server_got *g)
{
	memset(g, 0, sizeof *g);
	while (sh_next(&g_r.s) == KPNP_OK) {
		if (g_r.s.ev.kind == KPNP_SEV_INPUT && g->n < GOT) {
			gs_usercmd row;
			kpnp_span r = g_r.s.ev.u.input.row;

			memset(&row, 0, sizeof row);
			if (r.n == sizeof row) {
				memcpy(&row, r.p, sizeof row); /* the event's row is not aligned */
			}
			g->cmd[g->n] = g_r.s.ev.u.input.cmd.v;
			g->msec[g->n] = row.msec;
			g->n++;
		}
		if (g_r.s.ev.kind == KPNP_SEV_COMMAND) {
			g->command_at = g->n;
			g->after = g_r.s.ev.u.command.after.v;
		}
	}
}

/* The server's next level: the profile's. */
static void server_next_level(void)
{
	TEST_ASSERT(kc_server_level(krepl_profile(), g_r.s.s) == KPNP_OK);
	TEST_ASSERT(kpnp_server_level(g_r.s.s, g_r.cid, kpnp_entity_of(kc_player_entity(0u))) == KPNP_OK);
}

/* The pair on the server's second level, entered. */
static void open_on_second_level(void)
{
	open_pair();
	server_next_level();
	krepl_pump(&g_r, 10u);
	TEST_ASSERT(kpnp_client_enter(g_r.c.c, kpnp_level_serial_of(2u)) == KPNP_OK);
	krepl_pump(&g_r, 10u);
}

/* 10: commands numbered from 1, each given to the server once, oldest first, though each INPUT repeats the two
   before it; the caller's values reach the server's row through both bindings. */
static void commands_reach_the_server_once(void)
{
	server_got g;
	uint64_t i;

	open_on_second_level();
	for (i = 1u; i <= 5u; i++) {
		TEST_CHECK(command((uint8_t)(10u + i)) == i);
		carry_to_server();
	}
	server_events(&g);
	TEST_CHECK(g.n == 5u);
	for (i = 0u; i < g.n; i++) {
		TEST_CHECK_(g.cmd[i] == i + 1u && g.msec[i] == 11u + i, "command %u: msec %u", (unsigned)g.cmd[i],
			(unsigned)g.msec[i]);
	}
	close_pair();
}

/* 10: a console command follows the newest movement command sent, and reaches the server after its INPUT event. */
static void console_follows_the_newest_command(void)
{
	server_got g;

	open_pair();
	(void)command(1u);
	(void)command(2u);
	TEST_CHECK(kpnp_client_console(g_r.c.c, "say hi") == KPNP_OK);
	carry_to_server();
	server_events(&g);
	TEST_CHECK(g.n == 2u && g.after == 2u && g.command_at == 2u);
	close_pair();
}

/* 10, kpnp.h "The end of a level": INPUT events given by the session's cursor and still queued in the server when
   it begins another level are dropped untaken and counted; nothing of them is read once their level is gone. */
static void queued_inputs_dropped_at_a_level_change(void)
{
	kpnp_conn_stats st;
	server_got g;

	open_pair();
	(void)command(1u);
	(void)command(2u);
	(void)command(3u);
	carry_to_server();
	server_next_level();
	server_events(&g);
	TEST_CHECK(g.n == 0u);
	memset(&st, 0, sizeof st);
	st.size = (uint32_t)sizeof st;
	TEST_CHECK(kpnp_server_conn_stats(g_r.s.s, g_r.cid, &st) == KPNP_OK);
	TEST_CHECK(st.events_dropped == 3u);
	close_pair();
}

/* 10: the refusals of kpnp_client_command: an earlier now, a NULL row for a row that has bytes, and a client with
   no connection. */
static void refusals(void)
{
	gs_usercmd cmd;
	kpnp_cmd_num num = kpnp_cmd_num_of(0u);

	memset(&cmd, 0, sizeof cmd);
	open_pair();
	TEST_CHECK(kpnp_client_command(g_r.c.c, &cmd, kpnp_time_of(0u), &num) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_client_command(g_r.c.c, NULL, g_r.c.now, &num) == KPNP_E_INVALID);
	TEST_CHECK(command(1u) == 1u); /* neither took a number */
	close_pair();
	memset(&g_r, 0, sizeof g_r);
	ch_config(&g_r.c);
	TEST_ASSERT(ch_create(&g_r.c) == KPNP_OK);
	TEST_CHECK(kpnp_client_command(g_r.c.c, &cmd, g_r.c.now, &num) == KPNP_E_STATE);
	TEST_CHECK(ch_destroy(&g_r.c));
}

TEST_LIST = {
	{"commands_reach_the_server_once", commands_reach_the_server_once},
	{"console_follows_the_newest_command", console_follows_the_newest_command},
	{"queued_inputs_dropped_at_a_level_change", queued_inputs_dropped_at_a_level_change},
	{"refusals", refusals},
	{NULL, NULL}
};
