/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The snapshot events a frame client waits to read (esim_rqueue.h): a ring of ESIM_REPL_QUEUE entries. */

#include "esim_rqueue.h"

bool esim_rqueue_put(esim_rqueue *q, uint32_t room, kpnp_snap_num n, size_t ents)
{
	uint32_t at;

	if (q->count >= (room < ESIM_REPL_QUEUE ? room : ESIM_REPL_QUEUE)) {
		return false;
	}
	at = (q->head + q->count) % ESIM_REPL_QUEUE;
	q->num[at] = n;
	q->ents[at] = ents;
	q->count++;
	return true;
}

bool esim_rqueue_take(esim_rqueue *q, kpnp_snap_num *n, size_t *ents)
{
	if (q->count == 0u) {
		return false;
	}
	*n = q->num[q->head];
	*ents = q->ents[q->head];
	q->head = (q->head + 1u) % ESIM_REPL_QUEUE;
	q->count--;
	return true;
}
