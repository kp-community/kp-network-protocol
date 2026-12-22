/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The members of kpnp_conn_stats by name (sim_stat.h). */

#include "sim_stat.h"

#include <stddef.h>
#include <string.h>

#include "kpnp_test_stats.h"

#define STAT_ROW(name, is_time) {#name, offsetof(kpnp_conn_stats, name), (is_time)},

static const struct {
	const char *name;
	size_t offset;
	int is_time;
} STAT_FIELDS[] = {
	KPNP_TEST_STATS_FIELDS(STAT_ROW)
};

#define STAT_FIELD_COUNT ((uint32_t)KPNP_TEST_STAT_COUNT)

uint32_t sim_stat_count(void)
{
	return STAT_FIELD_COUNT;
}

uint32_t sim_stat_delivery_count(void)
{
	return KPNP_TEST_DELIVERY_STAT_COUNT;
}

const char *sim_stat_name(uint32_t index)
{
	return index < STAT_FIELD_COUNT ? STAT_FIELDS[index].name : "";
}

uint64_t sim_stat_value(const kpnp_conn_stats *st, uint32_t index)
{
	uint64_t v = 0u;

	if (st != NULL && index < STAT_FIELD_COUNT) {
		memcpy(&v, (const uint8_t *)st + STAT_FIELDS[index].offset, sizeof v);
	}
	return v;
}

int sim_stat_find(const char *name, uint32_t *out)
{
	uint32_t i;

	for (i = 0u; i < STAT_FIELD_COUNT; i++) {
		if (strcmp(name, STAT_FIELDS[i].name) == 0) {
			*out = i;
			return 1;
		}
	}
	return 0;
}

int sim_stat_is_time(uint32_t index)
{
	return index < STAT_FIELD_COUNT ? STAT_FIELDS[index].is_time : 0;
}
