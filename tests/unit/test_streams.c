/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.streams: the two reliable streams of Sections 6.1 and 6.4 (src/sm/kpnp_streams.h). */

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_count.h"
#include "kpnp/diag.h"
#include "kpnp_test_stream_pipe.h"

#define W4096 4096u
#define MAX_RANGES 64u

static kpnp_stream_off off_of(uint64_t v)
{
	return kpnp_stream_off_of(v);
}

static kpnp_stream_tx *tx_new(uint32_t id, size_t queue, size_t segs)
{
	kpnp_stream_tx *s = (kpnp_stream_tx *)calloc(1u, kpnp_stream_tx_size(queue, segs));

	TEST_ASSERT(s != NULL);
	TEST_ASSERT(kpnp_stream_tx_init(s, kpnp_stream_id_of(id), queue, segs) == KPNP_OK);
	return s;
}

static kpnp_stream_rx *rx_new(uint64_t window, uint64_t max_message)
{
	kpnp_stream_rx *s = (kpnp_stream_rx *)calloc(1u, kpnp_stream_rx_size(window, max_message));

	TEST_ASSERT(s != NULL);
	TEST_ASSERT(kpnp_stream_rx_init(s, kpnp_stream_id_of(0u), window, max_message) == KPNP_OK);
	return s;
}

static kpnp_result put(kpnp_stream_rx *rx, uint64_t off, const uint8_t *p, size_t n, uint32_t *diag)
{
	return kpnp_stream_rx_bytes(rx, off_of(off), kpnp_span_of(p, n), diag);
}

/* The bytes of one message in a stream: type, length, body of the pattern of message k. */
static size_t msg_bytes(uint8_t *out, size_t cap, uint64_t type, size_t k, size_t body_len)
{
	uint8_t body[4096];
	size_t used = 0u;
	size_t i;

	TEST_ASSERT(body_len <= sizeof body);
	for (i = 0u; i < body_len; i++) {
		body[i] = kpnp_test_pipe_byte(k, i);
	}
	TEST_ASSERT(kpnp_frame_write(kpnp_msg_type_of(type), kpnp_span_of(body, body_len), kpnp_mspan_of(out, cap), &used) ==
		KPNP_OK);
	return used;
}

/* Whether the receiver's next message is message k of the pattern with this type and body length. */
static int next_is(kpnp_stream_rx *rx, uint64_t type, size_t k, size_t body_len)
{
	kpnp_msg_view m;
	uint32_t diag = 0u;
	size_t i;

	if (kpnp_stream_rx_next(rx, &m, &diag) != KPNP_OK || m.type.v != type || m.body.n != body_len) {
		return 0;
	}
	for (i = 0u; i < body_len; i++) {
		if (m.body.p[i] != kpnp_test_pipe_byte(k, i)) {
			return 0;
		}
	}
	return 1;
}

static int none_next(kpnp_stream_rx *rx)
{
	kpnp_msg_view m;
	uint32_t diag = 0u;

	return kpnp_stream_rx_next(rx, &m, &diag) == KPNP_EMPTY;
}

/* Reads the STREAM message at the start of a filled datagram. */
static int decode(const uint8_t *b, size_t n, kpnp_stream *st)
{
	kpnp_frame_iter it;
	kpnp_msg_view m;

	memset(&it, 0, sizeof it);
	memset(&m, 0, sizeof m);
	it.size = (uint32_t)sizeof it;
	m.size = (uint32_t)sizeof m;
	memset(st, 0, sizeof *st);
	st->size = (uint32_t)sizeof *st;
	return kpnp_frame_begin(&it, kpnp_span_of(b, n)) == KPNP_OK && kpnp_frame_next(&it, &m) == KPNP_OK &&
	       m.type.v == KPNP_MSG_STREAM && kpnp_stream_read(m.body, KPNP_FROM_SERVER, st) == KPNP_OK;
}

typedef struct sent_ranges {
	kpnp_ack_range r[MAX_RANGES];
	size_t n;
	uint64_t bytes;
} sent_ranges;

/* Fills datagrams of room bytes until the sender has nothing it may send; checks that each STREAM message is the
   range the sender reported for it. */
static void fill_all(kpnp_stream_tx *tx, uint64_t limit, size_t room, sent_ranges *out)
{
	uint8_t buf[KPNP_TEST_PIPE_DGRAM];

	out->n = 0u;
	out->bytes = 0u;
	while (out->n < MAX_RANGES) {
		kpnp_writer w;
		kpnp_dur_us backoff;
		kpnp_ack_range r;
		kpnp_stream st;

		kpnp_writer_init(&w, kpnp_mspan_of(buf, room));
		if (kpnp_stream_tx_fill(tx, off_of(limit), &w, &r, &backoff) != KPNP_OK) {
			break;
		}
		TEST_CHECK(decode(buf, kpnp_writer_written(&w).n, &st));
		TEST_CHECK(st.offset.v == r.off.v && st.data.n == r.len && r.len > 0u);
		out->r[out->n++] = r;
		out->bytes += r.len;
	}
}

static void queue_msg(kpnp_stream_tx *tx, uint64_t type, size_t k, size_t body_len)
{
	uint8_t body[8192];
	size_t i;

	TEST_ASSERT(body_len <= sizeof body);
	for (i = 0u; i < body_len; i++) {
		body[i] = kpnp_test_pipe_byte(k, i);
	}
	TEST_ASSERT(kpnp_stream_tx_message(tx, kpnp_msg_type_of(type), kpnp_span_of(body, body_len), 65536u,
		    off_of(UINT64_MAX)) == KPNP_OK);
}

/* ---- the window, at both ends ---- */

static void window_off_by_one_send(void)
{
	/* 6.4, REQ-STREAM-003: with U = 0 and W = 4096 the bytes 0 to 4095 go and the byte 4096 does not */
	kpnp_stream_tx *tx = tx_new(0u, 8192u, 64u);
	sent_ranges sr;
	size_t k;

	for (k = 0u; k < 3u; k++) {
		queue_msg(tx, 66u, k, 1500u);
	}
	fill_all(tx, W4096, 1000u, &sr);
	TEST_CHECK(sr.bytes == W4096);
	TEST_CHECK(sr.r[sr.n - 1u].off.v + sr.r[sr.n - 1u].len == W4096);
	TEST_CHECK(sr.r[0].off.v == 0u);
	/* one byte more room: the byte at 4096 is still not sent */
	fill_all(tx, W4096, 1000u, &sr);
	TEST_CHECK(sr.n == 0u);
	/* acknowledging the first range moves U and with it the bound */
	{
		kpnp_ack_range first;
		kpnp_writer w;
		uint8_t buf[1400];
		kpnp_dur_us b;
		kpnp_ack_range r;

		first.stream = kpnp_stream_id_of(0u);
		first.off = off_of(0u);
		first.len = W4096;
		kpnp_stream_tx_acked(tx, &first);
		TEST_CHECK(kpnp_stream_tx_unacked(tx).v == W4096);
		kpnp_writer_init(&w, kpnp_mspan_of(buf, sizeof buf));
		TEST_CHECK(kpnp_stream_tx_fill(tx, off_of(W4096 + W4096), &w, &r, &b) == KPNP_OK);
		TEST_CHECK(r.off.v == W4096);
	}
	free(tx);
}

static void window_off_by_one_recv(void)
{
	/* 6.4, REQ-STREAM-004, -008, -009: with D = 0 the byte 4095 is held and the byte 4096 is a protocol error */
	kpnp_stream_rx *rx = rx_new(W4096, 65536u);
	uint8_t b[16];
	uint32_t diag = 0u;

	memset(b, 0xA5, sizeof b);
	TEST_CHECK(put(rx, W4096 - 1u, b, 1u, &diag) == KPNP_OK);
	TEST_CHECK(kpnp_stream_rx_delivered(rx).v == 0u);
	TEST_CHECK(kpnp_stream_rx_counts(rx)->held_max == 1u);
	TEST_CHECK(put(rx, W4096, b, 1u, &diag) == KPNP_E_PROTOCOL && diag == KPNP_DIAG_STREAM_WINDOW);
	diag = 0u;
	TEST_CHECK(put(rx, W4096 - 8u, b, 16u, &diag) == KPNP_E_PROTOCOL && diag == KPNP_DIAG_STREAM_WINDOW);
	/* a message that is wholly refused takes none of its bytes */
	TEST_CHECK(kpnp_stream_rx_counts(rx)->held_max == 1u);
	/* the bound follows D: after 100 contiguous bytes the byte at 4195 is held and 4196 is not */
	{
		uint8_t head[100];

		memset(head, 0x11, sizeof head);
		TEST_CHECK(put(rx, 0u, head, sizeof head, &diag) == KPNP_OK);
		TEST_CHECK(kpnp_stream_rx_delivered(rx).v == 100u);
		TEST_CHECK(put(rx, 4195u, b, 1u, &diag) == KPNP_OK);
		diag = 0u;
		TEST_CHECK(put(rx, 4196u, b, 1u, &diag) == KPNP_E_PROTOCOL && diag == KPNP_DIAG_STREAM_WINDOW);
	}
	free(rx);
}

static void delivered_is_contiguous_bytes(void)
{
	/* Section 2, "delivered": D counts the bytes received from offset 0 whether or not a message is whole, so
	   the receiver's bound D + W moves with the bytes and never waits for a message */
	kpnp_stream_rx *rx = rx_new(W4096, 65536u);
	uint8_t head[W4096];
	uint8_t tail[100];
	uint32_t diag = 0u;
	size_t used;

	/* a message of 10000 bytes: type, a two-byte length, the body */
	used = 0u;
	head[used++] = 66u;
	head[used++] = (uint8_t)((10000u & 0x7Fu) | 0x80u);
	head[used++] = (uint8_t)(10000u >> 7);
	while (used < sizeof head) {
		head[used] = kpnp_test_pipe_byte(0u, used - 3u);
		used++;
	}
	TEST_CHECK(put(rx, 0u, head, sizeof head, &diag) == KPNP_OK);
	TEST_CHECK(kpnp_stream_rx_delivered(rx).v == W4096);
	TEST_CHECK(none_next(rx));
	memset(tail, 0x33, sizeof tail);
	TEST_CHECK(put(rx, 2u * W4096 - sizeof tail, tail, sizeof tail, &diag) == KPNP_OK);
	diag = 0u;
	TEST_CHECK(put(rx, 2u * W4096 - sizeof tail + 1u, tail, sizeof tail, &diag) == KPNP_E_PROTOCOL);
	free(rx);
}

static void message_over_window_in_order(void)
{
	/* REQ-STREAM-003, -004, -006, -008; REQ-FRAME-004: window 4096, max_message 65536, both legal: a message of
	   60000 bytes passes in order without a stall and without a protocol error */
	static const size_t lens[] = {60000u};
	kpnp_test_pipe *p = (kpnp_test_pipe *)calloc(1u, sizeof *p);

	TEST_ASSERT(p != NULL);
	p->tx = tx_new(0u, 65600u, 128u);
	p->rx = rx_new(W4096, 65536u);
	p->window = W4096;
	p->max_message = 65536u;
	p->lens = lens;
	p->count = COUNT_OF(lens);
	p->room_min = 1200u;
	p->room_max = 1200u;
	p->rng = kpnp_test_rand_seed(1u);
	TEST_CHECK(kpnp_test_pipe_run(p, 200u));
	TEST_CHECK(p->got == 1u);
	TEST_CHECK(kpnp_stream_rx_delivered(p->rx).v == 60004u);
	TEST_CHECK(kpnp_stream_rx_counts(p->rx)->delivered == 60004u);
	TEST_CHECK(kpnp_stream_tx_counts(p->tx)->sent == 60004u && kpnp_stream_tx_counts(p->tx)->resent == 0u);
	free(p->tx);
	free(p->rx);
	free(p);
}

static void message_over_window_under_loss(void)
{
	/* the same message with a third of the datagrams lost, some late, and the rest out of order */
	static const size_t lens[] = {60000u, 17u, 5000u};
	kpnp_test_pipe *p = (kpnp_test_pipe *)calloc(1u, sizeof *p);

	TEST_ASSERT(p != NULL);
	p->tx = tx_new(0u, 65600u, 128u);
	p->rx = rx_new(W4096, 65536u);
	p->window = W4096;
	p->max_message = 65536u;
	p->lens = lens;
	p->count = COUNT_OF(lens);
	p->room_min = 300u;
	p->room_max = KPNP_MTU_MAX;
	p->loss_pct = 30u;
	p->late_pct = 5u;
	p->reorder = 1;
	p->rng = kpnp_test_rand_seed(7u);
	TEST_CHECK(kpnp_test_pipe_run(p, 5000u));
	TEST_CHECK(p->got == COUNT_OF(lens));
	TEST_CHECK(kpnp_stream_tx_counts(p->tx)->resent > 0u);
	TEST_CHECK(kpnp_stream_rx_counts(p->rx)->held_max <= W4096);
	free(p->tx);
	free(p->rx);
	free(p);
}

static void pre_hello_cap_is_absolute(void)
{
	/* 4.5, REQ-HELLO-013, REQ-STREAM-003: before the peer's HELLO no byte goes at an offset of 4096 or more,
	   whatever U is: the cap is the limit given, not U + 4096 */
	kpnp_stream_tx *tx = tx_new(0u, 12000u, 64u);
	sent_ranges sr;
	size_t i;
	kpnp_stream_off cap = off_of(KPNP_PRE_HELLO_STREAM_OFFSET);

	queue_msg(tx, 66u, 0u, 1500u);
	queue_msg(tx, 66u, 1u, 1500u);
	queue_msg(tx, 66u, 2u, 1500u);
	queue_msg(tx, 66u, 3u, 1500u);
	queue_msg(tx, 66u, 4u, 1500u);
	queue_msg(tx, 66u, 5u, 1500u);
	queue_msg(tx, 66u, 6u, 1500u);
	fill_all(tx, cap.v, KPNP_MTU_MAX, &sr);
	TEST_CHECK(sr.bytes == KPNP_PRE_HELLO_STREAM_OFFSET);
	for (i = 0u; i < sr.n; i++) {
		kpnp_stream_tx_acked(tx, &sr.r[i]);
	}
	TEST_CHECK(kpnp_stream_tx_unacked(tx).v == KPNP_PRE_HELLO_STREAM_OFFSET);
	fill_all(tx, cap.v, KPNP_MTU_MAX, &sr);
	TEST_CHECK(sr.n == 0u);
	/* the HELLO arrives: the bound is U + W */
	fill_all(tx, kpnp_stream_tx_unacked(tx).v + W4096, KPNP_MTU_MAX, &sr);
	TEST_CHECK(sr.bytes == W4096 && sr.r[0].off.v == KPNP_PRE_HELLO_STREAM_OFFSET);
	free(tx);
}

static void lost_bytes_stop_at_the_limit(void)
{
	/* REQ-STREAM-003, REQ-HELLO-013: a lost range is sent again only below the limit */
	kpnp_stream_tx *tx = tx_new(0u, 8192u, 64u);
	sent_ranges sr;
	kpnp_ack_range lost;

	queue_msg(tx, 66u, 0u, 4000u);
	fill_all(tx, 1000u, KPNP_MTU_MAX, &sr);
	TEST_CHECK(sr.bytes == 1000u);
	lost = sr.r[sr.n - 1u];
	lost.off = off_of(900u);
	lost.len = 100u;
	kpnp_stream_tx_lost(tx, &lost, kpnp_dur_of(50000u));
	fill_all(tx, 950u, KPNP_MTU_MAX, &sr);
	TEST_CHECK(sr.bytes == 50u && sr.r[0].off.v == 900u);
	fill_all(tx, 950u, KPNP_MTU_MAX, &sr);
	TEST_CHECK(sr.n == 0u);
	free(tx);
}

/* ---- bytes in any order ---- */

static int next_perm(size_t *a, size_t n)
{
	size_t i = n - 1u;
	size_t j = n - 1u;
	size_t t;

	while (i > 0u && a[i - 1u] >= a[i]) {
		i--;
	}
	if (i == 0u) {
		return 0;
	}
	while (a[j] <= a[i - 1u]) {
		j--;
	}
	t = a[i - 1u];
	a[i - 1u] = a[j];
	a[j] = t;
	for (j = n - 1u; i < j; i++, j--) {
		t = a[i];
		a[i] = a[j];
		a[j] = t;
	}
	return 1;
}

static void bytes_every_order(void)
{
	/* REQ-STREAM-004, -006: every order of five segments of three messages gives the same messages once */
	uint8_t stream[64];
	size_t n = 0u;
	size_t order[5] = {0u, 1u, 2u, 3u, 4u};
	size_t perms = 0u;
	kpnp_stream_rx *rx = rx_new(64u, 40u);

	n += msg_bytes(stream + n, sizeof stream - n, 66u, 0u, 12u);
	n += msg_bytes(stream + n, sizeof stream - n, 68u, 1u, 20u);
	n += msg_bytes(stream + n, sizeof stream - n, 70u, 2u, 12u);
	TEST_ASSERT(n == 50u);
	do {
		uint32_t diag = 0u;
		size_t i;
		int ok = 1;

		TEST_ASSERT(kpnp_stream_rx_init(rx, kpnp_stream_id_of(0u), 64u, 40u) == KPNP_OK);
		for (i = 0u; i < 5u; i++) {
			ok = ok && put(rx, order[i] * 10u, stream + order[i] * 10u, 10u, &diag) == KPNP_OK;
		}
		ok = ok && kpnp_stream_rx_delivered(rx).v == 50u;
		ok = ok && next_is(rx, 66u, 0u, 12u) && next_is(rx, 68u, 1u, 20u) && next_is(rx, 70u, 2u, 12u) && none_next(rx);
		TEST_CHECK(ok);
		perms++;
	} while (next_perm(order, 5u));
	TEST_CHECK(perms == 120u);
	free(rx);
}

static void bytes_held_twice(void)
{
	/* REQ-STREAM-004: bytes already held have no effect, and are not compared with what is held */
	uint8_t stream[32];
	uint8_t other[32];
	size_t n = msg_bytes(stream, sizeof stream, 66u, 0u, 20u);
	kpnp_stream_rx *rx = rx_new(W4096, 100u);
	uint32_t diag = 0u;

	memset(other, 0xEE, sizeof other);
	TEST_ASSERT(n == 22u);
	TEST_CHECK(put(rx, 10u, stream + 10u, 6u, &diag) == KPNP_OK);
	TEST_CHECK(put(rx, 10u, stream + 10u, 6u, &diag) == KPNP_OK);
	TEST_CHECK(put(rx, 12u, other, 8u, &diag) == KPNP_OK); /* the bytes 12 to 15 held, 16 to 19 new */
	TEST_CHECK(kpnp_stream_rx_counts(rx)->held_max == 10u);
	TEST_CHECK(put(rx, 0u, stream, 10u, &diag) == KPNP_OK);
	TEST_CHECK(kpnp_stream_rx_delivered(rx).v == 20u);
	TEST_CHECK(put(rx, 20u, stream + 20u, 2u, &diag) == KPNP_OK);
	TEST_CHECK(kpnp_stream_rx_counts(rx)->delivered == 22u);
	{
		kpnp_msg_view m;
		size_t i;
		int ok;

		TEST_CHECK(kpnp_stream_rx_next(rx, &m, &diag) == KPNP_OK && m.body.n == 20u);
		/* body bytes 0 to 13 are those first held; 14 to 17 are the second copy's new bytes, 18 and 19 the last */
		ok = 1;
		for (i = 0u; i < 14u; i++) {
			ok = ok && m.body.p[i] == kpnp_test_pipe_byte(0u, i);
		}
		for (i = 14u; i < 18u; i++) {
			ok = ok && m.body.p[i] == 0xEEu;
		}
		for (i = 18u; i < 20u; i++) {
			ok = ok && m.body.p[i] == kpnp_test_pipe_byte(0u, i);
		}
		TEST_CHECK(ok);
	}
	free(rx);
}

static void byte_below_delivered(void)
{
	/* REQ-STREAM-004: bytes below D have no effect, whether they lie in the message buffer or were read */
	uint8_t stream[64];
	size_t n = 0u;
	kpnp_stream_rx *rx = rx_new(W4096, 100u);
	uint32_t diag = 0u;
	uint8_t junk[20];

	memset(junk, 0xCC, sizeof junk);
	n += msg_bytes(stream + n, sizeof stream - n, 66u, 0u, 10u);
	n += msg_bytes(stream + n, sizeof stream - n, 68u, 1u, 10u);
	TEST_CHECK(put(rx, 0u, stream, 20u, &diag) == KPNP_OK);
	TEST_CHECK(put(rx, 5u, junk, 10u, &diag) == KPNP_OK);
	TEST_CHECK(kpnp_stream_rx_delivered(rx).v == 20u);
	TEST_CHECK(next_is(rx, 66u, 0u, 10u));
	TEST_CHECK(put(rx, 0u, junk, 20u, &diag) == KPNP_OK);
	/* a message that starts below D and ends above it takes only the new bytes */
	TEST_CHECK(put(rx, 15u, stream + 15u, 9u, &diag) == KPNP_OK);
	TEST_CHECK(kpnp_stream_rx_delivered(rx).v == 24u);
	TEST_CHECK(put(rx, 24u, stream + 24u, n - 24u, &diag) == KPNP_OK);
	TEST_CHECK(next_is(rx, 68u, 1u, 10u) && none_next(rx));
	free(rx);
}

static void empty_stream_message(void)
{
	/* 6.4, REQ-STREAM-015: a STREAM message with no byte carries nothing and is accepted at any offset */
	kpnp_stream_rx *rx = rx_new(W4096, 100u);
	uint32_t diag = 0u;
	uint8_t b[1] = {0u};
	kpnp_span none = kpnp_span_of(b, 0u);

	TEST_CHECK(kpnp_stream_rx_bytes(rx, off_of(0u), none, &diag) == KPNP_OK);
	TEST_CHECK(kpnp_stream_rx_bytes(rx, off_of(W4096), none, &diag) == KPNP_OK);
	TEST_CHECK(kpnp_stream_rx_bytes(rx, off_of(5u * W4096), none, &diag) == KPNP_OK);
	TEST_CHECK(kpnp_stream_rx_bytes(rx, off_of(UINT64_MAX), none, &diag) == KPNP_OK);
	TEST_CHECK(kpnp_stream_rx_delivered(rx).v == 0u);
	TEST_CHECK(kpnp_stream_rx_counts(rx)->held_max == 0u && kpnp_stream_rx_counts(rx)->delivered == 0u);
	TEST_CHECK(none_next(rx));
	free(rx);
}

static void end_past_max(void)
{
	/* 6.4, REQ-STREAM-013: an offset plus a length past 2^64 - 1 is a protocol error; the byte at 2^64 - 1 is never
	   sent. An end of exactly 2^64 - 1 lies far beyond the window of a receiver that has not delivered nearly 2^64
	   bytes, so only its refusal by the window is shown here (a window refusal has the other diagnostic code) */
	kpnp_stream_rx *rx = rx_new(W4096, 100u);
	uint8_t b[16];
	uint32_t diag = 0u;
	size_t i;
	static const struct {
		uint64_t off;
		size_t len;
		uint32_t diag;
	} cases[] = {
		{UINT64_MAX, 1u, KPNP_DIAG_STREAM_END},
		{UINT64_MAX - 1u, 2u, KPNP_DIAG_STREAM_END},
		{UINT64_MAX - 3u, 8u, KPNP_DIAG_STREAM_END},
		{UINT64_MAX - 15u, 16u, KPNP_DIAG_STREAM_END},
		{UINT64_MAX - 16u, 16u, KPNP_DIAG_STREAM_WINDOW}, /* the end is 2^64 - 1, beyond the window */
		{UINT64_MAX - 1u, 1u, KPNP_DIAG_STREAM_WINDOW},
	};

	memset(b, 0, sizeof b);
	for (i = 0u; i < COUNT_OF(cases); i++) {
		diag = 0u;
		TEST_CHECK(put(rx, cases[i].off, b, cases[i].len, &diag) == KPNP_E_PROTOCOL);
		TEST_CHECK(diag == cases[i].diag);
		TEST_MSG("case %u: diag %u", (unsigned)i, (unsigned)diag);
	}
	TEST_CHECK(kpnp_stream_rx_delivered(rx).v == 0u && kpnp_stream_rx_counts(rx)->held_max == 0u);
	free(rx);
}

/* ---- messages in a stream ---- */

static void message_cut_every_byte(void)
{
	/* 6.1, last sentence: a varint or a body that the delivered bytes cut short is waited for, never malformed.
	   Two messages: a short one, and one with a two-byte type, a two-byte length and a body of 300 */
	uint8_t stream[400];
	size_t n = msg_bytes(stream, sizeof stream, 11u, 0u, 5u);
	size_t first = n;
	size_t cut;
	kpnp_stream_rx *rx = rx_new(W4096, 1000u);

	n += msg_bytes(stream + n, sizeof stream - n, 200u, 1u, 300u);
	TEST_ASSERT(n == 7u + 304u);
	for (cut = 0u; cut < n; cut++) {
		uint32_t diag = 0u;
		int ok;

		TEST_ASSERT(kpnp_stream_rx_init(rx, kpnp_stream_id_of(0u), W4096, 1000u) == KPNP_OK);
		ok = put(rx, 0u, stream, cut, &diag) == KPNP_OK;
		if (cut < first) {
			ok = ok && none_next(rx);
		} else {
			ok = ok && next_is(rx, 11u, 0u, 5u) && none_next(rx);
		}
		ok = ok && put(rx, cut, stream + cut, n - cut, &diag) == KPNP_OK;
		if (cut < first) {
			ok = ok && next_is(rx, 11u, 0u, 5u);
		}
		ok = ok && next_is(rx, 200u, 1u, 300u) && none_next(rx);
		TEST_CHECK(ok);
		TEST_MSG("cut at %u", (unsigned)cut);
	}
	free(rx);
}

static void length_over_max_message_at_once(void)
{
	/* 6.2, REQ-FRAME-004: a length over max_message is a protocol error as soon as it is read, before any body */
	kpnp_stream_rx *rx = rx_new(W4096, 100u);
	kpnp_msg_view m;
	uint32_t diag = 0u;
	static const uint8_t over1[] = {9u, 101u};            /* 101, one byte of length */
	static const uint8_t over2[] = {9u, 0xACu, 0x02u};    /* 300, two bytes of length */

	TEST_CHECK(put(rx, 0u, over1, sizeof over1, &diag) == KPNP_OK);
	TEST_CHECK(kpnp_stream_rx_next(rx, &m, &diag) == KPNP_E_PROTOCOL && diag == KPNP_DIAG_STREAM_MAX_MESSAGE);
	TEST_ASSERT(kpnp_stream_rx_init(rx, kpnp_stream_id_of(0u), W4096, 100u) == KPNP_OK);
	diag = 0u;
	TEST_CHECK(put(rx, 0u, over2, sizeof over2, &diag) == KPNP_OK);
	TEST_CHECK(kpnp_stream_rx_next(rx, &m, &diag) == KPNP_E_PROTOCOL && diag == KPNP_DIAG_STREAM_MAX_MESSAGE);
	free(rx);
}

static void message_of_exactly_max_message(void)
{
	/* REQ-FRAME-004, REQ-FRAME-003: a body of max_message passes, a body of one more does not */
	uint8_t stream[200];
	kpnp_stream_rx *rx = rx_new(W4096, 100u);
	uint32_t diag = 0u;
	size_t n = msg_bytes(stream, sizeof stream, 66u, 0u, 100u);
	kpnp_msg_view m;
	static const uint8_t over[] = {66u, 101u};

	TEST_CHECK(put(rx, 0u, stream, n, &diag) == KPNP_OK);
	TEST_CHECK(next_is(rx, 66u, 0u, 100u) && none_next(rx));
	TEST_CHECK(put(rx, n, over, sizeof over, &diag) == KPNP_OK);
	TEST_CHECK(kpnp_stream_rx_next(rx, &m, &diag) == KPNP_E_PROTOCOL);
	free(rx);
}

static void malformed_in_stream(void)
{
	/* 6.1, REQ-INT-005: a malformed type or length in a stream is a protocol error; a varint that is only cut
	   short is waited for */
	static const uint8_t type_long[] = {0x80u, 0x80u, 0x80u, 0x80u, 0x80u, 0x80u, 0x80u, 0x80u, 0x80u, 0x80u};
	static const uint8_t type_last_zero[] = {0x80u, 0x00u};
	static const uint8_t length_last_zero[] = {9u, 0x80u, 0x00u};
	static const uint8_t type_cut[] = {0x80u};
	static const uint8_t length_cut[] = {9u, 0x80u};
	static const struct {
		const uint8_t *p;
		size_t n;
		int malformed;
	} cases[] = {
		{type_long, sizeof type_long, 1},
		{type_last_zero, sizeof type_last_zero, 1},
		{length_last_zero, sizeof length_last_zero, 1},
		{type_cut, sizeof type_cut, 0},
		{length_cut, sizeof length_cut, 0},
	};
	size_t i;

	for (i = 0u; i < COUNT_OF(cases); i++) {
		kpnp_stream_rx *rx = rx_new(W4096, 100u);
		kpnp_msg_view m;
		uint32_t diag = 0u;
		kpnp_result r;

		TEST_CHECK(put(rx, 0u, cases[i].p, cases[i].n, &diag) == KPNP_OK);
		r = kpnp_stream_rx_next(rx, &m, &diag);
		if (cases[i].malformed) {
			TEST_CHECK(r == KPNP_E_PROTOCOL && diag == KPNP_DIAG_STREAM_MALFORMED);
		} else {
			TEST_CHECK(r == KPNP_EMPTY);
		}
		TEST_MSG("case %u", (unsigned)i);
		free(rx);
	}
}

static void messages_straddle_the_buffers(void)
{
	/* 6.1, 6.2: a message may straddle the end of the window's ring and the end of the message buffer; here a
	   window of 64 and a message buffer of 50 take 300 bytes of 5-byte messages in chunks of 7 */
	uint8_t stream[300];
	kpnp_stream_rx *rx = rx_new(64u, 30u);
	size_t n = 0u;
	size_t k = 0u;
	size_t at = 0u;
	size_t got = 0u;
	uint32_t diag = 0u;

	while (n + 5u <= sizeof stream) {
		n += msg_bytes(stream + n, sizeof stream - n, 66u, k++, 3u);
	}
	while (at < n) {
		size_t len = n - at < 7u ? n - at : 7u;

		TEST_CHECK(put(rx, at, stream + at, len, &diag) == KPNP_OK);
		at += len;
		while (next_is(rx, 66u, got, 3u)) {
			got++;
		}
	}
	TEST_CHECK(got == k);
	TEST_CHECK(kpnp_stream_rx_delivered(rx).v == n);
	free(rx);
}

/* Whether the next message kpnp_stream_rx_scan passes has this type. */
static int scan_is(kpnp_stream_rx *rx, uint64_t type)
{
	kpnp_msg_type t = kpnp_msg_type_of(0u);
	uint32_t diag = 0u;

	return kpnp_stream_rx_scan(rx, &t, &diag) == KPNP_OK && t.v == type;
}

static int scan_empty(kpnp_stream_rx *rx)
{
	kpnp_msg_type t;
	uint32_t diag = 0u;

	return kpnp_stream_rx_scan(rx, &t, &diag) == KPNP_EMPTY;
}

static void scan_passes_what_next_takes(void)
{
	/* 6.2, 6.4: scan passes each whole message once, in order, without taking it, whether its bytes are in the
	   message buffer or still in the ring: a message buffer of 30 + 20 bytes and 8 messages of 12 bytes. A message
	   cut short is not passed until its last byte is delivered */
	uint8_t stream[200];
	kpnp_stream_rx *rx = rx_new(W4096, 30u);
	uint32_t diag = 0u;
	size_t n = 0u;
	size_t k;

	for (k = 0u; k < 8u; k++) {
		n += msg_bytes(stream + n, sizeof stream - n, 60u + 2u * k, k, 10u);
	}
	TEST_ASSERT(n == 96u);
	TEST_CHECK(put(rx, 0u, stream, 90u, &diag) == KPNP_OK);
	for (k = 0u; k < 7u; k++) {
		TEST_CHECK(scan_is(rx, 60u + 2u * k));
	}
	TEST_CHECK(scan_empty(rx) && scan_empty(rx));
	TEST_CHECK(next_is(rx, 60u, 0u, 10u) && next_is(rx, 62u, 1u, 10u));
	TEST_CHECK(put(rx, 90u, stream + 90u, 6u, &diag) == KPNP_OK);
	TEST_CHECK(scan_is(rx, 74u) && scan_empty(rx));
	for (k = 2u; k < 8u; k++) {
		TEST_CHECK(next_is(rx, 60u + 2u * k, k, 10u));
	}
	TEST_CHECK(none_next(rx) && scan_empty(rx));
	free(rx);
}

static void scan_finds_faults_of_the_head(void)
{
	/* REQ-FRAME-004, REQ-INT-005: scan finds a length over max_message as soon as the length is delivered, and a
	   malformed type, as rx_next does; the fault stays, and the message before it was passed */
	static const uint8_t over[] = {0x0Bu, 0x01u, 0xAAu, 9u, 101u};     /* a whole message, then length 101 */
	static const uint8_t bad[] = {0x80u, 0x00u};
	kpnp_stream_rx *rx = rx_new(W4096, 100u);
	kpnp_msg_type t;
	uint32_t diag = 0u;

	TEST_CHECK(put(rx, 0u, over, sizeof over, &diag) == KPNP_OK);
	TEST_CHECK(scan_is(rx, 11u));
	TEST_CHECK(kpnp_stream_rx_scan(rx, &t, &diag) == KPNP_E_PROTOCOL && diag == KPNP_DIAG_STREAM_MAX_MESSAGE);
	diag = 0u;
	TEST_CHECK(kpnp_stream_rx_scan(rx, &t, &diag) == KPNP_E_PROTOCOL && diag == KPNP_DIAG_STREAM_MAX_MESSAGE);
	TEST_ASSERT(kpnp_stream_rx_init(rx, kpnp_stream_id_of(0u), W4096, 100u) == KPNP_OK);
	diag = 0u;
	TEST_CHECK(put(rx, 0u, bad, sizeof bad, &diag) == KPNP_OK);
	TEST_CHECK(kpnp_stream_rx_scan(rx, &t, &diag) == KPNP_E_PROTOCOL && diag == KPNP_DIAG_STREAM_MALFORMED);
	free(rx);
}

static void one_datagram_never_refused(void)
{
	/* REQ-STREAM-004, -006, -014: the caller took every whole message after the last datagram; the next datagram
	   has two STREAM messages. The first ends a message and starts the next, so that its bytes do not all fit the
	   message buffer; the second holds the bytes just below D + W as the first left it. Both are taken */
	static uint8_t stream[12100];
	kpnp_stream_rx *rx = rx_new(W4096, W4096);
	uint32_t diag = 0u;
	size_t n = 0u;
	size_t k = 0u;
	size_t d;

	while (n + 4003u <= sizeof stream) {
		n += msg_bytes(stream + n, sizeof stream - n, 66u, k++, 4000u);
	}
	TEST_ASSERT(n == 3u * 4003u);
	TEST_CHECK(put(rx, 0u, stream, 3990u, &diag) == KPNP_OK);
	TEST_CHECK(none_next(rx));
	/* the datagram */
	TEST_CHECK(put(rx, 3990u, stream + 3990u, 1000u, &diag) == KPNP_OK);
	d = (size_t)kpnp_stream_rx_delivered(rx).v;
	TEST_CHECK(d == 4990u);
	TEST_CHECK(put(rx, d + W4096 - 100u, stream + d + W4096 - 100u, 100u, &diag) == KPNP_OK);
	/* the caller takes the whole messages, and the rest of the stream follows */
	TEST_CHECK(next_is(rx, 66u, 0u, 4000u) && none_next(rx));
	TEST_CHECK(put(rx, d, stream + d, W4096 - 100u, &diag) == KPNP_OK);
	TEST_CHECK(next_is(rx, 66u, 1u, 4000u) && none_next(rx));
	TEST_CHECK(put(rx, d + W4096, stream + d + W4096, n - d - W4096, &diag) == KPNP_OK);
	TEST_CHECK(next_is(rx, 66u, 2u, 4000u) && none_next(rx));
	TEST_CHECK(kpnp_stream_rx_delivered(rx).v == n);
	free(rx);
}
static void undrained_bytes_wait(void)
{
	/* the caller's part: whole messages not taken wait in the ring. The bytes of one datagram past what the caller
	   left are always taken; a caller that takes nothing for longer is told so (KPNP_E_BUFFER, nothing taken, D
	   unchanged) and the same bytes are taken once it has read the messages */
	static uint8_t stream[2000];
	kpnp_stream_rx *rx = rx_new(64u, 10u);
	uint32_t diag = 0u;
	size_t n = 0u;
	size_t k = 0u;
	size_t got = 0u;
	size_t at = 0u;
	kpnp_result r = KPNP_OK;

	while (n + 5u <= sizeof stream) {
		n += msg_bytes(stream + n, sizeof stream - n, 66u, k++, 3u);
	}
	/* the message buffer holds 30 bytes; the ring 64 + KPNP_MTU_MAX from the first byte not moved */
	while (at + 64u <= n) {
		r = put(rx, at, stream + at, 64u, &diag);
		if (r != KPNP_OK) {
			break;
		}
		at += 64u;
	}
	TEST_CHECK(r == KPNP_E_BUFFER);
	TEST_CHECK(at + 64u > 30u + 64u + KPNP_MTU_MAX && at <= 30u + 64u + KPNP_MTU_MAX);
	TEST_CHECK(kpnp_stream_rx_delivered(rx).v == at);
	while (next_is(rx, 66u, got, 3u)) {
		got++;
	}
	while (at < n) {
		size_t len = n - at < 64u ? n - at : 64u;

		TEST_CHECK(put(rx, at, stream + at, len, &diag) == KPNP_OK);
		at += len;
		while (next_is(rx, 66u, got, 3u)) {
			got++;
		}
	}
	TEST_CHECK(got == k && kpnp_stream_rx_delivered(rx).v == n);
	free(rx);
}
/* ---- the sender ---- */

static void queue_full(void)
{
	/* 6.2: a message goes in whole or not at all */
	kpnp_stream_tx *tx = tx_new(0u, 100u, 8u);
	uint8_t body[200];
	sent_ranges sr;

	memset(body, 7, sizeof body);
	/* 2 bytes of type and length and 98 of body fill the queue exactly */
	TEST_CHECK(kpnp_stream_tx_message(tx, kpnp_msg_type_of(66u), kpnp_span_of(body, 99u), 4096u, off_of(UINT64_MAX)) ==
		KPNP_E_BUFFER);
	fill_all(tx, 4096u, 1000u, &sr);
	TEST_CHECK(sr.n == 0u);
	TEST_CHECK(kpnp_stream_tx_message(tx, kpnp_msg_type_of(66u), kpnp_span_of(body, 98u), 4096u, off_of(UINT64_MAX)) ==
		KPNP_OK);
	TEST_CHECK(kpnp_stream_tx_message(tx, kpnp_msg_type_of(66u), kpnp_span_of(body, 0u), 4096u, off_of(UINT64_MAX)) ==
		KPNP_E_BUFFER);
	fill_all(tx, 4096u, 1000u, &sr);
	TEST_CHECK(sr.bytes == 100u);
	/* acknowledged bytes free the queue */
	kpnp_stream_tx_acked(tx, &sr.r[0]);
	TEST_CHECK(kpnp_stream_tx_message(tx, kpnp_msg_type_of(66u), kpnp_span_of(body, 0u), 4096u, off_of(UINT64_MAX)) ==
		KPNP_OK);
	free(tx);
}

static void body_over_peer_max_message(void)
{
	/* 6.2, REQ-FRAME-003: a body longer than the peer's max_message is refused, before the queue is looked at */
	kpnp_stream_tx *tx = tx_new(0u, 100u, 8u);
	uint8_t body[200];

	memset(body, 7, sizeof body);
	TEST_CHECK(kpnp_stream_tx_message(tx, kpnp_msg_type_of(66u), kpnp_span_of(body, 51u), 50u, off_of(UINT64_MAX)) ==
		KPNP_E_LIMIT);
	TEST_CHECK(kpnp_stream_tx_message(tx, kpnp_msg_type_of(66u), kpnp_span_of(body, 150u), 100u, off_of(UINT64_MAX)) ==
		KPNP_E_LIMIT);
	TEST_CHECK(kpnp_stream_tx_message(tx, kpnp_msg_type_of(66u), kpnp_span_of(body, 50u), 50u, off_of(UINT64_MAX)) ==
		KPNP_OK);
	TEST_CHECK(kpnp_stream_tx_message(tx, kpnp_msg_type_of(66u), kpnp_span_of(body, 0u), 0u, off_of(UINT64_MAX)) ==
		KPNP_OK);
	free(tx);
}

static void stream1_offsets_below_limit(void)
{
	/* 6.4, REQ-STREAM-007: the server's stream 1 takes offsets only as the window allows them to be sent; stream 0
	   queues whatever the queue holds */
	kpnp_stream_tx *one = tx_new(1u, 1000u, 8u);
	kpnp_stream_tx *zero = tx_new(0u, 1000u, 8u);
	uint8_t body[300];
	sent_ranges sr;

	memset(body, 7, sizeof body);
	/* each message takes 3 + 297 bytes; the limit is 700: two fit wholly below it, the third would pass it */
	TEST_CHECK(kpnp_stream_tx_message(one, kpnp_msg_type_of(35u), kpnp_span_of(body, 297u), 4096u, off_of(700u)) ==
		KPNP_OK);
	TEST_CHECK(kpnp_stream_tx_message(one, kpnp_msg_type_of(35u), kpnp_span_of(body, 297u), 4096u, off_of(700u)) ==
		KPNP_OK);
	TEST_CHECK(kpnp_stream_tx_message(one, kpnp_msg_type_of(35u), kpnp_span_of(body, 297u), 4096u, off_of(700u)) ==
		KPNP_E_BUFFER);
	TEST_CHECK(kpnp_stream_tx_message(one, kpnp_msg_type_of(35u), kpnp_span_of(body, 98u), 4096u, off_of(700u)) ==
		KPNP_OK); /* 600 + 100 reaches 700 and takes no byte at 700 */
	TEST_CHECK(kpnp_stream_tx_message(one, kpnp_msg_type_of(35u), kpnp_span_of(body, 0u), 4096u, off_of(700u)) ==
		KPNP_E_BUFFER);
	TEST_CHECK(kpnp_stream_tx_message(zero, kpnp_msg_type_of(35u), kpnp_span_of(body, 297u), 4096u, off_of(0u)) ==
		KPNP_OK);
	/* the limit moves with the peer's acknowledgements */
	fill_all(one, 700u, KPNP_MTU_MAX, &sr);
	kpnp_stream_tx_acked(one, &sr.r[0]);
	TEST_CHECK(kpnp_stream_tx_message(one, kpnp_msg_type_of(35u), kpnp_span_of(body, 297u), 4096u,
		    off_of(kpnp_stream_tx_unacked(one).v + 700u)) == KPNP_OK);
	free(one);
	free(zero);
}

static void room_under_follows_the_window(void)
{
	/* 6.4, REQ-STREAM-007: the room under a limit is what kpnp_stream_tx_message takes: a message of that many bytes
	   goes in, one byte more is refused; stream 1 counts the window, stream 0 does not */
	kpnp_stream_tx *one = tx_new(1u, 1000u, 8u);
	kpnp_stream_tx *zero = tx_new(0u, 1000u, 8u);
	uint8_t body[1000];
	sent_ranges sr;

	memset(body, 7, sizeof body);
	TEST_CHECK(kpnp_stream_tx_room_under(NULL, off_of(700u)) == 0u);
	TEST_CHECK(kpnp_stream_tx_room_under(one, off_of(700u)) == 700u);
	TEST_CHECK(kpnp_stream_tx_room_under(one, off_of(5000u)) == 1000u); /* the queue holds less than the window */
	TEST_CHECK(kpnp_stream_tx_room_under(one, off_of(0u)) == 0u);
	/* 700 bytes of room: a type of 1 byte, a length of 2 and 697 of body fill it exactly */
	TEST_CHECK(kpnp_stream_tx_message(one, kpnp_msg_type_of(35u), kpnp_span_of(body, 698u), 4096u, off_of(700u)) ==
		KPNP_E_BUFFER);
	TEST_CHECK(kpnp_stream_tx_message(one, kpnp_msg_type_of(35u), kpnp_span_of(body, 697u), 4096u, off_of(700u)) ==
		KPNP_OK);
	TEST_CHECK(kpnp_stream_tx_room_under(one, off_of(700u)) == 0u);
	TEST_CHECK(kpnp_stream_tx_room_under(one, off_of(1500u)) == 300u); /* the queue's 1000 less 700 held, window 800 */
	TEST_CHECK(kpnp_stream_tx_room_under(one, off_of(900u)) == 200u);  /* the window's 200 is the less */
	TEST_CHECK(kpnp_stream_tx_room_under(one, off_of(600u)) == 0u);    /* a limit already passed */
	/* what goes out and is acknowledged frees the queue, and the limit moves with U */
	fill_all(one, 700u, KPNP_MTU_MAX, &sr);
	kpnp_stream_tx_acked(one, &sr.r[0]);
	TEST_CHECK(kpnp_stream_tx_room_under(one, off_of(kpnp_stream_tx_unacked(one).v + 700u)) == 700u);
	/* stream 0: the limit is not read */
	TEST_CHECK(kpnp_stream_tx_room_under(zero, off_of(0u)) == kpnp_stream_tx_room(zero));
	TEST_CHECK(kpnp_stream_tx_room_under(zero, off_of(0u)) == 1000u);
	TEST_CHECK(kpnp_stream_tx_message(zero, kpnp_msg_type_of(35u), kpnp_span_of(body, 297u), 4096u, off_of(0u)) ==
		KPNP_OK);
	TEST_CHECK(kpnp_stream_tx_room_under(zero, off_of(0u)) == 700u);
	free(one);
	free(zero);
}

static void lost_first_and_cut_differently(void)
{
	/* 6.4, REQ-STREAM-002: lost bytes go before new ones, and may be cut differently; the back-off of the lost
	   segment comes out with them and is zero for new bytes */
	kpnp_stream_tx *tx = tx_new(0u, 4096u, 16u);
	uint8_t buf[1400];
	kpnp_writer w;
	kpnp_ack_range a;
	kpnp_ack_range b;
	kpnp_ack_range r;
	kpnp_dur_us backoff;
	kpnp_stream st;
	uint64_t at;

	queue_msg(tx, 66u, 0u, 997u);
	queue_msg(tx, 66u, 1u, 997u);
	kpnp_writer_init(&w, kpnp_mspan_of(buf, 103u));
	TEST_CHECK(kpnp_stream_tx_fill(tx, off_of(W4096), &w, &a, &backoff) == KPNP_OK && a.off.v == 0u);
	TEST_CHECK(backoff.v == 0u);
	kpnp_writer_init(&w, kpnp_mspan_of(buf, 103u));
	TEST_CHECK(kpnp_stream_tx_fill(tx, off_of(W4096), &w, &b, &backoff) == KPNP_OK && b.off.v == a.len);
	kpnp_stream_tx_lost(tx, &a, kpnp_dur_of(123456u));
	/* the lost bytes of a go again before anything new, in smaller pieces, with a's back-off */
	at = 0u;
	while (at < a.len) {
		kpnp_writer_init(&w, kpnp_mspan_of(buf, 40u));
		TEST_ASSERT(kpnp_stream_tx_fill(tx, off_of(W4096), &w, &r, &backoff) == KPNP_OK);
		TEST_CHECK(r.off.v == at && backoff.v == 123456u);
		TEST_CHECK(decode(buf, kpnp_writer_written(&w).n, &st) && st.offset.v == at && st.data.n == r.len);
		TEST_CHECK(st.data.n > 0u && st.data.n <= 40u);
		at += r.len;
	}
	TEST_CHECK(at == a.len);
	kpnp_writer_init(&w, kpnp_mspan_of(buf, 1400u));
	TEST_ASSERT(kpnp_stream_tx_fill(tx, off_of(W4096), &w, &r, &backoff) == KPNP_OK);
	TEST_CHECK(r.off.v == b.off.v + b.len && backoff.v == 0u);
	TEST_CHECK(kpnp_stream_tx_counts(tx)->resent == a.len);
	TEST_CHECK(kpnp_stream_tx_counts(tx)->sent == a.len + b.len + r.len);
	free(tx);
}

static void acks_move_unacked(void)
{
	/* 6.4: U is the lowest offset not acknowledged: an acknowledgement above a gap does not move it, and one that
	   closes the gap moves it over everything acknowledged; a range of two segments, and a range cut across a
	   segment, are acknowledged as the bytes they hold */
	kpnp_stream_tx *tx = tx_new(0u, 4096u, 16u);
	uint8_t buf[1400];
	kpnp_writer w;
	kpnp_ack_range r[4];
	kpnp_ack_range both;
	kpnp_dur_us backoff;
	size_t i;

	queue_msg(tx, 66u, 0u, 396u);
	queue_msg(tx, 66u, 1u, 396u);
	for (i = 0u; i < 4u; i++) {
		kpnp_writer_init(&w, kpnp_mspan_of(buf, 104u));
		TEST_ASSERT(kpnp_stream_tx_fill(tx, off_of(W4096), &w, &r[i], &backoff) == KPNP_OK);
	}
	TEST_CHECK(kpnp_stream_tx_unacked(tx).v == 0u);
	kpnp_stream_tx_acked(tx, &r[2]);
	kpnp_stream_tx_acked(tx, &r[1]);
	TEST_CHECK(kpnp_stream_tx_unacked(tx).v == 0u);
	kpnp_stream_tx_acked(tx, &r[0]);
	TEST_CHECK(kpnp_stream_tx_unacked(tx).v == r[2].off.v + r[2].len);
	/* r[3] acknowledged in two cuts that do not match how it was sent */
	both.stream = kpnp_stream_id_of(0u);
	both.off = off_of(r[3].off.v + 10u);
	both.len = r[3].len - 10u;
	kpnp_stream_tx_acked(tx, &both);
	TEST_CHECK(kpnp_stream_tx_unacked(tx).v == r[2].off.v + r[2].len);
	both.off = r[3].off;
	both.len = 20u;
	kpnp_stream_tx_acked(tx, &both);
	TEST_CHECK(kpnp_stream_tx_unacked(tx).v == r[3].off.v + r[3].len);
	/* an acknowledgement of bytes below U, of another stream or of bytes never sent changes nothing */
	kpnp_stream_tx_acked(tx, &r[0]);
	both.stream = kpnp_stream_id_of(1u);
	kpnp_stream_tx_acked(tx, &both);
	both.stream = kpnp_stream_id_of(0u);
	both.off = off_of(800u);
	both.len = 100u;
	kpnp_stream_tx_acked(tx, &both);
	TEST_CHECK(kpnp_stream_tx_unacked(tx).v == r[3].off.v + r[3].len);
	free(tx);
}

static void table_full_still_completes(void)
{
	/* a segment table with very few entries loses nothing: where a range cannot be split, the whole segment goes
	   again, and the stream still arrives whole */
	static const size_t lens[] = {3000u, 100u, 3000u};
	kpnp_test_pipe *p = (kpnp_test_pipe *)calloc(1u, sizeof *p);

	TEST_ASSERT(p != NULL);
	p->tx = tx_new(0u, 8192u, 3u);
	p->rx = rx_new(W4096, 4096u);
	p->window = W4096;
	p->max_message = 4096u;
	p->lens = lens;
	p->count = COUNT_OF(lens);
	p->room_min = 100u;
	p->room_max = 700u;
	p->loss_pct = 25u;
	p->late_pct = 10u;
	p->reorder = 1;
	p->rng = kpnp_test_rand_seed(99u);
	TEST_CHECK(kpnp_test_pipe_run(p, 20000u));
	free(p->tx);
	free(p->rx);
	free(p);
}

static void table_full_lost_segment_cut(void)
{
	/* a full table with nothing in flight and a lost segment longer than the datagram's room: the lost bytes still
	   go, cut to the room, and the stream completes */
	kpnp_stream_tx *tx = tx_new(0u, 4096u, 3u);
	uint8_t buf[1400];
	kpnp_writer w;
	kpnp_ack_range a;
	kpnp_ack_range x;
	kpnp_ack_range b;
	kpnp_ack_range r;
	kpnp_dur_us backoff;
	size_t sends = 0u;

	queue_msg(tx, 66u, 0u, 997u);
	kpnp_writer_init(&w, kpnp_mspan_of(buf, 300u));
	TEST_ASSERT(kpnp_stream_tx_fill(tx, off_of(W4096), &w, &a, &backoff) == KPNP_OK);
	kpnp_writer_init(&w, kpnp_mspan_of(buf, 300u));
	TEST_ASSERT(kpnp_stream_tx_fill(tx, off_of(W4096), &w, &x, &backoff) == KPNP_OK);
	kpnp_writer_init(&w, kpnp_mspan_of(buf, 300u));
	TEST_ASSERT(kpnp_stream_tx_fill(tx, off_of(W4096), &w, &b, &backoff) == KPNP_OK);
	kpnp_stream_tx_acked(tx, &x);
	kpnp_stream_tx_lost(tx, &a, kpnp_dur_of(1000u));
	kpnp_stream_tx_lost(tx, &b, kpnp_dur_of(2000u));
	/* the table holds a lost, x acknowledged, b lost: full, and nothing is in flight */
	while (kpnp_stream_tx_unacked(tx).v < 1000u && sends < 100u) {
		kpnp_writer_init(&w, kpnp_mspan_of(buf, 100u));
		if (kpnp_stream_tx_fill(tx, off_of(W4096), &w, &r, &backoff) != KPNP_OK) {
			break;
		}
		TEST_CHECK(r.len > 0u && r.len < 100u);
		kpnp_stream_tx_acked(tx, &r);
		sends++;
	}
	TEST_CHECK(kpnp_stream_tx_unacked(tx).v == 1000u);
	TEST_MSG("U %u after %u datagrams", (unsigned)kpnp_stream_tx_unacked(tx).v, (unsigned)sends);
	free(tx);
}

static void table_of_two_completes(void)
{
	/* the smallest table: every cut of a lost segment folds the tail, and the stream still arrives whole */
	static const size_t lens[] = {3000u, 100u, 3000u};
	kpnp_test_pipe *p = (kpnp_test_pipe *)calloc(1u, sizeof *p);

	TEST_ASSERT(p != NULL);
	p->tx = tx_new(0u, 8192u, KPNP_STREAM_TX_SEGMENTS_MIN);
	p->rx = rx_new(W4096, 4096u);
	p->window = W4096;
	p->max_message = 4096u;
	p->lens = lens;
	p->count = COUNT_OF(lens);
	p->room_min = 100u;
	p->room_max = 700u;
	p->loss_pct = 25u;
	p->late_pct = 10u;
	p->reorder = 1;
	p->rng = kpnp_test_rand_seed(5u);
	TEST_CHECK(kpnp_test_pipe_run(p, 50000u));
	free(p->tx);
	free(p->rx);
	free(p);
}
static void counts_of_both_sides(void)
{
	/* the counts: bytes sent and sent again, bytes delivered, the most bytes held beyond D */
	kpnp_stream_tx *tx = tx_new(0u, 4096u, 16u);
	kpnp_stream_rx *rx = rx_new(W4096, 1000u);
	uint8_t buf[1400];
	kpnp_writer w;
	kpnp_ack_range a;
	kpnp_ack_range b;
	kpnp_dur_us backoff;
	kpnp_stream st;
	uint32_t diag = 0u;

	TEST_CHECK(kpnp_stream_tx_counts(tx)->sent == 0u && kpnp_stream_tx_counts(tx)->resent == 0u);
	TEST_CHECK(kpnp_stream_rx_counts(rx)->delivered == 0u && kpnp_stream_rx_counts(rx)->held_max == 0u);
	queue_msg(tx, 66u, 0u, 197u);
	queue_msg(tx, 66u, 1u, 197u);
	kpnp_writer_init(&w, kpnp_mspan_of(buf, 205u));
	TEST_ASSERT(kpnp_stream_tx_fill(tx, off_of(W4096), &w, &a, &backoff) == KPNP_OK);
	kpnp_writer_init(&w, kpnp_mspan_of(buf + 300, 205u));
	TEST_ASSERT(kpnp_stream_tx_fill(tx, off_of(W4096), &w, &b, &backoff) == KPNP_OK);
	/* b arrives first */
	TEST_ASSERT(decode(buf + 300, kpnp_writer_written(&w).n, &st));
	TEST_CHECK(kpnp_stream_rx_bytes(rx, st.offset, st.data, &diag) == KPNP_OK);
	TEST_CHECK(kpnp_stream_rx_counts(rx)->held_max == b.len && kpnp_stream_rx_counts(rx)->delivered == 0u);
	kpnp_stream_tx_lost(tx, &a, kpnp_dur_of(1000u));
	kpnp_writer_init(&w, kpnp_mspan_of(buf, 205u));
	TEST_ASSERT(kpnp_stream_tx_fill(tx, off_of(W4096), &w, &a, &backoff) == KPNP_OK);
	TEST_ASSERT(decode(buf, kpnp_writer_written(&w).n, &st));
	TEST_CHECK(kpnp_stream_rx_bytes(rx, st.offset, st.data, &diag) == KPNP_OK);
	TEST_CHECK(kpnp_stream_tx_counts(tx)->resent == a.len);
	TEST_CHECK(kpnp_stream_rx_counts(rx)->delivered == kpnp_stream_rx_delivered(rx).v);
	TEST_CHECK(kpnp_stream_rx_counts(rx)->held_max == b.len);
	free(tx);
	free(rx);
}

static void sizes_and_init(void)
{
	/* the sizes follow the dimensions, a window of 4 GiB is a size and never an allocation, and an init refuses
	   what cannot be built */
	kpnp_stream_tx *tx = (kpnp_stream_tx *)calloc(1u, kpnp_stream_tx_size(64u, 4u));
	kpnp_stream_rx *rx = (kpnp_stream_rx *)calloc(1u, kpnp_stream_rx_size(64u, 64u));

	TEST_ASSERT(tx != NULL && rx != NULL);
	TEST_CHECK(kpnp_stream_tx_init(tx, kpnp_stream_id_of(0u), 0u, 4u) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_stream_tx_init(tx, kpnp_stream_id_of(0u), 64u, 0u) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_stream_tx_init(tx, kpnp_stream_id_of(0u), 64u, KPNP_STREAM_TX_SEGMENTS_MIN - 1u) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_stream_tx_init(tx, kpnp_stream_id_of(0u), 64u, KPNP_STREAM_TX_SEGMENTS_MIN) == KPNP_OK);
	TEST_CHECK(kpnp_stream_tx_init(tx, kpnp_stream_id_of(0u), SIZE_MAX, 4u) == KPNP_E_NOMEM);
	TEST_CHECK(kpnp_stream_rx_init(rx, kpnp_stream_id_of(0u), 0u, 64u) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_stream_rx_init(rx, kpnp_stream_id_of(0u), UINT64_MAX, UINT64_MAX) == KPNP_E_NOMEM);
	TEST_CHECK(kpnp_stream_rx_size(UINT64_C(1) << 32, 65536u) > (size_t)UINT32_MAX / 2u);
	TEST_CHECK(kpnp_stream_rx_size(64u, 64u) >= (64u + KPNP_MTU_MAX) * 9u / 8u + 64u + 20u);
	TEST_CHECK(kpnp_stream_tx_size(64u, 4u) >= 64u + 4u * 32u);
	TEST_CHECK(kpnp_stream_tx_counts(NULL)->sent == 0u && kpnp_stream_rx_counts(NULL)->delivered == 0u);
	TEST_CHECK(kpnp_stream_tx_unacked(NULL).v == 0u && kpnp_stream_rx_delivered(NULL).v == 0u);
	free(tx);
	free(rx);
}

TEST_LIST = {
	{ "window_off_by_one_send", window_off_by_one_send },
	{ "window_off_by_one_recv", window_off_by_one_recv },
	{ "delivered_is_contiguous_bytes", delivered_is_contiguous_bytes },
	{ "message_over_window_in_order", message_over_window_in_order },
	{ "message_over_window_under_loss", message_over_window_under_loss },
	{ "pre_hello_cap_is_absolute", pre_hello_cap_is_absolute },
	{ "lost_bytes_stop_at_the_limit", lost_bytes_stop_at_the_limit },
	{ "bytes_every_order", bytes_every_order },
	{ "bytes_held_twice", bytes_held_twice },
	{ "byte_below_delivered", byte_below_delivered },
	{ "empty_stream_message", empty_stream_message },
	{ "end_past_max", end_past_max },
	{ "message_cut_every_byte", message_cut_every_byte },
	{ "length_over_max_message_at_once", length_over_max_message_at_once },
	{ "message_of_exactly_max_message", message_of_exactly_max_message },
	{ "malformed_in_stream", malformed_in_stream },
	{ "messages_straddle_the_buffers", messages_straddle_the_buffers },
	{ "scan_passes_what_next_takes", scan_passes_what_next_takes },
	{ "scan_finds_faults_of_the_head", scan_finds_faults_of_the_head },
	{ "one_datagram_never_refused", one_datagram_never_refused },
	{ "undrained_bytes_wait", undrained_bytes_wait },
	{ "queue_full", queue_full },
	{ "body_over_peer_max_message", body_over_peer_max_message },
	{ "stream1_offsets_below_limit", stream1_offsets_below_limit },
	{ "room_under_follows_the_window", room_under_follows_the_window },
	{ "lost_first_and_cut_differently", lost_first_and_cut_differently },
	{ "acks_move_unacked", acks_move_unacked },
	{ "table_full_still_completes", table_full_still_completes },
	{ "table_full_lost_segment_cut", table_full_lost_segment_cut },
	{ "table_of_two_completes", table_of_two_completes },
	{ "counts_of_both_sides", counts_of_both_sides },
	{ "sizes_and_init", sizes_and_init },
	{ NULL, NULL }
};
