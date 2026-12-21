/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.delivery_args: the argument rules of the private headers of the delivery layer (sm/kpnp_ackwin.h,
   sm/kpnp_streams.h, sm/kpnp_pacing.h, conn/kpnp_delivery.h): a NULL argument is KPNP_E_INVALID, the sizes grow
   with their arguments and never wrap, and a configuration the arena cannot hold is KPNP_E_NOMEM. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_arith.h"
#include "conn/kpnp_delivery.h"
#include "conn/kpnp_delivery_impl.h"
#include "kpnp/kpnp.h"
#include "kpnp_test_arena.h"
#include "sm/kpnp_ackwin.h"
#include "sm/kpnp_pacing.h"
#include "sm/kpnp_streams.h"

#define T0 kpnp_time_of(0u)
#define NO_BYTES kpnp_span_of(NULL, 0u)

/* The causes delivery records are the values kpnp.h gives the event. */
_Static_assert(0 + KPNP_DCAUSE_PEER == 0 + KPNP_CAUSE_PEER && 0 + KPNP_DCAUSE_CALLER == 0 + KPNP_CAUSE_CALLER
		&& 0 + KPNP_DCAUSE_PROTOCOL == 0 + KPNP_CAUSE_PROTOCOL && 0 + KPNP_DCAUSE_TIMEOUT == 0 + KPNP_CAUSE_TIMEOUT,
	"the causes of kpnp_delivery_cause are the KPNP_CAUSE_* values");

static kpnp_delivery_config base_config(kpnp_reg_from side)
{
	kpnp_delivery_config c;

	memset(&c, 0, sizeof c);
	c.side = side;
	c.conn = kpnp_conn_id_of(0x5E01C2A7u);
	c.own.mtu = 1200u;
	c.own.rate = kpnp_rate_of(100000u);
	c.own.window = 4096u;
	c.own.max_message = 4096u;
	c.own.ack_delay = kpnp_dur_of(25000u);
	c.send_queue[0] = 8192u;
	c.send_queue[1] = 8192u;
	c.direct_queue = 4096u;
	c.history = 256u;
	return c;
}

static void ackwin_null_arguments(void)
{
	kpnp_ackwin_config cfg = {256u};
	kpnp_ack_report rep;
	kpnp_header h;
	kpnp_ack_range r;

	memset(&h, 0, sizeof h);
	memset(&r, 0, sizeof r);
	TEST_CHECK(kpnp_ackwin_init(NULL, &cfg, T0) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_ackwin_init((kpnp_ackwin *)&cfg, NULL, T0) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_ackwin_sent(NULL, kpnp_seq_of(0u), T0, &r, 1u, kpnp_dur_of(0u)) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_ackwin_on_ack(NULL, &h, T0, &rep) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_ackwin_on_ack((kpnp_ackwin *)&cfg, NULL, T0, &rep) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_ackwin_on_ack((kpnp_ackwin *)&cfg, &h, T0, NULL) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_ackwin_on_time(NULL, T0, &rep) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_ackwin_on_time((kpnp_ackwin *)&cfg, T0, NULL) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_ackwin_size(NULL) == 0u);
}

static void streams_null_arguments(void)
{
	kpnp_stream_tx *tx = NULL;
	kpnp_stream_rx *rx = NULL;
	kpnp_writer w;
	kpnp_ack_range r;
	kpnp_dur_us backoff;
	kpnp_msg_view m;
	uint32_t diag = 0u;
	kpnp_stream_id id = kpnp_stream_id_of(0u);

	memset(&w, 0, sizeof w);
	TEST_CHECK(kpnp_stream_tx_init(tx, id, 1024u, 16u) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_stream_tx_message(tx, kpnp_msg_type_of(9u), NO_BYTES, 4096u, kpnp_stream_off_of(0u))
		== KPNP_E_INVALID);
	TEST_CHECK(kpnp_stream_tx_fill(tx, kpnp_stream_off_of(0u), &w, &r, &backoff) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_stream_rx_init(rx, id, 4096u, 4096u) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_stream_rx_bytes(rx, kpnp_stream_off_of(0u), NO_BYTES, &diag) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_stream_rx_next(rx, &m, &diag) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_stream_rx_scan(rx, &m.type, &diag) == KPNP_E_INVALID);
}

static void pacing_stubs_are_neutral(void)
{
	kpnp_time_us at;

	TEST_CHECK(kpnp_pacing_mtu(NULL) == 576u);
	TEST_CHECK(kpnp_time_eq(kpnp_pacing_wake(NULL), kpnp_time_never()));
	TEST_CHECK(!kpnp_pacing_may_send(NULL, 100u, T0, &at));
	TEST_CHECK(!kpnp_pacing_may_send_empty(NULL));
	TEST_CHECK(kpnp_pacing_counts_of(NULL)->empty_sent == 0u);
}

static void delivery_null_arguments(void)
{
	kpnp_delivery_config cfg = base_config(KPNP_FROM_SERVER);
	kpnp_delivery *d = NULL;
	kpnp_arena a;
	kpnp_delivery_msg m;
	kpnp_delivery_end_info e;
	kpnp_delivery_diag g;
	kpnp_conn_stats st;
	size_t len = 0u;
	uint8_t buf[64];

	kpnp_test_arena_start(&a);
	TEST_CHECK(kpnp_delivery_size(NULL) == 0u);
	TEST_CHECK(kpnp_delivery_create(NULL, &cfg, T0, &d) == KPNP_E_INVALID && d == NULL);
	TEST_CHECK(kpnp_delivery_create(&a, NULL, T0, &d) == KPNP_E_INVALID && d == NULL);
	TEST_CHECK(kpnp_delivery_create(&a, &cfg, T0, NULL) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_datagram(NULL, NO_BYTES, T0) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_next(NULL, &m) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_stream(NULL, kpnp_stream_id_of(0u), kpnp_msg_type_of(9u), NO_BYTES) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_direct(NULL, kpnp_msg_type_of(9u), NO_BYTES, T0) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_peer_hello(NULL, &cfg.own, T0) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_peer_rate(NULL, kpnp_rate_of(1u), T0) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_poll(NULL, T0, kpnp_mspan_of(buf, sizeof buf), &len) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_close(NULL, kpnp_close_reason_of(0u), NO_BYTES, T0) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_end(NULL, &e) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_next_diag(NULL, &g) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_delivery_stats(NULL, &st) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_time_eq(kpnp_delivery_wake(NULL), kpnp_time_never()));
}

/* The size of every part grows with its arguments and a size past what a size_t holds saturates. */
static void sizes_grow_and_saturate(void)
{
	kpnp_ackwin_config few = {16u};
	kpnp_ackwin_config many = {4096u};
	kpnp_delivery_config c1 = base_config(KPNP_FROM_SERVER);
	kpnp_delivery_config c2 = base_config(KPNP_FROM_SERVER);
	kpnp_delivery_config client = base_config(KPNP_FROM_CLIENT);

	TEST_CHECK(kpnp_ackwin_size(&few) < kpnp_ackwin_size(&many));
	TEST_CHECK(kpnp_stream_tx_size(1024u, 8u) < kpnp_stream_tx_size(2048u, 8u));
	TEST_CHECK(kpnp_stream_tx_size(1024u, 8u) < kpnp_stream_tx_size(1024u, 16u));
	TEST_CHECK(kpnp_stream_rx_size(4096u, 4096u) < kpnp_stream_rx_size(8192u, 4096u));
	TEST_CHECK(kpnp_stream_rx_size(4096u, 4096u) < kpnp_stream_rx_size(4096u, 8192u));
	TEST_CHECK(kpnp_stream_tx_size(SIZE_MAX, SIZE_MAX) == SIZE_MAX);
	TEST_CHECK(kpnp_stream_rx_size(UINT64_MAX, UINT64_MAX) == SIZE_MAX);
	TEST_CHECK(kpnp_ackwin_size(&(kpnp_ackwin_config){SIZE_MAX}) == SIZE_MAX);
	c2.own.window = 65536u;
	TEST_CHECK(kpnp_delivery_size(&c1) < kpnp_delivery_size(&c2));
	c2 = c1;
	c2.direct_queue += 1000u;
	TEST_CHECK(kpnp_delivery_size(&c1) < kpnp_delivery_size(&c2));
	TEST_CHECK(kpnp_delivery_size(&client) > 0u);
	c2 = c1;
	c2.own.window = UINT32_MAX;
	TEST_CHECK(kpnp_delivery_size(&c2) > kpnp_delivery_size(&c1));
	c2.history = SIZE_MAX;
	TEST_CHECK(kpnp_delivery_size(&c2) == SIZE_MAX);
}

/* 4.5: a window of 4294967295 is legal; a few arena refuses it, with no wrapped size. */
static void create_refuses_what_the_arena_cannot_hold(void)
{
	uint64_t storage[512];
	kpnp_arena a;
	kpnp_arena_config ac = kpnp_test_arena_config(0, 0, kpnp_mspan_of(storage, sizeof storage), NULL);
	kpnp_delivery_config cfg = base_config(KPNP_FROM_SERVER);
	kpnp_delivery *d = &(kpnp_delivery){0};

	cfg.own.window = UINT32_MAX;
	cfg.own.max_message = UINT32_MAX;
	kpnp_test_arena_start(&a);
	TEST_ASSERT(kpnp_arena_init(&a, &ac) == KPNP_OK);
	TEST_CHECK(kpnp_delivery_create(&a, &cfg, T0, &d) == KPNP_E_NOMEM);
	TEST_CHECK(d == NULL);
	cfg.history = SIZE_MAX;
	TEST_CHECK(kpnp_delivery_create(&a, &cfg, T0, &d) == KPNP_E_NOMEM);
	TEST_CHECK(kpnp_arena_used(&a) == 0u);
	kpnp_arena_release(&a);
}

/* 6.3, REQ-UNKNOWN-006: the reserved type is an even type of 48 to 62, chosen by the identifier. */
static void grease_type_is_reserved_and_even(void)
{
	uint32_t c;

	for (c = 0u; c < 64u; c++) {
		kpnp_msg_type t = kpnp_delivery_grease_type(kpnp_conn_id_of(c));

		TEST_CHECK(t.v >= 48u && t.v <= 62u && t.v % 2u == 0u);
		TEST_CHECK(t.v == 48u + 2u * (c % 8u));
	}
}

TEST_LIST = {
	{ "ackwin_null_arguments", ackwin_null_arguments },
	{ "streams_null_arguments", streams_null_arguments },
	{ "pacing_stubs_are_neutral", pacing_stubs_are_neutral },
	{ "delivery_null_arguments", delivery_null_arguments },
	{ "sizes_grow_and_saturate", sizes_grow_and_saturate },
	{ "create_refuses_what_the_arena_cannot_hold", create_refuses_what_the_arena_cannot_hold },
	{ "grease_type_is_reserved_and_even", grease_type_is_reserved_and_even },
	{ NULL, NULL }
};
