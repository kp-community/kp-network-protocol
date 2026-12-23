/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Single list of kpnp_conn_stats members shared by tests/sim/sim_stat.c and tests/vectors/kpnp_dtestee.c. */

#ifndef KPNP_TEST_STATS_H
#define KPNP_TEST_STATS_H

#include <stddef.h>
#include <stdint.h>

#include "kpnp/diag.h"

#define KPNP_TEST_DELIVERY_STAT_COUNT 30u

/* X(member_name, is_time) in struct order: first 30 are kept by delivery, last 6 by the session. */
#define KPNP_TEST_STATS_FIELDS(X) \
	X(opened, 1) \
	X(age, 1) \
	X(datagrams_sent, 0) \
	X(datagrams_received, 0) \
	X(datagrams_discarded, 0) \
	X(bytes_sent, 0) \
	X(bytes_received, 0) \
	X(empty_sent, 0) \
	X(lost_by_count, 0) \
	X(lost_by_time, 0) \
	X(stream0_sent, 0) \
	X(stream0_resent, 0) \
	X(stream0_delivered, 0) \
	X(stream1_sent, 0) \
	X(stream1_resent, 0) \
	X(stream1_delivered, 0) \
	X(stream_held_max, 0) \
	X(reorder_max, 0) \
	X(rtt_latest, 1) \
	X(rtt_min, 1) \
	X(rtt_max, 1) \
	X(rtt_smoothed, 1) \
	X(rtt_sum, 1) \
	X(rtt_samples, 0) \
	X(peer_ack_delay_max, 1) \
	X(paced, 1) \
	X(window_stalled, 1) \
	X(direct_dropped, 0) \
	X(direct_to_stream, 0) \
	X(diagnostics, 0) \
	X(snaps_sent, 0) \
	X(snaps_dropped, 0) \
	X(snaps_received, 0) \
	X(snaps_incomplete, 0) \
	X(levels, 0) \
	X(level, 0)

#define KPNP_TEST_STATS_ONE(name, is_time) + 1u
#define KPNP_TEST_STAT_COUNT (0u KPNP_TEST_STATS_FIELDS(KPNP_TEST_STATS_ONE))

_Static_assert(8u + KPNP_TEST_STAT_COUNT * sizeof(uint64_t) == offsetof(kpnp_conn_stats, events_dropped),
	"KPNP_TEST_STATS_FIELDS lists every kpnp_conn_stats member up to level");
_Static_assert(offsetof(kpnp_conn_stats, events_dropped) + sizeof(uint64_t) == sizeof(kpnp_conn_stats),
	"events_dropped is the last kpnp_conn_stats member");
_Static_assert(offsetof(kpnp_conn_stats, snaps_sent) == 8u + KPNP_TEST_DELIVERY_STAT_COUNT * sizeof(uint64_t),
	"delivery stats precede snaps_sent in kpnp_conn_stats");

#endif /* KPNP_TEST_STATS_H */
