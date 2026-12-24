/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The snapshot events a frame client of the endpoint simulator has taken and not yet read, oldest first: the number
   each named and the entities it gave. The client's next frame reads each one once, as an engine reads at its
   event (esim_repl.c). Not part of the library. */

#ifndef ESIM_RQUEUE_H
#define ESIM_RQUEUE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "kpnp/kpnp.h"

#define ESIM_REPL_QUEUE 32u /* the snapshot events a client's frame has yet to read (its history, at most this) */

typedef struct esim_rqueue {
	kpnp_snap_num num[ESIM_REPL_QUEUE];
	size_t ents[ESIM_REPL_QUEUE];
	uint32_t head;
	uint32_t count;
} esim_rqueue;

/* Adds snapshot n, whose event gave ents entities, after the others. false, and nothing added, when as many as room
   wait already (room above ESIM_REPL_QUEUE is taken as ESIM_REPL_QUEUE). */
bool esim_rqueue_put(esim_rqueue *q, uint32_t room, kpnp_snap_num n, size_t ents);

/* Takes the oldest out into *n and *ents: false when none waits. */
bool esim_rqueue_take(esim_rqueue *q, kpnp_snap_num *n, size_t *ents);

#endif /* ESIM_RQUEUE_H */
