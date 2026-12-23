/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.repl_join: the two halves of replication meet on the classic world with one client (kpnp_test_repl.h): each
   tick given to the server, the client's snapshot of it carried by the datagrams, the snapshot the client holds
   judged against the reference model's view of the world (white-box: the client's session), and the client's read
   of the rows, whose count is the entities its snapshot event gave. The world is small enough that no snapshot
   takes more than four parts. Then a class declared after READY (7.2, REQ-CLASS-015): no record of it is in the
   client's snapshots until the client has acknowledged its CLASSDEF, and its entity is in them after. Then a snapshot
   that reaches the client before the TABLESET of an entry set before it. */

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "acutest.h"
#include "conn/kpnp_session_decl.h"
#include "conn/kpnp_session_snap_rx.h"
#include "endpoint/kpnp_client_impl.h"
#include "fuzz_snapdec_oracle.h"
#include "kpnp_test_repl.h"

#define TICKS 24u
#define WHY 160u
#define LATE_CLASS 9u /* a class of kind 1 declared after READY */

static krepl g_r;
static gs_edict g_rows[KC_MAX_EDICTS];
static kpnp_entity g_ents[KC_MAX_EDICTS];
static kpnp_class_id g_cls[KC_MAX_EDICTS];
static gs_player g_player;

/* The rows of the client's latest snapshot, read into room for the world's entities: the read's result, and
   KPNP_E_STATE when the count is not the entities the snapshot event gave. */
static kpnp_result read_back(const krepl *r, kpnp_rows_out *out)
{
	kpnp_result res;

	memset(out, 0, sizeof *out);
	out->size = (uint32_t)sizeof *out;
	out->player_row = &g_player;
	out->entities = g_ents;
	out->class_of = g_cls;
	out->rows = g_rows;
	out->row_stride = sizeof g_rows[0];
	out->capacity = KC_MAX_EDICTS;
	res = kpnp_client_snapshot_read(r->c.c, r->snap, out);
	if (res == KPNP_OK && out->count != r->entities) {
		TEST_MSG("%llu rows read, the snapshot event gave %llu", (unsigned long long)out->count,
		         (unsigned long long)r->entities);
		return KPNP_E_STATE;
	}
	return res;
}

/* The snapshot the client holds as its latest against the model's view of the world for client 0, at the tick the
   world is at (the snapshot is of its newest tick); on a difference, why says where. */
static bool held_is_the_model(const krepl *r, kref_map *m, char *why)
{
	const kpnp_session *sess = r->c.c->conn.sess;
	kpnp_snapdec_snap s;

	if (kc_client_wire(r->world, krepl_profile(), 0u, m) != KREF_OK) {
		(void)snprintf(why, WHY, "the model has no view");
		return false;
	}
	m->number = r->snap.v; /* the view is the world's; the number is the snapshot's */
	if (kpnp_session_snap_rx_get(sess, r->snap, &s) != KPNP_OK) {
		(void)snprintf(why, WHY, "not held");
		return false;
	}
	return sdo_snap_matches(&s, kpnp_session_decl_rec_ctx(sess), m, why, WHY);
}

static kref_map *map_create(void)
{
	return kref_map_create(KC_MAX_EDICTS, KC_MAX_FIELDS, (size_t)KC_MAX_EDICTS * 2u * GS_BYTES_CAP + 4096u);
}

/* 8.1 to 8.3: every tick's snapshot reaches the client, which holds the model's view of the world and reads as many
   rows as its event gave. */
static void classic_world_against_the_model(void)
{
	kref_map *m = map_create();
	char why[WHY] = "";
	kpnp_rows_out out;
	kpnp_result res;
	uint64_t t;

	TEST_ASSERT(m != NULL);
	TEST_ASSERT(krepl_open(&g_r, 7u) == KPNP_OK);
	for (t = 1u; t <= TICKS; t++) {
		TEST_ASSERT(krepl_tick(&g_r) == KPNP_OK);
		res = krepl_snapshot(&g_r);
		TEST_ASSERT_(res == KPNP_OK, "snapshot at tick %llu: %s", (unsigned long long)t, kpnp_result_name(res));
		krepl_pump(&g_r, 10u);
		TEST_CHECK_(g_r.snap.v == t, "tick %llu: snapshot %llu", (unsigned long long)t,
		            (unsigned long long)g_r.snap.v);
		TEST_CHECK_(held_is_the_model(&g_r, m, why), "snapshot %llu: %s", (unsigned long long)g_r.snap.v, why);
		TEST_CHECK(read_back(&g_r, &out) == KPNP_OK);
	}
	TEST_CHECK(g_r.cev[KPNP_CEV_SNAPSHOT] == TICKS);
	TEST_CHECK(krepl_close(&g_r));
	kref_map_destroy(m);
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

/* The world's next tick given to the server, with a visible entity, *e, given to the class declared after READY. */
static kpnp_result tick_with_late(krepl *r, uint32_t *e)
{
	kpnp_rows rows;

	kc_world_step(r->world);
	*e = visible_entity(r->world);
	if (*e == 0u) {
		return KPNP_E_STATE;
	}
	r->world->class_of[*e] = kpnp_class_id_of(LATE_CLASS);
	kc_world_rows(r->world, &rows);
	return kpnp_server_tick(r->s.s, kpnp_tick_of(r->world->tick), &rows);
}

/* The class of entity e in the client's latest snapshot; 0 when it does not hold e. */
static uint32_t held_class(const krepl *r, uint32_t e)
{
	kpnp_rows_out out;
	size_t i;

	if (read_back(r, &out) != KPNP_OK) {
		return 0u;
	}
	for (i = 0u; i < out.count; i++) {
		if (g_ents[i].v == e) {
			return g_cls[i].v;
		}
	}
	return 0u;
}

/* 7.2, REQ-CLASS-015: no record of a class declared after READY is in a snapshot made before the client has
   acknowledged the class's CLASSDEF; the first snapshot made after holds its entity. */
static void late_class_held_back_until_acknowledged(void)
{
	kpnp_class_desc c;
	uint32_t e = 0u;

	TEST_ASSERT(krepl_open(&g_r, 11u) == KPNP_OK);
	TEST_ASSERT(krepl_tick(&g_r) == KPNP_OK && krepl_snapshot(&g_r) == KPNP_OK);
	krepl_pump(&g_r, 10u);
	c = krepl_profile()->cls[KC_ENTITY];
	c.id = kpnp_class_id_of(LATE_CLASS);
	c.name = "MYMOD_late";
	TEST_ASSERT(kpnp_server_classes(g_r.s.s, &c, 1u) == KPNP_OK);
	TEST_ASSERT(tick_with_late(&g_r, &e) == KPNP_OK);
	TEST_ASSERT(krepl_snapshot(&g_r) == KPNP_OK); /* the CLASSDEF is queued, not yet acknowledged */
	krepl_pump(&g_r, 10u);
	/* the class is absent; whether e is then left out or kept as its base had it is the hold-back's (not judged) */
	TEST_CHECK(g_r.snap.v == 2u && held_class(&g_r, e) != LATE_CLASS);
	TEST_ASSERT(tick_with_late(&g_r, &e) == KPNP_OK);
	TEST_ASSERT(krepl_snapshot(&g_r) == KPNP_OK);
	krepl_pump(&g_r, 10u);
	TEST_CHECK_(g_r.snap.v == 3u && held_class(&g_r, e) == LATE_CLASS, "snapshot %llu, entity %u",
	            (unsigned long long)g_r.snap.v, (unsigned)e);
	TEST_CHECK(krepl_close(&g_r));
}

/* 7.5, 8.1, 9.1: a TABLESET goes on stream 0 and a snapshot is a datagram of its own, so a snapshot made after the
   call can reach the client before the TABLESET does (the datagram with it is kept back here). The client reads the
   snapshot, and the entry's event comes when its datagram is given: the entry was as it was until then. */
static void snapshot_before_the_tableset(void)
{
	static const char value[] = "models/late.md2";
	kpnp_rows_out out;
	size_t sets;
	size_t k;

	TEST_ASSERT(krepl_open(&g_r, 13u) == KPNP_OK);
	TEST_ASSERT(krepl_tick(&g_r) == KPNP_OK && krepl_snapshot(&g_r) == KPNP_OK);
	krepl_pump(&g_r, 10u);
	TEST_ASSERT(g_r.snap.v == 1u);
	sets = g_r.cev[KPNP_CEV_TABLE_SET];
	TEST_ASSERT(kpnp_server_table_set(g_r.s.s, kpnp_table_id_of(1u), kpnp_table_ix_of(0u),
	                                  kpnp_span_of(value, sizeof value - 1u)) == KPNP_OK);
	krepl_hold_next(&g_r);
	krepl_pump(&g_r, 1u); /* the datagram with the TABLESET is kept */
	TEST_ASSERT(g_r.has_held && g_r.cev[KPNP_CEV_TABLE_SET] == sets);
	TEST_ASSERT(krepl_tick(&g_r) == KPNP_OK && krepl_snapshot(&g_r) == KPNP_OK);
	g_r.each = true;
	for (k = 0u; k < 3u && g_r.snap.v != 2u; k++) {
		krepl_pump(&g_r, 1u);
	}
	TEST_CHECK_(g_r.snap.v == 2u && g_r.cev[KPNP_CEV_TABLE_SET] == sets, "snapshot %llu, %u entries set",
	            (unsigned long long)g_r.snap.v, (unsigned)(g_r.cev[KPNP_CEV_TABLE_SET] - sets));
	TEST_CHECK(read_back(&g_r, &out) == KPNP_OK);
	TEST_CHECK(krepl_release(&g_r) == KPNP_OK);
	TEST_CHECK(g_r.cev[KPNP_CEV_TABLE_SET] == sets + 1u);
	TEST_CHECK(g_r.cev_at[KPNP_CEV_TABLE_SET] > g_r.cev_at[KPNP_CEV_SNAPSHOT]);
	TEST_CHECK(krepl_close(&g_r));
}

TEST_LIST = {
	{"classic_world_against_the_model", classic_world_against_the_model},
	{"late_class_held_back_until_acknowledged", late_class_held_back_until_acknowledged},
	{"snapshot_before_the_tableset", snapshot_before_the_tableset},
	{NULL, NULL}
};
