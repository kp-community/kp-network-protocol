/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The lab's clocks, pinning and processor load on Windows (lab_clock.h). */

#include "lab_clock.h"

#include <stdlib.h>
#include <string.h>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#define NS_PER_S UINT64_C(1000000000)
#define GRAIN_SAMPLES 64u
#define GRAIN_SPINS 20000000u
#define CALIBRATE_NS UINT64_C(2000000)
#define CALIBRATE_SPINS 5u
#define PROCESSOR_PERFORMANCE_CLASS 8

/* ticks at rate hz as nanoseconds, without the overflow of ticks * 1e9 */
static uint64_t scale_ns(uint64_t ticks, uint64_t hz)
{
	if (NS_PER_S % hz == 0u) {
		return ticks * (NS_PER_S / hz); /* 10 MHz and the like: no division per read */
	}
	return (ticks / hz) * NS_PER_S + (ticks % hz) * NS_PER_S / hz;
}

uint64_t lab_wall_ns(void)
{
	static uint64_t hz;
	LARGE_INTEGER now;

	if (hz == 0u) {
		LARGE_INTEGER f;

		QueryPerformanceFrequency(&f);
		hz = (uint64_t)f.QuadPart;
	}
	QueryPerformanceCounter(&now);
	return scale_ns((uint64_t)now.QuadPart, hz);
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

static uint64_t thread_cycles(void)
{
	ULONG64 c = 0u;

	if (!QueryThreadCycleTime(GetCurrentThread(), &c)) {
		return 0u;
	}
	return (uint64_t)c;
}

/* The cycles a second of this thread: the largest of CALIBRATE_SPINS spins of CALIBRATE_NS (a switch away inside a
   spin gives a low rate), measured once. */
static uint64_t cycle_rate(void)
{
	static uint64_t rate;
	uint64_t best = 0u;

	uint32_t i;

	for (i = 0u; rate == 0u && i < CALIBRATE_SPINS; i++) {
		uint64_t w0 = lab_wall_ns();
		uint64_t c0 = thread_cycles();
		uint64_t w1;
		uint64_t c1;
		uint64_t r;

		do {
			w1 = lab_wall_ns();
		} while (w1 - w0 < CALIBRATE_NS);
		c1 = thread_cycles();
		r = (c1 - c0) * NS_PER_S / (w1 - w0); /* about 7e6 cycles times 1e9: well inside 64 bits */
		best = r > best ? r : best;
		rate = i + 1u == CALIBRATE_SPINS ? (best == 0u ? 1u : best) : 0u;
	}
	return rate;
}

uint64_t lab_thread_ns(void)
{
	return scale_ns(thread_cycles(), cycle_rate());
}

bool lab_pin_to_cpu(uint32_t cpu)
{
	if (cpu >= 8u * (uint32_t)sizeof(DWORD_PTR)) {
		return false;
	}
	if (!SetProcessAffinityMask(GetCurrentProcess(), (DWORD_PTR)1u << cpu)) {
		return false;
	}
	return SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS) != 0;
}

/* ---- the load ---- */

/* One processor's times since boot in 100 ns units: the layout of the system's processor performance class (the
   kernel time includes the idle time). */
typedef struct cpu_times {
	LONGLONG idle, kernel, user, dpc, interrupt;
	ULONG interrupts;
	ULONG pad;
} cpu_times;

/* The system's record and class are declared here, and the function is fetched at run time, rather than taken from
   <winternl.h>: that header's version of the record hides its fields on some SDKs and the function needs ntdll's
   import library, which the MinGW and MSVC builds would each have to find. */
typedef LONG(WINAPI *query_fn)(ULONG cls, PVOID buf, ULONG len, PULONG ret);

static query_fn find_query(void)
{
	HMODULE nt = GetModuleHandleA("ntdll.dll");
	FARPROC raw = nt != NULL ? GetProcAddress(nt, "NtQuerySystemInformation") : NULL;
	query_fn fn = NULL;

	if (raw != NULL) {
		memcpy(&fn, &raw, sizeof fn);
	}
	return fn;
}

static bool sample(query_fn q, cpu_times *t, uint32_t n)
{
	ULONG got = 0u;

	return q(PROCESSOR_PERFORMANCE_CLASS, t, (ULONG)(n * sizeof *t), &got) >= 0 && got == n * sizeof *t;
}

static uint32_t pct_of(const cpu_times *a, const cpu_times *b)
{
	uint64_t total = (uint64_t)(b->kernel - a->kernel) + (uint64_t)(b->user - a->user);
	uint64_t idle = (uint64_t)(b->idle - a->idle);

	if (total == 0u || idle > total) {
		return 0u;
	}
	return (uint32_t)(((total - idle) * 100u + total / 2u) / total);
}

static void add_times(cpu_times *sum, const cpu_times *t)
{
	sum->idle += t->idle;
	sum->kernel += t->kernel;
	sum->user += t->user;
}

bool lab_cpu_load(uint32_t cpu, uint32_t sibling, uint32_t ms, uint32_t *pct_cpu, uint32_t *pct_sibling,
	uint32_t *pct_machine)
{
	SYSTEM_INFO si;
	query_fn q = find_query();
	cpu_times *a;
	cpu_times *b;
	cpu_times sum_a;
	cpu_times sum_b;
	uint32_t n;
	uint32_t i;
	bool ok;

	GetSystemInfo(&si);
	n = si.dwNumberOfProcessors;
	if (q == NULL || ms == 0u || cpu >= n || sibling >= n) {
		return false;
	}
	a = calloc(n, sizeof *a);
	b = calloc(n, sizeof *b);
	ok = a != NULL && b != NULL && sample(q, a, n);
	if (ok) {
		Sleep(ms);
		ok = sample(q, b, n);
	}
	if (ok) {
		memset(&sum_a, 0, sizeof sum_a);
		memset(&sum_b, 0, sizeof sum_b);
		for (i = 0u; i < n; i++) {
			add_times(&sum_a, &a[i]);
			add_times(&sum_b, &b[i]);
		}
		*pct_cpu = pct_of(&a[cpu], &b[cpu]);
		*pct_sibling = pct_of(&a[sibling], &b[sibling]);
		*pct_machine = pct_of(&sum_a, &sum_b);
	}
	free(a);
	free(b);
	return ok;
}
