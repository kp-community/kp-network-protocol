/* SPDX-License-Identifier: GPL-2.0-or-later */
/* esim.rqueue: the queue of snapshot events a frame client of the endpoint simulator waits to read. At its room it
   takes no more and keeps what it held; numbers come out oldest first, across the end of the ring; a room above
   the ring is the ring; an empty queue gives nothing. */

#include <string.h>

#include "acutest.h"
#include "esim_rqueue.h"

/* Puts the numbers first to first + count - 1 (entities: ten times the number); how many were taken. */
static uint32_t put_run(esim_rqueue *q, uint32_t room, uint64_t first, uint32_t count)
{
	uint32_t put = 0u;
	uint32_t i;

	for (i = 0u; i < count; i++) {
		put += esim_rqueue_put(q, room, kpnp_snap_num_of(first + i), (size_t)(first + i) * 10u) ? 1u : 0u;
	}
	return put;
}

/* Takes count numbers and checks that they are first, first + 1, ... with their entities. */
static void take_run(esim_rqueue *q, uint64_t first, uint32_t count)
{
	kpnp_snap_num n;
	size_t ents;
	uint32_t i;

	for (i = 0u; i < count; i++) {
		TEST_ASSERT(esim_rqueue_take(q, &n, &ents));
		TEST_CHECK_(n.v == first + i && ents == (size_t)(first + i) * 10u, "number %llu, entities %llu",
		            (unsigned long long)n.v, (unsigned long long)ents);
	}
}

/* Room for 4: four are held, the fifth is refused and changes nothing. */
static void room_holds_and_one_more_is_refused(void)
{
	esim_rqueue q;

	memset(&q, 0, sizeof q);
	TEST_CHECK(put_run(&q, 4u, 1u, 4u) == 4u && q.count == 4u);
	TEST_CHECK(!esim_rqueue_put(&q, 4u, kpnp_snap_num_of(5u), 50u) && q.count == 4u);
	take_run(&q, 1u, 4u);
	TEST_CHECK(q.count == 0u);
}

/* Numbers come out oldest first when the ring wraps. */
static void order_is_kept_across_the_end_of_the_ring(void)
{
	esim_rqueue q;

	memset(&q, 0, sizeof q);
	TEST_CHECK(put_run(&q, ESIM_REPL_QUEUE, 1u, ESIM_REPL_QUEUE - 2u) == ESIM_REPL_QUEUE - 2u);
	take_run(&q, 1u, ESIM_REPL_QUEUE - 2u);
	TEST_CHECK(put_run(&q, ESIM_REPL_QUEUE, 100u, 5u) == 5u && q.head == ESIM_REPL_QUEUE - 2u);
	take_run(&q, 100u, 5u);
	TEST_CHECK(q.count == 0u && q.head == 3u);
}

/* A room above the ring holds the ring and refuses the next; a room of 0 holds nothing. */
static void room_above_the_ring_is_the_ring(void)
{
	esim_rqueue q;

	memset(&q, 0, sizeof q);
	TEST_CHECK(put_run(&q, ESIM_REPL_QUEUE + 1u, 1u, ESIM_REPL_QUEUE + 1u) == ESIM_REPL_QUEUE);
	TEST_CHECK(q.count == ESIM_REPL_QUEUE);
	take_run(&q, 1u, ESIM_REPL_QUEUE);
	TEST_CHECK(!esim_rqueue_put(&q, 0u, kpnp_snap_num_of(1u), 10u) && q.count == 0u);
}

/* An empty queue gives nothing and leaves the outputs alone. */
static void empty_gives_nothing(void)
{
	esim_rqueue q;
	kpnp_snap_num n = kpnp_snap_num_of(7u);
	size_t ents = 70u;

	memset(&q, 0, sizeof q);
	TEST_CHECK(!esim_rqueue_take(&q, &n, &ents) && n.v == 7u && ents == 70u);
}

TEST_LIST = {
	{ "room_holds_and_one_more_is_refused", room_holds_and_one_more_is_refused },
	{ "order_is_kept_across_the_end_of_the_ring", order_is_kept_across_the_end_of_the_ring },
	{ "room_above_the_ring_is_the_ring", room_above_the_ring_is_the_ring },
	{ "empty_gives_nothing", empty_gives_nothing },
	{ NULL, NULL }
};
