/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Two sessions (conn/kpnp_session.h), a client and a server, joined in memory with no delivery between them (4.8):
   what one side sends is queued, with a copy of its body, and handed to the other side's kpnp_session_recv, one
   message at a time, each side's actions and events taken after every call as the session's draining rule asks.
   Every action that is not a send and every event is logged, an event with a copy of its text. The tests of the
   session and its fuzz target drive it. Not part of the library. */

#ifndef KPNP_TEST_SESSION_PAIR_H
#define KPNP_TEST_SESSION_PAIR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "conn/kpnp_session.h"
#include "kpnp/arena.h"
#include "kpnp/types.h"

#define KPNP_TEST_PAIR_CONN_BYTES (1u << 17)
#define KPNP_TEST_PAIR_LEVEL_BYTES (1u << 16)
#define KPNP_TEST_PAIR_OUTBOX 64u
#define KPNP_TEST_PAIR_OUTBOX_BYTES (1u << 17)
#define KPNP_TEST_PAIR_LOG 128u
#define KPNP_TEST_PAIR_TEXT 1024u

#define KPNP_TEST_PAIR_CLASSES 8u
#define KPNP_TEST_PAIR_FILES 2u
#define KPNP_TEST_PAIR_TICK UINT64_C(100000)

/* A level a server sends (kpnp_session_send_level): its LEVEL, its files and its classes, compiled into the
   level's own arena (or by the caller), its tables (the caller's), and the set over them. */
typedef struct kpnp_test_pair_level {
	kpnp_arena arena;
	uint8_t mem[1u << 15];
	const kpnp_class *classes[KPNP_TEST_PAIR_CLASSES];
	const kpnp_tabledef *tables;
	kpnp_manifest_item files[KPNP_TEST_PAIR_FILES];
	kpnp_level level;
	kpnp_decl_set set;
} kpnp_test_pair_level;

/* A message one side sent that the other has not read yet; its body is at off in the outbox's bytes. */
typedef struct kpnp_test_pair_msg {
	kpnp_reg_place place;
	kpnp_msg_type type;
	size_t off;
	size_t len;
} kpnp_test_pair_msg;

/* An event as it was taken, with its text copied (the event's own text span points at the copy). */
typedef struct kpnp_test_pair_event {
	kpnp_session_event e;
	uint8_t text[KPNP_TEST_PAIR_TEXT];
} kpnp_test_pair_event;

/* One side: its session, its arenas, what it sent that the peer has not read, and its logs. */
typedef struct kpnp_test_pair_side {
	kpnp_arena conn;
	kpnp_arena level;
	uint8_t conn_mem[KPNP_TEST_PAIR_CONN_BYTES];
	uint8_t level_mem[KPNP_TEST_PAIR_LEVEL_BYTES];
	kpnp_session *s;
	kpnp_test_pair_msg out[KPNP_TEST_PAIR_OUTBOX];
	size_t out_head;
	size_t out_n;
	uint8_t out_bytes[KPNP_TEST_PAIR_OUTBOX_BYTES];
	size_t out_used;
	kpnp_msg_type sent[KPNP_TEST_PAIR_LOG];       /* the types this side sent, in order */
	size_t sent_n;
	kpnp_session_action acts[KPNP_TEST_PAIR_LOG]; /* the actions that are not sends, body spans kept as given */
	size_t act_n;
	kpnp_test_pair_event evs[KPNP_TEST_PAIR_LOG];
	size_t ev_n;
	bool overflow;                                /* a log or the outbox was full and something was not kept */
	kpnp_result rx_result;                        /* the first kpnp_session_recv result on this side not KPNP_OK */
	kpnp_result take_result;                      /* the first next_action result not KPNP_OK or KPNP_E_STATE */
} kpnp_test_pair_side;

typedef struct kpnp_test_session_pair {
	kpnp_test_pair_side client;
	kpnp_test_pair_side server;
	kpnp_time_us now;                             /* the time every call of the pump is given */
} kpnp_test_session_pair;

/* A configuration of side: the defaults of 4.5 for its own limits, version 1 offered and chosen. */
kpnp_params_config kpnp_test_pair_config(kpnp_reg_from side);

/* Creates the two sessions (not started) over fixed arenas, at now: a connection arena of kpnp_session_need bytes
   (KPNP_E_LIMIT past KPNP_TEST_PAIR_CONN_BYTES) and a level arena of the size above; the configurations' sides
   must be client and server. The pair is large: keep it static or on the heap. */
kpnp_result kpnp_test_session_pair_create(kpnp_test_session_pair *p, const kpnp_params_config *client,
	const kpnp_params_config *server, kpnp_time_us now);

/* Creates the pair, starts both sessions and pumps: KPNP_OK when both report CONNECTED. The logs are then
   emptied. */
kpnp_result kpnp_test_session_pair_connect(kpnp_test_session_pair *p, const kpnp_params_config *client,
	const kpnp_params_config *server, kpnp_time_us now);

/* Takes every action and event the side's session has waiting: sends go to its outbox, the rest to its logs. */
void kpnp_test_session_pair_drain(kpnp_test_pair_side *x);

/* Drains both sides, then hands the oldest message either side has queued to the other (the client's first),
   draining after each, until neither has anything left. A message to a side that is dead is dropped. */
void kpnp_test_session_pair_pump(kpnp_test_session_pair *p);

/* Hands one message to x's session at the pair's time and drains x; the result of kpnp_session_recv. */
kpnp_result kpnp_test_session_pair_recv(kpnp_test_session_pair *p, kpnp_test_pair_side *x, kpnp_reg_place place,
	kpnp_msg_type type, kpnp_span body);

/* Empties both sides' logs and results (not the outboxes). */
void kpnp_test_session_pair_clear(kpnp_test_session_pair *p);

/* The number of logged events of kind on x. */
size_t kpnp_test_pair_events(const kpnp_test_pair_side *x, kpnp_session_ev_kind kind);

/* The last logged event of kind on x, or NULL. */
const kpnp_session_event *kpnp_test_pair_last_event(const kpnp_test_pair_side *x, kpnp_session_ev_kind kind);

/* The number of logged DIAG actions with diag on x. */
size_t kpnp_test_pair_diags(const kpnp_test_pair_side *x, uint32_t diag);

/* The diag of x's PROTO_ERROR action, or 0 when it has none. */
uint32_t kpnp_test_pair_proto_error(const kpnp_test_pair_side *x);

/* A level with serial, game directory game, map "m1", title "Level", movement "kp.pmove" and the tick
   KPNP_TEST_PAIR_TICK, no file and no class. */
void kpnp_test_pair_level_init(kpnp_test_pair_level *l, uint64_t serial, const char *game);

/* Adds the class d declares (compiled with no table). */
kpnp_result kpnp_test_pair_level_classdef(kpnp_test_pair_level *l, const kpnp_classdef *d);

/* Adds a class the caller compiled (with the tables it names), which outlives the level: a level of a game's
   classes, such as the classic profile's, whose server is given the same classes as its context
   (kpnp_session_set_level_ctx). */
kpnp_result kpnp_test_pair_level_compiled(kpnp_test_pair_level *l, const kpnp_class *c);

/* The level's tables: the n of t (the caller's, which outlive the level), declared before its classes. */
void kpnp_test_pair_level_tables(kpnp_test_pair_level *l, const kpnp_tabledef *t, size_t n);

/* Adds a class without fields. */
kpnp_result kpnp_test_pair_level_class(kpnp_test_pair_level *l, uint32_t id, uint64_t kind, const char *name);

/* Adds a file to the level's manifest, of size 0 and a zero hash. */
kpnp_result kpnp_test_pair_level_file(kpnp_test_pair_level *l, const char *path);

/* A level as kpnp_test_pair_level_init makes it, with a class of kind 2 ("kp.player", 1) and one of kind 4
   ("kp.input", 2), both without fields: the least READY needs (REQ-CLASS-017). */
kpnp_result kpnp_test_pair_level_min(kpnp_test_pair_level *l, uint64_t serial, const char *game);

#endif /* KPNP_TEST_SESSION_PAIR_H */
