/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Helpers for the tests of the delivery send path (src/conn/kpnp_delivery.h, poll and close): a connection opened
   with the choices a test names, datagrams polled into a copy, and a reader that takes a polled datagram apart
   (its header, its messages, the bytes of its STREAM messages). Not part of the library. Each test file includes
   it and defines DSEND_STORAGE once. */

#ifndef KPNP_TEST_DSEND_H
#define KPNP_TEST_DSEND_H

#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_arith.h"
#include "conn/kpnp_delivery.h"
#include "conn/kpnp_delivery_impl.h"
#include "kpnp/codec.h"
#include "kpnp/kpnp.h"
#include "kpnp_test_arena.h"
#include "kpnp_test_dgram.h"

#define DS_CONN 0x5E01C2A7u
#define AT(us) kpnp_time_of(us)
#define NO_BYTES kpnp_span_of(NULL, 0u)
#define DS_MAX 1500u

/* What a test chooses when it opens a side; zero is the default. */
typedef struct ds_open {
	kpnp_reg_from side;
	uint64_t window;       /* own window; 4096 */
	uint64_t max_message;  /* own max_message; 4096 */
	uint64_t ack_delay_us; /* own ack_delay; 25000 */
	size_t queue;          /* bytes queued per stream; 16384 */
	size_t direct_queue;   /* 1024 */
	size_t history;        /* 64 */
	uint32_t grease;
	uint32_t ignore_rate;
	kpnp_dur_us idle;      /* 30 s */
} ds_open;

static uint8_t ds_storage[1u << 20];
static kpnp_arena ds_arena;
static kpnp_delivery *dl;

static inline void ds_start(const ds_open *o)
{
	kpnp_arena_config ac = kpnp_test_arena_config(0, 0, kpnp_mspan_of(ds_storage, sizeof ds_storage), NULL);
	kpnp_delivery_config cfg;

	memset(&cfg, 0, sizeof cfg);
	cfg.side = o->side;
	cfg.conn = kpnp_conn_id_of(DS_CONN);
	cfg.own.mtu = 1200u;
	cfg.own.rate = kpnp_rate_of(100000u);
	cfg.own.window = o->window != 0u ? o->window : 4096u;
	cfg.own.max_message = o->max_message != 0u ? o->max_message : 4096u;
	cfg.own.ack_delay = kpnp_dur_of(o->ack_delay_us != 0u ? o->ack_delay_us : 25000u);
	cfg.send_queue[0] = o->queue != 0u ? o->queue : 16384u;
	cfg.send_queue[1] = cfg.send_queue[0];
	cfg.direct_queue = o->direct_queue != 0u ? o->direct_queue : 1024u;
	cfg.history = o->history != 0u ? o->history : 64u;
	cfg.pacing.keepalive = kpnp_dur_of(1000000u);
	cfg.pacing.idle = o->idle.v != 0u ? o->idle : kpnp_dur_of(30000000u);
	cfg.pacing.close_gap = kpnp_dur_of(50000u);
	cfg.pacing.ignore_rate = o->ignore_rate;
	cfg.grease = o->grease;
	kpnp_test_arena_start(&ds_arena);
	TEST_ASSERT(kpnp_arena_init(&ds_arena, &ac) == KPNP_OK);
	TEST_ASSERT(kpnp_delivery_create(&ds_arena, &cfg, AT(0u), &dl) == KPNP_OK);
}

static inline void ds_open_as(kpnp_reg_from side)
{
	ds_open o;

	memset(&o, 0, sizeof o);
	o.side = side;
	ds_start(&o);
}

/* A datagram polled: a copy of its bytes. */
typedef struct ds_dg {
	uint8_t b[DS_MAX];
	size_t n;
} ds_dg;

static inline kpnp_result ds_poll(uint64_t t, ds_dg *g)
{
	uint8_t buf[DS_MAX];
	size_t n = 0u;
	kpnp_result res;

	memset(g, 0, sizeof *g);
	res = kpnp_delivery_poll(dl, AT(t), kpnp_mspan_of(buf, sizeof buf), &n);

	g->n = res == KPNP_OK ? n : 0u;
	if (res == KPNP_OK) {
		memcpy(g->b, buf, n);
	}
	return res;
}

/* Polls at t until nothing is left; the number of datagrams, the last in *g (n is zero when none was). */
static inline size_t ds_drain(uint64_t t, ds_dg *g)
{
	size_t k = 0u;
	ds_dg one;

	g->n = 0u;
	while (ds_poll(t, &one) == KPNP_OK && k < 4096u) {
		*g = one;
		k++;
	}
	return k;
}

static inline bool ds_has_ack(const ds_dg *g)
{
	return g->n > 0u && (g->b[0] & KPNP_HEADER_ACK) != 0u;
}

static inline size_t ds_header_len(const ds_dg *g)
{
	return ds_has_ack(g) ? KPNP_HEADER_WITH_ACK : KPNP_HEADER_MIN;
}

static inline uint16_t ds_seq(const ds_dg *g)
{
	return (uint16_t)(g->b[5] | (g->b[6] << 8));
}

/* The messages of a polled datagram, read with the framing of the library. */
typedef struct ds_msg {
	uint64_t type;
	size_t off; /* where it stands in the datagram */
	kpnp_span body;
} ds_msg;

#define DS_MSGS 16u

static inline size_t ds_messages(const ds_dg *g, ds_msg *out)
{
	kpnp_frame_iter it;
	kpnp_msg_view m;
	size_t n = 0u;
	size_t hl = ds_header_len(g);

	it.size = (uint32_t)sizeof it;
	it.pad = 0u;
	m.size = (uint32_t)sizeof m;
	TEST_ASSERT(kpnp_frame_begin(&it, kpnp_span_of(g->b + hl, g->n - hl)) == KPNP_OK);
	while (n < DS_MSGS && kpnp_frame_next(&it, &m) == KPNP_OK) {
		out[n].type = m.type.v;
		out[n].off = (size_t)(m.body.p - g->b);
		out[n].body = m.body;
		n++;
	}
	return n;
}

/* The STREAM messages of a datagram: bytes [a, b) of stream s are all in it. */
static inline bool ds_covers(const ds_dg *g, uint64_t s, uint64_t a, uint64_t b)
{
	ds_msg m[DS_MSGS];
	size_t n = ds_messages(g, m);
	size_t i;
	uint64_t at = a;
	int progress = 1;

	while (at < b && progress != 0) {
		progress = 0;
		for (i = 0u; i < n; i++) {
			kpnp_stream sm;

			memset(&sm, 0, sizeof sm);
			sm.size = (uint32_t)sizeof sm;
			if (m[i].type == KPNP_MSG_STREAM && kpnp_stream_read(m[i].body, KPNP_FROM_SERVER, &sm) == KPNP_OK &&
				sm.stream.v == s && sm.offset.v <= at && at < sm.offset.v + sm.data.n) {
				at = sm.offset.v + sm.data.n;
				progress = 1;
			}
		}
	}
	return at >= b;
}

/* The end of the highest stream byte of stream s the datagram carries; zero when it carries none. */
static inline uint64_t ds_stream_end(const ds_dg *g, uint64_t s)
{
	ds_msg m[DS_MSGS];
	size_t n = ds_messages(g, m);
	size_t i;
	uint64_t end = 0u;

	for (i = 0u; i < n; i++) {
		kpnp_stream sm;

		memset(&sm, 0, sizeof sm);
		sm.size = (uint32_t)sizeof sm;
		if (m[i].type == KPNP_MSG_STREAM && kpnp_stream_read(m[i].body, KPNP_FROM_SERVER, &sm) == KPNP_OK &&
			sm.stream.v == s && sm.offset.v + sm.data.n > end && sm.data.n > 0u) {
			end = sm.offset.v + sm.data.n;
		}
	}
	return end;
}

static inline bool ds_has_type(const ds_dg *g, uint64_t type)
{
	ds_msg m[DS_MSGS];
	size_t n = ds_messages(g, m);
	size_t i;

	for (i = 0u; i < n; i++) {
		if (m[i].type == type) {
			return true;
		}
	}
	return false;
}

/* The datagram holds one message, a CLOSE of this reason and text length. */
static inline bool ds_is_close(const ds_dg *g, uint64_t reason, size_t text_n)
{
	ds_msg m[DS_MSGS];
	kpnp_close cl;

	memset(&cl, 0, sizeof cl);
	cl.size = (uint32_t)sizeof cl;
	return ds_messages(g, m) == 1u && m[0].type == KPNP_MSG_CLOSE && kpnp_close_read(m[0].body, &cl) == KPNP_OK &&
		cl.reason.v == reason && cl.text.n == text_n;
}

/* The peer's datagram of sequence seq with no message, at t; with the acknowledgement fields when ack >= 0. */
static inline kpnp_result ds_feed(uint64_t t, uint16_t seq, int ack, uint32_t bits)
{
	kpnp_dg g;

	kpnp_dg_start(&g, DS_CONN, seq);
	if (ack >= 0) {
		kpnp_dg_acking(&g, (uint16_t)ack, bits, 0u);
	}
	return kpnp_delivery_datagram(dl, kpnp_dg_span(&g), AT(t));
}

/* The peer's HELLO values reach the side: mtu, rate, window and max_message, and the default ack_delay of 25 ms. */
static inline void ds_hello_with(uint64_t t, const kpnp_delivery_limits *p)
{
	TEST_ASSERT(kpnp_delivery_peer_hello(dl, p, AT(t)) == KPNP_OK);
}

static inline void ds_hello(uint64_t t, uint32_t mtu, uint64_t rate, uint64_t window, uint64_t max_message)
{
	kpnp_delivery_limits p;

	p.mtu = mtu;
	p.rate = kpnp_rate_of(rate);
	p.window = window;
	p.max_message = max_message;
	p.ack_delay = kpnp_dur_of(25000u);
	ds_hello_with(t, &p);
}

/* The peer's HELLO with an ack_delay of ack_us microseconds and the other values generous. */
static inline void ds_hello_ack_delay(uint64_t t, uint64_t ack_us)
{
	kpnp_delivery_limits p;

	p.mtu = 1200u;
	p.rate = kpnp_rate_of(100000u);
	p.window = 65536u;
	p.max_message = 65536u;
	p.ack_delay = kpnp_dur_of(ack_us);
	ds_hello_with(t, &p);
}

/* A message for stream s with a body of n bytes of the value fill. */
static inline kpnp_result ds_stream(uint32_t s, uint64_t type, size_t n, uint8_t fill)
{
	uint8_t body[8192];

	memset(body, fill, n);
	return kpnp_delivery_stream(dl, kpnp_stream_id_of(s), kpnp_msg_type_of(type), kpnp_span_of(body, n));
}

/* The well-formed HELLO the vectors use: type 9, "offered" 1. */
static inline kpnp_result ds_send_hello(uint32_t s)
{
	static const uint8_t body[] = {0x01, 0x01, 0x01};

	return kpnp_delivery_stream(dl, kpnp_stream_id_of(s), kpnp_msg_type_of(KPNP_MSG_HELLO),
		kpnp_span_of(body, sizeof body));
}

static inline bool ds_ended(kpnp_delivery_cause cause, uint64_t reason, uint32_t diag)
{
	kpnp_delivery_end_info e;

	return kpnp_delivery_end(dl, &e) == KPNP_OK && e.cause == cause && e.reason.v == reason && e.diag == diag;
}

static inline bool ds_open_still(void)
{
	kpnp_delivery_end_info e;

	return kpnp_delivery_end(dl, &e) == KPNP_E_STATE;
}

#endif /* KPNP_TEST_DSEND_H */
