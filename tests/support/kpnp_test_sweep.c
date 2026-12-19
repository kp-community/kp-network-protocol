/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "kpnp_test_sweep.h"

#include <inttypes.h>
#include <string.h>

#include "kpnp_test_random.h"

/* The port whose calls are failed. */
typedef enum swept_port {
	SWEEP_ALLOC,
	SWEEP_RANDOM
} swept_port;

/* The checks after one run that failed call n, or completed (failed_call 0). */
static void check_run(kpnp_test_sweep_result *out, const kpnp_test_sweep_case *sweep, const kpnp_test_alloc *scratch,
	size_t failed_call, kpnp_result r)
{
	char text[128];

	kpnp_test_alloc_describe(scratch, text, sizeof text);
	kpnp_test_check_that(&out->check, kpnp_test_alloc_clean(scratch), __FILE__, __LINE__,
		"failing call %" PRIu64 ": not clean (%s)", (uint64_t)failed_call, text);
	kpnp_test_check_that(&out->check, sweep->expect(sweep->ctx, failed_call, r), __FILE__, __LINE__,
		"failing call %" PRIu64 ": result %s not expected", (uint64_t)failed_call, kpnp_result_name(r));
}

/* One run with call n of the swept port failed; true when the run reached that call. */
static bool one_run(kpnp_test_alloc *scratch, const kpnp_test_sweep_case *sweep, swept_port port, size_t n,
	kpnp_test_sweep_result *out)
{
	kpnp_test_random rnd;
	kpnp_result r;
	size_t calls;
	bool injected;

	kpnp_test_alloc_init(scratch, port == SWEEP_ALLOC ? n : 0u, 0u);
	kpnp_test_random_init(&rnd, sweep->seed, port == SWEEP_RANDOM ? n : 0u);
	r = sweep->run(sweep->ctx, &scratch->port, &rnd.port);
	calls = port == SWEEP_ALLOC ? scratch->calls : rnd.calls;
	injected = calls >= n;
	out->runs++;
	if (injected) {
		out->injected++;
	} else {
		out->calls_to_finish = calls;
	}
	check_run(out, sweep, scratch, injected ? n : 0u, r);
	(void)kpnp_test_alloc_drain(scratch);
	return injected;
}

static void sweep_port(kpnp_test_alloc *scratch, const kpnp_test_sweep_case *sweep, swept_port port,
	kpnp_test_sweep_result *out)
{
	size_t n;

	memset(out, 0, sizeof *out);
	kpnp_test_check_init(&out->check);
	for (n = 1u; n <= sweep->limit; n++) {
		if (!one_run(scratch, sweep, port, n, out)) {
			return;
		}
	}
	kpnp_test_check_that(&out->check, false, __FILE__, __LINE__, "no run completed within %" PRIu64 " calls",
		(uint64_t)sweep->limit);
}

void kpnp_test_sweep_alloc(kpnp_test_alloc *scratch, const kpnp_test_sweep_case *sweep, kpnp_test_sweep_result *out)
{
	sweep_port(scratch, sweep, SWEEP_ALLOC, out);
}

void kpnp_test_sweep_random(kpnp_test_alloc *scratch, const kpnp_test_sweep_case *sweep, kpnp_test_sweep_result *out)
{
	sweep_port(scratch, sweep, SWEEP_RANDOM, out);
}
