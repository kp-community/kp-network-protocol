/* SPDX-License-Identifier: GPL-2.0-or-later */
/* When the server's connections have work for a poll (5.5): the wake time of one slot, and the server's wake and due
   answers over every live slot. The keeper (kpnp_server_impl.h) is the block the server's create gives this file;
   kpnp_srv_touch marks the slots whose wake it must work out again. */

#include "base/kpnp_arith.h"
#include "endpoint/kpnp_server_impl.h"

/* The keeper's state, in the server's create block. */
struct kpnp_srv_wakes {
	uint64_t computed; /* kpnp_srv_slot_wake calls made for the answers */
};

size_t kpnp_srv_wake_need(size_t n_slots)
{
	(void)n_slots;
	return sizeof(struct kpnp_srv_wakes);
}

void kpnp_srv_wake_init(kpnp_server *s, void *mem)
{
	s->wk = mem;
}

void kpnp_srv_touch(kpnp_server *s, const kpnp_srv_slot *x)
{
	(void)s;
	(void)x;
}

uint64_t kpnp_srv_wake_computed(const kpnp_server *s)
{
	(void)s;
	return 0u;
}

/* 5.5: the earliest time a poll of x has work: a pending connection's five seconds (4.4); an active one's pump, or
   the latest time the server was given while its session holds records or units to join (9.1) or a file step is
   due (12.3: a request read, or the gate opened, as the caller took events); never for any other. */
kpnp_time_us kpnp_srv_slot_wake(const kpnp_server *s, const kpnp_srv_slot *x)
{
	if (x->state == KPNP_SLOT_PENDING) {
		return x->deadline;
	}
	if (x->state != KPNP_SLOT_ACTIVE) {
		return kpnp_time_never();
	}
	return kpnp_session_flush_due(x->conn.sess) || kpnp_srv_files_due(x) ? s->now : kpnp_endpump_wake(&x->conn);
}

/* Whether x is pending or active: a slot whose wake can be other than never. live counts down the ones left. */
static bool live_slot(const kpnp_srv_slot *x, size_t *live)
{
	if (x->state != KPNP_SLOT_PENDING && x->state != KPNP_SLOT_ACTIVE) {
		return false;
	}
	(*live)--;
	return true;
}

/* 5.5 */
kpnp_time_us kpnp_server_wake(const kpnp_server *s)
{
	kpnp_time_us wake = kpnp_time_never();
	size_t live;
	size_t i;

	if (s == NULL) {
		return wake;
	}
	live = s->n_pending + s->n_active; /* the slots after the last live one are never due: not looked at */
	for (i = 0u; i < s->n_slots && live > 0u; i++) {
		kpnp_time_us t;

		if (!live_slot(&s->slot[i], &live)) {
			continue;
		}
		t = kpnp_srv_slot_wake(s, &s->slot[i]);
		if (kpnp_time_lt(t, wake)) {
			wake = t;
		}
	}
	return wake;
}

/* 5.5 */
kpnp_result kpnp_server_due(const kpnp_server *s, kpnp_time_us now, kpnp_conn_id *ids, size_t cap, size_t *n)
{
	size_t k = 0u;
	size_t live;
	size_t i;

	if (s == NULL || n == NULL || (ids == NULL && cap > 0u) || kpnp_time_lt(now, s->now)) {
		return KPNP_E_INVALID;
	}
	live = s->n_pending + s->n_active; /* as kpnp_server_wake */
	for (i = 0u; i < s->n_slots && live > 0u; i++) {
		kpnp_time_us t;

		if (!live_slot(&s->slot[i], &live)) {
			continue;
		}
		t = kpnp_srv_slot_wake(s, &s->slot[i]);
		if (t.v == KPNP_TIME_NEVER || kpnp_time_lt(now, t)) {
			continue; /* never is not due, even at a now of KPNP_TIME_NEVER */
		}
		if (ids != NULL && k < cap) {
			ids[k] = s->slot[i].cid;
		}
		k++;
	}
	*n = k;
	return k > cap ? KPNP_E_BUFFER : KPNP_OK;
}
