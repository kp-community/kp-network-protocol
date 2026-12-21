/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The simulator's trace: one LF line for each event, kept in memory and hashed as it is written. The hash is the
   SHA-256 of all the lines, by the library's own implementation; it is the same on every preset because the
   simulator uses integers only. */

#ifndef SIM_TRACE_H
#define SIM_TRACE_H

#include <stddef.h>
#include <stdint.h>

#include "base/kpnp_sha256.h"
#include "kpnp/diag.h"

typedef struct sim_trace {
	kpnp_sha256_ctx ctx;
	uint8_t *buf;
	size_t len, cap;
	uint64_t lines;
	int failed;   /* memory ran out: the trace is incomplete and the run must fail */
} sim_trace;

void sim_trace_init(sim_trace *t);
void sim_trace_free(sim_trace *t);

/* Adds one line (printf style, without the LF). */
void sim_trace_line(sim_trace *t, const char *fmt, ...);

/* Adds the line of a datagram sent by from ('c' or 's') at time at: sequence, acknowledgement fields, length and
   each message (S<stream> <offset>+<bytes> for STREAM, D<type>/<bytes> for any other). */
void sim_trace_datagram(sim_trace *t, uint64_t at, char from, const uint8_t *p, size_t n);

/* The summary of a side at the end of the run: the delivery statistics of the connection. */
void sim_trace_summary(sim_trace *t, char side, const kpnp_conn_stats *st);

/* Ends the hash: 64 lower-case hex digits and the terminating zero. Call once, after the last line. */
void sim_trace_hash(sim_trace *t, char out[KPNP_SHA256_HEX_SIZE]);

/* The first line at which two traces differ, as text for a report; 0 when they are the same. n is the line number
   from one. */
int sim_trace_first_diff(const uint8_t *a, size_t alen, const uint8_t *b, size_t blen, size_t *n);

#endif /* SIM_TRACE_H */
