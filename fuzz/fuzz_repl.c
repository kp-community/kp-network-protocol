/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The fuzz target of replication between two sessions (conn/kpnp_session.h): a server session and a client session
   joined in memory (kpnp_test_session_pair.h) on a level of the classic profile (kpnp_test_classic.h): its tables
   and classes, no baselines, the server given the same classes through kpnp_session_set_level_ctx. The server makes
   its snapshots of a seeded classic world with the encoder fixture's tick store and encoder (kpnp_test_snapenc.h).
   The client's limits are small (max_entities 64, and the least history 4.5 allows), so that the model's maps stay
   small. The messages each session sends are queued for the other and the input decides what happens to them.
   The pair signed on to its first level is saved once and put back at the start of each input (run_open), so that
   every input starts from the same bytes without the cost of a sign-on.

   Input layout:
     byte 0: config (bits 0..3: the world's seed; bits 4..5: the server's room for a snapshot's parts, large or
                     small, so that the parts after the first that does not fit are forgotten)
     rest:   operations, one byte each with its arguments after it (the op table below): the delivery of one
             queued message (the oldest, or any: out of order), its loss, a second delivery of it, a delivery with
             a byte changed; a fuzzed or built body of INPUT, SNAP, EVENT, CEVENT, CLASSDEF, TABLEDEF, TABLESET or
             BASELINE given to the side that receives it; a world tick and its snapshot; a command and an INPUT
             that only acknowledges; stream 0 acknowledged; the next level; time; and a round of every message.

   The rules checked after every call, each worked out from the RFC and the session's headers, not from its code:
     - 8.3, REQ-BASE-004: a snapshot the client completes has a base it holds: one it completed on the level, or
       none; one whose base it does not hold gives no snapshot;
     - 8.1 to 8.5: a snapshot completed from parts that all came as the server made them equals the reference
       model's reading of the same parts over the model's copy of its base, when the model holds that base (it
       keeps the last MAPS snapshots the client completed on the level);
     - 8.1: the client's snapshot numbers rise;
     - 8.3: the client acknowledges only the newest snapshot it holds complete on the level, or none;
     - 8.3, REQ-BASE-002: an INPUT whose "snap" is above every snapshot the server made is a protocol error
       (KPNP_DIAG_ACK_AHEAD) that kills the server's session;
     - 10: the server gives each command once, numbers rising; while it has taken no changed or fuzzed message,
       only commands the client made on the level the server is in (none after its level ends);
     - every call's result is one its header lists; KPNP_E_PROTOCOL comes with a PROTO_ERROR action, after which
       the session answers KPNP_E_CLOSED; a call refused with KPNP_E_STATE or KPNP_E_INVALID queues nothing;
       KPNP_SESEV_CONNECTED never comes again; a recv queues at most KPNP_SESSION_EVENTS events;
     - an input given again makes the same run (the target's own reset, below).

   The same entry point is linked into the libFuzzer binary fuzz_repl (clang-fuzz) and into the smoke test every
   preset runs (fuzz_smoke_main.c). A broken rule aborts, which the fuzzer reports as a crash. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define FUZZ_TARGET "fuzz_repl"
#include "base/kpnp_count.h"
#include "conn/kpnp_session_decl.h"
#include "conn/kpnp_session_impl.h"
#include "conn/kpnp_session_input.h"
#include "conn/kpnp_session_snap_rx.h"
#include "conn/kpnp_session_snap_tx.h"
#include "fuzz_check.h"
#include "fuzz_snapdec_oracle.h"
#include "kpnp/codec/payload.h"
#include "kpnp/diag.h"
#include "kpnp_test_arena.h"
#include "kpnp_test_session_pair.h"
#include "kpnp_test_snapenc.h"

#define MAX_INPUT 4096u
#define MAX_OPS 64u
#define T0 UINT64_C(1000000)
#define ENTITIES 64u
#define HISTORY KPNP_HISTORY_MIN
#define MAPS HISTORY       /* the snapshots the model keeps, as many as the client: a base older than these is not
                              judged by value */
#define PARTS 8u           /* the parts of one snapshot the oracle keeps */
#define PART_BYTES 1400u
#define NUMBERS 1024u      /* snapshot and command numbers the oracle follows */
#define INTERVAL UINT64_C(100000)
#define FUZZ_BODY 255u
#define SEEDS 16u

/* The parts of one snapshot given to the client as the server made them. */
typedef struct parts {
	uint64_t number;     /* 0: none */
	uint64_t level;      /* the level serial of its parts */
	size_t n;
	bool whole;          /* every part could be kept */
	size_t len[PARTS];
	uint8_t b[PARTS][PART_BYTES];
} parts;

/* What the oracle knows. */
typedef struct oracle {
	uint64_t srv_serial;       /* the level the server sent last */
	uint64_t cli_serial;       /* the client's latest LEVEL event */
	uint64_t made;             /* snapshots the server made (they are numbered 1 on, across levels) */
	uint64_t newest;           /* the client's newest snapshot event (numbers rise) */
	uint64_t newest_level;     /* and the newest it completed on its current level (0: none) */
	bool done[NUMBERS];        /* completed by the client on its current level */
	uint64_t cmd_level[NUMBERS]; /* the client's level when it made each command */
	uint64_t given;            /* the newest command the server gave */
	bool c_tainted;            /* the client took a changed or fuzzed SNAP or declaration: no value check */
	bool s_tainted;            /* the server took a changed or fuzzed INPUT: no command values */
	bool c_dead;
	bool s_dead;
	size_t ev_at;              /* the client's logged events judged */
	size_t sev_at;             /* the server's */
} oracle;

typedef struct reader {
	const uint8_t *p;
	size_t n;
	size_t at;
} reader;

static kpnp_test_session_pair g_pair;
static kpnp_test_pair_level g_level;
static kts *g_t;
static kc_world *g_w;              /* the world of the input */
static kc_world *g_w0[SEEDS];      /* each seed's world at tick 0, made once */
static size_t g_w_seed = SEEDS;    /* the seed g_w holds at tick 0, unless it moved since (SEEDS: none) */
static bool g_level_moved;       /* an input began a level after the first */
static kref_map *g_maps[MAPS];
static parts g_parts[MAPS];
static oracle g_o;
static kpnp_snapenc_out g_made;
static uint8_t g_block_mem[1u << 16];
static kpnp_arena g_block;
static uint8_t g_level_mem[1u << 19];
static uint8_t g_msg[KPNP_TEST_PAIR_OUTBOX_BYTES];

/* The pair just opened (run_open). */
typedef struct saved {
	kpnp_test_session_pair pair;
	kpnp_test_pair_level level;
	kpnp_arena block;
	uint8_t block_mem[sizeof g_block_mem];
	uint8_t level_mem[sizeof g_level_mem];
	oracle o;
} saved;

static saved *g_saved;
static uint64_t g_room;

static uint8_t next_byte(reader *in)
{
	return in->at < in->n ? in->p[in->at++] : 0u;
}

/* Whether r is one of the n results of list. */
static bool one_of(kpnp_result r, const kpnp_result *list, size_t n)
{
	size_t i;

	for (i = 0u; i < n; i++) {
		if (list[i] == r) {
			return true;
		}
	}
	return false;
}

static kpnp_test_pair_side *cli(void)
{
	return &g_pair.client;
}

static kpnp_test_pair_side *srv(void)
{
	return &g_pair.server;
}

/* The shortest varint of v at b; its length. */
static size_t put_varint(uint8_t *b, uint64_t v)
{
	size_t n = 0u;

	while (v >= 0x80u) {
		b[n++] = (uint8_t)(0x80u | (v & 0x7Fu));
		v >>= 7;
	}
	b[n++] = (uint8_t)v;
	return n;
}

/* 6.1: a varint at *at of b (n bytes); false when malformed or cut short. */
static bool get_varint(const uint8_t *b, size_t n, size_t *at, uint64_t *v)
{
	uint64_t x = 0u;
	size_t i;

	for (i = 0u; i < 10u && *at < n; i++) {
		uint8_t c = b[(*at)++];

		x |= (uint64_t)(c & 0x7Fu) << (7u * i);
		if ((c & 0x80u) == 0u) {
			*v = x;
			return true;
		}
	}
	return false;
}

/* ---- the fixture, made once ---- */

static void ready(void)
{
	static bool done;
	kts_config c = {(size_t)8 << 20, 1u, ENTITIES, ENTITIES, 1024u, (size_t)1 << 16};
	kpnp_arena_config b = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_block_mem, sizeof g_block_mem), NULL);
	size_t i;

	if (done) {
		return;
	}
	CHECK(kts_open(&g_t, &c));
	g_t->ctx.input_class = g_t->cls[KC_USERCMD + 1u]; /* the server's session reads the client's commands by it */
	for (i = 0u; i < MAPS; i++) {
		g_maps[i] = kref_map_create(ENTITIES, KC_MAX_FIELDS, (size_t)ENTITIES * 2u * GS_BYTES_CAP + 4096u);
		CHECK(g_maps[i] != NULL);
	}
	kpnp_test_arena_start(&g_block);
	CHECK(kpnp_arena_init(&g_block, &b) == KPNP_OK);
	g_w = malloc(sizeof *g_w);
	CHECK(g_w != NULL);
	done = true;
}

/* ---- the oracle's judgements ---- */

/* The new events of x's log since *at: at most KPNP_SESSION_EVENTS a call, CONNECTED never. */
static void events_bounded(const kpnp_test_pair_side *x, size_t at)
{
	size_t i;

	CHECK(x->ev_n - at <= KPNP_SESSION_EVENTS);
	for (i = at; i < x->ev_n; i++) {
		CHECK(x->evs[i].e.kind != KPNP_SESEV_CONNECTED);
	}
}

/* The model's reading of the parts kept for snapshot n over its map of base, against the client's snapshot s. */
static void snap_values(const kpnp_snapdec_snap *s, uint64_t n)
{
	parts *p = &g_parts[n % MAPS];
	kref_map *base = s->base.v != 0u ? g_maps[s->base.v % MAPS] : NULL;
	kref_map *into = g_maps[n % MAPS];
	kref_bytes kb[PARTS];
	char why[160] = "";
	size_t i;

	if (into == NULL) {
		return; /* ready() made every map */
	}
	if (g_o.c_tainted || p->number != n || !p->whole || p->level != g_o.srv_serial || base == into ||
	    (base != NULL && base->number != s->base.v)) {
		into->number = 0u; /* the model does not hold it */
		return;
	}
	for (i = 0u; i < p->n; i++) {
		kb[i].p = p->b[i];
		kb[i].n = p->len[i];
	}
	CHECK(kref_snap_apply(g_t->model, base, kb, p->n, into) == KREF_OK);
	CHECK(sdo_snap_matches(s, kpnp_session_decl_rec_ctx(cli()->s), into, why, sizeof why));
}

/* 8.1, 8.3: a snapshot event of the client. Its number rises. One at or above NUMBERS, which the oracle does not
   follow, can only be one a changed or fuzzed SNAP numbered: neither its base nor its values are judged. */
static void client_snapshot(uint64_t n)
{
	kpnp_snapdec_snap s;

	CHECK(n > g_o.newest);
	g_o.newest = n;
	CHECK(kpnp_session_snap_rx_get(cli()->s, kpnp_snap_num_of(n), &s) == KPNP_OK);
	if (n >= NUMBERS) {
		CHECK(g_o.c_tainted);
		g_o.newest_level = n;
		return;
	}
	CHECK(s.base.v == 0u || (s.base.v < n && g_o.done[s.base.v])); /* REQ-BASE-004; s.base.v < n < NUMBERS */
	snap_values(&s, n);
	g_o.done[n] = true;
	g_o.newest_level = n;
}

/* 7.1: the client's LEVEL: what it held of the level before goes. */
static void client_level(uint64_t serial)
{
	size_t i;

	g_o.cli_serial = serial;
	memset(g_o.done, 0, sizeof g_o.done);
	g_o.newest_level = 0u;
	for (i = 0u; i < MAPS; i++) {
		g_maps[i]->number = 0u;
	}
}

/* The client's events logged since the last look. */
static void client_events(void)
{
	kpnp_test_pair_side *x = cli();

	for (; g_o.ev_at < x->ev_n; g_o.ev_at++) {
		const kpnp_session_event *e = &x->evs[g_o.ev_at].e;

		if (e->kind == KPNP_SESEV_LEVEL) {
			client_level(e->serial.v);
		} else if (e->kind == KPNP_SESEV_SNAPSHOT) {
			client_snapshot(e->snap.v);
		}
	}
}

/* 10: the server's INPUT events since the last look: each command once, numbers rising, of its level. */
static void server_events(void)
{
	kpnp_test_pair_side *x = srv();

	for (; g_o.sev_at < x->ev_n; g_o.sev_at++) {
		const kpnp_session_event *e = &x->evs[g_o.sev_at].e;

		if (e->kind != KPNP_SESEV_INPUT) {
			continue;
		}
		CHECK(e->cmd.v > g_o.given);
		g_o.given = e->cmd.v;
		CHECK(g_o.s_tainted || (e->cmd.v < NUMBERS && g_o.cmd_level[e->cmd.v] == g_o.srv_serial));
	}
}

/* The latest message x queued, when it is an INPUT: its "snap" is the newest snapshot the client holds complete on
   its level (8.3). */
static void client_input_names_held(const kpnp_test_pair_side *x)
{
	const kpnp_test_pair_msg *m;
	uint64_t serial = 0u;
	uint64_t snap = 0u;
	size_t at = 0u;

	if (x->out_n == 0u || x->overflow) {
		return;
	}
	m = &x->out[x->out_head + x->out_n - 1u];
	if (m->type.v != KPNP_MSG_INPUT) {
		return;
	}
	CHECK(get_varint(&x->out_bytes[m->off], m->len, &at, &serial) &&
	      get_varint(&x->out_bytes[m->off], m->len, &at, &snap));
	CHECK(serial == g_o.cli_serial && snap == g_o.newest_level);
}

/* ---- the messages ---- */

/* A SNAP body given to the client as the server made it, kept for the model under its number. */
static void keep_part(kpnp_span body)
{
	kpnp_body_iter it;
	kpnp_snap_head h;
	parts *p;
	size_t i;

	memset(&it, 0, sizeof it);
	it.size = (uint32_t)sizeof it;
	memset(&h, 0, sizeof h);
	h.size = (uint32_t)sizeof h;
	if (kpnp_snap_begin(&it, &h, body, KPNP_MAX_PARTS_MAX) != KPNP_OK || h.number.v == 0u) {
		return;
	}
	p = &g_parts[h.number.v % MAPS];
	if (p->number != h.number.v) {
		memset(p, 0, offsetof(parts, len));
		p->number = h.number.v;
		p->level = h.level.v;
		p->whole = true;
	}
	for (i = 0u; i < p->n; i++) {
		if (p->len[i] == body.n && memcmp(p->b[i], body.p, body.n) == 0) {
			return; /* a second delivery */
		}
	}
	if (p->n == PARTS || body.n > PART_BYTES) {
		p->whole = false;
		return;
	}
	memcpy(p->b[p->n], body.p, body.n);
	p->len[p->n++] = body.n;
}

/* One message to x: its result is one recv gives, a protocol error comes with its action and kills the session,
   and the events it queues are judged. */
static kpnp_result give(kpnp_test_pair_side *x, kpnp_reg_place place, uint64_t type, kpnp_span body)
{
	static const kpnp_result ok[] = {KPNP_OK, KPNP_E_PROTOCOL, KPNP_E_NOMEM};
	bool *dead = x == cli() ? &g_o.c_dead : &g_o.s_dead;
	size_t at;
	kpnp_result r;

	if (cli()->ev_n > KPNP_TEST_PAIR_LOG / 2u || srv()->ev_n > KPNP_TEST_PAIR_LOG / 2u) {
		kpnp_test_session_pair_clear(&g_pair); /* the logs stay short; what was judged goes */
		g_o.ev_at = 0u;
		g_o.sev_at = 0u;
	}
	at = x->ev_n;
	r = kpnp_test_session_pair_recv(&g_pair, x, place, kpnp_msg_type_of(type), body);
	CHECK(*dead ? r == KPNP_E_CLOSED : one_of(r, ok, COUNT_OF(ok)));
	if (r == KPNP_E_PROTOCOL) {
		CHECK(kpnp_test_pair_proto_error(x) != 0u);
		*dead = true;
	}
	events_bounded(x, at);
	client_events();
	server_events();
	return r;
}

/* The queue of x and the index of one of its messages from the argument; false when it is empty. */
static bool pick(uint8_t a, kpnp_test_pair_side **from, size_t *i)
{
	*from = (a & 1u) != 0u ? cli() : srv();
	if ((*from)->out_n == 0u) {
		return false;
	}
	*i = (size_t)(a >> 1) % (*from)->out_n;
	return true;
}

/* Takes message i out of from's queue, its body copied to g_msg; its place and type. */
static kpnp_test_pair_msg take(kpnp_test_pair_side *from, size_t i, bool keep)
{
	kpnp_test_pair_msg m = from->out[from->out_head + i];

	memcpy(g_msg, &from->out_bytes[m.off], m.len);
	if (!keep) {
		memmove(&from->out[from->out_head + i], &from->out[from->out_head + i + 1u],
			(from->out_n - i - 1u) * sizeof from->out[0]);
		from->out_n--;
		if (from->out_n == 0u) {
			from->out_head = 0u;
			from->out_used = 0u;
		}
	}
	return m;
}

/* A message given as it was sent: the oldest (mode bit 0 clear) or any, kept for a second delivery (bit 1). */
static void deliver(kpnp_test_pair_side *from, size_t i, uint8_t mode)
{
	kpnp_test_pair_side *to = from == cli() ? srv() : cli();
	kpnp_test_pair_msg m = take(from, (mode & 1u) != 0u ? i : 0u, (mode & 2u) != 0u);
	kpnp_span body = kpnp_span_of(g_msg, m.len);

	if (to == cli() && m.type.v == KPNP_MSG_SNAP) {
		keep_part(body);
	}
	(void)give(to, m.place, m.type.v, body);
}

static void op_deliver(reader *in)
{
	uint8_t mode = next_byte(in);
	kpnp_test_pair_side *from;
	size_t i;

	if (pick(next_byte(in), &from, &i)) {
		deliver(from, i, mode);
	}
}

static void op_drop(reader *in)
{
	kpnp_test_pair_side *from;
	size_t i;

	if (pick(next_byte(in), &from, &i)) {
		(void)take(from, i, false);
	}
}

/* A message with a byte changed (position, xor), or cut short (bit 0 of the mode); the side that takes it is no
   longer judged by value. */
static void op_mutate(reader *in)
{
	uint8_t mode = next_byte(in);
	uint8_t pos = next_byte(in);
	uint8_t x = next_byte(in);
	kpnp_test_pair_side *from;
	kpnp_test_pair_msg m;
	size_t i;

	if (!pick(next_byte(in), &from, &i)) {
		return;
	}
	m = take(from, i, false);
	if ((mode & 1u) != 0u) {
		m.len = m.len == 0u ? 0u : (size_t)pos % m.len;
	} else if (m.len != 0u) {
		g_msg[((size_t)pos + (size_t)(mode >> 1) * 256u) % m.len] ^= x == 0u ? 1u : x;
	}
	*(from == cli() ? &g_o.s_tainted : &g_o.c_tainted) = true;
	(void)give(from == cli() ? srv() : cli(), m.place, m.type.v, kpnp_span_of(g_msg, m.len));
}

/* Every message both ways, oldest first, until none is left. */
static void op_round(reader *in)
{
	size_t k;

	(void)in;
	kpnp_test_session_pair_drain(cli());
	kpnp_test_session_pair_drain(srv());
	for (k = 0u; k < 4u * KPNP_TEST_PAIR_OUTBOX && (cli()->out_n != 0u || srv()->out_n != 0u); k++) {
		deliver(cli()->out_n != 0u ? cli() : srv(), 0u, 0u);
	}
}

/* A fuzzed body to the side that receives its type: after the receiver's level serial (bit 0 of the mode) or not,
   up to FUZZ_BODY bytes from the input. */
static void op_fuzzed(reader *in)
{
	static const struct {
		uint64_t type;
		kpnp_reg_place place;
		bool to_server;
	} kinds[] = {
		{KPNP_MSG_INPUT, KPNP_PLACE_D, true},        {KPNP_MSG_SNAP, KPNP_PLACE_D, false},
		{KPNP_MSG_EVENT, KPNP_PLACE_D, false},       {KPNP_MSG_CEVENT, KPNP_PLACE_S0, true},
		{KPNP_MSG_CLASSDEF, KPNP_PLACE_S0, false},   {KPNP_MSG_TABLEDEF, KPNP_PLACE_S0, false},
		{KPNP_MSG_TABLESET, KPNP_PLACE_S0, false},   {KPNP_MSG_BASELINE, KPNP_PLACE_S0, false},
	};
	uint8_t mode = next_byte(in);
	size_t k = (size_t)(mode >> 1) % COUNT_OF(kinds);
	size_t len = next_byte(in);
	size_t n = 0u;
	size_t i;

	if ((mode & 1u) != 0u) {
		n = put_varint(g_msg, kinds[k].to_server ? g_o.srv_serial : g_o.cli_serial);
	}
	for (i = 0u; i < len && in->at < in->n; i++) {
		g_msg[n++] = next_byte(in);
	}
	*(kinds[k].to_server ? &g_o.s_tainted : &g_o.c_tainted) = true;
	(void)give(kinds[k].to_server ? srv() : cli(), kinds[k].place, kinds[k].type, kpnp_span_of(g_msg, n));
}

/* 8.3, REQ-BASE-002: an INPUT of the server's level, no command, naming a snapshot above every one made (bit 0) or
   one below (the server's session then judges it as any other). */
static void op_ack_ahead(reader *in)
{
	uint8_t a = next_byte(in);
	uint64_t snap = (a & 1u) != 0u ? g_o.made + 1u + (a >> 1) : (a >> 1) % (g_o.made + 1u);
	size_t n = put_varint(g_msg, g_o.srv_serial);
	bool dead = g_o.s_dead;
	kpnp_result r;

	n += put_varint(g_msg + n, snap);
	n += put_varint(g_msg + n, 0u);
	n += put_varint(g_msg + n, 0u);
	r = give(srv(), KPNP_PLACE_D, KPNP_MSG_INPUT, kpnp_span_of(g_msg, n));
	if ((a & 1u) != 0u && !dead) {
		CHECK(r == KPNP_E_PROTOCOL && kpnp_test_pair_proto_error(srv()) == KPNP_DIAG_ACK_AHEAD);
	}
}

/* ---- the calls ---- */

static kpnp_session_send_room room_of(uint64_t credit)
{
	kpnp_session_send_room r;

	memset(&r, 0, sizeof r);
	r.credit = credit;
	r.room = UINT64_C(1) << 30;
	r.direct_max = 1200u;
	r.header = 14u;
	r.entry = 32u;
	return r;
}

/* A refused call queued nothing. */
static void refusal_queued_nothing(kpnp_result r, const kpnp_test_pair_side *x, size_t sent)
{
	if (r == KPNP_E_STATE || r == KPNP_E_INVALID) {
		CHECK(x->sent_n == sent);
	}
}

/* The world's next tick stored, and the client's snapshot of it made with the room of the run. */
static void op_snapshot(reader *in)
{
	static const kpnp_result ok[] = {KPNP_OK, KPNP_E_STATE, KPNP_E_CLOSED, KPNP_E_NOMEM, KPNP_E_LIMIT};
	kpnp_session_send_room room = room_of((next_byte(in) & 1u) != 0u ? g_room : UINT64_C(1) << 30);
	kpnp_snapenc_in view = kts_in(g_t, 0u, 1u, 0u);
	kpnp_session_snap_in s;
	size_t sent = srv()->sent_n;
	kpnp_result r;

	g_w_seed = SEEDS; /* g_w is put back before the next input */
	kc_world_step(g_w);
	kts_world_tick(g_t, g_w);
	kts_world_view(g_t, g_w, 0u, &view);
	CHECK(g_t->faults == 0u);
	memset(&s, 0, sizeof s);
	s.room = &room;
	s.enc = g_t->enc;
	s.ts = g_t->ts;
	s.player.cls = g_t->cls[KC_PLAYER + 1u];
	s.player.row = g_t->player;
	s.vis = view.vis;
	s.visible = view.visible;
	s.visible_count = view.visible_count;
	s.interval = kpnp_dur_of(INTERVAL);
	s.out = kpnp_mspan_of(g_t->out, sizeof g_t->out);
	s.made = &g_made;
	r = kpnp_session_snap_tx_begin(srv()->s, &s, g_pair.now);
	CHECK(one_of(r, ok, COUNT_OF(ok)) && (!g_o.s_dead || r == KPNP_E_CLOSED));
	g_o.made += r == KPNP_OK ? 1u : 0u;
	kpnp_test_session_pair_drain(srv());
	refusal_queued_nothing(r, srv(), sent);
}

/* 10: a command of the client (bit 0) or an INPUT that only acknowledges. */
static void op_input(reader *in)
{
	static kpnp_wval zero[KC_MAX_FIELDS]; /* all zero */
	kpnp_session_send_room room = room_of(UINT64_C(1) << 30);
	kpnp_cmd_num num = kpnp_cmd_num_of(0u);
	size_t sent = cli()->sent_n;
	kpnp_result r;

	if ((next_byte(in) & 1u) != 0u) {
		r = kpnp_session_input_command(cli()->s, zero, &room, g_pair.now, &num);
		if (r == KPNP_OK && num.v < NUMBERS) {
			g_o.cmd_level[num.v] = g_o.cli_serial;
		}
	} else {
		r = kpnp_session_input_ack(cli()->s, &room, g_pair.now);
	}
	CHECK(!g_o.c_dead || r == KPNP_E_CLOSED);
	kpnp_test_session_pair_drain(cli());
	refusal_queued_nothing(r, cli(), sent);
	if (r == KPNP_OK) {
		client_input_names_held(cli());
	}
}

/* 7.2: stream 0 of the server acknowledged to its end (its declarations with it). */
static void op_s0_acked(reader *in)
{
	(void)in;
	CHECK(kpnp_session_note_s0_acked(srv()->s, srv()->s->s0_end) == KPNP_OK);
}

/* The server sends level serial: the classic tables and classes, its store and encoder begun again, and the
   model's level with it. */
/* The encoder's store and the model begun again for level serial. */
static void store_level(uint64_t serial)
{
	kpnp_tickstore_reset(g_t->ts);
	kpnp_snapenc_level(g_t->enc);
	CHECK(kpnp_tickstore_client_reset(g_t->ts, 0u, KPNP_TICKSTORE_HISTORY_MAX) == KPNP_OK);
	CHECK(kc_ref_level(&g_t->profile, g_t->model, serial) == KREF_OK);
}

static kpnp_result send_level(uint64_t serial)
{
	size_t i;

	kpnp_test_pair_level_init(&g_level, serial, "main");
	kpnp_test_pair_level_tables(&g_level, g_t->profile.tdef, KC_TABLES);
	for (i = 1u; i <= KC_CLASSES; i++) {
		CHECK(kpnp_test_pair_level_compiled(&g_level, g_t->cls[i]) == KPNP_OK);
	}
	store_level(serial);
	kpnp_arena_reset(&g_block);
	CHECK(kpnp_session_set_level_ctx(srv()->s, &g_t->ctx, &g_t->profile.env) == KPNP_OK);
	CHECK(kpnp_session_decl_set_batch(srv()->s, KC_TABLES + KC_CLASSES) == KPNP_OK);
	CHECK(kpnp_session_level_block(srv()->s, &g_block) == KPNP_OK);
	g_o.srv_serial = serial;
	return kpnp_session_send_level(srv()->s, &g_level.set, UINT64_MAX, g_pair.now, NULL);
}

/* 7.1: the server's next level. */
static void op_level(reader *in)
{
	(void)in;
	if (g_o.s_dead) {
		return;
	}
	g_level_moved = true;
	CHECK(send_level(g_o.srv_serial + 1u) == KPNP_OK);
	kpnp_test_session_pair_drain(srv());
}

/* 11.1: the client enters its latest level, as an engine does once it has loaded it. */
static void op_enter(reader *in)
{
	size_t sent = cli()->sent_n;
	kpnp_result r = kpnp_session_send_enter(cli()->s, kpnp_level_serial_of(g_o.cli_serial), g_pair.now);

	(void)in;
	kpnp_test_session_pair_drain(cli());
	refusal_queued_nothing(r, cli(), sent);
}

/* Time passes; the server's held messages whose wait is over go. */
static void op_time(reader *in)
{
	static const uint64_t dts[] = {1000u, 25000u, 100000u, 1000000u};

	g_pair.now = kpnp_time_of(g_pair.now.v + dts[next_byte(in) % COUNT_OF(dts)]);
	(void)kpnp_session_tick(srv()->s, g_pair.now);
	kpnp_test_session_pair_drain(srv());
	server_events();
}

typedef void (*op_fn)(reader *in);

static const op_fn g_ops[] = {
	op_round,   op_deliver,  op_deliver, op_deliver, op_drop,     op_mutate, op_fuzzed, op_ack_ahead,
	op_snapshot, op_snapshot, op_input,  op_input,   op_s0_acked, op_level,  op_enter,  op_time,
};

/* The pair connected, the client's level arena large enough for its snapshots, and level 1 sent, entered and
   acknowledged. */
static void pair_open(void)
{
	kpnp_params_config c = kpnp_test_pair_config(KPNP_FROM_CLIENT);
	kpnp_params_config s = kpnp_test_pair_config(KPNP_FROM_SERVER);
	kpnp_arena_config a = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_level_mem, sizeof g_level_mem), NULL);

	c.own.max_entities = ENTITIES;
	c.own.history = HISTORY;
	CHECK(kpnp_test_session_pair_connect(&g_pair, &c, &s, kpnp_time_of(T0)) == KPNP_OK);
	kpnp_arena_release(&cli()->level);
	kpnp_test_arena_start(&cli()->level);
	CHECK(kpnp_arena_init(&cli()->level, &a) == KPNP_OK);
	CHECK(send_level(1u) == KPNP_OK);
	op_round(NULL);
	op_enter(NULL);
	op_round(NULL);
	op_s0_acked(NULL);
	CHECK(g_o.cli_serial == 1u && !g_o.c_dead && !g_o.s_dead);
}

/* The bytes at the start of an arena's fixed memory of cap bytes that hold what it handed out. */
static size_t held(const kpnp_arena *a, size_t cap)
{
	size_t n = kpnp_arena_used(a) + KPNP_ALIGN_MAX;

	return n < cap ? n : cap;
}

/* Side x put back as from saved it: its arenas and the bytes they handed out, its queue and the bytes queued, and
   its logs as far as they go (the rest of its buffers holds nothing a later call reads). */
static void side_put(kpnp_test_pair_side *x, const kpnp_test_pair_side *from)
{
	x->conn = from->conn;
	x->level = from->level;
	memcpy(x->conn_mem, from->conn_mem, held(&from->conn, sizeof x->conn_mem));
	memcpy(x->level_mem, from->level_mem, held(&from->level, sizeof x->level_mem));
	x->s = from->s;
	memcpy(x->out, from->out, sizeof x->out);
	x->out_head = from->out_head;
	x->out_n = from->out_n;
	memcpy(x->out_bytes, from->out_bytes, from->out_used);
	x->out_used = from->out_used;
	memcpy(x->sent, from->sent, sizeof x->sent);
	x->sent_n = from->sent_n;
	memcpy(x->acts, from->acts, sizeof x->acts);
	x->act_n = from->act_n;
	memcpy(x->evs, from->evs, from->ev_n * sizeof x->evs[0]);
	x->ev_n = from->ev_n;
	x->overflow = from->overflow;
	x->rx_result = from->rx_result;
	x->take_result = from->take_result;
}

/* The pair as pair_open leaves it: opened for the first input and saved, then put back for each input after (the
   sessions live in the pair's and these static arenas, at the same addresses), so that every input starts from the
   same bytes without the cost of a sign-on; the encoder's store and the model begun again; the world of the seed of
   config at tick 0; the room of config. */
static void run_open(uint8_t config)
{
	static const uint64_t rooms[] = {UINT64_C(1) << 30, 1500u, 700u, 300u};
	kc_world_config wc = {1u + (config & 0x0Fu), 1u, 20u, 8u, ENTITIES, {0}};
	size_t i;

	memset(g_parts, 0, sizeof g_parts);
	if (g_saved == NULL) {
		memset(&g_o, 0, sizeof g_o);
		pair_open();
		g_saved = malloc(sizeof *g_saved);
		CHECK(g_saved != NULL);
		g_saved->pair = g_pair;
		g_saved->level = g_level;
		g_saved->block = g_block;
		memcpy(g_saved->block_mem, g_block_mem, sizeof g_block_mem);
		memcpy(g_saved->level_mem, g_level_mem, sizeof g_level_mem);
		g_saved->o = g_o;
	} else {
		side_put(&g_pair.client, &g_saved->pair.client);
		side_put(&g_pair.server, &g_saved->pair.server);
		g_pair.now = g_saved->pair.now;
		g_level = g_saved->level;
		g_block = g_saved->block;
		memcpy(g_block_mem, g_saved->block_mem, held(&g_block, sizeof g_block_mem));
		memcpy(g_level_mem, g_saved->level_mem, held(&g_saved->pair.client.level, sizeof g_level_mem));
		g_o = g_saved->o;
		if (g_w_seed == SEEDS || g_level_moved) {
			store_level(1u); /* a tick was stored or a level begun since the store and model were last begun */
			g_level_moved = false;
		}
		for (i = 0u; i < MAPS; i++) {
			g_maps[i]->number = 0u; /* as the client's LEVEL left them */
		}
	}
	if (g_w0[config & 0x0Fu] == NULL) {
		g_w0[config & 0x0Fu] = kc_world_create(&wc); /* the seed's world, copied for each input that has it */
	}
	CHECK(g_w0[config & 0x0Fu] != NULL);
	if (g_w_seed != (config & 0x0Fu)) {
		*g_w = *g_w0[config & 0x0Fu];
		g_w_seed = config & 0x0Fu;
	}
	g_room = rooms[(config >> 4) & 3u];
}

/* ---- the same input, the same run ----
   Every input starts from the same bytes (run_open), so an input given again makes the same run. The target keeps a
   digest of the last RUNS inputs and of what each run did (the message types both sessions sent, the events they
   gave, their first refusals, and what the oracle followed), and checks an input given again against it: state an
   input left behind that run_open does not put back shows as a different run. The seeds give one input twice with
   others between. */

#define RUNS 16u
#define FNV_BASIS UINT64_C(0xCBF29CE484222325)
#define FNV_PRIME UINT64_C(0x100000001B3)

typedef struct run_mark {
	bool made;
	uint64_t input;
	uint64_t result;
} run_mark;

static run_mark g_runs[RUNS];

static uint64_t fnv(uint64_t h, const uint8_t *b, size_t n)
{
	size_t i;

	for (i = 0u; i < n; i++) {
		h = (h ^ b[i]) * FNV_PRIME;
	}
	return h;
}

static uint64_t fnv_u64(uint64_t h, uint64_t v)
{
	uint8_t b[8];
	size_t i;

	for (i = 0u; i < sizeof b; i++) {
		b[i] = (uint8_t)(v >> (8u * i));
	}
	return fnv(h, b, sizeof b);
}

/* What side x did in the run: the types it sent, the events it gave, its first refusals. */
static uint64_t side_digest(uint64_t h, const kpnp_test_pair_side *x)
{
	size_t i;

	h = fnv_u64(fnv_u64(h, (uint64_t)x->sent_n), (uint64_t)x->ev_n);
	for (i = 0u; i < x->sent_n && i < COUNT_OF(x->sent); i++) {
		h = fnv_u64(h, x->sent[i].v);
	}
	for (i = 0u; i < x->ev_n && i < COUNT_OF(x->evs); i++) {
		const kpnp_session_event *e = &x->evs[i].e;

		h = fnv_u64(fnv_u64(fnv_u64(h, (uint64_t)e->kind), e->serial.v), e->snap.v);
		h = fnv_u64(fnv_u64(h, e->cmd.v), (uint64_t)e->entities);
	}
	h = fnv_u64(fnv_u64(h, (uint64_t)x->rx_result), (uint64_t)x->take_result);
	return fnv_u64(h, x->overflow ? 1u : 0u);
}

static uint64_t run_digest(void)
{
	uint64_t h = side_digest(side_digest(FNV_BASIS, cli()), srv());

	h = fnv_u64(fnv_u64(fnv_u64(h, g_o.made), g_o.newest), g_o.newest_level);
	h = fnv_u64(fnv_u64(fnv_u64(h, g_o.given), g_o.srv_serial), g_o.cli_serial);
	return fnv_u64(h, (uint64_t)(g_o.c_dead ? 1u : 0u) | (g_o.s_dead ? 2u : 0u) | (g_o.c_tainted ? 4u : 0u) |
		(g_o.s_tainted ? 8u : 0u));
}

/* The run of input (its digest) against the last run of the same input, if one is kept; then kept. */
static void run_same(uint64_t input)
{
	run_mark *m = &g_runs[input % RUNS];
	uint64_t result = run_digest();

	CHECK(!m->made || m->input != input || m->result == result);
	m->made = true;
	m->input = input;
	m->result = result;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	reader in = {data, size, 1u};
	size_t ops;

	if (size == 0u || size > MAX_INPUT) {
		return 0;
	}
	ready();
	run_open(data[0]);
	for (ops = 0u; ops < MAX_OPS && in.at < in.n; ops++) {
		g_ops[next_byte(&in) % COUNT_OF(g_ops)](&in);
	}
	run_same(fnv_u64(fnv(FNV_BASIS, data, size), (uint64_t)size));
	return 0;
}
