/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Private struct layout for conn/kpnp_session.h, and what its four source files share: kpnp_session.c (create,
   start, the rings, the tick, sends of PARAM and ENTER, close reasons, accessors), kpnp_session_rx.c (the receive
   dispatch, HELLO, PARAM, READY, ENTER and the level-prefixed messages), kpnp_session_level.c (a client's LEVEL,
   CLASSDEF and MANIFEST, a server's level batch, bindings) and kpnp_session_hold.c (COMMAND and USERINFO, and the
   wake time of the messages a server holds). */

#ifndef KPNP_SESSION_IMPL_H
#define KPNP_SESSION_IMPL_H

#include "conn/kpnp_session.h"

#define KPNP_SESSION_ACTIONS 8u
#define KPNP_SESSION_HOLD_SLOTS (KPNP_SESSION_HOLD + 1u) /* the slot a release frees is reused only by a later call */
#define KPNP_SESSION_HOLD_TEXT 1024u                 /* > KPNP_COMMAND_TEXT_MAX and KPNP_USERINFO_MAX */
#define KPNP_SESSION_BODY_CLIENT KPNP_HELLO_BODY_MAX
#define KPNP_SESSION_BODY_SERVER 32768u              /* >= the largest CLASSDEF (255 x 104 + 102 = 26622) */
#define KPNP_SESSION_MAP_BYTES (KPNP_MAP_MAX + 1u)
#define KPNP_SESSION_TITLE_BYTES (KPNP_TITLE_MAX + 1u)
#define KPNP_SESSION_MOVE_ID_BYTES (KPNP_MOVE_ID_MAX + 1u)

_Static_assert(KPNP_SESSION_HOLD_TEXT >= KPNP_COMMAND_TEXT_MAX && KPNP_SESSION_HOLD_TEXT >= KPNP_USERINFO_MAX,
	"a hold slot takes the longest COMMAND and USERINFO text");

/* 7.2: what tells the classes of one level apart: number, kind (KPNP_KIND_NONE for one this document does not
   define, 7.2: a CLASSDEF may carry any kind) and name. */
typedef struct kpnp_session_class_key {
	kpnp_class_id id;
	kpnp_class_kind kind;
	kpnp_name name;
} kpnp_session_class_key;

/* A class a client read for the current level, in level_arena, in declaration order. */
typedef struct kpnp_session_class {
	struct kpnp_session_class *next;
	const kpnp_class *cls;
	const kpnp_binding *binding; /* NULL when no binding holds the class */
	kpnp_session_class_key key;
} kpnp_session_class;

/* A COMMAND or USERINFO a server holds until it may act on it (10). */
typedef struct kpnp_session_hold {
	kpnp_session_ev_kind kind;
	kpnp_cmd_num after;
	kpnp_time_us arrival;
	size_t len;
	uint8_t text[KPNP_SESSION_HOLD_TEXT];
} kpnp_session_hold;

/* A server's level being sent: the caller's set with the peer's limits, and where the writer is in it. */
typedef struct kpnp_session_batch {
	bool on;
	bool ready_left;
	kpnp_decl_set set;
	kpnp_decl_cursor cur;
} kpnp_session_batch;

struct kpnp_session {
	kpnp_arena *conn_arena;
	kpnp_arena *level_arena;
	kpnp_params *params;
	kpnp_signon *signon;
	kpnp_reg_from side;
	kpnp_param_limits own;
	kpnp_time_us opened;
	kpnp_time_us now;
	bool started;
	bool dead;
	uint8_t *scratch;                 /* the body of the latest SEND action */
	size_t scratch_cap;
	kpnp_session_action act[KPNP_SESSION_ACTIONS];
	uint32_t act_head;
	uint32_t act_n;
	kpnp_session_event ev[KPNP_SESSION_EVENTS];
	uint32_t ev_head;
	uint32_t ev_n;
	kpnp_session_action act_lost;     /* where an action goes when its ring is full; never read */
	kpnp_session_event ev_lost;       /* the same for an event */
	kpnp_session_batch batch;
	kpnp_level level;                 /* the client's current level; its spans point at the three arrays below */
	uint8_t map[KPNP_SESSION_MAP_BYTES];
	uint8_t title[KPNP_SESSION_TITLE_BYTES];
	uint8_t move_id[KPNP_SESSION_MOVE_ID_BYTES];
	const kpnp_session_class_bind *binds;
	size_t bind_n;
	kpnp_session_class *first;        /* level_arena */
	kpnp_session_class *last;
	size_t class_n;
	uint64_t manifest_total;          /* MANIFEST bytes of the current level (REQ-MANIFEST-008) */
	kpnp_session_hold *hold;          /* server only: KPNP_SESSION_HOLD_SLOTS slots in conn_arena */
	uint32_t hold_head;
	uint32_t hold_n;
	kpnp_cmd_num applied;
	kpnp_time_us rate_at[KPNP_SESSION_CMD_PER_SEC]; /* the latest COMMAND admissions, oldest at rate_head */
	uint32_t rate_head;
	uint32_t rate_n;
};

/* ---- kpnp_session.c ---- */

/* Whether an action, an event or a batch waits to be taken (see Draining). */
bool kpnp_session_waiting(const kpnp_session *s);

/* The common gate of a non-const call that takes a time: KPNP_E_INVALID for a NULL session or an earlier now,
   KPNP_E_CLOSED when dead, KPNP_E_STATE before start or while something waits. It changes nothing: the call sets
   the session's now once it has passed its own refusals. */
kpnp_result kpnp_session_gate(const kpnp_session *s, kpnp_time_us now);

/* Queues an action of kind with the type t (has_msg_type true). The ring always has room (see Draining); were it
   full, the action would be lost and the session dead, nothing queued overwritten. */
kpnp_session_action *kpnp_session_act(kpnp_session *s, kpnp_session_action_kind kind, kpnp_msg_type t);

/* Queues an event of kind, as kpnp_session_act queues an action. */
kpnp_session_event *kpnp_session_event_push(kpnp_session *s, kpnp_session_ev_kind kind);

/* REQ-TERM-001: the message of type t broke the protocol (diag): a PROTO_ERROR action, the session dead. */
kpnp_result kpnp_session_fail(kpnp_session *s, uint32_t diag, kpnp_msg_type t);

/* A fault the session survives or only counts (diag), found in a message of type t: a DIAG action, whose code is
   that of the diag's info. */
kpnp_session_action *kpnp_session_note(kpnp_session *s, uint32_t diag, kpnp_msg_type t);

/* Queues a SEND_S0 of type t whose len-byte body is in the scratch. */
void kpnp_session_send_scratch(kpnp_session *s, kpnp_msg_type t, size_t len);

/* The scratch as an output span. */
kpnp_mspan kpnp_session_scratch(const kpnp_session *s);

/* ---- kpnp_session_rx.c: one handler for each type that is read ---- */

typedef kpnp_result (*kpnp_session_rx_fn)(kpnp_session *s, kpnp_msg_type t, kpnp_span body);

/* ---- kpnp_session_level.c ---- */

kpnp_result kpnp_session_rx_level(kpnp_session *s, kpnp_msg_type t, kpnp_span body);
kpnp_result kpnp_session_rx_classdef(kpnp_session *s, kpnp_msg_type t, kpnp_span body);
kpnp_result kpnp_session_rx_manifest(kpnp_session *s, kpnp_msg_type t, kpnp_span body);

/* The next body of a server's level batch as an action in *out: KPNP_OK, or KPNP_E_STATE when no batch is on. A
   body the writer refuses ends the batch and leaves the session dead: KPNP_E_CLOSED. */
kpnp_result kpnp_session_batch_next(kpnp_session *s, kpnp_session_action *out);

/* ---- kpnp_session_hold.c ---- */

/* A server's hold queue, taken from conn_arena. */
kpnp_result kpnp_session_hold_create(kpnp_session *s);

kpnp_result kpnp_session_rx_command(kpnp_session *s, kpnp_msg_type t, kpnp_span body);
kpnp_result kpnp_session_rx_userinfo(kpnp_session *s, kpnp_msg_type t, kpnp_span body);

/* 10, REQ-INPUT-008: releases, in order, the held messages whose wait is over at the session's now. */
void kpnp_session_hold_release(kpnp_session *s);

#endif /* KPNP_SESSION_IMPL_H */
