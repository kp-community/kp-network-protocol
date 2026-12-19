/* SPDX-License-Identifier: MIT */
/*
 * Copyright (c) 2026 the libkpnp authors
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS
 * OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
 * FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS
 * IN THE SOFTWARE.
 */

#ifndef KPNP_KPNP_H
#define KPNP_KPNP_H

/* The endpoints: a server, a client and a demo player. Each is an opaque object the caller creates with an
   allocator and a source of random bytes, feeds with datagrams and the time, and drains of datagrams to send and
   events to act on. The library reads no clock, opens no socket and opens no file (a file the peer wants, or a
   download, is an event the caller answers).

   Versioned structs. Every public struct but the value types of kpnp/types.h starts with a uint32_t size that the
   caller sets to the sizeof of the struct it was built with; the callee checks it, and the size of every nested
   struct as well. A caller built against a newer header than the library gets KPNP_E_STRUCT_SIZE, and checks
   kpnp_api_version() at start-up. A NULL pointer where one is required is KPNP_E_INVALID.

   Arrays of versioned structs (classes, fields, field bindings, tables, manifest entries, class bindings,
   extension offers, and the extensions of a HELLO event) are strided by the size of their first element: element
   i is at (const char *)base + i * base[0].size, whatever sizeof is on the other side. Every element carries the
   same size; an array whose elements differ is KPNP_E_STRUCT_SIZE. An array of value types (kpnp_entity,
   kpnp_class_id, kpnp_proto_ver) is a plain C array.

   Layout. Members are fixed-width types, pointers and size_t, placed so that each starts where the one before
   ends on 32-bit and 64-bit targets alike: the size, then 64-bit members, then pointers and size_t, then 32-bit
   and smaller members. A member named pad fills the one place where nothing else fits (after the size, before a
   64-bit member or a pointer); no struct has a pad at its end. The caller sets every pad to zero, and the library
   refuses a struct whose pad is not zero with KPNP_E_INVALID, so that a later version can give the room a meaning.
   The library writes zero into the pads of what it fills.

   Flags and widths. A yes-or-no member of a struct is a uint32_t that is 0 or 1 (anything else is
   KPNP_E_INVALID), so the layout stays fixed; a yes-or-no parameter is a bool. A count or a size of memory is a
   size_t. A value that travels as a varint is 64 bits wide unless the RFC bounds it below 2^32.

   Text. Text the caller gives the library (a string, text or name in the RFC's terms: no zero byte) is a
   NUL-terminated const char *; bytes it gives (a byte run, a game's unit) are a kpnp_span. The library parses and
   checks both; it never takes a checked string type of kpnp/types.h. What it gives back is a checked type where
   kpnp/types.h has one (kpnp_name, kpnp_ext_name, kpnp_gamedir, kpnp_manifest_path), and a kpnp_span over its own
   bytes, with no terminating zero, everywhere else.

   Ownership. The library keeps no pointer the caller gave it. What a call reads (rows of a tick, a view, an event,
   text, bytes) it reads during the call only. Descriptions and bindings (classes, tables, manifest entries, a
   level, class bindings) and what a configuration points to (limits, extension offers, the software text, the
   version list) are copied at the call; the caller may change or free them when the call returns. Every span and
   pointer the library gives (in an event, in a HELLO's limits and extensions, from a snapshot read) points into
   the object's memory and is valid until the next call of any function on that object.

   Threads. An object is used by one thread at a time. Objects are independent of each other and the library has
   no global state, so different objects may be used from different threads at once.

   Events. A caller ignores an event kind it does not know. The library never delivers a kind whose member would
   not fit within the size the caller set in the event struct: such an event is not delivered to that caller.

   The header is C11 and C++11: no compound literals, no designated initialisers. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "kpnp/export.h"
#include "kpnp/ports.h"
#include "kpnp/types.h"
#include "kpnp/version.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct kpnp_server kpnp_server;
typedef struct kpnp_client kpnp_client;
typedef struct kpnp_demo_player kpnp_demo_player;

/* The time kpnp_server_wake and kpnp_client_wake give when nothing is scheduled: kpnp_time_of(KPNP_TIME_NEVER). */
#define KPNP_TIME_NEVER UINT64_MAX

/* ---- shared structs ---- */

/* The family of a kpnp_addr. LOCAL is a client and a server in one process that pass datagrams in memory (4.8):
   ip and port then hold whatever the engine uses to tell its local peers apart, compared byte for byte. */
enum { KPNP_AF_LOCAL = 1, KPNP_AF_IPV4 = 4, KPNP_AF_IPV6 = 6 };

/* A peer's address. An IPv4 address uses the first four bytes of ip and leaves the rest zero. */
typedef struct kpnp_addr {
	uint32_t size;
	uint32_t family; /* a KPNP_AF_* value */
	uint8_t ip[16];
	uint16_t port;
} kpnp_addr;

/* 4.5: the HELLO values a side states. A server sets the members both sides send (mtu, rate, window, max_message,
   ack_delay_ms) and max_table_bytes and max_manifest, which bound what it declares in one level and are never sent;
   the other members only a client sends, and a server leaves them zero. A client sets every member. A demo player
   sends nothing: it sets what it can hold (the members only a client sends) and leaves the others zero. Each
   value set lies in the range 4.5 gives it. */
typedef struct kpnp_limits {
	uint32_t size;
	uint32_t mtu;
	kpnp_rate rate;
	uint64_t window;
	uint64_t max_message;
	uint64_t max_table_bytes;
	uint64_t max_manifest;
	uint32_t max_entities;
	uint32_t max_classes;
	uint32_t max_tables;
	uint32_t max_table_entries;
	uint32_t snap_usec;
	uint32_t ack_delay_ms;
	uint32_t history;
	uint32_t max_parts;
} kpnp_limits;

/* 4.7: an extension the caller offers, by name, with the bytes its parameter carries. */
typedef struct kpnp_ext_offer {
	uint32_t size;
	uint32_t pad;
	const char *name;
	kpnp_span bytes;
} kpnp_ext_offer;

/* 4.5, 4.7: an extension the peer named in its HELLO. */
typedef struct kpnp_ext_info {
	uint32_t size;
	uint32_t pad;
	kpnp_span bytes;
	kpnp_ext_name name;
} kpnp_ext_info;

/* A datagram to send: the library writes it into buf and sets len. A client has one peer, so the struct carries
   no address; the server gives the connection's address through kpnp_server_poll. */
typedef struct kpnp_outgoing {
	uint32_t size;
	uint32_t pad;
	kpnp_mspan buf;
	size_t len;
} kpnp_outgoing;

/* How a field of a class lives in the caller's row. ctype is a KPNP_CT_* value. BYTES: a uint32_t length at
   offset, the bytes from offset + 4, capacity bytes of room (at least 1). count above 1 is an array: element i at
   offset + i * stride, where stride is at least the size of one element (larger for a member of an array of
   structs), named name followed by the decimal i; the name of an array ends in "." ("stats." gives stats.0,
   stats.1 ...).

   Members. The library reads and writes a bound member with memcpy, so a member needs no alignment: a member of a
   packed struct can be bound. A bitfield cannot be bound. An enum or a bool member is bound as the integer type of
   its size (a one-byte bool as KPNP_CT_U8). Every byte of every element lies inside the class's row_size, and no
   byte belongs to two bindings of one class: a union, or two names on one member, is refused. Two bindings of one
   class with the same name are refused too. These are checked when the bindings are given (kpnp_server_classes,
   kpnp_client_bind, kpnp_demo_player_bind), with KPNP_E_INVALID.

   Scale. scale is what an integer member (KPNP_CT_I8 to KPNP_CT_U64) holds a real or angle field at: for form 0
   encodings 0, 1 and 2 a divisor (0 and 1 both mean the plain integer), for encoding 3 the bits of a full turn, for
   form 1 a multiplier (0 read as 1). It is 0 for a member of another C type (else KPNP_E_INVALID). When a class is
   declared (kpnp_server_classes on the server, the CLASSDEF a client reads: 7.2) the library compares the scale of
   each integer member with the declaration:
     equal: the integer of the wire is held as it is (the default added, 7.4);
     different, the field not exact: the library converts. The member holds v * scale / divisor (a divisor of 0
       read as 1); for an angle v * 2^scale / 2^bits, with v taken from 0 to 2^bits - 1; for form 1 the binary32
       value times scale, a value that is not a finite number read as zero (7.3). Each is computed without overflow
       and rounded toward zero. A server converts the other way when it sends. A result the member cannot hold is
       the outcome of "Narrow members" below;
     different, the field exact: the value has to reach the movement code unchanged (7.4), so the class cannot be
       held. A field of form 1 in an integer member is always different.
   Exact is as 7.4 has it: every field of an input class, and every field of a player class declared with flags bit
   0. An exact field of form 0 bound to a KPNP_CT_F32 or KPNP_CT_F32_DEG member cannot be held either (7.4: no float
   on the way). An integer member holds an angle of scale bits as follows: when scale is the member's width in bits,
   modulo 2^scale; when it is fewer, the low scale bits sign-extended, from -2^(scale - 1) to 2^(scale - 1) - 1; when
   it is more, or 0, the member cannot hold the angle and the class cannot be held. An index or entity field
   (encodings 4 and 5) needs an integer member of scale 0, a field of form 2 a KPNP_CT_BYTES member, and a field of
   form 0 or 1 a member that is not KPNP_CT_BYTES; any other pairing cannot be held. A field of an encoding this
   document does not define is not judged: a client steps over it (7.3).

   Classes. The bindings of one class have at most KPNP_CLASS_MAX_FIELDS elements in all, an element of an array
   counting as one (7.6), and the name of every element is at most KPNP_NAME_MAX bytes. kpnp_server_classes also
   refuses with KPNP_E_INVALID a form other than 0, 1 and 2 and a param outside the range 7.3 gives its encoding.

   Narrow members. The following are judged when the class is declared, never as a protocol error on a later value
   (7.4 closes the values that are protocol errors):
     an index field (encoding 4) whose table's entries - 1 does not fit the member (a table is declared before a
       class that refers to it, 7.2);
     an entity field (encoding 5) in a client whose max_entities - 1 does not fit the member;
     a field of form 0, encoding 0, 1 or 2, bound to an integer member that its registered range (7.4, 16) does
       not fit, taken at the member's scale (min * scale to max * scale, a scale of 0 read as 1);
     a field of form 2 whose greatest length (param) is more than the member's capacity.
   Each is a declaration this binding cannot hold. kpnp_server_classes then declares none of the classes it was
   given and returns KPNP_E_CANNOT_HOLD. A client that reads such a CLASSDEF gives KPNP_E_CANNOT_HOLD from
   kpnp_client_datagram and a KPNP_CEV_DIAGNOSTIC event with that code, and closes the connection; 5.6 has no
   close reason for a declaration the protocol allows that this client cannot hold, which is an open question of
   the RFC. Any other real or integer field bound to an integer member (one with no registered range, or of form 1)
   is judged by value when it is decoded: a value, converted when the scales differ, that does not fit the member is
   the same outcome, KPNP_E_CANNOT_HOLD. It is not a protocol error, and the value is never truncated. */
enum {
	KPNP_CT_I8 = 1,
	KPNP_CT_U8 = 2,
	KPNP_CT_I16 = 3,
	KPNP_CT_U16 = 4,
	KPNP_CT_I32 = 5,
	KPNP_CT_U32 = 6,
	KPNP_CT_I64 = 7,
	KPNP_CT_U64 = 8,
	KPNP_CT_F32 = 9,
	KPNP_CT_F32_DEG = 10, /* an angle in degrees */
	KPNP_CT_BYTES = 11
};

typedef struct kpnp_field_bind {
	uint32_t size;
	uint32_t ctype;
	uint64_t scale; /* the divisor or the bits an integer member holds its field at; 0: not applicable */
	const char *name;
	size_t offset;
	size_t count; /* 1 or more */
	size_t stride;
	size_t capacity;
} kpnp_field_bind;

/* 7.2, 7.3: a field as the server declares it: each of form, enc, param and flags is a varint on the wire. */
typedef struct kpnp_field_desc {
	uint32_t size;
	uint32_t pad;
	uint64_t form;
	uint64_t enc;
	uint64_t param;
	uint64_t flags;
	kpnp_field_bind bind;
} kpnp_field_desc;

/* 7.2: a class the server declares (CLASSDEF) together with where its fields live in the server's rows. kind is a
   KPNP_KIND_* value; rate is at least 1 for a client event class and 0 for any other. */
typedef struct kpnp_class_desc {
	uint32_t size;
	kpnp_class_id id;
	uint64_t kind;
	uint64_t rate;
	const char *name;
	size_t row_size;
	const kpnp_field_desc *fields;
	size_t field_count; /* 0 to KPNP_CLASS_MAX_FIELDS */
} kpnp_class_desc;

/* The client's binding: where the fields of the classes of one kind live in its rows. class_name NULL binds every
   class of that kind. */
typedef struct kpnp_class_bind {
	uint32_t size;
	uint32_t pad;
	uint64_t kind;
	const char *class_name;
	size_t row_size;
	const kpnp_field_bind *fields;
	size_t field_count;
} kpnp_class_bind;

/* 7.5: a configuration table the server declares. */
typedef struct kpnp_table_desc {
	uint32_t size;
	kpnp_table_id id;
	uint64_t entries;
	uint64_t length;
	const char *name;
} kpnp_table_desc;

/* 12.1: one manifest entry. */
typedef struct kpnp_manifest_entry {
	uint32_t size;
	uint32_t pad;
	uint64_t flags;
	uint64_t file_size;
	const char *path; /* at most KPNP_PATH_MAX bytes */
	kpnp_sha256 hash;
} kpnp_manifest_entry;

/* 7.1: a level the server starts; the serial is the library's and the player is per connection
   (kpnp_server_level). tick is from KPNP_TICK_USEC_MIN to KPNP_TICK_USEC_MAX microseconds. */
typedef struct kpnp_level_desc {
	uint32_t size;
	uint32_t pad;
	uint64_t flags;
	kpnp_dur_us tick;
	const char *game;
	const char *map;
	const char *title;
	const char *movement;
	kpnp_span move_id;
} kpnp_level_desc;

/* The tick's entity rows: entity i at base + i * stride, for i below count; class 0 means not present. */
typedef struct kpnp_rows {
	uint32_t size;
	uint32_t pad;
	const void *base;
	size_t stride;
	const kpnp_class_id *class_of;
	size_t count;
} kpnp_rows;

/* What one client sees in a snapshot (8.1): the player, and the entities visible to it, in rising order. */
typedef struct kpnp_view {
	uint32_t size;
	kpnp_class_id player_class;
	kpnp_cmd_num input_applied;
	const void *player_row;
	kpnp_span vis;
	const kpnp_entity *visible;
	size_t visible_count;
} kpnp_view;

/* Where kpnp_client_snapshot_read writes a snapshot: the player's class and row, and for each entity present, in
   rising order, its number, its class and its row (row i at rows + i * row_stride), for at most capacity
   entities. The library sets player_class and count. */
typedef struct kpnp_rows_out {
	uint32_t size;
	kpnp_class_id player_class;
	void *player_row;
	kpnp_entity *entities;
	kpnp_class_id *class_of;
	void *rows;
	size_t row_stride;
	size_t capacity;
	size_t count;
} kpnp_rows_out;

/* 9.1: an event the server sends to one client. reliable: sent inside stream 0 rather than directly in a
   datagram. row may be NULL only when the class's row size is 0. */
typedef struct kpnp_event_out {
	uint32_t size;
	kpnp_class_id cls;
	kpnp_cmd_num predicted;
	const void *row;
	uint32_t reliable;
} kpnp_event_out;

/* 9.5: an event the client sends. reliable: inside stream 0, for an event that has to arrive; else directly in a
   datagram, where it can be lost. row may be NULL only when the class's row size is 0. */
typedef struct kpnp_cevent_out {
	uint32_t size;
	kpnp_class_id cls;
	const void *row;
	uint32_t reliable;
} kpnp_cevent_out;

/* 9.2, 9.3: bytes the game exchanges with its client. kind is a KPNP_GB_* value. */
enum { KPNP_GB_LEGACY = 1, KPNP_GB_GAMEDATA = 2 };

typedef struct kpnp_game_bytes {
	uint32_t size;
	uint32_t kind;
	kpnp_span unit;
	uint32_t reliable;
} kpnp_game_bytes;

/* 4.6: a change of the sender's rate, of its snapshot interval, or of both. */
typedef struct kpnp_param_change {
	uint32_t size;
	uint32_t has_rate;
	kpnp_rate rate;
	uint32_t has_snap_usec;
	uint32_t snap_usec; /* 0 to KPNP_SNAP_USEC_MAX; never 0 from a server */
} kpnp_param_change;

/* 12.1-12.4: a manifest entry of one level. Entries are numbered per level, so the serial goes with the number. */
typedef struct kpnp_file_ref {
	uint32_t size;
	kpnp_entry_ix entry;
	kpnp_level_serial serial;
} kpnp_file_ref;

/* 12.3, 12.4: bytes of an entry's file from an offset. */
typedef struct kpnp_file_chunk {
	uint32_t size;
	kpnp_entry_ix entry;
	kpnp_level_serial serial;
	kpnp_file_off offset;
	kpnp_span data;
} kpnp_file_chunk;

/* 4.1: the word a client puts at the end of its connect request, NUL-terminated. */
typedef struct kpnp_word {
	uint32_t size;
	uint32_t len;
	char text[KPNP_WORD_MAX + 1u];
} kpnp_word;

/* 4.1, 4.3: a connect request as the engine's console parsed it. argv holds argc arguments, the protocol number
   first ("connect" is not one). refusal_text, or NULL, is the text for the user of a refusal (4.3). */
typedef struct kpnp_connect_req {
	uint32_t size;
	uint32_t level_open;
	const char *const *argv;
	size_t argc;
	size_t request_len;
	const char *refusal_text;
	kpnp_addr from;
} kpnp_connect_req;

/* 4.3: the server's answer to a connect request. kind is a KPNP_ANS_* value. ACCEPT: text is to be appended to the
   engine's answer; REFUSE: text is the whole text to print. text is NUL-terminated. */
enum { KPNP_ANS_P32 = 1, KPNP_ANS_ACCEPT = 2, KPNP_ANS_REFUSE = 3, KPNP_ANS_SILENT = 4 };

typedef struct kpnp_connect_ans {
	uint32_t size;
	uint32_t kind;
	kpnp_conn_id conn;
	uint32_t len;
	char text[KPNP_ANSWER_TEXT_MAX + 1u];
} kpnp_connect_ans;

/* 4.3: a line the engine receives while the client waits for the server's answer. kind is a KPNP_AIN_* value. */
enum { KPNP_AIN_CLIENT_CONNECT = 1, KPNP_AIN_PRINT = 2 };

typedef struct kpnp_answer_in {
	uint32_t size;
	uint32_t kind;
	const char *line;
} kpnp_answer_in;

/* 4.3: what the engine does next. kind is a KPNP_AOUT_* value. */
enum {
	KPNP_AOUT_P32 = 1,
	KPNP_AOUT_KPNP = 2,
	KPNP_AOUT_ABANDON = 3,
	KPNP_AOUT_STOP = 4,
	KPNP_AOUT_IGNORED = 5
};

typedef struct kpnp_answer_out {
	uint32_t size;
	uint32_t kind;
} kpnp_answer_out;

/* The server's configuration. software, or NULL, is the HELLO's "software" text, at most KPNP_SOFTWARE_MAX bytes.
   level_arena_budget is at least limits->max_table_bytes + limits->max_manifest: one capacity for what a level
   holds, never two settings that disagree. */
typedef struct kpnp_server_config {
	uint32_t size;
	uint32_t pad;
	const kpnp_limits *limits;
	kpnp_allocator alloc;
	kpnp_random random;
	size_t max_connections;
	size_t max_pending;
	size_t quarantine;
	size_t conn_arena_budget;
	size_t level_arena_budget;
	size_t tick_store_budget;
	const char *software;
} kpnp_server_config;

/* The client's configuration. versions: 1 to KPNP_CONNECT_VERSIONS_MAX versions for the connect word, preferred
   first. level_arena_budget is at least limits->max_table_bytes + limits->max_manifest. */
typedef struct kpnp_client_config {
	uint32_t size;
	uint32_t pad;
	const kpnp_limits *limits;
	kpnp_allocator alloc;
	kpnp_random random;
	const kpnp_ext_offer *ext;
	size_t ext_count;
	size_t conn_arena_budget;
	size_t level_arena_budget;
	const char *software;
	const kpnp_proto_ver *versions;
	size_t version_count;
} kpnp_client_config;

/* The demo player's configuration. level_arena_budget is at least limits->max_table_bytes +
   limits->max_manifest. */
typedef struct kpnp_demo_player_config {
	uint32_t size;
	uint32_t pad;
	const kpnp_limits *limits;
	kpnp_allocator alloc;
	size_t level_arena_budget;
} kpnp_demo_player_config;

/* ---- events ----
   One struct per side with a named union u: kind says which member is valid. A row is laid out by the caller's
   binding for its class. */

/* 5.6: a connection closed, by us or by the peer. */
typedef struct kpnp_ev_closed {
	kpnp_close_reason reason;
	kpnp_span text;
	uint32_t by_peer;
} kpnp_ev_closed;

/* A fault the library noticed and survived, for the caller's log. */
typedef struct kpnp_ev_diag {
	kpnp_span text;
	kpnp_result code;
} kpnp_ev_diag;

/* 4.5, 4.7: what the peer stated in its HELLO. */
typedef struct kpnp_ev_hello {
	const kpnp_limits *limits;
	kpnp_span software;
	const kpnp_ext_info *ext;
	size_t ext_count;
} kpnp_ev_hello;

/* The server's events (kind), each with the section that gives it. */
enum {
	KPNP_SEV_CONNECTED = 1,  /* 4.5, 4.7 */
	KPNP_SEV_CLOSED = 2,     /* 5.6 */
	KPNP_SEV_REPLACED = 3,   /* 4.4 */
	KPNP_SEV_ENTER = 4,      /* 11.1 */
	KPNP_SEV_INPUT = 5,      /* 10 */
	KPNP_SEV_COMMAND = 6,    /* 10: delivered after the hold */
	KPNP_SEV_USERINFO = 7,   /* 10 */
	KPNP_SEV_CEVENT = 8,     /* 9.5 */
	KPNP_SEV_FILE_NEED = 9,  /* 12.3: answer with kpnp_server_file_bytes or kpnp_server_file_fail */
	KPNP_SEV_PARAM = 10,     /* 4.6 */
	KPNP_SEV_DIAGNOSTIC = 11,
	KPNP_SEV_LAST = KPNP_SEV_DIAGNOSTIC /* stays the highest kind */
};

typedef struct kpnp_server_event {
	uint32_t size;
	uint32_t kind;
	kpnp_conn_id conn;
	uint32_t pad;
	union {
		kpnp_ev_hello connected;
		kpnp_ev_closed closed;
		struct {
			kpnp_conn_id old_conn;
		} replaced;
		struct {
			kpnp_level_serial serial;
		} enter;
		struct {
			kpnp_cmd_num cmd;
			kpnp_span row;
		} input;
		struct {
			kpnp_cmd_num after;
			kpnp_span text;
		} command;
		struct {
			kpnp_span text;
		} userinfo;
		struct {
			kpnp_cmd_num after;
			kpnp_span row;
			kpnp_class_id cls;
		} cevent;
		struct {
			kpnp_level_serial serial;
			kpnp_file_off offset;
			size_t max_bytes;
			kpnp_entry_ix entry;
		} file_need;
		kpnp_param_change param;
		kpnp_ev_diag diagnostic;
	} u;
} kpnp_server_event;

/* The client's events (kind), each with the section that gives it. */
enum {
	KPNP_CEV_CONNECTED = 1,   /* 4.5, 4.7 */
	KPNP_CEV_CLOSED = 2,      /* 5.6 */
	KPNP_CEV_LEVEL = 3,       /* 7.1 */
	KPNP_CEV_CLASS = 4,       /* 7.2 */
	KPNP_CEV_TABLE = 5,       /* 7.5 */
	KPNP_CEV_TABLE_SET = 6,   /* 7.5 */
	KPNP_CEV_BASELINE = 7,    /* 8.5 */
	KPNP_CEV_FILE_WANT = 8,   /* 12.2: answer with kpnp_client_file_have */
	KPNP_CEV_FILE_HTTP = 9,   /* 12.4: answer with file_bytes, file_done or file_fail */
	KPNP_CEV_FILE_DATA = 10,  /* 12.3: write under a temporary name */
	KPNP_CEV_FILE_DONE = 11,  /* 12.5: size and hash matched */
	KPNP_CEV_FILE_FAILED = 12,
	KPNP_CEV_READY = 13,      /* 11.1: load the level, then call kpnp_client_enter */
	KPNP_CEV_SNAPSHOT = 14,   /* 8.1: read the rows with kpnp_client_snapshot_read */
	KPNP_CEV_EVENT = 15,      /* 9.1 */
	KPNP_CEV_GAME_BYTES = 16, /* 9.2, 9.3 */
	KPNP_CEV_PARAM = 17,      /* 4.6 */
	KPNP_CEV_DIAGNOSTIC = 18,
	KPNP_CEV_LAST = KPNP_CEV_DIAGNOSTIC /* stays the highest kind */
};

/* demo_time: from the demo player, the time of the record the event came from, since the start of the demo (13);
   zero from a client. */
typedef struct kpnp_client_event {
	uint32_t size;
	uint32_t kind;
	kpnp_dur_us demo_time;
	union {
		kpnp_ev_hello connected;
		kpnp_ev_closed closed;
		struct {
			kpnp_level_serial serial;
			kpnp_dur_us tick;
			uint64_t flags;
			kpnp_span map;
			kpnp_span title;
			kpnp_span move_id;
			kpnp_entity player;
			kpnp_gamedir game;
			kpnp_name movement;
		} level;
		struct {
			uint64_t kind;
			size_t field_count;
			kpnp_class_id id;
			uint32_t bound;
			kpnp_name name;
		} cls;
		struct {
			uint64_t entries;
			uint64_t length;
			kpnp_table_id id;
			kpnp_name name;
		} table;
		struct {
			kpnp_table_id table;
			kpnp_table_ix index;
			kpnp_span value;
		} table_set;
		struct {
			kpnp_entity entity;
			kpnp_class_id cls;
		} baseline;
		struct {
			kpnp_level_serial serial;
			uint64_t file_size;
			uint64_t flags;
			kpnp_entry_ix entry;
			kpnp_sha256 hash;
			kpnp_manifest_path path;
		} file_want;
		struct {
			kpnp_level_serial serial;
			uint64_t file_size;
			kpnp_span base_url;
			kpnp_entry_ix entry;
			kpnp_sha256 hash;
		} file_http;
		struct {
			kpnp_level_serial serial;
			kpnp_file_off offset;
			kpnp_span data;
			kpnp_entry_ix entry;
		} file_data;
		struct {
			kpnp_level_serial serial;
			kpnp_entry_ix entry;
		} file_done;
		struct {
			kpnp_level_serial serial;
			kpnp_span why;
			kpnp_entry_ix entry;
		} file_failed;
		struct {
			kpnp_level_serial serial;
		} ready;
		struct {
			kpnp_snap_num number;
			kpnp_tick tick;
			kpnp_cmd_num input_applied;
			kpnp_span vis;
			kpnp_class_id player_class; /* 7.2, 8.2: a level can have several player classes */
		} snapshot;
		struct {
			kpnp_tick tick;
			kpnp_cmd_num predicted; /* zero when none */
			kpnp_span row;
			kpnp_class_id cls;
		} event;
		struct {
			kpnp_span unit;
			uint32_t kind; /* a KPNP_GB_* value */
		} game_bytes;
		kpnp_param_change param;
		kpnp_ev_diag diagnostic;
	} u;
} kpnp_client_event;

/* ---- server ----
   Every function takes the object first and returns a kpnp_result unless shown. Until the stage that implements
   it, a call whose arguments pass the checks returns KPNP_E_NOT_IMPLEMENTED.

   A level (7.1, 11.1): kpnp_server_level_begin starts it for the whole server and discards the declarations,
   tables and rows of the level before; the classes, tables, table entries, baselines and manifest given after it
   belong to the new level. Then kpnp_server_level, once for each connection, sends that connection LEVEL, the
   declarations and READY. READY needs the class of kind 4 and at least one class of kind 2 (7.2, 11.1): until both
   are declared kpnp_server_level refuses with KPNP_E_STATE and sends nothing. Classes of kinds 1, 2, 3 and 5 and
   table entries given after a connection's kpnp_server_level reach it after READY (7.2). */

/* 4.2: creates a server. On failure *out is NULL. */
KPNP_API kpnp_result kpnp_server_create(const kpnp_server_config *cfg, kpnp_server **out);
/* Frees everything the server holds; NULL is accepted. */
KPNP_API void kpnp_server_destroy(kpnp_server *s);
/* 4.1-4.4: the engine's connect request, answered in ans. */
KPNP_API kpnp_result kpnp_server_connect(kpnp_server *s, const kpnp_connect_req *req, kpnp_time_us now,
                                         kpnp_connect_ans *ans);
/* 4.2: forgets a connection that was accepted but never used. */
KPNP_API kpnp_result kpnp_server_cancel(kpnp_server *s, kpnp_conn_id c);
/* 5.1, 5.2: a datagram that arrived at the engine's socket. */
KPNP_API kpnp_result kpnp_server_datagram(kpnp_server *s, const kpnp_addr *from, kpnp_span d, kpnp_time_us now);
/* 7.1: starts a level for every connection (see above). */
KPNP_API kpnp_result kpnp_server_level_begin(kpnp_server *s, const kpnp_level_desc *d);
/* 7.2: declares classes of the current level: all of them, or none when one is refused. A binding that cannot hold
   its field is KPNP_E_CANNOT_HOLD (kpnp_field_bind). */
KPNP_API kpnp_result kpnp_server_classes(kpnp_server *s, const kpnp_class_desc *c, size_t n);
/* 7.5: declares configuration tables of the current level. */
KPNP_API kpnp_result kpnp_server_tables(kpnp_server *s, const kpnp_table_desc *t, size_t n);
/* 7.5: sets one entry of a table. */
KPNP_API kpnp_result kpnp_server_table_set(kpnp_server *s, kpnp_table_id t, kpnp_table_ix i, kpnp_span value);
/* 8.5: the baseline row of an entity. row may be NULL only when the class's row size is 0. */
KPNP_API kpnp_result kpnp_server_baseline(kpnp_server *s, kpnp_entity e, kpnp_class_id cls, const void *row);
/* 12.1: manifest entries of the current level, numbered on from the entries given before. */
KPNP_API kpnp_result kpnp_server_manifest(kpnp_server *s, const kpnp_manifest_entry *e, size_t n);
/* 7.1, 11.1: sends the current level to one connection, with its player (0: none), and READY (see above). */
KPNP_API kpnp_result kpnp_server_level(kpnp_server *s, kpnp_conn_id c, kpnp_entity player);
/* 8.1: the world at one tick, shared by every client. */
KPNP_API kpnp_result kpnp_server_tick(kpnp_server *s, kpnp_tick t, const kpnp_rows *world);
/* 8.1: the snapshot one client sees of the tick. */
KPNP_API kpnp_result kpnp_server_snapshot(kpnp_server *s, kpnp_conn_id c, const kpnp_view *v);
/* 9.1: an event for one client. */
KPNP_API kpnp_result kpnp_server_send_event(kpnp_server *s, kpnp_conn_id c, const kpnp_event_out *e);
/* 9.2, 9.3: legacy or game data bytes for one client. */
KPNP_API kpnp_result kpnp_server_game_bytes(kpnp_server *s, kpnp_conn_id c, const kpnp_game_bytes *g);
/* 4.6: changes the rate or the snapshot interval of one client. */
KPNP_API kpnp_result kpnp_server_param(kpnp_server *s, kpnp_conn_id c, const kpnp_param_change *p);
/* 12.3: bytes of a file the client asked for, answering KPNP_SEV_FILE_NEED. */
KPNP_API kpnp_result kpnp_server_file_bytes(kpnp_server *s, kpnp_conn_id c, const kpnp_file_chunk *b);
/* 12.3: the file cannot be read, answering KPNP_SEV_FILE_NEED. */
KPNP_API kpnp_result kpnp_server_file_fail(kpnp_server *s, kpnp_conn_id c, const kpnp_file_ref *f);
/* 5.6: closes a connection with a KPNP_CLOSE_* reason and a text of at most KPNP_CLOSE_TEXT_MAX bytes. */
KPNP_API kpnp_result kpnp_server_close(kpnp_server *s, kpnp_conn_id c, kpnp_close_reason r, const char *text);
/* 5.5: the next datagram for a connection, or KPNP_EMPTY; *to is the address to send it to. */
KPNP_API kpnp_result kpnp_server_poll(kpnp_server *s, kpnp_conn_id c, kpnp_time_us now, kpnp_outgoing *out,
                                      kpnp_addr *to);
/* The next event, or KPNP_EMPTY. */
KPNP_API kpnp_result kpnp_server_next_event(kpnp_server *s, kpnp_server_event *ev);
/* The time from which a poll has work to do; KPNP_TIME_NEVER when there is none. */
KPNP_API kpnp_time_us kpnp_server_wake(const kpnp_server *s);

/* ---- client ---- */

/* 4.1: creates a client. On failure *out is NULL. */
KPNP_API kpnp_result kpnp_client_create(const kpnp_client_config *cfg, kpnp_client **out);
/* Frees everything the client holds; NULL is accepted. */
KPNP_API void kpnp_client_destroy(kpnp_client *c);
/* 7.2, 8.2: where the fields of the classes of a kind live in the caller's rows. */
KPNP_API kpnp_result kpnp_client_bind(kpnp_client *c, const kpnp_class_bind *b, size_t n);
/* 4.1: the word to append to the connect request, or word->len 0 when no word is to be sent. request_len counts
   the request without the word, as 4.1 counts "from its first byte to its last"; which bytes that includes is an
   open question of the RFC. */
KPNP_API kpnp_result kpnp_client_connect_word(kpnp_client *c, size_t request_len, kpnp_word *word);
/* 4.3: a line the engine received while it waits for the server's answer. */
KPNP_API kpnp_result kpnp_client_answer(kpnp_client *c, const kpnp_answer_in *in, kpnp_time_us now,
                                        kpnp_answer_out *out);
/* 5.1: a datagram from the server. */
KPNP_API kpnp_result kpnp_client_datagram(kpnp_client *c, kpnp_span d, kpnp_time_us now);
/* 11.1: the level is loaded; the client may be sent snapshots. */
KPNP_API kpnp_result kpnp_client_enter(kpnp_client *c, kpnp_level_serial s);
/* 10: a movement command, as a row of the bound input class; *num is the number it was given. */
KPNP_API kpnp_result kpnp_client_command(kpnp_client *c, const void *cmd_row, kpnp_time_us now, kpnp_cmd_num *num);
/* 10: a console command for the server, at most KPNP_COMMAND_TEXT_MAX bytes. */
KPNP_API kpnp_result kpnp_client_console(kpnp_client *c, const char *text);
/* 10: the client's user information, at most KPNP_USERINFO_MAX bytes. */
KPNP_API kpnp_result kpnp_client_userinfo(kpnp_client *c, const char *text);
/* 9.5: an event the client sends. */
KPNP_API kpnp_result kpnp_client_cevent(kpnp_client *c, const kpnp_cevent_out *e);
/* 4.6: changes the client's rate or snapshot interval. */
KPNP_API kpnp_result kpnp_client_param(kpnp_client *c, const kpnp_param_change *p);
/* 12.2: whether the client already has the file of an entry, answering KPNP_CEV_FILE_WANT. */
KPNP_API kpnp_result kpnp_client_file_have(kpnp_client *c, const kpnp_file_ref *f, bool have);
/* 12.4: bytes of a file fetched over HTTP, answering KPNP_CEV_FILE_HTTP. */
KPNP_API kpnp_result kpnp_client_file_bytes(kpnp_client *c, const kpnp_file_chunk *b);
/* 12.4: the HTTP fetch of an entry is complete. */
KPNP_API kpnp_result kpnp_client_file_done(kpnp_client *c, const kpnp_file_ref *f);
/* 12.4: the HTTP fetch of an entry failed. */
KPNP_API kpnp_result kpnp_client_file_fail(kpnp_client *c, const kpnp_file_ref *f);
/* 5.6: closes the connection with a KPNP_CLOSE_* reason and a text of at most KPNP_CLOSE_TEXT_MAX bytes. A fault
   only the engine can see in the game's bytes (9.2, 9.3) closes with KPNP_CLOSE_PROTOCOL. */
KPNP_API kpnp_result kpnp_client_close(kpnp_client *c, kpnp_close_reason r, const char *text);
/* 8.1: writes the rows of a snapshot the client holds into the caller's storage. A snapshot the client no longer
   holds (evicted, or never complete) is KPNP_E_STATE; more entities than out->capacity is KPNP_E_BUFFER. */
KPNP_API kpnp_result kpnp_client_snapshot_read(const kpnp_client *c, kpnp_snap_num n, kpnp_rows_out *out);
/* 5.5: the next datagram to send, or KPNP_EMPTY. */
KPNP_API kpnp_result kpnp_client_poll(kpnp_client *c, kpnp_time_us now, kpnp_outgoing *out);
/* The next event, or KPNP_EMPTY. */
KPNP_API kpnp_result kpnp_client_next_event(kpnp_client *c, kpnp_client_event *ev);
/* The time from which a poll has work to do; KPNP_TIME_NEVER when there is none. */
KPNP_API kpnp_time_us kpnp_client_wake(const kpnp_client *c);
/* 13: starts recording the session. */
KPNP_API kpnp_result kpnp_client_demo_start(kpnp_client *c);
/* 13: takes the bytes recorded so far into buf; *len is how many. */
KPNP_API kpnp_result kpnp_client_demo_take(kpnp_client *c, kpnp_mspan buf, size_t *len);
/* 13: stops recording. */
KPNP_API kpnp_result kpnp_client_demo_stop(kpnp_client *c);

/* ---- demo player: feeds a recorded session to a client and gives the client's events ---- */

/* 13: creates a demo player. On failure *out is NULL. */
KPNP_API kpnp_result kpnp_demo_player_create(const kpnp_demo_player_config *cfg, kpnp_demo_player **out);
/* Frees everything the player holds; NULL is accepted. */
KPNP_API void kpnp_demo_player_destroy(kpnp_demo_player *p);
/* 7.2, 8.2: as kpnp_client_bind. */
KPNP_API kpnp_result kpnp_demo_player_bind(kpnp_demo_player *p, const kpnp_class_bind *b, size_t n);
/* 13: the next bytes of the file. */
KPNP_API kpnp_result kpnp_demo_player_feed(kpnp_demo_player *p, kpnp_span bytes);
/* 13: the end of the file: plays to the last whole record. */
KPNP_API kpnp_result kpnp_demo_player_finish(kpnp_demo_player *p);
/* The next event, with the time of its record in demo_time, or KPNP_EMPTY. */
KPNP_API kpnp_result kpnp_demo_player_next_event(kpnp_demo_player *p, kpnp_client_event *ev);
/* 8.1: as kpnp_client_snapshot_read. */
KPNP_API kpnp_result kpnp_demo_player_snapshot_read(const kpnp_demo_player *p, kpnp_snap_num n,
                                                    kpnp_rows_out *out);

#ifdef __cplusplus
}
#endif

#endif /* KPNP_KPNP_H */
