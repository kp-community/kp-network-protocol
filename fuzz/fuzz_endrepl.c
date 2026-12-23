/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The fuzz target of replication between the endpoints (kpnp/kpnp.h): a real server and a real client joined in
   memory (kpnp_test_repl.h), both on one allocator of the target's own (below) that never fails, signed on to the
   classic level and entered, and then driven by fuzzed calls of both sides while the datagrams between them are
   lost, given twice, given out of order, cut short or given with a byte changed.

   Input layout:
     byte 0: config, below 16 (bits 0..1: the client's mtu, the harness's, 576, 900 or 1392; bits 2..3: its
                     max_parts, the harness's, 1, 2 or 4; the four bits also choose the world's seed); an input
                     whose first byte is 16 or more is none
     rest:   operations, one byte each with its arguments after it (the op table below): the polls of both sides,
             the delivery of one datagram either way (as polled, out of order, twice, cut short, or with a byte
             changed), a world tick and its snapshot, an EVENT (reliable or not), a LEGACY or GAMEDATA unit (a
             stuffed text among them), a command and a console command of the client, a baseline or a table entry
             declared mid-level, a level change, a restart and a reconnect (the first and last followed by
             CHANGE_KEY, CHANGES of them at most), the client's close, and time.

   The rules checked after every call, each from kpnp/kpnp.h (the function or paragraph in brackets):
     - every result is one the header lists for the call: a datagram the client is given is KPNP_OK,
       KPNP_DISCARDED, KPNP_NOT_MINE, KPNP_E_PROTOCOL, KPNP_E_NOMEM or KPNP_E_CLOSED [kpnp_client_datagram]; one
       the server is given KPNP_OK, KPNP_DISCARDED or KPNP_NOT_MINE [kpnp_server_datagram]; and so for each call
       the operations make;
     - a connection ends only as the header allows [the causes, kpnp_ev_closed]: the peer's CLOSE (by_peer 1; a
       client reads a reason it does not know as 1, REQ-CLOSE-009), a protocol error (reason 1 and a protocol
       diagnostic; on the client after a datagram that was KPNP_E_PROTOCOL), a fault of the side's own (reason 1,
       KPNP_DIAG_OWN_FAULT; on the client after a datagram that was KPNP_E_NOMEM [kpnp_client_config,
       kpnp_client_datagram]), silence (reason 0), the server's limits answer (reason 2, on a server only
       [kpnp_server_snapshot]), a unit whose first byte is 9 or 10 (reason 0 or 6 [kpnp_server_game_bytes]), and
       the calls' own closes (reason 6 for a restart [the server's levels, before kpnp_server_create], reason 0 for
       the client's); once the server's end of the connection has been given with its reason, the client's CLOSE
       carries that reason. Each close must also have its occasion: the oracle records what each operation
       entitles (a restart, a unit of 9 or 10, the client's close, time passed, a changed datagram given to either
       side, KPNP_E_NOMEM seen) and a close no operation entitled fails; a client told KPNP_E_PROTOCOL or
       KPNP_E_NOMEM by a datagram has closed by the end of the input;
     - the client's KPNP_CEV_SNAPSHOT numbers rise, and kpnp_client_snapshot_read of each, once the events of its
       datagram are taken, gives the event's entities [kpnp_client_snapshot_read], unless a LEVEL came after it
       (KPNP_E_STATE) or the close (KPNP_E_CLOSED, [Attempts]); the server's KPNP_SEV_INPUT numbers rise on a
       connection;
     - while the client has taken no changed datagram: every snapshot reads, the EVENTs sent reliably arrive at most
       once each and in the order sent (one given just before a LEVEL may be dropped and counted), and the LEGACY
       units sent reliably arrive whole, once each, in the order sent, none left out before one that arrives;
     - a console text whose first word, found with every byte from 0x80 on separating as well, is a protocol 32
       sign-on or download command is refused with KPNP_E_INVALID, and no other text is [kpnp_client_console];
       a LEGACY unit of a stuffed text holding a sign-on or level-change command, a quoted "cmd" or a quoted
       sign-on word included, is refused with KPNP_E_INVALID, and one of other commands is not
       [kpnp_server_game_bytes];
     - KPNP_E_NOMEM only from the calls whose text names it; with this allocator and the default budgets it is
       reported on stderr once, not asserted absent;
     - at the end both sides are destroyed, nothing is left allocated, and no block was released twice or with
       another size.

   The same entry point is linked into the libFuzzer binary fuzz_endrepl (clang-fuzz) and into the smoke test every
   preset runs (fuzz_smoke_main.c). A broken rule aborts, which the fuzzer reports as a crash. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FUZZ_TARGET "fuzz_endrepl"
#include "base/kpnp_count.h"
#include "fuzz_check.h"
#include "kpnp/diag.h"
#include "kpnp_test_repl.h"

#define MAX_INPUT 4096u
#define MAX_OPS 64u
#define QUEUE 32u
#define STEP_US UINT64_C(10000)
#define MARK 'u'      /* the second byte of a LEGACY unit sent reliably; 'v' for one sent unreliably */
#define PENDING 16u
#define CHANGES 2u
#define CHANGE_KEY 0x4Cu /* the byte after the op of a level change or a reconnect: each declares a level, which costs
                            as much as many other ops, so that random bytes seldom ask for one */
#define UNIT_LEN 7u   /* 12, the mark, four hexadecimal digits of its number, and a zero byte */

/* 5.6: the occasions for a close that the operations of the input gave on the current connection (oracle.occ). */
#define OCC_LEAVE 0x01u    /* the client's close (reason 0) */
#define OCC_END0 0x02u     /* the server ended it with reason 0: a unit whose first byte is 9 */
#define OCC_END6 0x04u     /* with reason 6: a restart, or a unit whose first byte is 10 */
#define OCC_TIME 0x08u     /* time passed: silence */
#define OCC_CHANGED 0x10u  /* a changed datagram was given to either side: any close of a protocol error, and a
                              CLOSE of any reason (its reason byte may be the change) */
#define OCC_FAULT 0x20u    /* memory was refused: the heap had none, or a call gave KPNP_E_NOMEM */
#define OCC_LIMITS 0x40u   /* a snapshot, a level or a declaration asked of the server: its limits answer */

/* A datagram on its way: its bytes. */
typedef struct dgram {
	uint8_t b[SH_DG];
	size_t n;
} dgram;

/* The datagrams one side gave that the other has not been given. */
typedef struct queue {
	dgram d[QUEUE];
	size_t n;
} queue;

/* What the oracle knows of the pair's current connection. */
typedef struct oracle {
	bool c_closed;             /* the client's KPNP_CEV_CLOSED was taken */
	bool s_closed;             /* the server's KPNP_SEV_CLOSED of the connection was taken */
	uint64_t s_reason;         /* and its reason */
	bool c_tainted;            /* the client took a datagram that was changed on its way: values are not checked */
	uint32_t c_expect;         /* the cause the client's close must give: a datagram was KPNP_E_PROTOCOL or
	                              KPNP_E_NOMEM (0: any) */
	uint64_t snap;             /* the newest KPNP_CEV_SNAPSHOT number */
	uint64_t input;            /* the newest KPNP_SEV_INPUT command */
	uint32_t ev_sent;          /* EVENTs sent reliably, and the number of the latest the client gave */
	uint32_t ev_seen;
	uint32_t unit_sent;        /* LEGACY units sent reliably, and the number of the latest the client gave */
	uint32_t unit_seen;
	uint32_t occ;              /* the occasions for a close the operations gave (OCC_*) */
	bool ended;                /* the run cannot go on (a reconnect failed) */
} oracle;

typedef struct reader {
	const uint8_t *p;
	size_t n;
	size_t at;
} reader;

/* The snapshot events of one batch, read once the batch is taken; whether a LEVEL or the close came after one. */
typedef struct pending {
	kpnp_snap_num num[PENDING];
	size_t entities[PENDING];
	size_t n;
	bool level;
	bool closed;
} pending;

static krepl g_r;
static pending g_pend;
static queue g_s2c;
static queue g_c2s;
static oracle g_o;
static dgram g_tmp;
static gs_edict g_rows[KC_MAX_EDICTS];
static kpnp_entity g_ents[KC_MAX_EDICTS];
static kpnp_class_id g_cls[KC_MAX_EDICTS];
static bool g_nomem_told;
static size_t g_changes;    /* level changes and reconnects of the input, CHANGES at most: each declares a level */

static uint8_t next_byte(reader *in)
{
	return in->at < in->n ? in->p[in->at++] : 0u;
}

/* KPNP_E_NOMEM where the header names it: an occasion for a fault's close, told on stderr once, never asserted
   absent. */
static void nomem_seen(const char *call)
{
	g_o.occ |= OCC_FAULT;
	if (!g_nomem_told) {
		(void)fprintf(stderr, "fuzz_endrepl: KPNP_E_NOMEM from %s (counted, not a failure)\n", call);
		g_nomem_told = true;
	}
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

#define CHECK_IN(r, list) CHECK(one_of((r), (list), COUNT_OF(list)))

/* ---- the memory of both sides ----
   Both endpoints take their memory from one heap at a fixed address: blocks laid one after the other, each followed
   by a gap, a released block given again only for a request of its size or a little less. Since the heap never
   moves, the whole state of a pair just entered (the heap's bytes and table, the pair, the world) is saved once a
   configuration and put back at the start of each input, so that every input starts from the same bytes, as a pair
   opened afresh would, without the cost of a sign-on each time. Under AddressSanitizer a released block and every
   gap are poisoned, so that a use after release or past a block's end is still reported. */

#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define HEAP_ASAN 1
#endif
#endif
#if !defined(HEAP_ASAN) && defined(__SANITIZE_ADDRESS__)
#define HEAP_ASAN 1
#endif
#ifdef HEAP_ASAN
#include <sanitizer/asan_interface.h>
#define POISON(p, n) ASAN_POISON_MEMORY_REGION((p), (n))
#define UNPOISON(p, n) ASAN_UNPOISON_MEMORY_REGION((p), (n))
#else
#define POISON(p, n) ((void)(p), (void)(n))
#define UNPOISON(p, n) ((void)(p), (void)(n))
#endif

#define HEAP_BYTES ((size_t)32 << 20)
#define BLOCKS 1024u
#define GAP 16u
#define CONFIGS 16u
#define FILL_NEW 0xA5u

typedef struct block {
	size_t at;      /* its offset in the heap */
	size_t cap;     /* the bytes it can hold */
	size_t bytes;   /* the bytes asked for */
	bool live;
} block;

typedef struct heap {
	size_t used;
	size_t n;
	size_t live;
	bool misuse;    /* a release of a block not live, or with another size */
	block b[BLOCKS];
} heap;

/* A pair just entered, saved: the heap's state and bytes, the pair, and its world's state. */
typedef struct saved {
	bool made;
	heap h;
	uint8_t *mem;
	krepl r;
	kc_world *world;
	bool moved;     /* an input stepped the world since it was put back */
} saved;

static uint8_t g_heap_mem[HEAP_BYTES];
static heap g_heap;
static saved g_saved[CONFIGS];
static saved *g_cur;        /* the saved pair of the input */

static void *heap_allocate(void *ctx, size_t bytes, size_t align)
{
	heap *h = ctx;
	uintptr_t base = (uintptr_t)g_heap_mem;
	block *k = NULL;
	size_t i;

	for (i = 0u; i < h->n && k == NULL; i++) {
		block *x = &h->b[i];

		if (!x->live && x->cap >= bytes && x->cap - bytes <= x->cap / 4u && (base + x->at) % align == 0u) {
			k = x;
		}
	}
	if (k == NULL) {
		size_t at = (size_t)(((base + h->used + align - 1u) & ~(uintptr_t)(align - 1u)) - base);

		if (h->n == BLOCKS || at > HEAP_BYTES || HEAP_BYTES - at < bytes || HEAP_BYTES - at - bytes < GAP) {
			g_o.occ |= OCC_FAULT; /* a side may close for a fault of its own */
			return NULL;
		}
		k = &h->b[h->n++];
		k->at = at;
		k->cap = bytes;
		h->used = at + bytes + GAP;
	}
	k->bytes = bytes;
	k->live = true;
	h->live++;
	UNPOISON(g_heap_mem + k->at, bytes);
	memset(g_heap_mem + k->at, (int)FILL_NEW, bytes);
	return g_heap_mem + k->at;
}

static void heap_release(void *ctx, void *p, size_t bytes)
{
	heap *h = ctx;
	size_t i;

	for (i = 0u; i < h->n; i++) {
		block *x = &h->b[i];

		if (g_heap_mem + x->at == (uint8_t *)p && x->live) {
			h->misuse = h->misuse || x->bytes != bytes;
			x->live = false;
			h->live--;
			POISON(g_heap_mem + x->at, x->cap);
			return;
		}
	}
	h->misuse = true;
}

static bool heap_clean(void *ctx)
{
	const heap *h = ctx;

	return h->live == 0u && !h->misuse;
}

static const kpnp_allocator g_heap_port = {(uint32_t)sizeof(kpnp_allocator), 0u, &g_heap, heap_allocate,
                                           heap_release};
static const krepl_alloc g_heap_alloc = {&g_heap_port, heap_clean, &g_heap};

/* What the heap's table says of its bytes: the live blocks open, the rest poisoned. */
static void heap_poison(void)
{
	size_t i;

	POISON(g_heap_mem, g_heap.used);
	for (i = 0u; i < g_heap.n; i++) {
		if (g_heap.b[i].live) {
			UNPOISON(g_heap_mem + g_heap.b[i].at, g_heap.b[i].bytes);
		}
	}
}

/* The pair of configuration c entered, saved the first time (opened as krepl_open_alloc opens it) and put back
   every time after. */
static void pair_fresh(size_t c, uint32_t mtu, uint32_t max_parts)
{
	saved *s = &g_saved[c];

	UNPOISON(g_heap_mem, g_heap.used);
	if (!s->made) {
		memset(&g_heap, 0, sizeof g_heap);
		CHECK(krepl_open_alloc(&g_r, 1u + c, mtu, max_parts, &g_heap_alloc) == KPNP_OK);
		UNPOISON(g_heap_mem, g_heap.used); /* the gaps and released blocks the open left are copied too */
		s->h = g_heap;
		s->mem = malloc(g_heap.used);
		s->world = malloc(sizeof *s->world);
		CHECK(s->mem != NULL && s->world != NULL);
		memcpy(s->mem, g_heap_mem, g_heap.used);
		s->r = g_r;
		*s->world = *g_r.world;
		s->made = true;
	} else {
		g_heap = s->h;
		memcpy(g_heap_mem, s->mem, g_heap.used);
		g_r = s->r;
		if (s->moved) {
			*g_r.world = *s->world;
		}
	}
	s->moved = false;
	g_cur = s;
	heap_poison();
}

/* ---- the events ---- */

/* 5.6: whether reason fits cause on the server's side (server) or the client's (kpnp.h, the causes); diag is the
   close_diag of the summary. */
static bool reason_fits(uint32_t cause, uint64_t reason, bool server, uint32_t diag)
{
	const kpnp_diag_info *info = kpnp_diag_info_of(diag);

	switch (cause) {
	case KPNP_CAUSE_PEER:
		return server || reason <= KPNP_CLOSE_CANNOT_HOLD; /* REQ-CLOSE-009 */
	case KPNP_CAUSE_CALLER:
		return reason == KPNP_CLOSE_FINISHED || (server && reason == KPNP_CLOSE_RESTART);
	case KPNP_CAUSE_PROTOCOL:
		return reason == KPNP_CLOSE_PROTOCOL && info != NULL && info->kind == KPNP_DIAGK_PROTOCOL;
	case KPNP_CAUSE_TIMEOUT:
		return reason == KPNP_CLOSE_FINISHED;
	case KPNP_CAUSE_CANNOT_HOLD:
		return server && reason == KPNP_CLOSE_LIMITS;
	case KPNP_CAUSE_FAULT:
		return reason == KPNP_CLOSE_PROTOCOL && diag == KPNP_DIAG_OWN_FAULT;
	default:
		return false;
	}
}

/* 5.6: whether the peer of one side (server: the client) could have sent a CLOSE of reason, from the operations
   of the input: the client sends 0 when it leaves and 1 for a fault; the server 0 or 6 for a unit or a restart, 1
   for a fault and 2 for its limits answer. Any reason once a changed datagram was given. */
static bool peer_could_send(uint64_t reason, bool server)
{
	uint32_t o = g_o.occ;

	if ((o & OCC_CHANGED) != 0u || (reason == KPNP_CLOSE_PROTOCOL && (o & OCC_FAULT) != 0u)) {
		return true;
	}
	if (server) {
		return reason == KPNP_CLOSE_FINISHED && (o & OCC_LEAVE) != 0u;
	}
	return (reason == KPNP_CLOSE_FINISHED && (o & OCC_END0) != 0u) ||
	       (reason == KPNP_CLOSE_RESTART && (o & OCC_END6) != 0u) ||
	       (reason == KPNP_CLOSE_LIMITS && (o & OCC_LIMITS) != 0u);
}

/* 5.6: whether an operation of the input gave the occasion for a close of cause and reason on the server's side
   (server) or the client's. A client's binding that cannot hold a declaration closes as the caller (kpnp.h, the
   causes): only a changed datagram can make one here. */
static bool occasioned(uint32_t cause, uint64_t reason, bool server)
{
	uint32_t o = g_o.occ;

	switch (cause) {
	case KPNP_CAUSE_PEER:
		return peer_could_send(reason, server);
	case KPNP_CAUSE_CALLER:
		if (server) {
			return (o & (reason == KPNP_CLOSE_RESTART ? OCC_END6 : OCC_END0)) != 0u;
		}
		return (o & (OCC_LEAVE | OCC_CHANGED)) != 0u;
	case KPNP_CAUSE_PROTOCOL:
		return (o & OCC_CHANGED) != 0u;
	case KPNP_CAUSE_TIMEOUT:
		return (o & OCC_TIME) != 0u;
	case KPNP_CAUSE_CANNOT_HOLD:
		return (o & OCC_LIMITS) != 0u;
	case KPNP_CAUSE_FAULT:
		return (o & OCC_FAULT) != 0u;
	default:
		return false;
	}
}

/* 5.6: how a connection may end, from either side's event: its form (reason_fits) and its occasion. */
static void judge_closed(const kpnp_ev_closed *c, bool server)
{
	CHECK(c->by_peer == (c->cause == KPNP_CAUSE_PEER ? 1u : 0u));
	CHECK(server || g_o.c_expect == 0u || c->cause == g_o.c_expect);
	CHECK(reason_fits(c->cause, c->reason.v, server, c->summary != NULL ? c->summary->close_diag : 0u));
	CHECK(occasioned(c->cause, c->reason.v, server));
}

/* Each of the server's events. */
static void server_event(const kpnp_server_event *e)
{
	CHECK(e->kind >= KPNP_SEV_CONNECTED && e->kind <= KPNP_SEV_DIAGNOSTIC);
	if (e->conn.v != g_r.cid.v) {
		return; /* a connection a reconnect replaced */
	}
	if (e->kind == KPNP_SEV_CLOSED) {
		judge_closed(&e->u.closed, true);
		g_o.s_closed = true;
		g_o.s_reason = e->u.closed.reason.v;
	} else if (e->kind == KPNP_SEV_INPUT) {
		CHECK(e->u.input.cmd.v > g_o.input); /* 10: each command once, numbers rising */
		g_o.input = e->u.input.cmd.v;
	}
}

/* kpnp_client_snapshot_read of snapshot n into room for every entity. */
static kpnp_result read_snapshot(kpnp_snap_num n, size_t *count)
{
	kpnp_rows_out out;
	gs_player player;
	kpnp_result r;

	memset(&out, 0, sizeof out);
	out.size = (uint32_t)sizeof out;
	out.player_row = &player;
	out.entities = g_ents;
	out.class_of = g_cls;
	out.rows = g_rows;
	out.row_stride = sizeof g_rows[0];
	out.capacity = KC_MAX_EDICTS;
	r = kpnp_client_snapshot_read(g_r.c.c, n, &out);
	*count = out.count;
	return r;
}

/* 8.1: a snapshot event: numbers rise; the snapshot is read once the events the datagram gave are taken. */
static void client_snapshot(const kpnp_client_event *e)
{
	CHECK(e->u.snapshot.number.v > g_o.snap);
	g_o.snap = e->u.snapshot.number.v;
	if (g_pend.n < PENDING) {
		g_pend.num[g_pend.n] = e->u.snapshot.number;
		g_pend.entities[g_pend.n++] = e->u.snapshot.entities;
	}
}

/* 8.1: each snapshot of the events just taken reads with its event's entities: always while the client took no
   changed datagram, else KPNP_E_CANNOT_HOLD for a value its binding cannot hold, and a LEVEL taken after the event
   drops it (KPNP_E_STATE) [kpnp_client_snapshot_read]; a close ends every call (KPNP_E_CLOSED) [Attempts]. */
static void read_pending(void)
{
	size_t i;

	for (i = 0u; i < g_pend.n; i++) {
		size_t count = 0u;
		kpnp_result r = read_snapshot(g_pend.num[i], &count);

		if (g_pend.closed) {
			CHECK(r == KPNP_E_CLOSED);
		} else if (r == KPNP_OK) {
			CHECK(count == g_pend.entities[i]);
		} else {
			CHECK((r == KPNP_E_STATE && g_pend.level) || (r == KPNP_E_CANNOT_HOLD && g_o.c_tainted));
		}
	}
	memset(&g_pend, 0, sizeof g_pend);
}

/* 9.1: an EVENT of the sound class: one sent reliably carries its number in origin.x, one sent unreliably the
   number's negative; those sent reliably arrive once each and in order. */
static void client_sound(const kpnp_client_event *e)
{
	gs_sound row;
	float x;

	if (e->u.event.cls.v != KC_SOUND + 1u || e->u.event.row.n < sizeof row || g_o.c_tainted) {
		return;
	}
	memcpy(&row, e->u.event.row.p, sizeof row);
	x = row.origin[0];
	if (x > 0.0f) {
		CHECK(x > (float)g_o.ev_seen && x <= (float)g_o.ev_sent);
		g_o.ev_seen = (uint32_t)x;
	}
}

/* 9.2: the LEGACY units sent reliably that the bytes hold, each whole: once each and in order. */
static void client_units(kpnp_span u)
{
	size_t i;

	for (i = 0u; g_o.c_tainted == false && i + UNIT_LEN <= u.n; i++) {
		unsigned v = 0u;
		char text[5];

		if (u.p[i] != 12u || u.p[i + 1u] != (uint8_t)MARK || u.p[i + UNIT_LEN - 1u] != 0u) {
			continue;
		}
		memcpy(text, u.p + i + 2u, 4u);
		text[4] = '\0';
		CHECK(sscanf(text, "%4x", &v) == 1);
		CHECK(v == g_o.unit_seen + 1u && v <= g_o.unit_sent);
		g_o.unit_seen = v;
	}
}

/* Each of the client's events; READY is answered with ENTER, as an engine that has loaded the level does. */
static void client_event(const kpnp_client_event *e)
{
	/* kpnp.h, kpnp_client_enter, and Sending (above kpnp_client_create): KPNP_E_BUFFER when stream 0 has no room */
	static const kpnp_result enter[] = {KPNP_OK, KPNP_E_STATE, KPNP_E_BUFFER, KPNP_E_CLOSED};

	CHECK(e->kind >= KPNP_CEV_CONNECTED && e->kind <= KPNP_CEV_DIAGNOSTIC);
	switch (e->kind) {
	case KPNP_CEV_CLOSED:
		judge_closed(&e->u.closed, false);
		g_pend.closed = true;
		CHECK(e->u.closed.cause != KPNP_CAUSE_PEER || !g_o.s_closed || g_o.c_tainted ||
		      e->u.closed.reason.v == (g_o.s_reason <= KPNP_CLOSE_CANNOT_HOLD ? g_o.s_reason : 1u));
		g_o.c_closed = true;
		break;
	case KPNP_CEV_LEVEL:
		g_pend.level = g_pend.n != 0u;
		break;
	case KPNP_CEV_READY:
		CHECK_IN(kpnp_client_enter(g_r.c.c, e->u.ready.serial), enter);
		break;
	case KPNP_CEV_SNAPSHOT:
		client_snapshot(e);
		break;
	case KPNP_CEV_EVENT:
		client_sound(e);
		break;
	case KPNP_CEV_GAME_BYTES:
		client_units(e->u.game_bytes.unit);
		break;
	default:
		break;
	}
}

static void take_events(void)
{
	while (sh_next(&g_r.s) == KPNP_OK) {
		server_event(&g_r.s.ev);
	}
	while (g_r.c.c != NULL && ch_next(&g_r.c) == KPNP_OK) {
		client_event(&g_r.c.ev);
	}
	read_pending();
}

/* ---- the datagrams ---- */

/* Every datagram each side has now, onto the queue of the other; a full queue loses the rest. */
static void poll_both(void)
{
	static const kpnp_result polls[] = {KPNP_OK, KPNP_EMPTY, KPNP_E_CLOSED};
	sh_out o;
	kpnp_result r;

	while ((r = ch_poll(&g_r.c, &o)) == KPNP_OK) {
		if (g_c2s.n < QUEUE) {
			memcpy(g_c2s.d[g_c2s.n].b, o.b, o.n);
			g_c2s.d[g_c2s.n++].n = o.n;
		}
	}
	CHECK_IN(r, polls);
	while ((r = sh_poll(&g_r.s, g_r.cid, &o)) == KPNP_OK) {
		if (g_s2c.n < QUEUE) {
			memcpy(g_s2c.d[g_s2c.n].b, o.b, o.n);
			g_s2c.d[g_s2c.n++].n = o.n;
		}
	}
	CHECK_IN(r, polls);
}

/* Datagram d given to the client (to_server false) or the server; changed: it is not as it was sent. */
static void give(const dgram *d, bool to_server, bool changed)
{
	static const kpnp_result client[] = {KPNP_OK, KPNP_DISCARDED, KPNP_NOT_MINE, KPNP_E_PROTOCOL, KPNP_E_NOMEM,
	                                     KPNP_E_CLOSED};
	static const kpnp_result server[] = {KPNP_OK, KPNP_DISCARDED, KPNP_NOT_MINE};
	kpnp_span s = kpnp_span_of(d->b, d->n);
	kpnp_result r;

	if (changed) {
		g_o.occ |= OCC_CHANGED;
	}
	if (to_server) {
		CHECK_IN(sh_dgram(&g_r.s, &g_r.from, s), server);
		return;
	}
	r = ch_dgram(&g_r.c, s);
	CHECK_IN(r, client);
	if (r == KPNP_E_NOMEM) {
		nomem_seen("kpnp_client_datagram");
	}
	if (g_o.c_expect == 0u && (r == KPNP_E_PROTOCOL || r == KPNP_E_NOMEM)) {
		g_o.c_expect = r == KPNP_E_PROTOCOL ? KPNP_CAUSE_PROTOCOL : KPNP_CAUSE_FAULT;
	}
	g_o.c_tainted = g_o.c_tainted || (changed && r == KPNP_OK);
	take_events(); /* a snapshot can be read from its event until the next LEVEL */
}

/* The queue an argument names (bit 0: the client's to the server), and the index of one of its datagrams; false
   when it is empty. */
static bool pick(reader *in, queue **q, size_t *i, bool *to_server)
{
	uint8_t a = next_byte(in);

	*to_server = (a & 1u) != 0u;
	*q = *to_server ? &g_c2s : &g_s2c;
	if ((*q)->n == 0u) {
		return false;
	}
	*i = (size_t)(a >> 1) % (*q)->n;
	return true;
}

static void queue_remove(queue *q, size_t i)
{
	memmove(&q->d[i], &q->d[i + 1u], (q->n - i - 1u) * sizeof q->d[0]);
	q->n--;
}

/* Delivers one datagram, as it was sent: the oldest of a queue, or any (out of order), and optionally keeps it to
   be given again. */
static void op_deliver(reader *in)
{
	uint8_t how = next_byte(in);
	bool to_server;
	queue *q;
	size_t i;

	if (!pick(in, &q, &i, &to_server)) {
		return;
	}
	if ((how & 1u) == 0u) {
		i = 0u;
	}
	g_tmp = q->d[i];
	if ((how & 2u) == 0u) {
		queue_remove(q, i);
	}
	give(&g_tmp, to_server, false);
}

/* Drops one datagram. */
static void op_drop(reader *in)
{
	bool to_server;
	queue *q;
	size_t i;

	if (pick(in, &q, &i, &to_server)) {
		queue_remove(q, i);
	}
}

/* Delivers one datagram with a byte changed (position, xor), or cut short (bit 0 of the mode). */
static void op_mutate(reader *in)
{
	uint8_t mode = next_byte(in);
	uint8_t pos = next_byte(in);
	uint8_t x = next_byte(in);
	bool to_server;
	queue *q;
	size_t i;

	if (!pick(in, &q, &i, &to_server)) {
		return;
	}
	g_tmp = q->d[i];
	queue_remove(q, i);
	if ((mode & 1u) != 0u) {
		g_tmp.n = g_tmp.n == 0u ? 0u : (size_t)pos % g_tmp.n;
	} else if (g_tmp.n != 0u) {
		size_t at = (size_t)pos + (size_t)(mode >> 1) * 256u;

		g_tmp.b[at % g_tmp.n] ^= x == 0u ? 1u : x;
	}
	give(&g_tmp, to_server, true);
}

/* Polls both sides, then gives every datagram as it was sent, in order: a clean round. */
static void op_round(reader *in)
{
	size_t i;

	(void)in;
	poll_both();
	for (i = 0u; i < g_c2s.n; i++) {
		give(&g_c2s.d[i], true, false);
	}
	g_c2s.n = 0u;
	for (i = 0u; i < g_s2c.n; i++) {
		give(&g_s2c.d[i], false, false);
	}
	g_s2c.n = 0u;
	take_events();
	poll_both();
}

static void op_poll(reader *in)
{
	(void)in;
	poll_both();
}

/* Time passes on both sides. */
static void op_time(reader *in)
{
	static const uint64_t dts[] = {STEP_US, 3u * STEP_US, 10u * STEP_US, 100u * STEP_US, 600u * STEP_US, 3000u * STEP_US};
	uint64_t dt = dts[next_byte(in) % COUNT_OF(dts)];

	g_o.occ |= OCC_TIME;
	ch_at(&g_r.c, dt);
	sh_at(&g_r.s, dt);
}

/* ---- the server's calls ---- */

/* The world's next tick, and the client's snapshot of it (bit 0), as the engine gives them. */
static void op_tick(reader *in)
{
	static const kpnp_result tick[] = {KPNP_OK, KPNP_E_NOMEM};
	static const kpnp_result snap[] = {KPNP_OK, KPNP_E_STATE, KPNP_E_CLOSED, KPNP_E_BUFFER, KPNP_E_NOMEM};
	uint8_t a = next_byte(in);
	kpnp_result r;

	g_cur->moved = true;
	r = krepl_tick(&g_r);

	CHECK_IN(r, tick);
	if (r == KPNP_E_NOMEM) {
		nomem_seen("kpnp_server_tick");
	}
	if ((a & 1u) != 0u) {
		g_o.occ |= OCC_LIMITS;
		r = krepl_snapshot(&g_r);
		CHECK_IN(r, snap);
		if (r == KPNP_E_NOMEM) {
			nomem_seen("kpnp_server_snapshot");
		}
	}
}

/* 9.1: an EVENT of the sound class for the client, reliable (bit 0) or not, numbered in origin.x. */
static void op_event(reader *in)
{
	static const kpnp_result ev[] = {KPNP_OK, KPNP_E_STATE, KPNP_E_BUFFER, KPNP_E_LIMIT, KPNP_E_CLOSED,
	                                 KPNP_E_NOMEM};
	bool reliable = (next_byte(in) & 1u) != 0u;
	uint32_t n = reliable ? g_o.ev_sent + 1u : 1u;
	gs_sound row;
	kpnp_event_out e;
	kpnp_result r;

	memset(&row, 0, sizeof row);
	row.entity = kc_player_entity(0u);
	row.origin[0] = reliable ? (float)n : -1.0f;
	memset(&e, 0, sizeof e);
	e.size = (uint32_t)sizeof e;
	e.cls = kpnp_class_id_of(KC_SOUND + 1u);
	e.tick = kpnp_tick_of(g_r.world->tick);
	e.row = &row;
	e.reliable = reliable ? 1u : 0u;
	r = kpnp_server_send_event(g_r.s.s, g_r.cid, &e);
	CHECK_IN(r, ev);
	if (r == KPNP_E_NOMEM) {
		nomem_seen("kpnp_server_send_event");
	}
	if (r == KPNP_OK && reliable) {
		g_o.ev_sent = n;
	}
}

/* 9.4: the stuffed texts a LEGACY unit (13, the text, a zero byte) carries, and whether kpnp_server_game_bytes
   refuses it with KPNP_E_INVALID: a sign-on or level-change command (precache, changing, reconnect, and a "cmd" of a
   protocol 32 sign-on or download command, the "cmd" or its word quoted, its word behind a byte from 0x80 on), as
   kpnp_client_console judges a console text; a text of other commands is sent. */
static const struct {
	const char *text;
	bool refused;
} g_stuffed[] = {
	{"precache\n", true},             {"echo a;CHANGING\n", true},       {"Reconnect", true},
	{"cmd configstrings 1 0\n", true}, {"cmd new\n", true},              {"\"cmd\" begin\n", true},
	{"\"cmd\" \"begin\"\n", true},     {"cmd \"begin\"\n", true},         {("cmd \xff" "begin\n"), true},
	{"cmd baselines 1 0\n", true},    {"play misc/talk\n", false},       {"echo precache\n", false},
	{"cmd say hi\n", false},          {"\"cmd\" say hi\n", false},       {"cmd BEGIN\n", false},
	{"cmd a\x80" "begin\n", false},
};

/* A numbered LEGACY unit (12, the mark, its number in hexadecimal, a zero byte), reliable or not, in b; its length. */
static size_t unit_numbered(uint8_t *b, size_t cap, bool reliable)
{
	int n = snprintf((char *)b, cap, "%c%c%04x", 12, reliable ? MARK : 'v',
		reliable ? (unsigned)(g_o.unit_sent + 1u) & 0xFFFFu : 0u);

	CHECK(n > 0 && (size_t)n < cap);
	return (size_t)n + 1u;
}

/* The stuffed text i of g_stuffed as a LEGACY unit in b; its length. */
static size_t unit_stuffed(uint8_t *b, size_t cap, size_t i)
{
	size_t n = strlen(g_stuffed[i].text);

	CHECK(n + 2u <= cap);
	b[0] = 13u;
	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): the text's bytes; the zero is written after them */
	memcpy(b + 1u, g_stuffed[i].text, n);
	b[n + 1u] = 0u;
	return n + 2u;
}

/* Up to 32 bytes of the input in b, none equal to MARK, so that no fuzzed unit holds what client_units reads as a
   numbered one; their length. */
static size_t unit_fuzzed(reader *in, uint8_t *b, size_t n)
{
	size_t i;

	for (i = 0u; i < n; i++) {
		b[i] = next_byte(in);
		if (b[i] == (uint8_t)MARK) {
			b[i] = (uint8_t)(MARK + 1);
		}
	}
	return n;
}

/* 9.2, 9.3: the closes a fuzzed unit whose first byte is first may ask for: reason 0 for 9, 6 for 10, and either for
   a GAMEDATA unit, judged by the byte protocol 32 would have written first. */
static uint32_t unit_end(uint32_t kind, uint8_t first)
{
	if (kind == (uint32_t)KPNP_GB_GAMEDATA) {
		return OCC_END0 | OCC_END6;
	}
	return first == 9u ? OCC_END0 : first == 10u ? OCC_END6 : 0u;
}

/* 9.2, 9.3, 9.4: a unit: mode bit 0 a LEGACY unit, reliable by bit 1, numbered, or with bit 2 a stuffed text of
   g_stuffed (bits 3 to 7); else the kind by bit 1, reliable by bit 2, and up to 32 bytes from the input. A first
   byte of 9 or 10 closes the connection (reason 0 or 6), which the GAMEDATA kind judges by the byte protocol 32
   would have written first. */
static void op_unit(reader *in)
{
	static const kpnp_result unit[] = {KPNP_OK, KPNP_E_INVALID, KPNP_E_STATE, KPNP_E_BUFFER, KPNP_E_LIMIT,
	                                   KPNP_E_CLOSED};
	uint8_t mode = next_byte(in);
	bool stuffed = (mode & 5u) == 5u;
	size_t which = (size_t)(mode >> 3) % COUNT_OF(g_stuffed);
	uint8_t b[64];
	kpnp_game_bytes g;
	kpnp_result r;

	memset(&g, 0, sizeof g);
	g.size = (uint32_t)sizeof g;
	g.kind = (mode & 3u) == 2u ? KPNP_GB_GAMEDATA : KPNP_GB_LEGACY;
	g.reliable = ((mode & 1u) != 0u ? (mode & 2u) : (mode & 4u)) != 0u ? 1u : 0u;
	if (stuffed) {
		g.unit = kpnp_span_of(b, unit_stuffed(b, sizeof b, which));
	} else if ((mode & 1u) != 0u) {
		g.unit = kpnp_span_of(b, unit_numbered(b, sizeof b, g.reliable != 0u));
	} else {
		g.unit = kpnp_span_of(b, unit_fuzzed(in, b, (size_t)(mode >> 3) + 1u));
		g_o.occ |= unit_end(g.kind, b[0]);
	}
	r = kpnp_server_game_bytes(g_r.s.s, g_r.cid, &g);
	CHECK_IN(r, unit);
	if (stuffed && (r == KPNP_OK || r == KPNP_E_INVALID)) {
		CHECK(g_stuffed[which].refused == (r == KPNP_E_INVALID)); /* 9.4, REQ-STUFF-004, REQ-REG-015 */
	}
	if (r == KPNP_OK && (mode & 7u) == 3u) {
		g_o.unit_sent++;
	}
}

/* 7.5, 8.5: a declaration mid-level: a baseline of an entity (bit 0 clear) or a table entry. */
static void op_declare(reader *in)
{
	static const kpnp_result decl[] = {KPNP_OK, KPNP_E_INVALID, KPNP_E_STATE, KPNP_E_NOMEM};
	static gs_entity zero; /* all zero */
	uint8_t a = next_byte(in);
	uint8_t i = next_byte(in);
	kpnp_result r;

	g_o.occ |= OCC_LIMITS;
	if ((a & 1u) == 0u) {
		r = kpnp_server_baseline(g_r.s.s, kpnp_entity_of((uint32_t)(a >> 1)), kpnp_class_id_of(KC_ENTITY + 1u), &zero);
	} else {
		r = kpnp_server_table_set(g_r.s.s, kpnp_table_id_of((uint32_t)(a >> 1) % (KC_TABLES + 1u)),
			kpnp_table_ix_of(i), kpnp_span_of("m", 1u));
	}
	CHECK_IN(r, decl);
	if (r == KPNP_E_NOMEM) {
		nomem_seen("a mid-level declaration");
	}
}

/* 7.1, 11.1: the server's next level, the profile's, sent to the connection, when the next byte is CHANGE_KEY. */
static void op_level(reader *in)
{
	static const kpnp_result begin[] = {KPNP_OK, KPNP_E_NOMEM};
	static const kpnp_result level[] = {KPNP_OK, KPNP_E_STATE, KPNP_E_BUFFER, KPNP_E_CLOSED, KPNP_E_NOMEM};
	kpnp_result r;

	if (next_byte(in) != CHANGE_KEY || g_changes == CHANGES) {
		return;
	}
	g_changes++;
	g_o.occ |= OCC_LIMITS;
	r = kc_server_level(krepl_profile(), g_r.s.s);
	CHECK_IN(r, begin);
	if (r != KPNP_OK) {
		nomem_seen("the level's declarations");
		return;
	}
	r = kpnp_server_level(g_r.s.s, g_r.cid, kpnp_entity_of(kc_player_entity(0u)));
	CHECK_IN(r, level);
	if (r == KPNP_E_NOMEM) {
		nomem_seen("kpnp_server_level");
	}
}

/* 11.3: the server restarts: the connection closed with reason 6. */
static void op_restart(reader *in)
{
	static const kpnp_result close[] = {KPNP_OK, KPNP_E_CLOSED};

	(void)in;
	g_o.occ |= OCC_END6;
	CHECK_IN(kpnp_server_close(g_r.s.s, g_r.cid, kpnp_close_reason_of(KPNP_CLOSE_RESTART), "restart"), close);
}

/* 11.3: once the client's attempt has ended, a new client connects from the same address and enters, as after
   a CLOSE with reason 6, when the next byte is CHANGE_KEY; the datagrams on their way are lost. */
static void op_reconnect(reader *in)
{
	if (next_byte(in) != CHANGE_KEY || !g_o.c_closed || g_changes == CHANGES) {
		return;
	}
	g_changes++;
	g_s2c.n = 0u;
	g_c2s.n = 0u;
	if (krepl_reconnect(&g_r) != KPNP_OK) {
		g_o.ended = true; /* the old connection's end still takes the server's place; the run stops here */
		return;
	}
	memset(&g_o, 0, sizeof g_o);
}

/* ---- the client's calls ---- */

/* 10: a movement command. */
static void op_command(reader *in)
{
	static const kpnp_result cmd[] = {KPNP_OK, KPNP_E_STATE, KPNP_E_CLOSED, KPNP_E_BUFFER, KPNP_E_LIMIT,
	                                  KPNP_E_NOMEM};
	gs_usercmd row;
	kpnp_cmd_num num = kpnp_cmd_num_of(0u);
	kpnp_result r;

	memset(&row, 0, sizeof row);
	row.msec = (uint8_t)(next_byte(in) | 1u);
	r = kpnp_client_command(g_r.c.c, &row, g_r.c.now, &num);
	CHECK_IN(r, cmd);
	if (r == KPNP_E_NOMEM) {
		nomem_seen("kpnp_client_command");
	}
}

/* 10: a console command; those whose first word, every byte from 0x80 on separating as well and a quoted word's
   quotes removed, is a protocol 32 sign-on or download command, letter case included, are refused with
   KPNP_E_INVALID (the second member), and no other text is. */
static void op_console(reader *in)
{
	static const struct {
		const char *text;
		bool refused;
	} texts[] = {
		{"say hi", false},        {"begin", true},           {"\x80" "begin 3", true}, {"begin\xff" "1", true},
		{"a\x80" "begin", false}, {"\"begin\"", true},      {"BEGIN", false},        {"configstrings", true},
		{"nextdl2", true},        {"downloads", false},     {"  new", true},          {"\x81\xfe" "baselines", true},
	};
	static const kpnp_result busy[] = {KPNP_E_STATE, KPNP_E_CLOSED, KPNP_E_BUFFER};
	size_t i = next_byte(in) % COUNT_OF(texts);
	kpnp_result r = kpnp_client_console(g_r.c.c, texts[i].text);

	if (r == KPNP_OK || r == KPNP_E_INVALID) {
		CHECK(texts[i].refused == (r == KPNP_E_INVALID));
	} else {
		CHECK_IN(r, busy);
	}
}

/* 5.6: the client leaves. */
static void op_leave(reader *in)
{
	static const kpnp_result close[] = {KPNP_OK, KPNP_E_CLOSED};

	(void)in;
	g_o.occ |= OCC_LEAVE;
	CHECK_IN(kpnp_client_close(g_r.c.c, kpnp_close_reason_of(KPNP_CLOSE_FINISHED), "bye"), close);
}

/* kpnp.h, Failure and kpnp_client_datagram: a client told KPNP_E_PROTOCOL or KPNP_E_NOMEM by a datagram has closed:
   its CLOSE datagrams are queued for poll and its KPNP_CEV_CLOSED event for next_event, once poll has given them
   (5.6: they are spread over time) or five seconds have passed. The client is polled as its time passes, in steps
   of 100 ms up to six seconds. */
static void closed_as_told(void)
{
	unsigned k;

	if (g_o.c_expect == 0u || g_o.ended) {
		return;
	}
	for (k = 0u; k <= 60u && !g_o.c_closed; k++) {
		poll_both();
		take_events();
		ch_at(&g_r.c, 10u * STEP_US);
	}
	CHECK(g_o.c_closed);
}

typedef void (*op_fn)(reader *in);

static const op_fn g_ops[] = {
	op_round, op_poll,    op_deliver, op_deliver,   op_drop,    op_mutate,  op_time,  op_tick,
	op_tick,  op_event,   op_unit,    op_declare,   op_level,   op_restart, op_reconnect, op_command,
	op_console, op_leave,
};

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	static const uint32_t mtus[] = {0u, KPNP_MTU_MIN, 900u, KPNP_MTU_MAX};
	static const uint32_t parts[] = {0u, 1u, 2u, 4u};
	reader in = {data, size, 1u};
	size_t ops;

	if (size == 0u || size > MAX_INPUT || data[0] >= CONFIGS) {
		return 0; /* not an input of this layout: every input puts a pair back, which is the cost to spend well */
	}
	memset(&g_o, 0, sizeof g_o);
	g_s2c.n = 0u;
	g_c2s.n = 0u;
	g_changes = 0u;
	pair_fresh(data[0], mtus[data[0] & 3u], parts[(data[0] >> 2) & 3u]);
	for (ops = 0u; ops < MAX_OPS && in.at < in.n && !g_o.ended; ops++) {
		g_ops[next_byte(&in) % COUNT_OF(g_ops)](&in);
		take_events();
	}
	closed_as_told();
	kpnp_client_destroy(g_r.c.c);
	kpnp_server_destroy(g_r.s.s);
	g_r.c.c = NULL;
	g_r.s.s = NULL;
	CHECK(heap_clean(&g_heap)); /* nothing left allocated, no block released twice or with another size */
	return 0;
}
