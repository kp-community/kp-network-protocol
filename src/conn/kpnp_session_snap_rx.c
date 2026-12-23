/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The snap_rx area (kpnp_session_snap_rx.h): a client's snapshots. */

#include "conn/kpnp_session_snap_rx.h"

#include <string.h>

#include "base/kpnp_arith.h"
#include "base/kpnp_bytes.h"
#include "conn/kpnp_session_decl.h"
#include "conn/kpnp_session_impl.h"
#include "kpnp/diag.h"
#include "sm/kpnp_schema.h"

struct kpnp_session_snap_rx {
	kpnp_snapdec *dec;    /* the current level's, in level_arena; NULL until the level's first SNAP */
	size_t level_budget;  /* kpnp_session_snap_rx_set_budget's; 0: none given */
	uint64_t received;    /* snapshots held complete, every level */
	uint64_t incomplete;  /* snapshots given up before they were complete, every level */
	kpnp_snap_num given;  /* the snapshot the latest SNAP completed; 0: none since the last SNAP or LEVEL */
	bool building;        /* the decoder holds parts of a snapshot not yet complete */
};

_Static_assert(sizeof(struct kpnp_session_snap_rx) + _Alignof(struct kpnp_session_snap_rx) - 1u <=
	               KPNP_SESSION_SNAP_RX_NEED,
	"the snap_rx area within its need");

static struct kpnp_session_snap_rx *rx_of(const kpnp_session *s)
{
	return s->cli != NULL ? s->cli->snap_rx : NULL;
}

size_t kpnp_session_snap_rx_need(const kpnp_params_config *cfg)
{
	return cfg->side == KPNP_FROM_SERVER ? 0u : KPNP_SESSION_SNAP_RX_NEED;
}

kpnp_result kpnp_session_snap_rx_create(kpnp_session *s)
{
	struct kpnp_session_snap_rx *rx;
	void *p = NULL;
	kpnp_result r = kpnp_arena_alloc(s->conn_arena, sizeof *rx, _Alignof(struct kpnp_session_snap_rx), &p);

	if (r != KPNP_OK) {
		return r;
	}
	rx = p;
	memset(rx, 0, sizeof *rx);
	s->cli->snap_rx = rx;
	return KPNP_OK;
}

/* A level begins: the snapshots of the level before go with it (REQ-LEVEL-006), and its decoder with level_arena. A
   snapshot still being built then is dropped with the decoder and counted in snaps_incomplete, as one given up
   (kpnp/kpnp.h, kpnp_client_snapshot_read). */
void kpnp_session_snap_rx_on_level(kpnp_session *s, kpnp_level_serial serial, kpnp_arena *level)
{
	struct kpnp_session_snap_rx *rx = s->cli->snap_rx;

	(void)serial;
	(void)level;
	rx->incomplete += rx->building ? 1u : 0u;
	rx->building = false;
	rx->dec = NULL;
	rx->given = kpnp_snap_num_of(0u);
}

void kpnp_session_snap_rx_set_budget(kpnp_session *s, size_t level_budget)
{
	struct kpnp_session_snap_rx *rx = s != NULL ? rx_of(s) : NULL;

	if (rx != NULL) {
		rx->level_budget = level_budget;
	}
}

size_t kpnp_session_snap_rx_budget(size_t level_budget, size_t held)
{
	size_t left;
	size_t reserve;

	if (level_budget == 0u) {
		return 0u;
	}
	left = held < level_budget ? level_budget - held : 0u;
	reserve = left / KPNP_SESSION_SNAP_RX_RESERVE_DIV;
	if (reserve < KPNP_SCHEMA_STAGE) {
		reserve = KPNP_SCHEMA_STAGE;
	}
	return left > reserve ? left - reserve : 1u;
}

/* ---- a SNAP ---- */

/* The level's decoder, made at its first SNAP. */
static kpnp_result rx_decoder(kpnp_session *s, struct kpnp_session_snap_rx *rx)
{
	kpnp_snapdec_config cfg;
	size_t held;

	if (rx->dec != NULL) {
		return KPNP_OK;
	}
	memset(&cfg, 0, sizeof cfg);
	cfg.level = kpnp_signon_serial(s->signon);
	cfg.max_entities = s->own.max_entities;
	cfg.history = s->own.history;
	cfg.max_parts = s->own.max_parts;
	/* the reserve is of what the level arena has left once the decoder's fixed part is taken */
	held = kpnp_size_add(kpnp_arena_held(s->level_arena), kpnp_snapdec_fixed_need(cfg.history));
	cfg.budget = kpnp_session_snap_rx_budget(rx->level_budget, held);
	return kpnp_snapdec_create(s->level_arena, &cfg, &rx->dec);
}

/* The SNAP body the decoder reads, its serial first: rest is what follows the serial in the body the dispatch was
   given, and that serial is the current level's, read as a varint of the fewest bytes (6.1 refuses any other), so
   the body begins that many bytes before rest. A rest with no bytes to point at gives an empty body, which the
   decoder refuses (8.2). */
static kpnp_span rx_whole(const kpnp_session *s, kpnp_span rest)
{
	size_t k = kpnp_varint_size(kpnp_signon_serial(s->signon).v);

	if (rest.p == NULL) {
		return kpnp_span_of(NULL, 0u);
	}
	return kpnp_span_of(rest.p - k, rest.n + k);
}

/* 8.1: snapshot n is complete and held: its KPNP_SESEV_SNAPSHOT event, with its "vis" as the record. */
static kpnp_result rx_complete(kpnp_session *s, struct kpnp_session_snap_rx *rx, kpnp_snap_num n)
{
	kpnp_snapdec_snap snap;
	kpnp_session_event *e;

	if (kpnp_snapdec_get(rx->dec, n, &snap) != KPNP_OK) {
		return KPNP_E_STATE; /* a snapshot the decoder says is complete is held */
	}
	rx->received++;
	rx->given = n;
	e = kpnp_session_event_push(s, KPNP_SESEV_SNAPSHOT);
	e->snap = n;
	/* the entities held are fewer than max_entities, which the limits hold in 32 bits (4.5) */
	e->entities = snap.count < (size_t)s->own.max_entities ? (uint32_t)snap.count : s->own.max_entities;
	e->record = snap.vis;
	return KPNP_OK;
}

/* Whether the decoder holds parts of an incomplete snapshot after a SNAP it took (r KPNP_OK) that did *o: a part
   taken that did not complete its snapshot begins or adds to one; one that completed it, or a snapshot given up for
   room, leaves none. A part discarded for any other reason changes nothing (kpnp_snapdec.h). */
static void rx_building(struct kpnp_session_snap_rx *rx, kpnp_result r, const kpnp_snapdec_out *o)
{
	if (r != KPNP_OK) {
		return; /* a refusal ends the connection */
	}
	if (o->complete || o->diag == KPNP_DIAG_SNAP_NO_ROOM) {
		rx->building = false;
	} else if (o->diag == 0u) {
		rx->building = true;
	}
}

/* What the decoder's result r and *o make of the SNAP of type t. */
static kpnp_result rx_result(kpnp_session *s, struct kpnp_session_snap_rx *rx, kpnp_msg_type t, kpnp_result r,
	const kpnp_snapdec_out *o)
{
	/* 8.4: a snapshot given up for a newer one, and one dropped for room */
	rx->incomplete += (o->gave_up ? 1u : 0u) + (o->diag == KPNP_DIAG_SNAP_NO_ROOM ? 1u : 0u);
	if (r == KPNP_E_PROTOCOL) {
		return kpnp_session_fail(s, o->diag, t);
	}
	if (r == KPNP_E_CANNOT_HOLD) {
		return KPNP_E_NOMEM; /* a snapshot with no base the pool cannot hold, nothing held: this side's fault */
	}
	if (r != KPNP_OK) {
		return r;
	}
	if (o->diag != 0u) {
		(void)kpnp_session_note(s, o->diag, t); /* discarded without error: counted only */
	}
	return o->complete ? rx_complete(s, rx, o->number) : KPNP_OK;
}

kpnp_result kpnp_session_snap_rx_rx(kpnp_session *s, kpnp_msg_type t, kpnp_span body)
{
	struct kpnp_session_snap_rx *rx = rx_of(s);
	const kpnp_rec_ctx *ctx = kpnp_session_decl_rec_ctx(s);
	kpnp_snapdec_out o;
	kpnp_result r;

	if (rx == NULL || ctx == NULL) {
		return KPNP_E_STATE;
	}
	rx->given = kpnp_snap_num_of(0u);
	r = rx_decoder(s, rx);
	if (r != KPNP_OK) {
		return r; /* KPNP_E_NOMEM: the level's first SNAP, so nothing is held */
	}
	memset(&o, 0, sizeof o);
	r = kpnp_snapdec_part(rx->dec, ctx, rx_whole(s, body), &o);
	rx_building(rx, r, &o);
	return rx_result(s, rx, t, r, &o);
}

void kpnp_session_snap_rx_stats(const kpnp_session *s, kpnp_conn_stats *st)
{
	const struct kpnp_session_snap_rx *rx = rx_of(s);

	if (rx == NULL) {
		return;
	}
	st->snaps_received = rx->received;
	st->snaps_incomplete = rx->incomplete;
}

/* ---- the seams ---- */

bool kpnp_session_snap_rx_info(const kpnp_session *s, kpnp_session_snap_info *out)
{
	const struct kpnp_session_snap_rx *rx = rx_of(s);
	kpnp_snapdec_snap snap;
	kpnp_snapdec_row player;

	if (rx == NULL || rx->dec == NULL || kpnp_snap_num_is_none(rx->given) ||
	    kpnp_snapdec_get(rx->dec, rx->given, &snap) != KPNP_OK || kpnp_snapdec_row_at(&snap, 0u, &player) != KPNP_OK) {
		return false;
	}
	out->tick = snap.tick;
	out->input = snap.input;
	out->player_class = player.cls;
	return true;
}

bool kpnp_session_snap_rx_newest(const kpnp_session *s, kpnp_snap_num *out)
{
	const struct kpnp_session_snap_rx *rx = rx_of(s);

	return rx != NULL && rx->dec != NULL && kpnp_snapdec_newest(rx->dec, out);
}

/* 8.3, 13: until the stage that builds the recorder, no snapshot with no base is ever wanted. */
void kpnp_session_snap_rx_want_nobase(kpnp_session *s)
{
	(void)s;
}

bool kpnp_session_snap_rx_nobase_wanted(const kpnp_session *s)
{
	(void)s;
	return false;
}

bool kpnp_session_snap_rx_ack(const kpnp_session *s, kpnp_snap_num *out)
{
	return kpnp_session_snap_rx_newest(s, out);
}

kpnp_result kpnp_session_snap_rx_get(const kpnp_session *s, kpnp_snap_num n, kpnp_snapdec_snap *out)
{
	const struct kpnp_session_snap_rx *rx = rx_of(s);

	if (rx == NULL || rx->dec == NULL) {
		return KPNP_EMPTY;
	}
	return kpnp_snapdec_get(rx->dec, n, out);
}
