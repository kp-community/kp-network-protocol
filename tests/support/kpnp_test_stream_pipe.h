/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A pipe between one sending stream and one receiving stream for the stream tests (sm/kpnp_streams.h): it queues
   generated messages, fills datagrams, loses, duplicates and reorders them as the test says, and checks that the
   receiver hands up exactly the messages that were queued, in order, once. Not part of the library. */

#ifndef KPNP_TEST_STREAM_PIPE_H
#define KPNP_TEST_STREAM_PIPE_H

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "base/kpnp_bytes.h"
#include "kpnp/codec/control.h"
#include "kpnp/codec/frame.h"
#include "kpnp_test_rand.h"
#include "sm/kpnp_streams.h"

#define KPNP_TEST_PIPE_FLIGHT 64u
#define KPNP_TEST_PIPE_DGRAM KPNP_MTU_MAX

typedef struct kpnp_test_pipe_dgram {
	uint8_t bytes[KPNP_TEST_PIPE_DGRAM];
	size_t n;
	kpnp_ack_range range;
	kpnp_dur_us backoff;
} kpnp_test_pipe_dgram;

typedef struct kpnp_test_pipe {
	kpnp_stream_tx *tx;
	kpnp_stream_rx *rx;
	uint64_t window;       /* the sender's bound is U + window */
	uint64_t max_message;
	const size_t *lens;    /* the body length of each message */
	size_t count;
	size_t queued;         /* messages given to the sender */
	size_t got;            /* messages the receiver handed up, all checked */
	uint32_t loss_pct;     /* datagrams reported lost, never delivered */
	uint32_t late_pct;     /* datagrams delivered and also reported lost */
	uint32_t room_min;     /* datagram room is drawn from room_min..room_max */
	uint32_t room_max;
	int reorder;           /* resolve the datagrams of a round in random order */
	int faults;            /* any unexpected result */
	kpnp_test_rand rng;
	uint64_t held_over_window; /* times the receiver held more than its window (must stay 0) */
	kpnp_test_pipe_dgram flight[KPNP_TEST_PIPE_FLIGHT];
} kpnp_test_pipe;

static inline kpnp_msg_type kpnp_test_pipe_type(size_t k)
{
	return kpnp_msg_type_of(64u + 2u * (uint64_t)(k % 5u));
}

static inline uint8_t kpnp_test_pipe_byte(size_t k, size_t i)
{
	return (uint8_t)(k * 131u + i * 7u + (i >> 8));
}

/* Gives the sender as many of the remaining messages as its queue holds. */
static inline void kpnp_test_pipe_queue(kpnp_test_pipe *p)
{
	uint8_t *body = p->queued < p->count ? (uint8_t *)malloc(1u << 17) : NULL;

	while (body != NULL && p->queued < p->count) {
		size_t i;
		size_t n = p->lens[p->queued];

		for (i = 0u; i < n; i++) {
			body[i] = kpnp_test_pipe_byte(p->queued, i);
		}
		if (kpnp_stream_tx_message(p->tx, kpnp_test_pipe_type(p->queued), kpnp_span_of(body, n), p->max_message,
			    kpnp_stream_off_of(UINT64_MAX)) != KPNP_OK) {
			break;
		}
		p->queued++;
	}
	free(body);
}

/* The receiver takes every whole message and checks each against what was queued. */
static inline void kpnp_test_pipe_drain(kpnp_test_pipe *p)
{
	kpnp_msg_view m;
	uint32_t diag = 0u;
	kpnp_result r;

	while ((r = kpnp_stream_rx_next(p->rx, &m, &diag)) == KPNP_OK) {
		size_t i;

		if (p->got >= p->count || m.type.v != kpnp_test_pipe_type(p->got).v || m.body.n != p->lens[p->got]) {
			p->faults++;
			return;
		}
		for (i = 0u; i < m.body.n; i++) {
			if (m.body.p[i] != kpnp_test_pipe_byte(p->got, i)) {
				p->faults++;
				return;
			}
		}
		p->got++;
	}
	if (r != KPNP_EMPTY) {
		p->faults++;
	}
}

/* The datagram reaches the receiver: its STREAM message is read, its bytes taken, its messages handed up (the
   caller's part of kpnp_stream_rx_bytes: every whole message after each datagram). The message must be the range
   the sender reported for it. */
static inline void kpnp_test_pipe_deliver(kpnp_test_pipe *p, const kpnp_test_pipe_dgram *d)
{
	kpnp_frame_iter it;
	kpnp_msg_view m;
	kpnp_stream st;
	uint32_t diag = 0u;

	memset(&it, 0, sizeof it);
	memset(&m, 0, sizeof m);
	memset(&st, 0, sizeof st);
	it.size = (uint32_t)sizeof it;
	m.size = (uint32_t)sizeof m;
	st.size = (uint32_t)sizeof st;
	if (kpnp_frame_begin(&it, kpnp_span_of(d->bytes, d->n)) != KPNP_OK || kpnp_frame_next(&it, &m) != KPNP_OK ||
	    m.type.v != KPNP_MSG_STREAM || kpnp_stream_read(m.body, KPNP_FROM_SERVER, &st) != KPNP_OK ||
	    st.offset.v != d->range.off.v || st.data.n != d->range.len ||
	    kpnp_stream_rx_bytes(p->rx, st.offset, st.data, &diag) != KPNP_OK) {
		p->faults++;
		return;
	}
	if (kpnp_stream_rx_counts(p->rx)->held_max > p->window) {
		p->held_over_window++;
	}
	kpnp_test_pipe_drain(p);
}

/* One round: the sender fills what its window allows, then each datagram is resolved. */
static inline void kpnp_test_pipe_round(kpnp_test_pipe *p)
{
	size_t n = 0u;
	size_t i;

	kpnp_test_pipe_queue(p);
	while (n < KPNP_TEST_PIPE_FLIGHT) {
		kpnp_test_pipe_dgram *d = &p->flight[n];
		kpnp_writer w;
		uint64_t room = p->room_min + kpnp_test_rand_next(&p->rng) % (p->room_max - p->room_min + 1u);
		uint64_t limit = kpnp_stream_tx_unacked(p->tx).v + p->window;
		kpnp_result r;

		if (room > KPNP_TEST_PIPE_DGRAM) {
			room = KPNP_TEST_PIPE_DGRAM;
		}
		kpnp_writer_init(&w, kpnp_mspan_of(d->bytes, (size_t)room));
		r = kpnp_stream_tx_fill(p->tx, kpnp_stream_off_of(limit), &w, &d->range, &d->backoff);
		if (r != KPNP_OK) {
			break;
		}
		if (d->range.len == 0u || d->range.off.v + d->range.len > limit) {
			p->faults++; /* 6.4: no byte at U + W or beyond, and no empty range */
		}
		d->n = kpnp_writer_written(&w).n;
		n++;
	}
	for (i = n; p->reorder && i > 1u; i--) {
		size_t j = (size_t)(kpnp_test_rand_next(&p->rng) % i);
		kpnp_test_pipe_dgram t = p->flight[i - 1u];

		p->flight[i - 1u] = p->flight[j];
		p->flight[j] = t;
	}
	for (i = 0u; i < n; i++) {
		uint32_t roll = (uint32_t)(kpnp_test_rand_next(&p->rng) % 100u);
		kpnp_test_pipe_dgram *d = &p->flight[i];

		if (roll < p->loss_pct) {
			kpnp_stream_tx_lost(p->tx, &d->range, kpnp_dur_of(1000u * (uint64_t)(i + 1u)));
		} else if (roll < p->loss_pct + p->late_pct) {
			kpnp_stream_tx_lost(p->tx, &d->range, kpnp_dur_of(500u));
			kpnp_test_pipe_deliver(p, d);
		} else {
			kpnp_test_pipe_deliver(p, d);
			kpnp_stream_tx_acked(p->tx, &d->range);
		}
	}
}

/* The bytes the messages take in the stream. */
static inline uint64_t kpnp_test_pipe_total(const kpnp_test_pipe *p)
{
	uint64_t total = 0u;
	size_t k;

	for (k = 0u; k < p->count; k++) {
		total += kpnp_varint_size(kpnp_test_pipe_type(k).v) + kpnp_varint_size(p->lens[k]) + p->lens[k];
	}
	return total;
}

/* Runs rounds until every message arrived and the sender saw the whole stream acknowledged, or the round limit
   passes; returns whether it finished without a fault. */
static inline int kpnp_test_pipe_run(kpnp_test_pipe *p, size_t max_rounds)
{
	uint64_t total = kpnp_test_pipe_total(p);
	size_t round;

	for (round = 0u; round < max_rounds && p->faults == 0; round++) {
		if (p->got == p->count && kpnp_stream_tx_unacked(p->tx).v == total) {
			break;
		}
		kpnp_test_pipe_round(p);
	}
	return p->faults == 0 && p->got == p->count && kpnp_stream_tx_unacked(p->tx).v == total &&
	       p->held_over_window == 0u;
}

#endif /* KPNP_TEST_STREAM_PIPE_H */
