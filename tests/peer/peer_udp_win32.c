/* SPDX-License-Identifier: GPL-2.0-or-later */
/* kpnp-peer's UDP socket on win32 (peer.h): bound to 127.0.0.1, and sending to 127.0.0.1 only. */

#include <stdlib.h>
#include <string.h>

#include <winsock2.h>
#include <ws2tcpip.h>

#include "peer.h"

#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif

struct peer_udp {
	SOCKET s;
	uint16_t port;
	uint64_t cut;
};

/* The address of 127.0.0.1:port. */
static void loopback(struct sockaddr_in *sa, uint16_t port)
{
	memset(sa, 0, sizeof *sa);
	sa->sin_family = AF_INET;
	sa->sin_port = htons(port);
	sa->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
}

/* Whether a is 127.0.0.1 (IPv4, the rest of the address zero). */
static bool addr_is_loopback(const kpnp_addr *a)
{
	static const uint8_t lo[16] = { 127u, 0u, 0u, 1u };

	return a != NULL && a->family == KPNP_AF_IPV4 && a->scope_id == 0u && memcmp(a->ip, lo, sizeof lo) == 0;
}

/* A later send to a port nobody listens on makes a read fail with a reset on Windows; not here. */
static void no_connreset(SOCKET s)
{
	BOOL off = FALSE;
	DWORD got = 0;

	(void)WSAIoctl(s, SIO_UDP_CONNRESET, &off, sizeof off, NULL, 0, &got, NULL, NULL);
}

static bool bind_loopback(SOCKET s, uint16_t port, uint16_t *bound)
{
	struct sockaddr_in sa;
	int len = (int)sizeof sa;

	loopback(&sa, port);
	if (bind(s, (const struct sockaddr *)&sa, (int)sizeof sa) != 0 ||
		getsockname(s, (struct sockaddr *)&sa, &len) != 0) {
		return false;
	}
	*bound = ntohs(sa.sin_port);
	return true;
}

bool peer_udp_open(peer_udp **out, uint16_t port)
{
	WSADATA wsa;
	peer_udp *u;

	*out = NULL;
	if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
		return false;
	}
	u = (peer_udp *)calloc(1u, sizeof *u);
	if (u == NULL) {
		(void)WSACleanup();
		return false;
	}
	u->s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (u->s == INVALID_SOCKET || !bind_loopback(u->s, port, &u->port)) {
		if (u->s != INVALID_SOCKET) {
			(void)closesocket(u->s);
		}
		free(u);
		(void)WSACleanup();
		return false;
	}
	no_connreset(u->s);
	*out = u;
	return true;
}

uint16_t peer_udp_port(const peer_udp *u)
{
	return u != NULL ? u->port : 0u;
}

bool peer_udp_send(peer_udp *u, const kpnp_addr *to, kpnp_span b)
{
	struct sockaddr_in sa;
	int n;

	if (u == NULL || !addr_is_loopback(to) || (b.n != 0u && b.p == NULL) || b.n > 65507u) {
		return false;
	}
	loopback(&sa, to->port);
	n = sendto(u->s, (const char *)b.p, (int)b.n, 0, (const struct sockaddr *)&sa, (int)sizeof sa);
	return n >= 0 && (size_t)n == b.n;
}

/* 1: a datagram is waiting, 0: none within wait_us, -1: an error. */
static int wait_readable(SOCKET s, uint64_t wait_us)
{
	fd_set set;
	struct timeval tv;
	int r;

	FD_ZERO(&set);
	FD_SET(s, &set);
	tv.tv_sec = (long)(wait_us / 1000000u);
	tv.tv_usec = (long)(wait_us % 1000000u);
	r = select(0, &set, NULL, NULL, &tv);
	return r < 0 ? -1 : (r > 0 ? 1 : 0);
}

static void addr_of(kpnp_addr *to, const struct sockaddr_in *sa)
{
	memset(to, 0, sizeof *to);
	to->size = (uint32_t)sizeof *to;
	to->family = KPNP_AF_IPV4;
	to->port = ntohs(sa->sin_port);
	memcpy(to->ip, &sa->sin_addr, 4u);
}

int peer_udp_recv(peer_udp *u, kpnp_addr *from, kpnp_mspan b, size_t *n, uint64_t wait_us)
{
	struct sockaddr_in sa;
	int sl = (int)sizeof sa;
	int got;
	int ready;

	if (u == NULL || from == NULL || n == NULL || b.p == NULL || b.n == 0u || b.n > 65535u) {
		return -1;
	}
	for (;;) {
		ready = wait_readable(u->s, wait_us);
		if (ready <= 0) {
			return ready;
		}
		got = recvfrom(u->s, (char *)b.p, (int)b.n, 0, (struct sockaddr *)&sa, &sl);
		if (got >= 0) {
			addr_of(from, &sa);
			*n = (size_t)got;
			return 1;
		}
		if (WSAGetLastError() != WSAEMSGSIZE) {
			return -1;
		}
		/* a datagram longer than b: counted and dropped; look again with no more waiting than before */
		u->cut++;
		wait_us = 0u;
		sl = (int)sizeof sa;
	}
}

uint64_t peer_udp_cut(const peer_udp *u)
{
	return u != NULL ? u->cut : 0u;
}

void peer_udp_close(peer_udp *u)
{
	if (u == NULL) {
		return;
	}
	(void)closesocket(u->s);
	free(u);
	(void)WSACleanup();
}
