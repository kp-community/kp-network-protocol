/* SPDX-License-Identifier: GPL-2.0-or-later */
/* unit.session_events: the events area of a session (conn/kpnp_session_events.h) and the CEVENT in the hold queue
   (conn/kpnp_session_hold.h), white-box, through a pair of sessions joined in memory (kpnp_test_session_pair.h)
   whose level declares event and client event classes of a mod: a server's records joined per tick and way and
   flushed (9.1), the room they hold, "cmd" judged against the commands given, a class not yet acknowledged on
   stream 0 (REQ-CLASS-015), before ENTER (11.1); records and the game's units sent in turn, each kind joined in a
   body of its own on each way and flushed in the order begun (9.1, 9.2, 9.3); the client's EVENT read and stepped
   over; the server's CEVENT measured by its allowance, held behind its "after" and released record by record,
   given at once when large (10); the client's CEVENT within its rate. Bodies the library did not write are built
   here byte by byte, and the bodies it writes are dumped for the second codec (KPNP_EVENTS_DUMP_DIR). */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "acutest.h"
#include "base/kpnp_bytes.h"
#include "base/kpnp_names.h"
#include "conn/kpnp_session_events.h"
#include "conn/kpnp_session_gamebytes.h"
#include "conn/kpnp_session_hold.h"
#include "conn/kpnp_session_impl.h"
#include "conn/kpnp_session_input.h"
#include "kpnp/codec/decl.h"
#include "kpnp/diag.h"
#include "kpnp_test_a2.h"
#include "kpnp_test_arena.h"
#include "kpnp_test_body.h"
#include "kpnp_test_session_pair.h"
#include "sm/kpnp_events.h"

#define T0 UINT64_C(1000000)
#define SEC UINT64_C(1000000)
#define CLASSES 8u
#define PLAYER 1u
#define BOOM 3u      /* kind 3: MYMOD_n, MYMOD_who (an entity), MYMOD_blob (bytes, at most 1400) */
#define USERCMD 4u   /* A.2's input class */
#define SAY 5u       /* kind 5, rate 4: MYMOD_n, MYMOD_blob */
#define MANY 6u      /* kind 5, rate 100: MYMOD_n */
#define QUIET 7u     /* kind 3, no binding on the client: MYMOD_n */
#define MAX_ENTITIES 64u
#define SENT 8u

static kpnp_test_session_pair g_pair;
static kpnp_test_pair_level g_level;
static body g_body;
static uint8_t g_cls_mem[KPNP_A2_ARENA_BYTES];
static kpnp_arena g_cls_arena;
static kpnp_a2 g_a2;
static kpnp_fielddef g_fields[CLASSES][3];
static kpnp_classdef g_def[CLASSES];
static const kpnp_class *g_cls[CLASSES];
static kpnp_rec_ctx g_ctx;
static uint8_t g_block_mem[16384];
static kpnp_arena g_block;
static kpnp_session_class_bind g_binds[1];
static kpnp_wval g_row[KPNP_CLASS_MAX_FIELDS];
static uint8_t g_blob[1400];

/* The sends and diagnostics of one side's actions, the bodies copied. */
typedef struct sent {
	kpnp_session_action_kind kind;
	kpnp_msg_type type;
	kpnp_time_us expires;
	uint8_t b[2048];
	size_t n;
} sent;

static sent g_sent[SENT];
static size_t g_sent_n;
static uint32_t g_diag[SENT];
static size_t g_diag_n;

static kpnp_test_pair_side *cli(void)
{
	return &g_pair.client;
}

static kpnp_test_pair_side *srv(void)
{
	return &g_pair.server;
}

static const kpnp_class *class_of(void *user, kpnp_class_id id)
{
	(void)user;
	return id.v < CLASSES ? g_cls[id.v] : NULL;
}

static kpnp_result start_of(void *user, uint32_t start, kpnp_entity e, kpnp_class_id want, kpnp_class_id *cls,
	const kpnp_wval **row)
{
	(void)user;
	(void)start;
	(void)e;
	(void)want;
	(void)cls;
	(void)row;
	return KPNP_EMPTY;
}

static kpnp_fielddef field(const char *name, uint64_t form, uint64_t enc, uint64_t param)
{
	kpnp_fielddef f;

	memset(&f, 0, sizeof f);
	f.size = (uint32_t)sizeof f;
	f.form = form;
	f.enc = enc;
	f.param = param;
	TEST_ASSERT(kpnp_name_from_cstr(name, &f.name) == KPNP_OK);
	return f;
}

static void declare(uint32_t id, uint64_t kind, uint64_t rate, const char *name, size_t n)
{
	kpnp_classdef *d = &g_def[id];

	memset(d, 0, sizeof *d);
	d->size = (uint32_t)sizeof *d;
	d->id = kpnp_class_id_of(id);
	d->kind = kind;
	d->rate = rate;
	d->fields = g_fields[id];
	d->field_count = n;
	TEST_ASSERT(kpnp_name_from_cstr(name, &d->name) == KPNP_OK);
	TEST_ASSERT(kpnp_class_compile(d, &g_a2.env, &g_cls_arena, &g_cls[id]) == KPNP_OK);
}

static void classes(void)
{
	kpnp_arena_config a = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_cls_mem, sizeof g_cls_mem), NULL);
	size_t i;

	kpnp_test_arena_start(&g_cls_arena);
	TEST_ASSERT(kpnp_arena_init(&g_cls_arena, &a) == KPNP_OK);
	kpnp_a2_init(&g_a2);
	for (i = 0u; i < CLASSES; i++) {
		g_cls[i] = NULL;
	}
	g_fields[BOOM][0] = field("MYMOD_n", 0u, 0u, 0u);
	g_fields[BOOM][1] = field("MYMOD_who", 0u, 5u, 0u);
	g_fields[BOOM][2] = field("MYMOD_blob", 2u, 0u, sizeof g_blob);
	declare(BOOM, KPNP_KIND_EVENT, 0u, "MYMOD_boom", 3u);
	g_fields[SAY][0] = field("MYMOD_n", 0u, 0u, 0u);
	g_fields[SAY][1] = field("MYMOD_blob", 2u, 0u, sizeof g_blob);
	declare(SAY, KPNP_KIND_CLIENT_EVENT, 4u, "MYMOD_say", 2u);
	g_fields[MANY][0] = field("MYMOD_n", 0u, 0u, 0u);
	declare(MANY, KPNP_KIND_CLIENT_EVENT, 100u, "MYMOD_many", 1u);
	g_fields[QUIET][0] = field("MYMOD_n", 0u, 0u, 0u);
	declare(QUIET, KPNP_KIND_EVENT, 0u, "MYMOD_quiet", 1u);
	TEST_ASSERT(kpnp_class_compile(&g_a2.def[USERCMD], &g_a2.env, &g_cls_arena, &g_cls[USERCMD]) == KPNP_OK);
	memset(&g_ctx, 0, sizeof g_ctx);
	g_ctx.size = (uint32_t)sizeof g_ctx;
	g_ctx.max_entities = MAX_ENTITIES;
	g_ctx.class_of = class_of;
	g_ctx.start_of = start_of;
	g_ctx.input_class = g_cls[USERCMD];
}

/* The pair connected (the client keeping MAX_ENTITIES entities), its client binding MYMOD_boom only. */
static void setup(void)
{
	kpnp_params_config c = kpnp_test_pair_config(KPNP_FROM_CLIENT);
	kpnp_params_config s = kpnp_test_pair_config(KPNP_FROM_SERVER);
	kpnp_arena_config b = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(g_block_mem, sizeof g_block_mem), NULL);

	classes();
	kpnp_test_arena_start(&g_block);
	TEST_ASSERT(kpnp_arena_init(&g_block, &b) == KPNP_OK);
	c.own.max_entities = MAX_ENTITIES;
	TEST_ASSERT(kpnp_test_session_pair_connect(&g_pair, &c, &s, kpnp_time_of(T0)) == KPNP_OK);
	memset(g_binds, 0, sizeof g_binds);
	g_binds[0].kind = KPNP_KIND_EVENT;
	TEST_ASSERT(kpnp_name_from_cstr("MYMOD_boom", &g_binds[0].class_name) == KPNP_OK);
	TEST_ASSERT(kpnp_session_set_binds(cli()->s, g_binds, 1u) == KPNP_OK);
	memset(g_row, 0, sizeof g_row);
	memset(g_blob, 'b', sizeof g_blob);
	g_sent_n = 0u;
	g_diag_n = 0u;
}

/* The server sends level serial, with its classes and block; the client reads it to its READY. */
static void level(uint64_t serial)
{
	kpnp_test_pair_level_init(&g_level, serial, "main");
	TEST_ASSERT(kpnp_test_pair_level_class(&g_level, PLAYER, KPNP_KIND_PLAYER, "kp.player") == KPNP_OK);
	TEST_ASSERT(kpnp_test_pair_level_classdef(&g_level, &g_a2.def[USERCMD]) == KPNP_OK);
	TEST_ASSERT(kpnp_test_pair_level_classdef(&g_level, &g_def[BOOM]) == KPNP_OK);
	TEST_ASSERT(kpnp_test_pair_level_classdef(&g_level, &g_def[SAY]) == KPNP_OK);
	TEST_ASSERT(kpnp_test_pair_level_classdef(&g_level, &g_def[MANY]) == KPNP_OK);
	TEST_ASSERT(kpnp_test_pair_level_classdef(&g_level, &g_def[QUIET]) == KPNP_OK);
	kpnp_arena_reset(&g_block);
	TEST_ASSERT(kpnp_session_set_level_ctx(srv()->s, &g_ctx, &g_a2.env) == KPNP_OK);
	TEST_ASSERT(kpnp_session_level_block(srv()->s, &g_block) == KPNP_OK);
	TEST_ASSERT(kpnp_session_send_level(srv()->s, &g_level.set, UINT64_MAX, g_pair.now, NULL) == KPNP_OK);
	kpnp_test_session_pair_pump(&g_pair);
}

static void enter(uint64_t serial)
{
	TEST_ASSERT(kpnp_session_send_enter(cli()->s, kpnp_level_serial_of(serial), g_pair.now) == KPNP_OK);
	kpnp_test_session_pair_pump(&g_pair);
	kpnp_test_session_pair_clear(&g_pair);
}

static void entered(void)
{
	setup();
	level(1u);
	enter(1u);
}

/* Takes every action x's session has waiting into g_sent and g_diag (after what is there). */
static void take(kpnp_test_pair_side *x)
{
	kpnp_session_action a;

	while (kpnp_session_next_action(x->s, &a) == KPNP_OK) {
		if (a.kind == KPNP_SACT_DIAG && g_diag_n < SENT) {
			g_diag[g_diag_n++] = a.diag;
		} else if ((a.kind == KPNP_SACT_SEND_S0 || a.kind == KPNP_SACT_SEND_DIRECT) && g_sent_n < SENT) {
			sent *t = &g_sent[g_sent_n++];

			TEST_ASSERT(a.body.n <= sizeof t->b);
			t->kind = a.kind;
			t->type = a.msg_type;
			t->expires = a.expires;
			memcpy(t->b, a.body.p, a.body.n);
			t->n = a.body.n;
		}
	}
}

/* An event of class cls at tick with every room there is: acknowledged, unreliable ones dropped at T0 + 1 s. */
static kpnp_session_event_out ev(uint32_t cls, uint64_t tick, bool reliable)
{
	kpnp_session_event_out e;

	memset(&e, 0, sizeof e);
	e.cls = kpnp_class_id_of(cls);
	e.row = g_row;
	e.tick = kpnp_tick_of(tick);
	e.reliable = reliable;
	e.acked = true;
	e.s0 = UINT64_MAX;
	e.direct = UINT64_MAX;
	e.direct_max = 1200u;
	e.entry = 32u;
	e.expires = kpnp_time_of(T0 + SEC);
	return e;
}

/* MYMOD_boom with MYMOD_n n, sent reliably or not at tick. */
static kpnp_result boom(uint64_t n, uint64_t tick, bool reliable)
{
	kpnp_session_event_out e = ev(BOOM, tick, reliable);

	g_row[0].v = n;
	return kpnp_session_events_send(srv()->s, &e, g_pair.now);
}

static kpnp_result flush(void)
{
	kpnp_result r = kpnp_session_flush(srv()->s, g_pair.now);

	take(srv());
	return r;
}

/* Whether send i is a message of kind and type EVENT whose body is the bytes of want. */
static bool sent_is(size_t i, kpnp_session_action_kind kind, kpnp_span want)
{
	return i < g_sent_n && g_sent[i].kind == kind && g_sent[i].type.v == KPNP_MSG_EVENT && g_sent[i].n == want.n &&
	       memcmp(g_sent[i].b, want.p, want.n) == 0;
}

/* A unit of type t (KPNP_MSG_LEGACY or KPNP_MSG_GAMEDATA), the n bytes at p, sent the way reliable asks with every
   room there is, an unreliable one dropped at T0 + 1 s. */
static kpnp_session_unit unit_out(uint64_t t, const uint8_t *p, size_t n, bool reliable)
{
	kpnp_session_unit u;

	memset(&u, 0, sizeof u);
	u.type = kpnp_msg_type_of(t);
	u.bytes = kpnp_span_of(p, n);
	u.reliable = reliable;
	u.s0 = UINT64_MAX;
	u.direct = UINT64_MAX;
	u.direct_max = 1200u;
	u.entry = 32u;
	u.expires = kpnp_time_of(T0 + SEC);
	return u;
}

static kpnp_result send_unit(const kpnp_session_unit *u)
{
	return kpnp_session_gamebytes_send(srv()->s, u, g_pair.now, NULL);
}

/* The unit of unit_out sent. */
static kpnp_result unit(uint64_t t, const uint8_t *p, size_t n, bool reliable)
{
	kpnp_session_unit u = unit_out(t, p, n, reliable);

	return send_unit(&u);
}

/* Whether send i is a message of kind and type t whose body is the serial (1) and then the n bytes at want. */
static bool sent_units(size_t i, kpnp_session_action_kind kind, uint64_t t, const uint8_t *want, size_t n)
{
	return i < g_sent_n && g_sent[i].kind == kind && g_sent[i].type.v == t && g_sent[i].n == n + 1u &&
	       g_sent[i].b[0] == 1u && memcmp(g_sent[i].b + 1u, want, n) == 0;
}

/* What sends from on take once queued: framed on stream 0, with their entry (32 bytes) direct. */
static kpnp_session_held queued(size_t from)
{
	kpnp_session_held q = {0u, 0u};
	size_t i;

	for (i = from; i < g_sent_n; i++) {
		if (g_sent[i].kind == KPNP_SACT_SEND_S0) {
			q.s0 += kpnp_framed_size(g_sent[i].type, g_sent[i].n);
		} else {
			q.direct += 32u + g_sent[i].n;
		}
	}
	return q;
}

static size_t framed(uint64_t t, size_t len)
{
	return kpnp_framed_size(kpnp_msg_type_of(t), len);
}

/* An EVENT body: serial 1, tick, then n MYMOD_boom records of MYMOD_n ns[i] (cmds[i] its "cmd" when not 0). */
static kpnp_span event_body(uint64_t tick, const uint64_t *ns, const uint64_t *cmds, size_t n)
{
	size_t i;

	memset(&g_body, 0, sizeof g_body);
	put_varint(&g_body, 1u);
	put_varint(&g_body, tick);
	for (i = 0u; i < n; i++) {
		put_byte(&g_body, BOOM);
		put_byte(&g_body, cmds != NULL && cmds[i] != 0u ? 0x06u : 0x04u);
		if (cmds != NULL && cmds[i] != 0u) {
			put_varint(&g_body, cmds[i]);
		}
		put_varint(&g_body, ns[i]);
	}
	return kpnp_span_of(g_body.b, g_body.n);
}

static kpnp_session_held held(void)
{
	kpnp_session_held h;

	kpnp_session_flush_held(srv()->s, &h);
	return h;
}

/* ---- dumps for the second codec ---- */

static FILE *g_dump; /* the dump being written; NULL when it could not be opened */

static void dump_hex(const char *word, const uint8_t *b, size_t n)
{
	size_t i;

	if (g_dump == NULL) {
		return;
	}
	(void)fprintf(g_dump, "%s", word);
	for (i = 0u; i < n; i++) {
		(void)fprintf(g_dump, "%02x", b[i]);
	}
	(void)fprintf(g_dump, "\n");
}

/* Opens <dump dir>/<name>.txt with the level and the mod's classes: a body and what its records hold follow. */
static void dump_open(const char *name)
{
	static const uint32_t ids[] = {BOOM, SAY, MANY, QUIET};
	char path[1024];
	uint8_t def[512];
	size_t len = 0u;
	size_t i;

	(void)snprintf(path, sizeof path, "%s/%s.txt", KPNP_EVENTS_DUMP_DIR, name);
	g_dump = fopen(path, "w");
	TEST_CHECK(g_dump != NULL);
	if (g_dump == NULL) {
		return;
	}
	(void)fprintf(g_dump, "level 1\n");
	for (i = 0u; i < sizeof ids / sizeof ids[0]; i++) {
		TEST_ASSERT(kpnp_classdef_write(&g_def[ids[i]], kpnp_mspan_of(def, sizeof def), &len) == KPNP_OK);
		dump_hex("classdef ", def, len);
	}
}

static void dump_close(void)
{
	if (g_dump != NULL) {
		TEST_CHECK(fclose(g_dump) == 0);
		g_dump = NULL;
	}
}

/* Send i as a body of the dump (an EVENT of MYMOD_boom or a CEVENT of MYMOD_say), its head and its records of
   MYMOD_n ns[k], the other fields absent. */
static void dump_body(size_t i, uint64_t head, const uint64_t *ns, size_t n)
{
	bool event = g_sent[i].type.v == KPNP_MSG_EVENT;
	size_t k;

	dump_hex(event ? "body EVENT " : "body CEVENT ", g_sent[i].b, g_sent[i].n);
	if (g_dump == NULL) {
		return;
	}
	(void)fprintf(g_dump, "head %llu\n", (unsigned long long)head);
	for (k = 0u; k < n; k++) {
		(void)fprintf(g_dump, "record %u - %llu%s\n", event ? BOOM : SAY, (unsigned long long)ns[k],
			event ? " 0 -" : " -");
	}
}

/* ---- a server's events ---- */

/* 9.1, REQ-EVENT-002: records of one tick join into one EVENT a way, in order, held until the flush; what is held
   is counted on stream 0 framed and in the direct queue with its entry, and nothing after the flush. */
static void joined_per_tick_and_way(void)
{
	static const uint64_t s0[] = {1u, 2u};
	static const uint64_t d[] = {3u};
	kpnp_session_held h;

	entered();
	TEST_CHECK(boom(1u, 5u, true) == KPNP_OK);
	TEST_CHECK(boom(2u, 5u, true) == KPNP_OK);
	TEST_CHECK(boom(3u, 5u, false) == KPNP_OK);
	take(srv());
	TEST_CHECK(g_sent_n == 0u);
	h = held();
	TEST_CHECK(h.s0 == kpnp_framed_size(kpnp_msg_type_of(KPNP_MSG_EVENT), 8u) && h.direct == 32u + 5u);
	TEST_CHECK(flush() == KPNP_OK && g_sent_n == 2u);
	TEST_CHECK(sent_is(0u, KPNP_SACT_SEND_S0, event_body(5u, s0, NULL, 2u)));
	TEST_CHECK(sent_is(1u, KPNP_SACT_SEND_DIRECT, event_body(5u, d, NULL, 1u)));
	TEST_CHECK(g_sent[1].expires.v == T0 + SEC);
	h = held();
	TEST_CHECK(h.s0 == 0u && h.direct == 0u);
	TEST_CHECK(flush() == KPNP_OK && g_sent_n == 2u); /* nothing more */
	dump_open("event-joined");
	dump_body(0u, 5u, s0, 2u);
	dump_body(1u, 5u, d, 1u);
	dump_close();
}

/* 9.1: a record of another tick makes the body held go first, inside the send call (its bytes copied, so that the
   new body does not write over them), and the new one waits for the flush. */
static void another_tick_goes_first(void)
{
	static const uint64_t one[] = {1u};
	static const uint64_t two[] = {2u};
	static const uint64_t three[] = {3u};

	entered();
	TEST_CHECK(boom(1u, 5u, true) == KPNP_OK);
	TEST_CHECK(boom(2u, 6u, true) == KPNP_OK);
	take(srv());
	TEST_CHECK(g_sent_n == 1u && sent_is(0u, KPNP_SACT_SEND_S0, event_body(5u, one, NULL, 1u)));
	TEST_CHECK(boom(3u, 6u, false) == KPNP_OK); /* the other way is a body of its own */
	TEST_CHECK(flush() == KPNP_OK && g_sent_n == 3u);
	TEST_CHECK(sent_is(1u, KPNP_SACT_SEND_S0, event_body(6u, two, NULL, 1u)));
	TEST_CHECK(sent_is(2u, KPNP_SACT_SEND_DIRECT, event_body(6u, three, NULL, 1u)));
	dump_open("event-ticks");
	dump_body(0u, 5u, one, 1u);
	dump_body(1u, 6u, two, 1u);
	dump_close();
}

/* 9.1: a body is at most direct_max: a record that fits joins, one byte more starts a new body; a record that no
   empty body takes goes alone, after the body held, a direct one too (delivery moves it onto stream 0). */
static void direct_max_boundary(void)
{
	static const uint64_t one[] = {1u};
	static const uint64_t two[] = {1u, 2u};
	kpnp_session_event_out e;

	entered();
	e = ev(BOOM, 5u, false);
	e.direct_max = 8u; /* the head (2 bytes) and two records of 3 */
	g_row[0].v = 1u;
	TEST_CHECK(kpnp_session_events_send(srv()->s, &e, g_pair.now) == KPNP_OK);
	g_row[0].v = 2u;
	TEST_CHECK(kpnp_session_events_send(srv()->s, &e, g_pair.now) == KPNP_OK);
	take(srv());
	TEST_CHECK(g_sent_n == 0u);
	g_row[0].v = 1u;
	TEST_CHECK(kpnp_session_events_send(srv()->s, &e, g_pair.now) == KPNP_OK);
	take(srv());
	TEST_CHECK(g_sent_n == 1u && sent_is(0u, KPNP_SACT_SEND_DIRECT, event_body(5u, two, NULL, 2u)));
	e.direct_max = 4u; /* below the head and one record */
	g_row[0].v = 1u;
	TEST_CHECK(kpnp_session_events_send(srv()->s, &e, g_pair.now) == KPNP_OK);
	take(srv());
	TEST_CHECK(g_sent_n == 3u && sent_is(1u, KPNP_SACT_SEND_DIRECT, event_body(5u, one, NULL, 1u)));
	TEST_CHECK(sent_is(2u, KPNP_SACT_SEND_DIRECT, event_body(5u, one, NULL, 1u)));
	TEST_CHECK(held().direct == 0u);
	/* the alone record's room is stream 0's */
	e.s0 = kpnp_framed_size(kpnp_msg_type_of(KPNP_MSG_EVENT), 5u) - 1u;
	TEST_CHECK(kpnp_session_events_send(srv()->s, &e, g_pair.now) == KPNP_E_BUFFER);
	e.s0 += 1u;
	TEST_CHECK(kpnp_session_events_send(srv()->s, &e, g_pair.now) == KPNP_OK);
	take(srv());
	TEST_CHECK(g_sent_n == 4u);
}

/* 9.1: "cmd" is a command the server has given in a KPNP_SESEV_INPUT event: none before the first, above the
   newest given is KPNP_E_INVALID, the newest given is written with head bit 1. */
static void predicted_against_the_commands_given(void)
{
	static const uint64_t n[] = {7u};
	static const uint64_t cmd[] = {1u};
	kpnp_session_send_room room;
	kpnp_cmd_num num = kpnp_cmd_num_of(0u);
	kpnp_wval row[4];
	kpnp_session_event_out e;

	entered();
	e = ev(BOOM, 5u, true);
	g_row[0].v = 7u;
	e.predicted = kpnp_cmd_num_of(1u);
	TEST_CHECK(kpnp_session_events_send(srv()->s, &e, g_pair.now) == KPNP_E_INVALID);
	memset(&room, 0, sizeof room);
	room.credit = UINT64_MAX;
	room.room = UINT64_MAX;
	room.direct_max = 1200u;
	room.entry = 32u;
	memset(row, 0, sizeof row);
	TEST_ASSERT(kpnp_session_input_command(cli()->s, row, &room, g_pair.now, &num) == KPNP_OK && num.v == 1u);
	kpnp_test_session_pair_pump(&g_pair);
	TEST_ASSERT(kpnp_test_pair_events(srv(), KPNP_SESEV_INPUT) == 1u);
	e.predicted = kpnp_cmd_num_of(2u);
	TEST_CHECK(kpnp_session_events_send(srv()->s, &e, g_pair.now) == KPNP_E_INVALID);
	e.predicted = kpnp_cmd_num_of(1u);
	TEST_CHECK(kpnp_session_events_send(srv()->s, &e, g_pair.now) == KPNP_OK);
	TEST_CHECK(flush() == KPNP_OK && g_sent_n == 1u);
	TEST_CHECK(sent_is(0u, KPNP_SACT_SEND_S0, event_body(5u, n, cmd, 1u)));
	dump_open("event-cmd");
	dump_hex("body EVENT ", g_sent[0].b, g_sent[0].n);
	if (g_dump != NULL) {
		(void)fprintf(g_dump, "head 5\nrecord 3 1 7 0 -\n");
	}
	dump_close();
}

/* REQ-CLASS-015: an unreliable record of a class the client has not acknowledged goes on stream 0. */
static void unacknowledged_class_on_stream_0(void)
{
	static const uint64_t n[] = {4u, 5u};
	kpnp_session_event_out e;

	entered();
	e = ev(BOOM, 5u, false);
	e.acked = false;
	g_row[0].v = 4u;
	TEST_CHECK(kpnp_session_events_send(srv()->s, &e, g_pair.now) == KPNP_OK);
	TEST_CHECK(boom(5u, 5u, true) == KPNP_OK);
	TEST_CHECK(held().direct == 0u);
	TEST_CHECK(flush() == KPNP_OK && g_sent_n == 1u && sent_is(0u, KPNP_SACT_SEND_S0, event_body(5u, n, NULL, 2u)));
}

/* 11.1, REQ-SIGNON-002: before the client's ENTER a reliable record is joined on stream 0, behind READY, and an
   unreliable one is not sent and is counted. */
static void before_enter(void)
{
	static const uint64_t n[] = {1u};

	setup();
	level(1u);
	kpnp_test_session_pair_clear(&g_pair);
	TEST_CHECK(boom(1u, 5u, true) == KPNP_OK);
	TEST_CHECK(boom(2u, 5u, false) == KPNP_OK);
	take(srv());
	TEST_CHECK(g_sent_n == 0u && g_diag_n == 1u && g_diag[0] == KPNP_DIAG_NOT_ENTERED);
	TEST_CHECK(held().direct == 0u);
	TEST_CHECK(flush() == KPNP_OK && g_sent_n == 1u && sent_is(0u, KPNP_SACT_SEND_S0, event_body(5u, n, NULL, 1u)));
}

/* 9.1: the refusals, each changing nothing. */
static void refusals_change_nothing(void)
{
	kpnp_session_event_out e;

	setup();
	TEST_CHECK(boom(1u, 5u, true) == KPNP_E_STATE); /* no level */
	level(1u);
	enter(1u);
	TEST_CHECK(boom(1u, 5u, true) == KPNP_OK);
	e = ev(SAY, 5u, true);
	TEST_CHECK(kpnp_session_events_send(srv()->s, &e, g_pair.now) == KPNP_E_INVALID); /* kind 5 */
	e = ev(9u, 5u, true);
	TEST_CHECK(kpnp_session_events_send(srv()->s, &e, g_pair.now) == KPNP_E_INVALID); /* not declared */
	e = ev(BOOM, 5u, true);
	e.row = NULL;
	TEST_CHECK(kpnp_session_events_send(srv()->s, &e, g_pair.now) == KPNP_E_INVALID);
	e.row = g_row;
	g_row[1].v = MAX_ENTITIES; /* MYMOD_who */
	TEST_CHECK(kpnp_session_events_send(srv()->s, &e, g_pair.now) == KPNP_E_RANGE);
	g_row[1].v = MAX_ENTITIES - 1u;
	e.s0 = 2u; /* what the record adds is 3 bytes */
	TEST_CHECK(kpnp_session_events_send(srv()->s, &e, g_pair.now) == KPNP_E_BUFFER);
	e = ev(BOOM, 5u, false);
	e.direct = 32u + 2u + 3u - 1u;
	TEST_CHECK(kpnp_session_events_send(srv()->s, &e, g_pair.now) == KPNP_E_BUFFER);
	TEST_CHECK(kpnp_session_events_send(srv()->s, NULL, g_pair.now) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_session_events_send(cli()->s, &e, g_pair.now) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_session_events_send(srv()->s, &e, kpnp_time_of(T0 - 1u)) == KPNP_E_INVALID);
	g_row[2].bytes = kpnp_span_of(g_blob, sizeof g_blob);
	e.direct_max = 64u;
	e.s0 = UINT64_MAX;
	TEST_CHECK(kpnp_session_events_send(srv()->s, &e, g_pair.now) == KPNP_OK); /* alone, on stream 0's room */
	take(srv());
	TEST_CHECK(g_sent_n == 1u && g_sent[0].n > 64u);
	TEST_CHECK(held().s0 == kpnp_framed_size(kpnp_msg_type_of(KPNP_MSG_EVENT), 5u) && held().direct == 0u);
	TEST_CHECK(kpnp_session_flush(srv()->s, kpnp_time_of(T0 - 1u)) == KPNP_E_INVALID);
	TEST_CHECK(kpnp_session_flush(NULL, g_pair.now) == KPNP_E_INVALID);
}

/* ---- a server's records and units in turn ---- */

static const uint8_t g_ua[] = {12u, 'a', 0u};
static const uint8_t g_ub[] = {17u, 'b', 0u};
static const uint8_t g_uab[] = {12u, 'a', 0u, 17u, 'b', 0u};
static const uint8_t g_uaa[] = {12u, 'a', 0u, 12u, 'a', 0u};
static const uint8_t g_gd[] = {1u, 10u}; /* GAMEDATA: an item of kind 1, 5 */
static const uint64_t g_n1[] = {1u};
static const uint64_t g_n12[] = {1u, 2u};
static const uint64_t g_n34[] = {3u, 4u};

/* 9.1, 9.2, REQ-EVENT-002, REQ-LEGACY-002: records and units sent in turn on one way make one EVENT and one LEGACY,
   flushed in the order their bodies were begun; on two ways, two of each, the four in one flush. What is held is
   what the flush queues. */
static void records_and_units_in_turn(void)
{
	kpnp_session_held h;

	entered();
	TEST_CHECK(boom(1u, 5u, true) == KPNP_OK);
	TEST_CHECK(unit(KPNP_MSG_LEGACY, g_ua, sizeof g_ua, true) == KPNP_OK);
	TEST_CHECK(boom(2u, 5u, true) == KPNP_OK);
	TEST_CHECK(unit(KPNP_MSG_LEGACY, g_ub, sizeof g_ub, true) == KPNP_OK);
	take(srv());
	TEST_CHECK(g_sent_n == 0u);
	h = held();
	TEST_CHECK(h.s0 == framed(KPNP_MSG_EVENT, 8u) + framed(KPNP_MSG_LEGACY, 1u + sizeof g_uab) && h.direct == 0u);
	TEST_CHECK(flush() == KPNP_OK && g_sent_n == 2u);
	TEST_CHECK(sent_is(0u, KPNP_SACT_SEND_S0, event_body(5u, g_n12, NULL, 2u)));
	TEST_CHECK(sent_units(1u, KPNP_SACT_SEND_S0, KPNP_MSG_LEGACY, g_uab, sizeof g_uab));
	TEST_CHECK(queued(0u).s0 == h.s0);
	/* the units body begun first leaves first */
	TEST_CHECK(unit(KPNP_MSG_LEGACY, g_ua, sizeof g_ua, true) == KPNP_OK);
	TEST_CHECK(boom(3u, 5u, true) == KPNP_OK);
	TEST_CHECK(unit(KPNP_MSG_LEGACY, g_ub, sizeof g_ub, true) == KPNP_OK);
	TEST_CHECK(boom(4u, 5u, true) == KPNP_OK);
	TEST_CHECK(flush() == KPNP_OK && g_sent_n == 4u);
	TEST_CHECK(sent_units(2u, KPNP_SACT_SEND_S0, KPNP_MSG_LEGACY, g_uab, sizeof g_uab));
	TEST_CHECK(sent_is(3u, KPNP_SACT_SEND_S0, event_body(5u, g_n34, NULL, 2u)));
	/* both ways: four bodies held, queued by one flush */
	g_sent_n = 0u;
	TEST_CHECK(boom(1u, 5u, true) == KPNP_OK);
	TEST_CHECK(boom(3u, 5u, false) == KPNP_OK);
	TEST_CHECK(unit(KPNP_MSG_LEGACY, g_ua, sizeof g_ua, false) == KPNP_OK);
	TEST_CHECK(unit(KPNP_MSG_LEGACY, g_ua, sizeof g_ua, true) == KPNP_OK);
	TEST_CHECK(boom(4u, 5u, false) == KPNP_OK);
	TEST_CHECK(boom(2u, 5u, true) == KPNP_OK);
	TEST_CHECK(unit(KPNP_MSG_LEGACY, g_ub, sizeof g_ub, true) == KPNP_OK);
	TEST_CHECK(unit(KPNP_MSG_LEGACY, g_ub, sizeof g_ub, false) == KPNP_OK);
	take(srv());
	TEST_CHECK(g_sent_n == 0u);
	h = held();
	TEST_CHECK(flush() == KPNP_OK && g_sent_n == 4u);
	TEST_CHECK(sent_is(0u, KPNP_SACT_SEND_S0, event_body(5u, g_n12, NULL, 2u)));
	TEST_CHECK(sent_units(1u, KPNP_SACT_SEND_S0, KPNP_MSG_LEGACY, g_uab, sizeof g_uab));
	TEST_CHECK(sent_is(2u, KPNP_SACT_SEND_DIRECT, event_body(5u, g_n34, NULL, 2u)));
	TEST_CHECK(sent_units(3u, KPNP_SACT_SEND_DIRECT, KPNP_MSG_LEGACY, g_uab, sizeof g_uab));
	TEST_CHECK(queued(0u).s0 == h.s0 && queued(0u).direct == h.direct);
	TEST_CHECK(held().s0 == 0u && held().direct == 0u);
}

/* 9.1: a flush that finds fewer than four actions free in the ring (one for each body it may queue) waits, the four
   bodies held, and the flush after the actions are taken queues them. White-box: every call that queues an action
   is refused while one waits, and the endpoint takes them all after each call, so no call of the interface finds
   the ring short. */
static void flush_waits_for_the_ring(void)
{
	kpnp_session_held h;

	entered();
	TEST_CHECK(boom(1u, 5u, true) == KPNP_OK && boom(3u, 5u, false) == KPNP_OK);
	TEST_CHECK(unit(KPNP_MSG_LEGACY, g_ua, sizeof g_ua, true) == KPNP_OK);
	TEST_CHECK(unit(KPNP_MSG_LEGACY, g_ua, sizeof g_ua, false) == KPNP_OK);
	take(srv());
	TEST_CHECK(g_sent_n == 0u);
	h = held();
	srv()->s->act_n = KPNP_SESSION_ACTIONS - 3u;
	TEST_CHECK(kpnp_session_flush(srv()->s, g_pair.now) == KPNP_OK);
	TEST_CHECK(srv()->s->act_n == KPNP_SESSION_ACTIONS - 3u && held().s0 == h.s0 && held().direct == h.direct);
	srv()->s->act_n = 0u;
	TEST_CHECK(flush() == KPNP_OK && g_sent_n == 4u);
	TEST_CHECK(queued(0u).s0 == h.s0 && queued(0u).direct == h.direct);
	TEST_CHECK(held().s0 == 0u && held().direct == 0u);
}

/* REQ-LEGACY-003, 9.1: a LEGACY unit after a GAMEDATA unit (and the reverse) makes the units body go first at its
   call, and a record of another tick the records body, the other kind's body staying held each time. */
static void a_new_type_or_tick_begins_a_body(void)
{
	static const uint8_t b[] = {12u, 'b', 0u};
	static const uint64_t two[] = {2u};

	entered();
	TEST_CHECK(unit(KPNP_MSG_LEGACY, g_ua, sizeof g_ua, true) == KPNP_OK);
	TEST_CHECK(boom(1u, 5u, true) == KPNP_OK);
	TEST_CHECK(unit(KPNP_MSG_GAMEDATA, g_gd, sizeof g_gd, true) == KPNP_OK);
	take(srv());
	TEST_CHECK(g_sent_n == 1u && sent_units(0u, KPNP_SACT_SEND_S0, KPNP_MSG_LEGACY, g_ua, sizeof g_ua));
	TEST_CHECK(unit(KPNP_MSG_LEGACY, b, sizeof b, true) == KPNP_OK);
	take(srv());
	TEST_CHECK(g_sent_n == 2u && sent_units(1u, KPNP_SACT_SEND_S0, KPNP_MSG_GAMEDATA, g_gd, sizeof g_gd));
	TEST_CHECK(boom(2u, 6u, true) == KPNP_OK);
	take(srv());
	TEST_CHECK(g_sent_n == 3u && sent_is(2u, KPNP_SACT_SEND_S0, event_body(5u, g_n1, NULL, 1u)));
	TEST_CHECK(flush() == KPNP_OK && g_sent_n == 5u);
	TEST_CHECK(sent_units(3u, KPNP_SACT_SEND_S0, KPNP_MSG_LEGACY, b, sizeof b));
	TEST_CHECK(sent_is(4u, KPNP_SACT_SEND_S0, event_body(6u, two, NULL, 1u)));
}

/* A full body goes first at the call it cannot take, the other kind's body staying held: the records body at the
   largest direct body, then the units body. */
static void a_full_body_goes_the_other_stays(void)
{
	static const uint64_t three[] = {3u};
	kpnp_session_unit u = unit_out(KPNP_MSG_LEGACY, g_ua, sizeof g_ua, false);
	kpnp_session_event_out e;
	uint64_t n;

	entered();
	TEST_CHECK(send_unit(&u) == KPNP_OK);
	e = ev(BOOM, 5u, false);
	e.direct_max = 8u; /* the head (2 bytes) and two records of 3 */
	for (n = 1u; n <= 3u; n++) {
		g_row[0].v = n;
		TEST_CHECK(kpnp_session_events_send(srv()->s, &e, g_pair.now) == KPNP_OK);
	}
	take(srv());
	TEST_CHECK(g_sent_n == 1u && sent_is(0u, KPNP_SACT_SEND_DIRECT, event_body(5u, g_n12, NULL, 2u)));
	u.direct_max = 1u + sizeof g_uaa; /* the serial and two units */
	TEST_CHECK(send_unit(&u) == KPNP_OK && send_unit(&u) == KPNP_OK);
	take(srv());
	TEST_CHECK(g_sent_n == 2u && sent_units(1u, KPNP_SACT_SEND_DIRECT, KPNP_MSG_LEGACY, g_uaa, sizeof g_uaa));
	TEST_CHECK(flush() == KPNP_OK && g_sent_n == 4u);
	TEST_CHECK(sent_is(2u, KPNP_SACT_SEND_DIRECT, event_body(5u, three, NULL, 1u)));
	TEST_CHECK(sent_units(3u, KPNP_SACT_SEND_DIRECT, KPNP_MSG_LEGACY, g_ua, sizeof g_ua));
}

/* REQ-LEGACY-003: a unit that goes alone on a way holding both bodies leaves after the units body and does not
   flush the records body; a GAMEDATA unit after a held LEGACY body queues that body and leaves the records body
   held. */
static void units_go_first_records_stay(void)
{
	static const uint8_t big[] = {12u, 'b', 'b', 'b', 'b', 0u};
	kpnp_session_unit u = unit_out(KPNP_MSG_LEGACY, big, sizeof big, true);

	entered();
	TEST_CHECK(boom(1u, 5u, true) == KPNP_OK);
	TEST_CHECK(unit(KPNP_MSG_LEGACY, g_ua, sizeof g_ua, true) == KPNP_OK);
	u.direct_max = sizeof big; /* below its body, the serial and the unit: it goes alone */
	TEST_CHECK(send_unit(&u) == KPNP_OK);
	take(srv());
	TEST_CHECK(g_sent_n == 2u && sent_units(0u, KPNP_SACT_SEND_S0, KPNP_MSG_LEGACY, g_ua, sizeof g_ua));
	TEST_CHECK(sent_units(1u, KPNP_SACT_SEND_S0, KPNP_MSG_LEGACY, big, sizeof big));
	TEST_CHECK(held().s0 == framed(KPNP_MSG_EVENT, 5u));
	TEST_CHECK(boom(2u, 5u, true) == KPNP_OK);
	TEST_CHECK(unit(KPNP_MSG_LEGACY, g_ua, sizeof g_ua, true) == KPNP_OK);
	TEST_CHECK(unit(KPNP_MSG_GAMEDATA, g_gd, sizeof g_gd, true) == KPNP_OK);
	take(srv());
	TEST_CHECK(g_sent_n == 3u && sent_units(2u, KPNP_SACT_SEND_S0, KPNP_MSG_LEGACY, g_ua, sizeof g_ua));
	TEST_CHECK(held().s0 == framed(KPNP_MSG_EVENT, 8u) + framed(KPNP_MSG_GAMEDATA, 1u + sizeof g_gd));
	TEST_CHECK(flush() == KPNP_OK && g_sent_n == 5u);
	TEST_CHECK(sent_is(3u, KPNP_SACT_SEND_S0, event_body(5u, g_n12, NULL, 2u)));
	TEST_CHECK(sent_units(4u, KPNP_SACT_SEND_S0, KPNP_MSG_GAMEDATA, g_gd, sizeof g_gd));
}

/* Each kind's buffers (a body a way) are taken at the level's first need of them: records only take one pair, the
   units' pair comes with the first unit; a unit whose pair the block cannot hold goes alone at its call, the
   records body staying held. */
static void each_kind_takes_its_pair(void)
{
	size_t before;
	size_t pair;
	void *p = NULL;

	entered();
	before = kpnp_arena_used(&g_block);
	TEST_CHECK(boom(1u, 5u, true) == KPNP_OK && boom(2u, 5u, false) == KPNP_OK);
	pair = kpnp_arena_used(&g_block) - before;
	TEST_CHECK(pair >= 2u * KPNP_MTU_MAX && pair < 3u * KPNP_MTU_MAX);
	TEST_CHECK(flush() == KPNP_OK && boom(3u, 6u, true) == KPNP_OK);
	TEST_CHECK(kpnp_arena_used(&g_block) == before + pair);
	TEST_CHECK(unit(KPNP_MSG_LEGACY, g_ua, sizeof g_ua, true) == KPNP_OK);
	TEST_CHECK(kpnp_arena_used(&g_block) == before + 2u * pair);
	entered();
	g_sent_n = 0u;
	TEST_CHECK(boom(1u, 5u, true) == KPNP_OK);
	while (kpnp_arena_alloc(&g_block, 256u, 1u, &p) == KPNP_OK) {
		/* the block filled: less than 256 bytes are left */
	}
	TEST_CHECK(unit(KPNP_MSG_LEGACY, g_ua, sizeof g_ua, true) == KPNP_OK);
	take(srv());
	TEST_CHECK(g_sent_n == 1u && sent_units(0u, KPNP_SACT_SEND_S0, KPNP_MSG_LEGACY, g_ua, sizeof g_ua));
	TEST_CHECK(held().s0 == framed(KPNP_MSG_EVENT, 5u));
	TEST_CHECK(flush() == KPNP_OK && g_sent_n == 2u && sent_is(1u, KPNP_SACT_SEND_S0, event_body(5u, g_n1, NULL, 1u)));
}

/* On a block with room for one pair and not two, a unit before any record takes the records' pair: the unit goes
   alone at its call, and the record after it is held in a body and sent by the flush, as with one pair for both. */
static void unit_first_leaves_the_records_their_pair(void)
{
	kpnp_arena_mark m;
	void *p = NULL;

	entered();
	g_sent_n = 0u;
	for (;;) { /* fill to less than one and a half pairs: at least one pair is left, since each step is 256 bytes */
		m = kpnp_arena_mark_now(&g_block);
		if (kpnp_arena_alloc(&g_block, 3u * KPNP_MTU_MAX, 1u, &p) != KPNP_OK) {
			break;
		}
		TEST_ASSERT(kpnp_arena_rewind(&g_block, m) == KPNP_OK);
		TEST_ASSERT(kpnp_arena_alloc(&g_block, 256u, 1u, &p) == KPNP_OK);
	}
	TEST_CHECK(unit(KPNP_MSG_LEGACY, g_ua, sizeof g_ua, true) == KPNP_OK);
	take(srv());
	TEST_CHECK(g_sent_n == 1u && sent_units(0u, KPNP_SACT_SEND_S0, KPNP_MSG_LEGACY, g_ua, sizeof g_ua));
	TEST_CHECK(boom(1u, 5u, true) == KPNP_OK);
	TEST_CHECK(held().s0 == framed(KPNP_MSG_EVENT, 5u));
	TEST_CHECK(flush() == KPNP_OK && g_sent_n == 2u && sent_is(1u, KPNP_SACT_SEND_S0, event_body(5u, g_n1, NULL, 1u)));
}

/* KPNP_E_BUFFER when the room given (the endpoint's, net of every body held) has no place for what a record or a
   unit adds while both bodies are held, and nothing changes: a record joining, a unit joining, a unit of the other
   type beginning a body. */
static void room_for_what_each_adds(void)
{
	kpnp_session_event_out e = ev(BOOM, 5u, true);
	kpnp_session_unit u = unit_out(KPNP_MSG_LEGACY, g_ua, sizeof g_ua, true);
	kpnp_session_unit g = unit_out(KPNP_MSG_GAMEDATA, g_gd, sizeof g_gd, true);
	kpnp_session_held h;

	entered();
	TEST_CHECK(boom(1u, 5u, true) == KPNP_OK);
	TEST_CHECK(unit(KPNP_MSG_LEGACY, g_ua, sizeof g_ua, true) == KPNP_OK);
	h = held();
	g_row[0].v = 2u;
	e.s0 = framed(KPNP_MSG_EVENT, 8u) - framed(KPNP_MSG_EVENT, 5u) - 1u;
	TEST_CHECK(kpnp_session_events_send(srv()->s, &e, g_pair.now) == KPNP_E_BUFFER);
	u.s0 = framed(KPNP_MSG_LEGACY, 7u) - framed(KPNP_MSG_LEGACY, 4u) - 1u;
	TEST_CHECK(send_unit(&u) == KPNP_E_BUFFER);
	g.s0 = framed(KPNP_MSG_GAMEDATA, 1u + sizeof g_gd) - 1u;
	TEST_CHECK(send_unit(&g) == KPNP_E_BUFFER);
	take(srv());
	TEST_CHECK(g_sent_n == 0u && held().s0 == h.s0 && held().direct == 0u);
	e.s0 += 1u;
	TEST_CHECK(kpnp_session_events_send(srv()->s, &e, g_pair.now) == KPNP_OK);
	u.s0 += 1u;
	TEST_CHECK(send_unit(&u) == KPNP_OK);
	g.s0 += 1u;
	TEST_CHECK(send_unit(&g) == KPNP_OK);
	take(srv());
	TEST_CHECK(g_sent_n == 1u && sent_units(0u, KPNP_SACT_SEND_S0, KPNP_MSG_LEGACY, g_uaa, sizeof g_uaa));
	TEST_CHECK(held().s0 == framed(KPNP_MSG_EVENT, 8u) + framed(KPNP_MSG_GAMEDATA, 1u + sizeof g_gd));
}

/* An unreliable body is dropped unsent at the earliest expiry of its items, each kind's body by its own. */
static void each_body_expires_with_its_items(void)
{
	kpnp_session_event_out e = ev(BOOM, 5u, false);
	kpnp_session_unit u = unit_out(KPNP_MSG_LEGACY, g_ua, sizeof g_ua, false);

	entered();
	e.expires = kpnp_time_of(T0 + 700u);
	TEST_CHECK(kpnp_session_events_send(srv()->s, &e, g_pair.now) == KPNP_OK);
	u.expires = kpnp_time_of(T0 + 900u);
	TEST_CHECK(send_unit(&u) == KPNP_OK);
	e.expires = kpnp_time_of(T0 + 600u);
	TEST_CHECK(kpnp_session_events_send(srv()->s, &e, g_pair.now) == KPNP_OK);
	u.expires = kpnp_time_of(T0 + 950u);
	TEST_CHECK(send_unit(&u) == KPNP_OK);
	TEST_CHECK(flush() == KPNP_OK && g_sent_n == 2u);
	TEST_CHECK(g_sent[0].type.v == KPNP_MSG_EVENT && g_sent[0].expires.v == T0 + 600u);
	TEST_CHECK(g_sent[1].type.v == KPNP_MSG_LEGACY && g_sent[1].expires.v == T0 + 900u);
}

/* ---- a client's EVENT ---- */

/* 9.1, REQ-EVENT-008: each record of a bound class is an event with its tick and "predicted", read from a cursor; a
   record of a class no binding holds is stepped over. */
static void client_reads_and_steps_over(void)
{
	kpnp_session_event v;
	kpnp_session_event_info info;
	size_t got = 0u;

	setup();
	level(1u);
	memset(&g_body, 0, sizeof g_body);
	put_varint(&g_body, 1u);
	put_varint(&g_body, 9u);
	put_bytes(&g_body, "\x03\x04\x01", 3u);
	put_bytes(&g_body, "\x07\x04\x02", 3u); /* MYMOD_quiet: no binding */
	put_bytes(&g_body, "\x03\x06\x04\x05", 4u);
	TEST_ASSERT(kpnp_session_recv(cli()->s, KPNP_PLACE_D, kpnp_msg_type_of(KPNP_MSG_EVENT),
		kpnp_span_of(g_body.b, g_body.n), g_pair.now) == KPNP_OK);
	while (kpnp_session_next_event(cli()->s, &v) == KPNP_OK) {
		TEST_ASSERT(v.kind == KPNP_SESEV_EVENT && v.class_id.v == BOOM);
		TEST_ASSERT(kpnp_session_events_info(cli()->s, &info) && info.tick.v == 9u);
		if (got == 0u) {
			TEST_CHECK(v.record.n == 3u && v.record.p == g_body.b + 2u && info.predicted.v == 0u);
		} else {
			TEST_CHECK(v.record.n == 4u && v.record.p == g_body.b + 8u && info.predicted.v == 4u);
		}
		got++;
	}
	TEST_CHECK(got == 2u);
	TEST_CHECK(!kpnp_session_events_info(srv()->s, &info));
}

/* REQ-EVENT-004 to -007: a record of an undeclared class or of another kind, head bit 0, a bit beyond the fields
   and a cut record are protocol errors, nothing given; a body with no record has no effect. */
static void client_event_faults(void)
{
	static const char *const bad[] = {"\x01\x09\x09\x00", "\x01\x09\x05\x00", "\x01\x09\x03\x01",
		"\x01\x09\x03\x20\x00", "\x01\x09\x03\x04"};
	static const size_t len[] = {4u, 4u, 4u, 5u, 4u};
	size_t i;

	for (i = 0u; i < sizeof len / sizeof len[0]; i++) {
		setup();
		level(1u);
		kpnp_test_session_pair_clear(&g_pair);
		TEST_CHECK(kpnp_test_session_pair_recv(&g_pair, cli(), KPNP_PLACE_D, kpnp_msg_type_of(KPNP_MSG_EVENT),
			kpnp_span_of(bad[i], len[i])) == KPNP_E_PROTOCOL);
		TEST_CHECK(kpnp_test_pair_proto_error(cli()) == KPNP_DIAG_EVENT_BAD);
		TEST_CHECK(kpnp_test_pair_events(cli(), KPNP_SESEV_EVENT) == 0u);
	}
	setup();
	level(1u);
	kpnp_test_session_pair_clear(&g_pair);
	TEST_CHECK(kpnp_test_session_pair_recv(&g_pair, cli(), KPNP_PLACE_S0, kpnp_msg_type_of(KPNP_MSG_EVENT),
		kpnp_span_of("\x01\x09", 2u)) == KPNP_OK);
	TEST_CHECK(cli()->ev_n == 0u && kpnp_test_pair_proto_error(cli()) == 0u);
}

/* ---- a server's CEVENT ---- */

/* A CEVENT body: serial 1, after, then n records of class cls with MYMOD_n ns[i] (a blob of blob bytes besides in
   the first, when blob is not 0). */
static kpnp_span cevent_body(uint64_t after, uint32_t cls, size_t n, size_t blob)
{
	size_t i;

	memset(&g_body, 0, sizeof g_body);
	put_varint(&g_body, 1u);
	put_varint(&g_body, after);
	for (i = 0u; i < n; i++) {
		put_byte(&g_body, (uint8_t)cls);
		if (i == 0u && blob != 0u) {
			put_byte(&g_body, 0x08u); /* MYMOD_blob alone */
			put_varint(&g_body, blob);
			put_bytes(&g_body, g_blob, blob);
		} else {
			put_byte(&g_body, 0x04u);
			put_varint(&g_body, i + 1u);
		}
	}
	return kpnp_span_of(g_body.b, g_body.n);
}

static kpnp_result to_server(kpnp_reg_place place, kpnp_span b)
{
	return kpnp_test_session_pair_recv(&g_pair, srv(), place, kpnp_msg_type_of(KPNP_MSG_CEVENT), b);
}

/* The kinds of the server's COMMAND, INPUT and CEVENT events logged, in order, into out; how many. */
static size_t server_order(kpnp_session_ev_kind *out, size_t cap)
{
	size_t i;
	size_t n = 0u;

	for (i = 0u; i < srv()->ev_n && n < cap; i++) {
		kpnp_session_ev_kind k = srv()->evs[i].e.kind;

		if (k == KPNP_SESEV_COMMAND || k == KPNP_SESEV_INPUT || k == KPNP_SESEV_CEVENT) {
			out[n++] = k;
		}
	}
	return n;
}

/* 10, REQ-INPUT-008: a CEVENT waits for its "after" behind a COMMAND, in stream 0's order, until the command it
   follows is given or a second has passed; its records are then given in order, each with its "after". */
static void cevent_held_behind_its_after(void)
{
	kpnp_session_ev_kind k[4];
	const kpnp_session_event *v;

	entered();
	TEST_ASSERT(kpnp_session_send_command(cli()->s, kpnp_cmd_num_of(2u), kpnp_span_of("say", 3u), g_pair.now) ==
		KPNP_OK);
	kpnp_test_session_pair_pump(&g_pair);
	TEST_CHECK(to_server(KPNP_PLACE_S0, cevent_body(0u, SAY, 2u, 0u)) == KPNP_OK); /* after 0, behind the COMMAND */
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_COMMAND) == 0u);
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_CEVENT) == 0u);
	TEST_CHECK(kpnp_session_wake(srv()->s).v == g_pair.now.v + SEC);
	TEST_CHECK(kpnp_session_tick(srv()->s, kpnp_time_of(g_pair.now.v + SEC)) == KPNP_OK);
	kpnp_test_session_pair_drain(srv());
	TEST_CHECK(server_order(k, 4u) == 3u && k[0] == KPNP_SESEV_COMMAND && k[1] == KPNP_SESEV_CEVENT &&
		k[2] == KPNP_SESEV_CEVENT);
	v = kpnp_test_pair_last_event(srv(), KPNP_SESEV_CEVENT);
	TEST_CHECK(v != NULL && v->class_id.v == SAY && v->after.v == 0u && v->record.n == 3u);
}

static uint8_t g_input[512]; /* the body of the last INPUT command_unsent kept */
static size_t g_input_n;

/* The client's next command into its INPUT, which is kept in g_input and not sent; the INPUT carries every command
   not yet acknowledged. */
static void command_unsent(const kpnp_session_send_room *room)
{
	kpnp_cmd_num num = kpnp_cmd_num_of(0u);
	kpnp_session_action a;
	kpnp_wval row[4];

	memset(row, 0, sizeof row);
	TEST_ASSERT(kpnp_session_input_command(cli()->s, row, room, g_pair.now, &num) == KPNP_OK);
	while (kpnp_session_next_action(cli()->s, &a) == KPNP_OK) {
		if (a.msg_type.v == KPNP_MSG_INPUT && a.body.n <= sizeof g_input) {
			memcpy(g_input, a.body.p, a.body.n);
			g_input_n = a.body.n;
		}
	}
}

/* 10: a CEVENT after command 1 is given after the INPUT event of command 1, which releases it, and before the
   commands that follow in the same INPUT. */
static void cevent_after_its_command(void)
{
	kpnp_session_send_room room;
	kpnp_session_ev_kind k[5];
	size_t i;

	entered();
	TEST_CHECK(to_server(KPNP_PLACE_D, cevent_body(1u, SAY, 1u, 0u)) == KPNP_OK);
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_CEVENT) == 0u);
	memset(&room, 0, sizeof room);
	room.credit = UINT64_MAX;
	room.room = UINT64_MAX;
	room.direct_max = 1200u;
	room.entry = 32u;
	for (i = 0u; i < 3u; i++) {
		command_unsent(&room); /* the third INPUT carries commands 1 to 3 */
	}
	TEST_CHECK(kpnp_test_session_pair_recv(&g_pair, srv(), KPNP_PLACE_D, kpnp_msg_type_of(KPNP_MSG_INPUT),
		kpnp_span_of(g_input, g_input_n)) == KPNP_OK);
	TEST_CHECK(server_order(k, 5u) == 4u && k[0] == KPNP_SESEV_INPUT && k[1] == KPNP_SESEV_CEVENT &&
		k[2] == KPNP_SESEV_INPUT && k[3] == KPNP_SESEV_INPUT);
}

/* 9.5, REQ-CEVENT-008: four seconds of records arriving together are kept (the allowance is full at the class's
   declaration), the rest discarded and counted once, never a close; the allowance grows by "rate" a second. */
static void cevent_rate_allowance(void)
{
	entered();
	TEST_CHECK(to_server(KPNP_PLACE_S0, cevent_body(0u, SAY, 20u, 0u)) == KPNP_OK);
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_CEVENT) == 16u);
	TEST_CHECK(kpnp_test_pair_diags(srv(), KPNP_DIAG_CEVENT_RATE) == 1u);
	g_pair.now = kpnp_time_of(g_pair.now.v + SEC);
	TEST_CHECK(to_server(KPNP_PLACE_D, cevent_body(0u, SAY, 5u, 0u)) == KPNP_OK);
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_CEVENT) == 20u);
	TEST_CHECK(kpnp_test_pair_diags(srv(), KPNP_DIAG_CEVENT_RATE) == 2u);
	TEST_CHECK(srv()->rx_result == KPNP_OK && kpnp_test_pair_proto_error(srv()) == 0u);
}

/* 9.5: a held CEVENT of more records than the session's event ring has entries gives every one, from its cursor. */
static void held_cevent_beyond_the_ring(void)
{
	entered();
	TEST_CHECK(to_server(KPNP_PLACE_S0, cevent_body(0u, MANY, KPNP_SESSION_EVENTS + 10u, 0u)) == KPNP_OK);
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_CEVENT) == KPNP_SESSION_EVENTS + 10u);
}

/* 10: a CEVENT whose records take KPNP_SESSION_HOLD_TEXT bytes is held behind a COMMAND; one byte more lets the
   COMMAND go first and is given at once. */
static void cevent_of_1024_and_1025_bytes(void)
{
	kpnp_session_ev_kind k[4];
	size_t blob;

	for (blob = 1020u; blob <= 1021u; blob++) {
		entered();
		TEST_ASSERT(kpnp_session_send_command(cli()->s, kpnp_cmd_num_of(99u), kpnp_span_of("x", 1u), g_pair.now) ==
			KPNP_OK);
		kpnp_test_session_pair_pump(&g_pair);
		/* one record: class, head, a varint of 2 bytes and the blob */
		TEST_CHECK(to_server(KPNP_PLACE_S0, cevent_body(99u, SAY, 1u, blob)) == KPNP_OK);
		TEST_CHECK(g_body.n - 2u == blob + 4u);
		if (blob + 4u <= KPNP_SESSION_HOLD_TEXT) {
			TEST_CHECK(srv()->ev_n == 0u);
		} else {
			TEST_CHECK(server_order(k, 4u) == 2u && k[0] == KPNP_SESEV_COMMAND && k[1] == KPNP_SESEV_CEVENT);
			TEST_CHECK(kpnp_test_pair_last_event(srv(), KPNP_SESEV_CEVENT)->record.n == blob + 4u);
		}
	}
}

/* 10: a full hold queue lets its head go early when a CEVENT comes; nothing is dropped. */
static void hold_queue_full(void)
{
	size_t i;

	entered();
	for (i = 0u; i < KPNP_SESSION_HOLD; i++) {
		TEST_ASSERT(kpnp_session_send_command(cli()->s, kpnp_cmd_num_of(99u), kpnp_span_of("x", 1u), g_pair.now) ==
			KPNP_OK);
		kpnp_test_session_pair_pump(&g_pair);
	}
	TEST_CHECK(srv()->ev_n == 0u);
	TEST_CHECK(to_server(KPNP_PLACE_D, cevent_body(99u, SAY, 1u, 0u)) == KPNP_OK);
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_COMMAND) == 1u);
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_CEVENT) == 0u);
	TEST_CHECK(kpnp_session_tick(srv()->s, kpnp_time_of(g_pair.now.v + SEC)) == KPNP_OK);
	kpnp_test_session_pair_drain(srv());
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_COMMAND) == KPNP_SESSION_HOLD);
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_CEVENT) == 1u);
}

/* 10: a full hold queue whose head is a held CEVENT lets it go: its records are given, and the COMMAND that came
   joins the queue behind the rest. */
static void full_queue_lets_a_held_cevent_go(void)
{
	size_t i;

	entered();
	TEST_CHECK(to_server(KPNP_PLACE_S0, cevent_body(99u, SAY, 2u, 0u)) == KPNP_OK);
	for (i = 0u; i < KPNP_SESSION_HOLD; i++) {
		TEST_ASSERT(kpnp_session_send_command(cli()->s, kpnp_cmd_num_of(99u), kpnp_span_of("x", 1u), g_pair.now) ==
			KPNP_OK);
		kpnp_test_session_pair_pump(&g_pair);
	}
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_CEVENT) == 2u);
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_COMMAND) == 0u);
	TEST_CHECK(kpnp_session_tick(srv()->s, kpnp_time_of(g_pair.now.v + SEC)) == KPNP_OK);
	kpnp_test_session_pair_drain(srv());
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_COMMAND) == KPNP_SESSION_HOLD);
}

/* 9.5, 10: a CEVENT given at once (its records do not fit a held text) behind a held CEVENT forces that one out
   first: the held one's record, then the new one's, each from its own cursor. */
static void cevent_at_once_behind_a_held_one(void)
{
	kpnp_session_ev_kind k[4];

	entered();
	TEST_CHECK(to_server(KPNP_PLACE_S0, cevent_body(99u, SAY, 1u, 0u)) == KPNP_OK);
	TEST_CHECK(srv()->ev_n == 0u);
	TEST_CHECK(to_server(KPNP_PLACE_S0, cevent_body(99u, SAY, 1u, 1021u)) == KPNP_OK);
	TEST_CHECK(server_order(k, 4u) == 2u && k[0] == KPNP_SESEV_CEVENT && k[1] == KPNP_SESEV_CEVENT);
	TEST_CHECK(srv()->ev_n >= 2u && srv()->evs[0].e.record.n == 3u);
	TEST_CHECK(kpnp_test_pair_last_event(srv(), KPNP_SESEV_CEVENT)->record.n == 1025u);
}

/* 9.5, REQ-CEVENT-008: a CEVENT given at once of more records than its class's allowance passes: the first ones
   the allowance lets through are given, the rest discarded and counted once. */
static void cevent_at_once_partly_passed(void)
{
	entered();
	TEST_CHECK(to_server(KPNP_PLACE_S0, cevent_body(0u, SAY, 20u, 1000u)) == KPNP_OK);
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_CEVENT) == 16u);
	TEST_CHECK(kpnp_test_pair_diags(srv(), KPNP_DIAG_CEVENT_RATE) == 1u);
	TEST_CHECK(srv()->rx_result == KPNP_OK && kpnp_test_pair_proto_error(srv()) == 0u);
}

/* 9.5: a direct CEVENT of 1025 bytes of records is given at once, as one on stream 0 is: it forces the COMMAND
   held before it out first. */
static void direct_cevent_of_1025_bytes(void)
{
	kpnp_session_ev_kind k[4];

	entered();
	TEST_ASSERT(kpnp_session_send_command(cli()->s, kpnp_cmd_num_of(99u), kpnp_span_of("x", 1u), g_pair.now) ==
		KPNP_OK);
	kpnp_test_session_pair_pump(&g_pair);
	TEST_CHECK(to_server(KPNP_PLACE_D, cevent_body(99u, SAY, 1u, 1021u)) == KPNP_OK);
	TEST_CHECK(server_order(k, 4u) == 2u && k[0] == KPNP_SESEV_COMMAND && k[1] == KPNP_SESEV_CEVENT);
	TEST_CHECK(kpnp_test_pair_last_event(srv(), KPNP_SESEV_CEVENT)->record.n == 1025u);
}

/* 7.1: a CEVENT still held when the server begins a level is dropped: its classes were the level before's. */
static void held_cevent_dropped_at_a_level(void)
{
	entered();
	TEST_CHECK(to_server(KPNP_PLACE_S0, cevent_body(99u, SAY, 1u, 0u)) == KPNP_OK);
	level(2u);
	TEST_CHECK(kpnp_session_tick(srv()->s, kpnp_time_of(g_pair.now.v + 2u * SEC)) == KPNP_OK);
	kpnp_test_session_pair_drain(srv());
	TEST_CHECK(kpnp_test_pair_events(srv(), KPNP_SESEV_CEVENT) == 0u);
}

/* REQ-CEVENT-005 to -007, -011: faults are protocol errors; a body with no record has no effect. */
static void server_cevent_faults(void)
{
	static const char *const bad[] = {"\x01\x00\x09\x00", "\x01\x00\x03\x00", "\x01\x00\x05\x01",
		"\x01\x00\x05\x02", "\x01\x00\x05\x20"};
	size_t i;

	for (i = 0u; i < sizeof bad / sizeof bad[0]; i++) {
		entered();
		TEST_CHECK(to_server(KPNP_PLACE_S0, kpnp_span_of(bad[i], 4u)) == KPNP_E_PROTOCOL);
		TEST_CHECK(kpnp_test_pair_proto_error(srv()) == KPNP_DIAG_CEVENT_BAD);
	}
	entered();
	TEST_CHECK(to_server(KPNP_PLACE_S0, kpnp_span_of("\x01\x07", 2u)) == KPNP_OK);
	TEST_CHECK(srv()->ev_n == 0u && srv()->act_n == 0u);
}

/* ---- a client's CEVENT ---- */

static kpnp_session_cevent_out cev(uint32_t cls, bool reliable)
{
	kpnp_session_cevent_out e;

	memset(&e, 0, sizeof e);
	e.cls = kpnp_class_id_of(cls);
	e.row = g_row;
	e.after = kpnp_cmd_num_of(2u);
	e.reliable = reliable;
	e.s0 = UINT64_MAX;
	e.direct = UINT64_MAX;
	e.direct_max = 1200u;
	e.entry = 32u;
	return e;
}

/* 9.5, REQ-CEVENT-003: a client sends at most "rate" records of a class in the second ending at now; one on stream
   0 or direct as asked, before ENTER too; a class of another kind is KPNP_E_STATE. */
static void client_cevent_within_its_rate(void)
{
	static const uint64_t ns[] = {7u};
	kpnp_session_cevent_out e = cev(SAY, true);
	uint64_t i;

	setup();
	TEST_CHECK(kpnp_session_events_cevent(cli()->s, &e, g_pair.now) == KPNP_E_STATE); /* no level */
	level(1u);
	g_row[0].v = 7u;
	for (i = 0u; i < 4u; i++) {
		e.reliable = i != 1u;
		TEST_CHECK(kpnp_session_events_cevent(cli()->s, &e, g_pair.now) == KPNP_OK);
		take(cli());
	}
	TEST_CHECK(kpnp_session_events_cevent(cli()->s, &e, g_pair.now) == KPNP_E_LIMIT);
	TEST_CHECK(g_sent_n == 4u && g_sent[0].kind == KPNP_SACT_SEND_S0 && g_sent[1].kind == KPNP_SACT_SEND_DIRECT);
	TEST_CHECK(g_sent[1].expires.v == g_pair.now.v + KPNP_SESSION_CEVENT_LIFE_US);
	TEST_CHECK(g_sent[0].type.v == KPNP_MSG_CEVENT && g_sent[0].n == 5u &&
		memcmp(g_sent[0].b, "\x01\x02\x05\x04\x07", 5u) == 0);
	TEST_CHECK(kpnp_session_events_cevent(cli()->s, &e, kpnp_time_of(g_pair.now.v + SEC)) == KPNP_E_LIMIT);
	TEST_CHECK(kpnp_session_events_cevent(cli()->s, &e,
		kpnp_time_of(g_pair.now.v + SEC + KPNP_EVENTS_BUCKET_US)) == KPNP_OK);
	take(cli());
	e = cev(BOOM, true);
	TEST_CHECK(kpnp_session_events_cevent(cli()->s, &e, kpnp_time_of(g_pair.now.v + 2u * SEC)) == KPNP_E_STATE);
	e = cev(SAY, false);
	e.direct = 32u + 5u - 1u;
	TEST_CHECK(kpnp_session_events_cevent(cli()->s, &e, kpnp_time_of(g_pair.now.v + 3u * SEC)) == KPNP_E_BUFFER);
	TEST_CHECK(kpnp_session_events_cevent(srv()->s, &e, kpnp_time_of(g_pair.now.v + 3u * SEC)) == KPNP_E_INVALID);
	dump_open("cevent-say");
	dump_body(0u, 2u, ns, 1u);
	dump_close();
}

TEST_LIST = {
	{"joined_per_tick_and_way", joined_per_tick_and_way},
	{"another_tick_goes_first", another_tick_goes_first},
	{"direct_max_boundary", direct_max_boundary},
	{"predicted_against_the_commands_given", predicted_against_the_commands_given},
	{"unacknowledged_class_on_stream_0", unacknowledged_class_on_stream_0},
	{"before_enter", before_enter},
	{"refusals_change_nothing", refusals_change_nothing},
	{"records_and_units_in_turn", records_and_units_in_turn},
	{"flush_waits_for_the_ring", flush_waits_for_the_ring},
	{"a_new_type_or_tick_begins_a_body", a_new_type_or_tick_begins_a_body},
	{"a_full_body_goes_the_other_stays", a_full_body_goes_the_other_stays},
	{"units_go_first_records_stay", units_go_first_records_stay},
	{"each_kind_takes_its_pair", each_kind_takes_its_pair},
	{"unit_first_leaves_the_records_their_pair", unit_first_leaves_the_records_their_pair},
	{"room_for_what_each_adds", room_for_what_each_adds},
	{"each_body_expires_with_its_items", each_body_expires_with_its_items},
	{"client_reads_and_steps_over", client_reads_and_steps_over},
	{"client_event_faults", client_event_faults},
	{"cevent_held_behind_its_after", cevent_held_behind_its_after},
	{"cevent_after_its_command", cevent_after_its_command},
	{"cevent_rate_allowance", cevent_rate_allowance},
	{"held_cevent_beyond_the_ring", held_cevent_beyond_the_ring},
	{"cevent_of_1024_and_1025_bytes", cevent_of_1024_and_1025_bytes},
	{"hold_queue_full", hold_queue_full},
	{"full_queue_lets_a_held_cevent_go", full_queue_lets_a_held_cevent_go},
	{"cevent_at_once_behind_a_held_one", cevent_at_once_behind_a_held_one},
	{"cevent_at_once_partly_passed", cevent_at_once_partly_passed},
	{"direct_cevent_of_1025_bytes", direct_cevent_of_1025_bytes},
	{"held_cevent_dropped_at_a_level", held_cevent_dropped_at_a_level},
	{"server_cevent_faults", server_cevent_faults},
	{"client_cevent_within_its_rate", client_cevent_within_its_rate},
	{NULL, NULL}
};
