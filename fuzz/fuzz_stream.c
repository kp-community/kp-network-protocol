/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The fuzz target of the framing of a delivered stream run (6.1, 6.2, kpnp_frame_stream_next). The first byte of
   the input chooses max_message (the low nibble indexes g_limits); the rest is the run.

   The run is read message by message from the front. Each result is one of KPNP_OK, KPNP_E_SHORT, KPNP_E_MALFORMED
   and KPNP_E_LIMIT, with the outcome of a stream for it (kpnp_codec_outcome): wait for the first, a protocol error
   for the others. A message read whole has a body of at most max_message bytes and writes again (kpnp_frame_write)
   as the bytes it took (*used); every shorter prefix of those bytes is cut short, never another message. A run cut
   short has every shorter prefix cut short too: a stream that has not got the bytes yet is never told a different
   thing from the one that has. A failed read takes no bytes (*used is 0). The loop ends at the first message that
   is not whole.

   The same entry point is linked into the libFuzzer binary fuzz_stream (clang-fuzz) and into the smoke test every
   preset runs (fuzz_smoke_main.c). A broken rule aborts, which the fuzzer reports as a crash. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FUZZ_TARGET "fuzz_stream"
#include "fuzz_check.h"
#include "kpnp/codec.h"
#include "kpnp/codec/frame.h"

#define MAX_INPUT 4096u
#define LIMIT_COUNT 16u

/* max_message for each low nibble: the edges of one and two length bytes, and none. */
static const uint64_t g_limits[LIMIT_COUNT] = {
	0u, 1u, 2u, 3u, 4u, 7u, 8u, 15u, 16u, 31u, 127u, 128u, 255u, 300u, 4096u, UINT64_MAX,
};

static kpnp_result read_one(const uint8_t *run, size_t n, uint64_t max, kpnp_msg_view *m, size_t *used)
{
	static const uint8_t none[1] = { 0u };

	m->size = (uint32_t)sizeof *m;
	*used = 77u;
	return kpnp_frame_stream_next(kpnp_span_of(n == 0u ? none : run, n), max, m, used);
}

/* The prefixes of a message that was read whole, and of a run that was cut short, are cut short. */
static void check_prefixes(const uint8_t *run, size_t n, uint64_t max)
{
	size_t k;

	for (k = 0u; k < n; k++) {
		kpnp_msg_view m;
		size_t used;

		CHECK(read_one(run, k, max, &m, &used) == KPNP_E_SHORT && used == 0u);
	}
}

/* The outcome of a stream for each result. */
static kpnp_result stream_outcome(kpnp_result r)
{
	if (r == KPNP_OK) {
		return KPNP_OK;
	}
	return r == KPNP_E_SHORT ? KPNP_WAIT : KPNP_E_PROTOCOL;
}

/* A message read whole writes again as the bytes it took. */
static void check_whole(const uint8_t *run, const kpnp_msg_view *m, size_t used, uint64_t max)
{
	uint8_t again[MAX_INPUT + 32u];
	size_t wrote = 0u;

	CHECK(used >= 2u && m->pad == 0u && m->body.n <= max);
	CHECK(kpnp_frame_write(m->type, m->body, kpnp_mspan_of(again, sizeof again), &wrote) == KPNP_OK);
	CHECK(wrote == used && memcmp(again, run, used) == 0);
	check_prefixes(run, used, max);
}

/* Without a limit the same bytes read the same, except that a length past max_message is then a message (or cut
   short): the limit decides nothing else. */
static void check_unbounded(const uint8_t *run, size_t n, uint64_t max, kpnp_result limited)
{
	kpnp_msg_view m;
	size_t used;
	kpnp_result r = read_one(run, n, UINT64_MAX, &m, &used);

	if (limited == KPNP_E_LIMIT) {
		CHECK((r == KPNP_OK && m.body.n > max) || r == KPNP_E_SHORT);
	} else {
		CHECK(r == limited);
	}
}

/* Reads the message at the front of the run, checks it, and returns the bytes it took (0: the run ends here). */
static size_t check_message(const uint8_t *run, size_t n, uint64_t max)
{
	kpnp_msg_view m;
	size_t used;
	kpnp_result r = read_one(run, n, max, &m, &used);

	CHECK(r == KPNP_OK || r == KPNP_E_SHORT || r == KPNP_E_MALFORMED || r == KPNP_E_LIMIT);
	CHECK(kpnp_codec_outcome(r, KPNP_AT_STREAM) == stream_outcome(r));
	check_unbounded(run, n, max, r);
	if (r == KPNP_E_SHORT) {
		check_prefixes(run, n, max);
	}
	if (r != KPNP_OK) {
		CHECK(used == 0u);
		return 0u;
	}
	CHECK(used <= n);
	check_whole(run, &m, used, max);
	return used;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	uint64_t max;
	size_t at = 1u;
	size_t used = 1u;

	if (size == 0u || size > MAX_INPUT) {
		return 0;
	}
	max = g_limits[data[0] % LIMIT_COUNT];
	while (used != 0u && at < size) {
		used = check_message(data + at, size - at, max);
		at += used;
	}
	return 0;
}
