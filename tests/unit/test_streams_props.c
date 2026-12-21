/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.streams_props: seeded properties of the two streams (src/sm/kpnp_streams.h): random messages, some longer
   than the window, pass a random cut, loss, duplication and reordering of segments; the receiver hands up exactly
   the messages that were sent, in order, once, and the sender's U ends at the end of the stream. */

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include "acutest.h"
#include "kpnp_test_stream_pipe.h"

#define SEEDS 60u
#define MAX_MESSAGES 12u

/* The length of a message body: a draw over the longest body, over twice the window, or a short one. */
static size_t draw_len(kpnp_test_rand *r, uint64_t window, uint64_t max_message)
{
	uint64_t pick = kpnp_test_rand_next(r) % 4u;
	uint64_t span = pick == 0u ? max_message : (pick == 1u ? window * 2u : 40u);

	if (span > max_message) {
		span = max_message;
	}
	return (size_t)(kpnp_test_rand_next(r) % (span + 1u));
}

/* One run of the property: the seed draws the messages, the cut, the loss and the order. */
static void run_seed(uint64_t seed, uint64_t window, uint64_t max_message)
{
	kpnp_test_rand r = kpnp_test_rand_seed(seed);
	kpnp_test_pipe *p = (kpnp_test_pipe *)calloc(1u, sizeof *p);
	size_t lens[MAX_MESSAGES];
	size_t i;
	uint64_t total = 0u;

	TEST_ASSERT(p != NULL);
	p->count = 1u + (size_t)(kpnp_test_rand_next(&r) % MAX_MESSAGES);
	for (i = 0u; i < p->count; i++) {
		lens[i] = draw_len(&r, window, max_message);
		total += 20u + lens[i];
	}
	p->tx = (kpnp_stream_tx *)calloc(1u, kpnp_stream_tx_size((size_t)total, 32u));
	p->rx = (kpnp_stream_rx *)calloc(1u, kpnp_stream_rx_size(window, max_message));
	TEST_ASSERT(p->tx != NULL && p->rx != NULL);
	TEST_ASSERT(kpnp_stream_tx_init(p->tx, kpnp_stream_id_of(0u), (size_t)total, 32u) == KPNP_OK);
	TEST_ASSERT(kpnp_stream_rx_init(p->rx, kpnp_stream_id_of(0u), window, max_message) == KPNP_OK);
	p->window = window;
	p->max_message = max_message;
	p->lens = lens;
	p->room_min = 40u + (uint32_t)(kpnp_test_rand_next(&r) % 100u);
	p->room_max = p->room_min + (uint32_t)(kpnp_test_rand_next(&r) % 1200u);
	p->loss_pct = (uint32_t)(kpnp_test_rand_next(&r) % 40u);
	p->late_pct = (uint32_t)(kpnp_test_rand_next(&r) % 15u);
	p->reorder = (int)(kpnp_test_rand_next(&r) % 2u);
	p->rng = kpnp_test_rand_seed(seed ^ UINT64_C(0xABCDEF));
	TEST_CHECK(kpnp_test_pipe_run(p, 200000u));
	TEST_MSG("seed %u window %u: got %u of %u, faults %d", (unsigned)seed, (unsigned)window, (unsigned)p->got,
		(unsigned)p->count, p->faults);
	TEST_CHECK(kpnp_stream_tx_unacked(p->tx).v == kpnp_test_pipe_total(p));
	TEST_CHECK(kpnp_stream_rx_delivered(p->rx).v == kpnp_test_pipe_total(p));
	TEST_CHECK(kpnp_stream_rx_counts(p->rx)->held_max < window);
	free(p->tx);
	free(p->rx);
	free(p);
}

static void streams_deliver_exactly_what_was_sent(void)
{
	/* a window of 4096 and messages of up to 8192 bytes, so that some are longer than the window */
	uint64_t seed;

	for (seed = 1u; seed <= SEEDS; seed++) {
		run_seed(seed, 4096u, 8192u);
	}
}

static void streams_small_windows(void)
{
	/* windows that wrap the ring after a few segments, and messages that wrap the message buffer */
	uint64_t seed;

	for (seed = 1u; seed <= SEEDS; seed++) {
		run_seed(1000u + seed, 64u + (seed % 5u) * 37u, 200u);
	}
}

TEST_LIST = {
	{ "streams_deliver_exactly_what_was_sent", streams_deliver_exactly_what_was_sent },
	{ "streams_small_windows", streams_small_windows },
	{ NULL, NULL }
};
