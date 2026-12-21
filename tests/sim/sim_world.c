/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The simulated world (sim_world.h): the events of a run, the applications, and the calls into the delivery
   objects. Time is the clock's and is an integer; the only randomness is the links' seeded generators. */

#include "sim_world.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kpnp/registry.h"
#include "kpnp_test_arena.h"

#define CONN_ID 0x5E01C2A7u
#define SCRIPT_HELLO UINT32_MAX
#define NO_POLL UINT64_MAX
#define RETRY_US UINT64_C(5000)
#define POLLS_PER_PUMP 4096u
#define STUCK_POLLS 64u
#define ARENA_SLACK 4096u
#define NO_PACKET UINT32_MAX
#define SIDE_NAMES "cs"

#define TYPE_SNAP 3u
#define TYPE_INPUT 5u
#define TYPE_CLOSE 7u
#define TYPE_HELLO 9u
#define TYPE_TABLESET 17u
#define TYPE_COMMAND 29u
#define TYPE_FILEDATA 35u

typedef enum fault_action_kind {
	FAULT_NONE,
	FAULT_DROP,
	FAULT_CORRUPT
} fault_action_kind;

static const uint8_t HELLO_BODY[3] = {1u, 1u, 1u};

static char side_name(uint32_t side)
{
	return SIDE_NAMES[side];
}

static kpnp_time_us time_of(const sim_world *w)
{
	return kpnp_time_of(w->clock.now);
}

static void world_fail(sim_world *w, const char *fmt, ...)
{
	va_list ap;

	if (w->status != SIM_OK) {
		return;
	}
	w->status = SIM_FAILED;
	va_start(ap, fmt);
	vsnprintf(w->text, sizeof w->text, fmt, ap);
	va_end(ap);
}

/* The delivery object said it is not built yet: the run is skipped, not failed. */
static int is_stub(kpnp_result r)
{
	return r == KPNP_E_NOT_IMPLEMENTED;
}

static void world_skip(sim_world *w)
{
	if (w->status == SIM_OK) {
		w->status = SIM_SKIPPED;
		snprintf(w->text, sizeof w->text, "the delivery object is not built yet: a call returned KPNP_E_NOT_IMPLEMENTED");
	}
}

/* ---- applications: the messages and their bytes ---- */

/* Which message of a script: the side that sends it, its stream (2 for a direct message), its number. */
typedef struct msg_id {
	uint32_t side;
	uint32_t stream;
	uint64_t k;
} msg_id;

static uint8_t pattern_byte(const msg_id *id, size_t i)
{
	return (uint8_t)(id->k * 131u + i * 7u + id->stream * 3u + id->side * 5u + (i >> 8));
}

/* The bytes of a message: the pattern, so that a misordering shows. A direct message's first four bytes are its
   number instead. */
static void fill_body(uint8_t *b, size_t n, const msg_id *id)
{
	size_t i;

	for (i = 0u; i < n; i++) {
		b[i] = pattern_byte(id, i);
	}
	for (i = 0u; id->stream == 2u && i < 4u; i++) {
		b[i] = (uint8_t)(id->k >> (8u * i));
	}
}

static int direct_body_ok(const uint8_t *b, size_t n, uint32_t from)
{
	uint8_t *want = malloc(n);
	msg_id id;
	int same;

	id.side = from;
	id.stream = 2u;
	id.k = (uint64_t)b[0] | (uint64_t)b[1] << 8 | (uint64_t)b[2] << 16 | (uint64_t)b[3] << 24;
	if (want == NULL) {
		return 0;
	}
	fill_body(want, n, &id);
	same = memcmp(want, b, n) == 0;
	free(want);
	return same;
}

static uint64_t stream_type(uint32_t side, uint32_t stream)
{
	if (side == SIM_CLIENT) {
		return TYPE_COMMAND;
	}
	return stream == 1u ? TYPE_FILEDATA : TYPE_TABLESET;
}

/* The size of a message as the stream carries it: type, length and body. */
static uint64_t framed_size(uint64_t type, size_t n)
{
	uint8_t scratch[20];

	return sim_varint_put(scratch, type) + sim_varint_put(scratch, n) + n;
}

/* Queues one whole message on a stream of a side; the oracle records the bytes. */
static kpnp_result queue_stream(sim_world *w, const msg_id *id, uint64_t type, kpnp_span body)
{
	kpnp_result r = kpnp_delivery_stream(w->side[id->side].d, kpnp_stream_id_of(id->stream), kpnp_msg_type_of(type), body);

	if (r == KPNP_OK) {
		sim_msg m;

		m.type = type;
		m.body = body.p;
		m.len = body.n;
		sim_oracle_queued(w->oracle, id->side, id->stream, &m);
	}
	return r;
}

/* ---- the links ---- */

static uint32_t packet_take(sim_world *w, const uint8_t *p, size_t n)
{
	uint32_t i;

	if (w->free_head != NO_PACKET) {
		i = w->free_head;
		w->free_head = w->packets[i].next_free;
	} else {
		if (w->npackets == w->cap_packets) {
			size_t cap = w->cap_packets == 0u ? 64u : w->cap_packets * 2u;
			sim_packet *grown = realloc(w->packets, cap * sizeof *grown);

			if (grown == NULL) {
				return NO_PACKET;
			}
			w->packets = grown;
			w->cap_packets = cap;
		}
		i = (uint32_t)w->npackets++;
		w->packets[i].p = NULL;
	}
	w->packets[i].p = realloc(w->packets[i].p, n != 0u ? n : 1u);
	if (w->packets[i].p == NULL) {
		return NO_PACKET;
	}
	memcpy(w->packets[i].p, p, n);
	w->packets[i].n = n;
	return i;
}

static void packet_give(sim_world *w, uint32_t i)
{
	w->packets[i].next_free = w->free_head;
	w->free_head = i;
}

static const char *fate_word(sim_fate f)
{
	switch (f) {
	case SIM_FATE_LOST:
		return "lost";
	case SIM_FATE_QUEUE_DROP:
		return "queue";
	case SIM_FATE_MTU_DROP:
		return "mtu";
	case SIM_FATE_ARRIVES:
		break;
	}
	return "arrives";
}

static int has_close_msg(const uint8_t *p, size_t n)
{
	sim_dg dg;
	sim_msg m;

	if (!sim_dg_open(&dg, p, n)) {
		return 0;
	}
	while (sim_dg_next(&dg, &m) == 1) {
		if (m.type == TYPE_CLOSE) {
			return 1;
		}
	}
	return 0;
}

static fault_action_kind fault_action(sim_world *w, uint32_t from, uint64_t index, const uint8_t *p, size_t n)
{
	size_t i;
	int close_checked = 0;
	int is_close = 0;
	fault_action_kind act = FAULT_NONE;

	for (i = 0u; i < w->sc->nfaults; i++) {
		const sim_fault *f = &w->sc->faults[i];

		if (f->dir != from) {
			continue;
		}
		if (f->kind == SIM_FAULT_DROP_SEQ && index == f->arg) {
			return FAULT_DROP;
		}
		if (f->kind == SIM_FAULT_DROP_AFTER && w->clock.now >= f->arg) {
			return FAULT_DROP;
		}
		if (f->kind == SIM_FAULT_DROP_CLOSE && w->close_dropped[from] < f->arg) {
			if (!close_checked) {
				is_close = has_close_msg(p, n);
				close_checked = 1;
			}
			if (is_close) {
				w->close_dropped[from]++;
				return FAULT_DROP;
			}
		}
		if (f->kind == SIM_FAULT_CORRUPT_SEQ && index == f->arg) {
			act = FAULT_CORRUPT;
		}
	}
	return act;
}

static void queue_arrivals(sim_world *w, const sim_wire *wire, const sim_link_out *out, fault_action_kind act,
	uint64_t index)
{
	uint8_t bad[SIM_MAX_MTU + 2u];
	const uint8_t *send_p = wire->p;
	size_t send_n = wire->n;
	size_t c;

	if (act == FAULT_CORRUPT) {
		if (wire->n > SIM_MAX_MTU) {
			world_fail(w, "datagram too large to corrupt");
			return;
		}
		sim_trace_line(&w->trace, "t=%" PRIu64 " %c>%c corrupt seq=%" PRIu64, w->clock.now, side_name(wire->side),
			side_name(1u - wire->side), index);
		memcpy(bad, wire->p, wire->n);
		bad[wire->n] = 0x00u;
		bad[wire->n + 1u] = 0x7Fu;
		send_p = bad;
		send_n = wire->n + 2u;
	}
	for (c = 0u; c < out->copies; c++) {
		uint32_t pk = packet_take(w, send_p, send_n);

		if (pk == NO_PACKET || !sim_clock_push(&w->clock, out->at[c], SIM_EV_ARRIVE, 1u - wire->side, pk)) {
			world_fail(w, "out of memory");
			return;
		}
	}
}

/* A datagram a side sent goes into its link: the fate is traced, and each copy that survives is an event. */
static void transmit(sim_world *w, uint32_t from, const uint8_t *p, size_t n)
{
	sim_link_out out;
	uint64_t index = w->link[from].counts.sent;
	fault_action_kind act;
	sim_dg dg;
	sim_wire wire;

	wire.side = from;
	wire.t = w->clock.now;
	wire.p = p;
	wire.n = n;
	w->datagrams++;
	sim_trace_datagram(&w->trace, w->clock.now, side_name(from), p, n);
	sim_oracle_sent(w->oracle, &wire);
	act = fault_action(w, from, index, p, n);
	if (act == FAULT_DROP) {
		w->link[from].counts.sent++;
		w->link[from].counts.lost++;
		sim_trace_line(&w->trace, "t=%" PRIu64 " %c>%c dropped", w->clock.now, side_name(from),
			side_name(1u - from));
		return;
	}
	sim_link_send(&w->link[from], w->clock.now, n, &out);
	if (out.fate != SIM_FATE_ARRIVES) {
		sim_trace_line(&w->trace, "t=%" PRIu64 " %c>%c %s", w->clock.now, side_name(from), side_name(1u - from),
			fate_word(out.fate));
		return;
	}
	if (out.copies == 2u && sim_dg_open(&dg, p, n)) {
		sim_trace_line(&w->trace, "t=%" PRIu64 " %c>%c dup seq=%u", w->clock.now, side_name(from), side_name(1u - from),
			(unsigned)dg.seq);
	}
	queue_arrivals(w, &wire, &out, act, index);
}

/* ---- polling ---- */

/* Polls a side until it has nothing to send at now. */
static void pump(sim_world *w, uint32_t side)
{
	uint8_t out[SIM_MAX_MTU];
	uint32_t count;

	for (count = 0u; count < POLLS_PER_PUMP && w->status == SIM_OK; count++) {
		kpnp_mspan buf;
		size_t len = 0u;
		kpnp_result r;

		buf.p = out;
		buf.n = sizeof out;
		r = kpnp_delivery_poll(w->side[side].d, time_of(w), buf, &len);
		if (r == KPNP_OK) {
			transmit(w, side, out, len);
			continue;
		}
		if (is_stub(r)) {
			world_skip(w);
		} else if (r != KPNP_EMPTY && r != KPNP_E_CLOSED) {
			world_fail(w, "poll of %c returned %d", side_name(side), (int)r);
		}
		return;
	}
	if (w->status == SIM_OK) {
		world_fail(w, "poll of %c never said it had nothing to send at %" PRIu64, side_name(side), w->clock.now);
	}
}

static sim_end end_of(kpnp_delivery_cause c)
{
	switch (c) {
	case KPNP_DCAUSE_PEER:
		return SIM_END_PEER;
	case KPNP_DCAUSE_CALLER:
		return SIM_END_CLOSED;
	case KPNP_DCAUSE_PROTOCOL:
		return SIM_END_ERROR;
	case KPNP_DCAUSE_TIMEOUT:
		break;
	}
	return SIM_END_TIMEOUT;
}

/* Has the side's connection ended? Once it has, the result and the trace say how. */
static void check_end(sim_world *w, uint32_t side)
{
	sim_side *s = &w->side[side];
	sim_side_result *res = &w->results.side[side];
	kpnp_delivery_end_info e;
	kpnp_result r;

	if (s->ended) {
		return;
	}
	r = kpnp_delivery_end(s->d, &e);
	if (r == KPNP_E_STATE) {
		return;
	}
	if (is_stub(r)) {
		world_skip(w);
		return;
	}
	if (r != KPNP_OK) {
		world_fail(w, "end of %c returned %d", side_name(side), (int)r);
		return;
	}
	s->ended = 1;
	res->end = end_of(e.cause);
	res->has_reason = e.cause != KPNP_DCAUSE_TIMEOUT;
	res->reason = e.reason.v;
	res->ended_at = e.when.v;
	sim_oracle_ended(w->oracle, side, w->clock.now, e.cause == KPNP_DCAUSE_PROTOCOL);
	sim_trace_line(&w->trace, "t=%" PRIu64 " %c ended cause=%d reason=%" PRIu64 " diag=%u", w->clock.now, side_name(side),
		(int)e.cause, e.reason.v, (unsigned)e.diag);
}

static void drain_diag(sim_world *w, uint32_t side)
{
	kpnp_delivery_diag g;

	while (w->status == SIM_OK && kpnp_delivery_next_diag(w->side[side].d, &g) == KPNP_OK) {
		sim_trace_line(&w->trace, "t=%" PRIu64 " %c diag %u", w->clock.now, side_name(side), (unsigned)g.diag);
	}
}

/* The next poll of a side is at its wake time, or now when that has passed. */
static void reeval(sim_world *w, uint32_t side)
{
	sim_side *s = &w->side[side];
	uint64_t wake;

	if (w->status != SIM_OK) {
		return;
	}
	check_end(w, side);
	drain_diag(w, side);
	wake = kpnp_delivery_wake(s->d).v;
	if (wake == UINT64_MAX) {
		return;
	}
	wake = wake < w->clock.now ? w->clock.now : wake;
	if (wake < s->poll_at && !sim_clock_push(&w->clock, wake, SIM_EV_POLL, side, 0u)) {
		world_fail(w, "out of memory");
		return;
	}
	if (wake < s->poll_at) {
		s->poll_at = wake;
	}
}

/* ---- what the application does with messages handed up ---- */

static void take_message(sim_world *w, uint32_t side, const kpnp_delivery_msg *m)
{
	sim_side_result *res = &w->results.side[side];
	uint32_t stream = m->place == KPNP_PLACE_S1 ? 1u : 0u;
	sim_msg got;

	if (m->place == KPNP_PLACE_D) {
		if ((m->type.v == TYPE_SNAP || m->type.v == TYPE_INPUT) && m->body.n >= 4u && direct_body_ok(m->body.p, m->body.n, 1u - side)) {
			res->direct_handed++;
		} else if (m->type.v == TYPE_SNAP || m->type.v == TYPE_INPUT) {
			world_fail(w, "%c was handed a direct message whose bytes are not a snapshot that was sent", side_name(side));
		}
		return;
	}
	got.type = m->type.v;
	got.body = m->body.p;
	got.len = m->body.n;
	sim_oracle_message(w->oracle, side, w->clock.now, stream, &got);
	res->stream_bytes[stream] += framed_size(m->type.v, m->body.n);
	res->stream_messages[stream]++;
}

static void drain_messages(sim_world *w, uint32_t side)
{
	kpnp_delivery_msg m;
	kpnp_result r = KPNP_EMPTY;

	while (w->status == SIM_OK && (r = kpnp_delivery_next(w->side[side].d, &m)) == KPNP_OK) {
		take_message(w, side, &m);
	}
	if (is_stub(r)) {
		world_skip(w);
	}
}

/* ---- events ---- */

static const char *result_word(kpnp_result r)
{
	switch (r) {
	case KPNP_OK:
		return "ok";
	case KPNP_DISCARDED:
		return "discarded";
	case KPNP_E_PROTOCOL:
		return "protocol";
	case KPNP_E_CLOSED:
		return "closed";
	default:
		break;
	}
	return "other";
}

/* What the side did with an arrival, in the oracle's terms. */
static sim_took took_of(kpnp_result r)
{
	if (r == KPNP_OK) {
		return SIM_TOOK_RECEIVED;
	}
	return r == KPNP_DISCARDED ? SIM_TOOK_DISCARDED : SIM_TOOK_OTHER;
}

static void on_arrive(sim_world *w, const sim_event *ev)
{
	sim_packet *pk = &w->packets[ev->arg];
	uint32_t to = ev->side;
	kpnp_span dg;
	kpnp_result r;
	sim_dg head;
	sim_wire wire;

	dg.p = pk->p;
	dg.n = pk->n;
	r = kpnp_delivery_datagram(w->side[to].d, dg, time_of(w));
	if (is_stub(r)) {
		world_skip(w);
	} else if (r != KPNP_OK && r != KPNP_DISCARDED && r != KPNP_E_PROTOCOL && r != KPNP_E_CLOSED) {
		world_fail(w, "datagram to %c returned %d", side_name(to), (int)r);
	}
	if (w->status == SIM_OK) {
		sim_trace_line(&w->trace, "t=%" PRIu64 " %c>%c deliver seq=%u %s", w->clock.now, side_name(1u - to), side_name(to),
			sim_dg_open(&head, pk->p, pk->n) ? (unsigned)head.seq : 0u, result_word(r));
		wire.side = to;
		wire.t = w->clock.now;
		wire.p = pk->p;
		wire.n = pk->n;
		sim_oracle_arrived(w->oracle, &wire, took_of(r));
		drain_messages(w, to);
		reeval(w, to);
	}
	packet_give(w, ev->arg);
}

static void on_poll(sim_world *w, const sim_event *ev)
{
	sim_side *s = &w->side[ev->side];
	uint64_t before = w->datagrams;
	uint64_t wake;

	if (s->poll_at == ev->at) {
		s->poll_at = NO_POLL;
	}
	pump(w, ev->side);
	if (w->datagrams == before && w->status == SIM_OK) {
		wake = kpnp_delivery_wake(s->d).v;
		s->idle_polls = s->idle_at == w->clock.now && wake <= w->clock.now ? s->idle_polls + 1u : 0u;
		s->idle_at = w->clock.now;
		if (s->idle_polls > STUCK_POLLS) {
			world_fail(w, "%c reports a wake of %" PRIu64 " that does not move", side_name(ev->side), wake);
		}
	}
	reeval(w, ev->side);
}

static kpnp_delivery_limits peer_limits(const sim_world *w, uint32_t of)
{
	return w->side[of].limits;
}

/* Both sides apply the peer's HELLO values. */
static void do_hello(sim_world *w)
{
	uint32_t side;

	for (side = 0u; side < 2u && w->status == SIM_OK; side++) {
		kpnp_delivery_limits peer = peer_limits(w, 1u - side);
		kpnp_result r = kpnp_delivery_peer_hello(w->side[side].d, &peer, time_of(w));

		if (is_stub(r)) {
			world_skip(w);
		} else if (r != KPNP_OK) {
			world_fail(w, "peer_hello of %c returned %d", side_name(side), (int)r);
		} else {
			sim_oracle_peer_hello(w->oracle, side, w->clock.now, peer.mtu, peer.rate.v);
		}
	}
}

static void do_rate(sim_world *w, const sim_step *st)
{
	uint32_t other = 1u - st->side;
	kpnp_result r = kpnp_delivery_peer_rate(w->side[other].d, kpnp_rate_of(st->rate), time_of(w));

	if (is_stub(r)) {
		world_skip(w);
	} else if (r != KPNP_OK) {
		world_fail(w, "peer_rate of %c returned %d", side_name(other), (int)r);
	} else {
		sim_oracle_peer_rate(w->oracle, other, w->clock.now, st->rate);
	}
}

static void do_close(sim_world *w, const sim_step *st)
{
	kpnp_span text;
	kpnp_result r;

	text.p = NULL;
	text.n = 0u;
	r = kpnp_delivery_close(w->side[st->side].d, kpnp_close_reason_of(st->reason), text, time_of(w));
	if (is_stub(r)) {
		world_skip(w);
	} else if (r != KPNP_OK && r != KPNP_E_CLOSED) {
		world_fail(w, "close of %c returned %d", side_name(st->side), (int)r);
	}
}

static void on_script(sim_world *w, const sim_event *ev)
{
	const sim_step *st;

	if (ev->arg == SCRIPT_HELLO) {
		do_hello(w);
		reeval(w, SIM_CLIENT);
		reeval(w, SIM_SERVER);
		return;
	}
	st = &w->sc->steps[ev->arg];
	if (st->kind == SIM_STEP_RATE) {
		do_rate(w, st);
	} else {
		do_close(w, st);
	}
	reeval(w, st->kind == SIM_STEP_RATE ? 1u - st->side : st->side);
}

/* One message of a stream script: queued, or put off when the queue is full. Returns 1 when queued, -1 on closed. */
static int app_stream(sim_world *w, const sim_app *a, uint64_t k)
{
	uint8_t *buf = malloc(a->bytes);
	msg_id id;
	kpnp_span body;
	kpnp_result r;

	if (buf == NULL) {
		world_fail(w, "out of memory");
		return 0;
	}
	id.side = a->side;
	id.stream = a->stream;
	id.k = k;
	fill_body(buf, a->bytes, &id);
	body.p = buf;
	body.n = a->bytes;
	r = queue_stream(w, &id, stream_type(a->side, a->stream), body);
	free(buf);
	if (r == KPNP_OK) {
		return 1;
	}
	if (is_stub(r)) {
		world_skip(w);
	} else if (r == KPNP_E_CLOSED) {
		return -1;
	} else if (r != KPNP_E_BUFFER) {
		world_fail(w, "a message of %u bytes on stream %u of %c returned %d", (unsigned)a->bytes, (unsigned)a->stream,
			side_name(a->side), (int)r);
	}
	return 0;
}

/* One snapshot: queued with its expiry, or dropped when the queue is full. Returns 1 when the script moves on, -1 on closed. */
static int app_direct(sim_world *w, const sim_app *a, uint64_t k)
{
	uint8_t *buf = malloc(a->bytes);
	msg_id id;
	kpnp_span span;
	kpnp_result r;
	uint64_t type = a->side == SIM_SERVER ? TYPE_SNAP : TYPE_INPUT;

	if (buf == NULL) {
		world_fail(w, "out of memory");
		return 0;
	}
	id.side = a->side;
	id.stream = 2u;
	id.k = k;
	fill_body(buf, a->bytes, &id);
	span.p = buf;
	span.n = a->bytes;
	r = kpnp_delivery_direct(w->side[a->side].d, kpnp_msg_type_of(type), span, kpnp_time_of(w->clock.now + a->expires));
	free(buf);
	if (r == KPNP_OK) {
		w->results.side[a->side].direct_queued++;
	} else if (is_stub(r)) {
		world_skip(w);
	} else if (r == KPNP_E_CLOSED) {
		return -1;
	} else if (r != KPNP_E_BUFFER) {
		world_fail(w, "a direct message of %u bytes of %c returned %d", (unsigned)a->bytes, side_name(a->side), (int)r);
	}
	return 1;
}

static void on_app(sim_world *w, const sim_event *ev)
{
	const sim_app *a = &w->sc->apps[ev->arg];
	uint64_t *k = &w->app_k[ev->arg];
	uint64_t until = a->until < w->sc->run_until ? a->until : w->sc->run_until;
	int moved;
	uint64_t next;

	if (w->side[a->side].ended) {
		return;
	}
	moved = a->kind == SIM_APP_STREAM ? app_stream(w, a, *k) : app_direct(w, a, *k);
	if (w->status != SIM_OK || moved < 0 || w->side[a->side].ended) {
		return;
	}
	if (moved > 0) {
		(*k)++;
		next = *k * a->every;
	} else {
		next = w->clock.now + RETRY_US;
	}
	if (next < until && !sim_clock_push(&w->clock, next, SIM_EV_APP, a->side, ev->arg)) {
		world_fail(w, "out of memory");
	}
	reeval(w, a->side);
}

static void dispatch(sim_world *w, const sim_event *ev)
{
	w->events++;
	switch (ev->kind) {
	case SIM_EV_SCRIPT:
		on_script(w, ev);
		break;
	case SIM_EV_APP:
		on_app(w, ev);
		break;
	case SIM_EV_POLL:
		on_poll(w, ev);
		break;
	case SIM_EV_ARRIVE:
		on_arrive(w, ev);
		break;
	}
}

/* ---- setting up ---- */

static kpnp_delivery_limits limits_of(const sim_side_cfg *c)
{
	kpnp_delivery_limits l;

	l.mtu = c->mtu;
	l.rate = kpnp_rate_of(c->rate);
	l.window = c->window;
	l.max_message = c->max_message;
	l.ack_delay = kpnp_dur_of(c->ack_delay_ms * 1000u);
	return l;
}

static kpnp_delivery_config config_of(const sim_scenario *sc, uint32_t side)
{
	const sim_side_cfg *c = &sc->side[side];
	kpnp_delivery_config cfg;

	memset(&cfg, 0, sizeof cfg);
	cfg.side = side == SIM_CLIENT ? KPNP_FROM_CLIENT : KPNP_FROM_SERVER;
	cfg.conn = kpnp_conn_id_of(CONN_ID);
	cfg.own = limits_of(c);
	cfg.send_queue[0] = (size_t)c->send_queue0;
	cfg.send_queue[1] = (size_t)c->send_queue1;
	cfg.direct_queue = (size_t)c->direct_queue;
	cfg.history = (size_t)c->history;
	cfg.pacing.keepalive = kpnp_dur_of(c->keepalive_us);
	cfg.pacing.idle = kpnp_dur_of(c->idle_us);
	cfg.pacing.close_gap = kpnp_dur_of(c->close_gap_us);
	cfg.pacing.ignore_rate = c->ignore_rate;
	cfg.grease = 0u;
	return cfg;
}

static void create_side(sim_world *w, uint32_t side)
{
	sim_side *s = &w->side[side];
	kpnp_delivery_config cfg = config_of(w->sc, side);
	size_t need = kpnp_delivery_size(&cfg);
	kpnp_arena_config ac;
	kpnp_mspan first;
	kpnp_result r;

	s->limits = cfg.own;
	s->poll_at = NO_POLL;
	if (need == SIZE_MAX) {
		world_fail(w, "the configuration of %c is too large for one object", side_name(side));
		return;
	}
	s->block = malloc(need + ARENA_SLACK);
	if (s->block == NULL) {
		world_fail(w, "out of memory");
		return;
	}
	first.p = s->block;
	first.n = need + ARENA_SLACK;
	kpnp_test_arena_start(&s->arena);
	ac = kpnp_test_arena_config(0u, 0u, first, NULL);
	r = kpnp_arena_init(&s->arena, &ac);
	if (r == KPNP_OK) {
		r = kpnp_delivery_create(&s->arena, &cfg, kpnp_time_of(0u), &s->d);
	}
	if (is_stub(r)) {
		world_skip(w);
	} else if (r != KPNP_OK) {
		world_fail(w, "creating the delivery object of %c returned %d", side_name(side), (int)r);
	}
}

static int world_open(sim_world *w, const sim_scenario *sc)
{
	sim_oracle_cfg oc;
	uint32_t i;

	memset(w, 0, sizeof *w);
	w->sc = sc;
	w->free_head = NO_PACKET;
	sim_clock_init(&w->clock);
	sim_trace_init(&w->trace);
	sim_link_init(&w->link[0], &sc->link[0], sc->seed * 2u + 1u);
	sim_link_init(&w->link[1], &sc->link[1], sc->seed * 2u + 2u);
	memset(&oc, 0, sizeof oc);
	oc.conn = CONN_ID;
	for (i = 0u; i < 2u; i++) {
		oc.window[i] = sc->side[i].window;
		oc.max_message[i] = sc->side[i].max_message;
		oc.ack_delay_us[i] = sc->side[i].ack_delay_ms * 1000u;
		oc.rate_checked[i] = !sc->side[i].ignore_rate;
	}
	w->oracle = sim_oracle_new(&oc);
	return w->oracle != NULL;
}

static void world_close(sim_world *w)
{
	size_t i;

	for (i = 0u; i < w->npackets; i++) {
		free(w->packets[i].p);
	}
	free(w->packets);
	free(w->side[0].block);
	free(w->side[1].block);
	sim_oracle_free(w->oracle);
	sim_clock_free(&w->clock);
}

/* Every side queues its HELLO; the scripts and the first polls are scheduled. */
static void start(sim_world *w)
{
	size_t i;
	uint32_t side;
	bool ok;

	for (side = 0u; side < 2u && w->status == SIM_OK; side++) {
		msg_id id;
		kpnp_span hello;
		kpnp_result r;

		id.side = side;
		id.stream = 0u;
		id.k = 0u;
		hello.p = HELLO_BODY;
		hello.n = sizeof HELLO_BODY;
		r = queue_stream(w, &id, TYPE_HELLO, hello);

		if (is_stub(r)) {
			world_skip(w);
		} else if (r != KPNP_OK) {
			world_fail(w, "queueing the HELLO of %c returned %d", side_name(side), (int)r);
		}
	}
	if (w->status != SIM_OK) {
		return;
	}
	ok = w->sc->hello_never || sim_clock_push(&w->clock, w->sc->hello_at, SIM_EV_SCRIPT, 0u, SCRIPT_HELLO);
	for (i = 0u; i < w->sc->nsteps; i++) {
		ok = ok && sim_clock_push(&w->clock, w->sc->steps[i].at, SIM_EV_SCRIPT, w->sc->steps[i].side, (uint32_t)i);
	}
	for (i = 0u; i < w->sc->napps; i++) {
		ok = ok && sim_clock_push(&w->clock, 0u, SIM_EV_APP, w->sc->apps[i].side, (uint32_t)i);
	}
	if (!ok) {
		world_fail(w, "out of memory");
		return;
	}
	reeval(w, SIM_CLIENT);
	reeval(w, SIM_SERVER);
}

static void check_expectations(sim_world *w)
{
	size_t i;
	char msg[SIM_TEXT_BYTES];

	for (i = 0u; i < w->sc->nexpects && w->status == SIM_OK; i++) {
		if (!sim_expect_check(&w->sc->expects[i], &w->results, msg, sizeof msg)) {
			world_fail(w, "expect line %zu: %s", i + 1u, msg);
		}
	}
}

/* After the last event: the oracles that need the whole run, the link's mtu drops, the scenario's expectations. */
static void finish(sim_world *w)
{
	uint32_t i;

	if (sim_oracle_finish(w->oracle, w->sc->run_until) != 0u) {
		world_fail(w, "oracle: %s", sim_oracle_first(w->oracle));
	}
	for (i = 0u; i < 2u && w->status == SIM_OK; i++) {
		kpnp_conn_stats *st = &w->results.side[i].stats;
		kpnp_result r;

		if (w->link[i].counts.dropped_mtu != 0u) {
			world_fail(w, "the link %c>%c dropped %" PRIu64 " datagrams over its mtu (5.5)", side_name(i),
				side_name(1u - i), w->link[i].counts.dropped_mtu);
			break;
		}
		memset(st, 0, sizeof *st);
		st->size = (uint32_t)sizeof *st;
		r = kpnp_delivery_stats(w->side[i].d, st);
		if (r != KPNP_OK) {
			world_fail(w, "stats of %c returned %d", side_name(i), (int)r);
			break;
		}
		sim_trace_summary(&w->trace, side_name(i), st);
	}
	check_expectations(w);
}

void sim_execute(const sim_scenario *sc, sim_report *rep)
{
	sim_world w;
	sim_event ev;
	uint64_t at;

	memset(rep, 0, sizeof *rep);
	if (!world_open(&w, sc)) {
		rep->status = SIM_FAILED;
		snprintf(rep->text, sizeof rep->text, "out of memory");
		return;
	}
	create_side(&w, SIM_CLIENT);
	create_side(&w, SIM_SERVER);
	if (w.status == SIM_OK) {
		start(&w);
	}
	while (w.status == SIM_OK && sim_clock_peek(&w.clock, &at) && at <= sc->run_until) {
		sim_clock_pop(&w.clock, &ev);
		dispatch(&w, &ev);
	}
	if (w.status == SIM_OK) {
		finish(&w);
	}
	if (w.trace.failed && w.status == SIM_OK) {
		world_fail(&w, "the trace ran out of memory");
	}
	sim_trace_hash(&w.trace, rep->hash);
	rep->status = w.status;
	memcpy(rep->text, w.text, sizeof rep->text);
	rep->trace = w.trace.buf;
	rep->trace_len = w.trace.len;
	rep->advisories = sim_oracle_advisories(w.oracle);
	if (rep->advisories != 0u) {
		snprintf(rep->advisory, sizeof rep->advisory, "%s", sim_oracle_first_advisory(w.oracle));
	}
	rep->events = w.events;
	rep->datagrams = w.datagrams;
	w.trace.buf = NULL;
	world_close(&w);
}
