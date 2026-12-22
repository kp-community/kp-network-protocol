/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The tests of the server endpoint drive a real server (kpnp/kpnp.h) over the counting allocator of
   kpnp_test_alloc.h and a random source whose first draws a test can script. A client is played by hand: its
   connect requests are bytes, its datagrams are written with kpnp_test_dgram.h and its HELLO with the HELLO codec,
   so a test can send what a conforming client would not. The server's datagrams are read with the header and
   framing codecs. Not part of the library. */

#ifndef KPNP_SERVER_HARNESS_H
#define KPNP_SERVER_HARNESS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "kpnp/kpnp.h"
#include "kpnp_test_alloc.h"
#include "kpnp_test_random.h"

#define SH_SCRIPT 20u
#define SH_DG 1500u
/* The request line most tests send, after FF FF FF FF; the word is the fifth argument. */
#define SH_LINE_WORD "connect 32 1234 5678 \"\\name\\x\" kpnp=1\n"
#define SH_LINE_P32 "connect 32 1234 5678 \"\\name\\x\"\n"

/* A random port: the scripted values first, each written as four bytes least significant first, then the seeded
   generator. */
typedef struct sh_random {
	kpnp_random port;
	kpnp_test_random inner;
	uint32_t script[SH_SCRIPT];
	size_t script_n;
	size_t script_at;
	bool fail;           /* every call fails */
} sh_random;

/* A client played by hand: its address, its id, its next sequence and its stream 0 offset. */
typedef struct sh_client {
	kpnp_addr addr;
	kpnp_conn_id cid;
	uint16_t seq;
	uint64_t off;
} sh_client;

/* A datagram the server gave, and where to. */
typedef struct sh_out {
	uint8_t b[SH_DG];
	size_t n;
	kpnp_addr to;
} sh_out;

/* Stream 0 as the server sent it to one connection, from offset 0, each byte where its offset puts it. */
typedef struct sh_s0 {
	uint8_t b[65536];
	size_t n;
} sh_s0;

typedef struct sh {
	kpnp_limits lim;
	kpnp_level_desc level;
	kpnp_ext_offer ext[2];
	kpnp_server_config cfg;
	sh_random rnd;
	kpnp_server *s;
	kpnp_time_us now;
	kpnp_server_event ev;
	bool diags;          /* sh_next gives KPNP_SEV_DIAGNOSTIC events too; false (the default): it steps over them */
} sh;

/* The counting allocator every harness server uses (large: static). */
kpnp_test_alloc *sh_alloc(void);

/* A configuration: the limits of 4.5 for a server, max_connections conns, the rest zero (the defaults); the
   allocator reset. */
void sh_config(sh *h, size_t conns);

/* Creates the server of h's configuration and begins h->level with flags (KPNP_LEVEL_OPEN or 0); the time is 0. */
kpnp_result sh_create(sh *h, uint64_t level_flags);

/* Begins h->level with flags (kpnp_server_level_begin). */
kpnp_result sh_level(sh *h, uint64_t level_flags);

/* Declares the least a level needs for READY: "kp.player" (number 1, kind 2) and "kp.input" (number 2, kind 4),
   with no fields. */
kpnp_result sh_classes_min(sh *h);

/* Destroys the server; true when nothing is left allocated and the allocator saw no misuse. */
bool sh_destroy(sh *h);

/* An IPv4 address 10.0.0.host, port. */
kpnp_addr sh_addr(uint8_t host, uint16_t port);

/* A connect request of FF FF FF FF and line (n bytes, or strlen when n is 0) from from, with refusal text (or
   NULL), at the harness time. */
kpnp_result sh_connect_line(sh *h, const kpnp_addr *from, const char *line, const char *refusal,
	kpnp_connect_ans *ans);

/* The usual request with the word, accepted: c's address set, its id from the answer. */
kpnp_result sh_accept(sh *h, sh_client *c, uint8_t host, uint16_t port);

/* A datagram of c (its id, its next sequence, no acknowledgement) carrying msg_n bytes of stream 0 at its offset:
   one framed message of type and body. */
kpnp_span sh_stream_dg(sh_client *c, uint64_t type, const void *body, size_t n);

/* The client's HELLO (offered 1, nothing else) in c's next datagram, sent from from. */
kpnp_result sh_send_hello_from(sh *h, sh_client *c, const kpnp_addr *from);
kpnp_result sh_send_hello(sh *h, sh_client *c);

/* A message of type and body on c's stream 0 in its next datagram. */
kpnp_result sh_send(sh *h, sh_client *c, uint64_t type, const void *body, size_t n);

/* A CLOSE of c in its next datagram. */
kpnp_result sh_send_close(sh *h, sh_client *c, uint64_t reason);

/* Accepted, HELLO sent and CONNECTED taken: an active connection. */
kpnp_result sh_connected(sh *h, sh_client *c, uint8_t host, uint16_t port);

/* The datagram bytes d from from at the harness time. */
kpnp_result sh_dgram(sh *h, const kpnp_addr *from, kpnp_span d);

/* Polls c's connection at the harness time into out. */
kpnp_result sh_poll(sh *h, kpnp_conn_id c, sh_out *out);

/* Polls until KPNP_EMPTY; how many datagrams. */
size_t sh_poll_all(sh *h, kpnp_conn_id c);

/* The next event into h->ev; a DIAGNOSTIC one only when h->diags. */
kpnp_result sh_next(sh *h);

/* Takes every event; how many of kind (0: all). */
size_t sh_drain(sh *h, uint32_t kind);

/* The number of messages of type in a datagram the server gave (STREAM counted as itself); 0 when the bytes are
   not a datagram of conn. */
size_t sh_count(const sh_out *o, kpnp_conn_id conn, uint64_t type);

/* Polls c's connection until KPNP_EMPTY, keeping the stream 0 data of every datagram in s (s is not cleared). */
void sh_s0_collect(sh *h, kpnp_conn_id c, sh_s0 *s);

/* The messages of s in order: their types into types (at most cap), the serial of the last LEVEL into *serial
   (0: none); how many messages. */
size_t sh_s0_messages(const sh_s0 *s, uint64_t *types, size_t cap, uint64_t *serial);

/* The harness time plus us microseconds. */
void sh_at(sh *h, uint64_t us);

#endif /* KPNP_SERVER_HARNESS_H */
