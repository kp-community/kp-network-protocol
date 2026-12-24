/* SPDX-License-Identifier: GPL-2.0-or-later */
/* peer.loop: the peer's sockets and relay on 127.0.0.1 (peer.h). A "server" socket, a relay in front of it and a
   "client" socket stand in for a KPNP server and client; the datagrams are plain bytes. The cases:
     through_relay     every datagram from the client reaches the server with the bytes sent, from the relay's
                       address and not the client's, and its answer comes back to the client
     link_delay        a link with a delay holds a datagram for at least that long
     link_loss         a link that loses everything delivers nothing; one that duplicates everything delivers twice
     one_client        a datagram from a second source reaches nothing
     other_addresses   a send to any address but 127.0.0.1 is refused
     cut_short         a datagram longer than the buffer is counted and dropped, and the next one is read
     port_taken        a port in use is not opened a second time
   Every socket is closed at the end of its case; no other process is started. */

#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "lab_clock.h"
#include "peer.h"

#define WAIT_MS 2000u
#define BUF_BYTES 2048u

/* A datagram taken from a socket. */
typedef struct got {
	kpnp_addr from;
	uint8_t b[BUF_BYTES];
	size_t n;
} got;

static uint64_t now_us(void)
{
	return lab_wall_ns() / 1000u;
}

static kpnp_addr loopback(uint16_t port)
{
	kpnp_addr a;

	memset(&a, 0, sizeof a);
	a.size = (uint32_t)sizeof a;
	a.family = KPNP_AF_IPV4;
	a.port = port;
	a.ip[0] = 127u;
	a.ip[3] = 1u;
	return a;
}

/* One datagram for u within WAIT_MS, the relay r (if any) forwarding meanwhile: 1, or 0 when none came. */
static int get(peer_relay *r, peer_udp *u, got *g)
{
	uint64_t end = now_us() + (uint64_t)WAIT_MS * 1000u;

	while (now_us() < end) {
		if (r != NULL) {
			peer_relay_step(r, now_us(), 500u);
		}
		if (peer_udp_recv(u, &g->from, kpnp_mspan_of(g->b, sizeof g->b), &g->n, r != NULL ? 0u : 1000u) == 1) {
			return 1;
		}
	}
	return 0;
}

/* Whether nothing reaches u for ms milliseconds, the relay forwarding. */
static bool quiet(peer_relay *r, peer_udp *u, uint32_t ms)
{
	got g;
	uint64_t end = now_us() + (uint64_t)ms * 1000u;

	while (now_us() < end) {
		peer_relay_step(r, now_us(), 500u);
		if (peer_udp_recv(u, &g.from, kpnp_mspan_of(g.b, sizeof g.b), &g.n, 0u) != 0) {
			return false;
		}
	}
	return true;
}

static void through_relay(void)
{
	static const size_t sizes[] = { 1u, 2u, 47u, 548u, 1400u, 2000u };
	peer_udp *srv = NULL;
	peer_udp *cli = NULL;
	peer_relay *rel = NULL;
	uint8_t out[BUF_BYTES];
	got g;
	kpnp_addr to;
	size_t k;
	size_t i;

	TEST_ASSERT(peer_udp_open(&srv, 0u) && peer_udp_open(&cli, 0u));
	TEST_ASSERT(peer_udp_port(srv) != 0u && peer_udp_port(cli) != 0u);
	TEST_ASSERT(peer_relay_open(&rel, peer_udp_port(srv), NULL, NULL, 1u));
	to = loopback(peer_relay_port(rel));
	for (k = 0u; k < sizeof sizes / sizeof sizes[0]; k++) {
		for (i = 0u; i < sizes[k]; i++) {
			out[i] = (uint8_t)(i * 7u + k);
		}
		TEST_ASSERT(peer_udp_send(cli, &to, kpnp_span_of(out, sizes[k])));
		TEST_ASSERT(get(rel, srv, &g) == 1);
		TEST_CHECK(g.n == sizes[k] && memcmp(g.b, out, g.n) == 0);
		TEST_MSG("size %u: got %u", (unsigned)sizes[k], (unsigned)g.n);
		/* the server sees the relay's address, not the client's */
		TEST_CHECK(g.from.port != peer_udp_port(cli) && g.from.port != peer_udp_port(srv));
		/* the answer goes back through the relay to the client */
		out[0] = (uint8_t)~out[0];
		TEST_ASSERT(peer_udp_send(srv, &g.from, kpnp_span_of(out, sizes[k])));
		TEST_ASSERT(get(rel, cli, &g) == 1);
		TEST_CHECK(g.n == sizes[k] && memcmp(g.b, out, g.n) == 0);
		TEST_CHECK(g.from.port == peer_relay_port(rel));
	}
	peer_relay_close(rel);
	peer_udp_close(cli);
	peer_udp_close(srv);
}

static void link_delay(void)
{
	static const sim_link_cfg slow = { .delay_us = 60000u };
	peer_udp *srv = NULL;
	peer_udp *cli = NULL;
	peer_relay *rel = NULL;
	uint8_t b[16] = { 1u, 2u, 3u };
	got g;
	kpnp_addr to;
	uint64_t start;
	uint64_t took;

	TEST_ASSERT(peer_udp_open(&srv, 0u) && peer_udp_open(&cli, 0u));
	TEST_ASSERT(peer_relay_open(&rel, peer_udp_port(srv), &slow, NULL, 1u));
	to = loopback(peer_relay_port(rel));
	start = now_us();
	TEST_ASSERT(peer_udp_send(cli, &to, kpnp_span_of(b, sizeof b)));
	TEST_ASSERT(get(rel, srv, &g) == 1);
	took = now_us() - start;
	TEST_CHECK(g.n == sizeof b);
	TEST_CHECK(took >= 60000u);
	TEST_MSG("took %llu us", (unsigned long long)took);
	peer_relay_close(rel);
	peer_udp_close(cli);
	peer_udp_close(srv);
}

static void link_loss(void)
{
	static const sim_link_cfg lossy = { .loss_pm = 1000u };
	static const sim_link_cfg twice = { .dup_pm = 1000u };
	peer_udp *srv = NULL;
	peer_udp *cli = NULL;
	peer_relay *rel = NULL;
	uint8_t b[4] = { 9u };
	got g;
	kpnp_addr to;

	TEST_ASSERT(peer_udp_open(&srv, 0u) && peer_udp_open(&cli, 0u));
	TEST_ASSERT(peer_relay_open(&rel, peer_udp_port(srv), &lossy, NULL, 1u));
	to = loopback(peer_relay_port(rel));
	TEST_ASSERT(peer_udp_send(cli, &to, kpnp_span_of(b, sizeof b)));
	TEST_CHECK(quiet(rel, srv, 150u));
	peer_relay_close(rel);
	TEST_ASSERT(peer_relay_open(&rel, peer_udp_port(srv), &twice, NULL, 1u));
	to = loopback(peer_relay_port(rel));
	TEST_ASSERT(peer_udp_send(cli, &to, kpnp_span_of(b, sizeof b)));
	TEST_CHECK(get(rel, srv, &g) == 1 && g.n == sizeof b);
	TEST_CHECK(get(rel, srv, &g) == 1 && g.n == sizeof b);
	TEST_CHECK(quiet(rel, srv, 150u));
	peer_relay_close(rel);
	peer_udp_close(cli);
	peer_udp_close(srv);
}

static void one_client(void)
{
	peer_udp *srv = NULL;
	peer_udp *cli = NULL;
	peer_udp *other = NULL;
	peer_relay *rel = NULL;
	uint8_t b[4] = { 5u };
	got g;
	kpnp_addr to;

	TEST_ASSERT(peer_udp_open(&srv, 0u) && peer_udp_open(&cli, 0u) && peer_udp_open(&other, 0u));
	TEST_ASSERT(peer_relay_open(&rel, peer_udp_port(srv), NULL, NULL, 1u));
	to = loopback(peer_relay_port(rel));
	TEST_ASSERT(peer_udp_send(cli, &to, kpnp_span_of(b, sizeof b)));
	TEST_ASSERT(get(rel, srv, &g) == 1);
	TEST_ASSERT(peer_udp_send(other, &to, kpnp_span_of(b, sizeof b)));
	TEST_CHECK(quiet(rel, srv, 150u));
	/* the first client still has its way */
	TEST_ASSERT(peer_udp_send(cli, &to, kpnp_span_of(b, sizeof b)));
	TEST_CHECK(get(rel, srv, &g) == 1);
	peer_relay_close(rel);
	peer_udp_close(other);
	peer_udp_close(cli);
	peer_udp_close(srv);
}

static void other_addresses(void)
{
	peer_udp *u = NULL;
	kpnp_addr to = loopback(9u);
	uint8_t b[4] = { 1u };
	kpnp_span s = kpnp_span_of(b, sizeof b);

	TEST_ASSERT(peer_udp_open(&u, 0u));
	TEST_CHECK(peer_udp_send(u, &to, s));
	to.ip[3] = 2u; /* 127.0.0.2 */
	TEST_CHECK(!peer_udp_send(u, &to, s));
	to = loopback(9u);
	to.ip[0] = 0u; /* 0.0.0.1 */
	TEST_CHECK(!peer_udp_send(u, &to, s));
	to = loopback(9u);
	memset(to.ip, 0, sizeof to.ip);
	TEST_CHECK(!peer_udp_send(u, &to, s)); /* 0.0.0.0 */
	to = loopback(9u);
	to.ip[0] = 192u;
	to.ip[1] = 168u;
	to.ip[3] = 5u;
	TEST_CHECK(!peer_udp_send(u, &to, s));
	to = loopback(9u);
	to.family = KPNP_AF_IPV6;
	TEST_CHECK(!peer_udp_send(u, &to, s));
	to = loopback(9u);
	to.family = KPNP_AF_LOCAL;
	TEST_CHECK(!peer_udp_send(u, &to, s));
	to = loopback(9u);
	to.ip[9] = 1u;
	TEST_CHECK(!peer_udp_send(u, &to, s));
	TEST_CHECK(!peer_udp_send(u, NULL, s));
	peer_udp_close(u);
}

static void cut_short(void)
{
	peer_udp *srv = NULL;
	peer_udp *cli = NULL;
	uint8_t big[3000];
	uint8_t second[8] = { 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u };
	uint8_t in[100];
	kpnp_addr to;
	kpnp_addr from;
	size_t n = 0u;

	memset(big, 0xAB, sizeof big);
	TEST_ASSERT(peer_udp_open(&srv, 0u) && peer_udp_open(&cli, 0u));
	to = loopback(peer_udp_port(srv));
	TEST_ASSERT(peer_udp_send(cli, &to, kpnp_span_of(big, sizeof big)));
	TEST_ASSERT(peer_udp_send(cli, &to, kpnp_span_of(second, sizeof second)));
	/* the buffer holds 100 bytes: the first datagram is dropped, the second read */
	TEST_ASSERT(peer_udp_recv(srv, &from, kpnp_mspan_of(in, sizeof in), &n, (uint64_t)WAIT_MS * 1000u) == 1);
	TEST_CHECK(n == sizeof second && memcmp(in, second, n) == 0);
	TEST_CHECK(from.port == peer_udp_port(cli));
	TEST_CHECK(peer_udp_cut(srv) == 1u && peer_udp_cut(cli) == 0u);
	peer_udp_close(cli);
	peer_udp_close(srv);
}

static void port_taken(void)
{
	peer_udp *a = NULL;
	peer_udp *b = NULL;

	TEST_ASSERT(peer_udp_open(&a, 0u));
	TEST_CHECK(!peer_udp_open(&b, peer_udp_port(a)) && b == NULL);
	peer_udp_close(a);
	TEST_CHECK(peer_udp_open(&b, 0u) && b != NULL);
	peer_udp_close(b);
}

TEST_LIST = {
	{ "through_relay", through_relay },
	{ "link_delay", link_delay },
	{ "link_loss", link_loss },
	{ "one_client", one_client },
	{ "other_addresses", other_addresses },
	{ "cut_short", cut_short },
	{ "port_taken", port_taken },
	{ NULL, NULL }
};
