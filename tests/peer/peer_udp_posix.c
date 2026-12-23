/* SPDX-License-Identifier: GPL-2.0-or-later */
/* kpnp-peer's UDP socket on posix (peer.h): bound to 127.0.0.1, and sending to 127.0.0.1 only. */

#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <unistd.h>

#include "peer.h"

struct peer_udp {
	int fd;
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

static bool bind_loopback(int fd, uint16_t port, uint16_t *bound)
{
	struct sockaddr_in sa;
	socklen_t len = (socklen_t)sizeof sa;

	loopback(&sa, port);
	if (bind(fd, (const struct sockaddr *)&sa, (socklen_t)sizeof sa) != 0 ||
		getsockname(fd, (struct sockaddr *)&sa, &len) != 0) {
		return false;
	}
	*bound = ntohs(sa.sin_port);
	return true;
}

bool peer_udp_open(peer_udp **out, uint16_t port)
{
	peer_udp *u = (peer_udp *)calloc(1u, sizeof *u);

	*out = NULL;
	if (u == NULL) {
		return false;
	}
	u->fd = socket(AF_INET, SOCK_DGRAM, 0);
	if (u->fd < 0 || fcntl(u->fd, F_SETFL, fcntl(u->fd, F_GETFL) | O_NONBLOCK) != 0 ||
		!bind_loopback(u->fd, port, &u->port)) {
		if (u->fd >= 0) {
			(void)close(u->fd);
		}
		free(u);
		return false;
	}
	*out = u;
	return true;
}

uint16_t peer_udp_port(const peer_udp *u)
{
	return u != NULL ? u->port : 0u;
}

uint64_t peer_udp_cut(const peer_udp *u)
{
	return u != NULL ? u->cut : 0u;
}

bool peer_udp_send(peer_udp *u, const kpnp_addr *to, kpnp_span b)
{
	struct sockaddr_in sa;
	ssize_t n;

	if (u == NULL || !addr_is_loopback(to) || (b.n != 0u && b.p == NULL) || b.n > 65507u) {
		return false;
	}
	loopback(&sa, to->port);
	n = sendto(u->fd, b.p, b.n, 0, (const struct sockaddr *)&sa, (socklen_t)sizeof sa);
	return n >= 0 && (size_t)n == b.n;
}

/* 1: a datagram is waiting, 0: none within wait_us, -1: an error. */
static int wait_readable(int fd, uint64_t wait_us)
{
	struct pollfd p;
	uint64_t ms = (wait_us + 999u) / 1000u;
	int r;

	p.fd = fd;
	p.events = POLLIN;
	p.revents = 0;
	if (ms > 1000000u) {
		ms = 1000000u;
	}
	do {
		r = poll(&p, 1, (int)ms);
	} while (r < 0 && errno == EINTR);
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

/* One datagram of the waiting ones into b, its length in *n: 1, or 0 when none is left, or -1 for an error (the
   socket does not block). A datagram longer than b, which recvmsg marks MSG_TRUNC, is counted, dropped and the next
   one read. */
static int read_one(peer_udp *u, kpnp_mspan b, struct sockaddr_in *sa, size_t *n)
{
	for (;;) {
		struct iovec iov;
		struct msghdr m;
		ssize_t got;

		iov.iov_base = b.p;
		iov.iov_len = b.n;
		memset(&m, 0, sizeof m);
		m.msg_name = sa;
		m.msg_namelen = (socklen_t)sizeof *sa;
		m.msg_iov = &iov;
		m.msg_iovlen = 1;
		got = recvmsg(u->fd, &m, 0);
		if (got < 0) {
			return errno == EAGAIN || errno == EWOULDBLOCK ? 0 : -1;
		}
		if ((m.msg_flags & MSG_TRUNC) == 0) {
			*n = (size_t)got;
			return 1;
		}
		u->cut++;
	}
}

int peer_udp_recv(peer_udp *u, kpnp_addr *from, kpnp_mspan b, size_t *n, uint64_t wait_us)
{
	struct sockaddr_in sa;
	int ready;
	int r;

	if (u == NULL || from == NULL || n == NULL || b.p == NULL || b.n == 0u || b.n > 65535u) {
		return -1;
	}
	ready = wait_readable(u->fd, wait_us);
	if (ready <= 0) {
		return ready;
	}
	r = read_one(u, b, &sa, n);
	if (r == 1) {
		addr_of(from, &sa);
	}
	return r;
}

void peer_udp_close(peer_udp *u)
{
	if (u == NULL) {
		return;
	}
	(void)close(u->fd);
	free(u);
}
