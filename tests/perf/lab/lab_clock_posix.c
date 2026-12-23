/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The lab's clocks, pinning and processor load on POSIX systems (lab_clock.h). */

#define _GNU_SOURCE

#include "lab_clock.h"

#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <time.h>

#define NS_PER_S UINT64_C(1000000000)
#define GRAIN_SAMPLES 64u
#define GRAIN_SPINS 20000000u
#define STAT_LINE 512u
#define STAT_CPUS_MAX 1024u
#define STAT_FIELDS 8u
#define NICE_HIGH (-10)

static uint64_t read_ns(clockid_t id)
{
	struct timespec ts;

	if (clock_gettime(id, &ts) != 0) {
		return 0u;
	}
	return (uint64_t)ts.tv_sec * NS_PER_S + (uint64_t)ts.tv_nsec;
}

uint64_t lab_wall_ns(void)
{
	return read_ns(CLOCK_MONOTONIC);
}

uint64_t lab_thread_ns(void)
{
	return read_ns(CLOCK_THREAD_CPUTIME_ID);
}

uint64_t lab_clock_grain_ns(void)
{
	uint64_t best = UINT64_MAX;
	uint32_t i;

	for (i = 0u; i < GRAIN_SAMPLES; i++) {
		uint64_t t0 = lab_wall_ns();
		uint64_t t1 = lab_wall_ns();
		uint32_t spins = 0u;

		while (t1 == t0 && spins++ < GRAIN_SPINS) {
			t1 = lab_wall_ns();
		}
		if (t1 > t0 && t1 - t0 < best) {
			best = t1 - t0;
		}
	}
	return best == UINT64_MAX ? 1u : best;
}

bool lab_pin_to_cpu(uint32_t cpu)
{
#ifdef __linux__
	cpu_set_t set;

	if (cpu >= CPU_SETSIZE) {
		return false;
	}
	CPU_ZERO(&set);
	CPU_SET(cpu, &set);
	if (sched_setaffinity(0, sizeof set, &set) != 0) {
		return false;
	}
	/* a higher priority is a privilege: asked for, and its refusal does not undo the pin */
	(void)setpriority(PRIO_PROCESS, 0, NICE_HIGH);
	return true;
#else
	(void)cpu;
	return false;
#endif
}

/* ---- the load, from /proc/stat ---- */

typedef struct cpu_times {
	uint64_t busy, total;
} cpu_times;

/* The lines "cpu" (index 0) and "cpu<n>" (index n + 1) of /proc/stat: how many were read, 0 when unreadable. */
static uint32_t read_stat(cpu_times *t, uint32_t cap)
{
	FILE *f = fopen("/proc/stat", "r");
	char line[STAT_LINE];
	uint32_t n = 0u;

	if (f == NULL) {
		return 0u;
	}
	while (n < cap && fgets(line, sizeof line, f) != NULL && strncmp(line, "cpu", 3u) == 0) {
		char *p = strchr(line, ' ');
		uint64_t v[STAT_FIELDS] = {0u};
		uint64_t total = 0u;
		uint32_t i;

		for (i = 0u; p != NULL && i < STAT_FIELDS; i++) {
			char *end;

			v[i] = strtoull(p, &end, 10);
			p = end == p ? NULL : end;
			total += v[i];
		}
		/* user nice system idle iowait irq softirq steal: idle and iowait are not busy */
		t[n].total = total;
		t[n].busy = total - v[3] - v[4];
		n++;
	}
	(void)fclose(f);
	return n;
}

static uint32_t pct_of(const cpu_times *a, const cpu_times *b)
{
	uint64_t total = b->total - a->total;

	if (total == 0u) {
		return 0u;
	}
	return (uint32_t)(((b->busy - a->busy) * 100u + total / 2u) / total);
}

bool lab_cpu_load(uint32_t cpu, uint32_t sibling, uint32_t ms, uint32_t *pct_cpu, uint32_t *pct_sibling,
	uint32_t *pct_machine)
{
	static cpu_times a[STAT_CPUS_MAX + 1u];
	static cpu_times b[STAT_CPUS_MAX + 1u];
	struct timespec ts;
	uint32_t na;
	uint32_t nb;

	if (ms == 0u) {
		return false;
	}
	na = read_stat(a, STAT_CPUS_MAX + 1u);
	ts.tv_sec = (time_t)(ms / 1000u);
	ts.tv_nsec = (long)(ms % 1000u) * 1000000L;
	(void)nanosleep(&ts, NULL);
	nb = read_stat(b, STAT_CPUS_MAX + 1u);
	if (na == 0u || na != nb || cpu + 1u >= na || sibling + 1u >= na) {
		return false;
	}
	*pct_cpu = pct_of(&a[cpu + 1u], &b[cpu + 1u]);
	*pct_sibling = pct_of(&a[sibling + 1u], &b[sibling + 1u]);
	*pct_machine = pct_of(&a[0], &b[0]);
	return true;
}
