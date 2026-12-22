/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The tests of the client endpoint drive a real client (kpnp/kpnp.h) over the counting allocator of
   kpnp_test_alloc.h and the seeded random source of kpnp_test_random.h. A server is played by hand: its answers
   are lines, its datagrams are written with kpnp_test_dgram.h and its HELLO and level with their codecs, so a
   test can send what a conforming server would not. The client's datagrams are read with the header and framing
   codecs (sh_count of server_harness.h). Not part of the library. */

#ifndef KPNP_CLIENT_HARNESS_H
#define KPNP_CLIENT_HARNESS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "kpnp/codec/class.h"
#include "kpnp/kpnp.h"
#include "kpnp_test_alloc.h"
#include "kpnp_test_random.h"
#include "server_harness.h"

/* The identifier the played server gives. */
#define CH_CID UINT32_C(0x1234abcd)
/* The movement name and identifier of the played server's levels. */
#define CH_MOVEMENT "kp.pmove"
#define CH_MOVE_ID "pm-1"
#define CH_S5 UINT64_C(5000000)

typedef struct ch {
	kpnp_limits lim;
	kpnp_proto_ver ver[2];
	kpnp_ext_offer ext[2];
	kpnp_client_config cfg;
	kpnp_test_random rnd;
	kpnp_client *c;
	kpnp_time_us now;
	kpnp_client_event ev;
	bool diags;         /* ch_next gives KPNP_CEV_DIAGNOSTIC events too; false (the default): it steps over them */
	kpnp_word word;
	uint32_t aout;      /* the kind of the latest answer */
	uint32_t cid;       /* the played server's: its identifier, its next sequence and its stream 0 offset */
	uint16_t seq;
	uint64_t off;
} ch;

/* The counting allocator every harness client uses (large: static). */
kpnp_test_alloc *ch_alloc(void);

/* A configuration: the limits of 4.5 for a client, version 1, the rest zero (the defaults); the allocator reset,
   the random source seeded, the time 0. */
void ch_config(ch *h);

/* Creates the client of h's configuration. */
kpnp_result ch_create(ch *h);

/* Destroys the client; true when nothing is left allocated and the allocator saw no misuse. */
bool ch_destroy(ch *h);

/* kpnp_client_connect_word for a request of request_len bytes, into h->word. */
kpnp_result ch_word(ch *h, size_t request_len);

/* A line of kind (KPNP_AIN_*) at the harness time; h->aout is what the engine does. */
kpnp_result ch_answer(ch *h, uint32_t kind, const char *line);

/* The accept-line of version 1 and identifier cid, as the server's engine appends it to "client_connect", into out
   (64 bytes). */
void ch_accept_line(uint32_t cid, char *out);

/* The word for a 100-byte request, then the accept-line of CH_CID: KPNP_OK when the answer is KPNP_AOUT_KPNP. */
kpnp_result ch_accept(ch *h);

/* The played server's next datagram carrying one message of type and body on stream 0 at its offset. */
kpnp_span ch_stream_dg(ch *h, uint64_t type, const void *body, size_t n);

/* The server's HELLO (version 1, nothing else) in its next datagram. */
kpnp_result ch_send_hello(ch *h);

/* A message of type and body on the server's stream 0 in its next datagram. */
kpnp_result ch_send(ch *h, uint64_t type, const void *body, size_t n);

/* A CLOSE with reason and text in the server's next datagram. */
kpnp_result ch_send_close(ch *h, uint64_t reason, const char *text);

/* A LEVEL in the server's next datagram: serial, game directory, map and title; the tick 100 ms, player 1, the
   movement CH_MOVEMENT and CH_MOVE_ID. */
kpnp_result ch_send_level(ch *h, uint64_t serial, const char *game, const char *map, const char *title);

/* A CLASSDEF in the server's next datagram: class id of kind and name, with the n fields of f (NULL for none). */
kpnp_result ch_send_class(ch *h, uint32_t id, uint64_t kind, const char *name, const kpnp_fielddef *f, size_t n);

/* READY of serial in the server's next datagram. */
kpnp_result ch_send_ready(ch *h, uint64_t serial);

/* The least sign-on of a level, each message in a datagram of its own: LEVEL of serial (game "main", map "m1",
   title "Level"), the classes "kp.player" (number 1, kind 2) and "kp.input" (number 2, kind 4), with no fields,
   and READY. */
kpnp_result ch_signon(ch *h, uint64_t serial);

/* Binds the two classes of ch_signon, with no fields: "kp.player" by its name, kind 4 for any name. */
kpnp_result ch_bind_min(ch *h);

/* Accepted, the server's HELLO received and CONNECTED taken. */
kpnp_result ch_connected(ch *h);

/* The datagram bytes d at the harness time. */
kpnp_result ch_dgram(ch *h, kpnp_span d);

/* Polls the client at the harness time into out (out->to unused). */
kpnp_result ch_poll(ch *h, sh_out *out);

/* Polls until KPNP_EMPTY; how many datagrams. */
size_t ch_poll_all(ch *h);

/* The next event into h->ev; a DIAGNOSTIC one only when h->diags. */
kpnp_result ch_next(ch *h);

/* Takes every event; how many of kind (0: all). */
size_t ch_drain(ch *h, uint32_t kind);

/* A client's datagram o read: its first STREAM message's stream and offset and the type of the first message its
   bytes begin; false when it holds no STREAM. */
bool ch_first_stream(const sh_out *o, uint64_t *stream, uint64_t *off, uint64_t *first_type);

/* The reason of the CLOSE in the client's datagram o; false when it holds none. */
bool ch_close_reason(const sh_out *o, uint64_t *reason);

/* The harness time plus us microseconds. */
void ch_at(ch *h, uint64_t us);

#endif /* KPNP_CLIENT_HARNESS_H */
