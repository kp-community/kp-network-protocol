/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A scenario file: what the simulator runs. Text, one directive to a line, "#" begins a comment. Times are
   microseconds, or a number with the unit us, ms or s ("20ms"). Sides are c (client) and s (server); a direction is
   c>s or s>c.

     scenario: <name>                      the name (also the test's)
     seed: <n>                             seeds the two links
     long: yes                             a long run: registered only where KPNP_SIM_LONG is on
     link c>s: <key> <value> ...           one direction of the link: loss bad_loss to_bad to_good (per mille),
                                           delay jitter reorder_delay (time), reorder dup (per mille), rate (bytes a
                                           second), queue (bytes), mtu (bytes)
     link s>c: ...
     client: <key> <value> ...             a side's own limits and policy: mtu rate window max_message (bytes),
                                           ack_delay (milliseconds), history send_queue send_queue1 direct_queue,
                                           keepalive idle close_gap (time), ignore_rate (0 or 1)
     server: ...
     hello at <t>|never                    when each side applies the peer's HELLO limits (default 0)
     rate <side> <n> at <t>                the side announces a new rate (a PARAM); the peer applies it
     send <side> stream <id> <n> bytes every <t> until <t>
                                           a message of n bytes every t on a stream, from time 0 up to (not at) until
     direct <side> <n> bytes every <t> expires <t> [until <t>]
                                           a snapshot of n bytes every t, each dropped if unsent after the expires
                                           time, up to until (default: the end of the run)
     close <side> at <t> reason <r>        the side closes
     drop <c>s|s>c> seq <n>                drop the n-th sent datagram (0-based)
     drop <c>s|s>c> after <t>              drop all sent datagrams at t or later
     drop <c>s|s>c> close <n>              drop the first n datagrams carrying a CLOSE message
     corrupt <c>s|s>c> seq <n>             append a truncated PAD to the n-th sent datagram in flight
     run until <t>                         where the run stops
     expect <predicate>                    see sim_expect.h: delivered, messages, direct, ended, ended-at, stats.*
     hash: <64 hex digits>|pending         the trace hash; "pending" runs, prints it and fails

   Every side first queues a HELLO on stream 0 (type 9, the body 01 01 01), so that a stream begins as 4.5 says. */

#ifndef SIM_SCENARIO_H
#define SIM_SCENARIO_H

#include <stddef.h>
#include <stdint.h>

#include "sim_expect.h"
#include "sim_link.h"

#define SIM_MAX_APPS 16u
#define SIM_MAX_STEPS 32u
#define SIM_MAX_FAULTS 16u
#define SIM_MAX_EXPECTS 48u
#define SIM_NAME_BYTES 64u
#define SIM_HASH_BYTES SIM_HASH_TEXT_BYTES
#define SIM_MAX_MTU 4096u

typedef struct sim_side_cfg {
	uint32_t mtu;
	uint64_t rate;
	uint64_t window;
	uint64_t max_message;
	uint64_t ack_delay_ms;
	uint64_t history;
	uint64_t send_queue0;
	uint64_t send_queue1;
	uint64_t direct_queue;
	uint64_t keepalive_us;
	uint64_t idle_us;
	uint64_t close_gap_us;
	uint32_t ignore_rate;
} sim_side_cfg;

typedef enum sim_app_kind {
	SIM_APP_STREAM,
	SIM_APP_DIRECT
} sim_app_kind;

typedef struct sim_app {
	sim_app_kind kind;
	uint32_t side;
	uint32_t stream;
	uint32_t bytes;
	uint64_t every;
	uint64_t until;
	uint64_t expires;
} sim_app;

typedef enum sim_step_kind {
	SIM_STEP_RATE,
	SIM_STEP_CLOSE
} sim_step_kind;

typedef enum sim_fault_kind {
	SIM_FAULT_DROP_SEQ,
	SIM_FAULT_DROP_AFTER,
	SIM_FAULT_DROP_CLOSE,
	SIM_FAULT_CORRUPT_SEQ
} sim_fault_kind;

typedef struct sim_fault {
	sim_fault_kind kind;
	uint32_t dir;
	uint64_t arg;
} sim_fault;

typedef struct sim_step {
	sim_step_kind kind;
	uint32_t side;
	uint64_t at;
	uint64_t rate;
	uint64_t reason;
} sim_step;

typedef struct sim_scenario {
	char name[SIM_NAME_BYTES];
	uint64_t seed;
	int long_run;
	sim_link_cfg link[2];   /* [0] client to server, [1] server to client */
	sim_side_cfg side[2];
	int hello_never;
	uint64_t hello_at;
	sim_app apps[SIM_MAX_APPS];
	size_t napps;
	sim_step steps[SIM_MAX_STEPS];
	size_t nsteps;
	sim_fault faults[SIM_MAX_FAULTS];
	size_t nfaults;
	sim_expect expects[SIM_MAX_EXPECTS];
	size_t nexpects;
	uint64_t run_until;
	char hash[SIM_HASH_BYTES];   /* empty when the file has no hash line or says pending */
} sim_scenario;

/* Parses scenario text (modified in place is avoided: a copy is made). 1, or 0 with "line N: ..." in err. */
int sim_scenario_parse(const char *text, sim_scenario *sc, char *err, size_t errsize);

/* Reads and parses a file. */
int sim_scenario_load(const char *path, sim_scenario *sc, char *err, size_t errsize);

#endif /* SIM_SCENARIO_H */
