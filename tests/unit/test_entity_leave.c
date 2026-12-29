/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.entity_leave: an entity that a snapshot kept for a client left out is not shown from an older snapshot after it
   (8.2, 8.4) through the public calls of a real server and a real client joined in memory (kpnp_test_repl.h), on a
   level of the classic profile, the rows the test's own. A snapshot is kept for the client in which an entity is not
   shown (it left the view, its class is not acknowledged, or its record is left out); the client's acknowledgements
   have not reached the server, so the next snapshot is made on a base that still holds the entity, and a record left
   out would hold it as the base has it. The server sends the removal again instead, so that the client does not show
   the entity again, whether the removal ranks with the records (hold-back with a base) or follows them (the rule with
   no base), whatever the class and whether or not it has a fresh field. A removal that is not sent yet waits as it
   always has, a removal that was acknowledged needs nothing, and where not even the removal fits the entity is held as
   the base has it. The entity is whole again when its record fits. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "acutest.h"
#include "client_harness.h"
#include "entity_harness.h"
#include "endpoint/kpnp_server_impl.h"
#include "kpnp_test_alloc.h"
#include "kpnp_test_repl.h"
#include "kpnp_test_result.h"
#include "sm/kpnp_snapenc.h"

#define FRESH KC_OPT_FRESH_OLD_ORIGIN
#define PLAIN 0u
#define MOVER_OLD 0.0f    /* the mover's old origin: what the client and every base hold */
#define STABLE 40u        /* ticks in which nothing changes: the client holds every row, its base is recent */
#define FILLERS 100u      /* the entities that change at every tick in the case without hold-back's memory */
#define MTU_STEPS 32u     /* the sizes of part it tries, from the least mtu up */

/* The effect a store share of share bytes of a caller's tick_store_budget has at the first tick, at the least mtu and
   one part. */
static budget_effect effect_of(size_t share)
{
	kpnp_server *s;
	budget_effect e = BUDGET_NOMEM;

	open_fresh(KPNP_MTU_MIN, 1u);
	s = g_r.s.s;
	s->tick_budget = share + 2u * s->max_conn * s->block_budget;
	if (tick_only(1u) == KPNP_OK) {
		e = hold_back_memory() ? BUDGET_RANKED : BUDGET_UNRANKED;
	}
	close_pair();
	return e;
}

/* The most share that gives the encoder no hold-back memory but holds the store. */
static size_t unranked_share(void)
{
	size_t lo = 0u;
	size_t hi = (size_t)8 << 20;

	TEST_ASSERT(effect_of(hi) == BUDGET_RANKED);
	while (hi - lo > 256u) {
		size_t mid = lo + (hi - lo) / 2u;

		if (effect_of(mid) >= BUDGET_RANKED) {
			hi = mid;
		} else {
			lo = mid;
		}
	}
	TEST_ASSERT(effect_of(hi - 256u) == BUDGET_UNRANKED);
	return hi - 256u;
}

/* The caller's budget of share bytes for the store: the encoder has no hold-back memory. Set before the first tick. */
static void budget_small(size_t share)
{
	kpnp_server *s = g_r.s.s;

	s->tick_budget = share + 2u * s->max_conn * s->block_budget;
}

/* Ticks in which nothing changes. */
static void quiet(size_t ticks)
{
	size_t k;

	for (k = 0u; k < ticks; k++) {
		tick_carried();
	}
}

/* The crowd settled on a level of opts, and every row quiet until the client holds them all, the mover's state a run
   of at least g: its removal is not protected, and ranks after the changes of every filler. */
static void settled_quiet(uint32_t opts)
{
	crowd_settled_with(opts);
	quiet(STABLE);
}

/* The mover leaves the view in a tick in which nothing else changes, so that its removal is sent and reaches the
   client, whose acknowledgements are lost from here on: the base of the next snapshots still holds the mover. The
   snapshot of the removal, which the client has. */
static kpnp_snap_num removal_sent(size_t all)
{
	float x = 0.0f;
	float px = 0.0f;

	g_lose_acks = true;
	g_vis_count = all - 1u;
	tick_carried();
	TEST_CHECK_(!mover_read(&x, &px), "the removal reached the client: the mover is shown at %g from %g", (double)x,
	            (double)px);
	return g_r.snap;
}

/* The mover comes back into the view and every acknowledgement is carried: the mover is whole again (its old origin
   the row's) in the quiet ticks that follow. */
static void whole_again(size_t all, float x_want, float px_want)
{
	float x = 0.0f;
	float px = 0.0f;
	size_t k;
	bool shown = false;

	g_lose_acks = false;
	g_vis_count = all;
	for (k = 0u; k < 200u && !shown; k++) {
		tick_carried();
		shown = mover_read(&x, &px);
	}
	TEST_CHECK_(shown, "the mover's record is sent");
	TEST_CHECK_(x == x_want && px == px_want, "the mover is whole: %g from %g, want %g from %g", (double)x, (double)px,
	            (double)x_want, (double)px_want);
}

/* ---- the removal sent, then not sent again ---- */

/* 8.2, 8.4. The mover leaves the view in a quiet tick: its removal is sent, and the client shows it absent. The
   client's acknowledgements are lost, so the next snapshot's base still holds the mover; in that snapshot every filler
   changes, the parts are full, and the mover's removal, which has the run of an entity that has not changed for a long
   time and the highest number, ranks after every record. It is not shown from the base, and the mover is whole again
   when the acknowledgements flow and its record fits. The crowd leaves the mover a run of at least g and so its
   removal unprotected, last in rank: a removal that is protected is taken first and would pass whatever the server
   does. */
static void removal_sent_then_held_back(void)
{
	size_t all;
	kpnp_snap_num removing;
	float x = 0.0f;
	float px = 0.0f;

	settled_quiet(FRESH);
	all = g_vis_count;
	TEST_CHECK(mover_read(&x, &px) && x == 100.0f && px == 0.0f);
	removing = removal_sent(all);
	fillers_move(100u);
	tick_carried();
	TEST_CHECK_(g_base.v < removing.v, "the base is snapshot %llu, not below %llu", (unsigned long long)g_base.v,
	            (unsigned long long)removing.v);
	TEST_CHECK_(!mover_read(&x, &px), "the mover is shown at %g from %g, after the snapshot that removed it",
	            (double)x, (double)px);
	fillers_move(101u);
	tick_carried();
	TEST_CHECK_(!mover_read(&x, &px), "the mover is shown at %g from %g, in the snapshot after", (double)x,
	            (double)px);
	whole_again(all, 100.0f, MOVER_OLD);
	close_pair();
}

/* What the rule with no base does to an entity left out after its removal: the counts of snapshots after it. */
typedef struct unranked_leave {
	bool settled;     /* the client held every entity before the removal */
	size_t late;      /* snapshots from the fifth after the removal on that showed the mover absent */
	size_t late_all;  /* snapshots from the fifth after the removal on */
} unranked_leave;

/* The encoder has no hold-back memory (the rule with no base holds back what does not fit, the highest entity
   numbers first), the mover is the highest entity and leaves in a quiet tick whose removal reaches the client, with
   FILLERS other entities, which change at every tick in the snapshots after, in a part of the least mtu and "extra"
   bytes: how many bytes of the part the records leave free, which the removal needs a few of, depends on the mtu. */
static unranked_leave unranked_leave_with(uint32_t extra, size_t share)
{
	unranked_leave out = {false, 0u, 0u};
	size_t k;
	size_t all;
	float x = 0.0f;
	float px = 0.0f;

	open_fresh(KPNP_MTU_MIN + extra, 1u);
	budget_small(share);
	vis_fillers(FILLERS);
	mover_set(100.0f, 0.0f);
	fillers_move(0u);
	for (k = 0u; k < 40u && !out.settled; k++) {
		tick_carried();
		out.settled = read_snapshot() == g_vis_count;
	}
	TEST_CHECK_(!out.settled || !hold_back_memory(), "the encoder has hold-back's memory");
	if (out.settled) {
		quiet(STABLE);
		all = g_vis_count;
		g_lose_acks = true;
		g_vis_count = all - 1u;
		tick_carried();
		TEST_CHECK_(!mover_read(&x, &px), "mtu +%u: the removal did not reach the client", (unsigned)extra);
		for (k = 1u; k <= 20u; k++) {
			fillers_move(k);
			tick_carried();
			if (k >= 5u) {
				out.late_all++;
				out.late += mover_read(&x, &px) ? 0u : 1u;
			}
		}
	}
	close_pair();
	return out;
}

/* 8.4: the rule with no base. The mover's removal is sent and the client's acknowledgements are lost; in the snapshots
   after it the fillers change and fill the part, and the mover's removal is written after them wherever the records
   leave room for it, so that the client shows the mover absent, snapshot after snapshot. Where they leave none it is
   held as the base has it. The records' sizes are the same in every snapshot, so the room left is the part's size
   less a whole number of records: it takes the sizes of part this test tries, from the least mtu up, for the room
   to be there in some. A server that holds the mover as the base has it whenever a record filled the part shows it in
   all of them. */
static void removal_sent_then_left_out_unranked(void)
{
	size_t extra;
	size_t removed_throughout = 0u;
	size_t settled = 0u;
	size_t share = unranked_share();

	for (extra = 0u; extra < MTU_STEPS; extra++) {
		unranked_leave r = unranked_leave_with((uint32_t)extra, share);

		settled += r.settled ? 1u : 0u;
		removed_throughout += r.settled && r.late == r.late_all && r.late_all != 0u ? 1u : 0u;
	}
	TEST_CHECK_(settled == MTU_STEPS, "%u of %u runs settled", (unsigned)settled, (unsigned)MTU_STEPS);
	TEST_CHECK_(removed_throughout >= MTU_STEPS / 4u, "the mover was removed in every late snapshot at %u of %u sizes "
	            "of part", (unsigned)removed_throughout, (unsigned)MTU_STEPS);
	TEST_MSG("removed throughout at %u of %u sizes of part", (unsigned)removed_throughout, (unsigned)MTU_STEPS);
}

/* The removal's snapshot is lost: the client never saw it, and its base is older than the lost snapshot, so the next
   snapshot sends the removal again. */
static void lost_absence(void)
{
	size_t all;
	float x = 0.0f;
	float px = 0.0f;

	settled_quiet(FRESH);
	all = g_vis_count;
	g_lose = true;
	g_vis_count = all - 1u;
	tick_carried();
	g_lose = false;
	fillers_move(100u);
	tick_carried();
	TEST_CHECK_(!mover_read(&x, &px), "the mover is shown at %g from %g", (double)x, (double)px);
	close_pair();
}

/* No snapshot after the base lacked the mover: the removal waits for its turn as a record does, and the client keeps
   the mover meanwhile, as it does when the removal has not been sent. */
static void removal_not_sent_waits(void)
{
	size_t all;
	float x = 0.0f;
	float px = 0.0f;

	settled_quiet(FRESH);
	all = g_vis_count;
	g_vis_count = all - 1u;
	fillers_move(100u);
	tick_carried();
	TEST_CHECK_(mover_read(&x, &px), "the removal waits: the client keeps the mover");
	fillers_move(101u);
	tick_carried();
	TEST_CHECK_(mover_read(&x, &px), "the removal still waits");
	close_pair();
}

/* The snapshot that removed the mover is acknowledged first: the base lacks the mover, nothing is to be sent for it,
   and the client shows it absent. */
static void absence_acknowledged(void)
{
	size_t all;
	float x = 0.0f;
	float px = 0.0f;
	uint64_t removed;

	settled_quiet(FRESH);
	all = g_vis_count;
	g_vis_count = all - 1u;
	tick_carried();
	TEST_CHECK(!mover_read(&x, &px));
	removed = g_r.snap.v;
	fillers_move(100u);
	tick_carried();
	TEST_CHECK_(g_base.v >= removed, "the base is snapshot %llu, below %llu", (unsigned long long)g_base.v,
	            (unsigned long long)removed);
	TEST_CHECK_(!mover_read(&x, &px), "the mover is shown at %g from %g", (double)x, (double)px);
	close_pair();
}

/* ---- every class ---- */

/* 8.4: a level whose entity class has no fresh field: the removal that is not sent again after the snapshot that
   removed the mover is held back as before (the removal has not been sent yet), and sent again once it has (every
   class, not the classes with a fresh field alone). */
static void no_fresh_field(void)
{
	size_t all;
	float x = 0.0f;
	float px = 0.0f;
	kpnp_snap_num removing;

	settled_quiet(PLAIN);
	all = g_vis_count;
	removing = removal_sent(all);
	fillers_move(100u);
	tick_carried();
	TEST_CHECK_(g_base.v < removing.v, "the base is below the removal");
	TEST_CHECK_(!mover_read(&x, &px), "the mover is shown at %g from %g after its removal", (double)x, (double)px);
	whole_again(all, 100.0f, MOVER_OLD);
	close_pair();
	settled_quiet(PLAIN);
	all = g_vis_count;
	g_vis_count = all - 1u;
	fillers_move(100u);
	tick_carried();
	TEST_CHECK_(mover_read(&x, &px), "the removal has not been sent: the client keeps the mover");
	close_pair();
}

/* A mover of a class with no fresh field leaves, its removal reaches the client, and it returns in a snapshot whose
   parts the fillers fill: the mover is absent, not shown at the base's row (which differs from its row now), and its
   record, when it fits, brings its present row. */
static void returning_without_fresh_field(void)
{
	size_t all;
	float x = 0.0f;
	float px = 0.0f;

	settled_quiet(PLAIN);
	all = g_vis_count;
	removal_sent(all);
	g_vis_count = all;
	mover_set(160.0f, 55.0f);
	fillers_move(100u);
	tick_carried();
	TEST_CHECK_(!mover_read(&x, &px), "the mover is shown at %g from %g, not removed", (double)x, (double)px);
	whole_again(all, 160.0f, 55.0f);
	close_pair();
}

/* ---- the second class ---- */

/* The mover's number is the second class's from the next tick on. */
static void mover_in_second_class(void)
{
	g_class_of[MOVER] = kpnp_class_id_of(SECOND_CLASS);
}

/* The mover is removed (the removal reaches the client, acknowledgements lost), and its number comes back as an
   entity of a class declared in the same tick, which the client has not acknowledged: the server has no record it may
   send for it. Where the snapshot has room for everything, and where fillers fill it, the old mover is not shown from
   the base; once the class is acknowledged the server goes on, and the client has the mover in the second class (it
   binds only the first, and reports the entity by number and class). */
static void class_not_acknowledged_with(bool crowded)
{
	size_t all;
	float x = 0.0f;
	float px = 0.0f;

	settled_quiet(FRESH);
	all = g_vis_count;
	removal_sent(all);
	declare_second_class(true, false);
	g_vis_count = all;
	mover_set(160.0f, 55.0f);
	mover_in_second_class();
	if (crowded) {
		fillers_move(100u);
	}
	tick_carried();
	TEST_CHECK_(!mover_read(&x, &px), "the old mover is shown at %g from %g", (double)x, (double)px);
	g_lose_acks = false;
	quiet(20u);
	TEST_CHECK_(mover_class_read() == SECOND_CLASS, "the client has the mover in class %u, want %u",
	            (unsigned)mover_class_read(), (unsigned)SECOND_CLASS);
	close_pair();
}

static void class_not_acknowledged(void)
{
	class_not_acknowledged_with(false);
	class_not_acknowledged_with(true);
}

/* The mover leaves, returns marked afresh, and its record does not fit: the base's row stands for nothing the client
   was sent after it, and the mover is absent until the record fits, then whole. */
static void afresh_after_absence(void)
{
	size_t all;
	float x = 0.0f;
	float px = 0.0f;

	settled_quiet(FRESH);
	all = g_vis_count;
	removal_sent(all);
	g_vis_count = all;
	g_afresh[MOVER] = 1u;
	mover_set(160.0f, 55.0f);
	fillers_move(100u);
	tick_carried();
	TEST_CHECK_(!mover_read(&x, &px), "the mover is shown at %g from %g", (double)x, (double)px);
	g_afresh[MOVER] = 0u;
	whole_again(all, 160.0f, 55.0f);
	close_pair();
}

/* The mover leaves and its number returns as an entity of another class (first_fresh: from the class with a fresh
   field to one without; else the reverse), the record left out: the mover is absent, not shown as the old class, and
   the client has the new class once the acknowledgements flow. */
static void class_change_with(bool first_fresh)
{
	size_t all;
	float x = 0.0f;
	float px = 0.0f;

	settled_quiet(first_fresh ? FRESH : PLAIN);
	declare_second_class(!first_fresh, true);
	g_class_of[MOVER] = first_fresh ? entity_class() : kpnp_class_id_of(SECOND_CLASS);
	quiet(STABLE);
	all = g_vis_count;
	removal_sent(all);
	g_vis_count = all;
	mover_set(160.0f, 55.0f);
	g_class_of[MOVER] = first_fresh ? kpnp_class_id_of(SECOND_CLASS) : entity_class();
	fillers_move(100u);
	tick_carried();
	TEST_CHECK_(!mover_read(&x, &px), "the mover is shown at %g from %g", (double)x, (double)px);
	g_lose_acks = false;
	quiet(20u);
	TEST_CHECK_(mover_class_read() == g_class_of[MOVER].v, "the client has the mover in class %u, want %u",
	            (unsigned)mover_class_read(), (unsigned)g_class_of[MOVER].v);
	close_pair();
}

static void class_change_after_absence(void)
{
	class_change_with(true);
	class_change_with(false);
}

/* A class with a fresh field declared after the level's first stored tick (the store has what the level's first tick
   needed): its entity's removal is sent again after an absence as any class's is, and the store is the one made at the
   first tick. */
static void class_declared_late(void)
{
	kpnp_tickstore *first;
	size_t all;
	float x = 0.0f;
	float px = 0.0f;

	TEST_ASSERT(krepl_open_alloc(&g_r, 41u, KPNP_MTU_MIN, 1u, NULL) == KPNP_OK);
	g_r.hooks = &HOOKS;
	level_without_entity_class(FRESH);
	g_vis_count = 0u;
	tick_carried();
	tick_carried();
	TEST_CHECK(g_r.s.s->ts_fixed);
	first = g_r.s.s->ts;
	declare_entity_class();
	crowd_run();
	quiet(STABLE);
	all = g_vis_count;
	removal_sent(all);
	fillers_move(100u);
	tick_carried();
	TEST_CHECK_(g_r.s.s->ts == first, "the store is the one of the level's first tick");
	TEST_CHECK_(!mover_read(&x, &px), "the mover is shown at %g from %g", (double)x, (double)px);
	close_pair();
}

/* ---- many at once, and a long time ---- */

/* The entities from FIRST_FILL up to first + count - 1 leave the view, the rest stay. */
static void vis_without(size_t first, size_t count)
{
	size_t n = 0u;
	uint32_t e;

	for (e = FIRST_FILL; e <= MOVER; e++) {
		if (e < first || e >= first + count) {
			g_vis[n++] = kpnp_entity_of(e);
		}
	}
	g_vis_count = n;
}

/* How many of the entities from first up to first + count - 1 the client's latest snapshot holds. */
static size_t held_among(size_t first, size_t count)
{
	size_t k = read_snapshot();
	size_t n = 0u;
	size_t i;

	for (i = 0u; i < k; i++) {
		n += g_got_e[i].v >= first && g_got_e[i].v < first + count ? 1u : 0u;
	}
	return n;
}

/* 8.4: 150 entities leave the view in one tick, at the least mtu and one part, and the client's acknowledgements are
   lost for ten ticks: every snapshot sends the removals, in rising order, in what room the entities that stay leave;
   no fault; a removal that does not fit leaves its entity held as the base has it, and those are counted. */
static void many_leave_at_once(void)
{
	size_t k;
	size_t shown_again = 0u;
	size_t held_at_most = 0u;

	crowd_settled_with(FRESH);
	quiet(STABLE);
	g_lose_acks = true;
	vis_without(FIRST_FILL, 150u);
	tick_carried();
	TEST_CHECK_(held_among(FIRST_FILL, 150u) == 0u, "the removals reached the client: %u of the 150 are held",
	            (unsigned)held_among(FIRST_FILL, 150u));
	for (k = 1u; k <= 10u; k++) {
		size_t n;

		fillers_move(100u + k);
		tick_carried();
		n = held_among(FIRST_FILL, 150u);
		shown_again += n;
		held_at_most = n > held_at_most ? n : held_at_most;
	}
	TEST_MSG("%u removed entities held again over ten snapshots, at most %u in one", (unsigned)shown_again,
	         (unsigned)held_at_most);
	TEST_CHECK_(shown_again == 0u, "%u entities were held as the base has them after their removal",
	            (unsigned)shown_again);
	close_pair();
}

/* Acknowledgements withheld for 40 ticks while the mover leaves and returns: no fault, and a mover that a completed
   snapshot did not hold is never shown again with a row older than the tick: it is absent, or whole. */
static void withheld_acknowledgements(void)
{
	size_t all;
	size_t k;
	bool before = true; /* the client's snapshot before held the mover */
	float x = 0.0f;
	float px = 0.0f;

	settled_quiet(FRESH);
	all = g_vis_count;
	g_lose_acks = true;
	for (k = 0u; k < 40u; k++) {
		bool in_view = k % 3u != 1u;
		float want = 200.0f + (float)k;

		g_vis_count = in_view ? all : all - 1u;
		mover_set(want, 60.0f + (float)k);
		fillers_move(100u + k);
		tick_carried();
		if (mover_read(&x, &px)) {
			TEST_CHECK_(before || (x == want && px == 60.0f + (float)k),
			            "tick %u: the mover is shown at %g from %g after a snapshot without it", (unsigned)k,
			            (double)x, (double)px);
			TEST_CHECK_(in_view || before, "tick %u: the mover is shown while out of the view", (unsigned)k);
			before = true;
		} else {
			before = false;
		}
	}
	close_pair();
}

/* A connection that takes the slot afterwards has no base, and nothing of the old connection's snapshots counts: its
   first snapshot is made with no base, and the mover is whole in it. */
static void new_connection_in_the_slot(void)
{
	size_t all;
	float x = 0.0f;
	float px = 0.0f;

	settled_quiet(FRESH);
	all = g_vis_count;
	removal_sent(all);
	TEST_ASSERT(kpnp_server_close(g_r.s.s, g_r.cid, kpnp_close_reason_of(KPNP_CLOSE_RESTART), "restart") == KPNP_OK);
	krepl_pump(&g_r, 3u * ROUNDS);
	TEST_ASSERT(g_r.cev[KPNP_CEV_CLOSED] == 1u);
	g_lose_acks = false;
	TEST_ASSERT(krepl_reconnect(&g_r) == KPNP_OK);
	g_base = kpnp_snap_num_of(0u);
	g_vis[0] = kpnp_entity_of(MOVER);
	step_view(100.0f, MOVER_OLD, true);
	TEST_CHECK_(g_base.v == 0u, "the first snapshot has a base: %llu", (unsigned long long)g_base.v);
	TEST_CHECK_(mover_read(&x, &px) && x == 100.0f && px == MOVER_OLD, "the mover is not whole: %g from %g",
	            (double)x, (double)px);
	TEST_CHECK(krepl_close(&g_r));
}

TEST_LIST = {
	{"removal_sent_then_held_back", removal_sent_then_held_back},
	{"removal_sent_then_left_out_unranked", removal_sent_then_left_out_unranked},
	{"lost_absence", lost_absence},
	{"removal_not_sent_waits", removal_not_sent_waits},
	{"absence_acknowledged", absence_acknowledged},
	{"no_fresh_field", no_fresh_field},
	{"returning_without_fresh_field", returning_without_fresh_field},
	{"class_not_acknowledged", class_not_acknowledged},
	{"afresh_after_absence", afresh_after_absence},
	{"class_change_after_absence", class_change_after_absence},
	{"class_declared_late", class_declared_late},
	{"many_leave_at_once", many_leave_at_once},
	{"withheld_acknowledgements", withheld_acknowledgements},
	{"new_connection_in_the_slot", new_connection_in_the_slot},
	{NULL, NULL}
};
