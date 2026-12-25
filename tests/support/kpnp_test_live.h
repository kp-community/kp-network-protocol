/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A live client beside its recording and the recording played back (13): what the tests of playback equal to live
   share (tests/unit/test_demo_live.c, fuzz/fuzz_demolive.c). The pair is kpnp_test_repl.h's, opened at the
   connection's first datagram (krepl_connect), so a recording can start before the first LEVEL; its hooks keep
   every event the client gives in a log as bytes (its fields, the bytes it carries, the rows of a snapshot as a
   checksum) with the client's time, lose or swap datagrams by a seeded draw, note the SNAP parts the client is given
   and take the recording into a file as an application takes it. The file is played into a demo player (its pieces
   and the allocator the caller chooses), whose events go into a log of the same form, and klive_judge says whether
   the two logs are the same events. Not part of the library. */

#ifndef KPNP_TEST_LIVE_H
#define KPNP_TEST_LIVE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "kpnp/kpnp.h"
#include "kpnp_test_repl.h"

#define KLIVE_EVENTS 4096u
#define KLIVE_BLOB (1u << 20)
#define KLIVE_TEXT 128u
#define KLIVE_PARTS 4096u
#define KLIVE_DROPS 256u

/* One event of a log: its kind, its time (a player's demo_time; the client's time when a live event was taken),
   and its bytes in the log's blob. */
typedef struct klive_ev {
	uint32_t kind;
	uint64_t time_us;
	size_t off;
	size_t len;
} klive_ev;

/* How the connection ended, as the log's last KPNP_CEV_CLOSED event said (has_closed). */
typedef struct klive_closed {
	bool has_closed;
	uint32_t cause;
	uint32_t by_peer;
	uint64_t reason;
	uint32_t diag;
	size_t closed_events; /* how many KPNP_CEV_CLOSED events the log took */
	uint64_t dropped;     /* events_dropped in the summary of the CLOSED event */
	size_t text_n;
	uint8_t text[KLIVE_TEXT];
} klive_closed;

typedef struct klive_log {
	klive_ev ev[KLIVE_EVENTS];
	size_t n;
	uint8_t blob[KLIVE_BLOB];
	size_t blob_n;
	size_t diagnostics; /* KPNP_CEV_DIAGNOSTIC events: counted, not logged */
	bool overflow;      /* an event did not fit: the log is not whole */
	bool unread;        /* a snapshot of an event could not be read when its event was taken */
	klive_closed end;
} klive_log;

/* A SNAP message the client was given, in the order it was given it: its level, snapshot number, part and base. */
typedef struct klive_part {
	uint64_t level;
	uint64_t number;
	uint64_t part;
	uint64_t base_back; /* 0: no base */
	bool after_start;   /* given while the last recording ran */
} klive_part;

/* Events the live client dropped untaken while handling one datagram that held a LEVEL after the records they came
   from (kpnp.h, the end of a level): the live log's events from and to that datagram's, and how many. A player,
   which plays no record while such an event waits, gives them. */
typedef struct klive_drop {
	size_t from;
	size_t to;
	uint64_t n;
} klive_drop;

typedef struct klive_cfg {
	uint64_t seed;          /* the world's, and the draws of loss and swaps */
	uint32_t mtu;           /* the client's mtu; 0: the harness's */
	uint32_t max_parts;     /* its max_parts; 0: the harness's */
	uint32_t history;       /* its history; 0: the harness's */
	uint32_t loss_pct;      /* each datagram either way is lost with this chance, 0 to 99 */
	uint32_t swap_pct;      /* a datagram to the client is given after the next one, with this chance */
	bool keep_values;       /* the client keeps its table values (keep_table_values), for a start mid-level */
	const krepl_alloc *alloc;
} klive_cfg;

typedef struct klive {
	krepl r;
	krepl_hooks hooks;
	klive_cfg cfg;
	klive_log *log;
	uint64_t rng;
	bool swap_held;
	sh_out swapped;
	uint8_t *file;
	size_t file_cap;
	size_t file_n;
	bool file_full;           /* the file buffer did not hold what the recorder gave */
	bool recording;
	size_t rec_from;          /* the log's events when the recording started */
	size_t rec_to;            /* and when it stopped */
	uint64_t rec_start_us;    /* the client's time when it started */
	uint64_t rec_level;       /* the serial of the level current when it started; 0: none */
	uint64_t dropped_from;    /* events_dropped when the recording started */
	uint64_t dropped_to;      /* and when it stopped */
	klive_part parts[KLIVE_PARTS];
	size_t part_n;
	size_t part_start;        /* the parts given before the recording started */
	bool parts_overflow;      /* a part did not fit: the list is not whole */
	klive_drop drops[KLIVE_DROPS]; /* while the recording ran */
	size_t drop_n;
	bool drops_overflow;
} klive;

/* ---- the log ---- */

void klive_log_clear(klive_log *l);

/* The event e added to the log at time_us, with the snapshot it names read from c (c: the client that gave it). */
void klive_log_add(klive_log *l, const kpnp_client_event *e, const kpnp_client *c, uint64_t time_us);

/* ---- the live pair ---- */

/* The pair (l->r) created and connected: the client's CONNECTED taken (KPNP_OK), the server's level begun but not
   sent. file, of file_cap bytes, takes the recording. KPNP_E_STATE when a side did not get as far. The level, the
   rounds and the next levels are krepl_enter, krepl_pump and krepl_level on l->r. */
kpnp_result klive_open(klive *l, const klive_cfg *cfg, klive_log *log, uint8_t *file, size_t file_cap);

/* The world's next tick and the client's snapshot of it given to the server. */
kpnp_result klive_tick(klive *l);

/* An event of the sound class (reliable or not); a LEGACY unit of n bytes (12, n - 2 letters from fill, 0); a table
   entry of the models table set to text; a change of the server's rate. */
kpnp_result klive_sound(klive *l, bool reliable);
kpnp_result klive_unit(klive *l, size_t n, uint8_t fill, bool reliable);
kpnp_result klive_table(klive *l, uint32_t table, uint32_t index, const char *text);
kpnp_result klive_rate(klive *l, uint64_t rate);

/* The server closes the connection: reason and text. */
kpnp_result klive_server_close(klive *l, uint64_t reason, const char *text);

/* ---- the recording ---- */

/* Starts a recording into the file, which it empties. */
kpnp_result klive_rec_start(klive *l, size_t budget);

/* Stops the recording and takes what is left: the file is whole, KPNP_OK, or KPNP_E_STATE. */
kpnp_result klive_rec_stop(klive *l);

/* The file as a span. */
kpnp_span klive_file(const klive *l);

/* Both sides destroyed: true when nothing is left allocated. */
bool klive_close(klive *l);

/* ---- the player ---- */

typedef struct klive_play_cfg {
	size_t piece;                 /* the file is fed in pieces of this many bytes (0: whole) */
	bool take_each;               /* the events are taken after each piece; else only when feed takes less */
	bool peek_each;               /* each event taken is peeked first, and the next piece fed while it is held */
	const kpnp_allocator *alloc;  /* the player's allocator */
	const kpnp_limits *limits;    /* the player's limits (the live client's, with no max_message) */
} klive_play_cfg;

typedef struct klive_play_end {
	kpnp_result first_error;      /* the first result of feed that is not KPNP_OK or KPNP_E_CLOSED */
	kpnp_result finish;           /* finish's result */
	bool stuck;                   /* a feed took nothing while no event waited and play had not ended */
	bool late_events;             /* an event after the one KPNP_CEV_CLOSED */
	bool peek_wrong;              /* with peek_each: an event taken whose time is not the one its peek gave */
	uint64_t dropped;             /* the player's client's events_dropped, read before the player is destroyed */
	uint64_t total_us;            /* the times of the file's whole records to its record of kind 5, the first's left
	                                 out (13) */
	bool created;                 /* the player was made */
} klive_play_end;

/* The limits of a player that can hold what the live client's recording states: the client's table, manifest,
   entity, class, table, entry, history and part limits, and none of the rest (a player has no rate, window or mtu). */
void klive_player_limits(const klive *l, kpnp_limits *out);

/* The file played into a player that holds the profile's bindings; its events into out. */
void klive_play(const uint8_t *file, size_t n, const klive_play_cfg *cfg, klive_log *out, klive_play_end *end);

/* ---- the judgement ---- */

#define KLIVE_STOPPED 0x2u /* the file ends with a record of kind 5 */

/* NULL when the player's events are the live client's, else a line that says where they differ (a static buffer).
   All of it is measured on the live side, never taken from the player:
   - CONNECTED: the live client's bytes (the rate and snapshot interval aside, which a later PARAM changes);
   - the start set: in a level (a live LEVEL before rec_from), the live LEVEL, TABLE, CLASS, BASELINE, FILE_WANT and
     READY events since the last such LEVEL, each kind in its order and with its bytes, one TABLE_SET for each entry
     set since then with its last value; at any time, one PARAM when the live client was given one, carrying the
     last rate and the last interval it was given (each only when one was; the interval read again with the tick
     length of the level the recording started in, 4.6), none otherwise;
   - then the live events from rec_from to rec_to, but the client's own CLOSED and the snapshots of the wait for a
     snapshot with no base (in a level, the snapshots before the first whose parts all came after the start with no
     base; before the first LEVEL, none), with their bytes and with demo_time the client's time since the start;
     the player also gives the record events the live client dropped in a datagram whose LEVEL came after them
     (l->drops), each before the event of that datagram it stood before;
   - one CLOSED at the end, demo_time the file's total when it ends with kind 5 (KLIVE_STOPPED, then cause DEMO,
     diag 0, by_peer 0); the player's events_dropped the live client's less those it gave. */
const char *klive_judge(const klive *l, const klive_log *play, const klive_play_end *end, unsigned flags);

/* How many of the player's events (between its CONNECTED and its CLOSED) are the start set of a recording: those
   that the live client's events in the recording's time do not account for. */
size_t klive_start_set(const klive *l, const klive_log *play);

/* What klive_judge_parts compared: the file's snapshots whose parts all came after the start, those of them with
   more than one part, and those whose parts the file holds out of their rising order. */
typedef struct klive_parts_seen {
	size_t compared;
	size_t multi;
	size_t unordered;
} klive_parts_seen;

/* NULL when each snapshot of the file whose parts all came after the start has them in the order the client was
   given them, every part but the last in a record of kind 4 of its own, and every record of them after the first
   with a time of 0 (13); seen says what was compared. */
const char *klive_judge_parts(const klive *l, klive_parts_seen *seen);

#endif /* KPNP_TEST_LIVE_H */
