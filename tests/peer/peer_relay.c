/* SPDX-License-Identifier: GPL-2.0-or-later */
/* kpnp-peer's relay (peer.h): one client's datagrams to a server and back, each way through a sim_link, so that the
   server sees the relay's address as the client's and the link decides what becomes of every datagram (lost, late,
   twice, over the bottleneck). One relay serves one client: the first source it hears on its front port is that
   client, and a datagram from any other source is dropped. */

#include <stdlib.h>
#include <string.h>

#include "kpnp_test_rand.h"
#include "peer.h"

#define RELAY_DGRAM_MAX 2048u /* a longer datagram is dropped at the socket */
#define RELAY_HELD_MAX 256u   /* datagrams waiting for their time, both ways; one that finds no room is dropped */
#define RELAY_BURST_MAX 64u   /* datagrams taken from one socket in one step */
#define RELAY_SLICE_US 1000u  /* the longest wait on one socket */

typedef struct held {
	bool used;
	bool down; /* to the client; else to the server */
	uint64_t due;
	uint64_t order; /* arrival order, so that datagrams due together leave in it */
	size_t n;
	uint8_t b[RELAY_DGRAM_MAX];
} held;

struct peer_relay {
	peer_udp *front; /* the client's side */
	peer_udp *back;  /* the server's side */
	kpnp_addr server;
	kpnp_addr client;
	bool has_client;
	sim_link up;
	sim_link down;
	uint64_t order;
	held q[RELAY_HELD_MAX];
};

static void addr_loopback(kpnp_addr *a, uint16_t port)
{
	memset(a, 0, sizeof *a);
	a->size = (uint32_t)sizeof *a;
	a->family = KPNP_AF_IPV4;
	a->port = port;
	a->ip[0] = 127u;
	a->ip[3] = 1u;
}

bool peer_relay_open(peer_relay **out, uint16_t target, const sim_link_cfg *up, const sim_link_cfg *down,
	uint64_t seed)
{
	static const sim_link_cfg straight = { 0 };
	kpnp_test_rand g = kpnp_test_rand_seed(seed);
	uint64_t up_seed = kpnp_test_rand_next(&g);
	uint64_t down_seed = kpnp_test_rand_next(&g);
	peer_relay *r;

	*out = NULL;
	if (target == 0u) {
		return false;
	}
	r = (peer_relay *)calloc(1u, sizeof *r);
	if (r == NULL) {
		return false;
	}
	if (!peer_udp_open(&r->front, 0u) || !peer_udp_open(&r->back, 0u)) {
		peer_relay_close(r);
		return false;
	}
	addr_loopback(&r->server, target);
	sim_link_init(&r->up, up != NULL ? up : &straight, up_seed);
	sim_link_init(&r->down, down != NULL ? down : &straight, down_seed);
	*out = r;
	return true;
}

uint16_t peer_relay_port(const peer_relay *r)
{
	return r != NULL ? peer_udp_port(r->front) : 0u;
}

/* The index of a free place in the waiting list, or RELAY_HELD_MAX. */
static size_t free_slot(const peer_relay *r)
{
	size_t k;

	for (k = 0u; k < RELAY_HELD_MAX; k++) {
		if (!r->q[k].used) {
			break;
		}
	}
	return k;
}

/* A datagram of d, n bytes, entered at now on the link of its direction: what the link leaves of it goes in the
   waiting list. */
static void hold(peer_relay *r, bool down, const uint8_t *d, size_t n, uint64_t now)
{
	sim_link_out fate;
	size_t copy;
	size_t k;

	sim_link_send(down ? &r->down : &r->up, now, n, &fate);
	if (fate.fate != SIM_FATE_ARRIVES) {
		return;
	}
	for (copy = 0u; copy < fate.copies; copy++) {
		k = free_slot(r);
		if (k == RELAY_HELD_MAX) {
			return;
		}
		r->q[k].used = true;
		r->q[k].down = down;
		r->q[k].due = fate.at[copy];
		r->q[k].order = r->order++;
		r->q[k].n = n;
		memcpy(r->q[k].b, d, n);
	}
}

/* The datagrams waiting on one socket, up to a burst, taken after waiting up to wait_us for the first. The server's
   socket gives those for the client; the client's gives those for the server, and learns who the client is. */
static void take(peer_relay *r, bool down, uint64_t now, uint64_t wait_us)
{
	peer_udp *u = down ? r->back : r->front;
	uint8_t b[RELAY_DGRAM_MAX];
	kpnp_addr from;
	size_t n = 0u;
	uint32_t k;

	for (k = 0u; k < RELAY_BURST_MAX; k++) {
		if (peer_udp_recv(u, &from, kpnp_mspan_of(b, sizeof b), &n, wait_us) != 1) {
			return;
		}
		wait_us = 0u;
		if (down ? from.port != r->server.port : (r->has_client && from.port != r->client.port)) {
			continue;
		}
		if (!down && !r->has_client) {
			r->client = from;
			r->has_client = true;
		}
		if (!down || r->has_client) {
			hold(r, down, b, n, now);
		}
	}
}

/* The index of the waiting datagram due at or before now that came first, or RELAY_HELD_MAX. */
static size_t next_due(const peer_relay *r, uint64_t now)
{
	size_t best = RELAY_HELD_MAX;
	size_t k;

	for (k = 0u; k < RELAY_HELD_MAX; k++) {
		if (r->q[k].used && r->q[k].due <= now &&
			(best == RELAY_HELD_MAX || r->q[k].due < r->q[best].due ||
				(r->q[k].due == r->q[best].due && r->q[k].order < r->q[best].order))) {
			best = k;
		}
	}
	return best;
}

/* The time from now to the earliest waiting datagram, or UINT64_MAX when none waits. */
static uint64_t until_first(const peer_relay *r, uint64_t now)
{
	uint64_t first = UINT64_MAX;
	size_t k;

	for (k = 0u; k < RELAY_HELD_MAX; k++) {
		if (r->q[k].used && r->q[k].due < first) {
			first = r->q[k].due;
		}
	}
	return first == UINT64_MAX ? UINT64_MAX : (first > now ? first - now : 0u);
}

static void deliver(peer_relay *r, uint64_t now)
{
	size_t k;

	for (k = next_due(r, now); k != RELAY_HELD_MAX; k = next_due(r, now)) {
		held *h = &r->q[k];

		/* a send that fails is a datagram lost: the same as the link losing it */
		(void)peer_udp_send(h->down ? r->front : r->back, h->down ? &r->client : &r->server,
			kpnp_span_of(h->b, h->n));
		h->used = false;
	}
}

void peer_relay_step(peer_relay *r, uint64_t now_us, uint64_t wait_us)
{
	uint64_t slice;

	if (r == NULL) {
		return;
	}
	take(r, false, now_us, 0u);
	take(r, true, now_us, 0u);
	deliver(r, now_us);
	/* the wait is split over the two sockets in slices, so that neither is left unread for long */
	slice = wait_us < RELAY_SLICE_US ? wait_us : RELAY_SLICE_US;
	if (slice > until_first(r, now_us)) {
		slice = until_first(r, now_us);
	}
	if (slice != 0u) {
		take(r, false, now_us, slice / 2u);
		take(r, true, now_us, slice - slice / 2u);
		deliver(r, now_us);
	}
}

void peer_relay_close(peer_relay *r)
{
	if (r == NULL) {
		return;
	}
	peer_udp_close(r->front);
	peer_udp_close(r->back);
	free(r);
}
