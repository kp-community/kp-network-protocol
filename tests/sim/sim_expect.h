/* SPDX-License-Identifier: GPL-2.0-or-later */
/* What a scenario expects of a run: the predicates of its "expect" lines, and the results of a run they are
   judged against. Directions are written c>s (what the client sends and the server's application receives) and
   s>c. */

#ifndef SIM_EXPECT_H
#define SIM_EXPECT_H

#include <stddef.h>
#include <stdint.h>

#include "kpnp/diag.h"

typedef enum sim_end {
	SIM_END_OPEN,
	SIM_END_CLOSED,   /* the side closed */
	SIM_END_PEER,     /* the peer's CLOSE was received */
	SIM_END_ERROR,    /* the side found a protocol error */
	SIM_END_TIMEOUT   /* given up with no CLOSE */
} sim_end;

/* What one side's application saw. */
typedef struct sim_side_result {
	uint64_t stream_bytes[2];     /* framed bytes of the whole messages handed up from the peer's stream 0 and 1 */
	uint64_t stream_messages[2];
	uint64_t direct_handed;       /* direct messages handed up */
	uint64_t direct_queued;       /* direct messages this side queued */
	sim_end end;
	uint64_t reason;
	int has_reason;
	uint64_t ended_at;
	kpnp_conn_stats stats;
} sim_side_result;

typedef struct sim_results {
	sim_side_result side[2];
} sim_results;

typedef enum sim_op {
	SIM_OP_EQ,
	SIM_OP_GE,
	SIM_OP_LE,
	SIM_OP_GT,
	SIM_OP_LT
} sim_op;

typedef enum sim_expect_kind {
	SIM_X_DELIVERED, /* bytes of whole messages handed up on a stream */
	SIM_X_MESSAGES,  /* whole messages handed up on a stream */
	SIM_X_DIRECT,    /* direct messages handed up */
	SIM_X_ENDED,     /* how a side's connection ended */
	SIM_X_ENDED_AT,  /* when it ended */
	SIM_X_STAT       /* a member of a side's kpnp_conn_stats */
} sim_expect_kind;

typedef struct sim_expect {
	sim_expect_kind kind;
	uint32_t side;       /* the receiving side for delivered, messages and direct; else the side itself */
	uint32_t stream;
	uint32_t stat;       /* index into the stat field table when kind is SIM_X_STAT */
	int has_stat2;       /* 1 when adding a second stat counter */
	uint32_t stat2;      /* index into the stat field table for the second counter */
	sim_op op;
	uint64_t value;
	sim_end end;
	int has_reason;
	uint64_t reason;
} sim_expect;

/* Reads the words of an expect line after "expect": returns 1, or 0 with a message in err. */
int sim_expect_parse(char **w, int n, sim_expect *e, char *err, size_t errsize);

/* 1 when the predicate holds; else 0 with a sentence in msg. */
int sim_expect_check(const sim_expect *e, const sim_results *r, char *msg, size_t size);

/* A time or a count as scenario text gives it ("20ms", "3s", "1500", "20us"): 1 and the value in microseconds or
   units, or 0. */
int sim_parse_number(const char *s, int time_units, uint64_t *out);

/* Members of kpnp_conn_stats: all 36, and the first 30 kept by delivery. */
uint32_t sim_stat_count(void);
uint32_t sim_stat_delivery_count(void);
const char *sim_stat_name(uint32_t index);
uint64_t sim_stat_value(const kpnp_conn_stats *st, uint32_t index);

#endif /* SIM_EXPECT_H */
