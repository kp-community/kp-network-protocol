/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The server endpoint's private struct and what its files share: kpnp_server.c (create, destroy, the calls of the
   later stages), kpnp_server_args.c (the argument checks), kpnp_server_front.c (connect requests, pending
   connections, identifiers and the quarantine), kpnp_server_demux.c (the tests of 5.2 and a pending connection's
   first datagram), kpnp_server_conn.c (a connection's drive over the shared pump of kpnp_endpump.h, its end,
   poll, close and param), kpnp_server_events.c (the event ring, next_event, wake and the slots) and
   kpnp_server_level.c (the level, its classes, and a level sent to a connection).

   Memory. One block from the allocator at create holds the struct, the slots, the quarantine, the event ring and
   the scratch a class is built in. The level arena (level_arena_budget, from the allocator in chunks) holds the
   classes of the current level. A connection takes one block of conn_arena_budget bytes, a fixed arena over it
   (delivery, session, its receive copy and what its CONNECTED event points to), when it is promoted, at the first
   datagram it receives, so a forged connect request costs a pending slot and no more (4.2). Its slot gives the
   arena back when the caller has taken the event that ends it.

   Order. Every non-const call checks its arguments, then refuses a now earlier than the server's (one time for the
   whole server), then releases the slot whose ending event the caller took last, then looks up the connection.
   Slots are visited in index order, never in address order, so a run is the same on every platform. */

#ifndef KPNP_SERVER_IMPL_H
#define KPNP_SERVER_IMPL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "codec/kpnp_bind.h"
#include "conn/kpnp_delivery.h"
#include "conn/kpnp_session.h"
#include "endpoint/kpnp_endmem.h"
#include "endpoint/kpnp_endpump.h"
#include "kpnp/arena.h"
#include "kpnp/codec/negotiate.h"
#include "kpnp/kpnp.h"
#include "sm/kpnp_params.h"

/* 4.2: draws of a fresh identifier before the server gives up with KPNP_E_RANDOM. */
#define KPNP_SRV_CID_DRAWS 16u
/* Ring entries beyond one per slot and two steps. */
#define KPNP_SRV_RING_SPARE 8u
/* The text an event carries inline: a COMMAND's (the longest), a USERINFO's, a CLOSE's. */
#define KPNP_SRV_TEXT (KPNP_COMMAND_TEXT_MAX + 1u)

typedef enum kpnp_srv_state {
	KPNP_SLOT_FREE = 0,
	KPNP_SLOT_PENDING,  /* answered; no datagram received yet (4.4) */
	KPNP_SLOT_ACTIVE,   /* promoted: it has its arena, delivery and session */
	KPNP_SLOT_ENDED     /* its ending event is queued or taken; the id is dead to every call */
} kpnp_srv_state;

typedef struct kpnp_srv_slot {
	kpnp_srv_state state;
	kpnp_conn_id cid;
	kpnp_addr addr;             /* the port moves with 5.2 test 3 */
	kpnp_time_us opened;        /* its first answer; an answer repeated for the same word keeps it */
	kpnp_time_us deadline;      /* pending: its last answer + 5 s */
	kpnp_versions offered;      /* the client's connect word as read */
	kpnp_proto_ver version;     /* the version chosen */
	uint8_t word[KPNP_WORD_MAX];
	size_t word_n;
	bool has_mem;               /* the arenas below are initialised, and block is held */
	uint8_t *block;             /* conn_budget bytes from the allocator: conn_arena's one fixed block */
	bool connected;             /* its CONNECTED event is queued */
	uint64_t level_gen;         /* the server's level_gen when this connection was sent its level; 0: none */
	uint32_t close_cause;       /* the KPNP_CAUSE_* of this side's close when it is not delivery's; 0: delivery's */
	kpnp_arena conn_arena;
	kpnp_arena level_arena;     /* a server session never uses it: a fixed arena over no memory */
	kpnp_endconn conn;
	kpnp_endsum sum;            /* ENDED: what its ending event points to */
} kpnp_srv_slot;

/* A class of the current level, in the level arena, in the order it was declared. */
typedef struct kpnp_srv_class {
	struct kpnp_srv_class *next;
	const kpnp_class *cls;
	const kpnp_binding *binding;   /* where its fields live in the server's rows */
	size_t row_size;
	kpnp_class_id id;
	kpnp_class_kind kind;
	kpnp_name name;
} kpnp_srv_class;

/* An ended connection's identifier and address (5.2 test 4, 5.6): until the time until, a datagram with the
   identifier from the network address, or from the address and port when port_too, is discarded, and the
   identifier is given to no other connection. Free once until has passed. */
typedef struct kpnp_srv_quar {
	kpnp_conn_id cid;
	kpnp_addr addr;
	bool port_too;
	kpnp_time_us until;
} kpnp_srv_quar;

/* An event waiting in the ring, with its text inline. slot is the slot an ending event releases once taken
   (SIZE_MAX: none). */
typedef struct kpnp_srv_event {
	kpnp_server_event ev;
	size_t slot;
	uint8_t text[KPNP_SRV_TEXT];
} kpnp_srv_event;

struct kpnp_server {
	kpnp_endmem mem;
	kpnp_random random;
	kpnp_endmem_layout block;        /* the block this struct heads */
	kpnp_param_limits own;
	kpnp_delivery_limits own_d;
	kpnp_param_ext *ext;             /* the extensions offered, their bytes in the block */
	size_t ext_n;
	kpnp_span software;              /* in the block */
	kpnp_versions versions;          /* the versions this library implements */
	size_t max_conn;
	size_t max_pending;
	size_t conn_budget;
	size_t s0_queue;                 /* stream 0's send queue: what the budget leaves */
	kpnp_srv_slot *slot;             /* max_conn + max_pending */
	size_t n_slots;
	size_t n_pending;
	size_t n_active;                 /* slots in state ACTIVE */
	size_t n_mem;                    /* slots that hold a connection's arena */
	kpnp_srv_quar *quar;
	size_t quar_cap;
	kpnp_srv_event *ev;              /* the event ring's entries */
	kpnp_endring ring;               /* its counters; its reserve is n_slots, one ending event a slot */
	size_t handed;                   /* the slot whose ending event was taken last, or SIZE_MAX */
	kpnp_time_us now;
	kpnp_arena level_arena;          /* the classes of the current level */
	bool have_level;
	uint64_t level_gen;              /* raised by every level begun */
	bool level_sent;                 /* a connection was sent the current level */
	kpnp_level level;                /* the current level; serial and player are each connection's */
	uint8_t map[KPNP_MAP_MAX];
	uint8_t title[KPNP_TITLE_MAX];
	uint8_t move_id[KPNP_MOVE_ID_MAX];
	kpnp_srv_class *first;           /* the classes of the current level */
	kpnp_srv_class *last;
	size_t class_n;
	size_t kind2;                    /* classes of kind 2 */
	size_t kind4;                    /* classes of kind 4: 0 or 1 */
	const kpnp_srv_class *at;        /* where kpnp_decl_set's class_at last looked, and its index */
	size_t at_i;
	kpnp_bind_elem *el;              /* KPNP_CLASS_MAX_FIELDS each, in the block: one class being declared */
	kpnp_fielddef *fd;
};

/* ---- kpnp_server.c ---- */

/* 4.5: the parameter state of slot x's session: this server's values and offers, and the client's connect word. */
void kpnp_srv_session_config(const kpnp_server *s, const kpnp_srv_slot *x, kpnp_params_config *out);

/* ---- kpnp_server_args.c ---- */

kpnp_result kpnp_srv_check_addr(const kpnp_addr *a);
kpnp_result kpnp_srv_check_config(const kpnp_server_config *cfg);
kpnp_result kpnp_srv_check_connect_req(const kpnp_connect_req *q);
kpnp_result kpnp_srv_check_classes(const kpnp_class_desc *c, size_t n);
kpnp_result kpnp_srv_check_table_desc(const kpnp_table_desc *t);
kpnp_result kpnp_srv_check_manifest_entry(const kpnp_manifest_entry *e);
kpnp_result kpnp_srv_check_level_desc(const kpnp_level_desc *d);
kpnp_result kpnp_srv_check_rows(const kpnp_rows *w);
kpnp_result kpnp_srv_check_view(const kpnp_view *v);
kpnp_result kpnp_srv_check_event_out(const kpnp_event_out *e);
kpnp_result kpnp_srv_check_game_bytes(const kpnp_game_bytes *g);

/* ---- kpnp_server_front.c ---- */

/* 4.4: pending connections whose five seconds are over end (KPNP_SEV_CLOSED, KPNP_CAUSE_TIMEOUT), and 5.6:
   connections this side closed five seconds ago end, whether poll gave their CLOSE datagrams or not. */
void kpnp_srv_expire(kpnp_server *s);

/* 5.6: quarantines an ended connection's identifier (and its address and port when port_too) until until. A
   free entry is always there: one is held back for every live slot. */
void kpnp_srv_quarantine(kpnp_server *s, const kpnp_srv_slot *x, bool port_too, kpnp_time_us until);

/* 5.2 test 4: the datagram d from from belongs to a connection ended less than five seconds ago. */
bool kpnp_srv_quarantined(const kpnp_server *s, const kpnp_addr *from, kpnp_span d);

/* ---- kpnp_server_demux.c ---- */

/* 5.2 test 3's shape: at least 7 bytes, bit 6 of the first one and bit 7 zero; *cid from bytes 1 to 4. */
bool kpnp_srv_dgram_cid(kpnp_span d, kpnp_conn_id *cid);

/* 5.2: the same network address (family, ip, scope_id), and the same port when with_port. */
bool kpnp_srv_addr_eq(const kpnp_addr *a, const kpnp_addr *b, bool with_port);

/* ---- kpnp_server_conn.c ---- */

/* A slot whose connection has ended or is closing: not active, or its delivery no longer open. */
bool kpnp_srv_ending(const kpnp_srv_slot *x);

/* The connection c, pending or active and open (not closing), in *out; KPNP_E_CLOSED for any other, *out then the
   slot or NULL. */
kpnp_result kpnp_srv_open_conn(kpnp_server *s, kpnp_conn_id c, kpnp_srv_slot **out);

/* A refusal or a dead session that only this server can have caused: the connection closes with reason 1. A
   connection already closing is left as it is. */
void kpnp_srv_fault(const kpnp_server *s, kpnp_srv_slot *x);

/* Takes every action and event the connection's session has waiting (the session's draining rule). A session
   found dead without a protocol error of the peer's (a level batch that could not be written to its end) is a
   fault. */
void kpnp_srv_drain(kpnp_server *s, kpnp_srv_slot *x);

/* Hands the connection's waiting messages to its session while the event ring has room for a step; sets or
   clears its backlog. */
void kpnp_srv_feed(kpnp_server *s, kpnp_srv_slot *x);

/* kpnp/diag.h: hands an active connection's waiting diagnostics to the ring as KPNP_SEV_DIAGNOSTIC events while
   it has room; then 5.6: queues KPNP_SEV_CLOSED for one that has ended: at once for a peer's CLOSE or a giving up,
   once its CLOSE datagrams are given (or five seconds after the close) when this side closed. */
void kpnp_srv_check_end(kpnp_server *s, kpnp_srv_slot *x);

/* The time a closing connection's ending event is due if poll has not given its CLOSE datagrams by then;
   kpnp_time_never() for any other slot. */
kpnp_time_us kpnp_srv_end_due(const kpnp_srv_slot *x);

/* ---- kpnp_server_events.c ---- */

/* The time check of a non-const call that takes now, then the release of the slot whose ending event was taken;
   the server's now is now. KPNP_E_INVALID for an earlier now. */
kpnp_result kpnp_srv_enter(kpnp_server *s, kpnp_time_us now);

/* The release of the slot whose ending event was taken, for a call without now. */
void kpnp_srv_settle(kpnp_server *s);

/* The slot of a live id (pending, active or ended with its event not yet taken), or NULL. Called after the
   release of the slot whose ending event was taken (kpnp_srv_enter, kpnp_srv_settle), so that one is FREE. */
kpnp_srv_slot *kpnp_srv_lookup(kpnp_server *s, kpnp_conn_id c);

/* The slot of a live id as kpnp_srv_lookup, for a const call, which releases nothing: the slot whose ending event
   was taken is dead already. */
const kpnp_srv_slot *kpnp_srv_find(const kpnp_server *s, kpnp_conn_id c);

/* Moves a slot to state st, keeping the counts. */
void kpnp_srv_set_state(kpnp_server *s, kpnp_srv_slot *x, kpnp_srv_state st);

/* Gives back a slot's arena, if it has one. */
void kpnp_srv_slot_unmem(kpnp_server *s, kpnp_srv_slot *x);

/* Queues an event of kind for slot x (conn is its id); the entry, zeroed but for kind, conn and slot. Ending
   events take the entry held for the slot. */
kpnp_srv_event *kpnp_srv_push(kpnp_server *s, const kpnp_srv_slot *x, uint32_t kind, bool ending);

/* t as the text of ring entry e: copied into its inline text (the text maxima fit, see kpnp_server_events.c). */
kpnp_span kpnp_srv_text(kpnp_srv_event *e, kpnp_span t);

/* Freezes the summary of slot x, pending or active, as it ends at closed with the code diag (0: none). */
void kpnp_srv_freeze(kpnp_srv_slot *x, kpnp_time_us closed, uint32_t diag);

/* Ends slot x with a KPNP_SEV_CLOSED event as end gives it, its summary frozen first. */
void kpnp_srv_push_closed(kpnp_server *s, kpnp_srv_slot *x, const kpnp_endclose *end);

#endif /* KPNP_SERVER_IMPL_H */
