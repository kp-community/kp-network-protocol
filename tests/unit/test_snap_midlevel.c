/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.snap_midlevel: declarations given after READY meet the snapshots of a real server and client (kpnp_test_repl.h),
   white-box on both sides. A class declared after READY (7.2, REQ-CLASS-015): no snapshot made before the client
   has acknowledged its CLASSDEF holds a record of it, however many are made; the first made after holds its entity,
   with the world's values. A baseline given after READY (8.5, REQ-BASELINE-002 and 003): a record starts from it
   only in a snapshot made once the client has acknowledged its BASELINE, never from a baseline of another class, and
   the client decodes the record from it to the world's values. The entity a case follows is kept in the client's
   view as the world's window moves. The server's encoder counts the baselines used. */

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "acutest.h"
#include "conn/kpnp_session_decl.h"
#include "conn/kpnp_session_snap_rx.h"
#include "endpoint/kpnp_client_impl.h"
#include "endpoint/kpnp_server_impl.h"
#include "fuzz_snapdec_oracle.h"
#include "kpnp_test_repl.h"

#define WHY 160u
#define LATE_CLASS 9u /* a class of kind 1 declared after READY, the fields of the classic entity */
#define UNACKED 3u    /* snapshots made while the class is not acknowledged */

static krepl g_r;
static gs_edict g_rows[KC_MAX_EDICTS];
static kpnp_entity g_ents[KC_MAX_EDICTS];
static kpnp_class_id g_cls[KC_MAX_EDICTS];
static gs_player g_player;

static kref_map *map_create(void)
{
	return kref_map_create(KC_MAX_EDICTS, KC_MAX_FIELDS, (size_t)KC_MAX_EDICTS * 2u * GS_BYTES_CAP + 4096u);
}

/* The class of entity e in the client's latest snapshot, read through the public call, into *cls (0: the snapshot
   does not hold e); false when the read fails. */
static bool held_class(const krepl *r, uint32_t e, uint32_t *cls)
{
	kpnp_rows_out out;
	size_t i;

	*cls = 0u;
	memset(&out, 0, sizeof out);
	out.size = (uint32_t)sizeof out;
	out.player_row = &g_player;
	out.entities = g_ents;
	out.class_of = g_cls;
	out.rows = g_rows;
	out.row_stride = sizeof g_rows[0];
	out.capacity = KC_MAX_EDICTS;
	if (kpnp_client_snapshot_read(r->c.c, r->snap, &out) != KPNP_OK || out.count != r->entities) {
		return false;
	}
	for (i = 0u; i < out.count; i++) {
		if (g_ents[i].v == e) {
			*cls = g_cls[i].v;
			break;
		}
	}
	return true;
}

/* Entity e's class in the client's latest snapshot is cls, the read succeeding and the client still connected. */
static bool held_as(const krepl *r, uint32_t e, uint32_t want)
{
	uint32_t cls = 0u;
	bool read = held_class(r, e, &cls);

	TEST_CHECK_(read, "snapshot %llu read", (unsigned long long)r->snap.v);
	TEST_CHECK_(r->cev[KPNP_CEV_CLOSED] == 0u, "the client is connected");
	return read && cls == want;
}

/* The client's latest snapshot against the model's view of the world for client 0, entity e held as class cls (0:
   as the world's entity class); the class of the late declarations has the entity class's fields. */
static bool held_is_the_world(const krepl *r, kref_map *m, uint32_t e, uint32_t cls, char *why)
{
	const kpnp_session *sess = r->c.c->conn.sess;
	kpnp_snapdec_snap s;

	if (kc_client_wire(r->world, krepl_profile(), 0u, m) != KREF_OK) {
		(void)snprintf(why, WHY, "the model has no view");
		return false;
	}
	m->number = r->snap.v;
	if (cls != 0u && e < m->max_entities && m->held[e]) {
		m->cls[e] = cls;
	}
	if (kpnp_session_snap_rx_get(sess, r->snap, &s) != KPNP_OK) {
		(void)snprintf(why, WHY, "not held");
		return false;
	}
	return sdo_snap_matches(&s, kpnp_session_decl_rec_ctx(sess), m, why, WHY);
}

/* Entity e put into client 0's view of the world, in its place in rising order, when it is in use and the view's
   window has moved past it (the view is the test's to give, and the model's view is the same list); false when e
   is not in use. */
static bool keep_in_view(kc_world *w, uint32_t e)
{
	size_t n = w->visible_count[0];
	size_t at = 0u;

	if (w->class_of[e].v == 0u) {
		return false;
	}
	while (at < n && w->visible[0][at].v < e) {
		at++;
	}
	if (at < n && w->visible[0][at].v == e) {
		return true;
	}
	memmove(&w->visible[0][at + 1u], &w->visible[0][at], (n - at) * sizeof w->visible[0][0]);
	w->visible[0][at] = kpnp_entity_of(e);
	w->visible_count[0] = n + 1u;
	return true;
}

/* A visible entity of the world that is not client 0's player; 0 for none. */
static uint32_t visible_entity(const kc_world *w)
{
	size_t i;

	for (i = 0u; i < w->visible_count[0]; i++) {
		if (w->visible[0][i].v != kc_player_entity(0u)) {
			return (uint32_t)w->visible[0][i].v;
		}
	}
	return 0u;
}

/* The world's next tick given to the server with entity e of class cls (0: e chosen, a visible entity), then the
   snapshot of client 0's view, kept holding e, made; KPNP_E_STATE when e is not in use. */
static kpnp_result tick_snapshot(krepl *r, uint32_t *e, uint32_t cls)
{
	kpnp_rows rows;
	kpnp_result res;

	kc_world_step(r->world);
	if (*e == 0u) {
		*e = visible_entity(r->world);
	}
	if (*e == 0u || !keep_in_view(r->world, *e)) {
		return KPNP_E_STATE;
	}
	r->world->class_of[*e] = kpnp_class_id_of(cls);
	kc_world_rows(r->world, &rows);
	res = kpnp_server_tick(r->s.s, kpnp_tick_of(r->world->tick), &rows);
	return res == KPNP_OK ? krepl_snapshot(r) : res;
}

static kpnp_snapenc_stats enc_stats(const krepl *r)
{
	kpnp_snapenc_stats st;

	memset(&st, 0, sizeof st);
	if (r->s.s->enc != NULL) {
		kpnp_snapenc_stats_get(r->s.s->enc, &st);
	}
	return st;
}

/* The late class declared, a copy of the profile's entity class. */
static kpnp_result declare_late(krepl *r)
{
	kpnp_class_desc c = krepl_profile()->cls[KC_ENTITY];

	c.id = kpnp_class_id_of(LATE_CLASS);
	c.name = "MYMOD_late";
	return kpnp_server_classes(r->s.s, &c, 1u);
}

/* 7.2, REQ-CLASS-015: UNACKED snapshots are made after the class is declared and before any datagram reaches the
   client, so none of them may hold it; the client then holds the newest, which does not. The first snapshot made
   after the acknowledgement holds the entity of the class, with the world's values. */
static void late_class_absent_until_acknowledged(void)
{
	kref_map *m = map_create();
	char why[WHY] = "";
	uint32_t e = 0u;
	unsigned i;

	TEST_ASSERT(m != NULL);
	TEST_ASSERT(krepl_open(&g_r, 11u) == KPNP_OK);
	TEST_ASSERT(krepl_tick(&g_r) == KPNP_OK && krepl_snapshot(&g_r) == KPNP_OK);
	krepl_pump(&g_r, 10u);
	TEST_ASSERT(declare_late(&g_r) == KPNP_OK);
	for (i = 0u; i < UNACKED; i++) {
		TEST_ASSERT(tick_snapshot(&g_r, &e, LATE_CLASS) == KPNP_OK);
	}
	krepl_pump(&g_r, 10u);
	TEST_CHECK_(g_r.snap.v == 1u + UNACKED && !held_as(&g_r, e, LATE_CLASS), "snapshot %llu, entity %u",
	            (unsigned long long)g_r.snap.v, (unsigned)e);
	TEST_ASSERT(tick_snapshot(&g_r, &e, LATE_CLASS) == KPNP_OK);
	krepl_pump(&g_r, 10u);
	TEST_CHECK_(g_r.snap.v == 2u + UNACKED && held_as(&g_r, e, LATE_CLASS), "snapshot %llu, entity %u",
	            (unsigned long long)g_r.snap.v, (unsigned)e);
	TEST_CHECK_(held_is_the_world(&g_r, m, e, LATE_CLASS, why), "%s", why);
	TEST_CHECK(enc_stats(&g_r).from_baseline == 0u);
	TEST_CHECK(krepl_close(&g_r));
	kref_map_destroy(m);
}

/* 8.5, REQ-BASELINE-002 and 003: a baseline of the late class for entity e given after READY. The snapshot made
   before the client has acknowledged it starts e's record from zero, with no baseline row fetched. Once it is
   acknowledged: e of the world's entity class starts from zero (the baseline is of another class: fetched, not
   used); e of the late class again starts from the baseline, and the client decodes it to the world's values. */
static void late_baseline_used_once_acknowledged(void)
{
	kref_map *m = map_create();
	char why[WHY] = "";
	uint32_t entity_class = krepl_profile()->cls[KC_ENTITY].id.v;
	kpnp_snapenc_stats before;
	kpnp_snapenc_stats st;
	uint32_t e = 0u;

	TEST_ASSERT(m != NULL);
	TEST_ASSERT(krepl_open(&g_r, 11u) == KPNP_OK);
	TEST_ASSERT(krepl_tick(&g_r) == KPNP_OK && krepl_snapshot(&g_r) == KPNP_OK);
	TEST_ASSERT(declare_late(&g_r) == KPNP_OK);
	krepl_pump(&g_r, 10u); /* the class acknowledged */
	e = visible_entity(g_r.world);
	TEST_ASSERT(e != 0u);
	TEST_ASSERT(kpnp_server_baseline(g_r.s.s, kpnp_entity_of(e), kpnp_class_id_of(LATE_CLASS), &g_r.world->stage[e].s) ==
	            KPNP_OK);
	before = enc_stats(&g_r);
	TEST_ASSERT(tick_snapshot(&g_r, &e, LATE_CLASS) == KPNP_OK); /* the BASELINE is queued, not acknowledged */
	st = enc_stats(&g_r);
	TEST_CHECK(st.from_baseline == before.from_baseline && st.baseline_rows == before.baseline_rows);
	krepl_pump(&g_r, 10u);
	TEST_CHECK(held_as(&g_r, e, LATE_CLASS));
	TEST_CHECK_(held_is_the_world(&g_r, m, e, LATE_CLASS, why), "from zero: %s", why);
	before = st;
	TEST_ASSERT(tick_snapshot(&g_r, &e, entity_class) == KPNP_OK);
	st = enc_stats(&g_r);
	TEST_CHECK_(st.from_baseline == before.from_baseline && st.baseline_rows == before.baseline_rows + 1u,
	            "another class: from_baseline %llu, rows %llu", (unsigned long long)st.from_baseline,
	            (unsigned long long)st.baseline_rows);
	krepl_pump(&g_r, 10u);
	TEST_CHECK_(held_is_the_world(&g_r, m, e, 0u, why), "another class: %s", why);
	before = st;
	TEST_ASSERT(tick_snapshot(&g_r, &e, LATE_CLASS) == KPNP_OK);
	st = enc_stats(&g_r);
	TEST_CHECK_(st.from_baseline == before.from_baseline + 1u, "from_baseline %llu, %llu before",
	            (unsigned long long)st.from_baseline, (unsigned long long)before.from_baseline);
	krepl_pump(&g_r, 10u);
	TEST_CHECK(held_as(&g_r, e, LATE_CLASS));
	TEST_CHECK_(held_is_the_world(&g_r, m, e, LATE_CLASS, why), "from the baseline: %s", why);
	TEST_CHECK(krepl_close(&g_r));
	kref_map_destroy(m);
}

TEST_LIST = {
	{"late_class_absent_until_acknowledged", late_class_absent_until_acknowledged},
	{"late_baseline_used_once_acknowledged", late_baseline_used_once_acknowledged},
	{NULL, NULL}
};
