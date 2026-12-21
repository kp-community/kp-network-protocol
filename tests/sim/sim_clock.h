/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The simulator's virtual clock: a queue of events ordered by time, and for equal times by the order in which they
   were pushed. Nothing sleeps and nothing reads a real clock: now is the time of the event last popped. */

#ifndef SIM_CLOCK_H
#define SIM_CLOCK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum sim_event_kind {
	SIM_EV_SCRIPT, /* arg: the index of a scripted step */
	SIM_EV_APP,    /* arg: the index of an application script */
	SIM_EV_POLL,   /* side: the side to poll */
	SIM_EV_ARRIVE  /* side: the receiving side; arg: the packet in flight */
} sim_event_kind;

typedef struct sim_event {
	uint64_t at;
	uint64_t order;
	sim_event_kind kind;
	uint32_t side;
	uint32_t arg;
} sim_event;

typedef struct sim_clock {
	sim_event *heap;
	size_t count;
	size_t cap;
	uint64_t order;
	uint64_t now;
} sim_clock;

void sim_clock_init(sim_clock *c);
void sim_clock_free(sim_clock *c);

/* Queues an event at time at (never before now: an earlier time becomes now). False when memory is out. */
bool sim_clock_push(sim_clock *c, uint64_t at, sim_event_kind kind, uint32_t side, uint32_t arg);

/* The time of the next event, or false when none is queued. */
bool sim_clock_peek(const sim_clock *c, uint64_t *at);

/* Takes the next event and moves now to its time. False when none is queued. */
bool sim_clock_pop(sim_clock *c, sim_event *out);

#endif /* SIM_CLOCK_H */
