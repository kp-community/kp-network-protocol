/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The least round-trip sample of a recent window (8.3's hold, kpnp_cli_hold_room). Time is cut into windows of
   KPNP_RTTMIN_WINDOW_US from the first sample; the least is that of the samples of the current window and the window
   before it, so while samples keep coming a sample counts for 2 to 4 seconds after it was taken. A sample in the
   window after the current one rotates once; one two or more windows later forgets both and starts the windows at
   its own time. The least takes no time: when samples stop, the last least stands (no acknowledgement comes then,
   so no hold is decided by it). Level 2, in the acknowledgement window's component. */

#ifndef KPNP_RTTMIN_H
#define KPNP_RTTMIN_H

#include <stdbool.h>
#include <stdint.h>

#include "kpnp/types.h"

#define KPNP_RTTMIN_WINDOW_US UINT64_C(2000000)

typedef struct kpnp_rttmin {
	kpnp_time_us start; /* of the current window */
	kpnp_dur_us cur;    /* the least sample of the current window */
	kpnp_dur_us prev;   /* the least of the window before; meaningful when has_prev */
	bool has_cur;
	bool has_prev;
} kpnp_rttmin;

void kpnp_rttmin_add(kpnp_rttmin *m, kpnp_dur_us sample, kpnp_time_us now);
/* false before the first sample */
bool kpnp_rttmin_least(const kpnp_rttmin *m, kpnp_dur_us *least);

#endif /* KPNP_RTTMIN_H */
