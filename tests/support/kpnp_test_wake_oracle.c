/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The scan and the comparison of kpnp_test_wake_oracle.h. */

#include "kpnp_test_wake_oracle.h"

#include <stdarg.h>
#include <stdio.h>

#include "base/kpnp_arith.h"
#include "endpoint/kpnp_server_impl.h"

void kto_scan(const kpnp_server *s, kpnp_time_us now, kto_answer *out)
{
	size_t i;

	out->wake = kpnp_time_never();
	out->n = 0u;
	for (i = 0u; i < s->n_slots; i++) {
		const kpnp_srv_slot *x = &s->slot[i];
		kpnp_time_us t;

		if (x->state != KPNP_SLOT_PENDING && x->state != KPNP_SLOT_ACTIVE) {
			continue;
		}
		t = kpnp_srv_slot_wake(s, x);
		if (kpnp_time_lt(t, out->wake)) {
			out->wake = t;
		}
		if (t.v == KPNP_TIME_NEVER || kpnp_time_lt(now, t)) {
			continue;
		}
		if (out->n < KTO_IDS) {
			out->ids[out->n] = x->cid;
		}
		out->n++;
	}
}

/* Where the first difference is told. */
typedef struct why_text {
	char *p;
	size_t n;
} why_text;

static bool differ(const why_text *why, const char *fmt, ...)
{
	va_list ap;

	if (why->p != NULL && why->n > 0u) {
		va_start(ap, fmt);
		(void)vsnprintf(why->p, why->n, fmt, ap);
		va_end(ap);
	}
	return false;
}

/* A connection identifier no slot has: the places of a due list past its capacity must keep it. */
#define UNTOUCHED UINT32_C(0xDEADBEEF)

/* The due list at now with capacity cap, against the scan a. */
static bool same_due(const kpnp_server *s, kpnp_time_us now, const kto_answer *a, size_t cap, const why_text *why)
{
	kpnp_conn_id ids[KTO_IDS];
	size_t n = SIZE_MAX;
	size_t keep = a->n < cap ? a->n : cap;
	kpnp_result r;
	size_t i;

	for (i = 0u; i < KTO_IDS; i++) {
		ids[i].v = UNTOUCHED;
	}
	r = kpnp_server_due(s, now, cap > 0u ? ids : NULL, cap, &n);
	if (r != (a->n > cap ? KPNP_E_BUFFER : KPNP_OK)) {
		return differ(why, "due at %llu cap %llu: result %d, scan counts %llu", (unsigned long long)now.v,
			(unsigned long long)cap, (int)r, (unsigned long long)a->n);
	}
	if (n != a->n) {
		return differ(why, "due at %llu cap %llu: count %llu, scan counts %llu", (unsigned long long)now.v,
			(unsigned long long)cap, (unsigned long long)n, (unsigned long long)a->n);
	}
	for (i = 0u; i < KTO_IDS; i++) {
		bool same = i < keep ? kpnp_conn_id_eq(ids[i], a->ids[i]) : ids[i].v == UNTOUCHED;

		if (!same) {
			return differ(why, "due at %llu cap %llu: place %llu is %llu, scan has %llu", (unsigned long long)now.v,
				(unsigned long long)cap, (unsigned long long)i, (unsigned long long)ids[i].v,
				(unsigned long long)(i < keep ? a->ids[i].v : UNTOUCHED));
		}
	}
	return true;
}

/* The due list at now with each of the capacities. */
static bool same_at(const kpnp_server *s, kpnp_time_us now, const why_text *why)
{
	kto_answer a;
	size_t full;
	size_t caps[4];
	size_t i;

	kto_scan(s, now, &a);
	full = a.n < KTO_IDS ? a.n : KTO_IDS;
	caps[0] = full;
	caps[1] = 0u;
	caps[2] = 1u;
	caps[3] = full > 0u ? full - 1u : 0u;
	for (i = 0u; i < 4u; i++) {
		if (!same_due(s, now, &a, caps[i], why)) {
			return false;
		}
	}
	return true;
}

bool kto_compare(const kpnp_server *s, kpnp_time_us now, char *why, size_t why_n)
{
	kto_answer a;
	kpnp_time_us got = kpnp_server_wake(s);
	kpnp_time_us at[4];
	why_text text;
	size_t i;

	text.p = why;
	text.n = why_n;
	kto_scan(s, now, &a);
	if (got.v != a.wake.v) {
		return differ(&text, "wake %llu, scan has %llu", (unsigned long long)got.v, (unsigned long long)a.wake.v);
	}
	at[0] = now;
	at[1] = a.wake;
	at[2] = kpnp_time_of(a.wake.v > 0u ? a.wake.v - 1u : 0u);
	at[3] = kpnp_time_never();
	for (i = 0u; i < 4u; i++) {
		if (!kpnp_time_lt(at[i], s->now) && !same_at(s, at[i], &text)) {
			return false;
		}
	}
	return true;
}

bool kto_check(const kpnp_server *s, kpnp_time_us now)
{
	char why[160];
	bool same = kto_compare(s, now, why, sizeof why);

	if (!same) {
		(void)fprintf(stderr, "the server's kept wake differs from the scan: %s\n", why);
	}
	return same;
}
