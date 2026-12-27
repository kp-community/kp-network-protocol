/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The fuzz target of the session (conn/kpnp_session.h): a client session and a server session joined in memory,
   each message one side sends queued for the other, and fuzzed calls of the session's interface on both sides.

   Input layout:
     byte 0: config (bits 0..1: the client's max_classes, 256, 2, 3 or 8; bit 2: the client's max_entities 4;
                     bit 3: the sessions are started by an operation, not at once; bit 4: the client's
                     max_message 4096; bit 5: the client is given its bindings before its start; bit 6: both sides
                     list an extension with a block, which the server's HELLO gives the base 64, and operation 15
                     sends one of its messages instead of injecting a fuzzed one)
     rest:   operations, one byte each with its arguments after it: deliver, mutate or drop a queued message,
             hand a fuzzed or a built message (place, type, body) to either side, the server's send_level with a
             set that is well formed or not (a set that changes while it is read included), the client's ENTER,
             COMMAND and USERINFO, PARAM from either side, note_applied, tick, time, bindings, a pump of both ways,
             the const queries, a call with a time earlier than the latest, and calls made before the actions of
             the call before them are taken. A call is also made on the side that may not make it.

   The rules checked after every call, each worked out from the session's header and the RFC, not from its code:
     - after a PROTO_ERROR action (or a KPNP_E_CLOSED that killed the session) no action follows, and every later
       call is KPNP_E_CLOSED; KPNP_E_PROTOCOL from recv comes with a PROTO_ERROR action, and a second HELLO is
       KPNP_E_PROTOCOL (REQ-HELLO-019); a time earlier than the latest is KPNP_E_INVALID, dead or not, and a call
       while actions wait is KPNP_E_STATE, both changing nothing;
     - an action's kind is one of the seven; a message sent is one its side sends in that place (6.5); a
       PROTO_ERROR names a protocol diagnostic with its code and text, a DIAG one that is not;
     - each LEVEL sent or taken has the serial after the last (REQ-LEVEL-007) and the same game directory
       (REQ-LEVEL-004); the server sends READY only for the serial of the LEVEL it sent last (11.1); the client
       sends ENTER only for a serial whose READY event it gave (REQ-SIGNON-003);
     - the client gives READY only for the serial of its latest LEVEL event, and LEVEL, CLASS, TABLE, TABLE_SET,
       BASELINE and READY are a client's events, the declarations only after a LEVEL; the server gives ENTER only
       for a serial it sent READY for (REQ-SIGNON-007), and ENTER, COMMAND and USERINFO are a server's; the events
       of a message of a level (INPUT and CEVENT a server's, SNAPSHOT, EVENT, GAME_BYTES and the six file
       events FILE_WANT to FILE_FAILED a client's, FILE_NEED a server's) come only after a LEVEL; CONNECTED at most
       once; no call queues more than KPNP_SESSION_EVENTS events;
     - send_level refuses every set it must (no class of kind 4 or two of them, a class number twice, more
       classes or a player than the client's HELLO stated, a wrong serial or game directory: REQ-CLASS-017, 7.6), with
       KPNP_E_INVALID for a set of another size, a NULL level or class_at; a refusal of send_level, and any call
       refused with KPNP_E_STATE or KPNP_E_INVALID (recv aside), queues nothing; send_level's KPNP_OK queues
       LEVEL first;
     - an extension's message sent (kpnp_session_ext_send) is KPNP_OK exactly when its side is alive and started, its
       type lies in an active block and its place is D, S0 or (a server's) S1, and then it is one action of the
       kind of its place with that type; an EXT_MESSAGE event is given only for a type in an active block;
     - the connection arena, given more than kpnp_session_need, never holds more than that;
     - the statistics count the LEVEL messages sent or taken and the serial in force. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define FUZZ_TARGET "fuzz_session"
#include "base/kpnp_count.h"
#include "base/kpnp_names.h"
#include "conn/kpnp_session.h"
#include "conn/kpnp_session_ext.h"
#include "fuzz_check.h"
#include "fuzz_delivery_oracle.h"
#include "kpnp/diag.h"
#include "kpnp_test_arena.h"
#include "kpnp_test_session_pair.h"

#define MAX_INPUT 4096u
#define MAX_OPS 256u
#define SLACK (1u << 16)
#define CONN_WORDS ((KPNP_TEST_PAIR_CONN_BYTES + SLACK) / 8u)
#define LEVEL_WORDS ((1u << 16) / 8u)
#define BOX 48u
#define BOX_BYTES (1u << 17)
#define SERIALS 512u
#define PUMP_MAX 256u
#define T0 UINT64_C(1000000)
#define CLIENT 0u
#define SERVER 1u
#define N_LEVELS 12u
#define EXT_NAME_TEXT "KP_SEA_V1"

static bool g_ext_on;                 /* both sides list an extension with a block */
static kpnp_param_ext g_ext[1];

/* 6.5: who sends each core message type, and where (D, S0, S1 as kpnp_reg_place bits). PAD, STREAM and CLOSE
   are delivery's own and never a session's. */
typedef struct msg_rule {
	uint64_t type;
	uint32_t from; /* KPNP_FROM_* mask */
	uint32_t places;
} msg_rule;

static const msg_rule g_rules[] = {
	{KPNP_MSG_EVENT, KPNP_FROM_SERVER, KPNP_PLACE_D | KPNP_PLACE_S0},
	{KPNP_MSG_SNAP, KPNP_FROM_SERVER, KPNP_PLACE_D},
	{KPNP_MSG_INPUT, KPNP_FROM_CLIENT, KPNP_PLACE_D},
	{KPNP_MSG_HELLO, KPNP_FROM_EITHER, KPNP_PLACE_S0},
	{KPNP_MSG_LEVEL, KPNP_FROM_SERVER, KPNP_PLACE_S0},
	{KPNP_MSG_CLASSDEF, KPNP_FROM_SERVER, KPNP_PLACE_S0},
	{KPNP_MSG_TABLEDEF, KPNP_FROM_SERVER, KPNP_PLACE_S0},
	{KPNP_MSG_TABLESET, KPNP_FROM_SERVER, KPNP_PLACE_S0},
	{KPNP_MSG_BASELINE, KPNP_FROM_SERVER, KPNP_PLACE_S0},
	{KPNP_MSG_MANIFEST, KPNP_FROM_SERVER, KPNP_PLACE_S0},
	{KPNP_MSG_READY, KPNP_FROM_SERVER, KPNP_PLACE_S0},
	{KPNP_MSG_ENTER, KPNP_FROM_CLIENT, KPNP_PLACE_S0},
	{KPNP_MSG_LEGACY, KPNP_FROM_SERVER, KPNP_PLACE_D | KPNP_PLACE_S0},
	{KPNP_MSG_COMMAND, KPNP_FROM_CLIENT, KPNP_PLACE_S0},
	{KPNP_MSG_USERINFO, KPNP_FROM_CLIENT, KPNP_PLACE_S0},
	{KPNP_MSG_FILEREQ, KPNP_FROM_CLIENT, KPNP_PLACE_S0},
	{KPNP_MSG_FILEDATA, KPNP_FROM_SERVER, KPNP_PLACE_S1},
	{KPNP_MSG_PARAM, KPNP_FROM_EITHER, KPNP_PLACE_S0},
	{KPNP_MSG_GAMEDATA, KPNP_FROM_SERVER, KPNP_PLACE_D | KPNP_PLACE_S0},
	{KPNP_MSG_CEVENT, KPNP_FROM_CLIENT, KPNP_PLACE_D | KPNP_PLACE_S0},
};

/* The types a fuzzed message takes: every core type, delivery's own, and some no table lists. */
static const uint64_t g_types[] = {
	0u, 1u, 2u, 3u, 5u, 7u, 9u, 11u, 13u, 15u, 17u, 19u, 21u, 23u, 25u, 27u, 29u, 31u, 33u, 35u, 37u, 39u, 41u,
	4u, 43u, 63u, 64u, 65u, 127u, 128u, 1000u,
};
static const uint32_t g_places[] = {KPNP_PLACE_D, KPNP_PLACE_S0, KPNP_PLACE_S1, 0u, 3u};
static const uint64_t g_dts[] = {
	0u, 1u, 1000u, 10000u, 50000u, 99999u, 100000u, 100001u,
	250000u, 500000u, 999999u, 1000000u, 1000001u, 2000000u, 5000000u, 30000000u,
};
static const uint64_t g_rates[] = {0u, 1u, 7999u, 8000u, 25000u, 100000u, 4294967295u, 4294967296u};
static const uint64_t g_snaps[] = {0u, 1u, 50000u, 100000u, 200000u, 300000u, 1000000u, 999999999u};
static const uint64_t g_rooms[] = {UINT64_MAX, 0u, 4u, 40u, 100u, 200u, 1000u, 65536u};

/* A message one side sent and the other has not read; its body is at off in the side's bytes. */
typedef struct msg {
	kpnp_reg_place place;
	kpnp_msg_type type;
	size_t off;
	size_t len;
} msg;

typedef struct side {
	kpnp_arena conn;
	kpnp_arena level;
	size_t need;
	kpnp_session *s;
	uint32_t id;               /* CLIENT or SERVER */
	bool started;
	msg out[BOX];
	size_t out_n;
	size_t used;
	/* what the oracle knows of this side */
	bool dead;                 /* a PROTO_ERROR was taken, or the session said KPNP_E_CLOSED for its death */
	bool connected;
	bool peer_hello;
	uint64_t levels;           /* LEVEL messages sent (server) or LEVEL events (client) */
	uint64_t level_serial;     /* the last of them */
	bool ready[SERIALS];       /* server: READY sent; client: READY event given */
	size_t acts;               /* actions and events of the latest drain */
	size_t evs;
	uint64_t first_type;       /* the type of the latest drain's first action */
	uint64_t framed;           /* the bytes of its sends, each framed as 6.2 frames it on a stream */
	bool proto_error;          /* the latest drain took a PROTO_ERROR */
	bool peer_hello_own;       /* the HELLO this side read is the one its peer sent, unchanged */
	bool stats_off;            /* send_level said KPNP_E_CLOSED: the counters are those of a level never sent */
	uint8_t game[64];          /* the game directory of the last LEVEL sent or taken */
	size_t game_n;
	/* the memory: left out of the clearing at each run */
	uint64_t conn_mem[CONN_WORDS];
	uint64_t level_mem[LEVEL_WORDS];
	uint8_t bytes[BOX_BYTES];
} side;

/* A set built over one of the prebuilt levels: its class_at fails at an index, or changes what it gives once it
   has been read trip times (so that the batch reads another set than the checks did). */
typedef struct set_var {
	const kpnp_test_pair_level *base;
	uint32_t mode; /* 0 as base, 1 fails at trip, 2 changes after trip reads */
	uint32_t trip;
	uint32_t reads;
	bool changed;  /* mode 2 gave another class than the base for an index: the set did change */
} set_var;

static side g_side[2];
static kpnp_time_us g_now;
static kpnp_test_pair_level g_levels[N_LEVELS];
static bool g_levels_built;
static set_var g_var;
static kpnp_decl_set g_var_set;
static kpnp_level g_var_level;
static uint8_t g_scratch[BOX_BYTES];
static uint8_t g_hello[2][512];
static size_t g_hello_n[2];
static kpnp_bind_elem g_no_elems[1];
static uint32_t g_max_classes;   /* the client's limits of the run */
static uint32_t g_max_entities;
static kpnp_session_class_bind g_binds[2];

/* ---- the prebuilt levels ---- */

static void build_levels(void)
{
	size_t i;

	for (i = 0u; i < 6u; i++) {
		CHECK(kpnp_test_pair_level_min(&g_levels[i], i + 1u, "main") == KPNP_OK);
	}
	CHECK(kpnp_test_pair_level_min(&g_levels[6], 2u, "other") == KPNP_OK);
	kpnp_test_pair_level_init(&g_levels[7], 1u, "main"); /* no class of kind 4 */
	CHECK(kpnp_test_pair_level_class(&g_levels[7], 1u, KPNP_KIND_PLAYER, "kp.player") == KPNP_OK);
	CHECK(kpnp_test_pair_level_min(&g_levels[8], 1u, "main") == KPNP_OK); /* two of kind 4 */
	CHECK(kpnp_test_pair_level_class(&g_levels[8], 3u, KPNP_KIND_INPUT, "my.input") == KPNP_OK);
	CHECK(kpnp_test_pair_level_min(&g_levels[9], 1u, "main") == KPNP_OK); /* a class number twice */
	CHECK(kpnp_test_pair_level_class(&g_levels[9], 2u, KPNP_KIND_ENTITY, "my.thing") == KPNP_OK);
	CHECK(kpnp_test_pair_level_min(&g_levels[10], 1u, "main") == KPNP_OK); /* more classes than 2, 3 */
	for (i = 3u; i < 8u; i++) {
		static const char *const names[] = {"a.c3", "a.c4", "a.c5", "a.c6", "a.c7"};

		CHECK(kpnp_test_pair_level_class(&g_levels[10], (uint32_t)i, KPNP_KIND_ENTITY, names[i - 3u]) == KPNP_OK);
	}
	CHECK(kpnp_test_pair_level_min(&g_levels[11], 1u, "main") == KPNP_OK); /* a manifest */
	CHECK(kpnp_test_pair_level_file(&g_levels[11], "maps/m1.bsp") == KPNP_OK);
	g_levels_built = true;
}

static kpnp_result var_class_at(void *user, size_t i, const kpnp_class **out)
{
	set_var *v = user;
	size_t n = v->base->set.class_count;
	size_t at = i;

	v->reads++;
	if (v->mode == 1u && i == v->trip) {
		return KPNP_E_INVALID;
	}
	if (v->mode == 2u && v->reads > v->trip && n > 0u) {
		at = 0u;
	}
	v->changed = v->changed || v->base->classes[at] != v->base->classes[i];
	*out = v->base->classes[at];
	return KPNP_OK;
}

static kpnp_result var_file_at(void *user, size_t i, kpnp_manifest_item *out)
{
	const set_var *v = user;

	*out = v->base->files[i];
	return KPNP_OK;
}

/* The set of level index a, changed by variant b. */
static const kpnp_decl_set *level_set(uint8_t a, uint8_t b)
{
	const kpnp_test_pair_level *l = &g_levels[a % N_LEVELS];

	if (b < 0x80u) {
		return &l->set;
	}
	g_var.base = l;
	g_var.mode = (uint32_t)(b & 3u) % 3u;
	g_var.trip = (uint32_t)((b >> 2) & 7u);
	g_var.reads = 0u;
	g_var.changed = false;
	g_var_level = l->level;
	g_var_set = l->set;
	g_var_set.user = &g_var;
	g_var_set.class_at = var_class_at;
	g_var_set.manifest_at = var_file_at;
	g_var_set.level = &g_var_level;
	switch ((b >> 5) & 3u) {
	case 1u:
		g_var_level.player = kpnp_entity_of(4096u);
		break;
	case 2u:
		g_var_set.size++;
		break;
	case 3u:
		g_var_set.level = (b & 1u) != 0u ? NULL : &g_var_level;
		g_var_set.class_at = (b & 1u) != 0u ? var_class_at : NULL;
		break;
	default:
		break;
	}
	return &g_var_set;
}

/* ---- the sides ---- */

static void side_create(side *x, uint32_t id, const kpnp_params_config *cfg)
{
	kpnp_arena_config c;

	memset(x, 0, offsetof(side, conn_mem));
	x->id = id;
	x->need = kpnp_session_need(cfg);
	CHECK(x->need <= KPNP_TEST_PAIR_CONN_BYTES);
	c = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(x->conn_mem, sizeof x->conn_mem), NULL);
	kpnp_test_arena_start(&x->conn);
	CHECK(kpnp_arena_init(&x->conn, &c) == KPNP_OK);
	c = kpnp_test_arena_config(0u, 0u, kpnp_mspan_of(x->level_mem, sizeof x->level_mem), NULL);
	kpnp_test_arena_start(&x->level);
	CHECK(kpnp_arena_init(&x->level, &c) == KPNP_OK);
	CHECK(kpnp_session_create(&x->conn, &x->level, cfg, g_now, &x->s) == KPNP_OK);
	CHECK(kpnp_arena_used(&x->conn) <= x->need);
}

static const msg_rule *rule_of(uint64_t type)
{
	size_t i;

	for (i = 0u; i < COUNT_OF(g_rules); i++) {
		if (g_rules[i].type == type) {
			return &g_rules[i];
		}
	}
	return NULL;
}

static uint64_t serial_of(kpnp_span body)
{
	size_t pos = 0u;
	uint64_t v = 0u;

	CHECK(fz_get_varint(body.p, body.n, &pos, &v));
	return v;
}

/* 7.1: the game directory g of a LEVEL into x, after checking that it is the one x had (REQ-LEVEL-004). */
static void same_game(side *x, const uint8_t *g, size_t n)
{
	CHECK(n <= sizeof x->game);
	CHECK(x->game_n == 0u || (x->game_n == n && memcmp(x->game, g, n) == 0));
	if (n > 0u) {
		/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): a game directory, counted bytes */
		memcpy(x->game, g, n);
	}
	x->game_n = n;
}

static void level_sent(side *x, kpnp_span body)
{
	size_t pos = 0u;
	uint64_t v = 0u;
	uint64_t serial = 0u;
	size_t k;

	CHECK(fz_get_varint(body.p, body.n, &pos, &serial));
	for (k = 0u; k < 4u; k++) { /* flags, tick_usec, player, then the game's length */
		CHECK(fz_get_varint(body.p, body.n, &pos, &v));
	}
	CHECK(v <= body.n - pos);
	/* REQ-LEVEL-007: one more than the serial before; REQ-LEVEL-004: the same game directory */
	CHECK(serial == x->level_serial + 1u);
	same_game(x, body.p + pos, (size_t)v);
	x->levels++;
	x->level_serial = serial;
}

static void mark(bool *ready, uint64_t serial)
{
	if (serial < SERIALS) {
		ready[serial] = true;
	}
}

static bool marked(const bool *ready, uint64_t serial)
{
	return serial < SERIALS && ready[serial];
}

/* Queues what x sent for its peer; a full outbox drops it. */
static void outbox_put(side *x, uint32_t place, const kpnp_session_action *a)
{
	msg *m;

	if (x->out_n >= BOX || a->body.n > BOX_BYTES - x->used) {
		return;
	}
	m = &x->out[x->out_n++];
	m->place = (kpnp_reg_place)place;
	m->type = a->msg_type;
	m->off = x->used;
	m->len = a->body.n;
	if (a->body.n > 0u) {
		/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): a message body, counted bytes */
		memcpy(x->bytes + x->used, a->body.p, a->body.n);
	}
	x->used += a->body.n;
}

/* 6.5, 11.1: a message the side sends. */
static void check_send(side *x, const kpnp_session_action *a)
{
	uint32_t from = x->id == CLIENT ? KPNP_FROM_CLIENT : KPNP_FROM_SERVER;
	uint32_t place = a->kind == KPNP_SACT_SEND_S0 ? KPNP_PLACE_S0
		: (a->kind == KPNP_SACT_SEND_S1 ? KPNP_PLACE_S1 : KPNP_PLACE_D);
	const msg_rule *r = rule_of(a->msg_type.v);
	uint8_t head[20];
	bool ext = kpnp_params_ext_owns(kpnp_session_params(x->s), a->msg_type.v);

	CHECK(ext ? (place != KPNP_PLACE_S1 || x->id == SERVER)
	          : (r != NULL && (r->from & from) != 0u && (r->places & place) != 0u));
	x->framed += fz_put_varint(head, a->msg_type.v) + fz_put_varint(head, a->body.n) + a->body.n;
	if (a->msg_type.v == KPNP_MSG_LEVEL) {
		level_sent(x, a->body);
	} else if (a->msg_type.v == KPNP_MSG_READY) {
		CHECK(x->level_serial != 0u && serial_of(a->body) == x->level_serial);
		mark(x->ready, x->level_serial);
	} else if (a->msg_type.v == KPNP_MSG_ENTER) {
		CHECK(marked(x->ready, serial_of(a->body)));
	} else if (a->msg_type.v == KPNP_MSG_HELLO && a->body.n > 0u && a->body.n <= sizeof g_hello[0]) {
		/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): a message body, kept to be sent again */
		memcpy(g_hello[x->id], a->body.p, a->body.n);
		g_hello_n[x->id] = a->body.n;
	}
	outbox_put(x, place, a);
}

static void check_action(side *x, const kpnp_session_action *a)
{
	const kpnp_diag_info *info;

	CHECK(!x->dead);
	switch (a->kind) {
	case KPNP_SACT_SEND_S0:
	case KPNP_SACT_SEND_S1:
	case KPNP_SACT_SEND_DIRECT:
		check_send(x, a);
		break;
	case KPNP_SACT_PEER_HELLO:
		CHECK(!x->peer_hello);
		x->peer_hello = true;
		break;
	case KPNP_SACT_PEER_RATE:
		CHECK(x->peer_hello);
		break;
	case KPNP_SACT_PROTO_ERROR:
		info = kpnp_diag_info_of(a->diag);
		CHECK(info != NULL && info->kind == KPNP_DIAGK_PROTOCOL && a->code == KPNP_E_PROTOCOL);
		CHECK(a->body.n == info->text.n && (a->body.n == 0u || memcmp(a->body.p, info->text.p, a->body.n) == 0));
		x->dead = true;
		x->proto_error = true;
		break;
	case KPNP_SACT_DIAG:
		info = kpnp_diag_info_of(a->diag);
		CHECK(info != NULL && info->kind != KPNP_DIAGK_PROTOCOL && info->kind != KPNP_DIAGK_ENDED);
		break;
	default:
		CHECK(false);
		break;
	}
}

/* 4.7: an extension's message, given once the HELLOs are read, for a type in an active block that came in a place a
   side has. */
static bool ext_event_ok(const side *x, const kpnp_session_event *e)
{
	return x->connected && kpnp_params_ext_owns(kpnp_session_params(x->s), e->type.v) &&
	       (e->place == KPNP_PLACE_D || e->place == KPNP_PLACE_S0 || (e->place == KPNP_PLACE_S1 && x->id == CLIENT));
}

/* 12: the file events: six a client's after a LEVEL, FILE_NEED a server's. 4.7: EXT_MESSAGE. Any other kind is no
   event. */
static bool file_event_ok(const side *x, const kpnp_session_event *e)
{
	bool client = x->id == CLIENT;

	if (e->kind >= KPNP_SESEV_FILE_WANT && e->kind <= KPNP_SESEV_FILE_FAILED) {
		return client && x->level_serial != 0u;
	}
	if (e->kind == KPNP_SESEV_EXT_MESSAGE) {
		return ext_event_ok(x, e);
	}
	return e->kind == KPNP_SESEV_FILE_NEED && !client;
}

static void check_event(side *x, const kpnp_session_event *e)
{
	bool client = x->id == CLIENT;

	switch (e->kind) {
	case KPNP_SESEV_CONNECTED:
		CHECK(!x->connected);
		x->connected = true;
		break;
	case KPNP_SESEV_PARAM:
		CHECK(x->connected);
		break;
	case KPNP_SESEV_LEVEL:
		/* REQ-LEVEL-007: the serial after the last; REQ-LEVEL-004: the same game directory */
		CHECK(client && e->level != NULL && e->serial.v == x->level_serial + 1u);
		same_game(x, (const uint8_t *)e->level->game.text, e->level->game.len);
		x->levels++;
		x->level_serial = e->serial.v;
		break;
	case KPNP_SESEV_CLASS:
	case KPNP_SESEV_TABLE:
	case KPNP_SESEV_TABLE_SET:
	case KPNP_SESEV_BASELINE:
		CHECK(client && x->level_serial != 0u);
		break;
	case KPNP_SESEV_READY:
		CHECK(client && e->serial.v == x->level_serial && x->level_serial != 0u);
		mark(x->ready, e->serial.v);
		break;
	case KPNP_SESEV_ENTER:
		CHECK(!client && marked(x->ready, e->serial.v));
		break;
	case KPNP_SESEV_COMMAND:
	case KPNP_SESEV_USERINFO:
		CHECK(!client);
		break;
	case KPNP_SESEV_INPUT:
	case KPNP_SESEV_CEVENT:
		CHECK(!client && x->level_serial != 0u);
		break;
	case KPNP_SESEV_SNAPSHOT:
	case KPNP_SESEV_EVENT:
	case KPNP_SESEV_GAME_BYTES:
		CHECK(client && x->level_serial != 0u);
		break;

	default:
		CHECK(file_event_ok(x, e));
		break;
	}
}

/* Takes every action and event, by the draining rule, and checks them and the arena. */
static void drain(side *x)
{
	kpnp_session_action a;
	kpnp_session_event e;
	kpnp_result r;

	x->acts = 0u;
	x->evs = 0u;
	x->framed = 0u;
	x->proto_error = false;
	while ((r = kpnp_session_next_action(x->s, &a)) == KPNP_OK) {
		if (x->acts == 0u) {
			x->first_type = a.msg_type.v;
		}
		check_action(x, &a);
		x->acts++;
	}
	CHECK(r == KPNP_E_STATE || r == KPNP_E_CLOSED);
	if (r == KPNP_E_CLOSED) {
		x->dead = true; /* a batch that could not be written to its end */
	}
	while (kpnp_session_next_event(x->s, &e) == KPNP_OK) {
		if (!x->dead || x->proto_error) {
			check_event(x, &e);
		}
		x->evs++;
	}
	CHECK(x->evs <= KPNP_SESSION_EVENTS);
	CHECK(kpnp_arena_used(&x->conn) <= x->need);
	if (!x->stats_off) {
		kpnp_conn_stats st;

		memset(&st, 0, sizeof st);
		kpnp_session_fill_stats(x->s, &st);
		CHECK(st.levels == x->levels && st.level.v == x->level_serial);
	}
}

/* What a call is, for the checks every call shares. */
typedef enum call_kind { CALL_RECV, CALL_LEVEL, CALL_OTHER } call_kind;

/* The checks every call shares: was is what the oracle knew before it. */
static void after_call(side *x, bool was, kpnp_result r, call_kind k)
{
	/* send_level's KPNP_E_CLOSED: the session died in the call, its sign-on state counting a LEVEL it never sent */
	if (!was && k == CALL_LEVEL && r == KPNP_E_CLOSED) {
		x->dead = true;
		x->stats_off = true;
	}
	drain(x);
	if (was) {
		/* a dead session refuses every call that is not next_* or const */
		CHECK(r == KPNP_E_CLOSED);
		CHECK(x->acts == 0u);
		return;
	}
	/* KPNP_E_CLOSED is the session's death: only send_level's and a batch's say so of a live session */
	CHECK(r != KPNP_E_CLOSED || k == CALL_LEVEL);
	CHECK(r != KPNP_E_PROTOCOL || (k == CALL_RECV && x->proto_error));
	if (k != CALL_RECV && (r == KPNP_E_STATE || r == KPNP_E_INVALID)) {
		CHECK(x->acts == 0u && x->evs == 0u);
	}
}

static kpnp_result recv_on(side *x, kpnp_reg_place place, uint64_t type, kpnp_span body)
{
	bool was = x->dead;
	bool second_hello = !was && x->peer_hello && type == KPNP_MSG_HELLO && place == KPNP_PLACE_S0;
	kpnp_result r = kpnp_session_recv(x->s, place, kpnp_msg_type_of(type), body, g_now);

	CHECK(!second_hello || r == KPNP_E_PROTOCOL); /* REQ-HELLO-019 */
	if (!was && type == KPNP_MSG_HELLO && !x->peer_hello) {
		size_t peer_n = g_hello_n[x->id ^ 1u];

		x->peer_hello_own = body.n == peer_n && peer_n > 0u && memcmp(body.p, g_hello[x->id ^ 1u], peer_n) == 0;
	}

	if (!was && r != KPNP_OK && r != KPNP_E_PROTOCOL && r != KPNP_E_NOMEM && r != KPNP_E_INVALID &&
	    r != KPNP_E_STATE) {
		/* a server that could not write its HELLO answer keeps nothing of the HELLO and is dead */
		CHECK(x->id == SERVER && type == KPNP_MSG_HELLO && r != KPNP_E_CLOSED);
		drain(x);
		x->dead = true;
		return r;
	}
	after_call(x, was, r, CALL_RECV);
	return r;
}

/* ---- the operations ---- */

/* Hands x's oldest queued message to its peer: as sent (how 0), with a byte changed (1), cut short (2), or not
   at all (3). */
static void deliver(side *x, uint32_t how, uint8_t pos, uint8_t val)
{
	msg m;
	size_t n;

	if (x->out_n == 0u) {
		return;
	}
	m = x->out[0];
	n = m.len;
	if (m.len > 0u) {
		/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): a message body, counted bytes */
		memcpy(g_scratch, x->bytes + m.off, m.len);
	}
	x->out_n--;
	memmove(x->out, x->out + 1, x->out_n * sizeof x->out[0]);
	if (x->out_n == 0u) {
		x->used = 0u;
	}
	if (how == 1u && n > 0u) {
		g_scratch[pos % n] = (uint8_t)(g_scratch[pos % n] ^ (val | 1u));
	} else if (how == 2u) {
		n = pos % (n + 1u);
	} else if (how == 3u) {
		return;
	}
	(void)recv_on(&g_side[x->id ^ 1u], m.place, m.type.v, kpnp_span_of(g_scratch, n));
}

static void pump(void)
{
	size_t k;

	for (k = 0u; k < PUMP_MAX && (g_side[0].out_n > 0u || g_side[1].out_n > 0u); k++) {
		deliver(&g_side[k & 1u], 0u, 0u, 0u);
	}
}

static void op_deliver(fz_cursor *cur, uint8_t op)
{
	uint8_t pos = 0u;
	uint8_t val = 0u;
	uint32_t how = (uint32_t)(op >> 5) & 3u;

	if (how == 1u || how == 2u) {
		(void)(fz_cur_u8(cur, &pos) && fz_cur_u8(cur, &val));
	}
	deliver(&g_side[(op >> 4) & 1u], how, pos, val);
}

/* A message of fuzzed place, type and body to either side. */
static void op_inject(fz_cursor *cur, uint8_t op)
{
	uint8_t p = 0u;
	uint8_t t = 0u;
	uint8_t n = 0u;
	size_t len;

	if (!fz_cur_u8(cur, &p) || !fz_cur_u8(cur, &t) || !fz_cur_u8(cur, &n)) {
		return;
	}
	len = n <= cur->n - cur->at ? n : cur->n - cur->at;
	(void)recv_on(&g_side[(op >> 4) & 1u], (kpnp_reg_place)g_places[p % COUNT_OF(g_places)],
		t < 0x80u ? g_types[t % COUNT_OF(g_types)] : (uint64_t)t * 3u, kpnp_span_of(cur->p + cur->at, len));
	cur->at += len;
}

static size_t put_text(uint8_t *o, const char *s)
{
	size_t n = strlen(s);
	size_t k = fz_put_varint(o, n);

	/* NOLINTNEXTLINE(bugprone-not-null-terminated-result): a run: its length is written before it */
	memcpy(o + k, s, n);
	return k + n;
}

/* 7.1: a LEVEL body of serial, tick, player and game, the rest fixed. */
static size_t level_body(uint8_t *o, uint64_t serial, uint64_t tick, uint64_t player, const char *game)
{
	size_t n = fz_put_varint(o, serial);

	n += fz_put_varint(o + n, 2u);
	n += fz_put_varint(o + n, tick);
	n += fz_put_varint(o + n, player);
	n += put_text(o + n, game);
	n += put_text(o + n, "m1");
	n += put_text(o + n, "Level");
	n += put_text(o + n, "kp.pmove");
	n += fz_put_varint(o + n, 0u);
	return n;
}

/* A message built as the RFC writes it: a serial, a LEVEL, a copy of a HELLO already sent, a COMMAND. */
static void op_built(fz_cursor *cur, uint8_t op)
{
	uint8_t k = 0u;
	uint8_t v = 0u;
	uint8_t b[128];
	size_t n;
	uint32_t to = (op >> 4) & 1u;
	static const uint64_t serial_types[] = {KPNP_MSG_READY, KPNP_MSG_ENTER, KPNP_MSG_LEVEL};

	if (!fz_cur_u8(cur, &k) || !fz_cur_u8(cur, &v)) {
		return;
	}
	switch (k & 3u) {
	case 0u:
		n = fz_put_varint(b, v);
		(void)recv_on(&g_side[to], KPNP_PLACE_S0, serial_types[(k >> 2) % COUNT_OF(serial_types)],
			kpnp_span_of(b, n));
		break;
	case 1u:
		n = level_body(b, v & 0x0Fu, (k & 0x10u) != 0u ? 999u : KPNP_TEST_PAIR_TICK, (uint64_t)(v >> 4) * 300u,
			(k & 0x20u) != 0u ? "other" : "main");
		(void)recv_on(&g_side[to], KPNP_PLACE_S0, KPNP_MSG_LEVEL, kpnp_span_of(b, n));
		break;
	case 2u:
		(void)recv_on(&g_side[to], KPNP_PLACE_S0, KPNP_MSG_HELLO, kpnp_span_of(g_hello[to ^ 1u],
			g_hello_n[to ^ 1u]));
		break;
	default:
		n = fz_put_varint(b, v);
		b[n++] = (uint8_t)'x';
		(void)recv_on(&g_side[to], KPNP_PLACE_S0, (k & 4u) != 0u ? KPNP_MSG_USERINFO : KPNP_MSG_COMMAND,
			kpnp_span_of(b, n));
		break;
	}
}

/* What send_level's result r says, after the drain: need (when given) and room as the call had them. */
static void level_result(side *x, kpnp_result r, const uint64_t *need, uint64_t room, bool fickle)
{
	if (r == KPNP_E_BUFFER && need != NULL) {
		CHECK(*need > room);
	}
	if (r != KPNP_OK) {
		/* a refusal changes nothing; KPNP_E_CLOSED sends nothing and the session is dead */
		CHECK(x->acts == 0u && x->evs == 0u);
		x->dead = x->dead || r == KPNP_E_CLOSED;
		return;
	}
	/* the batch: LEVEL first, then at least READY, unless it died on the way; need is what it queued */
	CHECK(x->acts >= 1u && x->first_type == KPNP_MSG_LEVEL);
	CHECK(x->dead || x->acts >= 2u);
	/* a set that changed after the dry run read it is sent as the batch reads it, so need may differ */
	CHECK(x->dead || need == NULL || *need <= room);
	CHECK(x->dead || need == NULL || fickle || *need == x->framed);
}

/* The results send_level gives. */
static bool level_known(kpnp_result r)
{
	return r == KPNP_OK || r == KPNP_E_INVALID || r == KPNP_E_STATE || r == KPNP_E_LIMIT || r == KPNP_E_BUFFER ||
	       r == KPNP_E_NOMEM || r == KPNP_E_CLOSED;
}

/* Whether prebuilt level i breaks a rule of its own, or one of the client's limits, or does not follow what x sent
   last. */
static bool level_refused(const side *x, size_t i)
{
	/* the client's limits as its own HELLO stated them, when the server read that HELLO unchanged */
	bool limits = x->peer_hello_own;
	const kpnp_test_pair_level *l = &g_levels[i];
	const char *game = i == 6u ? "other" : "main";
	size_t game_n = strlen(game);
	bool game_changed = x->game_n != 0u && (x->game_n != game_n || memcmp(x->game, game, game_n) != 0);
	bool bad_classes = i == 7u || i == 8u || i == 9u;

	return bad_classes || (limits && (l->set.class_count > g_max_classes || l->level.player.v >= g_max_entities)) ||
	       l->level.serial.v != x->level_serial + 1u || game_changed;
}

/* Whether send_level must refuse the set of level index a and variant b (level_set) on server x, whatever else
   holds: no class of kind 4, two of them, a class number twice (7.2, REQ-CLASS-017), more classes than the
   client's max_classes or a player at or above its max_entities (7.6; when the server read the client's HELLO
   unchanged), a serial that is not the next or another game directory (REQ-LEVEL-007, REQ-LEVEL-004), a set of
   another size, a NULL level or class_at, or a class_at that fails. *invalid: the refusal is KPNP_E_INVALID
   whatever the state, once the HELLO exchange is done. */
static bool must_refuse(const side *x, uint8_t a, uint8_t b, bool *invalid)
{
	size_t i = (size_t)(a % N_LEVELS);
	bool variant = b >= 0x80u;
	uint32_t shape = variant ? (uint32_t)(b >> 5) & 3u : 0u;
	bool fails = variant && (b & 3u) == 1u && (size_t)((b >> 2) & 7u) < g_levels[i].set.class_count;

	*invalid = shape == 2u || shape == 3u;
	return *invalid || fails || (shape == 1u && x->peer_hello_own) || level_refused(x, i);
}

static void op_level(fz_cursor *cur, uint8_t op)
{
	uint8_t a = 0u;
	uint8_t b = 0u;
	uint8_t c = 0u;
	side *x = &g_side[(op & 0xC0u) == 0xC0u ? CLIENT : SERVER];
	bool was = x->dead;
	uint64_t need = 0u;
	uint64_t *want = (op & 0x20u) != 0u ? NULL : &need;
	uint64_t room;
	bool invalid = false;
	bool refuse;
	kpnp_result r;

	if (!fz_cur_u8(cur, &a) || !fz_cur_u8(cur, &b) || !fz_cur_u8(cur, &c)) {
		return;
	}
	room = g_rooms[c % COUNT_OF(g_rooms)];
	refuse = must_refuse(x, a, b, &invalid);
	r = kpnp_session_send_level(x->s, level_set(a, b), room, g_now, want);
	CHECK(!refuse || r != KPNP_OK);
	CHECK(!invalid || was || x->id != SERVER || !x->connected || r == KPNP_E_INVALID);
	CHECK(level_known(r));
	after_call(x, was, r, CALL_LEVEL);
	if (!was) {
		level_result(x, r, want, room, b >= 0x80u && g_var.changed);
	}
}

/* One of the calls that take a value: ENTER, COMMAND, USERINFO (client), note_applied (server), on the side the
   operation names, which may be the wrong one. */
static void op_send(fz_cursor *cur, uint8_t op)
{
	uint8_t v = 0u;
	uint8_t n = 0u;
	side *x = &g_side[(op >> 4) & 1u];
	bool was = x->dead;
	kpnp_span text;
	kpnp_result r;

	if (!fz_cur_u8(cur, &v) || !fz_cur_u8(cur, &n)) {
		return;
	}
	n = (uint8_t)(n <= cur->n - cur->at ? n : cur->n - cur->at);
	text = kpnp_span_of(cur->p + cur->at, n);
	cur->at += n;
	switch ((op >> 5) & 3u) {
	case 0u:
		r = kpnp_session_send_enter(x->s, kpnp_level_serial_of(v), g_now);
		CHECK(r != KPNP_OK || (x->id == CLIENT && marked(x->ready, v)));
		break;
	case 1u:
		r = kpnp_session_send_command(x->s, kpnp_cmd_num_of(v), text, g_now);
		break;
	case 2u:
		r = kpnp_session_send_userinfo(x->s, text, g_now);
		break;
	default:
		r = kpnp_session_note_applied(x->s, kpnp_cmd_num_of(v), g_now);
		break;
	}
	/* ENTER, COMMAND and USERINFO are a client's, note_applied a server's */
	CHECK(r != KPNP_OK || x->id == (((op >> 5) & 3u) == 3u ? SERVER : CLIENT));
	after_call(x, was, r, CALL_OTHER);
}

static void op_param(fz_cursor *cur, uint8_t op)
{
	uint8_t a = 0u;
	side *x = &g_side[(op >> 4) & 1u];
	bool was = x->dead;
	kpnp_param_update u;
	kpnp_result r;

	if (!fz_cur_u8(cur, &a)) {
		return;
	}
	memset(&u, 0, sizeof u);
	u.has_rate = (a & 1u) != 0u;
	u.has_snap_interval = (a & 2u) != 0u;
	u.rate = kpnp_rate_of(g_rates[(a >> 2) & 7u]);
	u.snap_interval = kpnp_dur_of(g_snaps[(a >> 5) & 7u]);
	r = kpnp_session_send_param(x->s, (op & 0x20u) != 0u ? NULL : &u, g_now);
	after_call(x, was, r, CALL_OTHER);
}

static void op_tick(fz_cursor *cur, uint8_t op)
{
	side *x = &g_side[(op >> 4) & 1u];
	bool was = x->dead;
	kpnp_time_us w = kpnp_session_wake(x->s);
	kpnp_result r;

	(void)cur;
	if ((op & 0x20u) != 0u && w.v != UINT64_MAX && w.v > g_now.v && w.v - g_now.v <= UINT64_C(60000000)) {
		g_now = w; /* to the end of the first wait */
	}
	r = kpnp_session_tick(x->s, g_now);
	after_call(x, was, r, CALL_OTHER);
	if (!x->dead) {
		CHECK(kpnp_session_wake(x->s).v > g_now.v);
	}
}

static void op_time(fz_cursor *cur, uint8_t op)
{
	(void)cur;
	g_now = kpnp_time_of(g_now.v + g_dts[op >> 4]);
}

static void set_binds(side *x, uint32_t how)
{
	bool was = x->dead;
	kpnp_result r;

	if (how == 0u) {
		r = kpnp_session_set_binds(x->s, g_binds, 2u);
	} else if (how == 1u) {
		r = kpnp_session_set_binds(x->s, NULL, 0u);
	} else if (how == 2u) {
		r = kpnp_session_set_binds(x->s, NULL, 1u); /* a NULL list of n > 0 */
		CHECK(r != KPNP_OK);
	} else {
		g_binds[1].kind = KPNP_KIND_PLAYER; /* two bindings of one kind and name */
		g_binds[1].class_name = g_binds[0].class_name;
		g_binds[1].any_name = false;
		r = kpnp_session_set_binds(x->s, g_binds, 2u);
		g_binds[1].kind = KPNP_KIND_INPUT;
		g_binds[1].any_name = true;
		CHECK(r != KPNP_OK);
	}
	CHECK(r == KPNP_OK || r == KPNP_E_INVALID || r == KPNP_E_STATE || r == KPNP_E_CLOSED);
	CHECK(r != KPNP_OK || x->id == CLIENT);
	after_call(x, was, r, CALL_OTHER);
}

static void op_binds(fz_cursor *cur, uint8_t op)
{
	(void)cur;
	set_binds(&g_side[(op >> 4) & 1u], (uint32_t)(op >> 5) & 3u);
}

static void op_pump(fz_cursor *cur, uint8_t op)
{
	(void)cur;
	(void)op;
	pump();
}

static void start(side *x)
{
	kpnp_result r = kpnp_session_start(x->s, g_now);

	if (x->started) {
		CHECK(r == KPNP_E_STATE || r == KPNP_E_CLOSED);
		drain(x);
		CHECK(x->acts == 0u && x->evs == 0u);
		return;
	}
	CHECK(r == KPNP_OK);
	x->started = true;
	after_call(x, false, r, CALL_OTHER);
}

/* The const queries, and the start of a side. */
static void op_query(fz_cursor *cur, uint8_t op)
{
	uint8_t a = 0u;
	side *x = &g_side[(op >> 4) & 1u];
	kpnp_session_field_info info;
	kpnp_close_reason why;

	if ((op & 0x20u) != 0u) {
		start(x);
		return;
	}
	if (!fz_cur_u8(cur, &a)) {
		return;
	}
	memset(&info, 0, sizeof info);
	(void)kpnp_session_class_field(x->s, kpnp_class_id_of(a & 0x0Fu), (size_t)(a >> 4), &info);
	why = kpnp_close_reason_of(a);
	(void)kpnp_session_close_reason_allowed(x->s, why);
	why = kpnp_session_map_peer_close(x->s, why);
	CHECK(x->id == CLIENT || why.v == a); /* 5.6: a server reports the reason as it came */
	CHECK(kpnp_session_params(x->s) != NULL && kpnp_session_signon(x->s) != NULL);
}

/* A call with a now earlier than the latest any call took (the session's creation's): KPNP_E_INVALID, dead or
   not (kpnp_session.h), and nothing queued. */
static void op_past(fz_cursor *cur, uint8_t op)
{
	side *x = &g_side[(op >> 4) & 1u];
	kpnp_time_us past = kpnp_time_of(T0 - 1u);
	kpnp_param_update u;
	kpnp_result r;

	(void)cur;
	memset(&u, 0, sizeof u);
	u.has_rate = true;
	u.rate = kpnp_rate_of(25000u);
	switch ((op >> 5) & 3u) {
	case 0u:
		r = kpnp_session_tick(x->s, past);
		break;
	case 1u:
		r = kpnp_session_send_param(x->s, &u, past);
		break;
	case 2u:
		r = kpnp_session_recv(x->s, KPNP_PLACE_S0, kpnp_msg_type_of(KPNP_MSG_PARAM), kpnp_span_of(NULL, 0u), past);
		break;
	default:
		r = kpnp_session_send_enter(x->s, kpnp_level_serial_of(1u), past);
		break;
	}
	/* before the start every call is KPNP_E_STATE, and the header does not order that against the time */
	CHECK(r == KPNP_E_INVALID || (!x->started && r == KPNP_E_STATE));
	drain(x);
	CHECK(x->acts == 0u && x->evs == 0u);
}

/* The draining rule: a call that queues (a client's PARAM, a server's level) and then, before its actions are
   taken (bit 5, on a server: after the first of them, so within a batch), tick and recv: KPNP_E_STATE, and the
   drain gives what the first call queued and no more. */
static void op_undrained(fz_cursor *cur, uint8_t op)
{
	side *x = &g_side[(op >> 4) & 1u];
	bool was = x->dead;
	kpnp_session_action a;
	kpnp_param_update u;
	size_t taken = 0u;
	kpnp_result r;

	(void)cur;
	memset(&u, 0, sizeof u);
	u.has_rate = true;
	u.rate = kpnp_rate_of(30000u);
	r = x->id == CLIENT ? kpnp_session_send_param(x->s, &u, g_now)
		: kpnp_session_send_level(x->s, &g_levels[x->level_serial < 6u ? x->level_serial : 0u].set, UINT64_MAX,
			g_now, NULL);
	if (r != KPNP_OK) {
		after_call(x, was, r, x->id == CLIENT ? CALL_OTHER : CALL_LEVEL);
		return;
	}
	if (x->id == SERVER && (op & 0x20u) != 0u && kpnp_session_next_action(x->s, &a) == KPNP_OK) {
		check_action(x, &a);
		taken = 1u;
	}
	CHECK(kpnp_session_tick(x->s, g_now) == KPNP_E_STATE);
	CHECK(kpnp_session_recv(x->s, KPNP_PLACE_S0, kpnp_msg_type_of(KPNP_MSG_PARAM), kpnp_span_of(NULL, 0u), g_now) ==
		KPNP_E_STATE);
	drain(x);
	/* the client's PARAM alone; the server's batch: its LEVEL, two classes and READY */
	CHECK(x->dead || taken + x->acts == (x->id == CLIENT ? 1u : 4u));
}

/* 4.7: one message of the extension's block sent by either side, at an offset of 0 to 39 (a few beyond the block),
   in a place of the table, with a body of the bytes that follow. */
static void op_ext(fz_cursor *cur, uint8_t op)
{
	side *x = &g_side[(op >> 4) & 1u];
	bool was = x->dead;
	uint8_t a = 0u;
	uint8_t b = 0u;
	size_t len;
	uint32_t place;
	kpnp_msg_type t;
	bool expect;
	kpnp_result r;

	if (!fz_cur_u8(cur, &a) || !fz_cur_u8(cur, &b)) {
		return;
	}
	len = (size_t)(b >> 4) <= cur->n - cur->at ? (size_t)(b >> 4) : cur->n - cur->at;
	place = g_places[b % COUNT_OF(g_places)];
	t = kpnp_msg_type_of(KPNP_EXT_BASE_MIN + (uint64_t)(a % 40u));
	expect = !was && x->started && kpnp_params_ext_owns(kpnp_session_params(x->s), t.v) &&
	         (place == KPNP_PLACE_D || place == KPNP_PLACE_S0 || (place == KPNP_PLACE_S1 && x->id == SERVER));
	/* NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange): a place the call must refuse is one of the table */
	r = kpnp_session_ext_send(x->s, t, (kpnp_reg_place)place, kpnp_span_of(cur->p + cur->at, len), g_now);
	cur->at += len;
	CHECK((r == KPNP_OK) == expect);
	after_call(x, was, r, CALL_OTHER);
	if (r == KPNP_OK) {
		CHECK(x->acts == 1u && x->first_type == t.v);
	}
}

/* Operation 15: an extension's message when the run lists one, else a fuzzed message as operation 2. */
static void op_ext_or_inject(fz_cursor *cur, uint8_t op)
{
	if (g_ext_on) {
		op_ext(cur, op);
	} else {
		op_inject(cur, op);
	}
}

typedef void (*op_fn)(fz_cursor *cur, uint8_t op);

static const op_fn g_ops[16] = {
	op_deliver, op_past, op_inject, op_built, op_level, op_level, op_send, op_send,
	op_param, op_tick, op_time, op_binds, op_pump, op_undrained, op_query, op_ext_or_inject,
};

/* ---- one run ---- */

static void init_binds(void)
{
	memset(g_binds, 0, sizeof g_binds);
	g_binds[0].kind = KPNP_KIND_PLAYER;
	CHECK(kpnp_name_from_cstr("kp.player", &g_binds[0].class_name) == KPNP_OK);
	g_binds[0].elems = g_no_elems;
	g_binds[0].row_size = 4u;
	g_binds[1].kind = KPNP_KIND_INPUT;
	g_binds[1].any_name = true;
	g_binds[1].elems = g_no_elems;
	g_binds[1].row_size = 4u;
}

/* Both sides list EXT_NAME_TEXT with a block; the server's HELLO then gives it base 64. */
static void ext_config(kpnp_params_config *c, kpnp_params_config *s)
{
	memset(g_ext, 0, sizeof g_ext);
	CHECK(kpnp_ext_name_parse(kpnp_span_of(EXT_NAME_TEXT, sizeof EXT_NAME_TEXT - 1u), &g_ext[0].name) == KPNP_OK);
	g_ext[0].needs_block = true;
	c->ext = g_ext;
	c->ext_count = 1u;
	s->ext = g_ext;
	s->ext_count = 1u;
}

static void init_run(uint8_t cfg)
{
	static const uint32_t classes[] = {256u, 2u, 3u, 8u};
	kpnp_params_config c = kpnp_test_pair_config(KPNP_FROM_CLIENT);
	kpnp_params_config s = kpnp_test_pair_config(KPNP_FROM_SERVER);

	if (!g_levels_built) {
		build_levels();
	}
	g_now = kpnp_time_of(T0);
	g_hello_n[0] = 0u;
	g_hello_n[1] = 0u;
	init_binds();
	c.own.max_classes = classes[cfg & 3u];
	c.own.max_entities = (cfg & 4u) != 0u ? 4u : c.own.max_entities;
	g_ext_on = (cfg & 0x40u) != 0u;
	if (g_ext_on) {
		ext_config(&c, &s);
	}
	g_max_classes = c.own.max_classes;
	g_max_entities = c.own.max_entities;
	c.own.max_message = (cfg & 0x10u) != 0u ? 4096u : c.own.max_message;
	side_create(&g_side[CLIENT], CLIENT, &c);
	side_create(&g_side[SERVER], SERVER, &s);
	if ((cfg & 0x20u) != 0u) {
		set_binds(&g_side[CLIENT], 0u);
	}
	if ((cfg & 8u) == 0u) {
		start(&g_side[CLIENT]);
		start(&g_side[SERVER]);
	}
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	fz_cursor cur;
	uint8_t op;
	uint32_t ops = 0u;

	if (size < 1u || size > MAX_INPUT) {
		return 0;
	}
	cur.p = data;
	cur.n = size;
	cur.at = 1u;
	init_run(data[0]);
	while (ops < MAX_OPS && fz_cur_u8(&cur, &op)) {
		ops++;
		g_ops[op & 0x0Fu](&cur, op);
	}
	pump();
	return 0;
}
