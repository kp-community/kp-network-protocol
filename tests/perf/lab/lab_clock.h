/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The lab's clocks, pinning and processor load (lab_clock_win32.c on Windows, lab_clock_posix.c elsewhere): the
   one place that reads a monotonic clock, because the C library has none (timespec_get is wall time and may step
   back), and the one place that pins a process to a processor.

   Used by: the timed calls of the endpoint simulator (esim_lab.h), the micro benches and the lab's own test. Not
   part of the library; nothing under src/ includes it. */

#ifndef LAB_CLOCK_H
#define LAB_CLOCK_H

#include <stdbool.h>
#include <stdint.h>

/* Monotonic nanoseconds from an arbitrary origin. */
uint64_t lab_wall_ns(void);

/* The smallest non-zero step of lab_wall_ns, measured at the call (a few hundred reads: call it outside timed
   code); never 0. */
uint64_t lab_clock_grain_ns(void);

/* This thread's processor time in nanoseconds from an arbitrary origin. On Windows it is the thread's cycle count
   over the cycle rate, which the first call measures against lab_wall_ns (about 10 ms: call it once before
   timing); elsewhere the thread's processor-time clock. */
uint64_t lab_thread_ns(void);

/* This process to one logical processor, at the high priority class (never the realtime one); false when the
   processor does not exist or the system refuses. Where raising the priority needs a privilege (not on Windows),
   only the processor decides and the priority is raised when allowed. */
bool lab_pin_to_cpu(uint32_t cpu);

/* The load over ms milliseconds (the call takes that long; the tool lab_load.c runs it beside a case), in whole percent: of processor cpu, of processor
   sibling and of every processor together. false when ms is 0, a processor does not exist or the load cannot be
   read; the outputs are then untouched. */
bool lab_cpu_load(uint32_t cpu, uint32_t sibling, uint32_t ms, uint32_t *pct_cpu, uint32_t *pct_sibling,
	uint32_t *pct_machine);

#endif /* LAB_CLOCK_H */
