/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The lab mode's datagram counts and capture (esim_lab.h). Every datagram of a KPNP client is looked at where it
   enters a link, with the public codec: the header (kpnp/codec/header.h), the messages (kpnp/codec/frame.h) and the
   first varints of SNAP and INPUT (kpnp/codec/prim.h). What the codec refuses is counted as "other" and listed,
   never trusted. Counts are kept for each client, each direction and each window (the level window of a client,
   the steady window, the whole run); the results file gets their sums and, for each client, the bytes a second.

   A datagram is counted as sent, lost ones included. A message's bytes are its type, its length and its body;
   the header's bytes are kept apart, so that a datagram's bytes are its header and its messages. A datagram of
   a protocol 32 peer is not counted, and such a peer has no window; a connectionless one of a KPNP client (the
   connect words) counts as "other". A message of a type this file has no name for counts as "other" too. The lab
   counts unsealed connections: the header is read as unsealed, so a scenario that seals would count every datagram
   as "other" (no lab scene seals).

   Each datagram's send time is kept by its header sequence, so that its transit is known where it leaves the link
   (esim_lab_arrived): the latency figures take the library's delays less the datagram's own transit.

   Used by: esim_lab.c, through the calls of esim_lab.h. Not part of the library. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esim_lab.h"
#include "esim_repl.h"
#include "kpnp/codec/frame.h"
#include "kpnp/codec/header.h"
#include "kpnp/codec/prim.h"

#define WIRE_WINDOWS 3u
#define WIRE_LEVEL 0u
#define WIRE_STEADY 1u
#define WIRE_RUN 2u
#define WIRE_TYPES 48u /* the types counted by name; the slot after them is "other" */
#define WIRE_SLOTS (WIRE_TYPES + 1u)
#define WIRE_OTHER WIRE_TYPES
#define WIRE_CAUSES 7u
#define WIRE_CAUSE_OTHER 6u
#define WIRE_RING 64u /* snapshot numbers remembered for the "has a base" question */
#define WIRE_LISTED 16u
#define WIRE_UDP_BYTES 28u /* IPv4 and UDP headers */
#define WIRE_SNAP_CAP_MAX 2000000u
#define WIRE_MIX 2u /* the message types counted per snapshot interval in the steady window: EVENT and LEGACY */

typedef struct wcount {
	uint64_t dgs, bytes, header;
	uint64_t cause[WIRE_CAUSES];
	uint64_t type_n[WIRE_SLOTS], type_bytes[WIRE_SLOTS];
} wcount;

typedef struct wtransit {
	uint64_t sent_at; /* the virtual time it entered the link */
	uint32_t us;      /* its first copy's transit; 0: lost */
	uint16_t seq;
	bool valid;
} wtransit;

typedef struct wpeer {
	wcount c[2][WIRE_WINDOWS];
	bool open[WIRE_WINDOWS];
	uint64_t began[WIRE_WINDOWS], dur[WIRE_WINDOWS];
	bool armed;      /* kpnp_server_level was called and the client has not yet taken its level */
	bool seen;       /* ... it has, and the first snapshot (or the first with a base) is awaited */
	bool want_based; /* the first snapshot with a base is awaited */
	uint64_t level_at;
	uint64_t ring_no[WIRE_RING];
	bool ring_based[WIRE_RING];
	uint64_t acc; /* server to client bytes since the newest snapshot's first part */
	uint64_t acc_msgs[WIRE_MIX]; /* ... and its messages of the types WIRE_MIX names */
	bool have_snap;
	bool kpnp;           /* a KPNP client: the only kind counted */
	wtransit *transit[2];
	uint64_t arrived[2]; /* the transit of the newest datagram that left the link each way; UINT64_MAX: not known */
} wpeer;

typedef struct wrefused {
	uint64_t at, len;
	uint32_t dir, peer;
	const char *why;
} wrefused;

struct esim_lab_wire {
	wpeer *peer;
	uint32_t npeers;
	FILE *cap;
	uint32_t cap_peers;
	bool cap_failed;
	uint64_t captured; /* datagrams written to the capture */
	uint32_t mask; /* the transit rings: size less one */
	lab_series rates; /* room for one value a client, used again for each rate written */
	lab_series snap[WIRE_WINDOWS];
	lab_series mix[WIRE_MIX]; /* per snapshot interval of the steady window, the messages of each WIRE_MIX type */
	lab_series level_time, level_based;
	uint64_t refused, connless;
	wrefused listed[WIRE_LISTED];
};

static const char *const TYPE_NAME[WIRE_TYPES] = {
	[KPNP_MSG_PAD] = "PAD",           [KPNP_MSG_STREAM] = "STREAM",     [KPNP_MSG_EVENT] = "EVENT",
	[KPNP_MSG_SNAP] = "SNAP",         [KPNP_MSG_INPUT] = "INPUT",       [KPNP_MSG_CLOSE] = "CLOSE",
	[KPNP_MSG_HELLO] = "HELLO",       [KPNP_MSG_LEVEL] = "LEVEL",       [KPNP_MSG_CLASSDEF] = "CLASSDEF",
	[KPNP_MSG_TABLEDEF] = "TABLEDEF", [KPNP_MSG_TABLESET] = "TABLESET", [KPNP_MSG_BASELINE] = "BASELINE",
	[KPNP_MSG_MANIFEST] = "MANIFEST", [KPNP_MSG_READY] = "READY",       [KPNP_MSG_ENTER] = "ENTER",
	[KPNP_MSG_LEGACY] = "LEGACY",     [KPNP_MSG_COMMAND] = "COMMAND",   [KPNP_MSG_USERINFO] = "USERINFO",
	[KPNP_MSG_FILEREQ] = "FILEREQ",   [KPNP_MSG_FILEDATA] = "FILEDATA", [KPNP_MSG_PARAM] = "PARAM",
	[KPNP_MSG_GAMEDATA] = "GAMEDATA", [KPNP_MSG_CEVENT] = "CEVENT",
};

/* The causes by number: server to client, then client to server (the last, "other", is the same). */
static const char *const CAUSE_S2C[WIRE_CAUSES] = {"close", "snap", "snap_part", "stream", "unit", "ack", "other"};
static const char *const CAUSE_C2S[WIRE_CAUSES] = {"close", "input_cmd", "input_ack", "stream", "ack", "cevent", "other"};
static const char *const WINDOW_NAME[WIRE_WINDOWS] = {"level", "steady", "run"};
static const unsigned MIX_TYPE[WIRE_MIX] = {KPNP_MSG_EVENT, KPNP_MSG_LEGACY};
static const char *const DIR_NAME[2] = {"c2s", "s2c"};

/* ---- one datagram, dissected ---- */

typedef struct dgram {
	wcount d; /* this datagram alone: one datagram, its header, its messages; its cause is set by the caller */
	const char *refused; /* why the codec refused it, or NULL */
	bool connless, close, snap, snap0, stream, unit, input, input_cmd, cevent, snap_based;
	uint64_t snap_number;
	uint64_t nmsg;
	uint16_t seq;
} dgram;

static unsigned slot_of(uint64_t t)
{
	return t < WIRE_TYPES && TYPE_NAME[t] != NULL ? (unsigned)t : WIRE_OTHER;
}

/* The first n varints of a body; how many were read. */
static size_t read_varints(kpnp_span body, uint64_t *v, size_t n)
{
	size_t used = 0u;
	size_t i;

	for (i = 0u; i < n; i++) {
		size_t k = 0u;

		if (kpnp_varint_decode(kpnp_span_of(body.p + used, body.n - used), &v[i], &k) != KPNP_OK) {
			break;
		}
		used += k;
	}
	return i;
}

/* What a message of the datagram says about its kind, and the fields the lab keeps; false when its body is cut
   short before them. */
static bool note_message(dgram *g, uint64_t type, kpnp_span body)
{
	uint64_t v[5] = {0u, 0u, 0u, 0u, 0u};

	switch (type) {
	case KPNP_MSG_CLOSE: g->close = true; break;
	case KPNP_MSG_STREAM: g->stream = true; break;
	case KPNP_MSG_EVENT:
	case KPNP_MSG_LEGACY:
	case KPNP_MSG_GAMEDATA: g->unit = true; break;
	case KPNP_MSG_CEVENT: g->cevent = true; break;
	case KPNP_MSG_SNAP:
		g->snap = true;
		if (read_varints(body, v, 5u) < 5u) {
			return false;
		}
		if ((v[4] >> 1) == 0u) {
			g->snap0 = true;
			g->snap_number = v[1];
			g->snap_based = v[2] != 0u;
		}
		break;
	case KPNP_MSG_INPUT:
		g->input = true;
		if (read_varints(body, v, 4u) < 4u) {
			return false;
		}
		g->input_cmd = g->input_cmd || v[3] != 0u;
		break;
	default: break;
	}
	return true;
}

/* A datagram the codec refused, or that is not KPNP's: all of it, as one message of the type "other". */
static void as_other(dgram *g, uint64_t n, const char *why)
{
	memset(&g->d, 0, sizeof g->d);
	g->d.dgs = 1u;
	g->d.bytes = n;
	g->d.type_n[WIRE_OTHER] = 1u;
	g->d.type_bytes[WIRE_OTHER] = n;
	g->close = g->snap = g->snap0 = g->stream = g->unit = g->input = g->input_cmd = g->cevent = false;
	g->nmsg = 1u;
	g->refused = why;
}

static void walk(dgram *g, kpnp_span msgs)
{
	kpnp_frame_iter it;
	kpnp_msg_view m;
	size_t before = msgs.n;

	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	if (kpnp_frame_begin(&it, msgs) != KPNP_OK) {
		as_other(g, g->d.bytes, "framing");
		return;
	}
	memset(&m, 0, sizeof m);
	m.size = (uint32_t)sizeof m;
	while (kpnp_frame_next(&it, &m) == KPNP_OK) {
		unsigned slot = slot_of(m.type.v);

		g->d.type_n[slot]++;
		g->d.type_bytes[slot] += before - it.rest.n;
		g->nmsg++;
		before = it.rest.n;
		if (!note_message(g, m.type.v, m.body)) {
			as_other(g, g->d.bytes, "body");
			return;
		}
	}
}

static void dissect(const uint8_t *b, size_t n, dgram *g)
{
	kpnp_header h;
	size_t hl = 0u;
	size_t count = 0u;

	memset(g, 0, sizeof *g);
	g->d.dgs = 1u;
	g->d.bytes = n;
	if (n >= 4u && b[0] == 0xFFu && b[1] == 0xFFu && b[2] == 0xFFu && b[3] == 0xFFu) {
		g->connless = true;
		as_other(g, n, NULL);
		return;
	}
	memset(&h, 0, sizeof h);
	h.size = (uint32_t)sizeof h;
	if (kpnp_header_decode(kpnp_span_of(b, n), false, &h, &hl) != KPNP_OK) {
		as_other(g, n, "header");
		return;
	}
	if (kpnp_frame_check(kpnp_span_of(b + hl, n - hl), &count) != KPNP_OK) {
		as_other(g, n, "framing");
		return;
	}
	g->seq = h.seq.v;
	g->d.header = hl;
	walk(g, kpnp_span_of(b + hl, n - hl));
}

/* The cause of a datagram to a client: the first of the lists of results-schema.md that applies. */
static unsigned cause_s2c(const dgram *g)
{
	if (g->snap) {
		return g->snap0 ? 1u : 2u;
	}
	if (g->stream && !g->unit) {
		return 3u;
	}
	return g->unit ? 4u : (g->nmsg == 0u ? 5u : WIRE_CAUSE_OTHER);
}

/* ... and to the server. */
static unsigned cause_c2s(const dgram *g)
{
	if (g->input_cmd) {
		return 1u;
	}
	if (g->input && g->nmsg == 1u) {
		return 2u;
	}
	if (g->stream) {
		return 3u;
	}
	if (g->nmsg == 0u) {
		return 4u;
	}
	return g->cevent ? 5u : WIRE_CAUSE_OTHER;
}

static unsigned cause_of(uint32_t dir, const dgram *g)
{
	if (g->refused != NULL || g->connless) {
		return WIRE_CAUSE_OTHER;
	}
	if (g->close) {
		return 0u;
	}
	return dir == 1u ? cause_s2c(g) : cause_c2s(g);
}

/* ---- counters and windows ---- */

static void add_count(wcount *to, const wcount *from)
{
	size_t i;

	to->dgs += from->dgs;
	to->bytes += from->bytes;
	to->header += from->header;
	for (i = 0u; i < WIRE_CAUSES; i++) {
		to->cause[i] += from->cause[i];
	}
	for (i = 0u; i < WIRE_SLOTS; i++) {
		to->type_n[i] += from->type_n[i];
		to->type_bytes[i] += from->type_bytes[i];
	}
}

static void open_window(wpeer *p, unsigned win, uint64_t now)
{
	if (!p->open[win]) {
		p->open[win] = true;
		p->began[win] = now;
	}
}

static void close_window(wpeer *p, unsigned win, uint64_t now)
{
	if (p->open[win]) {
		p->open[win] = false;
		p->dur[win] += now - p->began[win];
	}
}

static void note_refused(struct esim_lab_wire *wr, const esim_world *w, uint32_t peer, uint32_t dir, const dgram *g)
{
	if (g->connless) {
		wr->connless++;
	} else if (g->refused != NULL) {
		if (wr->refused < WIRE_LISTED) {
			wrefused *r = &wr->listed[wr->refused];

			r->at = w->now;
			r->len = g->d.bytes;
			r->dir = dir;
			r->peer = peer;
			r->why = g->refused;
		}
		wr->refused++;
	}
}

/* The EVENT and LEGACY messages of an interval that ends now, in the steady window, and the count of the next. */
static void mix_interval(struct esim_lab_wire *wr, wpeer *p, const dgram *g, bool ends)
{
	unsigned k;

	for (k = 0u; k < WIRE_MIX; k++) {
		if (ends && p->have_snap && p->open[WIRE_STEADY]) {
			lab_series_add(&wr->mix[k], p->acc_msgs[k]);
		}
		p->acc_msgs[k] = (ends ? 0u : p->acc_msgs[k]) + g->d.type_n[MIX_TYPE[k]];
	}
}

/* A snapshot's first part ends the interval of the one before, in each window open; the bytes of an interval
   are all the server sent the client from one first part to the next. */
static void snapshot_interval(struct esim_lab_wire *wr, wpeer *p, const dgram *g)
{
	unsigned win;

	mix_interval(wr, p, g, g->snap0);
	if (g->snap0) {
		for (win = 0u; win < WIRE_WINDOWS && p->have_snap; win++) {
			if (p->open[win]) {
				lab_series_add(&wr->snap[win], p->acc);
			}
		}
		p->have_snap = true;
		p->acc = 0u;
		p->ring_no[g->snap_number % WIRE_RING] = g->snap_number;
		p->ring_based[g->snap_number % WIRE_RING] = g->snap_based;
	}
	if (p->have_snap) {
		p->acc += g->d.bytes;
	}
}

static void note_transit(wpeer *p, uint32_t dir, const dgram *g, const esim_world *w, const sim_link_out *o)
{
	wtransit *t = p->transit[dir];
	uint64_t us = 0u;

	if (t == NULL || g->refused != NULL || g->connless) {
		return;
	}
	t += g->seq & w->wire->mask;
	if (o != NULL && o->fate == SIM_FATE_ARRIVES) {
		uint64_t first = o->copies > 1u && o->at[1] < o->at[0] ? o->at[1] : o->at[0];

		us = first > w->now ? first - w->now : 0u;
	}
	t->us = us > UINT32_MAX ? UINT32_MAX : (uint32_t)us;
	t->sent_at = w->now;
	t->seq = g->seq;
	t->valid = true;
}

/* ---- the capture ---- */

static void capture(esim_world *w, uint32_t peer, uint32_t dir, const uint8_t *b, size_t n)
{
	static const char HEX[] = "0123456789abcdef";
	struct esim_lab_wire *wr = w->wire;
	char buf[512];
	size_t i = 0u;

	if (wr->cap == NULL || peer >= wr->cap_peers) {
		return;
	}
	if (fprintf(wr->cap, "%llu %s %u %llu ", (unsigned long long)w->now, dir == 0u ? "c>s" : "s>c", (unsigned)peer,
		    (unsigned long long)n) < 0) {
		wr->cap_failed = true;
	}
	wr->captured++;
	while (i < n) {
		size_t k = 0u;

		while (i < n && k + 2u <= sizeof buf) {
			buf[k++] = HEX[b[i] >> 4];
			buf[k++] = HEX[b[i] & 15u];
			i++;
		}
		if (fwrite(buf, 1u, k, wr->cap) != k) {
			wr->cap_failed = true;
		}
	}
	if (fputc('\n', wr->cap) == EOF) {
		wr->cap_failed = true;
	}
}

/* The capture's last line, which says how many datagrams it holds (a reader that misses it has a capture cut
   short); a capture not written in full fails the run (esim_lab_wire_failed). */
static void capture_end(struct esim_lab_wire *wr)
{
	if (wr->cap == NULL) {
		return;
	}
	if (fprintf(wr->cap, "# end %llu\n", (unsigned long long)wr->captured) < 0 || fflush(wr->cap) != 0) {
		wr->cap_failed = true;
	}
	if (wr->cap_failed) {
		(void)fprintf(stderr, "kpnp-esim: lab: the capture file could not be written\n");
	}
	if (fclose(wr->cap) != 0) {
		wr->cap_failed = true;
	}
	wr->cap = NULL;
}

/* ---- creation ---- */

/* The tick in microseconds, 1000 when the scenario has none. */
static uint64_t tick_or_ms(uint64_t tick_us)
{
	return tick_us == 0u ? 1000u : tick_us;
}

/* The highest frame rate of the scenario's clients. */
static uint64_t fps_max(const esim_world *w)
{
	uint64_t most = 0u;
	uint32_t i;

	for (i = 0u; i < w->sc->npeers; i++) {
		most = w->sc->peer[i].fps > most ? w->sc->peer[i].fps : most;
	}
	return most;
}

/* Datagrams one way in 2 s, four for each tick or client frame (the larger rate), as a power of two. */
static uint32_t ring_size(const esim_world *w, uint64_t tick_us)
{
	uint64_t per_sec = UINT64_C(1000000) / tick_or_ms(tick_us);
	uint64_t want = (per_sec > fps_max(w) ? per_sec : fps_max(w)) * 2u * 4u;
	uint32_t p = 256u;

	while (p < want && p < 16384u) {
		p <<= 1u;
	}
	return p;
}

/* Snapshots one window can hold: a client a tick, at most, over the run (bounded; a series that fills counts
   what it dropped). */
static uint64_t snap_est(const esim_world *w, uint64_t tick_us)
{
	uint64_t per_client = w->sc->run_until / tick_or_ms(tick_us) + 2u;

	return per_client * (w->sc->npeers == 0u ? 1u : w->sc->npeers);
}

/* The series, reserved once; one that would pass WIRE_SNAP_CAP_MAX keeps every k-th value (lab_series_reserve_for). */
static bool reserve_series(struct esim_lab_wire *wr, const esim_world *w, uint64_t tick_us)
{
	size_t levels = (size_t)w->sc->npeers * 64u + 256u;
	uint64_t est = snap_est(w, tick_us);
	size_t cap = est > WIRE_SNAP_CAP_MAX ? WIRE_SNAP_CAP_MAX : (size_t)est;
	bool ok = true;
	unsigned k;

	for (k = 0u; k < WIRE_MIX; k++) {
		ok = ok && lab_series_reserve_for(&wr->mix[k], cap, est);
	}
	return ok && lab_series_reserve(&wr->snap[WIRE_LEVEL], levels * 8u) &&
	       lab_series_reserve_for(&wr->snap[WIRE_STEADY], cap, est) &&
	       lab_series_reserve_for(&wr->snap[WIRE_RUN], cap, est) && lab_series_reserve(&wr->level_time, levels) &&
	       lab_series_reserve(&wr->level_based, levels) &&
	       lab_series_reserve(&wr->rates, wr->npeers == 0u ? 1u : wr->npeers);
}

static bool make_rings(struct esim_lab_wire *wr, const esim_world *w, uint64_t tick_us)
{
	uint32_t i, d;

	wr->mask = ring_size(w, tick_us) - 1u;
	for (i = 0u; i < wr->npeers; i++) {
		for (d = 0u; d < 2u; d++) {
			wr->peer[i].transit[d] = calloc((size_t)wr->mask + 1u, sizeof(wtransit));
			if (wr->peer[i].transit[d] == NULL) {
				return false;
			}
		}
	}
	return true;
}

static bool open_capture(struct esim_lab_wire *wr, const esim_lab_cfg *cfg)
{
	if (cfg->capture_path == NULL) {
		return true;
	}
	wr->cap = fopen(cfg->capture_path, "wb"); /* binary: the lines end in LF on every host */
	wr->cap_peers = cfg->capture_peers;
	return wr->cap != NULL && fprintf(wr->cap, "# kpnp-lab-capture/1\n") > 0;
}

bool esim_lab_wire_create(esim_world *w, const esim_lab_cfg *cfg)
{
	struct esim_lab_wire *wr;
	uint64_t tick_us;
	uint32_t i;

	if (w == NULL || cfg == NULL || w->sc == NULL) {
		return false;
	}
	wr = calloc(1u, sizeof *wr);
	if (wr == NULL) {
		return false;
	}
	w->wire = wr;
	wr->npeers = w->sc->npeers;
	wr->peer = calloc(wr->npeers == 0u ? 1u : wr->npeers, sizeof *wr->peer);
	tick_us = w->repl != NULL ? w->repl->tick_us : 0u;
	if (wr->peer == NULL || !make_rings(wr, w, tick_us) || !reserve_series(wr, w, tick_us) || !open_capture(wr, cfg)) {
		esim_lab_wire_destroy(w);
		return false;
	}
	for (i = 0u; i < wr->npeers; i++) {
		wr->peer[i].kpnp = w->sc->peer[i].kind == ESIM_PEER_KPNP;
		wr->peer[i].arrived[0] = UINT64_MAX;
		wr->peer[i].arrived[1] = UINT64_MAX;
		if (wr->peer[i].kpnp) {
			open_window(&wr->peer[i], WIRE_RUN, 0u);
		}
	}
	return true;
}

void esim_lab_wire_destroy(esim_world *w)
{
	struct esim_lab_wire *wr;
	unsigned i;

	if (w == NULL || w->wire == NULL) {
		return;
	}
	wr = w->wire;
	if (wr->cap != NULL) {
		(void)fclose(wr->cap);
	}
	for (i = 0u; wr->peer != NULL && i < wr->npeers; i++) {
		free(wr->peer[i].transit[0]);
		free(wr->peer[i].transit[1]);
	}
	for (i = 0u; i < WIRE_WINDOWS; i++) {
		lab_series_free(&wr->snap[i]);
	}
	for (i = 0u; i < WIRE_MIX; i++) {
		lab_series_free(&wr->mix[i]);
	}
	lab_series_free(&wr->level_time);
	lab_series_free(&wr->level_based);
	lab_series_free(&wr->rates);
	free(wr->peer);
	free(wr);
	w->wire = NULL;
}

/* ---- the hooks ---- */

void esim_lab_sent(esim_world *w, uint32_t peer, uint32_t dir, const uint8_t *b, size_t n, const sim_link_out *o)
{
	struct esim_lab_wire *wr;
	wpeer *p;
	dgram g;
	unsigned win;

	if (w == NULL || w->wire == NULL || b == NULL || dir > 1u || peer >= w->wire->npeers || !w->wire->peer[peer].kpnp) {
		return;
	}
	wr = w->wire;
	p = &wr->peer[peer];
	dissect(b, n, &g);
	g.d.cause[cause_of(dir, &g)] = 1u;
	note_refused(wr, w, peer, dir, &g);
	for (win = 0u; win < WIRE_WINDOWS; win++) {
		if (p->open[win]) {
			add_count(&p->c[dir][win], &g.d);
		}
	}
	if (dir == 1u) {
		snapshot_interval(wr, p, &g);
	}
	note_transit(p, dir, &g, w, o);
	capture(w, peer, dir, b, n);
}

void esim_lab_arrived(esim_world *w, uint32_t peer, uint32_t dir, const uint8_t *b, size_t n)
{
	wpeer *p;
	kpnp_header h;
	size_t hl = 0u;
	const wtransit *t;

	if (w == NULL || w->wire == NULL || b == NULL || dir > 1u || peer >= w->wire->npeers || !w->wire->peer[peer].kpnp) {
		return;
	}
	p = &w->wire->peer[peer];
	p->arrived[dir] = UINT64_MAX;
	memset(&h, 0, sizeof h);
	h.size = (uint32_t)sizeof h;
	if (p->transit[dir] == NULL || kpnp_header_decode(kpnp_span_of(b, n), false, &h, &hl) != KPNP_OK) {
		return; /* a connectionless datagram or one the codec refuses has no sequence: no transit */
	}
	t = &p->transit[dir][h.seq.v & w->wire->mask];
	if (t->valid && t->seq == h.seq.v && w->now >= t->sent_at) {
		p->arrived[dir] = w->now - t->sent_at;
	}
}

uint64_t esim_lab_wire_arrived(const esim_world *w, uint32_t peer, uint32_t dir)
{
	if (w == NULL || w->wire == NULL || dir > 1u || peer >= w->wire->npeers) {
		return UINT64_MAX;
	}
	return w->wire->peer[peer].arrived[dir];
}

bool esim_lab_wire_failed(const esim_world *w)
{
	return w != NULL && w->wire != NULL && w->wire->cap_failed;
}

uint64_t esim_lab_wire_transit(const esim_world *w, uint32_t peer, uint32_t dir, uint16_t seq)
{
	const struct esim_lab_wire *wr;
	const wtransit *t;

	if (w == NULL || w->wire == NULL || dir > 1u || peer >= w->wire->npeers) {
		return 0u;
	}
	wr = w->wire;
	if (wr->peer[peer].transit[dir] == NULL) {
		return 0u;
	}
	t = &wr->peer[peer].transit[dir][seq & wr->mask];
	return t->valid && t->seq == seq ? t->us : 0u;
}

static bool is_based(const wpeer *p, uint64_t number)
{
	return p->ring_no[number % WIRE_RING] == number && p->ring_based[number % WIRE_RING];
}

void esim_lab_wire_client_event(esim_world *w, uint32_t peer, const kpnp_client_event *ev)
{
	struct esim_lab_wire *wr;
	wpeer *p;

	if (w == NULL || w->wire == NULL || ev == NULL || peer >= w->wire->npeers) {
		return;
	}
	wr = w->wire;
	p = &wr->peer[peer];
	if (ev->kind == KPNP_CEV_LEVEL && p->armed) {
		p->armed = false;
		p->seen = true;
	} else if (ev->kind == KPNP_CEV_SNAPSHOT && p->seen) {
		if (p->open[WIRE_LEVEL]) {
			close_window(p, WIRE_LEVEL, w->now);
			lab_series_add(&wr->level_time, w->now - p->level_at);
		}
		if (p->want_based && is_based(p, ev->u.snapshot.number.v)) {
			lab_series_add(&wr->level_based, w->now - p->level_at);
			p->want_based = false;
		}
		p->seen = p->want_based;
	}
}

/* A level window begins; one still open (a level begun again before its first snapshot, as across an outage)
   ends without a time and starts anew. */
static void begin_level(wpeer *p, uint64_t now)
{
	close_window(p, WIRE_LEVEL, now);
	open_window(p, WIRE_LEVEL, now);
	p->level_at = now;
	p->armed = true;
	p->seen = false;
	p->want_based = true;
}

void esim_lab_wire_window(esim_world *w, uint32_t peer, esim_window which)
{
	struct esim_lab_wire *wr;
	uint32_t i;

	if (w == NULL || w->wire == NULL) {
		return;
	}
	wr = w->wire;
	for (i = 0u; i < wr->npeers; i++) {
		wpeer *p = &wr->peer[i];

		if ((peer != ESIM_LAB_SERVER && peer != i) || !p->kpnp) {
			continue;
		}
		if (which == ESIM_WIN_LEVEL) {
			begin_level(p, w->now);
		} else if (which == ESIM_WIN_STEADY) {
			open_window(p, WIRE_STEADY, w->now);
		} else if (which == ESIM_WIN_SETTLE) {
			/* the window ends where the engines stopped, even when this call comes later in the turn */
			close_window(p, WIRE_STEADY, w->repl != NULL && w->repl->stop_at < w->now ? w->repl->stop_at : w->now);
		} else {
			close_window(p, WIRE_LEVEL, w->now);
			close_window(p, WIRE_STEADY, w->now);
			close_window(p, WIRE_RUN, w->now);
		}
	}
	if (which == ESIM_WIN_END) {
		capture_end(wr);
	}
}

/* ---- the results file ---- */

static void put_counts(lab_json *j, const wcount *c)
{
	unsigned t;

	lab_json_object(j, "by_type");
	for (t = 0u; t < WIRE_SLOTS; t++) {
		if (c->type_n[t] != 0u) {
			lab_json_object(j, t < WIRE_TYPES ? TYPE_NAME[t] : "other");
			lab_json_u64(j, "count", c->type_n[t]);
			lab_json_u64(j, "bytes", c->type_bytes[t]);
			lab_json_end(j);
		}
	}
	lab_json_end(j);
}

typedef enum wunit { WU_BYTES, WU_WIRE, WU_DGS } wunit;

/* A second's worth of each client in a window: its bytes, its bytes with 28 more for each datagram, or its
   datagrams, over its own time in the window; as a summary over the clients that have a time, and the client with
   the most. */
static void put_rates(lab_json *j, const char *key, struct esim_lab_wire *wr, unsigned dir, unsigned win,
	wunit unit)
{
	lab_series *s = &wr->rates;
	lab_summary sum;
	uint64_t worst = 0u, best = 0u;
	uint32_t i;

	lab_series_clear(s);
	for (i = 0u; i < wr->npeers; i++) {
		const wpeer *p = &wr->peer[i];
		uint64_t us = p->dur[win];
		const wcount *c = &p->c[dir][win];
		uint64_t n = unit == WU_DGS ? c->dgs : c->bytes + (unit == WU_WIRE ? WIRE_UDP_BYTES * c->dgs : 0u);
		uint64_t r;

		if (us == 0u) {
			continue;
		}
		r = n * UINT64_C(1000000) / us;
		if (s->n == 0u || r > best) {
			best = r;
			worst = i;
		}
		lab_series_add(s, r);
	}
	lab_series_summary(s, &sum);
	lab_json_object(j, key);
	lab_json_u64(j, "n", sum.n);
	lab_json_u64(j, "sum", sum.sum);
	lab_json_u64(j, "min", sum.min);
	lab_json_u64(j, "median", sum.median);
	lab_json_u64(j, "p90", sum.p90);
	lab_json_u64(j, "p99", sum.p99);
	lab_json_u64(j, "max", sum.max);
	lab_json_u64(j, "worst_client", worst);
	lab_json_end(j);
}

static void sum_peers(const struct esim_lab_wire *wr, unsigned dir, unsigned win, wcount *tot)
{
	uint32_t i;

	memset(tot, 0, sizeof *tot);
	for (i = 0u; i < wr->npeers; i++) {
		add_count(tot, &wr->peer[i].c[dir][win]);
	}
}

/* The EVENT and LEGACY messages of each snapshot interval of the steady window, by type name. */
static void put_mix(lab_json *j, struct esim_lab_wire *wr)
{
	lab_summary sum;
	unsigned k;

	lab_json_object(j, "messages_per_snapshot");
	for (k = 0u; k < WIRE_MIX; k++) {
		lab_series_summary(&wr->mix[k], &sum);
		lab_json_summary(j, TYPE_NAME[MIX_TYPE[k]], &sum);
	}
	lab_json_end(j);
}

static void put_bytes(lab_json *j, struct esim_lab_wire *wr, unsigned dir, unsigned win)
{
	wcount tot;
	lab_summary sum;

	sum_peers(wr, dir, win, &tot);
	lab_json_object(j, WINDOW_NAME[win]);
	lab_json_u64(j, "total", tot.bytes);
	put_rates(j, "per_second", wr, dir, win, WU_BYTES);
	put_rates(j, "wire_per_second", wr, dir, win, WU_WIRE);
	if (dir == 1u) {
		lab_series_summary(&wr->snap[win], &sum);
		lab_json_summary(j, "per_snapshot", &sum);
	}
	if (dir == 1u && win == WIRE_STEADY) {
		put_mix(j, wr);
	}
	lab_json_u64(j, "header", tot.header);
	put_counts(j, &tot);
	lab_json_end(j);
}

/* The clients' time in a window, summed, and how many have a time in it: the divisor that makes a count a rate. */
static void window_time(const struct esim_lab_wire *wr, unsigned win, uint64_t *us, uint64_t *clients)
{
	uint32_t i;

	*us = 0u;
	*clients = 0u;
	for (i = 0u; i < wr->npeers; i++) {
		*us += wr->peer[i].dur[win];
		*clients += wr->peer[i].dur[win] != 0u ? 1u : 0u;
	}
}

static void put_datagrams(lab_json *j, struct esim_lab_wire *wr, unsigned dir, unsigned win)
{
	wcount tot;
	const char *const *names = dir == 1u ? CAUSE_S2C : CAUSE_C2S;
	uint64_t us, clients;
	unsigned c;

	sum_peers(wr, dir, win, &tot);
	window_time(wr, win, &us, &clients);
	lab_json_object(j, WINDOW_NAME[win]);
	lab_json_u64(j, "total", tot.dgs);
	lab_json_u64(j, "window_us", us);
	lab_json_u64(j, "clients", clients);
	put_rates(j, "per_second", wr, dir, win, WU_DGS);
	lab_json_object(j, "by_cause");
	for (c = 0u; c < WIRE_CAUSES; c++) {
		lab_json_u64(j, names[c], tot.cause[c]);
	}
	lab_json_end(j);
	lab_json_end(j);
}

static void put_refused(lab_json *j, const struct esim_lab_wire *wr)
{
	uint64_t i;

	lab_json_object(j, "refused");
	lab_json_u64(j, "count", wr->refused);
	lab_json_u64(j, "connectionless", wr->connless);
	lab_json_array(j, "listed");
	for (i = 0u; i < wr->refused && i < WIRE_LISTED; i++) {
		lab_json_object(j, NULL);
		lab_json_u64(j, "time_us", wr->listed[i].at);
		lab_json_str(j, "dir", DIR_NAME[wr->listed[i].dir]);
		lab_json_u64(j, "peer", wr->listed[i].peer);
		lab_json_u64(j, "len", wr->listed[i].len);
		lab_json_str(j, "why", wr->listed[i].why);
		lab_json_end(j);
	}
	lab_json_end(j);
	lab_json_end(j);
}

static void put_by_direction(lab_json *j, struct esim_lab_wire *wr, bool datagrams)
{
	unsigned win, dir;

	for (dir = 2u; dir-- > 0u;) {
		lab_json_object(j, DIR_NAME[dir]);
		for (win = 0u; win < WIRE_WINDOWS; win++) {
			if (datagrams) {
				put_datagrams(j, wr, dir, win);
			} else {
				put_bytes(j, wr, dir, win);
			}
		}
		lab_json_end(j);
	}
}

void esim_lab_wire_json(const esim_world *w, lab_json *j)
{
	struct esim_lab_wire *wr;
	lab_summary sum;

	if (w == NULL || w->wire == NULL || j == NULL) {
		return;
	}
	wr = w->wire;
	lab_json_object(j, "bytes");
	put_by_direction(j, wr, false);
	lab_json_end(j);
	lab_json_object(j, "datagrams");
	put_by_direction(j, wr, true);
	lab_json_end(j);
	put_refused(j, wr);
	lab_json_object(j, "level");
	lab_series_summary(&wr->level_time, &sum);
	lab_json_summary(j, "time_us", &sum);
	lab_series_summary(&wr->level_based, &sum);
	lab_json_summary(j, "to_based_us", &sum);
	lab_json_end(j);
}
