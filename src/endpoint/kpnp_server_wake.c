/* SPDX-License-Identifier: GPL-2.0-or-later */
/* When the server's connections have work for a poll (5.5): the wake time of one slot, what the server keeps of each
   slot's wake between calls, and the server's wake and due answers.

   What is kept. For every slot: its wake as kpnp_srv_slot_wake gives it (never for a slot that is neither pending
   nor active), and whether it is "due now" (an active slot whose session holds records or units to join, or whose
   file step is due: its wake is then the time the server was last given, which is not stored). An indexed binary
   min-heap holds the slots that are live, not due now and not never, so the least wake is read in constant time.

   Where it is marked. kpnp_srv_touch(s, x) is called wherever a slot's state, delivery, session or deadline can
   change (the files that change a slot say so at the change). A slot's wake is a function of that slot alone, and of
   the server's time for a slot due now, so it changes only at a mark, or by time reaching it.

   When it is refreshed. Lazily, at the start of kpnp_server_wake and kpnp_server_due, which write through the
   keeper's pointer from a const server (one thread uses a server at a time): each marked slot's wake is worked out
   again once, however often it was marked, and the heap and the count of slots due now follow. A slot freed and taken
   again before a refresh is one marked slot; its position lives in the keeper, not in the slot.

   Why the answers equal a scan of every live slot. Every slot not marked since its last refresh has the wake and
   the due-now flag a scan would find now; the refresh gives the marked ones theirs. The wake is the least of the
   kept wakes and, with a slot due now, the server's time. The due list walks the live slots in index order on the
   kept values, as a scan does, and is answered "none" at once when no slot is due now and the least wake is after
   the time asked. */

#include "base/kpnp_arith.h"
#include "endpoint/kpnp_server_impl.h"

#define WAKE_DIRTY 1u /* in the dirty list */
#define WAKE_NOW 2u   /* due now: its wake is the server's time */

/* The block the server's create gives this file: this head, then per slot its wake, its heap position (1 + the
   place, 0 for none), the heap, the dirty list and its flags. */
struct kpnp_srv_wakes {
	kpnp_time_us *wake;
	uint32_t *pos;
	uint32_t *heap; /* slot numbers, the least wake first */
	uint32_t *dirty;
	uint8_t *flag;
	size_t heap_n;
	size_t dirty_n;
	size_t now_n; /* slots due now */
	uint64_t computed;
};

/* The bytes of one slot in the block, after the head: its wake, its heap position, its heap entry, its dirty list
   entry and its flags, the arrays in that order (kpnp_srv_wake_init lays them out by these types). The head needs no
   rounding: it holds a uint64_t, so its size is a multiple of the alignment a kpnp_time_us array needs. */
#define WAKE_SLOT_BYTES (sizeof(kpnp_time_us) + 3u * sizeof(uint32_t) + sizeof(uint8_t))

size_t kpnp_srv_wake_need(size_t n_slots)
{
	if (n_slots >= UINT32_MAX) { /* slot numbers are 32 bits; no allocator gives that many slots */
		return SIZE_MAX;
	}
	return kpnp_size_add(sizeof(struct kpnp_srv_wakes), kpnp_size_mul(n_slots, WAKE_SLOT_BYTES));
}

/* The byte at offset at of the keeper's block. */
static void *block_at(void *mem, size_t at)
{
	return (unsigned char *)mem + at;
}

void kpnp_srv_wake_init(kpnp_server *s, void *mem)
{
	kpnp_srv_wakes *k = mem;
	size_t n = s->n_slots;
	size_t at = sizeof *k;
	size_t i;

	k->wake = block_at(mem, at);
	at += n * sizeof *k->wake;
	k->pos = block_at(mem, at);
	at += n * sizeof *k->pos;
	k->heap = block_at(mem, at);
	at += n * sizeof *k->heap;
	k->dirty = block_at(mem, at);
	at += n * sizeof *k->dirty;
	k->flag = block_at(mem, at);
	for (i = 0u; i < n; i++) {
		k->wake[i] = kpnp_time_never();
	}
	s->wk = k;
}

void kpnp_srv_touch(kpnp_server *s, const kpnp_srv_slot *x)
{
	kpnp_srv_wakes *k = s->wk;
	size_t i = (size_t)(x - s->slot); /* x is a slot of s->slot: every caller has one */

	if ((k->flag[i] & WAKE_DIRTY) != 0u) {
		return;
	}
	k->flag[i] |= WAKE_DIRTY;
	k->dirty[k->dirty_n++] = (uint32_t)i; /* n_slots is below UINT32_MAX: kpnp_srv_wake_need */
}

uint64_t kpnp_srv_wake_computed(const kpnp_server *s)
{
	return s->wk->computed;
}

/* Whether x is pending or active: a slot whose wake can be other than never. */
static bool slot_live(const kpnp_srv_slot *x)
{
	return x->state == KPNP_SLOT_PENDING || x->state == KPNP_SLOT_ACTIVE;
}

/* 5.5: the earliest time a poll of x has work, apart from the server's time: a pending connection's five seconds
   (4.4); an active one's pump; never for any other. *now is set when the poll of x has work now whatever the time
   (an active slot whose session holds records or units to join, 9.1, or whose file step is due, 12.3: a request
   read, or the gate opened as the caller took events); the time given is then never. The one rule of a slot's wake:
   kpnp_srv_slot_wake and the keeper both take it from here. */
static kpnp_time_us slot_own_wake(const kpnp_srv_slot *x, bool *now)
{
	*now = false;
	if (x->state == KPNP_SLOT_PENDING) {
		return x->deadline;
	}
	if (x->state != KPNP_SLOT_ACTIVE) {
		return kpnp_time_never();
	}
	if (kpnp_session_flush_due(x->conn.sess) || kpnp_srv_files_due(x)) {
		*now = true;
		return kpnp_time_never();
	}
	return kpnp_endpump_wake(&x->conn);
}

/* 5.5: the earliest time a poll of x has work: its own wake, or the latest time the server was given when it has
   work now. */
kpnp_time_us kpnp_srv_slot_wake(const kpnp_server *s, const kpnp_srv_slot *x)
{
	bool now;
	kpnp_time_us t = slot_own_wake(x, &now);

	return now ? s->now : t;
}

/* Whether x is live; live counts down the live slots left. */
static bool live_slot(const kpnp_srv_slot *x, size_t *live)
{
	if (!slot_live(x)) {
		return false;
	}
	(*live)--;
	return true;
}

/* ---- the heap of slots by wake ---- */

static bool heap_less(const kpnp_srv_wakes *k, uint32_t a, uint32_t b)
{
	return kpnp_time_lt(k->wake[a], k->wake[b]);
}

static void heap_put(kpnp_srv_wakes *k, size_t p, uint32_t i)
{
	k->heap[p] = i;
	k->pos[i] = (uint32_t)(p + 1u);
}

static void sift_up(kpnp_srv_wakes *k, size_t p)
{
	uint32_t i = k->heap[p];

	while (p > 0u && heap_less(k, i, k->heap[(p - 1u) / 2u])) {
		heap_put(k, p, k->heap[(p - 1u) / 2u]);
		p = (p - 1u) / 2u;
	}
	heap_put(k, p, i);
}

static void sift_down(kpnp_srv_wakes *k, size_t p)
{
	uint32_t i = k->heap[p];

	for (;;) {
		size_t c = 2u * p + 1u;

		if (c + 1u < k->heap_n && heap_less(k, k->heap[c + 1u], k->heap[c])) {
			c++;
		}
		if (c >= k->heap_n || !heap_less(k, k->heap[c], i)) {
			break;
		}
		heap_put(k, p, k->heap[c]);
		p = c;
	}
	heap_put(k, p, i);
}

/* Restores the order after the wake of the slot at heap place p changed. */
static void heap_fix(kpnp_srv_wakes *k, size_t p)
{
	uint32_t i = k->heap[p];

	sift_up(k, p);
	sift_down(k, (size_t)k->pos[i] - 1u);
}

static void heap_remove(kpnp_srv_wakes *k, uint32_t i)
{
	size_t p = (size_t)k->pos[i] - 1u;
	uint32_t last = k->heap[--k->heap_n];

	k->pos[i] = 0u;
	if (p < k->heap_n) {
		heap_put(k, p, last);
		heap_fix(k, p);
	}
}

/* Slot i has wake t; it is in the heap when it is to be (in the heap exactly when live, not due now and not never). */
static void heap_set(kpnp_srv_wakes *k, uint32_t i, kpnp_time_us t, bool want)
{
	bool in = k->pos[i] != 0u;

	if (in && !want) {
		heap_remove(k, i);
	}
	k->wake[i] = t;
	if (in && want) {
		heap_fix(k, (size_t)k->pos[i] - 1u);
	} else if (!in && want) {
		heap_put(k, k->heap_n, i);
		k->heap_n++;
		sift_up(k, k->heap_n - 1u);
	}
}

/* ---- refresh ---- */

/* The wake and the due-now flag of marked slot i, worked out again; computed counts each live slot worked out. */
static void settle(const kpnp_server *s, kpnp_srv_wakes *k, uint32_t i)
{
	const kpnp_srv_slot *x = &s->slot[i];
	bool now;
	kpnp_time_us t = slot_own_wake(x, &now);
	bool was = (k->flag[i] & WAKE_NOW) != 0u;

	k->computed += slot_live(x) ? 1u : 0u;
	k->flag[i] = (uint8_t)(now ? WAKE_NOW : 0u);
	k->now_n = k->now_n - (was ? 1u : 0u) + (now ? 1u : 0u);
	heap_set(k, i, t, t.v != KPNP_TIME_NEVER);
}

/* Works out again each marked slot, once, and empties the list. */
static void refresh(const kpnp_server *s)
{
	kpnp_srv_wakes *k = s->wk;
	size_t j;

	for (j = 0u; j < k->dirty_n; j++) {
		settle(s, k, k->dirty[j]);
	}
	k->dirty_n = 0u;
}

/* 5.5 */
kpnp_time_us kpnp_server_wake(const kpnp_server *s)
{
	const kpnp_srv_wakes *k;
	kpnp_time_us wake = kpnp_time_never();

	if (s == NULL) {
		return wake;
	}
	refresh(s);
	k = s->wk;
	if (k->heap_n > 0u) {
		wake = k->wake[k->heap[0]];
	}
	if (k->now_n > 0u && kpnp_time_lt(s->now, wake)) {
		wake = s->now;
	}
	return wake;
}

/* The slots due at now by the kept values, in index order up to the last live slot. */
static kpnp_result due_walk(const kpnp_server *s, kpnp_time_us now, kpnp_conn_id *ids, size_t cap, size_t *n)
{
	const kpnp_srv_wakes *k = s->wk;
	size_t live = s->n_pending + s->n_active; /* the slots after the last live one are never due: not looked at */
	size_t cnt = 0u;
	size_t i;

	for (i = 0u; i < s->n_slots && live > 0u; i++) {
		kpnp_time_us t;

		if (!live_slot(&s->slot[i], &live)) {
			continue;
		}
		t = (k->flag[i] & WAKE_NOW) != 0u ? s->now : k->wake[i];
		if (t.v == KPNP_TIME_NEVER || kpnp_time_lt(now, t)) {
			continue; /* never is not due, even at a now of KPNP_TIME_NEVER */
		}
		if (ids != NULL && cnt < cap) {
			ids[cnt] = s->slot[i].cid;
		}
		cnt++;
	}
	*n = cnt;
	return cnt > cap ? KPNP_E_BUFFER : KPNP_OK;
}

/* 5.5 */
kpnp_result kpnp_server_due(const kpnp_server *s, kpnp_time_us now, kpnp_conn_id *ids, size_t cap, size_t *n)
{
	const kpnp_srv_wakes *k;

	if (s == NULL || n == NULL || (ids == NULL && cap > 0u) || kpnp_time_lt(now, s->now)) {
		return KPNP_E_INVALID;
	}
	refresh(s);
	k = s->wk;
	if (k->now_n == 0u && (k->heap_n == 0u || kpnp_time_lt(now, k->wake[k->heap[0]]))) {
		*n = 0u; /* no slot is due now and the least wake is after now */
		return KPNP_OK;
	}
	return due_walk(s, now, ids, cap, n);
}
