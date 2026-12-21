/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The simulator's virtual link, one direction of it: what happens to a datagram put in at one end. A datagram
   larger than the link's mtu is dropped (the sender broke the peer's mtu); a lost one is gone (flat loss, or a
   two-state burst model); one that meets a full bottleneck queue is dropped at the tail; the rest arrive after a
   delay and a jitter, some late (reordered) and some twice. Integer only: the same seed gives the same fates on
   every compiler. */

#ifndef SIM_LINK_H
#define SIM_LINK_H

#include <stddef.h>
#include <stdint.h>

#include "kpnp_test_rand.h"

typedef struct sim_link_cfg {
	uint32_t loss_pm;       /* per mille lost (in the good state of the burst model) */
	uint32_t bad_loss_pm;   /* per mille lost in the bad state; used only when to_bad_pm is not zero */
	uint32_t to_bad_pm;     /* burst model: per mille chance per datagram of going from good to bad */
	uint32_t to_good_pm;    /* ... and from bad to good */
	uint64_t delay_us;      /* the least time a datagram takes */
	uint64_t jitter_us;     /* a uniform extra time of 0 to jitter_us */
	uint32_t reorder_pm;    /* per mille that arrive reorder_us late on top */
	uint64_t reorder_us;
	uint32_t dup_pm;        /* per mille that arrive twice */
	uint64_t rate;          /* bottleneck: bytes a second; 0 for none */
	uint64_t queue_bytes;   /* bottleneck: bytes it holds waiting; 0 for no limit */
	uint32_t mtu;           /* a larger datagram is dropped; 0 for no limit */
} sim_link_cfg;

typedef enum sim_fate {
	SIM_FATE_ARRIVES,
	SIM_FATE_LOST,
	SIM_FATE_QUEUE_DROP,
	SIM_FATE_MTU_DROP
} sim_fate;

/* What became of one datagram: when fate is SIM_FATE_ARRIVES, copies (1 or 2) arrive at at[0] and at[1]. */
typedef struct sim_link_out {
	sim_fate fate;
	size_t copies;
	uint64_t at[2];
	int reordered;
} sim_link_out;

typedef struct sim_link_counts {
	uint64_t sent, arrived, lost, dropped_queue, dropped_mtu, duplicated, reordered;
} sim_link_counts;

typedef struct sim_link {
	sim_link_cfg cfg;
	kpnp_test_rand rng;
	int bad;
	uint64_t free_at;   /* when the bottleneck has sent what it holds */
	sim_link_counts counts;
} sim_link;

void sim_link_init(sim_link *l, const sim_link_cfg *cfg, uint64_t seed);

/* A datagram of len bytes enters at now. */
void sim_link_send(sim_link *l, uint64_t now, size_t len, sim_link_out *out);

#endif /* SIM_LINK_H */
