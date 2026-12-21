/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The simulator's oracles: what a conforming connection must do, written from the RFC and never calling the code
   under test. The oracle reads each datagram the sides send and receive with its own small decoder, and keeps its
   own record of the bytes the applications queued, of what each side has received (Section 2's "received", decided
   here and not taken from the side), of what each side has seen acknowledged, and of the limits each side knows.
   It checks the MUSTs:

     - every datagram: the header (flags, identifier, sequence by one, acknowledgement fields exactly as 5.3 gives
       them), the framing, the size within the peer's mtu (576 before the peer's HELLO), no stream byte at U + W or
       beyond (6.4: U the lowest offset the sender has not seen acknowledged, W the peer's window) and none at 4096
       or beyond before the peer's HELLO, no message inside a stream longer than the peer's max_message (4096
       before its HELLO), stream bytes equal to what was queued, no datagram without a message beyond the
       datagrams received, no odd type that no rule defines (6.3);
     - the rate of 5.5, over every pair of datagrams with a message, with the rate and burst in force at each
       moment (the sweep splits at every change of rate, and a period across changes gets the largest burst);
     - the acknowledgement of 5.3: a datagram with a STREAM message is acknowledged within the receiver's
       ack_delay, or by the sixteenth datagram received after it;
     - nothing after CLOSE but its repeats within five seconds, a CLOSE text of 255 bytes at most, and nothing at
       all after a CLOSE was received (5.6);
     - what the side does with an arrival: it takes what Section 2 calls received and discards the rest, and it
       closes for a protocol error exactly when the oracle finds one in what it received (a stream rule of 6.4,
       a message from the wrong side or in the wrong place (6.5), an odd unknown type (6.3), a message inside a
       stream longer than its own max_message (6.2));
     - the messages handed up to an application: each stream message once, in order, equal to what was queued,
       and by the end of the run every message whose bytes were delivered.

   Two checks are advisories, counted and kept as text, that never fail a run. The keep-alive of 5.6 (a datagram
   at least every second) is a SHOULD. The resending of 5.4 is a MUST, but the RFC gives no bound an observer can
   check: the period P rests on the sender's round-trip samples and doublings, and 5.5's pacing may hold the
   resend back. So the oracle only notes a sender whose oldest unacknowledged stream byte has not been sent again
   for ten seconds while its connection is open.

   Times run to SIM_MAX_TIME_US, which keeps the rate sweep's arithmetic inside 64 bits at any rate 4.5 allows;
   a later time is a breach, and the scenario reader refuses a run that long.

   Sides are SIM_CLIENT and SIM_SERVER. Calls come in time order. A breach is recorded, never raised: the first
   one is kept as text, and the run fails whatever its hash. */

#ifndef SIM_ORACLE_H
#define SIM_ORACLE_H

#include <stddef.h>
#include <stdint.h>

#define SIM_CLIENT 0u
#define SIM_SERVER 1u
#define SIM_MAX_TIME_US (UINT64_C(1) << 50)   /* about 35 years */
#define SIM_MAX_RATE UINT64_C(4294967295)     /* 4.5: the largest rate */

typedef struct sim_oracle sim_oracle;

typedef struct sim_oracle_cfg {
	uint32_t conn;
	uint64_t window[2];          /* what each side declared: the bound on the bytes the other sends */
	uint64_t max_message[2];     /* what each side declared: the longest message body inside a stream */
	uint64_t ack_delay_us[2];    /* what each side declared in its HELLO */
	uint32_t rate_checked[2];    /* 0: the side's datagrams are exempt from the rate rule (a loopback pair, 4.8) */
} sim_oracle_cfg;

/* ---- a small decoder for datagrams (5.1, 6.2, 6.4), shared with the trace ---- */

typedef struct sim_dg {
	const uint8_t *p;
	size_t n;
	uint8_t flags;
	uint32_t conn;
	uint16_t seq;
	int has_ack;
	uint16_t ack;
	uint32_t bits;
	uint8_t delay;
	size_t pos;
} sim_dg;

typedef struct sim_msg {
	uint64_t type;
	const uint8_t *body;
	size_t len;
} sim_msg;

/* 1 when the header is whole, else 0. */
int sim_dg_open(sim_dg *d, const uint8_t *p, size_t n);
/* 1 and the next message, 0 at the end, -1 when a type or length is malformed or a body passes the end. */
int sim_dg_next(sim_dg *d, sim_msg *m);
/* The type and length of a message that begins at *pos of p[0, n): 1 and *pos moved past them, or 0 when the
   bytes end first or are malformed. */
int sim_msg_head(const uint8_t *p, size_t n, size_t *pos, uint64_t *type, uint64_t *len);
/* A STREAM message's stream, offset and bytes; 0 when its body is malformed. */
int sim_stream_body(const sim_msg *m, uint64_t *stream, uint64_t *off, const uint8_t **data, size_t *n);
/* The length of a CLOSE message's text (the body after its reason); 0 when the reason is malformed. */
int sim_close_text(const sim_msg *m, size_t *text_len);
/* Writes a varint into out (at most 10 bytes) and returns its length. */
size_t sim_varint_put(uint8_t *out, uint64_t v);

/* ---- the oracle ---- */

/* One datagram as a side sent it or as it reached a side. */
typedef struct sim_wire {
	uint32_t side;       /* the side that sent it, or the side it reached */
	uint64_t t;
	const uint8_t *p;
	size_t n;
} sim_wire;

/* What the side under test said it did with an arrival. */
typedef enum sim_took {
	SIM_TOOK_RECEIVED,   /* it took the datagram */
	SIM_TOOK_DISCARDED,  /* it discarded the datagram */
	SIM_TOOK_OTHER       /* a protocol error or a closed connection: not compared */
} sim_took;

sim_oracle *sim_oracle_new(const sim_oracle_cfg *cfg);
void sim_oracle_free(sim_oracle *o);

/* The application of side queued one whole message on a stream it sends. */
void sim_oracle_queued(sim_oracle *o, uint32_t side, uint32_t stream, const sim_msg *m);
/* Side has read the peer's HELLO: from t on it obeys the peer's mtu and rate. */
void sim_oracle_peer_hello(sim_oracle *o, uint32_t side, uint64_t t, uint32_t mtu, uint64_t rate);
/* Side has read a new rate of the peer (PARAM). */
void sim_oracle_peer_rate(sim_oracle *o, uint32_t side, uint64_t t, uint64_t rate);
/* Side sent a datagram. */
void sim_oracle_sent(sim_oracle *o, const sim_wire *w);
/* A datagram of the peer reached side; took is what the side did with it. */
void sim_oracle_arrived(sim_oracle *o, const sim_wire *w, sim_took took);
/* Side handed a stream message up to its application at t. */
void sim_oracle_message(sim_oracle *o, uint32_t side, uint64_t t, uint32_t stream, const sim_msg *m);
/* The connection of side has ended (closed, closing, or given up) at t; protocol_error when the side closed for a
   protocol error it found. */
void sim_oracle_ended(sim_oracle *o, uint32_t side, uint64_t t, int protocol_error);
/* The run stops at t: the checks that need the whole run. Returns the number of breaches. */
size_t sim_oracle_finish(sim_oracle *o, uint64_t t);

size_t sim_oracle_breaches(const sim_oracle *o);
/* The text of the first breach, or NULL. */
const char *sim_oracle_first(const sim_oracle *o);
/* The advisories (5.6's keep-alive, 5.4's resending), and the text of the first, or NULL. */
size_t sim_oracle_advisories(const sim_oracle *o);
const char *sim_oracle_first_advisory(const sim_oracle *o);

#endif /* SIM_ORACLE_H */
