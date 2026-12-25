/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A live client beside its recording and the recording played back (kpnp_test_live.h). */

#include "kpnp_test_live.h"

#include <stdio.h>
#include <string.h>

#include "kpnp/codec/demofmt.h"
#include "kpnp/codec/frame.h"
#include "kpnp/codec/header.h"
#include "kpnp/codec/payload.h"
#include "kpnp/diag.h"

#define CHUNK (1u << 17)
#define UNIT_MAX (1u << 16)
#define WHY 240u
#define NO_SNAP UINT64_MAX
#define FNV_OFFSET UINT64_C(1469598103934665603)
#define FNV_PRIME UINT64_C(1099511628211)

static uint8_t g_chunk[CHUNK];
static uint8_t g_unit[UNIT_MAX];
static char g_why[WHY];

/* the rows a snapshot read gives, for the checksum of an event's snapshot */
static gs_edict g_rows[KC_MAX_EDICTS];
static kpnp_entity g_ents[KC_MAX_EDICTS];
static kpnp_class_id g_cls[KC_MAX_EDICTS];
static gs_player g_player;

/* the live events the judge wants, by index into the live log */
static size_t g_want[KLIVE_EVENTS];

/* ---- the log ---- */

void klive_log_clear(klive_log *l)
{
	memset(l, 0, sizeof *l);
}

static void put_u(klive_log *l, uint64_t v)
{
	size_t i;

	if (l->blob_n + 8u > KLIVE_BLOB) {
		l->overflow = true;
		return;
	}
	for (i = 0u; i < 8u; i++) {
		l->blob[l->blob_n++] = (uint8_t)(v >> (8u * i));
	}
}

static void put_b(klive_log *l, const void *p, size_t n)
{
	put_u(l, n);
	if (n == 0u || p == NULL) {
		return;
	}
	if (n > KLIVE_BLOB - l->blob_n) {
		l->overflow = true;
		return;
	}
	memcpy(l->blob + l->blob_n, p, n);
	l->blob_n += n;
}

static void put_span(klive_log *l, kpnp_span s)
{
	put_b(l, s.p, s.n);
}

static uint64_t fnv(uint64_t h, const void *p, size_t n)
{
	const uint8_t *b = p;
	size_t i;

	for (i = 0u; i < n; i++) {
		h = (h ^ b[i]) * FNV_PRIME;
	}
	return h;
}

/* The checksum of the rows of snapshot number n that c holds, with the read's result and count put in the log. */
static void put_rows(klive_log *l, const kpnp_client *c, kpnp_snap_num n)
{
	kpnp_rows_out out;
	kpnp_result r;
	uint64_t h = FNV_OFFSET;

	memset(g_rows, 0, sizeof g_rows);
	memset(g_ents, 0, sizeof g_ents);
	memset(g_cls, 0, sizeof g_cls);
	memset(&g_player, 0, sizeof g_player);
	memset(&out, 0, sizeof out);
	out.size = (uint32_t)sizeof out;
	out.player_row = &g_player;
	out.entities = g_ents;
	out.class_of = g_cls;
	out.rows = g_rows;
	out.row_stride = sizeof g_rows[0];
	out.capacity = KC_MAX_EDICTS;
	r = kpnp_client_snapshot_read(c, n, &out);
	put_u(l, (uint64_t)r);
	if (r != KPNP_OK) {
		l->unread = true;
		return;
	}
	put_u(l, out.count);
	put_u(l, out.player_class.v);
	h = fnv(h, g_ents, out.count * sizeof g_ents[0]);
	h = fnv(h, g_cls, out.count * sizeof g_cls[0]);
	h = fnv(h, g_rows, out.count * sizeof g_rows[0]);
	h = fnv(h, &g_player, sizeof g_player);
	put_u(l, h);
}

static void put_closed(klive_log *l, const kpnp_ev_closed *c)
{
	put_u(l, c->reason.v);
	put_span(l, c->text);
	put_u(l, c->cause);
	put_u(l, c->by_peer);
	l->end.has_closed = true;
	l->end.closed_events++;
	l->end.cause = c->cause;
	l->end.by_peer = c->by_peer;
	l->end.reason = c->reason.v;
	l->end.diag = c->summary != NULL ? c->summary->close_diag : 0u;
	l->end.text_n = c->text.n < KLIVE_TEXT ? c->text.n : KLIVE_TEXT;
	if (l->end.text_n != 0u) {
		memcpy(l->end.text, c->text.p, l->end.text_n);
	}
	/* no summary: a count no connection gives, so that a comparison fails */
	l->end.dropped = c->summary != NULL && c->summary->stats != NULL ? c->summary->stats->events_dropped : UINT64_MAX;
}

static void put_level(klive_log *l, const kpnp_client_event *e)
{
	put_u(l, e->u.level.serial.v);
	put_u(l, e->u.level.tick_len.v);
	put_u(l, e->u.level.flags);
	put_span(l, e->u.level.map);
	put_span(l, e->u.level.title);
	put_span(l, e->u.level.move_id);
	put_u(l, e->u.level.player.v);
	put_b(l, e->u.level.game.text, e->u.level.game.len);
	put_b(l, e->u.level.movement.text, e->u.level.movement.len);
}

/* The peer's HELLO: every limit but the rate and the snapshot interval, which the limits show as they stand when
   the event is taken (a later PARAM changes them, kpnp.h). No limits is put as a word of all ones, which no event
   with limits puts first. */
static void put_connected(klive_log *l, const kpnp_client_event *e)
{
	const kpnp_limits *lim = e->u.connected.limits;

	if (lim == NULL) {
		put_u(l, UINT64_MAX);
		return;
	}
	put_u(l, lim->mtu);
	put_u(l, lim->window);
	put_u(l, lim->max_message);
	put_u(l, lim->max_table_bytes);
	put_u(l, lim->max_manifest);
	put_u(l, lim->ack_delay.v);
	put_u(l, lim->max_entities);
	put_u(l, lim->max_classes);
	put_u(l, lim->max_tables);
	put_u(l, lim->max_table_entries);
	put_u(l, lim->history);
	put_u(l, lim->max_parts);
	put_span(l, e->u.connected.software);
	put_u(l, e->u.connected.ext_count);
}

/* The fields of the events of a level's declarations. */
static void put_declared(klive_log *l, const kpnp_client_event *e)
{
	switch (e->kind) {
	case KPNP_CEV_LEVEL:
		put_level(l, e);
		break;
	case KPNP_CEV_CLASS:
		put_u(l, e->u.cls.kind);
		put_u(l, e->u.cls.field_count);
		put_u(l, e->u.cls.id.v);
		put_u(l, e->u.cls.bound);
		put_b(l, e->u.cls.name.text, e->u.cls.name.len);
		break;
	case KPNP_CEV_TABLE:
		put_u(l, e->u.table.entries);
		put_u(l, e->u.table.length);
		put_u(l, e->u.table.id.v);
		put_b(l, e->u.table.name.text, e->u.table.name.len);
		break;
	case KPNP_CEV_TABLE_SET:
		put_u(l, e->u.table_set.table.v);
		put_u(l, e->u.table_set.index.v);
		put_span(l, e->u.table_set.value);
		break;
	case KPNP_CEV_BASELINE:
		put_u(l, e->u.baseline.entity.v);
		put_u(l, e->u.baseline.cls.v);
		break;
	case KPNP_CEV_FILE_WANT:
		put_u(l, e->u.file_want.serial.v);
		put_u(l, e->u.file_want.file_size);
		put_u(l, e->u.file_want.flags);
		put_u(l, e->u.file_want.entry.v);
		put_b(l, e->u.file_want.hash.b, sizeof e->u.file_want.hash.b);
		put_b(l, e->u.file_want.path.text, e->u.file_want.path.len);
		break;
	case KPNP_CEV_READY:
		put_u(l, e->u.ready.serial.v);
		break;
	default:
		break;
	}
}

/* The fields of the events of play, and the bytes they carry. */
static void put_played(klive_log *l, const kpnp_client_event *e, const kpnp_client *c)
{
	switch (e->kind) {
	case KPNP_CEV_SNAPSHOT:
		put_u(l, e->u.snapshot.number.v);
		put_u(l, e->u.snapshot.tick.v);
		put_u(l, e->u.snapshot.input_applied.v);
		put_span(l, e->u.snapshot.vis);
		put_u(l, e->u.snapshot.entities);
		put_u(l, e->u.snapshot.player_class.v);
		put_rows(l, c, e->u.snapshot.number);
		break;
	case KPNP_CEV_EVENT:
		put_u(l, e->u.event.tick.v);
		put_u(l, e->u.event.predicted.v);
		put_span(l, e->u.event.row);
		put_u(l, e->u.event.cls.v);
		break;
	case KPNP_CEV_GAME_BYTES:
		put_span(l, e->u.game_bytes.unit);
		put_u(l, e->u.game_bytes.kind);
		break;
	case KPNP_CEV_PARAM:
		put_u(l, e->u.param.rate.v);
		put_u(l, e->u.param.snap_interval.v);
		put_u(l, e->u.param.has_rate);
		put_u(l, e->u.param.has_snap_interval);
		break;
	default:
		break;
	}
}

static void put_fields(klive_log *l, const kpnp_client_event *e, const kpnp_client *c)
{
	switch (e->kind) {
	case KPNP_CEV_CONNECTED:
		put_connected(l, e);
		break;
	case KPNP_CEV_CLOSED:
		put_closed(l, &e->u.closed);
		break;
	case KPNP_CEV_LEVEL:
	case KPNP_CEV_CLASS:
	case KPNP_CEV_TABLE:
	case KPNP_CEV_TABLE_SET:
	case KPNP_CEV_BASELINE:
	case KPNP_CEV_FILE_WANT:
	case KPNP_CEV_READY:
		put_declared(l, e);
		break;
	case KPNP_CEV_SNAPSHOT:
	case KPNP_CEV_EVENT:
	case KPNP_CEV_GAME_BYTES:
	case KPNP_CEV_PARAM:
		put_played(l, e, c);
		break;
	default:
		break;
	}
}

void klive_log_add(klive_log *l, const kpnp_client_event *e, const kpnp_client *c, uint64_t time_us)
{
	klive_ev *at;
	size_t start = l->blob_n;

	if (e->kind == KPNP_CEV_DIAGNOSTIC) {
		l->diagnostics++;
		return;
	}
	if (l->n >= KLIVE_EVENTS) {
		l->overflow = true;
		return;
	}
	at = &l->ev[l->n];
	at->kind = e->kind;
	at->time_us = time_us;
	at->off = start;
	put_fields(l, e, c);
	at->len = l->blob_n - start;
	l->n++;
}

/* The 8-byte word w of event i's bytes. */
static uint64_t word_of(const klive_log *l, size_t i, size_t w)
{
	uint64_t v = 0u;
	size_t k;

	if (l->ev[i].len < 8u * (w + 1u)) {
		return NO_SNAP;
	}
	for (k = 0u; k < 8u; k++) {
		v |= (uint64_t)l->blob[l->ev[i].off + 8u * w + k] << (8u * k);
	}
	return v;
}

/* ---- the live pair: the hooks of kpnp_test_repl ---- */

static uint32_t draw(klive *l, uint32_t n)
{
	l->rng = l->rng * UINT64_C(6364136223846793005) + UINT64_C(1442695040888963407);
	return (uint32_t)(l->rng >> 33) % n;
}

static bool chance(klive *l, uint32_t pct)
{
	return pct != 0u && draw(l, 100u) < pct;
}

static void live_event(void *ctx, const kpnp_client_event *e, const kpnp_client *c)
{
	klive *l = ctx;

	klive_log_add(l->log, e, c, l->r.c.now.v);
}

/* The head of SNAP body b as the part p; false when it does not read. */
static bool part_of(kpnp_span b, klive_part *p)
{
	kpnp_body_iter bi;
	kpnp_snap_head h;

	memset(&bi, 0, sizeof bi);
	bi.size = (uint32_t)sizeof bi;
	memset(&h, 0, sizeof h);
	h.size = (uint32_t)sizeof h;
	if (kpnp_snap_begin(&bi, &h, b, KPNP_MAX_PARTS_MAX) != KPNP_OK) {
		return false;
	}
	p->level = h.level.v;
	p->number = h.number.v;
	p->part = h.pf >> 1;
	p->base_back = h.base_back.v;
	return true;
}

/* The SNAP messages of the datagram d the client is given, in the order it is given them. */
static void note_parts(klive *l, const sh_out *d)
{
	kpnp_header hd;
	kpnp_frame_iter it;
	kpnp_msg_view m;
	size_t head = 0u;

	memset(&hd, 0, sizeof hd);
	hd.size = (uint32_t)sizeof hd;
	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	if (kpnp_header_decode(kpnp_span_of(d->b, d->n), false, &hd, &head) != KPNP_OK ||
	    kpnp_frame_begin(&it, kpnp_span_of(d->b + head, d->n - head)) != KPNP_OK) {
		return;
	}
	while (kpnp_frame_next(&it, &m) == KPNP_OK) {
		if (m.type.v != KPNP_MSG_SNAP) {
			continue;
		}
		if (l->part_n >= KLIVE_PARTS) {
			l->parts_overflow = true;
			return;
		}
		if (part_of(m.body, &l->parts[l->part_n])) {
			l->parts[l->part_n].after_start = l->recording;
			l->part_n++;
		}
	}
}

static uint64_t client_dropped(const kpnp_client *c)
{
	kpnp_conn_stats st;

	memset(&st, 0, sizeof st);
	st.size = (uint32_t)sizeof st;
	return kpnp_client_conn_stats(c, &st) == KPNP_OK ? st.events_dropped : 0u;
}

/* The events the client dropped while handling the datagram whose events begin at from, while recording. */
static void note_drops(klive *l, size_t from, uint64_t before)
{
	uint64_t now = client_dropped(l->r.c.c);

	if (!l->recording || now <= before) {
		return;
	}
	if (l->drop_n >= KLIVE_DROPS) {
		l->drops_overflow = true;
		return;
	}
	l->drops[l->drop_n].from = from;
	l->drops[l->drop_n].to = l->log->n;
	l->drops[l->drop_n].n = now - before;
	l->drop_n++;
}

static void give_client(klive *l, const sh_out *d)
{
	size_t from = l->log->n;
	uint64_t before = l->recording ? client_dropped(l->r.c.c) : 0u;

	note_parts(l, d);
	krepl_give(&l->r, d); /* the pair takes the events after each: a snapshot is read before the next datagram */
	note_drops(l, from, before);
}

/* A datagram either way: lost; to the client, kept to be given after the next, or given. */
static bool live_dgram(void *ctx, bool to_client, const sh_out *o)
{
	klive *l = ctx;

	if (chance(l, l->cfg.loss_pct)) {
		return false;
	}
	if (!to_client) {
		return true;
	}
	if (l->swap_held) {
		give_client(l, o);
		give_client(l, &l->swapped);
		l->swap_held = false;
		return false;
	}
	if (chance(l, l->cfg.swap_pct)) {
		l->swapped = *o;
		l->swap_held = true;
		return false;
	}
	give_client(l, o);
	return false;
}

static void rec_take(klive *l)
{
	size_t n;
	kpnp_result r;

	for (;;) {
		n = 0u;
		r = kpnp_client_demo_take(l->r.c.c, kpnp_mspan_of(g_chunk, sizeof g_chunk), &n);
		if (r != KPNP_OK || n == 0u) {
			l->file_full = l->file_full || r == KPNP_E_NOMEM || r == KPNP_E_BUFFER;
			return;
		}
		if (n > l->file_cap - l->file_n) {
			l->file_full = true;
			return;
		}
		memcpy(l->file + l->file_n, g_chunk, n);
		l->file_n += n;
	}
}

/* The end of a round: a datagram kept is given, and the recording taken. */
static void live_round(void *ctx)
{
	klive *l = ctx;

	if (l->swap_held) {
		give_client(l, &l->swapped);
		l->swap_held = false;
	}
	if (l->recording) {
		rec_take(l);
	}
}

kpnp_result klive_open(klive *l, const klive_cfg *cfg, klive_log *log, uint8_t *file, size_t file_cap)
{
	memset(l, 0, sizeof *l);
	l->cfg = *cfg;
	l->log = log;
	l->rng = (cfg->seed << 1u) | 1u;
	l->file = file;
	l->file_cap = file_cap;
	klive_log_clear(log);
	l->hooks.ctx = l;
	l->hooks.client_event = live_event;
	l->hooks.dgram = live_dgram;
	l->hooks.round = live_round;
	l->r.mtu = cfg->mtu;
	l->r.max_parts = cfg->max_parts;
	l->r.history = cfg->history;
	l->r.alloc = cfg->alloc;
	l->r.keep_values = cfg->keep_values;
	l->r.diags = true;
	l->r.each = true;
	l->r.hooks = &l->hooks;
	return krepl_connect(&l->r, cfg->seed);
}

kpnp_result klive_tick(klive *l)
{
	kpnp_result res = krepl_tick(&l->r);

	return res == KPNP_OK ? krepl_snapshot(&l->r) : res;
}

kpnp_result klive_sound(klive *l, bool reliable)
{
	gs_sound row;
	kpnp_event_out e;

	memset(&row, 0, sizeof row);
	row.entity = kc_player_entity(0u);
	memset(&e, 0, sizeof e);
	e.size = (uint32_t)sizeof e;
	e.cls = kpnp_class_id_of(KC_SOUND + 1u);
	e.tick = kpnp_tick_of(l->r.world->tick);
	e.row = &row;
	e.reliable = reliable ? 1u : 0u;
	return kpnp_server_send_event(l->r.s.s, l->r.cid, &e);
}

kpnp_result klive_unit(klive *l, size_t n, uint8_t fill, bool reliable)
{
	kpnp_game_bytes g;
	size_t i;

	if (n < 3u || n > UNIT_MAX) {
		return KPNP_E_INVALID;
	}
	g_unit[0] = 12u;
	for (i = 1u; i + 1u < n; i++) {
		g_unit[i] = (uint8_t)('a' + (fill + i) % 26u);
	}
	g_unit[n - 1u] = 0u;
	memset(&g, 0, sizeof g);
	g.size = (uint32_t)sizeof g;
	g.kind = KPNP_GB_LEGACY;
	g.unit = kpnp_span_of(g_unit, n);
	g.reliable = reliable ? 1u : 0u;
	return kpnp_server_game_bytes(l->r.s.s, l->r.cid, &g);
}

kpnp_result klive_table(klive *l, uint32_t table, uint32_t index, const char *text)
{
	return kpnp_server_table_set(l->r.s.s, kpnp_table_id_of(table), kpnp_table_ix_of(index),
	                             kpnp_span_of(text, strlen(text)));
}

kpnp_result klive_rate(klive *l, uint64_t rate)
{
	kpnp_param_change pc;

	memset(&pc, 0, sizeof pc);
	pc.size = (uint32_t)sizeof pc;
	pc.has_rate = 1u;
	pc.rate = kpnp_rate_of(rate);
	return kpnp_server_param(l->r.s.s, l->r.cid, &pc);
}

kpnp_result klive_server_close(klive *l, uint64_t reason, const char *text)
{
	return kpnp_server_close(l->r.s.s, l->r.cid, kpnp_close_reason_of(reason), text);
}

bool klive_close(klive *l)
{
	return krepl_close(&l->r);
}

/* ---- the recording ---- */

kpnp_result klive_rec_start(klive *l, size_t budget)
{
	kpnp_result res = kpnp_client_demo_start(l->r.c.c, budget, l->r.c.now);
	size_t i;

	if (res == KPNP_OK) {
		l->recording = true;
		l->file_n = 0u;
		l->file_full = false;
		l->rec_from = l->log->n;
		l->rec_start_us = l->r.c.now.v;
		l->rec_level = l->r.cev[KPNP_CEV_LEVEL] != 0u ? l->r.level.v : 0u;
		l->dropped_from = client_dropped(l->r.c.c);
		l->drop_n = 0u;
		l->part_start = l->part_n;
		for (i = 0u; i < l->part_n; i++) {
			l->parts[i].after_start = false; /* given before this recording */
		}
	}
	return res;
}

kpnp_result klive_rec_stop(klive *l)
{
	kpnp_result res;

	if (!l->recording) {
		return KPNP_E_STATE;
	}
	l->rec_to = l->log->n;
	l->dropped_to = l->log->end.has_closed ? l->log->end.dropped : client_dropped(l->r.c.c);
	res = kpnp_client_demo_stop(l->r.c.c);
	rec_take(l);
	l->recording = false;
	return res;
}

kpnp_span klive_file(const klive *l)
{
	return kpnp_span_of(l->file, l->file_n);
}

/* ---- the player ---- */

/* The next event the player gives, into out; its time, or UINT64_MAX when none was given. */
static uint64_t play_take(kpnp_demo_player *p, klive_log *out, klive_play_end *end)
{
	kpnp_client_event ev;

	memset(&ev, 0, sizeof ev);
	ev.size = (uint32_t)sizeof ev;
	if (kpnp_demo_player_next_event(p, &ev) != KPNP_OK) {
		return UINT64_MAX;
	}
	if (out->end.closed_events != 0u) {
		end->late_events = true;
	}
	klive_log_add(out, &ev, kpnp_demo_player_client(p), ev.demo_time.v);
	return ev.demo_time.v;
}

/* Every event the player gives now, until none; how many. */
static size_t play_drain(kpnp_demo_player *p, klive_log *out, klive_play_end *end)
{
	size_t got = 0u;

	while (play_take(p, out, end) != UINT64_MAX) {
		got++;
	}
	return got;
}

static void play_note(klive_play_end *end, kpnp_result r)
{
	if (r != KPNP_OK && r != KPNP_E_CLOSED && end->first_error == KPNP_OK) {
		end->first_error = r;
	}
}

typedef struct play_run {
	kpnp_demo_player *p;
	klive_log *out;
	klive_play_end *end;
} play_run;

/* Every event the player gives now, each peeked first and taken after the next piece of file from *pos (of n, in
   pieces of piece bytes) is fed while it is held; how many. */
static size_t play_peeked(const play_run *run, const uint8_t *file, size_t n, size_t piece, size_t *pos)
{
	size_t got = 0u;
	kpnp_time_us t;

	while (kpnp_demo_player_peek_time(run->p, &t) == KPNP_OK) {
		size_t give = n - *pos < piece ? n - *pos : piece;
		size_t taken = 0u;

		if (give != 0u) {
			play_note(run->end, kpnp_demo_player_feed(run->p, kpnp_span_of(file + *pos, give), &taken));
			*pos += taken;
		}
		if (play_take(run->p, run->out, run->end) != t.v) {
			run->end->peek_wrong = true;
		}
		got++;
	}
	return got;
}

static void play_feed(const play_run *run, const uint8_t *file, size_t n, const klive_play_cfg *cfg)
{
	kpnp_demo_player *p = run->p;
	klive_log *out = run->out;
	klive_play_end *end = run->end;
	size_t pos = 0u;
	size_t piece = cfg->piece != 0u ? cfg->piece : n;

	while (pos < n) {
		size_t give = n - pos < piece ? n - pos : piece;
		size_t taken = 0u;
		size_t got;
		kpnp_result r = kpnp_demo_player_feed(p, kpnp_span_of(file + pos, give), &taken);

		play_note(end, r);
		if (r == KPNP_E_CLOSED) {
			return;
		}
		pos += taken;
		if (cfg->take_each || taken < give) {
			got = cfg->peek_each ? play_peeked(run, file, n, piece, &pos) : play_drain(p, out, end);
		} else {
			got = 0u;
		}
		if (taken == 0u && got == 0u) {
			end->stuck = out->end.closed_events == 0u;
			return;
		}
	}
}

/* 13: the sum of the record times of the file's whole records to its record of kind 5, the first record's left out
   (as a reader takes them). */
static uint64_t file_total(kpnp_span file)
{
	kpnp_demo_iter it;
	kpnp_demo_record r;
	uint64_t total = 0u;

	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	if (kpnp_demo_begin(&it, file) != KPNP_OK) {
		return 0u;
	}
	memset(&r, 0, sizeof r);
	r.size = (uint32_t)sizeof r;
	while (kpnp_demo_next(&it, &r) == KPNP_OK) {
		total += it.count > 1u ? r.time_us : 0u;
		if (r.kind == KPNP_DEMO_KIND_END) {
			break;
		}
	}
	return total;
}

void klive_player_limits(const klive *l, kpnp_limits *out)
{
	const kpnp_limits *c = &l->r.c.lim;

	memset(out, 0, sizeof *out);
	out->size = (uint32_t)sizeof *out;
	out->max_table_bytes = c->max_table_bytes;
	out->max_manifest = c->max_manifest;
	out->max_entities = c->max_entities;
	out->max_classes = c->max_classes;
	out->max_tables = c->max_tables;
	out->max_table_entries = c->max_table_entries;
	out->history = c->history;
	out->max_parts = c->max_parts;
}

void klive_play(const uint8_t *file, size_t n, const klive_play_cfg *cfg, klive_log *out, klive_play_end *end)
{
	kpnp_demo_player_config pc;
	kpnp_demo_player *p = NULL;

	klive_log_clear(out);
	memset(end, 0, sizeof *end);
	end->total_us = file_total(kpnp_span_of(file, n));
	memset(&pc, 0, sizeof pc);
	pc.size = (uint32_t)sizeof pc;
	pc.limits = cfg->limits;
	pc.alloc = cfg->alloc;
	if (kpnp_demo_player_create(&pc, &p) != KPNP_OK || p == NULL) {
		return;
	}
	end->created = true;
	if (kpnp_demo_player_bind(p, krepl_profile()->cbind, KC_CLASSES) == KPNP_OK) {
		play_run run;

		run.p = p;
		run.out = out;
		run.end = end;
		play_feed(&run, file, n, cfg);
		end->finish = kpnp_demo_player_finish(p);
		(void)play_drain(p, out, end);
	}
	end->dropped = out->end.dropped;
	kpnp_demo_player_destroy(p);
}

/* ---- the judgement ---- */

static const char *fail(const char *fmt, uint64_t a, uint64_t b, uint64_t c)
{
	(void)snprintf(g_why, sizeof g_why, fmt, (unsigned long long)a, (unsigned long long)b, (unsigned long long)c);
	return g_why;
}

static bool same_event(const klive_log *a, size_t i, const klive_log *b, size_t j)
{
	return a->ev[i].kind == b->ev[j].kind && a->ev[i].len == b->ev[j].len &&
	       memcmp(a->blob + a->ev[i].off, b->blob + b->ev[j].off, a->ev[i].len) == 0;
}

/* The times of the player's events: CONNECTED at 0, none below the one before. */
static const char *check_times(const klive_log *play)
{
	size_t i;

	if (play->ev[0].time_us != 0u) {
		return "CONNECTED has a demo_time above 0";
	}
	for (i = 1u; i < play->n; i++) {
		if (play->ev[i].time_us < play->ev[i - 1u].time_us) {
			return fail("event %llu has demo_time %llu below the event before (%llu)", i, play->ev[i].time_us,
			            play->ev[i - 1u].time_us);
		}
	}
	return NULL;
}

/* The one CLOSED the player ends with, and how a file that ends with a record of kind 5 ends. */
static const char *check_end(const klive_log *play, const klive_play_end *end, unsigned flags)
{
	uint64_t t;

	if (play->n < 2u || play->ev[0].kind != KPNP_CEV_CONNECTED || play->ev[play->n - 1u].kind != KPNP_CEV_CLOSED ||
	    play->end.closed_events != 1u) {
		return "the player's events are not CONNECTED ... one CLOSED";
	}
	if ((flags & KLIVE_STOPPED) == 0u) {
		return NULL;
	}
	if (play->end.cause != KPNP_CAUSE_DEMO || play->end.diag != 0u || play->end.by_peer != 0u) {
		return fail("the file ends with kind 5, the player's cause is %llu, diag %llu, by_peer %llu", play->end.cause,
		            play->end.diag, play->end.by_peer);
	}
	t = play->ev[play->n - 1u].time_us;
	if (t != end->total_us) {
		return fail("CLOSED has demo_time %llu, the file's records %llu", t, end->total_us, 0u);
	}
	return NULL;
}

/* The player ran to its end, both logs are whole, and CONNECTED is the live client's. */
static const char *check_shape(const klive *l, const klive_log *play, const klive_play_end *end, unsigned flags)
{
	const char *why;

	if (l->log->overflow || play->overflow || l->parts_overflow || l->drops_overflow) {
		return "a log is not whole";
	}
	if (!end->created || end->stuck || end->late_events) {
		return fail("the player did not run to its end: created %llu, stuck %llu, events after CLOSED %llu", end->created,
		            end->stuck, end->late_events);
	}
	if (play->unread || l->log->unread) {
		return fail("a snapshot could not be read when its event was taken (the player's %llu, the live client's %llu)",
		            play->unread, l->log->unread, 0u);
	}
	why = check_end(play, end, flags);
	if (why != NULL) {
		return why;
	}
	if (l->log->n == 0u || !same_event(l->log, 0u, play, 0u)) {
		return "the player's CONNECTED is not the live client's";
	}
	return check_times(play);
}

/* The base of the part of (level, number) the client was given while the recording ran; false when none. */
static bool part_after_start(const klive *l, uint64_t level, uint64_t number, uint64_t *base_back)
{
	size_t i;

	for (i = 0u; i < l->part_n; i++) {
		const klive_part *p = &l->parts[i];

		if (p->after_start && p->level == level && p->number == number) {
			*base_back = p->base_back;
			return true;
		}
	}
	return false;
}

/* The highest snapshot number of the level current at the start that the client was given a part of before it. */
static uint64_t top_before_start(const klive *l)
{
	uint64_t top = 0u;
	size_t i;

	for (i = 0u; i < l->part_start; i++) {
		const klive_part *p = &l->parts[i];

		if (p->level == l->rec_level && p->number > top) {
			top = p->number;
		}
	}
	return top;
}

/* 8.3, 13: the live log's index of the first snapshot the file holds: before the first LEVEL, the first after the
   start; in a level, the first whose parts all came after the start (numbered above every part given before it, or
   of a later level) and that has no base. rec_to when there is none. */
static size_t first_kept_snapshot(const klive *l)
{
	const klive_log *log = l->log;
	uint64_t level = l->rec_level;
	uint64_t top = top_before_start(l);
	size_t i;

	if (l->rec_level == 0u) {
		return l->rec_from;
	}
	for (i = l->rec_from; i < l->rec_to; i++) {
		uint64_t number = word_of(log, i, 0u);
		uint64_t base_back = 1u;

		if (log->ev[i].kind == KPNP_CEV_LEVEL) {
			level = number;
		} else if (log->ev[i].kind == KPNP_CEV_SNAPSHOT && part_after_start(l, level, number, &base_back) &&
		           base_back == 0u && (level != l->rec_level || number > top)) {
			return i;
		}
	}
	return l->rec_to;
}

/* The live events the file holds, by their index into g_want: those from the start of the recording to its stop,
   but the snapshots of the wait (not in the file) and the client's own close (the file ends with its record of
   kind 5, whatever ended the connection). How many. */
static size_t live_wanted(const klive *l)
{
	size_t first = first_kept_snapshot(l);
	size_t nl = 0u;
	size_t i;

	for (i = l->rec_from; i < l->rec_to; i++) {
		uint32_t kind = l->log->ev[i].kind;

		if (kind == KPNP_CEV_CLOSED || (kind == KPNP_CEV_SNAPSHOT && i < first)) {
			continue;
		}
		g_want[nl++] = i;
	}
	return nl;
}

/* The ranges the start set is judged over: the live events of the level current at the start (from its LEVEL to
   rec_from; empty before the first LEVEL), and the player's start set. */
typedef struct start_ranges {
	size_t live_from;
	size_t live_to;
	size_t play_from;
	size_t play_to;
} start_ranges;

/* 7.1-7.5, 8.5, 11.1, 12.1: the events of kind in the start set are the live ones of the level, in order. */
static const char *check_declared(const klive *l, const klive_log *play, const start_ranges *g, uint32_t kind)
{
	size_t i = g->live_from;
	size_t j = g->play_from;

	for (;;) {
		while (i < g->live_to && l->log->ev[i].kind != kind) {
			i++;
		}
		while (j < g->play_to && play->ev[j].kind != kind) {
			j++;
		}
		if (i == g->live_to || j == g->play_to) {
			break;
		}
		if (!same_event(l->log, i, play, j)) {
			return fail("start set event %llu (kind %llu) is not the live event %llu", j, kind, i);
		}
		i++;
		j++;
	}
	if (i != g->live_to || j != g->play_to) {
		return fail("the start set's events of kind %llu are not the live ones", kind, 0u, 0u);
	}
	return NULL;
}

/* Whether a later live TABLE_SET than i, before to, names the same entry. */
static bool set_again(const klive_log *log, size_t i, size_t to)
{
	size_t k;

	for (k = i + 1u; k < to; k++) {
		if (log->ev[k].kind == KPNP_CEV_TABLE_SET && word_of(log, k, 0u) == word_of(log, i, 0u) &&
		    word_of(log, k, 1u) == word_of(log, i, 1u)) {
			return true;
		}
	}
	return false;
}

/* 13 ("the table values as they are at that moment"): one TABLE_SET for each entry the level set, its last value. */
static const char *check_values(const klive *l, const klive_log *play, const start_ranges *g)
{
	size_t want = 0u;
	size_t got = 0u;
	size_t i;

	for (i = g->live_from; i < g->live_to; i++) {
		size_t j;
		bool found = false;

		if (l->log->ev[i].kind != KPNP_CEV_TABLE_SET || set_again(l->log, i, g->live_to)) {
			continue;
		}
		want++;
		for (j = g->play_from; j < g->play_to && !found; j++) {
			found = play->ev[j].kind == KPNP_CEV_TABLE_SET && same_event(l->log, i, play, j);
		}
		if (!found) {
			return fail("entry %llu of table %llu is not in the start set with its last value", word_of(l->log, i, 1u),
			            word_of(l->log, i, 0u), 0u);
		}
	}
	for (i = g->play_from; i < g->play_to; i++) {
		got += play->ev[i].kind == KPNP_CEV_TABLE_SET ? 1u : 0u;
	}
	return got == want ? NULL : fail("the start set has %llu table entries, the level set %llu", got, want, 0u);
}

/* 4.6: the interval v the live client was last given, as it holds it in the level the recording started in. "At
   every LEVEL it reads the value again, from the value as sent, with the tick length of that level", as the next
   whole number of ticks when v is not one. v is the value as sent: the server sends a whole number of ticks of its
   level ("The server MUST use a whole number of ticks of the level"), and this pair's server sends one only before
   a snapshot of the client's level, which the client reads in that level (stream 0 keeps its order). Before any
   LEVEL the client keeps v. */
static uint64_t held_interval(const klive *l, const start_ranges *g, uint64_t v)
{
	uint64_t tick;
	uint64_t n;

	if (l->rec_level == 0u || g->live_from >= l->rec_from || l->log->ev[g->live_from].kind != KPNP_CEV_LEVEL) {
		return v;
	}
	tick = word_of(l->log, g->live_from, 1u);
	if (tick == 0u || tick == NO_SNAP) {
		return v;
	}
	n = v / tick + (v % tick != 0u ? 1u : 0u);
	return (n == 0u ? 1u : n) * tick;
}

/* 13, 4.6: one PARAM when the live client was given one before the start, carrying the rate when one it was given
   carried a rate and the interval likewise, each the last given, the interval as the client holds it in the level
   the recording started in (held_interval); none otherwise. */
static const char *check_param(const klive *l, const klive_log *play, const start_ranges *g)
{
	uint64_t want[4] = {0u, 0u, 0u, 0u}; /* rate, interval, has_rate, has_snap_interval */
	size_t given = 0u;
	size_t at = SIZE_MAX;
	size_t n = 0u;
	size_t i;
	size_t w;

	for (i = 0u; i < l->rec_from; i++) {
		if (l->log->ev[i].kind != KPNP_CEV_PARAM) {
			continue;
		}
		given++;
		for (w = 0u; w < 2u; w++) {
			if (word_of(l->log, i, 2u + w) != 0u) {
				want[w] = word_of(l->log, i, w);
				want[2u + w] = 1u;
			}
		}
	}
	if (want[3] != 0u) {
		want[1] = held_interval(l, g, want[1]);
	}
	for (i = g->play_from; i < g->play_to; i++) {
		if (play->ev[i].kind == KPNP_CEV_PARAM) {
			n++;
			at = i;
		}
	}
	if (n != (given != 0u ? 1u : 0u)) {
		return fail("the start set has %llu PARAM events; the live client was given %llu", n, given, 0u);
	}
	for (w = 0u; w < 4u && n != 0u; w++) {
		if (word_of(play, at, w) != want[w]) {
			return fail("the start set's PARAM has %llu in its word %llu; the live client holds %llu", word_of(play, at, w),
			            w, want[w]);
		}
	}
	return NULL;
}

/* The start set of the player's events 1 to 1 + pre. */
static const char *check_start_set(const klive *l, const klive_log *play, size_t pre)
{
	static const uint32_t declared[] = {KPNP_CEV_LEVEL,    KPNP_CEV_TABLE,     KPNP_CEV_CLASS,
	                                    KPNP_CEV_BASELINE, KPNP_CEV_FILE_WANT, KPNP_CEV_READY};
	start_ranges g;
	const char *why = NULL;
	size_t i;

	g.live_from = l->rec_from;
	g.live_to = l->rec_from;
	g.play_from = 1u;
	g.play_to = 1u + pre;
	for (i = 0u; i < l->rec_from && l->rec_level != 0u; i++) {
		g.live_from = l->log->ev[i].kind == KPNP_CEV_LEVEL ? i : g.live_from;
	}
	for (i = 0u; i < sizeof declared / sizeof declared[0] && why == NULL; i++) {
		why = check_declared(l, play, &g, declared[i]);
	}
	if (why == NULL) {
		why = check_values(l, play, &g);
	}
	if (why == NULL) {
		why = check_param(l, play, &g);
	}
	for (i = g.play_from; i < g.play_to && why == NULL; i++) {
		uint32_t k = play->ev[i].kind;

		if (k == KPNP_CEV_SNAPSHOT || k == KPNP_CEV_EVENT || k == KPNP_CEV_GAME_BYTES || k == KPNP_CEV_CLOSED) {
			why = fail("start set event %llu is of kind %llu", i, k, 0u);
		}
	}
	return why;
}

/* The record events the live client dropped while recording (l->drops), which a player gives; the player's own
   drops are of the same events. */
static uint64_t live_drops(const klive *l)
{
	uint64_t n = 0u;
	size_t i;

	for (i = 0u; i < l->drop_n; i++) {
		n += l->drops[i].n;
	}
	return n;
}

/* Whether the player's event j can be one the live client dropped in the datagram of live event i: a record event,
   with one of that datagram's drops left (left[], per drop). */
static bool dropped_live(const klive *l, size_t i, const klive_log *play, size_t j, uint64_t *left)
{
	size_t d;

	if (play->ev[j].kind != KPNP_CEV_EVENT) {
		return false;
	}
	for (d = 0u; d < l->drop_n; d++) {
		if (l->drops[d].from <= i && i < l->drops[d].to && left[d] != 0u) {
			left[d]--;
			return true;
		}
	}
	return false;
}

/* The player's events from 1 + pre against the live events of g_want (nl of them), the extra record events taken
   where the live client dropped them; how many were taken in *extra. */
static const char *check_played(const klive *l, const klive_log *play, size_t pre, size_t nl, uint64_t *extra)
{
	static uint64_t left[KLIVE_DROPS];
	size_t j = 1u + pre;
	size_t i;

	*extra = 0u;
	for (i = 0u; i < l->drop_n; i++) {
		left[i] = l->drops[i].n;
	}
	for (i = 0u; i < nl; i++) {
		uint64_t t = l->log->ev[g_want[i]].time_us - l->rec_start_us;

		while (j + 1u < play->n && !same_event(l->log, g_want[i], play, j) &&
		       dropped_live(l, g_want[i], play, j, left)) {
			j++;
			(*extra)++;
		}
		if (j + 1u >= play->n || !same_event(l->log, g_want[i], play, j)) {
			return fail("live event %llu and player event %llu differ, kind %llu", g_want[i], j, l->log->ev[g_want[i]].kind);
		}
		if (play->ev[j].time_us != t) {
			return fail("player event %llu has demo_time %llu, %llu after the start live", j, play->ev[j].time_us, t);
		}
		j++;
	}
	if (j + 1u != play->n) {
		return fail("the player gave %llu events more than the live client", play->n - 1u - j, 0u, 0u);
	}
	return NULL;
}

const char *klive_judge(const klive *l, const klive_log *play, const klive_play_end *end, unsigned flags)
{
	const char *why = check_shape(l, play, end, flags);
	uint64_t drops = live_drops(l);
	uint64_t gave = drops >= end->dropped ? drops - end->dropped : 0u;
	uint64_t extra = 0u;
	size_t nl;
	size_t np;
	size_t pre;

	if (why != NULL) {
		return why;
	}
	np = play->n - 2u; /* events between CONNECTED and CLOSED */
	nl = live_wanted(l);
	if (np < nl + gave) {
		return fail("the live client gave %llu events after the start, the player %llu (it dropped %llu)", nl, np,
		            end->dropped);
	}
	pre = np - nl - (size_t)gave;
	why = check_start_set(l, play, pre);
	if (why == NULL) {
		why = check_played(l, play, pre, nl, &extra);
	}
	if (why == NULL && (end->dropped != l->dropped_to - l->dropped_from - extra || extra != gave)) {
		why = fail("events_dropped: live %llu, player %llu, the player gave %llu of the live drops",
		           l->dropped_to - l->dropped_from, end->dropped, extra);
	}
	return why;
}

size_t klive_start_set(const klive *l, const klive_log *play)
{
	uint64_t drops = live_drops(l);
	uint64_t gave = drops >= play->end.dropped ? drops - play->end.dropped : 0u;
	size_t played = play->n >= 2u ? play->n - 2u : 0u;
	size_t live = live_wanted(l) + (size_t)gave;

	return played >= live ? played - live : 0u;
}

/* ---- the parts ---- */

/* A SNAP of the file: its part, and the record of kind 4 it is in (its index, its count of messages, its time). */
typedef struct file_part {
	klive_part p;
	size_t record;
	size_t msgs;
	uint64_t time_us;
} file_part;

/* The messages of a record's body. */
static size_t msg_count(kpnp_span body)
{
	kpnp_frame_iter fi;
	kpnp_msg_view m;
	size_t n = 0u;

	memset(&fi, 0, sizeof fi);
	fi.size = (uint32_t)sizeof fi;
	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	if (kpnp_frame_begin(&fi, body) != KPNP_OK) {
		return 0u;
	}
	while (kpnp_frame_next(&fi, &m) == KPNP_OK) {
		n++;
	}
	return n;
}

/* The SNAP messages of one record of kind 4 (number k of the file) into out from *n. */
static void record_parts(const kpnp_demo_record *r, size_t k, file_part *out, size_t *n, size_t cap)
{
	kpnp_frame_iter fi;
	kpnp_msg_view m;
	size_t msgs = msg_count(r->body);

	memset(&fi, 0, sizeof fi);
	fi.size = (uint32_t)sizeof fi;
	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	if (kpnp_frame_begin(&fi, r->body) != KPNP_OK) {
		return;
	}
	while (kpnp_frame_next(&fi, &m) == KPNP_OK) {
		if (m.type.v == KPNP_MSG_SNAP && *n < cap && part_of(m.body, &out[*n].p)) {
			out[*n].record = k;
			out[*n].msgs = msgs;
			out[*n].time_us = r->time_us;
			(*n)++;
		}
	}
}

/* The SNAP messages of the file's records of kind 4, in file order. */
static size_t file_parts(const klive *l, file_part *out, size_t cap)
{
	kpnp_demo_iter it;
	kpnp_demo_record r;
	size_t n = 0u;

	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	if (kpnp_demo_begin(&it, klive_file(l)) != KPNP_OK) {
		return 0u;
	}
	memset(&r, 0, sizeof r);
	r.size = (uint32_t)sizeof r;
	while (kpnp_demo_next(&it, &r) == KPNP_OK) {
		if (r.kind == 4u) {
			record_parts(&r, (size_t)it.count, out, &n, cap);
		}
	}
	return n;
}

/* The parts of (level, number) the client was given while the recording ran, in order, into out; how many. */
static size_t given_parts(const klive *l, uint64_t level, uint64_t number, uint64_t *out, size_t cap)
{
	size_t k = 0u;
	size_t i;

	for (i = 0u; i < l->part_n; i++) {
		const klive_part *p = &l->parts[i];

		if (p->after_start && p->level == level && p->number == number && k < cap) {
			out[k++] = p->part;
		}
	}
	return k;
}

/* REQ-DEMO-019, -021, -022: the file's parts of one snapshot (indices at[0..n)) against those given: the same order;
   all but the last alone in their record; every record after the first with a time of 0. */
static const char *check_snapshot_parts(const file_part *fp, const size_t *at, size_t n, const uint64_t *given,
	klive_parts_seen *seen)
{
	size_t k;
	bool rising = true;

	for (k = 0u; k < n; k++) {
		const file_part *f = &fp[at[k]];

		if (f->p.part != given[k]) {
			return fail("snapshot %llu: file part %llu at place %llu is not the part the client was given", f->p.number,
			            f->p.part, k);
		}
		if (k + 1u < n && f->msgs != 1u) {
			return fail("snapshot %llu: part %llu, not its last, shares its record with %llu messages", f->p.number,
			            f->p.part, f->msgs);
		}
		if (k != 0u && f->time_us != 0u) {
			return fail("snapshot %llu: the record of part %llu has a time of %llu after the first", f->p.number, f->p.part,
			            f->time_us);
		}
		rising = rising && (k == 0u || f->p.part > fp[at[k - 1u]].p.part);
	}
	seen->compared++;
	seen->multi += n > 1u ? 1u : 0u;
	seen->unordered += rising ? 0u : 1u;
	return NULL;
}

const char *klive_judge_parts(const klive *l, klive_parts_seen *seen)
{
	static file_part fp[KLIVE_PARTS];
	size_t at[KLIVE_PARTS / 8u];
	uint64_t given[KLIVE_PARTS / 8u];
	size_t fn = file_parts(l, fp, KLIVE_PARTS);
	size_t i;

	memset(seen, 0, sizeof *seen);
	for (i = 0u; i < fn; i++) {
		size_t na = 0u;
		size_t nb;
		size_t k;
		const char *why;

		for (k = 0u; k < i && (fp[k].p.number != fp[i].p.number || fp[k].p.level != fp[i].p.level); k++) {
		}
		if (k < i) {
			continue; /* each snapshot once, at its first part in the file */
		}
		for (k = i; k < fn && na < KLIVE_PARTS / 8u; k++) {
			if (fp[k].p.number == fp[i].p.number && fp[k].p.level == fp[i].p.level) {
				at[na++] = k;
			}
		}
		nb = given_parts(l, fp[i].p.level, fp[i].p.number, given, KLIVE_PARTS / 8u);
		if (na != nb) {
			continue; /* a part of it came before the start, or was not kept: not comparable */
		}
		why = check_snapshot_parts(fp, at, na, given, seen);
		if (why != NULL) {
			return why;
		}
	}
	if (seen->compared == 0u) {
		return fail("no snapshot of the file could be compared with the parts the client was given (%llu parts in the "
		            "file, %llu given)",
		            fn, l->part_n, 0u);
	}
	return NULL;
}
