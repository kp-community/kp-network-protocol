/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The world of one run of the endpoint simulator: a real kpnp_server, real kpnp_clients and protocol 32 peers,
   each peer joined to the server by two virtual links (sim_link.h) on one virtual clock (sim_clock.h). The
   simulator plays the engines around the library: the server's engine passes every datagram to
   kpnp_server_datagram, answers connect requests with kpnp_server_connect, and keeps the protocol 32 clients
   itself; a client's engine sends the connect request with the word, reads the answer with kpnp_client_answer, and
   moves datagrams. Each side polls at the time its wake function gives and takes its events (all of them, or
   "take" at a turn, and no sooner than "frame" after the last taking: a slow host). Every step is written to the
   trace, whose hash is the run's.

   Oracles in every run, from the RFC and kpnp/kpnp.h, never from the code under test (one exception: the client
   oracle reads the client's delivery configuration, because whether a client may leave the peer's rate aside
   shows on the wire only when it sends near that rate):
     wake      a poll before an endpoint's wake time gives nothing and queues no event, and after a turn that
               polled to KPNP_EMPTY the wake time is later than now (kpnp.h, Polling and waking);
     events    a connection that ended settled (nothing sent in its last four seconds) has an event for every
               message the other side sent it: LEVEL and READY for each kpnp_server_level, ENTER, COMMAND,
               USERINFO and PARAM for each call that sent one; at most one ending event for each identifier;
               taken a few at a turn or all at once, none is lost. A peer so judged has the fact s.accounted 1,
               so that a scenario can say which peers the oracle judged;
     summary   every ending event has a summary with statistics and counts (diag_code_count kpnp_diag_count() + 1,
               entry 0 zero, close_diag counted, diagnostics the sum of the counts), its counters at least those
               of the last pull before the end, and a non-zero close_diag comes as a DIAGNOSTIC event just before
               the CLOSED event, on the server and on a client;
     close     after its first CLOSE a side sends only datagrams that carry that CLOSE and nothing else, for five
               seconds at most; a side that has received a CLOSE sends nothing more (5.6);
     client    a client draws no random number, and its delivery, which exists once the answer is read, is paced
               by the server's rate (ignore_rate 0);
     answers   an accept-line has the form of 4.2 with the identifier of the answer, only for a request with the
               word; an identifier is never zero, never one in use and never one ended less than five seconds
               before (4.2, 5.6); a refusal has the form, length and text of 4.3, and a request too short for the
               refusal-end gets no answer;
     demux     a datagram of a protocol 32 peer is KPNP_NOT_MINE, a datagram of a KPNP client whose connection
               is live (or ended less than five seconds before) never is; the server sends nothing on a
               connection before it has received a datagram there (4.2), a client nothing before its answer
               (4.1); after a received datagram with a newer sequence the server sends to its port (5.2);
     memory    nothing is left allocated when every object is destroyed;
     order     the server visits its slots in index order, never in address order: the hash of each scenario is
               the same on every preset.

   A breach is recorded, never raised: the first is kept as text and the run fails whatever its hash.

   Facts an expect line names, for each peer (s. the server's view of the peer's connections, c. its client's, p.
   a protocol 32 peer's): s.requests s.answers s.refusals s.silent s.p32 s.cids s.connected s.closed s.replaced
   s.enter s.command s.userinfo s.param s.diag s.cause s.reason s.reason_off s.close_diag s.ok s.discarded
   s.not_mine s.version s.ext s.sum_ext s.lost s.accounted s.close_dgs s.answer_at s.rx_at s.end_at
   s.end_after_answer s.end_after_rx s.sum.<statistic>; c.aout c.connected c.level c.class c.bound c.ready c.param
   c.diag c.closed c.cause c.reason c.close_diag c.ext c.ext_block c.datagrams c.lost c.answer_at c.end_at
   c.end_after_answer c.sum.<statistic>; p.answers p.prints p.print_len p.request_len p.sent p.replies
   p.not_mine. A sum is the summary of the peer's last ending event; reason_off is the reason less the base of the
   client's first extension with a block; lost is lost_by_count plus lost_by_time of the summary; close_dgs the
   server's datagrams to the peer that carry a CLOSE. Times: answer_at the server's last answer to the peer, or
   the client's accepting answer; rx_at the server's last datagram received from the peer; end_at when the
   ending event was taken; end_after_answer and end_after_rx the differences (0 when either is missing). */

#ifndef ESIM_WORLD_H
#define ESIM_WORLD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esim_scenario.h"
#include "kpnp/kpnp.h"
#include "kpnp_test_alloc.h"
#include "kpnp_test_random.h"
#include "sim_clock.h"
#include "sim_link.h"
#include "sim_trace.h"

#define ESIM_OK 0
#define ESIM_FAILED 1
#define ESIM_REPORT_BYTES 256u
#define ESIM_REQ_BYTES 600u
#define ESIM_DG_BYTES 65536u
/* The settled rule of the events oracle, and 5.6's five seconds. */
#define ESIM_SETTLE_US UINT64_C(4000000)
#define ESIM_HOLD_US UINT64_C(5000000)
/* A host that left events untaken comes back after this. */
#define ESIM_FRAME_US UINT64_C(10000)
/* The most datagrams an endpoint's poll gives a connection at one turn. */
#define ESIM_POLLS_MAX 4096u

typedef struct esim_result {
	uint64_t s_requests, s_answers, s_refusals, s_silent, s_p32, s_cids;
	uint64_t s_connected, s_closed, s_replaced, s_enter, s_command, s_userinfo, s_param, s_diag;
	uint64_t s_cause, s_reason, s_reason_off, s_close_diag, s_ok, s_discarded, s_not_mine;
	uint64_t s_version, s_ext, s_sum_ext, s_lost;
	uint64_t c_aout, c_connected, c_level, c_class, c_bound, c_ready, c_param, c_diag, c_closed;
	uint64_t c_cause, c_reason, c_close_diag, c_ext, c_ext_block, c_ext_base, c_datagrams, c_lost;
	uint64_t p_answers, p_prints, p_print_len, p_request_len, p_sent, p_replies, p_not_mine;
	uint64_t s_accounted, s_close_dgs, s_answer_at, s_rx_at, s_end_at, s_end_after_answer, s_end_after_rx;
	uint64_t c_answer_at, c_end_at, c_end_after_answer;
	uint64_t c_snap_at, c_gap_max; /* the client's latest SNAPSHOT event, and the longest time between two or from
	                                  the last to the end of the run */
	uint64_t s_s0_sent, s_s0_resent; /* the server's stream 0 bytes to the client, sent and sent again: its latest
	                                    statistics of the connection, or its summary once it ended */
	kpnp_conn_stats s_sum;
	kpnp_conn_stats c_sum;
} esim_result;

/* What each side's application has sent the other: the events oracle's account. */
typedef struct esim_sent {
	uint64_t levels;     /* kpnp_server_level calls that queued a level */
	uint64_t sparam;
	uint64_t enter;
	uint64_t console;
	uint64_t userinfo;
	uint64_t param;
	uint64_t last;       /* when the newest was sent */
} esim_sent;

/* A random port that counts its calls: the server's gives the scenario's identifiers first. */
typedef struct esim_random {
	kpnp_random port;
	kpnp_test_random inner;
	const uint32_t *script;
	uint32_t nscript;
	uint32_t at;
	uint64_t calls;
} esim_random;

typedef struct esim_peer {
	const esim_peer_cfg *cfg;
	uint32_t index;
	kpnp_addr addr;            /* where its datagrams come from now (a move changes the port) */
	sim_link link[2];
	esim_result res;
	esim_sent sent;
	/* the client and its engine */
	kpnp_client *c;
	esim_random rnd;
	kpnp_word word;
	uint8_t req[ESIM_REQ_BYTES];
	size_t req_n;
	bool asked;                /* its connect request was sent */
	bool answered;             /* an answer ended the waiting: KPNP, P32, ABANDON or STOP */
	bool live;                 /* KPNP accepted: the client polls */
	bool over;                 /* the attempt is over (KPNP_E_CLOSED from now on) */
	bool crashed;
	bool drained;              /* its last turn took every event */
	uint64_t take_at;          /* its host takes events no sooner */
	uint64_t retry_at;
	uint64_t ended_at;         /* the first end on either side: a close call or an ending event */
	kpnp_conn_stats c_pull;
	bool has_c_pull;
	uint32_t c_last_kind;      /* the client's last event and its code, for the ending diagnostic's place */
	uint32_t c_last_diag;
	bool c_got_close;          /* the client received a CLOSE */
	bool s_got_close;          /* the server received the peer's CLOSE */
	bool close_sent[2];        /* a CLOSE went that way ([0] c>s, [1] s>c), first at close_at */
	uint64_t close_at[2];
	/* the server's view: the peer's newest identifier */
	kpnp_conn_id cid;
	bool has_cid;
	bool srv_live;             /* from the answer until the ending event is taken, or a cancel */
	bool srv_got;              /* the server took a datagram of this connection */
	bool srv_connected;
	bool level_due;            /* auto level: kpnp_server_level waits for room */
	uint64_t srv_end_at;
	uint64_t srv_endings;      /* ending events of the newest identifier */
	uint16_t high_seq;
	bool has_high;
	kpnp_addr send_to;         /* where the server must send: the port of the newest datagram received */
	kpnp_conn_stats s_pull;
	bool has_s_pull;
	/* counts for the drop rules: [0] c>s, [1] s>c */
	uint64_t n_dg[2];
	uint64_t n_close[2];
	uint64_t n_connect;
	uint64_t n_answer;
	/* a protocol 32 peer */
	bool p32_known;            /* the server's engine answered it as a protocol 32 client */
	bool p32_on;               /* answered client_connect: it sends sequenced packets */
	uint32_t p32_seq;
	uint64_t p32_next;
} esim_peer;

/* An identifier that ended, for the reuse rule of 4.2 and 5.6. */
typedef struct esim_ended_id {
	uint32_t cid;
	uint64_t at;
} esim_ended_id;

typedef struct esim_packet {
	uint8_t *p;
	size_t n;
	uint32_t peer;             /* the sender (dir 0) or the receiver (dir 1) */
	uint32_t dir;
	kpnp_addr from;            /* dir 0: the address it was sent from */
} esim_packet;

struct esim_repl;
struct esim_lab;
struct esim_lab_wire;
struct esim_lab_cfg;

typedef struct esim_world {
	const esim_scenario *sc;
	struct esim_repl *repl;    /* the synthetic world (esim_repl.h); NULL without "world" */
	struct esim_lab *lab;      /* the lab mode's timing and figures (esim_lab.h); NULL: off */
	struct esim_lab_wire *wire; /* its datagram counts and capture */
	bool trace_off;            /* lab: the trace is neither written nor hashed */
	bool judge_off;            /* lab: the replication judge does not run, and no expect line names the world */
	bool plain_alloc;          /* lab: the endpoints get counting allocators, not the test adapter */
	bool due_only;             /* no poll of a connection the server's due list leaves out, the probe's included */
	uint32_t wake_every;       /* the server's wake and due answers are compared with a scan every this many of
	                              its polls, datagrams, events taken, closes and cancels (esim_wake_check); 0: never */
	uint64_t wake_calls;       /* those calls of the server, counted for it */
	sim_clock clock;
	sim_trace trace;
	kpnp_test_alloc *alloc;
	kpnp_server *s;
	esim_random srnd;
	kpnp_limits slim;
	kpnp_limits clim;
	kpnp_level_desc level;
	kpnp_ext_offer sext[ESIM_MAX_EXT];
	esim_peer peer[ESIM_MAX_PEERS];
	esim_packet *packets;
	size_t npackets, cap_packets;
	esim_ended_id *ended;
	size_t nended, cap_ended;
	uint64_t now;
	uint64_t levels_begun;
	uint64_t frame_at;         /* the host's next turn for events it left, when one is queued */
	bool s_drained;
	uint64_t s_take_at;
	uint32_t s_last_kind;      /* the server's last event and its code, for the ending diagnostic's place */
	uint32_t s_last_diag;
	kpnp_conn_id s_last_conn;
	uint64_t events;
	uint64_t datagrams;
	uint64_t breaches;
	uint64_t s_polled, s_polled_empty; /* the server's connections polled at a turn, and those that sent nothing */
	uint64_t c_polled, c_polled_empty; /* the clients polled, and those that sent nothing */
	char first[ESIM_REPORT_BYTES];
	uint8_t dg[ESIM_DG_BYTES];
} esim_world;

typedef struct esim_report {
	int status;
	char text[ESIM_REPORT_BYTES];
	char hash[ESIM_HASH_BYTES];
	uint8_t *trace;
	size_t trace_len;
	uint64_t events;
	uint64_t datagrams;
} esim_report;

/* Runs a scenario to its end: every oracle and expect line, and the hash of the trace (the caller compares it).
   due_only: the server's connections the due list leaves out are never polled, not even by the probe after a turn,
   so a hash equal to the scenario's shows that the list names every connection whose poll has work (5.5).
   wake_oracle: when not 0, every that many of the server's polls, datagrams, events taken, closes and cancels (the
   marks of its other calls wait for the next of these), its kpnp_server_wake and kpnp_server_due answers are
   compared with a scan of every connection (kpnp_test_wake_oracle.h), a difference a breach; the run is otherwise
   the same, so its hash is. */
void esim_execute(const esim_scenario *sc, bool due_only, uint32_t wake_oracle, esim_report *rep);

/* The same with the lab mode's switches and figures (esim_lab.h) when lab is not NULL: the trace, the judge and the
   allocators as it says, the calls timed and the datagrams counted. */
void esim_execute_lab(const esim_scenario *sc, const struct esim_lab_cfg *lab, esim_report *rep);

/* ---- shared by the files of the simulator ---- */

/* A poll, datagram, event taken, close or cancel of the server was made: every wake_every of them, the comparison
   of the server's wake and due answers with the scan, at the world's now. */
void esim_wake_check(esim_world *w);

/* A line of the trace after the time (printf style). */
void esim_line(esim_world *w, const char *fmt, ...);

/* Records a breach (printf style); the first is kept. */
void esim_breach(esim_world *w, const char *fmt, ...);

/* Sends bytes over the peer's link in direction dir (0 c>s, 1 s>c) at now; from is the sender's address for c>s. */
void esim_send(esim_world *w, esim_peer *p, uint32_t dir, const uint8_t *b, size_t n);

/* The peer whose address (with the port) is a, or NULL; a crashed peer is skipped. */
esim_peer *esim_peer_at(esim_world *w, const kpnp_addr *a);

/* The peer whose newest identifier is c: the one whose connection is live, else the one the server answered
   last (an identifier may come back to another peer five seconds after its connection ended), or NULL. */
esim_peer *esim_peer_of_cid(esim_world *w, kpnp_conn_id c);

/* An IPv4 address 10.0.0.host, port. */
kpnp_addr esim_addr(uint32_t host, uint32_t port);
bool esim_same_addr(const kpnp_addr *a, const kpnp_addr *b);

/* A connectionless packet: four bytes of all ones first. */
bool esim_connless(const uint8_t *b, size_t n);

/* A KPNP datagram that carries a CLOSE. */
bool esim_has_close(const uint8_t *b, size_t n);

/* Begins the server's next level (map m1, m2, ...) and declares its classes. */
kpnp_result esim_begin_level(esim_world *w);

/* ---- esim_server.c: the server's side ---- */

/* The server's engine sends the peer the current level (kpnp_server_level); a full buffer leaves it due. */
void esim_server_level(esim_world *w, esim_peer *p);

/* One event the server's engine took. */
void esim_server_event(esim_world *w, const kpnp_server_event *ev);

/* The most connections the server's due list can name: every slot of the largest scene. */
#define ESIM_DUE_MAX (4u * ESIM_MAX_PEERS)

/* The connections the server's due list names at now, into ids (ESIM_DUE_MAX entries); how many. A list the call
   refuses is a breach, and then none is named. timed: the call is timed in the due-list phase. */
size_t esim_server_due(esim_world *w, kpnp_conn_id *ids, bool timed);

/* Whether c is one of the n identifiers of ids. */
bool esim_listed(const kpnp_conn_id *ids, size_t n, kpnp_conn_id c);

/* The server's polls of the live connections its due list names, its events (as many as its host takes at a turn)
   and its pulls of the statistics: true when a poll gave a datagram or an event was taken. */
bool esim_server_polls(esim_world *w);
bool esim_server_events(esim_world *w);
void esim_server_pulls(esim_world *w);

/* A datagram from p reaches the server's engine, from the address from. */
void esim_arrive_server(esim_world *w, esim_peer *p, const kpnp_addr *from, const uint8_t *b, size_t n);

/* ---- esim_client.c: a client's side ---- */

/* One event the client's engine took. */
void esim_client_event(esim_world *w, esim_peer *p, const kpnp_client_event *ev);

/* The client's events (as many as its host takes at a turn) and polls: true when one was taken or a datagram
   given (count: the poll is a turn's, counted in c_polled; a probe's is not). A pull keeps the client's statistics
   for the summary oracle. */
bool esim_client_events(esim_world *w, esim_peer *p);
bool esim_client_polls(esim_world *w, esim_peer *p, bool count);
void esim_client_pull(esim_peer *p);

/* A connectionless packet (the server's answer) and a datagram reach the client's engine. */
void esim_client_answer(esim_world *w, esim_peer *p, const uint8_t *b, size_t n);
void esim_client_datagram(esim_world *w, esim_peer *p, const uint8_t *b, size_t n);

/* The connect request: the line of protocol 32 padded to the configured size, then the word before its line
   feed. */
void esim_client_request(esim_world *w, esim_peer *p);

/* ---- esim_step.c: the scenario's steps ---- */

/* The step's call, at its time. */
void esim_run_step(esim_world *w, const esim_step *s);

/* ---- esim_p32.c: connectionless packets and protocol 32 ---- */

/* The server's engine reads a connectionless packet from p (KPNP_NOT_MINE and FF FF FF FF): a connect request is
   answered with kpnp_server_connect; the answer is checked against 4.2 and 4.3. */
void esim_engine_connless(esim_world *w, esim_peer *p, const kpnp_addr *from, const uint8_t *b, size_t n);

/* The server's engine reads a sequenced packet that kpnp_server_datagram gave back (KPNP_NOT_MINE): a protocol 32
   client of its own is answered, any other is dropped. */
void esim_engine_p32(esim_world *w, esim_peer *p, const kpnp_addr *from, const uint8_t *b, size_t n);

/* A protocol 32 peer receives a packet from the server. */
void esim_p32_receive(esim_world *w, esim_peer *p, const uint8_t *b, size_t n);

/* A protocol 32 peer's request, and its sequenced packets when they are due at now. */
void esim_p32_connect(esim_world *w, esim_peer *p);
void esim_p32_turn(esim_world *w, esim_peer *p);

/* The next time a protocol 32 peer sends, or UINT64_MAX. */
uint64_t esim_p32_wake(const esim_peer *p);

/* ---- esim_oracle.c: the checks of an ending event and of the end of the run ---- */

/* The summary of an ending event: present, sound, and no less than the last pull (pull may be NULL). */
void esim_check_summary(esim_world *w, char side, const esim_peer *p, const kpnp_conn_summary *s,
	const kpnp_conn_stats *pull);

/* 4.2, 5.6: a new identifier is not zero and was not used by a connection that ended less than five seconds ago. */
void esim_check_new_cid(esim_world *w, kpnp_conn_id c);
void esim_note_ended_cid(esim_world *w, kpnp_conn_id c);

/* The client's extensions (4.7): each one it offered, a base of zero or a block of 32 from 64 up, no base twice. */
void esim_check_client_ext(esim_world *w, esim_peer *p, const kpnp_ev_hello *h);

/* The events oracle for every peer, at the end of the run. */
void esim_check_accounts(esim_world *w);

/* The expect lines: each that does not hold is a breach. */
void esim_check_expects(esim_world *w);

/* The client oracle at the end of the run: no client drew a random number. */
void esim_check_clients(esim_world *w);

#endif /* ESIM_WORLD_H */
