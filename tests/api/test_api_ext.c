/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.api_ext: kpnp_server_ext_send and kpnp_client_ext_send, and the extension events they bring, through the
   public interface alone, on a real server and a real client joined in memory (their harnesses): the call from
   KPNP_E_STATE to a message that arrives, the order of the refusals, and the sizes of the events. */

#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "client_harness.h"
#include "exchange_harness.h"
#include "kpnp/kpnp.h"
#include "server_harness.h"

#define EXT "KP_SEA_V1"
#define STEP_US UINT64_C(10000)

static sh S;
static ch C;
static kpnp_addr from;
static kpnp_conn_id cid;

static void pump(size_t rounds)
{
	size_t k;

	for (k = 0u; k < rounds; k++) {
		sh_out o;

		while (ch_poll(&C, &o) == KPNP_OK) {
			(void)sh_dgram(&S, &from, kpnp_span_of(o.b, o.n));
		}
		while (sh_poll(&S, cid, &o) == KPNP_OK) {
			(void)ch_dgram(&C, kpnp_span_of(o.b, o.n));
		}
		ch_at(&C, STEP_US);
		sh_at(&S, STEP_US);
	}
}

/* The two sides created, both offering EXT with a block, the exchange done. */
static void open_pair(void)
{
	sh_config(&S, 1u);
	ch_config(&C);
	S.ext[0].size = (uint32_t)sizeof S.ext[0];
	S.ext[0].name = EXT;
	S.ext[0].needs_block = 1u;
	S.cfg.ext = S.ext;
	S.cfg.ext_count = 1u;
	C.ext[0].name = EXT;
	C.ext[0].needs_block = 1u;
	C.cfg.ext = C.ext;
	C.cfg.ext_count = 1u;
	TEST_ASSERT(sh_create(&S, KPNP_LEVEL_OPEN) == KPNP_OK && ch_create(&C) == KPNP_OK);
	from = sh_addr(1u, 27901u);
	TEST_ASSERT(xh_connect(&S, &C, &from, &cid) == KPNP_OK);
}

static void close_pair(void)
{
	bool c = ch_destroy(&C);

	TEST_CHECK(sh_destroy(&S) && c);
}

static kpnp_ext_msg_out out_of(uint32_t offset, uint32_t place, const char *body)
{
	kpnp_ext_msg_out m;

	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	m.ext = EXT;
	m.offset = offset;
	m.place = place;
	m.body = kpnp_span_of(body, strlen(body));
	return m;
}

/* 4.7, REQ-EXT-002, REQ-EXT-012: a message before CONNECTED is KPNP_E_STATE on both sides, whatever it names; once
   connected a stream 0 message goes; a message directly or on stream 1 waits for the HELLO's acknowledgement on the
   server only. */
static void send_from_state_to_arrival(void)
{
	kpnp_ext_msg_out m = out_of(2u, KPNP_EXT_STREAM0, "hi");
	kpnp_ext_msg_out d = out_of(3u, KPNP_EXT_DIRECT, "dir");
	size_t i;
	bool got_s = false;
	bool got_c = false;

	open_pair();
	TEST_CHECK(kpnp_client_ext_send(C.c, &m) == KPNP_E_STATE);
	TEST_CHECK(kpnp_server_ext_send(S.s, cid, &m) == KPNP_E_STATE);
	pump(1u);
	TEST_CHECK(kpnp_server_ext_send(S.s, cid, &m) == KPNP_OK);
	TEST_CHECK(kpnp_server_ext_send(S.s, cid, &d) == KPNP_E_STATE);
	for (i = 0u; i < 20u && kpnp_server_ext_send(S.s, cid, &d) == KPNP_E_STATE; i++) {
		pump(1u);
	}
	TEST_CHECK(i < 20u && kpnp_client_ext_send(C.c, &m) == KPNP_OK && kpnp_client_ext_send(C.c, &d) == KPNP_OK);
	pump(5u);
	while (sh_next(&S) == KPNP_OK) {
		got_s = got_s || (S.ev.kind == KPNP_SEV_EXT_MESSAGE && S.ev.u.ext_message.body.n != 0u);
	}
	while (ch_next(&C) == KPNP_OK) {
		got_c = got_c || (C.ev.kind == KPNP_CEV_EXT_MESSAGE && C.ev.u.ext_message.body.n != 0u);
	}
	TEST_CHECK(got_s && got_c);
	close_pair();
}

/* 4.7: the order of the refusals: the message's own fields first (KPNP_E_INVALID, even to a connection that does not
   exist), then the connection (KPNP_E_CLOSED), then its state, its extensions, the limits and the room. */
static void refusal_order(void)
{
	kpnp_ext_msg_out m = out_of(2u, KPNP_EXT_STREAM0, "hi");
	kpnp_ext_msg_out bad = m;

	open_pair();
	pump(10u);
	bad.offset = 32u;
	TEST_CHECK(kpnp_server_ext_send(S.s, kpnp_conn_id_of(0x7777u), &bad) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_server_ext_send(S.s, kpnp_conn_id_of(0x7777u), &m) == KPNP_E_CLOSED);
	bad = m;
	bad.ext = "KP_NOPE_V1";
	TEST_CHECK(kpnp_server_ext_send(S.s, cid, &bad) == KPNP_E_INVALID && kpnp_client_ext_send(C.c, &bad) == KPNP_E_INVALID);
	bad = out_of(2u, KPNP_EXT_STREAM1, "hi");
	TEST_CHECK(kpnp_client_ext_send(C.c, &bad) == KPNP_E_INVALID && kpnp_server_ext_send(S.s, cid, &bad) == KPNP_OK);
	TEST_CHECK(kpnp_client_close(C.c, kpnp_close_reason_of(KPNP_CLOSE_FINISHED), "") == KPNP_OK);
	TEST_CHECK(kpnp_client_ext_send(C.c, &m) == KPNP_E_CLOSED);
	close_pair();
}

/* 4.7: the event is given at the first size of the struct as at its own: a caller built before the member sees the
   kind it may ignore, and one that sets the struct's own size sees the extension's name. */
static void event_sizes(void)
{
	kpnp_ext_msg_out m = out_of(2u, KPNP_EXT_STREAM0, "sized");
	kpnp_client_event ev;
	bool seen = false;

	open_pair();
	pump(10u);
	TEST_CHECK(kpnp_server_ext_send(S.s, cid, &m) == KPNP_OK);
	pump(3u);
	for (;;) {
		memset(&ev, 0, sizeof ev);
		ev.size = (uint32_t)sizeof ev;
		if (kpnp_client_next_event(C.c, &ev) != KPNP_OK) {
			break;
		}
		if (ev.kind == KPNP_CEV_EXT_MESSAGE) {
			seen = true;
			TEST_CHECK(ev.u.ext_message.ext != NULL && ev.u.ext_message.ext->len == sizeof EXT - 1u &&
			           memcmp(ev.u.ext_message.ext->text, EXT, ev.u.ext_message.ext->len) == 0);
			TEST_CHECK(ev.u.ext_message.offset == 2u && ev.u.ext_message.place == KPNP_EXT_STREAM0 &&
			           ev.u.ext_message.body.n == 5u && memcmp(ev.u.ext_message.body.p, "sized", 5u) == 0);
		}
	}
	TEST_CHECK(seen);
	close_pair();
}

TEST_LIST = {
	{"send_from_state_to_arrival", send_from_state_to_arrival},
	{"refusal_order", refusal_order},
	{"event_sizes", event_sizes},
	{NULL, NULL}
};
