/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The members of kpnp_conn_stats by name, for a scenario's expect lines and the trace's summary: all 36 in their
   order in the structure, the first 30 kept by delivery. */

#ifndef SIM_STAT_H
#define SIM_STAT_H

#include <stdint.h>

#include "kpnp/diag.h"

uint32_t sim_stat_count(void);
uint32_t sim_stat_delivery_count(void);

/* The member's name, or "" for an index past the end. */
const char *sim_stat_name(uint32_t index);

/* The member's value in st (0 when st is NULL or the index is past the end). */
uint64_t sim_stat_value(const kpnp_conn_stats *st, uint32_t index);

/* 1 and the index of the member called name, or 0. */
int sim_stat_find(const char *name, uint32_t *out);

/* 1 when the member holds a time (microseconds), 0 when it counts. */
int sim_stat_is_time(uint32_t index);

#endif /* SIM_STAT_H */
