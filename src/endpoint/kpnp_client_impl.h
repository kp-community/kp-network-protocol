/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The client endpoint's private struct and what its files share: kpnp_client.c (create, destroy, the argument
   checks and the calls of the later stages), kpnp_client_front.c (the connect word and the server's answer),
   kpnp_client_bind.c (the caller's bindings of classes), kpnp_client_conn.c (the connection's drive over the
   shared pump of kpnp_endpump.h: datagrams, poll, close and the messages the caller sends, the first datagram's
   five seconds and the end, the fields of a class read) and kpnp_client_events.c (the event ring, next_event and
   wake).

   One attempt (kpnp/kpnp.h, Attempts): NEW until the connect word is given, WORD until an accepting answer is
   read, KPNP while the connection lives, ENDED once its CLOSED event is queued, OVER once an answer ended the
   attempt or the caller took the CLOSED event. Nothing goes back.

   Memory. Everything is taken at create, so no later call needs the allocator but for the bindings and the level:
   one block holds the struct, the event ring, the extension offers and the software text; a second block of
   conn_arena_budget bytes is the connection's fixed arena (delivery, session, receive copy, what CONNECTED points
   to); each kpnp_client_bind takes one block for its bindings; the level arena (level_arena_budget) takes its
   chunks from the allocator as a level declares what it holds. Nothing is given back before destroy.

   Order. Every non-const call checks its arguments, then refuses with KPNP_E_CLOSED once the attempt is over,
   then (a call with now) refuses a now earlier than the client's and finds the first datagram's five seconds or
   the end of a close that are over, then judges the state. Between the CLOSED event's queueing and its taking,
   only poll (KPNP_EMPTY), next_event and the const calls work. */

#ifndef KPNP_CLIENT_IMPL_H
#define KPNP_CLIENT_IMPL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "conn/kpnp_delivery.h"
#include "conn/kpnp_session.h"
#include "endpoint/kpnp_endmem.h"
#include "endpoint/kpnp_endpump.h"
#include "kpnp/arena.h"
#include "kpnp/codec/negotiate.h"
#include "kpnp/kpnp.h"
#include "sm/kpnp_params.h"

/* Where a LEVEL's texts lie in an event's inline text, one after the other at their longest: the map, the title,
   then the movement identifier. */
#define KPNP_CLI_MAP_AT 0u
#define KPNP_CLI_TITLE_AT (KPNP_CLI_MAP_AT + KPNP_MAP_MAX)
#define KPNP_CLI_MOVE_ID_AT (KPNP_CLI_TITLE_AT + KPNP_TITLE_MAX)
#define KPNP_CLI_LEVEL_TEXT (KPNP_CLI_MOVE_ID_AT + KPNP_MOVE_ID_MAX)
/* A CLOSE's text: the reader of CLOSE and the caller's check bound it. */
#define KPNP_CLI_CLOSE_TEXT (KPNP_CLOSE_TEXT_MAX + 1u)
/* The text an event carries inline: a CLOSE's, or a LEVEL's. */
#define KPNP_CLI_TEXT (KPNP_CLI_LEVEL_TEXT > KPNP_CLI_CLOSE_TEXT ? KPNP_CLI_LEVEL_TEXT : KPNP_CLI_CLOSE_TEXT)
/* Ring entries beyond the CLOSED event's and two steps. */
#define KPNP_CLI_RING_SPARE 8u
#define KPNP_CLI_RING (1u + 2u * KPNP_ENDPUMP_STEP + KPNP_CLI_RING_SPARE)

typedef enum kpnp_cli_state {
	KPNP_CLI_NEW = 0,   /* created; no connect word given */
	KPNP_CLI_WORD,      /* the connect word given; waiting for the answer */
	KPNP_CLI_KPNP,      /* accepted: delivery and the session live */
	KPNP_CLI_ENDED,     /* the CLOSED event is queued */
	KPNP_CLI_OVER       /* the attempt is over: every call but destroy is KPNP_E_CLOSED */
} kpnp_cli_state;

/* An event waiting in the ring, with its text inline; ending for the CLOSED event, which takes the entry held for
   it. */
typedef struct kpnp_cli_event {
	kpnp_client_event ev;
	bool ending;
	uint8_t text[KPNP_CLI_TEXT];
} kpnp_cli_event;

/* The block of one kpnp_client_bind call: the table of every binding given so far, then the elements of this
   call's bindings. The blocks form a list, newest first; none is given back before destroy, because the table of
   an earlier block points to the elements of its own call. */
typedef struct kpnp_cli_binds {
	struct kpnp_cli_binds *next;
	kpnp_endmem_layout l;
} kpnp_cli_binds;

/* What the client states in its HELLO and its connect word (4.1, 4.5, 4.7). */
typedef struct kpnp_cli_offer {
	kpnp_param_limits own;
	kpnp_versions versions;          /* the connect word's list, preferred first */
	kpnp_param_ext *ext;             /* the extensions offered, their bytes in the client's block */
	size_t ext_n;
	kpnp_span software;              /* in the client's block */
} kpnp_cli_offer;

struct kpnp_client {
	kpnp_endmem mem;
	kpnp_random random;              /* no draws yet: a client of this library draws nothing */
	kpnp_endmem_layout block;        /* the block this struct heads */
	kpnp_cli_offer offer;
	const kpnp_session_class_bind *binds; /* 7.2: the table of the newest bind block; the session's */
	size_t bind_n;
	kpnp_cli_binds *bind_blocks;     /* the newest first */
	kpnp_delivery_limits own_d;
	uint8_t word[KPNP_WORD_MAX];     /* the connect word, written at create */
	size_t word_n;
	bool word_omitted;               /* the latest kpnp_client_connect_word left the word out */
	kpnp_cli_state state;
	kpnp_conn_id cid;                /* the accepting answer's */
	kpnp_proto_ver version;
	kpnp_time_us now;
	kpnp_time_us answered;           /* the accepting answer; the first datagram is due five seconds after */
	bool got_dgram;                  /* a datagram was received on the connection */
	bool connected;                  /* the CONNECTED event is queued */
	kpnp_cmd_num cmd_sent;           /* 10: the newest movement command sent; a console command follows it */
	size_t conn_budget;
	size_t s0_queue;                 /* stream 0's send queue: what the budget leaves */
	uint8_t *conn_block;             /* conn_budget bytes: conn_arena's one fixed block */
	kpnp_arena conn_arena;
	kpnp_arena level_arena;
	kpnp_endconn conn;
	kpnp_cli_event *ev;              /* KPNP_CLI_RING entries */
	kpnp_endring ring;               /* their counters; one entry held for the CLOSED event */
	kpnp_endsum sum;                 /* ENDED: what the CLOSED event points to */
};

/* ---- kpnp_client.c ---- */

/* 4.2, 4.5, 7.2: the connection of the accepting answer (cid, the version chosen): its delivery and its started
   session, whose HELLO is carried into stream 0 and which then takes the client's bindings; in the connection's
   arena, which holds them (KPNP_E_NOMEM is not expected). */
kpnp_result kpnp_cli_open(kpnp_client *c, kpnp_conn_id cid, kpnp_proto_ver chosen);

/* ---- kpnp_client_bind.c ---- */

/* Gives back every bind block; for destroy, which uses the client no more. */
void kpnp_cli_binds_free(kpnp_client *c);

/* ---- kpnp_client_conn.c ---- */

/* The checks every non-const call with now makes after its arguments: KPNP_E_CLOSED once the attempt is over,
   KPNP_E_INVALID for a now earlier than the client's; then the client's now is now and what is due at it is found
   (kpnp_cli_expire). */
kpnp_result kpnp_cli_call_ok(kpnp_client *c, kpnp_time_us now);

/* KPNP_E_CLOSED for an ended or over attempt, else KPNP_OK. */
kpnp_result kpnp_cli_live(const kpnp_client *c);

/* 4.4: an accepted connection that has received no datagram five seconds after the answer ends (KPNP_CEV_CLOSED,
   KPNP_CAUSE_TIMEOUT, reason 0, no CLOSE), unless a close is under way; and 5.6: an end that is due is queued. */
void kpnp_cli_expire(kpnp_client *c);

/* kpnp/diag.h: hands the connection's waiting diagnostics to the ring as KPNP_CEV_DIAGNOSTIC events while it has
   room; then 5.6: queues KPNP_CEV_CLOSED for the connection once it has ended (kpnp_endpump_end_ready). */
void kpnp_cli_check_end(kpnp_client *c);

/* The pumps of kpnp_endpump.h with the client's sink, for a connection in KPNP; feed gives what
   kpnp_endpump_feed gives. */
void kpnp_cli_drain(kpnp_client *c);
kpnp_result kpnp_cli_feed(kpnp_client *c);

/* ---- kpnp_client_events.c ---- */

/* The sink of the session's events: CONNECTED, PARAM, LEVEL (its texts copied into the entry), CLASS and READY as
   the client's events. */
void kpnp_cli_sink(void *owner, const kpnp_session_event *v);

/* Queues an event of kind; the entry, zeroed but for size and kind. The ring has room (kpnp_endring_room, or the
   entry held for the CLOSED event when ending). */
kpnp_cli_event *kpnp_cli_push(kpnp_client *c, uint32_t kind, bool ending);

/* Ends the connection with its one KPNP_CEV_CLOSED event as end gives it, its summary frozen first (zero
   counters and version 0 before the accepting answer). The attempt is ENDED. */
void kpnp_cli_push_closed(kpnp_client *c, const kpnp_endclose *end);

#endif /* KPNP_CLIENT_IMPL_H */
