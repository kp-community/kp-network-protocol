/* SPDX-License-Identifier: GPL-2.0-or-later */
/* What every program of the lab that writes a kpnp-lab/1 file shares: the file's opening (the top object, "schema"
   and "run"), a timed phase of a tick (both clocks and the rule that flags an interrupted tick), its repeats taken
   tick by tick, and the parsing of a decimal option.
   Used by: the endpoint simulator's results file (esim_lab.c: the opening and the rule), the micro benches
   (snap_clock, client_clock: all of it) and the lab's own test. Not part of the library. */

#ifndef LAB_RUN_H
#define LAB_RUN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "lab_json.h"
#include "lab_stats.h"

#define LAB_REPEATS_MAX 32u /* the most repeats of one case a program keeps */

/* The members of "run" a program knows. */
typedef struct lab_run_info {
	uint64_t grain_ns;    /* lab_clock_grain_ns, measured outside timed code */
	uint64_t overhead_ns; /* the cost of one timed begin and end of the wall clock, measured on the program's own pair */
	uint32_t pin_cpu;     /* the processor the process is pinned to, UINT32_MAX when not pinned */
	uint32_t repeats;     /* the repeats each figure is taken over */
	uint32_t warmup;      /* the repeats run first and discarded */
	uint64_t phase_overhead_ns; /* the cost of one lab_phase_begin and lab_phase_end pair (both clocks), when has_phase */
	bool has_phase;       /* phase_overhead_ns is written, after clock_overhead_ns */
} lab_run_info;

/* Starts the file on f: lab_json_begin, the top object, "schema": "kpnp-lab/1" and "run" (side lib, pointer_bits,
   the clock's grain and overhead, "phase_overhead_ns" when has_phase, the processor and the high priority class when
   pinned, repeats, warmup). A caller sets every member of r (memset it first). The caller writes "cases" and ends
   the top object. */
void lab_json_file_begin(lab_json *j, FILE *f, const lab_run_info *r);

/* An interrupted tick: one whose wall time passed its thread time by more than 10 % and 50 us (a switch away; on
   Windows the thread's cycles include interrupts taken while it ran). */
bool lab_interrupted(uint64_t wall_ns, uint64_t thread_ns);

/* One timed part of a tick: its wall time in each tick in tick order, beside a flag of 1 for a tick that was
   interrupted, the calls it made, and the stamps of the bracket that is open. */
typedef struct lab_phase {
	lab_series wall;
	lab_series flag;
	uint64_t calls;
	uint64_t interrupted;
	uint64_t wall0;
	uint64_t thread0;
} lab_phase;

/* Room for ticks values, once (lab_series_reserve); false when memory is short. */
bool lab_phase_reserve(lab_phase *p, size_t ticks);
/* Forgets the ticks and counts, keeps the room (the next repeat). */
void lab_phase_clear(lab_phase *p);
void lab_phase_free(lab_phase *p);
/* The bracket of one tick: begin reads both clocks; end reads them again and adds the tick's wall time, its flag and
   calls. */
void lab_phase_begin(lab_phase *p);
void lab_phase_end(lab_phase *p, uint64_t calls);
/* The cost of one lab_phase_begin and lab_phase_end pair on a scratch phase, over many pairs, in ns. */
uint64_t lab_phase_overhead_ns(void);
/* The cost of one begin and end of the wall clock alone, over many pairs, in ns: the pair the simulator's lab brackets
   each timed call with, so that a bench's clock_overhead_ns reads as the simulator's. */
uint64_t lab_wall_overhead_ns(void);

/* A phase's repeats kept for the median across repeats tick by tick: repeat r's tick i at v[r * ticks + i]. */
typedef struct lab_repeats {
	uint64_t *v;
	uint8_t *flag;
	uint32_t repeats;
	uint32_t taken;
	size_t ticks;
	uint64_t calls;                         /* of the last repeat taken (equal on every repeat) */
	uint64_t median[LAB_REPEATS_MAX];       /* each repeat's median per tick */
	uint64_t p99[LAB_REPEATS_MAX];          /* and its 99th percentile */
	uint64_t interrupted[LAB_REPEATS_MAX];  /* and its interrupted ticks */
} lab_repeats;

/* Room for repeats (1 to LAB_REPEATS_MAX) of ticks values; false when memory is short or a count is out of range. */
bool lab_repeats_reserve(lab_repeats *r, uint32_t repeats, size_t ticks);
/* The next repeat from p (its ticks in order, up to the reserved count): false when every repeat is taken or p has
   another count of ticks. p's series are summarised afterwards, so its order is lost. */
bool lab_repeats_take(lab_repeats *r, lab_phase *p);
/* The summary over ticks of each tick's median across the repeats taken, the interrupted repeats of a tick left out
   unless all of it is interrupted (nearest rank, as lab_series_summary). */
bool lab_repeats_summary(const lab_repeats *r, lab_summary *out);
/* The median across the repeats taken of the ticks interrupted in either phase (b may be NULL; a and b have the same
   repeats and ticks), so that a tick counts once however many phases flag it. */
uint64_t lab_repeats_interrupted(const lab_repeats *a, const lab_repeats *b);
void lab_repeats_free(lab_repeats *r);

/* A phase as TIMED: "per_tick_ns" (lab_repeats_summary), "calls", "repeat_medians", "repeat_p99s", "spread" (the
   largest repeat median less the least). */
void lab_json_timed(lab_json *j, const char *name, const lab_repeats *r);

/* A decimal number of at most max; false for anything else (an empty text, a sign, a trailing character). */
bool lab_parse_u32(const char *text, uint32_t max, uint32_t *out);

#endif /* LAB_RUN_H */
