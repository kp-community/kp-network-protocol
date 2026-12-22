/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A scenario of the endpoint simulator: one real server, real clients and protocol 32 peers over virtual links.
   Text, one directive to a line; "#" begins a comment. Times are microseconds or a number with us, ms or s. A peer
   is named by a word of its own; a direction is c>s (the peer to the server) or s>c.

     scenario: <name>
     seed: <n>                            seeds the links and the server's random port
     server: <key> <value> ...            conns pending (counts), take (events taken at a turn, 0: all), frame
                                          (time: events are taken no sooner after the last taking), level
                                          open|closed, ext <name> (a name other than KP_DRAFT_HASHFETCH_1 needs a
                                          block), refusal <text to the end of the line>, cid <hex> (the random
                                          port gives these first). The server's engine sends each connection the
                                          current level when it connects.
     client <name>: <key> <value> ...     a kpnp_client: host port (its address 10.0.0.host:port), request (the
                                          size of its connect request without the word), retry (time: the engine
                                          repeats an unanswered request), take, frame, ext <name>. Its engine
                                          enters each level on its READY.
     p32 <name>: <key> <value> ...        a protocol 32 peer: host port qport, every (time between its sequenced
                                          packets once answered), packets (how many), line <request line to the
                                          end of the line, after FF FF FF FF>
     link: <key> <value> ...              the links of the peers declared after it: loss (per mille), delay
                                          jitter reorder_delay (time), reorder dup (per mille)
     drop <name> c>s|s>c seq <n>          the peer's n-th KPNP datagram that way (from 0)
     drop <name> c>s|s>c all              every KPNP datagram that way
     drop <name> c>s|s>c close <n>        the first n datagrams that carry a CLOSE
     drop <name> connect <n>              its n-th connect request (from 0)
     drop <name> answer <n>               the server's n-th connectionless answer to it
     at <t> connect <name>                the peer sends its connect request
     at <t> newlevel                      the server begins a new level and sends it to every connected peer
     at <t> console <name> <word>         kpnp_client_console
     at <t> userinfo <name> <word>        kpnp_client_userinfo
     at <t> param <name> rate <n>         kpnp_client_param
     at <t> sparam <name> rate <n>        kpnp_server_param
     at <t> close <name> reason <r>|ext+<k>   kpnp_client_close; ext+k: k above the base of its first extension
                                          with a block
     at <t> sclose <name> reason <r>      kpnp_server_close
     at <t> cancel <name>                 kpnp_server_cancel
     at <t> move <name> port <p>          the peer's address translator gives it another port
     at <t> crash <name>                  the peer's process is gone: the client is destroyed, nothing more is sent
     at <t> forge <name> [cid <hex>] [host <h>] [port <p>] expect discarded|not_mine
                                          a datagram with the peer's newest identifier (or the one given), from
                                          its address (or the one given), and the result kpnp_server_datagram
                                          must give
     run until <t>
     expect <name> <fact> =|>=|<=|>|< <value>
                                          a fact of the peer (esim_world.h lists them); the value a number, a time
                                          or a name (a cause, an answer kind)
     hash: <64 hex digits>|pending */

#ifndef ESIM_SCENARIO_H
#define ESIM_SCENARIO_H

#include <stddef.h>
#include <stdint.h>

#include "sim_link.h"
#include "sim_text.h"

#define ESIM_MAX_PEERS 8u
#define ESIM_MAX_STEPS 48u
#define ESIM_MAX_DROPS 24u
#define ESIM_MAX_EXPECTS 64u
#define ESIM_MAX_EXT 4u
#define ESIM_MAX_CIDS 8u
#define ESIM_NAME_BYTES 64u
#define ESIM_WORD_BYTES 40u
#define ESIM_TEXT_BYTES 256u
#define ESIM_HASH_BYTES SIM_HASH_TEXT_BYTES
#define ESIM_FACT_BYTES 40u

typedef enum esim_peer_kind {
	ESIM_PEER_KPNP,
	ESIM_PEER_P32
} esim_peer_kind;

typedef struct esim_ext_list {
	char name[ESIM_MAX_EXT][ESIM_WORD_BYTES];
	uint32_t n;
} esim_ext_list;

typedef struct esim_server_cfg {
	uint32_t conns;
	uint32_t pending;
	uint32_t take;
	uint64_t frame;
	uint32_t open;
	esim_ext_list ext;
	char refusal[ESIM_TEXT_BYTES];
	uint32_t cid[ESIM_MAX_CIDS];
	uint32_t ncid;
} esim_server_cfg;

typedef struct esim_peer_cfg {
	char name[ESIM_WORD_BYTES];
	esim_peer_kind kind;
	uint32_t host;
	uint32_t port;
	uint32_t qport;
	uint32_t request;          /* KPNP: the connect request's size without the word */
	uint32_t take;             /* KPNP: events taken at a turn, 0: all */
	uint64_t frame;            /* KPNP: events are taken no sooner than this after the last taking */
	uint64_t retry;            /* the engine repeats an unanswered request after this; 0: never */
	uint64_t every;            /* P32: between its sequenced packets */
	uint32_t packets;          /* P32: how many it sends once answered */
	esim_ext_list ext;
	char line[ESIM_TEXT_BYTES]; /* P32: the request line after FF FF FF FF (a line feed is added) */
	sim_link_cfg link[2];      /* [0] c>s, [1] s>c */
} esim_peer_cfg;

/* The trace shows a step by its number, so a number keeps its meaning (1 is no longer used). */
typedef enum esim_step_kind {
	ESIM_ST_CONNECT = 0,
	ESIM_ST_NEWLEVEL = 2,
	ESIM_ST_CONSOLE = 3,
	ESIM_ST_USERINFO = 4,
	ESIM_ST_PARAM = 5,
	ESIM_ST_SPARAM = 6,
	ESIM_ST_CLOSE = 7,
	ESIM_ST_SCLOSE = 8,
	ESIM_ST_CANCEL = 9,
	ESIM_ST_MOVE = 10,
	ESIM_ST_CRASH = 11,
	ESIM_ST_FORGE = 12
} esim_step_kind;

/* What kpnp_server_datagram gives a forged datagram. */
typedef enum esim_forge_want {
	ESIM_FORGE_DISCARDED,
	ESIM_FORGE_NOT_MINE
} esim_forge_want;

typedef struct esim_step {
	uint64_t at;
	esim_step_kind kind;
	uint32_t peer;
	uint64_t arg;               /* rate, reason, port */
	uint32_t ext_rel;           /* close: arg counts from the base of the first extension with a block */
	uint32_t host;              /* forge: 0 for the peer's own */
	uint32_t port;              /* forge: 0 for the peer's own */
	uint32_t cid;               /* forge: the identifier when has_cid */
	uint32_t has_cid;
	esim_forge_want want;
	char text[ESIM_WORD_BYTES];
} esim_step;

typedef enum esim_drop_kind {
	ESIM_DROP_SEQ,
	ESIM_DROP_ALL,
	ESIM_DROP_CLOSE,
	ESIM_DROP_CONNECT,
	ESIM_DROP_ANSWER
} esim_drop_kind;

typedef struct esim_drop {
	esim_drop_kind kind;
	uint32_t peer;
	uint32_t dir;               /* 0 c>s, 1 s>c */
	uint64_t n;
} esim_drop;

typedef struct esim_expect {
	uint32_t peer;
	char fact[ESIM_FACT_BYTES];
	sim_op op;
	uint64_t value;
} esim_expect;

typedef struct esim_scenario {
	char name[ESIM_NAME_BYTES];
	uint64_t seed;
	esim_server_cfg server;
	sim_link_cfg link;          /* the default of every direction */
	esim_peer_cfg peer[ESIM_MAX_PEERS];
	uint32_t npeers;
	esim_step step[ESIM_MAX_STEPS];
	uint32_t nsteps;
	esim_drop drop[ESIM_MAX_DROPS];
	uint32_t ndrops;
	esim_expect expect[ESIM_MAX_EXPECTS];
	uint32_t nexpects;
	uint64_t run_until;
	char hash[ESIM_HASH_BYTES]; /* empty: none, or pending */
} esim_scenario;

/* Parses scenario text: 1, or 0 with "line N: ..." in err. */
int esim_scenario_parse(const char *text, esim_scenario *sc, char *err, size_t errsize);

/* Reads and parses a file. */
int esim_scenario_load(const char *path, esim_scenario *sc, char *err, size_t errsize);

/* The value of a name an expect line may give (a KPNP_CAUSE_* or KPNP_AOUT_* name in lower case, or a
   KPNP_DIAG_* number's name without its prefix): 1 and the value, or 0. */
int esim_value_name(const char *w, uint64_t *out);

#endif /* ESIM_SCENARIO_H */
