/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Per-connection session state above delivery (4.5, 4.6, 7.1, 7.2, 9.2, 9.3, 10, 11.1). Level 3.
   It sits beside delivery and never includes conn/kpnp_delivery.h, kpnp/kpnp.h or kpnp/ports.h: the endpoint
   moves its actions into delivery and delivery's messages into kpnp_session_recv. The caller gives it two arenas:
   conn_arena (connection lifetime: the session with its rings, params, signon, the scratch for the bodies it
   writes and, on a server, the COMMAND hold queue; all taken by kpnp_session_create) and level_arena (reset on
   every LEVEL a client reads, REQ-LEVEL-006: its compiled classes and their bindings).

   Draining. After every non-const call the endpoint takes every action and every event (until KPNP_E_STATE)
   before its next call; any other non-const call while one waits returns KPNP_E_STATE and changes nothing. So
   every ring has a fixed size. On a server, kpnp_session_send_level arms a batch that kpnp_session_next_action
   writes one body at a time; it waits like an action.
   Dead. After a KPNP_SACT_PROTO_ERROR action, a server's HELLO answer it could not write (kpnp_session_recv), or a
   level whose READY the sign-on state refused (kpnp_session_send_level) or whose batch could not be written to its
   end (kpnp_session_next_action), the last two returning KPNP_E_CLOSED themselves, every call but the next_* and
   const ones returns KPNP_E_CLOSED (a now earlier than the latest is still KPNP_E_INVALID first).
   Time. A now earlier than the latest one a call took is KPNP_E_INVALID. A call that refuses takes no time.
   Spans in actions and events stay valid until the next non-const call on the session, except where a member
   says longer. */

#ifndef KPNP_SESSION_H
#define KPNP_SESSION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "codec/kpnp_bind.h"
#include "kpnp/arena.h"
#include "kpnp/codec/class.h"
#include "kpnp/codec/decl.h"
#include "kpnp/diag.h"
#include "kpnp/registry.h"
#include "kpnp/types.h"
#include "sm/kpnp_params.h"
#include "sm/kpnp_signon.h"

/* 10, REQ-INPUT-007: the most COMMAND messages a server takes from a client in one second; more are ignored with
   KPNP_DIAG_COMMAND_RATE. */
#define KPNP_SESSION_CMD_PER_SEC 32u

/* 10: the COMMAND and USERINFO messages a server holds at once. */
#define KPNP_SESSION_HOLD 16u
/* The most events one call queues (it can release every held message and one more): the room an endpoint keeps
   for the events of one call. */
#define KPNP_SESSION_EVENTS (KPNP_SESSION_HOLD + 4u)

typedef struct kpnp_session kpnp_session;

/* What the endpoint does for the session (11.1, 5.6). */
typedef enum kpnp_session_action_kind {
	KPNP_SACT_SEND_S0 = 1,       /* queue message (type, body) on stream 0 */
	KPNP_SACT_SEND_S1 = 2,       /* queue message on stream 1 */
	KPNP_SACT_SEND_DIRECT = 3,   /* queue direct message with expires */
	KPNP_SACT_PEER_HELLO = 4,    /* notify delivery of peer's limits (mtu, rate, window, max_message, ack_delay) */
	KPNP_SACT_PEER_RATE = 5,     /* notify delivery of peer's new rate (REQ-RATE-010) */
	KPNP_SACT_PROTO_ERROR = 6,   /* close delivery with reason 1 + diag + msg_type + text (REQ-TERM-001) */
	KPNP_SACT_DIAG = 7           /* record survived/count-only diag in delivery */
} kpnp_session_action_kind;

/* One action for the endpoint to carry out. A PROTO_ERROR's body is the text of its diag
   (kpnp_diag_info_of(diag)->text) and its code KPNP_E_PROTOCOL; a DIAG's code is that of its diag's info. */
typedef struct kpnp_session_action {
	kpnp_session_action_kind kind;
	kpnp_msg_type msg_type;
	bool has_msg_type;
	uint32_t diag;
	kpnp_result code;
	kpnp_span body;
	kpnp_time_us expires;
	kpnp_param_limits peer_limits;
	kpnp_rate peer_rate;
} kpnp_session_action;

/* What the session reports to the endpoint (7, 9, 10, 11.1). */
typedef enum kpnp_session_ev_kind {
	KPNP_SESEV_CONNECTED = 1,
	KPNP_SESEV_PARAM = 2,
	KPNP_SESEV_LEVEL = 3,
	KPNP_SESEV_CLASS = 4,
	KPNP_SESEV_READY = 5,
	KPNP_SESEV_ENTER = 6,
	KPNP_SESEV_COMMAND = 7,
	KPNP_SESEV_USERINFO = 8
} kpnp_session_ev_kind;

/* One event for the endpoint. */
typedef struct kpnp_session_event {
	kpnp_session_ev_kind kind;
	bool bound;                  /* CLASS: a binding holds the class */
	kpnp_level_serial serial;    /* LEVEL, READY, ENTER */
	kpnp_cmd_num after;          /* COMMAND */
	kpnp_param_update param;     /* PARAM: the peer's values as read */
	const kpnp_level *level;     /* LEVEL: its spans point into the session, valid until the next LEVEL */
	const kpnp_class *cls;       /* CLASS: in level_arena, valid until the next LEVEL */
	kpnp_span text;              /* COMMAND, USERINFO */
} kpnp_session_event;

/* 7.2: a client's binding of the classes of one kind, or of one class of it, to the host's rows. The caller owns
   it and its elements, and they outlive the session. */
typedef struct kpnp_session_class_bind {
	kpnp_class_kind kind;        /* one this document defines */
	kpnp_name class_name;        /* ignored when any_name */
	bool any_name;               /* binds every class of the kind that no binding names */
	const kpnp_bind_elem *elems;
	size_t count;
	size_t row_size;
} kpnp_session_class_bind;

/* 7.2: one field of a declared class: its declaration, and whether the class's binding holds it. */
typedef struct kpnp_session_field_info {
	kpnp_fielddef def;
	bool bound;
} kpnp_session_field_info;

/* The most bytes kpnp_session_create and every later call take from conn_arena for cfg, alignment included
   (scratch, hold queue, params, what the peer's HELLO lists at its largest); SIZE_MAX for NULL or overflow. It
   bounds them in one fixed block: with that many bytes free in a fixed conn_arena, neither create nor recv returns
   KPNP_E_NOMEM for it. An arena over chunks adds what its chunks lose, which this does not count. */
size_t kpnp_session_need(const kpnp_params_config *cfg);

/* 4.5: creates a session inside conn_arena; level state goes to level_arena. KPNP_E_INVALID for a NULL argument or
   a configuration kpnp_params_create refuses; KPNP_E_NOMEM, with conn_arena as it was, when it does not fit. */
kpnp_result kpnp_session_create(kpnp_arena *conn_arena, kpnp_arena *level_arena, const kpnp_params_config *cfg,
	kpnp_time_us now, kpnp_session **out);

/* 4.5: starts the session: a client queues its HELLO, a server waits for the client's. KPNP_E_STATE the second
   time. Every other non-const call but next_* is KPNP_E_STATE before it. */
kpnp_result kpnp_session_start(kpnp_session *s, kpnp_time_us now);

/* 6.5: one incoming message from delivery: place KPNP_PLACE_D, _S0 or _S1, and a type other than STREAM and CLOSE
   (delivery's own), else KPNP_E_INVALID. KPNP_OK when it was taken, skipped, ignored or discarded; KPNP_E_PROTOCOL
   when it broke the protocol (a PROTO_ERROR action names why); KPNP_E_NOMEM when level_arena could not hold what it
   declares, with the message not taken and the call taking no time (conn_arena: see kpnp_session_need). Every
   other result releases the held messages whose wait is over at now, a skipped type's too. A server that cannot
   write its HELLO answer to the client's HELLO keeps nothing of it but is dead, and returns that writer's result. */
kpnp_result kpnp_session_recv(kpnp_session *s, kpnp_reg_place place, kpnp_msg_type type, kpnp_span body,
	kpnp_time_us now);

/* 10: timer work at now: releases the held COMMAND and USERINFO messages whose wait is over. */
kpnp_result kpnp_session_tick(kpnp_session *s, kpnp_time_us now);

/* The time the wait of the first held message ends, or kpnp_time_never() when none is held. */
kpnp_time_us kpnp_session_wake(const kpnp_session *s);

/* Takes the next action; KPNP_E_STATE (not an error) when none is waiting. A batch body that can no longer be
   written (its set changed) ends the batch with KPNP_E_CLOSED, and the session is dead: the level is READY on this
   side, and the peer can no longer have all of it. */
kpnp_result kpnp_session_next_action(kpnp_session *s, kpnp_session_action *out);

/* Takes the next event; KPNP_E_STATE (not an error) when none is waiting. */
kpnp_result kpnp_session_next_event(kpnp_session *s, kpnp_session_event *out);

/* 7.1, 7.2, 11.1, 12.1: server: sends a level: the set's LEVEL, MANIFEST, TABLEDEF, CLASSDEF, TABLESET and BASELINE
   bodies in kpnp_decl_write_next's order and then READY, as a batch. The set and its storage must not change until
   the batch ends. The set is first written to its end without being sent, at the peer's "max_message" and
   "max_manifest": over them, or a "player" at or above the peer's "max_entities", or more classes than its
   "max_classes", is KPNP_E_LIMIT (the level needs more than the client's limits). A body over the session's
   scratch (KPNP_SESSION_BODY_SERVER bytes) that the peer's "max_message", being larger, would take is
   KPNP_E_NOMEM (the session's own capacity); one over both is KPNP_E_LIMIT.
   A class number or name twice, two classes of kind 4, a serial that is not the next one and a changed game
   directory (REQ-LEVEL-004) are KPNP_E_INVALID; no class of kind 4 or none of kind 2 is KPNP_E_STATE
   (REQ-CLASS-017). KPNP_E_STATE before the HELLO exchange is done, KPNP_E_INVALID from a client or for a set of
   another size. need, which may be NULL, is set once the set is written to its end, to the bytes of every body
   of the batch, READY included, each framed as 6.2 frames it (type, length, body): what queueing the batch on
   stream 0 takes. After the refusals above, a need above room is KPNP_E_BUFFER. The batch then writes the bytes
   counted. Nothing changes on a refusal. KPNP_E_CLOSED: the set changed while the call read it, so that the
   sign-on state refused READY once the LEVEL was taken; the session is dead and nothing is sent, but the sign-on
   counters (kpnp_session_fill_stats: levels, level) have moved on to the new level. */
kpnp_result kpnp_session_send_level(kpnp_session *s, const kpnp_decl_set *set, uint64_t room, kpnp_time_us now,
	uint64_t *need);

/* 11.1: client: sends ENTER for serial once READY of that level has been read (REQ-SIGNON-003), else
   KPNP_E_STATE; KPNP_E_INVALID from a server. */
kpnp_result kpnp_session_send_enter(kpnp_session *s, kpnp_level_serial serial, kpnp_time_us now);

/* 4.6: sends a PARAM change, after this side's HELLO (KPNP_E_STATE before); kpnp_params_write_param's refusals. */
kpnp_result kpnp_session_send_param(kpnp_session *s, const kpnp_param_update *p, kpnp_time_us now);

/* 10: client: sends a COMMAND after command number after, once its HELLO is sent (KPNP_E_STATE before). A protocol
   32 sign-on or download command (REQ-INPUT-016) and a text the COMMAND writer refuses are KPNP_E_INVALID, and so
   is a call from a server. */
kpnp_result kpnp_session_send_command(kpnp_session *s, kpnp_cmd_num after, kpnp_span text, kpnp_time_us now);

/* 10: client: sends USERINFO, once its HELLO is sent; a text the writer refuses, or a server, is KPNP_E_INVALID. */
kpnp_result kpnp_session_send_userinfo(kpnp_session *s, kpnp_span text, kpnp_time_us now);

/* 10: server: the newest command applied is now applied (a lower one than before changes nothing), so the held
   messages waiting for it are released. KPNP_E_INVALID from a client. */
kpnp_result kpnp_session_note_applied(kpnp_session *s, kpnp_cmd_num applied, kpnp_time_us now);

/* 7.2: client: the bindings each CLASSDEF is judged against: the one naming its kind and name, else the one of its
   kind with any_name. Legal from creation (before start too) until the first LEVEL is read, then KPNP_E_STATE.
   A class that a binding fails to compile for, for any reason but KPNP_E_NOMEM, stays unbound with
   KPNP_DIAG_CANNOT_HOLD_CLASS and the compiler's result as its code. KPNP_E_INVALID: a server, a NULL list of
   n > 0, a binding of a kind 7.2 does not define, of more than KPNP_CLASS_MAX_FIELDS elements or of a count with
   no elements, and two bindings of one kind and name, or of one kind with any_name
   (kpnp_session_bind_same_target). */
kpnp_result kpnp_session_set_binds(kpnp_session *s, const kpnp_session_class_bind *binds, size_t n);

/* 7.2: whether two bindings have one target: one kind and class name, or one kind with any_name (the class name
   is then not read). Neither is NULL. */
bool kpnp_session_bind_same_target(const kpnp_session_class_bind *a, const kpnp_session_class_bind *b);

/* 7.2: client: field index of class cls of the current level, as its CLASSDEF declared it. KPNP_EMPTY at or beyond
   its field count; KPNP_E_STATE for a class the current level has not declared (always on a server). */
kpnp_result kpnp_session_class_field(const kpnp_session *s, kpnp_class_id cls, size_t index,
	kpnp_session_field_info *out);

/* 5.6: whether this side may close with reason r: one 5.6 defines, or one of the block of an active extension. */
bool kpnp_session_close_reason_allowed(const kpnp_session *s, kpnp_close_reason r);

/* 5.6, REQ-CLOSE-009: the reason the caller reports for the peer's r: a client reads one it does not know as 1; a
   server reports r. */
kpnp_close_reason kpnp_session_map_peer_close(const kpnp_session *s, kpnp_close_reason r);

/* 13: sets the session's counters in st (levels, level); the other members are left as they are. */
void kpnp_session_fill_stats(const kpnp_session *s, kpnp_conn_stats *st);

/* The session's parameter state (the peer's limits once its HELLO is read). */
const kpnp_params *kpnp_session_params(const kpnp_session *s);

/* The session's sign-on state. */
const kpnp_signon *kpnp_session_signon(const kpnp_session *s);

#endif /* KPNP_SESSION_H */
