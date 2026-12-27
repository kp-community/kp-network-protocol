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
                                          or a name (a cause, an answer kind); the name "world" takes a fact of
                                          the synthetic world (esim_repl.h lists them)
     hash: <64 hex digits>|pending

   The synthetic world (esim_repl.h), for replication:

     world: classic present <n> visible <n> seed <n> [<key> <value> ...]
                                          the server begins each level as a classic module does (the profile's
                                          tables and classes) and replicates a seeded world of that profile to
                                          every client, which binds the profile's classes. Keys: edicts (entity
                                          numbers, at most 1024), baselines (entities 1 to n are given a
                                          baseline at each level's begin), next_tick (time: the tick of every
                                          level after the first), events (sound EVENTs a client and a tick, at
                                          most), read (the first n clients are judged on their public read too),
                                          dump 1 (client 0's chain of the first level is written for the second
                                          codec), settle (time: the engines stop ticking this long before the
                                          end, so that what was sent can arrive), store (the server's
                                          tick_store_budget; 0, the default: the library's), fresh (1: the entity
                                          class's old_origin fields are declared fresh, 8.2, by the server and
                                          bound by the clients, and each snapshot is judged by this library's
                                          rule for them; 0, the default: none), afresh (1, with fresh 1: the
                                          server's engine marks a row afresh, kpnp_rows.afresh, where the entity's
                                          old origin differs from its row of the tick before or the number had no
                                          row of its class then, as an engine marks a beam, and the judge's rule
                                          is that the client shows the fresh values of the tick of the row it
                                          holds; 0, the default: none marked), count (full, the default: a tick
                                          gives the rows of every entity number; tight: the level states
                                          entity_capacity, the edicts, and a tick gives the rows up to the
                                          highest entity in use, plus one)
     clients <prefix> <n>: <key> <value> ...
                                          n kpnp_clients prefix0 to prefix<n-1>, on hosts from the given host up;
                                          the keys of a client line, and snap (the snapshot interval its HELLO
                                          states, in ticks of the first level, 1 to 10; 0, the default: none)
     bound: <n>                           the hold-back bound in snapshots (asserted on the largest streak)
     at <t> link <name>|all c>s|s>c loss <n>
                                          the loss of that direction of the peer's link (or of every peer's)
                                          from now on, per mille
     at <t> lateclass                     the server declares the entity class again under another number and
                                          name, and every fifth entity present takes it
     at <t> latetable                     the server declares a table after READY (7.5) and sets some of its
                                          entries

   A client line of a scenario with "world:" also takes history, max_parts, mtu, max_entities and rate: the limits
   its HELLO states (0: the simulator's; rate in bytes a second, the rate the server paces to, 5.5), and fps (frames a
   second of the client's engine, 0 or 4 to 1000: arrived datagrams, poll, one command, a full read of the newest
   snapshot, poll; 0, the default, keeps one command a tick and no read). Without "world:" fps and rate are
   refused.

   Lines that describe a measured scene (the lab, esim_lab.h; a play world is the world of kc_scene):

     world: play present <n> seed <n> [movers <pm>] [animated <pm>] [events <pm>] [churn <pm>] [moving <pm>]
                                      [speed <u>] [turn <deg>] [radius <u>] [crowd 1] [entries <n>] [entry_len <n>]
                                      [sounds <n>] [units <n>] [unreliable 1]
                                          a world whose entities mostly stand: movers, animated, events, churn and
                                          moving are per mille, speed units a second, turn the most degrees a moving
                                          player turns in a tick, radius what a client sees around its player (0: all),
                                          crowd 1 starts everything in one area, entries and entry_len the table
                                          entries set at each level's begin, unreliable 1 sends every sound EVENT
                                          unreliably (0, the default: each reliable or not by the seed); the keys of
                                          "world: classic" that apply
                                          (edicts, baselines, next_tick, read, dump, settle, store) are read too
     link: rate <bytes/s> queue <bytes>   a bottleneck and the bytes it holds (client lines, too, by their own link)
     link: loss <pm> bad_loss <pm> to_bad <pm> to_good <pm>
                                          bursts: the loss in the good and in the bad state, and the per mille chance
                                          a datagram changes the state each way */

#ifndef ESIM_SCENARIO_H
#define ESIM_SCENARIO_H

#include <stddef.h>
#include <stdint.h>

#include "kpnp_test_classic.h"
#include "sim_link.h"
#include "sim_text.h"

#define ESIM_MAX_PEERS 64u
#define ESIM_MAX_STEPS 96u
#define ESIM_MAX_DROPS 24u
#define ESIM_MAX_EXPECTS 96u
#define ESIM_MAX_EXT 4u
#define ESIM_MAX_CIDS 8u
#define ESIM_NAME_BYTES 64u
#define ESIM_WORD_BYTES 40u
#define ESIM_TEXT_BYTES 256u
#define ESIM_HASH_BYTES SIM_HASH_TEXT_BYTES
#define ESIM_FACT_BYTES 40u
/* An expect line on the world rather than a peer. */
#define ESIM_PEER_WORLD UINT32_MAX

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
	uint32_t history;          /* KPNP: the limits its HELLO states; 0: the simulator's */
	uint32_t max_parts;
	uint32_t mtu;
	uint32_t max_entities;
	uint32_t rate;             /* KPNP: the rate its HELLO states, bytes a second; 0: the simulator's */
	uint32_t fps;              /* KPNP: frames a second of its engine; 0: one command a tick and no read */
	uint32_t snap_ticks;       /* KPNP: the snapshot interval its HELLO states, in ticks of the first level; 0: none */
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
	ESIM_ST_FORGE = 12,
	ESIM_ST_LINK = 13,
	ESIM_ST_LATECLASS = 14,
	ESIM_ST_LATETABLE = 15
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
	uint64_t arg;               /* rate, reason, port, loss */
	uint32_t ext_rel;           /* close: arg counts from the base of the first extension with a block */
	uint32_t host;              /* forge: 0 for the peer's own */
	uint32_t port;              /* forge: 0 for the peer's own */
	uint32_t cid;               /* forge: the identifier when has_cid */
	uint32_t has_cid;
	uint32_t dir;               /* link: 0 c>s, 1 s>c */
	uint32_t all;               /* link: every peer's, not the peer's alone */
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

/* The synthetic world: on is 0 without a "world:" line. */
typedef struct esim_world_cfg {
	uint32_t on;
	uint32_t present;
	uint32_t visible;
	uint32_t edicts;
	uint32_t baselines;
	uint32_t events;            /* the most sound EVENTs a client a tick ("sounds"; "events" in a classic world) */
	uint32_t units;             /* the most temporary-entity units a client a tick, one an entity that fired; 0: none */
	uint32_t unreliable;        /* 1: every sound EVENT unreliable; 0, the default: reliable or not by the seed */
	uint32_t fresh;             /* 1: the entity class's old origin is fresh (8.2) and judged so; 0: not */
	uint32_t afresh;            /* 1 (with fresh 1): the server's engine marks a row afresh (kpnp_rows.afresh) where
	                               the entity's old origin differs from its row of the tick before, or the number had
	                               no row of that class then; 0: none marked */
	uint32_t tight;             /* 1: the level states entity_capacity and a tick gives the rows up to the highest
	                               entity in use, plus one; 0: every entity number's row */
	uint32_t read;
	uint32_t dump;
	uint32_t bound;
	uint64_t seed;
	uint64_t next_tick;
	uint64_t settle;
	uint64_t store;
	kc_scene scene;             /* the scene: kind stress for "world: classic", play for "world: play" */
} esim_world_cfg;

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
	esim_world_cfg world;
	char hash[ESIM_HASH_BYTES]; /* empty: none, or pending */
} esim_scenario;

/* Parses scenario text: 1, or 0 with "line N: ..." in err. */
int esim_scenario_parse(const char *text, esim_scenario *sc, char *err, size_t errsize);

/* Reads and parses a file. */
int esim_scenario_load(const char *path, esim_scenario *sc, char *err, size_t errsize);

/* ---- shared by the scenario readers (esim_scenario_repl.c) ---- */

/* A key of a client line and its value into p: 1, or 0 with err set. */
int esim_peer_key(esim_peer_cfg *p, const char *k, const char *v, char *err, size_t errsize);

/* A new KPNP client named name in sc, with the defaults of a client line (index its place): the client, or NULL
   with err set when sc has no room or the name is too long. */
esim_peer_cfg *esim_peer_add(esim_scenario *sc, const char *name, char *err, size_t errsize);

/* A line cut into words, and where its reader says what is wrong. */
typedef struct esim_words {
	char **w;
	int n;
	char *err;
	size_t errsize;
} esim_words;

/* The lines of the synthetic world (world:, clients, bound:): 1 when read, 0 with err set, -1 when the line is
   none of them. */
int esim_scenario_repl_line(esim_scenario *sc, const esim_words *lw);

/* The words of "at <t> link ..." after the action, from word 3 on: 1, or 0 with err set. */
int esim_scenario_repl_link(const esim_scenario *sc, esim_step *s, const esim_words *lw);

/* The value of a name an expect line may give (a KPNP_CAUSE_* or KPNP_AOUT_* name in lower case, or a
   KPNP_DIAG_* number's name without its prefix): 1 and the value, or 0. */
int esim_value_name(const char *w, uint64_t *out);

#endif /* ESIM_SCENARIO_H */
