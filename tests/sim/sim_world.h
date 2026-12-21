/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The simulated world of one run: two delivery objects joined by two virtual links on one virtual clock, the
   applications on each side, the oracles and the trace. kpnp_sim.c drives it. */

#ifndef SIM_WORLD_H
#define SIM_WORLD_H

#include <stddef.h>
#include <stdint.h>

#include "conn/kpnp_delivery.h"
#include "kpnp/arena.h"
#include "sim_clock.h"
#include "sim_expect.h"
#include "sim_link.h"
#include "sim_oracle.h"
#include "sim_scenario.h"
#include "sim_trace.h"

#define SIM_OK 0
#define SIM_FAILED 1
#define SIM_SKIPPED 77   /* what the delivery object is not yet able to run */
#define SIM_TEXT_BYTES 256u

typedef struct sim_packet {
	uint8_t *p;
	size_t n;
	uint32_t next_free;
} sim_packet;

typedef struct sim_side {
	kpnp_arena arena;
	uint8_t *block;
	kpnp_delivery *d;
	kpnp_delivery_limits limits;   /* what this side declares in its HELLO */
	uint64_t poll_at;              /* the time of the poll event in the queue; UINT64_MAX for none */
	uint64_t idle_at;              /* the time of the last empty poll, and how many came at that time */
	uint32_t idle_polls;
	int ended;
} sim_side;

typedef struct sim_world {
	const sim_scenario *sc;
	sim_clock clock;
	sim_link link[2];
	sim_oracle *oracle;
	sim_trace trace;
	sim_side side[2];
	sim_results results;
	sim_packet *packets;
	size_t npackets, cap_packets;
	uint32_t free_head;
	uint64_t app_k[SIM_MAX_APPS];   /* the messages each application script has queued */
	uint64_t close_dropped[2];      /* CLOSE datagrams dropped per direction */
	uint64_t events;
	uint64_t datagrams;
	int status;                     /* SIM_OK until a failure or a skip */
	char text[SIM_TEXT_BYTES];      /* why */
} sim_world;

/* What a run leaves behind. The trace is the caller's to free. */
typedef struct sim_report {
	int status;
	char text[SIM_TEXT_BYTES];
	char hash[SIM_HASH_BYTES];
	uint8_t *trace;
	size_t trace_len;
	uint64_t events;
	uint64_t datagrams;
	size_t advisories;                  /* SHOULDs a side did not keep: noted, never a failure */
	char advisory[SIM_TEXT_BYTES];      /* the first of them */
} sim_report;

/* Runs a scenario to its end: the hash of its trace, and every check but the scenario's own hash line. */
void sim_execute(const sim_scenario *sc, sim_report *rep);

#endif /* SIM_WORLD_H */
